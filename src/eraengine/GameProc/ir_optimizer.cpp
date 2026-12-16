/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "ir_optimizer.h"

#include "command_id.h"
#include "ast/model/name_pool.h"

#include <QtConcurrent/QtConcurrentMap>
#include <QThreadPool>

#include <algorithm>
#include <vector>

namespace execution {

size_t qHash(const CellKey& key, size_t seed)
{
	seed = qHashMulti(seed, key.thisId, key.name);
	for (const auto index : key.indices) seed = qHashMulti(seed, index);
	return seed;
}

namespace {

struct Accesses {
	QList<CellKey> reads;
	QList<CellKey> writes;
};

void recordAccess(const Variable& variable, int thisId, QList<CellKey>& list, QSet<CellKey>* dynamicWrites = nullptr)
{
	CellKey key;
	key.thisId = thisId;
	key.name = variable.accessKey.isNull()
		? quint64(eravar::internName(variable.name()))
		: variable.accessKey.packed();
	for (const auto& index : variable.indices()) {
		if (!index || index->markupTemplate || index->kind() != NodeKind::Literal || !index->isInteger()) {
			key.indices.clear();
			if (dynamicWrites) dynamicWrites->insert(key);
			else list.append(key); // empty indices denote a read of any element
			return;
		}
		key.indices.append(static_cast<const Literal&>(*index).intValue());
	}
	// An omitted array subscript selects element zero for ordinary storage.
	if (key.indices.isEmpty()) key.indices.append(0);
	list.append(std::move(key));
}

void collectAccesses(const ExprPtr& expression, int thisId, Accesses& out, int depth = 0)
{
	if (!expression || depth > 32) return;
	switch (expression->kind()) {
	case NodeKind::Variable: {
		const auto& variable = static_cast<const Variable&>(*expression);
		recordAccess(variable, thisId, out.reads);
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

	for (const auto entry : cfg.entries()) {
		if (dom.immediateDominator(entry) != entry || dom.depth(entry) != 0)
			return QStringLiteral("函数入口不是支配树的根");
	}
	qsizetype badIdom = 0;
	for (int index = 0; index < ir.nodeCount(); ++index) {
		const NodeId node(index);
		if (!cfg.reachable(cfg.blockOf(node)) || dom.depth(node) == 0) continue;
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

struct Scan {
	QHash<CellKey, CellOccurrences> cells;
	QSet<CellKey> dynamic;
	qsizetype constantBranches = 0;
	qsizetype elidedWrites = 0;
};

void scanNodes(const SsaIr& ir, int begin, int end, Scan& scan)
{
	auto& cells = scan.cells;
	auto& dynamic = scan.dynamic;
	for (int index = begin; index < end; ++index) {
		const auto* instruction = ir.instructionAt(NodeId(index));
		if (!instruction) continue;
		if (ir.exit(NodeId(index)).test != Test::Evaluate) ++scan.constantBranches;
		if (instruction->elidedLocalStore) ++scan.elidedWrites;
		if (instruction->details && instruction->details->stringAssignment
			&& instruction->details->stringAssignment->kind == Instruction::StringAssignment::Kind::Elide)
			++scan.elidedWrites;
		const int thisId = ir.thisIdAt(NodeId(index));
		Accesses accesses;
		const auto* target = assignmentTarget(*instruction);
		for (qsizetype operand = 0; operand < instruction->arguments.size(); ++operand) {
			const auto& value = instruction->arguments.at(operand).value;
			if (operand == 0 && target) {
				// The assignment target is a definition. Its dynamic indices are
				// still reads because they select the destination cell.
				for (const auto& index : target->indices())
					collectAccesses(index, thisId, accesses);
				continue;
			}
			collectAccesses(value, thisId, accesses);
		}
		collectAccesses(instruction->condition, thisId, accesses);
		for (const auto& value : instruction->assignmentValues)
			collectAccesses(value, thisId, accesses);
		if (instruction->cases) for (const auto& test : *instruction->cases) {
			collectAccesses(test.valueA, thisId, accesses);
			collectAccesses(test.valueB, thisId, accesses);
		}
		if (target) {
			recordAccess(*target, thisId, accesses.writes, &dynamic);
			// 复合赋值先读取左值旧值。
			if (instruction->command != BareCommand::Assign
				&& instruction->command != BareCommand::FormAssign)
				recordAccess(*target, thisId, accesses.reads);
		}
		for (const auto& key : accesses.writes) cells[key].definitions.append(NodeId(index));
		for (const auto& key : accesses.reads) {
			auto& uses = cells[key].uses;
			if (uses.isEmpty() || uses.last() != NodeId(index)) uses.append(NodeId(index));
		}
	}
}

FragmentAnalysis analyzeRanges(const SsaIr& ir, QThreadPool* pool)
{
	FragmentAnalysis analysis;
	analysis.nodes = ir.nodeCount();
	analysis.blocks = ir.controlFlow().blocks().size();
	analysis.loops = ir.dominators().naturalLoops().size();
	const QString problem = blockProblem(ir);
	if (!problem.isEmpty()) analysis.problems.append(problem);
	if (ir.nodeCount() == 0) return analysis;

	// 仅在外层没有片段并行时拆分。每段至少 512 个节点，限制临时表数量。
	const int count = pool ? std::clamp<int>(ir.nodeCount() / 512, 1, std::max(1, pool->maxThreadCount())) : 1;
	Scan merged;
	auto& cells = merged.cells;
	auto& dynamic = merged.dynamic;
	if (count == 1) {
		scanNodes(ir, 0, ir.nodeCount(), merged);
	} else {
		std::vector<Scan> ranges(static_cast<size_t>(count));
		QList<int> order;
		for (int i = 0; i < count; ++i) order.append(i);
		QtConcurrent::blockingMap(pool, order, [&, names = eravar::currentNamePool()](int i) {
			eravar::NamePoolScope scope(names);
			scanNodes(ir, qint64(i) * ir.nodeCount() / count,
				qint64(i + 1) * ir.nodeCount() / count, ranges[size_t(i)]);
		});
		// 按节点序合并后才能过滤只读单元和动态下标，读写可能分属不同段。
		merged = std::move(ranges.front());
		for (int i = 1; i < count; ++i) {
			const auto& part = ranges[size_t(i)];
			merged.constantBranches += part.constantBranches;
			merged.elidedWrites += part.elidedWrites;
			for (const auto& key : part.dynamic) dynamic.insert(key);
			for (auto it = part.cells.cbegin(); it != part.cells.cend(); ++it) {
				auto& cell = cells[it.key()];
				cell.definitions.append(it.value().definitions);
				cell.uses.append(it.value().uses);
			}
		}
	}
	analysis.constantBranches = merged.constantBranches;
	analysis.elidedWrites = merged.elidedWrites;
	analysis.cells.reserve(cells.size());
	for (auto it = cells.cbegin(); it != cells.cend(); ++it) {
		if (it.value().definitions.isEmpty()) continue;   // 只读单元不需要 φ
		const CellKey family{it.key().thisId, it.key().name, {}};
		if (dynamic.contains(family)) continue;
		CellOccurrences entry = it.value();
		entry.key = it.key();
		// A dynamic read may observe any fixed definition, but never kills it.
		const auto wildcard = cells.constFind(family);
		if (wildcard != cells.cend()) {
			entry.uses.append(wildcard->uses);
			std::sort(entry.uses.begin(), entry.uses.end(), [](NodeId a, NodeId b) { return a.index() < b.index(); });
			entry.uses.erase(std::unique(entry.uses.begin(), entry.uses.end()), entry.uses.end());
		}
		analysis.cells.append(std::move(entry));
	}
	std::sort(analysis.cells.begin(), analysis.cells.end(), [](const auto& a, const auto& b) {
		if (a.key.thisId != b.key.thisId) return a.key.thisId < b.key.thisId;
		if (a.key.name != b.key.name) return a.key.name < b.key.name;
		return std::lexicographical_compare(a.key.indices.cbegin(), a.key.indices.cend(),
			b.key.indices.cbegin(), b.key.indices.cend());
	});
	return analysis;
}

} // namespace

FragmentAnalysis analyzeFragment(const SsaIr& ir)
{
	return analyzeRanges(ir, nullptr);
}

static CellPhiPlacement computePhis(const SsaIr& ir, const CellOccurrences& cell, bool countCandidates)
{
	CellPhiPlacement placement;
	placement.key = cell.key;
	if (cell.definitions.isEmpty()) return placement;
	const auto& cfg = ir.controlFlow();
	if (countCandidates) {
		placement.candidates = ir.phiNodes(cell.definitions).size();
		if (!placement.candidates) return placement;
	}
	if (cell.uses.isEmpty()) return placement;

	const auto& dom = ir.dominators();
	QHash<int, int> firstDefinitionDepth;
	for (const NodeId node : cell.definitions) {
		const int block = cfg.blockOf(node);
		if (!cfg.reachable(block)) continue;
		const int depth = dom.depth(node);
		auto first = firstDefinitionDepth.find(block);
		if (first == firstDefinitionDepth.end()) firstDefinitionDepth.insert(block, depth);
		else if (depth < first.value()) first.value() = depth;
	}
	// Seed with uses before the first definition. Reads on a defining node
	// (including a compound assignment) occur before its write.
	QSet<int> liveIn;
	QList<int> work;
	const auto markLive = [&](int block) {
		if (!cfg.reachable(block) || liveIn.contains(block)) return;
		liveIn.insert(block);
		work.append(block);
	};
	for (const NodeId node : cell.uses) {
		const int block = cfg.blockOf(node);
		const auto first = firstDefinitionDepth.constFind(block);
		if (first == firstDefinitionDepth.cend() || dom.depth(node) <= first.value()) markLive(block);
	}
	while (!work.isEmpty()) {
		const int block = work.takeLast();
		for (const int predecessor : cfg.predecessors(block))
			if (!firstDefinitionDepth.contains(predecessor)) markLive(predecessor);
	}

	const auto sites = ir.placePhis(cell.definitions, [&](NodeId node) {
		return liveIn.contains(cfg.blockOf(node));
	});
	placement.phis.reserve(sites.size());
	for (const auto& site : sites) {
		PhiPlacementFact fact;
		fact.node = site.node;
		fact.block = site.block;
		fact.trivial = site.trivial();
		for (const auto& input : site.inputs)
			if (input.value.kind != SsaIr::Version::Kind::Entry) ++fact.operands;
		placement.phis.append(fact);
	}
	return placement;
}

CellPhiPlacement placeCellPhis(const SsaIr& ir, const CellOccurrences& cell)
{
	return computePhis(ir, cell, true);
}

OptimizationSummary optimizeAll(const QList<OptimizationInput>& inputs, QThreadPool* pool)
{
	OptimizationSummary summary;
	summary.fragments = inputs.size();
	summary.phiSitesPerFragment.fill(0, inputs.size());
	if (inputs.isEmpty()) return summary;
	QThreadPool* workers = pool ? pool : QThreadPool::globalInstance();
	const bool parallel = inputs.size() > 1 && workers && workers->maxThreadCount() > 1;

	// ---- 阶段 A：多片段各一条任务（长片段先派活，缩短并行尾巴）-------------
	std::vector<FragmentAnalysis> analysis(size_t(inputs.size()));
	if (parallel) {
		QList<int> order;
		order.reserve(inputs.size());
		for (int i = 0; i < inputs.size(); ++i) order.append(i);
		std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
			return inputs.at(a).ir->nodeCount() > inputs.at(b).ir->nodeCount();
		});
		QtConcurrent::blockingMap(workers, order, [&, names = eravar::currentNamePool()](int index) {
			eravar::NamePoolScope scope(names);
			analysis[size_t(index)] = analyzeFragment(*inputs.at(index).ir);
		});
	} else {
		for (int i = 0; i < inputs.size(); ++i)
			analysis[size_t(i)] = analyzeRanges(*inputs.at(i).ir, workers);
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
				computePhis(*inputs.at(task.fragment).ir, cells.at(task.cell), false);
		});
	} else {
		for (const Task& task : tasks) {
			const auto& cells = analysis[size_t(task.fragment)].cells;
			placements[size_t(task.slot)] =
				computePhis(*inputs.at(task.fragment).ir, cells.at(task.cell), false);
		}
	}

	// ---- 合并：按输入顺序，与线程调度无关 -------------------------------
	qsizetype slot = 0;
	for (int fragment = 0; fragment < inputs.size(); ++fragment) {
		const auto& facts = analysis[size_t(fragment)];
		const QString& scope = inputs.at(fragment).scope;
		if (const auto* ir = inputs.at(fragment).ir) summary.eliminatedOperations += ir->eliminatedOperations();
		summary.elidedWrites += facts.elidedWrites;
		summary.constantBranches += facts.constantBranches;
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
	return optimizeAll({{&ir, scope}});
}

} // namespace execution