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
    const QStringList source{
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
    check(inputChanges == 0 && stateChanges == 0, "Probes do not emit transient wait/execution-state changes");
    QObject::disconnect(inputConnection);
    QObject::disconnect(stateConnection);
    debug.sendInput(7);
    check(engine.getVariableStorage()->getFlag(90) == 7 && engine.getVariableStorage()->getFlag(91) == 1
              && engine.getVariableStorage()->getFlag(92) == 17 && !engine.hasError()
              && engine.getConsole()->waitingInput() && engine.getConsole()->inputKind() == "WAIT",
          "Original input resumes ASK and OUTER with original private bindings and reaches WAIT");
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
    csvInspection();
    std::fprintf(stderr, "test_dbus_debug: %d failure(s)\n", failures);
    return failures == 0 ? 0 : 1;
}
