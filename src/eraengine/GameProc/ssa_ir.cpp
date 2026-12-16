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
#include "ssa_ir.h"

#include "ast/eval/expression_evaluator.h"
#include "ast/model/string_compare.h"

#include "jump_markings.h"
#include "program_analysis.h"
#include <QtConcurrent/QtConcurrentMap>
#include "position_state.h"
#include "script_data.h"

#include <QVarLengthArray>
#include <QtNumeric>
#include <algorithm>
#include <QThreadPool>
#include <limits>
#include <utility>

namespace execution {
namespace {
using Op = RunnerInstruction;

const LiteralNode* literal(const ExpressionNode* expr) {
	return expr && !expr->markupTemplate && !expr->constantIndex.isInvalid() && expr->kind() == NodeKind::Literal
		? static_cast<const LiteralNode*>(expr) : nullptr;
}

const ExpressionNode* firstOperand(const LogicalLine& line);
std::optional<bool> literalCase(const LiteralNode* selector, const LogicalLine& arm);

// Only skip whole CASE arms whose probes are known to be effect-free. Keep
// the first unknown arm (including any earlier clauses within it) in order.
template<class Key, class ReadKey>
auto literalCasePrefix(const ScriptData& script, const SourceTable& source,
					   std::span<const Arm> arms, ReadKey readKey) {
	QList<std::pair<Key, NodeId>> keys;
	int count = 0;
	for (const auto& arm : arms) {
		const auto& line = script.sourceLineAt(source.rowOf(arm.predicate.index()));
		if (!line.caseCacheReady || line.caseCache.isEmpty() || line.isError || !line.argument.typeOk) break;
		const auto start = keys.size();
		for (const auto& clause : line.caseCache) {
			const auto key = clause.kind == CaseClause::Kind::Equal ? readKey(clause) : std::nullopt;
			if (!key) break;
			keys.append({*key, arm.target});
		}
		if (keys.size() - start != line.caseCache.size()) {
			keys.resize(start);
			break;
		}
		++count;
	}
	return std::pair{std::move(keys), count};
}

Test specializeTest(const LogicalLine& line, bool specialize) {
	const auto* expr = line.condition.data();
	if (!specialize || !line.conditionValidated || !expr || expr->markupTemplate
		|| expr->kind() != NodeKind::Literal || line.isError || !line.argument.typeOk)
		return Test::Evaluate;
	const auto& value = static_cast<const LiteralNode&>(*expr);
	if (!value.isInteger()) return Test::Evaluate;
	return value.intValue() == 0 ? Test::Never : Test::Always;
}
} // namespace

SsaIr SsaIr::lowerLine(LogicalLine line, SourceTable& source, bool specialize) {
	ScriptData table;
	table.sourceBegin = 0;
	table.lines.append(std::move(line));
	table.keepSourceIndex();
	return lower(table, source, specialize, 0, 1, false);
}

SsaIr SsaIr::lower(const ScriptData& script, SourceTable& source, bool specialize, int begin, int end, bool cacheSegments) {
	if (end < 0) end = script.sourceEnd();
	Q_ASSERT(begin >= script.sourceBegin && begin <= end && end <= script.sourceEnd());
	SsaIr ir;
	ir.m_ignoreFunctionCase = script.ignoreFunctionCase;
	ir.m_ignoreGotoCase = script.ignoreGotoCase;
	// 一行一个节点：降级期行号只是「构造节点的顺序」，节点一旦建成，
	// 地址就是 NodeId，控制流只走 Exit/fallthrough 里的显式边。
	// 源位置写进 IR 之外的 source 表；IR 自己不保存行号。
	source.start(begin);
	ir.m_nodes.resize(end - begin);
	for (int pc = begin; pc < end; ++pc) {
		source.append(script.sourceLineAt(pc).position);
	}
	// 结构收尾行之后可以恰好是段出口。只有这个边界对应 exitNode，其他越界目标仍然无效。
	const auto at = [&](int row) {
		return row == source.endRow() ? ir.exitNode() : NodeId(source.nodeAtRow(row));
	};
	const auto after = [&](int row) {
		return row == source.endRow() - 1 ? ir.exitNode() : NodeId(source.nodeAfterRow(row));
	};
	for (int pc = begin; pc < end; ++pc) {
		const auto& line = script.sourceLineAt(pc);
		if (!line.isInstruction()) continue;
		Exit& exit = ir.m_nodes[pc - begin].exit;
		const auto op = line.runnerInstruction;
		if (line.instructionToken.prefix == InstructionPrefix::TryCatch) {
			const int handler = jumpmark::catchTarget(&script, pc);
			if (handler >= 0) exit.missingTarget = after(handler);
		}
		const auto addArm = [&](NodeId from, NodeId target) {
			ir.m_arms.append(Arm{from, target});
			++exit.armsCount;
		};
		exit.armsBegin = ir.m_arms.size();
		switch (op) {
		case Op::If:
		case Op::SelectCase: {
			exit.target = at(line.jumpTo);
			if (op == Op::If) exit.test = specializeTest(line, specialize);
			if (exit.test == Test::Always) break;
			const auto branches = jumpmark::ifBranches(&script, pc);
			for (int arm : branches) {
				const auto& predicate = script.sourceLineAt(arm);
				const auto test = predicate.runnerInstruction == Op::Else
						|| predicate.runnerInstruction == Op::CaseElse
					? Test::Always
					: op == Op::If ? specializeTest(predicate, specialize) : Test::Evaluate;
				// Preserve the order of all runtime predicates. A constant true
				// arm becomes the default edge and makes later arms unreachable.
				if (test == Test::Always) {
					exit.target = after(arm);
					break;
				}
				if (test == Test::Evaluate) addArm(at(arm), after(arm));
			}
			if (!specialize || op != Op::SelectCase || line.jumpTo < 0) break;
			const auto* selector = literal(line.condition ? line.condition.data() : firstOperand(line));
			if (selector && selector->validatedAtLoad() && !line.isError && line.argument.typeOk) {
				NodeId target = exit.target;
				bool known = true;
				for (const auto& arm : ir.arms(exit)) {
					const auto match = literalCase(selector, script.sourceLineAt(source.rowOf(arm.predicate.index())));
					if (!match) {
						known = false;
						break;
					}
					if (*match) {
						target = arm.target;
						break;
					}
				}
				if (known) {
					exit.target = target;
					exit.caseLookup = CaseLookup::Direct;
					ir.m_arms.resize(exit.armsBegin);
					exit.armsCount = 0;
					break;
				}
			}
			const auto arms = ir.arms(exit);
			auto [integers, integerArms] = literalCasePrefix<qint64>(script, source, arms,
				[](const CaseClause& clause) -> std::optional<qint64> {
					const auto* value = literal(clause.astA.data());
					if (value && value->isInteger()) return value->intValue();
					return std::nullopt;
				});
			// Keep all probes for CFG analysis and for the other selector type.
			const bool fullIntegerTable = integerArms == exit.armsCount;
			if (!integers.isEmpty() && (fullIntegerTable || integers.size() >= 4)) {
				exit.indexedArms = integerArms;
				const auto [first, last] = std::ranges::minmax_element(integers, {}, &IntegerCase::first);
				const quint64 width = quint64(last->first) - quint64(first->first);
				if (width < 64 && width / 2 < quint64(integers.size())) {
					// Walk backwards so the first source occurrence wins.
					DenseCases dense{first->first, QList<NodeId>(qsizetype(width + 1))};
					for (auto it = integers.crbegin(); it != integers.crend(); ++it)
						dense.targets[qsizetype(quint64(it->first) - quint64(dense.first))] = it->second;
					exit.caseLookup = CaseLookup::DenseInteger;
					exit.detail = ir.m_denseCases.size();
					ir.m_denseCases.append(std::move(dense));
				} else {
					std::ranges::stable_sort(integers, {}, &IntegerCase::first);
					const auto duplicates = std::ranges::unique(integers, {}, &IntegerCase::first);
					integers.erase(duplicates.begin(), duplicates.end());
					exit.caseLookup = CaseLookup::Integer;
					exit.detail = ir.m_integerCases.size();
					ir.m_integerCases.append(std::move(integers));
				}
			} else {
				const auto [strings, stringArms] = literalCasePrefix<QString>(script, source, arms,
					[](const CaseClause& clause) -> std::optional<QString> {
						if (clause.isSimpleStr) return clause.strLiteral;
						return std::nullopt;
					});
				if (strings.size() >= 8) {
					QHash<QString, NodeId> targets;
					targets.reserve(strings.size());
					for (auto it = strings.crbegin(); it != strings.crend(); ++it)
						targets.insert(it->first, it->second);
					exit.indexedArms = stringArms;
					exit.caseLookup = CaseLookup::String;
					exit.detail = ir.m_stringCases.size();
					ir.m_stringCases.append(std::move(targets));
				}
			}
			break;
		}
		case Op::SIF:
			exit.test = specializeTest(line, specialize);
			[[fallthrough]];
		case Op::ElseIf: case Op::Else: case Op::Case: case Op::CaseElse:
			if (op == Op::ElseIf) exit.test = specializeTest(line, specialize);
			exit.target = at(line.jumpTo);
			break;
		case Op::Catch: {
			const int close = jumpmark::endCatchTarget(&script, pc);
			if (close >= 0) exit.target = after(close);
			break;
		}
		case Op::WHILE:
			exit.test = specializeTest(line, specialize);
			[[fallthrough]];
		case Op::FOR: case Op::REPEAT: case Op::DO: {
			const int close = jumpmark::loopEndTarget(&script, pc);
			if (close >= 0) {
				exit.secondary = at(close);
				exit.target = after(close);
			} else {
				exit.target = after(pc);
			}
			break;
		}
		case Op::GOTO: case Op::GOTOFORM: case Op::TRYGOTO: case Op::TRYGOTOFORM:
		case Op::TRYCGOTO: case Op::TRYCGOTOFORM:
			if (!specialize || line.staticGotoLine == LogicalLine::kUnboundGoto) {
				exit.gotoUnbound = true;
			} else if (line.staticGotoLine < 0) {
				exit.gotoMissing = true;
			} else if (line.staticGotoLine >= begin && line.staticGotoLine < end) {
				exit.secondary = at(line.staticGotoLine);
			} else {
				// 静态绑定越段 = 目标缺失（运行期按名字重解析）。
				exit.gotoMissing = true;
			}
			break;
		case Op::TRYCALLLIST: case Op::TRYJUMPLIST: case Op::TRYGOTOLIST: case Op::GOTOLIST: {
			const int close = jumpmark::endFuncTarget(&script, pc);
			exit.target = close >= 0 ? after(close) : after(pc);
			for (int entry : jumpmark::funcEntryLines(&script, pc)) addArm(at(entry), NodeId());
			break;
		}
		case Op::PrintData: case Op::StrData:
			exit.target = line.printDataEndLine() >= 0 ? after(line.printDataEndLine()) : after(pc);
			break;
		case Op::RESTART:
			if (line.segmentStart >= 0) exit.target = after(line.segmentStart);
			break;
		default:
			if (!exit.missingTarget.valid()) continue;
			break;
		}
	}
	for (int pc = begin; pc < end; ++pc) {
		const auto& line = script.sourceLineAt(pc);
		if (!line.isLabel()) continue;
		const bool ignoreCase = line.kind == LineKind::FunctionLabel ? script.ignoreFunctionCase : script.ignoreGotoCase;
		const QString key = ignoreCase ? line.labelName.toUpper() : line.labelName;
		if (key.isEmpty()) continue;
		// 段身份 = 该段 @标签的节点地址（文件头段 = -1）。名字只在段内唯一，
		// 于是「同名 @ 的多份声明」「同名 $ 在不同函数里」都靠节点键区分 ——
		// 这里没有任何源行被存下来。
		const int segment = line.segmentStart >= 0 ? at(line.segmentStart).index() : -1;
		ir.m_labelDeclarations.append({line.labelName, at(pc), line.kind == LineKind::FunctionLabel});
		if (line.kind == LineKind::FunctionLabel) {
			if (!ir.m_functionLabels.contains(key)) ir.m_functionLabels.insert(key, at(pc));
			if (!ir.m_segmentEntries.contains(segment)) ir.m_segmentEntries.insert(segment, at(pc));
		} else {
			auto& symbols = ir.m_gotoLabels[segment];
			if (!symbols.contains(key)) symbols.insert(key, at(pc));
		}
	}
	if (!specialize) ir.lowerInstructions(script, source);
	ir.buildControlFlow(script, source, begin, end, cacheSegments);
	ir.buildDominators();
	if (!specialize) ir.buildEffectDataflow();
	return ir;
}

std::optional<NodeId> SsaIr::integerCaseTarget(const Exit& exit, qint64 number) const {
	if (exit.caseLookup == CaseLookup::DenseInteger) {
		const auto& dense = m_denseCases.at(exit.detail);
		const quint64 offset = quint64(number) - quint64(dense.first);
		if (offset < quint64(dense.targets.size())) {
			const auto target = dense.targets.at(qsizetype(offset));
			if (target.valid()) return target;
		}
	} else if (exit.caseLookup == CaseLookup::Integer) {
		const auto& cases = m_integerCases.at(exit.detail);
		const auto match = std::ranges::lower_bound(cases, number, {}, &IntegerCase::first);
		if (match != cases.end() && match->first == number) return match->second;
	} else {
		return std::nullopt;
	}
	if (exit.indexedArms == exit.armsCount) return exit.target;
	return std::nullopt;
}

void SsaIr::lowerInstructions(const ScriptData& script, const SourceTable& source,
							  ExpressionLowering* finalized,
							  const StringAssignments& stringAssignments, const HtmlVariants& htmlVariants) {
	Q_ASSERT(int(m_nodes.size()) == source.size());
	ExpressionLowering defaultLowering;
	auto& lowering = finalized ? *finalized : defaultLowering;
	for (int pc = source.beginRow(); pc < source.endRow(); ++pc) {
		const auto& line = script.sourceLineAt(pc);
		Instruction& slot = m_nodes[pc - source.beginRow()].instruction;
		Q_ASSERT(slot.kind == LineKind::Null && slot.raw.isEmpty());
		// 空行/注释行（LineKind::Null）运行期只需要「这不是命令文」这一事实：
		// executeLine 走 kind 分支直接推进，不需要原文、操作数与作用域文本。
		// 以前这些行也复制 6 个 QString，等于把整个源文件的文本永久留在 IR 里，
		// 「装载收尾释放 AST」并没有真的把文本放掉（注释占 ERB 行数的三到四成）。
		if (line.kind == LineKind::Null && !line.isError) {
			slot = Instruction::lowerShell(line);
			slot.segmentLabel = line.segmentStart >= 0 ? NodeId(source.nodeAtRow(line.segmentStart)) : NodeId();
			continue;
		}
		const auto edit = stringAssignments.constFind(pc);
		slot = Instruction::lower(line, lowering,
			edit == stringAssignments.cend() ? nullptr : &edit.value(), htmlVariants.value(pc));
		// 段身份是节点地址：行 -> 节点只在这里、经 SourceTable 发生一次。
		slot.segmentLabel = line.segmentStart >= 0 ? NodeId(source.nodeAtRow(line.segmentStart)) : NodeId();
		// DATA 组成员是源行索引；在降级期改写成节点下标，运行期不再按行取指令。
		slot.rebindPrintDataGroups([&source](int row) { return source.nodeAtRow(row); });
	}
	// 段身份齐了：建 this 的继承表（每段一份，段内节点共享）。
	buildThisScopes();
	// The normal load path builds CFG/dominators before lowering instructions.
	// The direct lower(false) path completes those structures in lower().
	if (m_dom.built()) buildEffectDataflow();
}

// ---------------------------------------------------------------------------
// this（执行接收者）
// ---------------------------------------------------------------------------
void SsaIr::buildThisScopes()
{
	m_thisScopes = QList<ThisScope>{ThisScope{}};
	m_thisOfSegment.clear();
	for (int index = 0; index < m_nodes.size(); ++index) {
		SsaNode& node = m_nodes[index];
		const NodeId segment = node.instruction.segmentLabel;
		if (!segment.valid() || segment.index() >= m_nodes.size()) {
			node.thisId = 0;   // 文件头段 / 还没填段身份：没有私有 this
			continue;
		}
		const auto known = m_thisOfSegment.constFind(segment.index());
		if (known != m_thisOfSegment.cend()) {
			node.thisId = known.value();   // 继承：段内所有节点共享段首那一份
			continue;
		}
		const auto& label = m_nodes.at(segment.index()).instruction;
		// scope 用装载期已经定型的那个 id；AST 直构路径（不经 loadScript）没填
		// scopeId，就按段身份文本补一次 —— 两条路径得到同一个 id。
		eravar::ScopeId scope = label.scopeId;
		if (scope == eravar::kGlobalScope && !label.scopeKey.isEmpty())
			scope = eravar::internName(label.scopeKey);
		const int id = int(m_thisScopes.size());
		m_thisScopes.append(ThisScope{scope, segment, 0, 1});
		m_thisOfSegment.insert(segment.index(), id);
		node.thisId = id;
	}

	// 原语的 this：复合 token 展开出来的序列整段登记一次，并把每条原语的
	// self 改写成这张表的下标 —— 之后任何一条原语都知道「我在操作谁」。
	m_primitiveGroups.clear();
	m_primitiveThisByNode.clear();
	for (int index = 0; index < m_nodes.size(); ++index) {
		auto& node = m_nodes[index];
		auto& primitives = node.instruction.primitives;
		if (primitives.isEmpty()) continue;
		const int id = int(m_primitiveGroups.size());
		m_primitiveGroups.append(PrimitiveThis{NodeId(index), node.thisId, 0, qint32(primitives.size())});
		m_primitiveThisByNode.insert(index, id);
		for (auto& primitive : primitives) primitive.self.index = quint32(id);
	}
}

const SsaIr::ThisScope& SsaIr::thisScope(int id) const
{
	static const ThisScope kGlobal;
	return id >= 0 && id < m_thisScopes.size() ? m_thisScopes.at(id) : kGlobal;
}

namespace {

// Specialize integer arithmetic and selection. Other operations execute
// through the same value IR used by ordinary instructions.
bool executableBinary(const execution::Expr& node) {
	if (node.markupTemplate || !node.isInteger() || node.kind() != NodeKind::BinaryOp) return false;
	const auto& binary = static_cast<const execution::Binary&>(node);
	return binary.left()->isInteger() && binary.right()->isInteger();
}

bool executableSelect(const execution::Expr& node) {
	if (node.markupTemplate || !node.isInteger() || node.kind() != NodeKind::If) return false;
	const auto& branch = static_cast<const execution::Select&>(node);
	return branch.condition() && branch.condition()->isInteger()
		&& branch.thenExpr() && branch.thenExpr()->isInteger()
		&& branch.elseExpr() && branch.elseExpr()->isInteger();
}

std::optional<QString> stableElementKey(const execution::Variable& variable) {
	if (variable.indices().isEmpty()) return {};
	QString key = variable.name().toUpper();
	for (const auto& index : variable.indices()) {
		if (!index || index->kind() != NodeKind::Literal || !index->isInteger()) return {};
		key += u':';
		key += QString::number(static_cast<const execution::Literal&>(*index).intValue());
	}
	return key;
}

const Literal* irInteger(const ExprPtr& expr) {
	return expr && expr->isInteger() && !expr->markupTemplate && !expr->constantIndex.isInvalid()
		&& expr->kind() == NodeKind::Literal
		? static_cast<const Literal*>(expr.data()) : nullptr;
}

// Share the diagnostic-free integer cases between load-time folding and worker evaluation.
std::optional<qint64> quietIntBinary(TokenType token, qint64 left, qint64 right) {
	qint64 value;
	switch (token) {
	case TokenType::PLUS:
		if (qAddOverflow(left, right, &value)) return {};
		return value;
	case TokenType::MINUS:
		if (qSubOverflow(left, right, &value)) return {};
		return value;
	case TokenType::MULTIPLY:
		if (qMulOverflow(left, right, &value)) return {};
		return value;
	case TokenType::DIVIDE:
		if (left == std::numeric_limits<qint64>::min() && right == -1) return {};
		[[fallthrough]];
	case TokenType::MODULO:
		if (right == 0) return {};
		break;
	default:
		break;
	}
	return ExpressionEvaluator::intBinaryValue(token, left, right);
}

bool executable(const Instruction& line) {
	return line.isInstruction() && !line.isError && line.argument.typeOk && !line.skipDebugExecution;
}

ExprPtr assignmentValue(const Instruction& line) {
	if (line.assignOperator != u"=" || !line.is("=") || line.arguments.size() != 2
		|| line.assignmentValues.size() > 1) return {};
	const auto& lhs = line.arguments.at(0).value;
	if (!lhs || !lhs->isInteger()) return {};
	return line.assignmentValues.isEmpty() ? line.arguments.at(1).value : line.assignmentValues.first();
}

bool sameIntegerDestination(const ExprPtr& a, const ExprPtr& b) {
	if (!a || !b || a->kind() != NodeKind::Variable || b->kind() != NodeKind::Variable
		|| a->markupTemplate || b->markupTemplate) return false;
	const auto& lhs = static_cast<const Variable&>(*a);
	const auto& rhs = static_cast<const Variable&>(*b);
	using Kind = Variable::AccessKind;
	switch (lhs.accessKind) {
	case Kind::LocalSlot: case Kind::ArgSlot: case Kind::GlobalInt1:
		break;
	default:
		return false;
	}
	if (lhs.readOnly || rhs.readOnly || lhs.accessKind != rhs.accessKind
		|| lhs.accessKey != rhs.accessKey || lhs.name() != rhs.name()
		|| lhs.dimension != rhs.dimension || lhs.indices().size() != rhs.indices().size()
		|| lhs.indices().size() > 1 || lhs.constantIndex.isInvalid() || rhs.constantIndex.isInvalid()) return false;
	if (lhs.indices().isEmpty()) return true;
	const auto* l = irInteger(lhs.indices().first());
	const auto* r = irInteger(rhs.indices().first());
	return l && r && l->intValue() == r->intValue()
		&& l->intValue() >= 0 && l->intValue() < std::numeric_limits<int>::max();
}

// Keep the canonical rows and CFG for diagnostics, labels and incremental
// reload. Only the executable IF gains a shortcut to the common continuation.
std::optional<IfConversion> convertIf(const ScriptData& script, const SsaIr& ir, const SourceTable& source,
									  NodeId node) {
	const auto& head = *ir.instructionAt(node);
	// 降级期：这里读的是源 AST 的结构（IF/ELSE/ENDIF 的配对行），
	// 产出的 IfConversion 只含 NodeId。行 -> 节点只查源位置表。
	const auto at = [&source](int row) { return NodeId(source.nodeAtRow(row)); };
	const auto after = [&source](int row) { return NodeId(source.nodeAfterRow(row)); };
	const int pc = source.rowOf(node.index());
	const int close = script.sourceLineAt(pc).jumpTo;
	if (!head.conditionValidated || !head.condition || close <= pc + 1) return {};
	// ENDIF may be the final source row. In that case its continuation is the
	// end of the segment, which has no NodeId. Keep the ordinary CFG path so
	// execution can finish at ENDIF instead of creating an invalid shortcut.
	const NodeId continuation = at(close);
	if (!continuation.valid()) return {};
	const auto* tail = ir.instructionAt(NodeId(source.nodeBeforeRow(close)));
	if (!tail) return {};
	const auto& end = *tail;
	if (!executable(end) || end.runnerInstruction != Op::EndIf || end.scopeId != head.scopeId) return {};
	const auto arms = jumpmark::ifBranches(&script, pc);
	if (arms.isEmpty() && close == pc + 2) return IfConversion{at(close)};
	if (arms.size() != 1) return {};
	const int middle = arms.front();
	// Either IF / ELSE / ENDIF, or exactly one assignment in each arm.
	const bool empty = middle == pc + 1 && close == pc + 3;
	if (!empty && !(middle == pc + 2 && close == pc + 5)) return {};
	const auto& otherwise = *ir.instructionAt(at(middle));
	if (!executable(otherwise) || otherwise.runnerInstruction != Op::Else || otherwise.scopeId != head.scopeId)
		return {};
	if (empty) return IfConversion{at(close)};

	const auto& yes = *ir.instructionAt(after(pc));
	const auto& no = *ir.instructionAt(after(middle));
	if (yes.elidedLocalStore || no.elidedLocalStore || !executable(yes) || !executable(no) || yes.scopeId != head.scopeId || no.scopeId != head.scopeId
		|| yes.runnerInstruction != Op::Other || no.runnerInstruction != Op::Other) return {};
	const auto yesValue = assignmentValue(yes), noValue = assignmentValue(no);
	const auto* l = irInteger(yesValue);
	const auto* r = irInteger(noValue);
	if (!l || !r || !sameIntegerDestination(yes.arguments.first().value, no.arguments.first().value)) return {};
	return IfConversion{at(close), {after(middle), after(pc)}, {r->intValue(), l->intValue()}};
}

ExprPtr executableRoot(const Instruction& line) {
	switch (line.runnerInstruction) {
	case Op::If: case Op::ElseIf: case Op::SelectCase: case Op::SIF:
	case Op::WHILE: case Op::LOOP:
		return line.conditionValidated ? line.condition : ExprPtr{};
	default:
		break;
	}
	return assignmentValue(line);
}

} // namespace

std::optional<qint64> SsaIr::foldInteger(TokenType token, qint64 left, qint64 right) {
	return quietIntBinary(token, left, right);
}

void SsaIr::lowerExecutableValues(const ScriptData& script, const SourceTable& source,
		const Rewrites& rewrites, const QHash<QString, qint64>& stableGlobals) {
	m_stableGlobals = &stableGlobals;
	// Mark stores before IF conversion examines the following arms.
	if (!rewrites.isEmpty()) {
		for (int i = 0; i < m_nodes.size(); ++i) {
			const auto it = rewrites.constFind(source.rowOf(i));
			if (it == rewrites.cend()) continue;
			auto& node = m_nodes[i];
			switch (it->kind) {
			case Rewrite::Elide: node.instruction.elidedLocalStore = true; break;
			case Rewrite::Branch: node.exit.test = it->value ? Test::Always : Test::Never; break;
			case Rewrite::Expression: break;
			case Rewrite::Integer:
				node.instruction.assignmentValues = {QSharedPointer<Literal>::create(it->value)};
				break;
			}
		}
	}
	Q_ASSERT(m_expressions.size() == 0 && m_ifConversions.isEmpty());
	int countedBudget = 512 * 1024; // maximum evaluated program nodes per IR
	NodeId guiLaunch;
	for (int index = 0; index < m_nodes.size(); ++index) {
		const NodeId node(index);
		const auto& line = m_nodes.at(index).instruction;
		if (!executable(line) || line.elidedLocalStore) continue;
		Exit& exit = m_nodes[index].exit;
		if (line.command == BareCommand::FormAssign && line.arguments.size() == 2
			&& line.assignmentValues.size() <= 1 && !(line.details && line.details->stringAssignment)) {
			const auto& rhs = line.assignmentValues.isEmpty() ? line.arguments.at(1).value : line.assignmentValues.first();
			const auto* concat = rhs && rhs->validatedAtLoad() ? stringConcat(*rhs) : nullptr;
			if (concat && (stringConcat(*concat->left()) || stringConcat(*concat->right()))) {
				QList<ExprPtr> leaves;
				const auto collect = [&](auto&& self, const ExprPtr& expr) -> void {
					if (const auto* bin = stringConcat(*expr)) {
						self(self, bin->left());
						self(self, bin->right());
					} else leaves.append(expr);
				};
				collect(collect, rhs);
				Values::Value op{Values::Op::StringConcat, OperandType::Str, TokenType::PLUS, index};
				op.literal = int(m_stringConcats.size());
				m_stringConcats.append(std::move(leaves));
				exit.expression = m_expressions.add(op);
			}
			continue;
		}
		if (line.runnerInstruction == Op::FOR && countedBudget > 0) lowerCounted(node, countedBudget);
		if (exit.caseLookup == CaseLookup::Direct) continue;
		if (line.runnerInstruction == Op::If && exit.test == Test::Evaluate) {
			if (const auto conversion = convertIf(script, *this, source, node)) {
				exit.detail = int(m_ifConversions.size());
				m_ifConversions.append(*conversion);
			}
		}
		if (hasGuiEffect(line.guiEffect, GuiEffect::Mutation)) guiLaunch = lowerGuiToken(node, guiLaunch);
		const auto root = executableRoot(line);
		if (!root) continue;
		const bool branch = exit.test == Test::Evaluate && (line.runnerInstruction == Op::If
			|| line.runnerInstruction == Op::SIF || line.runnerInstruction == Op::WHILE);
		if (branch && irInteger(root)) {
			exit.test = irInteger(root)->intValue() ? Test::Always : Test::Never;
			continue;
		}
		if (!executableBinary(*root) && !executableSelect(*root)) continue;
		exit.expression = lowerExpression(node, root);
		if (branch && m_expressions.value(exit.expression).op == Values::Op::Literal) {
			exit.test = m_expressions.literal(exit.expression).toLongLong() ? Test::Always : Test::Never;
			m_expressions.m_values.removeLast();
			m_expressions.m_literals.removeLast();
			exit.expression = -1;
			continue;
		}
		if (!countedValues(node) && (branch || (line.runnerInstruction == Op::LOOP && exit.test == Test::Evaluate)))
			lowerLookahead(node, root,
				line.conditionNeedsScope ? line.scopeId : eravar::kGlobalScope, LookaheadKind::Condition);
		else if (line.runnerInstruction == Op::Other && line.command == BareCommand::Assign
			&& !countedValues(node) && assignmentValue(line))
			lowerLookahead(node, root, line.scopeId, LookaheadKind::Assignment);
	}
}

SsaIr::Values::Id SsaIr::lowerExpression(NodeId at, const ExprPtr& expression) {
	using Op = Values::Op;
	const auto& node = *expression;
	const auto emitInteger = [&](qint64 number) {
		return m_expressions.addLiteral(at.index(), OperandType::Int, QVariant::fromValue(number));
	};
	const auto integer = [&](Values::Id id) -> std::optional<qint64> {
		if (m_expressions.value(id).op != Op::Literal) return {};
		return m_expressions.literal(id).toLongLong();
	};
	// Just-lowered literals have no operands or users. Replace them at the
	// tail when folding so the executable graph doesn't retain dead values.
	const auto popInteger = [&](Values::Id id) {
		Q_ASSERT(id == m_expressions.size() - 1 && m_expressions.value(id).op == Op::Literal);
		Q_ASSERT(m_expressions.value(id).literal == m_expressions.m_literals.size() - 1);
		Q_UNUSED(id);
		m_expressions.m_values.removeLast();
		m_expressions.m_literals.removeLast();
	};
	if (const auto* constant = irInteger(expression)) return emitInteger(constant->intValue());
	if (m_stableGlobals && node.kind() == NodeKind::Variable && node.isInteger()) {
		const auto& variable = static_cast<const execution::Variable&>(node);
		if (!variable.accessKey.isPrivate()) {
			const auto key = stableElementKey(variable);
			const auto found = m_stableGlobals->constFind(key ? *key : variable.name().toUpper());
			if (found != m_stableGlobals->cend()) return emitInteger(*found);
		}
	}
	if (executableBinary(node)) {
		const auto& binary = static_cast<const execution::Binary&>(node);
		const auto token = binary.op().type();
		const auto left = lowerExpression(at, binary.left());
		const auto lhs = integer(left);
		if (lhs) {
			if (const auto folded = ExpressionEvaluator::shortCircuitInt(token, *lhs)) {
				++m_eliminatedOperations;
				popInteger(left);
				return emitInteger(*folded);
			}
		}
		const auto right = lowerExpression(at, binary.right());
		if (const auto rhs = integer(right)) {
			if (lhs) {
				if (const auto folded = quietIntBinary(token, *lhs, *rhs)) {
					++m_eliminatedOperations;
					popInteger(right);
					popInteger(left);
					return emitInteger(*folded);
				}
			}
			// Only forward computed integers. RuntimeValue may still need conversion.
			if (!lhs && m_expressions.value(left).op != Op::RuntimeValue
				&& ((*rhs == 0 && (token == TokenType::PLUS || token == TokenType::MINUS))
					|| (*rhs == 1 && (token == TokenType::MULTIPLY || token == TokenType::DIVIDE)))) {
				popInteger(right);
				++m_eliminatedOperations;
				return left;
			}
			if (token == TokenType::BIT_AND) {
				popInteger(right);
				Values::Value value{Op::BitAndImmediate, OperandType::Int, TokenType::BIT_AND, at.index()};
				value.literal = int(m_expressions.m_literals.size());
				m_expressions.m_literals.append(QVariant::fromValue(*rhs));
				return m_expressions.add(value, {&left, 1});
			}
		}
		const Values::Id inputs[]{left, right};
		return m_expressions.add({Op::Binary, OperandType::Int, token, at.index()}, inputs);
	}
	if (executableSelect(node)) {
		const auto& branch = static_cast<const execution::Select&>(node);
		const auto condition = lowerExpression(at, branch.condition());
		if (const auto test = integer(condition)) {
			popInteger(condition);
			return lowerExpression(at, *test != 0 ? branch.thenExpr() : branch.elseExpr());
		}
		const auto* yes = irInteger(branch.thenExpr());
		const auto* no = irInteger(branch.elseExpr());
		if (yes && no) {
			Values::Value select{Op::SelectInteger, OperandType::Int, TokenType::UNKNOWN, at.index()};
			select.literal = int(m_integerChoices.size());
			m_integerChoices.append({no->intValue(), yes->intValue()});
			return m_expressions.add(select, {&condition, 1});
		}
		const Values::Id inputs[]{condition, lowerExpression(at, branch.thenExpr()),
								  lowerExpression(at, branch.elseExpr())};
		return m_expressions.add({Op::Select, OperandType::Int, TokenType::UNKNOWN, at.index()}, inputs);
	}
	Values::Value value{Op::RuntimeValue, node.valueType(), TokenType::UNKNOWN, at.index()};
	value.literal = int(m_runtimeValues.size());
	m_runtimeValues.append(expression);
	return m_expressions.add(value);
}

NodeId SsaIr::lowerGuiToken(NodeId node, NodeId priorLaunch) {
	const auto& line = m_nodes.at(node.index()).instruction;
	using Source = PrintPlan::Source;
	if (!line.print.operandsValidated || line.print.output == PrintPlan::Output::None
		|| (line.print.source != Source::Value && line.print.source != Source::Values)
		|| line.arguments.size() != 1) return {};
	const auto& root = line.arguments.first().value;
	return root && root->isInteger()
		? lowerLookahead(node, root, line.scopeId, LookaheadKind::Print, priorLaunch) : NodeId{};
}

namespace {
// Worker opcodes are defined only for reviewed core functions. The spec identity
// check also excludes registry entries that happen to have a familiar spelling.
bool pureIntegerCall(const Call& call) {
	const int core = builtinFunctionIndex(call.lookupName());
	if (call.isUserFunction() || core < 0 || call.builtinSpec() != &kBuiltinFunctions[core]
		|| !call.arityError().isEmpty()) return false;
	const auto count = call.arguments().size();
	switch (call.builtinOp()) {
	case BuiltinOp::Sign: return count == 1;
	case BuiltinOp::Min: case BuiltinOp::Max: return count > 0;
	case BuiltinOp::Limit: case BuiltinOp::InRange: return count == 3;
	default: return false;
	}
}
}

static std::optional<SsaIr::Program> compileInteger(const ExprPtr& root, eravar::ScopeId scope, int minOps) {
	using Program = SsaIr::Program;
	using ValueOp = SsaIr::Values::Op;
	using Access = Variable::AccessKind;
	Program program;
	program.scope = scope;
	int operations = 0;
	const auto lower = [&](auto&& self, const ExprPtr& expr, int depth) -> int {
		if (depth > 128 || program.nodes.size() >= 1024 || !expr || !expr->isInteger()
			|| expr->markupTemplate || expr->constantIndex.isInvalid()) return -1;
		Program::Node value;
		if (const auto* literal = irInteger(expr)) {
			value.value = literal->intValue();
		} else if (expr->kind() == NodeKind::Variable) {
			const auto& var = static_cast<const Variable&>(*expr);
			const auto dimensions = var.indices().size();
			if (var.readOnly || var.characterData || !var.binding) return -1;
			switch (var.accessKind) {
			case Access::System:
				if (var.dimension != 1 || !var.fixedOffset) return -1;
				[[fallthrough]];
			case Access::GlobalInt1: case Access::LocalSlot: case Access::ArgSlot:
				if (dimensions > 1) return -1;
				break;
			case Access::GlobalInt2: case Access::GlobalInt3:
				if (dimensions != (var.accessKind == Access::GlobalInt2 ? 2 : 3)) return -1;
				break;
			default:
				return -1;
			}
			const auto same = [&](const Program::Read& read) {
				const auto& cell = static_cast<const Variable&>(*read.variable);
				return cell.binding == var.binding && cell.name() == var.name()
					&& (var.fixedOffset ? cell.fixedOffset == var.fixedOffset
						: cell.indices() == var.indices());
			};
			const auto it = std::ranges::find_if(std::as_const(program.reads), same);
			value.op = ValueOp::RuntimeValue;
			value.value = it - program.reads.cbegin();
			if (it == program.reads.cend()) {
				Program::Read read{expr};
				if (!var.fixedOffset) {
					if (var.fixedIndices || dimensions == 0) return -1;
					const int operandOperations = operations;
					for (qsizetype i = 0; i < dimensions; ++i) {
						const int index = self(self, var.indices().at(i), depth + 1);
						if (index < 0) return -1;
						read.indices[size_t(i)] = index;
					}
					operations = operandOperations; // index evaluation is part of the snapshot
				}
				if (program.reads.size() >= Program::maxReads) return -1;
				value.value = program.reads.size();
				program.reads.append(std::move(read));
			}
		} else if (executableBinary(*expr)) {
			const auto& binary = static_cast<const Binary&>(*expr);
			value.token = binary.op().type();
			if (const auto* left = irInteger(binary.left())) {
				if (const auto result = ExpressionEvaluator::shortCircuitInt(value.token, left->intValue())) {
					program.nodes.append({ValueOp::Literal, TokenType::UNKNOWN, -1, -1, *result});
					return int(program.nodes.size() - 1);
				}
			}
			value.op = ValueOp::Binary;
			value.left = self(self, binary.left(), depth + 1);
			if (value.left < 0) return -1;
			value.right = self(self, binary.right(), depth + 1);
			if (value.right < 0) return -1;
			++operations;
		} else if (executableSelect(*expr)) {
			const auto& select = static_cast<const Select&>(*expr);
			if (const auto* test = irInteger(select.condition()))
				return self(self, test->intValue() ? select.thenExpr() : select.elseExpr(), depth + 1);
			value.op = ValueOp::Select;
			value.left = self(self, select.condition(), depth + 1);
			value.right = self(self, select.thenExpr(), depth + 1);
			value.value = self(self, select.elseExpr(), depth + 1);
			if (value.left < 0 || value.right < 0 || value.value < 0) return -1;
			++operations;
		} else if (expr->kind() == NodeKind::Function) {
			const auto& call = static_cast<const Call&>(*expr);
			if (!pureIntegerCall(call) || call.arguments().size() > 32) return -1;
			QVarLengthArray<int, 4> arguments;
			for (int i = 0; i < call.arguments().size(); ++i) {
				if (call.isArgOmitted(i) || call.isReferenceArgument(i)) return -1;
				const int id = self(self, call.arguments().at(i), depth + 1);
				if (id < 0) return -1;
				arguments.append(id);
			}
			value = {ValueOp::PureCall, TokenType::UNKNOWN, int(program.callArguments.size()),
				int(arguments.size()), qint64(call.builtinOp())};
			for (int id : arguments) program.callArguments.append(id);
			operations += int(arguments.size());
		} else {
			return -1;
		}
		program.nodes.append(value);
		return int(program.nodes.size() - 1);
	};
	program.root = lower(lower, root, 0);
	if (program.root < 0 || operations < minOps || program.reads.isEmpty()) return {};
	return program;
}

std::optional<qint64> SsaIr::CountedValues::lookup(qint64 current, std::optional<qint64> input) const {
	if ((step > 0 && current < start) || (step < 0 && current > start)) return {};
	const quint64 delta = step > 0 ? quint64(current) - quint64(start) : quint64(start) - quint64(current);
	const quint64 stride = step > 0 ? quint64(step) : 0 - quint64(step);
	if (!stride || delta % stride || delta / stride >= quint64(values.size())) return {};
	const auto lane = qsizetype(delta / stride);
	if (!active.isEmpty() && !active.at(lane)) return {};
	if (phiInput && (!input || *input != expected.at(lane))) return {};
	return values.at(lane);
}

void SsaIr::lowerCounted(NodeId header, int& budget) {
	const auto& line = *instructionAt(header);
	const auto latch = exit(header).secondary;
	if (!instructionAt(latch) || instructionAt(latch)->runnerInstruction != Op::NEXT) return;
	const bool typed = line.argument.kind == ArgKind::ForNext && line.argument.params.size() >= 3;
	QList<ExprPtr> args;
	for (const auto& arg : typed ? line.argument.params : line.arguments)
		if (typed || arg.raw != u",") args.append(arg.value);
	if (args.size() < 3 || args.size() > 4) return;
	const auto* first = irInteger(args.at(1));
	const auto* end = irInteger(args.at(2));
	const auto* stride = args.size() == 4 ? irInteger(args.at(3)) : nullptr;
	if (!first || !end || (args.size() == 4 && !stride)) return;
	const qint64 start = first->intValue(), step = stride ? stride->intValue() : 1;
	const auto trips = astanalysis::countedIterations(start, end->intValue(), step);
	if (trips < 64 || trips > 8192) return;
	const int count = int(trips);
	// Tables are keyed by PC and the actual counter, never by the predicted path.
	// Track the canonical IF / store / ELSE / store / ENDIF shape only.
	struct Stage {
		int pc;
		Program program;
		CountedValues table;
		int predicate = -1, source = -1, alternate = -1;
		int inputSlot = 0;
		bool whenTrue = false;
		qint64* output = nullptr;
		quint8* valid = nullptr;
		qint64* expected = nullptr;
	};
	QList<Stage> stages;
	const int initialBudget = budget;
	int diamond = -1;
	int predicate = -1;
	for (int i = header.index() + 1; i < latch.index() && budget >= count; ++i) {
		const auto& body = *instructionAt(NodeId(i));
		if (body.segmentLabel != line.segmentLabel || body.scopeId != line.scopeId) break;
		ExprPtr root;
		switch (body.runnerInstruction) {
		case Op::If: case Op::ElseIf: case Op::SIF:
			if (exit(NodeId(i)).test != Test::Evaluate) continue;
			root = executableRoot(body);
			break;
		case Op::Else: case Op::EndIf: case Op::BREAK: case Op::CONTINUE:
			continue;
		case Op::Other:
			if (body.elidedLocalStore || body.command != BareCommand::Assign) continue;
			root = assignmentValue(body);
			break;
		default:
			i = latch.index();
			continue;
		}
		if (!root) continue;
		auto program = compileInteger(root, body.scopeId, 1);
		if (!program || program->reads.size() > 2 || program->nodes.size() > budget / count) continue;
		// Preserve operand order. A second read must pair the counter with one guarded SSA input.
		const bool pair = program->reads.size() == 2;
		const bool firstCounter = sameIntegerDestination(args.first(), program->reads.first().variable);
		if (pair && firstCounter == sameIntegerDestination(args.first(), program->reads.at(1).variable)) continue;
		const int inputSlot = pair && firstCounter ? 1 : 0;
		const auto read = program->reads.at(inputSlot).variable;
		Stage stage{i, std::move(*program), {read, start, step, {}, {}, {}, {}}};
		auto& table = stage.table;
		if (pair || !firstCounter) {
			stage.inputSlot = inputSlot;
			if (body.command != BareCommand::Assign || stages.isEmpty()) continue;
			const int last = int(stages.size()) - 1;
			const auto definesRead = [&](int index) {
				const auto& ins = *instructionAt(NodeId(stages.at(index).pc));
				return ins.command == BareCommand::Assign && sameIntegerDestination(read, ins.arguments.first().value);
			};
			if (diamond >= 0 && i == diamond + 5 && last == predicate + 2
				&& stages.at(last - 1).pc == diamond + 1 && stages.at(last).pc == diamond + 3
				&& definesRead(last - 1) && definesRead(last)) {
				stage.predicate = predicate;
				stage.source = last - 1;
				stage.alternate = last;
			} else if (stages.at(last).pc == i - 1 && definesRead(last)) {
				stage.source = last;
			} else continue;
			table.counter = stages.at(stage.source).table.counter;
			table.phiInput = read;
			table.expected.resize(count);
		} else if (diamond >= 0 && (i == diamond + 1 || i == diamond + 3)) {
			stage.predicate = predicate;
			stage.whenTrue = i == diamond + 1;
		}
		budget -= count * int(stage.program.nodes.size());
		if (body.runnerInstruction == Op::If && i + 4 < latch.index()
			&& instructionAt(NodeId(i + 1))->command == BareCommand::Assign
			&& instructionAt(NodeId(i + 2))->runnerInstruction == Op::Else
			&& instructionAt(NodeId(i + 3))->command == BareCommand::Assign
			&& instructionAt(NodeId(i + 4))->runnerInstruction == Op::EndIf) {
			diamond = i;
			predicate = int(stages.size());
		}
		stages.append(std::move(stage));
	}
	if (stages.isEmpty()) return;
	// Allocate before dispatch. Each worker owns a disjoint range in every stage.
	for (auto& stage : stages) {
		stage.table.values.resize(count);
		stage.table.active.fill(0, count);
		stage.output = stage.table.values.data();
		stage.valid = stage.table.active.data();
		if (stage.source >= 0) stage.expected = stage.table.expected.data();
	}
	const auto fill = [&](int begin) {
		for (const auto& stage : std::as_const(stages)) {
			for (int n = begin; n < std::min(begin + 128, count); ++n) {
				int source = stage.source;
				if (stage.predicate >= 0) {
					const auto& test = stages.at(stage.predicate);
					if (!test.valid[n]) continue;
					const bool taken = test.output[n] != 0;
					if (source >= 0) source = taken ? source : stage.alternate;
					else if (taken != stage.whenTrue) continue;
				}
				const qint64 counter = qint64(quint64(start) + quint64(n) * quint64(step));
				qint64 inputs[]{counter, counter};
				if (source >= 0) {
					const auto& producer = stages.at(source);
					if (!producer.valid[n]) continue;
					inputs[stage.inputSlot] = stage.expected[n] = producer.output[n];
				}
				if (const auto result = stage.program.evaluate({inputs, size_t(stage.program.reads.size())})) {
					stage.output[n] = *result;
					stage.valid[n] = 1;
				}
			}
		}
	};
	QList<int> chunks;
	for (int begin = 0; begin < count; begin += 128) chunks.append(begin);
	auto* pool = QThreadPool::globalInstance();
	if (chunks.size() > 1 && initialBudget - budget >= 16384 && pool->maxThreadCount() > 1)
		QtConcurrent::blockingMap(pool, chunks, fill);
	else for (int begin : std::as_const(chunks)) fill(begin);
	for (auto& stage : stages) {
		const auto& active = stage.table.active;
		if (!active.contains(1)) continue;
		if (!active.contains(0)) stage.table.active.clear();
		m_countedValues.insert(stage.pc, std::move(stage.table));
	}
}

NodeId SsaIr::lowerLookahead(NodeId node, const ExprPtr& root, eravar::ScopeId scope,
							 LookaheadKind kind, NodeId priorLaunch) {
	const bool condition = kind == LookaheadKind::Condition;
	constexpr int maxSteps = 64;
	const auto& head = m_nodes.at(node.index()).instruction;
	const auto previousOf = [this](NodeId current) {
		return NodeId(m_fallthroughPrev.value(current.index(), -1));
	};
	// WHILE: scan the straight tail before WEND for next iteration's predicate.
	const bool backedge = condition && head.runnerInstruction == Op::WHILE;
	const NodeId anchor = backedge ? exit(node).secondary : node;
	if (backedge && (!instructionAt(anchor) || instructionAt(anchor)->runnerInstruction != Op::WEND)) return {};
	const NodeId previous = previousOf(anchor);
	const bool sameBlock = previous.valid() && m_cfg.blockOf(previous) == m_cfg.blockOf(anchor);

	if (kind == LookaheadKind::Assignment && !sameBlock) return {};
	auto compiledProgram = compileInteger(root, scope, 32);
	if (!compiledProgram) return {};
	auto& program = *compiledProgram;

	// A straight-line run can share a launch until it hits a wait or the
	// lookahead window ends. Pool capacity decides how many values run.
	NodeId launch;
	if (sameBlock && !condition && priorLaunch.valid() && node.index() - priorLaunch.index() <= maxSteps) {
		const auto tokens = guiTokens(priorLaunch);
		if (!tokens.empty() && tokens.back().target == previous
			&& !hasGuiEffect(m_nodes.at(previous.index()).instruction.guiEffect, GuiEffect::Barrier))
			launch = priorLaunch;
	}
	if (!launch.valid()) {
		for (NodeId prev = previous; prev.valid() && m_cfg.blockOf(prev) == m_cfg.blockOf(anchor);
			 prev = previousOf(prev)) {
			if (anchor.index() - prev.index() > maxSteps || (backedge && prev.index() <= node.index())) break;
			const auto& line = m_nodes.at(prev.index()).instruction;
			if (line.segmentLabel != head.segmentLabel || line.scopeId != head.scopeId) break;
			if (line.kind == LineKind::Null) continue;
			if (!executable(line) || line.runnerInstruction != Op::Other
				|| line.guiEffect != GuiEffect::None) break;
			if (!line.assignOperator.isEmpty() && !line.arguments.isEmpty()) {
				const auto& dest = line.arguments.first().value;
				if (dest && dest->kind() == NodeKind::Variable) {
					const auto& var = static_cast<const Variable&>(*dest);
					if (std::ranges::any_of(std::as_const(program.reads), [&](const Program::Read& read) {
						const auto& src = static_cast<const Variable&>(*read.variable);
						if (var.binding && src.binding == var.binding && var.fixedOffset && src.fixedOffset)
							return src.fixedOffset == var.fixedOffset;
						return src.name() == var.name();
					})) break;
				}
			}
			launch = prev;
		}
	}
	if (kind == LookaheadKind::Assignment) {
		if (!launch.valid() || node.index() - launch.index() < 4) return {};
		m_assignmentLookaheads[launch.index()].append(ValueLookahead{node,
			std::make_shared<const Program>(std::move(program))});
		return launch;
	}
	// Start at the print itself after a preceding effect or at block entry.
	// The first value can fall back while later values use this same launch.
	if (!launch.valid()) {
		launch = node;
	}
	if (condition) {
		auto compiled = std::make_shared<const Program>(std::move(program));
		m_conditionPrograms.insert(node.index(), compiled);
		// Short windows retire before a worker can usefully overlap the interpreter.
		if (launch != node && anchor.index() - launch.index() >= 4)
			m_ifLookaheads.insert(launch.index(), ValueLookahead{node, std::move(compiled)});
	} else {
		NodeId position = node;
		if (const auto* dataflow = guiPosition(node);
			dataflow && dataflow->mutates && dataflow->output.kind == Version::Kind::Write)
			position = dataflow->output.node;
		m_guiTokens[launch.index()].append(GuiToken{node, position,
			std::make_shared<const Program>(std::move(program))});
	}
	return launch;
}

// 快照只能在引擎线程上取：它读存储、也读求值器的常量表。
// 之后 Program::evaluate 完全不碰这两者 —— 这是「可以放到 worker 上」的全部依据。
std::optional<SsaIr::Program::Snapshot> SsaIr::Program::snapshot(VariableStorage& storage,
																 ExpressionEvaluator& evaluator) const {
	if (!evaluator.canSnapshotVariables() || reads.size() > maxReads) return {};
	Snapshot values;
	for (const auto& read : reads) {
		const auto& var = static_cast<const Variable&>(*read.variable);
		std::optional<qint64> value;
		if (read.indices.front() >= 0) {
			QList<int> coordinates;
			for (const int id : read.indices) {
				if (id < 0) break;
				const auto index = evaluateAt(id, values.span());
				if (!index || !std::in_range<int>(*index) || *index < 0) return {};
				coordinates.append(int(*index));
			}
			value = storage.tryReadBoundIntAt(var, scope, coordinates);
		} else {
			value = storage.tryReadFixedInt(var, scope);
		}
		if (!value) return {};
		values.values[size_t(values.count++)] = *value;
	}
	return values;
}

std::optional<qint64> SsaIr::Program::evaluate(std::span<const qint64> snapshot) const {
	return evaluateAt(root >= 0 ? root : int(nodes.size() - 1), snapshot);
}

std::optional<qint64> SsaIr::Program::evaluateAt(int rootId, std::span<const qint64> snapshot) const {
	if (rootId < 0 || rootId >= nodes.size()) return {};
	using ValueOp = Values::Op;
	const auto eval = [&](auto&& self, int id) -> std::optional<qint64> {
		const auto& node = nodes.at(id);
		if (node.op == ValueOp::Literal) return node.value;
		if (node.op == ValueOp::RuntimeValue) {
			if (node.value < 0 || size_t(node.value) >= snapshot.size()) return {};
			return snapshot[size_t(node.value)];
		}
		if (node.op == ValueOp::BitAndImmediate) {
			if (const auto value = self(self, node.left)) return *value & node.value;
			return {};
		}
		if (node.op == ValueOp::Select) {
			const auto condition = self(self, node.left);
			if (!condition) return {};
			return self(self, *condition ? node.right : int(node.value));
		}
		if (node.op == ValueOp::PureCall) {
			const auto arg = [&](int index) {
				return self(self, callArguments.at(node.left + index));
			};
			const auto first = arg(0);
			if (!first) return {};
			const auto op = BuiltinOp(node.value);
			if (op == BuiltinOp::Sign) return (*first > 0) - (*first < 0);
			if (op == BuiltinOp::Min || op == BuiltinOp::Max) {
				qint64 result = *first;
				for (int i = 1; i < node.right; ++i) {
					const auto value = arg(i);
					if (!value) return {};
					result = op == BuiltinOp::Min ? std::min(result, *value) : std::max(result, *value);
				}
				return result;
			}
			const auto lo = arg(1), hi = arg(2);
			if (!lo || !hi) return {};
			if (op == BuiltinOp::InRange) return *first >= *lo && *first <= *hi;
			return *first < *lo ? *lo : std::min(*first, *hi);
		}
		const bool rightFirst = node.token == TokenType::DIVIDE || node.token == TokenType::MODULO;
		std::optional<qint64> right;
		if (rightFirst) {
			right = self(self, node.right);
			if (!right || *right == 0) return {};
		}
		// Snapshot operands are pure. A shared child can itself be a large DAG.
		const bool shared = node.left == node.right;
		const auto left = rightFirst && shared ? right : self(self, node.left);
		if (!left) return {};
		if (const auto shortCircuit = ExpressionEvaluator::shortCircuitInt(node.token, *left)) return shortCircuit;
		if (!rightFirst) {
			if (shared) right = left;
			else if (const auto& rhs = nodes.at(node.right); rhs.op == ValueOp::Literal)
				right = rhs.value;
			else right = self(self, node.right);
		}
		if (!right) return {};
		// The serial evaluator owns all diagnostics, including overflow warnings.
		return quietIntBinary(node.token, *left, *right);
	};
	return eval(eval, rootId);
}

bool SsaIr::Program::matches(VariableStorage& storage, ExpressionEvaluator& evaluator,
							 const Snapshot& snapshot) const {
	const auto current = this->snapshot(storage, evaluator);
	return current && *current == snapshot;
}

QVariant SsaIr::evaluate(Values::Id id, const execution::Expr& source, ExpressionEvaluator& evaluator,
						 VariableStorage* storage, GameBaseData* base, eravar::ScopeId scope) const {
	if (!storage) return {};
	try {
		return evaluateValue(id, evaluator, storage, base, scope);
	} catch (const std::exception& error) {
		emit evaluator.evaluationError(source.toString(), QString::fromUtf8(error.what()));
		return {};
	}
}

std::optional<qint64> SsaIr::evaluateInt(Values::Id id, ExpressionEvaluator& evaluator,
						 VariableStorage* storage, eravar::ScopeId scope) const {
	return evaluateValueInt(id, evaluator, storage, scope);
}

std::optional<qint64> SsaIr::evaluateValueInt(Values::Id id, ExpressionEvaluator& evaluator,
									 VariableStorage* storage, eravar::ScopeId scope) const {
	using Op = Values::Op;
	const auto& node = m_expressions.value(id);
	const auto operands = m_expressions.operands(id);
	auto read = [&](int i) { return evaluateValueInt(operands[i], evaluator, storage, scope); };
	switch (node.op) {
	case Op::Literal: return m_expressions.literal(id).toLongLong();
	case Op::RuntimeValue: { qint64 value = 0; return evaluator.evaluateInt(*m_runtimeValues.at(node.literal), storage, value, scope) ? std::optional<qint64>(value) : std::nullopt; }
	case Op::SelectInteger: { const auto c = read(0); return c ? std::optional<qint64>(m_integerChoices.at(node.literal)[*c != 0]) : std::nullopt; }
	case Op::BitAndImmediate: { const auto v = read(0); return v ? std::optional<qint64>(*v & m_expressions.literal(id).toLongLong()) : std::nullopt; }
	case Op::Select: { const auto c = read(0); return c ? read(*c ? 1 : 2) : std::nullopt; }
	case Op::Binary: {
		const bool rightFirst = node.token == TokenType::DIVIDE || node.token == TokenType::MODULO;
		const auto r = rightFirst ? read(1) : std::optional<qint64>{};
		if (rightFirst && (!r || *r == 0)) return std::nullopt;
		const auto l = read(0); if (!l) return std::nullopt;
		if (const auto shortCircuit = ExpressionEvaluator::shortCircuitInt(node.token, *l)) return shortCircuit;
		const auto rr = rightFirst ? r : read(1); if (!rr) return std::nullopt;
		return ExpressionEvaluator::intBinaryValue(node.token, *l, *rr);
	}
	default: return std::nullopt;
	}
}

QVariant SsaIr::evaluateValue(Values::Id id, ExpressionEvaluator& evaluator, VariableStorage* storage,
							  GameBaseData* base, eravar::ScopeId scope) const {
	using Op = Values::Op;
	const auto& node = m_expressions.value(id);
	const auto operands = m_expressions.operands(id);
	const auto read = [&](int index) { return evaluateValue(operands[index], evaluator, storage, base, scope); };
	switch (node.op) {
	case Op::Literal:
		return m_expressions.literal(id);
	case Op::StringConcat:
		return evaluator.evaluateConcat(nullptr, m_stringConcats.at(node.literal), storage, base, scope);
	case Op::RuntimeValue:
		return evaluator.evaluateNode(*m_runtimeValues.at(node.literal), storage, base, scope);
	case Op::SelectInteger: {
		const auto condition = read(0);
		if (!condition.isValid()) throw std::runtime_error("Invalid ternary condition");
		return QVariant::fromValue(m_integerChoices.at(node.literal)[condition.toLongLong() != 0]);
	}
	case Op::Select: {
		const auto condition = read(0);
		if (!condition.isValid()) throw std::runtime_error("Invalid ternary condition");
		return read(condition.toLongLong() != 0 ? 1 : 2);
	}
	case Op::BitAndImmediate: {
		const auto value = read(0);
		if (!value.isValid()) return {};
		return QVariant::fromValue(value.toLongLong() & m_expressions.literal(id).toLongLong());
	}
	case Op::Binary: {
		// ERB evaluates the divisor first, including its zero check.
		const bool rightFirst = node.token == TokenType::DIVIDE || node.token == TokenType::MODULO;
		QVariant right;
		if (rightFirst) {
			right = read(1);
			if (!right.isValid()) return {};
			// A host expression can return a Double through a REF or parameter.
			if (right.typeId() == QMetaType::Double ? right.toDouble() == 0.0 : right.toLongLong() == 0)
				throw std::runtime_error("Division or remainder by zero");
		}
		const auto left = read(0);
		if (!left.isValid()) return {};
		if (const auto result = ExpressionEvaluator::shortCircuitInt(node.token, left.toLongLong()))
			return QVariant::fromValue(*result);
		if (!rightFirst) right = read(1);
		if (!right.isValid()) return {};
		return ExpressionEvaluator::evaluateIntBinary(node.token, left.toLongLong(), right.toLongLong());
	}
	default:
		Q_UNREACHABLE();
	}
}

void SsaIr::setLoopPolicy(NodeId node, LoopPolicy policy) {
	Q_ASSERT(nodeAt(node));
	Exit& exit = m_nodes[node.index()].exit;
	Q_ASSERT(exit.detail < 0);
	exit.detail = m_loopPolicies.size();
	m_loopPolicies.append(policy);
}

namespace {

bool branchMarker(Op op) {
	return op == Op::ElseIf || op == Op::Else || op == Op::Case || op == Op::CaseElse;
}

std::optional<qint64> intLiteral(const ExpressionNode* expr) {
	const auto* value = literal(expr);
	if (value && value->isInteger()) return value->intValue();
	if (expr && !expr->markupTemplate && expr->kind() == NodeKind::UnaryOp) {
		const auto& unary = static_cast<const UnaryOpNode&>(*expr);
		const auto* operand = literal(unary.operand().data());
		if (operand && operand->isInteger()) {
			if (unary.op().type() == TokenType::PLUS) return operand->intValue();
			if (unary.op().type() == TokenType::MINUS
				&& operand->intValue() != std::numeric_limits<qint64>::min())
				return -operand->intValue();
		}
	}
	return std::nullopt;
}

std::optional<QString> stringLiteral(const ExpressionNode* expr) {
	if (const auto* value = literal(expr); value && value->isString()) return value->strValue();
	if (expr && !expr->markupTemplate && expr->kind() == NodeKind::StrForm) {
		QString text;
		for (const auto& part : static_cast<const StrFormNode&>(*expr).parts()) {
			if (part.type != StrFormPartType::Text) return std::nullopt;
			text += part.text;
		}
		return text;
	}
	return std::nullopt;
}

const ExpressionNode* firstOperand(const LogicalLine& line) {
	return line.arguments.isEmpty() ? nullptr : line.arguments.first().ast.data();
}

std::optional<bool> literalCondition(const LogicalLine& line) {
	if (const auto value = intLiteral(line.condition.data())) return *value != 0;
	return std::nullopt;
}

std::optional<bool> literalForEntry(const LogicalLine& line) {
	const bool typed = line.argument.kind == ArgKind::ForNext && line.argument.params.size() >= 3;
	const auto& args = typed ? line.argument.params : line.arguments;
	const Operand* ops[4] = {};
	int count = 0;
	for (const auto& operand : args) {
		if (!typed && operand.raw == QLatin1String(",")) continue;
		ops[count++] = &operand;
		if (count == 4) break;
	}
	if (count < 3) return std::nullopt;
	const auto start = intLiteral(ops[1]->ast.data());
	const auto end = intLiteral(ops[2]->ast.data());
	const auto step = count == 4 ? intLiteral(ops[3]->ast.data()) : std::optional<qint64>(1);
	if (!start || !end || !step) return std::nullopt;
	return (*step > 0 && *start < *end) || (*step < 0 && *start > *end);
}

std::optional<int> compareLiteral(const LiteralNode& selector, const ExpressionNode* expr) {
	if (selector.isString()) {
		if (const auto value = stringLiteral(expr))
			return erastring::compare(selector.strValue(), *value);
	} else if (selector.isInteger()) {
		if (const auto value = intLiteral(expr)) {
			const qint64 lhs = selector.intValue();
			return lhs < *value ? -1 : lhs > *value ? 1 : 0;
		}
	}
	return std::nullopt;
}

std::optional<bool> literalClause(const LiteralNode& selector, const CaseClause& clause) {
	if (selector.isString() && clause.kind == CaseClause::Kind::Equal && clause.isSimpleStr)
		return erastring::equal(selector.strValue(), clause.strLiteral);
	const auto cmp = compareLiteral(selector, clause.astA.data());
	if (!cmp) return std::nullopt;
	switch (clause.kind) {
	case CaseClause::Kind::Equal: return *cmp == 0;
	case CaseClause::Kind::Range:
		if (*cmp < 0) return false;
		if (const auto hi = compareLiteral(selector, clause.astB.data())) return *hi <= 0;
		return std::nullopt;
	case CaseClause::Kind::IsOp:
		switch (clause.op) {
		case TokenType::EQUALS: return *cmp == 0;
		case TokenType::NOT_EQUALS: return *cmp != 0;
		case TokenType::LESS_THAN: return *cmp < 0;
		case TokenType::LESS_EQUAL: return *cmp <= 0;
		case TokenType::GREATER_THAN: return *cmp > 0;
		case TokenType::GREATER_EQUAL: return *cmp >= 0;
		default: return std::nullopt;
		}
	}
	return std::nullopt;
}

std::optional<bool> literalCase(const LiteralNode* selector, const LogicalLine& arm) {
	if (!selector || !arm.caseCacheReady || arm.caseCache.isEmpty() || arm.isError || !arm.argument.typeOk)
		return std::nullopt;
	for (const auto& clause : arm.caseCache) {
		const auto match = literalClause(*selector, clause);
		// A later match cannot erase an earlier evaluation with unknown effects.
		if (!match || *match) return match;
	}
	return false;
}

class SegmentBuilder {
public:
	SegmentBuilder(const ScriptData& script, const SsaIr& ir, const SourceTable& source, SsaIr::Segment& segment)
		: script(script), ir(ir), source(source), segment(segment), begin(segment.begin),
		  end(begin + int(segment.lines.size())), loopAt(segment.lines.size(), -1),
		  ordinaryEntry(segment.lines.size()), inlineMember(segment.lines.size(), false) {}

	void build() {
		segment.fallthrough.fill(-1, segment.lines.size());
		indexLines();
		for (int pc = begin; pc < end; ++pc) addInstruction(pc);
		// Non-loop edges can bypass frame pushes or pops. Establish that
		// uncertainty before using lexical pairs for loop-control edges.
		for (int pc : loopControls) addLoopControl(pc);
		for (auto& node : segment.lines) {
			if (node.next.size() < 2) continue;
			std::sort(node.next.begin(), node.next.end());
			node.next.erase(std::unique(node.next.begin(), node.next.end()), node.next.end());
		}
		QList<int> work{0};
		segment.lines[0].reachable = true;
		while (!work.isEmpty()) {
			const int pc = work.takeLast();
			for (int next : std::as_const(segment.lines).at(pc).next) {
				if (!segment.lines.at(next).reachable) {
					segment.lines[next].reachable = true;
					work.append(next);
				}
			}
		}
	}

private:
	bool contains(int pc) const { return pc >= begin && pc < end; }
	const LogicalLine& line(int pc) const { return script.sourceLineAt(pc); }
	// 段视图按段内行工作（分析 Pass 需要源行）；IR 的地址是 NodeId。
	const Exit& exitAt(int pc) const { return ir.exit(NodeId(source.nodeAtRow(pc))); }
	// 节点 -> 段内行：只问 SourceTable（表是唯一权威，节点与行不假定一一对应）。
	int rowOfNode(NodeId node) const {
		return ir.isExitNode(node) ? source.endRow() : source.rowOf(node.index());
	}
	int context(int pc) const { return contains(pc) ? loopAt.at(pc - begin) : -1; }
	int loopEnd(int pc) const { return rowOfNode(exitAt(pc).secondary); }
	bool stopsOnError(int pc) const { return line(pc).isError || !line(pc).argument.typeOk; }

	void indexLines() {
		QList<int> stack;
		for (int pc = begin; pc < end; ++pc) {
			const auto& current = line(pc);
			const Op op = current.runnerInstruction;
			loopAt[pc - begin] = stack.isEmpty() ? -1 : stack.last();
			if (current.kind == LineKind::GotoLabel) {
				const QString name = script.ignoreGotoCase ? current.labelName.toUpper() : current.labelName;
				if (!name.isEmpty() && !labels.contains(name)) {
					labels.insert(name, pc);
					labelTargets.append(pc);
				}
			}
			if (jumpmark::isLoopOpener(op)) {
				loopOpeners.append(pc);
				const int close = loopEnd(pc);
				if (close <= pc || !contains(close) || line(close).jumpTo != pc
					|| !jumpmark::canCloseLoop(line(close).runnerInstruction, op)) {
					flagLoopUncertainty();
				} else {
					stack.append(pc);
				}
			} else if (jumpmark::isLoopCloser(op)) {
				if (!stack.isEmpty() && loopEnd(stack.last()) == pc) stack.removeLast();
				else flagLoopUncertainty();
			} else if ((op == Op::BREAK || op == Op::CONTINUE) && stack.isEmpty()) {
				flagLoopUncertainty();
			}
			if (op == Op::FUNC) inlineMember[pc - begin] = true;
			if (op == Op::PrintData || op == Op::StrData) {
				for (const auto& group : current.printDataGroups()) {
					for (int member : group) {
						if (contains(member)) inlineMember[member - begin] = true;
					}
				}
			}
		}
		// Markers with a valid forward jump do no work when reached in ordinary execution.
		// FUNC and DATA members likewise only evaluate as part of their owning instruction.
		for (int pc = end - 1; pc >= begin; --pc) {
			int target = pc;
			if (!stopsOnError(pc)) {
				const auto& current = line(pc);
				const int jump = rowOfNode(exitAt(pc).target);
				if (branchMarker(current.runnerInstruction) && jump > pc && jump <= end) {
					target = jump;
				} else if (inlineMember.at(pc - begin)) {
					target = pc + 1;
				}
			}
			ordinaryEntry[pc - begin] = target == pc || target == end
				? target : ordinaryEntry.at(target - begin);
		}
	}

	void flagLoopUncertainty() {
		nonlexicalLoops = true;
		segment.uncertain = true;
	}

	int edge(int source, int target, int expectedLoop, bool evaluateMember = false) {
		// PositionState clamps the missing jump target (-1) to the script's first line.
		if (target < 0 || target > end || target < begin) {
			flagLoopUncertainty();
			if (target < 0) target = 0;
		}
		if (!evaluateMember && contains(target)) target = ordinaryEntry.at(target - begin);
		if (context(target) != expectedLoop) flagLoopUncertainty();
		if (!contains(target)) return -1;
		segment.lines[source - begin].next.append(target - begin);
		return target - begin;
	}

	int next(int source, int target) { return edge(source, target, context(source)); }
	// 「顺序执行」的唯一来源：先得到 CFG 边，再记成显式的直线后继。
	int next(int source) {
		const int target = next(source, source + 1);
		if (target >= 0) segment.fallthrough[source - begin] = target;
		else if (source + 1 == end) segment.fallthrough[source - begin] = end - begin;
		return target;
	}
	int evaluate(int source, int target) { return edge(source, target, context(source), true); }

	void branches(int pc, bool isIf) {
		// The runner probes ELSEIF/CASE inside the opener. Give each probe a
		// node so its reads and calls are visible on both match and miss paths.
		const auto& opener = line(pc);
		const auto* selector = isIf ? nullptr
			: literal(opener.condition ? opener.condition.data() : firstOperand(opener));
		const auto& exit = exitAt(pc);
		if (exit.caseLookup == CaseLookup::Direct) {
			next(pc, rowOfNode(exit.target));
			return;
		}
		int probe = pc;
		if (isIf) {
			const auto cond = conditionTest(pc);
			if (cond.value_or(true)) segment.lines[pc - begin].whenTrue = next(pc);
			if (cond.value_or(false)) return;
		}
		for (const auto& branch : ir.arms(exit)) {
			const int marker = rowOfNode(branch.predicate);
			if (!contains(marker) || marker <= probe) {
				flagLoopUncertainty();
				continue;
			}
			const auto& arm = line(marker);
			const Op op = arm.runnerInstruction;
			const bool rightKind = isIf ? op == Op::ElseIf : op == Op::Case;
			if (!rightKind) {
				flagLoopUncertainty();
				continue;
			}
			const int evaluated = evaluate(probe, marker);
			if (isIf) segment.lines[probe - begin].whenFalse = evaluated;
			const auto match = isIf ? conditionTest(marker) : literalCase(selector, arm);
			if (match.value_or(true)) {
				const int matched = next(marker, rowOfNode(branch.target));
				if (op == Op::ElseIf) segment.lines[marker - begin].whenTrue = matched;
			}
			if (match.value_or(false)) return;
			probe = marker;
		}
		const int noMatch = next(probe, rowOfNode(exit.target));
		if (isIf) segment.lines[probe - begin].whenFalse = noMatch;
	}

	// Returns whether the target can be missing. A dynamic GOTO can target any first
	// $ label in this segment and can also fail its lookup.
	bool gotoTargets(int pc, const std::optional<QString>& name, int boundTarget) {
		if (boundTarget != LogicalLine::kUnboundGoto) {
			if (boundTarget < 0) return true;
			if (!contains(boundTarget) || line(boundTarget).kind != LineKind::GotoLabel)
				flagLoopUncertainty();
			next(pc, boundTarget);
			return false;
		}
		if (name) {
			const int target = labels.value(script.ignoreGotoCase ? name->toUpper() : *name, -1);
			if (target < 0) return true;
			next(pc, target);
			return false;
		}
		for (int target : labelTargets) next(pc, target);
		return true;
	}

	void tryFailure(int pc) {
		const int target = rowOfNode(exitAt(pc).missingTarget);
		next(pc, target < 0 ? pc + 1 : target);
	}

	std::optional<bool> conditionTest(int pc) const {
		switch (exitAt(pc).test) {
		case Test::Always: return true;
		case Test::Never: return false;
		case Test::Evaluate: return std::nullopt;
		}
		return std::nullopt;
	}

	void gotoInstruction(int pc, Op op) {
		const auto& jump = line(pc);
		const bool form = op == Op::GOTOFORM || op == Op::TRYGOTOFORM || op == Op::TRYCGOTOFORM;
		std::optional<QString> name;
		if (form) name = stringLiteral(firstOperand(jump));
		else name = jump.arguments.isEmpty() ? QString() : jump.arguments.first().raw;
		if (name) *name = position::normalizeGotoLabel(*name);
		const auto& exit = exitAt(pc);
		if (!gotoTargets(pc, name, form ? LogicalLine::kUnboundGoto : (exit.gotoUnbound ? LogicalLine::kUnboundGoto
			: exit.gotoMissing ? -1 : rowOfNode(exit.secondary)))) return;
		if (op != Op::GOTO && (op != Op::GOTOFORM || exit.missingTarget.valid()))
			tryFailure(pc);
	}

	void tryList(int pc, Op op) {
		const auto& exit = exitAt(pc);
		const int after = rowOfNode(exit.target);
		int probe = pc;
		for (const auto& arm : ir.arms(exit)) {
			const int entry = rowOfNode(arm.predicate);
			if (!contains(entry) || entry <= probe || line(entry).runnerInstruction != Op::FUNC) {
				flagLoopUncertainty();
				continue;
			}
			if (line(entry).arguments.isEmpty()) continue;
			evaluate(probe, entry);
			probe = entry;
			if (op == Op::TRYGOTOLIST || op == Op::GOTOLIST) {
				auto name = stringLiteral(firstOperand(line(entry)));
				if (name) {
					*name = name->trimmed();
					if (name->startsWith(u'@') || name->startsWith(u'$')) name->remove(0, 1);
				}
				if (!gotoTargets(entry, name, LogicalLine::kUnboundGoto)) return;
			} else if (op == Op::TRYCALLLIST) {
				// A matching CALL returns after ENDFUNC. A miss tries the next FUNC.
				next(entry, after);
			}
		}
		next(probe, after);
	}

	void printData(int pc) {
		// Model evaluation order within each random group. The owner still
		// owns the optional result write (before PRINTDATA, after STRDATA).
		const auto& host = line(pc);
		const int after = rowOfNode(exitAt(pc).target);
		if (host.printDataGroups().isEmpty()
			|| (host.runnerInstruction == Op::StrData && host.arguments.isEmpty())) {
			next(pc, after);
			return;
		}
		// Display suppression can skip evaluation of every selected DATAFORM.
		if (host.runnerInstruction == Op::PrintData) next(pc, after);
		for (const auto& group : host.printDataGroups()) {
			int member = pc;
			for (int entry : group) {
				if (!contains(entry) || entry <= member) {
					flagLoopUncertainty();
					continue;
				}
				evaluate(member, entry);
				member = entry;
			}
			next(member, after);
		}
	}

	void addInstruction(int pc) {
		const auto& current = line(pc);
		if (stopsOnError(pc)) return;
		if (current.kind != LineKind::Instruction) {
			if (current.kind != LineKind::FunctionLabel || pc == begin) next(pc);
			return;
		}
		if (current.skipDebugExecution || inlineMember.at(pc - begin)) {
			// The owner adds edges for evaluation of inline members.
			if (!inlineMember.at(pc - begin)) next(pc);
			return;
		}
		const Op op = current.runnerInstruction;
		switch (op) {
		case Op::THROW: case Op::RETURN: case Op::RETURNF: case Op::RETURNFORM:
		case Op::QUIT: case Op::QUIT_AND_RESTART: case Op::FORCE_QUIT:
		case Op::FORCE_QUIT_AND_RESTART: case Op::BEGIN: case Op::FORCE_BEGIN: case Op::LOADDATA:
		case Op::JUMP: case Op::JUMPFORM:
			return;
		case Op::RESTART:
			if (line(begin).kind == LineKind::FunctionLabel) {
				next(pc, begin + 1);
			} else if (exitAt(pc).target.valid()) {
				next(pc, rowOfNode(exitAt(pc).target));
			}
			return;
		case Op::Assert: {
			const auto value = intLiteral(firstOperand(current));
			if (!value || *value != 0) next(pc);
			return;
		}
		case Op::SIF: {
			const auto cond = conditionTest(pc);
			if (cond.value_or(true)) segment.lines[pc - begin].whenTrue = next(pc);
			if (!cond.value_or(false)) segment.lines[pc - begin].whenFalse = next(pc, rowOfNode(exitAt(pc).target));
			return;
		}
		case Op::If: case Op::SelectCase:
			branches(pc, op == Op::If);
			return;
		case Op::ElseIf: case Op::Else: case Op::Case: case Op::CaseElse:
			// Valid markers are reached only through the owner's inline edges.
			if (ordinaryEntry.at(pc - begin) == pc) next(pc, rowOfNode(exitAt(pc).target));
			return;
		case Op::REPEAT: case Op::WHILE: case Op::FOR: case Op::DO: {
			std::optional<bool> enters;
			if (op == Op::DO) enters = true;
			else if (op == Op::WHILE) enters = conditionTest(pc);
			else if (op == Op::FOR) enters = literalForEntry(current);
			else if (const auto count = intLiteral(current.condition.data())) enters = *count > 0;
			if (enters.value_or(true)) {
				const int entered = edge(pc, pc + 1, pc);
				if (entered >= 0) segment.fallthrough[pc - begin] = entered;
			}
			if (!enters.value_or(false)) next(pc, rowOfNode(exitAt(pc).target));
			return;
		}
		case Op::LOOP: case Op::REND: case Op::WEND: case Op::NEXT:
		case Op::BREAK: case Op::CONTINUE:
			loopControls.append(pc);
			return;
		case Op::GOTO: case Op::GOTOFORM: case Op::TRYGOTO: case Op::TRYGOTOFORM:
		case Op::TRYCGOTO: case Op::TRYCGOTOFORM:
			gotoInstruction(pc, op);
			return;
		case Op::TRYCCALL: case Op::TRYCCALLFORM:
			if (!current.staticCallBound || current.staticCallee()) next(pc);
			if (!current.staticCallBound || !current.staticCallee()) tryFailure(pc);
			return;
		case Op::TRYJUMP: case Op::TRYJUMPFORM: case Op::TRYCJUMP: case Op::TRYCJUMPFORM:
			if (!current.staticCallBound || !current.staticCallee()) tryFailure(pc);
			return;
		case Op::Catch: {
			const int target = rowOfNode(exitAt(pc).target);
			next(pc, target < 0 ? pc + 1 : target);
			return;
		}
		case Op::TRYCALLLIST: case Op::TRYJUMPLIST: case Op::TRYGOTOLIST: case Op::GOTOLIST:
			tryList(pc, op);
			return;
		case Op::PrintData: case Op::StrData:
			printData(pc);
			return;
		default:
			next(pc);
			return;
		}
	}

	void addLoopControl(int pc) {
		const Op op = line(pc).runnerInstruction;
		const bool transfer = op == Op::BREAK || op == Op::CONTINUE;
		const auto from = [&](int opener) {
			const Op kind = line(opener).runnerInstruction;
			const int close = loopEnd(opener);
			if (op == Op::BREAK) {
				if (kind == Op::FOR || kind == Op::REPEAT)
					segment.lines[pc - begin].advancesCounterOnBreak = true;
				edge(pc, close < 0 ? pc + 1 : close + 1, context(opener));
			} else if (op == Op::CONTINUE) {
				edge(pc, close < 0 ? opener + 1 : close, opener);
			} else if (jumpmark::canCloseLoop(op, kind)) {
				if (op == Op::WEND) {
					edge(pc, opener, context(opener));
					return;
				}
				const auto cond = kind == Op::DO ? literalCondition(line(pc)) : std::nullopt;
				if (cond.value_or(true)) edge(pc, opener + 1, opener);
				if (!cond.value_or(false)) {
					// 循环正常结束的落点：这也是收尾节点的「顺序下一步」，
					// 运行期 REND/NEXT/LOOP 走 advance() 时必须读它。
					const int after = edge(pc, pc + 1, context(opener));
					if (after >= 0) segment.fallthrough[pc - begin] = after;
					else if (pc + 1 == end) segment.fallthrough[pc - begin] = end - begin;
				}
			}
		};
		if (nonlexicalLoops) {
			// Runtime GOTO/RESTART preserve the stack. A closer tests the frame kind,
			// not its lexical opener. Include all compatible frames and the no-frame path.
			next(pc);
			for (int opener : loopOpeners) from(opener);
			return;
		}
		const int opener = context(pc);
		if (opener >= 0 && (transfer || jumpmark::canCloseLoop(op, line(opener).runnerInstruction))) from(opener);
		else next(pc);
	}

	const ScriptData& script;
	const SsaIr& ir;
	const SourceTable& source;
	SsaIr::Segment& segment;
	const int begin;
	const int end;
	QList<int> loopAt;
	QList<int> ordinaryEntry;
	QList<bool> inlineMember;
	QList<int> loopOpeners;
	QList<int> loopControls;
	QHash<QString, int> labels;
	QList<int> labelTargets;
	bool nonlexicalLoops = false;
};

} // namespace

// ---------------------------------------------------------------------------
// 控制流图 / 支配树
// ---------------------------------------------------------------------------

void SsaIr::buildControlFlow(const ScriptData& script, const SourceTable& source, int begin, int end, bool cacheSegments) {
	m_cfg = ControlFlow{};
	m_successors.clear();
	m_fallthroughPrev.clear();
	for (auto& node : m_nodes) node.fallthrough = NodeId();
	if (m_nodes.isEmpty()) return;

	const int count = int(m_nodes.size());
	m_successors.resize(count);
	for (int first = begin, last; first < end; first = last) {
		for (last = first + 1; last < end && script.sourceLineAt(last).kind != LineKind::FunctionLabel; ++last) {}
		const auto segment = buildSegment(script, source, first, last);
		if (cacheSegments) m_segments.insert(first, std::make_shared<const Segment>(segment));
		const int offset = source.nodeAtRow(first);
		m_cfg.m_entries.append(NodeId(offset));
		for (int row = 0; row < segment.lines.size(); ++row) {
			const int index = offset + row;
			for (const int next : segment.lines.at(row).next)
				m_successors[index].append(offset + next);
			const int next = segment.fallthrough.at(row);
			if (next < 0 || offset + next >= count) continue;
			// Falling into the next @label returns from this function at runtime.
			// Keep that address for the runner and exclude it from intra-function data flow.
			m_nodes[index].fallthrough = NodeId(offset + next);
			if (next < segment.lines.size()) m_fallthroughPrev.insert(offset + next, index);
		}
	}

	// 基本块 leader：段首、非常规前驱、多后继节点的目标；兜底给没被覆盖的节点。
	QList<int> predecessorCount(count + 1, 0);
	for (int i = 0; i < count; ++i)
		for (const int next : std::as_const(m_successors).at(i)) ++predecessorCount[next];
	QList<bool> leader(count, false);
	for (const auto entry : m_cfg.entries()) leader[entry.index()] = true;
	for (int i = 1; i < count; ++i)
		if (predecessorCount[i] != 1) leader[i] = true;
	for (int i = 0; i < count; ++i)
		if (m_successors.at(i).size() != 1)
			for (const int next : std::as_const(m_successors).at(i))
				if (next < count) leader[next] = true;

	m_cfg.m_blockOfNode.fill(-1, count);
	for (int i = 0; i < count; ++i) {
		if (!leader[i] && m_cfg.m_blockOfNode.at(i) >= 0) continue;
		const int block = int(m_cfg.m_blocks.size());
		m_cfg.m_blocks.append(SsaBlock{NodeId(i), NodeId(i), {}, {}});
		int last = i;
		m_cfg.m_blockOfNode[last] = block;
		while (true) {
			if (m_successors.at(last).size() != 1) break;
			const int next = m_successors.at(last).first();
			if (next >= count || leader.at(next) || m_cfg.m_blockOfNode.at(next) >= 0) break;
			m_cfg.m_blockOfNode[next] = block;
			last = next;
		}
		m_cfg.m_blocks[block].last = NodeId(last);
	}
	for (int i = 0; i < count; ++i) {
		if (m_cfg.m_blockOfNode.at(i) >= 0) continue;
		const int block = int(m_cfg.m_blocks.size());
		m_cfg.m_blocks.append(SsaBlock{NodeId(i), NodeId(i), {}, {}});
		m_cfg.m_blockOfNode[i] = block;
	}

	// 块边。
	for (auto& block : m_cfg.m_blocks) {
		const int last = block.last.index();
		for (const int next : std::as_const(m_successors).at(last)) {
			if (next >= count) continue;
			const int target = m_cfg.m_blockOfNode.at(next);
			if (target >= 0 && !block.successors.contains(target)) block.successors.append(target);
		}
	}
	for (int block = 0; block < m_cfg.m_blocks.size(); ++block)
		for (const int next : std::as_const(m_cfg.m_blocks).at(block).successors)
			m_cfg.m_blocks[next].predecessors.append(block);

	// 可达性：不可达块不参与支配关系。
	m_cfg.m_reachable.fill(false, m_cfg.m_blocks.size());
	QList<int> work;
	for (const auto entry : m_cfg.entries()) {
		const int block = m_cfg.blockOf(entry);
		m_cfg.m_reachable[block] = true;
		work.append(block);
	}
	while (!work.isEmpty()) {
		const int block = work.takeLast();
		for (const int next : m_cfg.successors(block)) {
			if (m_cfg.reachable(next)) continue;
			m_cfg.m_reachable[next] = true;
			work.append(next);
		}
	}
}

void SsaIr::buildDominators() {
	m_dom = DominatorTree{};
	const int count = int(m_nodes.size());
	if (count == 0) return;

	// 1. 从入口做 DFS，得到逆后序。
	QList<int> postorder;
	postorder.reserve(count);
	QList<qint8> state(count, 0); // 0 = 未访问，1 = 在栈上，2 = 已完成
	struct Frame { int node; int next; };
	QList<Frame> stack;
	for (const auto entry : m_cfg.entries()) {
		stack.append({entry.index(), 0});
		state[entry.index()] = 1;
		while (!stack.isEmpty()) {
			Frame& frame = stack.last();
			const auto& successors = m_successors.at(frame.node);
			if (frame.next < successors.size()) {
				const int next = successors.at(frame.next++);
				if (next < count && state.at(next) == 0) {
					state[next] = 1;
					stack.append({next, 0});
				}
				continue;
			}
			state[frame.node] = 2;
			postorder.append(frame.node);
			stack.removeLast();
		}
	}
	const int reachable = int(postorder.size());
	QList<int> rpo(reachable);
	for (int i = 0; i < reachable; ++i) rpo[i] = postorder.at(reachable - 1 - i);
	QList<int> rpoNumber(count, -1);
	for (int i = 0; i < reachable; ++i) rpoNumber[rpo.at(i)] = i;

	m_dom.m_entry = NodeId(0);
	m_dom.m_idom.fill(NodeId(), count);
	for (const auto entry : m_cfg.entries()) m_dom.m_idom[entry.index()] = entry;

	// 前置边（CSR）：支配算法与自然循环都要频繁问「谁是 node 的前驱」。
	QList<int> predStart(count + 1, 0);
	for (int node = 0; node < count; ++node)
		for (const int next : std::as_const(m_successors).at(node))
			if (next < count) ++predStart[next + 1];
	for (int node = 0; node < count; ++node) predStart[node + 1] += predStart[node];
	QList<int> predList(predStart.last(), 0);
	QList<int> fillPosition = predStart;
	for (int node = 0; node < count; ++node)
		for (const int next : std::as_const(m_successors).at(node))
			if (next < count) predList[fillPosition[next]++] = node;
	const auto predecessorsOf = [&](int node) {
		return std::span<const int>(predList.constData() + predStart.at(node),
									size_t(predStart.at(node + 1) - predStart.at(node)));
	};

	// 2. Cooper-Harvey-Kennedy：反复用已处理前驱的交点更新 idom，直到不动。
	const auto intersect = [&](int a, int b) {
		while (a != b) {
			while (rpoNumber.at(a) > rpoNumber.at(b)) a = m_dom.m_idom.at(a).index();
			while (rpoNumber.at(b) > rpoNumber.at(a)) b = m_dom.m_idom.at(b).index();
		}
		return a;
	};
	bool changed = true;
	while (changed) {
		changed = false;
		for (const int node : std::as_const(rpo)) {
			if (m_dom.m_idom.at(node) == NodeId(node)) continue;
			int candidate = -1;
			for (const int pred : predecessorsOf(node)) {
				if (!m_dom.m_idom.at(pred).valid()) continue;
				candidate = candidate < 0 ? pred : intersect(pred, candidate);
			}
			if (candidate >= 0 && m_dom.m_idom.at(node) != NodeId(candidate)) {
				m_dom.m_idom[node] = NodeId(candidate);
				changed = true;
			}
		}
	}

	// 3. 支配树上的深度 + DFS 前后序（O(1) 支配判定）。
	QList<QList<int>> children(count);
	for (int node = 0; node < count; ++node) {
		const auto parent = m_dom.m_idom.at(node);
		if (parent.valid() && parent.index() != node) children[parent.index()].append(node);
	}
	m_dom.m_depth.fill(-1, count);
	m_dom.m_pre.fill(-1, count);
	m_dom.m_post.fill(-1, count);
	m_dom.m_clock = 0;
	struct DomFrame { int node; int next; };
	QList<DomFrame> walk;
	for (const auto entry : m_cfg.entries()) {
		walk.append({entry.index(), 0});
		m_dom.m_depth[entry.index()] = 0;
		m_dom.m_pre[entry.index()] = m_dom.m_clock++;
		while (!walk.isEmpty()) {
			DomFrame& frame = walk.last();
			if (frame.next < children.at(frame.node).size()) {
				const int child = children.at(frame.node).at(frame.next++);
				m_dom.m_depth[child] = m_dom.m_depth.at(frame.node) + 1;
				m_dom.m_pre[child] = m_dom.m_clock++;
				walk.append({child, 0});
				continue;
			}
			m_dom.m_post[frame.node] = m_dom.m_clock++;
			walk.removeLast();
		}
	}

	// 4. 支配边界（Cytron）：不可达的边不参与支配关系。
	m_dom.m_frontier.resize(count);
	for (int node = 0; node < count; ++node) {
		const auto preds = predecessorsOf(node);
		const auto parent = m_dom.m_idom.at(node);
		const bool entry = parent == NodeId(node);
		if (!parent.valid() || (!entry && preds.size() < 2)) continue;
		// Each function entry has an additional edge from outside the CFG.
		const int stop = entry ? -1 : parent.index();
		for (const int pred : preds) {
			if (!m_dom.m_idom.at(pred).valid()) continue;
			int runner = pred;
			while (runner != stop) {
				auto& frontier = m_dom.m_frontier[runner];
				if (!frontier.isEmpty() && frontier.last() == NodeId(node)) break;
				frontier.append(NodeId(node));
				const int parentOfRunner = m_dom.m_idom.at(runner).index();
				if (parentOfRunner == runner) break;
				runner = parentOfRunner;
			}
		}
	}

	// 5. 自然循环：header 支配 latch 的边是回边。
	for (int latch = 0; latch < count; ++latch) {
		for (const int header : std::as_const(m_successors).at(latch)) {
			if (header >= count || !m_dom.dominates(NodeId(header), NodeId(latch))) continue;
			DominatorTree::NaturalLoop loop;
			loop.header = NodeId(header);
			loop.latches.append(NodeId(latch));
			// body = header + 不经过 header 能到达 latch 的节点。
			QList<bool> inBody(count, false);
			inBody[header] = true;
			inBody[latch] = true;
			QList<int> work{latch};
			while (!work.isEmpty()) {
				const int node = work.takeLast();
				for (const int pred : predecessorsOf(node)) {
					if (m_dom.m_idom.at(pred).valid() && !inBody.at(pred)) {
						inBody[pred] = true;
						work.append(pred);
					}
				}
			}
			for (int node = 0; node < count; ++node)
				if (inBody.at(node)) loop.body.append(NodeId(node));
			m_dom.m_loops.append(std::move(loop));
		}
	}
}

void SsaIr::buildEffectDataflow() {
	for (auto& flow : m_effects) {
		flow.positions.clear();
		flow.phis.clear();
	}
	const int count = m_nodes.size();
	if (count == 0 || !m_dom.built()) return;

	QList<QVarLengthArray<int, 2>> predecessors(count);
	for (int from = 0; from < count; ++from)
		for (const int to : std::as_const(m_successors).at(from))
			if (to >= 0 && to < count) predecessors[to].append(from);

	QList<Version> inputs(count);
	QList<Version> outputs(count);
	QList<bool> entries(count, false);
	for (const NodeId entry : m_cfg.entries())
		if (entry.valid() && entry.index() < count) entries[entry.index()] = true;

	QList<bool> known;
	for (int domain = 0; domain < int(EffectKind::Count); ++domain) {
		const auto kind = EffectKind(domain);
		auto& flow = m_effects[int(kind)];
		const auto access = [&](int index) -> EffectAccess {
			const auto& op = m_nodes.at(index).instruction;
			if (kind == EffectKind::World) return op.worldEffect;
			if (kind != EffectKind::Gui) return op.domains[int(kind)];
			return {hasGuiEffect(op.guiEffect, GuiEffect::Read), hasGuiEffect(op.guiEffect, GuiEffect::Mutation)};
		};
		bool active = false;
		for (int i = 0; i < m_nodes.size() && !active; ++i) {
			const auto a = access(i);
			active = a.reads || a.mutates;
		}
		if (!active) continue;
		known.fill(false, count);
		// Forward edges see the updated version in this sweep. Only a changed
		// output on a backward edge can invalidate an already visited node.
		int restart = 0;
		while (restart < count) {
			const int start = restart;
			restart = count;
			for (int index = start; index < count; ++index) {
				if (m_dom.depth(NodeId(index)) < 0) continue;
				// 入口带初始版本。首次分歧即可确定 Phi，收敛后再记录完整输入。
				bool haveInput = entries.at(index);
				Version input{};
				for (const int predecessor : std::as_const(predecessors).at(index)) {
					if (!known.at(predecessor)) continue;
					const Version candidate = outputs.at(predecessor);
					if (haveInput && candidate != input) {
						input = {Version::Kind::Phi, NodeId(index)};
						break;
					}
					input = candidate;
					haveInput = true;
				}
				if (!haveInput) continue;
				const Version output = access(index).mutates
					? Version{Version::Kind::Write, NodeId(index)} : input;
				inputs[index] = input;
				if (!known.at(index) || outputs.at(index) != output) {
					known[index] = true;
					outputs[index] = output;
					for (const int to : std::as_const(m_successors).at(index))
						if (to >= 0 && to <= index) restart = std::min(restart, to);
				}
			}
		}

		flow.positions.resize(count);
		for (int index = 0; index < count; ++index) {
			if (!known.at(index)) continue;
			const auto [reads, mutates] = access(index);
			flow.positions[index] = {reads ? std::optional<Version>{inputs.at(index)} : std::nullopt,
				outputs.at(index), reads, mutates};
			if (inputs.at(index) != Version{Version::Kind::Phi, NodeId(index)}) continue;
			PhiSite site{m_cfg.blockOf(NodeId(index)), NodeId(index), {}};
			if (entries.at(index)) site.inputs.append(PhiInput{-1, Version{}});
			for (const int predecessor : std::as_const(predecessors).at(index))
				if (known.at(predecessor))
					site.inputs.append(PhiInput{m_cfg.blockOf(NodeId(predecessor)), outputs.at(predecessor)});
			flow.phis.append(std::move(site));
		}
	}
}

NodeId DominatorTree::immediateDominator(NodeId node) const {
	return node.valid() && node.index() < m_idom.size() ? m_idom.at(node.index()) : NodeId();
}

int DominatorTree::depth(NodeId node) const {
	return node.valid() && node.index() < m_depth.size() ? m_depth.at(node.index()) : -1;
}

bool DominatorTree::dominates(NodeId a, NodeId b) const {
	if (!built() || !a.valid() || !b.valid()) return false;
	const int first = a.index(), second = b.index();
	if (first >= m_pre.size() || second >= m_pre.size()) return false;
	if (m_pre.at(first) < 0 || m_pre.at(second) < 0) return false;
	return m_pre.at(first) <= m_pre.at(second) && m_post.at(second) <= m_post.at(first);
}

QList<NodeId> DominatorTree::frontier(NodeId node) const {
	return node.valid() && node.index() < m_frontier.size() ? m_frontier.at(node.index()) : QList<NodeId>{};
}

// ---------------------------------------------------------------------------
// φ 插入点
// ---------------------------------------------------------------------------

QList<NodeId> SsaIr::phiNodes(const QList<NodeId>& definitions) const
{
	return phiNodes(definitions, {});
}

QList<NodeId> SsaIr::phiNodes(const QList<NodeId>& definitions,
							  const std::function<bool(NodeId)>& liveIn) const
{
	// A block's internal nodes form a single-entry chain. Only its last node
	// can have edges out, so its node frontier also gives the block frontier.
	QSet<int> defined;
	QList<int> work;
	for (const NodeId node : definitions) {
		const int block = m_cfg.blockOf(node);
		if (!m_cfg.reachable(block) || defined.contains(block)) continue;
		defined.insert(block);
		work.append(block);
	}
	QSet<int> seen;
	QList<NodeId> nodes;
	while (!work.isEmpty()) {
		const int block = work.takeLast();
		const auto frontier = m_dom.frontier(m_cfg.blocks().at(block).last);
		for (const NodeId boundary : frontier) {
			const int target = m_cfg.blockOf(boundary);
			if (!m_cfg.reachable(target) || seen.contains(target)) continue;
			seen.insert(target);
			const NodeId first = m_cfg.blocks().at(target).first;
			if (liveIn && !liveIn(first)) continue;
			nodes.append(first);
			if (!defined.contains(target)) work.append(target);
		}
	}
	std::sort(nodes.begin(), nodes.end(), [](NodeId a, NodeId b) { return a.index() < b.index(); });
	return nodes;
}

QList<SsaIr::PhiSite> SsaIr::placePhis(const QList<NodeId>& definitions,
									   const std::function<bool(NodeId)>& liveIn) const
{
	const auto targets = phiNodes(definitions, liveIn);
	QList<PhiSite> sites;
	if (targets.isEmpty()) return sites;

	// Cache the definition reaching each queried block's exit. A definition
	// inside a block supersedes its entry φ. Dominator depth gives execution
	// order within the block even when a jump skips or goes back over rows.
	QHash<int, Version> reaching;
	for (const NodeId node : targets) reaching.insert(m_cfg.blockOf(node), {Version::Kind::Phi, node});
	for (const NodeId node : definitions) {
		const int block = m_cfg.blockOf(node);
		if (!m_cfg.reachable(block)) continue;
		auto& last = reaching[block];
		if (last.kind != Version::Kind::Write || m_dom.depth(last.node) <= m_dom.depth(node))
			last = {Version::Kind::Write, node};
	}
	QList<int> path;
	const auto definitionAtExit = [&](int block) {
		Version definition;
		while (m_cfg.reachable(block)) {
			const auto known = reaching.constFind(block);
			if (known != reaching.cend()) {
				definition = known.value();
				break;
			}
			path.append(block);
			const NodeId first = m_cfg.blocks().at(block).first;
			const NodeId parent = m_dom.immediateDominator(first);
			if (first == parent) break;
			block = m_cfg.blockOf(parent);
		}
		for (const int visited : std::as_const(path)) reaching.insert(visited, definition);
		path.clear();
		return definition;
	};

	sites.reserve(targets.size());
	for (const NodeId node : targets) {
		const int block = m_cfg.blockOf(node);
		PhiSite site{block, node, {}};
		if (node == m_dom.immediateDominator(node)) site.inputs.append(PhiInput{});
		for (const int predecessor : m_cfg.predecessors(block)) {
			if (m_cfg.reachable(predecessor)) site.inputs.append({predecessor, definitionAtExit(predecessor)});
		}
		sites.append(std::move(site));
	}
	return sites;
}

NodeId SsaIr::labelNode(const QString& name, bool functionLabel, NodeId segmentLabel) const {
	const auto key = (functionLabel ? m_ignoreFunctionCase : m_ignoreGotoCase) ? name.toUpper() : name;
	const int segment = segmentLabel.index();
	if (functionLabel) {
		// 该段只有一个 @标签，它就是段入口（同名 @ 的多份声明靠节点键区分）。
		if (segment >= 0) {
			const auto entry = m_segmentEntries.constFind(segment);
			if (entry != m_segmentEntries.cend()) return entry.value();
		}
		// 没有段身份（或段不在这张 IR 里）：退回「第一份声明」。
		const auto it = m_functionLabels.constFind(key);
		return it == m_functionLabels.cend() ? NodeId() : it.value();
	}
	const QHash<QString, NodeId>* table = nullptr;
	if (segment >= 0) {
		const auto it = m_gotoLabels.constFind(segment);
		if (it != m_gotoLabels.cend()) table = &it.value();
	}
	// 片段 IR = 一个函数段：$ 标签段内唯一，不需要段身份就能查。
	if (segment < 0 && m_segmentEntries.size() == 1 && m_segmentEntries.contains(0)) {
		const auto it = m_gotoLabels.constFind(0);
		if (it != m_gotoLabels.cend()) table = &it.value();
	}
	// 文件头段没有 @标签，键是无效 NodeId（-1）。
	if (!table && segment < 0) {
		const auto it = m_gotoLabels.constFind(-1);
		if (it != m_gotoLabels.cend()) table = &it.value();
	}
	if (!table) return NodeId();
	const auto it = table->constFind(key);
	return it == table->cend() ? NodeId() : it.value();
}

NodeId SsaIr::firstLabelNode(const QString& name, bool functionLabel) const {
	// 脚本级查询（标签索引来自 IR 之外的行表）：@ 取第一份声明，$ 取节点序最早
	// 的那一份 —— 与装载期 first-wins 的标签索引是同一个答案。
	const auto key = (functionLabel ? m_ignoreFunctionCase : m_ignoreGotoCase) ? name.toUpper() : name;
	if (functionLabel) {
		const auto it = m_functionLabels.constFind(key);
		return it == m_functionLabels.cend() ? NodeId() : it.value();
	}
	if (m_gotoLabels.size() == 1) {
		const auto& symbols = *m_gotoLabels.cbegin();
		const auto it = symbols.constFind(key);
		return it == symbols.cend() ? NodeId() : it.value();
	}
	NodeId earliest;
	for (auto segment = m_gotoLabels.cbegin(); segment != m_gotoLabels.cend(); ++segment) {
		const auto found = segment.value().constFind(key);
		if (found == segment.value().cend()) continue;
		if (!earliest.valid() || found.value().index() < earliest.index()) earliest = found.value();
	}
	return earliest;
}

SsaIr::Segment SsaIr::buildSegment(const ScriptData& script, const SourceTable& source, int begin, int end) const {
	Q_ASSERT(begin >= script.sourceBegin && begin <= end && end <= script.sourceEnd());
	const auto cached = m_segments.constFind(begin);
	if (cached != m_segments.cend() && cached.value()->lines.size() == end - begin)
		return *cached.value();
	Segment segment;
	segment.begin = begin;
	segment.lines.resize(end - begin);
	if (!segment.lines.isEmpty()) SegmentBuilder(script, *this, source, segment).build();
	return segment;
}

} // namespace execution
