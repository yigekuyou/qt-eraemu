/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "instruction_ir.h"
#include <stdexcept>

namespace execution {
QList<ExprPtr> statementArguments(const QList<Argument>& operands) {
    QList<ExprPtr> args;
    args.reserve(operands.size());
    bool fieldEmpty = true;
    for (const auto& operand : operands) {
        if (!operand.isString && operand.raw == QLatin1String(",")) {
            if (fieldEmpty) args.append(ExprPtr{});
            fieldEmpty = true;
        } else if (operand.isString || operand.raw != QLatin1String(":")) {
            if (!operand.omitted && !operand.value)
                throw std::runtime_error("Extension operand has no load-time AST");
            args.append(operand.omitted ? ExprPtr{} : operand.value);
            fieldEmpty = false;
        }
    }
    return args;
}

Instruction Instruction::lower(const LogicalLine& line) {
    Instruction result;
    result.position = line.position;
    result.raw = line.raw;
    result.functionName = line.functionName;
    result.labelName = line.labelName;
    result.ownerFunction = line.ownerFunction;
    result.assignOperator = line.assignOperator;
    result.scopeKey = line.scopeKey;
    result.segmentStart = line.segmentStart;
    result.scopeId = line.scopeId;
    result.kind = line.kind;
    result.runnerInstruction = line.runnerInstruction;
    result.instructionToken = line.instructionToken;
    result.isFunctionCall = line.isFunctionCall;
    result.conditionNeedsScope = line.conditionNeedsScope;
    result.conditionValidated = line.conditionValidated;
    result.isError = line.isError;
    result.skipDebugExecution = line.skipDebugExecution;
    result.caseCacheReady = line.caseCacheReady;
    result.staticCallBound = line.staticCallBound;
    ExpressionLowering expressions;
    const auto lowerArgs = [&](const QList<Operand>& args) {
        QList<Argument> result;
        result.reserve(args.size());
        for (const auto& source : args) {
            Argument arg(source.raw);
            arg.isString = source.isString;
            arg.isVariable = source.isVariable;
            arg.omitted = source.omitted;
            arg.value = expressions.lower(source.ast);
            arg.realValue = source.realValue;
            result.append(std::move(arg));
        }
        return result;
    };
    result.arguments = lowerArgs(line.arguments);
    result.argument = {lowerArgs(line.argument.params), expressions.lower(line.argument.exprs),
                       line.argument.typeError, line.argument.kind, line.argument.typeOk};
    result.assignmentValues = expressions.lower(line.assignmentAsts);
    result.condition = expressions.lower(line.condition);
    if (line.printTemplate) result.printTemplate = expressions.lower(*line.printTemplate);
    result.cases.reserve(line.caseCache.size());
    for (const auto& clause : line.caseCache) {
        result.cases.append({clause.kind, clause.op, clause.textA, clause.textB,
            expressions.lower(clause.astA), expressions.lower(clause.astB), clause.isSimpleStr, clause.strLiteral});
    }
    if (!line.errMes().isEmpty() || !line.columnDefaults().isEmpty()
        || !line.printDataGroups().isEmpty() || line.staticCallee()) {
        result.details = std::make_shared<Details>(Details{
            line.errMes(), expressions.lower(line.columnDefaults()), line.printDataGroups(), line.staticCallee()});
    }
    return result;
}

const QString& Instruction::errMes() const {
    static const QString empty;
    return details ? details->error : empty;
}

const QList<ExprPtr>& Instruction::columnDefaults() const {
    static const QList<ExprPtr> empty;
    return details ? details->columnDefaults : empty;
}

const QList<QList<int>>& Instruction::printDataGroups() const {
    static const QList<QList<int>> empty;
    return details ? details->printDataGroups : empty;
}
} // namespace execution
