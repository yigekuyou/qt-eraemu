/*
 * emuera — live debugger semantic and CSV inspection contracts.
 * Copyright (C) 2026 yigekuyou
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QTemporaryDir>
#include <cstdio>

#include "ast/expression_evaluator.h"
#include "console_backend.h"
#include "dbus_debug.h"
#include "era_parse_table.h"
#include "eraengine.h"
#include "execution_engine.h"
#include "process_state.h"
#include "script_runner.h"
#include "system_state_machine.h"
#include "variable_storage.h"

namespace {
int failures = 0;

// Do not use assert/Q_ASSERT or qDebug: these checks must run in Release too.
void check(bool condition, const QString& message) {
    if (!condition) {
        std::fprintf(stderr, "[FAIL] %s\n", qPrintable(message));
        ++failures;
    }
}

QJsonObject reply(const QString& text) {
    QJsonParseError error;
    const auto document = QJsonDocument::fromJson(text.toUtf8(), &error);
    check(error.error == QJsonParseError::NoError && document.isObject(),
          "Expected a JSON object: " + text);
    const auto object = document.object();
    check(object.value("ok").isBool(), "Reply has a boolean ok: " + text);
    return object;
}

QJsonObject success(const QString& text) {
    auto object = reply(text);
    check(object.value("ok").toBool(), "Expected success: " + text);
    return object;
}

void failure(const QString& text, const QString& code = {}) {
    const auto object = reply(text);
    check(object.value("ok").isBool() && !object.value("ok").toBool(),
          "Expected failure: " + text);
    check(object.value("error").isString() && !object.value("error").toString().isEmpty()
              && object.value("message").isString() && !object.value("message").toString().isEmpty(),
          "Failures have an error code and useful message: " + text);
    if (!code.isEmpty()) check(object.value("error").toString() == code, "Expected " + code + ": " + text);
}

void value(const QString& text, const QString& type, const QString& expected) {
    const auto object = success(text);
    check(object.value("type").toString() == type, "Expected type " + type + ": " + text);
    check(object.value("value").isString() && object.value("value").toString() == expected,
          "Expected exact string value " + expected + ": " + text);
}

bool writeFile(const QString& path, const QString& text) {
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) return false;
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
    const QByteArray bytes = text.toUtf8();
    return file.write(bytes) == bytes.size();
}

struct PendingInput {
    EraEngine& engine;
    EraDBusDebug& debug;
    QString state;
    QString stack;
    QString generation;
    QString kind;
    bool waiting;
    bool error;
    bool buttons;

    PendingInput(EraEngine& e, EraDBusDebug& d)
        : engine(e), debug(d), state(d.state()), stack(d.stack()), generation(d.genState()),
          kind(e.getConsole()->inputKind()), waiting(e.getConsole()->waitingInput()),
          error(e.hasError()), buttons(e.getConsole()->acceptsIntegerButtons()) {}

    void unchanged(const QString& context) const {
        check(debug.state() == state, context + ": interpreter position/state restored");
        check(debug.stack() == stack, context + ": nested call stack restored");
        check(debug.genState() == generation, context + ": button generations preserved");
        check(engine.getConsole()->waitingInput() == waiting
                  && engine.getConsole()->inputKind() == kind
                  && engine.getConsole()->acceptsIntegerButtons() == buttons,
              context + ": pending input preserved");
        check(engine.hasError() == error, context + ": error indicator preserved");
    }
};

void semanticInspection() {
    EraEngine engine;
    engine.getSystemStateMachine()->setPacingEnabled(false);
    auto* table = engine.getParseTable();
    const QString script = "DEBUG_SEMANTICS.ERB";
    const QStringList restrictedCommands{
        "QUIT_AND_RESTART", "LOADDATA 0", "LOADGAME", "BEGIN TITLE", "INPUTS",
        "AWAIT 1", "PRINTW probe", "LOADGLOBAL", "RESETDATA"
    };
    QStringList source{
        "@SYSTEM_TITLE", "CALL OUTER", "WAIT",
        "@OUTER", "#DIM DYNAMIC PRIVATE_VALUE = 40", "CALL ASK", "FLAG:91 = 1", "RETURN",
        "@ASK", "#DIM DYNAMIC PRIVATE_VALUE = 17", "FLAG:1 = 6", "STR:1 '= \"ready\"",
        "PRINTL [7] continue", "INPUT", "FLAG:90 = RESULT", "FLAG:92 = PRIVATE_VALUE", "RETURN",
        "@INNER(PROBE_ARG)", "#FUNCTION", "#DIM DYNAMIC PROBE_ARG", "#DIM DYNAMIC PRIVATE_VALUE = 3",
        "RETURNF PROBE_ARG + PRIVATE_VALUE",
        "@NESTED(PROBE_ARG)", "#FUNCTION", "#DIM DYNAMIC PROBE_ARG", "#DIM DYNAMIC PRIVATE_VALUE = 5",
        "RETURNF INNER(PROBE_ARG) + PRIVATE_VALUE",
        "@BUMP(VALUES)", "#FUNCTION", "#DIM REF VALUES, 0",
        "VALUES:4 += 1", "RETURNF VALUES:4",
        "@EMPTY()", "#FUNCTIONS", "RETURNF \"\"",
        "@EXPLODE()", "#FUNCTION", "FLAG:80 += 1", "THROW diagnostic boom", "RETURNF 0",
        "@BADWAIT()", "#FUNCTION", "INPUT", "RETURNF 0",
        "@RUNNER_PROBE()", "#FUNCTION", "SKIPLOG 0", "TRYCALLF NESTED(4)", "RETURNF 23",
        "@BADCOMMAND()", "#FUNCTION", "SETCOLOR 999, 0, 0", "FLAG:81 = 1", "RETURNF 0",
        "@BADSTUB()", "#FUNCTION", "COLUMNCLEAR", "FLAG:82 = 1", "RETURNF 0",
        "@SPIN()", "#FUNCTION", "WHILE 1", "WEND", "RETURNF 0",
    };
    for (int i = 0; i < restrictedCommands.size(); ++i) {
        source.append({QStringLiteral("@RESTRICTED_%1()").arg(i), "#FUNCTION",
                       restrictedCommands.at(i), "FLAG:83 = 1", "RETURNF 0"});
    }
    check(table->loadScript(script, table->buildScriptAst(script, source)), "Load semantic fixture");
    table->markLoadComplete();
    engine.runSystem();
    EraDBusDebug debug(&engine);
    check(!engine.hasError() && engine.getConsole()->waitingInput()
              && engine.getConsole()->inputKind() == "INPUT", "Fixture waits at nested INPUT");
    check(debug.stack().contains("OUTER") && debug.stack().contains("ASK"), "Fixture has nested CALL frames");
    PendingInput pending(engine, debug);
    int inputChanges = 0;
    int stateChanges = 0;
    const auto inputConnection = QObject::connect(engine.getConsole(), &ConsoleBackend::waitingInputChanged,
                                                  [&] { ++inputChanges; });
    const auto stateConnection = QObject::connect(engine.getProcessState(), &ProcessState::execStateChanged,
                                                  [&] { ++stateChanges; });
    const auto expr = [&](const QString& text, const QString& type, const QString& expected, bool function = false) {
        value(function ? debug.evalFunction(text) : debug.evalExpression(text), type, expected);
        pending.unchanged(text);
    };
    const auto badExpr = [&](const QString& text, bool function = false) {
        failure(function ? debug.evalFunction(text) : debug.evalExpression(text));
        pending.unchanged(text);
    };
    expr("0", "integer", "0");
    expr("9223372036854775807", "integer", "9223372036854775807");
    expr("-9223372036854775807", "integer", "-9223372036854775807");
    expr("\"\"", "string", "");
    expr("FLAG:1 * 7", "integer", "42");
    expr("STR:1", "string", "ready");
    expr("PRIVATE_VALUE", "integer", "17");
    expr("ABS(-9)", "integer", "9", true);
    expr("NESTED(4)", "integer", "12", true);
    expr("EMPTY()", "string", "", true);
    expr("BUMP(FLAG)", "integer", "1", true);
    expr("BUMP(FLAG)", "integer", "2", true);
    expr("FLAG:4", "integer", "2");
    expr("PRIVATE_VALUE", "integer", "17");
    check(debug.evalVar("FLAG:1").contains("int=6") && debug.evalVar("STR:1").contains("str=\"ready\""),
          "evalVar retains its legacy text response");
    pending.unchanged("legacy evalVar");
    badExpr("1 + (");
    badExpr("ABS(1, 2)", true);
    badExpr("1 + 2", true);
    for (const QString& malformed : {QString(), QString("1 +"), QString("ABS(1"),
                                      QString("1; + NO_SUCH_NAME"), QString("1 garbage")}) {
        failure(debug.evalExpression(malformed), "parse_error");
        pending.unchanged("complete expression parsing");
    }
    expr("\"semicolon; stays text\"", "string", "semicolon; stays text");
    badExpr("1 / 0");
    badExpr("NO_SUCH_DEBUG_FUNCTION()", true);
    const QString thrown = debug.evalFunction("EXPLODE()");
    failure(thrown, "evaluation_error");
    check(reply(thrown).value("message").toString().contains("diagnostic boom"),
          "Method THROW reports its own diagnostic");
    pending.unchanged("method THROW");
    expr("FLAG:80", "integer", "1"); // Probe failure does not roll back script side effects.
    badExpr("BADWAIT()", true);
    expr("RUNNER_PROBE()", "integer", "23", true);
    badExpr("BADCOMMAND()", true);
    expr("FLAG:81", "integer", "0"); // Emitted command errors stop the method.
    badExpr("BADSTUB()", true);
    expr("FLAG:82", "integer", "0"); // Unimplemented instructions cannot silently succeed.
    const QString limited = debug.evalFunction("SPIN()");
    failure(limited, "evaluation_error");
    check(reply(limited).value("message").toString().contains("100000"),
          "Infinite method stops at the diagnostic instruction budget");
    pending.unchanged("method instruction budget");
    expr("NESTED(4)", "integer", "12", true); // Errors did not leave stale method frames.

    const auto inspect = success(debug.inspectCommand("FLAG:1 += 4"));
    check(inspect.value("instruction").isString() && inspect.value("executable").toBool()
              && !inspect.value("executed").toBool() && inspect.value("restriction").toString().isEmpty()
              && inspect.value("arguments").isArray() && inspect.value("diagnostics").isArray(),
          "Inspection describes a runnable command without executing it");
    bool hasAst = false;
    for (const auto& argument : inspect.value("arguments").toArray())
        hasAst = hasAst || argument.toObject().contains("ast");
    check(hasAst, "Inspection exposes parsed argument ASTs");
    expr("FLAG:1", "integer", "6");
    const auto command = [&](const QString& text) {
        const auto object = success(debug.executeCommand(text));
        check(object.value("executed").toBool() && object.value("executable").toBool()
                  && object.value("instruction").isString() && object.value("arguments").isArray()
                  && object.value("diagnostics").isArray() && object.value("result").isString()
                  && object.value("results").isString(), "Execution response contract: " + text);
        pending.unchanged(text);
    };
    command("SKIPLOG 0");
    command("CALLF NESTED(4)");
    command("TRYCALLF NESTED(4)");
    command("TRYCALLF NO_SUCH_METHOD()");
    command("FLAG:1 = 10");
    command("FLAG:1 += 4");
    expr("FLAG:1", "integer", "14");
    command("STR:1 '= \"changed\"");
    expr("STR:1", "string", "changed");
    command("SETCOLOR 17, 34, 51");
    expr("GETCOLOR()", "integer", "1122867", true);
    command("FLAG:2 = 99");
    command("SWAP FLAG:1, FLAG:2");
    expr("FLAG:1", "integer", "99");
    expr("FLAG:2", "integer", "14");
    command("RESULT = 9223372036854775807");
    command("RESULTS '= \"probe result\"");
    const auto resultRegisters = success(debug.executeCommand("FLAG:3 = 5"));
    check(resultRegisters.value("result").toString() == "9223372036854775807"
              && resultRegisters.value("results").toString() == "probe result",
          "Command response returns actual full-width RESULT and RESULTS registers");
    pending.unchanged("result registers");
    const auto print = success(debug.inspectCommand("PRINTFORML debug={FLAG:1},%STR:1%"));
    check(print.value("instruction").toString() == "PRINTFORML" && print.value("executable").toBool()
              && !print.value("arguments").toArray().isEmpty(), "PRINTFORM parses a format argument");
    pending.unchanged("inspect PRINTFORM");
    QString output;
    const auto outputConnection = QObject::connect(engine.getExecutionEngine(), &ExecutionEngine::consolePrint,
        [&](const QString& text, bool) { output += text; });
    command("PRINTFORML debug={FLAG:1},%STR:1%");
    QObject::disconnect(outputConnection);
    check(output.contains("debug=99,changed"), "PRINTFORM evaluates live integer and string values");

    const auto wait = success(debug.inspectCommand("WAIT"));
    check(!wait.value("executable").toBool() && !wait.value("executed").toBool()
              && !wait.value("restriction").toString().isEmpty(), "WAIT is inspectable but not executable");
    pending.unchanged("inspect WAIT");
    for (const QString& text : {QString("NO_SUCH_DEBUG_COMMAND 1"), QString("FLAG:1 = 3\nFLAG:2 = 4"),
                                QString("FLAG:1 = 3\rWAIT"), QString("WAIT"), QString("INPUT"),
                                QString("CALL ASK"), QString("IF 1"), QString("GOTO MISSING"),
                                QString("FLAG:1 = 1 / 0"), QString("THROW command boom")}) {
        failure(debug.executeCommand(text));
        pending.unchanged(text);
    }
    failure(debug.inspectCommand("COLUMNCLEAR"));
    failure(debug.executeCommand("COLUMNCLEAR"));
    failure(debug.inspectCommand("NO_SUCH_DEBUG_COMMAND 1"));
    pending.unchanged("inspect unknown instruction");
    for (int i = 0; i < restrictedCommands.size(); ++i) {
        const auto single = reply(debug.executeCommand(restrictedCommands.at(i)));
        check(!single.value("ok").toBool() && !single.value("restriction").toString().isEmpty(),
              "Single probe rejects transition: " + restrictedCommands.at(i));
        const auto method = reply(debug.evalFunction(QStringLiteral("RESTRICTED_%1()").arg(i)));
        check(!method.value("ok").toBool()
                  && method.value("message").toString().contains(single.value("restriction").toString()),
              "Function probe uses the same restriction: " + restrictedCommands.at(i));
        check(engine.getVariableStorage()->getFlag(83) == 0, "Restricted method stops before subsequent writes");
        pending.unchanged(restrictedCommands.at(i));
    }
    check(inputChanges == 0 && stateChanges == 0, "Probes do not emit transient wait/execution-state changes");
    QObject::disconnect(inputConnection);
    QObject::disconnect(stateConnection);
    debug.sendInput(7);
    check(engine.getVariableStorage()->getFlag(90) == 7 && engine.getVariableStorage()->getFlag(91) == 1
              && engine.getVariableStorage()->getFlag(92) == 17 && !engine.hasError()
              && engine.getConsole()->waitingInput() && engine.getConsole()->inputKind() == "WAIT",
          "Original input resumes ASK and OUTER with original private bindings and reaches WAIT");
}

// Differential contract: the same source goes through finalized script ASTs,
// dynamic compilation and the public debugger, including rejected calls/lines.
void sharedSemanticContracts() {
    EraEngine engine;
    engine.getSystemStateMachine()->setPacingEnabled(false);
    auto* table = engine.getParseTable();
    table->setStrictLoadDiagnostics(true);
    const QString header = "CONTRACT.ERH";
    check(table->loadScript(header, table->buildScriptAst(header, QStringList{
        "#DIM MATRIX, 2, 3", "#DIM CONST CONTRACT_CONST = 7"
    }, {}, true), true), "Load shared contract declarations");
    const QString script = "CONTRACT.ERB";
    const QStringList source{
        "@SYSTEM_TITLE", "#DIM REF LINK, 0", "MATRIX:1:2 = 37", "FLAG:60 = READ2D(MATRIX)",
        "FLAG:61 = CONTRACT_CONST", "INPUT", "WAIT",
        "@READ2D(VALUES)", "#FUNCTION", "#DIM REF VALUES, 0, 0", "RETURNF VALUES:1:2",
        "@TYPED(VALUE)", "#FUNCTION", "#DIM DYNAMIC VALUE", "RETURNF VALUE",
        "@CONTRACT_CASES",
        "FLAG:62 = READ2D(MATRIX)", "FLAG:62 = TYPED(1, 2)",
        "FLAG:62 = TYPED(\"bad\")", "FLAG:62 = READ2D(1)",
        "FLAG:62 = READ2D(MATRIX:0)", "FLAG:62 = ABS(\"bad\")",
        "FLAG:62 = CONTRACT_CONST", "CONTRACT_CONST = 1",
        "FLAG:62 = NO_SUCH_CONTRACT_NAME", "FLAG:62 = \"bad\"",
        "@REBIND()", "#FUNCTION", "RESETDATA", "RETURNF 1",
    };
    check(table->loadScript(script, table->buildScriptAst(script, source)), "Load shared contract script");
    table->markLoadComplete();
    engine.runSystem();
    EraDBusDebug debug(&engine);
    check(engine.getConsole()->inputKind() == "INPUT" && !engine.hasError(),
          "Normal runtime accepts multidimensional REF call");
    PendingInput pending(engine, debug);
    value(debug.evalFunction("READ2D(MATRIX)"), "integer", "37");
    check(debug.evalVar("READ2D(MATRIX)").contains("int=37"),
          "Legacy debugger shares multidimensional REF evaluation");
    check(engine.getVariableStorage()->getFlag(60) == 37
              && engine.getVariableStorage()->getFlag(61) == 7,
          "Normal runtime uses the same function and constant values");
    pending.unchanged("normal and diagnostic REF parity");

    for (int i = source.indexOf("@CONTRACT_CASES") + 1; i < source.indexOf("@REBIND()"); ++i) {
        const QString& text = source.at(i);
        const LogicalLine* loaded = table->lineAt(script, i);
        ParseDiagnostics diagnostics;
        const LogicalLine dynamic = table->runtimeCommand(text, diagnostics);
        check(loaded && loaded->isError == dynamic.isError
                  && loaded->argument.typeOk == dynamic.argument.typeOk
                  && loaded->argument.typeError == dynamic.argument.typeError,
              "Loaded and dynamic line validation agree: " + text);
        const auto inspected = reply(debug.inspectCommand(text));
        const bool valid = loaded && !loaded->isError && loaded->argument.typeOk;
        check(inspected.value("ok").toBool() == valid,
              "Debugger accepts exactly the compiled line contract: " + text);
        if (!valid) {
            failure(debug.executeCommand(text), "command_error");
            pending.unchanged(text);
        }
        if (text == "FLAG:62 = NO_SUCH_CONTRACT_NAME") {
            failure(debug.evalExpression("NO_SUCH_CONTRACT_NAME"), "evaluation_error");
            check(debug.evalVar("NO_SUCH_CONTRACT_NAME").contains("未定义标识符"),
                  "Legacy evaluation cannot bypass identifier validation");
        }
        if (!loaded || loaded->assignmentAsts.isEmpty() || !loaded->assignmentAsts.first()) continue;
        const QString expression = text.mid(text.indexOf('=') + 1).trimmed();
        const auto dynamicAst = table->runtimeVariableReference(expression);
        check(bool(dynamicAst), "Dynamic expression compiles: " + expression);
        if (!dynamicAst) continue;
        const auto& loadedAst = loaded->assignmentAsts.first();
        // Constants preserve identity for GETVAR; commands still fold them just
        // like loaded source, so compare structural binding on function calls.
        if (loadedAst->kind() == NodeKind::Function) {
            const auto& a = static_cast<const FunctionNode&>(*loadedAst);
            const auto& b = static_cast<const FunctionNode&>(*dynamicAst);
            check(a.arityError() == b.arityError() && a.isUserFunction() == b.isUserFunction()
                      && a.isReferenceArgument(0) == b.isReferenceArgument(0),
                  "Dynamic and loaded function binding agree: " + expression);
            const QString issue = validateExpression(*loadedAst);
            const auto probed = reply(debug.evalExpression(expression));
            check(probed.value("ok").toBool() == issue.isEmpty(),
                  "Debugger shares expression validity: " + expression);
            if (!issue.isEmpty()) {
                check(probed.value("message").toString().contains(issue),
                      "Debugger reports the loaded expression error: " + expression);
                check(debug.evalVar(expression).contains(issue),
                      "Legacy debugger reports the same error: " + expression);
            }
        }
        pending.unchanged(expression);
    }
    const auto rejected = success(debug.inspectCommand("RESETDATA"));
    check(!rejected.value("executable").toBool(), "Storage replacement cannot execute as a probe");
    failure(debug.executeCommand("RESETDATA"));
    const auto method = reply(debug.evalFunction("REBIND()"));
    check(!method.value("ok").toBool()
              && method.value("message").toString().contains(rejected.value("restriction").toString()),
          "Single command and function body share binding replacement restriction");
    pending.unchanged("shared lifecycle restriction");
}

void forwardFunctionContracts() {
    for (bool callerFirst : {true, false}) {
        EraEngine engine;
        engine.getSystemStateMachine()->setPacingEnabled(false);
        auto* table = engine.getParseTable();
        const auto load = [&](const QString& name, const QStringList& text) {
            check(table->loadScript(name, table->buildScriptAst(name, text)), "Load " + name);
        };
        const auto caller = [&] {
            load("CALLER.ERB", {"@SYSTEM_TITLE", "STR:70 '= FORWARD()", "FLAG:70 = ABS(1)", "INPUT"});
        };
        const auto callee = [&] {
            load("CALLEE.ERB", {"@FORWARD()", "#FUNCTIONS", "RETURNF \"first\"",
                                "@ABS(PROBE_FORWARD_ARG)", "#FUNCTION", "#DIM DYNAMIC PROBE_FORWARD_ARG", "RETURNF PROBE_FORWARD_ARG + 10"});
        };
        if (callerFirst) { caller(); callee(); } else { callee(); caller(); }
        table->markLoadComplete();
        engine.runSystem();
        EraDBusDebug debug(&engine);
        check(!engine.hasError() && engine.getConsole()->inputKind() == "INPUT",
              "Forward string call and builtin override settle in either load order");
        value(debug.evalFunction("FORWARD()"), "string", "first");
        value(debug.evalFunction("ABS(1)"), "integer", "11");
        check(engine.getVariableStorage()->getStringSlot("STR", {70}, eravar::kGlobalScope).text == "first"
                  && engine.getVariableStorage()->getFlag(70) == 11,
              "Loaded forward calls agree with debugger");
        const auto old = table->runtimeVariableReference("FORWARD()");
        check(table->beginIncrementalLoad(), "Begin signature replacement");
        load("CALLEE.ERB", {"@FORWARD(PROBE_FORWARD_ARG)", "#FUNCTIONS", "#DIM DYNAMIC PROBE_FORWARD_ARG", "RETURNF \"second\"",
                            "@ABS(PROBE_FORWARD_ARG)", "#FUNCTION", "#DIM DYNAMIC PROBE_FORWARD_ARG", "RETURNF PROBE_FORWARD_ARG + 10"});
        table->markLoadComplete();
        const auto current = table->runtimeVariableReference("FORWARD()");
        check(old && current && old != current, "Function declaration replacement invalidates dynamic AST cache");
        value(debug.evalFunction("FORWARD()"), "string", "second");
        failure(debug.evalFunction("FORWARD(\"wrong\")"), "evaluation_error");
    }
}

void csvInspection() {
    QTemporaryDir directory;
    check(directory.isValid(), "Create CSV game directory");
    if (!directory.isValid()) return;
    const auto file = [&](const QString& name, const QString& text) {
        check(writeFile(directory.filePath(name), text), "Write " + name);
    };
    file("CSV/GameBase.csv", "コード,1\nバージョン,1\nタイトル,debug fixture\n");
    file("CSV/Base.csv", "2,Health\n7,Energy\n");
    file("CSV/StrName.csv", "3,Greeting\n");
    file("CSV/Str.csv", "3,loaded text\n");
    file("CSV/Item.csv", "2,BigItem,9007199254740993\n");
    file("CSV/Chara42.csv", "NO,42\nNAME,Template Forty Two\nCALLNAME,Forty\nBASE,2,123\nCSTR,3,template text\n");
    file("ERB/MAIN.ERB", "@SYSTEM_TITLE\nADDCHARA 42\nBASE:0:2 = 999\nNAME:0 '= \"runtime name\"\nINPUT\nFLAG:90 = RESULT\nWAIT\n");
    EraEngine engine;
    engine.getSystemStateMachine()->setPacingEnabled(false);
    engine.loadAsync(directory.path());
    check(engine.isLoadingScripts(), "Async loader exposes a loading window");
    {
        EraDBusDebug loading(&engine);
        for (const QString& response : {loading.evalExpression("0"), loading.evalFunction("ABS(0)"),
                                       loading.inspectCommand("WAIT"), loading.executeCommand("FLAG:1 = 1"),
                                       loading.csvTables(), loading.csvIndex("BASE", "Health"),
                                       loading.csvName("BASE", 2), loading.csvResolve("BASE", "Health", 0, 1),
                                       loading.csvChara(42, "NAME", 0), loading.csvItemPrice(2)})
            failure(response, "loading");
    }
    engine.reload(); // Cancels/joins the async load, then uses the synchronous production loader.
    engine.runSystem();
    EraDBusDebug debug(&engine);
    check(!engine.hasError() && engine.getConsole()->waitingInput()
              && engine.getConsole()->inputKind() == "INPUT", "Real game loader reaches INPUT");
    PendingInput pending(engine, debug);
    const auto tables = success(debug.csvTables());
    bool baseFound = false;
    for (const auto& entry : tables.value("tables").toArray()) {
        const auto table = entry.toObject();
        if (table.value("name").toString() == "BASE")
            baseFound = table.value("slots").toInt() == 8;
    }
    check(baseFound && !tables.value("loadedFiles").toArray().isEmpty(), "CSV table inventory contains sparse slots and loaded files");
    check(success(debug.csvIndex("base.csv", "Energy")).value("index").toInt() == 7,
          "CSV table identifiers normalize case");
    check(success(debug.csvName("BASE.CSV", 2)).value("name").toString() == "Health", "Name by original sparse index");
    check(success(debug.csvName("BASE.CSV", 3)).value("name").toString().isEmpty(), "Sparse empty slot succeeds");
    failure(debug.csvIndex("BASE.CSV", "energy"), "name_not_found");
    failure(debug.csvIndex("BASE.CSV", ""), "invalid_name");
    failure(debug.csvIndex("missing.csv", "Energy"), "table_not_found");
    failure(debug.csvName("missing.csv", 0), "table_not_found");
    failure(debug.csvName("BASE.CSV", -1), "index_out_of_range");
    failure(debug.csvName("BASE.CSV", 8), "index_out_of_range");
    for (const QString& variable : {QString("BASE"), QString("MAXBASE")}) {
        check(success(debug.csvResolve(variable, "Health", 0, 1)).value("index").toInt() == 2,
              variable + " resolves implicit character field");
        check(success(debug.csvResolve(variable, "Health", 1, 2)).value("index").toInt() == 2,
              variable + " resolves explicit character field");

    }
    check(success(debug.csvResolve("STR", "Greeting", 0, 1)).value("index").toInt() == 3,
          "STR resolves StrName.csv keywords");
    failure(debug.csvResolve("STR", "loaded text", 0, 1), "name_not_found");
    failure(debug.csvResolve("BASE", "Health", 2, 2), "invalid_arguments");
    failure(debug.csvResolve("BASE", "Health", -2, 1), "invalid_arguments");
    failure(debug.csvResolve("", "Health", 0, 1), "invalid_name");
    value(debug.csvChara(42, "name", 0), "string", "Template Forty Two");
    value(debug.csvChara(42, "CALLNAME", 0), "string", "Forty");
    value(debug.csvChara(42, "BASE", 2), "integer", "123");
    value(debug.csvChara(42, "MAXBASE", 2), "integer", "123");
    value(debug.csvChara(42, "CSTR", 3), "string", "template text");
    value(debug.evalExpression("NAME:0"), "string", "runtime name");
    value(debug.evalExpression("BASE:0:2"), "integer", "999");
    value(debug.evalFunction("CSVNAME(42)"), "string", "Template Forty Two");
    value(debug.evalFunction("CSVBASE(42, 2)"), "integer", "123");
    value(debug.evalFunction("CSVCSTR(42, 3)"), "string", "template text");
    failure(debug.csvChara(0, "NAME", 0), "csv_not_found");
    failure(debug.csvChara(-1, "NAME", 0), "csv_not_found");
    failure(debug.csvChara(42, "LOCAL", 0), "invalid_field");
    failure(debug.csvChara(42, "NAME", 1), "index_out_of_range");
    failure(debug.csvChara(42, "BASE", -1), "index_out_of_range");
    const auto base = success(debug.csvChara(42, "BASE", 2));
    failure(debug.csvChara(42, "BASE", base.value("slots").toInt()), "index_out_of_range");
    const auto price = success(debug.csvItemPrice(2));
    check(price.value("value").isString() && price.value("value").toString() == "9007199254740993",
          "Item price preserves integers beyond JSON double precision");
    value(debug.evalExpression("ITEMPRICE:2"), "integer", "9007199254740993");
    failure(debug.csvItemPrice(-1), "index_out_of_range");
    failure(debug.csvItemPrice(price.value("slots").toInt()), "index_out_of_range");
    file("CSV/Base.csv", "2,Replaced\n");
    file("CSV/Item.csv", "2,BigItem,1\n");
    file("CSV/Chara42.csv", "NO,42\nNAME,replaced\nBASE,2,1\n");
    check(success(debug.csvIndex("BASE.CSV", "Health")).value("index").toInt() == 2,
          "Name lookup reads loaded constants after disk edits");
    value(debug.csvChara(42, "NAME", 0), "string", "Template Forty Two");
    check(success(debug.csvItemPrice(2)).value("value").toString() == "9007199254740993",
          "Price lookup reads loaded storage after disk edits");
    pending.unchanged("all CSV probes");
    debug.sendInput(8);
    check(engine.getVariableStorage()->getFlag(90) == 8 && engine.getConsole()->inputKind() == "WAIT"
              && !engine.hasError(), "CSV probes leave original input resumable");
}

void builtinCsvIndices() {
    for (const bool configured : {false, true}) {
        QTemporaryDir directory;
        check(directory.isValid(), "Create CSV multidimensional game directory");
        if (!directory.isValid()) return;
        check(writeFile(directory.filePath("CSV/GameBase.csv"),
                        "コード,1\nバージョン,1\nタイトル,CSV indices\n"), "Write index game metadata");
        if (configured)
            check(writeFile(directory.filePath("CSV/VariableSize.csv"),
                            "DITEMTYPE,2,5\nDA,2,3\nTA,2,3,4\n"), "Write asymmetric CSV shapes");
        check(writeFile(directory.filePath("ERB/MAIN.ERB"),
                        "@SYSTEM_TITLE\nDITEMTYPE:1:0 = 5\nDA:0:1 = 9\n"
                        "TA:0:0:0 = 11\nTA:0:1:0 = 22\nTA:0:0:1 = 33\nTA:1:0:0 = 44\n"
                        "INPUT\nFLAG:90 = RESULT\nWAIT\n"), "Write normal ERB multidimensional assignments");
        EraEngine engine;
        engine.getSystemStateMachine()->setPacingEnabled(false);
        engine.loadAsync(directory.path());
        engine.reload();
        engine.runSystem();
        EraDBusDebug debug(&engine);
        check(!engine.hasError() && engine.getConsole()->inputKind() == "INPUT",
              "Normal CSV index game reaches INPUT");
        PendingInput pending(engine, debug);
        const auto expect = [&](const QString& expression, const QString& expected) {
            value(debug.evalExpression(expression), "integer", expected);
            check(debug.evalVar(expression).contains("int=" + expected),
                  "Legacy debugger retains CSV coordinates: " + expression);
        };
        const auto cells = [&](const QString& origin, const QString& middle, const QString& last) {
            expect("DITEMTYPE:1:0", "5");
            expect("DITEMTYPE:1:1", "0");
            expect("DITEMTYPE:0:0", "0");
            expect("DA:0:0", "0");
            expect("DA:0:1", "9");
            expect("DA:0:2", "0");
            expect("DA:1:1", "0");
            expect("TA:0:0:0", origin);
            expect("TA:0:1:0", middle);
            expect("TA:0:0:1", last);
            expect("TA:0:1:1", "0");
            expect("TA:1:0:0", "44");
        };
        cells("11", "22", "33");
        expect("VARSIZE(\"DITEMTYPE\", 0)", configured ? "2" : "1000");
        expect("VARSIZE(\"DITEMTYPE\", 1)", configured ? "5" : "1000");
        expect("VARSIZE(\"DA\", 0)", configured ? "2" : "100");
        expect("VARSIZE(\"DA\", 1)", configured ? "3" : "100");
        for (int dimension = 0; dimension < 3; ++dimension)
            expect(QStringLiteral("VARSIZE(\"TA\", %1)").arg(dimension),
                   configured ? QString::number(dimension == 0 ? 2 : dimension == 1 ? 3 : 4) : "100");
        const auto command = [&](const QString& text) {
            check(success(debug.executeCommand(text)).value("executed").toBool(),
                  "Diagnostic CSV assignment executes: " + text);
            pending.unchanged(text);
        };
        command("TA:0:1:0 = 55");
        cells("11", "55", "33");
        command("TA:0:0:1 = 66");
        cells("11", "55", "66");
        command("TA:0:0:0 += 1");
        cells("12", "55", "66");
        command("DITEMTYPE:1:1 = 7");
        expect("DITEMTYPE:1:0", "5");
        expect("DITEMTYPE:1:1", "7");
        expect("DITEMTYPE:1:2", "0");
        command("DA:0:2 = 8");
        expect("DA:0:0", "0");
        expect("DA:0:1", "9");
        expect("DA:0:2", "8");
        command("VARSIZE TA");
        auto* storage = engine.getVariableStorage();
        check(storage->getResult(0) == (configured ? 2 : 100)
                  && storage->getResult(1) == (configured ? 3 : 100)
                  && storage->getResult(2) == (configured ? 4 : 100),
              "VARSIZE command retains each CSV axis after diagnostic writes");
        pending.unchanged("all multidimensional probes");
        debug.sendInput(8);
        check(storage->getFlag(90) == 8 && engine.getConsole()->inputKind() == "WAIT"
                  && !engine.hasError(), "CSV index probes preserve input continuation");
    }
}

void noEngineGuards() {
    EraDBusDebug debug(nullptr);
    for (const QString& text : {debug.evalExpression("0"), debug.evalFunction("ABS(0)"),
                               debug.inspectCommand("WAIT"), debug.executeCommand("FLAG:1 = 1"),
                               debug.csvTables(), debug.csvIndex("BASE.CSV", "Health"),
                               debug.csvName("BASE.CSV", 0), debug.csvResolve("BASE", "Health", 0, 1),
                               debug.csvChara(0, "NAME", 0), debug.csvItemPrice(0)})
        failure(text, "no_engine");
    check(debug.evalVar("FLAG:0") == "no engine", "Legacy no-engine response stays text");
}
} // namespace

int main(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);
    noEngineGuards();
    semanticInspection();
    sharedSemanticContracts();
    forwardFunctionContracts();
    csvInspection();
    builtinCsvIndices();
    std::fprintf(stderr, "test_dbus_debug: %d failure(s)\n", failures);
    return failures == 0 ? 0 : 1;
}
