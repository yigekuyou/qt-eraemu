// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <memory>

class EraParseTable;
class QThreadPool;
class VariableStorage;
namespace astanalysis { struct LineId; }

// Explicit entry for one activation of an independently analyzed counted loop.
// Start and commit on the interpreter thread. The caller owns the continuation
// (including advancing the program counter after a commit).
class ParallelLoopExecution final {
public:
    enum class Status { Pending, Committed, Failed, Stale, WrongThread };

    // Returns nullptr when the loop or its live slots cannot be planned, or
    // when there is too little work to dispatch. Run the opener serially on a
    // declined plan or a Failed/Stale result. The optional pool defaults to
    // the global pool and must outlive its tasks.
    [[nodiscard]] static std::unique_ptr<ParallelLoopExecution> start(
        const EraParseTable& table, VariableStorage& storage, const astanalysis::LineId& opener,
        QThreadPool* pool = nullptr);
    ~ParallelLoopExecution();

    // Nonblocking. Pending can be polled again. Destruction discards all writes.
    // Terminal results are idempotent. WrongThread leaves the activation intact.
    [[nodiscard]] Status tryCommit();

private:
    struct Impl;
    explicit ParallelLoopExecution(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> m_impl;
};
