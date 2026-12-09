/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef ERAENGINE_GAMEPROC_SSA_IR_H
#define ERAENGINE_GAMEPROC_SSA_IR_H

#include "instruction_ir.h"
#include "ast/syntax/expression_lexer.h"
#include "ast/model/name_interner.h"
#include "ast/model/operand_type.h"

#include <QHash>
#include <QList>
#include <QVariant>
#include <QVarLengthArray>
#include <array>
#include <functional>
#include <initializer_list>
#include <memory>
#include <optional>
#include <span>

struct ScriptData;
class ExpressionEvaluator;
class VariableStorage;
class GameBaseData;

namespace execution {

enum class Test : quint8 { Evaluate, Never, Always };

struct IntegerCase {
	qint64 value;
	int target;
};

enum class CaseLookup : quint8 { None, String, Integer, DenseInteger };

struct Arm {
	int source;  // AST row containing the predicate or FUNC payload
	int target;  // body entry on a match (unused by FUNC)
};

// The instruction opcode selects the terminator's operation. Target means:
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
	int expression = -1; // executable SSA expression root, if lowered
	int detail = -1; // index into the opcode-specific cold payload
	Test test = Test::Evaluate;
	CaseLookup caseLookup = CaseLookup::None;
};

// A two-way IF with a single common continuation. Empty diamonds have no store.
// Both arrays are indexed by the predicate (false, true).
struct IfConversion {
	int continuation;
	std::array<int, 2> source{-1, -1};
	std::array<qint64, 2> values{};
	bool hasStore() const { return source[0] >= 0; }
};

struct LoopPolicy {
	std::optional<quint64> maxIterations;
	bool stableCounter;
};

// The script owns sparse terminators. PCs are AST row IDs, shared with call
// frames, waits and the debugger. Straight-line fallthrough is implicit.
class SsaIr {
public:
	class Segment;

	class Values {
	public:
		using Id = int;
		static constexpr Id invalid = -1;
		enum class Op : quint8 {
			Entry, Phi, Literal, Unary, Binary, Select, Load, StoreMemory, Store, Opaque, Clobber, RuntimeValue,
			SelectInteger, BitAndImmediate, ImageEffect,
			// GUI write/handoff: [previous GUI version, optional image effect, reader order if present].
			PrintEffect, GuiBarrier,
			// [GUI version, preceding reader]. Defines reader order only.
			GuiRead
		};
		struct Value {
			Op op;
			OperandType type;
			TokenType token = TokenType::UNKNOWN;
			int row;
			int cell = -1;
			int first = 0;
			int count = 0;
			int literal = -1;
			eravar::VariableKey storage{};
		};

		const Value& value(Id id) const { return m_values.at(id); }
		const QVariant& literal(Id id) const { return m_literals.at(value(id).literal); }
		std::span<const Id> operands(Id) const;
		qsizetype size() const { return m_values.size(); }

	protected:
		friend class SsaIr;
		Id add(Value, std::span<const Id> inputs = {});
		Id addLiteral(int row, OperandType, QVariant);
		QList<Value> m_values;
		QList<Id> m_inputs;
		QList<QVariant> m_literals;
	};

	// 纯整数程序：把值图线性化成「快照槽 + 整数运算」。
	// 叶子（RuntimeValue）不在这里求值——快照由引擎线程按 reads 串行取得；
	// 之后的运算不读存储、不碰求值器的缓存，**因此可以在任意线程上求值**。
	// 装载期编译一次，运行期只读共享；绑定仍留在 IR 里，由解释器线程核对。
	struct Program {
		struct Node {
			Values::Op op = Values::Op::Literal;
			TokenType token = TokenType::UNKNOWN;
			int left = -1;
			int right = -1;
			qint64 value = 0;   // Literal 常量 / BitAnd 掩码 / RuntimeValue 的快照槽号
		};
		// 读集在装载期有硬上界，所以快照是**定长值**：取快照不分配，
		// 提交/复核在解释器每条指令的尺度上不能有堆操作。
		static constexpr qsizetype maxReads = 16;
		struct Snapshot {
			std::array<qint64, maxReads> values{};
			qsizetype count = 0;
			[[nodiscard]] std::span<const qint64> span() const {
				return {values.data(), size_t(count)};
			}
			friend bool operator==(const Snapshot&, const Snapshot&) = default;
		};
		QList<Node> nodes;
		QList<ExprPtr> reads;            // 快照槽 -> 已定型的整型变量读
		eravar::ScopeId scope = eravar::kGlobalScope;
		int root = -1;
		// 任一个槽读不出来（或该名字装载期是常量）就返回 nullopt：调用方退回串行求值。
		[[nodiscard]] std::optional<Snapshot> snapshot(VariableStorage&, ExpressionEvaluator&) const;
		[[nodiscard]] std::optional<qint64> evaluate(std::span<const qint64> snapshot) const;
		// 消费前的复核：快照必须仍然是提交时那一份。
		[[nodiscard]] bool matches(VariableStorage&, ExpressionEvaluator&, const Snapshot&) const;
	};

	// IF 前瞻：在条件行之前若干行的位置提前开算。target 是条件行本身。
	struct IfLookahead {
		int target = -1;
		std::shared_ptr<const Program> program;
		[[nodiscard]] std::optional<Program::Snapshot> snapshot(VariableStorage& storage,
															   ExpressionEvaluator& evaluator) const {
			return program ? program->snapshot(storage, evaluator) : std::nullopt;
		}
	};

	const IfLookahead* ifLookahead(int launch) const {
		const auto it = m_ifLookaheads.constFind(launch);
		return it == m_ifLookaheads.cend() ? nullptr : &it.value();
	}
	bool hasIfLookaheads() const { return !m_ifLookaheads.isEmpty(); }

	static SsaIr lower(const ScriptData& script, bool specialize, int begin = 0, int end = -1);
	// PCs remain stable across lowering, including non-executable source rows.
	[[nodiscard]] int begin() const { return m_begin; }
	[[nodiscard]] int end() const { return m_end; }
	const QList<Instruction>& instructions() const { return m_instructions; }
	// 装载期 IR 的体积基线（dump_warnings --sizeof 的唯一消费者）。
	qsizetype valueCount() const { return m_expressions.size(); }
	const Instruction* instructionAt(int pc) const {
		const auto index = qsizetype(pc) - m_begin;
		return index >= 0 && index < m_instructions.size() ? &m_instructions.at(index) : nullptr;
	}
	using StringAssignments = QHash<int, Instruction::StringAssignment>; // source PC -> IR replacement
	using HtmlVariants = QHash<int, QList<Instruction::HtmlVariant>>;
	void lowerInstructions(const ScriptData& script, ExpressionLowering* finalized = nullptr,
						   const StringAssignments& stringAssignments = {}, const HtmlVariants& htmlVariants = {});
	Segment buildSegment(const ScriptData& script, int begin, int end) const;
	void lowerExecutableValues(const ScriptData& script);
	void setLoopPolicy(int pc, LoopPolicy policy);

	// Executable, row-local SSA reads the live runtime storage at each use.
	// An invalid SSA root uses the instruction’s ordinary value IR.
	Values::Id expression(int pc) const { return exit(pc).expression; }
	QVariant evaluate(Values::Id, const Expr& source, ExpressionEvaluator&,
					  VariableStorage*, GameBaseData*, eravar::ScopeId) const;

	const Exit& exit(int pc) const {
		static constexpr Exit fallthrough{};
		const auto index = qsizetype(pc) - m_begin;
		if (index < 0 || index >= m_exitByLine.size()) return fallthrough;
		const int id = m_exitByLine.at(index);
		return id < 0 ? fallthrough : m_exits.at(id);
	}

	std::span<const Arm> arms(const Exit& exit) const {
		if (exit.armsCount == 0) return {};
		return {m_arms.constData() + exit.armsBegin, static_cast<size_t>(exit.armsCount)};
	}

	const IfConversion* ifConversion(const Exit& exit) const {
		return exit.detail >= 0 ? &m_ifConversions.at(exit.detail) : nullptr;
	}

	const LoopPolicy* loopPolicy(const Exit& exit) const {
		return exit.detail >= 0 ? &m_loopPolicies.at(exit.detail) : nullptr;
	}

	const QHash<QString, int>* stringCases(const Exit& exit) const {
		return exit.caseLookup == CaseLookup::String ? &m_stringCases.at(exit.detail) : nullptr;
	}

	// Nullopt means the numeric selector still needs ordered CASE evaluation.
	std::optional<int> integerCaseTarget(const Exit& exit, qint64 number) const;


private:
	Values::Id lowerExpression(int pc, const ExprPtr&);
	void lowerIfLookahead(int pc);
	QVariant evaluateValue(Values::Id, ExpressionEvaluator&, VariableStorage*,
						   GameBaseData*, eravar::ScopeId) const;
	int m_begin = 0;
	int m_end = 0;
	QList<Instruction> m_instructions;
	Values m_expressions;
	QList<ExprPtr> m_runtimeValues;
	QList<LoopPolicy> m_loopPolicies;
	QList<IfConversion> m_ifConversions;
	QHash<int, IfLookahead> m_ifLookaheads;
	QList<std::array<qint64, 2>> m_integerChoices;
	QList<QHash<QString, int>> m_stringCases;
	QList<QList<IntegerCase>> m_integerCases;
	struct DenseCases {
		qint64 first;
		QList<int> targets;
	};
	QList<DenseCases> m_denseCases;
	QList<int> m_exitByLine;
	QList<Exit> m_exits;
	QList<Arm> m_arms;
};

class SsaIr::Segment : public SsaIr::Values {
public:
	// The conservative CFG uses segment-relative row indices.
	struct Block {
		QVarLengthArray<int, 2> next; // Most rows have a fallthrough or two branch edges.
		int whenTrue = -2; // -2 = not modeled, -1 = exits the segment
		int whenFalse = -2;
		bool reachable = false;
		bool advancesCounterOnBreak = false;
	};
	int begin = 0;
	QList<Block> lines;
	bool uncertain = false;

	// A promoted scalar or the shared state for unmodeled storage and effects.
	struct Cell {
		OperandType type;
		eravar::VariableKey storage{};
		QVariant initial; // invalid for a value supplied by the caller / runtime
		int sourceSlot = -1; // index in the caller's candidate cells
	};
	struct Observation {
		int row;
		Id input;
	};
	class Row {
	public:
		// Pending incoming references are resolved after the row has been lowered.
		Id current(int cell) const {
			const auto& state = m_cells[cell];
			return state.row == m_row ? state.definition : -2 - cell;
		}
		Id literal(OperandType, QVariant);
		// Binary preserves operand roles even for short-circuit operators.
		// Select inputs are [condition, true value, false value].
		Id operation(Op, OperandType, std::initializer_list<Id>, TokenType = TokenType::UNKNOWN);
		// Load inputs are [state, subscripts...]. Store inputs are
		// [state, written value, subscripts...]. No subscript means cell zero.
		Id load(OperandType, eravar::VariableKey, std::span<const Id> inputs);
		Id storeMemory(int cell, eravar::VariableKey, std::span<const Id> inputs);
		Id define(Op, int cell, Id input);
		Id define(Op, int cell, std::span<const Id> inputs);
		Id opaque(std::span<const Id> inputs);
		void observe(Id);

		// Failed expression lowering may have emitted a prefix. The caller
		// commits row state and observations only on success.
		template<class Lower>
		bool attempt(Lower lower) {
			const auto values = m_segment.m_values.size();
			const auto inputs = m_segment.m_inputs.size();
			const auto literals = m_segment.m_literals.size();
			if (lower()) return true;
			m_segment.m_values.resize(values);
			m_segment.m_inputs.resize(inputs);
			m_segment.m_literals.resize(literals);
			return false;
		}

	private:
		friend class Segment;
		struct State {
			int row = -1;
			Id definition = invalid;
		};
		Row(Segment& segment, int row, std::span<State> cells, QList<int>& writes)
			: m_segment(segment), m_row(row), m_cells(cells), m_writes(writes) {}
		Id write(int cell, Id definition);
		Segment& m_segment;
		int m_row;
		std::span<State> m_cells;
		QList<int>& m_writes;
	};

	// Lower values once, using the feasible edges found by value analysis.
	// Only rows reached from 0 get definitions. Phi inputs use the feasible
	// predecessors, while the conservative CFG remains available to other passes.
	void lowerValues(std::span<const QList<int>> feasibleSuccessors, std::span<const Cell> cells,
					 const std::function<void(int, Row&)>& lowerRow);

	const QList<int>& predecessors(int row) const { return m_predecessors.at(row); }
	const Cell& cell(int id) const { return m_cells.at(id); }
	const QList<Observation>& observations() const { return m_observations; }
	QList<bool> usedValues() const;

private:
	void prunePhis(std::span<const Id> phis);
	void compactCells();
	QList<QList<int>> m_predecessors;
	QList<Cell> m_cells;
	QList<Observation> m_observations;
};

} // namespace execution
#endif
