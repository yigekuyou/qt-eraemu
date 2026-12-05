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
#include "strform_parser.h"
#include "string_literal.h"

#include <QScopedValueRollback>

namespace {

QString tripleSymbolVariable(QChar ch) {
    switch (ch.unicode()) {
    case '*': return QStringLiteral("NAME:TARGET");
    case '+': return QStringLiteral("CALLNAME:MASTER");
    case '=': return QStringLiteral("CALLNAME:PLAYER");
    case '/': return QStringLiteral("NAME:ASSI");
    case '$': return QStringLiteral("CALLNAME:TARGET");
    default: return {};
    }
}

bool isYenAt(const QString& text, int i) {
    return i + 1 < text.size() && text[i] == '\\' && text[i + 1] == '@';
}

// FORM text has escapes and interpolation spans. Only the caller's own
// delimiter can end it. Quotes and parentheses in branch text are literal.
int formEnd(const QString& text, int from, QChar delimiter, bool yenAtEnds) {
    for (int i = from; i < text.size(); ++i) {
        const QChar ch = text[i];
        if (ch == delimiter || (yenAtEnds && isYenAt(text, i))) return i;
        if (isYenAt(text, i)) {
            const auto span = StrFormParser::scanYenAt(text, i + 2);
            if (span.close < 0) return -1;
            i = span.close + 1;
        } else if (ch == '\\') {
            ++i;
        } else if (ch == '%' || ch == '{') {
            const int close = StrFormParser::interpolationEnd(text, i);
            if (close >= 0) i = close;
            else if (ch != '%' || i + 1 >= text.size() || text[i + 1] != '=') return -1;
        }
    }
    return -1;
}

} // namespace

StrFormParser::YenAtSpan StrFormParser::scanYenAt(const QString& text, int begin) {
    YenAtSpan span;
    // The condition is an expression: '%' is modulo here.
    span.question = findTopLevel(text, '?', begin, -1);
    if (span.question < 0) return span;
    const int leftEnd = formEnd(text, span.question + 1, '#', true);
    if (leftEnd < 0) return span;
    if (text[leftEnd] == '#') {
        span.sharp = leftEnd;
        span.close = formEnd(text, leftEnd + 1, QChar(), true);
    } else {
        span.close = leftEnd;
    }
    return span;
}

int StrFormParser::expressionSpanEnd(const QString& text, int start, bool* closed) {
    if (closed) *closed = false;
    if (start >= text.size()) return start;
    const QChar ch = text[start];
    const bool yenAt = isYenAt(text, start);
    const bool form = ch == '@' && start + 1 < text.size() && text[start + 1] == '"';
    if (yenAt || form) {
        // Span discovery can recurse before the expression parser's depth guard.
        static thread_local int depth = 0;
        if (depth >= 128) return text.size();
        const QScopedValueRollback nesting(depth, depth + 1);
        if (form) {
            const int end = formEnd(text, start + 2, '"', false);
            if (closed) *closed = end >= 0;
            return end < 0 ? text.size() : end + 1;
        }
        const auto span = scanYenAt(text, start + 2);
        if (closed) *closed = span.close >= 0;
        return span.close < 0 ? text.size() : span.close + 2;
    }
    if (ch != '"' && ch != '\'') return start;
    for (int i = start + 1; i < text.size(); ++i) {
        if (text[i] == ch) {
            if (closed) *closed = true;
            return i + 1;
        }
        if (text[i] == '\\') ++i;
    }
    return text.size();
}

QString StrFormParser::stripComment(const QString& text) {
    for (int i = 0; i < text.size(); ++i) {
        if (text[i] == ';') return text.left(i);
        if (text[i] == '\'' && i + 1 < text.size() && text[i + 1] == '=') continue;
        bool closed = false;
        const int after = expressionSpanEnd(text, i, &closed);
        if (after > i && (closed || !isYenAt(text, i))) i = after - 1;
    }
    return text;
}

int StrFormParser::interpolationEnd(const QString& text, int start) {
    return findTopLevel(text, text[start] == '%' ? QChar('%') : QChar('}'), start + 1, -1);
}

bool StrFormParser::hasForm(const QString& text) {
    if (text.contains(QLatin1String("\\@"))) return true;
    if (text.contains(QLatin1Char('{')) && text.contains(QLatin1Char('}'))) return true;
    // %...% 形式：结束的 % 位于顶层（括号外）即可 —— 对齐 C# AnalyseFormattedString，
    // 引号在格式串里**不是**特殊字符（`"a%X%b"` 里的 %X% 照样展开）
    const int first = text.indexOf(QLatin1Char('%'));
    return first >= 0 && findPercentEnd(text, first + 1) > 0;
}

bool StrFormParser::isPlainText(QStringView text) {
    for (qsizetype i = 0; i < text.size(); ++i) {
        const QChar ch = text.at(i);
        if (ch.isNull() || ch == u'{' || ch == u'%' || ch == u'\\') return false;
        if (i + 2 < text.size()
            && text.at(i + 1) == ch && text.at(i + 2) == ch
            && !tripleSymbolVariable(ch).isEmpty()) return false;
    }
    return true;
}

// `%expr%` 的右端 `%`：跳过表达式中的括号、字符串和 FORM 跨度
// （C# 用 LexEndWith.Percent 单独做词法，引号只在表达式内部有含义）
//
// [qdbug] 修复（eraTW 实测差距）：此前不知道 \@...\@（条件三元）跨度，
// `%\@ cond ? A # %ARGS% \@%` 的内层 %ARGS% 的 % 被当成顶层结束符，
// 三元的右分支被截断、变量名落成字面文本 —— MOBGIRL_GENERATOR.ERB:145
// `ARGS = %\@ ARGS == "販売員" ? 因幡 # %ARGS% \@%` 被求值成 "ARGS"
// 并写进 ARGS:0，下一行 `CSTR:ARG:路人子種族 = %ARGS%` 再读出毒化值，
// 路人子素質栏显示「種族：[…][ARGS]」。对齐 C# LexicalAnalyzer：
// AnalyseFormattedString 的 \@ 跨度先于 % 词法，右分支完整保留。
int StrFormParser::findPercentEnd(const QString& text, int from) {
    return findTopLevel(text, '%', from, -1);
}

namespace {

// `%=` is commonly used in explanatory text.  It is not a FORM opening
// delimiter unless a matching percent exists later in the same text.
bool isUnclosedModuloText(const QString& text, int percent) {
    return percent + 1 < text.size()
        && text.at(percent + 1) == QLatin1Char('=')
        && StrFormParser::findPercentEnd(text, percent + 1) < 0;
}

} // namespace

int StrFormParser::findTopLevel(const QString& text, QChar c, int from, int end) {
    if (end < 0 || end > text.length()) end = text.length();
    int depth = 0;
    for (int i = from; i < end; ++i) {
        const QChar ch = text.at(i);
        const int span = expressionSpanEnd(text, i);
        if (span > i) { i = span - 1; continue; }
        if (depth == 0 && ch == c) return i;
        if (ch == '(' || ch == '{' || ch == '[') { ++depth; continue; }
        if (ch == ')' || ch == '}' || ch == ']') { if (depth > 0) --depth; }
    }
    return -1;
}

namespace {

// 文本片段收集（供 parse / parseYenAt 复用）
struct PartBuilder {
    QList<StrFormPart> parts;
    QString pending;

    void flush() {
        if (!pending.isEmpty()) {
            parts.append(StrFormPart::makeText(pending));
            pending.clear();
        }
    }
    void addExpr(QSharedPointer<ExpressionNode> e) {
        flush();
        if (!e) return;
        parts.append(StrFormPart::makeExpr(e));
    }
    void trimStart() {
        while (!pending.isEmpty() && (pending.at(0) == QLatin1Char(' ') || pending.at(0) == QLatin1Char('\t'))) {
            pending.remove(0, 1);
        }
    }
    void trimEnd() {
        while (!pending.isEmpty()
               && (pending.at(pending.size() - 1) == QLatin1Char(' ')
                   || pending.at(pending.size() - 1) == QLatin1Char('\t'))) {
            pending.chop(1);
        }
    }
};

} // namespace

QSharedPointer<ExpressionNode> StrFormParser::parseYenAt(const QString& inner,
                                                         const ExprResolver& resolve, bool ignoreTripleSymbols, QString* error) {
    const auto span = scanYenAt(inner, 0);
    const int q = span.question;
    if (q < 0) return nullptr;
    const int h = span.sharp;

    const QString condText = inner.left(q).trimmed();
    QString leftText = (h >= 0) ? inner.mid(q + 1, h - q - 1) : inner.mid(q + 1);
    QString rightText = (h >= 0) ? inner.mid(h + 1) : QString();

    // C# AnalyseFormattedString(trim:true)：左侧 TrimStart、右侧 TrimEnd
    // C# trims only ASCII space/tab, preserving full-width layout spaces.
    const auto trimBranch = [](QString text) {
        int begin = 0, end = text.size();
        while (begin < end && (text[begin] == ' ' || text[begin] == '\t')) ++begin;
        while (end > begin && (text[end - 1] == ' ' || text[end - 1] == '\t')) --end;
        return text.mid(begin, end - begin);
    };
    leftText = trimBranch(leftText);
    rightText = trimBranch(rightText);

    QSharedPointer<ExpressionNode> cond = resolve ? resolve(condText) : nullptr;
    if (!cond || (isKnown(cond->valueType()) && cond->valueType() != OperandType::Int)) return nullptr;

    // 空分支也要是「空字符串」而不是 nullptr（求值器会直接解引用分支）
    const auto branch = [&resolve, ignoreTripleSymbols, error](const QString& t) -> QSharedPointer<ExpressionNode> {
        if (t.isEmpty()) {
            QList<StrFormPart> parts;
            parts.append(StrFormPart::makeText(QString()));
            return QSharedPointer<StrFormNode>::create(parts);
        }
        return QSharedPointer<ExpressionNode>(parse(t, resolve, ignoreTripleSymbols, error));
    };
    QSharedPointer<ExpressionNode> left = branch(leftText);
    QSharedPointer<ExpressionNode> right = branch(rightText);

    if (!left || !right) return nullptr;
    auto node = QSharedPointer<IfNode>::create(cond, left, right);
    node->missingFormElse = h < 0;
    return node;
}

QSharedPointer<StrFormNode> StrFormParser::parse(const QString& text, const ExprResolver& resolve, bool ignoreTripleSymbols, QString* error) {
    PartBuilder b;
    const int n = text.length();

    const auto addExpr = [&](const QString& inner, OperandType type) -> bool {
        const int comma = findTopLevel(inner, ',', 0, -1);
        const QString value = comma < 0 ? inner : inner.left(comma);
        auto expr = resolve ? resolve(value.trimmed()) : nullptr;
        if (!expr) return false;
        // Keep existing Int/Str interpolation compatibility. SK also permits
        // Float in braces, with integer widths for both numeric types.
        const OperandType vt = expr->valueType();
        if (isKnown(vt) && vt != OperandType::Int && vt != OperandType::Str
            && !(type == OperandType::Int && vt == OperandType::Float)) return false;
        b.addExpr(expr);
        // Fetch the final display type from the expression after binding.
        b.parts.last().expectedType = OperandType::Unknown;
        if (comma >= 0) {
            const int second = findTopLevel(inner, ',', comma + 1, -1);
            const QString width = second < 0 ? inner.mid(comma + 1) : inner.mid(comma + 1, second-comma-1);
            if (second >= 0 || !width.trimmed().isEmpty()) {
                auto w = resolve ? resolve(width.trimmed()) : nullptr;
                if (!w || w->valueType() != OperandType::Int) return false;
                b.parts.last().width = w;
            }
            if (second >= 0) {
                const QString align = inner.mid(second+1).trimmed();
                if (!align.isEmpty() && align.compare("LEFT", Qt::CaseInsensitive) != 0
                    && align.compare("RIGHT", Qt::CaseInsensitive) != 0) return false;
                b.parts.last().leftAlign = align.compare("LEFT", Qt::CaseInsensitive) == 0;
            }
        }
        return true;
    };

    for (int i = 0; i < n; ++i) {
        const QChar ch = text.at(i);

        if (!ignoreTripleSymbols && i+2 < n && text[i+1] == ch && text[i+2] == ch) {
            const QString expression = tripleSymbolVariable(ch);
            if (!expression.isEmpty()) {
                auto node = resolve ? resolve(expression) : nullptr;
                if (!node || node->valueType() != OperandType::Str) return nullptr;
                b.addExpr(node);
                i += 2;
                continue;
            }
        }

        // \@ cond ? A # B \@ —— 条件三元（对齐 C# AnalyseYenAt）
        if (ch == QLatin1Char('\\') && i + 1 < n && text.at(i + 1) == QLatin1Char('@')) {
            const auto span = scanYenAt(text, i + 2);
            const int end = span.close;
            if (end < 0) return nullptr;
            auto conditional = parseYenAt(text.mid(i + 2, end - i - 2), resolve, ignoreTripleSymbols, error);
            if (!conditional) return nullptr;
            b.addExpr(conditional);
            i = end + 1;
            continue;
        }

        if (ch == QLatin1Char('{')) {
            const int j = interpolationEnd(text, i);
            if (j < 0 || j >= n) return nullptr;   // 未闭合 -> 普通文本
            // An interpolation must be an expression at its lexical position. Do
            // not let the leading STRFORM(...) parentheses hide this brace from
            // findTopLevel: `{123,5,RIGHT}` carries width/alignment metadata.
            if (!addExpr(text.mid(i + 1, j - i - 1), OperandType::Int)) return nullptr;
            i = j;
            continue;
        }

        if (ch == QLatin1Char('%')) {
            // `%=` without a matching delimiter is literal modulo-assignment
            // text.  A paired `%...%` remains a normal string interpolation.
            if (isUnclosedModuloText(text, i)) {
                b.pending += ch;
                continue;
            }

            const int end = interpolationEnd(text, i);
            if (end < 0) return nullptr;  // Other unclosed '%' remains an error.
            if (!addExpr(text.mid(i + 1, end - i - 1), OperandType::Str)) return nullptr;
            i = end;
            continue;
        }

        // 转义（对齐 C# AnalyseFormattedString 的 `\` 分支）：
        //   \s -> 半角空格   \S -> 全角空格   \t -> TAB   \n -> 换行
        //   \@ -> 条件式（上面已处理）        其它 -> 直接取该字符
        if (ch == QLatin1Char('\\') && i + 1 < n) {
            QString decoded;
            if (!decodeStringLiteral(QStringView(text).mid(i, 2), decoded)) return nullptr;
            b.pending += decoded;
            ++i;
            continue;
        }

        // 引号在格式串里**只是普通字符**（C# 仅在 @"…" 上下文才把 " 当终止符）；
        // 所以 `PRINTFORML "分数={S}"` 的 {} 照样展开，引号也照样输出。
        if (ch == '\\') {
            if (error) *error = QStringLiteral("字符逃逸缺失");
            return nullptr;
        }
        b.pending += ch;
    }

    if (!b.pending.isEmpty()) {
        b.parts.append(StrFormPart::makeText(b.pending));
    }
    if (b.parts.isEmpty()) {
        b.parts.append(StrFormPart::makeText(QString()));
    }

    return QSharedPointer<StrFormNode>::create(b.parts);
}
