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

// ---------------------------------------------------------------------------
// NodeId —— IR 自己的地址空间
//
// 一个 SsaIr 是一张控制流图：节点是「会执行的指令」，边是终结符给出的
// 后继。**行号不是地址**：源行只在降级（lower）阶段用来读 AST，降级完成后
// 节点只按 NodeId 索引，控制转移只走 Exit 里的 NodeId 与 Node::fallthrough。
//
// 这个类型刻意没有算术运算符，也没有到 int 的隐式转换：任何「row + 1」
// 式的行号行为都过不了编译；运行期若还想按源行寻址，走 nodeAtSourceRow()
// 的唯一入口，它在 IR 发布给运行期之后直接 qFatal（见 .cpp）。
// ---------------------------------------------------------------------------
class NodeId {
public:
	constexpr NodeId() = default;
	explicit constexpr NodeId(int index) : m_index(index) {}
	// 只有 IR 内部构造节点时才需要「下一个」。公开代码不拿到这个工厂。
	[[nodiscard]] constexpr int index() const { return m_index; }
	[[nodiscard]] constexpr bool valid() const { return m_index >= 0; }
	friend constexpr bool operator==(NodeId, NodeId) = default;
private:
	int m_index = -1;
};

enum class Test : quint8 { Evaluate, Never, Always };

struct IntegerCase {
	qint64 value;
	NodeId target;
};

enum class CaseLookup : quint8 { None, String, Integer, DenseInteger };

// ELSEIF/CASE 探针（predicate）与命中后的体入口（target）。
struct Arm {
	NodeId predicate;
	NodeId target;
};

// 指令的终结符。目标全部是 NodeId：
//   IF/SIF/SELECT      miss（真分支 = fallthrough）
//   ELSE/CASE/CATCH    跳过体；无配对的 CATCH = 无效 NodeId
//   循环开块          exit；secondary = 收尾节点
//   TRY*LIST / DATA   完整区域之后
//   RESTART           本段入口
//   GOTO              secondary = 静态绑定的标签节点，或未绑定
// 动态目标与循环回边使用运行期状态。
struct Exit {
	NodeId target;
	NodeId secondary;
	NodeId missingTarget; // catch 体入口
	// GOTO 族：源 AST 里没有可静态绑定的标签（secondary 无效，运行期按名字解析）。
	bool gotoUnbound = false;
	// GOTO 族：静态绑定过，但目标缺失（secondary 无效，运行期必定失败）。
	bool gotoMissing = false;
	int armsBegin = 0;
	int armsCount = 0;
	int expression = -1; // 可执行 SSA 表达式根
	int detail = -1; // 操作码相关的冷负载下标
	Test test = Test::Evaluate;
	CaseLookup caseLookup = CaseLookup::None;
};

// 带一个公共后继的两路 IF。空菱形没有存储。
// 两个数组按谓词（false, true）索引。
struct IfConversion {
	NodeId continuation;
	std::array<NodeId, 2> source{};
	std::array<qint64, 2> values{};
	bool hasStore() const { return source[0].valid(); }
};

struct LoopPolicy {
	std::optional<quint64> maxIterations;
	bool stableCounter;
};

// 一个 IR 节点：指令 + 终结符 + 显式直线后继。
// fallthrough 就是「顺序执行的下一步」——它是降级期算好的边，运行期只读，
// 不再有 pc + 1。
struct SsaNode {
	Instruction instruction;
	Exit exit;
	// 顺序执行的下一步（普通节点）。
	NodeId fallthrough;
	// @函数标签被「进入」（CALL/JUMP/入口）时的第一条体节点。标签不是
	// 顺序落入的目标：顺序落入标签 = 上一函数自然结束。两者因此分成两条边。
	NodeId entrySuccessor;
};

// ---- 控制流图 ------------------------------------------------------------
// 基本块：leader = 段首 / 分支目标 / 终结符之后。边来自节点终结符，
// 不含任何 pc + 1 的隐式顺序（顺序边在降级期就固化成 SsaNode::fallthrough）。
struct SsaBlock {
	NodeId first;
	NodeId last;
	QList<int> successors;
	QList<int> predecessors;
};

class ControlFlow {
public:
	[[nodiscard]] const QList<SsaBlock>& blocks() const { return m_blocks; }
	[[nodiscard]] bool empty() const { return m_blocks.isEmpty(); }
	[[nodiscard]] int blockOf(NodeId node) const {
		return node.valid() && node.index() < m_blockOfNode.size() ? m_blockOfNode.at(node.index()) : -1;
	}
	[[nodiscard]] const QList<int>& successors(int block) const { return m_blocks.at(block).successors; }
	[[nodiscard]] const QList<int>& predecessors(int block) const { return m_blocks.at(block).predecessors; }
	[[nodiscard]] bool reachable(int block) const { return m_reachable.value(block, false); }

private:
	friend class SsaIr;
	QList<SsaBlock> m_blocks;
	QList<int> m_blockOfNode;
	QList<bool> m_reachable;
};

// 支配树：Cooper-Harvey-Kennedy 迭代式 idom，再加 DFS 前后序做 O(1) 支配判定。
// 自然循环 = 回边（header 支配 latch）的 body 并集。
class DominatorTree {
public:
	struct NaturalLoop {
		NodeId header;
		QList<NodeId> latches;
		QList<NodeId> body; // 含 header
	};

	[[nodiscard]] bool built() const { return !m_idom.isEmpty(); }
	[[nodiscard]] NodeId entry() const { return m_entry; }
	[[nodiscard]] qsizetype size() const { return m_idom.size(); }
	[[nodiscard]] NodeId immediateDominator(NodeId) const;
	[[nodiscard]] int depth(NodeId) const;
	// 包含自身（reflexive）。
	[[nodiscard]] bool dominates(NodeId a, NodeId b) const;
	[[nodiscard]] QList<NodeId> frontier(NodeId) const;
	[[nodiscard]] const QList<NaturalLoop>& naturalLoops() const { return m_loops; }

private:
	friend class SsaIr;
	NodeId m_entry;
	QList<NodeId> m_idom;
	QList<int> m_depth;
	QList<int> m_pre;
	QList<int> m_post;
	int m_clock = 0;
	QList<QList<NodeId>> m_frontier;
	QList<NaturalLoop> m_loops;
};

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
			// 拥有者局部的位点标签（SsaIr = 节点下标，Segment = 段内行）；
			// 只用于版本跟踪/诊断，**不是地址**。
			int site;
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
		Id addLiteral(int site, OperandType, QVariant);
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

	// IF 前瞻：在条件节点之前若干节点的位置提前开算。target 是条件节点本身。
	struct IfLookahead {
		NodeId target;
		std::shared_ptr<const Program> program;
		[[nodiscard]] std::optional<Program::Snapshot> snapshot(VariableStorage& storage,
															   ExpressionEvaluator& evaluator) const {
			return program ? program->snapshot(storage, evaluator) : std::nullopt;
		}
	};

	const IfLookahead* ifLookahead(NodeId launch) const {
		const auto it = m_ifLookaheads.constFind(launch.index());
		return it == m_ifLookaheads.cend() ? nullptr : &it.value();
	}
	bool hasIfLookaheads() const { return !m_ifLookaheads.isEmpty(); }


	static SsaIr lower(const ScriptData& script, bool specialize, int begin = 0, int end = -1);

	// ---- 节点访问（唯一的运行期寻址方式）---------------------------------
	[[nodiscard]] qsizetype nodeCount() const { return m_nodes.size(); }
	// 装载期 IR 的体积基线（dump_warnings --sizeof 的唯一消费者）。
	[[nodiscard]] qsizetype valueCount() const { return m_expressions.size(); }
	[[nodiscard]] NodeId entryNode() const { return m_nodes.isEmpty() ? NodeId() : NodeId(0); }
	// 越过最后一个节点的哨兵：段尾 / RETURN。不是节点，instruction() 返回 nullptr。
	[[nodiscard]] NodeId exitNode() const { return NodeId(int(m_nodes.size())); }
	[[nodiscard]] bool isExitNode(NodeId node) const { return node == exitNode(); }
	[[nodiscard]] const SsaNode* nodeAt(NodeId node) const {
		return node.valid() && node.index() < m_nodes.size() ? &m_nodes.at(node.index()) : nullptr;
	}
	[[nodiscard]] const Instruction* instructionAt(NodeId node) const {
		const auto* n = nodeAt(node);
		return n ? &n->instruction : nullptr;
	}
	[[nodiscard]] const Exit& exit(NodeId node) const {
		static const Exit none;
		const auto* n = nodeAt(node);
		return n ? n->exit : none;
	}
	// 顺序执行的下一步。已降级成显式边；无效 = 本段结束。
	[[nodiscard]] NodeId fallthrough(NodeId node) const {
		const auto* n = nodeAt(node);
		return n ? n->fallthrough : NodeId();
	}
	// 运行期「advance」：进入的 @函数标签走体入口，其余走 fallthrough。
	// 热路径用：节点下标进、节点下标出（-1 = 无效）。不构造 NodeId/Address。
	[[nodiscard]] int nextNodeIndex(int index) const {
		if (index < 0 || index >= m_nodes.size()) return -1;
		const SsaNode& n = m_nodes.at(index);
		const NodeId next = n.entrySuccessor.valid() && n.instruction.kind == LineKind::FunctionLabel
			? n.entrySuccessor : n.fallthrough;
		return next.valid() ? next.index() : -1;
	}
	[[nodiscard]] NodeId nextNode(NodeId node) const {
		const auto* n = nodeAt(node);
		if (!n) return NodeId();
		return n->entrySuccessor.valid() && n->instruction.kind == LineKind::FunctionLabel
			? n->entrySuccessor : n->fallthrough;
	}
	// 段内符号：@函数标签 / $GOTO 标签（名字大写折叠）。运行期片段 IR = 一个
	// 函数段，名字段内唯一；整表 IR 里同名 @ 可有多份，用「段起点」区分。
	// $GOTO 标签只在**本函数段**内有效：段身份 = 该段 @标签的源行（装载期事实，
	// 只当身份用）。同名 $ 标签在不同函数里是不同符号。
	[[nodiscard]] NodeId labelNode(const QString& name, bool functionLabel,
								   int functionSegment = -1) const;
	bool hasLabels() const { return !m_functionLabels.isEmpty() || !m_gotoLabels.isEmpty(); }
	// 只读：装载期分析按源行取节点用。运行期（sealed 之后）调用会 qFatal。
	[[nodiscard]] NodeId nodeAtSourceRow(int row) const;
	// 降级期专用换算（public 仅因为 .cpp 里匿名命名空间的降级辅助要用）。
	[[nodiscard]] NodeId at(int row) const;
	[[nodiscard]] int rowOf(NodeId node) const;
	[[nodiscard]] int sourceRowOf(NodeId node) const;

	// ---- 控制流图 / 支配树 ----------------------------------------------
	[[nodiscard]] const ControlFlow& controlFlow() const { return m_cfg; }
	[[nodiscard]] const DominatorTree& dominators() const { return m_dom; }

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

	const QHash<QString, NodeId>* stringCases(const Exit& exit) const {
		return exit.caseLookup == CaseLookup::String ? &m_stringCases.at(exit.detail) : nullptr;
	}

	// nullopt 表示数字选择器仍需要按顺序求值 CASE。
	std::optional<NodeId> integerCaseTarget(const Exit& exit, qint64 number) const;

	using StringAssignments = QHash<int, Instruction::StringAssignment>; // 源行 -> IR 替换
	using HtmlVariants = QHash<int, QList<Instruction::HtmlVariant>>;
	void lowerInstructions(const ScriptData& script, ExpressionLowering* finalized = nullptr,
						   const StringAssignments& stringAssignments = {}, const HtmlVariants& htmlVariants = {});
	void lowerExecutableValues(const ScriptData& script);
	void setLoopPolicy(NodeId node, LoopPolicy policy);

	// 可执行、行局部的 SSA 每次使用都读运行期存储。
	// 无效的 SSA 根使用指令自己的值 IR。
	Values::Id expression(NodeId node) const { return exit(node).expression; }
	QVariant evaluate(Values::Id, const Expr& source, ExpressionEvaluator&,
					  VariableStorage*, GameBaseData*, eravar::ScopeId) const;

	// 装载期分析的段视图（源行索引）。运行期不使用。
	Segment buildSegment(const ScriptData& script, int begin, int end) const;

	// 把 IR 标记成运行期只读：之后 nodeAtSourceRow() 一律 qFatal。
	void seal();

private:
		Values::Id lowerExpression(NodeId, const ExprPtr&);
	void lowerIfLookahead(NodeId);
	QVariant evaluateValue(Values::Id, ExpressionEvaluator&, VariableStorage*,
						   GameBaseData*, eravar::ScopeId) const;
	void buildControlFlow(const ScriptData& script);
	void buildDominators();

	int m_begin = 0;
	int m_end = 0;
	bool m_sealed = false;
	QList<SsaNode> m_nodes;
	Values m_expressions;
	QList<ExprPtr> m_runtimeValues;
	QList<LoopPolicy> m_loopPolicies;
	QList<IfConversion> m_ifConversions;
	QHash<int, IfLookahead> m_ifLookaheads;
	QList<std::array<qint64, 2>> m_integerChoices;
	QList<QHash<QString, NodeId>> m_stringCases;
	QList<QList<IntegerCase>> m_integerCases;
	struct DenseCases {
		qint64 first;
		QList<NodeId> targets;
	};
	QList<DenseCases> m_denseCases;
	QList<Arm> m_arms;

	ControlFlow m_cfg;
	DominatorTree m_dom;
	// 节点级边（值 = 节点下标；== nodeCount 表示段尾）。CFG/支配树共用一份。
	QList<QVarLengthArray<int, 2>> m_successors;
	QHash<QString, NodeId> m_functionLabels;          // 名字 -> 第一份声明（查询用）
	QHash<int, NodeId> m_segmentEntries;              // 段起点 -> 该段的 @标签节点
	QHash<int, QHash<QString, NodeId>> m_gotoLabels;
	// fallthrough 是函数式的（每个节点至多一个顺序后继），反向边用于前瞻。
	QHash<int, int> m_fallthroughPrev;
};


// SsaIr::Segment 是装载期分析用的段视图：块按段内源行索引，
// 供 program_values / program_strings 等检查 Pass 使用。
// 它不参与运行期寻址。
class SsaIr::Segment : public SsaIr::Values {
public:
	struct Block {
		QVarLengthArray<int, 2> next;
		int whenTrue = -2;
		int whenFalse = -2;
		bool reachable = false;
		bool advancesCounterOnBreak = false;
	};
	int begin = 0;
	QList<Block> lines;
	// 直线后继（段内行；-1 = 没有）。这是「advance()」在 CFG 里的唯一来源，
	// SsaIr 的 Node::fallthrough 由它翻译成 NodeId。
	QList<int> fallthrough;
	// @函数标签的体入口（段内行；-1 = 无）。不进入 CFG 边：标签的「顺序落入」
	// 在段视图里是函数边界，进入是运行期事件。
	QList<int> bodyEntry;
	bool uncertain = false;

	struct Cell {
		OperandType type;
		eravar::VariableKey storage{};
		QVariant initial;
		int sourceSlot = -1;
	};
	struct Observation {
		int row;
		Id input;
	};
	class Row {
	public:
		Id current(int cell) const {
			const auto& state = m_cells[cell];
			return state.row == m_row ? state.definition : -2 - cell;
		}
		Id literal(OperandType, QVariant);
		Id operation(Op, OperandType, std::initializer_list<Id>, TokenType = TokenType::UNKNOWN);
		Id load(OperandType, eravar::VariableKey, std::span<const Id> inputs);
		Id storeMemory(int cell, eravar::VariableKey, std::span<const Id> inputs);
		Id define(Op, int cell, Id input);
		Id define(Op, int cell, std::span<const Id> inputs);
		Id opaque(std::span<const Id> inputs);
		void observe(Id);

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