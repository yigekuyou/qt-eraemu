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
#include "ast_builder.h"
#include <QCoreApplication>
#include <QDebug>
#include <unordered_map>
#include "strform_parser.h"
#include "string_literal.h"
#include "print_template.h"
#include "argument_parser.h"
#include "parse_diagnostic.h"
#include "function_types.h"   // isBuiltinFunction（函数语句的定性）

namespace {

// 剥离行尾 ';' 注释（Emuera 注释语义），尊重引号
// 构建完成后做「语句参数类型化 + 解析期校验」
LogicalLine finalized(LogicalLine line, ParseDiagnostics* diagnostics) {
    line.runnerInstruction = classifyRunnerInstruction(line.functionName, line.instructionToken);
    // Every literal string parameter has a load-time LiteralNode as well.
    for (Operand& operand : line.arguments) {
        // Only unresolved source is lexed here; decoded literals and FORM ASTs
        // must never be reinterpreted as expression source.
        if (!operand.ast && !operand.isString && operand.raw.endsWith(QLatin1Char('\\'))) {
            ExpressionLexer lexer;
            for (const auto& token : lexer.tokenize(operand.raw)) {
                if (token.type() == TokenType::UNKNOWN && token.value() == QStringLiteral("字符逃逸缺失")) {
                    line.isError = true;
                    line.mutableErrMes() = token.value();
                }
            }
        }
        if (operand.isString && !operand.ast)
            operand.ast = QSharedPointer<LiteralNode>::create(operand.raw);
    }
    ArgumentParser::build(line);
    if (line.isError && line.errMes() == QStringLiteral("字符逃逸缺失")) {
        line.argument.typeOk = false;
        line.argument.typeError = line.errMes();
        if (diagnostics)
            diagnostics->addRejectLine(DiagSeverity::Error, DiagCode::kArgCheck,
                line.position.filename, line.position.lineNumber, line.position.column, 0, line.errMes());
    }
    // 构建期未定型的表达式（解析失败或类型未知）：标记为待收尾补齐。
    // 构建期已定型的行不再进入收尾重解析（"收尾只扫描未定义"）。
    for (const Operand& operand : line.arguments) {
        if (!operand.ast || (operand.ast && operand.ast->valueType() == OperandType::Unknown))
            line.needsCompletion = true;
    }
    if (line.condition && line.condition->valueType() == OperandType::Unknown)
        line.needsCompletion = true;
    return line;
}

// 整段文本是否为**单个**字符串字面量（首引号与其配对闭引号恰为行尾）。
// 仅查首尾字符会把表达式 `"AB"+"CD"` 误判成整段字符串 —— 必须扫描配对。
bool wholeQuoted(const QString& t) {
    if (t.size() < 2 || !t.startsWith(QLatin1Char('"'))) return false;
    bool escaped = false;
    for (int j = 1; j < t.size(); ++j) {
        const QChar c = t.at(j);
        if (escaped) { escaped = false; continue; }
        if (c == QLatin1Char('\\')) { escaped = true; continue; }
        if (c == QLatin1Char('"')) return j == t.size() - 1;
    }
    return false;
}

// FORM 字面量/条件 FORM 在装载期必须走 StrFormParser，不能送进普通表达式
// parser。CALL 的字符串参数尤其常见：`CALL F, @"文本/\\@A ? 男 # 女\\@"`。
bool isFormArgument(const QString& text) {
    const QString t = text.trimmed();
    // Only language FORM terms, not percent operators or text inside plain quotes.
    return t.startsWith(QLatin1String("@\"")) || t.startsWith(QLatin1String("\\@"));
}

void parseFormOperand(Operand& operand, const QString& text, const AstResolver& resolve) {
    operand.raw = text;
    // Use the expression frontend to remove FORM delimiters and preserve composite
    // string expressions. Its FORM provider splits content into StrFormPart nodes.
    if (resolve) operand.ast = resolve(text);
}

// Quoted operands carry runtime values in both raw and the literal AST.
// FORM/text branches retain their source and never enter this function.
void parseQuotedOperand(Operand& operand, const QString& text) {
    operand.isString = true;
    decodeStringLiteral(QStringView(text).mid(1, text.length() - 2), operand.raw);
    operand.ast = QSharedPointer<LiteralNode>::create(operand.raw);
}

bool isOperatorStart(QChar c) {
    static const QString ops = QStringLiteral("+-*/%=!<>&|^~?#");
    return ops.contains(c);
}

bool isSymbolChar(QChar c) {
    static const QString syms = QStringLiteral("()[],:;");
    return syms.contains(c);
}

// 顶层逗号切分（跳过引号 / 括号嵌套）——用于形参列表
QStringList splitTopLevelComma(const QString& text) {
    QStringList out;
    int begin = 0;
    while (begin < text.size()) {
        const int end = StrFormParser::findTopLevel(text, ',', begin, -1);
        if (end < 0) { out << text.mid(begin).trimmed(); break; }
        out << text.mid(begin, end - begin).trimmed();
        begin = end + 1;
    }
    return out;
}

// SP_CALLCSHARP reads a literal target up to the first unescaped delimiter.
QString parseCallSharpOperands(LogicalLine& line, const QString& text, const AstResolver& resolve) {
    int nameEnd = 0;
    while (nameEnd < text.size()) {
        const QChar c = text.at(nameEnd);
        if (c == ',' || c == '(' || c == '[' || c == ';') break;
        if (c == '\\' && nameEnd + 1 < text.size()) ++nameEnd;
        ++nameEnd;
    }
    Operand target;
    if (!decodeStringLiteral(QStringView(text).left(nameEnd), target.raw))
        return QStringLiteral("CALLSHARP method name ends with an incomplete escape");
    target.raw = target.raw.trimmed();
    if (target.raw.isEmpty()) return QStringLiteral("CALLSHARP requires a method name");
    target.isString = true;
    line.arguments.append(std::move(target));

    QString rest = StrFormParser::stripComment(text.mid(nameEnd)).trimmed();
    if (rest.startsWith('[')) {
        const int end = StrFormParser::findTopLevel(rest, ']', 1, -1);
        if (end < 0) return QStringLiteral("CALLSHARP missing closing ']'");
        // The bracket suffix is parsed for compatibility and never evaluated by CALLSHARP.
        for (const QString& subName : splitTopLevelComma(rest.mid(1, end - 1).trimmed())) {
            if (subName.isEmpty() || (resolve && !resolve(subName)))
                return QStringLiteral("CALLSHARP invalid expression in bracket suffix");
        }
        rest = rest.mid(end + 1).trimmed();
        if (!rest.isEmpty() && !rest.startsWith('('))
            return QStringLiteral("CALLSHARP expected '(' after bracket suffix");
    }

    QString args;
    if (rest.startsWith('(')) {
        const int end = StrFormParser::findTopLevel(rest, ')', 1, -1);
        if (end < 0) return QStringLiteral("CALLSHARP missing closing ')'");
        if (end + 1 != rest.size()) return QStringLiteral("CALLSHARP unexpected text after ')'");
        args = rest.mid(1, end - 1);
    } else if (rest.startsWith(',')) {
        args = rest.mid(1);
    }

    for (const QString& arg : splitTopLevelComma(args.trimmed())) {
        Operand operand(arg);
        if (arg.isEmpty()) {
            operand.omitted = true;
        } else if (wholeQuoted(arg)) {
            parseQuotedOperand(operand, arg);
        } else if (resolve) {
            operand.ast = resolve(arg);
        }
        if (resolve && !operand.omitted && !operand.ast)
            return QStringLiteral("CALLSHARP invalid argument expression: %1").arg(arg);
        line.arguments.append(std::move(operand));
    }
    return {};
}

// 顶层 '=' 的位置（-1 = 无）；用于剥离形参默认值
int topLevelEquals(const QString& text) {
    return StrFormParser::findTopLevel(text, '=', 0, -1);
}

} // namespace

bool AstBuilder::isConditionInstruction(const QString& upperName) {
    return upperName == QLatin1String("IF")
        || upperName == QLatin1String("SIF")
        || upperName == QLatin1String("ELSEIF")
        || upperName == QLatin1String("WHILE")
        || upperName == QLatin1String("REPEAT")
        || upperName == QLatin1String("LOOP");
}

// The label grammar is shared by static and FORM calls. STR takes a single
// string expression instead and must participate in ordinary AST validation.
bool AstBuilder::isCallFamilyInstruction(InstructionToken token) {
    if (token.isCallList() || token.has(InstructionSuffix::Sharp)) return false;
    if (token.keyword == InstructionKeyword::Call || token.keyword == InstructionKeyword::Jump)
        return !token.has(InstructionSuffix::StringTarget);
    if (token.keyword == InstructionKeyword::Goto)
        return token.has(InstructionSuffix::Form) || token.prefix == InstructionPrefix::TryCatch;
    return token.keyword == InstructionKeyword::Begin || token.keyword == InstructionKeyword::Func;
}

namespace {
using Key = InstructionKeyword;
using Prefix = InstructionPrefix;
using Suffix = InstructionSuffix;

constexpr std::u16string_view prefixSpellings[] = {
    u"", u"DEBUG", u"TRY", u"TRYC", u"FORCE", u"SET", u"RESET", u"CLEAR", u"INVERT",
    u"PLAY", u"STOP", u"EXIST", u"ADD", u"DEL", u"COPY", u"SWAP", u"PICKUP", u"SORT",
    u"END", u"HTML_", u"TOOLTIP_", u"PRINT_", u"COLUMN", u"CUSTOM", u"REMOVE", u"DT_",
    u"SAVE", u"LOAD", u"ARRAY",
};
static_assert(std::size(prefixSpellings) == static_cast<size_t>(Prefix::Count));

enum class Tail {
    None, NF, Single, Plain, Form, S, V, C, LC, K, D, N, L, W,
    F, Str, Event, U, Size, List, Sharp, ByName, Volume, Ex, Count,
};
struct SuffixRule {
    std::u16string_view spelling;
    Suffix first = Suffix::None;
    Suffix second = Suffix::None;
};
constexpr SuffixRule suffixRules[] = {
    {u""}, {u"NF", Suffix::NoFocus}, {u"SINGLE", Suffix::PrintSingle},
    {u"PLAIN", Suffix::PrintPlain}, {u"FORM", Suffix::Form}, {u"S", Suffix::String},
    {u"V", Suffix::Values}, {u"C", Suffix::PadLeft}, {u"LC", Suffix::PadRight},
    {u"K", Suffix::Kana}, {u"D", Suffix::DefaultColor},
    {u"N", Suffix::ContinueLine, Suffix::WaitInput}, {u"L", Suffix::Newline},
    {u"W", Suffix::Newline, Suffix::WaitInput}, {u"F", Suffix::Method},
    {u"STR", Suffix::StringTarget}, {u"EVENT", Suffix::Event}, {u"U", Suffix::Unicode},
    {instructionSizeSuffix, Suffix::Size}, {u"LIST", Suffix::List}, {u"SHARP", Suffix::Sharp},
    {u"BYNAME", Suffix::ByName}, {u"VOLUME", Suffix::Volume}, {u"EX", Suffix::Ex},
};
static_assert(std::size(suffixRules) == static_cast<size_t>(Tail::Count));

struct HeadHash {
    using is_transparent = void;
    size_t operator()(std::u16string_view name) const noexcept {
        return std::hash<std::u16string_view>{}(name);
    }
};

// PRINT has independent suffix positions with a blacklist local to this family.
// All other families list their allowed forms, including the control-flow heads.
constexpr bool blockedPrint(Prefix prefix, Tail single, Tail payload, Tail align, Tail color, Tail end) {
    const bool padded = align != Tail::None;
    return (prefix == Prefix::Debug && (padded || end == Tail::W || end == Tail::N || single != Tail::None))
        || (end == Tail::N && (padded || color != Tail::None))
        || (single != Tail::None && (padded || end != Tail::None))
        || (padded && (payload == Tail::S || payload == Tail::V || end != Tail::None));
}

struct HeadEntry {
    InstructionToken token;
    bool coreCommand;
};

bool requiresExtension(InstructionToken token) {
    return token.keyword == Key::Column || token.keyword == Key::DataTable
        || (token.keyword == Key::Audio && token.prefix != Prefix::Exist)
        || token.has(Suffix::StringTarget) || token.has(Suffix::Sharp)
        || (token.keyword == Key::Array && token.has(Suffix::Ex));
}

// Some families also supply tokens for function statements. Those spellings
// reserve a command name only if a statement catalog or extension owns it.
bool reservesCommandName(InstructionToken token) {
    if (requiresExtension(token)) return false;
    switch (token.keyword) {
    case Key::Str: case Key::Substring: case Key::StrFind: case Key::CharAt:
    case Key::Memory: case Key::Stain:
        return false;
    case Key::Audio: return false;  // EXISTSOUND is registered as a function.
    case Key::Color: return token.prefix != Prefix::Reset || token.mode<ColorKind>() != ColorKind::Background;
    case Key::Array: return token.mode<ArrayKind>() != ArrayKind::MultiSort;
    case Key::Chara:
        return token.prefix != Prefix::Save && token.prefix != Prefix::Load
            && token.prefix != Prefix::Copy && token.prefix != Prefix::Swap && token.prefix != Prefix::Pickup
            && token.mode<CharaKind>() != CharaKind::Copy;
    case Key::TextBox: return token.prefix == Prefix::Clear;
    case Key::StrLen: return token.has(Suffix::Form);
    default: return true;
    }
}

const auto& instructionHeads() {
    static const auto heads = [] {
        std::unordered_map<std::u16string, HeadEntry, HeadHash, std::equal_to<>> map;
        const auto add = [&](Key key, std::u16string_view base, Prefix prefix, auto mode,
                             std::initializer_list<Tail> tails = {}, std::u16string_view lead = {},
                             Suffix modifier = Suffix::None) {
            InstructionToken token;
            token.keyword = key;
            token.prefix = prefix;
            token.variant = static_cast<InstructionTokenWord>(mode);
            token.add(modifier);
            std::u16string name(prefixSpellings[static_cast<size_t>(prefix)]);
            name.append(lead).append(base);
            for (const auto tail : tails) {
                const auto& rule = suffixRules[static_cast<size_t>(tail)];
                name.append(rule.spelling);
                token.add(rule.first);
                token.add(rule.second);
            }
            const bool inserted = map.emplace(std::move(name), HeadEntry{token, reservesCommandName(token)}).second;
            Q_ASSERT(inserted);
            (void)inserted;
        };
        constexpr auto none = Prefix::None;
        for (const auto prefix : {none, Prefix::Debug}) {
            for (const auto focus : {Tail::None, Tail::NF}) {
                if (prefix == none) {
                    add(Key::Print, u"PRINT", prefix, 0, {Tail::Plain, focus});
                    add(Key::Print, u"PRINT", prefix, 0, {Tail::Plain, Tail::Form, focus});
                }
                for (const auto single : {Tail::None, Tail::Single})
                for (const auto payload : {Tail::None, Tail::Form, Tail::S, Tail::V})
                for (const auto align : {Tail::None, Tail::C, Tail::LC})
                for (const auto color : {Tail::None, Tail::K, Tail::D})
                for (const auto end : {Tail::None, Tail::L, Tail::W, Tail::N}) {
                    if (blockedPrint(prefix, single, payload, align, color, end)) continue;
                    add(Key::Print, u"PRINT", prefix, 0, {single, payload, align, color, end, focus});
                    if (payload == Tail::Form && align == Tail::None)
                        add(Key::Print, u"PRINT", prefix, 0, {single, Tail::Form, Tail::S, color, end, focus});
                }
            }
        }
        for (const auto end : {Tail::None, Tail::L, Tail::W}) {
            for (const auto color : {Tail::None, Tail::K, Tail::D})
                add(Key::PrintData, u"PRINTDATA", none, 0, {color, end});
            add(Key::StrData, u"STRDATA", none, 0, {end});
            add(Key::Column, u"PRINT", Prefix::Column, ColumnKind::Print, {end});
        }
        for (const auto& [base, key] : {std::pair{u"CALL", Key::Call}, {u"JUMP", Key::Jump}, {u"GOTO", Key::Goto}}) {
            for (const auto prefix : {none, Prefix::Try, Prefix::TryCatch}) {
                add(key, base, prefix, 0);
                add(key, base, prefix, 0, {Tail::Form});
                if (key != Key::Goto) add(key, base, prefix, 0, {Tail::Str});
                if (key == Key::Call && prefix != Prefix::TryCatch) {
                    add(key, base, prefix, 0, {Tail::Event});
                    add(key, base, prefix, 0, {Tail::F});
                    add(key, base, prefix, 0, {Tail::Form, Tail::F});
                }
            }
            add(key, base, Prefix::Try, 0, {Tail::List});
        }
        add(Key::Goto, u"GOTO", none, 0, {Tail::List});
        add(Key::Call, u"CALL", none, 0, {Tail::Sharp});
        add(Key::Func, u"FUNC", none, 0);
        for (const auto tail : {Tail::None, Tail::Form, Tail::F}) add(Key::Return, u"RETURN", none, 0, {tail});
        for (const auto& [base, key] : {std::pair{u"DATA", Key::Data}, {u"DRAWLINE", Key::DrawLine},
                                      {u"PUT", Key::Put}, {u"STR", Key::Str}})
            add(key, base, none, 0, {Tail::Form});
        add(Key::DrawLine, u"DRAWLINE", none, 0);
        add(Key::DrawLine, u"DRAWLINE", Prefix::Custom, 0);
        for (const auto tail : {Tail::None, Tail::S, Tail::Form}) {
            add(Key::StrLen, u"STRLEN", none, 0, {tail});
            add(Key::StrLen, u"STRLEN", none, 0, {tail, Tail::U});
        }
        for (const auto& [base, key] : {std::pair{u"SUBSTRING", Key::Substring}, {u"STRFIND", Key::StrFind}}) {
            add(key, base, none, 0);
            add(key, base, none, 0, {Tail::U});
        }
        add(Key::CharAt, u"CHARAT", none, 0, {Tail::U});
        add(Key::Var, u"VAR", none, 0, {Tail::Size});
        add(Key::EncodeToUni, u"ENCODETOUNI", none, 0);

        struct InputSpelling { std::u16string_view lead; InputKind mode; bool one; };
        for (const auto& [lead, mode, one] : std::to_array<InputSpelling>({
                {u"", InputKind::Normal, false}, {u"ONE", InputKind::Normal, true},
                {u"B", InputKind::Button, false}, {u"ONEB", InputKind::Button, true},
                {u"T", InputKind::Timed, false}, {u"TONE", InputKind::Timed, true}})) {
            const auto modifier = one ? Suffix::OneInput : Suffix::None;
            for (const auto tail : {Tail::None, Tail::S}) {
                add(Key::Input, u"INPUT", none, mode, {tail}, lead, modifier);
                if (mode == InputKind::Timed)
                    add(Key::Input, u"INPUT", none, mode, {tail, Tail::NF}, lead, modifier);
            }
        }
        add(Key::Input, u"INPUTANY", none, InputKind::Any);
        add(Key::Input, u"INPUTMOUSEKEY", none, InputKind::MouseKey);
        add(Key::Wait, u"WAIT", none, WaitKind::Key);
        add(Key::Wait, u"WAITANYKEY", none, WaitKind::Key);
        add(Key::Wait, u"WAIT", Prefix::Force, WaitKind::Key);
        add(Key::Wait, u"TWAIT", none, WaitKind::Timed);
        add(Key::Wait, u"AWAIT", none, WaitKind::Async);
        add(Key::Begin, u"BEGIN", none, 0);
        add(Key::Begin, u"_BEGIN", Prefix::Force, 0);
        add(Key::Train, u"CALLTRAIN", none, TrainKind::Call);
        add(Key::Train, u"CALLTRAIN", Prefix::Stop, TrainKind::Call);
        add(Key::Train, u"DOTRAIN", none, TrainKind::Do);
        add(Key::Kana, u"KANA", Prefix::Force, 0);
        for (const auto& [base, mode] : {std::pair{u"QUIT", QuitKind::Normal}, {u"QUIT_AND_RESTART", QuitKind::Restart}}) {
            add(Key::Quit, base, none, mode);
            add(Key::Quit, base, Prefix::Force, mode, {}, u"_");
        }
        for (const auto& [base, mode] : {std::pair{u"IF", BlockEndKind::If}, {u"SELECT", BlockEndKind::Select},
                {u"CATCH", BlockEndKind::Catch}, {u"FUNC", BlockEndKind::Func}, {u"DATA", BlockEndKind::Data},
                {u"LIST", BlockEndKind::List}, {u"NOSKIP", BlockEndKind::NoSkip}})
            add(Key::BlockEnd, base, Prefix::End, mode);

        for (const auto align : {Tail::None, Tail::C, Tail::LC}) {
            add(Key::PrintButton, u"PRINTBUTTON", none, 0, {align});
            add(Key::Html, u"PRINT", Prefix::Html, HtmlKind::Print, {align});
        }
        add(Key::Html, u"PRINT_ISLAND", Prefix::Html, HtmlKind::Island);
        add(Key::Html, u"PRINT_ISLAND_CLEAR", Prefix::Html, HtmlKind::IslandClear);
        add(Key::Html, u"TAGSPLIT", Prefix::Html, HtmlKind::TagSplit);
        add(Key::Button, u"BREAKBUTTON", none, ButtonKind::Break);
        for (const auto& [base, mode] : {std::pair{u"ABL", PrintStatusKind::Ability}, {u"TALENT", PrintStatusKind::Talent},
                {u"MARK", PrintStatusKind::Mark}, {u"EXP", PrintStatusKind::Experience}, {u"PALAM", PrintStatusKind::Palam},
                {u"ITEM", PrintStatusKind::Item}, {u"SHOPITEM", PrintStatusKind::ShopItem}})
            add(Key::PrintStatus, base, Prefix::Print, mode);
        for (const auto& [base, mode] : {std::pair{u"IMG", PrintGraphicKind::Image}, {u"RECT", PrintGraphicKind::Rectangle},
                {u"SPACE", PrintGraphicKind::Space}})
            add(Key::PrintGraphic, base, Prefix::Print, mode);
        for (const auto& [base, mode] : {std::pair{u"COLOR", ColorKind::Foreground}, {u"BGCOLOR", ColorKind::Background}}) {
            add(Key::Color, base, Prefix::Set, mode);
            add(Key::Color, base, Prefix::Set, mode, {Tail::ByName});
            add(Key::Color, base, Prefix::Reset, mode);
        }
        for (const auto& [base, mode] : {std::pair{u"BGM", AudioKind::Bgm}, {u"SOUND", AudioKind::Sound}}) {
            add(Key::Audio, base, Prefix::Play, mode);
            add(Key::Audio, base, Prefix::Stop, mode);
            add(Key::Audio, base, Prefix::Set, mode, {Tail::Volume});
        }
        add(Key::Audio, u"SOUND", Prefix::Exist, AudioKind::Sound);
        for (const auto prefix : {Prefix::Set, Prefix::Remove, Prefix::Clear}) add(Key::BgImage, u"BGIMAGE", prefix, 0);
        for (const auto prefix : {Prefix::Set, Prefix::Clear, Prefix::Invert}) add(Key::Bit, u"BIT", prefix, 0);
        for (const auto prefix : {Prefix::Set, Prefix::Clear}) add(Key::TextBox, u"TEXTBOX", prefix, 0);
        add(Key::Line, u"LINE", Prefix::Clear, 0);
        add(Key::Memory, u"MEMORY", Prefix::Clear, 0);
        add(Key::DataTable, u"COLUMN_OPTIONS", Prefix::DataTable, 0);
        add(Key::Data, u"DATA", Prefix::Reset, 0);
        add(Key::Global, u"GLOBAL", Prefix::Reset, 0);
        for (const auto& [base, key] : {std::pair{u"DATA", Key::Data}, {u"GAME", Key::Game},
                                        {u"GLOBAL", Key::Global}, {u"VAR", Key::Var}, {u"CHARA", Key::Chara}}) {
            add(key, base, Prefix::Save, 0);
            add(key, base, Prefix::Load, 0);
        }
        for (const auto& [base, mode] : {std::pair{u"COPY", ArrayKind::Copy}, {u"SHIFT", ArrayKind::Shift},
                                         {u"REMOVE", ArrayKind::Remove}, {u"SORT", ArrayKind::Sort},
                                         {u"MSORT", ArrayKind::MultiSort}})
            add(Key::Array, base, Prefix::Array, mode);
        add(Key::Array, u"MSORT", Prefix::Array, ArrayKind::MultiSort, {Tail::Ex});
        add(Key::Stain, u"_STAIN", Prefix::Reset, 0);
        for (const auto prefix : {Prefix::Add, Prefix::Del, Prefix::Copy, Prefix::Swap, Prefix::Pickup, Prefix::Sort})
            add(Key::Chara, u"CHARA", prefix, CharaKind::Normal);
        for (const auto& [lead, mode] : {std::pair{u"COPY", CharaKind::Copy}, {u"DEF", CharaKind::Default},
                {u"SP", CharaKind::Special}, {u"VOID", CharaKind::Void}})
            add(Key::Chara, u"CHARA", Prefix::Add, mode, {}, lead);
        add(Key::Chara, u"CHARA", Prefix::Del, CharaKind::All, {}, u"ALL");
        for (const auto& [base, mode] : {std::pair{u"BGCOLOR", ColumnKind::BgColor}, {u"CLEAR", ColumnKind::Clear},
                {u"COLOR", ColumnKind::Color}, {u"CREATE", ColumnKind::Create}, {u"DIRECTION", ColumnKind::Direction},
                {u"MOVE", ColumnKind::Move}, {u"RESIZE", ColumnKind::Resize}, {u"WAIT", ColumnKind::Wait}})
            add(Key::Column, base, Prefix::Column, mode);
        for (const auto& [base, mode] : {std::pair{u"SETCOLOR", TooltipKind::Color}, {u"SETDELAY", TooltipKind::Delay},
                {u"SETDURATION", TooltipKind::Duration}, {u"SETFONT", TooltipKind::Font}, {u"SETFONTSIZE", TooltipKind::FontSize},
                {u"CUSTOM", TooltipKind::Custom}, {u"FORMAT", TooltipKind::Format}, {u"IMG", TooltipKind::Image}})
            add(Key::Tooltip, base, Prefix::Tooltip, mode);
        for (const auto& [base, mode] : {std::pair{u"FONTREGULAR", FontKind::Regular}, {u"FONTBOLD", FontKind::Bold},
                {u"FONTITALIC", FontKind::Italic}, {u"FONTSTRIKE", FontKind::Strike},
                {u"FONTUNDERLINE", FontKind::Underline}, {u"FONTSTYLE", FontKind::Style}})
            add(Key::Font, base, none, mode);
        add(Key::Font, u"FONT", Prefix::Set, FontKind::Name);
        add(Key::Font, u"STYLE", Prefix::Set, FontKind::Style);
        const auto addStandalone = [&](std::u16string_view name) {
            InstructionToken token;
            // Operator specs also live in the catalog, but have no word head.
            if (name.front() >= u'A' && name.front() <= u'Z') token.keyword = Key::Bare;
            map.try_emplace(std::u16string(name), HeadEntry{token, true}).first->second.coreCommand = true;
        };
        for (const auto& spec : kInstructionSpecs) {
            if (spec.requiresExtension) continue;
            const auto name = QString::fromLatin1(spec.name.data(), spec.name.size());
            addStandalone(std::u16string_view(QStringView(name).utf16(), name.size()));
        }
        for (const auto& entry : kBareRunnerInstructions) addStandalone(entry.name);
        // Standalone commands handled outside the instruction schema and runner.
        // END is a valid variable name in ERB.
        constexpr std::u16string_view extraCommands[] = {
            u"FORM", u"CHKFONT", u"SETCOLOR", u"RESETCOLOR", u"ALIGNMENT", u"REDRAW",
            u"NEWLINE", u"DOUBLEPRINT", u"HTML_TAGSPLIT", u"PRINT_IMG", u"RESETDATA",
            u"DATALIST", u"ENDLIST", u"DATA", u"ENDDATA", u"SKIPDISP",
            u"REUSELASTLINE", u"TIMES", u"BAR", u"BARL", u"POWER", u"SORTCHARA",
            u"VARSET", u"CVARSET", u"ADDCHARA", u"DELCHARA", u"ADDCHARAALL", u"SPLIT",
            u"NOSKIP", u"ENDNOSKIP", u"CLEARTEXTBOX", u"OUTPUTLOG", u"PRINT_SPACE",
            u"DELALLCHARA", u"ADDSPCHARA", u"ADDDEFCHARA", u"ADDVOIDCHARA", u"UPCHECK", u"CUPCHECK",
            u"FORCEKANA", u"DELDATA", u"SETBGCOLORBYNAME", u"TRYLIST",
        };
        for (const auto name : extraCommands) addStandalone(name);
        return map;
    }();
    return heads;
}
} // namespace

InstructionToken AstBuilder::tokenizeInstruction(QStringView name) {
    bool knownCommand;
    return tokenizeInstruction(name, knownCommand);
}

InstructionToken AstBuilder::tokenizeInstruction(QStringView name, bool& knownCommand) {
    knownCommand = false;
    if (name.isEmpty()) return {};
    const auto& heads = instructionHeads();
    const auto exact = heads.find(std::u16string_view(name.utf16(), name.size()));
    if (exact != heads.end()) {
        const auto& [token, coreCommand] = exact->second;
        knownCommand = coreCommand || s_extensionStatements.contains(name);
        return knownCommand || !requiresExtension(token) ? token : InstructionToken{};
    }
    const auto it = s_extensionStatements.constFind(name);
    if (it != s_extensionStatements.cend()) {
        knownCommand = true;
        InstructionToken token;
        token.keyword = it->head ? Key::Extension : Key::Bare;
        return token;
    }
    return {};
}

bool AstBuilder::registerExtensionCompound(emuera::extension::CompoundHead head, bool engineOwned,
                                           ExtensionGroup group) {
    head.base = head.base.toUpper();
    head.prefix = head.prefix.toUpper();
    head.suffix = head.suffix.toUpper();
    const auto validPart = [](QStringView part) {
        return std::all_of(part.begin(), part.end(), [](QChar ch) {
            return ch.isLetterOrNumber() || ch == u'_';
        });
    };
    if (head.base.isEmpty() || !validPart(head.base) || !validPart(head.prefix) || !validPart(head.suffix))
        return false;
    const QString name = head.spelling();
    if (name.front().isDigit()) return false;
    const auto& heads = instructionHeads();
    const auto exact = heads.find(std::u16string_view(QStringView(name).utf16(), name.size()));
    const InstructionToken token = exact == heads.end() ? InstructionToken{} : exact->second.token;
    const bool engineSyntax = token.has(Suffix::StringTarget);
    if (engineOwned != engineSyntax || (token.keyword == Key::Array && token.has(Suffix::Ex))) return false;
    const bool extensionAudio = token.keyword == Key::Audio && token.prefix != Prefix::Exist;
    if (engineSyntax || extensionAudio || token.keyword == Key::Column) {
        const auto prefix = prefixSpellings[static_cast<size_t>(token.prefix)];
        const auto suffix = engineSyntax ? u"STR" : token.has(Suffix::Volume) ? u"VOLUME"
            : token.has(Suffix::WaitInput) ? u"W" : token.has(Suffix::Newline) ? u"L" : u"";
        if (head.prefix != QStringView(prefix.data(), prefix.size()) || head.suffix != QStringView(suffix))
            return false;
    }
    if (const auto it = s_extensionStatements.constFind(name); it != s_extensionStatements.cend())
        return it->head == head && it->group == group;
    if (isCoreInstructionName(name) || isBuiltinFunction(name.toStdString())) return false;
    s_extensionStatements.insert(name, {std::move(head), group});
    return true;
}

std::optional<emuera::extension::CompoundHead> AstBuilder::extensionCompound(const QString& upperName) {
    const auto it = s_extensionStatements.constFind(upperName);
    return it == s_extensionStatements.cend() ? std::nullopt : it->head;
}

std::optional<ExtensionGroup> AstBuilder::extensionStatementGroup(QStringView upperName) {
    const auto it = s_extensionStatements.constFind(upperName);
    if (it == s_extensionStatements.cend()) return std::nullopt;
    return it->group;
}

QStringList AstBuilder::compoundInstructionNames() {
    QStringList names;
    const auto& heads = instructionHeads();
    names.reserve(heads.size());
    for (const auto& [spelling, entry] : heads) {
        if (entry.token.keyword == Key::Bare || entry.token.keyword == Key::Other) continue;
        const auto name = QString::fromStdU16String(spelling);
        if (isKnownInstructionName(name)) names.append(name);
    }
    return names;
}

void AstBuilder::bindInstructionToken(LogicalLine& line) {
    if (line.kind == LineKind::Instruction && line.instructionToken.keyword == Key::Other)
        line.instructionToken = tokenizeInstruction(line.functionName);
}

AstBuilder::PrintArgInfo AstBuilder::printInfo(InstructionToken token) {
    using Suffix = InstructionSuffix;
    PrintArgInfo info;
    if (token.keyword != InstructionKeyword::Print) return info;
    if (token.has(Suffix::Values)) info.mode = PrintArgMode::PrintV;
    else if (token.has(Suffix::String)) info.mode = PrintArgMode::StrExpression;
    else if (token.has(Suffix::Form)) info.mode = PrintArgMode::FormStr;
    else info.mode = PrintArgMode::Literal;
    info.forms = token.has(Suffix::Form) && token.has(Suffix::String);
    info.plain = token.has(Suffix::PrintPlain);
    info.single = token.has(Suffix::PrintSingle);
    info.newline = token.has(Suffix::Newline);
    info.waitInput = token.has(Suffix::WaitInput);
    info.continueLine = token.has(Suffix::ContinueLine);
    const auto alignment = token.alignment();
    info.padLeft = alignment == InstructionAlignment::Right;
    info.clearPad = alignment != InstructionAlignment::Default;
    info.debug = token.has(Suffix::DefaultColor);
    info.kana = token.has(Suffix::Kana);
    info.debugPrefix = token.prefix == InstructionPrefix::Debug;
    return info;
}

AstBuilder::PrintArgInfo AstBuilder::printInfo(const QString& upperName) {
    return printInfo(tokenizeInstruction(upperName));
}

AstBuilder::PrintArgInfo AstBuilder::printInfo(const LogicalLine& line) {
    return printInfo(line.instructionToken.keyword == InstructionKeyword::Other
                     ? tokenizeInstruction(line.functionName) : line.instructionToken);
}

AstBuilder::PrintArgMode AstBuilder::classifyPrintArg(const QString& upperName) {
    return printInfo(upperName).mode;
}

AstBuilder::HtmlPrintInfo AstBuilder::htmlPrintInfo(InstructionToken token) {
    if (token.keyword != Key::Html || token.mode<HtmlKind>() == HtmlKind::TagSplit) return {};
    if (token.mode<HtmlKind>() == HtmlKind::IslandClear) return {HtmlPrintMode::IslandClear};
    if (token.mode<HtmlKind>() == HtmlKind::Island) return {HtmlPrintMode::Island};
    const auto alignment = token.alignment();
    if (alignment == InstructionAlignment::Right) return {HtmlPrintMode::Right};
    if (alignment == InstructionAlignment::Left) return {HtmlPrintMode::Left};
    return {HtmlPrintMode::Default};
}

bool AstBuilder::isCoreInstructionName(QStringView upperName) {
    const auto& heads = instructionHeads();
    const auto it = heads.find(std::u16string_view(upperName.utf16(), upperName.size()));
    return it != heads.end() && it->second.coreCommand;
}

bool AstBuilder::isKnownInstructionName(const QString& upperName) {
    bool knownCommand;
    tokenizeInstruction(upperName, knownCommand);
    return knownCommand;
}

// 赋值左值必须是「一个变量引用」：以标识符起头，且顶层没有空白
// （下标里的空白在括号内，如 `ステージ:(ステージ幅 - 1):i`）。
bool AstBuilder::isBareVariableLhs(const QString& lhs) {
    if (lhs.isEmpty()) return false;
    const QChar head = lhs.at(0);
    if (!(head.isLetter() || head == QLatin1Char('_') || head.unicode() > 127)) return false;
    int depth = 0;
    QChar quote;
    for (const QChar c : lhs) {
        if (!quote.isNull()) { if (c == quote) quote = QChar(); continue; }
        if (c == QLatin1Char('"') || c == QLatin1Char('\'')) { quote = c; continue; }
        if (c == QLatin1Char('(') || c == QLatin1Char('[') || c == QLatin1Char('{')) { ++depth; continue; }
        if (c == QLatin1Char(')') || c == QLatin1Char(']') || c == QLatin1Char('}')) { if (depth > 0) --depth; continue; }
        // 顶层空白/逗号 -> 不是单个变量引用（`CALL FOO, 1` 这类不能被当成赋值）
        if (depth == 0 && (c.isSpace() || c == QLatin1Char(','))) return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// tokenize —— 对齐 C# LexicalAnalyzer.Analyse 的简化版本
// ---------------------------------------------------------------------------
static WordCollection tokenizeWords(const QString& line, bool firstOnly) {
    WordCollection wc;
    const int n = line.length();
    int i = 0;

    while (i < n && (!firstOnly || wc.isEmpty())) {
        const QChar ch = line.at(i);

        if (ch.isSpace()) { ++i; continue; }

        // 字符串字面量（"..." 或 '...'）
        if (ch == '"' || ch == '\'') {
            const QChar quote = ch;
            const int start = i;
            ++i;
            const int begin = i;
            while (i < n && line.at(i) != quote) {
                if (line.at(i++) == QLatin1Char('\\') && i < n) ++i;
            }
            QString value;
            decodeStringLiteral(QStringView(line).mid(begin, i - begin), value);
            if (i < n) ++i;   // closing quote
            wc.addWord(WordKind::String, value, line.mid(start, i - start), true);
            continue;
        }

        // %VAR% / $VAR 变量引用
        if (ch == '%' || ch == '$') {
            const int start = i;
            ++i;
            while (i < n && !line.at(i).isSpace()
                   && !isSymbolChar(line.at(i)) && line.at(i) != '%') {
                ++i;
            }
            if (i < n && line.at(i) == '%') ++i;   // closing %
            const QString raw = line.mid(start, i - start);
            wc.addWord(WordKind::Identifier, raw, raw);
            continue;
        }

        // 数字字面量
        if (ch.isDigit()) {
            const int start = i;
            if (ch == '0' && i + 1 < n && (line.at(i + 1) == 'x' || line.at(i + 1) == 'X'
                                           || line.at(i + 1) == 'b' || line.at(i + 1) == 'B')) {
                i += 2;
                while (i < n && line.at(i).isLetterOrNumber()) ++i;
            } else {
                while (i < n && line.at(i).isDigit()) ++i;
                // p/P（2 的幂）或 e/E（10 的幂）指数：如 1p0
                if (i < n && (line.at(i) == 'p' || line.at(i) == 'P'
                              || line.at(i) == 'e' || line.at(i) == 'E')) {
                    ++i;
                    if (i < n && (line.at(i) == '+' || line.at(i) == '-')) ++i;
                    while (i < n && line.at(i).isDigit()) ++i;
                }
            }
            wc.addWord(WordKind::Number, line.mid(start, i - start));
            continue;
        }

        // 标识符 / 关键词（含非 ASCII 文本）
        if (ch.isLetter() || ch == '_' || ch.unicode() > 127) {
            const int start = i;
            while (i < n) {
                const QChar c = line.at(i);
                // 续读**排除空白**：全角空格 U+3000 的 unicode() > 127，此前会被
                // 吞进标识符（`IF　絶頂変動値` 变成一个词 → 整行变「未识别的指令」）。
                // C# LexicalAnalyzer 以 char.IsWhiteSpace 断词，这里对齐。
                if ((c.isLetterOrNumber() || c == '_' || c.unicode() > 127) && !c.isSpace()) {
                    ++i;
                } else {
                    break;
                }
            }
            wc.addWord(WordKind::Identifier, line.mid(start, i - start));
            continue;
        }

        // 运算符（贪婪取最长）
        if (isOperatorStart(ch)) {
            const int start = i;
            ++i;
            if (i < n) {
                const QChar nxt = line.at(i);
                const QString two = line.mid(start, 2);
                static const QStringList twoCharOps = {
                    "==", "!=", "<=", ">=", "&&", "||", "^^", "!&", "!|",
                    "<<", ">>", "++", "--", "?=", "'="
                };
                if (twoCharOps.contains(two)) {
                    ++i;
                } else if (nxt == '=' || nxt == '&' || nxt == '|' || nxt == '^'
                           || nxt == '<' || nxt == '>' || nxt == '+' || nxt == '-') {
                    // 非标准组合，按单字符处理
                }
            }
            wc.addWord(WordKind::Operator, line.mid(start, i - start));
            continue;
        }

        // 符号
        if (isSymbolChar(ch)) {
            wc.addWord(WordKind::Symbol, QString(ch));
            ++i;
            continue;
        }

        // 其它：原样保留（如 { } 等）
        wc.addWord(WordKind::Term, QString(ch));
        ++i;
    }

    return wc;
}

WordCollection AstBuilder::tokenize(const QString& line) {
    return tokenizeWords(line, false);
}

// ---------------------------------------------------------------------------
// splitAssignment —— 顶层赋值切分（原 ErbLoader::extractInstruction 的赋值分支）
// ---------------------------------------------------------------------------
bool AstBuilder::splitAssignment(const QString& line, QString& lhs, QString& op, QString& rhs) {
    int depth = 0;
    QChar quote;
    const int n = line.length();

    for (int i = 0; i < n; ++i) {
        const QChar ch = line.at(i);

        if (!quote.isNull()) {
            if (ch == quote) quote = QChar();
            continue;
        }
        if (ch == '"') { quote = ch; continue; }

        // 字符串赋值运算符 '= ：LHS **允许含空白**（与下面的 = 分支对齐）。
        // `LOCALS:(LOCAL + 1) '= …` / `CSTR:ARG:(29 + RESULT) '= RESULTS` 这类
        // 带表达式下标的字符串赋值此前因「LHS 不许有空格」整行被丢弃，
        // 导致 eraMegaten 深层界面的菜单/详情文本整行缺失。
        if (ch == '\'') {
            if (i + 1 < n && line.at(i + 1) == '=') {
                lhs = line.left(i).trimmed();
                op = QStringLiteral("'=");
                rhs = line.mid(i + 2).trimmed();
                return true;
            }
            quote = ch;
            continue;
        }

        if (ch == '(' || ch == '[' || ch == '{') { ++depth; continue; }
        if (ch == ')' || ch == ']' || ch == '}') { if (depth > 0) --depth; continue; }
        if (depth != 0 || ch != '=') continue;

        const QChar next = (i + 1 < n) ? line.at(i + 1) : QChar();
        if (next == '=') { ++i; continue; }   // ==
        if (i > 0) {
            const QChar prev = line.at(i - 1);
            if (prev == '!') continue;                       // !=

            // 位复合赋值 <<= >>= &= |= ^=（C# ReadAssignmentOperator 全集）。
            // 此前只认 += -= *= /= %=：`||` 之类不受影响，但
            //   `STAIN:ARG:3 |= STAIN:PLAYER:0`（eraTW COMF150/CCOMF70/COMF19/修
            //   助手）与 `FLAG:999 &= ~(15 << 5)`（守矢くじ）会被切成
            //   lhs="STAIN:ARG:3 |" op="="，左值解析失败 -> 整行失效。
            // `<<=`/`>>=` 必须先于单字符的 `<=`/`>=` 判断（它们的前两位是 `<<`/`>>`）。
            if ((prev == '<' || prev == '>') && i >= 2 && line.at(i - 2) == prev) {
                lhs = line.left(i - 2).trimmed();
                op = QString(prev) + prev + '=';
                rhs = line.mid(i + 1).trimmed();
            } else if (prev == '<' || prev == '>') {
                continue;                                    // <= >=
            } else if (prev == '&' || prev == '|' || prev == '^') {
                lhs = line.left(i - 1).trimmed();
                op = QString(prev) + '=';
                rhs = line.mid(i + 1).trimmed();
            } else if (prev == '+' || prev == '-' || prev == '*' || prev == '/' || prev == '%') {
                lhs = line.left(i - 1).trimmed();
                op = QString(prev) + '=';
                rhs = line.mid(i + 1).trimmed();
            } else {
                lhs = line.left(i).trimmed();
                op = QStringLiteral("=");
                rhs = line.mid(i + 1);
            }
        } else {
            lhs.clear();
            op = QStringLiteral("=");
            rhs = line.mid(1);
        }

        // Keep malformed targets in assignment grammar. The load pass diagnoses
        // the LHS. Known instruction heads bypass this scan in build().
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// splitOperands —— 顶层空白/逗号切分（原 ErbLoader 的 splitTopLevel）
// ---------------------------------------------------------------------------
QStringList AstBuilder::splitOperands(const QString& text, bool splitWhitespace) {
    QStringList tokens;
    QString current;
    int depth = 0;
    const int n = text.length();

    auto flush = [&]() {
        const QString t = current.trimmed();
        if (!t.isEmpty()) tokens.append(t);
        current.clear();
    };

    for (int i = 0; i < n; ++i) {
        const QChar ch = text.at(i);

        const int span = StrFormParser::expressionSpanEnd(text, i);
        if (span > i) {
            current += text.mid(i, span - i);
            i = span - 1;
            continue;
        }

        if (ch == '(' || ch == '[' || ch == '{') { ++depth; current += ch; continue; }
        if (ch == ')' || ch == ']' || ch == '}') { if (depth > 0) --depth; current += ch; continue; }

        if (depth == 0 && ((splitWhitespace && ch.isSpace()) || ch == ',')) {
            flush();
            if (ch == ',') tokens.append(QStringLiteral(","));
            continue;
        }
        current += ch;
    }
    flush();
    return tokens;
}

int AstBuilder::labelNameEnd(const QString& labelText) {
    for (int i = 0; i < labelText.size(); ++i) {
        const QChar c = labelText.at(i);
        if (c.isSpace() || c == QLatin1Char('(') || c == QLatin1Char(',')
            || c == QLatin1Char('[') || c == QLatin1Char(':') || c == QLatin1Char('=')) {
            return i;
        }
    }
    return labelText.size();
}

QStringView AstBuilder::codeAfterMarkers(QStringView line) {
    auto code = line;
    while (true) {
        while (!code.isEmpty() && (code.front() == u' ' || code.front() == u'\t'
                                   || code.front() == u'\u3000')) code = code.mid(1);
        if (!code.startsWith(QLatin1String(";!;"))) break;
        code = code.mid(3);
        line = code;
    }
    return line;
}

// ---------------------------------------------------------------------------
// build —— 行 -> LogicalLine
// ---------------------------------------------------------------------------
LogicalLine AstBuilder::build(const QString& rawLine,
                              const ScriptPosition& position,
                              const AstResolver& resolveInput,
                              const AstResolver& resolveQuiet,
                              ParseDiagnostics* diagnostics,
                              const std::function<OperandType(const QString&)>& declaredType,
                              const AstResolver& foldedResolve,
                              bool ignoreTripleSymbols, ExtensionSelection extensions) {
    LogicalLine line;
    line.raw = rawLine;
    line.position = position;
    // 数字字面量去重键 = 本次 build 运行（同一行同一位置只报一次）；
    // 键里带 file/line/column，跨行/跨文件本来就不会撞上。
    QSet<QString> reportedNumbers;
    const AstResolver resolve = resolveInput ? AstResolver([&](const QString& expression) -> QSharedPointer<ExpressionNode> {
        if (diagnostics) diagnoseIntegerLiterals(expression, position.filename,
            position.lineNumber, position.column + qMax(0, int(rawLine.indexOf(expression))),
            *diagnostics, reportedNumbers);
        return resolveInput(expression);
    }) : AstResolver{};


    // FORM parsing must retain lexical failures instead of silently falling
    // back to raw text when no AST was produced (C# AnalyseFormattedString).
    const auto parseForm = [&](const QString& text, const AstResolver& resolver) {
        QString error;
        auto ast = StrFormParser::parse(text, resolver, ignoreTripleSymbols, &error);
        if (!error.isEmpty()) {
            line.isError = true;
            line.mutableErrMes() = error;
        }
        return ast;
    };

    // 防御：调用方可能传入带行终止符的行（CRLF）。C# 的行永远不会带 CR。
    QString raw = rawLine;
    if (raw.endsWith(QLatin1Char('\r'))) raw.chop(1);

    // Emuera 专用行 ";!;"：前缀被跳过后按**正常代码行**解析（LexicalAnalyzer.cs
    // 的 st.CurrentEqualTo(";!;") -> st.Jump(3)）；Eramaker 中才是注释。
    // 必须在 stripLineComment 之前剥掉，否则整行会被当成注释丢弃。
    const QStringView code = codeAfterMarkers(raw);
    if (code.size() != raw.size()) raw = code.toString();

    // ';' 之后是注释（字符串内除外）
    // 注意：行尾空白**不能**在这里就丢掉 —— PRINT 族的字面文本参数是
    // 「命令名之后原样到行尾」（C# STR_ArgumentBuilder -> StringStream.Substring），
    // eraTetris/eraTW 用 `PRINT 　　　　SCORE 　　　　　　　　` 这类尾随全角空格做列对齐。
    const QString source = StrFormParser::stripComment(raw);
    const QString trimmed = source.trimmed();

    // 空行 / 注释（C# NullLine）
    if (trimmed.isEmpty() || trimmed.startsWith(';')) {
        line.kind = LineKind::Null;
        return finalized(std::move(line), diagnostics);
    }

    // 预处理指令（C# ParseSharpLine 的输入；此处仅保留）
    if (trimmed.startsWith('#')) {
        line.kind = LineKind::Preprocessor;
        return finalized(std::move(line), diagnostics);
    }

    // 标签行
    if (trimmed.startsWith('@') || trimmed.startsWith('$')) {
        line.kind = trimmed.startsWith('@') ? LineKind::FunctionLabel : LineKind::GotoLabel;
        // '@'/'$' 之后的**前导空白**必须跳过：C# ErbLoader 只 ShiftNext() 掉符号，
        // 名字由 LexicalAnalyzer 读（它会 SkipWhiteSpace）—— 所以 `$ GOOUT` 的标签名
        // 就是 GOOUT。eraTW 有 4 行这种写法（NASIKUZUSI.ERB 的 `$ GOOUT`、
        // COMF410 掃除.ERB 的 `$ CANCEL_LOOP` 等）；此前名字被切成空串，标签根本没登记，
        // 运行到 `GOTO GOOUT` 就报 "GOTO label not found"。
        const QString label = trimmed.mid(1).trimmed();
        // 标签名 = 首个标识符 token（判据唯一实现在 labelNameEnd）。
        const int cut = labelNameEnd(label);
        line.labelName = label.left(cut).trimmed();

        // 形参列表：Emuera 支持两种写法（ErbLoader.parseLabel 的 symbol.Type）
        //   @F(A, B)               -> '(' 形式
        //   @F, ARG, ARGS:1, X = 1 -> ',' 形式（eramaker 遗产，eraTW 里大量存在）
        // 每项取顶层 '=' 之前的名字（'=' 之后是默认值）。
        if (line.kind == LineKind::FunctionLabel) {
            QString rest = label.mid(cut).trimmed();
            if (rest.startsWith(QLatin1Char(','))) rest = rest.mid(1).trimmed();
            else if (rest.startsWith(QLatin1Char('('))) {
                const int rp = rest.lastIndexOf(QLatin1Char(')'));
                rest = (rp > 0) ? rest.mid(1, rp - 1) : rest.mid(1);
                rest = rest.trimmed();
            } else {
                rest.clear();
            }
            if (!rest.isEmpty()) {
                for (const QString& part : splitTopLevelComma(rest)) {
                    QString item = part.trimmed();
                    const int eq = topLevelEquals(item);
                    const QString defaultValue = eq >= 0 ? item.mid(eq + 1).trimmed() : QString();
                    if (eq >= 0) item = item.left(eq).trimmed();
                    bool variadic = false;
                    const QStringList words = item.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
                    if (!words.isEmpty() && words.first().compare(QStringLiteral("VARIADIC"), Qt::CaseInsensitive) == 0) {
                        variadic = true;
                        item = words.mid(1).join(QLatin1Char(' ')).trimmed();
                    }
                    if (!item.isEmpty()) {
                        line.mutableLabelArgs().append(item);
                        line.mutableLabelDefaults().append(defaultValue);
                        line.mutableLabelVariadic().append(variadic);
                    }
                }
            }
        }
        line.arguments = { Operand(line.labelName) };
        return finalized(std::move(line), diagnostics);
    }

    // 赋值语句（函数名 = 特例：AssignOperator）
    // 先看首个 token 是不是「已知指令名」：是则走命令文（对齐 C# LogicalLineParser
    // 先查函数名表）；否则按赋值解 —— 这样 `ステージ:(ステージ幅 - 1):i = v`
    // 这类 **LHS 含空白** 的赋值才能被识别，而 `PRINTFORML a = b` 仍是指令。
    // Only dispatch uses this token. Each instruction parses its own operands.
    const WordCollection wcHead = tokenizeWords(trimmed, true);
    const QString head = wcHead.isEmpty() ? QString() : wcHead.words().first().text.toUpper();
    bool knownHead;
    const InstructionToken headToken = tokenizeInstruction(head, knownHead);
    const auto group = knownHead && extensions.anyDisabled() ? extensionStatementGroup(head) : std::nullopt;
    const bool disabledHead = group && !extensions.enabled(*group);
    const bool firstIsInstruction = knownHead && !disabledHead
        && wcHead.words().first().kind == WordKind::Identifier;

    // A disabled command can still have an '=' in its operands. Only treat
    // it as an assignment when the head itself is the first variable target.
    const auto startsWithVariableTarget = [&](QStringView target) {
        target = target.trimmed();
        const auto headLength = wcHead.words().first().text.size();
        if (target.size() < headLength) return false;
        const auto rest = target.mid(headLength).trimmed();
        return rest.isEmpty() || rest.front() == u':' || rest.front() == u',';
    };
    QString lhs, op, rhs;
    if (!firstIsInstruction && splitAssignment(source, lhs, op, rhs)
        && (!disabledHead || startsWithVariableTarget(lhs))) {
        const QString rawRhs = rhs;
        rhs = rhs.trimmed();
        // Skia ReduceArguments consumes a single trailing comma without adding
        // an empty term. Interior commas still separate assignment targets.
        const bool trailingLhsComma = lhs.endsWith(QLatin1Char(','))
            && StrFormParser::findTopLevel(lhs, ',', 0, -1) == lhs.size() - 1;
        if (trailingLhsComma) {
            lhs.chop(1);
            lhs = lhs.trimmed();
        }
        line.kind = LineKind::Instruction;
        line.functionName = op;
        line.assignOperator = op;
        Operand dest(lhs);
        // 左值：构建期就按**带折叠**的 resolver 解一次，收尾只判不重解。
        if (foldedResolve) dest.ast = foldedResolve(lhs);
        else if (resolveQuiet) dest.ast = resolveQuiet(lhs);
        else if (resolve) dest.ast = resolve(lhs);
        Operand value(rhs);
        // 右值先按静默 resolver 归约（构建期类型未定时它是临时结果，避免
        // 临时失败刷屏 —— 705 条噪音的来源）；字符串左值随后按 FORM 重新编译。
        if (resolveQuiet) value.ast = resolveQuiet(rhs);
        else if (resolve) value.ast = resolve(rhs);
        // 左值类型在构建期就定：字符串左值按原始 FORM 编译，其余按表达式。
        const auto& lookup = resolveQuiet ? resolveQuiet : resolve;
        if (op == QLatin1String("=") && lookup) {
            const auto target = lookup(lhs);
            // 左值类型两个来源，先命中者为准：
            //   exprType —— 按表达式解析左值得到的类型（系统字符串变量 RESULTS/CSTR、
            //               已声明字符串变量、`$NAME` 前缀）；
            //   declType —— 预扫描登记表的答案（`A:1` 这类带下标的左值取基础名，
            //               由调用方用 VariableTable::baseName 归一）。
            // 两者在构建期都已就绪 —— 声明视图是**构建入口的前置步骤**
            //（ErbLoader 的预扫描 / EraParseTable::buildScriptAst 的扫描），
            // 所以**判定只在这里做一次**：字符串左值按 FORM 编译，整型左值
            // 的 RHS 就是表达式。不存在「构建后再按最终表结算」的第三态。
            const OperandType exprType = target ? target->valueType() : OperandType::Unknown;
            const OperandType declType = declaredType ? declaredType(lhs) : OperandType::Unknown;
            // 未知 = 本移植对「未声明变量」的既有语义（按整型全局变量处理）：
            // 声明视图由构建入口先行建立（EraParseTable::buildScriptAst /
            // ErbLoader 的预扫描），所以脚本路径上这里不会是 Unknown。
            const OperandType assignType = exprType == OperandType::Str || declType == OperandType::Str
                                              ? OperandType::Str
                                              : (declType == OperandType::Unknown ? OperandType::Int
                                                                                  : declType);
            // FORM 里的插值表达式用**带数字诊断**的 resolver 编译：整数字面量
            // 超范围/格式错误必须在这里报出来（与收尾旧路径同一口径）。构建期
            // 就做完，因此不需要再在收尾重编译一次 FORM 来报这条诊断。
            const AstResolver& formResolver = resolve ? resolve : lookup;
            if (assignType == OperandType::Str) {
                // C# AnalyseFormattedString(..., trim: true) trims only ASCII
                // spaces and tabs. U+3000 at either edge is part of the map row.
                QStringView form(rawRhs);
                const auto halfSpace = [](QChar ch) { return ch == u' ' || ch == u'\t'; };
                while (!form.isEmpty() && halfSpace(form.front())) form = form.sliced(1);
                while (!form.isEmpty() && halfSpace(form.back())) form.chop(1);
                value.raw = form.toString();
                value.ast = parseForm(value.raw, formResolver);
                // 左值末尾逗号按 Skia 的 ReduceArguments 静默丢弃（见上面 trailingLhsComma），
                // `S = ,` / `S ,= ,` 都不再额外报 Info —— 与 C# 侧一致：不产生任何诊断。
            }
            // 否则（Int）就是普通表达式 —— 构建期已定型，收尾不再重解。
        }
        if (lookup && !(op == "=" && value.ast && value.ast->kind() == NodeKind::StrForm)) {
            // 右值清单（`X = a, b, c` 的分项 AST，供诊断/校验用）同样按带折叠的
            // resolver 解：收尾不再重建它们（旧实现无条件重解一遍 = 二次构建）。
            const AstResolver& valueResolver = foldedResolve ? foldedResolve : lookup;
            for (const auto& text : assignmentValues(rhs)) line.assignmentAsts.append(valueResolver(text));
        }
        line.arguments = { dest, value };
        return finalized(std::move(line), diagnostics);
    }

    // 后缀自增/自减**语句**：`I++` / `BAG:COUNT--` / `LOCAL:(… == 0)++`
    // （对齐 C# LogicalLineParser 的 SETFunction + OperatorCode.Increment/Decrement）
    if (!firstIsInstruction) {
        for (const char* opText : {"++", "--"}) {
            if (!trimmed.endsWith(QLatin1String(opText))) continue;
            const QString body = trimmed.left(trimmed.size() - 2).trimmed();
            if (body.isEmpty() || (disabledHead && !startsWithVariableTarget(body))) continue;
            // 只拒绝**顶层**赋值运算符：`IF A == B++` 不是自增语句，而
            // `LOCAL:(CFLAG:… == 0)++` 里的 == 在括号内，仍是合法自增。
            // 复用 splitAssignment（它按括号/引号深度扫描），语义一致。
            QString bl, bo, br;
            if (splitAssignment(body, bl, bo, br)) continue;
            const QChar head = body.at(0);
            if (!(head.isLetter() || head == QLatin1Char('_') || head.unicode() > 127)) continue;
            line.kind = LineKind::Instruction;
            line.functionName = QString::fromLatin1(opText);
            line.assignOperator = line.functionName;
            Operand target(body);
            // 自增/自减目标与赋值左值走**同一套** resolver（同一作用域、同一类型表、
            // 同一失败静默口径），收尾不再按最终表重解一次（见 load_passes 3/6）。
            // 唯一差别：这里**不启用常量折叠** —— 实测三行（eraTW 1 / eraMegaten 2）
            // 的下标里有「`#DIM CONST` 与同名**可写私有变量**并存」的名字
            // （`胖次管理` / `BASESTATUSNUM`）：收尾的折叠查询看得到遮蔽声明（不折），
            // 构建期的常数查询看不到（会折成错误常量）。不折时两侧逐节点相同。
            if (resolveQuiet) target.ast = resolveQuiet(body);
            else if (resolve) target.ast = resolve(body);
            line.arguments = { target };
            return finalized(std::move(line), diagnostics);
        }
    }

    // 前缀自增/自减**语句**：`++TFLAG:X` / `--BAG:COUNT`
    // （对齐 C# LogicalLineParser 的前缀 Increment/Decrement：与后缀同义，
    //  都是「左值 = 左值 ∓ 1」，运行期 execution_engine 用同一个 "++"/"--" 分支。）
    // eraMegaten 的 SKILL_KE_クロスマジック.ERB 就写 `++TFLAG:技能用1`。
    if (!firstIsInstruction) {
        for (const char* opText : {"++", "--"}) {
            if (!trimmed.startsWith(QLatin1String(opText))) continue;
            const QString body = trimmed.mid(2).trimmed();
            if (body.isEmpty()) continue;
            QString bl, bo, br;
            if (splitAssignment(body, bl, bo, br)) continue;
            const QChar head = body.at(0);
            if (!(head.isLetter() || head == QLatin1Char('_') || head.unicode() > 127)) continue;
            line.kind = LineKind::Instruction;
            line.functionName = QString::fromLatin1(opText);
            line.assignOperator = line.functionName;
            Operand target(body);
            // 自增/自减目标与赋值左值走**同一套** resolver（同一作用域、同一类型表、
            // 同一失败静默口径），收尾不再按最终表重解一次（见 load_passes 3/6）。
            // 唯一差别：这里**不启用常量折叠** —— 实测三行（eraTW 1 / eraMegaten 2）
            // 的下标里有「`#DIM CONST` 与同名**可写私有变量**并存」的名字
            // （`胖次管理` / `BASESTATUSNUM`）：收尾的折叠查询看得到遮蔽声明（不折），
            // 构建期的常数查询看不到（会折成错误常量）。不折时两侧逐节点相同。
            if (resolveQuiet) target.ast = resolveQuiet(body);
            else if (resolve) target.ast = resolve(body);
            line.arguments = { target };
            return finalized(std::move(line), diagnostics);
        }
    }

    // 命令文
    // 构建期临时使用词法 token；不再存入 LogicalLine（省内存：2M 行级别差异巨大）
    if (wcHead.isEmpty()) {
        line.kind = LineKind::Null;
        return finalized(std::move(line), diagnostics);
    }

    line.kind = LineKind::Instruction;
    const Word& first = wcHead.words().first();
    line.functionName = head;
    if (disabledHead) {
        line.isError = true;
        line.mutableErrMes() = QCoreApplication::translate("ParseDiagnostics",
            "指令 %1 不可用，%2 扩展已因变量名冲突停用")
            .arg(head, QString::fromLatin1(extensionGroupName(*group)));
        if (diagnostics)
            diagnostics->addRejectLine(DiagSeverity::Error, DiagCode::kExtensionConflict,
                position.filename, position.lineNumber, raw.indexOf(trimmed) + 1,
                head.size(), line.errMes(), trimmed);
        return finalized(std::move(line), diagnostics);
    }
    line.instructionToken = headToken;

    // ---- 函数语句（对齐 C# LogicalLineType.Function）----
    // 一行以**内置函数名**开头（且不是已知指令/赋值）时，整行是一次函数调用：
    //   GETMILLISECOND                 -> RESULT = GETMILLISECOND()
    //   GETTIME
    //   CURRENTREDRAW
    //   REPLACE LOCALS, "(^\s+|\s+$)", ""   -> RESULTS:0 = REPLACE(…)
    //   TWAIT 2500, 0
    //   SUBSTRING RESULTS:0, 0, RESULT
    //   SPRITECREATE @"%素体:TEMP%%TEMP_NAME%", G_ID
    // 返回值由执行链写入 RESULT（整型）/ RESULTS:0（字符串）。
    // 这里把「函数名 + 剩余原文」重新组装成一个调用表达式交给表达式解析器归约，
    // 好处是实参里的空格/逗号/运算符（`TWAIT 550 + COUNT * 75, 0`）原样保留。
    //
    // 定性放在**赋值判定之后**：`RAND:3 = 5` 的 `RAND` 也是函数名，
    // 但整行是合法赋值，必须仍按赋值走（eraTW 大量使用 `RAND:n`）。
    if (findFunctionSpec(line.functionName.toStdString(), extensions)
        // POWER 例外：语句形式是 SP_POWER 指令「<变量>, X, Y -> 变量 = X^Y」
        // （C# BuiltInFunctionCode.POWER，注释「引数が違うのでMETHOD化できない」），
        // 与式中函数 POWER(X, Y)（2 参）不同形 —— 语句不能按函数调用归约，
        // 否则 eraTW TRACHECK_ORGASM.ERB:92 `POWER Multiplier, 2, MultipleEc`
        // 既触发参数数目双重告警、又丢掉对变量的赋值。
        && line.functionName != QLatin1String("POWER")
        && line.functionName != QLatin1String("ENCODETOUNI")
        // SK has a dedicated command that leaves RESULT alone.
        && line.functionName != QLatin1String("BITMAP_CACHE_ENABLE")
        && line.instructionToken.keyword != Key::Input
        && !line.instructionToken.has(InstructionSuffix::Size)
        // SAVENOS / PRINTCPERLINE 例外：语句形式是 SP_GETINT「<数值变量>」——
        // 把配置值（Config.SaveDataNos / PrintCPerLine）**写进该变量**，与 0 参
        // 式中函数同名不同形。归约成 `SAVENOS()` 会报「参数过多」，并且丢掉赋值。
        // 语句形式的 ArgKind::GetInt 登记在 argument_parser.h，语义在执行链。
        && line.functionName != QLatin1String("SAVENOS")
        && line.functionName != QLatin1String("PRINTCPERLINE")) {
        const QString callText = trimmed.mid(first.text.length()).trimmed();
        // 核心的 PUTFORM/STRLENFORM* 由复合 token 声明，扩展的由 ExtensionAstAdapter::declareFormArg()
        // 声明。这些函数的实参是**格式化串**（文本 + {…}/%…%），
        // 不是表达式 —— 按表达式归约会失败（eraTW @SAVEINFO 的
        // `PUTFORM {DAY,3,RIGHT}日目 %GET_MAPNAME(…)%` 被静默跳过、概要丢失）。
        // 对齐 C# FormArgument：整行按 StrForm 解析，语义在执行期由专用分支处理。
        // 本文件零函数名 —— 声明由核心表或扩展适配器注入。
        if (!callText.isEmpty() && (isCoreFormArg(line.instructionToken)
                                    || s_formArgFunctions.contains(line.functionName))) {
            Operand form(callText);
            if (resolve) form.ast = parseForm(callText, resolve);
            line.arguments.append(form);
            line.isFunctionCall = true;
            return finalized(std::move(line), diagnostics);
        }
        // Function statements use the command spelling `NAME arg1, arg2`.
        // A leading parenthesized operand is still only one operand; it does
        // not turn the remainder into a complete call.  For example,
        // `TWAIT (S_TIME:(COUNT - 1)), 0` must become
        // `TWAIT(S_TIME:(COUNT - 1), 0)`, while `TWAIT(1, 0)` is already a
        // complete call.  Find the matching outer parenthesis before deciding
        // whether the source is call syntax.
        bool completeCall = callText.startsWith(QLatin1Char('('));
        if (completeCall) {
            int depth = 0;
            bool quoted = false;
            bool escaped = false;
            int close = -1;
            for (int i = 0; i < callText.size(); ++i) {
                const QChar c = callText.at(i);
                if (quoted) {
                    if (escaped) escaped = false;
                    else if (c == QLatin1Char('\\')) escaped = true;
                    else if (c == QLatin1Char('"')) quoted = false;
                    continue;
                }
                if (c == QLatin1Char('"')) { quoted = true; continue; }
                if (c == QLatin1Char('(')) ++depth;
                else if (c == QLatin1Char(')') && --depth == 0) { close = i; break; }
            }
            completeCall = close == callText.size() - 1;
        }
        const QString exprText = completeCall
            ? line.functionName + callText
            : line.functionName + QLatin1Char('(') + callText + QLatin1Char(')');
        Operand call(exprText);
        if (resolve) call.ast = resolve(exprText);
        line.arguments.append(call);
        line.isFunctionCall = true;
        return finalized(std::move(line), diagnostics);
    }

    // C# ENCODETOUNI statement uses FORM_STR_NULLABLE, unlike its expression
    // function. Quotes and commas are literal FORM text; an empty argument is valid.
    if (line.instructionToken.keyword == InstructionKeyword::EncodeToUni) {
        const QString text = trimmed.mid(first.text.length()).trimmed();
        Operand form(text);
        if (resolve) form.ast = parseForm(text, resolve);
        line.arguments.append(form);
        return finalized(std::move(line), diagnostics);
    }

    if (line.instructionToken.has(Suffix::Sharp)) {
        const QString error = parseCallSharpOperands(line, raw.trimmed().mid(first.text.length()), resolve);
        if (!error.isEmpty()) {
            line.isError = true;
            line.mutableErrMes() = error;
            if (diagnostics)
                diagnostics->addRejectLine(DiagSeverity::Error, DiagCode::kArgCheck,
                    position.filename, position.lineNumber, position.column, 0, error);
        }
        return finalized(std::move(line), diagnostics);
    }

    // CALL 族特例：CALL / CALLFORM / CALLF / TRYCALL* / JUMP* / BEGIN
    // 第一个操作数是**标签名**（可含 %...% 格式串），不是表达式 ——
    // 对齐 C# 的 SP_CALL / SP_CALLFORM / CALLF_Instruction（目标按标签解析）。
    // 若按表达式解析，TRYCALLFORM NAME_%X%_K30(...) 会被误当成函数调用。
    if (isCallFamilyInstruction(line.instructionToken)) {
        QString rest = trimmed.mid(first.text.length()).trimmed();
        QString funcName;
        QString args;
        // 标签名 = 第一个 token（到 空白 / 逗号 / '(' 为止）。跳过标签后的空白，
        // 遇 '(' 时按括号形式取实参 —— 否则逗号形式的实参里若含 '('
        // （如 `CALL F, !(1)`），rest.indexOf('(') 会命中实参里的括号，
        // 把标签名错切成 "F, !" -> "CALL label not found"。
        int nameEnd = 0;
        while (nameEnd < rest.size()) {
            const QChar c = rest.at(nameEnd);
            if (c == '%' || c == '{') {
                const int end = c == '%' ? StrFormParser::findPercentEnd(rest, nameEnd + 1)
                    : StrFormParser::findTopLevel(rest, '}', nameEnd + 1, -1);
                if (end >= 0) { nameEnd = end + 1; continue; }
            }
            const int span = StrFormParser::expressionSpanEnd(rest, nameEnd);
            if (span > nameEnd) { nameEnd = span; continue; }
            if (c.isSpace() || c == ',' || c == '(') break;
            ++nameEnd;
        }
        funcName = rest.left(nameEnd).trimmed();
        int argsBegin = nameEnd;
        while (argsBegin < rest.size() && rest.at(argsBegin).isSpace()) ++argsBegin;
        const QChar afterName = (argsBegin < rest.size()) ? rest.at(argsBegin) : QChar();
        if (afterName == QLatin1Char('(')) {
            const int close = rest.lastIndexOf(')');
            args = (close > argsBegin) ? rest.mid(argsBegin + 1, close - argsBegin - 1)
                                       : rest.mid(argsBegin + 1);
        } else {
            // 逗号形式 `CALL 标签, 实参1, 实参2`（Emuera 与括号形式等价，eraTW 大量使用）。
            // 标签与实参表之间**只有一个**分隔逗号：对齐 C# SP_CALL_ArgumentBuilder ——
            // LexicalAnalyzer.ReadString 停在 ','，随后 wc.ShiftNext() 只跳掉这一个分隔符，
            // 剩下的交给 ReduceArguments（空项记为 null 占位）。所以 `CALL F, , X` 是
            // 「第 1 实参省略、第 2 实参 = X」，多跳逗号会让实参整体左移（eraMegaten /
            // FL3.8 大量 `CALL MSG, , 地址, ...` 会因此串位）。
            int argStart = nameEnd;
            while (argStart < rest.size() && rest.at(argStart).isSpace()) ++argStart;
            if (argStart < rest.size() && rest.at(argStart) == QLatin1Char(',')) ++argStart;
            while (argStart < rest.size() && rest.at(argStart).isSpace()) ++argStart;
            if (argStart < rest.size()) args = rest.mid(argStart);
        }
        if (funcName.startsWith('@')) funcName = funcName.mid(1);

        Operand target(funcName);
        // FUNC uses SP_CALLFORM too: every list target, including a static
        // name, is a FORM AST. The execution side only evaluates this AST.
        if (line.instructionToken.isFormCallTarget() && resolve) {
            target.ast = parseForm(funcName, resolve);
        }
        line.arguments.append(target);
        if (!args.trimmed().isEmpty()) {
            // 对齐 C# ExpressionParser.ReduceArguments：只按**顶层**逗号切分
            // （CALL F(GET_STR(a, b, c), "x") 是 2 个实参，不是 5 个）
            const QStringList argList = splitTopLevelComma(args);
            for (const QString& a : argList) {
                const QString t = a.trimmed();
                // CALLF 的逗号参数语法允许省略参数（例如 `F(, "x")`）。
                // 空片段是一个**省略实参位**，必须占位（见 Operand::omitted），
                // 否则 `CALLF OBJNAME_TO_ID(, "RESET", CLASS_NAME)` 会被读成
                // `OBJNAME_TO_ID("RESET", CLASS_NAME)`，实参整体左移。
                // 对齐 C# ReduceArguments：空项作为 null 加入实参表。
                if (t.isEmpty()) {
                    Operand placeholder;
                    placeholder.omitted = true;
                    placeholder.ast = QSharedPointer<LiteralNode>::create(0);
                    line.arguments.append(placeholder);
                    continue;
                }
                Operand operand(t);
                if (isFormArgument(t)) {
                    // FORM 在装载期分词并保存 StrForm AST；运行期只求值该 AST。
                    parseFormOperand(operand, t, resolve);
                } else if (wholeQuoted(t)) {
                    parseQuotedOperand(operand, t);
                } else if (resolve) {
                    operand.ast = resolve(t);
                }
                line.arguments.append(operand);
            }
        }
        return finalized(std::move(line), diagnostics);
    }

    // PRINTBUTTON 族（PRINTBUTTON / PRINTBUTTONC / PRINTBUTTONLC）的每个参数
    // 是一个完整表达式；只按顶层逗号切分。空格属于字符串表达式的一部分，
    // 不能走 Raw 的空白切分。
    if (line.instructionToken.keyword == Key::PrintButton) {
        const QString remainder = trimmed.mid(first.text.length()).trimmed();
        for (const QString& item : splitTopLevelComma(remainder)) {
            const QString text = item.trimmed();
            if (text.isEmpty()) continue;
            Operand operand(text);
            bool wholeString = false;
            if (text.size() >= 2 && text.startsWith(QLatin1Char('"'))) {
                bool escaped = false;
                for (int j = 1; j < text.size(); ++j) {
                    const QChar c = text.at(j);
                    if (escaped) { escaped = false; continue; }
                    if (c == QLatin1Char('\\')) { escaped = true; continue; }
                    if (c == QLatin1Char('"')) {
                        wholeString = (j == text.size() - 1);
                        break;
                    }
                }
            }
            if (isFormArgument(text)) {
                parseFormOperand(operand, text, resolve);
            } else if (wholeString) {
                parseQuotedOperand(operand, text);
            } else if (resolve) {
                operand.ast = resolve(text);
            }
            line.arguments.append(operand);
        }
        return finalized(std::move(line), diagnostics);
    }

    // RETURNF takes one complete expression.
    if (line.instructionToken.keyword == InstructionKeyword::Return
        && line.instructionToken.has(InstructionSuffix::Method)) {
        const QString expr = trimmed.mid(first.text.length()).trimmed();
        if (!expr.isEmpty()) {
            Operand operand(expr);
            if (resolve) operand.ast = resolve(expr);
            line.arguments.append(operand);
        }
        return finalized(std::move(line), diagnostics);
    }
    const HtmlPrintInfo htmlInfo = AstBuilder::htmlPrintInfo(line.instructionToken);
    if (htmlInfo.mode == HtmlPrintMode::Default
        || htmlInfo.mode == HtmlPrintMode::Right
        || htmlInfo.mode == HtmlPrintMode::Left
        || htmlInfo.mode == HtmlPrintMode::Island) {
        // C# SP_HTML_PRINT（ArgumentBuilder.cs:355）：1~2 个实参 ——
        //   第 1 实参 = HTML 字符串式（FORM 展开，必填、必须字符串型）；
        //   第 2 实参 = 可选数值（EM 私家版_HTML_PRINT拡張）：非 0 时输出进
        //     **打印缓冲**（EmueraConsole.PrintHtml(str, toPrintBuffer)），
        //     见 test/data/commands/HTML_PRINT.md 的「本仓库扩展」。
        // 切分必须是**词法级**顶层逗号：HTML 文本里 rect='620px,0,…' 的逗号在
        // 引号内 —— splitTopLevelComma 经 expressionSpanEnd 认得 @"…"/"…"/'…'。
        const QString expr = trimmed.mid(first.text.length()).trimmed();
        const QStringList parts = splitTopLevelComma(expr);
        // The island variant retains its existing one-argument command schema.
        int minArgs, maxArgs;
        (void)classifyInstructionKind(line, minArgs, maxArgs);
        if (const QString error = argumentCountError(line.functionName, parts.size(), minArgs, maxArgs);
            !error.isEmpty()) {
            line.isError = true;
            line.mutableErrMes() = error;
        } else {
            Operand operand(parts.first());
            if (resolve) operand.ast = resolve(parts.first());
            line.arguments.append(operand);
            line.printTemplate = PrintTemplateCompiler::compile(operand.ast);
            if (parts.size() == 2) {
                Operand flag(parts.at(1));
                if (resolve) flag.ast = resolve(parts.at(1));
                line.arguments.append(flag);
            }
        }
        return finalized(std::move(line), diagnostics);
    }

    // ---- PRINT 族（对齐 C# PRINT_Instruction：参数形态由**指令名后缀**决定）----
    //
    //   PRINT / PRINTL / PRINTW / PRINTC / PRINTSINGLE / PRINTPLAIN …
    //        整行剩余部分就是**字面文本**（C# STR_ArgumentBuilder），不做表达式归约；
    //   PRINTS / PRINTSL / PRINTFORMS …
    //        整行剩余部分是**一个**字符串表达式（C# STR_EXPRESSION，只按顶层逗号分项）；
    //   PRINTFORM* / PRINTPLAINFORM
    //        整行剩余部分是**一个**格式化串（C# FORM_STR，文本 + {…}/%…%）；
    //   PRINTV*
    //        落到下面的通用路径（C# SP_PRINTV：按顶层逗号/空白分项）。
    const PrintArgInfo printInfo = AstBuilder::printInfo(line.instructionToken);
    if (printInfo.mode != PrintArgMode::NotPrint
        && printInfo.mode != PrintArgMode::PrintV) {
        // 「命令名之后到行尾」的原文。行尾空白必须保留：eraTetris 用
        // `PRINT 　　　　SCORE 　　　　　　　　` 的尾随全角空格做列对齐。
        int ls = 0;
        while (ls < source.size() && source.at(ls).isSpace()) ++ls;
        QString rest = source.mid(ls).mid(first.text.length());
        if (!rest.isEmpty() && rest.at(0).isSpace()) rest = rest.mid(1);

        if (printInfo.mode == PrintArgMode::Literal) {
            Operand operand(rest);
            operand.isString = true;      // 字面文本（含引号，C# 不剥引号）
            line.arguments.append(operand);
            line.printTemplate = QSharedPointer<CompiledPrintTemplate>::create();
            CompiledPrintTemplatePart part;
            part.kind = PrintTemplatePart::Kind::Text;
            part.text = rest;
            line.printTemplate->parts.append(part);
            return finalized(std::move(line), diagnostics);
        }
        // 表达式 / 格式化串：只去掉行尾多余的逗号，保留空白（用于列对齐）
        // C# STR_EXPRESSION / FORM_STR 也是从命令名之后到行尾，不修剪空白。
        QString expr = rest;
        while (expr.endsWith(QLatin1Char(','))) {
            expr.chop(1);
        }
        if (printInfo.mode == PrintArgMode::FormStr) {
            if (!expr.isEmpty()) {
                Operand operand(expr);
                if (resolve) operand.ast = parseForm(expr, resolve);
                line.arguments.append(operand);
                line.printTemplate = QSharedPointer<CompiledPrintTemplate>::create();
                CompiledPrintTemplatePart part;
                part.kind = operand.isString ? PrintTemplatePart::Kind::Text
                                             : (operand.ast ? PrintTemplatePart::Kind::Expression : PrintTemplatePart::Kind::Text);
                part.text = operand.raw;
                part.expression = operand.ast;
                line.printTemplate->parts.append(part);
            }
            return finalized(std::move(line), diagnostics);
        }
        // FORMS compiles the same string expression as PRINTS. Its evaluated
        // value becomes FORM source at runtime, even for a quoted literal.
        if (!expr.isEmpty()) {
            Operand operand(expr);
            if (isFormArgument(expr)) {
                parseFormOperand(operand, expr, resolve);
            } else if (wholeQuoted(expr)) {
                parseQuotedOperand(operand, expr);
            } else if (resolve) {
                operand.ast = resolve(expr);
            }
            line.arguments.append(operand);
            if (printInfo.forms) return finalized(std::move(line), diagnostics);
            line.printTemplate = QSharedPointer<CompiledPrintTemplate>::create();
            CompiledPrintTemplatePart part;
            part.kind = operand.isString ? PrintTemplatePart::Kind::Text
                                         : (operand.ast ? PrintTemplatePart::Kind::Expression : PrintTemplatePart::Kind::Text);
            part.text = operand.raw;
            part.expression = operand.ast;
            line.printTemplate->parts.append(part);
        }
        return finalized(std::move(line), diagnostics);
    }

    // C# AnalyzePrintV: a leading apostrophe reads literal text up to the
    // next unescaped comma (or EOL). It is not a paired quote or FORM.
    if (printInfo.mode == PrintArgMode::PrintV) {
        const QString text = trimmed.mid(first.text.length());
        int i = 0;
        while (i < text.size()) {
            while (i < text.size() && text[i].isSpace()) ++i;
            if (i >= text.size()) break;
            Operand operand;
            if (text[i] == QLatin1Char('\'')) {
                ++i;
                operand.isString = true;
                const int begin = i;
                while (i < text.size() && text[i] != QLatin1Char(',')) {
                    if (text[i++] == QLatin1Char('\\') && i < text.size()) ++i;
                }
                if (!decodeStringLiteral(QStringView(text).mid(begin, i - begin), operand.raw)) {
                    line.isError = true;
                    line.mutableErrMes() = QCoreApplication::translate("ParseDiagnostics", "字符逃逸缺失");
                }
            } else {
                const int end = StrFormParser::findTopLevel(text, ',', i, -1);
                const int stop = end < 0 ? text.size() : end;
                operand.raw = text.mid(i, stop - i).trimmed();
                if (resolve && !operand.raw.isEmpty()) operand.ast = resolve(operand.raw);
                i = stop;
            }
            line.arguments.append(operand);
            if (i < text.size() && text[i] == ',') ++i;
        }
        return finalized(std::move(line), diagnostics);
    }

    // CUSTOMDRAWLINE takes literal text (C# CUSTOMDRAWLINE_Instruction),
    // including quotes, commas and spaces; it must never call the resolver.
    if (headToken.keyword == Key::DrawLine && headToken.prefix == Prefix::Custom) {
        QString text = source.mid(source.indexOf(first.text) + first.text.size());
        int begin = 0;
        while (begin < text.size() && (text[begin] == ' ' || text[begin] == '\t')) ++begin;
        text = text.mid(begin);
        if (!text.isEmpty()) {
            Operand operand(text);
            operand.isString = true;
            operand.ast = QSharedPointer<LiteralNode>::create(text);
            line.arguments.append(operand);
        }
        return finalized(std::move(line), diagnostics);
    }

    // 格式化串指令：整行操作数按 StrForm 解析（文本 + {expr}/%expr%）
    if (line.instructionToken.has(InstructionSuffix::Form)
        && (line.instructionToken.keyword == InstructionKeyword::DrawLine
            || line.instructionToken.keyword == InstructionKeyword::Return
            || line.instructionToken.keyword == InstructionKeyword::Data)) {
        const QString rest = trimmed.mid(first.text.length()).trimmed();
        if (!rest.isEmpty()) {
            Operand operand(rest);
            if (resolve) {
                operand.ast = parseForm(rest, resolve);
            }
            line.arguments.append(operand);
        }
        return finalized(std::move(line), diagnostics);
    }

    // 声明型扩展语句（VARI/VARS，regOpaque 注入）：C# 在 ParseLine 里对它们
    // 走专用分支（`PopArgumentPrimitive().SubstringROS()` 直接取原文），实参
    // **不做词法**。这里整行剩余当**一个不透明操作数**；真正的「目标变量 +
    // 初值」由 EraParseTable::applyScopedVariableLine 消费该操作数
    //（装载循环里、收尾之前）。
    if (isOpaqueStatement(line.functionName)) {
        const QString rest = trimmed.mid(first.text.length()).trimmed();
        if (!rest.isEmpty()) line.arguments.append(Operand(rest));
        return finalized(std::move(line), diagnostics);
    }

    // 其余指令：按指令规范决定切分方式（对齐 C# ArgumentParser）
    const QString remainder = trimmed.mid(first.text.length());
    int mn = 0, mx = -1;
    ArgKind argKind = classifyInstructionKind(line, mn, mx);
    // 扩展语句（注册类 reg/regExpr 登记的名字）按 C# METHOD_Instruction 的实参
    // 形态：ReduceArguments = **逗号分隔的表达式项**。未登记进指令规范表的名字
    // 此前回落 Raw（空白也切），`DT_CELL_SET "T", D, "C", V + 1, 1` 的第 4 实参
    // `V + 1` 会被拆成 [V][+][1] 三个 token —— 既刷「表达式无法归约: +」，
    // 运行期 runStatement 拿到的实参也整个错位。
    if (argKind == ArgKind::Raw && s_extensionStatements.contains(line.functionName))
        argKind = ArgKind::Expressions;

    if (headToken.keyword == Key::DataTable) {
        const auto parts = splitTopLevelComma(remainder);
        const auto fail = [&] { line.isError = true; line.mutableErrMes() = "Invalid DT_COLUMN_OPTIONS arguments"; };
        for (int i = 0; i < parts.size(); ++i) {
            QString text = parts[i].trimmed();
            const bool isDefault = i >= 2;
            if (isDefault) {
                const int eq = topLevelEquals(text);
                const QString keyword = eq < 0 ? text : text.left(eq).trimmed();
                if (keyword.compare("DEFAULT", Qt::CaseInsensitive) != 0) {
                    fail();
                    // Preserve the supplied option slot for the count check.
                    line.arguments.append(Operand());
                    break;
                }
                // eratw uses DEFAULT, value. Keep DEFAULT = value for existing scripts.
                if (eq >= 0) {
                    text = text.mid(eq + 1).trimmed();
                } else if (i + 1 < parts.size()) {
                    text = parts[++i].trimmed();
                } else {
                    fail();
                    line.arguments.append(Operand());
                    break;
                }
            }
            Operand operand(text);
            if (resolve && !text.isEmpty()) operand.ast = resolve(text);
            if (parts.size() >= mn && (!operand.ast || (!isDefault && operand.ast->valueType() != OperandType::Str)))
                fail();
            if (isDefault) line.mutableColumnDefaults().append(operand.ast);
            line.arguments.append(operand);
        }
        return finalized(std::move(line), diagnostics);
    }

    // SK image layers have optional slots in the middle of the argument list.
    if (line.functionName == QLatin1String("SETIMAGELAYER")
        || line.functionName == QLatin1String("SETIMAGELAYERL")) {
        for (const QString& text : splitTopLevelComma(remainder.trimmed())) {
            Operand operand(text);
            if (text.isEmpty()) operand.omitted = true;
            else if (isFormArgument(text)) parseFormOperand(operand, text, resolve);
            else if (wholeQuoted(text)) parseQuotedOperand(operand, text);
            else if (resolve) operand.ast = resolve(text);
            line.arguments.append(std::move(operand));
        }
        return finalized(std::move(line), diagnostics);
    }

    // SP_PRINT_SHAPE reduces one whole expression per comma-delimited field.
    // Keep empty fields so a missing coordinate cannot shift the others.
    if (headToken.keyword == Key::PrintGraphic && headToken.mode<PrintGraphicKind>() == PrintGraphicKind::Rectangle) {
        for (const QString& text : splitTopLevelComma(remainder.trimmed())) {
            Operand operand(text);
            if (text.isEmpty()) operand.omitted = true;
            else if (resolve) operand.ast = resolve(text);
            line.arguments.append(std::move(operand));
        }
        return finalized(std::move(line), diagnostics);
    }

    // 单表达式参数（INT/STR/EXPRESSION/FORM_STR）：整行作为一个表达式
    // （C# 也是「取剩余全部词」），避免把 "LINECOUNT + 1" 拆成 3 个 token。
    if (argKind == ArgKind::IntExpression || argKind == ArgKind::StrExpression
        || argKind == ArgKind::Expression || argKind == ArgKind::FormStr) {
        QString rest = remainder.trimmed();
        // 对齐 C# ReduceArguments：逗号是「项」的终结符，行尾多余的逗号被忽略
        // （eraTW 中确有 `SIF <cond>,` 这种写法）
        while (rest.endsWith(QLatin1Char(','))) {
            rest.chop(1);
            rest = rest.trimmed();
        }
        if (!rest.isEmpty()) {
            Operand operand(rest);
            if (argKind == ArgKind::FormStr) {
                // The command schema determines FORM parsing before inspecting
                // leading syntax. A leading yen-at is only one part of the FORM,
                // and following text/interpolations belong to the same node.
                if (resolve) operand.ast = parseForm(rest, resolve);
            } else if (isFormArgument(rest)) {
                parseFormOperand(operand, rest, resolve);
            } else if (wholeQuoted(rest)) {
                parseQuotedOperand(operand, rest);
            } else if (rest.startsWith('%') || rest.startsWith('$')) {
                operand.isVariable = true;
            } else if (resolve) {
                operand.ast = resolve(rest);
            }
            line.arguments.append(operand);
            // 条件指令：整行归约为条件表达式（强类型校验用）
            if (isConditionInstruction(line.functionName) && resolve) {
                line.condition = resolve(rest);
            }
        }
        return finalized(std::move(line), diagnostics);
    }

    // ARRAYCOPY 两个参数都是完整字符串表达式。FORM 名字可能含有空格，
    // 因而不能像通用 Raw 参数那样再按空白切分。
    if (headToken.keyword == Key::Array && headToken.mode<ArrayKind>() == ArrayKind::Copy) {
        for (const QString& item : splitTopLevelComma(remainder)) {
            const QString text = item.trimmed();
            if (text.isEmpty()) continue;
            Operand operand(text);
            if (isFormArgument(text)) parseFormOperand(operand, text, resolve);
            else if (wholeQuoted(text)) parseQuotedOperand(operand, text);
            else if (resolve) operand.ast = resolve(text);
            line.arguments.append(operand);
        }
        return finalized(std::move(line), diagnostics);
    }

    // 逗号族（CALL/ForNext/Case/Expressions）：仅按顶层逗号切分；Raw：空白+逗号
    const QStringList tokens = splitOperands(remainder, argKind == ArgKind::Raw);
    for (const QString& token : tokens) {
        Operand operand(token);
        if (isFormArgument(token)) {
            parseFormOperand(operand, token, resolve);
        } else if (wholeQuoted(token)) {
            parseQuotedOperand(operand, token);
        } else if (token.startsWith('%') || token.startsWith('$')) {
            operand.isVariable = true;
        } else if (token != QLatin1String(",") && token != QLatin1String(":")) {
            if (resolve && argKind != ArgKind::Case
                && !(argKind == ArgKind::Times && line.arguments.size() >= 2))
                operand.ast = resolve(token);
        }
        line.arguments.append(operand);
    }
    if (argKind == ArgKind::Case) {
        buildCaseClauses(line, resolve);
        // markLoadComplete rebuilds these clauses in their owning function scope.
    }

    // 条件指令：用「原始整行文本」作为条件表达式归约（保留引号等字面量）
    if (isConditionInstruction(line.functionName)) {
        const QString cond = remainder.trimmed();
        if (resolve && !cond.isEmpty()) line.condition = resolve(cond);
    }

    // 未知指令名：Emuera 对未登记的命令字会报错；这里留痕（含原行文本）。
    // 扩展语句（注册类 reg() 注入，registerExtensionStatement）不算未识别 ——
    // 扩展默认全启用，登记过的名字是已认识的扩展。
    if (!knownHead) {
        // C# LogicalLineParser rejects an unknown bare identifier at EOL.
        const bool bareUnknown = remainder.trimmed().isEmpty();
        line.isError = bareUnknown;
        line.mutableErrMes() = bareUnknown
            ? QCoreApplication::translate("ParseDiagnostics", "无法解析的行: %1").arg(line.functionName)
            : QCoreApplication::translate("ParseDiagnostics", "未识别的指令: %1").arg(line.functionName);
        if (diagnostics) {
            // 结构化定位（LSP/MCP 直接可用）：LSP 要 0 基 (行, 列) + 长度，MCP 要数字。
            // AstBuilder 没有 token 列号（Word 只带类别+文本），但指令名就是本行的
            // **首个 token**，故 列 = 缩进 + 1、跨度 = 指令名长度 —— 足够精确，
            // 且无需为了一个列号去改词法模型。
            const int indent = raw.indexOf(trimmed);
            const int column1 = (indent >= 0 ? indent : 0) + 1;
            diagnostics->add(bareUnknown ? DiagSeverity::Error : DiagSeverity::Warning, DiagCode::kUnknownInstruction,
                             position.filename, position.lineNumber, column1,
                             line.functionName.size(),
                             line.errMes(), trimmed.left(80));
        }
    }

    return finalized(std::move(line), diagnostics);
}

namespace {
// 顶层逗号切分（跳过引号与括号嵌套）—— 供 CASE 的参数列表使用
QStringList splitCaseArgs(const QString& text) {
    return splitTopLevelComma(text);
}
// CASE 臂解析（对齐 C# CASE_ArgumentBuilder）：只认引号/括号外的 IS / TO。
// perf：CASE 行装载后不可变，结果缓存在 LogicalLine::caseCache —— 首次
// caseMatches 时解析一次（含 expressionAst 预解析），之后直接复用。
// 此前每字符 × 每 CASE 臂都要重新 splitCaseArgs + expressionAst，是 eraTW
// 地图逐字符 SELECTCASE 热路径上的最大热点。
} // namespace

void AstBuilder::buildCaseClauses(const LogicalLine& caseLine, const AstResolver& resolve)
{
    caseLine.caseCache.clear();
    QString spec = StrFormParser::stripComment(caseLine.raw).trimmed();
    // 去掉前导 'CASE'
    if (spec.left(4).compare(QLatin1String("CASE"), Qt::CaseInsensitive) == 0) {
        spec = spec.mid(4);
    }
    spec = spec.trimmed();

    for (const QString& part : splitCaseArgs(spec)) {
        const QString t = part.trimmed();
        if (t.isEmpty()) continue;
        CaseClause clause;
        // `CASE IS >= n` / `CASE IS>=n`：'IS' 之后允许没有空白。
        // eraTW 的 M_KOJO_K17_イベント.ERB 就写 `CASE IS>=K17C_思慕诶嘿嘿`；
        // 旧代码要求 t[2] 是空白，于是整段 `IS>=…` 落到 Equal 臂，
        // 既解析不出表达式（新解析器把裸 IS 判为无效标识符 -> 「表达式无法归约」），
        // 该 CASE 臂也永远不命中。判据改为「IS 后面不是标识符字符」。
        const bool startsWithIs = t.size() > 2
            && t.left(2).compare("IS", Qt::CaseInsensitive) == 0
            && !t.at(2).isLetterOrNumber();
        if (startsWithIs) {
            const QString rest = t.mid(2).trimmed();
            static constexpr std::pair<QLatin1StringView, TokenType> ops[] = {
                {QLatin1StringView("<="), TokenType::LESS_EQUAL}, {QLatin1StringView(">="), TokenType::GREATER_EQUAL},
                {QLatin1StringView("=="), TokenType::EQUALS}, {QLatin1StringView("!="), TokenType::NOT_EQUALS},
                {QLatin1StringView("<"), TokenType::LESS_THAN}, {QLatin1StringView(">"), TokenType::GREATER_THAN},
            };
            bool opMatched = false;
            for (const auto& [text, op] : ops) {
                if (!rest.startsWith(text)) continue;
                clause.kind = CaseClause::Kind::IsOp;
                clause.op = op;
                clause.textA = rest.mid(text.size()).trimmed();
                opMatched = true;
                break;
            }
            if (!opMatched) continue;   // 与原实现一致：无操作数的 IS 臂被忽略
        } else {
            int to = -1, depth = 0;
            for (int i = 0; i < t.size(); ++i) {
                const QChar c = t[i];
                const int span = StrFormParser::expressionSpanEnd(t, i);
                if (span > i) { i = span - 1; continue; }
                if (c == '(' || c == '[') ++depth;
                if (c == ')' || c == ']') --depth;
                if (depth == 0 && i > 0 && i + 2 < t.size() && t[i-1].isSpace()
                    && t.mid(i, 2).compare("TO", Qt::CaseInsensitive) == 0 && t[i+2].isSpace()) {
                    to = i;
                    break;
                }
            }
            if (to >= 0) {
                clause.kind = CaseClause::Kind::Range;
                clause.textA = t.left(to).trimmed();
                clause.textB = t.mid(to + 2).trimmed();
            } else {
                clause.kind = CaseClause::Kind::Equal;
                clause.textA = t;
            }
        }
        if (resolve) {
            clause.astA = resolve(clause.textA);
            if (clause.kind == CaseClause::Kind::Range)
                clause.astB = resolve(clause.textB);
        }
        // 纯字符串字面量（无转义 / 无 %..% 形式）预存字面值：匹配期直接 QString 比较
        if (clause.kind == CaseClause::Kind::Equal) {
            const QString& s = clause.textA;
            if (s.size() >= 2 && s.startsWith(QLatin1Char('"'))
                && s.endsWith(QLatin1Char('"'))) {
                bool simple = true;
                for (int i = 1; i + 1 < s.size(); ++i) {
                    const QChar c = s.at(i);
                    if (c == QLatin1Char('"') || c == QLatin1Char('\\')
                        || c == QLatin1Char('%')) {
                        simple = false;
                        break;
                    }
                }
                if (simple) {
                    clause.isSimpleStr = true;
                    clause.strLiteral = s.mid(1, s.size() - 2);
                }
            }
        }
        caseLine.caseCache.append(clause);
    }
    caseLine.caseCacheReady = true;
}

QStringList AstBuilder::assignmentValues(const QString& text) {
    QStringList values;
    int start = 0;
    while (true) {
        const int end = StrFormParser::findTopLevel(text, ',', start, -1);
        if (end < 0) {
            const QString value = text.mid(start).trimmed();
            if (!value.isEmpty() || values.isEmpty()) values.append(value);
            return values;
        }
        values.append(text.mid(start, end-start).trimmed());
        start = end + 1;
    }
}
