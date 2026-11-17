/*
 * emuera — runtime semantic inspection through the live interpreter.
 * Copyright (C) 2026 yigekuyou
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "dbus_debug.h"
#include "eraengine.h"
#include "ast/ast_builder.h"
#include "ast/expression_ast.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QThread>

namespace {
QString json(const QJsonObject& object) {
    return QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact));
}
QString failure(const QString& code, const QString& message) {
    return json({{"ok", false}, {"error", code}, {"message", message}});
}
void valueFields(QJsonObject& object, const QVariant& value) {
    if (isStringValue(value)) {
        object.insert("type", "string");
        object.insert("value", stringText(value));
    } else if (value.metaType().id() == QMetaType::Double) {
        object.insert("type", "real");
        object.insert("value", value.toDouble());
    } else {
        object.insert("type", "integer");
        object.insert("value", QString::number(value.toLongLong()));
    }
}
}

QString EraDBusDebug::inspectionError() const {
    if (!m_engine) return failure("no_engine", "No engine");
    if (QThread::currentThread() != m_engine->thread())
        return failure("wrong_thread", "Inspection must run on the engine thread");
    if (m_engine->isLoadingScripts()) return failure("loading", "Engine data is being loaded");
    return {};
}

QString EraDBusDebug::evalExpression(const QString& text) { return evaluate(text, false); }
QString EraDBusDebug::evalFunction(const QString& call) { return evaluate(call, true); }

QString EraDBusDebug::evaluate(const QString& text, bool functionOnly) {
    if (const QString error = inspectionError(); !error.isEmpty()) return error;
    auto* runner = m_engine->getScriptRunner();
    auto* table = m_engine->getParseTable();
    if (!runner || !table || !m_engine->getVariableStorage() || !m_engine->getProcessState())
        return failure("not_ready", "Engine not ready");
    if (!m_engine->getExpressionEvaluator()) return failure("no_evaluator", "No evaluator");
    // Continue includes a suspended event-loop slice. Never interleave a probe
    // with its scheduled continuation; waiting/halted/error states are inspectable.
    if (runner->isRunning() || m_engine->getProcessState()->isRunning())
        return failure("busy", "Interpreter must be waiting, halted or in error");
    QStringList errors;
    QSharedPointer<ExpressionNode> ast;
    const QVariant value = runner->runDiagnostic([&]() -> QVariant {
        ParseDiagnostics diagnostics;
        ast = table->runtimeExpression(text, diagnostics);
        if (!ast) {
            errors.append(QStringLiteral("Expression could not be parsed"));
            return {};
        }
        for (const auto& diagnostic : diagnostics.all()) {
            if (diagnostic.effect == DiagEffect::RejectLine) errors.append(diagnostic.message);
        }
        if (!errors.isEmpty()) return {};
        if (functionOnly && ast->kind() != NodeKind::Function) {
            errors.append(QStringLiteral("Expected a complete function call"));
            return {};
        }
        return m_engine->getExpressionEvaluator()->evaluate(*ast, m_engine->getVariableStorage(),
            m_engine->gameBaseData(), table->executionScopeId());
    }, errors);
    QJsonObject result{{"ok", errors.isEmpty() && value.isValid()}, {"source", text},
                       {"scope", table->executionScopeKey()}, {"sideEffects", "retained"}};
    if (ast) result.insert("ast", expressionAstDump(*ast));
    if (!errors.isEmpty() || !value.isValid()) {
        result.insert("error", ast ? "evaluation_error" : "parse_error");
        if (errors.isEmpty()) errors.append(QStringLiteral("Evaluator returned an invalid value"));
        result.insert("message", errors.join(QLatin1Char('\n')));
        result.insert("errors", QJsonArray::fromStringList(errors));
    } else valueFields(result, value);
    return json(result);
}

QString EraDBusDebug::inspectCommand(const QString& text) { return command(text, false); }
QString EraDBusDebug::executeCommand(const QString& text) { return command(text, true); }

QString EraDBusDebug::command(const QString& text, bool execute) {
    if (const QString error = inspectionError(); !error.isEmpty()) return error;
    if (text.contains(QLatin1Char('\n')) || text.contains(QLatin1Char('\r')))
        return failure("invalid_source", "Expected exactly one source line");
    auto* table = m_engine->getParseTable();
    auto* runner = m_engine->getScriptRunner();
    if (runner->isRunning() || m_engine->getProcessState()->isRunning())
        return failure("busy", "Interpreter must be waiting, halted or in error");
    ParseDiagnostics diagnostics;
    QStringList errors;
    LogicalLine line;
    QString restriction;
    const QVariant executed = runner->runDiagnostic([&]() -> QVariant {
        line = table->runtimeCommand(text, diagnostics);
        if (!line.isInstruction() || line.isError || !line.argument.typeOk) {
            errors.append(!line.errMes().isEmpty() ? line.errMes()
                : !line.argument.typeError.isEmpty() ? line.argument.typeError
                : QStringLiteral("Expected an instruction or assignment"));
        }
        if (line.assignOperator.isEmpty() && !AstBuilder::isKnownInstructionName(line.functionName))
            errors.append(QStringLiteral("Unknown instruction: ") + line.functionName);
        const auto policy = runner->diagnosticExecutionRestriction(line);
        restriction = runner->diagnosticCommandRestriction(line);
        // Stubs remain invalid inspections; context-dependent commands such as
        // WAIT are inspectable, with the same reason used during execution.
        if (policy.invalidForInspection || (execute && !restriction.isEmpty()))
            errors.append(restriction);
        if (!errors.isEmpty() || !execute) return false;
        return runner->executeDiagnosticCommand(line);
    }, errors);
    QJsonArray arguments;
    for (const Operand& operand : line.arguments) {
        QJsonObject arg{{"source", operand.raw}, {"omitted", operand.omitted}};
        if (operand.ast) arg.insert("ast", expressionAstDump(*operand.ast));
        arguments.append(arg);
    }
    QJsonArray messages;
    for (const auto& diagnostic : diagnostics.all()) messages.append(diagnostic.toString());
    if (execute && errors.isEmpty() && !executed.toBool())
        errors.append(QStringLiteral("Instruction execution returned false"));
    QJsonObject result{{"ok", errors.isEmpty()}, {"source", text},
                       {"instruction", line.functionName}, {"scope", line.scopeKey},
                       {"arguments", arguments}, {"diagnostics", messages},
                       {"executed", execute && errors.isEmpty()},
                       {"executable", errors.isEmpty() && restriction.isEmpty()},
                       {"restriction", restriction}};
    if (execute) {
        result.insert("sideEffects", "retained");
        result.insert("result", QString::number(m_engine->getVariableStorage()->getResult(0)));
        result.insert("results", m_engine->getVariableStorage()->getStringSlot("RESULTS", {0}, eravar::kGlobalScope).text);
    }
    if (!errors.isEmpty()) {
        result.insert("error", "command_error");
        result.insert("message", errors.join(QLatin1Char('\n')));
        result.insert("errors", QJsonArray::fromStringList(errors));
    }
    return json(result);
}
