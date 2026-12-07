/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "instruction_ir.h"
#include "GameData/ast/ast_builder.h"
#include "GameData/ast/print_template.h"
#include "command_id.h"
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

// 反向表（id -> 原文）是**唯一**一份名单。-Wall -Wextra -Werror 的 -Wswitch 要求
// 每个枚举值都在这里出现，所以「加了 id 忘了名字」编译不过；前向哈希由这张表构建，
// 两张表不可能彼此漂移（见 test_command_id 的双向对照）。
const char* bareCommandName(BareCommand cmd)
{
    switch (cmd) {
    case BareCommand::Other: case BareCommand::Count: return nullptr;
    case BareCommand::Assign: return "=";
    case BareCommand::FormAssign: return "'=";
    case BareCommand::PlusAssign: return "+=";
    case BareCommand::MinusAssign: return "-=";
    case BareCommand::MulAssign: return "*=";
    case BareCommand::DivAssign: return "/=";
    case BareCommand::ModAssign: return "%=";
    case BareCommand::BitAndAssign: return "&=";
    case BareCommand::BitOrAssign: return "|=";
    case BareCommand::BitXorAssign: return "^=";
    case BareCommand::ShlAssign: return "<<=";
    case BareCommand::ShrAssign: return ">>=";
    case BareCommand::Inc: return "++";
    case BareCommand::Dec: return "--";
    case BareCommand::Plus: return "+";
    case BareCommand::Minus: return "-";
    case BareCommand::Mul: return "*";
    case BareCommand::Div: return "/";
    case BareCommand::Mod: return "%";
    case BareCommand::ADDCHARA: return "ADDCHARA";
    case BareCommand::ADDSPCHARA: return "ADDSPCHARA";
    case BareCommand::ADDVOIDCHARA: return "ADDVOIDCHARA";
    case BareCommand::ADDDEFCHARA: return "ADDDEFCHARA";
    case BareCommand::DELCHARA: return "DELCHARA";
    case BareCommand::DELALLCHARA: return "DELALLCHARA";
    case BareCommand::ALIGNMENT: return "ALIGNMENT";
    case BareCommand::ARGS: return "ARGS";
    case BareCommand::ASSERT: return "ASSERT";
    case BareCommand::BAR: return "BAR";
    case BareCommand::BARL: return "BARL";
    case BareCommand::CHKDATA: return "CHKDATA";
    case BareCommand::CLEARLINE: return "CLEARLINE";
    case BareCommand::CLEARTEXTBOX: return "CLEARTEXTBOX";
    case BareCommand::CUPCHECK: return "CUPCHECK";
    case BareCommand::CVARSET: return "CVARSET";
    case BareCommand::DATA: return "DATA";
    case BareCommand::DATAFORM: return "DATAFORM";
    case BareCommand::DATALIST: return "DATALIST";
    case BareCommand::DELDATA: return "DELDATA";
    case BareCommand::ENCODETOUNI: return "ENCODETOUNI";
    case BareCommand::ENDDATA: return "ENDDATA";
    case BareCommand::ENDLIST: return "ENDLIST";
    case BareCommand::ENDNOSKIP: return "ENDNOSKIP";
    case BareCommand::FORCEKANA: return "FORCEKANA";
    case BareCommand::GETTIME: return "GETTIME";
    case BareCommand::HTML_TAGSPLIT: return "HTML_TAGSPLIT";
    case BareCommand::LOCALS: return "LOCALS";
    case BareCommand::NOSKIP: return "NOSKIP";
    case BareCommand::OUTPUTLOG: return "OUTPUTLOG";
    case BareCommand::POWER: return "POWER";
    case BareCommand::PRINT_ABL: return "PRINT_ABL";
    case BareCommand::PRINT_EXP: return "PRINT_EXP";
    case BareCommand::PRINT_ITEM: return "PRINT_ITEM";
    case BareCommand::PRINT_MARK: return "PRINT_MARK";
    case BareCommand::PRINT_PALAM: return "PRINT_PALAM";
    case BareCommand::PRINT_SHOPITEM: return "PRINT_SHOPITEM";
    case BareCommand::PRINT_TALENT: return "PRINT_TALENT";
    case BareCommand::PRINTCPERLINE: return "PRINTCPERLINE";
    case BareCommand::RANDOMIZE: return "RANDOMIZE";
    case BareCommand::REDRAW: return "REDRAW";
    case BareCommand::REF: return "REF";
    case BareCommand::REFBYNAME: return "REFBYNAME";
    case BareCommand::REUSELASTLINE: return "REUSELASTLINE";
    case BareCommand::SAVENOS: return "SAVENOS";
    case BareCommand::SET: return "SET";
    case BareCommand::SETS: return "SETS";
    case BareCommand::SKIPDISP: return "SKIPDISP";
    case BareCommand::SORTCHARA: return "SORTCHARA";
    case BareCommand::SPLIT: return "SPLIT";
    case BareCommand::TIMES: return "TIMES";
    case BareCommand::UPCHECK: return "UPCHECK";
    case BareCommand::VARI: return "VARI";
    case BareCommand::VARS: return "VARS";
    case BareCommand::VARSET: return "VARSET";
    case BareCommand::VAR_SET: return "VAR_SET";
    }
    return nullptr;
}

namespace {
const QHash<QString, BareCommand>& bareCommandTable()
{
    static const QHash<QString, BareCommand> table = [] {
        QHash<QString, BareCommand> map;
        for (int i = 1; i < static_cast<int>(BareCommand::Count); ++i) {
            const auto cmd = static_cast<BareCommand>(i);
            const char* name = bareCommandName(cmd);
            // Count 是哨兵，不参与建表；其余 id 必有名字（switch 已穷尽）。
            if (name) map.insert(QString::fromUtf8(name), cmd);
        }
        return map;
    }();
    return table;
}
} // namespace

BareCommand bareCommandOf(const QString& name)
{
    const auto& table = bareCommandTable();
    const auto it = table.constFind(name);
    return it == table.constEnd() ? BareCommand::Other : it.value();
}

Instruction Instruction::lowerShell(const LogicalLine& line) {
    // 只复制运行期真会用到的事实：
    //   position —— 诊断/追踪的行号；kind —— executeLine 的非命令文分支；
    //   scopeId/segmentStart —— 换段时同步私有作用域；runnerInstruction/instructionToken
    //   —— 结构行（IF/ENDIF 等）的分派与配对查询。
    // 原文 raw、functionName/labelName/ownerFunction/assignOperator/scopeKey 留空：
    // 空行与注释没有任何按名分派，文本只会让 IR 永久持有整个源文件。
    Instruction result;
    result.position = line.position;
    result.kind = line.kind;
    result.scopeId = line.scopeId;
    result.segmentStart = line.segmentStart;
    result.runnerInstruction = line.runnerInstruction;
    result.instructionToken = line.instructionToken;
    return result;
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
    result.command = bareCommandOf(line.functionName);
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
    std::optional<CompiledPrintForms> compiledPrintForms;
    if (printsText) {
        const auto info = AstBuilder::printInfo(token);
        using Source = PrintPlan::Source;
        using Output = PrintPlan::Output;
        auto& print = result.print;
        const auto partCount = result.printTemplate ? result.printTemplate->parts.size() : 0;
        if (const auto* prepared = line.preparedPrintForms()) {
            if (prepared->context) {
                print.source = Source::CompiledForms;
                compiledPrintForms = CompiledPrintForms{expressions.lower(prepared->ast), *prepared->context};
            } else {
                print.source = Source::Literal;
                result.arguments.first().raw = static_cast<const LiteralNode&>(*prepared->ast).strValue();
                result.arguments.first().value.clear();
            }
        } else if (info.forms) print.source = Source::Forms;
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
    if (htmlOperations || useHtmlVariants || compiledPrintForms || integerCompound || !line.errMes().isEmpty()
        || !line.columnDefaults().isEmpty() || !line.printDataGroups().isEmpty() || line.staticCallee()) {
        result.details = std::make_shared<Details>(Details{
            line.errMes(), expressions.lower(line.columnDefaults()), line.printDataGroups(),
            line.staticCallee(), std::move(integerCompound), std::nullopt, std::move(htmlOperations),
            useHtmlVariants ? htmlVariants : QList<HtmlVariant>{}, std::move(compiledPrintForms)});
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
