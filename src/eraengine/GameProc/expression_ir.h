/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef ERAENGINE_GAMEPROC_EXPRESSION_IR_H
#define ERAENGINE_GAMEPROC_EXPRESSION_IR_H

#include "image_effect.h"

#include <QStringMatcher>
#include <memory>

class VariableStorage;
namespace astanalysis { struct ReturnSummary; }

namespace execution {

// Shared storage identity and live container cache for finalized IR operands.
struct CellBinding {
	QString key;
	eravar::VariableKey identity;
	eravar::VariableKey resolvedIdentity;
	VariableAccess::AccessKind kind;
	OperandType elementType;
	int rank;
	const VariableStorage* storage;
	quint64 revision;
	const void* memberCells = nullptr;
	std::optional<SlotGeometry> geometry;
	quint64 geometryRevision = 0;
	mutable const void* globalCells = nullptr;
	mutable quint64 slotRevision = 0;
	// 「形参 / REF 别名 / 局部别名」三张按名遮蔽表的变更世代（VariableStorage 持有计数器）。
	// 绑定创建时该键一定没有被遮蔽，所以世代没变就等于一定仍然干净：
	// bindingIsLive 由此从每次访问 3 次哈希降到 1 次整数比较。
	mutable quint64 nameGeneration = 0;
	// 声明形状的元素数（1 维字符串写的边界）：-1 = 未查询，-2 = 无声明。
	// 声明在装载期定型，运行期新增变量会推进 revision 并重建绑定。
	mutable int declaredElements = -1;
};

// Only load-time binding metadata is read by the compiler. The live cell
// cache inside each binding is used exclusively by the interpreter.
struct CellBindingSnapshot {
	QHash<quint64, QSharedPointer<const CellBinding>> cells;
	QHash<QString, QSharedPointer<const CellBinding>> namedCells; // Keyless system and floating-point frame slots
	quint64 geometryRevision = 0;
};

// Value operations and their operands, with a separate lifetime from the parser.
// Inputs are evaluated on demand to preserve REF, deferred args and short circuiting.
class Expr {
public:
	virtual ~Expr() = default;
	[[nodiscard]] virtual QString toString() const = 0;
	NodeKind kind() const { return m_op; }
	OperandType valueType() const { return m_type; }
	bool isInteger() const { return valueType() == OperandType::Int; }
	bool isString() const { return valueType() == OperandType::Str; }
	bool isStaticallyTyped() const { return isKnown(valueType()); }
	QSharedPointer<MarkupProgram<Expr>> markupTemplate;
	indexbounds::ConstantIndex constantIndex;
	bool constantDivisionByZero = false; // only consulted for invalid constant indices

	// 装载期结构校验结论（见 ExpressionNode::validatedAtLoad）：Lowering 从已校验的
	// AST 复制到 IR 根节点；运行期 evaluate() 据此跳过 validateExpression 的整树遍历。
	[[nodiscard]] bool validatedAtLoad() const noexcept { return m_validated; }
	void markValidatedAtLoad() const noexcept { m_validated = true; }

protected:
	Expr(NodeKind op, OperandType type) : m_op(op), m_type(type) {}
	NodeKind m_op;
	OperandType m_type;
	mutable bool m_validated = false;
};

using ExprPtr = QSharedPointer<Expr>;
using FormFragment = FormPart<Expr>;
using Markup = MarkupProgram<Expr>;
using MarkupFragment = MarkupPart<Expr>;

class Literal final : public Expr {
public:
	explicit Literal(qint64 value) : Expr(NodeKind::Literal, OperandType::Int), m_int(value) {}
	explicit Literal(const QString& value) : Expr(NodeKind::Literal, OperandType::Str), m_text(value) {}
	static Literal floating(double value);
	QString toString() const override;
	bool isFloat() const { return valueType() == OperandType::Float; }
	double floatValue() const { return m_float; }
	qint64 intValue() const { return m_int; }
	const QString& strValue() const { return m_text; }

private:
	qint64 m_int = 0;
	double m_float = 0.0;
	QString m_text;
};

class Variable final : public Expr, public VariableAccess {
public:
	explicit Variable(const QString& name, OperandType type = OperandType::Int)
		: Expr(NodeKind::Variable, type), m_name(name) {}
	QString toString() const override;
	const QString& name() const { return m_name; }
	void setValueType(OperandType type) { m_type = type; }
	bool isArray() const { return !m_indices.isEmpty(); }
	const QList<ExprPtr>& indices() const { return m_indices; }
	void addIndex(ExprPtr index) {
		m_indices.append(std::move(index));
		fixedIndices.reset();
		fixedOffset.reset();
	}
	void setIndices(QList<ExprPtr> indices) {
		m_indices = std::move(indices);
		fixedIndices.reset();
		fixedOffset.reset();
	}
	QSharedPointer<const CellBinding> binding;
	std::optional<QList<int>> fixedIndices;
	std::optional<qint64> fixedOffset;

private:
	QString m_name;
	QList<ExprPtr> m_indices;
};

class Binary final : public Expr {
public:
	Binary(ExprPtr left, const ExpressionToken& op, ExprPtr right);
	QString toString() const override;
	const ExprPtr& left() const { return m_left; }
	const ExprPtr& right() const { return m_right; }
	const ExpressionToken& op() const { return m_operator; }
	bool typesValid() const { return m_typesValid; }

private:
	ExprPtr m_left, m_right;
	ExpressionToken m_operator;
	bool m_typesValid;
};

inline const Binary* stringConcat(const Expr& expression) {
	if (expression.kind() != NodeKind::BinaryOp || !expression.isString() || expression.markupTemplate)
		return nullptr;
	const auto& binary = static_cast<const Binary&>(expression);
	return binary.op().type() == TokenType::PLUS && binary.left()->isString() && binary.right()->isString()
		? &binary : nullptr;
}

class Unary final : public Expr {
public:
	Unary(const ExpressionToken& op, ExprPtr input, bool postfix = false);
	QString toString() const override;
	const ExprPtr& operand() const { return m_input; }
	const ExpressionToken& op() const { return m_operator; }
	bool isPostfix() const { return m_postfix; }
	bool typesValid() const { return m_typesValid; }

private:
	ExprPtr m_input;
	ExpressionToken m_operator;
	bool m_postfix, m_typesValid;
};

class Select final : public Expr {
public:
	Select(ExprPtr condition, ExprPtr whenTrue, ExprPtr whenFalse, OperandType type)
		: Expr(NodeKind::If, type), m_condition(std::move(condition)),
		  m_whenTrue(std::move(whenTrue)), m_whenFalse(std::move(whenFalse)) {}
	QString toString() const override;
	const ExprPtr& condition() const { return m_condition; }
	const ExprPtr& thenExpr() const { return m_whenTrue; }
	const ExprPtr& elseExpr() const { return m_whenFalse; }

private:
	ExprPtr m_condition, m_whenTrue, m_whenFalse;
};

class Form final : public Expr {
public:
	explicit Form(QList<FormFragment> parts) : Expr(NodeKind::StrForm, OperandType::Str), m_parts(std::move(parts)) {}
	QString toString() const override;
	const QList<FormFragment>& parts() const { return m_parts; }

private:
	QList<FormFragment> m_parts;
};

class Call final : public Expr {
public:
	Call(const QString& name, QList<ExprPtr> args, const QString& lookupName = {})
		: Expr(NodeKind::Function, OperandType::Int), m_name(name),
		  m_lookupName(lookupName.isEmpty() ? name.toUpper() : lookupName),
		  m_args(std::move(args)) {}
	QString toString() const override;
	const QString& name() const { return m_name; }
	const QString& lookupName() const { return m_lookupName; }
	const QList<ExprPtr>& arguments() const { return m_args; }
	const QString& arityError() const { return m_error; }
	void setArityError(const QString& error) { m_error = error; }
	bool isBuiltin() const { return m_spec != nullptr; }
	const BuiltinFunctionSpec* builtinSpec() const { return m_spec; }
	BuiltinOp builtinOp() const { return m_spec ? m_spec->op : BuiltinOp::None; }
	ImageEffect imageEffect() const { return m_imageEffect; }
	void setBuiltinIndex(int i) { setExtensionSpec(&kBuiltinFunctions[i]); }
	void setExtensionSpec(const BuiltinFunctionSpec* spec) {
		m_spec = spec;
		m_imageEffect = builtinImageEffect(builtinOp());
	}
	void setValueType(OperandType type) { m_type = type; }
	bool isUserFunction() const { return m_userFunction; }
	void setUserFunction(bool value) { m_userFunction = value; }
	bool isReferenceArgument(int index) const { return m_references.value(index); }
	void setReferenceArguments(QList<bool> refs) { m_references = std::move(refs); }
	bool isArgOmitted(int index) const { return m_omitted.value(index); }
	void markArgOmitted(int index);
	std::optional<QRegularExpression> literalRegex;
	// literalRegex 是纯字面模式（无正则元字符）：STRCOUNT 可直接按字面串计数。
	bool literalRegexPlainText = false;
	std::unique_ptr<const QStringMatcher> literalNeedle;

private:
	QString m_name, m_lookupName;
	QList<ExprPtr> m_args;
	QString m_error;
	QList<bool> m_references, m_omitted;
	const BuiltinFunctionSpec* m_spec = nullptr;
	ImageEffect m_imageEffect = ImageEffect::None;
	bool m_userFunction = false;
};

// The cache is local to a single instruction. The same parsed operand can appear
// in several argument views and in both views of one print template.
class ExpressionLowering {
public:
	ExpressionLowering() = default;
	explicit ExpressionLowering(const VariableStorage* storage) : m_storage(storage), m_finalized(true) {}
	explicit ExpressionLowering(const CellBindingSnapshot& bindings)
		: m_snapshot(&bindings), m_finalized(true) {}
	void beginInstruction() { m_values.clear(); }
	void setReturnSummaries(const QHash<QString, astanalysis::ReturnSummary>& summaries) {
		m_returnSummaries = &summaries;
	}
	ExprPtr lower(const ExpressionNode&);
	ExprPtr lower(const QSharedPointer<ExpressionNode>& node) { return node ? lower(*node) : ExprPtr{}; }
	QList<ExprPtr> lower(const QList<QSharedPointer<ExpressionNode>>&);
	QSharedPointer<Markup> lower(const CompiledPrintTemplate&);

private:
	FormFragment lower(const StrFormPart&);
	QHash<const ExpressionNode*, ExprPtr> m_values;
	QHash<std::pair<quint64, OperandType>, QSharedPointer<const CellBinding>> m_bindings;
	const VariableStorage* m_storage = nullptr;
	const CellBindingSnapshot* m_snapshot = nullptr;
	bool m_finalized = false;
	const QHash<QString, astanalysis::ReturnSummary>* m_returnSummaries = nullptr;
};

QString validateExpression(const Expr&, bool requireIndices = true);
OperandType resolvedFunctionReturnType(const FunctionResolution&, const QList<ExprPtr>&);

} // namespace execution
#endif
