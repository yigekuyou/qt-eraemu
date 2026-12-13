/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "expression_ir.h"
#include "function_summary.h"
#include "ast/model/string_compare.h"
#include "variable_storage.h"
#include <utility>

namespace execution {
namespace {
OperandType typeOf(const ExprPtr& value) { return value ? value->valueType() : OperandType::Unknown; }
QString describe(const ExprPtr& value) { return value ? value->toString() : QStringLiteral("?"); }

const Literal* plainStringLiteral(const ExprPtr& expr) {
	return expr && expr->kind() == NodeKind::Literal && expr->isString()
		&& !expr->markupTemplate && !expr->constantIndex.isInvalid()
		? static_cast<const Literal*>(expr.data()) : nullptr;
}

ExprPtr inlineStringBuiltin(const FunctionNode& source, const QList<ExprPtr>& args) {
	const auto* spec = source.builtinSpec();
	if (!spec || source.isUserFunction() || !source.arityError().isEmpty() || source.markupTemplate
		|| source.constantIndex.isInvalid() || args.isEmpty() || source.isArgOmitted(0)) return {};
	const auto* operand = plainStringLiteral(args.first());
	if (!operand) return {};
	const QString& text = operand->strValue();
	if (spec->op == BuiltinOp::StrFindU && (args.size() == 2 || args.size() == 3) && !source.isArgOmitted(1)) {
		const auto* needle = plainStringLiteral(args.at(1));
		if (!needle) return {};
		int start = 0;
		if (args.size() == 3) {
			const auto& offset = args.at(2);
			if (source.isArgOmitted(2) || !offset || offset->kind() != NodeKind::Literal || !offset->isInteger()
				|| offset->markupTemplate || offset->constantIndex.isInvalid()) return {};
			start = static_cast<int>(static_cast<const Literal&>(*offset).intValue());
		}
		return QSharedPointer<Literal>::create(start < 0 || start >= text.size()
			? qint64(-1) : qint64(text.indexOf(needle->strValue(), start)));
	}
	if (args.size() != 1) return {};
	// These builtins consume plain text and depend on neither runtime language nor host state.
	switch (spec->op) {
	case BuiltinOp::StrLenU: return QSharedPointer<Literal>::create(qint64(text.size()));
	case BuiltinOp::ToUpper: return QSharedPointer<Literal>::create(text.toUpper());
	case BuiltinOp::ToLower: return QSharedPointer<Literal>::create(text.toLower());
	default: return {};
	}
}
}

Literal Literal::floating(double value) {
	Literal literal(qint64{0});
	literal.m_type = OperandType::Float;
	literal.m_float = value;
	return literal;
}

QString Literal::toString() const {
	if (isString()) return QStringLiteral("Literal(\"%1\")").arg(m_text);
	if (isFloat()) return QStringLiteral("Literal(%1)").arg(m_float, 0, 'g', 17);
	return QStringLiteral("Literal(%1)").arg(m_int);
}

QString Variable::toString() const {
	QString text = QStringLiteral("Variable(") + m_name;
	for (const auto& index : m_indices) text += QLatin1Char(':') + describe(index);
	return text + QLatin1Char(')');
}

Binary::Binary(ExprPtr left, const ExpressionToken& op, ExprPtr right)
	: Expr(NodeKind::BinaryOp, OperandType::Int), m_left(std::move(left)),
	  m_right(std::move(right)), m_operator(op) {
	const auto type = inferBinaryType(op.type(), typeOf(m_left), typeOf(m_right));
	m_typesValid = type.has_value();
	m_type = type.value_or(OperandType::Int);
}

QString Binary::toString() const {
	return QStringLiteral("BinaryOp(%1, %2, %3)").arg(describe(m_left), m_operator.value(), describe(m_right));
}

Unary::Unary(const ExpressionToken& op, ExprPtr input, bool postfix)
	: Expr(NodeKind::UnaryOp, OperandType::Int), m_input(std::move(input)),
	  m_operator(op), m_postfix(postfix) {
	const auto type = inferUnaryType(op.type(), typeOf(m_input));
	m_typesValid = type.has_value();
	m_type = type.value_or(OperandType::Int);
}

QString Unary::toString() const {
	return QStringLiteral("UnaryOp(%1, %2)").arg(m_operator.value(), describe(m_input));
}

QString Select::toString() const {
	return QStringLiteral("If(%1, %2, %3)").arg(describe(m_condition), describe(m_whenTrue), describe(m_whenFalse));
}

QString Form::toString() const {
	QStringList parts;
	for (const auto& part : m_parts) {
		parts.append(part.type == StrFormPartType::Text
			? QStringLiteral("\"%1\"").arg(part.text) : describe(part.expression));
	}
	return QStringLiteral("StrForm(") + parts.join(QStringLiteral(" + ")) + QLatin1Char(')');
}

QString Call::toString() const {
	QString text = QStringLiteral("Function(") + m_name;
	for (const auto& argument : m_args) text += QStringLiteral(", ") + describe(argument);
	return text + QLatin1Char(')');
}

void Call::markArgOmitted(int index) {
	if (m_omitted.size() <= index) m_omitted.resize(index + 1, false);
	m_omitted[index] = true;
}

QList<ExprPtr> ExpressionLowering::lower(const QList<QSharedPointer<ExpressionNode>>& nodes) {
	QList<ExprPtr> values;
	values.reserve(nodes.size());
	for (const auto& node : nodes) values.append(lower(node));
	return values;
}

FormFragment ExpressionLowering::lower(const StrFormPart& part) {
	return {part.type, part.text, lower(part.expression), part.occurrenceId,
			lower(part.width), part.leftAlign, part.expectedType};
}

QSharedPointer<Markup> ExpressionLowering::lower(const CompiledPrintTemplate& source) {
	auto result = QSharedPointer<Markup>::create();
	result->alignment = source.alignment;
	result->noWrap = source.noWrap;
	result->problems = source.problems;
	result->rawParts.reserve(source.rawParts.size());
	result->parts.reserve(source.parts.size());
	for (const auto& part : source.rawParts) result->rawParts.append(lower(part));
	for (const auto& part : source.parts) {
		MarkupFragment lowered;
		static_cast<PrintTemplatePart&>(lowered) = part;
		lowered.expression = lower(part.expression);
		lowered.occurrenceId = part.occurrenceId;
		lowered.literalAttributes = part.literalAttributes;
		lowered.attributeProblems = part.attributeProblems;
		lowered.attributeOrder = part.attributeOrder;
		for (auto it = part.attributes.cbegin(); it != part.attributes.cend(); ++it)
			lowered.attributes.insert(it.key(), lower(it.value()));
		lowered.tagHoles = lower(part.tagHoles);
		lowered.tagHoleIds = part.tagHoleIds;
		lowered.tagAllowed = part.tagAllowed;
		result->parts.append(std::move(lowered));
	}
	return result;
}

ExprPtr ExpressionLowering::lower(const ExpressionNode& node) {
	if (auto it = m_values.constFind(&node); it != m_values.cend()) return it.value();
	ExprPtr result;
	switch (node.kind()) {
	case NodeKind::Literal: {
		const auto& literal = static_cast<const LiteralNode&>(node);
		if (literal.isString()) result = QSharedPointer<Literal>::create(literal.strValue());
		else if (literal.isFloat()) result = QSharedPointer<Literal>::create(Literal::floating(literal.floatValue()));
		else result = QSharedPointer<Literal>::create(literal.intValue());
		break;
	}
	case NodeKind::Variable: {
		const auto& source = static_cast<const VariableNode&>(node);
		auto variable = QSharedPointer<Variable>::create(source.name(), source.valueType());
		static_cast<VariableAccess&>(*variable) = source;
		for (const auto& index : source.indices()) {
			// Keep the AST for diagnostics. Executable indices can use the value
			// already proved and evaluated by the final typing pass.
			if (m_finalized && index && index->isInteger() && index->constantIndex.isValid()
				&& !index->markupTemplate && index->kind() != NodeKind::Literal) {
				auto literal = QSharedPointer<Literal>::create(index->constantIndex.value);
				literal->constantIndex = index->constantIndex;
				variable->addIndex(std::move(literal));
			} else {
				variable->addIndex(lower(index));
			}
		}
		if ((m_storage || m_snapshot) && !source.markupTemplate
			&& (VariableAccess::usesKey(source.accessKind) || source.accessKind == VariableAccess::AccessKind::System)) {
			const auto identity = source.accessKey.name ? source.accessKey
				: eravar::VariableKey{eravar::kGlobalScope, eravar::internName(source.name())};
			const auto key = std::pair{identity.packed(), asNumeric(source.valueType())};
			auto it = m_bindings.constFind(key);
			if (it == m_bindings.cend()) {
				auto cell = m_snapshot
					? (source.accessKey.name ? m_snapshot->cells.value(identity.packed())
											 : m_snapshot->namedCells.value(eravar::nameOf(identity.name)))
					: m_storage->bindCell(*variable);
				if (cell && cell->elementType != key.second) cell.reset();
				it = m_bindings.insert(key, std::move(cell));
			}
			if (*it && (*it)->kind == source.accessKind && (*it)->identity == source.accessKey) {
				variable->binding = *it;
			}
		}
		if (m_finalized && !source.markupTemplate) {
			QList<int> indices;
			bool fixed = true;
			for (const auto& index : variable->indices()) {
				if (!index || index->kind() != NodeKind::Literal || !index->isInteger()
					|| index->markupTemplate || index->constantIndex.isInvalid()) {
					fixed = false;
					break;
				}
				const qint64 value = static_cast<const Literal&>(*index).intValue();
				if ((source.isString() || source.valueType() == OperandType::Float) && !std::in_range<int>(value)) {
					fixed = false;
					break;
				}
				indices.append(static_cast<int>(value));
			}
			if (fixed) {
				if (variable->binding) {
					variable->fixedOffset = m_snapshot
						? VariableStorage::bindOffsetAtRevision(*variable->binding, indices, m_snapshot->geometryRevision)
						: m_storage->bindOffset(*variable->binding, indices);
				}
				variable->fixedIndices = std::move(indices);
			}
		}
		result = std::move(variable);
		break;
	}
	case NodeKind::BinaryOp: {
		const auto& source = static_cast<const BinaryOpNode&>(node);
		auto left = lower(source.left());
		auto right = lower(source.right());
		if (m_finalized && !node.markupTemplate && !node.constantIndex.isInvalid()) {
			const auto* a = plainStringLiteral(left);
			const auto* b = plainStringLiteral(right);
			if (a && b) {
				if (const auto equal = erastring::test(source.op().type(), a->strValue(), b->strValue())) {
					result = QSharedPointer<Literal>::create(qint64(*equal));
					break;
				}
			}
		}
		result = QSharedPointer<Binary>::create(std::move(left), source.op(), std::move(right));
		break;
	}
	case NodeKind::UnaryOp: {
		const auto& source = static_cast<const UnaryOpNode&>(node);
		result = QSharedPointer<Unary>::create(source.op(), lower(source.operand()), source.isPostfix());
		break;
	}
	case NodeKind::If: {
		const auto& source = static_cast<const IfNode&>(node);
		result = QSharedPointer<Select>::create(lower(source.condition()), lower(source.thenExpr()),
												lower(source.elseExpr()), source.valueType());
		break;
	}
	case NodeKind::Function: {
		const auto& source = static_cast<const FunctionNode&>(node);
		auto arguments = lower(source.arguments());
		if (m_finalized) {
			if (m_returnSummaries && source.isUserFunction())
				result = astanalysis::foldUserReturn(*m_returnSummaries, source, arguments);
			else result = inlineStringBuiltin(source, arguments);
			if (result) break;
		}
		auto call = QSharedPointer<Call>::create(source.name(), std::move(arguments), source.lookupName());
		call->setExtensionSpec(source.builtinSpec());
		call->setUserFunction(source.isUserFunction());
		call->setValueType(source.valueType());
		call->setArityError(source.arityError());
		if (source.literalRegex) call->literalRegex = *source.literalRegex;
		call->literalRegexPlainText = source.literalRegexPlainText;
		if (m_finalized && call->builtinOp() == BuiltinOp::StrFindU && !source.isUserFunction()
			&& source.arityError().isEmpty() && !source.markupTemplate && call->arguments().size() >= 2
			&& !source.isArgOmitted(1)) {
			// Reuse the skip table for long literal needles. Short searches can
			// use the original indexOf path without allocating a matcher.
			if (const auto* needle = plainStringLiteral(call->arguments().at(1)); needle && needle->strValue().size() >= 8)
				call->literalNeedle = std::make_unique<QStringMatcher>(needle->strValue());
		}
		QList<bool> references;
		for (int i = 0; i < source.arguments().size(); ++i) {
			if (source.isReferenceArgument(i)) {
				references.resize(i + 1, false);
				references[i] = true;
			}
			if (source.isArgOmitted(i)) call->markArgOmitted(i);
		}
		call->setReferenceArguments(std::move(references));
		result = std::move(call);
		break;
	}
	case NodeKind::StrForm: {
		const auto& source = static_cast<const StrFormNode&>(node);
		QList<FormFragment> parts;
		parts.reserve(source.parts().size());
		for (const auto& part : source.parts()) parts.append(lower(part));
		result = QSharedPointer<Form>::create(std::move(parts));
		break;
	}
	}
	result->constantIndex = node.constantIndex;
	if (node.constantIndex.isInvalid()) result->constantDivisionByZero = indexbounds::hasConstantDivisionByZero(node);
	// 装载期已校验的 AST 其 IR 同形：把结论带到根节点，运行期 evaluate() 不再重复校验。
	if (node.validatedAtLoad()) result->markValidatedAtLoad();
	// Register before lowering the alternate markup view, which can share operands.
	m_values.insert(&node, result);
	if (node.markupTemplate) result->markupTemplate = lower(*node.markupTemplate);
	return result;
}

} // namespace execution
