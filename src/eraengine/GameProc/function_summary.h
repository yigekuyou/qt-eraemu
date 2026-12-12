/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef ERAENGINE_GAMEPROC_FUNCTION_SUMMARY_H
#define ERAENGINE_GAMEPROC_FUNCTION_SUMMARY_H

#include "expression_ir.h"

#include <QSet>

namespace astanalysis {

// Owned SSA values. A Parameter denotes an incoming by-value binding by
// signature position. Select joins return values from two CFG successors.
struct ReturnValue {
	enum class Kind : quint8 { Literal, Parameter, Unary, Binary, Select, Call };
	using Ptr = QSharedPointer<const ReturnValue>;
	Kind kind;
	OperandType type;
	QVariant literal;
	int parameter = -1;
	TokenType token = TokenType::UNKNOWN;
	QString callee;
	QList<Ptr> inputs;
};

struct ReturnSummary {
	struct Parameter {
		OperandType type;
		QVariant defaultValue;
		bool reference;
		bool referenceByName;
	};
	OperandType type = OperandType::Unknown;
	QList<Parameter> parameters;
	ReturnValue::Ptr value; // null if a reachable exit cannot be represented
	bool foldable = false; // eligible for constant-argument evaluation, which can still fail
};

struct GlobalEffectSummary {
	QSet<QString> reads;
	QSet<QString> writes;
	bool unknownStorage = false;
	bool hostEffects = false;
	bool readsReference = false; // local alias access, not a proven global name
	bool writesReference = false;

	[[nodiscard]] bool pure() const {
		return !unknownStorage && !hostEffects && reads.isEmpty() && writes.isEmpty()
			&& !readsReference && !writesReference;
	}
};

using ReturnSummaryMap = QHash<QString, ReturnSummary>;
execution::ExprPtr foldUserReturn(const ReturnSummaryMap&, const FunctionNode&, const QList<execution::ExprPtr>&);

} // namespace astanalysis

#endif
