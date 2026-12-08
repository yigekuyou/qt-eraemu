/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef ERAENGINE_GAMEPROC_EFFECT_SUMMARY_H
#define ERAENGINE_GAMEPROC_EFFECT_SUMMARY_H

#include "ast/build/ast_builder.h"
#include "ast/model/logical_line.h"

#include <QSet>

namespace astanalysis {

// Effects that are not represented by explicit VariableNode accesses. Unknown
// storage effects are the top element: consumers must invalidate state or
// reject transformations that require a complete access set.
struct EffectSummary {
    QSet<QString> implicitReads;
    QSet<QString> implicitWrites;
    bool unknownStorage = false;
    bool hostEffects = false;

    [[nodiscard]] bool pure() const {
        return !unknownStorage && !hostEffects && implicitReads.isEmpty() && implicitWrites.isEmpty();
    }
};

inline EffectSummary expressionEffects(const FunctionNode& function) {
    if (function.isUserFunction() || !function.builtinSpec()) return {{}, {}, true, true};

    // Reviewed scalar operations with no hidden variable or host effects. Keep
    // this list deliberately small; signatures and BuiltinOp alone do not prove
    // purity (extensions and many native functions write RESULT/host state).
    switch (function.builtinSpec()->op) {
    case BuiltinOp::Abs: case BuiltinOp::Min: case BuiltinOp::Max:
    case BuiltinOp::Limit: case BuiltinOp::InRange:
    case BuiltinOp::StrLen: case BuiltinOp::StrLenU:
        return {};
    default:
        return {{}, {}, true, true};
    }
}

// The instruction's ordinary storage accesses are collected from its AST.
// This summary covers implicit system-slot accesses only. Any unlisted
// instruction remains unknown so callers retain the existing conservative path.
inline EffectSummary instructionEffects(const LogicalLine& line, bool repeatLatch = false) {
    EffectSummary effects;
    if (!line.assignOperator.isEmpty()) return effects;
    switch (line.runnerInstruction) {
    case RunnerInstruction::SIF: case RunnerInstruction::If: case RunnerInstruction::ElseIf:
    case RunnerInstruction::Else: case RunnerInstruction::EndIf:
    case RunnerInstruction::SelectCase: case RunnerInstruction::Case: case RunnerInstruction::CaseElse:
    case RunnerInstruction::EndSelect:
    case RunnerInstruction::DO: case RunnerInstruction::WHILE:
    case RunnerInstruction::WEND: case RunnerInstruction::CONTINUE: case RunnerInstruction::BREAK:
    case RunnerInstruction::GOTO: case RunnerInstruction::TRYGOTO: case RunnerInstruction::TRYCGOTO:
    case RunnerInstruction::RESTART: case RunnerInstruction::Catch: case RunnerInstruction::EndCatch:
    case RunnerInstruction::THROW:
    case RunnerInstruction::Assert: case RunnerInstruction::QUIT: case RunnerInstruction::FORCE_QUIT:
        return effects;
    case RunnerInstruction::REPEAT:
        effects.implicitWrites.insert(QStringLiteral("COUNT"));
        break;
    case RunnerInstruction::REND:
        effects.implicitReads.insert(QStringLiteral("COUNT"));
        effects.implicitWrites.insert(QStringLiteral("COUNT"));
        break;
    case RunnerInstruction::LOOP:
        if (repeatLatch) {
            effects.implicitReads.insert(QStringLiteral("COUNT"));
            effects.implicitWrites.insert(QStringLiteral("COUNT"));
        }
        break;
    case RunnerInstruction::RETURN: case RunnerInstruction::RETURNF:
        if (!line.instructionToken.has(InstructionSuffix::Method))
            effects.implicitWrites.insert(QStringLiteral("RESULT"));
        break;
    case RunnerInstruction::RETURNFORM:
        if (!line.arguments.isEmpty()) effects.implicitWrites.insert(QStringLiteral("RESULTS"));
        break;
    case RunnerInstruction::CALL: case RunnerInstruction::TRYCALL: case RunnerInstruction::TRYCCALL:
        // The call graph accounts for a resolved callee's effects. The call
        // itself still needs a barrier in analyses that do not follow that edge.
        effects.unknownStorage = !line.staticCallee();
        effects.hostEffects = true;
        break;
    default: {
        const auto print = AstBuilder::printInfo(line);
        // Ordinary output touches the host, but its storage accesses come
        // from parsed expressions. FORMS reparses text at runtime.
        effects.unknownStorage = print.mode == AstBuilder::PrintArgMode::NotPrint
            || print.forms || print.waitInput;
        effects.hostEffects = true;
        break;
    }
    }
    return effects;
}

} // namespace astanalysis

#endif
