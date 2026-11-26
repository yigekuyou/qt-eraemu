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
#include "ast/index_bounds.h"
#include <QSet>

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

enum class LoopDependence : quint8 { Unknown, Independent, MayDepend };

struct LoopAccessFact {
    int line = -1; // logical line in the loop's script
    SourceSpan span;
    eravar::VariableKey storage;
    bool write = false;
};

struct LoopAccessPair {
    int writer = -1; // indices into LoopFact::accesses
    int other = -1;
    bool mayDepend = true; // the two sites may touch the same cell for some i != j
};

struct LoopFact {
    std::optional<quint64> maxIterations; // upper bound on body entries per activation
    bool stableCounter = false; // concrete FOR/REPEAT operands bound the trip count
    LoopDependence dependence = LoopDependence::Unknown;
    QList<LoopAccessFact> accesses; // per-iteration sites, excluding the induction cell itself
    QList<LoopAccessPair> accessPairs; // write/read and unordered write/write, including self-pairs
    // Unsupported effects, control flow or analysis budget can leave both lists empty.
};

// Unsigned subtraction spans the entire signed 64-bit domain without overflow.
inline quint64 countedIterations(qint64 start, qint64 end, qint64 step) {
    if (step > 0 && start < end)
        return 1 + (quint64(end) - quint64(start) - 1) / quint64(step);
    if (step < 0 && start > end)
        return 1 + (quint64(start) - quint64(end) - 1) / (quint64(0) - quint64(step));
    return 0;
}

struct ProgramFacts {
    QList<FunctionFacts> functions;
    QList<int> callableTargets; // shared domain for unknown label calls
    QList<int> methodTargets;   // shared domain for unknown expression calls
    QList<LineId> unreachable;
    QList<StoreFact> deadStores;
    QList<VariableFacts> variables;
    QList<ValueFact> values;
    QList<StringVariableFact> stringVariables;
    QList<IndexFact> indices;
    QHash<QString, QHash<int, LoopFact>> loops; // script -> logical opener line
};

// Read-only pass on bound, validated ASTs. Results contain no AST references.
void analyzeProgram(const Input&, Results&);

namespace detail {

// Scratch CFG for one segment. Successors and reachability are relative to begin.
struct LineFlow {
    QList<int> next;
    int whenTrue = -2;  // -2 = not modeled, -1 = exits the segment
    int whenFalse = -2;
    bool reachable = false;
};
struct SegmentFlow {
    int begin = 0;
    QList<LineFlow> lines;
    bool uncertain = false;
};

void buildFlow(const ScriptData&, SegmentFlow&);
// Scan each distinct expression root in the line (some representations share pointers).
void forEachExpression(const LogicalLine&, const std::function<void(const ExpressionNode&)>&);
void analyzeVariables(const Input&, const QString& script, const ScriptData&, SegmentFlow&,
                      FunctionFacts*, QHash<const UserFunctionDecl*, bool>& frameSafe, ProgramFacts&);

} // namespace detail
} // namespace astanalysis
#endif
