/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "execution_ir.h"

#include "jump_markings.h"
#include "program_analysis.h"
#include "script_data.h"

namespace execution {
namespace {
using Op = RunnerInstruction;

Test specializeTest(const LogicalLine& line, bool specialize) {
    const auto* expr = line.condition.data();
    if (!specialize || !line.conditionValidated || !expr || expr->markupTemplate
        || expr->kind() != NodeKind::Literal || line.isError || !line.argument.typeOk)
        return Test::Evaluate;
    const auto& value = static_cast<const LiteralNode&>(*expr);
    if (!value.isInteger()) return Test::Evaluate;
    return value.intValue() == 0 ? Test::Never : Test::Always;
}
} // namespace

Flow Flow::lower(const ScriptData& script, bool specialize,
                 const QHash<int, astanalysis::LoopFact>* loopFacts) {
    Flow flow;
    const int end = script.lines.size();
    for (int pc = 0; pc < end; ++pc) {
        const auto& line = script.lines.at(pc);
        if (!line.isInstruction()) continue;
        Exit exit;
        const auto op = line.runnerInstruction;
        if (line.instructionToken.prefix == InstructionPrefix::TryCatch) {
            const int handler = jumpmark::catchTarget(&script, pc);
            if (handler >= 0) exit.missingTarget = handler + 1;
        }
        const auto addArm = [&](int source, int target) {
            flow.m_arms.append(Arm{source, target});
            ++exit.armsCount;
        };
        exit.armsBegin = flow.m_arms.size();
        switch (op) {
        case Op::If:
        case Op::SelectCase: {
            exit.target = line.jumpTo;
            if (op == Op::If) exit.test = specializeTest(line, specialize);
            if (exit.test == Test::Always) break;
            const auto branches = jumpmark::ifBranches(&script, pc);
            for (int arm : branches) {
                const auto& predicate = script.lines.at(arm);
                const auto test = predicate.runnerInstruction == Op::Else
                        || predicate.runnerInstruction == Op::CaseElse
                    ? Test::Always
                    : op == Op::If ? specializeTest(predicate, specialize) : Test::Evaluate;
                // Preserve the order of all runtime predicates. A constant true
                // arm becomes the default edge and makes later arms unreachable.
                if (test == Test::Always) {
                    exit.target = arm + 1;
                    break;
                }
                if (test == Test::Evaluate) addArm(arm, arm + 1);
            }
            if (specialize && op == Op::SelectCase && branches.size() >= 8 && line.jumpTo >= 0) {
                // Only index literal equalities. Preserve first-match behavior
                // for duplicates and keep ordered predicates for numeric selectors.
                QHash<QString, int> targets;
                bool allLiteral = true;
                for (const auto& arm : flow.arms(exit)) {
                    const auto& predicate = script.lines.at(arm.source);
                    if (!predicate.caseCacheReady) {
                        allLiteral = false;
                        break;
                    }
                    for (const auto& clause : predicate.caseCache) {
                        if (!clause.isSimpleStr) {
                            allLiteral = false;
                            break;
                        }
                        if (!targets.contains(clause.strLiteral))
                            targets.insert(clause.strLiteral, arm.target);
                    }
                    if (!allLiteral) break;
                }
                if (allLiteral) {
                    exit.detail = flow.m_stringCases.size();
                    flow.m_stringCases.append(std::move(targets));
                }
            }
            break;
        }
        case Op::SIF:
            exit.test = specializeTest(line, specialize);
            [[fallthrough]];
        case Op::ElseIf: case Op::Else: case Op::Case: case Op::CaseElse:
            exit.target = line.jumpTo;
            break;
        case Op::Catch: {
            const int close = jumpmark::endCatchTarget(&script, pc);
            if (close >= 0) exit.target = close + 1;
            break;
        }
        case Op::WHILE:
            exit.test = specializeTest(line, specialize);
            [[fallthrough]];
        case Op::FOR: case Op::REPEAT: case Op::DO:
            exit.secondary = jumpmark::loopEndTarget(&script, pc);
            exit.target = exit.secondary >= 0 ? exit.secondary + 1 : pc + 1;
            if (loopFacts) {
                const auto fact = loopFacts->constFind(pc);
                if (fact != loopFacts->cend() && (fact->stableCounter || fact->maxIterations)) {
                    exit.detail = flow.m_loopPolicies.size();
                    flow.m_loopPolicies.append(LoopPolicy{fact->maxIterations, fact->stableCounter});
                }
            }
            break;
        case Op::GOTO: case Op::GOTOFORM: case Op::TRYGOTO: case Op::TRYGOTOFORM:
        case Op::TRYCGOTO: case Op::TRYCGOTOFORM:
            exit.secondary = specialize ? line.staticGotoLine : LogicalLine::kUnboundGoto;
            break;
        case Op::TRYCALLLIST: case Op::TRYJUMPLIST: case Op::TRYGOTOLIST: case Op::GOTOLIST: {
            const int close = jumpmark::endFuncTarget(&script, pc);
            exit.target = close >= 0 ? close + 1 : pc + 1;
            for (int entry : jumpmark::funcEntryLines(&script, pc)) addArm(entry, -1);
            break;
        }
        case Op::PrintData: case Op::StrData:
            exit.target = line.printDataEndLine() >= 0 ? line.printDataEndLine() + 1 : pc + 1;
            break;
        case Op::RESTART:
            if (line.segmentStart >= 0) exit.target = line.segmentStart + 1;
            break;
        default:
            if (exit.missingTarget < 0) continue;
            break;
        }
        if (flow.m_exitByLine.isEmpty()) flow.m_exitByLine.fill(-1, end);
        flow.m_exitByLine[pc] = static_cast<int>(flow.m_exits.size());
        flow.m_exits.append(exit);
    }
    return flow;
}
} // namespace execution
