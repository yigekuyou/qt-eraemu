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
#ifndef ERAENGINE_GAMEPROC_PROGRAM_ANALYSIS_H
#define ERAENGINE_GAMEPROC_PROGRAM_ANALYSIS_H

#include "ast_analysis.h"
#include "ast/eval/index_bounds.h"
#include <QSet>

class ParseDiagnostics;
class GameBaseData;

namespace astanalysis {

struct LineId {
    QString script;
    int line = -1; // zero-based logical line
    friend bool operator==(const LineId&, const LineId&) = default;
};

struct FunctionFacts {
    LineId label;
    QString name;
    QList<int> callees; // indices into ProgramFacts::functions, explicit targets
    int instructionCount = 0;
    int reachableInstructions = 0;
    int cyclomaticComplexity = 1;
    int entryDepth = -1; // shortest entry path in graph edges; -1 = unreachable
    std::optional<int> callDepth; // longest chain after entry, empty if potentially unbounded
    bool entry = false;
    bool recursive = false;
    // Calls use an initialized private frame. Arbitrary external starts are
    // modeled only when supplied via Input::directEntry.
    bool normalCallFrame = false;
    bool dynamicCall = false; // adds ProgramFacts::callableTargets
    bool dynamicMethodCall = false; // adds ProgramFacts::methodTargets
    QSet<QString> globalReads;
    QSet<QString> globalWrites;
    bool unknownVariableEffects = false; // calls, aliases or unmodeled instructions
    bool mayWriteGlobals = false; // includes effects through callees
};

struct VariableFacts {
    QString scope;
    QString name;
    OperandType declaredType = OperandType::Unknown;
    QList<OperandType> writtenTypes;
    QVariant defaultValue; // scalar declaration default, or the ERB type's implicit default
    std::optional<indexbounds::IntInterval> values; // across modeled writes and entry, if bounded
    bool integerWrite = false;
    // Range across recognized integer writes. Empty with integerWrite means a write was unknown.
    std::optional<indexbounds::IntInterval> writtenValues;
    bool pureLocal = false;
};

struct ValueFact {
    LineId line;
    QString variable;
    indexbounds::IntInterval value; // before evaluating the statement
};

struct StoreFact {
    LineId line;
    QString variable;
};

struct StringVariableFact {
    LineId line;
    QString variable;
};

struct IndexFact {
    LineId line;
    QString variable;
    int index = 0;
    indexbounds::IntInterval value;
    int size = 0;
    indexbounds::IntervalBounds bounds = indexbounds::IntervalBounds::Unknown;
};

// MayDepend reports a possible overlap, not proof that both sites execute.
enum class LoopDependence : quint8 { Unknown, Independent, MayDepend };

enum class LoopReason : quint8 {
    None, Unreachable, InvalidLoop, UncertainControlFlow, ExternalEntry, UnsupportedControl,
    UnstableCounter, UnprovenIterationSpace, UnmodeledEffect, UnknownStorage, UnknownSubscript,
    UnprovenIndexBounds, AnalysisBudget, OverlappingAccesses,
};

struct LoopSubscriptFact {
    SourceSpan span;
    // Subscript = coefficient * counter + offset when the range is present.
    qint64 coefficient = 0;
    qint64 offset = 0;
    std::optional<indexbounds::IntInterval> range;
};

struct LoopAccessFact {
    int line = -1; // logical line in the loop's script
    SourceSpan span;
    eravar::VariableKey storage;
    bool write = false;
    bool flat = false; // a single flat offset into a multidimensional array
    QList<LoopSubscriptFact> subscripts;
};

struct LoopAccessPair {
    int writer = -1; // indices into LoopFact::accesses
    int other = -1;
    bool mayDepend = true; // the two sites may touch the same cell for some i != j
};

struct LoopFact {
    LineId head;
    LineId tail; // line == -1 when the structure has no paired closer
    QString counter;
    eravar::VariableKey counterStorage;
    std::optional<indexbounds::IntInterval> counterRange; // inclusive enclosure of body-entry values
    std::optional<qint64> step;
    std::optional<quint64> maxIterations; // upper bound on body entries per activation
    bool stableCounter = false; // concrete FOR/REPEAT operands bound the trip count
    LoopDependence dependence = LoopDependence::Unknown;
    LoopReason reason = LoopReason::InvalidLoop;
    QList<LineId> reasonLines; // blocking sites, or both ends of possible dependence pairs
    QList<LoopAccessFact> accesses; // per-iteration sites, excluding the induction cell itself
    // Write/read and unordered write/write (including self-pairs). A loop with
    // unknown effects or exhausted budget can have an incomplete access summary.
    QList<LoopAccessPair> accessPairs;
    [[nodiscard]] bool parallelizable() const { return dependence == LoopDependence::Independent; }
};

// Unsigned subtraction spans the entire signed 64-bit domain without overflow.
inline quint64 countedIterations(qint64 start, qint64 end, qint64 step) {
    if (step > 0 && start < end)
        return 1 + (quint64(end) - quint64(start) - 1) / quint64(step);
    if (step < 0 && start > end)
        return 1 + (quint64(start) - quint64(end) - 1) / (quint64(0) - quint64(step));
    return 0;
}

struct HtmlStringCandidate {
    QString text;
    QStringList imageSources; // <img src> and <img srcb> in the parsed text, in first-use order
    QStringList problems;
    SourceSpan span; // original operand location
    QSharedPointer<const PrintTemplate> operations;
};

// Possible complete strings at an HTML print. Published only when every
// incoming CFG path is covered. Infeasible paths can still be included.
struct HtmlStringFact {
    LineId line;
    QList<HtmlStringCandidate> candidates;
    bool hasDynamicMarkup = false; // runtime may preserve template interpolation boundaries
};

// Possible raw values at one syntactic string read. Published for bounded
// non-singletons, including reads outside HTML instructions.
struct FiniteStringReadFact {
    LineId line;
    QString variable;
    SourceSpan span;
    QStringList candidates;
};

struct ProgramFacts {
    QList<FunctionFacts> functions;
    // Startup root IDs and per-function static edges before its first input/wait.
    QList<int> startupRoots;
    QHash<int, QList<int>> beforeWaitCallees;
    QList<int> callableTargets; // shared domain for unknown label calls
    QList<int> methodTargets;   // shared domain for unknown expression calls
    QList<LineId> unreachable;
    QList<StoreFact> deadStores;
    QList<VariableFacts> variables;
    QList<ValueFact> values;
    QList<StringVariableFact> stringVariables;
    QList<HtmlStringFact> htmlStrings;
    QList<FiniteStringReadFact> finiteStringReads;
    QList<IndexFact> indices;
    QHash<QString, QHash<int, LoopFact>> loops; // script -> logical opener line
};

struct LoopCandidate {
    int head;
    bool paired;
};
using LoopCandidates = QHash<QString, QList<LoopCandidate>>;

// Invalid pairs are retained for reporting and skipped by dependence analysis.
QList<LoopCandidate> findLoopCandidates(const ScriptData&);
// The graph is borrowed for the visit. Its row numbers are relative to the
// given segment start. Uncertain CFGs have no value graph.
using VisitSsa = std::function<void(const LineId&, const execution::SsaIr::Segment&)>;
void analyzeProgram(const Input&, const LoopCandidates&, Results&, const VisitSsa& = {});
void reportHtmlTraceProblems(const Input&, const ProgramFacts&, ParseDiagnostics&);
void propagateFixedStrings(const VariableTable&, const QString& script, ScriptData&,
                           QList<FiniteStringReadFact>&);
execution::SsaIr::StringAssignments optimizeStringAssignments(const VariableTable&, const ScriptData&,
                                                              const execution::SsaIr& cfg,
                                                              const QString& gameTitle, int begin, int end);

namespace detail {

void traceHtmlStrings(const QString& script, const ScriptData&, const execution::SsaIr::Segment&,
                      QList<HtmlStringFact>&);
// Scan each distinct expression root in the line (some representations share pointers).
void forEachExpression(const LogicalLine&, const std::function<void(const ExpressionNode&)>&);
void analyzeVariables(const Input&, const QString& script, const ScriptData&, execution::SsaIr::Segment&,
                      std::span<const LoopCandidate>, FunctionFacts*,
                      QHash<const UserFunctionDecl*, bool>& frameSafe, ProgramFacts&, const VisitSsa&);

} // namespace detail
} // namespace astanalysis
#endif
