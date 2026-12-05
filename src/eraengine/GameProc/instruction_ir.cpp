/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "instruction_ir.h"
#include "GameData/ast/ast_builder.h"
#include "GameData/ast/print_template.h"
#include <QCoreApplication>
#include <algorithm>
#include <stdexcept>
#include <utility>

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

QString validateLoweredStringAssignment(const Instruction& line) {
    if (line.assignOperator.isEmpty() || line.arguments.isEmpty()) return {};
    const auto& lhs = line.arguments.first().value;
    if (!lhs || !lhs->isString() || lhs->kind() != NodeKind::Variable) return {};
    const auto& variable = static_cast<const Variable&>(*lhs);
    for (const auto& index : variable.indices()) {
        if (const auto* literal = integerLiteral(index); literal && !std::in_range<int>(literal->intValue()))
            return QStringLiteral("字符串变量下标超出范围");
    }
    // Bare '=' has its own FORM operand. Legacy REF lines can also carry a
    // numeric assignment AST, which must not be validated as a string list.
    if (line.assignOperator == QLatin1String("=")) return {};
    const auto matches = [&](const ExprPtr& rhs) {
        if (!rhs || !rhs->isStaticallyTyped()) return true;
        return line.assignOperator == QLatin1String("*=") ? isNumeric(rhs->valueType()) : rhs->isString();
    };
    if (!line.assignmentValues.isEmpty()) {
        if (std::all_of(line.assignmentValues.cbegin(), line.assignmentValues.cend(), matches)) return {};
    } else if (line.arguments.size() < 2 || matches(line.arguments.at(1).value)) {
        return {};
    }
    return line.assignOperator != QLatin1String("*=")
        ? QCoreApplication::translate("ExecutionWarnings", "不能把数值赋给字符串变量")
        : QCoreApplication::translate("ExecutionWarnings", "字符串重复的右值必须是数值");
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
// Plain PRINT usually has the same operand in both AST views. Reuse the
// executable argument when it gives exactly the same text or evaluation.
std::optional<PrintPlan::Source> singlePrintOperand(const LogicalLine& line) {
    if (!line.printTemplate || line.printTemplate->parts.size() != 1 || line.arguments.size() != 1)
        return {};
    const auto& part = line.printTemplate->parts.first();
    const auto& arg = line.arguments.first();
    if (part.kind == PrintTemplatePart::Kind::Text
        && part.text == arg.raw && part.text.isNull() == arg.raw.isNull())
        return PrintPlan::Source::Literal;
    if (part.kind == PrintTemplatePart::Kind::Expression && part.expression && part.expression == arg.ast)
        return PrintPlan::Source::Value;
    return {};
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

Instruction Instruction::lower(const LogicalLine& line, ExpressionLowering& expressions,
                               const StringAssignment* stringAssignment, const QList<HtmlVariant>& htmlVariants) {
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
    result.imageEffect = instructionImageEffect(line);
    result.guiAccess = line.guiAccess();
    if (const auto* position = line.printPositionVariable()) result.printPosition = position->accessKey;
    result.caseCacheReady = line.caseCacheReady;
    result.staticCallBound = line.staticCallBound;
    if (stringAssignment) {
        auto details = std::make_shared<Details>();
        details->stringAssignment = *stringAssignment;
        result.details = std::move(details);
        return result;
    }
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
    QSharedPointer<const PrintTemplate> htmlOperations;
    const auto token = line.instructionToken;
    const bool printsHtml = token.keyword == InstructionKeyword::Html
        && (token.mode<HtmlKind>() == HtmlKind::Print || token.mode<HtmlKind>() == HtmlKind::Island);
    if (printsHtml && !line.isError && !line.arguments.isEmpty()) {
        const auto& source = line.arguments.first().ast;
        const CompiledPrintTemplate* literalTemplate = line.printTemplate.data();
        if (literalTemplate && !PrintTemplateCompiler::isFullyLiteral(*literalTemplate)) literalTemplate = nullptr;
        // String propagation can expose a literal after the original template was built.
        const bool literalOperand = source && source->kind() == NodeKind::Literal && source->isString();
        if (!literalTemplate && literalOperand && source->markupTemplate
            && PrintTemplateCompiler::isFullyLiteral(*source->markupTemplate))
            literalTemplate = source->markupTemplate.data();
        if (literalTemplate) {
            htmlOperations = QSharedPointer<PrintTemplate>::create(
                PrintTemplateCompiler::compileLiteral(*literalTemplate));
        } else if (literalOperand && !source->markupTemplate) {
            htmlOperations = QSharedPointer<PrintTemplate>::create(PrintTemplateCompiler::compileText(
                static_cast<const LiteralNode&>(*source).strValue()));
        }
    }
    const bool printsText = token.keyword == InstructionKeyword::Print && token.prefix != InstructionPrefix::Debug;
    const auto singleOperand = printsText ? singlePrintOperand(line) : std::nullopt;
    if (line.printTemplate && !printsHtml && !singleOperand)
        result.printTemplate = expressions.lower(*line.printTemplate);
    if (printsText) {
        const auto info = AstBuilder::printInfo(token);
        using Source = PrintPlan::Source;
        using Output = PrintPlan::Output;
        auto& print = result.print;
        const auto partCount = result.printTemplate ? result.printTemplate->parts.size() : 0;
        if (info.forms) print.source = Source::Forms;
        else if (singleOperand) print.source = *singleOperand;
        else if (partCount == 1) print.source = Source::Fragment;
        else if (partCount > 1) print.source = Source::Template;
        else if (info.mode == AstBuilder::PrintArgMode::PrintV) print.source = Source::Values;
        else if (info.mode != AstBuilder::PrintArgMode::Literal) print.source = Source::Value;

        if (info.plain) print.output = Output::Plain;
        else if (info.clearPad) print.output = info.padLeft ? Output::RightCell : Output::LeftCell;
        else if (info.single) print.output = Output::Single;
        else if (info.continueLine) print.output = Output::Continuing;
        else print.output = Output::Text;
        print.newline = info.newline;
        print.waitInput = info.waitInput && !info.single;
        print.defaultColor = info.debug;
        print.kana = info.kana;

        // An invalid expression stays on the regular evaluation path for its diagnostic.
        if (!info.forms && !line.isError && line.argument.typeOk) {
            const auto valid = [](const ExprPtr& value) {
                return !value || validateExpression(*value).isEmpty();
            };
            if (partCount > 0) {
                print.operandsValidated = std::ranges::all_of(result.printTemplate->parts,
                    [&](const MarkupFragment& part) {
                        return part.kind != PrintTemplatePart::Kind::Expression || valid(part.expression);
                    });
            } else {
                print.operandsValidated = std::ranges::all_of(result.arguments,
                    [&](const Argument& arg) { return valid(arg.value); });
            }
        }
    }
    result.cases.reserve(line.caseCache.size());
    for (const auto& clause : line.caseCache) {
        result.cases.append({clause.kind, clause.op, clause.textA, clause.textB,
            expressions.lower(clause.astA), expressions.lower(clause.astB), clause.isSimpleStr, clause.strLiteral});
    }
    if (result.argument.typeOk) {
        const QString error = validateLoweredStringAssignment(result);
        if (!error.isEmpty()) {
            result.argument.typeOk = false;
            result.argument.typeError = error;
        }
    }
    auto integerCompound = lowerIntegerCompound(result);
    const bool useHtmlVariants = printsHtml && !line.isError && !htmlOperations && !htmlVariants.isEmpty();
    if (htmlOperations || useHtmlVariants || integerCompound || !line.errMes().isEmpty()
        || !line.columnDefaults().isEmpty() || !line.printDataGroups().isEmpty() || line.staticCallee()) {
        result.details = std::make_shared<Details>(Details{
            line.errMes(), expressions.lower(line.columnDefaults()), line.printDataGroups(),
            line.staticCallee(), std::move(integerCompound), std::nullopt, std::move(htmlOperations),
            useHtmlVariants ? htmlVariants : QList<HtmlVariant>{}});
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
