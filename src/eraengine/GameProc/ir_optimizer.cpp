/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "ir_optimizer.h"

#include "command_id.h"

#include <QtConcurrent/QtConcurrentMap>
#include <QThreadPool>

#include <algorithm>
#include <vector>

namespace execution {

size_t qHash(const CellKey& key, size_t seed)
{
	return qHashMulti(seed, key.thisId, key.name, key.index);
}

namespace {

// ---- 操作数里的存储单元 ---------------------------------------------------
//
// 单元键 = (this, 变量键, 常数下标)。this 参与键是必须的：整表 IR 里
// `LOCAL:0` 在每个函数段都是同一个名字，但它们是**不同的存储**（不同帧）。
// 少了 this，两个函数的局部变量会被并成一个单元，φ 就插到别的函数里去了。
//
// 键的精度是保守的：下标不是字面量时折叠成 0（`A[X]` 与 `A[Y]` 并成一个
// 单元）。并单元只会让定义点集合变大 —— 多插 φ，不会少插。
CellKey cellKeyOf(const Variable& variable, int thisId)
{
	CellKey key;
	key.thisId = thisId;
	key.name = variable.accessKey.isNull()
		? quint64(eravar::internName(variable.name()))
		: variable.accessKey.packed();
	qint64 folded = 0;
	for (const auto& index : variable.indices()) {
		const auto* literal = index && !index->markupTemplate && index->kind() == NodeKind::Literal
			&& index->isInteger() ? static_cast<const Literal*>(index.data()) : nullptr;
		if (!literal) {
			folded = 0;
			break;
		}
		folded = folded * 31 + literal->intValue();
	}
	key.index = folded;
	return key;
}

struct Accesses {
	QList<CellKey> reads;
	QList<CellKey> writes;
};

void collectAccesses(const ExprPtr& expression, int thisId, Accesses& out, int depth = 0)
{
	if (!expression || depth > 32) return;
	switch (expression->kind()) {
	case NodeKind::Variable: {
		const auto& variable = static_cast<const Variable&>(*expression);
		out.reads.append(cellKeyOf(variable, thisId));
		for (const auto& index : variable.indices())
			collectAccesses(index, thisId, out, depth + 1);
		return;
	}
	case NodeKind::BinaryOp: {
		const auto& binary = static_cast<const Binary&>(*expression);
		collectAccesses(binary.left(), thisId, out, depth + 1);
		collectAccesses(binary.right(), thisId, out, depth + 1);
		return;
	}
	case NodeKind::UnaryOp:
		collectAccesses(static_cast<const Unary&>(*expression).operand(), thisId, out, depth + 1);
		return;
	case NodeKind::Function:
		for (const auto& argument : static_cast<const Call&>(*expression).arguments())
			collectAccesses(argument, thisId, out, depth + 1);
		return;
	case NodeKind::If: {
		const auto& branch = static_cast<const Select&>(*expression);
		collectAccesses(branch.condition(), thisId, out, depth + 1);
		collectAccesses(branch.thenExpr(), thisId, out, depth + 1);
		collectAccesses(branch.elseExpr(), thisId, out, depth + 1);
		return;
	}
	case NodeKind::StrForm:
		for (const auto& part : static_cast<const Form&>(*expression).parts()) {
			collectAccesses(part.expression, thisId, out, depth + 1);
			collectAccesses(part.width, thisId, out, depth + 1);
		}
		return;
	case NodeKind::Literal:
		return;
	}
}

bool assignsInPlace(BareCommand command)
{
	switch (command) {
	case BareCommand::Assign: case BareCommand::FormAssign:
	case BareCommand::PlusAssign: case BareCommand::MinusAssign: case BareCommand::MulAssign:
	case BareCommand::DivAssign: case BareCommand::ModAssign: case BareCommand::BitAndAssign:
	case BareCommand::BitOrAssign: case BareCommand::BitXorAssign: case BareCommand::ShlAssign:
	case BareCommand::ShrAssign: case BareCommand::Inc: case BareCommand::Dec:
		return true;
	default:
		return false;
	}
}

// 指令的左值（写目标）：赋值族的第一实参，或 A op= E 的左值。
const Variable* assignmentTarget(const Instruction& instruction)
{
	if (!assignsInPlace(instruction.command)) return nullptr;
	if (instruction.arguments.isEmpty()) return nullptr;
	const auto& value = instruction.arguments.first().value;
	if (!value || value->kind() != NodeKind::Variable) return nullptr;
	return static_cast<const Variable*>(value.data());
}

QString blockProblem(const SsaIr& ir)
{
	const auto& cfg = ir.controlFlow();
	const auto& dom = ir.dominators();
	if (ir.nodeCount() == 0) return cfg.empty() ? QString() : QStringLiteral("空 IR 却建了控制流图");
	if (cfg.empty()) return QStringLiteral("有节点却没有控制流图");
	if (!dom.built()) return QStringLiteral("支配树未建立");

	qsizetype orphan = 0;
	for (int index = 0; index < ir.nodeCount(); ++index)
		if (cfg.blockOf(NodeId(index)) < 0) ++orphan;
	if (orphan) return QStringLiteral("有 %1 个节点不属于任何基本块").arg(orphan);

	qsizetype asymmetric = 0;
	for (int block = 0; block < cfg.blocks().size(); ++block)
		for (const int next : cfg.successors(block))
			if (!cfg.predecessors(next).contains(block)) ++asymmetric;
	if (asymmetric) return QStringLiteral("有 %1 条前驱/后继不对称的边").arg(asymmetric);

	qsizetype undominated = 0;
	for (int index = 0; index < ir.nodeCount(); ++index) {
		const int block = cfg.blockOf(NodeId(index));
		if (block < 0 || !cfg.reachable(block)) continue;
		if (!dom.dominates(dom.entry(), NodeId(index))) ++undominated;
	}
	if (undominated) return QStringLiteral("入口不支配 %1 个可达节点").arg(undominated);

	qsizetype badIdom = 0;
	for (int index = 1; index < ir.nodeCount(); ++index) {
		const NodeId node(index);
		if (!cfg.reachable(cfg.blockOf(node))) continue;
		const auto idom = dom.immediateDominator(node);
		if (!idom.valid() || !dom.dominates(idom, node) || dom.depth(idom) >= dom.depth(node)) ++badIdom;
	}
	if (badIdom) return QStringLiteral("有 %1 个节点的直接支配关系不成立").arg(badIdom);

	qsizetype badLoop = 0;
	for (const auto& loop : dom.naturalLoops()) {
		if (!loop.body.contains(loop.header)) ++badLoop;
		for (const auto& latch : loop.latches)
			if (!dom.dominates(loop.header, latch)) ++badLoop;
	}
	if (badLoop) return QStringLiteral("有 %1 处自然循环结构不成立").arg(badLoop);

	qsizetype badThis = 0;
	for (int index = 0; index < ir.nodeCount(); ++index) {
		const int id = ir.thisIdAt(NodeId(index));
		if (id < 0 || id >= ir.thisScopeCount()) ++badThis;
	}
	if (badThis) return QStringLiteral("有 %1 个节点指向不存在的 this").arg(badThis);
	return {};
}

} // namespace

FragmentAnalysis analyzeFragment(const SsaIr& ir)
{
	FragmentAnalysis analysis;
	analysis.nodes = ir.nodeCount();
	analysis.blocks = ir.controlFlow().blocks().size();
	analysis.loops = ir.dominators().naturalLoops().size();
	const QString problem = blockProblem(ir);
	if (!problem.isEmpty()) analysis.problems.append(problem);
	if (ir.nodeCount() == 0) return analysis;

	// 定义/使用表：按单元聚合。每个节点只读它自己的指令，所以这一步与
	// 别的片段、别的节点都无关 —— 这正是并行的来源。
	QHash<CellKey, CellOccurrences> cells;
	for (int index = 0; index < ir.nodeCount(); ++index) {
		const auto* instruction = ir.instructionAt(NodeId(index));
		if (!instruction) continue;
		const int thisId = ir.thisIdAt(NodeId(index));
		Accesses accesses;
		for (const auto& operand : instruction->arguments)
			collectAccesses(operand.value, thisId, accesses);
		collectAccesses(instruction->condition, thisId, accesses);
		for (const auto& value : instruction->assignmentValues)
			collectAccesses(value, thisId, accesses);
		if (const auto* target = assignmentTarget(*instruction)) {
			const CellKey key = cellKeyOf(*target, thisId);
			accesses.writes.append(key);
			// `A += E` 读 A；`A = E` 不读。写目标本身已经在操作数里被读过
			// （左值也是操作数），这里只补「复合赋值必须读旧值」这一条。
			if (instruction->command != BareCommand::Assign
				&& instruction->command != BareCommand::FormAssign)
				accesses.reads.append(key);
		}
		for (const auto& key : accesses.writes) cells[key].definitions.append(NodeId(index));
		for (const auto& key : accesses.reads) {
			auto& entry = cells[key];
			entry.key = key;
			entry.uses.append(NodeId(index));
		}
	}
	analysis.cells.reserve(cells.size());
	for (auto it = cells.cbegin(); it != cells.cend(); ++it) {
		if (it.value().definitions.isEmpty()) continue;   // 只读单元不需要 φ
		CellOccurrences entry = it.value();
		entry.key = it.key();
		analysis.cells.append(std::move(entry));
	}
	std::sort(analysis.cells.begin(), analysis.cells.end(), [](const auto& a, const auto& b) {
		if (a.key.thisId != b.key.thisId) return a.key.thisId < b.key.thisId;
		if (a.key.name != b.key.name) return a.key.name < b.key.name;
		return a.key.index < b.key.index;
	});
	return analysis;
}

CellPhiPlacement placeCellPhis(const SsaIr& ir, const CellOccurrences& cell)
{
	CellPhiPlacement placement;
	placement.key = cell.key;
	if (cell.definitions.isEmpty()) return placement;
	const auto& cfg = ir.controlFlow();
	const int blocks = int(cfg.blocks().size());
	if (blocks == 0) return placement;

	// 单元自己的活跃性：块级不动点
	//   liveIn(b)  = use(b) ∪ (liveOut(b) − def(b))
	//   liveOut(b) = ∪ liveIn(后继)
	// 只有定义跨块的单元才可能产生 φ，其余直接返回（单块定义的 φ 是空的）。
	QList<quint8> defined(blocks, 0);
	QList<quint8> used(blocks, 0);
	for (const NodeId node : cell.definitions) {
		const int block = cfg.blockOf(node);
		if (block >= 0) defined[block] = 1;
	}
	for (const NodeId node : cell.uses) {
		const int block = cfg.blockOf(node);
		if (block >= 0) used[block] = 1;
	}
	placement.candidates = ir.phiNodes(cell.definitions).size();
	if (placement.candidates == 0) return placement;

	QList<quint8> liveIn(blocks, 0);
	QList<quint8> liveOut(blocks, 0);
	bool changed = true;
	while (changed) {
		changed = false;
		for (int block = blocks - 1; block >= 0; --block) {
			quint8 out = 0;
			for (const int next : cfg.successors(block)) out = quint8(out || liveIn.at(next));
			if (out != liveOut.at(block)) {
				liveOut[block] = out;
				changed = true;
			}
			const quint8 in = quint8(used.at(block) || (out && !defined.at(block)));
			if (in != liveIn.at(block)) {
				liveIn[block] = in;
				changed = true;
			}
		}
	}

	const auto sites = ir.placePhis(cell.definitions, [&](NodeId node) {
		const int block = cfg.blockOf(node);
		return block >= 0 && block < liveIn.size() && liveIn.at(block) != 0;
	});
	placement.phis.reserve(sites.size());
	for (const auto& site : sites) {
		PhiPlacementFact fact;
		fact.node = site.node;
		fact.block = site.block;
		fact.trivial = site.trivial();
		for (const NodeId operand : site.operands)
			if (operand.valid()) ++fact.operands;
		placement.phis.append(fact);
	}
	return placement;
}

OptimizationSummary optimizeAll(const QList<OptimizationInput>& inputs, QThreadPool* pool)
{
	OptimizationSummary summary;
	summary.fragments = inputs.size();
	summary.phiSitesPerFragment.fill(0, inputs.size());
	if (inputs.isEmpty()) return summary;
	QThreadPool* workers = pool ? pool : QThreadPool::globalInstance();
	const bool parallel = inputs.size() > 1 && workers && workers->maxThreadCount() > 1;

	// ---- 阶段 A：每片段一条任务（长片段先派活，缩短并行尾巴）-------------
	std::vector<FragmentAnalysis> analysis(size_t(inputs.size()));
	if (parallel) {
		QList<int> order;
		order.reserve(inputs.size());
		for (int i = 0; i < inputs.size(); ++i) order.append(i);
		std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
			return inputs.at(a).ir->nodeCount() > inputs.at(b).ir->nodeCount();
		});
		QtConcurrent::blockingMap(workers, order, [&](int index) {
			analysis[size_t(index)] = analyzeFragment(*inputs.at(index).ir);
		});
	} else {
		for (int i = 0; i < inputs.size(); ++i)
			analysis[size_t(i)] = analyzeFragment(*inputs.at(i).ir);
	}

	// ---- 阶段 B：每条任务 = 一个 (片段, 单元) ---------------------------
	// 任务数 = 单元总数，与片段大小无关：这是「更并行」的关键一步。
	struct Task {
		int fragment = 0;
		int cell = 0;
		qsizetype slot = 0;
	};
	QList<Task> tasks;
	qsizetype total = 0;
	for (int fragment = 0; fragment < inputs.size(); ++fragment)
		total += analysis[size_t(fragment)].cells.size();
	tasks.reserve(total);
	for (int fragment = 0; fragment < inputs.size(); ++fragment) {
		const auto& cells = analysis[size_t(fragment)].cells;
		for (int cell = 0; cell < cells.size(); ++cell)
			tasks.append({fragment, cell, tasks.size()});
	}
	std::vector<CellPhiPlacement> placements(size_t(tasks.size()));
	const bool parallelCells = tasks.size() > 1 && workers && workers->maxThreadCount() > 1;
	if (parallelCells) {
		QtConcurrent::blockingMap(workers, tasks, [&](const Task& task) {
			const auto& cells = analysis[size_t(task.fragment)].cells;
			placements[size_t(task.slot)] =
				placeCellPhis(*inputs.at(task.fragment).ir, cells.at(task.cell));
		});
	} else {
		for (const Task& task : tasks) {
			const auto& cells = analysis[size_t(task.fragment)].cells;
			placements[size_t(task.slot)] =
				placeCellPhis(*inputs.at(task.fragment).ir, cells.at(task.cell));
		}
	}

	// ---- 合并：按输入顺序，与线程调度无关 -------------------------------
	qsizetype slot = 0;
	for (int fragment = 0; fragment < inputs.size(); ++fragment) {
		const auto& facts = analysis[size_t(fragment)];
		const QString& scope = inputs.at(fragment).scope;
		summary.nodes += facts.nodes;
		summary.blocks += facts.blocks;
		summary.loops += facts.loops;
		for (const QString& problem : facts.problems)
			summary.problems.append(scope.isEmpty() ? problem : scope + QStringLiteral(": ") + problem);
		for (int cell = 0; cell < facts.cells.size(); ++cell, ++slot) {
			++summary.cells;
			const auto& placement = placements[size_t(slot)];
			summary.phiSites += placement.phis.size();
			summary.phiSitesPerFragment[fragment] += placement.phis.size();
			for (const auto& fact : placement.phis)
				if (fact.trivial) ++summary.trivialPhis;
		}
	}
	return summary;
}

OptimizationSummary optimizeFragment(const SsaIr& ir, const QString& scope)
{
	return optimizeAll({{&ir, scope}}, nullptr);
}

} // namespace execution