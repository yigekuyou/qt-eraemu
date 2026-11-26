/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef ERAENGINE_GAMEPROC_EXECUTION_IR_H
#define ERAENGINE_GAMEPROC_EXECUTION_IR_H

#include <QHash>
#include <QList>
#include <optional>
#include <span>

struct ScriptData;
namespace astanalysis { struct LoopFact; }

// Sparse control-flow IR. PCs are source row IDs, so call frames, waits, and
// debugger notifications use the same coordinates as the AST. A straight-line
// run needs no edge records. Its fallthrough is implicit (PC + 1).
namespace execution {

enum class Test : quint8 { Evaluate, Never, Always };

struct Arm {
    int source;  // AST row containing the predicate or FUNC payload
    int target;  // body entry on a match (unused by FUNC)
};

// The AST opcode selects the terminator's operation. Target means:
//   IF/SIF/SELECT      miss (true SIF/IF falls through)
//   ELSE/CASE/CATCH    skip body; -1 for CATCH with no closing marker
//   loop opener      exit; secondary = latch for the live loop frame
//   TRY*LIST / DATA   continuation after the complete region
//   RESTART           entry after the current segment's label
// For GOTO, secondary is the statically bound label, or the AST's unbound
// sentinel. Dynamic destinations and loop latches use the live runtime state.
struct Exit {
    int target = -1;
    int secondary = -1;
    int missingTarget = -1; // entry to the catch body, if any
    int armsBegin = 0;
    int armsCount = 0;
    int detail = -1; // index into the opcode-specific cold payload
    Test test = Test::Evaluate;
};

struct LoopPolicy {
    std::optional<quint64> maxIterations;
    bool stableCounter;
};

class Flow {
public:
    static Flow lower(const ScriptData& script, bool specialize,
                      const QHash<int, astanalysis::LoopFact>* loopFacts = nullptr);

    const Exit& exit(int pc) const {
        static constexpr Exit fallthrough{};
        if (pc < 0 || pc >= m_exitByLine.size()) return fallthrough;
        const int id = m_exitByLine.at(pc);
        return id < 0 ? fallthrough : m_exits.at(id);
    }

    std::span<const Arm> arms(const Exit& exit) const {
        if (exit.armsCount == 0) return {};
        return {m_arms.constData() + exit.armsBegin, static_cast<size_t>(exit.armsCount)};
    }

    const LoopPolicy* loopPolicy(const Exit& exit) const {
        return exit.detail >= 0 ? &m_loopPolicies.at(exit.detail) : nullptr;
    }

    const QHash<QString, int>* stringCases(const Exit& exit) const {
        return exit.detail >= 0 ? &m_stringCases.at(exit.detail) : nullptr;
    }

private:
    QList<LoopPolicy> m_loopPolicies;
    QList<QHash<QString, int>> m_stringCases;
    QList<int> m_exitByLine;
    QList<Exit> m_exits;
    QList<Arm> m_arms;
};

} // namespace execution
#endif
