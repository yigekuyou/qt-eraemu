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
#include "erb_preprocessor.h"

#include <QCoreApplication>
#include <QSet>
#include <algorithm>
#include <exception>
#include <memory>
#include <stdexcept>
#include <utility>

#include "ast/build/ast_builder.h"          // labelNameEnd（@标签名的唯一判据）
#include "ast/eval/expression_evaluator.h"
#include "ast/syntax/strform_parser.h"
#include "ast/model/name_interner.h"        // eravar::segmentKeyText
#include "ast/diag/parse_diagnostic.h"
#include "user_defined_variable_data.h"
#include "ast/tables/variable_table.h"
#include "load_passes.h"              // shared expression parser / parseScopedVarArguments
#include "variable_storage.h"

namespace declscan {
namespace {

struct MissingDependency {
    QString name;
};

// Read registered constants and, in ERH, declared shapes. Evaluation uses
// scratch storage so speculative attempts cannot mutate live variables.
void foldDeclarationValues(VariableDecl& decl, const QStringList& sources, const VariableTable& variables,
                           const ConstantTable* constantTable, const VariableStorage* storage,
                           bool isHeaderFile) {
    const bool foldLengths = decl.isReference || isHeaderFile || !sources.isEmpty();
    if (sources.isEmpty()) {
        if (!foldLengths || decl.lengthExprs.isEmpty()) return;
        if (!decl.isReference && std::all_of(decl.lengths.cbegin(), decl.lengths.cend(), [](int n) {
                return n > 0 && n <= erasave::kMaxVariableElements;
            })) {
            decl.lengthExprs.clear();
            return;
        }
    }
    const QString& scope = decl.scopeKey;
    std::unique_ptr<VariableStorage> scratch;
    ExpressionEvaluator evaluator;
    evaluator.setConstantTable(constantTable);
    evaluator.setConstProvider([&](const QString& name, eravar::ScopeId, QVariant& out) {
        out = variables.constantValue(name, scope);
        return out.isValid();
    });
    evaluator.setConstArrayProvider([&](const QString& name, int index, eravar::ScopeId, QVariant& out) {
        if (variables.resolveNamedElement(name, index, variables.typeOf(name, scope), out, scope))
            return true;
        throw std::runtime_error(QCoreApplication::translate("ParseDiagnostics", "常量数组下标越界").toStdString());
    });
    const auto fail = [](const QString& reason, const QString& source) {
        throw std::runtime_error(QStringLiteral("%1：%2").arg(reason, source).toStdString());
    };
    QString missingShape;
    if (isHeaderFile) {
        evaluator.setDeclarationSizeProvider([&](const QString& name, int dim) -> qint64 {
            if (const auto* array = variables.find(name, scope)) {
                if (!array->isReference && dim >= 0 && dim < array->lengths.size()
                    && array->lengths.at(dim) > 0)
                    return array->lengths.at(dim);
            } else if (!name.isEmpty() && !isKnown(variables.typeOf(name, scope))) {
                // Evaluation catches its own errors; preserve the unresolved name.
                missingShape = name;
            } else {
                const int size = (storage ? storage : scratch.get())->shapeOf(name, eravar::kGlobalScope).lengthOf(dim);
                if (size > 0) return size;
            }
            fail(QCoreApplication::translate("ParseDiagnostics", "无法取得声明数组长度"), name);
            return 0;
        });
    }
    QString evaluationError;
    QObject::connect(&evaluator, &ExpressionEvaluator::evaluationError, &evaluator,
                     [&](const QString&, const QString& error) { evaluationError = error; });
    const auto fold = [&](const QString& source) -> QVariant {
        const auto ast = loadpass::parseExpressionSource(source, scope, &variables, constantTable, {}, {},
            /*quiet=*/true, /*ignoreTriples=*/false, /*foldConstants=*/true, /*keepFormReferences=*/false);
        if (!ast) fail(QCoreApplication::translate("ParseDiagnostics", "无法解析声明初值表达式"), source);
        if (ast->kind() == NodeKind::Literal) {
            const auto& literal = static_cast<const LiteralNode&>(*ast);
            if (literal.valueType() == OperandType::Str) return literal.strValue();
            if (literal.isFloat()) return literal.floatValue();
            return QVariant::fromValue(literal.intValue());
        }
        QSet<const ExpressionNode*> variableNames;
        walkExpression(*ast, [&](ExpressionNode& node) {
            bool constant = true;
            if (node.kind() == NodeKind::Variable) {
                const auto& var = static_cast<const VariableNode&>(node);
                constant = variableNames.contains(&node)
                    || (var.indices().isEmpty() && variables.constantValue(var.name(), scope).isValid())
                    || (var.indices().size() == 1 && variables.resolveNamedArraySize(var.name(), scope) > 0);
                if (!constant && isHeaderFile && !isKnown(variables.typeOf(var.name(), scope)))
                    throw MissingDependency{var.name()};
            } else if (node.kind() == NodeKind::UnaryOp) {
                const auto op = static_cast<const UnaryOpNode&>(node).op().type();
                constant = op != TokenType::INCREMENT && op != TokenType::DECREMENT;
            } else if (node.kind() == NodeKind::Function) {
                const auto& call = static_cast<const FunctionNode&>(node);
                const auto* spec = call.builtinSpec();
                constant = spec && spec->canRestructure;
                if (spec && spec->op == BuiltinOp::GetNum) {
                    // Skia restructures the key and passes the first argument by name.
                    const auto target = call.arguments().value(0);
                    constant = constantTable && target && target->kind() == NodeKind::Variable
                        && isKnown(variables.typeOf(static_cast<const VariableNode&>(*target).name(), scope));
                    if (isHeaderFile && constantTable && target && target->kind() == NodeKind::Variable
                        && !constant)
                        throw MissingDependency{static_cast<const VariableNode&>(*target).name()};
                    if (constant) variableNames.insert(target.data());
                } else if (spec && spec->op == BuiltinOp::VarSize && isHeaderFile) {
                    const auto target = call.arguments().value(0);
                    if (target && target->kind() == NodeKind::Variable && target->valueType() != OperandType::Str)
                        variableNames.insert(target.data());
                } else if (constant) {
                    // These methods need game state, configuration, or a second runtime parse.
                    switch (spec->op) {
                    case BuiltinOp::CsvChara: case BuiltinOp::ExistCsv: case BuiltinOp::VarSize:
                    case BuiltinOp::ChkFont: case BuiltinOp::SaveNos: case BuiltinOp::GetConfig:
                    case BuiltinOp::GetConfigs: case BuiltinOp::StrForm: case BuiltinOp::CharaMatch:
                    case BuiltinOp::Match: case BuiltinOp::FindElement: case BuiltinOp::FindLastElement:
                    case BuiltinOp::StrJoin: case BuiltinOp::MoneyStr:
                        constant = false;
                        break;
                    default: break;
                    }
                }
            }
            if (!constant) fail(QCoreApplication::translate("ParseDiagnostics", "声明初值必须是常量表达式"), source);
        });
        if (!scratch) scratch = std::make_unique<VariableStorage>();
        evaluationError.clear();
        missingShape.clear();
        QVariant value = evaluator.evaluate(*ast, scratch.get());
        if (!missingShape.isEmpty()) throw MissingDependency{missingShape};
        if (!value.isValid()) fail(QCoreApplication::translate("ParseDiagnostics", "常量表达式求值失败：%1").arg(evaluationError), source);
        return value;
    };
    if (foldLengths && !decl.lengthExprs.isEmpty()) {
        for (qsizetype i = 0; i < decl.lengthExprs.size(); ++i) {
            const QString& source = decl.lengthExprs.at(i);
            // REF fields determine rank, never length. Skia accepts omitted fields
            // and constant integer expressions that reduce to zero.
            if (decl.isReference && (source.isEmpty() || source == QLatin1String("0"))) continue;
            // Positive literal lengths have already been parsed by create().
            if (!decl.isReference && isHeaderFile && decl.lengths.at(i) > 0
                && decl.lengths.at(i) <= erasave::kMaxVariableElements)
                continue;
            const QVariant size = fold(source);
            if (decl.isReference) {
                if (size.typeId() != QMetaType::LongLong || size.toLongLong() != 0)
                    fail(QCoreApplication::translate("ParseDiagnostics", "REF 变量不能指定非零尺寸（请省略尺寸或指定 0）"), source);
                continue;
            }
            if (size.typeId() != QMetaType::LongLong || size.toLongLong() <= 0
                || size.toLongLong() > erasave::kMaxVariableElements)
                fail(QCoreApplication::translate("ParseDiagnostics", "无效的数组长度"), source);
            decl.lengths[i] = int(size.toLongLong());
        }
        const int length = decl.lengths.first();
        if (!decl.isReference && (sources.size() > length || (decl.isConst && sources.size() != length))) {
            throw std::runtime_error(QCoreApplication::translate("ParseDiagnostics", "数组初值个数与声明长度不符").toStdString());
        }
        decl.lengthExprs.clear();
    }
    for (const QString& source : sources) {
        const QVariant value = fold(source);
        if (decl.type == OperandType::Str && (value.typeId() == QMetaType::QString || isFlatStringValue(value))) {
            decl.defaultStr.append(stringText(value));
        } else if (decl.type == OperandType::Float && (value.typeId() == QMetaType::Double || value.typeId() == QMetaType::LongLong)) {
            decl.defaultFloat.append(value.toDouble());
        } else if (decl.type == OperandType::Int && value.typeId() == QMetaType::LongLong) {
            decl.defaultInt.append(value.toLongLong());
        } else {
            fail(QCoreApplication::translate("ParseDiagnostics", "声明初值类型与变量类型不符"), source);
        }
    }
}

// 行是否是「变量声明指令」，以及它的作用域关键字（`#DIM(S) GLOBAL X` 的
// GLOBAL 写在变量名之前，与 `#GLOBAL(S)` 指令是两种写法）。
// **唯一**的指令 -> 语义映射：registerDeclarationText 用它决定类型/作用域。
bool isDeclaration(SharpKeyword keyword) {
    return keyword == SharpKeyword::Dim || keyword == SharpKeyword::Global || keyword == SharpKeyword::Private;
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

// A bare variable name must be separated from the command by whitespace.
// Other forms are left to AstBuilder; none can reserve a declaration here.
bool isScopedVariableCandidate(QStringView text) {
    if (text.size() < 4 || (text.front() != u'V' && text.front() != u'v')
        || (text.size() > 4 && !text.at(4).isSpace() && text.at(4) != u';')) return false;
    const auto head = text.left(4);
    return head.compare(QLatin1String("VARI"), Qt::CaseInsensitive) == 0
        || head.compare(QLatin1String("VARS"), Qt::CaseInsensitive) == 0;
}

// 唯一的扫描循环。三种输入形态（SourceLine / LogicalLine / QStringList）共用它 ——
// 「哪一行是声明」「段起点是哪个下标」「函数名是什么」只有这一份实现。
template <typename TextOf, typename PosOf>
Scan scanImpl(int count, const QString& scriptName, bool isHeaderFile,
              const TextOf& textOf, const PosOf& posOf) {
    Scan out;
    out.scriptName = scriptName;
    out.isHeaderFile = isHeaderFile;
    out.segmentStartOfLine.reserve(count);
    QString currentFunction;   // 函数名事实（形参/展示/段内私有判定）
    int segmentStart = -1;     // 当前段起点（@ 所在行；文件头段 = -1）
    bool afterLabel = false;   // .ERB 的 # 行必须紧跟函数标签（对齐 C# ErbLoader）
    for (int i = 0; i < count; ++i) {
        const QStringView raw = textOf(i);
        const QStringView t = raw.trimmed();
        const bool scopedCandidate = isScopedVariableCandidate(t.startsWith(QLatin1String(";!;"))
            ? AstBuilder::codeAfterMarkers(raw).trimmed() : t);
        // Ordinary comments do not end the #DIM block; a marked VARI/VARS is executable.
        if (t.isEmpty() || (t.startsWith(u';') && !scopedCandidate)) {
            out.segmentStartOfLine.append(segmentStart);
            continue;   // 空行/注释不结束声明区
        }
        if (isHeaderFile && (out.invalidHeaderLine.lineNumber > 0 || !t.startsWith(QLatin1Char('#')))) {
            if (out.invalidHeaderLine.lineNumber <= 0) {
                out.invalidHeaderLine = posOf(i);
                out.invalidHeaderSource = raw.toString();
            }
            out.segmentStartOfLine.append(-1);
            continue;
        }
        if (t.startsWith(QLatin1Char('#'))) {
            out.segmentStartOfLine.append(segmentStart);
            if (!isHeaderFile && !afterLabel) {
                out.orphanSharpLines.insert(i, raw.toString());
                continue;   // Skia ErbLoader checks placement before parsing the directive.
            }
            const auto token = tokenizeSharp(t);
            if (!isDeclaration(token.keyword)) {
                // Other directives have consumers outside variable declaration scanning.
                if (token.head.isEmpty() || token.head.startsWith(QLatin1String("DIM"), Qt::CaseInsensitive))
                    out.invalidSharpLines.append({posOf(i), token.head.toString().toUpper()});
                continue;
            }
            DeclarationSite site;
            site.kind = DeclarationKind::SharpDirective;
            site.rawLine = raw.toString();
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
            const QString labelText = t.mid(1).trimmed().toString();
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
        // Only record candidate sites here. The AST owns command recognition
        // and diagnostics; pre-registration only needs names, types and shapes.
        if (scopedCandidate) {
            DeclarationSite site;
            site.kind = DeclarationKind::ScopedVariable;
            site.rawLine = raw.toString();
            site.position = posOf(i);
            site.function = currentFunction;
            site.scriptName = scriptName;
            site.segmentStart = segmentStart;
            site.scopeKey = scopeKeyOf(scriptName, currentFunction, segmentStart, isHeaderFile);
            site.isHeaderFile = isHeaderFile;
            out.declarations.append(site);
        }
        out.segmentStartOfLine.append(segmentStart);
        afterLabel = false;   // 普通指令行：声明区结束
    }
    return out;
}

}  // namespace

Scan scanScript(const ErbPreprocessed& lines, const QString& scriptName, const QString& fileName,
                bool isHeaderFile) {
    return scanImpl(lines.size(), scriptName, isHeaderFile,
                    [&lines](int i) { return lines.textViewAt(i); },
                    [&lines, &fileName](int i) { return ScriptPosition(fileName, lines.physicalLineAt(i), 1); });
}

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
static QString tryRegisterDeclarationText(VariableTable& variables, ParseDiagnostics& diagnostics,
                             VariableStorage* storage, const QString& rawLine,
                             const ScriptPosition& position, const QString& currentFunction,
                             const QString& scopeKey, bool isHeaderFile,
                             const QString& sourceScript, const ConstantTable* constantTable) {
    const auto token = tokenizeSharp(rawLine);
    if (!isDeclaration(token.keyword)) return {};
    const QString directive = token.head.toString().toUpper();
    const QString rest = StrFormParser::stripComment(token.arguments.toString()).trimmed();
    const bool isStr = token.type == OperandType::Str;
    const bool isFloat = token.type == OperandType::Float;
    const bool isPrivate = token.keyword == SharpKeyword::Private;
    const bool isGlobal = token.keyword == SharpKeyword::Global || isPrivate;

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
        return {};
    }

    // Numeric diagnostics keep their precise column and use the declaration's disposition.
    ParseDiagnostics numbers;
    QSet<QString> reportedNumbers;
    diagnoseIntegerLiterals(rest, position.filename, position.lineNumber,
                            position.column + qMax(0, int(rawLine.indexOf(rest))), numbers, reportedNumbers);
    if (!numbers.isEmpty()) {
        for (const auto& number : numbers.all()) {
            diagnostics.add(DiagSeverity::Warning, number.code, number.file, number.line, number.column,
                            number.length, number.message, number.snippet,
                            isHeaderFile ? DiagEffect::AbortLoad : DiagEffect::ReportOnly);
        }
        return {};
    }
    try {
        const UserDefinedVariableData d = UserDefinedVariableData::create(
            rest, isStr, /*isPrivate=*/true);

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

        // C# UserDefinedVariable.Create checks the name before registering it.
        const auto conflict = variables.userNameConflict(decl.name);
        QString category;
        switch (conflict) {
        case VariableTable::NameConflict::Reserved: category = QStringLiteral("Emuera 的保留字"); break;
        case VariableTable::NameConflict::SystemInstrument:
        case VariableTable::NameConflict::SystemMethod: category = QStringLiteral("Emuera 的命令名"); break;
        case VariableTable::NameConflict::SystemVariable: {
            const QString key = decl.name.toUpper();
            // A private REF can use an A–Z name without replacing the builtin
            // outside its segment. Ordinary declarations still reject collisions.
            if (!(decl.isReference && decl.scope == VarScope::Local && key.size() == 1
                  && key.front() >= u'A' && key.front() <= u'Z'))
                category = QStringLiteral("Emuera 的变量名");
            break;
        }
        case VariableTable::NameConflict::UserMacro: category = QStringLiteral("宏名"); break;
        case VariableTable::NameConflict::UserGlobalVariable: category = QStringLiteral("用户定义的广域变量名"); break;
        case VariableTable::NameConflict::UserRefMethod: category = QStringLiteral("引用函数名"); break;
        case VariableTable::NameConflict::None: break;
        }
        if (!category.isEmpty()) {
            report(DiagCode::kDeclError, QCoreApplication::translate("ParseDiagnostics",
                       "变量名 %1 已被用作%2").arg(decl.name, category));
            return {};
        }
        foldDeclarationValues(decl, d.initializers, variables, constantTable, storage, isHeaderFile);
        // Int and string constants have a separate lookup table. Their initializer
        // values should not also be installed as writable variable defaults.
        const QList<qint64> constInts = decl.isConst ? std::exchange(decl.defaultInt, {}) : QList<qint64>{};
        const QStringList constStrings = decl.isConst ? std::exchange(decl.defaultStr, {}) : QStringList{};
        const VariableTable::DeclStatus status = variables.addChecked(decl);
        // 只有获胜声明可以安装值和运行期分类；冲突来源不能污染已有声明。
        if (status != VariableTable::DeclStatus::Added) {
            // Skia ParseSharpLine warns whenever AddPrivateVariable fails, even
            // for identical declarations. The VARI/VARS caller ignores that result.
            report(DiagCode::kDeclError, QCoreApplication::translate("ParseDiagnostics",
                       "变量名 %1 已被使用").arg(decl.name));
            return {};
        }
        // 用户 `#DIM(S) CHARADATA`：登记为角色数据变量，供读写路径按
        // (角色号, 元素下标) 存取（否则元素互相覆盖，表现为「变量似乎不可变」）。
        if (decl.isCharaData && !decl.isReference && storage) {
            storage->registerCharaDataVariable(
                decl.name, decl.type == OperandType::Str, decl.dimension, decl.sourceScript);
        }
        if (!constInts.isEmpty()) variables.setConstArray(decl.name, constInts, decl.scopeKey);
        if (!constStrings.isEmpty()) {
            variables.setConstStrArray(decl.name, constStrings, decl.scopeKey);
            if (constStrings.size() == 1) variables.setConstStr(decl.name, constStrings.first(), decl.scopeKey);
        }
    } catch (const MissingDependency& dependency) {
        return dependency.name;
    } catch (const std::exception& e) {
        report(DiagCode::kDeclError, QCoreApplication::translate("ParseDiagnostics",
                   "#%1 声明错误：%2 (%3)").arg(directive, QString::fromUtf8(e.what()), rest));
    }
    return {};
}

static void reportMissingDependency(ParseDiagnostics& diagnostics, const ScriptPosition& position,
                                    const QString& name) {
    diagnostics.add(DiagSeverity::Warning, DiagCode::kDeclError,
                    position.filename, position.lineNumber, position.column, 0,
                    QCoreApplication::translate("ParseDiagnostics", "头文件声明依赖未解决：%1").arg(name),
                    {}, DiagEffect::AbortLoad);
}

void registerDeclarationText(VariableTable& variables, ParseDiagnostics& diagnostics,
                             VariableStorage* storage, const QString& rawLine,
                             const ScriptPosition& position, const QString& currentFunction,
                             const QString& scopeKey, bool isHeaderFile,
                             const QString& sourceScript, const ConstantTable* constantTable) {
    const QString dependency = tryRegisterDeclarationText(variables, diagnostics, storage, rawLine,
        position, currentFunction, scopeKey, isHeaderFile, sourceScript, constantTable);
    if (!dependency.isEmpty()) reportMissingDependency(diagnostics, position, dependency);
}

void registerHeaderDeclarations(VariableTable& variables, ParseDiagnostics& diagnostics,
                                VariableStorage* storage, const QList<const DeclarationSite*>& sites,
                                const ConstantTable* constantTable) {
    // HeaderFileLoader.cs::analyzeSharpDimLines: retain file/line order within
    // each round, dropping completed declarations (including permanent errors).
    struct Pending {
        const DeclarationSite* site;
        QString dependency;
    };
    QList<Pending> pending;
    pending.reserve(sites.size());
    for (const auto* site : sites) pending.append(Pending{site, {}});
    while (!pending.isEmpty()) {
        qsizetype remaining = 0;
        for (qsizetype i = 0; i < pending.size(); ++i) {
            const auto& site = *pending.at(i).site;
            Q_ASSERT(site.isHeaderFile && site.kind == DeclarationKind::SharpDirective);
            QString dependency = pending.at(i).dependency;
            // Do not reparse an expression while the same name is still absent.
            if (dependency.isEmpty() || isKnown(variables.typeOf(dependency, site.scopeKey))) {
                dependency = tryRegisterDeclarationText(variables, diagnostics, storage,
                    site.rawLine, site.position, site.function, site.scopeKey, true, site.scriptName,
                    constantTable);
            }
            if (!dependency.isEmpty()) pending[remaining++] = {&site, std::move(dependency)};
        }
        if (remaining == pending.size()) {
            for (const auto& entry : std::as_const(pending))
                reportMissingDependency(diagnostics, entry.site->position, entry.dependency);
            break;
        }
        pending.resize(remaining);
    }
}

QString declarationName(const QString& rawLine) {
    const auto token = tokenizeSharp(rawLine);
    if (!isDeclaration(token.keyword)) return {};
    QString rest = StrFormParser::stripComment(token.arguments.toString()).trimmed();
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

void selectExtensions(VariableTable& variables, ParseDiagnostics& diagnostics,
                      const QList<const Scan*>& scans) {
    const auto disableFor = [&](const QString& name, const DeclarationSite& site) {
        if (name.isEmpty()) return;
        const QString upper = name.toUpper();
        const auto statement = AstBuilder::extensionStatementGroup(upper);
        if (!statement || *statement == ExtensionGroup::Unspecified
            || variables.userNameConflict(upper, /*includeExtensions=*/false) != VariableTable::NameConflict::None)
            return;
        const auto disable = [&](ExtensionGroup group) {
            if (!variables.disableExtension(group)) return;
            const auto& pos = site.position;
            const QString message = QCoreApplication::translate("ParseDiagnostics",
                "变量名 %1 与 %2 扩展的命令 %3 冲突，已为本次装载停用 %2 扩展")
                .arg(name, QString::fromLatin1(extensionGroupName(group)), upper);
            diagnostics.addReportOnly(DiagSeverity::Info, DiagCode::kExtensionConflict,
                pos.filename, pos.lineNumber, pos.column, 0, message, site.rawLine);
            qInfo().noquote() << "[ext]" << pos.toString() << message;
        };
        disable(*statement);
        if (const auto* spec = findExtensionFunction(upper.toStdString()))
            disable(spec->extensionGroup);
    };
    for (const auto* scan : scans) {
        for (const auto& site : scan->declarations) {
            if (site.kind != DeclarationKind::SharpDirective) continue;
            const QString name = declarationName(site.rawLine);
            if (!AstBuilder::isExtensionStatement(name.toUpper())) continue;
            const auto token = tokenizeSharp(site.rawLine);
            const QString rest = StrFormParser::stripComment(token.arguments.toString()).trimmed();
            try {
                // Check the same declaration syntax as registration. Invalid
                // directives should still get their regular declaration error.
                const auto decl = UserDefinedVariableData::create(rest, token.type == OperandType::Str, true);
                disableFor(decl.name, site);
            } catch (const std::exception&) {
                // The declaration registration pass reports this error.
            }
        }
    }
    // VARI/VARS declarations only exist when the extension providing the
    // declaration instructions was selected by the sharp-directive scan.
    if (!variables.extensionSelection().enabled(ExtensionGroup::EE)) return;
    for (const auto* scan : scans) {
        for (const auto& site : scan->declarations) {
            if (site.kind != DeclarationKind::ScopedVariable || site.function.isEmpty()) continue;
            const QString text = AstBuilder::codeAfterMarkers(site.rawLine).trimmed().toString();
            const bool isStr = text.startsWith(QLatin1String("VARS"), Qt::CaseInsensitive);
            const auto spec = loadpass::parseScopedVarArguments(StrFormParser::stripComment(text.mid(4)), isStr);
            const auto group = AstBuilder::extensionStatementGroup(spec.name.toUpper());
            if (spec.error.isEmpty() && group && *group != ExtensionGroup::EE)
                disableFor(spec.name, site);
        }
    }
}

void registerDeclaration(VariableTable& variables, ParseDiagnostics& diagnostics,
                         VariableStorage* storage, const DeclarationSite& site,
                         const ConstantTable* constantTable) {
    if (site.kind == DeclarationKind::SharpDirective) {
        registerDeclarationText(variables, diagnostics, storage, site.rawLine, site.position,
                                site.function, site.scopeKey, site.isHeaderFile, site.scriptName, constantTable);
        return;
    }
    // No declarations can be reserved without a parent label. Leave the
    // diagnostic (including malformed arguments) to the AST install phase.
    if (site.function.isEmpty() || !variables.extensionSelection().enabled(ExtensionGroup::EE)) return;
    const QString text = AstBuilder::codeAfterMarkers(site.rawLine).trimmed().toString();
    const bool isStr = text.left(4).compare(QLatin1String("VARS"), Qt::CaseInsensitive) == 0;
    const auto spec = loadpass::parseScopedVarArguments(StrFormParser::stripComment(text.mid(4)), isStr);
    if (!spec.error.isEmpty()) return;
    // C# LogicalLineParser constructs VARI/VARS data directly;
    // only #DIM(S) calls Create -> CheckUserPrivateVarName. Do not route
    // statement declarations through registerDeclarationText's name checks.
    VariableDecl decl;
    decl.name = spec.name;
    decl.sourceScript = site.scriptName;
    decl.type = isStr ? OperandType::Str : OperandType::Int;
    decl.scope = VarScope::Local;
    decl.function = site.function;
    decl.scopeKey = site.scopeKey;
    decl.isPrivate = true;
    decl.isDynamic = true;
    decl.dimension = qMax(1, int(spec.lengths.size()));
    decl.lengths = spec.lengths.isEmpty() ? QList<int>{1} : spec.lengths;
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
    // Skia ParseSharpLine warns on unknown/empty sharp heads in ERB.
    // ErhLoader fails header loading for either case.
    for (const auto& invalid : scan.invalidSharpLines) {
        const auto& pos = invalid.position;
        const QString head = QStringLiteral("#") + invalid.directive;
        const QString message = invalid.directive.isEmpty()
            ? QCoreApplication::translate("ParseDiagnostics", "# 行缺少指令名")
            : QCoreApplication::translate("ParseDiagnostics", "未识别的变量声明指令 #%1")
                  .arg(invalid.directive);
        diagnostics.add(DiagSeverity::Warning, DiagCode::kSharpLine,
                        pos.filename, pos.lineNumber, pos.column, head.size(), message, head,
                        scan.isHeaderFile ? DiagEffect::AbortLoad : DiagEffect::ReportOnly);
    }
}

void registerScannedDeclarations(VariableTable& variables, ParseDiagnostics& diagnostics,
                                 VariableStorage* storage, const Scan& scan,
                                 const ConstantTable* constantTable) {
    if (scan.isHeaderFile) {
        QList<const DeclarationSite*> sites;
        sites.reserve(scan.declarations.size());
        for (const DeclarationSite& site : scan.declarations) sites.append(&site);
        registerHeaderDeclarations(variables, diagnostics, storage, sites, constantTable);
    } else {
        for (const DeclarationSite& site : scan.declarations)
            registerDeclaration(variables, diagnostics, storage, site, constantTable);
    }
    reportScanDiagnostics(diagnostics, scan);
}

}  // namespace declscan
