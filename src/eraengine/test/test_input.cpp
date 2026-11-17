/*
 * emuera —— Emuera（ERB 脚本引擎）的 Qt6 + QML/C++ 移植
 * Copyright (C) 2026  yigekuyou
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */
// ---------------------------------------------------------------------------
// test_input.cpp
//
// 「输入」测试（无 UI）：脚本层输入 + 系统层输入两条路径。
//
//   A. 脚本层（INPUT / ONEINPUT，整数）
//        ScriptRunner 挂起 WaitInput；onInputProvided(v) 写 RESULT 并恢复；
//        多次输入、逐次断言 COUNT/RESULT。
//   B. 脚本层（INPUTS，字符串）
//        RESULTS（局部字符串槽 0）承载字符串输入。
//   C. 系统层（标准标题画面，无 @SYSTEM_TITLE）
//        beginTitle → openingInput → setWaitInput → ExecState::WaitSystemInput；
//        非法值 → 重画标题；[1] → 读档画面；[100] → 回标题；[0] → EVENTFIRST → SHOP。
//   D. 出错后 resume 不再驱动（避免反复执行出错行）。
// ---------------------------------------------------------------------------

#include <cstdio>

#include <QCoreApplication>
#include <QDebug>
#include <QStringList>

#include "ast/ast_builder.h"
#include "ast/expression_evaluator.h"
#include "process_state.h"
#include "era_parse_table.h"
#include "execution_engine.h"
#include "script_runner.h"
#include "variable_storage.h"
#include "system_state_machine.h"
#include "console_backend.h"
#include "key_map.h"
#include "eraengine.h"
#include "dbus_debug.h"
static int g_failures = 0;

static void check(bool cond, const QString& what) {
    if (cond) qDebug().noquote() << "  [ok ]" << what;
    else {
        // Release 构建会裁掉 qDebug；失败必须始终出现在 CTest 的输出中。
        const QByteArray message = what.toUtf8();
        std::fprintf(stderr, "  [FAIL] %s\n", message.constData());
        ++g_failures;
    }
}

static QList<LogicalLine> buildLines(EraParseTable& table, const QStringList& src) {
    const AstResolver resolve = [&table](const QString& e) { return table.expressionAst(e); };
    QList<LogicalLine> out;
    for (int i = 0; i < src.size(); ++i) {
        out.append(AstBuilder::build(src.at(i), ScriptPosition("t.ERB", i, 0), resolve));
    }
    return out;
}

// A stale choice must never reach RESULT and then become an array subscript.
static void staleButtonsCannotAssignArrayIndex() {
    for (const QString& path : {QStringLiteral("break"), QStringLiteral("input"),
                                QStringLiteral("snapshot")}) {
        EraEngine engine;
        engine.getSystemStateMachine()->setPacingEnabled(false);
        auto* table = engine.getParseTable();
        QStringList source{"@SYSTEM_TITLE", "#DIM CHOICES, 2"};
        if (path != "snapshot") {
            source << "PRINT [99] old";
            source << (path == "break" ? "BREAKBUTTON" : "INPUT");
        }
        source << "PRINT [1] new" << "INPUT" << "CHOICES:RESULT = 7"
               << "FLAG:1 = CHOICES:1" << "WAIT";
        check(table->loadScript("BUTTON_INDEX.ERB",
                                table->buildScriptAst("BUTTON_INDEX.ERB", source)),
              path + ": load array-index regression script");
        table->markLoadComplete();
        engine.runSystem();
        auto* console = engine.getConsole();
        if (path == "input") console->submitInput(0);
        QVariantMap old;
        if (path == "snapshot") {
            console->clearLines(1);
            console->printButton("old", 99); console->newline(); console->flush();
            old = console->lineBlocks(console->lineCount() - 1).first().toMap();
            console->clearLines(1);
            console->printButton("new", 1); console->newline(); console->flush();
        } else {
            old = console->lineBlocks(0).first().toMap();
        }
        engine.getVariableStorage()->setResult(0, 77);
        console->clickBlock(old);
        check(engine.getVariableStorage()->getResult(0) == 77
                  && console->waitingInput() && console->inputKind() == "INPUT"
                  && engine.getVariableStorage()->getFlag(1) == 0,
              path + ": stale click leaves RESULT and array-assignment continuation untouched");
        const auto fresh = console->lineBlocks(console->lineCount() - 1).last().toMap();
        console->clickBlock(fresh);
        check(engine.getVariableStorage()->getResult(0) == 1
                  && engine.getVariableStorage()->getFlag(1) == 7
                  && console->waitingInput() && console->inputKind() == "WAIT",
              path + ": current click assigns CHOICES:1 and reaches WAIT without out-of-bounds error");
    }
}

// Debug evaluation may execute an ERB method in an array index while the game waits.
static void evalVarPreservesPendingInput() {
    for (const QString& wait : {QStringLiteral("INPUT"), QStringLiteral("INPUTS"),
                                QStringLiteral("WAIT"), QStringLiteral("TINPUT 60000, 9"),
                                QStringLiteral("TINPUTS 60000, \"timeout\"")}) {
        EraEngine engine;
        engine.getSystemStateMachine()->setPacingEnabled(false);
        auto* table = engine.getParseTable();
        const QString script = QStringLiteral("DEBUG_INDEX.ERB");
        check(table->loadScript(script, table->buildScriptAst(script, {
            "@SYSTEM_TITLE", "FLAG:1 = 123", "STR:1 '= \"ready\"", "CALL ASK", "WAIT",
            "@ASK", "PRINTL [7] continue", wait, "FLAG:3 = 1", "RETURN",
            "@INDEX()", "#FUNCTION", "RETURNF INNER_INDEX()",
            "@INNER_INDEX()", "#FUNCTION", "RETURNF 1",
            "@KEY()", "#FUNCTIONS", "RETURNF \"1\"",
        })), wait + ": load debug array-index fixture");
        table->markLoadComplete();
        engine.runSystem();
        auto* console = engine.getConsole();
        EraDBusDebug debug(&engine);
        const QString beforeState = debug.state();
        const QString beforeStack = debug.stack();
        const QString beforeGeneration = debug.genState();
        const QString beforeKind = console->inputKind();
        const bool beforeButtons = console->acceptsIntegerButtons();
        int waitChanges = 0;
        int execChanges = 0;
        const auto waitConnection = QObject::connect(console, &ConsoleBackend::waitingInputChanged,
                                                      [&]() { ++waitChanges; });
        const auto execConnection = QObject::connect(engine.getProcessState(), &ProcessState::execStateChanged,
                                                      [&]() { ++execChanges; });
        check(console->waitingInput(), wait + ": fixture is awaiting input");
        for (const QString& reference : {QStringLiteral("FLAG:1"),
                                         QStringLiteral("FLAG:(INDEX())"),
                                         QStringLiteral("FLAG:(TOINT(KEY()))"),
                                         QStringLiteral("STR:(INDEX())")}) {
            const QString value = debug.evalVar(reference);
            const QString expected = reference.startsWith("STR:")
                ? QStringLiteral("str=\"ready\"") : QStringLiteral("int=123");
            check(value.contains(expected), wait + ": " + reference + " evaluates correctly: " + value);
            check(console->waitingInput() && console->inputKind() == beforeKind
                      && console->acceptsIntegerButtons() == beforeButtons
                      && debug.state() == beforeState && debug.stack() == beforeStack
                      && debug.genState() == beforeGeneration && waitChanges == 0 && execChanges == 0,
                  wait + ": " + reference + " preserves pending input, stack and button generation");
        }
        QObject::disconnect(waitConnection);
        QObject::disconnect(execConnection);
        if (beforeKind == "WAIT") console->submitAnyKey();
        else if (beforeKind.endsWith('S')) console->submitStringText("7");
        else console->clickAt(0, 0);
        check(engine.getVariableStorage()->getFlag(3) == 1
                  && console->waitingInput() && console->inputKind() == "WAIT",
              wait + ": original input still resumes the caller and reaches the next wait");
    }
}

// eraH INPUT_YN: integer buttons feed ONEINPUTS inside a nested function.
static void nestedYesNoStringInput() {
    VariableConfig config;
    config.loadFromText(QStringLiteral("DA,2,3, ;two dimensions, comment\n"
                                       "TA,2,3,4, ;three dimensions, comment\n"));
    check(config.getSize2D("DA") == qMakePair(2, 3)
              && config.getSize3D("TA") == QVector<int>({2, 3, 4}),
          "nestedYesNoStringInput: comments and empty fields preserve real array dimensions");
    for (const QString& sizes : {
             QStringLiteral("RESULTS,700,\t;ABLUP uses JUEL, EXP, ABL, MARK\r\n"),
             QStringLiteral("RESULTS,700,\t\r\n"),
             QStringLiteral("RESULTS,700; inline comment\n")}) {
        for (const bool mouse : {false, true}) {
            EraEngine engine;
            engine.getSystemStateMachine()->setPacingEnabled(false);
            check(engine.getVariableStorage()->loadVariableSizesFromText(
                      sizes, QStringLiteral("eraH VariableSize.csv")),
                  "nestedYesNoStringInput: load RESULTS size with trailing comment");
            auto* table = engine.getParseTable();
            const QString script = QStringLiteral("YES_NO.ERB");
            check(table->loadScript(script, table->buildScriptAst(script, {
                "@SYSTEM_TITLE", "CALL ASK", "FLAG:1 = RESULT", "WAIT",
                "@ASK", "PRINTL [0] yes", "PRINTL [1] no", "$RETRY", "REDRAW 0",
                "ONEINPUTS", "SELECTCASE TOUPPER(RESULTS)", "CASE \"0\", \"Y\", \" \"",
                "REDRAW 1", "RETURN 10", "CASE \"1\", \"N\"", "REDRAW 1", "RETURN 11",
                "CASE \"\"", "GOTO RETRY", "CASEELSE", "GOTO RETRY", "ENDSELECT"})),
                  "nestedYesNoStringInput: load eraH-style prompt");
            table->markLoadComplete();
            engine.runSystem();
            auto* console = engine.getConsole();
            check(console->inputKind() == "ONEINPUTS", "nestedYesNoStringInput: waits for choice");
            if (mouse) console->clickAt(1, 0);
            else console->submitStringText("1");
            check(engine.getVariableStorage()->getGlobalStr1D("RESULTS", 0, eravar::kGlobalScope) == "1",
                  "nestedYesNoStringInput: RESULTS retains submitted choice");
            check(console->inputKind() == "WAIT"
                      && engine.getVariableStorage()->getFlag(1) == 11 && !engine.hasError(),
                  "nestedYesNoStringInput: keyboard and integer button leave the prompt");
        }
    }
}

// Production wiring: a script wait owns one backend initialization, including
// the preset, default and request kind. Exercise both delivery paths.
static void scriptWaitInitializesConsoleOnce() {
    for (const bool timeout : {false, true}) {
        for (const bool mouse : {false, true}) {
            EraEngine engine;
            auto* machine = engine.getSystemStateMachine();
            machine->setPacingEnabled(false);
            std::function<void()> expire;
            machine->setTimer([&expire](int, std::function<void()> callback) {
                expire = std::move(callback);
            });
            auto* table = engine.getParseTable();
            const auto built = table->buildScriptAst("AUDIT.ERB", {
                "@SYSTEM_TITLE", "SETTEXTBOX \"preset\"",
                mouse ? "TINPUTS 60000,\"fallback\",0,\"\",1" : "TINPUTS 60000,\"fallback\"", "WAIT"});
            check(table->loadScript("AUDIT.ERB", built),
                  "scriptWaitInitializesConsoleOnce: load production script");
            table->markLoadComplete();
            auto* console = engine.getConsole();
            QStringList requests;
            QStringList presets;
            QObject::connect(console, &ConsoleBackend::inputRequested,
                             [&requests, &presets, console](const QString& kind) {
                requests.append(kind);
                presets.append(console->textboxText());
            });
            engine.runSystem();
            check(requests == QStringList{"TINPUTS"},
                  "scriptWaitInitializesConsoleOnce: TINPUTS initializes exactly once");
            check(presets == QStringList{"preset"} && console->textboxText() == "preset",
                  "scriptWaitInitializesConsoleOnce: preset initialized once");
            check(console->mouseInputEnabled() == mouse,
                  "scriptWaitInitializesConsoleOnce: mouse flag belongs to timed request");
            const ScriptPosition timedPosition = engine.getScriptRunner()->waitPosition();
            check(timedPosition.filename == "AUDIT.ERB" && timedPosition.lineNumber == 3
                      && console->generationDebug().contains("lastInputLine=AUDIT.ERB:3\n"),
                  "scriptWaitInitializesConsoleOnce: lineKey is the timed instruction position");
            if (timeout) {
                check(bool(expire), "scriptWaitInitializesConsoleOnce: timer armed");
                if (expire) expire();
            } else {
                console->submitStringText("");
            }
            check(engine.getVariableStorage()->getGlobalStr1D("RESULTS", 0, eravar::kGlobalScope)
                      == "fallback",
                  "scriptWaitInitializesConsoleOnce: empty enter and timeout deliver fallback");
            check(requests == QStringList{"TINPUTS", "WAIT"},
                  "scriptWaitInitializesConsoleOnce: following WAIT initializes exactly once as WAIT");
            check(console->inputKind() == "WAIT" && console->waitingInput(),
                  "scriptWaitInitializesConsoleOnce: WAIT retains its request kind");
            check(!console->mouseInputEnabled(),
                  "scriptWaitInitializesConsoleOnce: WAIT does not inherit timed mouse flag");
            check(console->generationDebug().contains("lastInputLine=AUDIT.ERB:4\n"),
                  "scriptWaitInitializesConsoleOnce: WAIT owns its instruction lineKey");
        }
    }
}

// FLpedia prints a div containing buttons, then blank lines to reserve the
// panel height. BINPUTS must still see those buttons and suspend the menu loop.
static void divButtonWaitAfterBlankLines() {
    EraEngine engine;
    engine.getSystemStateMachine()->setPacingEnabled(false);
    engine.getScriptRunner()->setStepLimit(3000);
    auto* table = engine.getParseTable();
    const auto built = table->buildScriptAst("FLPEDIA_WAIT.ERB", {
        "@SYSTEM_TITLE", "WHILE 1",
        "HTML_PRINT \"<div rect='0px,0px,200px,600px'><button value='[EXIT:1]'>关闭</button></div>\", 0",
        "REPEAT 40", "PRINTL", "LOOP", "BINPUTS", "BREAK", "WEND", "WAIT"});
    check(table->loadScript("FLPEDIA_WAIT.ERB", built),
          "divButtonWaitAfterBlankLines: production load");
    table->markLoadComplete();
    auto* console = engine.getConsole();
    QStringList requests;
    QObject::connect(console, &ConsoleBackend::inputRequested,
                     [&](const QString& kind) { requests.append(kind); });
    engine.runSystem();
    check(requests == QStringList{"BINPUTS"} && console->waitingInput()
              && console->inputKind() == "BINPUTS",
          "divButtonWaitAfterBlankLines: BINPUTS waits across forty blank lines");
    if (console->inputKind() == "BINPUTS") {
        console->clickAt(0, 0);
        check(engine.getVariableStorage()->getGlobalStr1D("RESULTS", 0, eravar::kGlobalScope)
                  == "[EXIT:1]" && requests == QStringList{"BINPUTS", "WAIT"},
              "divButtonWaitAfterBlankLines: div click delivers the exit value and resumes");
    }
}

// C# endTimer -> RunEmueraProgram("") does not call MainWindow.updateInputs:
// a timeout must not consume SETTEXTBOX text at the next INPUT wait.
static void timedWaitRetainsScriptTextbox() {
  for (const bool edited : {false, true}) {
    EraEngine engine;
    auto* machine = engine.getSystemStateMachine();
    machine->setPacingEnabled(false);
    std::function<void()> expire;
    machine->setTimer([&](int, std::function<void()> callback) {
        expire = std::move(callback);
    });
    auto* table = engine.getParseTable();
    const auto built = table->buildScriptAst("TEXT_TIMEOUT.ERB", QStringList{
        "@SYSTEM_TITLE", "SETTEXTBOX \"preset\"",
        "TINPUTS 60000,\"first\"", "TONEINPUTS 60000,\"second\"",
        "INPUTS", "WAIT"});
    check(table->loadScript("TEXT_TIMEOUT.ERB", built),
          "timedWaitRetainsScriptTextbox: production load");
    table->markLoadComplete();
    auto* console = engine.getConsole();
    QStringList presets;
    QObject::connect(console, &ConsoleBackend::inputRequested, [&] (const QString&) {
        presets.append(console->textboxText());
    });
    engine.runSystem();
    const QString retainedText = edited ? "user edited" : "preset";
    if (edited) console->updateTextboxText(retainedText);
    for (const QString& expected : {QStringLiteral("first"), QStringLiteral("second")}) {
        check(bool(expire), "timedWaitRetainsScriptTextbox: timeout registered");
        auto callback = std::move(expire);
        const int echoLine = console->lineCount();
        if (callback) callback();
        check(console->lineText(echoLine) == QStringLiteral("時間切れ")
                  && console->lineText(echoLine + 1) == expected,
              "timedWaitRetainsScriptTextbox: timeout message precedes default echo and next wait");
        check(engine.getVariableStorage()->getGlobalStr1D("RESULTS", 0, eravar::kGlobalScope)
                  == expected,
              "timedWaitRetainsScriptTextbox: timeout delivers request default");
        check(console->textboxText() == retainedText,
              "timedWaitRetainsScriptTextbox: timeout preserves script or user text at next wait");
    }
    check(presets == QStringList{"preset", retainedText, retainedText},
          "timedWaitRetainsScriptTextbox: each wait publishes persistent script text once");
    // A real submission clears text before script resume, unlike a timeout.
    console->updateTextboxText("typed");
    console->submitStringText("typed");
    check(console->inputKind() == "WAIT" && console->textboxText().isEmpty(),
          "timedWaitRetainsScriptTextbox: user edit replaces script text");
  }
}

// C# MainWindow.cs:739-776 updateInputs clears the textbox before script resume.
// Read GETTEXTBOX inside the resumed script, before any subsequent wait can mask it.
static void submittedTextboxClearsBeforeResume() {
    for (const bool stringInput : {false, true}) {
        EraEngine engine;
        engine.getSystemStateMachine()->setPacingEnabled(false);
        auto* table = engine.getParseTable();
        const auto built = table->buildScriptAst("TEXT_COMMIT.ERB", QStringList{
            "@SYSTEM_TITLE", "SETTEXTBOX \"preset\"",
            stringInput ? "INPUTS" : "INPUT",
            "RESULTS:1 '= GETTEXTBOX()", "WAIT"});
        check(table->loadScript("TEXT_COMMIT.ERB", built),
              "submittedTextboxClearsBeforeResume: production load");
        table->markLoadComplete();
        engine.runSystem();
        auto* console = engine.getConsole();
        bool emptyAtSignal = false;
        if (stringInput) {
            QObject::connect(console, &ConsoleBackend::inputSubmittedString, [&] {
                emptyAtSignal = console->textboxText().isEmpty();
            });
            console->submitStringText("typed");
        } else {
            QObject::connect(console, &ConsoleBackend::inputSubmitted, [&] {
                emptyAtSignal = console->textboxText().isEmpty();
            });
            console->submitIntegerText("42");
        }
        check(console->inputKind() == "WAIT" && !engine.hasError(),
              "submittedTextboxClearsBeforeResume: resumed script reaches WAIT");
        check(engine.getVariableStorage()->getGlobalStr1D("RESULTS", 1, eravar::kGlobalScope).isEmpty(),
              "submittedTextboxClearsBeforeResume: GETTEXTBOX empty before next wait");
        check(emptyAtSignal, "submittedTextboxClearsBeforeResume: signal sees cleared textbox");
    }
}

// Private EmueraConsole.cs:1087-1089 Print(str); PrintFlush(false) occurs
// before process.DoScript (:919). Exercise real script loading and delivery,
// including defaults (:947-950,1009-1010) and OneInput truncation (:1268-1269).
static void submittedTextEchoesBeforeResume() {
    struct Case { QString instruction; QString text; QString echo; bool stringInput; bool direct; };
    const QList<Case> cases{
        {"INPUT", "+0042", "+0042", false, false},
        {"INPUT 17", "", "17", false, false},
        {"ONEINPUT", "73", "7", false, false},
        {"INPUTS", "typed text", "typed text", true, false},
        {"INPUTS \"fallback\"", "", "fallback", true, false},
        {"ONEINPUTS", "xyz", "x", true, false},
        {"INPUT", "42", "42", false, true},
        {"INPUTS", "direct", "direct", true, true},
    };
    for (const auto& test : cases) {
        EraEngine engine;
        engine.getSystemStateMachine()->setPacingEnabled(false);
        auto* table = engine.getParseTable();
        const auto built = table->buildScriptAst("ECHO_COMMIT.ERB", QStringList{
            "@SYSTEM_TITLE", test.instruction, "PRINTL after", "WAIT"});
        check(table->loadScript("ECHO_COMMIT.ERB", built),
              "submittedTextEchoesBeforeResume: production load " + test.instruction);
        table->markLoadComplete();
        engine.runSystem();
        auto* console = engine.getConsole();
        const int first = console->lineCount();
        if (test.direct) {
            if (test.stringInput) engine.provideInputString(test.text);
            else engine.provideInput(test.text.toLongLong());
        } else if (test.stringInput) {
            console->submitStringText(test.text);
        } else {
            console->submitIntegerText(test.text);
        }
        check(console->inputKind() == "WAIT" && !engine.hasError(),
              "submittedTextEchoesBeforeResume: reaches next wait " + test.instruction);
        check(console->lineText(first) == test.echo,
              "submittedTextEchoesBeforeResume: " + test.instruction
                  + " expected echo [" + test.echo + "] actual [" + console->lineText(first) + "]");
        check(console->lineText(first + 1) == "after",
              "submittedTextEchoesBeforeResume: echo precedes resumed script output");
    }
}

// A synchronous receiver may resume while the request signal is on the stack.
// Use the same production load/run path for synchronous and deferred delivery.
static void synchronousSystemInputReachesLoadMenu() {
    for (const bool synchronous : {true, false}) {
        ProcessState state;
        VariableStorage storage;
        EraParseTable table(&state);
        table.setVariableStorage(&storage);
        const auto built = table.buildScriptAst("SYNC.ERB", QStringList{"@UNUSED", "RETURN"});
        check(table.loadScript("SYNC.ERB", built),
              "synchronousSystemInputReachesLoadMenu: production load");
        table.markLoadComplete();
        SystemStateMachine machine(&state, &table);
        machine.setVariableStorage(&storage);
        machine.setPacingEnabled(false);
        int requests = 0;
        QObject::connect(&machine, &SystemStateMachine::inputKindRequested,
                         [&](const QString& kind, const QVariant&) {
            ++requests;
            check(kind == "INPUT" && state.getExecState() == ExecState::WaitSystemInput,
                  "synchronousSystemInputReachesLoadMenu: request observes committed wait state");
            if (synchronous && requests == 1) machine.resume(1);
        });

        machine.run();
        if (!synchronous) {
            check(requests == 1 && state.getSystemState() == SystemStateCode::Openning
                      && state.getExecState() == ExecState::WaitSystemInput,
                  "synchronousSystemInputReachesLoadMenu: deferred title still waits");
            machine.resume(1);
        }
        QCoreApplication::processEvents();
        check(machine.systemResult() == 1,
              "synchronousSystemInputReachesLoadMenu: accepted value retained");
        check(state.getSystemState() == SystemStateCode::LoadGameOpenning_WaitInput,
              "synchronousSystemInputReachesLoadMenu: accepted input advances to load menu");
        check(requests == 2 && state.getExecState() == ExecState::WaitSystemInput,
              "synchronousSystemInputReachesLoadMenu: only the next menu is waiting");

        // A queued continuation from the synchronous callback must not consume
        // the next menu's input; ordinary delayed cancellation still works.
        machine.resume(100);
        QCoreApplication::processEvents();
        check(requests == 3 && machine.systemResult() == 100
                  && state.getSystemState() == SystemStateCode::Openning
                  && state.getExecState() == ExecState::WaitSystemInput,
              "synchronousSystemInputReachesLoadMenu: deferred cancellation returns to title");
    }
}

// C6: exercise deferred delivery through EraEngine's production wiring.
// C# Process.SystemProc.cs (private tree):234-237 and :895-901 publish
// the request before changing SystemState; :1048-1054 returns to title.
static void deferredEngineInputPreservesBusinessOrder() {
    EraEngine engine;
    auto* machine = engine.getSystemStateMachine();
    machine->setPacingEnabled(false);
    auto* state = engine.getProcessState();
    auto* table = engine.getParseTable();
    check(table->loadScript("DEFERRED.ERB", table->buildScriptAst(
              "DEFERRED.ERB", QStringList{"@UNUSED", "RETURN"})),
          "C6 deferred: production script loads");
    table->markLoadComplete();
    QStringList events;
    QList<SystemStateCode> requestStates;
    QObject::connect(machine, &SystemStateMachine::inputKindRequested,
                     [&](const QString& kind, const QVariant&) {
        events.append("request");
        requestStates.append(state->getSystemState());
        check(kind == "INPUT" && state->getExecState() == ExecState::WaitSystemInput,
              "C6 deferred: request is waiting without delivering a value");
    });
    QObject::connect(machine, &SystemStateMachine::stateChanged,
                     [&](SystemStateCode, SystemStateCode next) {
        if (next == SystemStateCode::Openning) events.append("title-wait");
        if (next == SystemStateCode::LoadGameOpenning_Begin) events.append("load-begin");
        if (next == SystemStateCode::LoadGameOpenning_WaitInput) events.append("load-wait");
    });
    engine.runSystem();
    check(events == QStringList{"request", "title-wait"}
              && requestStates == QList<SystemStateCode>{SystemStateCode::Title_Begin},
          "C6 deferred: title request precedes caller business-state assignment");
    QCoreApplication::processEvents();
    check(requestStates.size() == 1 && machine->systemResult() == 0
              && state->getSystemState() == SystemStateCode::Openning
              && state->getExecState() == ExecState::WaitSystemInput,
          "C6 deferred: event loop cannot deliver or advance an unanswered request");

    engine.provideInput(7);
    check(requestStates.size() == 2 && requestStates.last() == SystemStateCode::Openning
              && machine->systemResult() == 7
              && state->getSystemState() == SystemStateCode::Openning
              && state->getExecState() == ExecState::WaitSystemInput,
          "C6 deferred: invalid title value is retained and requests input again");
    events.clear();
    engine.provideInput(1);
    check(events == QStringList{"load-begin", "request", "load-wait"}
              && requestStates.size() == 3
              && requestStates.last() == SystemStateCode::LoadGameOpenning_Begin
              && machine->systemResult() == 1
              && state->getSystemState() == SystemStateCode::LoadGameOpenning_WaitInput,
          "C6 deferred: load menu request precedes caller business-state assignment");
    events.clear();
    engine.provideInput(100);
    QCoreApplication::processEvents();
    check(events == QStringList{"request", "title-wait"}
              && requestStates.size() == 4 && machine->systemResult() == 100
              && state->getSystemState() == SystemStateCode::Openning
              && state->getExecState() == ExecState::WaitSystemInput,
          "C6 deferred: cancellation returns to title with one unanswered request");
}

int main(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);

    evalVarPreservesPendingInput();
    staleButtonsCannotAssignArrayIndex();
    nestedYesNoStringInput();
    scriptWaitInitializesConsoleOnce();
    divButtonWaitAfterBlankLines();
    timedWaitRetainsScriptTextbox();
    submittedTextboxClearsBeforeResume();
    submittedTextEchoesBeforeResume();
    synchronousSystemInputReachesLoadMenu();
    deferredEngineInputPreservesBusinessOrder();

    qDebug() << "Input test (script + system)";
    qDebug() << "============================";

    // =====================================================================
    qDebug() << "\nA) 脚本层输入：INPUT / ONEINPUT（整数）";
    {
        VariableStorage storage;
        ProcessState state;
        EraParseTable table(&state);
        ExpressionEvaluator evaluator;
        evaluator.setLanguageEncoding(TextEncoding::ShiftJis);
        table.setExpressionEvaluator(&evaluator);
        table.setVariableStorage(&storage);
        ExecutionEngine engine(&storage, nullptr);
        engine.setParseTable(&table);
        engine.setExpressionEvaluator(&evaluator);
        ScriptRunner runner(&table, &engine, &state, &storage);
        runner.setExpressionEvaluator(&evaluator);
        // 控制器恢复 -> 执行链继续
        QObject::connect(&state, &ProcessState::continueExecution,
                         &runner, &ScriptRunner::onContinueExecution);

        const QStringList src = {
            "@MAIN",         // 0
            "CNT = 0",       // 1
            "ONEINPUT",      // 2
            "CNT = CNT + 1", // 3
            "A = RESULT",    // 4
            "ONEINPUT",      // 5
            "CNT = CNT + 1", // 6
            "B = RESULT",    // 7
            "INPUT",         // 8
            "CNT = CNT + 1", // 9
            "C = RESULT"     // 10
        };
        check(table.loadScript("main", buildLines(table, src)), "loadScript");
        table.setEntryPoint("MAIN");

        ExecState st = runner.runToCompletion();
        check(st == ExecState::WaitInput, "第 1 次 ONEINPUT 挂起（WaitInput）");
        check(state.getExecState() == ExecState::WaitInput, "中心状态 = WaitInput");
        check(!state.isRunning(), "挂起时中心状态阻塞继续执行");

        runner.onInputProvided(3);
        check(state.getExecState() == ExecState::WaitInput, "第 2 次 ONEINPUT 挂起");
        check(storage.getSystemVariable("A", 0) == 3, "A = RESULT == 3");
        check(storage.getGlobalInt1DInCurrentFrame("CNT", 0) == 1, "CNT == 1");

        runner.onInputProvided(5);
        check(state.getExecState() == ExecState::WaitInput, "INPUT 挂起");
        check(storage.getSystemVariable("B", 0) == 5, "B = RESULT == 5");
        check(storage.getGlobalInt1DInCurrentFrame("CNT", 0) == 2, "CNT == 2");

        runner.onInputProvided(7);
        check(state.getExecState() == ExecState::Halt, "第 3 次输入后结束（Halt）");
        check(storage.getSystemVariable("C", 0) == 7, "C = RESULT == 7");
        check(storage.getGlobalInt1DInCurrentFrame("CNT", 0) == 3, "CNT == 3（三次输入都生效）");
    }

    // =====================================================================
    qDebug() << "\nB) 脚本层输入：INPUTS（字符串 -> RESULTS）";
    {
        VariableStorage storage;
        ProcessState state;
        EraParseTable table(&state);
        ExpressionEvaluator evaluator;
        evaluator.setLanguageEncoding(TextEncoding::ShiftJis);
        table.setExpressionEvaluator(&evaluator);
        table.setVariableStorage(&storage);
        ExecutionEngine engine(&storage, nullptr);
        engine.setParseTable(&table);
        engine.setExpressionEvaluator(&evaluator);
        ScriptRunner runner(&table, &engine, &state, &storage);
        runner.setExpressionEvaluator(&evaluator);
        QObject::connect(&state, &ProcessState::continueExecution,
                         &runner, &ScriptRunner::onContinueExecution);

        const QStringList src = {
            "@MAIN",              // 0
            "#DIMS INPUT_TEXT",         // 1（INPUT_TEXT 声明为字符串变量，RESULTS -> INPUT_TEXT 才走字符串赋值）
            "INPUTS",             // 2
            "INPUT_TEXT '= RESULTS",     // 3
            "LEN = STRLENS(INPUT_TEXT)" // 4
        };
        check(table.loadScript("main", buildLines(table, src)), "loadScript(INPUTS)");
        table.setEntryPoint("MAIN");
        table.markLoadComplete();

        const ExecState st = runner.runToCompletion();
        check(st == ExecState::WaitInput, "INPUTS 挂起");
        check(state.getExecState() == ExecState::WaitInput, "中心状态 = WaitInput");

        // 字符串输入路径：RESULTS 是**全局**字符串数组（C# VariableData.cs:202），
        // 与引擎（求值器 / 赋值）一致地经全局槽设置。
        storage.setGlobalStr1DInCurrentFrame(QStringLiteral("RESULTS"), 0, QStringLiteral("あいう"));
        runner.onInputProvided(0);
        check(state.getExecState() == ExecState::Halt, "字符串输入后结束");
        check(storage.getGlobalStr1DInCurrentFrame(QStringLiteral("RESULTS"), 0) == QStringLiteral("あいう"),
              "RESULTS 承载字符串输入");
        check(storage.getGlobalInt1DInCurrentFrame("LEN", 0) == 6, "STRLENS(\"あいう\") == 6（Shift-JIS 字节）");
    }

    // =====================================================================
    qDebug() << "\nB2) INPUTS 省略第 1 实参：`INPUTS , 1`（FL3.8 USERCOM_INPUT.ERB:8）";
    {
        // C# SP_INPUTS_ArgumentBuilder 按**逗号位**归位：`INPUTS , 1` 的第 1 实参
        // 空缺 -> HasDefValue=false，第 2 实参是「允许鼠标输入」。旧实现把裸
        // 逗号当成实参、又要求它必须有装载期 AST，于是 FL3.8 一按按钮就
        // 「INPUTS 参数缺少装载期 AST：,」并进 Error。
        VariableStorage storage;
        ProcessState state;
        EraParseTable table(&state);
        ExpressionEvaluator evaluator;
        evaluator.setLanguageEncoding(TextEncoding::ShiftJis);
        table.setExpressionEvaluator(&evaluator);
        table.setVariableStorage(&storage);
        ExecutionEngine engine(&storage, nullptr);
        engine.setParseTable(&table);
        engine.setExpressionEvaluator(&evaluator);
        ScriptRunner runner(&table, &engine, &state, &storage);
        runner.setExpressionEvaluator(&evaluator);
        QObject::connect(&state, &ProcessState::continueExecution,
                         &runner, &ScriptRunner::onContinueExecution);

        QVariant requestedDefault = QStringLiteral("<没有发出 inputRequested>");
        QObject::connect(&runner, &ScriptRunner::inputRequested,
                         [&requestedDefault](const QString&, const QVariant& def) {
                             requestedDefault = def;
                         });

        const QStringList src = {
            "@MAIN",                    // 0
            "#DIM LEN",                 // 1
            "INPUTS , 1",               // 2（缺省值空缺 + 允许鼠标）
            "LEN = STRLENS(RESULTS)"    // 3
        };
        check(table.loadScript("main", buildLines(table, src)), "loadScript(INPUTS , 1)");
        table.setEntryPoint("MAIN");
        table.markLoadComplete();

        const ExecState st = runner.runToCompletion();
        check(st == ExecState::WaitInput, "`INPUTS , 1` 正常挂起（不进 Error）");
        check(state.getExecState() == ExecState::WaitInput, "中心状态 = WaitInput（不是 Error）");
        // 缺省值空缺 = 没有缺省；第 2 实参 1 是鼠标输入开关，**不是**缺省字符串。
        check(!requestedDefault.isValid(),
              qPrintable(QString("缺省值为空（第 2 实参 1 只表示允许鼠标），实得 <%1>")
                             .arg(requestedDefault.toString())));

        // 空回车 / 字符串输入照常落到 RESULTS。
        storage.setGlobalStr1DInCurrentFrame(QStringLiteral("RESULTS"), 0, QStringLiteral(""));
        runner.onInputProvided(0);
        check(state.getExecState() == ExecState::Halt, "输入后结束");
        check(storage.getGlobalStr1DInCurrentFrame(QStringLiteral("RESULTS"), 0).isEmpty(),
              "空输入不套用「1」当缺省字符串");
    }

    // =====================================================================
    qDebug() << "\nC) 系统层输入：标准标题画面（无 @SYSTEM_TITLE）";
    {
        VariableStorage storage;
        ProcessState state;
        EraParseTable table(&state);
        ExpressionEvaluator evaluator;
        evaluator.setLanguageEncoding(TextEncoding::ShiftJis);
        table.setExpressionEvaluator(&evaluator);
        table.setVariableStorage(&storage);
        ExecutionEngine engine(&storage, nullptr);
        engine.setParseTable(&table);
        engine.setExpressionEvaluator(&evaluator);
        ScriptRunner runner(&table, &engine, &state, &storage);
        runner.setExpressionEvaluator(&evaluator);

        SystemStateMachine machine(&state, &table);
        machine.setVariableStorage(&storage);
        machine.setScriptRunner(&runner);
        runner.setSystemStateMachine(&machine);

        // host：捕获「无效的值」提示
        QStringList temporaries;
        ConsoleBackend console;
        int inputNotifications = 0;
        QObject::connect(&console, &ConsoleBackend::inputRequested,
                         [&inputNotifications](const QString&) { ++inputNotifications; });
        SystemHost host;
        host.printTemporaryLine = [&temporaries](const QString& t) { temporaries.append(t); };
        // 旧 wiring 同时从 host.waitInput 和 inputKindRequested 通知控制台，
        // 同一个系统等待会被 UI 看成两次请求。
        host.waitInput = [&console]() { console.notifyInputRequested(QStringLiteral("INPUT")); };
        QObject::connect(&machine, &SystemStateMachine::inputKindRequested,
                         [&console](const QString& kind, const QVariant& def) {
            console.notifyInputRequested(kind, def);
        });
        machine.setHost(host);

        // 只有 EVENTFIRST / SHOW_SHOP（没有 @SYSTEM_TITLE → 走标准标题画面）
        const QStringList src = {
            "@EVENTFIRST",  // 0
            "BEGIN SHOP",   // 1
            "",             // 2
            "@SHOW_SHOP",   // 3
            "ONEINPUT"      // 4
        };
        check(table.loadScript("t", buildLines(table, src)), "loadScript(title)");
        table.markLoadComplete();
        machine.initialize();

        ExecState st = machine.run();
        check(st == ExecState::WaitSystemInput, "标准标题画面挂起（WaitSystemInput）");
        check(state.getExecState() == ExecState::WaitSystemInput, "中心状态 = WaitSystemInput");
        check(inputNotifications == 1, "一个系统等待只通知控制台一次");
        check(state.getSystemState() == SystemStateCode::Openning, "状态 = Openning");

        // 非法值 → 重画标题，仍等待输入
        st = machine.resume(9);
        check(st == ExecState::WaitSystemInput, "非法值后仍挂起");
        check(state.getSystemState() == SystemStateCode::Openning, "状态仍为 Openning");
        check(temporaries.contains(QStringLiteral("无效的值")), "提示「无效的值」");

        // [1] → 读档画面（无 @TITLE_LOADGAME）
        st = machine.resume(1);
        check(st == ExecState::WaitSystemInput, "读档画面挂起");
        check(state.getSystemState() == SystemStateCode::LoadGameOpenning_WaitInput,
              "状态 = LoadGameOpenning_WaitInput");

        // [100] → 返回标题
        st = machine.resume(100);
        check(st == ExecState::WaitSystemInput, "返回标题后挂起");
        check(state.getSystemState() == SystemStateCode::Openning, "状态回到 Openning");
        check(machine.systemResult() == 100, "systemResult 记录最近输入");

        // [0] → 开始游戏：EVENTFIRST → BEGIN SHOP → @SHOW_SHOP → 脚本等待输入
        st = machine.resume(0);
        check(st == ExecState::WaitInput, "@SHOW_SHOP 的 ONEINPUT 挂起（脚本层输入）");
        check(state.getSystemState() == SystemStateCode::Shop_CallShowShop,
              "状态 = Shop_CallShowShop（EVENTFIRST -> BEGIN SHOP 链）");

        // 脚本层再输入仍可用：@SHOW_SHOP 返回后由 endCallShowShop 进入商店菜单等待
        st = machine.resume(1);
        check(st == ExecState::WaitSystemInput, "@SHOW_SHOP 返回后进入商店菜单等待（WaitSystemInput）");
        check(state.getSystemState() == SystemStateCode::Shop_WaitInput, "状态 = Shop_WaitInput");
    }

    // =====================================================================
    qDebug() << "\nD) 出错后 resume 不再驱动";
    {
        VariableStorage storage;
        ProcessState state;
        EraParseTable table(&state);
        SystemStateMachine machine(&state, &table);
        machine.initialize();
        state.setErrorState();
        const ExecState st = machine.resume(1);
        check(st == ExecState::Error, "Error 状态下 resume 仍为 Error（不重复执行）");
    }

    // =====================================================================
    qDebug() << "\nE) 实时/限时输入：AWAIT + INPUTMOUSEKEY";
    {
        VariableStorage storage;
        ProcessState state;
        EraParseTable table(&state);
        ExpressionEvaluator evaluator;
        evaluator.setLanguageEncoding(TextEncoding::ShiftJis);
        table.setExpressionEvaluator(&evaluator);
        table.setVariableStorage(&storage);
        ExecutionEngine engine(&storage, nullptr);
        engine.setParseTable(&table);
        engine.setExpressionEvaluator(&evaluator);
        ScriptRunner runner(&table, &engine, &state, &storage);
        runner.setExpressionEvaluator(&evaluator);
        SystemStateMachine machine(&state, &table);
        machine.setVariableStorage(&storage);
        machine.setScriptRunner(&runner);
        runner.setSystemStateMachine(&machine);

        // 手动计时器：不自动跑，测试里显式触发
        struct Pending { int ms; std::function<void()> cb; };
        QList<Pending> pending;
        machine.setTimer([&pending](int ms, std::function<void()> cb) {
            pending.append({ms, cb});
        });

        // 脚本放在 @SYSTEM_TITLE：beginTitle 会调用它（与 C# 一致）
        const QStringList src = {
            "@SYSTEM_TITLE",    // 0
            "CNT = 0",          // 1
            "AWAIT 16",         // 2
            "CNT = CNT + 1",    // 3
            "INPUTMOUSEKEY 100",// 4
            "A = RESULT",       // 5
            "INPUTMOUSEKEY",    // 6（无超时）
            "B = RESULT"        // 7
        };
        check(table.loadScript("main", buildLines(table, src)), "loadScript(AWAIT)");
        table.markLoadComplete();
        machine.initialize();

        QStringList prompts;
        QObject::connect(&runner, &ScriptRunner::inputRequested, [&](const QString& kind) { prompts.append(kind); });
        ExecState st = machine.run();
        check(prompts.isEmpty(), "AWAIT does not request input UI");
        check(st == ExecState::WaitSystemInput, "AWAIT 16 挂起（WaitSystemInput，不阻塞）");
        check(pending.size() == 1 && pending.first().ms == 16, "已登记 16ms 计时器");

        // 计时器到点 -> 自动继续 -> INPUTMOUSEKEY 100 -> 再挂起（并登记超时）
        auto fire = [&pending]() { if (!pending.isEmpty()) { auto p = pending.takeFirst(); p.cb(); } };
        fire();
        check(state.getExecState() == ExecState::WaitInput, "AWAIT 之后继续，INPUTMOUSEKEY 挂起");
        check(storage.getGlobalInt1DInCurrentFrame("CNT", 0) == 1, "AWAIT 之后继续执行了下一行");
        check(pending.size() == 1 && pending.first().ms == 100, "INPUTMOUSEKEY(100) 登记了超时计时器");

        // 超时 -> C# 语义 [4,0,0,0,0]
        fire();
        check(storage.getSystemVariable("A", 0) == 4, "INPUTMOUSEKEY 超时 RESULT = 4（对齐 C# InputMouseKey(4,...)）");
        check(state.getExecState() == ExecState::WaitInput, "第二个 INPUTMOUSEKEY（无超时）挂起");
        check(pending.isEmpty(), "无超时的 INPUTMOUSEKEY 不登记计时器");

        // 真实鼠标点击：类型=1（按下），坐标(50,60)，按钮=1
        machine.deliverInputValues({1, 50, 60, 1, 0});
        check(storage.getSystemVariable("B", 0) == 1, "INPUTMOUSEKEY 收到真实输入类型 1");
        check(storage.getSystemVariable(QStringLiteral("RESULT"), 1) == 50, "RESULT:1 = x 坐标 50");
        check(storage.getSystemVariable(QStringLiteral("RESULT"), 2) == 60, "RESULT:2 = y 坐标 60");

        // Restart, answer before timeout, then fire the old callback at the next prompt.
        pending.clear();
        state.setSystemState(SystemStateCode::Title_Begin);
        state.setExecState(ExecState::Continue);
        machine.run();
        fire();
        auto stale = pending.takeFirst().cb;
        machine.deliverInputValues({1, 20, 30, 40, -1});
        check(state.getExecState() == ExecState::WaitInput, "early mouse input reaches next prompt");
        stale();
        check(state.getExecState() == ExecState::WaitInput
                  && storage.getSystemVariable("RESULT", 0) == 1
                  && storage.getSystemVariable("RESULT", 1) == 20,
              "answered mouse timeout cannot overwrite or resume next prompt");
    }

    // =====================================================================
    qDebug() << "\nH1) 鼠标空白点击取消限时等待（只取消，不自动提交）";
    {
        ProcessState state;
        EraParseTable table(&state);
        VariableStorage storage;
        SystemStateMachine machine(&state, &table);
        machine.setVariableStorage(&storage);

        struct Pending { int ms; std::function<void()> cb; };
        QList<Pending> pending;
        machine.setTimer([&pending](int ms, std::function<void()> cb) {
            pending.append({ms, std::move(cb)});
        });

        ConsoleBackend console;
        // 普通 mouse-enabled TINPUT 的空白点击取消计时，不提交整数。
        // C# MainWindow.mainPicBox_MouseDown 的 PrimitiveMouseKey 分支
        // 在普通 MouseInput 分支之前 return，不能用它模拟普通空白输入。
        console.notifyInputRequested(QStringLiteral("TINPUT"), QVariant(), true);
        console.newline();
        QObject::connect(&console, &ConsoleBackend::timedWaitCancelRequested,
                         &machine, &SystemStateMachine::cancelTimedWait);
        machine.waitTimedInput(100, 8);
        storage.setSystemVariable(QStringLiteral("RESULT"), 0, 77);
        check(pending.size() == 1 && pending.first().ms == 100,
              "H1：限时鼠标等待已登记计时器");

        console.clickAt(0, -1, Qt::LeftButton, Qt::NoModifier);
        check(state.getExecState() == ExecState::WaitInput,
              "H1：空白点击后仍保持等待（不自动提交）");
        auto stale = pending.takeFirst().cb;
        stale();
        check(state.getExecState() == ExecState::WaitInput
                  && storage.getSystemVariable(QStringLiteral("RESULT"), 0) == 77,
              "H1：触发旧 timer 回调不交付超时默认值");
    }

    // PrimitiveMouseKey 不进入普通空白输入分支：真实 QML 事件经
    // primitiveMouse -> submitMouseKey 交付；普通 clickAt 不能取消其计时。
    // C# MainWindow.cs:596-604 / EmueraConsole.MouseDown 对应这一分流。
    {
        ProcessState state;
        EraParseTable table(&state);
        VariableStorage storage;
        SystemStateMachine machine(&state, &table);
        machine.setVariableStorage(&storage);
        QList<std::function<void()>> pending;
        machine.setTimer([&pending](int, std::function<void()> cb) {
            pending.append(std::move(cb));
        });
        ConsoleBackend console;
        console.notifyInputRequested(QStringLiteral("INPUTMOUSEKEY"), QVariant(), true);
        console.newline();
        int cancellations = 0;
        QObject::connect(&console, &ConsoleBackend::timedWaitCancelRequested,
                         &machine, &SystemStateMachine::cancelTimedWait);
        QObject::connect(&console, &ConsoleBackend::timedWaitCancelRequested,
                         [&cancellations]() { ++cancellations; });
        machine.waitMouseKey(100);
        storage.setSystemVariable(QStringLiteral("RESULT"), 0, 77);
        console.clickAt(0, -1, Qt::LeftButton, Qt::NoModifier);
        check(cancellations == 0 && state.getExecState() == ExecState::WaitInput,
              "primitive 等待不进入普通空白点击取消分支");
        check(pending.size() == 1, "primitive 超时计时器仍已登记");
        if (!pending.isEmpty()) pending.takeFirst()();
        check(storage.getSystemVariable(QStringLiteral("RESULT"), 0) == 4,
              "primitive 未收到原生输入时仍交付超时类型 4");
        for (int i = 1; i < 5; ++i)
            check(storage.getSystemVariable(QStringLiteral("RESULT"), i) == 0,
                  QStringLiteral("primitive 超时 RESULT:%1 = 0").arg(i));
    }

    // 字符串空白点击会在 mouseButtonClicked 的同步接收者中提交空串；
    // 该接收者可能立即开启下一次限时等待，取消必须发生在信号之前。
    {
        ProcessState state;
        EraParseTable table(&state);
        VariableStorage storage;
        SystemStateMachine machine(&state, &table);
        machine.setVariableStorage(&storage);

        struct Pending { int ms; std::function<void()> cb; };
        QList<Pending> pending;
        machine.setTimer([&pending](int ms, std::function<void()> cb) {
            pending.append({ms, std::move(cb)});
        });

        ConsoleBackend console;
        console.notifyInputRequested(QStringLiteral("INPUTS"), QVariant(), true);
        console.newline();
        QObject::connect(&console, &ConsoleBackend::timedWaitCancelRequested,
                         &machine, &SystemStateMachine::cancelTimedWait);
        QObject::connect(&console, &ConsoleBackend::mouseButtonClicked,
                         [&machine](int, int, const QString&, bool hitButton) {
            if (!hitButton)
                machine.waitTimedInput(200, 8);
        });
        machine.waitTimedInput(100, 7);
        check(pending.size() == 1 && pending.first().ms == 100,
              "H1 顺序回归：字符串等待先登记旧 timer");

        console.clickAt(0, -1, Qt::LeftButton, Qt::NoModifier);
        check(pending.size() == 2 && pending.last().ms == 200,
              "H1 顺序回归：空白提交后新限时等待仍登记 timer");
        auto newTimer = pending.takeLast().cb;
        auto oldTimer = pending.takeFirst().cb;
        oldTimer();
        check(state.getExecState() == ExecState::WaitInput
                  && storage.getSystemVariable(QStringLiteral("RESULT"), 0) == 0,
              "H1 顺序回归：旧 timer 不交付旧默认值");
        // 关键：取消若发生在 mouseButtonClicked 之后，就会把同步接收者刚开的
        // 新限时等待一并作废（它的 timer 还在，但世代已经对不上）—— 这一条
        // 专门抓那个顺序，新 timer 必须仍然有效。
        newTimer();
        check(storage.getSystemVariable(QStringLiteral("RESULT"), 0) == 8,
              "H1 顺序回归：新等待的超时仍然有效（没有被取消误伤）");
    }

    qDebug() << "\n限时输入超时交付缺省值（逗号是独立操作数，不能错位）";
    {
        // `TINPUT 300,1234,0,""` 的操作数列表里**逗号本身也是操作数**：
        //     [300] [,] [1234] [,] [0] [,] [""]
        // 按位置取参会整体错位 —— 缺省值读到的是 `,`（求值失败保持 0），
        // 超时就交付 0 而不是 1234。eraTW 的地图动画
        //   `TINPUT ANIMATERECOLOREDMAPS,1234,0,""`
        // 每 1 秒超时一次，交 0 恰好命中 `ELSEIF RESULT == MAIN_MAP` ->
        // 「从外面回家」，表现为「还没操作就自动返回 / 根本没机会选」。
        // 另一处：字符串字面量 `"abc"` 在操作数里是 raw="abc"+isString，
        // **不能**再当表达式求值（会被当成变量名 -> 0）。
        ProcessState state;
        EraParseTable table(&state);
        VariableStorage storage;
        ExpressionEvaluator evaluator;
        evaluator.setLanguageEncoding(TextEncoding::ShiftJis);
        table.setExpressionEvaluator(&evaluator);
        table.setVariableStorage(&storage);
        ExecutionEngine engine(&storage, nullptr);
        engine.setParseTable(&table);
        engine.setExpressionEvaluator(&evaluator);
        ScriptRunner runner(&table, &engine, &state, &storage);
        runner.setExpressionEvaluator(&evaluator);
        SystemStateMachine machine(&state, &table);
        machine.setVariableStorage(&storage);
        machine.setScriptRunner(&runner);
        runner.setSystemStateMachine(&machine);

        struct Pending2 { int ms; std::function<void()> cb; };
        QList<Pending2> pending;
        machine.setTimer([&pending](int ms, std::function<void()> cb) {
            pending.append({ms, cb});
        });

        const QStringList src = {
            "@SYSTEM_TITLE",
            "#DIMS FIX_S",                       // 未声明时按整数存，读取口径会不符
            "#DIMS T2",
            "TINPUT 300,1234,0,\"\"",     // 逗号形态 + 4 个参数
            "A = RESULT",
            "TINPUTS 300,\"abc\",0,\"\"",
            "FIX_S '= RESULTS",
            "TONEINPUTS 300,\"p\",1",
            "T2 '= RESULTS",
            "INPUT"
        };
        check(table.loadScript("main", buildLines(table, src)), "loadScript(TINPUT 缺省值)");
        table.markLoadComplete();
        machine.initialize();
        machine.run();
        check(pending.size() == 1 && pending.first().ms == 300,
              "TINPUT 300,... 登记 300ms 计时器");
        auto fire = [&pending]() { if (!pending.isEmpty()) { auto p = pending.takeFirst(); p.cb(); } };
        fire();
        check(storage.getSystemVariable("A", 0) == 1234,
              "TINPUT 超时交付**第 2 参缺省值 1234**（不是 0）");
        check(pending.size() == 1 && pending.first().ms == 300, "TINPUTS 登记计时器");
        fire();
        check(storage.getGlobalStr1DInCurrentFrame("FIX_S", 0) == QLatin1String("abc"),
              "TINPUTS 超时交付字符串缺省值 \"abc\"（字面量不可当表达式求值）");
        check(pending.size() == 1 && pending.first().ms == 300, "TONEINPUTS 登记计时器");
        fire();
        check(storage.getGlobalStr1DInCurrentFrame("T2", 0) == QLatin1String("p"),
              "TONEINPUTS 超时交付缺省值 \"p\"");
    }

    {
        ProcessState state;
        EraParseTable table(&state);
        VariableStorage storage;
        SystemStateMachine machine(&state, &table);
        machine.setVariableStorage(&storage);
        QList<std::function<void()>> callbacks;
        machine.setTimer([&](int, std::function<void()> cb) { callbacks.append(cb); });
        machine.waitMouseKey(100);
        machine.waitTimedInput(200);
        storage.setSystemVariable("RESULT", 0, 77);
        callbacks.at(0)();
        check(state.getExecState() == ExecState::WaitInput && storage.getSystemVariable("RESULT", 0) == 77,
              "stale mouse timeout cannot consume newer timed input");
        machine.awaitDelay(50);
        callbacks.at(1)();
        check(state.getExecState() == ExecState::WaitSystemInput && storage.getSystemVariable("RESULT", 0) == 77,
              "stale timed input cannot consume AWAIT");
        machine.waitMouseKey(0);
        callbacks.at(2)();
        check(state.getExecState() == ExecState::WaitInput && storage.getSystemVariable("RESULT", 0) == 77,
              "stale AWAIT callback cannot consume mouse input");
    }

    // ReadAnyKey / Void / StrValue 只恢复或写字符串；下一次整数输入必须仍写 RESULT。
    for (const QString& instruction : {QStringLiteral("WAIT"), QStringLiteral("WAITANYKEY"),
                                      QStringLiteral("FORCEWAIT"), QStringLiteral("PRINTW sentinel"),
                                      QStringLiteral("AWAIT 100"), QStringLiteral("TWAIT 100, 1"),
                                      QStringLiteral("TWAIT 100, 0"), QStringLiteral("TINPUTS 100, \"DEFAULT\"")}) {
        for (const bool timeout : {false, true}) {
            const bool pureTimer = instruction.startsWith("AWAIT") || instruction == "TWAIT 100, 1";
            const bool hasTimer = pureTimer || instruction.startsWith("TWAIT") || instruction.startsWith("TINPUTS");
            if ((pureTimer && !timeout) || (!hasTimer && timeout)) continue;
            VariableStorage storage;
            ProcessState state;
            EraParseTable table(&state);
            ExpressionEvaluator evaluator;
            table.setExpressionEvaluator(&evaluator);
            table.setVariableStorage(&storage);
            ExecutionEngine engine(&storage, nullptr);
            engine.setParseTable(&table);
            engine.setExpressionEvaluator(&evaluator);
            ScriptRunner runner(&table, &engine, &state, &storage);
            runner.setExpressionEvaluator(&evaluator);
            SystemStateMachine machine(&state, &table);
            machine.setVariableStorage(&storage);
            machine.setScriptRunner(&runner);
            runner.setSystemStateMachine(&machine);
            QList<std::function<void()>> callbacks;
            machine.setTimer([&callbacks](int, std::function<void()> cb) { callbacks.append(cb); });
            const QStringList src = {"@SYSTEM_TITLE", "RESULT = 2468", "RESULTS '= \"sentinel\"",
                                     instruction, "FLAG:0 = RESULT", "SAVESTR:0 '= RESULTS", "INPUT",
                                     "FLAG:1 = RESULT", "QUIT"};
            check(table.loadScript("main", buildLines(table, src)), "load wait preservation " + instruction);
            table.markLoadComplete();
            machine.run();
            if (timeout) {
                check(!callbacks.isEmpty(), "wait has timer " + instruction);
                if (!callbacks.isEmpty()) callbacks.first()();
            } else if (instruction.startsWith("TINPUTS")) {
                machine.resumeString("typed");
            } else {
                machine.resume(0);
            }
            check(storage.getSystemVariable("FLAG", 0) == 2468, "wait preserves RESULT " + instruction);
            const QString expectedText = instruction.startsWith("TINPUTS")
                ? (timeout ? QStringLiteral("DEFAULT") : QStringLiteral("typed")) : QStringLiteral("sentinel");
            check(storage.getGlobalStr1D("SAVESTR", 0, eravar::kGlobalScope) == expectedText, "wait/string result channel " + instruction);
            check(state.getExecState() == ExecState::WaitInput, "next INPUT waits " + instruction);
            // Once the next INPUT is active, an old timer must not consume it.
            if (!callbacks.isEmpty()) callbacks.first()();
            check(state.getExecState() == ExecState::WaitInput, "old timer cannot resume next INPUT " + instruction);
            machine.resume(42);
            check(storage.getSystemVariable("FLAG", 1) == 42, "next INPUT writes RESULT " + instruction);
        }
    }

    // =====================================================================
    qDebug() << "\nF) 任意键等待：WAIT / TWAIT skip 语义";
    {
        // eraTW DQPRINT（TUTORIAL.ERB）逐字动画 TWAIT ARG:1, 1 + 结尾 WAIT：
        // 之前「一直等待」的根因 —— WAIT 只能靠底部输入框提交数字才能通过。
        VariableStorage storage;
        ProcessState state;
        EraParseTable table(&state);
        ExpressionEvaluator evaluator;
        evaluator.setLanguageEncoding(TextEncoding::ShiftJis);
        table.setExpressionEvaluator(&evaluator);
        table.setVariableStorage(&storage);
        ExecutionEngine engine(&storage, nullptr);
        engine.setParseTable(&table);
        engine.setExpressionEvaluator(&evaluator);
        ScriptRunner runner(&table, &engine, &state, &storage);
        runner.setExpressionEvaluator(&evaluator);
        SystemStateMachine machine(&state, &table);
        machine.setVariableStorage(&storage);
        machine.setScriptRunner(&runner);
        runner.setSystemStateMachine(&machine);

        struct Pending { int ms; std::function<void()> cb; };
        QList<Pending> pending;
        machine.setTimer([&pending](int ms, std::function<void()> cb) {
            pending.append({ms, cb});
        });

        // TWAIT 100, 1 -> C# InputType.Void（纯计时，输入不能跳过，不发 inputRequested）
        // WAIT          -> C# InputType.EnterKey（任意键/点击继续）
        const QStringList src = {
            "@SYSTEM_TITLE",    // 0
            "CNT = 0",          // 1
            "TWAIT 100, 1",     // 2  纯计时
            "CNT = CNT + 1",    // 3
            "WAIT",             // 4  任意键
            "CNT = CNT + 10"    // 5
        };
        check(table.loadScript("main", buildLines(table, src)), "loadScript(WAIT)");
        table.markLoadComplete();
        machine.initialize();

        QStringList prompts;
        QObject::connect(&runner, &ScriptRunner::inputRequested,
                         [&](const QString& kind) { prompts.append(kind); });
        const ExecState st = machine.run();
        check(prompts.isEmpty(), "TWAIT skip!=0 不请求输入 UI（C# InputType.Void）");
        check(st == ExecState::WaitSystemInput, "TWAIT 100,1 挂起（纯计时）");
        check(pending.size() == 1 && pending.first().ms == 100, "已登记 100ms 计时器");

        // 到点自动继续 -> WAIT 挂起（任意键）
        if (!pending.isEmpty()) pending.takeFirst().cb();
        check(state.getExecState() == ExecState::WaitInput, "TWAIT 到点继续，WAIT 挂起");
        check(prompts.size() == 1 && prompts.first() == QLatin1String("WAIT"),
              "WAIT 请求输入 kind=WAIT");
        check(storage.getGlobalInt1DInCurrentFrame("CNT", 0) == 1, "TWAIT 之后继续执行了下一行");

        // 模拟「点击/回车」交付：submitAnyKey -> inputSubmitted(0) -> provideInput -> resume
        machine.resume(0);
        check(storage.getGlobalInt1DInCurrentFrame("CNT", 0) == 11, "WAIT 被任意键交付后继续（CNT = 11）");
    }

    {
        // PRINTW（W 后缀）：打印后等任意键（C# PRINT_WAITINPUT -> Console.ReadAnyKey）
        // 此前 requestAnyKey 信号无人接线，等待被完全忽略（教学段落不停顿）
        VariableStorage storage;
        ProcessState state;
        EraParseTable table(&state);
        ExpressionEvaluator evaluator;
        evaluator.setLanguageEncoding(TextEncoding::ShiftJis);
        table.setExpressionEvaluator(&evaluator);
        table.setVariableStorage(&storage);
        ExecutionEngine engine(&storage, nullptr);
        engine.setParseTable(&table);
        engine.setExpressionEvaluator(&evaluator);
        ScriptRunner runner(&table, &engine, &state, &storage);
        runner.setExpressionEvaluator(&evaluator);
        SystemStateMachine machine(&state, &table);
        machine.setVariableStorage(&storage);
        machine.setScriptRunner(&runner);
        runner.setSystemStateMachine(&machine);

        const QStringList src = {
            "@SYSTEM_TITLE",    // 0
            "PRINTL BEFORE",    // 1（L 后缀只换行）
            "PRINTW AFTER",     // 2  打印 + 等任意键
            "CNT = 7"           // 3
        };
        check(table.loadScript("main", buildLines(table, src)), "loadScript(PRINTW)");
        table.markLoadComplete();
        machine.initialize();

        QStringList prompts;
        QObject::connect(&runner, &ScriptRunner::inputRequested,
                         [&](const QString& kind) { prompts.append(kind); });
        const ExecState st = machine.run();
        check(st == ExecState::WaitInput, "PRINTW 打印后挂起（等任意键）");
        check(prompts.size() == 1 && prompts.first() == QLatin1String("ANYKEY"),
              "PRINTW 请求输入 kind=ANYKEY");
        machine.resume(0);
        check(storage.getGlobalInt1DInCurrentFrame("CNT", 0) == 7, "PRINTW 被任意键交付后继续（CNT = 7）");
    }

    {
        // TWAIT 时间, 0 -> C# InputType.EnterKey + Timelimit：计时器 + 可点击/回车提前结束
        VariableStorage storage;
        ProcessState state;
        EraParseTable table(&state);
        ExpressionEvaluator evaluator;
        evaluator.setLanguageEncoding(TextEncoding::ShiftJis);
        table.setExpressionEvaluator(&evaluator);
        table.setVariableStorage(&storage);
        ExecutionEngine engine(&storage, nullptr);
        engine.setParseTable(&table);
        engine.setExpressionEvaluator(&evaluator);
        ScriptRunner runner(&table, &engine, &state, &storage);
        runner.setExpressionEvaluator(&evaluator);
        SystemStateMachine machine(&state, &table);
        machine.setVariableStorage(&storage);
        machine.setScriptRunner(&runner);
        runner.setSystemStateMachine(&machine);

        struct Pending { int ms; std::function<void()> cb; };
        QList<Pending> pending;
        machine.setTimer([&pending](int ms, std::function<void()> cb) {
            pending.append({ms, cb});
        });

        const QStringList src = {
            "@SYSTEM_TITLE",    // 0
            "TWAIT 100, 0",     // 1  EnterKey + Timelimit
            "CNT = 5"           // 2
        };
        check(table.loadScript("main", buildLines(table, src)), "loadScript(TWAIT skip=0)");
        table.markLoadComplete();
        machine.initialize();

        QStringList prompts;
        QObject::connect(&runner, &ScriptRunner::inputRequested,
                         [&](const QString& kind) { prompts.append(kind); });
        const ExecState st = machine.run();
        check(st == ExecState::WaitInput, "TWAIT 100,0 挂起（WaitInput，可点击提前结束）");
        check(prompts.size() == 1 && prompts.first() == QLatin1String("TWAIT"),
              "TWAIT skip=0 请求输入 kind=TWAIT");
        check(pending.size() == 1 && pending.first().ms == 100, "TWAIT skip=0 登记了计时器");
        if (!pending.isEmpty()) pending.takeFirst().cb();
        check(storage.getGlobalInt1DInCurrentFrame("CNT", 0) == 5, "TWAIT skip=0 到点自动继续（CNT = 5）");
    }

    // =====================================================================
    qDebug() << "\nG) ConsoleBackend::submitAnyKey（任意键裁决）";
    {
        ConsoleBackend console;
        const auto expectAnyKey = [&console](const char* kind, bool ok) {
            console.notifyInputRequested(QLatin1String(kind));
            bool submitted = false;
            const QMetaObject::Connection c = QObject::connect(
                &console, &ConsoleBackend::inputSubmitted,
                [&](qint64) { submitted = true; });
            console.submitAnyKey();
            QObject::disconnect(c);
            check(submitted == ok,
                  QString(QLatin1String("%1 -> submitAnyKey %2"))
                      .arg(QLatin1String(kind), ok ? QStringLiteral("交付")
                                                   : QStringLiteral("拒绝")));
            console.notifyInputDone();
        };
        expectAnyKey("WAIT", true);
        expectAnyKey("WAITANYKEY", true);
        expectAnyKey("FORCEWAIT", true);
        expectAnyKey("ANYKEY", true);
        expectAnyKey("INPUT", false);    // 整数型输入不受任意键影响
        expectAnyKey("INPUTS", false);   // 字符串型输入不受任意键影响
    }

    qDebug() << "\n============================";
    if (g_failures == 0) {
        qDebug() << "[SUCCESS] input tests passed";
        return 0;
    }
    qDebug() << "[FAILURE]" << g_failures << "check(s) failed";
    return 1;
}