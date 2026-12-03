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
// ---------------------------------------------------------------------------
// fork_em.cpp —— EM 私家版的「变量名字符串化」与「追加関数」的实现。
//
// 覆盖（C# 注册见 Runtime/Script/Statements/Function/Creator.cs:218-244）：
//   · int GETVAR(str 变量名)                       —— 按名字读整数/常量变量
//   · str GETVARS(str 变量名)                      —— 按名字读字符串变量
//   · int SETVAR(str 变量名, <值>)                 —— 按名字写单个变量
//   · int EXISTVAR(str 名字[, int mode])           —— 变量位掩码 / 表达式探测
//   · int EXISTFILE(str 路径)                      —— 文件存在性（GetValidPath 语义）
//   · int ISDEFINED(str 宏名)                      —— `#DEFINE` 宏是否存在
//   · int REGEXPMATCH(str, str{, int}) / (str, str, ref int, ref str[])
//                                                   —— 正则匹配（返回匹配数）
//   · int HTML_STRINGLEN(str{, int})                 —— HTML 串的显示宽度/行宽
//   · str HTML_SUBSTRING(str, int)                 —— 按行宽切一行（写 RESULTS）
//   · int HTML_STRINGLINES(str, int)               —— 按行宽折行后的行数
//
// 这一族**不在核心表**（GameData/ast/function_types.h 只放 C# 原版方法）——
// 它们是 fork 扩展，实参形态/求值全部经 ExtensionRegistry::regExpr 登记，
// 需要的能力（解析变量名、变量存在性、写回变量、游戏目录、字体）由
// ExtensionContext 提供（见 extension_context.h 的分组说明）。
//
// 语义依据：emuera.em 的 Creator.Method.cs 与 UI/Game/HtmlManager.cs。
// HTML_STRINGLEN 的宽度与取整对照 emuera.sk 的同名实现，其他细节另见
// test/data/functions/{EXISTFILE,ISDEFINED,REGEXPMATCH,HTML_STRINGLEN,
// HTML_SUBSTRING,HTML_STRINGLINES}.md。路径规范化（`Utils.GetValidPath`）
// 与 LOADTEXT/SAVETEXT 共用一处实现：GameData/ast/text_path.h。
//
// 与 C# 的已知差异（都在**度量**这一层，语义/接口一致）：
//   · HTML_STRINGLEN 使用 Qt 字体度量像素；无 GUI 时回退到半角/全角列宽。
//   · HTML_SUBSTRING 按列宽折行，HTML_STRINGLINES 在列宽基础上计入粗体附加宽度。
//   · `<img>` / `<shape>` 的宽度在 C# 里来自图像本身；离线求值拿不到，按**零宽**
//     处理（只影响这两个标签参与的折行位置，不影响文本行数）。
// ---------------------------------------------------------------------------

#include "print_template.h"
#include <QFile>
#include <QFileInfo>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QRegularExpression>
#include <QStringList>
#include <optional>

#include "fork_extension.h"
#include "ExtensionApi/extension_api.h"
#include "fork_support.h"
#include "extension_context.h"
#include "extension_registry.h"
#include "expression_ast.h"
#include "array_operations.h"
#include "text_path.h"
#include "file_system_io.h"
#include "variable_storage.h"
#include "GameView/console_types.h"
#include <QCoreApplication>

namespace forkem {

namespace {

using namespace forksupport;

// ---------------------------------------------------------------------------
// HTML 实体还原（对齐 C# HtmlManager.Unescape:685）
//   · 具名：nbsp/amp/gt/lt/quot/apos；其余非 `#` 开头一律非法（C# 抛 CodeEE）
//   · 数字：`&#nn;`（10 进制）/ `&#xnn;`（16 进制），范围 0..0xFFFF
// C# 对非法实体抛 CodeEE（`&` 没有 ';'、`&;`、非法字符引用……）；这里返回原串并
// 留痕，让「HTML 串里的裸 &」不至于把脚本打断（同一容错口径见 fork_xml 的说明）。
// ---------------------------------------------------------------------------
QString htmlUnescape(const QString& input) {
    if (!input.contains(QLatin1Char('&'))) return input;
    QString out;
    out.reserve(input.size());
    int index = 0;
    while (index < input.size()) {
        const int found = input.indexOf(QLatin1Char('&'), index);
        if (found < 0) { out += input.mid(index); break; }
        if (found > index) out += input.mid(index, found - index);
        const int semi = input.indexOf(QLatin1Char(';'), found);
        if (semi <= found + 1) {           // `&;` / 未闭合：原样保留，跳过这个 '&'
            out += QLatin1Char('&');
            index = found + 1;
            continue;
        }
        const QString word = input.mid(found + 1, semi - found - 1);
        const QString lower = word.toLower();
        index = semi + 1;
        if (lower == QLatin1String("nbsp")) { out += QLatin1Char(' '); continue; }
        if (lower == QLatin1String("amp"))  { out += QLatin1Char('&'); continue; }
        if (lower == QLatin1String("gt"))   { out += QLatin1Char('>'); continue; }
        if (lower == QLatin1String("lt"))   { out += QLatin1Char('<'); continue; }
        if (lower == QLatin1String("quot")) { out += QLatin1Char('"'); continue; }
        if (lower == QLatin1String("apos")) { out += QLatin1Char('\''); continue; }
        if (!lower.startsWith(QLatin1Char('#'))) { out += QLatin1Char('&') + word + QLatin1Char(';'); continue; }
        QString digits = lower.mid(1);
        int base = 10;
        if (digits.startsWith(QLatin1Char('x'))) { base = 16; digits = digits.mid(1); }
        bool ok = false;
        const uint code = digits.toUInt(&ok, base);
        if (!ok || code > 0xFFFF) { out += QLatin1Char('&') + word + QLatin1Char(';'); continue; }
        out += QChar(static_cast<ushort>(code));
    }
    return out;
}

// ---------------------------------------------------------------------------
// HtmlManager.HtmlSubString 的最小实现（HTML_SUBSTRING/STRINGLINES 共用）
//
// 对齐要点（UI/Game/HtmlManager.cs:83）：
//   · 行宽单位是列；正文按字素累计，放不下就在该字素前断行；
//   · `<br>` 强制断行（该标签本身不留在本行、也不留给下一行 —— C# 用 `delbr` 跳过它）；
//   · `<b>/<i>/<s>` 等样式标签在行尾补闭合、在下一行开头补开始
//     （C# 用 beginStack/endStack 保存，其余标签只入栈不入样式栈）；
//   · 本行一个字符都放不下时返回 ["", 原串]（调用方据此停止，不会死循环）。
// ---------------------------------------------------------------------------
struct HtmlLine {
    QString line;    // 本行（已补上闭合标签）
    QString rest;    // 剩余（已补上开始标签）
};

// Keep regular text on the column grid. Add the measured bold advance
// difference in fractional columns, with a small allowance for equal-advance
// fonts and runs where font metrics are unavailable.
struct HtmlBoldWidth {
    static constexpr int unitsPerColumn = 64;
    static constexpr int fallback = unitsPerColumn / 8;
    std::optional<QFontMetricsF> normal;
    std::optional<QFontMetricsF> bold;
    int fontSize;

    HtmlBoldWidth(const QString& family, int size) : fontSize(size) {
        if (!qobject_cast<QGuiApplication*>(QCoreApplication::instance())) return;
        QFont font(family);
        font.setPixelSize(fontSize);
        normal.emplace(font);
        font.setBold(true);
        bold.emplace(font);
    }

    int extra(const QString& glyph) const {
        if (!bold) return fallback;
        const qreal delta = bold->horizontalAdvance(glyph) - normal->horizontalAdvance(glyph);
        return delta > 0 ? qMax(1, qRound(delta * (2 * unitsPerColumn) / fontSize)) : fallback;
    }
};

HtmlLine htmlSubString(const QString& input, int length, const HtmlBoldWidth* boldWidth = nullptr) {
    HtmlLine result;
    result.rest = input;
    if (input.isEmpty() || length <= 0) return result;

    const QString str = htmlUnescape(input);
    QTextBoundaryFinder boundary(QTextBoundaryFinder::Grapheme, str);
    QStringList openTags;      // 仍未闭合的标签（原样保存，含属性）
    QStringList openNames;     // 对应的标签名（判断 </x> 配对只需名字）
    const qint64 lineWidth = qint64(length) * HtmlBoldWidth::unitsPerColumn;
    qint64 remaining = lineWidth;
    int pos = 0;
    int consumedEnd = -1;      // 本行在 str 中的结束位置（不含）
    bool broke = false;
    bool brokeByChar = false;

    while (pos < str.size()) {
        if (str.at(pos) == QLatin1Char('<')) {
            const int close = str.indexOf(QLatin1Char('>'), pos);
            if (close < 0) { pos = str.size(); break; }          // 残缺标签：按文本吃到底
            if (close == pos + 1 || str.at(pos + 1) == QLatin1Char('/')) {
                // 闭合标签（或 `<>`）：弹出最近的同名开始标签（栈式配对）
                const int nameBegin = str.at(pos + 1) == QLatin1Char('/') ? pos + 2 : pos + 1;
                const QString name = str.mid(nameBegin, close - nameBegin).trimmed();
                for (int i = openNames.size() - 1; i >= 0; --i) {
                    if (openNames.at(i).compare(name, Qt::CaseInsensitive) == 0) {
                        openNames.removeAt(i);
                        openTags.removeAt(i);
                        break;
                    }
                }
                pos = close + 1;
                continue;
            }
            int space = str.indexOf(QLatin1Char(' '), pos);
            if (space < 0 || space > close) space = close;
            const QString tag = str.mid(pos + 1, space - pos - 1).toLower();
            if (tag == QLatin1String("br")) {                    // 强制断行：<br> 不留在任何一侧
                consumedEnd = pos;
                broke = true;
                pos = close + 1;
                break;
            }
            if (tag == QLatin1String("img") || tag == QLatin1String("shape")) {
                // C#：整块按图像宽度计入；离线取不到图像宽度 -> 零宽（见文件头说明）
                pos = close + 1;
                continue;
            }
            openTags.append(str.mid(pos, close - pos + 1));      // 含 < > 的标签原文
            openNames.append(tag);
            pos = close + 1;
            continue;
        }
        boundary.setPosition(pos);
        const auto end = boundary.toNextBoundary();
        const auto glyph = QStringView(str).sliced(pos, end - pos);
        qint64 width = qint64(ConsoleText::glyphColumns(glyph)) * HtmlBoldWidth::unitsPerColumn;
        if (boldWidth && width > 0 && width <= lineWidth && openNames.contains(QStringLiteral("b")))
            width = qMin(lineWidth, width + boldWidth->extra(glyph.toString()));
        if (width > remaining) {                                 // 放不下：本行在此结束
            consumedEnd = pos;
            broke = true;
            brokeByChar = true;
            break;
        }
        remaining -= width;
        pos = end;
    }
    if (!broke) consumedEnd = str.size();                        // 全部装进本行

    if (brokeByChar && consumedEnd == 0) {
        // 一个字符都放不下：C# 返回 ["", 原串]（调用方停止计数，避免死循环）
        return result;
    }
    result.line = str.left(consumedEnd);
    for (int i = openNames.size() - 1; i >= 0; --i)
        result.line += QStringLiteral("</") + openNames.at(i) + QLatin1Char('>');
    QString prefix;
    for (const QString& tag : openTags) prefix += tag;
    result.rest = prefix + str.mid(broke ? (brokeByChar ? consumedEnd : pos) : str.size());
    return result;
}

// emuera.sk HtmlLength sums the widths of the styled runs on the first
// display line. Its StringMeasure truncates each run's advance to pixels.
qint64 htmlFirstLinePixels(const QString& input, const QString& family, int fontSize) {
    using PartKind = PrintTemplatePart::Kind;
    const bool hasFonts = qobject_cast<QGuiApplication*>(QCoreApplication::instance());
    const PrintTemplate markup = PrintTemplateCompiler::parseRuntimeMarkup(input);
    struct FontStyle {
        QString family;
        bool bold = false;
        bool italic = false;
    };
    QList<FontStyle> styles{{family}};
    qint64 pixels = 0;
    qint64 columns = 0;
    for (const PrintTemplatePart& part : markup.parts) {
        if (part.kind == PartKind::Break) break;
        if (part.kind == PartKind::Style) {
            FontStyle style = styles.constLast();
            if (!part.style.fontName.isEmpty()) style.family = part.style.fontName;
            style.bold |= part.style.bold;
            style.italic |= part.style.italic;
            styles.append(style);
        } else if (part.kind == PartKind::EndStyle) {
            if (styles.size() > 1) styles.removeLast();
        } else if (part.kind == PartKind::Text) {
            const auto newline = part.text.indexOf(QLatin1Char('\n'));
            const QString text = part.text.left(newline < 0 ? part.text.size() : newline);
            if (hasFonts) {
                const FontStyle& style = styles.constLast();
                QFont font(style.family);
                font.setPixelSize(fontSize);
                font.setBold(style.bold);
                font.setItalic(style.italic);
                pixels += static_cast<qint64>(QFontMetricsF(font).horizontalAdvance(text));
            } else {
                columns += ConsoleText::columns(text);
            }
            if (newline >= 0) break;
        }
    }
    return hasFonts ? pixels : columns * fontSize / 2;
}

// ---------------------------------------------------------------------------
// 正则缓存（对齐 C# RegexFactory.GetRegex：同一 pattern 不重复编译）
// ---------------------------------------------------------------------------
QRegularExpression cachedRegex(const QString& pattern, bool& ok) {
    static QHash<QString, QRegularExpression> cache;
    const auto it = cache.constFind(pattern);
    if (it != cache.constEnd()) { ok = it.value().isValid(); return it.value(); }
    QRegularExpression re(pattern);
    // C#：RegexOptions 默认（大小写敏感、. 不匹配换行）；不做 Qt 的额外优化裁剪。
    if (cache.size() < 256) cache.insert(pattern, re);
    ok = re.isValid();
    return re;
}

} // namespace

// ---------------------------------------------------------------------------
// Legacy 注册入口。需要 AST/内部数组布局的变量操作和 REGEXPMATCH 直接登记在引擎扩展表。
// ---------------------------------------------------------------------------
namespace {

// GETVAR / GETVARS / SETVAR 的公共前置：名字文本 -> 变量节点。
// 对齐 C#（Creator.Method.cs:265/294/503）的三行 —— 运行期重新词法分析 +
// 归约，结果必须是**单个变量项**，否则 CodeEE（`"FOO + 1"` / `"FOO:1+1"` 都不算）。
// 解析服务由解析表提供（作用域 = 当前执行函数、不折叠 `#DIM CONST`）。
//
// **必须返回共享指针**：运行期解析出来的节点不属于任何已装载的行，调用方是它
// 唯一的所有者 —— 返回裸指针会在函数返回时把节点释放掉，随后求值就是对已析构
// 对象做虚调用（实测 "pure virtual method called" 崩溃，见 FL3.8 的 GETVAR）。
QSharedPointer<execution::Expr> resolveVariableReference(const ExtensionContext& sv,
                                                        const QString& name) {
    if (!sv.parseVariableReference) {
        throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "GETVAR/SETVAR 缺少变量名解析服务").toStdString());
    }
    const QSharedPointer<execution::Expr> node = sv.parseVariableReference(name);
    if (!node || node->kind() != NodeKind::Variable) {
        // C# CodeEE(trerror.IsNotVar)：`"{0}"が変数ではありません`
        throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "\"%1\"不是变量").arg(name).toStdString());
    }
    const QString variableName = static_cast<const execution::Variable&>(*node).name();
    if (sv.variableFlags && sv.variableFlags(variableName) == 0) {
        throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "未声明的变量名\"%1\"")
                                     .arg(variableName).toStdString());
    }
    return node;
}

// 该变量的属性位掩码；provider 缺失时返回 -1（「未知」—— 跳过存在性/类型检查，
// 只服务缺省装配的单元测试）。
//
// **必须传裸变量名**（`node->name()`，已剥掉下标）：C# 的 GetVariableToken 在
// 归约下标时是按 `key`/`subKey` 分开查的（`"COUNT:1"` -> key="COUNT"），
// 而字典键是裸名 —— 传整串会一律查不到（EXISTVAR 是**唯一**例外：
// 它把名字整串当键用，`EXISTVAR("COUNT:1")` 在 C# 里就是 0）。
int variableFlagsOf(const ExtensionContext& sv, const QString& name) {
    return sv.variableFlags ? sv.variableFlags(name) : -1;
}

// Built-in array shapes live in VariableConfig rather than the user declaration AST.
execution::Variable shapedArray(const ExtensionContext& ctx, const execution::Variable& var) {
    execution::Variable result(var);
    if (result.lengths.isEmpty() && ctx.storage)
        result.lengths = ctx.storage->arrayLengthsInCurrentFrame(var.name());
    return result;
}

} // namespace

void registerEmExtensions(ExtensionRegistry& ext, ExtensionContext& context)
{
    const ExtensionContext& ctx = context;

    // SK registers the command spelling separately. EM expressions return zero.
    ext.regExpr(QStringLiteral("BITMAP_CACHE_ENABLE"), OperandType::Int, 1, 1,
        [&ctx](const QList<QVariant>& args, const QList<const execution::Expr*>&, QVariant& out) {
            if (ctx.rendering.setBitmapCacheEnabled)
                ctx.rendering.setBitmapCacheEnabled(args.at(0).toLongLong() != 0);
            out = QVariant::fromValue<qint64>(0);
            return true;
        }, {"i", {}}, false, /*alongsideStatement=*/true);

    ext.regCompoundExpr({"VAR", "EXIST", ""}, OperandType::Int, 1, 2,
        [&ctx](const QList<QVariant>& args, const QList<const execution::Expr*>&, QVariant& out) {
            const QString text = stringText(args.at(0));
            if (args.value(1).toLongLong() != 0) {
                out = QVariant::fromValue<qint64>(ctx.canParseExpression && ctx.canParseExpression(text));
            } else {
                int flags = variableFlagsOf(ctx, text);
                if (flags > 0 && ctx.variableType && ctx.variableType(text) == OperandType::Float)
                    flags = (flags & ~1) | 32;
                out = QVariant::fromValue<qint64>(qMax(0, flags));
            }
            return true;
        }, {"si", {}});

    // ---- GETVAR / GETVARS（Creator.cs:237/238 / Creator.Method.cs:265/294）----
    //   int  GETVAR(str 变量名)  —— 必须解析成**变量项**、且是整数/常量变量
    //   str  GETVARS(str 变量名) —— 同上，字符串侧
    // 读值走 evaluateNode（求值器的变量读取路径已覆盖常数表、系统变量、
    // 角色变量、私有变量、形参别名）——「名字文本 -> 值」只剩解析与类型检查两件事。
    ext.regCompoundExpr({"VAR", "GET", ""}, OperandType::Int, 1, 1,
        [&ctx](const QList<QVariant>& a, const QList<const execution::Expr*>&, QVariant& out) {
            const ExtensionContext& sv = ctx;
            const QString name = stringText(a.value(0));
            const QSharedPointer<execution::Expr> ref = resolveVariableReference(sv, name);
            const int flags = variableFlagsOf(sv, static_cast<const execution::Variable*>(ref.data())->name());
            if (flags >= 0 && (flags & 1) == 0) {
                throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "\"%1\"不是整数型变量").arg(name).toStdString());
            }
            if (!sv.evaluateNode) { out = QVariant::fromValue<qint64>(0); return true; }
            out = QVariant::fromValue<qint64>(sv.evaluateNode(ref.data()).toLongLong());
            return true;
        });

    ext.regCompoundExpr({"VAR", "GET", "S"}, OperandType::Str, 1, 1,
        [&ctx](const QList<QVariant>& a, const QList<const execution::Expr*>&, QVariant& out) {
            const ExtensionContext& sv = ctx;
            const QString name = stringText(a.value(0));
            const QSharedPointer<execution::Expr> ref = resolveVariableReference(sv, name);
            const int flags = variableFlagsOf(sv, static_cast<const execution::Variable*>(ref.data())->name());
            if (flags >= 0 && (flags & 2) == 0) {
                throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "\"%1\"不是字符串型变量").arg(name).toStdString());
            }
            out = sv.evaluateNode ? sv.evaluateNode(ref.data()) : QVariant(QString());
            return true;
        });

    // ---- SETVAR（Creator.cs:239 / Creator.Method.cs:503）----
    //   写**单个**变量；常量与「不是变量」都报 IsNotVar。
    //   C# 的两条类型报错**与直觉相反**（Lang.cs:1144/1145 + Creator.Method.cs:526/532）：
    //     字符串变量被赋非字符串 -> IsNotInt（「…が整数型ではありません」）
    //     整数变量被赋字符串   -> IsNotStr（「…が文字列型ではありません」）
    //   这里如实照搬（见 test/data/functions/SETVAR.md 的备注）。
    ext.regCompoundExpr({"VAR", "SET", ""}, OperandType::Int, 2, 2,
        [&ctx](const QList<QVariant>& a, const QList<const execution::Expr*>&, QVariant& out) {
            const ExtensionContext& sv = ctx;
            const QString name = stringText(a.value(0));
            const QSharedPointer<execution::Expr> ref = resolveVariableReference(sv, name);
            const int flags = variableFlagsOf(sv, static_cast<const execution::Variable*>(ref.data())->name());
            if (flags >= 0 && (flags == 0 || (flags & 4) != 0)) {
                // 不存在 / 常量：C# 对两者都走 IsNotVar（`Identifier == null || IsConst`）
                throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "\"%1\"不是变量").arg(name).toStdString());
            }
            const bool valueIsStr = isStringValue(a.value(1));
            const bool targetIsStr = flags >= 0 ? (flags & 2) != 0
                                                : (ref->valueType() == OperandType::Str);
            if (targetIsStr != valueIsStr) {
                throw std::runtime_error(
                    (targetIsStr ? QStringLiteral("\"%1\"不是整数型变量")
                                 : QStringLiteral("\"%1\"不是字符串型变量")).arg(name).toStdString());
            }
            if (!sv.assignVariable || !sv.assignVariable(*ref, a.value(1))) {
                throw std::runtime_error(
                    QStringLiteral("SETVAR 无法写入 \"%1\"").arg(name).toStdString());
            }
            out = QVariant::fromValue<qint64>(1);
            return true;
        });

    // Creator.Method.cs:552: preserve the reference's asymmetric 2D/3D loops.
    ext.regExpr(QStringLiteral("VARSETEX"), OperandType::Int, 2, 5,
        [&ctx](const QList<QVariant>& a, const QList<const execution::Expr*>&, QVariant& out) {
            const auto ref = resolveVariableReference(ctx, stringText(a[0]));
            const auto var = shapedArray(ctx, static_cast<const execution::Variable&>(*ref));
            if (var.readOnly || variableFlagsOf(ctx, var.name()) == 0)
                throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "VARSETEX 目标不是可写变量").toStdString());
            if (var.isString() != isStringValue(a[1]))
                throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "VARSETEX 赋值类型不一致").toStdString());
            const int dims = var.lengths.size();
            const int start = a.size() >= 4 ? int(a[3].toLongLong()) : 0;
            // C# repeats IsArray2D in the third branch: 3D defaults to end=0.
            const int end = a.size() == 5 ? int(a[4].toLongLong())
                : (dims == 1 || dims == 2 ? var.lengths.last() : 0);
            const bool all = a.size() < 3 || a[2].toLongLong() != 0;
            QList<int> indices;
            for (const auto& index : var.indices())
                indices.append(int(ctx.evaluateNode(index.data()).toLongLong()));
            while (indices.size() < dims) indices.append(0);
            const auto put = [&](const QList<int>& ids) {
                for (int d = 0; d < ids.size(); ++d)
                    if (ids[d] < 0 || ids[d] >= var.lengths[d])
                        throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "VARSETEX 数组下标越界").toStdString());
                const auto target = eraarray::element(var, ids);
                if (!ctx.assignVariable || !ctx.assignVariable(target, a[1]))
                    throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "VARSETEX 无法写入变量").toStdString());
            };
            if (dims == 1) {
                for (int i = start; i < end; ++i) put({i});
            } else if (dims == 2) {
                const int begin = qMax(start, indices[1]);
                if (all && !var.isString()) {
                    for (int row = 0; row < var.lengths[0]; ++row)
                        for (int i = begin; i < end; ++i) put({row, i});
                } else {
                    for (int i = begin; i < end; ++i) put({indices[0], i});
                }
            } else if (dims == 3) {
                const int begin = qMax(start, indices[2]);
                if (all && !var.isString()) {
                    for (int row = 0; row < var.lengths[0]; ++row)
                        for (int col = 0; col < var.lengths[1]; ++col)
                            for (int i = begin; i < end; ++i) put({row, col, i});
                } else {
                    for (int i = begin; i < end; ++i) put({indices[1], indices[0], i});
                }
            }
            out = QVariant::fromValue<qint64>(1);
            return true;
        });

    // Creator.Method.cs:380: resolve every target name before applying the permutation.
    ext.regExpr(emuera::extension::CompoundHead{"MSORT", "ARRAY", "EX"}.spelling(), OperandType::Int, 2, 4,
        [&ctx](const QList<QVariant>& a, const QList<const execution::Expr*>& nodes, QVariant& out) {
            const qint64 length = a.size() < 4 ? -1 : a[3].toLongLong();
            if (length == 0) { out = QVariant::fromValue<qint64>(0); return true; }
            QSharedPointer<execution::Expr> owned;
            const auto* base = nodes.value(0) && nodes[0]->kind() == NodeKind::Variable
                ? static_cast<const execution::Variable*>(nodes[0]) : nullptr;
            if (!base) {
                owned = resolveVariableReference(ctx, stringText(a[0]));
                base = static_cast<const execution::Variable*>(owned.data());
            }
            const auto shapedBase = shapedArray(ctx, *base);
            base = &shapedBase;
            const auto* names = nodes.value(1) && nodes[1]->kind() == NodeKind::Variable
                ? static_cast<const execution::Variable*>(nodes[1]) : nullptr;
            if (!names || !names->isString())
                throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "ARRAYMSORTEX 第二参数需要字符串一维数组").toStdString());
            const auto shapedNames = shapedArray(ctx, *names);
            names = &shapedNames;
            if (names->lengths.size() != 1)
                throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "ARRAYMSORTEX 第二参数需要字符串一维数组").toStdString());
            eraarray::requireArray(*base, true);
            // A missing string key aborts before even parsing the target names.
            if (base->isString() && length == -1) {
                for (int i = 0; i < base->lengths.first(); ++i) {
                    const auto key = eraarray::element(*base, {i});
                    if (stringText(ctx.evaluateNode(&key)).isEmpty()) {
                        out = QVariant::fromValue<qint64>(0);
                        return true;
                    }
                }
            }
            QList<execution::Variable> targets;
            for (int i = 0; i < names->lengths.first(); ++i) {
                const auto item = eraarray::element(*names, {i});
                const QString name = stringText(ctx.evaluateNode(&item));
                if (name.isEmpty()) break;
                const auto ref = resolveVariableReference(ctx, name);
                const auto target = shapedArray(ctx, static_cast<const execution::Variable&>(*ref));
                eraarray::requireArray(target);
                targets.append(target);
            }
            out = QVariant::fromValue<qint64>(eraarray::multiSort(*base, targets,
                a.size() < 3 || !a[2].isValid() || a[2].toLongLong() != 0, length, true,
                [&](const execution::Variable& var) { return ctx.evaluateNode(&var); },
                [&](const execution::Variable& var, const QVariant& value) {
                    if (!ctx.assignVariable || !ctx.assignVariable(var, value))
                        throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "ARRAYMSORTEX 无法写入数组").toStdString());
                }));
            return true;
        });

    // ---- REGEXPMATCH（Creator.cs:244 / Creator.Method.cs:689）----
    // 形式 1：REGEXPMATCH(str, pattern{, int 输出到 RESULTS})      —— 2~3 参
    // 形式 2：REGEXPMATCH(str, pattern, int 分组数变量, str 数组)  —— 恰好 4 参
    ext.regCompoundExpr({"MATCH", "REGEXP", ""}, OperandType::Int, 2, 4,
        [&ctx](const QList<QVariant>& a, const QList<const execution::Expr*>& nodes, QVariant& out) {
            const execution::Variable* groupOutput = nullptr;
            const execution::Variable* arrayOutput = nullptr;
            if (a.size() == 4) {
                groupOutput = nodes.size() >= 3 ? dynamic_cast<const execution::Variable*>(nodes[2]) : nullptr;
                arrayOutput = nodes.size() >= 4 ? dynamic_cast<const execution::Variable*>(nodes[3]) : nullptr;
                // Normal script calls validate these references after declaration binding.
                if (!groupOutput || groupOutput->readOnly || groupOutput->valueType() != OperandType::Int)
                    throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "REGEXPMATCH 第 3 个实参必须是变量（可写整数）").toStdString());
                if (!arrayOutput || arrayOutput->readOnly || arrayOutput->valueType() != OperandType::Str
                    || (arrayOutput->dimension >= 0 && arrayOutput->dimension != 1))
                    throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "REGEXPMATCH 第 4 个实参必须是变量（可写一维字符串数组）").toStdString());
            }

            const QString subject = stringText(a.value(0));
            bool ok = false;
            const QRegularExpression re = cachedRegex(stringText(a.value(1)), ok);
            if (!ok) {
                throw std::runtime_error(
                    QStringLiteral("REGEXPMATCH 函数: 第 2 个实参不是合法的正则表达式: %1")
                        .arg(re.errorString()).toStdString());
            }
            qint64 count = 0;
            auto matches = re.globalMatch(subject);
            while (matches.hasNext()) { matches.next(); ++count; }

            VariableStorage* st = ctx.storage;
            if (st && (groupOutput || (a.size() == 3 && a.value(2).toLongLong() != 0))) {
                const int groupCount = re.captureCount() + 1;
                if (groupOutput) {
                    if (!ctx.assignVariable || !ctx.assignVariable(*groupOutput, QVariant::fromValue<qint64>(groupCount)))
                        throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "REGEXPMATCH 无法写入分组数变量").toStdString());
                } else {
                    st->setSystemVariable(QStringLiteral("RESULT"), 1, groupCount);
                }
                if (count > 0) {
                    // C# Identifier.GetArray() does not select a character or evaluate indices.
                    if (arrayOutput && arrayOutput->characterData)
                        throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "角色变量\"%1\"被当作非角色变量调用")
                            .arg(arrayOutput->name()).toStdString());
                    const QString name = arrayOutput ? arrayOutput->name() : QStringLiteral("RESULTS");
                    const auto scope = currentFrameScope(st);
                    const int capacity = st->arraySize(name, scope);
                    // .NET numbers unnamed captures first, then named captures. Qt numbers
                    // both in pattern order. Use Qt's parsed name table to reorder the slots.
                    const QStringList names = re.namedCaptureGroups();
                    QList<int> order;
                    order.reserve(groupCount);
                    for (int g = 0; g < groupCount; ++g)
                        if (names.value(g).isEmpty()) order.append(g);
                    for (int g = 1; g < groupCount; ++g)
                        if (!names.value(g).isEmpty()) order.append(g);

                    int index = 0;
                    matches = re.globalMatch(subject);
                    while (index < capacity && matches.hasNext()) {
                        const auto match = matches.next();
                        for (int group : order) {
                            if (index == capacity) break;
                            const auto slot = arrayOutput ? st->resolveCell(*arrayOutput, {index}, scope, OperandType::Str)
                                                          : st->resolveCell(name, {index}, scope, OperandType::Str);
                            st->writeString(slot, FlatStringValue(match.captured(group)));
                            ++index;
                        }
                    }
                }
            }
            out = QVariant::fromValue(count);
            return true;
        }, {"ssi", "sswS"});

}


void registerBasicForkExtensions(emuera::extension::Registrar& registrar)
{
    using emuera::extension::ValueType;
    registrar.registerCompoundExpression({"FILE", "EXIST", ""}, ValueType::Int, 1, 1,
        [](const emuera::extension::Call& call, emuera::extension::Runtime& runtime, QVariant& out) {
            const QString path = call.arguments.at(0).value.toString();
            const QString resolved = runtime.resolveScriptPath ? runtime.resolveScriptPath(path) : QString();
            out = QVariant::fromValue<qint64>(!resolved.isEmpty() && QFileInfo(resolved).isFile() ? 1 : 0);
            return true;
        });
    registrar.registerExpression(QStringLiteral("ISDEFINED"), ValueType::Int, 1, 1,
        [](const emuera::extension::Call& call, emuera::extension::Runtime& runtime, QVariant& out) {
            const QString wanted = call.arguments.at(0).value.toString();
            qint64 found = 0;
            if (runtime.macroNames) {
                for (const QString& name : runtime.macroNames()) {
                    if (name.compare(wanted, Qt::CaseInsensitive) == 0) { found = 1; break; }
                }
            }
            out = QVariant::fromValue<qint64>(found);
            return true;
        });
    registrar.registerCompoundExpression({"STRINGLEN", "HTML_", ""}, ValueType::Int, 1, 2,
        [](const emuera::extension::Call& call, emuera::extension::Runtime& runtime, QVariant& out) {
            const int fontSize = qMax(1, runtime.fontSize ? runtime.fontSize() : 14);
            const QString family = runtime.consoleFontName ? runtime.consoleFontName() : QString();
            const qint64 pixels = htmlFirstLinePixels(call.arguments.at(0).value.toString(), family, fontSize);
            const qint64 mode = call.arguments.size() > 1 ? call.arguments.at(1).value.toLongLong() : 0;
            // Round the whole first line up in half-width units, including odd font sizes.
            out = QVariant::fromValue<qint64>(mode == 0 ? (2 * pixels + fontSize - 1) / fontSize : pixels);
            return true;
        }, {QStringLiteral("si"), {}});
    registrar.registerCompoundExpression({"SUBSTRING", "HTML_", ""}, ValueType::Str, 2, 2,
        [](const emuera::extension::Call& call, emuera::extension::Runtime& runtime, QVariant& out) {
            const HtmlLine parts = htmlSubString(call.arguments.at(0).value.toString(),
                                                  static_cast<int>(call.arguments.at(1).value.toLongLong()));
            const int capacity = runtime.variables.arrayCapacity
                ? runtime.variables.arrayCapacity(QStringLiteral("RESULTS")) : 0;
            if (capacity <= 0 || capacity >= 1) {
                if (runtime.variables.writeString) runtime.variables.writeString(QStringLiteral("RESULTS"), 0, parts.line);
            }
            if (capacity <= 0 || capacity >= 2) {
                if (runtime.variables.writeString) runtime.variables.writeString(QStringLiteral("RESULTS"), 1, parts.rest);
            }
            out = parts.line;
            return true;
        });
    registrar.registerCompoundExpression({"STRINGLINES", "HTML_", ""}, ValueType::Int, 2, 2,
        [](const emuera::extension::Call& call, emuera::extension::Runtime& runtime, QVariant& out) {
            QString remaining = call.arguments.at(0).value.toString();
            if (remaining.isEmpty()) { out = QVariant::fromValue<qint64>(0); return true; }
            const int length = static_cast<int>(call.arguments.at(1).value.toLongLong());
            std::optional<HtmlBoldWidth> boldWidth;
            if (remaining.contains(QLatin1String("<b"), Qt::CaseInsensitive)) {
                const int size = qMax(1, runtime.fontSize ? runtime.fontSize() : 14);
                boldWidth.emplace(runtime.consoleFontName ? runtime.consoleFontName() : QString(), size);
            }
            qint64 lines = 0;
            while (!remaining.isEmpty()) {
                const HtmlLine parts = htmlSubString(remaining, length, boldWidth ? &*boldWidth : nullptr);
                if (parts.rest == remaining) break;
                remaining = parts.rest;
                ++lines;
                if (lines > 1000000) break;
            }
            out = QVariant::fromValue<qint64>(lines);
            return true;
        });
}

} // namespace forkem
