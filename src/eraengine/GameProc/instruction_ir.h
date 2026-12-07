/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef ERAENGINE_GAMEPROC_INSTRUCTION_IR_H
#define ERAENGINE_GAMEPROC_INSTRUCTION_IR_H

#include "expression_ir.h"
#include "command_id.h"

namespace execution {

struct Argument {
    QString raw;
    bool isString = false;
    bool isVariable = false;
    bool omitted = false;
    ExprPtr value;
    std::optional<double> realValue;

    Argument() = default;
    explicit Argument(const QString& text) : raw(text) {}
};

QList<ExprPtr> statementArguments(const QList<Argument>&);
TokenType compoundAssignmentToken(const QString& op);

struct Arguments {
    QList<Argument> params;
    QList<ExprPtr> exprs;
    QString typeError;
    ArgKind kind = ArgKind::Raw;
    bool typeOk = true;
};

struct CaseTest {
    CaseClause::Kind kind;
    TokenType op;
    QString textA, textB;
    ExprPtr valueA, valueB;
    bool isSimpleStr;
    QString strLiteral;
};

struct PrintPlan {
    enum class Source : quint8 { Literal, Value, Values, Fragment, Template, Forms, CompiledForms };
    enum class Output : quint8 { None, Text, Plain, RightCell, LeftCell, Single, Continuing };
    Source source = Source::Literal;
    Output output = Output::None;
    bool newline : 1 = false;
    bool waitInput : 1 = false;
    bool defaultColor : 1 = false;
    bool kana : 1 = false;
    bool operandsValidated : 1 = false;
};

struct Instruction {
    ScriptPosition position;
    QString raw;
    QString functionName;
    QString labelName;
    QString ownerFunction;
    QString assignOperator;
    QString scopeKey;
    int segmentStart = -1;
    eravar::ScopeId scopeId = eravar::kGlobalScope;
    LineKind kind = LineKind::Null;
    ImageEffect imageEffect = ImageEffect::None;
    GuiAccess guiAccess = GuiAccess::None;
    eravar::VariableKey printPosition; // implicit GUI state key
    RunnerInstruction runnerInstruction = RunnerInstruction::Other;
    // 语句命令/运算符的分派 id（装载期由 functionName 查表一次，见 command_id.h）。
    BareCommand command = BareCommand::Other;
    PrintPlan print;
    InstructionToken instructionToken;
    bool isFunctionCall = false;
    bool conditionNeedsScope = false;
    bool conditionValidated = false;
    bool isError = false;
    bool skipDebugExecution = false;
    bool caseCacheReady = false;
    bool staticCallBound = false;

    QList<Argument> arguments;
    Arguments argument;
    QList<ExprPtr> assignmentValues;
    ExprPtr condition;
    QSharedPointer<Markup> printTemplate;
    QList<CaseTest> cases;

    struct IntegerCompound {
        TokenType operation;
        qint64 value;
        QList<int> indices;
    };

    struct StringAssignment {
        enum class Kind { Elide, SetWindowTitle };
        Kind kind;
        QString title;
    };

    struct HtmlVariant {
        QString text;
        QSharedPointer<const PrintTemplate> operations;
    };

    struct CompiledPrintForms {
        ExprPtr value;
        PrintFormsContext context;
    };

    struct Details {
        QString error;
        QList<ExprPtr> columnDefaults;
        QList<QList<int>> printDataGroups;
        const UserFunctionDecl* callee = nullptr;
        std::optional<IntegerCompound> integerCompound;
        std::optional<StringAssignment> stringAssignment;
        QSharedPointer<const PrintTemplate> htmlOperations;
        QList<HtmlVariant> htmlVariants;
        std::optional<CompiledPrintForms> compiledPrintForms;
    };
    std::shared_ptr<const Details> details;

    static Instruction lower(const LogicalLine&);
    static Instruction lower(const LogicalLine&, ExpressionLowering&, const StringAssignment* = nullptr,
                             const QList<HtmlVariant>& = {});
    // 空行/注释行的最小 IR：只带位置、行类别与段身份，不复制原文/名字/作用域文本。
    static Instruction lowerShell(const LogicalLine&);
    bool isInstruction() const { return kind == LineKind::Instruction; }
    bool is(const char* upperName) const {
        return isInstruction() && functionName == QLatin1String(upperName);
    }
    const QString& errMes() const;
    const QList<ExprPtr>& columnDefaults() const;
    const QList<QList<int>>& printDataGroups() const;
    const UserFunctionDecl* staticCallee() const { return details ? details->callee : nullptr; }
};

} // namespace execution
#endif
