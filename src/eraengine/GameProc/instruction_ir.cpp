/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "instruction_ir.h"
#include <algorithm>
#include <stdexcept>

namespace execution {
TokenType compoundAssignmentToken(const QString& op) {
    static const QHash<QString, TokenType> operators = {
        {"+=", TokenType::PLUS}, {"-=", TokenType::MINUS},
        {"*=", TokenType::MULTIPLY}, {"/=", TokenType::DIVIDE},
        {"%=", TokenType::MODULO}, {"&=", TokenType::BIT_AND},
        {"|=", TokenType::BIT_OR}, {"^=", TokenType::BIT_XOR},
        {"<<=", TokenType::SHIFT_LEFT}, {">>=", TokenType::SHIFT_RIGHT}
    };
    return operators.value(op, TokenType::UNKNOWN);
}

namespace {
const Literal* integerLiteral(const ExprPtr& expr) {
    return expr && !expr->markupTemplate && expr->kind() == NodeKind::Literal && expr->isInteger()
        ? static_cast<const Literal*>(expr.data()) : nullptr;
}

std::optional<Instruction::IntegerCompound> lowerIntegerCompound(const Instruction& line) {
    if (line.assignOperator.size() < 2 || line.assignOperator != line.functionName
        || line.arguments.size() != 2 || line.isError || !line.argument.typeOk) return {};
    const auto& lhs = line.arguments.at(0).value;
    const auto* rhs = integerLiteral(line.arguments.at(1).value);
    if (!rhs || !lhs || lhs->kind() != NodeKind::Variable || !lhs->isInteger()) return {};
    const auto& variable = static_cast<const Variable&>(*lhs);
    if (variable.readOnly) return {};
    const auto operation = compoundAssignmentToken(line.assignOperator);
    // Division and remainder keep their expression diagnostics.
    if (operation == TokenType::UNKNOWN || operation == TokenType::DIVIDE
        || operation == TokenType::MODULO) return {};
    QList<int> indices;
    indices.reserve(std::max(qsizetype(1), variable.indices().size()));
    for (const auto& expr : variable.indices()) {
        const auto* index = integerLiteral(expr);
        if (!index) return {};
        indices.append(static_cast<int>(index->intValue()));
    }
    if (indices.isEmpty()) indices.append(0);
    return Instruction::IntegerCompound{operation, rhs->intValue(), std::move(indices)};
}
} // namespace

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
    ExpressionLowering expressions;
    return lower(line, expressions);
}

Instruction Instruction::lower(const LogicalLine& line, ExpressionLowering& expressions) {
    expressions.beginInstruction();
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
    auto integerCompound = lowerIntegerCompound(result);
    if (integerCompound || !line.errMes().isEmpty() || !line.columnDefaults().isEmpty()
        || !line.printDataGroups().isEmpty() || line.staticCallee()) {
        result.details = std::make_shared<Details>(Details{
            line.errMes(), expressions.lower(line.columnDefaults()), line.printDataGroups(),
            line.staticCallee(), std::move(integerCompound)});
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
