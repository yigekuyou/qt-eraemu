#ifndef ERAENGINE_RUNNER_INSTRUCTION_H
#define ERAENGINE_RUNNER_INSTRUCTION_H

#include <algorithm>
#include <array>
#include <string_view>
#include <unordered_map>
#include <QString>
#include <QStringView>
#include "word.h"

enum class RunnerInstruction : unsigned char {
    Other,
    THROW,
    RESTART,
    SIF,
    REPEAT,
    DO,
    LOOP,
    REND,
    WHILE,
    WEND,
    FOR,
    NEXT,
    BREAK,
    CONTINUE,
    QUIT,
    QUIT_AND_RESTART,
    FORCE_QUIT,
    FORCE_QUIT_AND_RESTART,
    GOTO,
    CALLEVENT,
    TRYCALLEVENT,
    CALL,
    TRYCALL,
    CALLFORM,
    TRYCALLFORM,
    TRYCCALL,
    TRYCCALLFORM,
    StringCall,
    JUMP,
    TRYJUMP,
    JUMPFORM,
    TRYJUMPFORM,
    GOTOFORM,
    TRYGOTO,
    TRYGOTOFORM,
    TRYCJUMP,
    TRYCJUMPFORM,
    TRYCGOTO,
    TRYCGOTOFORM,
    TRYCALLLIST,
    TRYJUMPLIST,
    TRYGOTOLIST,
    GOTOLIST,
    FUNC,
    ENDFUNC,
    TRYCALLF,
    TRYCALLFORMF,
    CALLF,
    CALLFORMF,
    RETURNFORM,
    RETURN,
    RETURNF,
    SWAP,
    SWAPVAR,
    ARRAYCOPY,
    ARRAYSHIFT,
    ARRAYREMOVE,
    ARRAYSORT,
    WAIT,
    WAITANYKEY,
    FORCEWAIT,
    INPUT,
    ONEINPUT,
    INPUTS,
    ONEINPUTS,
    INPUTANY,
    BINPUT,
    BINPUTS,
    ONEBINPUT,
    ONEBINPUTS,
    INPUTMOUSEKEY,
    TINPUT,
    TINPUTS,
    TONEINPUT,
    TONEINPUTS,
    AWAIT,
    TWAIT,
    BEGIN,
    FORCE_BEGIN,
    LOADDATA,
    SAVEGAME,
    LOADGAME,
    CALLTRAIN,
    STOPCALLTRAIN,
    DOTRAIN,
    StrData,
    PrintData,

    If,
    ElseIf,
    Else,
    EndIf,
    SelectCase,
    Case,
    CaseElse,
    EndSelect,
    Catch,
    EndCatch,
    Assert,
    SkipLog,
};

struct BareRunnerEntry { std::u16string_view name; RunnerInstruction instruction; };
inline constexpr auto kBareRunnerInstructions = std::to_array<BareRunnerEntry>({
    {u"THROW", RunnerInstruction::THROW},
    {u"RESTART", RunnerInstruction::RESTART},
    {u"SIF", RunnerInstruction::SIF},
    {u"REPEAT", RunnerInstruction::REPEAT},
    {u"DO", RunnerInstruction::DO},
    {u"LOOP", RunnerInstruction::LOOP},
    {u"REND", RunnerInstruction::REND},
    {u"WHILE", RunnerInstruction::WHILE},
    {u"WEND", RunnerInstruction::WEND},
    {u"FOR", RunnerInstruction::FOR},
    {u"NEXT", RunnerInstruction::NEXT},
    {u"BREAK", RunnerInstruction::BREAK},
    {u"CONTINUE", RunnerInstruction::CONTINUE},
    {u"SWAP", RunnerInstruction::SWAP},
    {u"SWAPVAR", RunnerInstruction::SWAPVAR},
    {u"IF", RunnerInstruction::If},
    {u"ELSEIF", RunnerInstruction::ElseIf},
    {u"ELSE", RunnerInstruction::Else},
    {u"SELECTCASE", RunnerInstruction::SelectCase},
    {u"CASE", RunnerInstruction::Case},
    {u"CASEELSE", RunnerInstruction::CaseElse},
    {u"CATCH", RunnerInstruction::Catch},
    {u"ASSERT", RunnerInstruction::Assert},
    {u"SKIPLOG", RunnerInstruction::SkipLog},
});

// Classification belongs to loading, never to instruction execution.
[[nodiscard]] inline RunnerInstruction classifyRunnerInstruction(const QString& name, InstructionToken token) {
    using Op = RunnerInstruction;
    using Key = InstructionKeyword;
    using Suffix = InstructionSuffix;
    const bool trying = token.prefix == InstructionPrefix::Try;
    const bool catching = token.prefix == InstructionPrefix::TryCatch;
    const bool form = token.has(Suffix::Form);
    switch (token.keyword) {
    case Key::Call:
        if (token.has(Suffix::Sharp)) return Op::Other; // host extension dispatcher
        if (token.has(Suffix::List)) return Op::TRYCALLLIST;
        if (token.has(Suffix::StringTarget)) return Op::StringCall;
        if (token.has(Suffix::Event)) return trying ? Op::TRYCALLEVENT : Op::CALLEVENT;
        if (token.has(Suffix::Method)) {
            if (trying) return form ? Op::TRYCALLFORMF : Op::TRYCALLF;
            return form ? Op::CALLFORMF : Op::CALLF;
        }
        if (catching) return form ? Op::TRYCCALLFORM : Op::TRYCCALL;
        if (trying) return form ? Op::TRYCALLFORM : Op::TRYCALL;
        return form ? Op::CALLFORM : Op::CALL;
    case Key::Jump:
        if (token.has(Suffix::List)) return Op::TRYJUMPLIST;
        if (token.has(Suffix::StringTarget)) return Op::StringCall;
        if (catching) return form ? Op::TRYCJUMPFORM : Op::TRYCJUMP;
        if (trying) return form ? Op::TRYJUMPFORM : Op::TRYJUMP;
        return form ? Op::JUMPFORM : Op::JUMP;
    case Key::Goto:
        if (token.has(Suffix::List)) return trying ? Op::TRYGOTOLIST : Op::GOTOLIST;
        if (catching) return form ? Op::TRYCGOTOFORM : Op::TRYCGOTO;
        if (trying) return form ? Op::TRYGOTOFORM : Op::TRYGOTO;
        return form ? Op::GOTOFORM : Op::GOTO;
    case Key::Func: return Op::FUNC;
    case Key::Data:
        if (token.prefix == InstructionPrefix::Load) return Op::LOADDATA;
        break;
    case Key::Game:
        return token.prefix == InstructionPrefix::Save ? Op::SAVEGAME : Op::LOADGAME;
    case Key::Array:
        switch (token.mode<ArrayKind>()) {
        case ArrayKind::Copy: return Op::ARRAYCOPY;
        case ArrayKind::Shift: return Op::ARRAYSHIFT;
        case ArrayKind::Remove: return Op::ARRAYREMOVE;
        case ArrayKind::Sort: return Op::ARRAYSORT;
        case ArrayKind::MultiSort: return Op::Other;
        }
        break;
    case Key::Return:
        if (form) return Op::RETURNFORM;
        return token.has(Suffix::Method) ? Op::RETURNF : Op::RETURN;
    case Key::Input: {
        const bool str = token.has(Suffix::String);
        switch (token.mode<InputKind>()) {
        case InputKind::Normal: return str ? Op::INPUTS : Op::INPUT;
        case InputKind::One: return str ? Op::ONEINPUTS : Op::ONEINPUT;
        case InputKind::Button: return str ? Op::BINPUTS : Op::BINPUT;
        case InputKind::OneButton: return str ? Op::ONEBINPUTS : Op::ONEBINPUT;
        case InputKind::Any: return Op::INPUTANY;
        case InputKind::MouseKey: return Op::INPUTMOUSEKEY;
        case InputKind::Timed: return str ? Op::TINPUTS : Op::TINPUT;
        case InputKind::TimedOne: return str ? Op::TONEINPUTS : Op::TONEINPUT;
        }
        break;
    }
    case Key::Wait:
        if (token.prefix == InstructionPrefix::Force) return Op::FORCEWAIT;
        switch (token.mode<WaitKind>()) {
        case WaitKind::Normal: return Op::WAIT;
        case WaitKind::AnyKey: return Op::WAITANYKEY;
        case WaitKind::Timed: return Op::TWAIT;
        case WaitKind::Async: return Op::AWAIT;
        }
        break;
    case Key::Begin: return token.prefix == InstructionPrefix::Force ? Op::FORCE_BEGIN : Op::BEGIN;
    case Key::Quit:
        if (token.mode<QuitKind>() == QuitKind::Restart)
            return token.prefix == InstructionPrefix::Force ? Op::FORCE_QUIT_AND_RESTART : Op::QUIT_AND_RESTART;
        return token.prefix == InstructionPrefix::Force ? Op::FORCE_QUIT : Op::QUIT;
    case Key::BlockEnd:
        switch (token.mode<BlockEndKind>()) {
        case BlockEndKind::If: return Op::EndIf;
        case BlockEndKind::Select: return Op::EndSelect;
        case BlockEndKind::Catch: return Op::EndCatch;
        case BlockEndKind::Func: return Op::ENDFUNC;
        default: return Op::Other;
        }
    case Key::Train:
        if (token.prefix == InstructionPrefix::Stop) return Op::STOPCALLTRAIN;
        switch (token.mode<TrainKind>()) {
        case TrainKind::Call: return Op::CALLTRAIN;
        case TrainKind::Do: return Op::DOTRAIN;
        }
        break;
    case Key::PrintData: return Op::PrintData;
    case Key::StrData: return Op::StrData;
    default: break;
    }
    // 名称 → 指令的静态索引：装载期**每行**都要判一次（eraTW 2.1M 行，
    // 解析与合并各一趟），原先线性 find_if 每行 ~100 次字符串比较，
    // 实测占合并阶段 3.4s/9.0s。改成一次哈希查找，映射表逐字不变。
    static const std::unordered_map<std::u16string_view, RunnerInstruction> index = [] {
        std::unordered_map<std::u16string_view, RunnerInstruction> m;
        m.reserve(kBareRunnerInstructions.size());
        for (const auto& entry : kBareRunnerInstructions) m.emplace(entry.name, entry.instruction);
        return m;
    }();
    // utf16() 在部分 Qt 配置下返回 const ushort*：与 char16_t 同宽同表示。
    const char16_t* chars = reinterpret_cast<const char16_t*>(name.utf16());
    const auto it = index.find(std::u16string_view(chars, static_cast<size_t>(name.size())));
    return it == index.end() ? RunnerInstruction::Other : it->second;
}

#endif
