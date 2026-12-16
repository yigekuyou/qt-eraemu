/* SPDX-License-Identifier: GPL-3.0-or-later */
// SsaExecutor / SsaIr::Program 的契约测试。
//
// 三件事：
//   1. 线性化程序的整数语义（短路、除零、溢出即「算不出」）与手算一致；
//   2. 随机 DAG 上，线性化求值与一份独立的递归求值逐点相等；
//   3. 提交/复核协议在多线程下确定：同一 (program, snapshot) 在任何线程、
//      任何时刻都得到同一个值；池饱和时 submit 返回 nullopt 而不是排队等待。
#include "ssa_executor.h"
#include "ir_optimizer.h"
#include "era_parse_table.h"
#include "execution_engine.h"
#include "expression_evaluator.h"
#include "process_state.h"
#include "program_analysis.h"
#include "script_runner.h"
#include "variable_storage.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QThread>
#include <QThreadPool>

#include <cstdio>
#include <random>
#include <thread>
#include <vector>

using execution::SsaExecutor;
using execution::SsaIr;
using Op = SsaIr::Values::Op;

namespace {

int failures = 0;

void expect(bool ok, const char* what) {
	if (ok) return;
	std::printf("FAIL %s\n", what);
	++failures;
}

// ---- 1. 手写用例 ---------------------------------------------------------
struct Builder {
	SsaIr::Program program;
	SsaIr::Program::Snapshot inputs;

	int literal(qint64 value) {
		SsaIr::Program::Node node;
		node.op = Op::Literal;
		node.value = value;
		program.nodes.append(node);
		return int(program.nodes.size() - 1);
	}
	int slot(qint64 value) {
		SsaIr::Program::Node node;
		node.op = Op::RuntimeValue;
		node.value = qint64(inputs.count);
		inputs.values[size_t(inputs.count++)] = value;
		program.nodes.append(node);
		return int(program.nodes.size() - 1);
	}
	int bitAnd(int left, qint64 mask) {
		SsaIr::Program::Node node;
		node.op = Op::BitAndImmediate;
		node.token = TokenType::BIT_AND;
		node.left = left;
		node.value = mask;
		program.nodes.append(node);
		return int(program.nodes.size() - 1);
	}
	int binary(TokenType token, int left, int right) {
		SsaIr::Program::Node node;
		node.op = Op::Binary;
		node.token = token;
		node.left = left;
		node.right = right;
		program.nodes.append(node);
		return int(program.nodes.size() - 1);
	}
	std::shared_ptr<const SsaIr::Program> finish(int root) {
		program.root = root;
		program.scope = eravar::kGlobalScope;
		return std::make_shared<const SsaIr::Program>(program);
	}
};

void checkHandwritten() {
	{
		Builder b;
		int x = b.slot(1);
		for (int i = 0; i < 24; ++i) x = b.binary(TokenType::PLUS, x, x);
		const auto ratio = b.finish(b.binary(TokenType::DIVIDE, x, x));
		expect(ratio->evaluateAt(x, b.inputs.span()) == (qint64{1} << 24), "shared DAG");
		expect(ratio->evaluate(b.inputs.span()) == 1, "shared divisor");
		b.inputs.values[0] = 0;
		expect(!ratio->evaluate(b.inputs.span()), "shared zero divisor on a fresh snapshot");
	}
	{
		Builder b;
		const int sum = b.binary(TokenType::PLUS, b.slot(2), b.slot(3));
		const int masked = b.bitAnd(sum, 0xF);
		const auto program = b.finish(masked);
		const auto value = program->evaluate(b.inputs.span());
		expect(value.has_value() && *value == ((2 + 3) & 0xF), "bitand+add");
	}
	{
		Builder b;
		const int product = b.binary(TokenType::MULTIPLY, b.slot(6), b.slot(7));
		const auto program = b.finish(product);
		const auto value = program->evaluate(b.inputs.span());
		expect(value.has_value() && *value == 42, "multiply");
	}
	{   // 除零：算不出，返回 nullopt（由串行求值报错）
		Builder b;
		const int quotient = b.binary(TokenType::DIVIDE, b.slot(1), b.slot(0));
		const auto program = b.finish(quotient);
		expect(!program->evaluate(b.inputs.span()).has_value(), "divide by zero");
	}
	{   // 短路只对 && / || 成立：`0 && (1/0)` 是 0，右侧不该求值。
		Builder b;
		const int zero = b.slot(0);
		const int divide = b.binary(TokenType::DIVIDE, b.slot(1), b.slot(0));
		SsaIr::Program::Node node;
		node.op = Op::Binary;
		node.token = TokenType::AND;
		node.left = zero;
		node.right = divide;
		b.program.nodes.append(node);
		const auto program = b.finish(int(b.program.nodes.size() - 1));
		const auto value = program->evaluate(b.inputs.span());
		expect(value.has_value() && *value == 0, "short circuit");
	}
	{   // 乘法不短路：0 * (1/0) 仍然算不出（与串行求值一致）。
		Builder b;
		const int zero = b.slot(0);
		const int divide = b.binary(TokenType::DIVIDE, b.slot(1), b.slot(0));
		SsaIr::Program::Node node;
		node.op = Op::Binary;
		node.token = TokenType::MULTIPLY;
		node.left = zero;
		node.right = divide;
		b.program.nodes.append(node);
		const auto program = b.finish(int(b.program.nodes.size() - 1));
		expect(!program->evaluate(b.inputs.span()).has_value(), "no multiply short circuit");
	}
	{   // 溢出：算不出（诊断留给串行路径）。
		Builder b;
		const int product = b.binary(TokenType::MULTIPLY, b.slot(std::numeric_limits<qint64>::max()),
									 b.slot(2));
		const auto program = b.finish(product);
		expect(!program->evaluate(b.inputs.span()).has_value(), "overflow");
	}
	{   // 快照比读集短：拒绝求值，而不是越界读。
		Builder b;
		const auto program = b.finish(b.slot(1));
		expect(b.inputs.count == 1, "snapshot recorded");
		expect(!program->evaluate({}).has_value(), "empty snapshot rejected");
		expect(program->evaluate(b.inputs.span()).has_value(), "full snapshot accepted");
	}
}

// ---- 2. 随机 DAG：线性化求值 vs 独立递归求值 -----------------------------
TokenType randomToken(std::mt19937& rng) {
	switch (rng() % 6) {
	case 0: return TokenType::PLUS;
	case 1: return TokenType::MINUS;
	case 2: return TokenType::MULTIPLY;
	case 3: return TokenType::DIVIDE;
	case 4: return TokenType::MODULO;
	default: return TokenType::BIT_AND;
	}
}

// 独立实现：直接按节点数组递归求值，规则与文档一致（除零/溢出 -> 无值）。
// 溢出判断走**无符号幅值**，避免在 oracle 里踩到有符号溢出的 UB。
quint64 magnitude(qint64 value) {
	return value < 0 ? quint64(-(value + 1)) + 1 : quint64(value);
}
bool mulOverflow(qint64 a, qint64 b, qint64& out) {
	const bool negative = (a < 0) != (b < 0);
	const quint64 limit = negative ? quint64(std::numeric_limits<qint64>::max()) + 1
								   : quint64(std::numeric_limits<qint64>::max());
	const quint64 left = magnitude(a);
	const quint64 right = magnitude(b);
	if (right != 0 && left > limit / right) return true;
	const quint64 product = left * right;
	out = negative ? qint64(~product + 1) : qint64(product);
	return false;
}

std::optional<qint64> oracle(const QList<SsaIr::Program::Node>& nodes, int id,
							 const SsaIr::Program::Snapshot& inputs) {
	const auto& node = nodes.at(id);
	if (node.op == Op::Literal) return node.value;
	if (node.op == Op::RuntimeValue) {
		const auto slot = size_t(node.value);
		return slot < size_t(inputs.count) ? std::optional<qint64>(inputs.values[slot]) : std::nullopt;
	}
	if (node.op == Op::BitAndImmediate) {
		if (const auto left = oracle(nodes, node.left, inputs)) return *left & node.value;
		return std::nullopt;
	}
	if (node.op != Op::Binary) return std::nullopt;
	const auto left = oracle(nodes, node.left, inputs);
	if (!left) return std::nullopt;
	const auto right = oracle(nodes, node.right, inputs);
	if (!right) return std::nullopt;
	qint64 out = 0;
	switch (node.token) {
	case TokenType::PLUS:
		if ((*right > 0 && *left > std::numeric_limits<qint64>::max() - *right)
			|| (*right < 0 && *left < std::numeric_limits<qint64>::min() - *right)) return std::nullopt;
		return *left + *right;
	case TokenType::MINUS:
		if ((*right < 0 && *left > std::numeric_limits<qint64>::max() + *right)
			|| (*right > 0 && *left < std::numeric_limits<qint64>::min() + *right)) return std::nullopt;
		return *left - *right;
	case TokenType::MULTIPLY:
		if (mulOverflow(*left, *right, out)) return std::nullopt;
		return out;
	case TokenType::DIVIDE:
		if (*right == 0) return std::nullopt;
		if (*left == std::numeric_limits<qint64>::min() && *right == -1) return std::nullopt;
		return *left / *right;
	case TokenType::MODULO:
		if (*right == 0) return std::nullopt;
		return *left % *right;
	case TokenType::BIT_AND:
		return *left & *right;
	default:
		return std::nullopt;
	}
}

void checkRandomDags() {
	std::mt19937 rng(20261209);
	for (int round = 0; round < 200; ++round) {
		Builder b;
		const int width = 4;
		for (int i = 0; i < width; ++i) b.slot(qint64(rng() % 200) - 100);
		QList<int> leaves;
		for (int i = 0; i < width; ++i) leaves.append(i);   // 前 width 个节点就是槽
		const int operations = 8 + int(rng() % 40);
		int root = 0;
		for (int i = 0; i < operations; ++i) {
			const int left = leaves.at(size_t(rng() % size_t(leaves.size())));
			const int right = leaves.at(size_t(rng() % size_t(leaves.size())));
			root = b.binary(randomToken(rng), left, right);
			leaves.append(root);
		}
		const auto program = b.finish(root);
		const auto expected = oracle(b.program.nodes, root, b.inputs);
		const auto actual = program->evaluate(b.inputs.span());
		if (expected.has_value() != actual.has_value()
			|| (expected && *expected != *actual)) {
			std::printf("FAIL random dag round=%d expected=%s actual=%s\n", round,
						expected ? qPrintable(QString::number(*expected)) : "none",
						actual ? qPrintable(QString::number(*actual)) : "none");
			++failures;
			return;
		}
	}
}

// ---- 3. 提交/复核协议 -----------------------------------------------------
// ---- 3. 控制流图与支配树 ------------------------------------------------
void checkControlFlow() {
	ProcessState state;
	EraParseTable table(&state);
	const QString script = QStringLiteral("CFG.ERB");
	const QStringList source{
		QStringLiteral("@CFGTEST"),
		QStringLiteral("IF LOCAL:0"),
		QStringLiteral("LOCAL:1 = 1"),
		QStringLiteral("ELSE"),
		QStringLiteral("LOCAL:1 = 2"),
		QStringLiteral("ENDIF"),
		QStringLiteral("REPEAT 3"),
		QStringLiteral("LOCAL:1 += 1"),
		QStringLiteral("REND"),
		QStringLiteral("FORCEWAIT"),
		QStringLiteral("RETURN 1"),
	};
	if (!table.loadScript(script, table.buildScriptAst(script, source))) {
		expect(false, "cfg fixture loads");
		return;
	}
	table.markLoadComplete();
	const auto* data = table.script(script);
	expect(data != nullptr, "cfg fixture script exists");
	if (!data) return;
	const auto& ir = data->ir();
	const auto& cfg = ir.controlFlow();
	const auto& dom = ir.dominators();

	expect(ir.nodeCount() == source.size(), "one node per source row");
	// 段身份是**节点地址**，不是源行：@标签节点指向自己，段内其它节点指向它。
	expect(ir.labels().size() == 1, "one label declaration recorded");
	expect(ir.instructionAt(execution::NodeId(0))
			&& ir.instructionAt(execution::NodeId(0))->segmentLabel == execution::NodeId(0),
		   "segment identity is the label node itself");
	expect(ir.instructionAt(execution::NodeId(3))
			&& ir.instructionAt(execution::NodeId(3))->segmentLabel == execution::NodeId(0),
		   "every node of a segment points at the same segment label node");
	expect(cfg.blocks().size() > 1, "basic blocks are split at branches");
	expect(dom.built(), "dominator tree is built");
	expect(dom.entry() == execution::NodeId(0), "entry is the first node");

	// ENDIF may be the final source row. AST structure pairing and SSA lowering
	// must preserve the terminal continuation without manufacturing a NodeId.
	{
		EraParseTable terminalTable(&state);
		const QString terminalScript = QStringLiteral("CFG_TERMINAL_ENDIF.ERB");
		const QStringList terminalSource{
			QStringLiteral("@CFGTEST"),
			QStringLiteral("IF 1"),
			QStringLiteral("ENDIF"),
		};
		expect(terminalTable.loadScript(terminalScript,
				terminalTable.buildScriptAst(terminalScript, terminalSource)),
			"terminal ENDIF fixture loads");
		terminalTable.markLoadComplete();
		const auto* terminalData = terminalTable.script(terminalScript);
		expect(terminalData != nullptr, "terminal ENDIF script exists");
		if (terminalData) {
			const auto& terminalIr = terminalData->ir();
			expect(terminalIr.nodeCount() == terminalSource.size(),
				"terminal ENDIF keeps its AST/IR row");
			expect(terminalIr.isExitNode(terminalIr.exit(execution::NodeId(1)).target),
				"terminal ENDIF has an end-of-segment continuation");
		}
	}

	// Runtime commands use the same AST/validation/Instruction path and can
	// publish a detached SSA unit without entering the loaded script table.
	{
		ParseDiagnostics diagnostics;
		const auto before = table.scriptCount();
		auto pending = table.compileLine(QStringLiteral("CALL CFGTEST"), diagnostics, false);
		expect(!pending.ssa,
			"runtime compile returns instruction IR without retaining AST");
		expect(pending.instruction.runnerInstruction == RunnerInstruction::CALL,
			"runtime compile lowers CALL through the regular instruction path");
		expect(pending.instruction.staticCallBound && pending.instruction.staticCallee(),
			"static CALL binds its stable function declaration before SSA");
		expect(!pending.requiresRuntimeResolution(),
			"stable CALL has no unresolved runtime binding");
		auto future = table.compileLineAsync(QStringLiteral("CALL CFGTEST"));
		const auto compiled = future.result();
		expect(compiled.ssa && compiled.ssa->nodeCount() == 1,
			"background runtime compile publishes one-node SSA");
		expect(table.scriptCount() == before,
			"temporary runtime SSA does not append a script");

		ParseDiagnostics unresolvedDiagnostics;
		auto unresolved = table.compileLine(QStringLiteral("IF UNKNOWN_RUNTIME"),
			unresolvedDiagnostics, true);
		expect(unresolved.requiresRuntimeResolution(),
			"unknown runtime variable is classified before SSA");
		expect(!unresolved.ssa,
			"unknown runtime variable does not freeze an SSA binding");
	}

	// 节点 -> 块是满射，块内首尾同块。
	int mismatchedBlocks = 0;
	for (int i = 0; i < ir.nodeCount(); ++i) {
		const int block = cfg.blockOf(execution::NodeId(i));
		if (block < 0 || block >= cfg.blocks().size()) ++mismatchedBlocks;
	}
	expect(mismatchedBlocks == 0, "every node belongs to a block");

	// 前驱/后继互为逆关系。
	int brokenEdges = 0;
	for (int b = 0; b < cfg.blocks().size(); ++b)
		for (const int next : cfg.successors(b))
			if (!cfg.predecessors(next).contains(b)) ++brokenEdges;
	expect(brokenEdges == 0, "successor/predecessor edges are symmetric");

	// 支配：自反；入口支配所有可达节点；n 的 idom 支配 n。
	int notDominated = 0, badIdom = 0;
	for (int i = 0; i < ir.nodeCount(); ++i) {
		const execution::NodeId node(i);
		const int block = cfg.blockOf(node);
		if (block < 0 || !cfg.reachable(block)) continue;
		if (!dom.dominates(node, node)) ++badIdom;
		if (!dom.dominates(dom.entry(), node)) ++notDominated;
		const auto idom = dom.immediateDominator(node);
		if (node != dom.entry() && (!idom.valid() || !dom.dominates(idom, node))) ++badIdom;
	}
	expect(notDominated == 0, "entry dominates every reachable node");
	expect(badIdom == 0, "immediate dominators dominate their nodes");

	// 节点级边：块内隐式连到下一个节点；块尾连到后继块的首节点。
	QList<QList<int>> nodeSuccessors(ir.nodeCount());
	for (int b = 0; b < cfg.blocks().size(); ++b) {
		const auto& block = cfg.blocks().at(b);
		for (int n = block.first.index(); n < block.last.index(); ++n) nodeSuccessors[n].append(n + 1);
		for (const int next : cfg.successors(b)) nodeSuccessors[block.last.index()].append(cfg.blocks().at(next).first.index());
	}
	QList<int> nodePredecessors(ir.nodeCount(), 0);
	for (int n = 0; n < ir.nodeCount(); ++n)
		for (const int next : std::as_const(nodeSuccessors).at(n))
			if (next >= 0 && next < ir.nodeCount()) ++nodePredecessors[next];

	// 结构断言：汇合点 = 第一个多前驱节点（IF 的两条臂在这里合流）。
	int ifNode = -1, mergeNode = -1, repeatNode = -1;
	for (int i = 0; i < ir.nodeCount(); ++i) {
		const auto* line = ir.instructionAt(execution::NodeId(i));
		if (!line) continue;
		if (line->runnerInstruction == RunnerInstruction::If && ifNode < 0) ifNode = i;
		if (line->runnerInstruction == RunnerInstruction::REPEAT) repeatNode = i;
	}
	for (int i = 1; i < ir.nodeCount(); ++i)
		if (nodePredecessors.at(i) >= 2) { mergeNode = i; break; }
	expect(ifNode >= 0, "IF node is present");
	expect(mergeNode > ifNode, "IF branches have a merge node");
	if (ifNode >= 0 && mergeNode > ifNode) {
		const execution::NodeId branch(ifNode), merge(mergeNode);
		expect(dom.dominates(branch, execution::NodeId(ifNode + 1)), "IF dominates then-arm");
		expect(dom.immediateDominator(merge) == branch, "merge is immediately dominated by IF");
		// IF 支配汇合点，所以汇合点不在 IF 自己的边界里；它在**臂**的边界里。
		bool armFrontierHasMerge = false;
		for (int i = ifNode + 1; i < mergeNode && !armFrontierHasMerge; ++i) {
			const auto frontier = dom.frontier(execution::NodeId(i));
			for (const auto& node : frontier) armFrontierHasMerge = armFrontierHasMerge || node == merge;
		}
		expect(armFrontierHasMerge, "an IF arm has the merge in its dominance frontier");
	}

	// ---- φ 插入点（支配边界 + 活跃性剪枝 + 重命名）-------------------------
	{
		// LOCAL:1 在两条臂上各定义一次 => 汇合点必须有一个 φ，
		// 两个操作数分别来自两条臂。
		const QList<execution::NodeId> defs{execution::NodeId(ifNode + 1), execution::NodeId(mergeNode - 1)};
		const auto sites = ir.placePhis(defs);
		expect(sites.size() == 1, "IF arms produce exactly one phi");
		if (sites.size() == 1) {
			const auto& site = sites.front();
			expect(site.node == execution::NodeId(mergeNode), "phi sits on the merge node");
			QList<execution::NodeId> writes;
			QList<int> predecessors;
			for (const auto& input : site.inputs) {
				predecessors.append(input.predecessor);
				if (input.value.kind == execution::SsaIr::Version::Kind::Write) writes.append(input.value.node);
			}
			expect(predecessors == cfg.predecessors(site.block), "phi has one operand per predecessor in order");
			expect(writes.contains(execution::NodeId(ifNode + 1)) && writes.contains(execution::NodeId(mergeNode - 1)),
				   "each arm flows its own definition into the phi");
			expect(!site.trivial(), "phi over two different definitions is not trivial");
		}
		// 剪枝：变量在块入口已经不活跃 => φ 没有读者，不插。
		const auto pruned = ir.placePhis(defs, [](execution::NodeId) { return false; });
		expect(pruned.isEmpty(), "phi is pruned when the cell is dead at block entry");
		// phiNodes 是同一份放置的节点视图。
		const auto nodes = ir.phiNodes(defs);
		expect(nodes.size() == sites.size(), "phiNodes mirrors placePhis");
		// 同一定义点重复给出不影响结果（集合语义）。
		const auto repeated = ir.placePhis(defs + defs);
		expect(repeated.size() == sites.size(), "duplicate definitions are collapsed");
	}
	{
		// 循环携带的定义：循环体里的定义在**循环头**产生 φ（回边的支配边界）。
		const auto sites = ir.placePhis({execution::NodeId(repeatNode + 1)});
		bool atLoopHead = false;
		for (const auto& site : sites)
			atLoopHead = atLoopHead || site.node == execution::NodeId(repeatNode + 1);
		expect(atLoopHead, "loop-carried definition gets a phi at the loop header");
	}

	// ---- 复合 token 的展开与 this ------------------------------------------
	{
		// FORCEWAIT 是一条复合 token：展开成「等一个键」+「不可跳过」两条原语，
		// 两条共享同一个 this（同一次等待）。
		const auto* wait = ir.instructionAt(execution::NodeId(9));
		expect(wait && wait->primitives.size() == 2, "FORCEWAIT expands into two primitives");
		if (wait && wait->primitives.size() == 2) {
			expect(wait->primitives.at(0).op == execution::PrimitiveOp::WaitKey
				   && wait->primitives.at(1).op == execution::PrimitiveOp::ModifierForce,
				   "wait then the skip-blocking modifier");
			expect(wait->primitives.at(0).self == wait->primitives.at(1).self,
				   "every step of one expansion shares one this");
			const auto* group = ir.primitiveThis(execution::NodeId(9));
			expect(group && group->node == execution::NodeId(9) && group->count == 2,
				   "the this table owns the expansion");
			expect(group && group->thisId == ir.thisIdAt(execution::NodeId(9)),
				   "primitive this carries the node's frame this");
			expect(ir.primitiveThis(wait->primitives.at(0)) == group,
				   "a primitive resolves back to its this");
		}
		// A += E 也是复合 token：读 -> 算 -> 写三步，共享一个 this。
		const auto* compound = ir.instructionAt(execution::NodeId(7));
		expect(compound && compound->primitives.size() == 3,
			   "A += E expands into read/compute/store");
		if (compound && compound->primitives.size() == 3) {
			expect(compound->primitives.at(0).op == execution::PrimitiveOp::ReadCell
				   && compound->primitives.at(1).op == execution::PrimitiveOp::BinaryOp
				   && compound->primitives.at(2).op == execution::PrimitiveOp::StoreCell,
				   "read-compute-store order");
			expect(compound->primitives.at(0).self == compound->primitives.at(2).self,
				   "read and store act on the same this");
		}
	}
	{
		// this 的继承关系：段首 @标签定义一份 this，段内节点全部继承它。
		expect(ir.thisScopeCount() == 2, "one private this plus the global one");
		const int id = ir.thisIdAt(execution::NodeId(1));
		expect(id != 0, "nodes inside @CFGTEST run on a private this");
		expect(ir.sameThis(execution::NodeId(1), execution::NodeId(10)),
			   "every node of a segment inherits the same this");
		const auto& scope = ir.thisScope(id);
		expect(scope.origin == execution::NodeId(0), "the @label node is where this is defined");
		expect(scope.depth == 1 && scope.parent == 0, "this inherits from the global this");
		// 对 this 操作：LOCAL 的读写在 IR 里是明确的（不是运行期按名字猜）。
		expect(ir.operatesOnThis(execution::NodeId(7)), "A += E on LOCAL touches this");
		expect(!ir.operatesOnThis(execution::NodeId(9)), "FORCEWAIT does not touch this");
	}

	// ---- 优化节点：φ 放置 + 并行/串行结果一致 -----------------------------
	{
		const auto summary = execution::optimizeFragment(ir, QStringLiteral("CFG.ERB"));
		expect(summary.ok(), "optimizer finds no structural problem");
		if (!summary.ok()) std::printf("  problem: %s\n", qUtf8Printable(summary.problems.first()));
		expect(summary.fragments == 1 && summary.nodes == ir.nodeCount(), "optimizer sees the whole fragment");
		// 只有**有定义**的单元才可能产生 φ；IF LOCAL:0 只读 LOCAL:0，所以
		// 分析里只有 LOCAL:1 一个单元（它是唯一被写过的）。
		expect(summary.cells == 1, "optimizer keeps only cells that are written");
		expect(summary.phiSites >= 2, "IF join and loop header both need a phi");
		expect(summary.trivialPhis == 0, "no trivial phi in this fixture");

		// 并行驱动必须与单线程结果逐项相等（合并按输入顺序，不看调度）。
		QList<execution::OptimizationInput> inputs;
		for (int i = 0; i < 8; ++i)
			inputs.append({&ir, QStringLiteral("CFG.ERB#%1").arg(i)});
		const auto parallel = execution::optimizeAll(inputs);
		QThreadPool single;
		single.setMaxThreadCount(1);
		const auto serial = execution::optimizeAll(inputs, &single);
		expect(parallel.phiSites == serial.phiSites && parallel.cells == serial.cells
			   && parallel.nodes == serial.nodes && parallel.problems == serial.problems,
			   "parallel merge equals serial merge");
		expect(serial.phiSites == summary.phiSites * 8, "each fragment contributes its own sites");
	}

	// 自然循环：REND 的回边指向循环体首节点（REPEAT + 1），头节点支配 latch。
	expect(repeatNode >= 0, "REPEAT node is present");
	bool loopFound = false;
	for (const auto& loop : dom.naturalLoops()) {
		// 回边目标是循环体首节点（REPEAT + 1）；REPEAT 本身在循环外（入口判断）。
		if (!loop.body.contains(execution::NodeId(repeatNode + 1))) continue;
		loopFound = true;
		expect(!loop.latches.isEmpty(), "natural loop has a latch");
		expect(dom.dominates(loop.header, loop.latches.front()), "loop header dominates its latch");
		bool latchLoopsBack = false;
		for (const int next : std::as_const(nodeSuccessors).at(loop.latches.front().index()))
			latchLoopsBack = latchLoopsBack || next == loop.header.index();
		expect(latchLoopsBack, "latch branches back to the loop header");
	}
	expect(loopFound, "REPEAT/REND is detected as a natural loop");
}

void checkLargeFragment() {
	ProcessState state;
	EraParseTable table(&state);
	const QString script = QStringLiteral("LARGE.ERB");
	QStringList source{QStringLiteral("@LARGE"), QStringLiteral("FLAG:1 = 1"),
		QStringLiteral("IF LOCAL:0"), QStringLiteral("LOCAL:1 = 1"),
		QStringLiteral("ELSE"), QStringLiteral("LOCAL:1 = 2"), QStringLiteral("ENDIF")};
	for (int i = 0; i < 4096; ++i) source.append(QStringLiteral("LOCAL:2 += LOCAL:0"));
	source.append(QStringLiteral("RETURN LOCAL:1 + FLAG:(LOCAL:0)"));
	if (!table.loadScript(script, table.buildScriptAst(script, source))) {
		expect(false, "large fragment loads");
		return;
	}
	table.markLoadComplete();
	const auto* data = table.script(script);
	if (!data) { expect(false, "large script exists"); return; }
	const QList<execution::OptimizationInput> inputs{{&data->ir(), script}};
	QThreadPool pool;
	pool.setMaxThreadCount(1);
	const auto serial = execution::optimizeAll(inputs, &pool);
	pool.setMaxThreadCount(4);
	const auto parallel = execution::optimizeAll(inputs, &pool);
	expect(serial.cells == 3 && serial.phiSites > 0, "dynamic FLAG read retained and distant LOCAL use live");
	expect(parallel.cells == serial.cells && parallel.phiSitesPerFragment == serial.phiSitesPerFragment
		&& parallel.trivialPhis == serial.trivialPhis && parallel.problems == serial.problems
		&& parallel.constantBranches == serial.constantBranches && parallel.elidedWrites == serial.elidedWrites,
		"large fragment preserves cross-range uses and dynamic exclusions");
}

// ---- 4. this 把同名存储单元隔开 -------------------------------------------
// 整表 IR 里两个函数的 `LOCAL:0` 是同一个名字，却是**不同的存储**（不同帧）。
// 单元键必须带 this，否则 φ 会被插到别的函数里去。
void checkThisSeparatesCells() {
	ProcessState state;
	EraParseTable table(&state);
	const QString script = QStringLiteral("TWOSEG.ERB");
	const QStringList source{
		QStringLiteral("@FIRST"),
		QStringLiteral("LOCAL:0 = 1"),
		QStringLiteral("RETURN 1"),
		QStringLiteral("@SECOND"),
		QStringLiteral("LOCAL:0 = 2"),
		QStringLiteral("RETURN 1"),
	};
	if (!table.loadScript(script, table.buildScriptAst(script, source))) {
		expect(false, "two-segment fixture loads");
		return;
	}
	table.markLoadComplete();
	const auto* data = table.script(script);
	if (!data) {
		expect(false, "two-segment fixture exists");
		return;
	}
	const auto& ir = data->ir();
	expect(ir.thisScopeCount() == 3, "two functions plus the global this");
	expect(!ir.sameThis(execution::NodeId(1), execution::NodeId(4)),
		   "the two functions run on different thises");
	expect(ir.thisScope(ir.thisIdAt(execution::NodeId(1))).origin == execution::NodeId(0)
		   && ir.thisScope(ir.thisIdAt(execution::NodeId(4))).origin == execution::NodeId(3),
		   "each @label node defines its function's this");

	const auto analysis = execution::analyzeFragment(ir);
	expect(analysis.ok(), "two-segment structure is consistent");
	expect(analysis.cells.size() == 2, "same LOCAL in two functions is two cells");
	if (analysis.cells.size() == 2)
		expect(analysis.cells.at(0).key.thisId != analysis.cells.at(1).key.thisId,
			   "cell keys are separated by this");
	const auto summary = execution::optimizeFragment(ir);
	expect(summary.ok() && summary.phiSites == 0, "straight-line functions need no phi");
}

void checkPrunedPhis() {
	const QString script = QStringLiteral("PRUNED.ERB");
	const QStringList source{
		QStringLiteral("@PRUNED"),
		QStringLiteral("#DIM GRID, 2, 32"),
		QStringLiteral("IF LOCAL:0"),
		QStringLiteral("LOCAL:1 = 1"),
		QStringLiteral("GRID:1:0 = 1"),
		QStringLiteral("ELSE"),
		QStringLiteral("LOCAL:1 = 2"),
		QStringLiteral("GRID:1:0 = 2"),
		QStringLiteral("ENDIF"),
		QStringLiteral("LOCAL:1 = 3"),
		QStringLiteral("GRID:0:31 = 3"),
		QStringLiteral("RETURN LOCAL:1 + GRID:1:(LOCAL:0)"),
	};
	for (const auto mode : {EraParseTable::IrLoadMode::Eager, EraParseTable::IrLoadMode::Background}) {
		ProcessState state;
		EraParseTable table(&state);
		if (!table.loadScript(script, table.buildScriptAst(script, source))) {
			expect(false, "pruned fixture loads");
			return;
		}
		table.markLoadComplete(mode, EraParseTable::AstRetention::Release);
		const auto summary = table.irOptimization();
		expect(summary.ok() && summary.cells == 3, "full array coordinates distinguish storage cells");
		expect(summary.phiSites == 1, "overwrite prunes a local phi but preserves the array phi");
	}
}

void checkEntryPhi() {
	ProcessState state;
	EraParseTable table(&state);
	const QString script = QStringLiteral("ENTRY_LOOP.ERB");
	const QStringList source{
		QStringLiteral("$LOOP"),
		QStringLiteral("LOCAL:0 += 1"),
		QStringLiteral("GOTO LOOP"),
	};
	if (!table.loadScript(script, table.buildScriptAst(script, source))) {
		expect(false, "entry loop fixture loads");
		return;
	}
	table.markLoadComplete();
	const auto* data = table.script(script);
	if (!data) return;
	const auto sites = data->ir().placePhis({execution::NodeId(1)});
	expect(sites.size() == 1, "backedge to the entry creates a phi");
	if (sites.size() == 1) {
		expect(sites.front().node == execution::NodeId(0), "entry phi is at node zero");
		const auto& inputs = sites.front().inputs;
		using Version = execution::SsaIr::Version;
		expect(inputs.size() == 2 && inputs.at(0).predecessor == -1 && inputs.at(0).value == Version{}
			   && inputs.at(1).value == Version{Version::Kind::Write, execution::NodeId(1)},
			   "entry phi has the initial value and the loop definition in predecessor order");
	}
}

void checkValueVersions() {
	SsaIr::Segment segment;
	const QList<int> edges[]{{1, 2}, {3}, {3}, {4, 6}, {3}, {3}, {}};
	segment.lines.resize(std::size(edges));
	const SsaIr::Segment::Cell cells[]{{OperandType::Int, {}, {}, -1}};
	segment.lowerValues(edges, cells, [](int line, SsaIr::Segment::Row& row) {
		if (line == 1 || line == 2) {
			const auto constant = row.literal(OperandType::Int, QVariant(line));
			row.define(Op::Store, 0, constant);
		} else if (line == 4) {
			const auto sum = row.operation(Op::Binary, OperandType::Int, {row.current(0), row.current(0)}, TokenType::PLUS);
			row.define(Op::Store, 0, sum);
			row.observe(row.current(0));
		} else if (line == 3 || line == 6) {
			row.observe(row.current(0));
		} else if (line == 5) {
			expect(false, "unreachable row does not define an SSA value");
		}
	});
	const auto& uses = segment.observations();
	expect(uses.size() == 3, "reachable rows publish three observations");
	if (uses.size() != 3) return;
	const int phi = uses.at(0).input;
	expect(segment.value(phi).op == Op::Phi && segment.value(phi).site == 3, "join and loop share one phi definition");
	expect(segment.predecessors(3) == QList<int>{1, 2, 4}, "unreachable predecessor cannot supply a phi operand");
	const auto incoming = segment.operands(phi);
	expect(incoming.size() == 3, "all reachable incoming edges have one value");
	if (incoming.size() != 3) return;
	for (size_t i = 0; i < incoming.size(); ++i) {
		const auto& write = segment.value(incoming[i]);
		expect(write.op == Op::Store && write.site == segment.predecessors(3).at(qsizetype(i)),
			   "each incoming write dominates the end of its own predecessor");
	}
	const auto loopWrite = uses.at(1).input;
	expect(loopWrite == incoming[2], "a same-row read sees the new write");
	const auto update = segment.operands(loopWrite);
	if (update.size() == 1) {
		const auto previous = segment.operands(update[0]);
		expect(previous.size() == 2 && previous[0] == phi && previous[1] == phi,
			   "the loop body update consumes the dominating phi");
	} else expect(false, "the loop write has one value operand");
	expect(uses.at(2).input == phi, "the exit uses the dominating phi version");
}

void checkWorldVersions() {
	ProcessState state;
	EraParseTable table(&state);
	const QString script = QStringLiteral("WORLD.ERB");
	const QStringList source{
		QStringLiteral("@WORLD"), QStringLiteral("LOCAL:0 = 1"),
		QStringLiteral("WHILE LOCAL:0"), QStringLiteral("CALL UPDATE_WORLD"),
		QStringLiteral("LOCAL:0 -= 1"), QStringLiteral("WEND"),
		QStringLiteral("PRINTL before"), QStringLiteral("PRINTL test"),
		QStringLiteral("PRINTL hello"), QStringLiteral("RANDOMIZE 42"),
		QStringLiteral("WAIT"), QStringLiteral("RANDOMIZE 43"), QStringLiteral("WAIT"),
		QStringLiteral("RETURN"), QStringLiteral("@UPDATE_WORLD"), QStringLiteral("RETURN"),
	};
	if (!table.loadScript(script, table.buildScriptAst(script, source))) {
		expect(false, "World fixture loads");
		return;
	}
	table.markLoadComplete();
	const auto& ir = table.script(script)->ir();
	using E = SsaIr::EffectKind;
	for (auto kind : {E::Audio, E::FileSystem, E::Input, E::Random, E::Memory}) {
		const auto* barrier = ir.effectPosition(kind, execution::NodeId(3));
		expect(barrier && barrier->mutates && barrier->input, "CALL updates each resource domain");
	}
	LogicalLine audio; audio.kind = LineKind::Instruction; audio.functionName = QStringLiteral("STOPBGM");
	const auto stop = execution::Instruction::lower(audio);
	expect(stop.domains[int(E::Audio)].mutates && !stop.domains[int(E::Random)].mutates, "recognized STOPBGM only touches audio");
	const auto* first = ir.effectPosition(E::Random, execution::NodeId(9));
	const auto* next = ir.effectPosition(E::Random, execution::NodeId(11));
	expect(first && next && next->input == first->output && !ir.effectPosition(E::Random, execution::NodeId(10))
		&& ir.effectPosition(E::Input, execution::NodeId(10)), "input leaves random chain intact");
	expect(ir.effectPosition(E::Input, execution::NodeId(12)) && !ir.effectPosition(E::Audio, execution::NodeId(12)),
		"WAIT touches input independently of audio");
	constexpr auto world = SsaIr::EffectKind::World;
	using Kind = SsaIr::Version::Kind;
	const auto* head = ir.effectPosition(world, execution::NodeId(2));
	const auto* call = ir.effectPosition(world, execution::NodeId(3));
	const auto* store = ir.effectPosition(world, execution::NodeId(4));
	expect(head && head->reads && !head->mutates && head->input == head->output
		&& head->output.kind == Kind::Phi, "loop condition reads the World phi");
	expect(head && call && store && call->input == head->output && call->mutates
		&& store->input == call->output && store->mutates, "CALL orders the next store");
	const auto& phis = ir.effectPhis(world);
	expect(phis.size() == 1 && phis.first().inputs.size() == 2 && head
		&& head->output == SsaIr::Version{Kind::Phi, phis.first().node},
		"only the loop join defines a phi, consumers do not duplicate it");
}

void checkGuiPositionVersions() {
	ProcessState state;
	EraParseTable table(&state);
	const QString script = QStringLiteral("GUI_POSITION.ERB");
	const QStringList source{
		QStringLiteral("@GUI_POSITION"),
		QStringLiteral("PRINTL first"), QStringLiteral("PRINTL second"),
		QStringLiteral("IF ARG:0"), QStringLiteral("PRINTL yes"),
		QStringLiteral("ELSE"), QStringLiteral("PRINTL no"), QStringLiteral("ENDIF"),
		QStringLiteral("LOCAL:0 = LINECOUNT"), QStringLiteral("CLEARLINE 1"),
		QStringLiteral("LOCAL:1 = LINECOUNT"), QStringLiteral("PRINTL last"),
		QStringLiteral("RETURN"),
	};
	if (!table.loadScript(script, table.buildScriptAst(script, source))) {
		expect(false, "GUI position fixture loads");
		return;
	}
	table.markLoadComplete();
	const auto& executable = table.script(script)->ir();
	using PositionKind = SsaIr::Version::Kind;
	const auto* merged = executable.effectPosition(SsaIr::EffectKind::World, execution::NodeId(8));
	expect(merged && merged->input && merged->input->kind == PositionKind::Phi && merged->mutates,
		"assignment consumes the joined PRINT World versions");
	const auto* thenPosition = executable.guiPosition(execution::NodeId(4));
	const auto* elsePosition = executable.guiPosition(execution::NodeId(6));
	const auto* branchRead = executable.guiPosition(execution::NodeId(8));
	const auto* clearPosition = executable.guiPosition(execution::NodeId(9));
	const auto* afterClearRead = executable.guiPosition(execution::NodeId(10));
	expect(thenPosition && elsePosition && branchRead && clearPosition && afterClearRead,
		"executable IR carries GUI position dataflow");
	if (thenPosition && elsePosition && branchRead && clearPosition && afterClearRead) {
		expect(thenPosition->output == SsaIr::Version{PositionKind::Write, execution::NodeId(4)}
			&& elsePosition->output == SsaIr::Version{PositionKind::Write, execution::NodeId(6)},
			"branch PRINT effects define path-local positions");
		expect(branchRead->reads && !branchRead->mutates && branchRead->input
			&& branchRead->input->kind == PositionKind::Phi,
			"branch GUI read consumes a statically known phi position");
		expect(clearPosition->mutates && !clearPosition->reads
			&& clearPosition->output == SsaIr::Version{PositionKind::Write, execution::NodeId(9)},
			"CLEARLINE defines its position without consuming the prior one");
		expect(afterClearRead->reads && afterClearRead->input
			&& *afterClearRead->input == SsaIr::Version{PositionKind::Write, execution::NodeId(9)},
			"post-CLEARLINE read consumes the new static position");
	}
	// Rebuild the load-time IR on a copy with an unsealed source table.
	auto scripts = table.scripts();
	auto& data = scripts[script];
	data.ssaIr = SsaIr::lower(data, data.sourceTable, true);
	const astanalysis::Input input{scripts, table.variableTable(), table.userFunctions(),
		nullptr, QStringLiteral("GUI_POSITION")};
	astanalysis::Results results;
	bool visited = false;
	astanalysis::analyzeProgram(input, {}, results, [&](const auto&, const SsaIr::Segment& segment) {
		visited = true;
		QList<int> gui(source.size(), SsaIr::Values::invalid);
		for (int id = 0; id < segment.size(); ++id) {
			const auto& value = segment.value(id);
			if (value.op == Op::Gui) gui[value.site] = id;
		}
		for (int line : {1, 2, 4, 6, 9, 11}) {
			if (gui[line] == SsaIr::Values::invalid) {
				expect(false, "each GUI mutation defines a position version");
				return;
			}
		}
		for (int line : {8, 10})
			expect(gui[line] == SsaIr::Values::invalid, "a GUI read does not advance the position");

		const int cell = segment.value(gui[1]).cell;
		expect(cell >= 0 && segment.value(gui[2]).cell == cell, "prints define the same GUI position cell");
		const auto second = segment.operands(gui[2]);
		expect(second.size() == 1, "second print position comes from its own effect");
		if (second.size() == 1) {
			const auto preparation = segment.operands(second.front());
			expect(std::ranges::find(preparation, gui[1]) == preparation.end(), "print effect has no prior GUI read");
		}

		int lineCountBeforeId = SsaIr::Values::invalid;
		int lineCountAfterId = SsaIr::Values::invalid;
		for (int id = 0; id < segment.size(); ++id) {
			const auto& value = segment.value(id);
			if (value.op != Op::Opaque) continue;
			if (value.site == 8) lineCountBeforeId = id;
			if (value.site == 10) lineCountAfterId = id;
		}
		const auto lineCountBefore = segment.operands(lineCountBeforeId);
		const bool hasBranchPhi = std::ranges::any_of(lineCountBefore, [&](const int id) {
			const auto& value = segment.value(id);
			return value.op == Op::Phi && value.cell == cell;
		});
		expect(hasBranchPhi, "LINECOUNT after a branch reads the merged GUI position");

		const auto clearEffect = segment.operands(gui[9]).front();
		const auto clearInputs = segment.operands(clearEffect);
		expect(std::ranges::find(clearInputs, gui[4]) == clearInputs.end()
			&& std::ranges::find(clearInputs, gui[6]) == clearInputs.end(),
			"CLEARLINE position comes from its own deterministic effect");

		const auto afterInputs = segment.operands(lineCountAfterId);
		expect(std::ranges::find(afterInputs, gui[9]) != afterInputs.end(),
			"LINECOUNT reads the position produced by CLEARLINE");

		const auto afterPrint = segment.operands(gui[11]);
		expect(afterPrint.size() == 1, "later print does not read the GUI position at commit");
	});
	expect(visited, "program analysis visits the GUI position graph");
}

void checkMultiFunctionSsa() {
	using execution::NodeId;
	const QString script = QStringLiteral("MULTI_SSA.ERB");
	const QStringList source{
		QStringLiteral("@FIRST"),
		QStringLiteral("LOCAL:0 = 5"),
		QStringLiteral("@SECOND"),
		QStringLiteral("IF LOCAL:0"),
		QStringLiteral("LOCAL:1 = 1"),
		QStringLiteral("GOTO JOIN"),
		QStringLiteral("ELSE"),
		QStringLiteral("LOCAL:1 = 2"),
		QStringLiteral("GOTO JOIN"),
		QStringLiteral("ENDIF"),
		QStringLiteral("LOCAL:1 = 3"),
		QStringLiteral("$JOIN"),
		QStringLiteral("RETURN LOCAL:1"),
		QStringLiteral("@THIRD"),
		QStringLiteral("REPEAT 3"),
		QStringLiteral("LOCAL:0 += 1"),
		QStringLiteral("REND"),
		QStringLiteral("RETURN 1"),
	};
	auto* pool = QThreadPool::globalInstance();
	const int previousLimit = pool->maxThreadCount();
	std::optional<astanalysis::ProgramFacts> serial;
	for (const int threads : {1, 4}) {
		pool->setMaxThreadCount(threads);
		ProcessState state;
		EraParseTable table(&state);
		if (!table.loadScript(script, table.buildScriptAst(script, source))) {
			expect(false, "multi-function SSA fixture loads");
			break;
		}
		table.markLoadComplete();
		const auto* data = table.script(script);
		const auto* facts = table.astAnalysisResults().find<astanalysis::ProgramFacts>();
		expect(data && facts, "load publishes IR and program facts");
		if (!data || !facts) break;
		const auto& ir = data->ir();
		const auto& cfg = ir.controlFlow();
		const auto& dom = ir.dominators();
		expect(cfg.entries() == QList<NodeId>{NodeId(0), NodeId(2), NodeId(13)}, "each function is a CFG entry");
		const auto joinName = QStringLiteral("join");
		expect(!ir.labelNode(joinName, false, NodeId(0)).valid() && !ir.labelNode(joinName, false).valid(),
			"a sole goto table cannot leak into other functions or the file header");
		expect(ir.labelNode(joinName, false, NodeId(2)) == NodeId(11) && ir.firstLabelNode(joinName, false) == NodeId(11),
			"local and script-wide lookup still find JOIN");
		expect(dom.dominates(NodeId(2), NodeId(12)) && !dom.dominates(NodeId(0), NodeId(12)),
			   "the second function has its own dominance root");
		expect(ir.nextNode(NodeId(1)) == NodeId(2), "the runner still reaches the next label for natural return");
		const auto sites = ir.placePhis({NodeId(4), NodeId(7), NodeId(10)});
		expect(sites.size() == 1 && sites.front().node == NodeId(11), "the second function gets a phi at its join");
		if (sites.size() == 1) {
			const auto& site = sites.front();
			expect(site.inputs.size() == 2, "the join phi omits the unreachable predecessor");
			for (const auto& input : site.inputs) {
				const auto predEnd = cfg.blocks().at(input.predecessor).last;
				expect(input.value.kind == SsaIr::Version::Kind::Write && dom.dominates(input.value.node, predEnd),
					   "the incoming definition dominates its predecessor's exit");
			}
		}
		const auto opt = table.irOptimization();
		expect(opt.ok() && opt.phiSites == 2, "the optimizer includes both later functions");
		if (!serial) serial = *facts;
		else {
			expect(facts->functions.size() == serial->functions.size() && facts->unreachable == serial->unreachable,
				   "parallel analysis publishes facts in serial order");
			expect(facts->values.size() == serial->values.size() && facts->deadStores.size() == serial->deadStores.size(),
				   "value analysis and dead-store results match serial analysis");
			for (qsizetype i = 0; i < facts->values.size() && i < serial->values.size(); ++i) {
				const auto& a = facts->values.at(i);
				const auto& b = serial->values.at(i);
				expect(a.line == b.line && a.variable == b.variable && a.value.min == b.value.min && a.value.max == b.value.max,
					   "the same value facts are produced with multiple workers");
			}
		}
	}
	pool->setMaxThreadCount(previousLimit);
}

void checkScriptNameCase() {
	const QString file = QStringLiteral("CASE_POLICY.ERB");
	const QStringList source{
		"@MiXeD", "printl lower", "@MiXeDMethod(ARG)", "#FUNCTION", "RETURNF ARG"};
	for (const auto& [ignoreCase, functionCaseSensitive] : {
			std::pair{true, false}, std::pair{true, true}, std::pair{false, false}}) {
		ProcessState state;
		VariableStorage storage;
		ExpressionEvaluator evaluator;
		EraParseTable table(&state);
		table.setScriptNameCase(ignoreCase, functionCaseSensitive);
		table.setVariableStorage(&storage);
		table.setExpressionEvaluator(&evaluator);
		const auto built = table.buildScriptAst(file, source);
		const bool foldFunctions = ignoreCase && !functionCaseSensitive;
		const bool commandKnown = built.lines.at(1).instructionToken.keyword != InstructionKeyword::Other;
		expect(built.lines.size() == source.size() && commandKnown == ignoreCase,
			"AST command lookup follows IgnoreCase");
		if (!table.loadScript(file, built)) {
			expect(false, "case policy fixture loads");
			continue;
		}
		table.markLoadComplete(EraParseTable::IrLoadMode::Eager, EraParseTable::AstRetention::Keep);
		expect((table.hasCallableLabel(QStringLiteral("mixed")) == foldFunctions)
			&& ((table.userFunction(QStringLiteral("mixedmethod")) != nullptr) == foldFunctions),
			"function and label lookup follow CompatiFunctionNoignoreCase");
	}
}

void checkFunctionSummaries() {
	const QString callerFile = QStringLiteral("SUMMARY_CALLER.ERB");
	const QString calleeFile = QStringLiteral("SUMMARY_CALLEES.ERB");
	const QStringList caller{
		"@SUMMARY_CALLER", "#DIM DYNAMIC BUFFER, 2",
		"LOCAL:0 = SUM_BRANCH(9, 2)", "LOCAL:1 = SUM_BRANCH()",
		"LOCAL:2 = SUM_BRANCH(, 2)", "LOCAL:3 = SUM_NESTED(4)",
		"LOCALS:0 '= SUM_TEXT(\"ok\")",
		"LOCAL:4 = SUM_REF(BUFFER)", "LOCAL:5 = SUM_IMPURE()",
		"LOCAL:6 = SUM_RECURSIVE()", "LOCAL:7 = SUM_DIVIDE(0)",
		"LOCAL:8 = SUM_UNUSED(LOCAL:9++)", "LOCAL:10 = SUM_FALLTHROUGH(0)",
		"LOCAL:11 = SUM_UNUSED(0, LOCAL:9++)", "RETURN",
		"@SUMMARY_RUNTIME", "#DIM DYNAMIC BUFFER, 2",
		"LOCAL:0 = 9", "LOCAL:1 = 2",
		"PRINTVL SUM_BRANCH(9, 2)", "PRINTVL SUM_BRANCH(LOCAL:0, LOCAL:1)",
		"PRINTVL SUM_REF(BUFFER)", "PRINTVL BUFFER:1", "RETURN"};
	const QStringList callee{
		"@SUM_BRANCH(ARG = 8, ARG:1 = 0)", "#FUNCTION", "IF ARG:1", "RETURNF ARG + ARG:1",
		"ELSE", "RETURNF ARG - 1", "ENDIF",
		"@SUM_NESTED(ARG)", "#FUNCTION", "RETURNF SUM_BRANCH(ARG, 3)",
		"@SUM_TEXT(ARGS)", "#FUNCTIONS", "RETURNF ARGS + \"!\"",
		"@SUM_REF(OUT)", "#FUNCTION", "#DIM REF OUT", "OUT:1 = 99", "RETURNF 42",
		"@SUM_IMPURE", "#FUNCTION", "PRINTL side effect", "RETURNF 4",
		"@SUM_RECURSIVE", "#FUNCTION", "RETURNF SUM_RECURSIVE()",
		"@SUM_DIVIDE(ARG)", "#FUNCTION", "RETURNF 100 / ARG",
		"@SUM_UNUSED(ARG)", "#FUNCTION", "RETURNF 6",
		"@SUM_FALLTHROUGH(ARG)", "#FUNCTION", "SIF ARG", "RETURNF 7",
		"@SUM_WRITE", "#FUNCTION", "RESULT:0 = 7", "RETURNF 5",
		"@SUM_FORWARD", "#FUNCTION", "RETURNF SUM_WRITE()",
		"@SUM_FORWARD_AGAIN", "#FUNCTION", "RETURNF SUM_FORWARD()"};
	for (auto mode : {EraParseTable::IrLoadMode::Eager, EraParseTable::IrLoadMode::Background}) {
		ProcessState state;
		VariableStorage storage;
		ExpressionEvaluator evaluator;
		EraParseTable table(&state);
		table.setVariableStorage(&storage);
		table.setExpressionEvaluator(&evaluator);
		ExecutionEngine engine(&storage);
		engine.setParseTable(&table);
		engine.setExpressionEvaluator(&evaluator);
		ScriptRunner runner(&table, &engine, &state, &storage);
		runner.setExpressionEvaluator(&evaluator);
		if (!table.loadScript(callerFile, table.buildScriptAst(callerFile, caller))
			|| !table.loadScript(calleeFile, table.buildScriptAst(calleeFile, callee))) {
			expect(false, "function summary fixtures load");
			return;
		}
		table.markLoadComplete(mode, EraParseTable::AstRetention::Release);
		const auto* facts = table.astAnalysisResults().find<astanalysis::ProgramFacts>();
		const auto* script = table.script(callerFile);
		const auto* ir = script ? script->fragmentAt(0) : nullptr;
		if (!facts || !ir) { expect(false, "retained summaries and IR are available"); return; }
		const auto branch = facts->returnSummaries.value(QStringLiteral("SUM_BRANCH"));
		expect(branch.foldable && branch.parameters.size() == 2 && branch.value
			&& branch.value->kind == astanalysis::ReturnValue::Kind::Select, "branch joins parameterized returns");
		const auto ref = facts->returnSummaries.value(QStringLiteral("SUM_REF"));
		expect(!ref.foldable && ref.parameters.size() == 1 && ref.parameters.first().reference,
			"REF binding is recorded without folding the call");
		for (const auto& fn : facts->functions) {
			if (fn.name == u"SUM_REF") expect(fn.globalEffects.writesReference, "REF write is a caller-visible effect");
			if (fn.name == u"SUM_FORWARD_AGAIN") expect(fn.globalEffects.writes.contains(QStringLiteral("RESULT")),
				"global writes propagate through two static method edges");
			if (fn.name == u"SUMMARY_CALLER") expect(fn.globalEffects.unknownStorage && fn.globalEffects.hostEffects,
				"caller summaries retain REF and output effects");
		}
		QList<execution::ExprPtr> assignments;
		for (int i = 0; i < ir->nodeCount(); ++i) {
			const auto& instruction = *ir->instructionAt(execution::NodeId(i));
			if (instruction.ownerFunction != u"SUMMARY_CALLER" || instruction.assignOperator.isEmpty()) continue;
			assignments.append(instruction.assignmentValues.isEmpty() ? instruction.arguments.value(1).value
				: instruction.assignmentValues.first());
		}
		if (assignments.size() != 12) { expect(false, "all call sites have lowered assignment operands"); return; }
		const qint64 integers[]{11, 7, 10, 7};
		for (int i = 0; i < 4; ++i) {
			const auto* value = dynamic_cast<const execution::Literal*>(assignments.at(i).data());
			expect(value && value->isInteger() && value->intValue() == integers[i],
				"constant binding produces the expected integer literal");
		}
		const auto* text = dynamic_cast<const execution::Literal*>(assignments.at(4).data());
		expect(text && text->strValue() == u"ok!", "string return folds to a literal");
		for (int i = 5; i < assignments.size(); ++i)
			expect(assignments.at(i) && assignments.at(i)->kind() == NodeKind::Function,
				"unsafe, trapping, or observably diagnosed calls remain executable");
		QStringList output;
		QObject::connect(&engine, &ExecutionEngine::consolePrint, &runner,
			[&](const QString& text, bool) { output.append(text); });
		table.setEntryPoint(QStringLiteral("SUMMARY_RUNTIME"));
		runner.runToCompletion();
		expect(output == QStringList{"11", "11", "42", "99"},
			"folded and runtime value binding agree and REF writes through to the caller");
	}
}

void checkControlFlowProgress() {
	const QString script = QStringLiteral("PROGRESS.ERB");
	const QStringList source{
		"@PROGRESS", "CALL CHECK_FLOW, 0", "CALL CHECK_FLOW, 1", "RETURN",
		"@CHECK_FLOW(ARG)", "CALL H1, ARG", "PRINTVL RESULT:1", "CALL H3, ARG", "PRINTVL RESULT:1",
		"CALL H6, ARG", "CALL H9, ARG", "PRINTL end", "RETURN",
		"@MARK_FLOW", "PRINTL call", "RETURN"};
	const QStringList files[]{
		{"@H1(ARG)", "IF ARG", "RESULT:1 = 1", "ELSE", "RESULT:1 = 2", "ENDIF"},
		{"@H3(ARG)", "IF ARG", "RESULT:1 = 3", "ENDIF"},
		{"@H6(ARG)", "IF ARG", "CALL MARK_FLOW", "ENDIF"},
		{"@H9(ARG)", "WHILE ARG", "PRINTL loop", "ARG = 0", "WEND"}};
	for (auto mode : {EraParseTable::IrLoadMode::Eager, EraParseTable::IrLoadMode::Background}) {
		ProcessState state;
		VariableStorage storage;
		ExpressionEvaluator evaluator;
		EraParseTable table(&state);
		table.setVariableStorage(&storage);
		table.setExpressionEvaluator(&evaluator);
		ExecutionEngine engine(&storage);
		engine.setParseTable(&table);
		engine.setExpressionEvaluator(&evaluator);
		ScriptRunner runner(&table, &engine, &state, &storage);
		runner.setExpressionEvaluator(&evaluator);
		if (!table.loadScript(script, table.buildScriptAst(script, source))) {
			expect(false, "control flow fixture loads");
			return;
		}
		for (const auto& lines : files) {
			const QString file = lines.first().mid(1, 2) + QStringLiteral(".ERB");
			if (!table.loadScript(file, table.buildScriptAst(file, lines))) {
				expect(false, "EOF fixture loads");
				return;
			}
		}
		table.markLoadComplete(mode, EraParseTable::AstRetention::Release);
		QStringList output;
		QObject::connect(&engine, &ExecutionEngine::consolePrint, &runner,
			[&](const QString& text, bool) { output.append(text); });
		table.setEntryPoint(QStringLiteral("PROGRESS"));
		runner.runToCompletion();
		expect(output == QStringList{"2", "2", "end", "1", "3", "call", "loop", "end"},
			"diamond, conditional store, call and while reach their continuations");
	}
}

void checkSparseRewrites() {
	using execution::NodeId;
	const QString script = QStringLiteral("SPARSE.ERB");
	const QStringList source{
		QStringLiteral("@SPARSE"), QStringLiteral("#DIM DYNAMIC TMPX"), QStringLiteral("#DIM DYNAMIC TMPY"),
		QStringLiteral("IF LOCAL:0"), QStringLiteral("TMPX = 7"), QStringLiteral("ELSE"),
		QStringLiteral("TMPX = 7"), QStringLiteral("ENDIF"), QStringLiteral("TMPY = TMPX + 1"),
		QStringLiteral("SIF TMPY > 0"), QStringLiteral("PRINTL ok"),
		QStringLiteral("TMPX = 1 / LOCAL:0"), QStringLiteral("LOCALS:1 '= \"a\" + LOCALS:0 + \"b\""),
		QStringLiteral("TMPX = 1"), QStringLiteral("WHILE TMPX"), QStringLiteral("TMPX = 0"),
		QStringLiteral("WEND"), QStringLiteral("RETURN TMPY")};
	for (auto mode : {EraParseTable::IrLoadMode::Eager, EraParseTable::IrLoadMode::Background}) {
		ProcessState state;
		VariableStorage storage;
		ExpressionEvaluator evaluator;
		EraParseTable table(&state);
		table.setVariableStorage(&storage);
		table.setExpressionEvaluator(&evaluator);
		if (!table.loadScript(script, table.buildScriptAst(script, source))) {
			expect(false, "sparse fixture loads");
			return;
		}
		table.markLoadComplete(mode, EraParseTable::AstRetention::Release);
		const auto* ir = table.script(script)->fragmentAt(0);
		if (!ir) { expect(false, "sparse fragment published"); return; }
		int dead = 0;
		bool branch = false, concat = false, folded = false;
		for (int i = 0; i < ir->nodeCount(); ++i) {
			const NodeId at(i);
			const auto& ins = *ir->instructionAt(at);
			if (ins.elidedLocalStore) ++dead;
			if (ins.runnerInstruction == RunnerInstruction::WHILE)
				expect(ir->exit(at).test == execution::Test::Evaluate, "backedge invalidates initial constant");
			if (ins.runnerInstruction == RunnerInstruction::SIF) branch = ir->exit(at).test == execution::Test::Always;
			if (!ins.elidedLocalStore && ins.assignmentValues.size() == 1 && ins.assignmentValues.first()->isInteger()
				&& ins.assignmentValues.first()->kind() == NodeKind::Literal) folded = true;
			if (ins.command == execution::BareCommand::FormAssign && ir->expression(at) >= 0) {
				const auto rhs = ins.assignmentValues.isEmpty() ? ins.arguments.at(1).value : ins.assignmentValues.first();
				const auto result = ir->evaluate(ir->expression(at), *rhs, evaluator, &storage, nullptr, ins.scopeId);
				concat = stringText(result) == u"ab";
			}
		}
		expect(dead == 2, "both phi stores die but a potentially trapping RHS stays");
		expect(branch && folded, "same-value phi propagates to assignment and SIF");
		expect(concat, "string IR evaluates ordered leaves after AST release");
	}
}

void checkLoadSpecialization() {
	using execution::CaseLookup;
	using execution::NodeId;
	ProcessState state;
	EraParseTable table(&state);
	const QString script = QStringLiteral("SPECIALIZE.ERB");
	const QStringList source{
		QStringLiteral("@SPECIALIZE"),
		QStringLiteral("SELECTCASE 7"),
		QStringLiteral("CASE 1 TO 9"),
		QStringLiteral("PRINTL direct"),
		QStringLiteral("CASE LOCAL:0++"),
		QStringLiteral("PRINTL unreachable"),
		QStringLiteral("ENDSELECT"),
		QStringLiteral("SELECTCASE 7"),
		QStringLiteral("CASE LOCAL:0++, 7"),
		QStringLiteral("PRINTL ordered"),
		QStringLiteral("ENDSELECT"),
		QStringLiteral("SELECTCASE LOCAL:0"),
		QStringLiteral("CASE 9000, -5000, 70000"),
		QStringLiteral("PRINTL first"),
		QStringLiteral("CASE 9000, 2000"),
		QStringLiteral("PRINTL second"),
		QStringLiteral("CASEELSE"),
		QStringLiteral("PRINTL default"),
		QStringLiteral("ENDSELECT"),
		QStringLiteral("SELECTCASE LOCALS:0"),
		QStringLiteral("CASE \"a\", \"b\", \"c\", \"d\", \"e\", \"f\", \"g\", \"中\""),
		QStringLiteral("PRINTL string"),
		QStringLiteral("ENDSELECT"),
		QStringLiteral("LOCAL:1 = STRLENU(TOUPPER(\"a中\"))"),
		QStringLiteral("LOCAL:2 = 0 && LOCAL:0++"),
		QStringLiteral("LOCAL:3 = (STRLENU(TOUPPER(\"a中\")) + 3 == 0) && LOCAL:0++"),
		QStringLiteral("LOCAL:4 = (STRLENU(TOUPPER(\"a中\")) + 3 == 5) ? 42 # LOCAL:0++"),
		QStringLiteral("LOCAL:5 = STRFINDU(TOLOWER(\"A中\"), \"中\")"),
		QStringLiteral("SIF STRLENU(TOUPPER(\"a中\")) == 0"),
		QStringLiteral("PRINTL unreachable"),
		QStringLiteral("RETURN"),
	};
	if (!table.loadScript(script, table.buildScriptAst(script, source))) {
		expect(false, "specialization fixture loads");
		return;
	}
	table.markLoadComplete();
	const auto* data = table.script(script);
	if (!data) {
		expect(false, "specialization fixture published");
		return;
	}
	const auto& ir = data->ir();
	const auto& direct = ir.exit(NodeId(1));
	expect(direct.caseLookup == CaseLookup::Direct && direct.target == NodeId(3) && ir.arms(direct).empty(),
		   "constant SELECTCASE discards probes after the first known match");
	const auto& cfg = ir.controlFlow();
	expect(cfg.reachable(cfg.blockOf(NodeId(3))) && !cfg.reachable(cfg.blockOf(NodeId(5))),
		   "direct SELECTCASE has only the chosen CFG successor");
	const auto& ordered = ir.exit(NodeId(7));
	expect(ordered.caseLookup == CaseLookup::None && ir.arms(ordered).size() == 1,
		   "a dynamic CASE clause before a literal match retains its evaluation");
	const auto& sparse = ir.exit(NodeId(11));
	expect(sparse.caseLookup == CaseLookup::Integer
		   && ir.integerCaseTarget(sparse, 9000) == NodeId(13)
		   && ir.integerCaseTarget(sparse, 2000) == NodeId(15)
		   && ir.integerCaseTarget(sparse, std::numeric_limits<qint64>::max()) == NodeId(17),
		   "sparse integer lookup preserves first match and default");
	const auto* strings = ir.stringCases(ir.exit(NodeId(19)));
	expect(strings && strings->value(QStringLiteral("中")) == NodeId(21)
		   && !strings->contains(QStringLiteral("A")),
		   "many literals in one CASE use case-sensitive string hashing");
	const auto* assignment = ir.instructionAt(NodeId(23));
	if (assignment && assignment->arguments.size() == 2) {
		const auto& rhs = assignment->arguments.at(1).value;
		expect(rhs && rhs->kind() == NodeKind::Literal && rhs->isInteger()
			   && static_cast<const execution::Literal&>(*rhs).intValue() == 2,
			   "nested literal string calls inline to one integer literal");
	} else {
		expect(false, "string builtin assignment lowered");
	}
	const auto& branch = ir.exit(NodeId(28));
	expect(branch.test == execution::Test::Never && branch.expression < 0, "constant SIF drops the expression");
	const auto stats = table.irOptimization();
	expect(stats.constantBranches > 0 && stats.eliminatedOperations > 0, "count executable folds and branches");
	const auto firstFold = ir.exit(NodeId(25)).expression;
	const auto secondFold = ir.exit(NodeId(26)).expression;
	expect(firstFold >= 0 && secondFold == firstFold + 1 && ir.valueCount() == secondFold + 1,
		   "nested constant short-circuit and select keep only their live result values");
	const auto* find = ir.instructionAt(NodeId(27));
	const auto match = find && find->arguments.size() == 2 ? find->arguments.at(1).value : execution::ExprPtr{};
	expect(match && match->kind() == NodeKind::Literal
		   && static_cast<const execution::Literal&>(*match).intValue() == 1,
		   "literal STRFINDU inlines the case-sensitive UTF-16 search result");
}

void checkStaticStringSearch() {
	const QString name = QStringLiteral("StrFindU");
	ExpressionEvaluator evaluator;
	VariableStorage storage;
	for (const auto& [start, expected] : {std::pair<qint64, qint64>{2, 3}, {-1, -1}, {4, -1}}) {
		FunctionNode ast(name, {QSharedPointer<LiteralNode>::create(QStringLiteral("a中a中")),
			QSharedPointer<LiteralNode>::create(QStringLiteral("中")), QSharedPointer<LiteralNode>::create(start)});
		ast.setBuiltinIndex(builtinFunctionIndex(QStringLiteral("STRFINDU")));
		execution::ExpressionLowering dynamic;
		execution::ExpressionLowering finalized(static_cast<const VariableStorage*>(nullptr));
		const auto ordinary = dynamic.lower(ast);
		const auto folded = finalized.lower(ast);
		const auto& call = static_cast<const execution::Call&>(*ordinary);
		expect(call.name() == name && call.lookupName() == QStringLiteral("STRFINDU"),
			   "executable calls preserve source spelling and cache the lookup name");
		expect(folded->kind() == NodeKind::Literal && folded->isInteger()
			   && static_cast<const execution::Literal&>(*folded).intValue() == expected
			   && evaluator.evaluate(*ordinary, &storage).toLongLong() == expected,
			   "literal STRFINDU offset matches runtime UTF-16 search, including invalid offsets");
	}
}

void checkCasePrefix() {
	using execution::CaseLookup;
	using execution::NodeId;
	ProcessState state;
	EraParseTable table(&state);
	const QString script = QStringLiteral("CASE_PREFIX.ERB");
	const QStringList source{
		"@CASE_PREFIX",
		"SELECTCASE LOCAL:0",
		"CASE 1, 2, 4, 5", "LOCAL:1 = 1",
		"CASE 2, 6", "LOCAL:1 = 2",
		"CASE LOCAL:2++, 3", "LOCAL:1 = 3",
		"CASEELSE", "LOCAL:1 = 4",
		"ENDSELECT",
		"SELECTCASE LOCALS:0",
		"CASE \"a\", \"b\", \"c\", \"d\", \"e\", \"f\", \"g\", \"中\"", "LOCAL:1 = 5",
		"CASE LOCALS:1", "LOCAL:1 = 6",
		"ENDSELECT",
		"PRINTVL 12345, \"中\", 67890",
		"RETURN",
	};
	if (!table.loadScript(script, table.buildScriptAst(script, source))) {
		expect(false, "case prefix fixture loads");
		return;
	}
	table.markLoadComplete();
	const auto* data = table.script(script);
	if (!data) {
		expect(false, "case prefix fixture published");
		return;
	}
	const auto& ir = data->ir();
	const auto& dense = ir.exit(NodeId(1));
	expect(dense.caseLookup == CaseLookup::DenseInteger && dense.indexedArms == 2
		   && ir.arms(dense).size() == 3 && ir.integerCaseTarget(dense, 2) == NodeId(3)
		   && !ir.integerCaseTarget(dense, 3), "dense prefix preserves duplicates and sends holes to the tail");
	const auto& strings = ir.exit(NodeId(11));
	expect(strings.caseLookup == CaseLookup::String && strings.indexedArms == 1
		   && ir.arms(strings).size() == 2, "string prefix indexes a whole arm and keeps the dynamic tail");
	const auto& cfg = ir.controlFlow();
	expect(cfg.reachable(cfg.blockOf(NodeId(3))) && cfg.reachable(cfg.blockOf(NodeId(6)))
		   && cfg.reachable(cfg.blockOf(NodeId(14))), "case prefix leaves match and dynamic probe edges in the CFG");
	const auto* print = ir.instructionAt(NodeId(17));
	expect(print && print->print.source == execution::PrintPlan::Source::Literal
		   && print->arguments.size() == 1 && print->arguments.first().raw == u"12345中67890"
		   && !print->arguments.first().value && !print->printTemplate,
		   "static multi-operand print is a single text operand");
}

void checkExecutor() {
	QThreadPool::globalInstance()->setMaxThreadCount(qMax(2, QThread::idealThreadCount()));
	std::mt19937 rng(7);
	QList<std::shared_ptr<const SsaIr::Program>> programs;
	QList<SsaIr::Program::Snapshot> snapshots;
	QList<std::optional<qint64>> expected;
	for (int i = 0; i < 400; ++i) {
		Builder b;
		b.slot(qint64(rng() % 1000));
		b.slot(qint64(rng() % 1000));
		int root = 1;
		for (int op = 0; op < 50; ++op)
			root = b.binary(randomToken(rng), root, int(rng() % 2));
		programs.append(b.finish(root));
		snapshots.append(b.inputs);
		expected.append(programs.last()->evaluate(b.inputs.span()));
	}

	QList<SsaExecutor::Job> jobs;
	jobs.reserve(programs.size());
	for (int i = 0; i < programs.size(); ++i) {
		if (auto job = SsaExecutor::submit(i, programs.at(i), snapshots.at(i)))
			jobs.append(std::move(*job));
	}
	// 池饱和时提交会被拒绝——那不是错误，只是这轮没并行。至少要有几条成功。
	expect(!jobs.isEmpty(), "executor accepts work");

	const auto start = std::chrono::steady_clock::now();
	while (!jobs.isEmpty()) {
		for (qsizetype i = 0; i < jobs.size();) {
			const auto value = SsaExecutor::take(jobs.at(i));
			if (!value && !SsaExecutor::finished(jobs.at(i))) {
				++i;
				continue;
			}
			const int index = jobs.at(i).launch;
			expect(value.has_value() == expected.at(index).has_value(), "executor result kind");
			if (value && expected.at(index)) expect(*value == *expected.at(index), "executor result");
			jobs.removeAt(i);
		}
		if (std::chrono::steady_clock::now() - start > std::chrono::seconds(30)) break;
	}
	expect(jobs.isEmpty(), "executor drains");

	// 同一 (program, snapshot) 被 8 个线程同时求值：必须逐次一致。
	const auto program = programs.first();
	const auto snapshot = snapshots.first();
	const auto snapshotSpan = snapshot.span();
	const auto want = expected.first();
	std::atomic<int> mismatches{0};
	std::vector<std::thread> threads;
	for (int t = 0; t < 8; ++t) {
		threads.emplace_back([&] {
			for (int i = 0; i < 2000; ++i) {
				const auto got = program->evaluate(snapshotSpan);
				if (got.has_value() != want.has_value() || (got && *got != *want)) ++mismatches;
			}
		});
	}
	for (auto& thread : threads) thread.join();
	expect(mismatches.load() == 0, "concurrent evaluate is deterministic");

	// 无读集的程序不依赖存储，matches 对任意快照都为真。
	Builder empty;
	const auto constant = empty.finish(empty.literal(7));
	const auto value = constant->evaluate({});
	expect(value.has_value() && *value == 7, "constant program");
}

} // namespace

struct ScriptRunnerLookaheadTest {
	static void checkCounted() {
		VariableStorage storage;
		ExpressionEvaluator evaluator;
		ProcessState state;
		EraParseTable table(&state);
		ExecutionEngine engine(&storage);
		table.setVariableStorage(&storage);
		table.setExpressionEvaluator(&evaluator);
		engine.setParseTable(&table);
		engine.setExpressionEvaluator(&evaluator);
		ScriptRunner runner(&table, &engine, &state, &storage);
		runner.setExpressionEvaluator(&evaluator);

		QString sum = QStringLiteral("LOCAL:0");
		for (int i = 0; i < 6; ++i) sum = QStringLiteral("(%1 + %1)").arg(sum);
		const QString script = QStringLiteral("COUNTED.ERB");
		const QStringList source{"@COUNTED", "FOR LOCAL:0, 1, 1001", "LOCAL:1 = " + sum, "NEXT",
			"PRINTVL LOCAL:1", "PRINTVL LOCAL:0", "FOR LOCAL:0, 1, 1001", "LOCAL:1 = LOCAL:1 + LOCAL:0",
			"BREAK", "NEXT", "PRINTVL LOCAL:1", "FOR LOCAL:0, 200, 0, -2", "LOCAL:1 = LOCAL:0 * 2",
			"NEXT", "PRINTVL LOCAL:1", "CALL DIAMOND", "RETURN", "@OVERBUDGET", "FOR LOCAL:0, 0, 8192",
			"LOCAL:1 = " + sum, "NEXT", "RETURN",
			"@DIAMOND", "FOR LOCAL:0, 1, 1001", "IF LOCAL:0 < 2", "LOCAL:1 = LOCAL:0 + 10",
			"ELSEIF LOCAL:0 == 2", "LOCAL:1 = LOCAL:0 + 20", "ELSE", "LOCAL:1 = LOCAL:0 + 30", "ENDIF",
			"LOCAL:2 = LOCAL:0 * 2", "PRINTVL LOCAL:1", "SIF LOCAL:0 >= 3", "BREAK", "NEXT",
			"PRINTVL LOCAL:2", "FOR LOCAL:0, 0, 1000", "IF LOCAL:0 == 0", "LOCAL:1 = LOCAL:0 + 7",
			"ELSE", "LOCAL:1 = 1000 / LOCAL:0", "ENDIF", "LOCAL:2 = LOCAL:1 * 2",
			"LOCAL:3 = LOCAL:2 - LOCAL:0", "LOCAL:4 = LOCAL:0 - LOCAL:3", "NEXT",
			"PRINTVL LOCAL:2", "PRINTVL LOCAL:4", "RETURN", "@PARTIAL", "FOR LOCAL:0, 0, 1000",
			"LOCAL:1 = 1000 / LOCAL:0", "LOCAL:2 = LOCAL:1 * 2", "NEXT", "RETURN"};
		if (!table.loadScript(script, table.buildScriptAst(script, source))) {
			expect(false, "counted loop fixture loads");
			return;
		}
		table.markLoadComplete();
		QStringList output;
		QObject::connect(&engine, &ExecutionEngine::consolePrint, &runner,
			[&](const QString& text, bool) { output.append(text); });
		table.setEntryPoint(QStringLiteral("COUNTED"));
		const auto& ir = table.script(script)->ir();
		using execution::NodeId;
		const auto* values = ir.countedValues(NodeId(2));
		expect(values && values->values.size() == 1000 && values->lookup(1) == 64
			&& values->lookup(1000) == 64000 && !values->lookup(1001) && !values->lookup(0),
			"counted RHS covers the half-open interval");
		const auto* descending = ir.countedValues(NodeId(12));
		expect(descending && descending->lookup(2) == 4 && !descending->lookup(3) && !descending->lookup(0),
			"negative stride checks alignment and end");
		expect(!ir.countedValues(NodeId(7)) && !ir.countedValues(NodeId(19)),
			"loop-carried and over-budget expressions use normal evaluation");
		runner.runToCompletion();
		expect(output == QStringList{"64000", "1001", "64001", "4", "11", "22", "33", "6", "2", "1996"},
			"counted branches, join and early break");
		const auto* division = ir.countedValues(NodeId(41));
		expect(division && !division->lookup(0) && division->lookup(1) == 1000, "mask avoids inactive division by zero");
		const auto* join = ir.countedValues(NodeId(43));
		expect(join && join->lookup(0, 7) == 14 && join->lookup(1, 1000) == 2000
			&& !join->lookup(1, 7) && !join->lookup(1), "phi checks the live incoming value");
		const auto* chain = ir.countedValues(NodeId(45));
		expect(chain && chain->lookup(999, -997) == 1996 && !chain->lookup(999, 4), "guarded multi-stage propagation");
		const auto* partial = ir.countedValues(NodeId(53));
		expect(partial && !partial->lookup(0, 0) && partial->lookup(1, 1000) == 2000,
			"failed lane invalidates its dependent but preserves other lanes");
		for (int index : {24, 25, 26, 27, 29, 31, 33})
			expect(ir.countedValues(NodeId(index)), "branch, arm and join tables");
	}

	static void checkAssignments() {
		using execution::NodeId;
		VariableStorage storage;
		ExpressionEvaluator evaluator;
		ProcessState state;
		EraParseTable table(&state);
		ExecutionEngine engine(&storage);
		table.setVariableStorage(&storage);
		table.setExpressionEvaluator(&evaluator);
		engine.setParseTable(&table);
		engine.setExpressionEvaluator(&evaluator);
		ScriptRunner runner(&table, &engine, &state, &storage);
		runner.setExpressionEvaluator(&evaluator);

		QString sum = QStringLiteral("LOCAL:0");
		for (int i = 0; i < 6; ++i) sum = QStringLiteral("(%1 + %1)").arg(sum);
		const QString script = QStringLiteral("BLOCK.ERB");
		const QStringList source{"@BLOCK", "LOCAL:0 = 1", "LOCAL:4 = 1", "LOCAL:4 += 1",
			"LOCAL:4 += 1", "LOCAL:4 += 1", "LOCAL:1 = " + sum, "LOCAL:2 = " + sum + " + 1",
			"LOCAL:0 = 0", "LOCAL:3 = " + sum, "PRINTVL LOCAL:1", "PRINTVL LOCAL:2", "PRINTVL LOCAL:3", "RETURN"};
		if (!table.loadScript(script, table.buildScriptAst(script, source))) {
			expect(false, "assignment block loads");
			return;
		}
		table.markLoadComplete();
		const auto& ir = table.script(script)->ir();
		const auto plans = ir.assignmentLookaheads(NodeId(2));
		expect(plans.size() == 2 && plans[0].target == NodeId(6) && plans[1].target == NodeId(7),
			"independent assignments share a launch after the input definition");
		QStringList output;
		QObject::connect(&engine, &ExecutionEngine::consolePrint, &runner,
			[&](const QString& text, bool) { output.append(text); });
		table.setEntryPoint(QStringLiteral("BLOCK"));
		runner.runToCompletion();
		expect(output == QStringList{"64", "65", "0"}, "assignment order and input rewrite");
	}

	static void checkBranches(bool asynchronous) {
		using execution::NodeId;
		VariableStorage storage;
		ExpressionEvaluator evaluator;
		ProcessState state;
		EraParseTable table(&state);
		ExecutionEngine engine(&storage);
		table.setVariableStorage(&storage);
		table.setExpressionEvaluator(&evaluator);
		engine.setParseTable(&table);
		engine.setExpressionEvaluator(&evaluator);
		ScriptRunner runner(&table, &engine, &state, &storage);
		runner.setExpressionEvaluator(&evaluator);

		QString sum = QStringLiteral("LOCAL:0");
		for (int i = 0; i < 6; ++i) sum = QStringLiteral("(%1 + %1)").arg(sum);
		const QString script = QStringLiteral("ASYNC.ERB");
		QStringList source{"@ASYNC", "LOCAL:0 = 3", "LOCAL:2 = 1", "SIF " + sum,
			"PRINTL yes", "WHILE " + sum, "LOCAL:0 -= 1", "LOCAL:2 += 1", "WEND",
			"PRINTVL LOCAL:2", "DO", "LOCAL:2 += 1", "LOOP " + sum, "PRINTVL LOCAL:2", "WHILE " + sum + " + 1", "BREAK", "WEND", "RETURN"};
		if (asynchronous) {
			for (const int at : {12, 8, 3})
				for (int i = 0; i < 3; ++i) source.insert(at, QStringLiteral("LOCAL:3 += 1"));
		}
		if (!table.loadScript(script, table.buildScriptAst(script, source))) {
			expect(false, "async branches load");
			return;
		}
		table.markLoadComplete();
		const auto& ir = table.script(script)->ir();
		if (asynchronous) {
			for (const auto& [launch, target] : {std::pair{2, 6}, {10, 8}, {17, 21}}) {
				const auto* plan = ir.conditionLookahead(NodeId(launch));
				expect(plan && plan->target == NodeId(target), "SIF, WEND backedge and LOOP have predicate plans");
			}
		} else {
			expect(!ir.conditionLookahead(NodeId(7)) && ir.conditionProgram(NodeId(5)),
				"short loop keeps the integer program without dispatch");
		}
		QStringList output;
		QObject::connect(&engine, &ExecutionEngine::consolePrint, &runner,
			[&](const QString& text, bool) { output.append(text); });
		table.setEntryPoint(QStringLiteral("ASYNC"));
		runner.runToCompletion();
		expect(output == QStringList{"yes", "4", "5"}, "loop predicates observe updated slots");
	}

	static void checkGuiPrint() {
		using execution::GuiEffect;
		using execution::NodeId;
		VariableStorage storage;
		ExpressionEvaluator evaluator;
		ProcessState state;
		EraParseTable table(&state);
		ExecutionEngine engine(&storage);
		table.setVariableStorage(&storage);
		table.setExpressionEvaluator(&evaluator);
		engine.setParseTable(&table);
		engine.setExpressionEvaluator(&evaluator);
		ScriptRunner runner(&table, &engine, &state, &storage);
		runner.setExpressionEvaluator(&evaluator);

		QString sum = QStringLiteral("LOCAL:0");
		for (int i = 0; i < 6; ++i) sum = QStringLiteral("(%1 + %1)").arg(sum);
		const QString script = QStringLiteral("GUI_SSA.ERB");
		const QStringList source{
			QStringLiteral("@GUI_SSA"),
			QStringLiteral("LOCAL:2 = 2"),
			QStringLiteral("LOCAL:3 = 4"),
			QStringLiteral("LOCAL:4 = 0"),
			QStringLiteral("LOCAL:0 = 7"),
			QStringLiteral("LOCAL:1 = 1"),
			QStringLiteral("PRINTVL MAX(0, ") + sum + u')',
			QStringLiteral("PRINTVL ") + sum + QStringLiteral(" + 1"),
			QStringLiteral("PRINTVL ") + sum + QStringLiteral(" + 2"),
			QStringLiteral("PRINTVL ") + sum + QStringLiteral(" + 3"),
			QStringLiteral("PRINTVL ") + sum + QStringLiteral(" + 4"),
			QStringLiteral("PRINTVW LIMIT(LOCAL:(LOCAL:4 + 2), 0, 9) + ") + sum,
			QStringLiteral("LOCAL:1 = 2"),
			QStringLiteral("PRINTVL ") + sum + QStringLiteral(" + GETCOLOR()"),
			QStringLiteral("LOCAL:1 = 3"),
			QStringLiteral("PRINTVL ") + sum + QStringLiteral(" + GUI_METHOD()"),
			QStringLiteral("LOCAL:1 = 4"),
			QStringLiteral("PRINTVL ") + sum + QStringLiteral(" + LOCAL:(LOCAL:4++)"),
			QStringLiteral("RETURN"),
			QStringLiteral("@GUI_METHOD"), QStringLiteral("#FUNCTION"), QStringLiteral("RETURNF LOCAL:0"),
		};
		if (!table.loadScript(script, table.buildScriptAst(script, source))) {
			expect(false, "GUI SSA fixture loads");
			return;
		}
		table.markLoadComplete();
		const auto& ir = table.script(script)->ir();
		const NodeId launch(5), firstPrint(6), secondPrint(11);
		const auto batch = ir.guiTokens(launch);
		const auto* second = ir.guiToken(secondPrint);
		const auto* print = ir.instructionAt(secondPrint);
		expect(batch.size() == 6 && batch[0].target == firstPrint && batch.back().target == secondPrint,
			   "pure calls and checked dynamic subscript share a launch");
		const auto* firstPosition = ir.guiPosition(firstPrint);
		const NodeId secondTokenTarget = batch.size() > 1 ? batch[1].target : NodeId();
		const auto* secondPosition = ir.guiPosition(secondTokenTarget);
		using PositionKind = SsaIr::Version::Kind;
		expect(firstPosition && firstPosition->mutates && !firstPosition->reads
			&& !firstPosition->input
			&& firstPosition->output == SsaIr::Version{PositionKind::Write, firstPrint},
			"first PRINT defines a GUI position from its own effect");
		expect(secondPosition && secondPosition->mutates && !secondPosition->reads
			&& !secondPosition->input
			&& secondPosition->output == SsaIr::Version{PositionKind::Write, secondTokenTarget}
			&& batch[1].position == secondTokenTarget,
			"later PRINT has a statically known GUI position");
		expect(print && print->guiEffect == (GuiEffect::Mutation | GuiEffect::Barrier),
			   "PRINTVW retains both mutation and suspension");
		expect(!ir.guiToken(NodeId(13)), "GUI-reading builtin stays on engine thread");
		expect(!ir.guiToken(NodeId(15)), "ERB method stays on engine thread");
		expect(!ir.guiToken(NodeId(17)), "side-effecting subscript stays on engine thread");
		if (batch.size() != 6 || !second) return;

		QStringList publications;
		QObject::connect(&engine, &ExecutionEngine::consolePrint, &runner,
			[&](const QString& text, bool) {
				expect(runner.thread() == QThread::currentThread(), "engine thread publishes print");
				publications.append(text);
			});
		QObject::connect(&engine, &ExecutionEngine::requestAnyKey, &runner,
			[&] { publications.append(QStringLiteral("wait")); });
		bool invalidate = false;
		int submissions = 0;
		QObject::connect(&runner, &ScriptRunner::instructionExecuted, &runner,
			[&](const QString&, int) {
				if (runner.m_lookaheadPending.size() != 6) return;
				++submissions;
				auto& first = runner.m_lookaheadPending[0];
				auto& later = runner.m_lookaheadPending[4];
				// Deliver the second result while the first is still pending.
				auto delayed = std::make_shared<SsaExecutor::Shared>();
				delayed->program = first.job.shared->program;
				first.job.shared = std::move(delayed);
				QElapsedTimer deadline;
				deadline.start();
				while (!SsaExecutor::finished(later.job) && deadline.elapsed() < 2000) QThread::msleep(1);
				expect(!SsaExecutor::finished(first.job) && SsaExecutor::take(later.job) == 452,
					   "later print operand is ready independently of the earlier one");
				expect(publications.isEmpty(), "worker completion does not append to the console");
				if (invalidate) storage.setLocalInt(4, 1);
			});
		for (bool stale : {false, true}) {
			invalidate = stale;
			publications.clear();
			table.setEntryPoint(QStringLiteral("GUI_SSA"));
			expect(runner.runToCompletion() == ExecState::WaitInput, "PRINTVW suspends");
			const QString text = stale ? QStringLiteral("452") : QStringLiteral("450");
			expect(publications == QStringList{QStringLiteral("448"), QStringLiteral("449"),
					QStringLiteral("450"), QStringLiteral("451"), QStringLiteral("452"), text,
					QStringLiteral("wait")},
				   "the first fallback commits before the second print and its wait");
			expect(runner.m_lookaheadPending.isEmpty(), "waiting discards speculation");
		}
		expect(submissions == 2, "both runs schedule two operands concurrently");
	}
};

int main(int argc, char** argv) {
	QCoreApplication app(argc, argv);
	checkHandwritten();
	checkRandomDags();
	checkControlFlow();
	checkLargeFragment();
	checkThisSeparatesCells();
	checkPrunedPhis();
	checkEntryPhi();
	checkValueVersions();
	checkWorldVersions();
	checkGuiPositionVersions();
	checkMultiFunctionSsa();
	checkFunctionSummaries();
	checkScriptNameCase();
	checkControlFlowProgress();
	checkSparseRewrites();
	checkLoadSpecialization();
	checkStaticStringSearch();
	checkCasePrefix();
	auto* pool = QThreadPool::globalInstance();
	const int previousThreads = pool->maxThreadCount();
	for (int threads : {1, previousThreads}) {
		pool->setMaxThreadCount(threads);
		ScriptRunnerLookaheadTest::checkCounted();
	}
	ScriptRunnerLookaheadTest::checkAssignments();
	ScriptRunnerLookaheadTest::checkBranches(false);
	ScriptRunnerLookaheadTest::checkBranches(true);
	ScriptRunnerLookaheadTest::checkGuiPrint();
	checkExecutor();
	std::printf("ssa_executor failures=%d result=%s\n", failures, failures == 0 ? "PASS" : "FAIL");
	return failures == 0 ? 0 : 1;
}