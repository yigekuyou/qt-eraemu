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

int main(int argc, char* argv[]) {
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

    qDebug() << "\n4) 帧节拍闸门：限时计时器等「舞台变更呈现完毕」才启动";
    {
        ProcessState pacingState;
        EraParseTable pacingTable(&pacingState);
        SystemStateMachine pacingMachine(&pacingState, &pacingTable);
        struct Pending { int ms; std::function<void()> cb; };
        QList<Pending> pending;
        pacingMachine.setTimer([&pending](int ms, std::function<void()> cb) {
            pending.append(Pending{ms, std::move(cb)});
        });

        // 无视图（CLI/CTest）：保持老行为，立刻计时
        pacingMachine.waitTimedInput(250, 99);
        check(pending.size() == 1 && pending.first().ms == 250,
              "无视图时限时计时器立即启动");
        pending.clear();

        // 有视图：语句处不启动，等舞台呈现完毕才启动
        pacingMachine.setFramePacingProbe([]() { return true; });
        pacingMachine.waitTimedInput(250, 99);
        check(pending.isEmpty(), "有视图时不在语句处启动计时器");
        pacingMachine.onFramePresented();
        check(pending.size() == 1 && pending.first().ms == 250,
              "舞台呈现完毕后才启动，且用完整超时时长");
        pending.clear();

        // 输入先到时，帧确认不能再启动已经被消费的旧等待。
        pacingMachine.waitTimedInput(250, 99);
        check(pending.isEmpty(), "输入先到前计时器仍未启动");
        pacingMachine.resume(7);
        pacingMachine.onFramePresented();
        check(pending.isEmpty(), "输入先到后不会启动幽灵计时器");

        pacingMachine.onFramePresented();
        check(pending.isEmpty(), "重复的呈现回报不会重复启动");

        // 新一轮等待覆盖尚未启动的旧计时器（旧的世代已过期，不再有意义）
        pacingMachine.waitTimedInput(250, 99);
        pacingMachine.waitTimedInput(300, 99);
        pacingMachine.onFramePresented();
        check(pending.size() == 1 && pending.first().ms == 300,
              "新一轮等待覆盖未启动的旧计时器");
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
