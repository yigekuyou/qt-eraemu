/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef ERAENGINE_GAMEPROC_SSA_IR_H
#define ERAENGINE_GAMEPROC_SSA_IR_H

#include "instruction_ir.h"
#include "node_id.h"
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
#include <utility>

struct ScriptData;
struct LogicalLine;
class ExpressionEvaluator;
class VariableStorage;
class GameBaseData;

namespace execution {

class SourceTable;   // IR 之外：源位置表（GameProc/source_table.h）

// NodeId 在 node_id.h：Instruction 也要带「段身份 = 一个节点地址」，
// 而 Instruction 不该 include 整个 SsaIr。

enum class Test : quint8 { Evaluate, Never, Always };

using IntegerCase = std::pair<qint64, NodeId>;

enum class CaseLookup : quint8 { None, Direct, String, Integer, DenseInteger };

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
	int indexedArms = 0; // leading literal CASE arms covered by this table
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
	// 本节点在**谁的 this** 上操作（下标进 SsaIr::m_thisScopes，0 = 全局）。
	// 顺序执行不改变它：段内所有节点共享段首 @标签定义的那一份 this，
	// 于是「这条指令动的是哪个 this」是一次查表，不看运行期作用域栈。
	int thisId = 0;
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
	[[nodiscard]] const QList<NodeId>& entries() const { return m_entries; }
	[[nodiscard]] int blockOf(NodeId node) const {
		return node.valid() && node.index() < m_blockOfNode.size() ? m_blockOfNode.at(node.index()) : -1;
	}
	[[nodiscard]] const QList<int>& successors(int block) const { return m_blocks.at(block).successors; }
	[[nodiscard]] const QList<int>& predecessors(int block) const { return m_blocks.at(block).predecessors; }
	[[nodiscard]] bool reachable(int block) const { return m_reachable.value(block, false); }

private:
	friend class SsaIr;
	QList<SsaBlock> m_blocks;
	QList<NodeId> m_entries;
	QList<int> m_blockOfNode;
	QList<bool> m_reachable;
};

// 支配森林：每个函数入口自支配，跨函数的节点互不支配。
// Cooper-Harvey-Kennedy 计算 idom，DFS 前后序用于 O(1) 支配判定。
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
			SelectInteger, BitAndImmediate, PureCall, ImageEffect, Gui, StringConcat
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
			qint64 value = 0; // literal, mask, snapshot slot, select arm or builtin opcode
		};
		// Snapshot slots carry values only. Dynamic reads resolve at most three coordinates each.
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
		struct Read {
			ExprPtr variable;
			std::array<int, 3> indices{-1, -1, -1}; // use only earlier snapshot slots
		};
		QList<Read> reads;
		QList<int> callArguments;
		eravar::ScopeId scope = eravar::kGlobalScope;
		int root = -1;
		// 任一个槽读不出来（或该名字装载期是常量）就返回 nullopt：调用方退回串行求值。
		[[nodiscard]] std::optional<Snapshot> snapshot(VariableStorage&, ExpressionEvaluator&) const;
		[[nodiscard]] std::optional<qint64> evaluate(std::span<const qint64> snapshot) const;
		// 消费前的复核：快照必须仍然是提交时那一份。
		[[nodiscard]] bool matches(VariableStorage&, ExpressionEvaluator&, const Snapshot&) const;
		[[nodiscard]] std::optional<qint64> evaluateAt(int, std::span<const qint64>) const;
	};

	// A GUI token is one independently executable SSA value. Its program owns
	// only immutable integer work. The target is the retirement point on the
	// interpreter path, so completion order is unrelated to source order.
	// position is the static GUI-effect definition for this token. It is not
	// read by the worker or reconstructed during retirement.
	struct GuiToken {
		NodeId target;
		NodeId position;
		std::shared_ptr<const Program> program;
	};
	struct ValueLookahead {
		NodeId target;
		std::shared_ptr<const Program> program;
	};

	const Program* conditionProgram(NodeId target) const {
		const auto it = m_conditionPrograms.constFind(target.index());
		return it == m_conditionPrograms.cend() ? nullptr : it.value().get();
	}
	std::span<const ValueLookahead> assignmentLookaheads(NodeId launch) const {
		const auto it = m_assignmentLookaheads.constFind(launch.index());
		if (it == m_assignmentLookaheads.cend()) return {};
		return {it->constData(), size_t(it->size())};
	}
	const ValueLookahead* conditionLookahead(NodeId launch) const {
		const auto it = m_ifLookaheads.constFind(launch.index());
		return it == m_ifLookaheads.cend() ? nullptr : &it.value();
	}
	std::span<const GuiToken> guiTokens(NodeId launch) const {
		const auto it = m_guiTokens.constFind(launch.index());
		return it == m_guiTokens.cend() ? std::span<const GuiToken>{}
			: std::span<const GuiToken>{it->constData(), size_t(it->size())};
	}
	const GuiToken* guiToken(NodeId target) const {
		for (const auto& tokens : m_guiTokens)
			for (const auto& token : tokens)
				if (token.target == target) return &token;
		return nullptr;
	}
	bool hasLookaheads() const {
		return !m_guiTokens.isEmpty() || !m_ifLookaheads.isEmpty() || !m_assignmentLookaheads.isEmpty();
	}


	// 降级：positions 写进 IR 之外的 source；IR 自身不保存任何源行。
	static SsaIr lower(const ScriptData& script, SourceTable& source, bool specialize,
					   int begin = 0, int end = -1, bool cacheSegments = false);
	// Runtime and deferred load work use the same one-row AST-table boundary.
	// The temporary table is owned by this lowering call and never escapes.
	static SsaIr lowerLine(LogicalLine line, SourceTable& source, bool specialize = false);
	void releaseSegments() { m_segments.clear(); }
	qsizetype eliminatedOperations() const { return m_eliminatedOperations; }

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
	// 运行期「advance」沿显式顺序边前进。
	// 热路径用：节点下标进、节点下标出（-1 = 无效）。不构造 NodeId/Address。
	[[nodiscard]] int nextNodeIndex(int index) const {
		if (index < 0 || index >= m_nodes.size()) return -1;
		return m_nodes.at(index).fallthrough.index();
	}
	[[nodiscard]] NodeId nextNode(NodeId node) const { return fallthrough(node); }
	// 段内符号：@函数标签 / $GOTO 标签（名字大写折叠）。运行期片段 IR = 一个
	// 函数段，名字段内唯一；整表 IR 里同名 @ 可有多份。
	// $GOTO 标签只在**本函数段**内有效，段身份 segmentLabel 是该段 @标签自己的
	// **节点地址**（不是源行）。片段 IR 只有一段，可以省掉这个参数。
	[[nodiscard]] NodeId labelNode(const QString& name, bool functionLabel,
								   NodeId segmentLabel = {}) const;
	// 脚本级查询（不指定段）：@ 第一份声明；$ 节点序最早的一份。
	[[nodiscard]] NodeId firstLabelNode(const QString& name, bool functionLabel) const;
	// 全部标签声明（行序）。这张列表只给装载期建「声明行 -> 执行地址」的外部索引
	// 用：行在那张索引里，节点在这里，两者只在装载期见一次面。
	struct LabelEntry {
		QString name;
		NodeId node;
		bool function = true;
	};
	[[nodiscard]] const QList<LabelEntry>& labels() const { return m_labelDeclarations; }
	bool hasLabels() const { return !m_functionLabels.isEmpty() || !m_gotoLabels.isEmpty(); }
	// ---- 控制流图 / 支配树 ----------------------------------------------
	[[nodiscard]] const ControlFlow& controlFlow() const { return m_cfg; }
	[[nodiscard]] const DominatorTree& dominators() const { return m_dom; }

	// ---- this（执行接收者 / 继承关系）------------------------------------
	// ERB 的 this = 当前执行帧的私有作用域（LOCAL / ARGS / 私有变量 / 私有常量）。
	// 它在**顺序执行**里不变：只有进入另一个段（CALL/JUMP 到别的 @标签 / 入口）
	// 才换成对方的 this。所以 IR 不需要每个节点各存一份作用域 —— 每段由段首
	// @标签**定义**一份 this（scope 取自该段），段内节点按**继承**共享它。
	//
	// 于是三件事都是查表，而不是运行期推栈：
	//   thisScope(thisIdAt(node))   这条指令在谁的 this 上操作
	//   sameThis(a, b)              两条指令是不是同一个 this（顺序段判定）
	//   operatesOnThis(node)        这条指令是否**触碰** this 的私有存储
	//                               （装载期由操作数定型结果算出，不看名字）
	struct ThisScope {
		eravar::ScopeId scope = eravar::kGlobalScope;
		NodeId origin;      // 定义它的段首节点；无效 = 全局 this（文件头段）
		int parent = -1;    // 上级 this（-1 = 根，即全局 this）——继承关系在这里
		int depth = 0;      // 全局 this = 0，函数段 = 1（ERB 没有嵌套函数）
	};
	// 0 号恒为全局 this，所以「没有私有作用域」不需要哨兵值。
	[[nodiscard]] const ThisScope& thisScope(int id) const;
	[[nodiscard]] int thisIdAt(NodeId node) const {
		const auto* n = nodeAt(node);
		return n ? n->thisId : 0;
	}
	[[nodiscard]] bool sameThis(NodeId a, NodeId b) const { return thisIdAt(a) == thisIdAt(b); }
	// 该指令是否对 this 操作（读写私有存储）。装载期定型结果，运行期只读。
	[[nodiscard]] bool operatesOnThis(NodeId node) const {
		const auto* n = nodeAt(node);
		return n && n->instruction.thisRelative;
	}
	[[nodiscard]] qsizetype thisScopeCount() const { return m_thisScopes.size(); }

	// ---- 原语的 this ------------------------------------------------------
	// 复合 token 展开出来的原语序列共享一个 this：它们操作的是同一条指令的
	// 同一份操作数、同一个执行帧。这张表是 IR 里**所有** this 的登记处：
	//   node   —— 操作数在哪
	//   thisId —— 执行接收者（ThisScope 下标，即「在谁的帧上」）
	//   first/count —— 该 this 覆盖的原语区间
	// 于是任何一条原语（Primitive::self）都能落到这里，回答「我在操作谁」。
	struct PrimitiveThis {
		NodeId node;
		int thisId = 0;
		qint32 first = 0;
		qint32 count = 0;
	};
	[[nodiscard]] const QList<PrimitiveThis>& primitiveGroups() const { return m_primitiveGroups; }
	[[nodiscard]] const PrimitiveThis* primitiveThis(NodeId node) const {
		const auto it = m_primitiveThisByNode.constFind(node.index());
		return it == m_primitiveThisByNode.cend() ? nullptr : &m_primitiveGroups.at(int(it.value()));
	}
	// 该原语属于哪个 this（self.index 是表下标；未进表 / 越界 = nullptr）。
	[[nodiscard]] const PrimitiveThis* primitiveThis(const Primitive& primitive) const {
		if (!primitive.self.bound()) return nullptr;
		const auto index = qsizetype(primitive.self.index);
		return index < m_primitiveGroups.size() ? &m_primitiveGroups.at(index) : nullptr;
	}

	// ---- φ 插入点（Cytron 支配边界 + 活跃性剪枝）-------------------------
	// 一个变量的「定义点」= 该变量被写的节点集合。φ 只能落在定义点的**支配
	// 边界**上；插入的 φ 自己又定义了这个变量，所以沿边界继续传播到不动点。
	// 再按活跃性剪枝（pruned SSA）：变量在块入口不活跃 => φ 的结果没人用，不插。
	//
	// 版本身份由站点和定义类型共同组成。同一节点之前的 φ 与节点内
	// 指令的写入是两份不同的定义。Entry 表示初始值，外部边没有前驱块。
	struct Version {
		enum class Kind : quint8 { Entry, Phi, Write };
		Kind kind = Kind::Entry;
		NodeId node;
		friend bool operator==(const Version&, const Version&) = default;
	};
	struct PhiInput {
		int predecessor = -1;
		Version value;
	};
	struct PhiSite {
		int block = -1;
		NodeId node;
		QList<PhiInput> inputs;
		[[nodiscard]] bool trivial() const {
			const Version self{Version::Kind::Phi, node};
			const Version* same = nullptr;
			for (const auto& input : inputs) {
				if (input.value == self) continue;
				if (same && input.value != *same) return false;
				same = &input.value;
			}
			return true;
		}
	};

	// World orders all writes. Gui tracks the narrower, replaceable GUI position.
	using EffectKind = execution::EffectKind;
	struct EffectPosition {
		std::optional<Version> input;
		Version output;
		bool reads = false;
		bool mutates = false;
	};
	using GuiPosition = EffectPosition;
	[[nodiscard]] const EffectPosition* effectPosition(EffectKind kind, NodeId node) const {
		const auto& positions = m_effects[int(kind)].positions;
		if (!node.valid() || node.index() >= positions.size()) return nullptr;
		const auto& position = positions.at(node.index());
		return position.reads || position.mutates ? &position : nullptr;
	}
	[[nodiscard]] const QList<PhiSite>& effectPhis(EffectKind kind) const {
		return m_effects[int(kind)].phis;
	}
	[[nodiscard]] const GuiPosition* guiPosition(NodeId node) const {
		return effectPosition(EffectKind::Gui, node);
	}
	[[nodiscard]] const QList<PhiSite>& guiPositionPhis() const { return effectPhis(EffectKind::Gui); }
	// 只给插入点（节点序、去重）。liveIn 为空 = 不剪枝。
	[[nodiscard]] QList<NodeId> phiNodes(const QList<NodeId>& definitions) const;
	[[nodiscard]] QList<NodeId> phiNodes(const QList<NodeId>& definitions,
										 const std::function<bool(NodeId)>& liveIn) const;
	// 完整放置：插入点 + 每个前驱流入的定义（块序）。
	[[nodiscard]] QList<PhiSite> placePhis(const QList<NodeId>& definitions,
										   const std::function<bool(NodeId)>& liveIn = {}) const;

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

	// nullopt: dispatch must continue, from the ordered tail after an indexed miss.
	std::optional<NodeId> integerCaseTarget(const Exit& exit, qint64 number) const;

	using StringAssignments = QHash<int, Instruction::StringAssignment>; // 源行 -> IR 替换
	using HtmlVariants = QHash<int, QList<Instruction::HtmlVariant>>;
	// 降级期换算要查源位置表：表是唯一权威，IR 不存行号。
	void lowerInstructions(const ScriptData& script, const SourceTable& source,
						   ExpressionLowering* finalized = nullptr,
						   const StringAssignments& stringAssignments = {}, const HtmlVariants& htmlVariants = {});
	struct Rewrite {
		enum Kind { Branch, Integer, Expression, Elide } kind;
		qint64 value = 0;
	};
	using Rewrites = QHash<int, Rewrite>;
	static std::optional<qint64> foldInteger(TokenType, qint64, qint64);
	void lowerExecutableValues(const ScriptData& script, const SourceTable& source,
			const Rewrites& = {}, const QHash<QString, qint64>& stableGlobals = {});
	void setLoopPolicy(NodeId node, LoopPolicy policy);

	// 可执行、行局部的 SSA 每次使用都读运行期存储。
	// 无效的 SSA 根使用指令自己的值 IR。
	struct CountedValues {
		ExprPtr counter;
		qint64 start, step;
		QList<qint64> values;
		QList<quint8> active;
		ExprPtr phiInput;
		QList<qint64> expected;
		std::optional<qint64> lookup(qint64 current, std::optional<qint64> input = {}) const;
	};
	const CountedValues* countedValues(NodeId node) const {
		const auto it = m_countedValues.constFind(node.index());
		return it == m_countedValues.cend() ? nullptr : &it.value();
	}
	Values::Id expression(NodeId node) const { return exit(node).expression; }
	QVariant evaluate(Values::Id, const Expr& source, ExpressionEvaluator&,
					  VariableStorage*, GameBaseData*, eravar::ScopeId) const;
	std::optional<qint64> evaluateInt(Values::Id, ExpressionEvaluator&, VariableStorage*, eravar::ScopeId) const;

	// 装载期分析的段视图（源行索引）。运行期不使用。
	Segment buildSegment(const ScriptData& script, const SourceTable& source, int begin, int end) const;

private:
	QHash<int, CountedValues> m_countedValues;
	void lowerCounted(NodeId, int& budget);
	Values::Id lowerExpression(NodeId, const ExprPtr&);
	NodeId lowerGuiToken(NodeId, NodeId priorLaunch);
	enum class LookaheadKind { Condition, Print, Assignment };
	NodeId lowerLookahead(NodeId, const ExprPtr&, eravar::ScopeId, LookaheadKind, NodeId priorLaunch = {});
	QVariant evaluateValue(Values::Id, ExpressionEvaluator&, VariableStorage*,
						   GameBaseData*, eravar::ScopeId) const;
	std::optional<qint64> evaluateValueInt(Values::Id, ExpressionEvaluator&, VariableStorage*, eravar::ScopeId) const;
	void buildControlFlow(const ScriptData& script, const SourceTable& source, int begin, int end, bool cacheSegments);
	void buildDominators();
	struct EffectFlow {
		QList<EffectPosition> positions;
		QList<PhiSite> phis;
	};
	void buildEffectDataflow();
	// this 表：每段一份（段首 @标签定义，段内继承）。在 lowerInstructions 末尾建，
	// 因为段身份（Instruction::segmentLabel）与 scopeId 都在那里才齐。
	void buildThisScopes();

	QList<SsaNode> m_nodes;
	Values m_expressions;
	qsizetype m_eliminatedOperations = 0;
	QHash<int, std::shared_ptr<const Segment>> m_segments;
	QList<ExprPtr> m_runtimeValues;
	QList<QList<ExprPtr>> m_stringConcats;
	const QHash<QString, qint64>* m_stableGlobals = nullptr;
	QList<LoopPolicy> m_loopPolicies;
	QList<IfConversion> m_ifConversions;
	QHash<int, ValueLookahead> m_ifLookaheads;
	QHash<int, QList<ValueLookahead>> m_assignmentLookaheads;
	QHash<int, std::shared_ptr<const Program>> m_conditionPrograms;
	QHash<int, QList<GuiToken>> m_guiTokens; // keyed by launch
	QList<std::array<qint64, 2>> m_integerChoices;
	QList<QHash<QString, NodeId>> m_stringCases;
	QList<QList<IntegerCase>> m_integerCases;
	EffectFlow m_effects[int(EffectKind::Count)];
	struct DenseCases {
		qint64 first;
		QList<NodeId> targets;
	};
	QList<DenseCases> m_denseCases;
	QList<Arm> m_arms;

	ControlFlow m_cfg;
	DominatorTree m_dom;
	// this 的继承表：0 = 全局；其余每项对应一个段首 @标签（origin）。
	QList<ThisScope> m_thisScopes{ThisScope{}};
	// 段身份（段首节点下标；-1 = 文件头段）-> this id。同一段只有一个 this。
	QHash<int, int> m_thisOfSegment;
	// 原语序列的 this 登记处（每个带原语的节点一条）。
	QList<PrimitiveThis> m_primitiveGroups;
	QHash<int, int> m_primitiveThisByNode;   // 节点下标 -> m_primitiveGroups 下标
	// 节点级边（值 = 节点下标；== nodeCount 表示段尾）。CFG/支配树共用一份。
	QList<QVarLengthArray<int, 2>> m_successors;
	bool m_ignoreFunctionCase = true;
	bool m_ignoreGotoCase = true;
	QList<LabelEntry> m_labelDeclarations;            // 行序的全部声明（行 -> 地址建表用）
	QHash<QString, NodeId> m_functionLabels;          // 名字 -> 第一份声明（查询用）
	// 段身份 -> 节点：键是该段 @标签自己的节点下标（-1 = 文件头段），不是源行。
	QHash<int, NodeId> m_segmentEntries;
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

	// 循环收尾行（REND/NEXT/WEND/LOOP）的回边目标 = 循环头行；不是收尾给 -1。
	// 分析 Pass 以前用 `lines[closer].jumpTo - begin` 求这个值（源行减法），
	// 现在直接读段视图里的回边 —— 段视图的边就是 CFG 的边。
	[[nodiscard]] int loopHeadRow(int row) const {
		if (row < 0 || row >= lines.size()) return -1;
		for (const int next : lines.at(row).next)
			if (next < row) return next;
		return -1;
	}

private:
	void prunePhis(std::span<const Id> phis);
	void compactCells();
	QList<QList<int>> m_predecessors;
	QList<Cell> m_cells;
	QList<Observation> m_observations;
};

} // namespace execution
#endif