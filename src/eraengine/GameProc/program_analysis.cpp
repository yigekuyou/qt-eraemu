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
#include "ast/eval/expression_evaluator.h"
#include "ast/model/string_compare.h"
#include "ast/model/name_pool.h"
#include "ast/tables/variable_table.h"
#include "jump_markings.h"

#include <QThreadPool>
#include <QVarLengthArray>
#include <QtConcurrentMap>

#include <algorithm>
#include <deque>
#include <limits>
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
			   FunctionFacts& function, const VariableTable& variables) {
	const auto target = [&](const QString& name, bool method = false) {
		const auto it = names.constFind(variables.functionKey(name));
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
			const auto it = names.constFind(name);
			return it != names.cend() && it->method ? OperandType::Int : OperandType::Unknown;
		}, variables.extensionSelection(), variables.ignoreFunctionCase());
		if (resolution.isUserFunction) target(raw, true);
		break;
	}
	case Op::CALLEVENT: case Op::TRYCALLEVENT: {
		const auto it = names.constFind(variables.functionKey(raw));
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

using ReturnKind = ReturnValue::Kind;
using ReturnPtr = ReturnValue::Ptr;

ReturnPtr returnValue(ReturnKind kind, OperandType type, QList<ReturnPtr> inputs) {
	auto value = QSharedPointer<ReturnValue>::create();
	value->kind = kind;
	value->type = type;
	value->inputs = std::move(inputs);
	return value;
}

ReturnPtr returnLiteral(OperandType type, QVariant literal) {
	auto value = QSharedPointer<ReturnValue>::create();
	value->kind = ReturnKind::Literal;
	value->type = type;
	value->literal = std::move(literal);
	return value;
}

std::optional<qint64> fixedIndex(const VariableNode& variable) {
	if (variable.indices().isEmpty()) return 0;
	if (variable.indices().size() != 1) return {};
	const auto& index = variable.indices().first();
	if (!index || index->kind() != NodeKind::Literal || !index->isInteger() || index->markupTemplate) return {};
	return static_cast<const LiteralNode&>(*index).intValue();
}

ReturnPtr summarizeExpression(const ExpressionNode* node, const UserFunctionDecl& function,
                               const Input& input, int depth = 0) {
	if (!node || !isKnown(node->valueType()) || node->markupTemplate || node->constantIndex.isInvalid()
		|| depth >= 64) return {};
	const auto child = [&](const auto& expression) {
		return summarizeExpression(expression.data(), function, input, depth + 1);
	};
	switch (node->kind()) {
	case NodeKind::Literal: {
		const auto& literal = static_cast<const LiteralNode&>(*node);
		if (literal.isString()) return returnLiteral(literal.valueType(), literal.strValue());
		if (literal.isFloat()) return returnLiteral(literal.valueType(), literal.floatValue());
		return returnLiteral(literal.valueType(), literal.intValue());
	}
	case NodeKind::Variable: {
		const auto& variable = static_cast<const VariableNode&>(*node);
		using Access = VariableNode::AccessKind;
		if (variable.accessKind == Access::Const && variable.indices().isEmpty()) {
			const auto constant = input.variables.constantValue(variable.name(), function.scopeKey);
			return constant.isValid() ? returnLiteral(node->valueType(), constant) : ReturnPtr{};
		}
		const auto index = fixedIndex(variable);
		// A bare ARG/ARGS formal also marks that name as Param in the AST.
		// At runtime it still resolves to the frame slot if no private declaration shadows it.
		const auto* declaration = variable.accessKind == Access::Param
			? input.variables.find(variable.name(), function.scopeKey) : nullptr;
		const bool frameParam = variable.accessKind == Access::Param
			&& (!declaration || declaration->scope != VarScope::Local);
		for (int i = 0; i < function.params.size(); ++i) {
			const auto& param = function.params.at(i);
			if (param.isReference || param.type != node->valueType()) continue;
			const bool arg = (param.target == UserParamTarget::Arg && (variable.accessKind == Access::ArgSlot
				|| (frameParam && variable.name().compare(u"ARG", Qt::CaseInsensitive) == 0)))
				|| (param.target == UserParamTarget::Args && (variable.accessKind == Access::ArgStr
					|| (frameParam && variable.name().compare(u"ARGS", Qt::CaseInsensitive) == 0)));
			const bool named = param.target == UserParamTarget::LocalVar && variable.accessKind == Access::Param
				&& variable.indices().isEmpty() && variable.name().compare(param.varName, Qt::CaseInsensitive) == 0;
			if (!named && !(arg && index == param.index)) continue;
			auto value = QSharedPointer<ReturnValue>::create();
			value->kind = ReturnKind::Parameter;
			value->type = param.type;
			value->parameter = i;
			return value;
		}
		return {};
	}
	case NodeKind::UnaryOp: {
		const auto& unary = static_cast<const UnaryOpNode&>(*node);
		const auto op = unary.op().type();
		if (op != TokenType::PLUS && op != TokenType::MINUS && op != TokenType::NOT && op != TokenType::BIT_NOT)
			return {};
		auto operand = child(unary.operand());
		if (!unary.typesValid() || !operand || operand->type != OperandType::Int) return {};
		auto value = QSharedPointer<ReturnValue>::create();
		value->kind = ReturnKind::Unary;
		value->type = node->valueType();
		value->token = op;
		value->inputs = {std::move(operand)};
		return value;
	}
	case NodeKind::BinaryOp: {
		const auto& binary = static_cast<const BinaryOpNode&>(*node);
		auto left = child(binary.left());
		auto right = child(binary.right());
		if (!binary.typesValid() || !left || !right) return {};
		auto value = QSharedPointer<ReturnValue>::create();
		value->kind = ReturnKind::Binary;
		value->type = node->valueType();
		value->token = binary.op().type();
		value->inputs = {std::move(left), std::move(right)};
		return value;
	}
	case NodeKind::If: {
		const auto& branch = static_cast<const IfNode&>(*node);
		auto condition = child(branch.condition());
		auto yes = child(branch.thenExpr());
		auto no = child(branch.elseExpr());
		if (!condition || condition->type != OperandType::Int || !yes || !no || yes->type != no->type) return {};
		return returnValue(ReturnKind::Select, node->valueType(), {condition, yes, no});
	}
	case NodeKind::Function: {
		const auto& call = static_cast<const FunctionNode&>(*node);
		if (!call.isUserFunction() || !call.arityError().isEmpty()) return {};
		const auto callee = input.functions.constFind(call.lookupName());
		if (callee == input.functions.cend() || !callee->isMethod || call.arguments().size() > callee->params.size())
			return {};
		auto value = QSharedPointer<ReturnValue>::create();
		value->kind = ReturnKind::Call;
		value->type = node->valueType();
		value->callee = callee.key();
		for (int i = 0; i < call.arguments().size(); ++i) {
			if (call.isArgOmitted(i)) {
				value->inputs.append(ReturnPtr{});
				continue;
			}
			auto argument = child(call.arguments().at(i));
			if (!argument) return {};
			value->inputs.append(std::move(argument));
		}
		return value;
	}
	case NodeKind::StrForm:
		return {};
	}
	return {};
}

ReturnSummary summarizeReturns(const Input& input, const UserFunctionDecl& declaration,
                               const ScriptData& script, const execution::SsaIr::Segment& segment) {
	ReturnSummary summary;
	summary.type = declaration.returnType;
	bool bindable = declaration.variadicIndex < 0;
	QSet<QString> formalTargets;
	for (const auto& param : declaration.params) {
		QVariant fallback;
		if (!param.isReference) {
			if (param.type == OperandType::Int) fallback = QVariant::fromValue(param.defaultInt);
			if (param.type == OperandType::Str) fallback = param.defaultStr;
		}
		summary.parameters.append({param.type, fallback, param.isReference, param.isReferenceByName});
		const auto target = param.target == UserParamTarget::LocalVar ? param.varName.toUpper()
			: QString::number(int(param.target)) + u':' + QString::number(param.index);
		bindable &= !param.isReference && param.typeKnown && fallback.isValid() && param.fixedIndices.isEmpty()
			&& param.fixedIndex == -1 && param.index >= 0 && !formalTargets.contains(target);
		formalTargets.insert(target);
	}
	// Export signatures even for unsupported bodies. The return proof uses the
	// same CFG as the intraprocedural SSA and requires every path to return.
	if (!declaration.isMethod || declaration.isEvent || declaration.isSystem || segment.uncertain
		|| segment.lines.size() > 256 || segment.lines.isEmpty()) return summary;
	QList<ReturnPtr> returned(segment.lines.size());
	for (int i = int(segment.lines.size()) - 1; i >= 0; --i) {
		const auto& block = segment.lines.at(i);
		if (!block.reachable) continue;
		const auto& line = script.lines.at(segment.begin + i);
		if (line.isError || !line.argument.typeOk) continue;
		const auto successor = [&](int row) { return row > i ? returned.value(row) : ReturnPtr{}; };
		if (!line.isInstruction() || line.skipDebugExecution || line.runnerInstruction == Op::EndIf
			|| line.runnerInstruction == Op::Else) {
			if (block.next.size() == 1) returned[i] = successor(block.next.first());
			continue;
		}
		switch (line.runnerInstruction) {
		case Op::RETURNF: {
			if (!line.instructionToken.has(InstructionSuffix::Method)) break;
			if (line.arguments.isEmpty()) {
				if (summary.type == OperandType::Int) returned[i] = returnLiteral(summary.type, qint64(0));
				if (summary.type == OperandType::Str) returned[i] = returnLiteral(summary.type, QString());
				break;
			}
			if (line.arguments.size() != 1) break;
			const auto& operand = line.arguments.first();
			auto value = operand.isString ? returnLiteral(OperandType::Str, operand.raw)
				: summarizeExpression(operand.ast.data(), declaration, input);
			if (value && value->type == summary.type) returned[i] = std::move(value);
			break;
		}
		case Op::If: case Op::ElseIf: case Op::SIF: {
			auto condition = summarizeExpression(line.condition.data(), declaration, input);
			if (!condition || condition->type != OperandType::Int || !line.conditionValidated) break;
			if (condition->kind == ReturnKind::Literal) {
				returned[i] = successor(condition->literal.toLongLong() != 0 ? block.whenTrue : block.whenFalse);
				break;
			}
			auto yes = successor(block.whenTrue), no = successor(block.whenFalse);
			if (yes && no) returned[i] = returnValue(ReturnKind::Select, summary.type, {condition, yes, no});
			break;
		}
		default:
			break;
		}
	}
	summary.value = returned.first();
	summary.foldable = bindable && bool(summary.value);
	return summary;
}

// A failed evaluation preserves the call and its runtime diagnostics. All
// actuals must evaluate successfully, including those the body does not use.
class ReturnEvaluator {
public:
	explicit ReturnEvaluator(const ReturnSummaryMap& summaries) : m_summaries(summaries) {}

	QVariant invoke(const ReturnSummary& summary, QList<QVariant> arguments, int depth = 0) {
		if (!summary.foldable || depth >= 32 || arguments.size() > summary.parameters.size()) return {};
		for (qsizetype i = arguments.size(); i < summary.parameters.size(); ++i) arguments.append(QVariant{});
		for (qsizetype i = 0; i < arguments.size(); ++i) {
			const auto& parameter = summary.parameters.at(i);
			if (parameter.reference) return {};
			if (!arguments.at(i).isValid()) arguments[i] = parameter.defaultValue;
		}
		return evaluate(*summary.value, arguments, depth);
	}

private:
	QVariant evaluate(const ReturnValue& value, const QList<QVariant>& actuals, int depth) {
		if (m_budget <= 0 || depth >= 128) return {};
		--m_budget;
		const auto operand = [&](int i) { return evaluate(*value.inputs.at(i), actuals, depth + 1); };
		switch (value.kind) {
		case ReturnKind::Literal: return value.literal;
		case ReturnKind::Parameter: return actuals.at(value.parameter);
		case ReturnKind::Unary: {
			const auto input = operand(0);
			if (input.typeId() != QMetaType::LongLong) return {};
			const auto n = input.toLongLong();
			switch (value.token) {
			case TokenType::PLUS: return input;
			case TokenType::MINUS:
				if (n == std::numeric_limits<qint64>::min()) return {};
				return QVariant::fromValue(-n);
			case TokenType::NOT: return QVariant::fromValue(qint64(n == 0));
			case TokenType::BIT_NOT: return QVariant::fromValue(~n);
			default: return {};
			}
		}
		case ReturnKind::Binary: {
			const auto left = operand(0);
			if (left.typeId() == QMetaType::LongLong) {
				if (const auto result = ExpressionEvaluator::shortCircuitInt(value.token, left.toLongLong()))
					return QVariant::fromValue(*result);
			}
			const auto right = operand(1);
			if (left.typeId() == QMetaType::LongLong && right.typeId() == QMetaType::LongLong) {
				const auto result = execution::SsaIr::foldInteger(value.token, left.toLongLong(), right.toLongLong());
				if (result) return QVariant::fromValue(*result);
			}
			if (left.typeId() == QMetaType::QString && right.typeId() == QMetaType::QString) {
				if (value.token == TokenType::PLUS) {
					const auto lhs = left.toString(), rhs = right.toString();
					if (lhs.size() > 65536 || rhs.size() > 65536 - lhs.size()) return {};
					return lhs + rhs;
				}
				if (const auto result = erastring::test(value.token, left.toString(), right.toString()))
					return QVariant::fromValue(qint64(*result));
			}
			return {};
		}
		case ReturnKind::Select: {
			const auto test = operand(0);
			return test.typeId() == QMetaType::LongLong ? operand(test.toLongLong() ? 1 : 2) : QVariant{};
		}
		case ReturnKind::Call: {
			const auto callee = m_summaries.constFind(value.callee);
			if (callee == m_summaries.cend() || !callee->foldable) return {};
			QList<QVariant> args;
			for (int i = 0; i < value.inputs.size(); ++i) {
				if (!value.inputs.at(i)) {
					args.append(QVariant{});
					continue;
				}
				auto actual = operand(i);
				if (!actual.isValid() || value.inputs.at(i)->type != callee->parameters.at(i).type) return {};
				args.append(std::move(actual));
			}
			return invoke(*callee, std::move(args), depth + 1);
		}
		}
		return {};
	}

	const ReturnSummaryMap& m_summaries;
	int m_budget = 1024;
};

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
		if (fn.globalEffects.unknownStorage || fn.globalEffects.writesReference
			|| !fn.globalEffects.writes.isEmpty() || fn.dynamicCall || fn.dynamicMethodCall) {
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
	// Compose static callees from the bottom up. Revisit members of a cycle
	// until their may-effects stop growing. Dynamic dispatch is already unknown.
	QList<int> effectsPending;
	std::vector<bool> queued(size_t(count), false);
	for (int i : finish) {
		if (i >= count) continue;
		auto& fn = facts.functions[i];
		fn.globalEffects.unknownStorage |= fn.dynamicCall || fn.dynamicMethodCall;
		queued[i] = true;
		effectsPending.append(i);
	}
	for (qsizetype i = 0; i < effectsPending.size(); ++i) {
		const int callee = effectsPending.at(i);
		queued[callee] = false;
		const auto& effects = facts.functions.at(callee).globalEffects;
		for (int caller : reverse[callee]) {
			if (caller >= count || caller == callee) continue;
			auto& into = facts.functions[caller].globalEffects;
			const auto readCount = into.reads.size(), writeCount = into.writes.size();
			const bool unknown = effects.unknownStorage || effects.readsReference || effects.writesReference;
			const bool flagsChanged = (!into.unknownStorage && unknown) || (!into.hostEffects && effects.hostEffects);
			into.reads.unite(effects.reads);
			into.writes.unite(effects.writes);
			into.unknownStorage |= unknown;
			into.hostEffects |= effects.hostEffects;
			if (!queued.at(caller) && (flagsChanged || readCount != into.reads.size() || writeCount != into.writes.size())) {
				effectsPending.append(caller);
				queued[caller] = true;
			}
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

execution::ExprPtr foldUserReturn(const ReturnSummaryMap& summaries, const FunctionNode& call,
                                  const QList<execution::ExprPtr>& arguments) {
	if (!call.arityError().isEmpty() || call.markupTemplate || call.constantIndex.isInvalid()) return {};
	const auto summary = summaries.constFind(call.lookupName());
	if (summary == summaries.cend() || !summary->foldable || summary->type != call.valueType()
		|| arguments.size() > summary->parameters.size()) return {};
	QList<QVariant> actuals;
	for (int i = 0; i < arguments.size(); ++i) {
		if (call.isArgOmitted(i)) {
			actuals.append(QVariant{});
			continue;
		}
		const auto& expr = arguments.at(i);
		if (!expr || expr->kind() != NodeKind::Literal || expr->markupTemplate || expr->constantIndex.isInvalid()
			|| expr->valueType() != summary->parameters.at(i).type) return {};
		const auto& literal = static_cast<const execution::Literal&>(*expr);
		if (literal.isInteger()) actuals.append(QVariant::fromValue(literal.intValue()));
		else if (literal.isString()) actuals.append(literal.strValue());
		else return {};
	}
	const auto result = ReturnEvaluator(summaries).invoke(*summary, std::move(actuals));
	if (summary->type == OperandType::Int && result.typeId() == QMetaType::LongLong)
		return QSharedPointer<execution::Literal>::create(result.toLongLong());
	if (summary->type == OperandType::Str && result.typeId() == QMetaType::QString)
		return QSharedPointer<execution::Literal>::create(result.toString());
	return {};
}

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
	const auto directEntry = input.variables.functionKey(input.directEntry);
	QHash<QString, Names> names;
	struct SegmentWork {
		QString name;
		const ScriptData* data;
		const execution::SsaIr* ir;
		int begin;
		int end;
		int function;
		std::span<const LoopCandidate> loops;
		const UserFunctionDecl* declaration = nullptr;
		ReturnSummary returns;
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
			segments.push_back({script, &data, &ir, i, end, id, loops.first(count), nullptr, {}, {}});
			loops = loops.subspan(count);
			if (!isFunction) continue;
			const auto name = input.variables.functionKey(line.labelName);
			auto& entry = names[name];
			const auto decl = input.functions.constFind(name);
			const bool winner = decl != input.functions.cend() && decl->script == script && decl->labelLine == i;
			const bool event = decl != input.functions.cend() && decl->isEvent;
			if (event) entry.events.append(id);
			if (winner) {
				segments.back().declaration = &*decl;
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
		if (job.declaration) job.returns = summarizeReturns(input, *job.declaration, data, segment);
		FunctionFacts* fn = id < 0 ? nullptr : &functions[id];
		if (fn && fn->entry && startupRoot(input.variables.functionKey(fn->name), directEntry)) output.startupRoots.append(id);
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
					scanCalls(line, listOps.value(i), names, *fn, input.variables);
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
	for (auto& job : segments) {
		if (!job.declaration) continue;
		const auto& fn = facts.functions.at(job.function);
		job.returns.foldable &= fn.globalEffects.pure() && fn.callDepth.has_value();
		facts.returnSummaries.insert(job.declaration->name, std::move(job.returns));
	}
	mergeGlobalVariables(input.variables, facts);
	QSet<QString> constGlobals;
	for (const auto& decl : input.variables.declarationsRef())
		if (decl.scope == VarScope::Global && decl.isConst) constGlobals.insert(decl.name.toUpper());
	const bool unknownGlobalEffects = std::ranges::any_of(facts.functions,
		[](const FunctionFacts& fn) {
			return fn.globalEffects.unknownStorage || fn.globalEffects.writesReference
				|| (fn.unknownVariableEffects && (!fn.globalEffects.reads.isEmpty() || !fn.globalEffects.writes.isEmpty()));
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
