/*
 * emuera —— Emuera（ERB 脚本引擎）的 Qt6 + QML/C++ 移植
 * Copyright (C) 2026  yigekuyou
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */
#include "declaration_scan.h"

#include <QCoreApplication>
#include <QSet>
#include <algorithm>
#include <exception>

#include "ast/ast_builder.h"          // labelNameEnd（@标签名的唯一判据）
#include "ast/name_interner.h"        // eravar::segmentKeyText
#include "ast/parse_diagnostic.h"
#include "user_defined_variable_data.h"
#include "ast/variable_table.h"
#include "load_passes.h"              // stripDirectiveComment / parseScopedVarSpec
#include "variable_storage.h"

namespace declscan {
namespace {

QStringList constValueExpressions(const QString& declRest) {
    QChar quote;
    int depth = 0;
    for (int i = 0; i < declRest.size(); ++i) {
        const QChar c = declRest.at(i);
        if (!quote.isNull()) { if (c == quote) quote = QChar(); continue; }
        if (c == QLatin1Char('"') || c == QLatin1Char('\'')) { quote = c; continue; }
        if (c == QLatin1Char('(') || c == QLatin1Char('[')) { ++depth; continue; }
        if (c == QLatin1Char(')') || c == QLatin1Char(']')) { if (depth > 0) --depth; continue; }
        if (c == QLatin1Char('=') && depth == 0) {
            const QString tail = declRest.mid(i + 1).trimmed();
            if (tail.isEmpty()) return QStringList();
            QStringList out;
            QString current;
            int d2 = 0;
            QChar q2;
            for (const QChar ch : tail) {
                if (!q2.isNull()) { current += ch; if (ch == q2) q2 = QChar(); continue; }
                if (ch == QLatin1Char('"') || ch == QLatin1Char('\'')) { q2 = ch; current += ch; continue; }
                if (ch == QLatin1Char('(') || ch == QLatin1Char('[')) { ++d2; current += ch; continue; }
                if (ch == QLatin1Char(')') || ch == QLatin1Char(']')) { if (d2 > 0) --d2; current += ch; continue; }
                if (d2 == 0 && ch == QLatin1Char(',')) { out << current.trimmed(); current.clear(); continue; }
                current += ch;
            }
            if (!current.trimmed().isEmpty()) out << current.trimmed();
            return out;
        }
    }
    return QStringList();
}

// 行是否是「变量声明指令」，以及它的作用域关键字（`#DIM(S) GLOBAL X` 的
// GLOBAL 写在变量名之前，与 `#GLOBAL(S)` 指令是两种写法）。
// **唯一**的指令 -> 语义映射：registerDeclarationText 用它决定类型/作用域。
struct SharpDirective {
    bool isDeclaration = false;
    bool isStr = false;
    bool isFloat = false;
    bool isGlobal = false;
    bool isPrivate = false;
};

SharpDirective classifySharpDirective(const QString& directive) {
    SharpDirective out;
    if (directive == QLatin1String("DIM")) {
        // 默认：函数内私有 / 文件级全局
        out.isDeclaration = true;
    } else if (directive == QLatin1String("DIMS")) {
        out.isDeclaration = true;
        out.isStr = true;
    } else if (directive == QLatin1String("DIMF")) {
        out.isDeclaration = true;
        out.isFloat = true;
    } else if (directive == QLatin1String("GLOBAL")) {
        out.isDeclaration = true;
        out.isGlobal = true;
    } else if (directive == QLatin1String("GLOBALS")) {
        out.isDeclaration = true;
        out.isGlobal = true;
        out.isStr = true;
    } else if (directive == QLatin1String("PRIVATE")) {
        out.isDeclaration = true;
        out.isGlobal = true;
        out.isPrivate = true;
    }
    return out;
}

// 段身份：声明只在**函数段内**才是私有的：头文件 / 文件头段 / 函数外的 # 行
// 一律广域（与 loadScript 同一判据）。
QString scopeKeyOf(const QString& scriptName, const QString& function, int segmentStart,
                   bool isHeaderFile) {
    if (isHeaderFile || function.isEmpty() || segmentStart < 0) return QString();
    return eravar::segmentKeyText(scriptName, segmentStart);
}

}  // namespace

// ---------------------------------------------------------------------------
// 扫描：预处理后的行序列 -> 声明站点
// ---------------------------------------------------------------------------
namespace {

// 唯一的扫描循环。三种输入形态（SourceLine / LogicalLine / QStringList）共用它 ——
// 「哪一行是声明」「段起点是哪个下标」「函数名是什么」只有这一份实现。
template <typename TextOf, typename PosOf>
Scan scanImpl(int count, const QString& scriptName, bool isHeaderFile,
              const TextOf& textOf, const PosOf& posOf) {
    Scan out;
    out.isHeaderFile = isHeaderFile;
    out.segmentStartOfLine.reserve(count);
    QString currentFunction;   // 函数名事实（形参/展示/段内私有判定）
    int segmentStart = -1;     // 当前段起点（@ 所在行；文件头段 = -1）
    bool afterLabel = false;   // .ERB 的 # 行必须紧跟函数标签（对齐 C# ErbLoader）
    for (int i = 0; i < count; ++i) {
        const QString& raw = textOf(i);
        const QString t = raw.trimmed();
        // 顺序与 AstBuilder::build 的行分类同序：先空/注释，再 '#'，再 '@'/'$'。
        if (t.isEmpty() || t.startsWith(QLatin1Char(';'))) {
            out.segmentStartOfLine.append(segmentStart);
            continue;   // 空行/注释不结束声明区
        }
        if (isHeaderFile && (out.invalidHeaderLine.lineNumber > 0 || !t.startsWith(QLatin1Char('#')))) {
            if (out.invalidHeaderLine.lineNumber <= 0) {
                out.invalidHeaderLine = posOf(i);
                out.invalidHeaderSource = raw;
            }
            out.segmentStartOfLine.append(-1);
            continue;
        }
        if (t.startsWith(QLatin1Char('#'))) {
            out.segmentStartOfLine.append(segmentStart);
            QString s = t.mid(1);
            int k = 0;
            while (k < s.size() && !s.at(k).isSpace()) ++k;
            const QString directive = s.left(k).toUpper();
            const bool unknownDimDirective =
                !classifySharpDirective(directive).isDeclaration
                && directive.startsWith(QLatin1String("DIM"));
            if (!isHeaderFile && !afterLabel) {
                if (unknownDimDirective) {
                    out.unknownDimDirectives.insert(i, directive);
                    out.unknownDimDirectivePositions.insert(i, posOf(i));
                } else {
                    out.orphanSharpLines.insert(i, raw);
                }
                continue;   // 函数声明之外：loadScript 告警并忽略
            }
            if (!classifySharpDirective(directive).isDeclaration) {
                // `#DIM` 族之外的 `#DIMx`（蛇版 #DIMF 等）：保留位置，
                // 由声明登记阶段在声明行直接报告错误。
                if (unknownDimDirective) {
                    out.unknownDimDirectives.insert(i, directive);
                    out.unknownDimDirectivePositions.insert(i, posOf(i));
                }
                continue;
            }
            DeclarationSite site;
            site.kind = DeclarationKind::SharpDirective;
            site.rawLine = raw;
            site.position = posOf(i);
            site.function = currentFunction;
            site.scriptName = scriptName;
            site.segmentStart = segmentStart;
            site.scopeKey = scopeKeyOf(scriptName, currentFunction, segmentStart, isHeaderFile);
            site.isHeaderFile = isHeaderFile;
            out.declarations.append(site);
            continue;
        }
        if (t.startsWith(QLatin1Char('@'))) {
            // 标签名 = 首个标识符（与 AstBuilder 同一判据/同一实现）。
            const QString labelText = t.mid(1).trimmed();
            const QString name = labelText.left(AstBuilder::labelNameEnd(labelText)).trimmed();
            if (!name.isEmpty()) currentFunction = name;
            segmentStart = i;
            afterLabel = true;
            out.segmentStartOfLine.append(i);
            continue;
        }
        if (t.startsWith(QLatin1Char('$'))) {
            // GOTO 标签：不是段起点（段身份只由 @函数标签决定），
            // 但它也会结束“# 声明必须紧跟 @函数标签”的状态。
            out.segmentStartOfLine.append(segmentStart);
            afterLabel = false;
            continue;
        }
        if (loadpass::isScopedVariableLine(t)) {
            out.segmentStartOfLine.append(segmentStart);
            DeclarationSite site;
            site.kind = DeclarationKind::ScopedVariable;
            site.rawLine = raw;
            site.position = posOf(i);
            site.function = currentFunction;
            site.scriptName = scriptName;
            site.segmentStart = segmentStart;
            site.scopeKey = scopeKeyOf(scriptName, currentFunction, segmentStart, isHeaderFile);
            site.isHeaderFile = isHeaderFile;
            out.declarations.append(site);
            afterLabel = false;
            continue;
        }
        out.segmentStartOfLine.append(segmentStart);
        afterLabel = false;   // 普通指令行：声明区结束
    }
    return out;
}

}  // namespace

Scan scanScript(const QList<SourceLine>& lines, const QString& scriptName, bool isHeaderFile) {
    return scanImpl(lines.size(), scriptName, isHeaderFile,
                    [&lines](int i) -> const QString& { return lines.at(i).text; },
                    [&lines](int i) { return lines.at(i).position; });
}

Scan scanScript(const QList<LogicalLine>& lines, const QString& scriptName, bool isHeaderFile) {
    return scanImpl(lines.size(), scriptName, isHeaderFile,
                    [&lines](int i) -> const QString& { return lines.at(i).raw; },
                    [&lines](int i) { return lines.at(i).position; });
}

Scan scanScript(const QStringList& lines, const QString& scriptName, const QString& fileName,
                bool isHeaderFile) {
    return scanImpl(lines.size(), scriptName, isHeaderFile,
                    [&lines](int i) -> const QString& { return lines.at(i); },
                    [&lines, &fileName](int i) { return ScriptPosition(fileName, i + 1, 1); });
}

// ---------------------------------------------------------------------------
// 声明 -> 变量表（唯一实现）
// ---------------------------------------------------------------------------
void registerDeclarationText(VariableTable& variables, ParseDiagnostics& diagnostics,
                             VariableStorage* storage, const QString& rawLine,
                             const ScriptPosition& position, const QString& currentFunction,
                             const QString& scopeKey, bool isHeaderFile,
                             const QString& sourceScript) {
    QString s = rawLine.trimmed();
    if (!s.startsWith(QLatin1Char('#'))) return;
    s = s.mid(1);

    int i = 0;
    while (i < s.size() && !s.at(i).isSpace()) ++i;
    const QString directive = s.left(i).toUpper();
    const QString rest = loadpass::stripDirectiveComment(s.mid(i)).trimmed();

    // 指令 -> 语义：唯一映射（classifySharpDirective，扫描器也用同一份）。
    const SharpDirective kind = classifySharpDirective(directive);
    if (!kind.isDeclaration) return;   // 其它 # 行（#FUNCTION/#SINGLE/…）不在此处理
    const bool isStr = kind.isStr;
    const bool isFloat = kind.isFloat;
    const bool isGlobal = kind.isGlobal;
    const bool isPrivate = kind.isPrivate;

    // Skia catches the same declaration failure in two different loaders.
    // ParseSharpLine only warns in ERB. ErhLoader also fails game loading.
    const auto report = [&](const QString& code, const QString& message) {
        diagnostics.add(DiagSeverity::Warning, code, position.filename, position.lineNumber,
                        position.column, 0, message, {},
                        isHeaderFile ? DiagEffect::AbortLoad : DiagEffect::ReportOnly);
    };
    if (rest.isEmpty()) {
        report(DiagCode::kSharpLine,
               QCoreApplication::translate("ParseDiagnostics", "#%1 缺少变量名").arg(directive));
        return;
    }

    const int priorDiagnostics = diagnostics.size();
    // 去重键是本次调用的局部集合（同一位置只报一次；不读共享容器）。
    QSet<QString> reportedNumbers;
    if (!isFloat) {
        diagnoseIntegerLiterals(rest, position.filename, position.lineNumber,
                                position.column + qMax(0, int(rawLine.indexOf(rest))), diagnostics,
                                reportedNumbers);
        if (diagnostics.size() != priorDiagnostics) return; // 错误初值不得登记成 0。
    }
    try {
        const UserDefinedVariableData d =
            UserDefinedVariableData::create(rest, isStr, /*isPrivate=*/true, position, isFloat);
        // 非 CONST 数组的初值也可以由已登记的常量名组成。UserDefinedVariableData
        // 负责推导数组长度，但它只能把这类表达式的 defaultInt 暂存为 0；在
        // 装载阶段写入 VariableStorage 前必须把每个常量名解析成实际整数。
        // 这是 FL3.8 的 `#DIM IMG_PARTS_ORDER = IMG_後髪, ...` 形式。
        QList<qint64> resolvedDefaultInt = d.defaultInt;
        if (!isFloat && !d.isConst && !d.typeIsStr && d.dimension == 1) {
            const QStringList valueExprs = constValueExpressions(rest);
            if (valueExprs.size() > 1) {
                resolvedDefaultInt.clear();
                resolvedDefaultInt.reserve(valueExprs.size());
                const QString owner = (kind.isGlobal || d.global || isHeaderFile || scopeKey.isEmpty())
                                          ? QString() : scopeKey;
                for (const QString& expression : valueExprs) {
                    qint64 value = 0;
                    if (!parseIntegerLiteral(expression.trimmed(), value)) {
                        const bool resolved = variables.constInt(expression.trimmed(), value, owner);
                        Q_UNUSED(resolved);
                    }
                    resolvedDefaultInt.append(value);
                }
            }
        }

        VariableDecl decl;
        decl.name = d.name;
        decl.sourceScript = sourceScript;
        decl.type = d.typeIsStr ? OperandType::Str : (isFloat ? OperandType::Float : OperandType::Int);
        // 全局判定：GLOBAL 关键字 / 头文件文件级 / 不在任何函数内
        decl.scope = (isGlobal || d.global || isHeaderFile || scopeKey.isEmpty())
                         ? VarScope::Global : VarScope::Local;
        // function 只保留「函数名」这个事实（形参/事件/RETURNF/展示）；
        // 私有域的唯一键是 scopeKey（段身份文本）。
        decl.function = (decl.scope == VarScope::Local) ? currentFunction : QString();
        decl.scopeKey = (decl.scope == VarScope::Local) ? scopeKey : QString();
        decl.dimension = d.dimension;
        decl.lengths = d.lengths;
        decl.lengthExprs = d.lengthExprs;
        decl.isPrivate = isPrivate || !isGlobal;
        decl.isConst = d.isConst;
        decl.isDynamic = d.isDynamic && decl.scope == VarScope::Local && !d.isConst;
        decl.isReference = d.reference;
        decl.isReferenceByName = d.referenceByName;
        decl.isCharaData = d.charaData;
        // 随 SAVEGLOBAL/LOADGLOBAL 持久化到 save_global.dat 的用户变量：
        // `#DIM SAVEDATA GLOBAL X`（C# IsGlobal && IsSavedata）与 `#DIM GLOBAL X`
        //（ecd/docs「全局变量随 SAVEGLOBAL/LOADGLOBAL 往返」）都算。
        // 注意 `#DIM GLOBAL X` 的 GLOBAL 写在变量名前（d.global），与
        // `#GLOBAL X` 指令（isGlobal）两种写法都要认。
        decl.isSavedata = d.save;
        decl.isGlobal = d.global || isGlobal;
        decl.isGlobalSave = decl.isSavedata && decl.isGlobal;

        if (d.isConst && isFloat) {
            decl.defaultFloat = d.defaultFloat;
        } else if (!d.isConst) {       // 初值（非 CONST）：进入函数/装载时写入
            decl.defaultInt = resolvedDefaultInt;
            decl.defaultFloat = d.defaultFloat;
            decl.defaultStr = d.defaultStr;
        }

        // C# UserDefinedVariable.Create checks the name before registering it.
        const auto conflict = variables.userNameConflict(decl.name);
        QString category;
        switch (conflict) {
        case VariableTable::NameConflict::Reserved: category = QStringLiteral("Emuera 的保留字"); break;
        case VariableTable::NameConflict::SystemInstrument:
        case VariableTable::NameConflict::SystemMethod: category = QStringLiteral("Emuera 的命令名"); break;
        case VariableTable::NameConflict::SystemVariable: category = QStringLiteral("Emuera 的变量名"); break;
        case VariableTable::NameConflict::UserMacro: category = QStringLiteral("宏名"); break;
        case VariableTable::NameConflict::UserGlobalVariable: category = QStringLiteral("用户定义的广域变量名"); break;
        case VariableTable::NameConflict::UserRefMethod: category = QStringLiteral("引用函数名"); break;
        case VariableTable::NameConflict::None: break;
        }
        if (!category.isEmpty()) {
            report(DiagCode::kDeclError, QCoreApplication::translate("ParseDiagnostics",
                       "变量名 %1 已被用作%2").arg(decl.name, category));
            return;
        }
        const VariableTable::DeclStatus status = variables.addChecked(decl);
        // 只有获胜声明可以安装值和运行期分类；冲突来源不能污染已有声明。
        if (status != VariableTable::DeclStatus::Added) return;
        // 用户 `#DIM(S) CHARADATA`：登记为角色数据变量，供读写路径按
        // (角色号, 元素下标) 存取（否则元素互相覆盖，表现为「变量似乎不可变」）。
        if (decl.isCharaData && !decl.isReference && storage) {
            storage->registerCharaDataVariable(
                decl.name, decl.type == OperandType::Str, decl.dimension, decl.sourceScript);
        }
        // CONST 声明的初值即常数（供 #DIM 维数引用）。
        // **归属作用域**：与 decl.scope 同一判据（GLOBAL 关键字 / 头文件文件级 /
        // 不在任何函数内 = 广域；否则是该函数的**私有常量**）。
        // 私有常量只在声明它的函数内可见（对齐 C#：函数内 #DIM 走
        // LogicalLine.AddPrivateVariable，查询经 GetVariableToken 只查当前函数）。
        const QString constOwner = (isGlobal || d.global || isHeaderFile || scopeKey.isEmpty())
                                       ? QString() : scopeKey;
        if (d.isConst && !isFloat) {
            // 非常量字面量的初值（`#DIM CONST OBJ_ID_LAST = 人物数量上限`）：
            // 按字面量解析只会得到 0（曾因此 INRANGE(…, OBJ_ID_LAST) 恒假，
            // eraTW 的 EXISTOBJ 抛 THROW），而声明顺序又不可靠（跨文件！），
            // 所以保留表达式原文，交给求值期**惰性**计算。
            const QStringList valueExprs = constValueExpressions(rest);
            const bool allLiteral = !valueExprs.isEmpty()
                && std::all_of(valueExprs.begin(), valueExprs.end(), [](const QString& v) {
                       qint64 n = 0;
                       return parseIntegerLiteral(v.trimmed(), n);
                   });
            if (d.typeIsStr) {
                if (!d.defaultStr.isEmpty()) {
                    // #DIMS CONST 仍然是数组，即使只有一个初值：
                    // `IMG_頭部位_パーツ名 = "兽耳"` 会被 GETVARS("…:0")
                    // 按数组元素访问。此前只有 size > 1 才登记数组，导致单元素
                    // 数组落入标量表，GETVARS 的常量数组 provider 查不到它，
                    // 最终把图片名拼成 `CC1_頭部位__0`。
                    variables.setConstStrArray(d.name, d.defaultStr, constOwner);
                    // 同时保留单元素标量视图，兼容无下标的 GETVARS("NAME")。
                    if (d.defaultStr.size() == 1)
                        variables.setConstStr(d.name, d.defaultStr.first(), constOwner);
                }
            } else if (!allLiteral && !valueExprs.isEmpty()) {
                variables.setConstExprs(d.name, valueExprs, constOwner);
            } else if (valueExprs.isEmpty()) {
                // `#DIM CONST X, N =` + 紧随其后的 `{ … }` 多行初值块：
                // 本移植尚未支持该写法（常量数组的初值会丢），明确留痕。
                if (d.dimension > 1)
                    qWarning() << QCoreApplication::translate("ExecutionWarnings", "[未完成] #DIM CONST 的多行初值块（{ }）尚未实现:")
                               << d.name << position.toString();
            } else if (!d.defaultInt.isEmpty()) {
                // 常数**数组**（`#DIM CONST NAME, N = v0, v1, …`）也要存下来，
                // 供 `NAME:i` 的下标访问使用；标量常数取第一个值
                variables.setConstArray(d.name, d.defaultInt, constOwner);
            }
        }
    } catch (const std::exception& e) {
        report(DiagCode::kDeclError, QCoreApplication::translate("ParseDiagnostics",
                   "#%1 声明错误：%2 (%3)").arg(directive, QString::fromUtf8(e.what()), rest));
    }
}

QString declarationName(const QString& rawLine) {
    QString text = rawLine.trimmed();
    if (!text.startsWith(QLatin1Char('#'))) return {};
    text = text.mid(1).trimmed();
    int headEnd = 0;
    while (headEnd < text.size() && !text.at(headEnd).isSpace()) ++headEnd;
    const QString directive = text.left(headEnd).toUpper();
    if (directive != QLatin1String("DIM") && directive != QLatin1String("DIMS") && directive != QLatin1String("DIMF")
        && directive != QLatin1String("GLOBAL") && directive != QLatin1String("GLOBALS")
        && directive != QLatin1String("PRIVATE")) return {};
    QString rest = loadpass::stripDirectiveComment(text.mid(headEnd)).trimmed();
    const auto modifier = [](const QString& token) {
        return token.compare(QLatin1String("DYNAMIC"), Qt::CaseInsensitive) == 0
            || token.compare(QLatin1String("STATIC"), Qt::CaseInsensitive) == 0
            || token.compare(QLatin1String("CONST"), Qt::CaseInsensitive) == 0
            || token.compare(QLatin1String("GLOBAL"), Qt::CaseInsensitive) == 0
            || token.compare(QLatin1String("SAVEDATA"), Qt::CaseInsensitive) == 0
            || token.compare(QLatin1String("REF"), Qt::CaseInsensitive) == 0
            || token.compare(QLatin1String("REFBYNAME"), Qt::CaseInsensitive) == 0
            || token.compare(QLatin1String("CHARADATA"), Qt::CaseInsensitive) == 0;
    };
    while (true) {
        int wordEnd = 0;
        while (wordEnd < rest.size() && !rest.at(wordEnd).isSpace()
               && rest.at(wordEnd) != QLatin1Char(',')) ++wordEnd;
        const QString word = rest.left(wordEnd);
        if (!modifier(word)) {
            int nameEnd = 0;
            while (nameEnd < rest.size() && !rest.at(nameEnd).isSpace()
                   && rest.at(nameEnd) != QLatin1Char(',')
                   && rest.at(nameEnd) != QLatin1Char('=')) ++nameEnd;
            return rest.left(nameEnd).trimmed();
        }
        rest = rest.mid(wordEnd).trimmed();
        if (rest.startsWith(QLatin1Char(','))) rest = rest.mid(1).trimmed();
        if (rest.isEmpty()) return {};
    }
}

void registerDeclaration(VariableTable& variables, ParseDiagnostics& diagnostics,
                         VariableStorage* storage, const DeclarationSite& site) {
    if (site.kind == DeclarationKind::SharpDirective) {
        registerDeclarationText(variables, diagnostics, storage, site.rawLine, site.position,
                                site.function, site.scopeKey, site.isHeaderFile, site.scriptName);
        return;
    }
    // VARI/VARS：语句位置的声明。函数外没有可绑的标签（C# 的 ParentLabelLine），
    // 按「不登记」处理 —— 告警由预登记路径给出（见 EraParseTable::registerScopedVariableLine）。
    if (site.function.isEmpty()) return;
    const auto spec = loadpass::parseScopedVarSpec(site.rawLine);
    if (!spec.ok) return;
    // C# LogicalLineParser.cs:474-486,516-525 constructs data directly;
    // only #DIM(S) calls Create -> CheckUserPrivateVarName. Do not route
    // statement declarations through registerDeclarationText's name checks.
    VariableDecl decl;
    decl.name = spec.name;
    decl.sourceScript = site.scriptName;
    decl.type = spec.isStr ? OperandType::Str : OperandType::Int;
    decl.scope = VarScope::Local;
    decl.function = site.function;
    decl.scopeKey = site.scopeKey;
    decl.isPrivate = true;
    decl.isDynamic = true;
    decl.dimension = qMax(1, int(spec.lengths.size()));
    decl.lengths = spec.lengths.isEmpty() ? QList<int>{1} : QList<int>{};
    for (const QString& length : spec.lengths) {
        bool ok = false;
        const int value = length.toInt(&ok);
        if (!ok || value <= 0) {
            diagnostics.addRejectLine(DiagSeverity::Error, DiagCode::kDeclError,
                site.position.filename, site.position.lineNumber, site.position.column, 0,
                QCoreApplication::translate("ParseDiagnostics", "无效的数组长度：%1").arg(length));
            return;
        }
        decl.lengths.append(value);
    }
    // AddPrivateVariable returns false for duplicates and its caller ignores
    // that result (LogicalLine.cs:286-297): first declaration wins silently.
    variables.add(decl);
}

void reportScanDiagnostics(ParseDiagnostics& diagnostics, const Scan& scan) {
    if (scan.invalidHeaderLine.lineNumber > 0) {
        const auto& pos = scan.invalidHeaderLine;
        diagnostics.add(DiagSeverity::Warning, DiagCode::kSharpLine, pos.filename, pos.lineNumber,
                        pos.column, 0, QCoreApplication::translate("ParseDiagnostics",
                            "ERH 的有效行必须以 # 开头"), scan.invalidHeaderSource, DiagEffect::AbortLoad);
    }
    for (auto it = scan.unknownDimDirectives.cbegin();
         it != scan.unknownDimDirectives.cend(); ++it) {
        const ScriptPosition position = scan.unknownDimDirectivePositions.value(it.key());
        diagnostics.add(
            scan.isHeaderFile ? DiagSeverity::Warning : DiagSeverity::Error, DiagCode::kSharpLine,
            position.filename, position.lineNumber, position.column, it.value().size(),
            QCoreApplication::translate("ParseDiagnostics",
                "未识别的变量声明指令 #%1")
                .arg(it.value()),
            QStringLiteral("#") + it.value(),
            scan.isHeaderFile ? DiagEffect::AbortLoad : DiagEffect::RejectLine);
    }
}

void registerScannedDeclarations(VariableTable& variables, ParseDiagnostics& diagnostics,
                                 VariableStorage* storage, const Scan& scan) {
    for (const DeclarationSite& site : scan.declarations)
        registerDeclaration(variables, diagnostics, storage, site);
    reportScanDiagnostics(diagnostics, scan);
}

}  // namespace declscan
