/*
 * emuera — runtime semantic inspection through the live interpreter.
 * Copyright (C) 2026 yigekuyou
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "dbus_debug.h"
#include "eraengine.h"
#include "ast/build/ast_builder.h"
#include "ast/model/expression_ast.h"
#include "ast/model/print_template.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QThread>
#ifdef EMUERA_HAS_DBUS
#include <QDBusConnection>
#include <QDBusMessage>
#endif

namespace {
QString json(const QJsonObject& object) {
    return QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact));
}
QString failure(const QString& code, const QString& message) {
    return json({{"ok", false}, {"error", code}, {"message", message}});
}
QJsonArray diagnosticDetails(const QList<ScriptDiagnostic>& diagnostics) {
    QJsonArray entries;
    for (const auto& d : diagnostics) {
        entries.append(QJsonObject{{"code", d.code}, {"severity", QString::fromLatin1(diagSeverityName(d.severity))},
                                  {"message", d.message}, {"file", d.file}, {"line", d.line},
                                  {"column", d.column}, {"length", d.length}, {"source", d.snippet}});
    }
    return entries;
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

bool EraDBusDebug::postInspection(std::function<QString()> query) {
    if (!m_engine || QThread::currentThread() == m_engine->thread()) return false;
#ifdef EMUERA_HAS_DBUS
    if (calledFromDBus()) {
        setDelayedReply(true);
        const auto bus = connection();
        const auto request = message();
        QMetaObject::invokeMethod(m_engine, [bus, request, query = std::move(query)] {
            bus.send(request.createReply(query()));
        }, Qt::QueuedConnection);
        return true;
    }
#endif
    QMetaObject::invokeMethod(m_engine, [this, query = std::move(query)] {
        emit inspectionFinished(query());
    }, Qt::QueuedConnection);
    return true;
}

QString EraDBusDebug::inspectionError() const {
    if (!m_engine) return failure("no_engine", "No engine");
    if (m_engine->isLoadingScripts()) return failure("loading", "Engine data is being loaded");
    return {};
}

QString EraDBusDebug::evalExpression(const QString& text) {
    if (postInspection([this, text] { return evalExpression(text); })) return {};
    return evaluate(text, false);
}
QString EraDBusDebug::evalFunction(const QString& call) {
    if (postInspection([this, call] { return evalFunction(call); })) return {};
    return evaluate(call, true);
}

QString EraDBusDebug::semanticInspectionError() const {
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
    return {};
}

QString EraDBusDebug::evaluate(const QString& text, bool functionOnly) {
    if (const QString error = semanticInspectionError(); !error.isEmpty()) return error;
    auto* runner = m_engine->getScriptRunner();
    auto* table = m_engine->getParseTable();
    QStringList errors;
    QList<ScriptDiagnostic> runtimeDiagnostics;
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
    }, errors, &runtimeDiagnostics);
    QJsonObject result{{"ok", errors.isEmpty() && value.isValid()}, {"source", text},
                       {"runtimeDiagnostics", diagnosticDetails(runtimeDiagnostics)},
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

QString EraDBusDebug::inspectHtml(const QString& script, int sourceLine) {
    if (postInspection([this, script, sourceLine] { return inspectHtml(script, sourceLine); })) return {};
    if (const QString error = semanticInspectionError(); !error.isEmpty()) return error;
    const auto* table = m_engine->getParseTable();
    if (!table->isFinalized()) return failure("not_ready", "Script loading must be complete");
    if (script.isEmpty() || sourceLine < 1)
        return failure("invalid_location", "Expected a script and a 1-based ERB source line");

    const QString active = table->currentScript();
    const auto* data = table->script(active);
    if (!data || table->depth() == 0 || (active != script && data->path != script))
        return failure("inactive_frame", "The requested script must own the active frame");

    int targetPc = -1;
    for (int pc = 0; pc < data->rowCount(); ++pc) {
        if (data->sourceLineNumber(pc) != sourceLine) continue;
        if (targetPc >= 0) return failure("ambiguous_line", "Multiple loaded lines have this source location");
        targetPc = pc;
    }
    const auto* target = table->instructionAt(active, targetPc);
    if (!target) return failure("line_not_found", "No loaded line at this source location");
    if (!target->is("HTML_PRINT") && !target->is("HTML_PRINT_ISLAND"))
        return failure("not_html", "Expected HTML_PRINT or HTML_PRINT_ISLAND");
    auto* storage = m_engine->getVariableStorage();
    if (target->segmentStart < 0 || target->segmentStart != table->currentFunctionSegment()
        || target->scopeId != table->executionScopeId() || target->scopeId != storage->privateScopeId())
        return failure("inactive_frame", "The HTML instruction must belong to the active function scope");
    if (target->isError || !target->argument.typeOk || target->arguments.isEmpty() || !target->arguments.first().value)
        return failure("invalid_operand", "The loaded instruction has no valid HTML operand");

    const QJsonObject location{{"script", active}, {"file", target->position.filename}, {"line", sourceLine},
                               {"source", target->raw}};
    QJsonObject result = location;
    result.insert("instruction", target->functionName);
    result.insert("sideEffects", "retained");
    QStringList errors;
    const QVariant value = m_engine->getScriptRunner()->runDiagnostic([&] {
        return m_engine->getExpressionEvaluator()->evaluate(*target->arguments.first().value, storage,
                                                            m_engine->gameBaseData(), target->scopeId);
    }, errors);
    if (errors.isEmpty() && !isStringValue(value)) errors.append(QStringLiteral("Expected a string value"));
    result.insert("ok", errors.isEmpty());
    if (!errors.isEmpty()) {
        result.insert("error", "evaluation_error");
        result.insert("message", errors.join(QLatin1Char('\n')));
        return json(result);
    }
    // A tagged fragment carried by the value need not describe the final string.
    const auto markup = PrintTemplateCompiler::parseRuntimeMarkup(stringText(value));
    QJsonArray warnings;
    for (const QString& problem : markup.problems) {
        QJsonObject warning = location;
        warning.insert("message", problem);
        warnings.append(warning);
    }
    result.insert("warnings", warnings);
    return json(result);
}

QString EraDBusDebug::inspectCommand(const QString& text) {
    if (postInspection([this, text] { return inspectCommand(text); })) return {};
    return command(text, false);
}
QString EraDBusDebug::executeCommand(const QString& text) {
    if (postInspection([this, text] { return executeCommand(text); })) return {};
    return command(text, true);
}

QString EraDBusDebug::command(const QString& text, bool execute) {
    if (const QString error = inspectionError(); !error.isEmpty()) return error;
    if (text.contains(QLatin1Char('\n')) || text.contains(QLatin1Char('\r')))
        return failure("invalid_source", "Expected exactly one source line");
    auto* table = m_engine->getParseTable();
    auto* runner = m_engine->getScriptRunner();
    if (runner->isRunning() || m_engine->getProcessState()->isRunning())
        return failure("busy", "Interpreter must be waiting, halted or in error");
    ParseDiagnostics diagnostics;
    QList<ScriptDiagnostic> runtimeDiagnostics;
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
    }, errors, &runtimeDiagnostics);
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
                       {"runtimeDiagnostics", diagnosticDetails(runtimeDiagnostics)},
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
