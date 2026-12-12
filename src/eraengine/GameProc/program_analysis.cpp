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
#include "program_analysis.h"

#include "ast/build/ast_builder.h"
#include "ast/model/name_pool.h"
#include "ast/tables/variable_table.h"
#include "jump_markings.h"

#include <QThreadPool>
#include <QVarLengthArray>
#include <QtConcurrentMap>

#include <algorithm>
#include <deque>
#include <vector>

namespace astanalysis {
namespace {

using Op = RunnerInstruction;

struct Names {
	int winner = -1;
	bool method = false;
	QList<int> events;
};

bool entryName(const QString& name) {
	// SystemStateMachine dispatches fixed names as well as numbered COM/ABLUP hooks.
	return name.startsWith(u"SYSTEM") || name.startsWith(u"SHOW_") || name.startsWith(u"USER")
		|| name.startsWith(u"COM") || name.startsWith(u"ABLUP") || name == u"SOURCE_CHECK"
		|| name == u"SAVEINFO" || name == u"CALLTRAINEND" || name == u"TITLE_LOADGAME"
		|| name == u"MAIN_LOOP" || name == u"MAIN" || name == u"TITLE";
}

bool startupRoot(QStringView name, QStringView directEntry) {
	return name == u"SYSTEM_TITLE" || name == u"SYSTEM" || name == u"SYSTEM_INIT"
		|| name == u"EVENTFIRST" || name == directEntry;
}

QList<bool> beforeFirstWait(const ScriptData& script, const execution::SsaIr::Segment& segment) {
	QList<bool> visited(segment.lines.size(), false);
	QList<int> pending{0};
	visited[0] = true;
	for (int index = 0; index < pending.size(); ++index) {
		const int row = pending.at(index);
		const auto& line = script.lines.at(segment.begin + row);
		if (!line.isError && !line.skipDebugExecution) {
			switch (line.runnerInstruction) {
			case Op::WaitForKey: case Op::WaitForDuration:
			case Op::ReadValue: case Op::ReadAnyValue: case Op::ReadButton:
			case Op::ReadMouseKey: case Op::ReadTimedValue:
				continue;
			default:
				break;
			}
		}
		for (int next : segment.lines.at(row).next) {
			if (visited.at(next)) continue;
			visited[next] = true;
			pending.append(next);
		}
	}
	return visited;
}

std::optional<QString> staticText(const ExpressionNode* expression) {
	if (!expression || expression->markupTemplate) return {};
	if (expression->kind() == NodeKind::Literal && expression->isString())
		return static_cast<const LiteralNode&>(*expression).strValue();
	if (expression->kind() != NodeKind::StrForm) return {};
	QString text;
	for (const auto& part : static_cast<const StrFormNode&>(*expression).parts()) {
		if (part.type != StrFormPartType::Text) return {};
		text += part.text;
	}
	return text;
}

void scanCalls(const LogicalLine& line, Op listOp, const QHash<QString, Names>& names,
			   FunctionFacts& function) {
	const auto target = [&](const QString& name, bool method = false) {
		const auto it = names.constFind(name.toUpper());
		if (it == names.cend() || it->winner < 0 || (method && !it->method)) return;
		function.callees.append(it->winner);
	};
	const auto form = [&] { return line.arguments.isEmpty() ? std::optional<QString>{}
		: staticText(line.arguments.first().ast.data()); };
	const QString raw = line.arguments.isEmpty() ? QString{} : line.arguments.first().raw;
	switch (line.runnerInstruction) {
	case Op::CALL: case Op::TRYCALL: case Op::TRYCCALL:
	case Op::JUMP: case Op::TRYJUMP: case Op::TRYCJUMP:
		target(raw);
		break;
	case Op::CALLF: case Op::TRYCALLF: {
		const auto resolution = resolveFunctionCall(raw, [&](const QString& name) {
			const auto it = names.constFind(name.toUpper());
			return it != names.cend() && it->method ? OperandType::Int : OperandType::Unknown;
		});
		if (resolution.isUserFunction) target(raw, true);
		break;
	}
	case Op::CALLEVENT: case Op::TRYCALLEVENT: {
		const auto it = names.constFind(raw.toUpper());
		if (it != names.cend()) function.callees.append(it->events);
		break;
	}
	case Op::CALLFORM: case Op::TRYCALLFORM: case Op::TRYCCALLFORM:
	case Op::JUMPFORM: case Op::TRYJUMPFORM: case Op::TRYCJUMPFORM:
		if (const auto text = form()) target(*text);
		else function.dynamicCall = true;
		break;
	case Op::CALLFORMF: case Op::TRYCALLFORMF:
		if (const auto text = form()) target(*text, true);
		else function.dynamicMethodCall = true;
		break;
	case Op::StringCall:
		// The runtime parser also accepts method calls inside the argument string.
		function.dynamicCall = true;
		function.dynamicMethodCall = true;
		break;
	case Op::FUNC:
		if (listOp == Op::TRYCALLLIST || listOp == Op::TRYJUMPLIST) {
			if (auto text = form()) {
				*text = text->trimmed();
				if (text->startsWith(u'@') || text->startsWith(u'$')) text->remove(0, 1);
				target(*text);
			} else {
				function.dynamicCall = true;
			}
		}
		break;
	default:
		break;
	}
	if (AstBuilder::printInfo(line).forms) function.dynamicMethodCall = true;
	detail::forEachExpression(line, [&](const ExpressionNode& root) {
		walkExpression(root, [&](const ExpressionNode& node) {
			if (node.kind() != NodeKind::Function) return;
			const auto& call = static_cast<const FunctionNode&>(node);
			if (call.isUserFunction()) target(call.name(), true);
			else if (call.isBuiltin() && (call.name().compare(u"GETVAR", Qt::CaseInsensitive) == 0
				|| call.name().compare(u"GETVARS", Qt::CaseInsensitive) == 0
				|| call.name().compare(u"SETVAR", Qt::CaseInsensitive) == 0)) {
				// Name references may contain runtime-parsed index expressions.
				const auto text = staticText(call.arguments().value(0).data());
				if (!text || text->contains(u':') || text->contains(u'[')) function.dynamicMethodCall = true;
			}
		});
	});
}

void analyzeCallGraph(ProgramFacts& facts) {
	const int count = int(facts.functions.size());
	// Represent the two dynamic dispatch domains once. Entering a domain is a
	// call edge; leaving it does not add to the call depth.
	const int total = count + 2;
	std::vector<QList<int>> edges(total), reverse(total);
	edges[count] = facts.callableTargets;
	edges[count + 1] = facts.methodTargets;
	for (int i = 0; i < count; ++i) {
		const auto& fn = facts.functions.at(i);
		edges[i] = fn.callees;
		if (fn.dynamicCall && !facts.callableTargets.isEmpty()) edges[i].append(count);
		if (fn.dynamicMethodCall && !facts.methodTargets.isEmpty()) edges[i].append(count + 1);
	}
	for (int i = 0; i < total; ++i)
		for (int to : std::as_const(edges[i])) reverse[to].append(i);

	std::vector<bool> mayWrite(total);
	std::vector<int> writers;
	for (int i = 0; i < count; ++i) {
		const auto& fn = facts.functions.at(i);
		if (fn.unknownVariableEffects || !fn.globalWrites.isEmpty()) {
			mayWrite[i] = true;
			writers.push_back(i);
		}
	}
	for (size_t i = 0; i < writers.size(); ++i) {
		for (int from : std::as_const(reverse[writers[i]])) {
			if (mayWrite[from]) continue;
			mayWrite[from] = true;
			writers.push_back(from);
		}
	}

	std::vector<int> distance(total, -1);
	std::deque<int> pending;
	for (int i = 0; i < count; ++i) {
		if (!facts.functions.at(i).entry) continue;
		distance[i] = 0;
		pending.push_back(i);
	}
	while (!pending.empty()) {
		const int from = pending.front();
		pending.pop_front();
		const int cost = from < count ? 1 : 0;
		const int nextDistance = distance[from] + cost;
		for (int to : std::as_const(edges[from])) {
			if (distance[to] >= 0 && distance[to] <= nextDistance) continue;
			distance[to] = nextDistance;
			if (cost == 0) pending.push_front(to);
			else pending.push_back(to);
		}
	}

	// Iterative Kosaraju to handle long call chains without native recursion.
	std::vector<bool> seen(total);
	std::vector<int> finish;
	std::vector<std::pair<int, qsizetype>> stack;
	for (int start = 0; start < total; ++start) {
		if (seen[start]) continue;
		seen[start] = true;
		stack.emplace_back(start, 0);
		while (!stack.empty()) {
			auto& [node, next] = stack.back();
			if (next == edges[node].size()) {
				finish.push_back(node);
				stack.pop_back();
				continue;
			}
			const int to = edges[node].at(next++);
			if (!seen[to]) {
				seen[to] = true;
				stack.emplace_back(to, 0);
			}
		}
	}
	std::vector<bool> recursive(total);
	std::fill(seen.begin(), seen.end(), false);
	std::vector<int> component;
	for (auto it = finish.crbegin(); it != finish.crend(); ++it) {
		if (seen[*it]) continue;
		component.assign(1, *it);
		seen[*it] = true;
		for (size_t i = 0; i < component.size(); ++i) {
			for (int from : std::as_const(reverse[component[i]])) {
				if (seen[from]) continue;
				seen[from] = true;
				component.push_back(from);
			}
		}
		if (component.size() > 1 || edges[*it].contains(*it))
			for (int node : component) recursive[node] = true;
	}

	// Removing sinks computes longest finite paths. Cycles and their callers
	// stay in the residual graph and have no finite upper bound in this model.
	std::vector<qsizetype> remaining(total);
	std::vector<int> depth(total);
	std::vector<int> sinks;
	for (int i = 0; i < total; ++i) {
		remaining[i] = edges[i].size();
		if (remaining[i] == 0) sinks.push_back(i);
	}
	for (size_t i = 0; i < sinks.size(); ++i) {
		const int node = sinks[i];
		for (int from : std::as_const(reverse[node])) {
			depth[from] = std::max(depth[from], depth[node] + (from < count ? 1 : 0));
			if (--remaining[from] == 0) sinks.push_back(from);
		}
	}
	for (int i = 0; i < count; ++i) {
		auto& fn = facts.functions[i];
		fn.mayWriteGlobals = mayWrite[i];
		fn.entryDepth = distance[i];
		fn.recursive = recursive[i];
		if (remaining[i] == 0) fn.callDepth = depth[i];
	}
}

void mergeGlobalVariables(const VariableTable& table, ProgramFacts& facts) {
	QList<VariableFacts> locals;
	QMap<QString, VariableFacts> globals;
	for (auto& fact : facts.variables) {
		if (!fact.scope.isEmpty()) {
			locals.append(std::move(fact));
			continue;
		}
		auto it = globals.find(fact.name);
		if (it == globals.end()) {
			const auto key = fact.name;
			globals.insert(key, std::move(fact));
			continue;
		}
		for (auto type : fact.writtenTypes) {
			if (!it->writtenTypes.contains(type)) it->writtenTypes.append(type);
		}
		if (fact.invariantValue) {
			if (!it->invariantValue) it->invariantValue = fact.invariantValue;
			else if (*it->invariantValue != *fact.invariantValue) it->invariantValue.reset();
		} else if (fact.hasWrite) it->invariantValue.reset();
		it->hasWrite |= fact.hasWrite;
		if (fact.integerWrite) {
			if (!it->integerWrite) it->writtenValues = fact.writtenValues;
			else if (it->writtenValues && fact.writtenValues) {
				it->writtenValues->min = std::min(it->writtenValues->min, fact.writtenValues->min);
				it->writtenValues->max = std::max(it->writtenValues->max, fact.writtenValues->max);
			} else {
				it->writtenValues.reset();
			}
			it->integerWrite = true;
		}
	}
	for (const auto& decl : table.declarationsRef()) {
		if (decl.scope != VarScope::Global) continue;
		auto& fact = globals[decl.name.toUpper()];
		fact.name = decl.name.toUpper();
		fact.declaredType = decl.type;
		if (decl.dimension > 1 || decl.lengths.value(0, 1) != 1 || decl.isCharaData
			|| decl.isArg || decl.isReference || decl.isReferenceByName) continue;
		if (decl.isConst) fact.defaultValue = table.constantValue(decl.name);
		else if (decl.type == OperandType::Int) fact.defaultValue = QVariant::fromValue(decl.defaultInt.value(0));
		if (decl.type == OperandType::Int && decl.dimension == 1 && decl.lengths.value(0, 1) == 1
			&& fact.defaultValue.isValid()) fact.invariantValue = fact.defaultValue.toLongLong();
		else if (decl.type == OperandType::Str) fact.defaultValue = decl.defaultStr.value(0);
		else if (decl.type == OperandType::Float) fact.defaultValue = decl.defaultFloat.value(0);
		if (decl.isConst && decl.type == OperandType::Int && fact.defaultValue.isValid()) {
			const auto value = fact.defaultValue.toLongLong();
			fact.values = indexbounds::IntInterval{value, value};
		}
	}
	for (auto& fact : globals) locals.append(std::move(fact));
	facts.variables = std::move(locals);
}

} // namespace

QList<LoopCandidate> findLoopCandidates(const ScriptData& script) {
	QList<LoopCandidate> candidates;
	for (int pc = 0; pc < script.lines.size(); ++pc) {
		const auto& line = script.lines.at(pc);
		if (!line.isInstruction() || !jumpmark::isLoopOpener(line.runnerInstruction)) continue;
		const int tail = jumpmark::loopEndTarget(&script, pc);
		const bool paired = tail > pc && tail < script.lines.size()
			&& jumpmark::canCloseLoop(script.lines.at(tail).runnerInstruction, line.runnerInstruction)
			&& script.lines.at(tail).jumpTo == pc;
		candidates.append({pc, paired});
	}
	return candidates;
}

namespace detail {

void forEachExpression(const LogicalLine& line,
					   const std::function<void(const ExpressionNode&)>& visitor) {
	// The same root can appear in the runner's operands, typed argument and template.
	// A small flat set avoids allocating a hash table for ordinary statements.
	QVarLengthArray<const ExpressionNode*, 8> seen;
	const auto visit = [&](const QSharedPointer<ExpressionNode>& expr) {
		if (!expr || std::find(seen.cbegin(), seen.cend(), expr.data()) != seen.cend()) return;
		seen.append(expr.data());
		visitor(*expr);
	};
	const auto operands = [&](const QList<Operand>& ops) {
		for (const auto& op : ops) visit(op.ast);
	};
	operands(line.arguments);
	visit(line.condition);
	for (const auto& expr : line.assignmentAsts) visit(expr);
	operands(line.argument.operands);
	operands(line.argument.params);
	for (const auto& expr : line.argument.exprs) visit(expr);
	operands(line.argument.cases);
	for (const auto& clause : line.caseCache) {
		visit(clause.astA);
		visit(clause.astB);
	}
	for (const auto& expr : line.columnDefaults()) visit(expr);
	if (line.printTemplate) {
		for (const auto& part : line.printTemplate->rawParts) {
			visit(part.expression);
			visit(part.width);
		}
		for (const auto& part : line.printTemplate->parts) {
			visit(part.expression);
			auto keys = part.attributes.keys();
			std::sort(keys.begin(), keys.end());
			for (const auto& key : keys) visit(part.attributes.value(key));
			for (const auto& expr : part.tagHoles) visit(expr);
		}
	}
}

} // namespace detail

void analyzeProgram(const Input& input, const LoopCandidates& candidates, Results& results,
					const VisitSsa& visitSsa) {
	ProgramFacts facts;
	const auto directEntry = input.directEntry.toUpper();
	QHash<QString, Names> names;
	struct SegmentWork {
		QString name;
		const ScriptData* data;
		const execution::SsaIr* ir;
		int begin;
		int end;
		int function;
		std::span<const LoopCandidate> loops;
		ProgramFacts output;
	};
	std::vector<SegmentWork> segments;
	input.forEachScript([&](const QString& script, const ScriptData& data) {
		if (data.lines.isEmpty()) return;
		const auto& ir = data.ir(); // initialize any lazy CFG before handing it to workers
		std::span<const LoopCandidate> loops;
		if (const auto it = candidates.constFind(script); it != candidates.cend())
			loops = {it->constData(), size_t(it->size())};
		const int lines = int(data.lines.size());
		for (int i = 0, end; i < lines; i = end) {
			for (end = i + 1; end < lines && data.lines.at(end).kind != LineKind::FunctionLabel; ++end) {}
			const auto& line = data.lines.at(i);
			const bool isFunction = line.kind == LineKind::FunctionLabel;
			const int id = isFunction ? int(facts.functions.size()) : -1;
			size_t count = 0;
			while (count < loops.size() && loops[count].head < end) ++count;
			segments.push_back({script, &data, &ir, i, end, id, loops.first(count), {}});
			loops = loops.subspan(count);
			if (!isFunction) continue;
			const auto name = line.labelName.toUpper();
			auto& entry = names[name];
			const auto decl = input.functions.constFind(name);
			const bool winner = decl != input.functions.cend() && decl->script == script && decl->labelLine == i;
			const bool event = decl != input.functions.cend() && decl->isEvent;
			if (event) entry.events.append(id);
			if (winner) {
				entry.winner = id;
				entry.method = decl->isMethod;
				facts.callableTargets.append(id);
				if (entry.method) facts.methodTargets.append(id);
			}
			FunctionFacts fn;
			fn.label = {script, i};
			fn.name = line.labelName;
			fn.entry = event || (winner && (decl->isMethod || decl->isSystem || entryName(name)
												 || name == directEntry));
			fn.normalCallFrame = winner && !event && !decl->isSystem && !entryName(name)
				&& name != directEntry;
			facts.functions.append(std::move(fn));
		}
	});

	// Each function owns its value graph and its output. Publish only after
	// all jobs finish, in the same order as the serial label scan.
	const std::span functions(facts.functions.data(), size_t(facts.functions.size()));
	const auto analyzeSegment = [&](SegmentWork& job, QHash<const UserFunctionDecl*, bool>& frameSafe) {
		const auto& script = job.name;
		const auto& data = *job.data;
		const auto& ir = *job.ir;
		const int begin = job.begin, end = job.end, id = job.function;
		auto& output = job.output;
		auto segment = ir.buildSegment(data, data.sourceTable, begin, end);
		detail::traceHtmlStrings(script, data, segment, output.htmlStrings);
		FunctionFacts* fn = id < 0 ? nullptr : &functions[id];
		if (fn && fn->entry && startupRoot(fn->name.toUpper(), directEntry)) output.startupRoots.append(id);
		std::optional<QList<bool>> beforeWait;
		detail::analyzeVariables(input, script, data, segment, job.loops, fn, frameSafe, output, visitSsa);
		QHash<int, Op> listOps;
		for (int i = begin; i < end; ++i) {
			const auto op = data.lines.at(i).runnerInstruction;
			if (op != Op::TRYCALLLIST && op != Op::TRYJUMPLIST) continue;
			const execution::NodeId callNode(data.sourceTable.nodeAtRow(i));
			for (const auto& member : ir.arms(ir.exit(callNode)))
				listOps.insert(data.sourceTable.rowOf(member.predicate.index()), op);
		}
		for (int i = begin; i < end; ++i) {
			const auto& line = data.lines.at(i);
			if (line.kind != LineKind::Instruction) continue;
			const auto& node = segment.lines.at(i - begin);
			if (fn) {
				++fn->instructionCount;
				if (node.reachable) {
					++fn->reachableInstructions;
					fn->cyclomaticComplexity += std::max(0, int(node.next.size()) - 1);
				}
				if (!line.skipDebugExecution && (node.reachable || segment.uncertain)) {
					const auto first = fn->callees.size();
					scanCalls(line, listOps.value(i), names, *fn);
					if (first != fn->callees.size()) {
						if (!beforeWait)
							beforeWait = segment.uncertain ? QList<bool>{} : beforeFirstWait(data, segment);
						if (beforeWait->isEmpty() || beforeWait->at(i - begin)) {
							auto& targets = output.beforeWaitCallees[id];
							for (auto n = first; n < fn->callees.size(); ++n)
								targets.append(fn->callees.at(n));
						}
					}
				}
			}
			switch (line.runnerInstruction) {
			case Op::Else: case Op::ElseIf: case Op::EndIf:
			case Op::Case: case Op::CaseElse: case Op::EndSelect:
			case Op::Catch: case Op::EndCatch: case Op::FUNC: case Op::ENDFUNC:
				break; // Structural markers are not reported as dead statements.
			default:
				if (fn && !segment.uncertain && !node.reachable && !line.isError && !line.skipDebugExecution)
					output.unreachable.append({script, i});
			}
		}
		if (fn) {
			auto& callees = fn->callees;
			std::sort(callees.begin(), callees.end());
			callees.erase(std::unique(callees.begin(), callees.end()), callees.end());
		}
	};
	// Visitors may own mutable state and observe the order of segment visits.
	if (visitSsa || segments.size() < 2 || QThreadPool::globalInstance()->maxThreadCount() <= 1) {
		QHash<const UserFunctionDecl*, bool> frameSafe;
		for (auto& job : segments) analyzeSegment(job, frameSafe);
	} else {
		QList<SegmentWork*> scheduled;
		scheduled.reserve(qsizetype(segments.size()));
		for (auto& job : segments) scheduled.append(&job);
		std::stable_sort(scheduled.begin(), scheduled.end(), [](const auto* a, const auto* b) {
			return a->end - a->begin > b->end - b->begin;
		});
		QtConcurrent::blockingMap(scheduled, [pool = eravar::currentNamePool(), &analyzeSegment](SegmentWork* job) {
			eravar::NamePoolScope scope(pool);
			QHash<const UserFunctionDecl*, bool> frameSafe;
			analyzeSegment(*job, frameSafe);
		});
	}
	for (auto& job : segments) {
		auto& output = job.output;
		facts.unreachable.append(std::move(output.unreachable));
		facts.deadStores.append(std::move(output.deadStores));
		for (auto it = output.rewrites.cbegin(); it != output.rewrites.cend(); ++it)
			facts.rewrites[it.key()].insert(it.value());
		facts.unstableGlobalElements.unite(output.unstableGlobalElements);
		for (auto it = output.stableGlobalElements.cbegin(); it != output.stableGlobalElements.cend(); ++it) {
			const auto old = facts.stableGlobalElements.constFind(it.key());
			if (old != facts.stableGlobalElements.cend() && *old != it.value())
				facts.unstableGlobalElements.insert(it.key());
			else facts.stableGlobalElements.insert(it.key(), it.value());
		}
		facts.variables.append(std::move(output.variables));
		facts.values.append(std::move(output.values));
		facts.stringVariables.append(std::move(output.stringVariables));
		facts.htmlStrings.append(std::move(output.htmlStrings));
		facts.indices.append(std::move(output.indices));
		facts.startupRoots.append(std::move(output.startupRoots));
		facts.beforeWaitCallees.insert(output.beforeWaitCallees);
		if (!output.loops.isEmpty()) facts.loops[job.name].insert(std::move(output.loops[job.name]));
	}
	analyzeCallGraph(facts);
	mergeGlobalVariables(input.variables, facts);
	QSet<QString> constGlobals;
	for (const auto& decl : input.variables.declarationsRef())
		if (decl.scope == VarScope::Global && decl.isConst) constGlobals.insert(decl.name.toUpper());
	const bool unknownGlobalEffects = std::ranges::any_of(facts.functions,
		[](const FunctionFacts& fn) {
			return fn.unknownVariableEffects && (fn.dynamicCall || fn.dynamicMethodCall
				|| !fn.globalReads.isEmpty() || !fn.globalWrites.isEmpty());
		});
	for (const auto& fact : facts.variables) {
		if (fact.scope.isEmpty() && fact.declaredType == OperandType::Int && fact.invariantValue
			&& (!unknownGlobalEffects || constGlobals.contains(fact.name)))
			facts.stableGlobalIntegers.insert(fact.name, *fact.invariantValue);
	}
	QHash<QString, const VariableDecl*> globalDecls;
	for (const auto& decl : input.variables.declarationsRef())
		if (decl.scope == VarScope::Global) globalDecls.insert(decl.name.toUpper(), &decl);
	for (auto it = facts.stableGlobalElements.begin(); it != facts.stableGlobalElements.end();) {
		const auto base = it.key().section(u':', 0, 0);
		const auto* decl = globalDecls.value(base, nullptr);
		bool initialMatches = decl && !decl->defaultInt.isEmpty();
		int offset = 0;
		const auto coordinates = it.key().section(u':', 1).split(u':', Qt::SkipEmptyParts);
		if (initialMatches && coordinates.size() == decl->dimension) {
			for (int n = 0; n < coordinates.size(); ++n) {
				bool ok = false;
				const int index = coordinates.at(n).toInt(&ok);
				if (!ok || index < 0 || n >= decl->lengths.size()
					|| index >= decl->lengths.at(n)) { initialMatches = false; break; }
				const int stride = decl->dimension == 1 ? 1 : decl->strides.value(n, 1);
				offset += index * stride;
			}
		} else initialMatches = false;
		if (initialMatches && (offset < 0 || offset >= decl->defaultInt.size()
			|| decl->defaultInt.at(offset) != it.value())) initialMatches = false;
		if (unknownGlobalEffects || !initialMatches || facts.unstableGlobalElements.contains(base)
			|| facts.unstableGlobalElements.contains(it.key())) it = facts.stableGlobalElements.erase(it);
		else ++it;
	}
	for (auto it = facts.stableGlobalElements.cbegin(); it != facts.stableGlobalElements.cend(); ++it)
		facts.stableGlobalIntegers.insert(it.key(), it.value());
	results.set(std::move(facts));
}

} // namespace astanalysis
