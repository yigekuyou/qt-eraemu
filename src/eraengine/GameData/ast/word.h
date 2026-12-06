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
#ifndef AST_WORD_H
#define AST_WORD_H

#include <QString>
#include <QList>
#include <QStringView>
#include <bit>
#include <utility>
#include "operand_type.h"
#include "ExtensionApi/ast_token.h"

// ---------------------------------------------------------------------------
// Word / WordCollection —— 词法 token 模型
//
// 对齐 C# Emuera 的 Sub/Word.cs 与 Sub/WordCollection.cs：
//   * LexicalAnalyzer 把一行切成 Word 序列（WordCollection）；
//   * 每个 Word 带一个类别（标识符 / 字面量 / 运算符 / 符号 / 格式化串 / 宏 …）；
//   * LogicalLine 保留整行原始 WordCollection（C# 的 argprimitive）以便二次编译。
//
// 本 C++ 实现只保留「行 -> token」所需的最小信息（类别 + 文本），
// 供 AstBuilder 归类与表达式归约使用。
// ---------------------------------------------------------------------------
enum class WordKind {
    Identifier,   // 变量名 / 指令名 / 函数名
    Number,       // 整数字面量
    String,       // "..." 字符串字面量
    Operator,     // + - * / == 等
    Symbol,       // ( ) [ ] , : 等
    StrForm,      // '...'/格式化串 { ... }（保留，用于后续 StrForm 解析）
    Macro,        // 宏展开结果
    Term          // 无法归类的词（原样保留）
};

// Compound command head. The source spelling stays available separately.
#ifndef EMUERA_INSTRUCTION_TOKEN_BITS
#define EMUERA_INSTRUCTION_TOKEN_BITS 64
#endif
#if EMUERA_INSTRUCTION_TOKEN_BITS == 64
using InstructionTokenWord = quint64;
#elif EMUERA_INSTRUCTION_TOKEN_BITS == 32
using InstructionTokenWord = quint32;
#else
#error EMUERA_INSTRUCTION_TOKEN_BITS must be 32 or 64
#endif

enum class InstructionKeyword : InstructionTokenWord {
    Other, Print, Input, Call, Jump, Goto, Func, Return, Data, DrawLine,
    Str, StrLen, Put, EncodeToUni, Var, Substring, StrFind, CharAt,
    PrintData, StrData, PrintButton, Html, Wait, Begin, Train, Tooltip, Font, Bit, Extension,
    PrintStatus, PrintGraphic, Color, Audio, BgImage, Button, Column, Chara,
    Global, Stain, Line, TextBox, Memory, Quit, Kana, BlockEnd, DataTable,
    Bare, // Exact standalone command. LogicalLine::functionName identifies it;
          // 降低成 IR 后由 Instruction::command 承载同一判定（GameProc/command_id.h）。
    Game, Array,
    Count,
};
enum class InstructionPrefix : InstructionTokenWord {
    None, Debug, Try, TryCatch, Force, Set, Reset, Clear, Invert, Play, Stop, Exist,
    Add, Del, Copy, Swap, Pickup, Sort, End, Html, Tooltip, Print, Column, Custom,
    Remove, DataTable, Save, Load, Array, Count,
};
enum class InstructionSuffix : quint32 {
    None = 0,
    NoFocus = 1 << 0, PrintSingle = 1 << 1, PrintPlain = 1 << 2,
    Form = 1 << 3, String = 1 << 4, Values = 1 << 5,
    PadLeft = 1 << 6, PadRight = 1 << 7, Kana = 1 << 8, DefaultColor = 1 << 9,
    ContinueLine = 1 << 10, Newline = 1 << 11, WaitInput = 1 << 12,
    // These suffixes occupy a single choice in the 32-bit layout.
    Method = 1 << 13, StringTarget = 1 << 14, Event = 1 << 15,
    Unicode = 1 << 16, Size = 1 << 17, List = 1 << 18, Sharp = 1 << 19,
    ByName = 1 << 20, Volume = 1 << 21, Ex = 1 << 22, OneInput = 1 << 23,
};
inline constexpr char16_t instructionSizeSuffix[] = u"SIZE";

enum class InstructionAlignment { Default, Right, Left };
enum class InputKind { Normal, Button, Any, MouseKey, Timed };
enum class WaitKind { Key, Timed, Async };
enum class TrainKind { Call, Do };
enum class HtmlKind { Print, Island, IslandClear, TagSplit };
enum class TooltipKind { Color, Delay, Duration, Font, FontSize, Custom, Format, Image };
enum class FontKind { Regular = 0, Bold = 1, Italic = 2, Strike = 4, Underline = 8, Style, Name };
enum class PrintStatusKind { Ability, Talent, Mark, Experience, Palam, Item, ShopItem };
enum class PrintGraphicKind { Image, Rectangle, Space };
enum class ColorKind { Foreground, Background };
enum class AudioKind { Bgm, Sound };
enum class ColumnKind { BgColor, Clear, Color, Create, Direction, Move, Resize, Wait, Print };
enum class CharaKind { Normal, Copy, Default, Special, Void, All };
enum class ArrayKind { Copy, Shift, Remove, Sort, MultiSort };
enum class QuitKind { Normal, Restart };
enum class ButtonKind { Break };
enum class BlockEndKind { If, Select, Catch, Func, Data, List, NoSkip };

struct InstructionToken {
    static_assert(static_cast<InstructionTokenWord>(InstructionKeyword::Count) <= (1u << 6));
    static_assert(static_cast<InstructionTokenWord>(InstructionPrefix::Count) <= (1u << 5));
    static constexpr int suffixBits = EMUERA_INSTRUCTION_TOKEN_BITS - 6 - 5 - 4;

    InstructionKeyword keyword : 6;
    InstructionPrefix prefix : 5;
    InstructionTokenWord suffixes : suffixBits;
    InstructionTokenWord variant : 4;

    constexpr InstructionToken()
        : keyword(InstructionKeyword::Other), prefix(InstructionPrefix::None), suffixes(static_cast<InstructionTokenWord>(InstructionSuffix::None)), variant(0) {}

    static InstructionToken input(InputKind kind = InputKind::Normal, bool string = false) {
        InstructionToken token;
        token.keyword = InstructionKeyword::Input;
        token.variant = static_cast<InstructionTokenWord>(kind);
        if (string) token.add(InstructionSuffix::String);
        return token;
    }

    static InstructionToken keyWait() {
        InstructionToken token;
        token.keyword = InstructionKeyword::Wait;
        token.variant = static_cast<InstructionTokenWord>(WaitKind::Key);
        return token;
    }

    bool operator==(const InstructionToken&) const = default;
    template<class T> T mode() const { return static_cast<T>(variant); }
    bool isBlockEnd(BlockEndKind end) const { return keyword == InstructionKeyword::BlockEnd && mode<BlockEndKind>() == end; }
    bool isDataConsumer() const {
        return keyword == InstructionKeyword::PrintData || keyword == InstructionKeyword::StrData;
    }
    bool isCallList() const {
        return (keyword == InstructionKeyword::Call || keyword == InstructionKeyword::Jump
                || keyword == InstructionKeyword::Goto) && has(InstructionSuffix::List);
    }
    void add(InstructionSuffix suffix) {
        const auto flag = static_cast<quint32>(suffix);
        if constexpr (EMUERA_INSTRUCTION_TOKEN_BITS == 32) {
            if (flag > independentFlags) {
                const auto choice = suffixChoice(flag);
                Q_ASSERT((static_cast<quint32>(suffixes) >> independentBits) == 0 || (static_cast<quint32>(suffixes) >> independentBits) == choice);
                suffixes = (suffixes & independentFlags) | (choice << independentBits);
                return;
            }
        }
        suffixes |= flag;
    }
    bool has(InstructionSuffix suffix) const {
        if (suffix == InstructionSuffix::None) return suffixes == 0;
        const auto flag = static_cast<quint32>(suffix);
        if constexpr (EMUERA_INSTRUCTION_TOKEN_BITS == 32) {
            if (flag > independentFlags) return (static_cast<quint32>(suffixes) >> independentBits) == suffixChoice(flag);
        }
        return (suffixes & flag) != 0;
    }
    [[nodiscard]] InstructionAlignment alignment() const {
        if (has(InstructionSuffix::PadLeft)) return InstructionAlignment::Right;
        if (has(InstructionSuffix::PadRight)) return InstructionAlignment::Left;
        return InstructionAlignment::Default;
    }
    bool isFormCallTarget() const { return keyword == InstructionKeyword::Func || has(InstructionSuffix::Form); }

private:
    static constexpr unsigned independentBits = 13;
    static constexpr quint32 independentFlags = (1u << independentBits) - 1;
    static_assert(std::countr_zero(static_cast<quint32>(InstructionSuffix::OneInput)) - independentBits + 1 < 16);
    static constexpr unsigned suffixChoice(quint32 flag) {
        return std::countr_zero(flag) - independentBits + 1;
    }
};
static_assert(sizeof(InstructionToken) * 8 == EMUERA_INSTRUCTION_TOKEN_BITS);

// Known typed families share the S/F spelling rules. A type suffix is only
// interpreted after the caller has recognized a base keyword.
[[nodiscard]] inline OperandType operandSuffixType(QStringView suffix) {
    switch (emuera::extension::typeFromSuffix(suffix)) {
    case emuera::extension::ValueType::Int: return OperandType::Int;
    case emuera::extension::ValueType::Float: return OperandType::Float;
    case emuera::extension::ValueType::Str: return OperandType::Str;
    case emuera::extension::ValueType::Unknown: return OperandType::Unknown;
    }
    return OperandType::Unknown;
}

struct TypedWordToken {
    QLatin1StringView base;
    OperandType type;

    [[nodiscard]] QString spelling() const {
        using emuera::extension::ValueType;
        return emuera::extension::typedSpelling(base.toString(), type == OperandType::Float ? ValueType::Float
                                              : type == OperandType::Str ? ValueType::Str : ValueType::Int);
    }
};

enum class SlotKeyword { Other, Local, Arg, Result };
struct SlotToken {
    SlotKeyword keyword = SlotKeyword::Other;
    OperandType type = OperandType::Unknown;
};

[[nodiscard]] inline SlotToken tokenizeSlot(QStringView name) {
    for (const auto& [base, keyword] : {
             std::pair{QLatin1String("LOCAL"), SlotKeyword::Local},
             std::pair{QLatin1String("ARG"), SlotKeyword::Arg},
             std::pair{QLatin1String("RESULT"), SlotKeyword::Result}}) {
        if (!name.startsWith(base, Qt::CaseInsensitive)) continue;
        const OperandType type = operandSuffixType(name.sliced(base.size()));
        if (isKnown(type)) return {keyword, type};
    }
    return {};
}

// Sharp directives combine a declaration keyword with the operand type (S/F).
// Keep the source head and its length for diagnostics and extracting the payload.
enum class SharpKeyword { Other, Dim, Function, Local, Global, Private, Single, Pri, Later, Only };
struct SharpToken {
    SharpKeyword keyword = SharpKeyword::Other;
    InstructionSuffix suffix = InstructionSuffix::None;
    OperandType type = OperandType::Unknown;
    QStringView head;
    QStringView arguments;
};

[[nodiscard]] inline SharpToken tokenizeSharp(QStringView text) {
    text = text.trimmed();
    if (!text.startsWith(u'#')) return {};
    text = text.sliced(1);
    qsizetype end = 0;
    while (end < text.size() && !text[end].isSpace() && text[end] != u';') ++end;
    SharpToken token;
    token.head = text.first(end);
    token.arguments = text.sliced(end).trimmed();
    const auto equals = [](QStringView a, QLatin1StringView b) {
        return a.compare(b, Qt::CaseInsensitive) == 0;
    };
    for (const auto& [base, keyword] : {
             std::pair{QLatin1String("DIM"), SharpKeyword::Dim},
             std::pair{QLatin1String("FUNCTION"), SharpKeyword::Function},
             std::pair{QLatin1String("LOCAL"), SharpKeyword::Local},
             std::pair{QLatin1String("GLOBAL"), SharpKeyword::Global}}) {
        if (!token.head.startsWith(base, Qt::CaseInsensitive)) continue;
        QStringView suffix = token.head.sliced(base.size());
        if (keyword == SharpKeyword::Local) {
            constexpr QStringView sizeSuffix(instructionSizeSuffix);
            if (!suffix.endsWith(sizeSuffix, Qt::CaseInsensitive)) continue;
            suffix = suffix.chopped(sizeSuffix.size());
        }
        const OperandType type = operandSuffixType(suffix);
        if (!isKnown(type) || (keyword == SharpKeyword::Global && type == OperandType::Float)) continue;
        token.keyword = keyword;
        token.type = type;
        if (keyword == SharpKeyword::Local) token.suffix = InstructionSuffix::Size;
        return token;
    }
    if (equals(token.head, QLatin1String("PRIVATE"))) {
        token.keyword = SharpKeyword::Private;
        token.type = OperandType::Int;
    } else if (equals(token.head, QLatin1String("SINGLE"))) token.keyword = SharpKeyword::Single;
    else if (equals(token.head, QLatin1String("PRI"))) token.keyword = SharpKeyword::Pri;
    else if (equals(token.head, QLatin1String("LATER"))) token.keyword = SharpKeyword::Later;
    else if (equals(token.head, QLatin1String("ONLY"))) token.keyword = SharpKeyword::Only;
    return token;
}

struct Word {
    WordKind kind = WordKind::Term;
    QString  text;         // 规范化文本（字符串为去掉引号后的内容）
    QString  raw;          // 原始文本（含引号 / % 等）
    bool     quoted = false;   // 是否来自引号字面量

    Word() = default;
    Word(WordKind k, const QString& t, const QString& r = QString(), bool q = false)
        : kind(k), text(t), raw(r.isEmpty() ? t : r), quoted(q) {}

    bool isOperator() const { return kind == WordKind::Operator; }
    bool isSymbol() const { return kind == WordKind::Symbol; }
    bool isIdentifier() const { return kind == WordKind::Identifier; }
};

// C# WordCollection：一个可前进游标的 Word 序列。
class WordCollection {
public:
    WordCollection() = default;
    explicit WordCollection(QList<Word> words) : m_words(std::move(words)) {}

    void add(const Word& w) { m_words.append(w); }
    void addWord(WordKind k, const QString& text, const QString& raw = QString(), bool quoted = false) {
        m_words.append(Word(k, text, raw, quoted));
    }

    const QList<Word>& words() const { return m_words; }
    int size() const { return m_words.size(); }
    bool isEmpty() const { return m_words.isEmpty(); }
    bool hasNext() const { return m_cursor < m_words.size(); }
    int cursor() const { return m_cursor; }
    void reset() { m_cursor = 0; }

    const Word& peek() const {
        static const Word empty;
        return (m_cursor < m_words.size()) ? m_words.at(m_cursor) : empty;
    }

    Word next() {
        if (m_cursor >= m_words.size()) {
            return Word();
        }
        return m_words.at(m_cursor++);
    }

    // 剩余文本（原始 token 以空格连接），用于把整行还原为可求值表达式。
    QString remainingText() const {
        QString out;
        for (int i = m_cursor; i < m_words.size(); ++i) {
            if (!out.isEmpty()) out += ' ';
            out += m_words.at(i).raw;
        }
        return out;
    }

private:
    QList<Word> m_words;
    int m_cursor = 0;
};

#endif // AST_WORD_H
