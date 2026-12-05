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
// suite_system.cpp —— 「系统流程」测试组（由 test/system 各用例合并而来）
//
// 为什么是组而不是一文件一可执行：每个小用例都自带 QCoreApplication 与 main，
// 90 多个可执行文件既是注册表的噪声，也让 `ctest -R` 的粒度细到没有意义。
// 合并规则很窄，只为可机械核对而设：
//   * 每个用例原样保留自己的注释头与函数体，包进 `namespace suite_system`；
//   * 原 `main` 改名 `run_<用例名>`，仍然各自创建/销毁 QCoreApplication
//     （Qt 允许顺序创建：未销毁前才禁止第二个实例）；
//   * 生成的 main 顺序调用，失败数相加后统一返回。
// 因此断言文本、夹具、失败信息与合并前逐字一致，只少了 90 多次进程启动。
//
// 成员：
//   test_system_flow.cpp
//   test_input.cpp
//   test_dbus_debug.cpp
//   test_getconfig.cpp
//   test_replace_config.cpp
//   test_replace_defaults.cpp
//   test_replace_display.cpp
// ---------------------------------------------------------------------------
#include "publication_mailbox.h"
#include "ast/name_pool.h"
#include "ast/name_interner.h"
#include <future>
#include <QCoreApplication>
#include <QDebug>
#include <QStringList>
#include <cstdio>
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
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QTemporaryDir>
#include <QTextStream>
#include "config_loader.h"
#include <QEventLoop>
#include <QTimer>
#include <limits>
#include "csv_loader.h"
#include "ast/print_template.h"
#include <QLoggingCategory>

namespace suite_system {

// ===========================================================================
// 原 test_system_flow.cpp
// ===========================================================================
namespace system_flow {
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
// test_system_flow.cpp
//
// 系统状态机 -> 脚本 的门控闭环回归测试（对齐 C# DoScript）：
//
//   Title_Begin ─beginTitle→ @SYSTEM_TITLE ─ONEINPUT→ (挂起)
//        └─ 输入 → BEGIN FIRST → First_Begin ─beginFirst→ @EVENTFIRST
//                └─ BEGIN SHOP → Shop_Begin ─beginShop→ @EVENTSHOP(无)
//                        └─ @SHOW_SHOP ─ONEINPUT→ (挂起)
//
// 关键回归点（曾出错）：@SYSTEM_TITLE 里的 `BEGIN FIRST` 必须被允许
// （状态机须从 Title_Begin 起步、由 beginTitle 调用 @SYSTEM_TITLE，
//  而不是把 @SYSTEM_TITLE 当普通入口脚本直接执行）。
// ---------------------------------------------------------------------------



static int g_failures = 0;

static void check(bool cond, const QString& what) {
    if (cond) qDebug().noquote() << "  [ok ]" << what;
    else { std::fprintf(stderr, "  [FAIL] %s\n", qPrintable(what)); ++g_failures; }
}

static QList<LogicalLine> buildLines(EraParseTable& table, const QStringList& src) {
    const AstResolver resolve = [&table](const QString& e) { return table.expressionAst(e); };
    QList<LogicalLine> out;
    for (int i = 0; i < src.size(); ++i) {
        out.append(AstBuilder::build(src.at(i), ScriptPosition("t.ERB", i, 0), resolve));
    }
    return out;
}

// eraTW: USERCOM -> DOTRAIN 999 -> COM999 -> SOURCE_CHECK -> CALL_COM
// -> TRYCALLFORM COM405 -> CALL OTHERREGIONS -> INPUT. Keep script CALL
// returns and the system floor separate, including separate source files.
static void outingCallChain(bool separateFiles, bool userCommand, bool eventCommand = false) {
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
    SystemHost host;
    host.trainNames = [] {
        QStringList names(1000, QString());
        names[999] = "dummy";
        return names;
    };
    host.comAbleDefault = [] { return 1; };
    machine.setHost(host);
    QStringList errors;
    QObject::connect(&machine, &SystemStateMachine::errorOccurred,
                     [&](const QString& error) { errors.append(error); });
    QObject::connect(&runner, &ScriptRunner::errorOccurred,
                     [&](const QString& error) { errors.append(error); });
    QList<QStringList> scripts{
        {"@SYSTEM_TITLE", "BEGIN TRAIN", "@SHOW_STATUS", "RETURN",
         "@SHOW_USERCOM", "RETURN", "@USERCOM", "TFLAG:3 = RESULT",
         "CALL DISPATCH", "THROW returned-after-DOTRAIN", "@DISPATCH", "DOTRAIN 999",
         "THROW continued-after-DOTRAIN"},
        {"@COM999", "FLAG:0 += 1", "RETURN 1"},
        {"@SOURCE_CHECK", "FLAG:1 += 1", "SELECTCOM = TFLAG:3", "CALL CALL_COM",
         "FLAG:5 = RESULT", "WAIT", "RETURN RESULT", "@CALL_COM",
         "TRYCALLFORM COM{SELECTCOM}", "FLAG:6 = RESULT", "RETURN RESULT"},
        {"@COM405", "FLAG:2 += 1", "CALL OTHERREGIONS(\"outing\")", "FLAG:7 = RESULT",
         "RETURN RESULT", "@OTHERREGIONS(ARGS)", "FLAG:3 += 1", "INPUT",
         "FLAG:4 = RESULT", "RETURN RESULT"}
    };
    if (eventCommand) {
        scripts[0] = {"@SYSTEM_TITLE", "BEGIN TRAIN", "@EVENTTRAIN", "#PRI",
                      "TFLAG:3 = 405", "CALL DISPATCH", "THROW returned-after-DOTRAIN",
                      "@EVENTTRAIN", "#LATER", "THROW continued-old-system-event",
                      "@DISPATCH", "DOTRAIN 999", "THROW continued-after-DOTRAIN"};
    }
    if (separateFiles) {
        for (int i = 0; i < scripts.size(); ++i) {
            const QString file = QStringLiteral("OUTING_%1.ERB").arg(i);
            check(table.loadScript(file, table.buildScriptAst(file, scripts.at(i))),
                  "outing chain loads separate file");
        }
    } else {
        QStringList source;
        for (const auto& script : scripts) source.append(script);
        check(table.loadScript("OUTING.ERB", table.buildScriptAst("OUTING.ERB", source)),
              "outing chain loads single file");
    }
    table.markLoadComplete();
    const QString context = QStringLiteral("outing separate=%1 USERCOM=%2 EVENTTRAIN=%3")
                                .arg(separateFiles).arg(userCommand).arg(eventCommand);
    ExecState result = machine.run();
    if (!eventCommand) {
        check(result == ExecState::WaitSystemInput, context + ": action menu waits");
        if (!userCommand) storage.setTflag(3, 405);
        result = machine.resume(userCommand ? 405 : 0);
    }
    check(errors.isEmpty(), context + ": no errors: " + errors.join("; "));
    check(storage.getFlag(0) == 1, context + ": COM999 executes once");
    check(storage.getFlag(1) == 1, context + ": RETURN 1 reaches SOURCE_CHECK");
    check(storage.getFlag(2) == 1, context + ": dynamic CALL reaches COM405");
    check(storage.getFlag(3) == 1 && result == ExecState::WaitInput,
          context + ": nested CALL suspends in map INPUT");
    if (storage.getFlag(3) == 1 && result == ExecState::WaitInput) {
        check(machine.resume(100) == ExecState::WaitInput && storage.getFlag(4) == 100,
              context + ": map receives selected destination");
        check(storage.getFlag(5) == 100 && storage.getFlag(6) == 100
                  && storage.getFlag(7) == 100,
              context + ": destination survives each nested CALL return");
    }
}

int run_system_flow(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);

    for (const bool separateFiles : {false, true}) {
        for (const bool userCommand : {false, true})
            outingCallChain(separateFiles, userCommand);
        outingCallChain(separateFiles, false, true);
    }

    qDebug() << "SystemStateMachine flow test";
    qDebug() << "===========================";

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

    // 收集控制台输出（PRINTL）与错误
    QStringList printed;
    QObject::connect(&engine, &ExecutionEngine::consolePrint,
                     [&printed](const QString& t, bool) { printed.append(t.trimmed()); });
    QStringList errors;
    QObject::connect(&machine, &SystemStateMachine::errorOccurred,
                     [&errors](const QString& m) { errors.append(m); });

    // 一个最小的 eraTetris 风格流程
    const QStringList src = {
        "@SYSTEM_TITLE",     // 0
        "PRINTL title",      // 1
        "ONEINPUT",          // 2
        "IF RESULT == 0",    // 3
        "BEGIN FIRST",       // 4
        "ENDIF",             // 5
        "",                  // 6
        "@EVENTFIRST",       // 7
        "BEGIN SHOP",        // 8
        "",                  // 9
        "@SHOW_SHOP",        // 10
        "PRINTL shop",       // 11
        "ONEINPUT",          // 12
        "",                  // 13
        "@SYSTEM_LOADEND",   // 14
        "PRINTL system-loadend", // 15
        "",                  // 16
        "@EVENTLOAD",        // 17
        "PRINTL eventload"   // 18
    };
    check(table.loadScript("t", buildLines(table, src)), "loadScript");
    table.markLoadComplete();
    machine.initialize();

    // AutoSave_Skipped is a reachable system state when autosave is disabled;
    // it must still have a handler so the shop flow cannot enter an error state.
    check(machine.hasHandler(SystemStateCode::AutoSave_Skipped),
          "可达状态 AutoSave_Skipped 已注册处理器");

    qDebug() << "\n1) 从 Title_Begin 起步 → 调用 @SYSTEM_TITLE → 等待输入";
    state.setSystemState(SystemStateCode::Title_Begin);
    ExecState st = machine.run();
    check(st == ExecState::WaitInput, "标题 ONEINPUT 挂起（WaitInput）");
    check(state.getSystemState() == SystemStateCode::Normal,
          "beginTitle 后状态 = Normal");
    check(printed.contains(QStringLiteral("title")), "打印了标题");
    check(errors.isEmpty(), "无错误");

    qDebug() << "\n2) 输入 0 → BEGIN FIRST → @EVENTFIRST → BEGIN SHOP → @SHOW_SHOP";
    st = machine.resume(0);
    check(st == ExecState::WaitInput, "@SHOW_SHOP 的 ONEINPUT 挂起");
    check(state.getSystemState() == SystemStateCode::Shop_CallShowShop,
          "状态推进到 Shop_CallShowShop（BEGIN 链生效）");
    check(printed.contains(QStringLiteral("shop")), "打印了商店");
    check(errors.isEmpty(), "无 BEGIN/状态机错误");
    if (!errors.isEmpty()) {
        qDebug() << "  errors:" << errors;
    }

    // A host can submit to a system request inline, including the shop retry.
    {
        SystemHost host;
        int buyAttempts = 0;
        int requests = 0;
        host.maxShopItem = [] { return 1; };
        host.itemSales = [](int) { return true; };
        host.buyItem = [&](int) { return ++buyAttempts == 2; };
        machine.setHost(std::move(host));
        const auto reply = QObject::connect(&machine, &SystemStateMachine::inputKindRequested,
            [&](const QString&, const QVariant&, InstructionToken) {
                if (++requests <= 2) machine.resume(0);
            });
        st = machine.resume(0); // Leave SHOW_SHOP's script-level ONEINPUT.
        QObject::disconnect(reply);
        check(buyAttempts == 2 && requests == 2 && st == ExecState::WaitInput && errors.isEmpty(),
              "synchronous shop retry consumes the new answer and returns to SHOW_SHOP");
        machine.setHost({});
    }

    qDebug() << "\n3) BEGIN 校验（错误消息带函数名）";
    {
        // 在 Normal 之外、不允许 BEGIN 的状态下发起 BEGIN TRAIN → 应报错
        state.setSystemState(SystemStateCode::Title_Begin);
        QString err;
        const bool ok = state.setBeginKeyword(QStringLiteral("TRAIN"), &err,
                                              QStringLiteral("MY_FUNC"));
        check(!ok, "Title_Begin 下 BEGIN TRAIN 被拒绝");
        check(err.contains(QStringLiteral("MY_FUNC")), "错误消息含发起函数名（@MY_FUNC）");
        check(err.contains(QStringLiteral("BEGIN")), "错误消息说明是 BEGIN");
    }

    // Terminal states must not be reanimated by late input callbacks. This
    // covers both the controller entry point and the ProcessState signal path.
    {
        ProcessState terminalState;
        EraParseTable terminalTable(&terminalState);
        SystemStateMachine terminalMachine(&terminalState, &terminalTable);
        int titleCalls = 0;
        SystemHost terminalHost;
        terminalHost.setDefaultTitleVisible = [&titleCalls](bool) { ++titleCalls; };
        terminalMachine.setHost(terminalHost);
        terminalState.requestHalt();

        check(terminalMachine.resume(7) == ExecState::Halt,
              "Halt 状态下 resume 保持 Halt");
        check(terminalState.getExecState() == ExecState::Halt && titleCalls == 0,
              "Halt 状态下 resume 不执行系统处理器");
        terminalState.requestResume();
        check(terminalState.getExecState() == ExecState::Halt,
              "Halt 状态下 ProcessState::requestResume 不恢复");

        terminalState.setErrorState();
        check(terminalMachine.resume(8) == ExecState::Error,
              "Error 状态下 resume 保持 Error");
        terminalState.requestResume();
        check(terminalState.getExecState() == ExecState::Error,
              "Error 状态下 ProcessState::requestResume 不恢复");
    }

    // C# force calls are fatal when their required entry is absent. Do not
    // continue into Normal and emit a second, unrelated script-end error.
    {
        VariableStorage missingStorage;
        ProcessState missingState;
        EraParseTable missingTable(&missingState);
        ExpressionEvaluator missingEvaluator;
        missingTable.setExpressionEvaluator(&missingEvaluator);
        missingTable.setVariableStorage(&missingStorage);
        ExecutionEngine missingEngine(&missingStorage, nullptr);
        missingEngine.setParseTable(&missingTable);
        missingEngine.setExpressionEvaluator(&missingEvaluator);
        ScriptRunner missingRunner(&missingTable, &missingEngine, &missingState, &missingStorage);
        missingRunner.setExpressionEvaluator(&missingEvaluator);
        SystemStateMachine missingMachine(&missingState, &missingTable);
        missingMachine.setVariableStorage(&missingStorage);
        missingMachine.setScriptRunner(&missingRunner);
        missingRunner.setSystemStateMachine(&missingMachine);
        QStringList missingErrors;
        QObject::connect(&missingMachine, &SystemStateMachine::errorOccurred,
            [&missingErrors](const QString& error) { missingErrors.append(error); });
        missingTable.loadScript("missing", buildLines(missingTable,
            {"@SYSTEM_TITLE", "BEGIN FIRST"}));
        missingTable.markLoadComplete();
        missingState.setSystemState(SystemStateCode::Title_Begin);
        check(missingMachine.run() == ExecState::Error,
              "missing required EVENTFIRST stops system execution");
        check(missingErrors.size() == 1 && missingErrors.first().contains("@EVENTFIRST"),
              "missing EVENTFIRST reports only its root cause");
        check(missingMachine.run() == ExecState::Error && missingErrors.size() == 1,
              "error state cannot advance to unexpected script end");
    }

    qDebug() << "\n4) Timed input starts at suspension";
    {
        ProcessState timedState;
        EraParseTable timedTable(&timedState);
        SystemStateMachine timedMachine(&timedState, &timedTable);
        ConsoleBackend console;
        struct Pending { int ms; std::function<void()> cb; };
        QList<Pending> pending;
        QStringList committed;
        timedMachine.setTimer([&pending](int ms, std::function<void()> cb) {
            pending.append(Pending{ms, std::move(cb)});
        });
        QObject::connect(&timedMachine, &SystemStateMachine::timedInputCommitted, &console,
                         [&committed](const QString& text) { committed.append(text); });

        timedMachine.waitTimedInput(250, 99);
        check(pending.size() == 1 && pending.first().ms == 250 && timedMachine.hasTimedWait(),
              "timeout is scheduled immediately at the requested duration");
        timedMachine.waitTimedInput(300, 42);
        check(pending.size() == 2 && pending.last().ms == 300,
              "a replacement wait immediately schedules its own timeout");
        pending.first().cb();
        check(timedState.getExecState() == ExecState::WaitInput && committed.isEmpty(),
              "a replaced wait cannot commit stale input");
        pending.last().cb();
        check(committed == QStringList{QStringLiteral("42")} && !timedMachine.hasTimedWait(),
              "the current timeout commits without any presentation event");

        timedMachine.waitTimedInput(10, 81);
        timedMachine.cancelTimedWait();
        pending.last().cb();
        check(committed.size() == 1, "explicit cancellation invalidates an already scheduled timeout");
    }

    {
        EraEngine runtime;
        auto* machine = runtime.getSystemStateMachine();
        auto* producer = runtime.getConsole();
        ConsoleBackend presenter;
        presenter.setPublicationConsumer(true);
        ConsoleBackend::Publication publication;
        producer->setPublicationSink([&](ConsoleBackend::Publication frame) { publication = std::move(frame); });
        QObject::connect(&presenter, &ConsoleBackend::timedInputPresented,
                         machine, &SystemStateMachine::startPresentedTimedWait);
        QList<int> durations;
        machine->setTimer([&](int ms, std::function<void()>) { durations.append(ms); });
        machine->setPacingEnabled(false);
        auto* table = runtime.getParseTable();
        check(table->loadScript("gated", table->buildScriptAst("gated", {
            "@SYSTEM_TITLE", "PRINT Prompt", "TINPUT 5, 1", "TWAIT 7, 0", "INPUTMOUSEKEY 9", "WAIT"})),
              "load timed presentation fixture");
        table->markLoadComplete();
        runtime.runSystem();
        const auto first = machine->pendingTimedWait();
        check(first != 0 && durations.isEmpty(), "prompt budget waits while output remains unpublished");
        producer->flush();
        check(bool(publication) && durations.isEmpty(), "producer publication alone does not start GUI timeout");
        runtime.provideInput(2); // Input wins before the first presentation.
        if (publication) publication(presenter);
        check(durations.isEmpty() && machine->pendingTimedWait() != first,
              "a late TINPUT presentation cannot arm the replacement TWAIT");
        producer->flush();
        if (publication) publication(presenter);
        if (publication) publication(presenter);
        check(durations == QList<int>{7}, "applying the matching snapshot starts the full TWAIT budget once");
        runtime.provideInput(0);
        producer->flush();
        if (publication) publication(presenter);
        check(durations == QList<int>{7, 9}, "INPUTMOUSEKEY also starts after presentation");
    }

    // C# saveCurrentState/loadPrevState: menu scripts use a separate stack,
    // then restore the caller at its next instruction, including nested loops.
    for (int scenario = 0; scenario < 3; ++scenario) {
        VariableStorage menuStorage;
        ProcessState menuState;
        EraParseTable menuTable(&menuState);
        ExpressionEvaluator menuEvaluator;
        menuTable.setExpressionEvaluator(&menuEvaluator);
        menuTable.setVariableStorage(&menuStorage);
        ExecutionEngine menuEngine(&menuStorage, nullptr);
        menuEngine.setParseTable(&menuTable);
        menuEngine.setExpressionEvaluator(&menuEvaluator);
        ScriptRunner menuRunner(&menuTable, &menuEngine, &menuState, &menuStorage);
        menuRunner.setExpressionEvaluator(&menuEvaluator);
        SystemStateMachine menuMachine(&menuState, &menuTable);
        menuMachine.setVariableStorage(&menuStorage);
        menuMachine.setScriptRunner(&menuRunner);
        menuRunner.setSystemStateMachine(&menuMachine);
        QStringList output;
        QStringList menuErrors;
        QObject::connect(&menuEngine, &ExecutionEngine::consolePrint,
            [&output](const QString& text, bool) { output.append(text.trimmed()); });
        QObject::connect(&menuMachine, &SystemStateMachine::errorOccurred,
            [&menuErrors](const QString& text) { menuErrors.append(text); });
        QObject::connect(&menuRunner, &ScriptRunner::errorOccurred,
            [&menuErrors](const QString& text) { menuErrors.append(text); });
        int saves = 0;
        SystemHost host;
        host.autoSave = [] { return false; };
        host.saveDataNos = [] { return 2; };
        host.saveTo = [&saves](int, const QString&) { ++saves; return true; };
        menuMachine.setHost(host);
        const QStringList source = scenario == 0
            ? QStringList{"@SYSTEM_TITLE", "LOADGAME", "PRINTL title-resumed", "QUIT"}
            : QStringList{"@SYSTEM_TITLE", "BEGIN SHOP", "@EVENTSHOP",
                          "CALL WORK", "PRINTL event-resumed", "QUIT",
                          "@WORK", "LOCAL:0 = 73", "FOR LOCAL:1, 0, 2", "SAVEGAME",
                          "IF LOCAL:0 != 73", "THROW local-frame-lost", "ENDIF",
                          "PRINTL caller-local-preserved", "NEXT", "RETURN",
                          "@SAVEINFO", "LOCAL:0 = 99", "REPEAT 2",
                          "CALL INFO_HELPER", "LOOP", "RETURN",
                          "@INFO_HELPER", "PRINTL save-info", "RETURN",
                          "@SHOW_SHOP", "PRINTL unexpected-redraw", "QUIT"};
        check(menuTable.loadScript("menu", buildLines(menuTable, source)),
              "load menu restore regression script");
        menuTable.markLoadComplete();
        check(menuMachine.run() == ExecState::WaitSystemInput, "menu waits for slot input");
        const qint64 input = scenario == 2 ? 0 : 100;
        ExecState result = menuMachine.resume(input);
        if (scenario != 0) {
            check(result == ExecState::WaitSystemInput, "caller loop reaches second menu");
            result = menuMachine.resume(input);
            check(output.count("caller-local-preserved") == 2, "nested caller LOCAL and loop restored after both menus");
            check(output.count("event-resumed") == 1, "EVENTSHOP resumes after nested CALL returns");
            check(!output.contains("unexpected-redraw"), "no SHOW_SHOP redraw on return");
            check(saves == (scenario == 2 ? 2 : 0), "save succeeds only for selected slot");
            check(output.count("save-info") == (scenario == 2 ? 4 : 0),
                  "SAVEINFO nested calls do not consume suspended caller frames");
        } else {
            check(output.count("title-resumed") == 1, "Normal LOADGAME cancel resumes title script");
        }
        check(result == ExecState::Halt && menuState.quitRequested(), "restored script reaches QUIT");
        check(menuErrors.isEmpty(), "menu restore has no execution errors");
    }

    // ProcessState fields not normally populated by ScriptRunner also belong to
    // the snapshot, as do an empty parse position and its jumped flag.
    {
        ProcessState savedState;
        EraParseTable savedTable(&savedState);
        savedState.setSystemState(SystemStateCode::Shop_CallEventShop);
        savedState.pushFunction("outer", ScriptPosition("outer.ERB", 12, 0));
        savedState.pushFunction("inner", ScriptPosition("inner.ERB", 34, 0));
        savedState.setCurrentMin(1);
        savedState.setBegin(BeginType::TRAIN);
        savedState.setCalledWhenNormal(false);
        PositionState position;
        position.script = "inner";
        position.line = 35;
        position.jumped = true;
        position.callStack = {Frame("outer", 13, "inner", 30)};
        savedTable.restorePosition(position);
        const auto snapshot = savedState.snapshot(&savedTable);
        savedState.clearFunctionList();
        savedState.setCurrentMin(0);
        savedTable.restorePosition(PositionState{});
        savedState.restore(snapshot, &savedTable);
        check(savedState.functionCount() == 2 && savedState.currentMin() == 1
                  && savedState.getCurrentFunctionLabel() == "inner",
              "snapshot restores ProcessState function stack and floor");
        check(savedState.getBeginType() == BeginType::TRAIN && !savedState.calledWhenNormal(),
              "snapshot restores pending BEGIN and calledWhenNormal");
        check(savedTable.depth() == 1 && savedTable.currentLine() == 35
                  && savedTable.currentScript() == "inner" && savedTable.jumpedToCurrent(),
              "snapshot restores PC, return frames and jumped flag");
        savedTable.restorePosition(PositionState{});
        const auto empty = savedState.snapshot(&savedTable);
        savedTable.restorePosition(position);
        savedState.restore(empty, &savedTable);
        check(!savedTable.hasPosition() && savedTable.depth() == 0, "snapshot restores absent position");
    }

    qDebug() << "\n===========================";
    if (g_failures == 0) {
        qDebug() << "[SUCCESS] system-flow tests passed";
        return 0;
    }
    qDebug() << "[FAILURE]" << g_failures << "check(s) failed";
    return 1;
}
} // namespace

// ===========================================================================
// 原 test_input.cpp
// ===========================================================================
namespace input {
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
            const auto generation = console->generationDebug();
            check(generation.contains("lastInputLine=AUDIT.ERB:4\n")
                      && generation.endsWith("lastValueInputLine=AUDIT.ERB:3"),
                  "scriptWaitInitializesConsoleOnce: WAIT owns its line without changing the last value-input site");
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

static void numericInputCompatibility() {
    for (const QString& command : {QStringLiteral("INPUT"), QStringLiteral("ONEINPUT")}) {
        EraEngine engine;
        engine.getSystemStateMachine()->setPacingEnabled(false);
        auto* table = engine.getParseTable();
        auto* console = engine.getConsole();
        auto* storage = engine.getVariableStorage();
        const QString script = QStringLiteral("NUMERIC_INPUT.ERB");
        const auto built = table->buildScriptAst(script, QStringList{
            "@SYSTEM_TITLE", "RESULT:1 = 7", "RESULTS:0 = sentinel", "FLAG:0 = 0",
            command + " -123, 1, 0, 1 / FLAG:0", "WAIT",
            "SKIPLOG 1", command + " 42, , 0", "FLAG:1 = RESULT:1",
            command + " 81, -1, 0, 1 / FLAG:0", "WAIT",
            command + " , 1, 0,,,", "WAIT", command + " , , , , 1",
        });
        check(table->loadScript(script, built), command + " numeric compatibility fixture loads");
        table->markLoadComplete();

        for (const QString& args : {QStringLiteral("-123, 1, 0, 99"), QStringLiteral("7,,,,,")}) {
            ParseDiagnostics diagnostics;
            const auto accepted = table->runtimeCommand(command + QLatin1Char(' ') + args, diagnostics);
            check(!accepted.isError && accepted.argument.typeOk && diagnostics.all().isEmpty(),
                  command + " accepts four integer fields or empty trailing fields: " + args);
        }
        for (const QString& args : {QStringLiteral("\"1\", 2, 3, 4"), QStringLiteral("1, \"2\", 3, 4"),
                                   QStringLiteral("1, 2, \"3\", 4"), QStringLiteral("1, 2, 3, \"4\"")}) {
            ParseDiagnostics diagnostics;
            const auto rejected = table->runtimeCommand(command + QLatin1Char(' ') + args, diagnostics);
            check(!rejected.argument.typeOk && !diagnostics.all().isEmpty(),
                  command + " rejects a string in any supplied field: " + args);
        }
        ParseDiagnostics overflowDiagnostics;
        const auto overflow = table->runtimeCommand(command + " , , , , 1", overflowDiagnostics);
        const QString countError = command + QStringLiteral(" 参数过多（最多 4 个，实得 5）");
        check(overflow.argument.typeError == countError && !overflowDiagnostics.all().isEmpty(),
              command + " rejects a populated fifth slot even when earlier slots are empty");
        bool reportedOnLoad = false;
        for (const auto& d : table->parseDiagnostics().all()) {
            if (d.file == script && d.line == 14 && d.message.startsWith(countError))
                reportedOnLoad = true;
        }
        check(reportedOnLoad, command + " reports fifth-slot overflow at load time");

        QStringList requests;
        QVariant requestedDefault;
        QObject::connect(engine.getScriptRunner(), &ScriptRunner::inputRequested, &engine,
                         [&](const QString& kind, const QVariant& def) {
                             requests.append(kind);
                             requestedDefault = def;
                         });
        engine.runSystem();
        check(requests == QStringList{command} && console->mouseInputEnabled()
                  && requestedDefault.isValid() && requestedDefault.toLongLong() == -123,
              command + " waits with a full numeric default and ignores field four at runtime");
        if (console->inputKind() != command) continue;
        console->submitIntegerText(QString());
        check(requests == QStringList{command, "WAIT"} && storage->getResult(0) == -123,
              command + " submits the full numeric default on empty Enter");
        if (console->inputKind() != "WAIT") continue;
        console->submitAnyKey();
        check(requests == QStringList{command, "WAIT", command} && storage->getResult(0) == 42
                  && storage->getResult(1) == 81 && storage->getSystemVariable("FLAG", 1) == 7
                  && storage->getGlobalStr1D("RESULTS", 0, eravar::kGlobalScope) == "sentinel",
              command + " skips for a third-field zero and writes only the selected RESULT slot");
        check(console->inputKind() == command && console->mouseInputEnabled()
                  && !requestedDefault.isValid() && !engine.getExecutionEngine()->mesSkip(),
              command + " waits and clears MesSkip when the default is omitted");
        if (console->inputKind() != command) continue;
        console->submitIntegerText(QString());
        check(requests == QStringList{command, "WAIT", command} && console->waitingInput(),
              command + " ignores empty Enter without a default");
        console->submitIntegerText("73");
        check(requests == QStringList{command, "WAIT", command, "WAIT"}
                  && storage->getResult(0) == (command == "ONEINPUT" ? 7 : 73),
              command + " keeps its keyboard submission behavior");
        if (console->inputKind() != "WAIT") continue;
        console->submitAnyKey();
        check(engine.getProcessState()->getExecState() == ExecState::Error,
              command + " cannot execute the line with a fifth argument");
    }
}

static void stringInputCompatibility() {
    for (const QString& command : {QStringLiteral("INPUTS"), QStringLiteral("ONEINPUTS")}) {
        EraEngine engine;
        engine.getSystemStateMachine()->setPacingEnabled(false);
        auto* table = engine.getParseTable();
        auto* console = engine.getConsole();
        auto* storage = engine.getVariableStorage();
        const auto result = [storage](int index) {
            return storage->getGlobalStr1D("RESULTS", index, eravar::kGlobalScope);
        };
        const QString script = QStringLiteral("STRING_INPUT.ERB");
        const auto built = table->buildScriptAst(script, QStringList{
            "@SYSTEM_TITLE", command + " @\"fallback{1 + 2}\", 1", "WAIT",
            "RESULTS:1 = sentinel", "RESULT:1 = 7", "SKIPLOG 1",
            command + " \"zero-slot\", 0, 0", "RESULTS:2 = %RESULTS:1%",
            command + " \"one-slot\", -1, 0", "WAIT",
            command + " , 1, 0,,", "WAIT",
            command + " , 0, 0, 1",
        });
        check(table->loadScript(script, built), command + " compatibility fixture loads");
        table->markLoadComplete();

        ParseDiagnostics acceptedDiagnostics;
        const auto accepted = table->runtimeCommand(command + " \"fallback\", 1, 0", acceptedDiagnostics);
        check(!accepted.isError && accepted.argument.typeOk && acceptedDiagnostics.all().isEmpty(),
              command + " accepts a third argument without an arity warning");
        ParseDiagnostics overflowDiagnostics;
        const auto overflow = table->runtimeCommand(command + " \"fallback\", 1, 0, 0", overflowDiagnostics);
        check(!overflow.argument.typeOk, command + " rejects four supplied arguments");
        ParseDiagnostics sparseDiagnostics;
        const auto sparse = table->runtimeCommand(command + " , , , 1", sparseDiagnostics);
        const QString countError = command + QStringLiteral(" 参数过多（最多 3 个，实得 4）");
        check(sparse.argument.typeError == countError && sparseDiagnostics.all().size() == 1
                  && sparseDiagnostics.all().first().code == QLatin1String(DiagCode::kArgCheck)
                  && sparseDiagnostics.all().first().message.startsWith(countError),
              command + " diagnoses a populated fourth slot at compile time");
        bool reportedOnLoad = false;
        for (const auto& d : table->parseDiagnostics().all()) {
            if (d.file == script && d.line == 13 && d.message.startsWith(countError))
                reportedOnLoad = true;
        }
        check(reportedOnLoad, command + " reports sparse overflow before the script runs");

        for (const QString& args : {QStringLiteral(", , ,"), QStringLiteral("\",\", , 0,,")}) {
            ParseDiagnostics omittedDiagnostics;
            const auto omitted = table->runtimeCommand(command + QLatin1Char(' ') + args, omittedDiagnostics);
            check(!omitted.isError && omitted.argument.typeOk && omittedDiagnostics.all().isEmpty(),
                  command + " ignores trailing empty fields and preserves a quoted comma operand");
        }

        QStringList requests;
        QVariant requestedDefault;
        QObject::connect(engine.getScriptRunner(), &ScriptRunner::inputRequested, &engine,
                         [&](const QString& kind, const QVariant& def) {
                             requests.append(kind);
                             requestedDefault = def;
                         });
        engine.runSystem();
        check(requests == QStringList{command} && console->mouseInputEnabled(),
              command + " waits with the second argument enabling mouse input");
        if (console->inputKind() != command) continue;
        console->submitStringText(QString());
        check(requests == QStringList{command, "WAIT"} && result(0) == "fallback3",
              command + " submits the full FORM default on Enter");
        if (console->inputKind() != "WAIT") continue;
        console->submitAnyKey();
        check(requests == QStringList{command, "WAIT", command} && result(0) == "zero-slot"
                  && result(1) == "one-slot" && result(2) == "sentinel" && storage->getResult(1) == 7,
              command + " skips with CanSkip 0, writes only the selected RESULTS slots and preserves MesSkip");
        if (console->inputKind() != command) continue;
        check(console->mouseInputEnabled() && !requestedDefault.isValid(),
              command + " waits without a default when the first argument is omitted during MesSkip");
        console->submitStringText(QString());
        check(requests == QStringList{command, "WAIT", command, "WAIT"} && result(0).isEmpty(),
              command + " delivers empty input for the omitted default and clears MesSkip");
        if (console->inputKind() != "WAIT") continue;
        console->submitAnyKey();
        check(engine.getProcessState()->getExecState() == ExecState::Error,
              command + " cannot execute the line rejected during load");
    }
}

static void buttonInputCompatibility() {
    const auto start = [](EraEngine& engine, const QStringList& body) {
        engine.getSystemStateMachine()->setPacingEnabled(false);
        auto* table = engine.getParseTable();
        const QString script = QStringLiteral("BUTTON_INPUT.ERB");
        QStringList lines{QStringLiteral("@SYSTEM_TITLE")};
        lines.append(body);
        check(table->loadScript(script, table->buildScriptAst(script, lines)),
              "buttonInputCompatibility: production load");
        table->markLoadComplete();
        engine.runSystem();
    };
    {
        EraEngine engine;
        auto* console = engine.getConsole();
        start(engine, {"PRINTBUTTON \"string\", \"word\"", "BINPUT 42, 1", "WAIT"});
        check(console->inputKind() == "WAIT" && engine.getVariableStorage()->getResult(0) == 42,
              "BINPUT skips a string-only menu and immediately applies its default");
    }
    for (const QString& command : {QStringLiteral("BINPUT"), QStringLiteral("BINPUTS")}) {
        QString error;
        EraEngine engine;
        QObject::connect(engine.getScriptRunner(), &ScriptRunner::errorOccurred, &engine,
                         [&](const QString& message) { error = message; });
        start(engine, {command, "WAIT"});
        check(engine.getProcessState()->getExecState() == ExecState::Error
                  && !engine.getConsole()->waitingInput()
                  && error.contains(command + " has no selectable buttons and no default value")
                  && error.contains("BUTTON_INPUT.ERB"),
              command + " reports a positioned error when both buttons and default are absent");
    }
    {
        EraEngine engine;
        auto* console = engine.getConsole();
        auto* storage = engine.getVariableStorage();
        start(engine, {"PRINT [7] seven", "BINPUT 7, 0", "BINPUT 7, 1", "WAIT"});
        check(console->inputKind() == "BINPUT" && !console->mouseInputEnabled(),
              "BINPUT recognizes an inline button in the pending print line");
        if (console->inputKind() == "BINPUT") {
            console->submitIntegerText("8");
            engine.provideInput(8);
            check(console->inputKind() == "BINPUT" && !console->mouseInputEnabled(),
                  "BINPUT rejects values without an integer button from both input paths");
            console->submitIntegerText(QString());
            check(console->inputKind() == "BINPUT" && console->mouseInputEnabled()
                      && storage->getResult(0) == 7,
                  "BINPUT installs an Enter default and preserves the reused button generation");
            if (console->inputKind() == "BINPUT") console->clickBlank(Qt::RightButton, Qt::NoModifier);
            check(console->inputKind() == "WAIT" && !console->mouseInputEnabled()
                      && storage->getResult(0) == 7 && storage->getResult(1) == 2,
                  "BINPUT with mouse enabled treats a blank click as Enter and records the button");
        }
    }
    {
        EraEngine engine;
        auto* console = engine.getConsole();
        start(engine, {"PRINTBUTTON \"number\", 42", "BINPUT 7", "WAIT"});
        if (console->inputKind() == "BINPUT") console->submitIntegerText(QString());
        check(console->inputKind() == "BINPUT", "Enter rejects a default absent from the active menu");
        if (console->inputKind() == "BINPUT") console->submitIntegerText("+0042");
        check(console->inputKind() == "WAIT" && engine.getVariableStorage()->getResult(0) == 42,
              "BINPUT accepts a typed integer matching the active button value");
    }
    for (const bool useMouse : {false, true}) {
        EraEngine engine;
        auto* console = engine.getConsole();
        auto* storage = engine.getVariableStorage();
        start(engine, {"PRINTBUTTON \"numeric\", 30000",
                       useMouse ? "BINPUTS , 1" : "BINPUTS \"30000\", 0", "WAIT"});
        check(console->inputKind() == "BINPUTS" && console->mouseInputEnabled() == useMouse,
              "BINPUTS waits on a numeric-only menu and installs the supplied mouse option");
        if (console->inputKind() == "BINPUTS") {
            console->submitStringText("030000");
            check(console->inputKind() == "BINPUTS", "BINPUTS compares the button's decimal text exactly");
            if (useMouse) console->clickAt(0, 0, Qt::MiddleButton);
            else console->submitStringText(QString());
            check(console->inputKind() == "WAIT"
                      && storage->getGlobalStr1D("RESULTS", 0, eravar::kGlobalScope) == "30000",
                  "BINPUTS accepts the numeric button as decimal text by mouse or Enter default");
            if (useMouse) {
                check(storage->getResult(1) == 3
                          && storage->getGlobalStr1D("RESULTS", 1, eravar::kGlobalScope) == "30000",
                      "BINPUTS mouse input writes the mouse button and selection metadata");
            }
        }
    }
    {
        EraEngine engine;
        auto* storage = engine.getVariableStorage();
        start(engine, {"RESULT = 5", "RESULTS = before", "PRINTBUTTON \"numeric\", 7", "SKIPLOG 1",
                       "BINPUT 7, 1, 0", "BINPUTS \"skipped\", 1, 1", "SKIPLOG 0", "WAIT"});
        check(engine.getConsole()->inputKind() == "WAIT" && storage->getResult(0) == 5
                  && storage->getResult(1) == 7
                  && storage->getGlobalStr1D("RESULTS", 0, eravar::kGlobalScope) == "before"
                  && storage->getGlobalStr1D("RESULTS", 1, eravar::kGlobalScope) == "skipped",
              "CanSkip presence preserves skip and writes defaults to slot 1 with mouse enabled");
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

static void concurrentRuntimeDomainsAreRejected() {
    using Mode = RuntimeDomainLease::Mode;
    {
        EraEngine legacy;
        bool rejected = false;
        try { EraEngine actor(nullptr, false, Mode::Threaded); }
        catch (const std::logic_error&) { rejected = true; }
        check(rejected, "threaded actor refuses existing legacy global graphics/encoding owner");
    }
    {
        EraEngine actor(nullptr, false, Mode::Threaded);
        bool second = false, legacy = false;
        try { EraEngine duplicate(nullptr, false, Mode::Threaded); }
        catch (const std::logic_error&) { second = true; }
        try { EraEngine duplicate; }
        catch (const std::logic_error&) { legacy = true; }
        check(second && legacy, "active actor rejects both another actor and a legacy engine before global initialization");
    }
    EraEngine restored;
    check(restored.getConsole() != nullptr, "domain is released after complete actor shutdown");
}

static void engineNamePoolsDoNotShareIdentifiers() {
    const auto original = eravar::internName(QStringLiteral("legacy-name"));
    const auto first = eravar::makeNamePool();
    const auto second = eravar::makeNamePool();
    {
        eravar::NamePoolScope scope(first);
        check(eravar::internName(QStringLiteral("engine-one")) == 1, "first engine starts its own identifier pool");
    }
    {
        eravar::NamePoolScope scope(second);
        check(eravar::internName(QStringLiteral("engine-two")) == 1
                  && eravar::nameOf(1) == QStringLiteral("ENGINE-TWO"),
              "another engine can reuse an id without sharing its name table");
    }
    auto task = std::async(std::launch::async, [first] {
        eravar::NamePoolScope scope(first);
        return eravar::internName(QStringLiteral("engine-one"));
    });
    check(task.get() == 1 && eravar::nameOf(original) == QStringLiteral("LEGACY-NAME"),
          "a loader job borrows the engine pool while preserving its caller's scope");
}

static void publicationMailboxBoundsAndShutdown() {
    PublicationMailbox<int, 2> mailbox;
    check(mailbox.push(1) && mailbox.push(2) && mailbox.depth() == 2,
          "publication queue admits at most its two complete batches");
    auto blocked = std::async(std::launch::async, [&] { return mailbox.push(3); });
    check(blocked.wait_for(std::chrono::milliseconds(10)) == std::future_status::timeout,
          "a full publication queue holds the producer without dropping output");
    const auto merged = mailbox.take();
    check(merged && *merged == 2 && blocked.get() && mailbox.peak() == 2,
          "GUI drain takes the newest complete state and releases producer capacity");
    check(mailbox.push(4) && mailbox.depth() == 2, "queue remains bounded after reuse");
    auto cancelled = std::async(std::launch::async, [&] { return mailbox.push(5); });
    mailbox.close();
    check(!cancelled.get(), "closing the queue wakes a waiting producer during shutdown");
}

// Input echo happens before the paced continuation, which may take several slices.
static void pacedEngineInputDefersScript() {
    EraEngine engine;
    auto* table = engine.getParseTable();
    const QString path = QStringLiteral("PACED_INPUT.ERB");
    check(table->loadScript(path, table->buildScriptAst(path, {
        "@SYSTEM_TITLE", "INPUT", "PRINTFORML script-echo-{RESULT}", "WAIT"})),
        "paced input fixture loads");
    table->markLoadComplete();
    engine.runSystem();
    auto* console = engine.getConsole();
    check(console->waitingInput(), "paced script waits for input");

    console->submitIntegerText(QStringLiteral("37"));
    check(engine.getVariableStorage()->getResult(0) == 37 && !console->waitingInput()
              && console->lineCount() == 1 && console->lineText(0) == QStringLiteral("37"),
          "paced input commits its value and echo before the script continuation");
    QEventLoop continuation;
    QTimer timeout;
    timeout.setSingleShot(true);
    QObject::connect(&timeout, &QTimer::timeout, &continuation, &QEventLoop::quit);
    QObject::connect(console, &ConsoleBackend::waitingInputChanged, &continuation, [&] {
        if (console->waitingInput()) continuation.quit();
    });
    if (!console->waitingInput()) {
        timeout.start(2000);
        continuation.exec();
    }
    check(!engine.hasError() && console->waitingInput() && console->inputKind() == "WAIT"
              && console->lineText(0) == "37" && console->lineText(1) == "script-echo-37",
          "queued script echoes the accepted value and reaches its next WAIT");
}

int run_input(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);

    evalVarPreservesPendingInput();
    staleButtonsCannotAssignArrayIndex();
    nestedYesNoStringInput();
    scriptWaitInitializesConsoleOnce();
    divButtonWaitAfterBlankLines();
    numericInputCompatibility();
    stringInputCompatibility();
    buttonInputCompatibility();
    timedWaitRetainsScriptTextbox();
    submittedTextboxClearsBeforeResume();
    submittedTextEchoesBeforeResume();
    synchronousSystemInputReachesLoadMenu();
    deferredEngineInputPreservesBusinessOrder();
    pacedEngineInputDefersScript();
    publicationMailboxBoundsAndShutdown();
    engineNamePoolsDoNotShareIdentifiers();
    concurrentRuntimeDomainsAreRejected();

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
                         [&console](const QString& kind, const QVariant& def, InstructionToken token) {
            console.notifyInputRequested(token, kind, def);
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
} // namespace

// ===========================================================================
// 原 test_dbus_debug.cpp
// ===========================================================================
namespace dbus_debug {
/*
 * emuera — live debugger semantic and CSV inspection contracts.
 * Copyright (C) 2026 yigekuyou
 * SPDX-License-Identifier: GPL-3.0-or-later
 */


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
    const QString surplusReply = debug.evalFunction("NESTED(4, 9)");
    value(surplusReply, "integer", "12");
    const auto surplusDiagnostics = reply(surplusReply).value("runtimeDiagnostics").toArray();
    check(surplusDiagnostics.size() == 1 && surplusDiagnostics.first().toObject().value("severity") == "info"
          && surplusDiagnostics.first().toObject().value("code") == "arg-check",
          "D-Bus captures structured surplus Info without failing the evaluation");
    pending.unchanged("surplus probe");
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

int run_dbus_debug(int argc, char* argv[]) {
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
} // namespace

// ===========================================================================
// 原 test_getconfig.cpp
// ===========================================================================
namespace getconfig {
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
// test_getconfig.cpp
//
// GETCONFIG / GETCONFIGS 的取值语义（对齐 C# ConfigData.GetConfigValueInERB）：
//   1. **白名单**：只有列出的配置项能被 ERB 读出；白名单外 -> 未命中
//      （Caller: GETCONFIG -> 0 / GETCONFIGS -> ""）。白名单 = ConfigLoader
//      的那一张配置键表（键 → 默认值/类型/英文别名），GuiManager 也从它读
//      界面项 —— 窗口宽高与界面项同表，所以 ウィンドウ高さ 等 6 项可读。
//      键的解析对齐 C# 的 GetItem(string)：日文键 / EngText / 枚举名，
//      ToUpper 后比较 —— `FPS`、`TEXT COLOR`、`LINE HEIGHT` 都是合法 ERB 键。
//   2. 值形态按项类型：<bool> -> "1"/"0"；<Color> -> ((R*256)+G)*256+B；
//      整数/Int64 -> 数值文本；字符串/字符/描画インターフェース -> 原样
//   3. 配置项缺省时回落 C# 内建默认值（フォントサイズ 18 / 一行の高さ 19 …）
//
// 回归动机（eraTW 1,0,400,97「画像表示設定」的选项 4/5/6 看似无效）：
//   之前 GETCONFIG 完全没接线 -> 一律 0，eraTW 的像素换算全部除以 0：
//       `画像横幅 = 默认角色画像横幅 * 拡大比率 / GETCONFIG("フォントサイズ")`
//   得到 0，输出 `<img ... height='0' width='0'>`；于是「画像尺寸」的
//   档位切换（4）与拡大/縮小（5/6）改了状态却看不出任何画面变化。
//
// 用法: test_getconfig   （自建临时目录，无外部依赖）
// ---------------------------------------------------------------------------



static int g_failures = 0;

static void check(bool cond, const QString& what) {
    if (cond) qDebug().noquote() << "  [ok ]" << what;
    else { qDebug().noquote() << "  [FAIL]" << what; ++g_failures; }
}

static bool writeConfig(const QString& path, const QString& text) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
    QTextStream ts(&f);
    ts.setEncoding(QStringConverter::Utf8);
    ts << text;
    return true;
}

static QString erbValue(const ConfigLoader& loader, const QString& key, bool* hit = nullptr) {
    QString out;
    const bool ok = loader.configValueInErb(key, out);
    if (hit) *hit = ok;
    return ok ? out : QString();
}

int run_getconfig(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);

    qDebug() << "GETCONFIG / GETCONFIGS test";
    qDebug() << "==========================";

    const QString kFont   = QString::fromUtf8("フォントサイズ");
    const QString kLine   = QString::fromUtf8("一行の高さ");
    const QString kWidth  = QString::fromUtf8("ウィンドウ幅");
    const QString kIf     = QString::fromUtf8("描画インターフェース");
    const QString kAuto   = QString::fromUtf8("オートセーブを行なう");
    const QString kFore   = QString::fromUtf8("文字色");
    const QString kMoney  = QString::fromUtf8("お金の単位");
    const QString kHeight = QString::fromUtf8("ウィンドウ高さ");   // 界面项同表 -> 可读
    const QString kBook   = QString::fromUtf8("存在しない設定");   // 白名单外

    qDebug() << "\n1) 空配置：白名单命中 -> C# 内建默认值";
    {
        ConfigLoader loader;
        bool hit = false;
        check(erbValue(loader, kFont, &hit) == QStringLiteral("18") && hit,
              "GETCONFIG(フォントサイズ) 默认 18");
        check(erbValue(loader, kLine) == QStringLiteral("19"), "一行の高さ 默认 19");
        check(erbValue(loader, kWidth) == QStringLiteral("760"), "ウィンドウ幅 默认 760");
        check(erbValue(loader, kIf) == QStringLiteral("TEXTRENDERER"),
              "描画インターフェース 默认 TEXTRENDERER");
        check(erbValue(loader, kMoney) == QStringLiteral("$"), "お金の単位 默认 $");
        check(erbValue(loader, kFore) == QStringLiteral("12632256"),
              "文字色 默认 192,192,192 -> ((192*256)+192)*256+192 = 12632256");
    }

    qDebug() << "\n2) 白名单 = 键表：界面项可读，表外仍未命中（GETCONFIG -> 0）";
    {
        ConfigLoader loader;
        bool hit = true;
        // 契约变更（2026-10-25）：ウィンドウ高さ 等 6 个界面项进了同一张键表，
        // 于是也进 ERB 白名单 —— C# 的 ConfigData 同样把它们算作配置项；
        // 空配置下读到的是表内默认值（窗口默认高 480）。
        erbValue(loader, kHeight, &hit);
        check(hit && erbValue(loader, kHeight) == QStringLiteral("480"),
              "ウィンドウ高さ 可读且默认 480（与舞台缺省高同一事实）");
        check(erbValue(loader, QString::fromUtf8("フレーム毎秒")) == QStringLiteral("60"),
              "フレーム毎秒 可读，默认 60");
        check(erbValue(loader, QString::fromUtf8("履歴ログの行数")) == QStringLiteral("5000"),
              "履歴ログの行数 可读，默认 5000");
        check(erbValue(loader, QString::fromUtf8("スクロール行数")) == QStringLiteral("1"),
              "スクロール行数 可读，默认 1");
        check(erbValue(loader, QString::fromUtf8("ウィンドウの高さを可変にする")) == QStringLiteral("1"),
              "ウィンドウの高さを可変にする 可读，默认 1（bool）");
        check(erbValue(loader, QString::fromUtf8("起動時にウィンドウを最大化する")) == QStringLiteral("0"),
              "起動時にウィンドウを最大化する 可读，默认 0（bool）");
        erbValue(loader, kBook, &hit);
        check(!hit, "不存在的键 -> 未命中");
        check(!ConfigLoader::isErbConfigKey(kBook), "isErbConfigKey：表外 -> false");
        // C# 的 GetItem(string) 对 Name/Text/EngText 做同一个 ToUpper 比较：
        // 日文键与 EngText 是 ERB 键（eraTW 用的就是 FPS / TEXT COLOR / LINE HEIGHT），
        // 而混合大小写的 ConfigCode 枚举名（WindowX）不是。
        check(ConfigLoader::isErbConfigKey(QStringLiteral("FPS"))
                  && ConfigLoader::isErbConfigKey(QStringLiteral("fps")),
              "EngText：FPS / fps 都是 ERB 键（大小写不敏感）");
        check(ConfigLoader::isErbConfigKey(QStringLiteral("TEXT COLOR"))
                  && ConfigLoader::isErbConfigKey(QStringLiteral("LINE HEIGHT")),
              "EngText：TEXT COLOR / LINE HEIGHT 是 ERB 键");
        check(!ConfigLoader::isErbConfigKey(QStringLiteral("WindowX")),
              "枚举名 WindowX 不是 ERB 键（C# 比 Name 时查询串已 ToUpper）");
        check(erbValue(loader, QStringLiteral("Window width")) == QStringLiteral("760"),
              "EngText：Window width 可读（枚举名 WindowX 的同义英文键）");
        check(ConfigLoader::isErbConfigKey(kFont) && ConfigLoader::isErbConfigKey(kIf)
                  && ConfigLoader::isErbConfigKey(kFore),
              "isErbConfigKey：日文键也命中");
    }

    qDebug() << "\n3) 配置文件里的值覆盖默认（eraTW 风格：YES/NO 布尔、R,G,B 颜色）";
    {
        QTemporaryDir tmp;
        const QString path = tmp.filePath(QStringLiteral("emuera.config"));
        check(writeConfig(path, QString::fromUtf8(
                  ";eraTW 风格（键为日文，值为日文/数值）\n"
                  "フォントサイズ:16\n"
                  "一行の高さ:16\n"
                  "ウィンドウ幅:1400\n"
                  "ウィンドウ高さ:750\n"
                  "描画インターフェース:TEXTRENDERER\n"
                  "オートセーブを行なう:YES\n"
                  "文字色:10,20,30\n")),
              "写出 emuera.config");

        ConfigLoader loader;
        check(loader.loadConfigFile(path), "loadConfigFile 成功");
        check(erbValue(loader, kFont) == QStringLiteral("16"), "フォントサイズ 16（覆盖默认 18）");
        check(erbValue(loader, kLine) == QStringLiteral("16"), "一行の高さ 16");
        check(erbValue(loader, kWidth) == QStringLiteral("1400"), "ウィンドウ幅 1400");
        check(erbValue(loader, kIf) == QStringLiteral("TEXTRENDERER"), "描画インターフェース 文本");
        check(erbValue(loader, kAuto) == QStringLiteral("1"), "オートセーブ YES -> \"1\"（不是原样 YES）");
        check(erbValue(loader, kFore) == QStringLiteral("660510"),
              "文字色 10,20,30 -> ((10*256)+20)*256+30 = 660510");
        // 契约变更（2026-10-25）：ウィンドウ高さ 现在可读（此前恒 0 -> 修 bug）
        check(erbValue(loader, kHeight) == QStringLiteral("750"), "ウィンドウ高さ 750（可读）");
    }

    qDebug() << "\n4) 回归：eraTW 的像素换算不再除以 0"
             << "（画像横幅 = 広幅 * 比率 / GETCONFIG(フォントサイズ)）";
    {
        QTemporaryDir tmp;
        const QString path = tmp.filePath(QStringLiteral("emuera.config"));
        writeConfig(path, QString::fromUtf8("フォントサイズ:16\n一行の高さ:16\nウィンドウ幅:1400\n"));
        ConfigLoader loader;
        loader.loadConfigFile(path);

        const int fontSize = erbValue(loader, kFont).toInt();
        const int lineHeight = erbValue(loader, kLine).toInt();
        const int winWidth = erbValue(loader, kWidth).toInt();
        check(fontSize > 0, QString("フォントサイズ=%1 (>0)").arg(fontSize));
        check(lineHeight > 0, QString("一行の高さ=%1 (>0)").arg(lineHeight));
        check(winWidth > 0, QString("ウィンドウ幅=%1 (>0)").arg(winWidth));

        // eraTW OPTION_画像表示詳細設定：默认角色画像横幅=180、拡大比率=100+isModifier
        const int bannerW = 180;
        const int ratio = 100;                       // isModifier=0
        const int heightPx = bannerW * ratio / fontSize;   // 画像縦幅
        check(heightPx > 0, QString("画像縦幅 = 180*100/%1 = %2 (>0，修复前恒 0)")
                                .arg(fontSize).arg(heightPx));
        check(heightPx == 1125, "180*100/16 = 1125（对齐 Emuera 的 TextRenderer 像素）");

        // 拡大/縮小（选项 5/6）真的改变像素：+10% -> 1237
        const int ratio1 = 110;
        check(bannerW * ratio1 / fontSize != heightPx,
              QString("isModifier +10 -> %1 ≠ %2（画面尺寸才看得出变化）")
                  .arg(bannerW * ratio1 / fontSize).arg(heightPx));

        // 窗口宽超限时的回落：100*1400/1/180 = 777
        const int clamped = 100 * winWidth / 1 / bannerW;
        check(clamped > 0, QString("窗口宽限幅计算 = %1 (>0)").arg(clamped));
    }

    {
        QTemporaryDir tmp;
        const QString path = tmp.filePath(QStringLiteral("emuera.config"));
        writeConfig(path, QString::fromUtf8("フォントサイズ:21\n文字色:1,2,3\n"));
        ConfigLoader loader;
        loader.loadConfigFile(path);
        writeConfig(path, QString::fromUtf8("フォントサイズ:31\n文字色:3,2,1\n"));
        check(erbValue(loader, kFont) == "21", "runtime config reads loaded snapshot");
        loader.clearFiles(); loader.loadConfigFile(path);
        check(erbValue(loader, kFont) == "31", "explicit reload reads external changes");
        loader.setConfig(QString::fromUtf8("文字色"), "4,5,6");
        check(erbValue(loader, kFore) == "263430", "settings edit rebuilds converted values");
    }
    qDebug() << "\n5) eraTW 回归：英文键（FPS / TEXT COLOR / LINE HEIGHT）取值不落到 0"
             << "（COLOREDOPTION.ERB: 1000 / GETCONFIG(FPS)）";
    {
        QTemporaryDir tmp;
        const QString path = tmp.filePath(QStringLiteral("emuera.config"));
        // eraTW 随包 emuera.config 的真实写法（英文键 = C# 配置项的 EngText）
        writeConfig(path, QString::fromUtf8("FPS:3\nLINE HEIGHT:19\nTEXT COLOR:192,192,192\n"));
        ConfigLoader loader;
        loader.loadConfigFile(path);

        check(erbValue(loader, QStringLiteral("FPS")) == "3",
              "GETCONFIG(\"FPS\") 读到文件值 3（修复前：未命中 -> 0）");
        check(erbValue(loader, QString::fromUtf8("フレーム毎秒")) == "3",
              "日文键读到同一个值 3（别名与规范键是同一项）");
        check(erbValue(loader, QStringLiteral("fps")) == "3", "大小写不敏感：fps -> 3");
        check(erbValue(loader, QStringLiteral("LINE HEIGHT")) == "19",
              "GETCONFIG(\"LINE HEIGHT\") = 19");
        check(erbValue(loader, QStringLiteral("TEXT COLOR")) == "12632256",
              "GETCONFIG(\"TEXT COLOR\") = 192,192,192 的打包值 12632256");

        const int fps = erbValue(loader, QStringLiteral("FPS")).toInt();
        check(fps > 0, QString("FPS=%1 (>0；修复前恒 0)").arg(fps));
        check(fps > 0 && 1000 / fps == 333, "ANIMATERECOLOREDMAPS = 1000 / 3 = 333");
        const int lineHeight = erbValue(loader, QStringLiteral("LINE HEIGHT")).toInt();
        check(lineHeight > 0 && 300 / lineHeight == 15,
              "REPEAT 300 / GETCONFIG(\"LINE HEIGHT\") = 15");
    }
    {
        QTemporaryDir tmp;
        const QString defaults = tmp.filePath("_default.config");
        const QString user = tmp.filePath("emuera.config");
        const QString fixed = tmp.filePath("fixed.config");
        const QString fps = QStringLiteral("フレーム毎秒");
        const QString size = QStringLiteral("フォントサイズ");
        const QString defaultsText = QStringLiteral("フレーム毎秒:5\nフォントサイズ:18\n");
        const QString fixedText = QStringLiteral("FPS:2\n");
        writeConfig(defaults, defaultsText);
        writeConfig(user, QStringLiteral("; user settings\nfps:3\nFont size:21\nUnknown:untouched\n"));
        writeConfig(fixed, fixedText);
        ConfigLoader loader;
        loader.loadConfigFile(user, 1);
        loader.loadConfigFile(defaults, 0);
        check(loader.getInt(fps) == 3 && erbValue(loader, "fPs") == "3", "case and alias are resolved before priority");
        loader.loadConfigFile(fixed, 2);
        check(loader.isLocked(fps) && loader.getConfig("fps") == "2" && erbValue(loader, fps) == "2",
              "fixed.config locks the canonical key across aliases");
        check(!loader.setConfig("fps", "9") && !loader.saveUserConfig(user, {{fps, "9"}, {size, "24"}})
                  && loader.configInt(size) == 21, "a locked edit rejects the whole update");
        check(!loader.saveUserConfig(tmp.filePath("missing/emuera.config"), {{size, "24"}})
                  && loader.configInt(size) == 21, "failed persistence does not update live values");
        check(loader.saveUserConfig(user, {{size, "24"}}) && loader.configInt(size) == 24,
              "user-only update refreshes effective values");
        const auto text = TextCodecUtil::readFile(user);
        check(text.contains("; user settings\nfps:3\nFont size:24\nUnknown:untouched\n"),
              "update preserves English spelling, comments and unrelated entries");
        check(TextCodecUtil::readFile(defaults) == defaultsText && TextCodecUtil::readFile(fixed) == fixedText,
              "user update never rewrites package config");
        check(!ConfigLoader::isErbConfigKey("DirectoryLoadMode") && !ConfigLoader::isErbConfigKey("PostEffectMode"),
              "internal settings stay outside the ERB contract");
    }
    qDebug() << "\n==========================";
    if (g_failures == 0) {
        qDebug() << "[SUCCESS] getconfig tests passed";
        return 0;
    }
    qDebug() << "[FAILURE]" << g_failures << "check(s) failed";
    return 1;
}
} // namespace

// ===========================================================================
// 原 test_replace_config.cpp
// ===========================================================================
namespace replace_config {


static int failures = 0;
static void check(bool ok, const char* label) {
    std::fprintf(stderr, "[%s] %s\n", ok ? "ok" : "FAIL", label);
    if (!ok) ++failures;
}
static bool writeText(const QString& path, const QString& text) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    return TextCodecUtil::writeFile(path, text, TextEncoding::Utf8Bom);
}
static QByteArray bytes(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

static void parserAndPersistence() {
    QTemporaryDir temp;
    const QString replace = temp.filePath("_rEpLaCe.CsV");
    const QString main = temp.filePath("emuera.config");
    const QString fixed = temp.filePath("_fixed.config");
    check(writeText(main, QStringLiteral("販売アイテム数:42\nフォントサイズ:21\n")), "write ordinary config");
    check(writeText(replace, QStringLiteral(
        " ; comment\r\n販売アイテム数, 0\r\n"
        "お金の単位: gold,coin:unit\nシステムメニュー0, \"quoted\"\n"
        "COM_ABLE初期値:0\n単位の位置,後\nPBANDの初期値, 9223372036854775807\n"
        "RELATIONの初期値,-7\nBAR文字1,■\n"
        "販売アイテム数,invalid\nBAR文字1,too long\n"
        "フォントサイズ,99\n未知の設定,1\n_Replace.csvを利用する,NO\n"
        "missing delimiter\n時間切れ表示,\n")), "write BOM/CRLF replacement config");
    const QByteArray original = bytes(replace);
    ConfigLoader loader;
    check(loader.loadConfigFile(main), "load main config");
    check(loader.loadReplaceFile(temp.filePath("_Replace.csv")), "load mixed-case replacement path");
    check(loader.getInt(QStringLiteral("販売アイテム数"), 100) == 0,
          "replacement overrides main and invalid later number preserves valid value");
    qint64 number = 0;
    check(loader.integerConfigValueInErb(QStringLiteral("販売アイテム数"), number) && number == 0,
          "GETCONFIG integer cache sees replacement");
    check(loader.integerConfigValueInErb(QStringLiteral("PBANDの初期値"), number)
              && number == Q_INT64_C(9223372036854775807), "Int64 value is not narrowed");
    check(loader.getInt(QStringLiteral("RELATIONの初期値")) == -7, "signed integer replacement");
    check(loader.configText(QStringLiteral("お金の単位")) == QStringLiteral("gold,coin:unit"),
          "value keeps subsequent comma and colon");
    check(loader.configText(QStringLiteral("システムメニュー0")) == QStringLiteral("\"quoted\""),
          "replacement strings retain literal quotes");
    check(loader.configText(QStringLiteral("BAR文字1")) == QStringLiteral("■"),
          "invalid multi-character value preserves previous character");
    check(!loader.getBool(QStringLiteral("単位の位置"), true), "Japanese currency position is parsed");
    check(loader.getInt(QStringLiteral("フォントサイズ")) == 21
              && !loader.hasConfig(QStringLiteral("未知の設定"))
              && !loader.hasConfig(QStringLiteral("_Replace.csvを利用する")),
          "replacement whitelist rejects ordinary config keys and unknown keys");
    check(loader.configInt(QStringLiteral("表示するセーブデータ数")) == 20,
          "omitted keys retain built-in defaults");
    check(writeText(fixed, QStringLiteral("販売アイテム数:9\n")) && loader.loadConfigFile(fixed),
          "load fixed declaration");
    check(loader.getInt(QStringLiteral("販売アイテム数")) == 9, "fixed declaration remains locked");
    loader.setConfig(QStringLiteral("フォントサイズ"), "23");
    check(loader.saveAll() == 2 && bytes(replace) == original,
          "saving ordinary settings leaves replacement file byte-for-byte intact");
    loader.clearFiles();
    check(!loader.hasConfig(QStringLiteral("販売アイテム数"))
              && loader.configInt(QStringLiteral("販売アイテム数")) == 100,
          "clearFiles discards replacement values and converted caches");
    if (TextCodecUtil::canEncode(TextEncoding::ShiftJis)) {
        check(TextCodecUtil::writeFile(replace, QStringLiteral("販売アイテム数,3\n"), TextEncoding::ShiftJis),
              "write Shift-JIS replacement");
        loader.setReadEncoding(TextEncoding::ShiftJis);
        check(loader.loadReplaceFile(replace) && loader.configInt(QStringLiteral("販売アイテム数")) == 3,
              "replacement honors configured text encoding");
    }
}

static bool load(EraEngine& engine, const QString& game, bool async) {
    if (!async) {
        if (engine.getGameDirectory() == game) engine.reload();
        else engine.setGameDirectory(game);
        return !engine.hasError();
    }
    QEventLoop loop;
    bool completed = false;
    bool ok = false;
    const auto connection = QObject::connect(&engine, &EraEngine::scriptsLoaded, &loop, [&](bool loaded) {
        completed = true;
        ok = loaded;
        loop.quit();
    });
    QTimer guard;
    guard.setSingleShot(true);
    QObject::connect(&guard, &QTimer::timeout, &loop, &QEventLoop::quit);
    guard.start(10000);
    if (engine.getGameDirectory() == game) engine.reloadAsync();
    else engine.loadAsync(game);
    if (!completed) loop.exec();
    QObject::disconnect(connection);
    return completed && ok && !engine.hasError();
}

// Check the values after production loading, not by injecting ConfigLoader into storage.
static void replacementState(EraEngine& engine, bool enabled) {
    auto* storage = engine.getVariableStorage();
    check(storage->variableConfig().getSize1D("EXPLV") == 1001
              && storage->getExplv(1000) == (enabled ? 73 : 0)
              && storage->getExplv(1) == (enabled ? 0 : 1)
              && storage->getPband(0) == (enabled ? 9 : 4)
              && storage->getPalamlv(1) == (enabled ? 91 : 100)
              && storage->getPalamlv(2) == (enabled ? 0 : 500),
          "replacement defaults are applied after VariableSize, or restored on reload");
    check(engine.property("titleMenu0").toString() == (enabled ? QStringLiteral("New game") : QStringLiteral("最初からはじめる"))
              && engine.property("titleMenu1").toString() == (enabled ? QStringLiteral("Continue") : QStringLiteral("ロードしてはじめる"))
              && engine.property("loadingMessage").toString() == (enabled ? "Loading fixture" : "Now Loading...")
              && engine.property("drawLineText").toString() == (enabled ? "+-" : "-"),
          "QML display properties read replacement text or C# defaults after reload");
}

static void gameLoading(bool async) {
    QTemporaryDir temp;
    const QString game = temp.path();
    const QString replace = temp.filePath("cSv/_rEpLaCe.CsV");
    // EXPLV:1000 is beyond the built-in capacity: injecting before VariableSize loses it.
    const QString replacements = QStringLiteral(
        "販売アイテム数,0\nPBANDの初期値,9\nPALAMLVの初期値,0/91\n"
        "RELATIONの初期値,-17\n汚れの初期値,8/9\n"
        "システムメニュー0,New game\nシステムメニュー1,Continue\n"
        "起動時簡略表示,Loading fixture\nDRAWLINE文字,+-\nEXPLVの初期値,")
        + QStringLiteral("0/").repeated(1000) + QStringLiteral("73\n");
    check(writeText(temp.filePath("cSv/_default.config"), QStringLiteral("販売アイテム数:17\n"))
              && writeText(temp.filePath("emuera.config"), QStringLiteral("販売アイテム数:42\nオートセーブを行なう:NO\n"))
              && writeText(replace, replacements)
              && writeText(temp.filePath("cSv/VariableSize.csv"), QStringLiteral(
                  "EXPLV,1001\nPALAMLV,3\nPBAND,2\nSTAIN,3\nRELATION,4\n"))
              && writeText(temp.filePath("cSv/Chara7.csv"), QStringLiteral("NO,7\nNAME,Seven\nRELATION,1,0\n"))
              && writeText(temp.filePath("eRb/MAIN.ERB"), QStringLiteral(
                  "@SYSTEM_TITLE\nRESETDATA\nADDCHARA 7\nDRAWLINE\nBEGIN SHOP\n@SHOW_SHOP\nRETURN\n"
                  "@USERSHOP\nDRAWLINE\nFLAG:0 += 1\nFLAG:1 = RESULT\nRETURN 1\n")), "write replacement/SHOP fixture");
    EraEngine engine;
    engine.getSystemStateMachine()->setPacingEnabled(false);
    int displayNotifications = 0;
    QObject::connect(&engine, &EraEngine::replacementDisplayChanged, &engine,
                     [&] { ++displayNotifications; });
    QStringList printedLines;
    QObject::connect(engine.getExecutionEngine(), &ExecutionEngine::consolePrint, &engine,
                     [&](const QString& text, bool newline) { if (newline) printedLines.append(text); });
    const bool loaded = load(engine, game, async);
    check(loaded, async ? "asynchronous load succeeds" : "synchronous load succeeds");
    if (!loaded) return;
    check(displayNotifications > 0, "loading replacement display values notifies QML");
    check(engine.configValue(QStringLiteral("販売アイテム数")) == "0", "game load applies replacement after main/default");
    replacementState(engine, true);
    auto* storage = engine.getVariableStorage();
    storage->addChara(7);
    check(storage->getCharaInt("RELATION", 0, 0) == -17
              && storage->getCharaInt("RELATION", 0, 1) == 0,
          "loaded replacement defaults reach ADDCHARA while preserving CSV explicit zero");
    storage->setPband(0, 123);
    storage->setExplv(1000, 123);
    storage->setPalamlv(1, 123);
    engine.getExecutionEngine()->setMaxLineUnits(5);
    engine.runSystem();
    replacementState(engine, true);
    check(storage->charaNum() == 1 && storage->getCharaInt("RELATION", 0, 0) == -17
              && storage->getCharaInt("RELATION", 0, 1) == 0,
          "real RESETDATA and ADDCHARA restore loaded defaults and retain CSV templates");
    storage->resetStain(0);
    check(storage->getCharaInt("STAIN", 0, 0) == 8 && storage->getCharaInt("STAIN", 0, 2) == 0,
          "loaded STAIN replacement reaches character reset");
    check(printedLines.contains("+-+-+"), "real DRAWLINE repeats and clips loaded replacement text");
    for (qint64 input : {0, 1, 999}) {
        const qint64 before = storage->getSystemVariable(QStringLiteral("FLAG"), 0);
        engine.provideInput(input);
        check(!engine.hasError()
                  && storage->getSystemVariable(QStringLiteral("FLAG"), 0) == before + 1
                  && storage->getSystemVariable(QStringLiteral("FLAG"), 1) == input,
              "real SHOP input reaches USERSHOP with original RESULT");
    }

    const QString fixed = temp.filePath("cSv/_fixed.config");
    const auto reloadAndCheck = [&](bool enabled) {
        const int before = displayNotifications;
        const bool ok = load(engine, game, async);
        check(ok, "replacement fixture reload succeeds");
        if (!ok) return;
        check(displayNotifications > before, "reload publishes replacement display changes");
        check(storage->charaNum() == 0, "reload clears runtime character list");
        replacementState(engine, enabled);
        check(engine.configValue(QStringLiteral("販売アイテム数")) == (enabled ? "0" : "42"),
              "reload applies replacement gating without stale config cache");
        printedLines.clear();
        engine.getExecutionEngine()->setMaxLineUnits(5);
        engine.runSystem();
        storage->resetStain(0);
        check(!engine.hasError() && printedLines.contains(enabled ? "+-+-+" : "-----")
                  && storage->getCharaInt("RELATION", 0, 0) == (enabled ? -17 : 0)
                  && storage->getCharaInt("RELATION", 0, 1) == 0
                  && storage->getCharaInt("STAIN", 0, 0) == (enabled ? 8 : 0)
                  && storage->getCharaInt("STAIN", 0, 2) == (enabled ? 0 : 2),
              "real DRAWLINE and character defaults follow the reloaded replacement state");
    };
    check(writeText(fixed, QStringLiteral("启用_Replace.csv:NO\n")), "disable replacement via Chinese alias");
    reloadAndCheck(false);
    // Exercise live edits with replacement disabled, so file precedence does not mask them.
    struct DisplayChange { const char* key; const char* property; const char* value; };
    for (const auto& change : {DisplayChange{"システムメニュー0", "titleMenu0", "Live new"},
                              DisplayChange{"システムメニュー1", "titleMenu1", "Live load"},
                              DisplayChange{"起動時簡略表示", "loadingMessage", "Live loading"},
                              DisplayChange{"DRAWLINE文字", "drawLineText", "="}}) {
        const int before = displayNotifications;
        check(engine.setConfigValue(QString::fromUtf8(change.key), QString::fromUtf8(change.value))
                  && displayNotifications > before
                  && engine.property(change.property).toString() == QString::fromUtf8(change.value),
              "setConfigValue updates each display property and emits its notification");
    }
    printedLines.clear();
    engine.provideInput(999);
    check(!engine.hasError() && printedLines.contains("====="), "real DRAWLINE reads live configuration updates");

    check(writeText(fixed, QStringLiteral("_Replace.csvを利用する:YES\n")), "enable replacement via canonical key");
    reloadAndCheck(true);
    check(QFile::remove(replace), "remove replacement file");
    reloadAndCheck(false);
    const QString user = temp.filePath("emuera.config");
    const auto fixedBytes = bytes(fixed);
    const auto userBytes = bytes(user);
    check(!engine.applyConfigEdits({{QStringLiteral("Use _Replace.csv file"), false}, {QStringLiteral("FPS"), 30}})
              && bytes(user) == userBytes, "engine rejects a batch containing a fixed alias");
    check(engine.applyConfigEdits({{QStringLiteral("FPS"), 30}, {QStringLiteral("Text color"), "1,2,3"}})
              && engine.getGuiManager()->fps() == 30 && engine.getGuiManager()->foreColor() == QColor(1, 2, 3),
          "generic save applies appearance edits without stale GUI values overwriting them");
    check(bytes(fixed) == fixedBytes && load(engine, game, async) && engine.getGuiManager()->fps() == 30,
          "user settings survive a reload and the fixed file is unchanged");
}

static void directoryConfiguration() {
    EraEngine engine;
    check(engine.configValue("DirectoryLoadMode") == "ShallowFirst", "directory mode defaults to ShallowFirst");
    for (const QString& mode : {QStringLiteral("DeepFirst"), QStringLiteral("ShallowFirst"), QStringLiteral("Configured")})
        check(engine.setConfigValue("DirectoryLoadMode", mode) && engine.configValue("DirectoryLoadMode") == mode,
              "setConfigValue accepts each directory mode");
    for (const QString& invalid : {QString(), QStringLiteral("deepfirst"), QStringLiteral("Unknown")})
        check(!engine.setConfigValue("DirectoryLoadMode", invalid) && engine.configValue("DirectoryLoadMode") == "Configured",
              "setConfigValue rejects invalid directory mode without changing current value");
}

static void directoryLoading(bool async) {
    QTemporaryDir temp;
    check(writeText(temp.filePath("ERB/MAIN.ERB"), QStringLiteral(
                  "@SYSTEM_TITLE\nCALL ORDER_WIN\nWAIT\n@ORDER_WIN\nFLAG:10 = 11\nRETURN\n"))
              && writeText(temp.filePath("ERB/child/WIN.ERB"), QStringLiteral(
                  "@ORDER_WIN\nFLAG:10 = 22\nRETURN\n@CHILD_ONLY\nRETURN\n"))
              && writeText(temp.filePath("CSV/Abl.csv"), QStringLiteral("0,Root\n"))
              && writeText(temp.filePath("CSV/child/Abl.csv"), QStringLiteral("0,Child\n"))
              && writeText(temp.filePath("CSV/Item.csv"), QStringLiteral("0,RootPotion,10\n"))
              && writeText(temp.filePath("CSV/child/Item.csv"), QStringLiteral("0,ChildPotion,99\n"))
              && writeText(temp.filePath("CSV/child/Talent.csv"), QStringLiteral("0,ChildOnly\n"))
              && writeText(temp.filePath("CSV/CharaSame.csv"), QStringLiteral("NO,7\nNAME,Root\nABL,0,7\n"))
              && writeText(temp.filePath("CSV/child/CharaSame.csv"), QStringLiteral("NO,7\nNAME,Child\nBASE,1,9\n"))
              && writeText(temp.filePath("CSV/child/CharaOnly.csv"), QStringLiteral("NO,8\nNAME,ChildOnly\n")),
          "write public directory-mode fixture");
    // One root/child conflict covers production config propagation. The direct loader
    // tests own detailed ordering, priority-directory and parallel-parse matrices.
    struct Case { const char* mode; bool recursive; };
    const Case cases[] = {{"DeepFirst", true}, {"ShallowFirst", true}, {"Configured", false},
                          {"Configured", true}, {"DeepFirst", false}, {"", false}};
    EraEngine engine;
    engine.getSystemStateMachine()->setPacingEnabled(false);
    for (const auto& c : cases) {
        const QString mode = QString::fromLatin1(c.mode);
        const bool deep = mode == "DeepFirst";
        const bool erbRecursive = mode != "Configured" || c.recursive;
        const QString context = QStringLiteral("%1 %2 SearchSubdir=%3")
            .arg(async ? "async" : "sync", mode.isEmpty() ? "default ShallowFirst" : mode).arg(c.recursive);
        const QString config = QStringLiteral("TextEncoding:UTF-8\nサブディレクトリを検索する:%1\n")
            .arg(c.recursive ? "YES" : "NO")
            + (mode.isEmpty() ? QString() : QStringLiteral("DirectoryLoadMode:%1\n").arg(mode));
        check(writeText(temp.filePath("emuera.config"), config), "write directory-mode config");
        const bool loaded = load(engine, temp.path(), async);
        check(loaded, qPrintable(context + ": public loading succeeds"));
        if (!loaded) continue;
        check(engine.configValue("DirectoryLoadMode") == (mode.isEmpty() ? "ShallowFirst" : mode),
              qPrintable(context + ": effective mode comes from current config/default"));
        const auto* table = engine.getParseTable();
        const auto* winner = table->userFunction("ORDER_WIN");
        check(winner && winner->script == (deep ? "child/WIN.ERB" : "MAIN.ERB")
                  && table->labelIndex().value("ORDER_WIN").size() == (erbRecursive ? 2 : 1)
                  && table->hasLabel("CHILD_ONLY") == erbRecursive,
              qPrintable(context + ": first function wins; legacy modes recurse and Configured obeys switch"));
        auto* storage = engine.getVariableStorage();
        const QString csvWinner = deep && c.recursive ? "Child" : "Root";
        check(storage->getGlobalStr1DInCurrentFrame("ABLNAME", 0) == csvWinner
                  && storage->getGlobalStr1DInCurrentFrame("TALENTNAME", 0)
                     == (c.recursive ? "ChildOnly" : "")
                  && storage->existCsv(8) == c.recursive,
              qPrintable(context + ": CSV names use mode order but all CSV recursion obeys switch"));
        check(storage->getGlobalStr1DInCurrentFrame("ITEMNAME", 0) == (deep && c.recursive ? "ChildPotion" : "RootPotion")
                  && storage->getSystemVariable("ITEMPRICE", 0) == (deep && c.recursive ? 99 : 10),
              qPrintable(context + ": item names and prices come from the same selected file"));
        check(storage->csvCharaStr("NAME", 7, 0) == csvWinner
                  && storage->csvCharaInt("ABL", 7, 0) == (csvWinner == "Root" ? 7 : 0)
                  && storage->csvCharaInt("BASE", 7, 1) == (csvWinner == "Child" ? 9 : 0),
              qPrintable(context + ": duplicate NO keeps first whole template without merging losing fields"));
        storage->addChara(7);
        check(storage->getCharaStr("NAME", 0, 0) == csvWinner,
              qPrintable(context + ": ADDCHARA uses selected CSV snapshot"));
        engine.runSystem();
        check(!engine.hasError() && storage->getSystemVariable("FLAG", 10) == (deep ? 22 : 11),
              qPrintable(context + ": real CALL executes the first loaded root/child function"));
    }
}

static void invalidDimensions(bool async) {
    QTemporaryDir temp;
    check(writeText(temp.filePath("ERB/MAIN.ERB"), "@SYSTEM_TITLE\nWAIT\n")
              && writeText(temp.filePath("CSV/VariableSize.csv"),
                           "CFLAG,5000\nCDFLAG,100,200\nCDFLAGNAME1,100\n"),
          "write inconsistent CDFLAG dimensions");
    EraEngine engine;
    bool signalled = false;
    bool result = true;
    QObject::connect(&engine, &EraEngine::scriptsLoaded, &engine,
                     [&](bool ok) { signalled = true; result = ok; });
    check(!load(engine, temp.path(), async) && engine.hasError() && signalled && !result,
          "invalid CDFLAG dimensions fail the public load and set the engine error");
    check(!engine.getParseTable()->hasLabel("SYSTEM_TITLE"),
          "dimension failure prevents starting ERB parsing");
    check(writeText(temp.filePath("CSV/VariableSize.csv"),
                    "CFLAG,5000\nCDFLAG,100,200\nCDFLAGNAME1,100\nCDFLAGNAME2,200\n"),
          "correct CDFLAG dimensions");
    check(load(engine, temp.path(), async) && !engine.hasError()
              && engine.getVariableStorage()->variableConfig().getSize1D("CFLAG") == 5000,
          "corrected dimensions reload successfully and clear the previous failure");
}

static void formTripleSymbolConfig(bool async) {
    QTemporaryDir temp;
    check(temp.isValid()
              && writeText(temp.filePath("CSV/GameBase.csv"), QStringLiteral("コード,1\nバージョン,1\nタイトル,FORM fixture\n"))
              && writeText(temp.filePath("CSV/Chara0.csv"), "NO,0\nNAME,Name\nCALLNAME,Call\n")
              && writeText(temp.filePath("ERB/MAIN.ERB"), QStringLiteral(R"erb(@SYSTEM_TITLE
ADDCHARA 0
TARGET = 0
MASTER = 0
PLAYER = 0
ASSI = 0
PRINTFORML command=[***+++===///$$$/{1 + 2}]
STR:0 = ***+++===///$$$/{1 + 2}
PRINTFORM [%STR:0%]
PRINTSL @"at=[***+++===///$$$/{1 + 2}]"
PRINTSL STRFORM("strform=[***+++===///$$$/{1 + 2}]")
STR:1 '= "forms=[***+++===///$$$/{1 + 2}]"
PRINTFORMSL STR:1
WAIT
)erb")), "write FORM triple-symbol fixture");
    EraEngine engine;
    engine.getSystemStateMachine()->setPacingEnabled(false);
    QStringList printed;
    QObject::connect(engine.getExecutionEngine(), &ExecutionEngine::consolePrint, &engine,
                     [&](const QString& text, bool) { printed.append(text); });
    for (const bool ignore : {false, true, false}) {
        check(writeText(temp.filePath("emuera.config"),
                        QStringLiteral("FORM中の三連記号を展開しない:") + (ignore ? "YES\n" : "NO\n")),
              "write triple-symbol configuration");
        const bool loaded = load(engine, temp.path(), async);
        check(loaded, async ? "load triple-symbol fixture asynchronously" : "load triple-symbol fixture synchronously");
        if (!loaded) return;
        auto* table = engine.getParseTable();
        check(table->ignoreTripleSymbols() == ignore, "configured triple-symbol policy is loaded");
        printed.clear();
        engine.runSystem();
        check(!engine.hasError() && engine.getConsole()->inputKind() == "WAIT", "all FORM instructions reach WAIT");
        const QString expected = ignore ? "***+++===///$$$/3" : "NameCallCallNameCall/3";
        check(engine.getVariableStorage()->getGlobalStr1D("STR", 0, eravar::kGlobalScope) == expected,
              "string assignment follows the FORM setting and interpolates braces");
        for (const QString& entry : {QStringLiteral("command"), QStringLiteral("at"),
                                     QStringLiteral("strform"), QStringLiteral("forms")}) {
            const QString output = entry + "=[" + expected + "]";
            check(printed.contains(output), qPrintable("FORM output matches configuration: " + output));
        }
        ParseDiagnostics diagnostics;
        const auto command = table->runtimeCommand("PRINTFORML cmd=***{3}", diagnostics);
        check(!command.isError && command.printTemplate && diagnostics.all().isEmpty(),
              "runtime FORM command compiles without diagnostics");
        if (!command.arguments.isEmpty() && command.arguments.first().ast) {
            const auto value = engine.getExpressionEvaluator()->evaluate(*command.arguments.first().ast,
                engine.getVariableStorage());
            check(value.toString() == (ignore ? "cmd=***3" : "cmd=Name3"),
                  "runtime command uses the configured triple-symbol policy");
        } else {
            check(false, "runtime command retains its FORM operand");
        }
    }
}

static void liveHtmlDiagnostics(bool async) {
    QTemporaryDir temp;
    const QString file = temp.filePath("ERB/MAIN.ERB");
    const QString badLine = QStringLiteral("  HTML_PRINT HTML_SUFFIX(), BUFFER_FLAG()");
    const QString goodLine = QStringLiteral("  HTML_PRINT_ISLAND PREFIX_TEXT + HTML_SUFFIX()");
    const QStringList source{
        "@SYSTEM_TITLE", "CALL HTML_CASE", "WAIT", "HTML_PRINT HTML_SUFFIX()",
        "@HTML_CASE", "#DIMS DYNAMIC PREFIX_TEXT", "PREFIX_TEXT '= \"<font>\"", "INPUT",
        badLine, goodLine, "FLAG:72 = RESULT", "RETURN",
        "@HTML_SUFFIX()", "#FUNCTIONS", "FLAG:70 += 1", "RETURNF \"</font>\"",
        "@BUFFER_FLAG()", "#FUNCTION", "FLAG:71 += 1", "RETURNF 1"
    };
    if (!temp.isValid() || !writeText(file, source.join(QLatin1Char('\n')))
        || !writeText(temp.filePath("CSV/GameBase.csv"), "コード,1\nタイトル,HTML probe\n")) {
        check(false, "write live HTML fixture");
        return;
    }
    EraEngine engine;
    engine.getSystemStateMachine()->setPacingEnabled(false);
    if (!load(engine, temp.path(), async)) {
        check(false, "load live HTML fixture");
        return;
    }
    const auto staticList = engine.parseDiagnosticTexts();
    ParseDiagnostics overflowDiagnostics;
    const auto overflow = engine.getParseTable()->runtimeCommand(
        QStringLiteral("HTML_PRINTC \"<font>x\", 1, 2"), overflowDiagnostics);
    const QString countError = QStringLiteral("HTML_PRINTC 参数过多（最多 2 个，实得 3）");
    check(overflow.isError && overflow.errMes() == countError
              && overflowDiagnostics.all().size() == 1
              && overflowDiagnostics.all().first().message.startsWith(countError),
          "too many HTML_PRINTC operands produce a single arity diagnostic");
    check(!staticList.join(QLatin1Char('\n')).contains("CloseTag")
              && !staticList.join(QLatin1Char('\n')).contains("UnclosedTag"),
          "dynamic HTML has no static tag warning");
    EraDBusDebug debug(&engine);
    const auto inspect = [&](const QString& script, int line) {
        return QJsonDocument::fromJson(debug.inspectHtml(script, line).toUtf8()).object();
    };
    check(inspect(file, 9).value("error").toString() == "busy", "probe rejects the unpaused interpreter");
    int prints = 0;
    auto* executor = engine.getExecutionEngine();
    QObject::connect(executor, &ExecutionEngine::consolePrintTemplate, &engine, [&] { ++prints; });
    QObject::connect(executor, &ExecutionEngine::consolePrintTemplateBuffered, &engine, [&] { ++prints; });
    QObject::connect(executor, &ExecutionEngine::consolePrintHtmlIsland, &engine, [&] { ++prints; });
    engine.runSystem();
    check(engine.getConsole()->inputKind() == "INPUT" && !engine.hasError(), "wait before either HTML instruction");
    const QString state = debug.state(), stack = debug.stack();
    check(inspect(file, 4).value("error").toString() == "inactive_frame", "do not borrow caller's frame");
    check(inspect(file, 8).value("error").toString() == "not_html", "reject non-HTML instruction");
    const auto bad = inspect("MAIN.ERB", 9);
    const auto warnings = bad.value("warnings").toArray();
    const auto warning = warnings.isEmpty() ? QJsonObject{} : warnings.first().toObject();
    check(bad.value("ok").toBool() && warnings.size() == 1
              && warning.value("message").toString() == "UnexpectedCloseTag </font>"
              && warning.value("file").toString() == file && warning.value("line").toInt() == 9
              && warning.value("source").toString() == badLine,
          "broken live value reports its tag and original ERB instruction before printing");
    const auto good = inspect(file, 10);
    check(good.value("ok").toBool() && good.value("warnings").isArray() && good.value("warnings").toArray().isEmpty(),
          "balanced final string assembled from private prefix and unmatched suffix has no warning");
    auto* storage = engine.getVariableStorage();
    check(storage->getFlag(70) == 2 && storage->getFlag(71) == 0 && prints == 0,
          "each HTML operand evaluated once; no print or buffer-flag evaluation");
    check(engine.parseDiagnosticTexts() == staticList && debug.state() == state && debug.stack() == stack,
          "probe leaves load diagnostics and input continuation unchanged");
    debug.sendInput(7);
    check(!engine.hasError() && engine.getConsole()->inputKind() == "WAIT" && prints == 2
              && storage->getFlag(70) == 4 && storage->getFlag(71) == 1 && storage->getFlag(72) == 7,
          "normal execution resumes, evaluates both HTML instructions and prints");
}

static void diagnosticSourceLines(bool async) {
    QTemporaryDir temp;
    const QString html = QStringLiteral(R"erb(HTML_PRINT @"<font>[broken]")erb");
    const QString assignment = QStringLiteral("  RESULT = DIAG_MISSING_VAR + 1");
    const QString function = QStringLiteral("  RESULT = DIAG_MISSING_FN(2)");
    const QString source = QStringList{QStringLiteral("@SYSTEM_TITLE"), html, assignment,
                                      function, QStringLiteral("WAIT")}.join(QLatin1Char('\n'));
    const bool prepared = temp.isValid()
        && writeText(temp.filePath("CSV/GameBase.csv"), QStringLiteral("コード,1\nタイトル,Diagnostics\n"))
        && writeText(temp.filePath("ERB/MAIN.ERB"), source);
    check(prepared, "write source diagnostics fixture");
    if (!prepared) return;

    EraEngine engine;
    engine.getSystemStateMachine()->setPacingEnabled(false);
    const bool loaded = load(engine, temp.path(), async);
    check(loaded, async ? "load diagnostics fixture asynchronously" : "load diagnostics fixture synchronously");
    if (!loaded) return;
    const auto diagnostics = engine.parseDiagnosticTexts();
    const auto containsDiagnostic = [&diagnostics](const QString& location, const QString& reason,
                                                   const QString& code) {
        for (const auto& text : diagnostics) {
            if (text.contains(location) && text.section(QLatin1Char('\n'), 0, 0).contains(reason)
                && text.endsWith(QStringLiteral("\n    ") + code)) return true;
        }
        return false;
    };
    check(containsDiagnostic(QStringLiteral("MAIN.ERB:2:"), QStringLiteral("UnclosedTag"), html),
          "load dialog shows HTML warning with file, line and literal ERB source");
    check(containsDiagnostic(QStringLiteral("MAIN.ERB:3:"), QStringLiteral("DIAG_MISSING_VAR"), assignment),
          "load dialog shows undefined variable with file, line and original indentation");
    check(containsDiagnostic(QStringLiteral("MAIN.ERB:4:"), QStringLiteral("DIAG_MISSING_FN"), function),
          "load dialog shows undefined expression function with the calling instruction");

    auto* console = engine.getConsole();
    console->setWrappingEnabled(false);
    engine.runSystem();
    check(engine.hasError(), "reaching the rejected assignment halts with an error");
    const int count = console->lineCount();
    check(count >= 2 && console->lineText(count - 2).contains(QStringLiteral("MAIN.ERB:3:"))
              && console->lineText(count - 2).contains(QStringLiteral("DIAG_MISSING_VAR"))
              && console->lineText(count - 1) == QStringLiteral("    ") + assignment,
          "runtime console shows the error and source on separate plain-text lines");
}

static void scriptRestart() {
    QTemporaryDir temp;
    const QString original = temp.filePath("ERB/OLD.ERB");
    const QString replacement = temp.filePath("ERB/NEW.ERB");
    const QString originalSource = QStringLiteral(R"erb(@SYSTEM_TITLE
CALL RESTART_OLD
FLAG:2 = 99
@RESTART_OLD
FLAG:1 = 90
GLOBAL:0 = 91
MAP_CREATE "restart_test"
DISABLE_INPUT_MACRO
INPUT
FORCE_QUIT_AND_RESTART
FLAG:2 = 98
)erb");
    const QString replacementSource = QStringLiteral(R"erb(@SYSTEM_TITLE
ASSERT FLAG:1 == 0 && GLOBAL:0 == 0 && FLAG:2 == 0
ASSERT MAP_EXIST("restart_test") == 0
FLAG:3++
INPUTS
)erb");
    if (!temp.isValid() || !writeText(temp.filePath("CSV/GameBase.csv"), "")
        || !writeText(original, originalSource)) {
        check(false, "write restart fixture");
        return;
    }

    EraEngine engine;
    engine.getSystemStateMachine()->setPacingEnabled(false);
    engine.setGameDirectory(temp.path());
    engine.runSystem();
    auto* state = engine.getProcessState();
    auto* table = engine.getParseTable();
    auto* storage = engine.getVariableStorage();
    check(!engine.hasError() && table->depth() > 1 && storage->getSystemVariable("FLAG", 1) == 90,
          "old script suspends in a nested frame with mutable state");
    check(QFile::remove(original) && writeText(replacement, replacementSource),
          "replace scripts on disk before restart");
    state->setFlowInput(8, true, true, true);
    state->setErrorLine(state->getCurrentLine());
    int loads = 0;
    int starts = 0;
    bool loaded = false;
    QEventLoop loop;
    QObject::connect(&engine, &EraEngine::scriptsLoadStarted, &loop, [&] {
        ++loads;
        check(table->scriptNames().isEmpty() && table->depth() == 0
                  && state->getCurrentLine() == nullptr && state->getErrorLine() == nullptr
                  && !state->flowInput() && storage->getSystemVariable("FLAG", 1) == 0,
              "restart clears AST, frame and variable state before loading begins");
    });
    QObject::connect(&engine, &EraEngine::scriptsLoaded, &loop, [&](bool ok) {
        loaded = ok;
        loop.quit();
    });
    QObject::connect(&engine, &EraEngine::systemStarted, &loop, [&] { ++starts; });
    engine.provideInput(1);
    check(state->restartRequested() && state->getExecState() == ExecState::Halt
              && storage->getSystemVariable("FLAG", 2) == 0 && loads == 0,
          "FORCE_QUIT_AND_RESTART halts immediately and leaves teardown to the queued restart");
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    loop.exec();
    check(loaded && loads == 1 && starts == 1 && !engine.hasError()
              && !table->hasLabel("RESTART_OLD") && table->hasLabel("SYSTEM_TITLE")
              && storage->getSystemVariable("FLAG", 3) == 1 && engine.getConsole()->inputKind() == "INPUTS",
          "restart reloads the current directory and runs the new title once without a host handler");
}

int run_replace_config(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    parserAndPersistence();
    directoryConfiguration();
    scriptRestart();
    gameLoading(false);
    gameLoading(true);
    directoryLoading(false);
    directoryLoading(true);
    invalidDimensions(false);
    invalidDimensions(true);
    formTripleSymbolConfig(false);
    formTripleSymbolConfig(true);
    diagnosticSourceLines(false);
    diagnosticSourceLines(true);
    liveHtmlDiagnostics(false);
    liveHtmlDiagnostics(true);
    return failures ? 1 : 0;
}
} // namespace

// ===========================================================================
// 原 test_replace_defaults.cpp
// ===========================================================================
namespace replace_defaults {


namespace {
int failures = 0;
constexpr qint64 large = Q_INT64_C(5000000001);
constexpr qint64 relationDefault = Q_INT64_C(-6000000002);

void check(bool ok, const char* label) {
    std::fprintf(stderr, "[%s] %s\n", ok ? "ok" : "FAIL", label);
    if (!ok) ++failures;
}

bool writeText(const QString& path, const QString& text) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
    const QByteArray bytes = text.toUtf8();
    return file.write(bytes) == bytes.size();
}

void loadSizes(VariableStorage& storage, const QString& text) {
    check(storage.loadVariableSizesFromText(text, QStringLiteral("replace-defaults-test")),
          "load test dimensions");
}

void builtInDefaults() {
    VariableStorage storage;
    check(storage.getPband(0) == 4 && storage.getPband(1) == 0,
          "construction initializes only PBAND:0 to 4");
    check(storage.getExplv(5) == 200 && storage.getPalamlv(9) == 250000,
          "construction initializes built-in threshold tables");
    loadSizes(storage, QStringLiteral("PALAMLV,2\nEXPLV,1\nPBAND,1\nSTAIN,3\nRELATION,3\n"));
    ConfigLoader config;
    storage.loadReplaceDefaults(config);
    check(storage.getPalamlv(1) == 100 && storage.getPalamlv(2) == 0
              && storage.getExplv(0) == 0 && storage.getExplv(1) == 0,
          "built-in tables truncate safely to small configured arrays");
    storage.resetForNewGame();
    check(storage.getPalamlv(1) == 100 && storage.getPband(0) == 4,
          "RESETDATA safely restores small built-in arrays");
    storage.snapshotCharaTemplates();
    storage.addChara(17);
    check(storage.charaNum() == 1 && storage.getCharaInt("RELATION", 0, 1) == 0,
          "character creation without CSV uses built-in relation default");
    check(storage.getCharaInt("STAIN", 0, 2) == 0,
          "new character STAIN starts at zero as in C# CharacterData");
    storage.updateInBeginTrain();
    check(storage.getCharaInt("STAIN", 0, 2) == 2
              && storage.getCharaInt("STAIN", 0, 3) == 0,
          "BEGIN TRAIN truncates built-in STAIN defaults");
}

void configuredDefaultsAndTemplates() {
    QTemporaryDir temp;
    check(temp.isValid(), "create replacement fixture directory");
    const QString replace = temp.filePath("_Replace.csv");
    check(writeText(replace, QStringLiteral(
        "汚れの初期値,5000000001/-3\n"
        "EXPLVの初期値,0/9223372036854775807/42/43/44\n"
        "PALAMLVの初期値,0/-9223372036854775808\n"
        "PBANDの初期値,9223372036854775807\n"
        "RELATIONの初期値,-6000000002\n")), "write 64-bit replacement defaults");
    ConfigLoader config;
    check(config.loadReplaceFile(replace), "parse replacement defaults");
    VariableStorage storage;
    loadSizes(storage, QStringLiteral("PALAMLV,4\nEXPLV,3\nPBAND,2\nSTAIN,4\nRELATION,4\n"));
    storage.loadReplaceDefaults(config);
    const auto checkGlobals = [&] {
        check(storage.getExplv(1) == std::numeric_limits<qint64>::max()
                  && storage.getExplv(2) == 42 && storage.getExplv(3) == 0,
              "EXPLV keeps Int64 and truncates long configuration lists");
        check(storage.getPalamlv(1) == std::numeric_limits<qint64>::min()
                  && storage.getPalamlv(2) == 0 && storage.getPalamlv(3) == 0,
              "PALAMLV keeps Int64 and zero-fills short configuration lists");
        check(storage.getPband(0) == std::numeric_limits<qint64>::max()
                  && storage.getPband(1) == 0,
              "PBAND default is Int64 and applies to index zero only");
    };
    checkGlobals();

    check(writeText(temp.filePath("Chara7.csv"), QStringLiteral(
        "番号,7\n名前,Seven\n相性,1,0\n相性,2,7000000003\n"))
              && writeText(temp.filePath("Chara9.csv"), QStringLiteral("番号,9\n名前,Nine\n"))
              && writeText(temp.filePath("Chara0.csv"), QStringLiteral("番号,0\n相性,0,123\n")),
          "write sparse, absent and template-zero RELATION fixtures");
    check(CsvLoader::loadCharaDirectory(temp.path(), nullptr, &storage, false) == 3,
          "load actual character CSV templates");
    storage.snapshotCharaTemplates();
    check(storage.csvCharaInt("RELATION", 7, 0) == 0
              && storage.csvCharaInt("RELATION", 7, 1) == 0
              && storage.csvCharaInt("RELATION", 7, 2) == Q_INT64_C(7000000003),
          "CSVRELATION retains sparse template values, including omitted zero");
    storage.addChara(7);
    storage.addChara(7);
    storage.addSpChara(9);
    storage.addVoidChara();
    check(storage.charaNum() == 4 && storage.isSpChara(2), "create duplicate, special and void characters");
    for (int character : {0, 1}) {
        check(storage.getCharaInt("RELATION", character, 0) == relationDefault
                  && storage.getCharaInt("RELATION", character, 1) == 0
                  && storage.getCharaInt("RELATION", character, 2) == Q_INT64_C(7000000003)
                  && storage.getCharaInt("RELATION", character, 3) == relationDefault
                  && storage.getCharaInt("RELATION", character, 4) == 0,
              "ADDCHARA fills absent entries and preserves explicit zero and Int64 overrides");
    }
    check(storage.getCharaInt("RELATION", 2, 1) == relationDefault
              && storage.getCharaInt("RELATION", 3, 0) == relationDefault,
          "missing RELATION template and void character use default without CSV-zero leakage");
    storage.setCharaInt("RELATION", 0, 0, 55);
    check(storage.getCharaInt("RELATION", 1, 0) == relationDefault
              && storage.csvCharaInt("RELATION", 7, 0) == 0,
          "runtime instances and template snapshot remain independent");

    storage.resetStain(0);
    check(storage.getCharaInt("STAIN", 0, 0) == large
              && storage.getCharaInt("STAIN", 0, 1) == -3
              && storage.getCharaInt("STAIN", 0, 2) == 0,
          "RESET_STAIN consumes Int64 defaults and zero-fills remainder");
    for (int character = 0; character < storage.charaNum(); ++character) {
        storage.setCharaInt("STAIN", character, 0, 99);
        storage.setCharaInt("STAIN", character, 3, 99);
        storage.setCharaInt("EX", character, 0, 99);
    }
    storage.setPband(0, 123);
    storage.setPalamlv(1, 456);
    storage.updateInBeginTrain();
    for (int character = 0; character < storage.charaNum(); ++character) {
        check(storage.getCharaInt("STAIN", character, 0) == large
                  && storage.getCharaInt("STAIN", character, 1) == -3
                  && storage.getCharaInt("STAIN", character, 3) == 0
                  && storage.getCharaInt("EX", character, 0) == 0,
              "BEGIN TRAIN resets every character with the shared STAIN defaults");
    }
    check(storage.getPband(0) == 123 && storage.getPalamlv(1) == 456
              && storage.getCharaInt("RELATION", 0, 0) == 55,
          "BEGIN TRAIN leaves PBAND, thresholds and RELATION untouched");
    check(storage.getNextcom(0) == -1 && storage.getPrevcom(0) == -1,
          "BEGIN TRAIN retains command reset semantics");
    storage.setExplv(1, 0);
    storage.setPband(1, 77);
    storage.resetGlobals();
    check(storage.getPband(0) == 123 && storage.getPalamlv(1) == 456,
          "RESETGLOBAL does not restore ordinary replacement variables");
    storage.resetForNewGame();
    check(storage.charaNum() == 0 && storage.existCsv(7),
          "RESETDATA clears runtime characters but retains template metadata");
    checkGlobals();
    storage.addChara(7);
    check(storage.getCharaInt("RELATION", 0, 0) == relationDefault
              && storage.getCharaInt("RELATION", 0, 1) == 0
              && storage.getCharaInt("RELATION", 0, 2) == Q_INT64_C(7000000003),
          "ADDCHARA after RESETDATA retains defaults and sparse overrides");
    check(storage.getCharaInt("STAIN", 0, 0) == 0,
          "ADDCHARA after RESETDATA still starts STAIN at zero");
    storage.resetStain(0);
    check(storage.getCharaInt("STAIN", 0, 0) == large, "RESETDATA preserves configured STAIN metadata");

    storage.clearForReload();
    check(storage.charaNum() == 0 && !storage.existCsv(7) && storage.getPband(0) == 4
              && storage.getExplv(1) == 1 && storage.getPalamlv(1) == 100,
          "reload discards previous defaults and template metadata");
    loadSizes(storage, QStringLiteral("PALAMLV,2\nEXPLV,2\nPBAND,2\nSTAIN,3\nRELATION,4\n"));
    storage.addVoidChara();
    check(storage.getCharaInt("RELATION", 0, 0) == 0,
          "old relation default is gone before the next injection");
    storage.clearCharaList();
    ConfigLoader nextConfig;
    nextConfig.setConfig(QStringLiteral("RELATIONの初期値"), QStringLiteral("12"));
    storage.loadReplaceDefaults(nextConfig);
    storage.setCharaInt("RELATION", 7, 2, 8);
    storage.markCsvExists(7);
    storage.snapshotCharaTemplates();
    storage.addChara(7);
    check(storage.getCharaInt("RELATION", 0, 1) == 12
              && storage.getCharaInt("RELATION", 0, 2) == 8,
          "reload clears both relation defaults and old explicit-zero presence");
    storage.resetStain(0);
    check(storage.getCharaInt("STAIN", 0, 0) == 0 && storage.getCharaInt("STAIN", 0, 2) == 2,
          "reload restores built-in STAIN defaults");
}

void noCsvAndReinjection() {
    ConfigLoader config;
    config.setConfig(QStringLiteral("RELATIONの初期値"), QString::number(relationDefault));
    config.setConfig(QStringLiteral("汚れの初期値"), QStringLiteral("11/12/13/14"));
    config.setConfig(QStringLiteral("EXPLVの初期値"), QStringLiteral("9"));
    VariableStorage storage;
    loadSizes(storage, QStringLiteral("EXPLV,3\nPALAMLV,2\nPBAND,1\nSTAIN,1\nRELATION,2\n"));
    storage.loadReplaceDefaults(config);
    storage.snapshotCharaTemplates();
    storage.addChara(42);
    storage.addVoidChara();
    for (int character : {0, 1}) {
        check(storage.getCharaInt("RELATION", character, 0) == relationDefault
                  && storage.getCharaInt("RELATION", character, 1) == relationDefault,
              "no-CSV character receives relation defaults");
    }
    storage.updateInBeginTrain();
    check(storage.getCharaInt("STAIN", 0, 0) == 11 && storage.getCharaInt("STAIN", 0, 1) == 0,
          "configured STAIN longer than the array truncates safely");
    check(storage.getExplv(0) == 9 && storage.getExplv(1) == 0 && storage.getExplv(2) == 0,
          "short EXPLV list replaces rather than overlays built-in defaults");
    config.clearFiles();
    storage.loadReplaceDefaults(config);
    storage.addVoidChara();
    check(storage.getPband(0) == 4 && storage.getExplv(0) == 0 && storage.getExplv(1) == 1
              && storage.getCharaInt("RELATION", 2, 1) == 0,
          "reinjection with omitted configuration discards previous game defaults");
    storage.resetStain(0);
    check(storage.getCharaInt("STAIN", 0, 0) == 0, "reinjection also resets STAIN configuration");
}

void snapshotCreation() {
    ConfigLoader config;
    config.setConfig(QStringLiteral("RELATIONの初期値"), QStringLiteral("21"));
    VariableStorage storage;
    loadSizes(storage, QStringLiteral("RELATION,3\n"));
    storage.loadReplaceDefaults(config);
    storage.setCharaInt("RELATION", 9, 1, 0);
    storage.markCsvExists(9);
    // Legacy pre-list import uses raw CSV blocks, before snapshotCharaTemplates.
    storage.appendCharacterSnapshot({{9, false}});
    check(storage.getCharaInt("RELATION", 0, 0) == 21
              && storage.getCharaInt("RELATION", 0, 1) == 0
              && storage.getCharaInt("RELATION", 0, 2) == 21,
          "snapshot character import uses defaults and sparse pre-list overrides");
    storage.setCharaInt("RELATION", 0, 2, 0);
    storage.snapshotCharaTemplates();
    storage.clearCharaList();
    storage.addChara(9);
    check(storage.getCharaInt("RELATION", 0, 0) == 21
              && storage.getCharaInt("RELATION", 0, 1) == 0
              && storage.getCharaInt("RELATION", 0, 2) == 0,
          "snapshot of runtime instances preserves all current values including zero");
    storage.resetForNewGame();
    storage.appendCharacterSnapshot({{9, false}});
    check(storage.getCharaInt("RELATION", 0, 0) == 21
              && storage.getCharaInt("RELATION", 0, 2) == 0,
          "snapshot import after RESETDATA retains the stored template");
}
} // namespace

int run_replace_defaults(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    builtInDefaults();
    configuredDefaultsAndTemplates();
    noCsvAndReinjection();
    snapshotCreation();
    return failures ? 1 : 0;
}
} // namespace

// ===========================================================================
// 原 test_replace_display.cpp
// ===========================================================================
namespace replace_display {


static int failures = 0;
static void check(bool ok, const char* label) {
    std::fprintf(stderr, "[%s] %s\n", ok ? "ok" : "FAIL", label);
    if (!ok) ++failures;
}

static QString evaluate(EraEngine& engine, const QString& expression) {
    // Finalized runtime tables cannot compile new source. Match the ad hoc
    // expression fixtures in test_statements: compile in a separate loading
    // table, then bind types from the engine's runtime declarations.
    EraParseTable compiler(nullptr);
    const auto ast = compiler.expressionAst(expression);
    if (ast) VariableTable::applyTypes(*ast, engine.getParseTable()->variableTable(), QString());
    check(bool(ast), "display expression parses");
    return ast ? stringText(engine.getExpressionEvaluator()->evaluate(*ast, engine.getVariableStorage()))
               : QStringLiteral("<parse error>");
}

static QString consoleText(EraEngine& engine) {
    QStringList lines;
    const auto& buffer = engine.getConsole()->buffer();
    for (int i = 0; i < buffer.count(); ++i) lines.append(buffer.at(i).plainText());
    return lines.join(QLatin1Char('\n'));
}

static void displayConfiguration() {
    QTemporaryDir temp;
    QDir().mkpath(temp.filePath("CSV"));
    QDir().mkpath(temp.filePath("ERB"));
    check(TextCodecUtil::writeFile(temp.filePath("CSV/_Replace.csv"), QStringLiteral(
        "お金の単位,円\n単位の位置,後\nBAR文字1,■\nBAR文字2,□\n時間切れ表示,終了\n"),
        TextEncoding::Utf8Bom), "write display replacement fixture");
    check(TextCodecUtil::writeFile(temp.filePath("CSV/Item.csv"), QStringLiteral("0,Potion,12\n"),
        TextEncoding::Utf8Bom), "write shop item fixture");
    check(TextCodecUtil::writeFile(temp.filePath("ERB/MAIN.ERB"), QStringLiteral(
        "@SYSTEM_TITLE\nBAR 1, 2, 4\nBARL 0, 2, 4\nITEMSALES:0 = 1\nPRINT_SHOPITEM\n"
        "TINPUTS 600, \"fallback\", 0\nWAIT\n"), TextEncoding::Utf8Bom), "write display script fixture");
    EraEngine engine;
    engine.setGameDirectory(temp.path());
    check(!engine.hasError(), "load replacement display fixture");
    check(evaluate(engine, "BARSTR(1, 2, 4)") == QStringLiteral("[■■□□]"),
          "BARSTR reads replacement characters through production configuration wiring");
    check(evaluate(engine, "MONEYLABEL") == QStringLiteral("円"), "MONEYLABEL reads replacement currency");
    check(engine.getExpressionEvaluator()->timeupLabel() == QStringLiteral("終了"),
          "timeout label reads replacement text through production configuration wiring");
    check(evaluate(engine, "MONEYSTR(1234)") == QStringLiteral("1234円"),
          "MONEYSTR reads replacement suffix position");
    check(evaluate(engine, "MONEYSTR(1234, \"N0\")") == QStringLiteral("1,234円"),
          "MONEYSTR honors optional standard number format");
    check(evaluate(engine, "MONEYSTR(12, \"00000\")") == QStringLiteral("00012円"),
          "MONEYSTR honors optional custom zero padding");
    check(evaluate(engine, "MONEYSTR(-12,)") == QStringLiteral("-12円"),
          "MONEYSTR omitted number format preserves signed decimal output");
    QList<QPair<QString, bool>> printed;
    auto connection = QObject::connect(engine.getExecutionEngine(), &ExecutionEngine::consolePrint,
        &engine, [&](const QString& text, bool newline) { printed.append({text, newline}); });
    auto cellConnection = QObject::connect(engine.getExecutionEngine(), &ExecutionEngine::consolePrintC,
        &engine, [&](const QString& text, bool) { printed.append({text, false}); });
    auto* machine = engine.getSystemStateMachine();
    machine->setPacingEnabled(false);
    std::function<void()> expire;
    machine->setTimer([&](int, std::function<void()> callback) { expire = std::move(callback); });
    engine.runSystem();
    check(!engine.hasError(), "display script executes without runtime errors");
    check(printed.size() >= 1 && printed.at(0).first == QStringLiteral("[■■□□]")
              && !printed.at(0).second, "BAR shares BARSTR replacement characters");
    check(printed.size() >= 2 && printed.at(1).first == QStringLiteral("[□□□□]")
              && printed.at(1).second, "BARL shares replacement characters and appends newline");
    check(printed.size() >= 3 && printed.at(2).first.contains(QStringLiteral("[0] Potion(12円)")),
          "PRINT_SHOPITEM reads replacement suffix position");
    QObject::disconnect(connection);
    QObject::disconnect(cellConnection);
    check(bool(expire), "replacement fixture reaches timed input");
    if (expire) expire();
    check(consoleText(engine).contains(QStringLiteral("終了")) && engine.getConsole()->inputKind() == "WAIT",
          "real timed input prints replacement timeout label before continuing");
    EraEngine live;
    live.setConfigValue(QStringLiteral("お金の単位"), "G");
    live.setConfigValue(QStringLiteral("単位の位置"), "1");
    check(evaluate(live, "MONEYSTR(12)") == "G12", "runtime config changes are read without rebuilding the evaluator");
    live.setConfigValue(QStringLiteral("お金の単位"), QStringLiteral(""));
    check(evaluate(live, "MONEYSTR(12)") == "12", "empty currency label is retained");
    live.setConfigValue(QStringLiteral("時間切れ表示"), QStringLiteral(""));
    check(live.getExpressionEvaluator()->timeupLabel().isEmpty(), "empty configured timeout label is retained");
    live.setConfigValue(QStringLiteral("BAR文字1"), "+");
    live.setConfigValue(QStringLiteral("BAR文字2"), "-");
    check(evaluate(live, "BARSTR(1, 2, 4)") == "[++--]", "BARSTR reads live configuration changes");
    check(TextCodecUtil::writeFile(temp.filePath("CSV/_fixed.config"), QStringLiteral(
        "_Replace.csvを利用する:NO\n"), TextEncoding::Utf8Bom), "disable display replacement fixture");
    engine.reload();
    check(evaluate(engine, "BARSTR(1, 2, 4)") == "[**..]" && evaluate(engine, "MONEYSTR(12)") == "$12"
              && engine.getExpressionEvaluator()->timeupLabel() == QStringLiteral("時間切れ"),
          "reload with replacement disabled restores default bar, currency and timeout text");
}

static void timedMessages() {
    struct Case { QString instruction; QString expected; bool submit; bool mouse; };
    const QList<Case> cases = {
        {"TINPUT MIN(600, 600), 7, 0", QStringLiteral("expired"), false, false},
        {"TINPUTS 600, \"fallback\", 0", QStringLiteral("expired"), false, false},
        {"TONEINPUT 600, 7, 0", QStringLiteral("expired"), false, false},
        {"TONEINPUTS 600, \"f\", 0", QStringLiteral("expired"), false, false},
        {"TINPUT 600, 7, 0, \"script message\"", "script message", false, false},
        {"TINPUTS 600, \"fallback\", , \"script message\", 1", "script message", false, true},
        {"TONEINPUTS 600, \"f\", , , 1", QStringLiteral("expired"), false, true},
        {"TINPUTS 600, \"fallback\", 0, \"\"", QStringLiteral(""), false, false},
        {"TINPUT 600, 7, 0", QString(), true, false}
    };
    for (const auto& c : cases) {
        EraEngine engine;
        engine.setConfigValue(QStringLiteral("時間切れ表示"), "expired");
        auto* machine = engine.getSystemStateMachine();
        machine->setPacingEnabled(false);
        QList<std::function<void()>> timers;
        machine->setTimer([&](int, std::function<void()> callback) { timers.append(std::move(callback)); });
        auto* table = engine.getParseTable();
        check(table->loadScript("TIMEOUT.ERB", table->buildScriptAst("TIMEOUT.ERB", {
            "@SYSTEM_TITLE", c.instruction, "WAIT"})), "load timed display script");
        table->markLoadComplete();
        engine.runSystem();
        check(!engine.hasError() && timers.size() == 1, "timed request arms one timer");
        check(engine.getConsole()->mouseInputEnabled() == c.mouse, "omitted fields preserve the fifth mouse argument");
        engine.setConfigValue(QStringLiteral("時間切れ表示"), "changed after request");
        if (c.submit) engine.provideInput(9);
        else if (!timers.isEmpty()) timers.first()();
        check(!engine.hasError() && engine.getConsole()->inputKind() == "WAIT", "timed request continues to following WAIT");
        const QString text = consoleText(engine);
        if (!c.expected.isEmpty())
            check(text.contains(c.expected), "timeout prints configured or explicit message captured for this request");
        else
            check(!text.contains("expired") && !text.contains("changed after request"),
                  "explicit empty message and manual input do not print configuration fallback");
        const QString before = consoleText(engine);
        if (!timers.isEmpty()) timers.first()();
        check(consoleText(engine) == before && engine.getConsole()->inputKind() == "WAIT",
              "stale timeout emits no duplicate message and cannot resume following WAIT");
    }
}

static void bareEvaluatorDefaults() {
    ExpressionEvaluator evaluator;
    check(evaluator.createBar(1, 2, 4) == "[**..]" && evaluator.moneyLabel() == "$"
              && evaluator.moneyFirst() && evaluator.timeupLabel() == QStringLiteral("時間切れ"),
          "unwired evaluator retains default display values");
    evaluator.setBarChars(QLatin1Char('+'), QLatin1Char('-'));
    evaluator.setMoneyLabel("coin", false);
    check(evaluator.createBar(1, 2, 4) == "[++--]" && evaluator.moneyLabel() == "coin" && !evaluator.moneyFirst(),
          "explicit setters remain valid fallbacks for hosts without config providers");
}

int run_replace_display(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    bareEvaluatorDefaults();
    displayConfiguration();
    timedMessages();
    return failures ? 1 : 0;
}
} // namespace

} // namespace

// 进程级状态是按进程存在的，不按用例存在：有的用例会把日志过滤器改成
// `*.critical=true` 并装一个吞消息的 handler（它自己进程里无所谓，合并后会让
// 后面的用例一句都印不出来），有的会 QDir::setCurrent。每个用例前后复位，
// 合并后的输出才与逐个跑逐字节一致。
static void resetProcessState() {
    qInstallMessageHandler(nullptr);
    QLoggingCategory::setFilterRules(QString());
}

int main(int argc, char** argv) {
    int failures = 0;
    const QString startDir = QDir::currentPath();
    failures += suite_system::system_flow::run_system_flow(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_system::input::run_input(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_system::dbus_debug::run_dbus_debug(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_system::getconfig::run_getconfig(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_system::replace_config::run_replace_config(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_system::replace_defaults::run_replace_defaults(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_system::replace_display::run_replace_display(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    return failures == 0 ? 0 : 1;
}
