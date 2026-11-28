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
// suite_flow.cpp —— 「控制流」测试组（由 test/flow 各用例合并而来）
//
// 为什么是组而不是一文件一可执行：每个小用例都自带 QCoreApplication 与 main，
// 90 多个可执行文件既是注册表的噪声，也让 `ctest -R` 的粒度细到没有意义。
// 合并规则很窄，只为可机械核对而设：
//   * 每个用例原样保留自己的注释头与函数体，包进 `namespace suite_flow`；
//   * 原 `main` 改名 `run_<用例名>`，仍然各自创建/销毁 QCoreApplication
//     （Qt 允许顺序创建：未销毁前才禁止第二个实例）；
//   * 生成的 main 顺序调用，失败数相加后统一返回。
// 因此断言文本、夹具、失败信息与合并前逐字一致，只少了 90 多次进程启动。
//
// 成员：
//   test_execution_chain.cpp
//   test_control_flow.cpp
//   test_position_state.cpp
//   test_goto_label_lookup.cpp
//   test_jump_markings.cpp
//   test_structure_pairing.cpp
//   test_static_targets.cpp
//   test_portrait_flow.cpp
// ---------------------------------------------------------------------------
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
#include <QTemporaryDir>
#include <QScopeGuard>
#include <QSemaphore>
#include <QThreadPool>
#include <algorithm>
#include <limits>
#include <QLoggingCategory>
#include <cstdio>
#include "ast/print_template.h"
#include "extension_save_adapter.h"   // ExtensionSaveAdapter::restore（读档恢复 EM 扩展段）
#include <QHash>
#include <QList>
#include <QString>
#include <type_traits>
#include "ast/logical_line.h"
#include "ast/name_interner.h"
#include "position_state.h"
#include "era_parse_table.h"   // ScriptData
#include "jump_markings.h"
#include "jump_markings_rebuild.h"
#include <initializer_list>
#include "ast/parse_diagnostic.h"
#include "era_parse_table.h"   // ScriptData / ScriptView
#include "parse_checks.h"
#include <QFile>
#include <QPair>
#include "constant_table.h"
#include <QDir>
#include <QImage>
#include <QSize>
#include "GameView/graphics_store.h"
#include "GameView/resource_image_provider.h"

struct ScriptRunnerIfLookaheadTest {
    static int launch(const ScriptRunner& runner) { return runner.m_ifLaunch; }
};

namespace suite_flow {

// ===========================================================================
// 原 test_execution_chain.cpp
// ===========================================================================
namespace execution_chain {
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
// test_execution_chain.cpp
//
// 验证「拍平 AST 的执行链」：
//   1. 连续执行（信号与槽由 ProcessState 驱动的 onContinueExecution）
//   2. 控制流：IF/ELSE/ENDIF、REPEAT/LOOP、FOR/NEXT、WHILE/WEND、GOTO
//   3. 中心执行状态：只有 IO（INPUT）才挂起；其余连续执行
//   4. 用户自定义函数：CALL/RETURN（语句）、DOUBLE(...)（表达式）、形参别名
// ---------------------------------------------------------------------------



static int g_failures = 0;

static void check(bool cond, const QString& what) {
    if (cond) {
        qDebug().noquote() << "  [ok ]" << what;
    } else {
        qDebug().noquote() << "  [FAIL]" << what;
        ++g_failures;
    }
}

static QList<LogicalLine> buildLines(EraParseTable& table, const QStringList& src) {
    const AstResolver resolve = [&table](const QString& e) { return table.expressionAst(e); };
    QList<LogicalLine> out;
    for (int i = 0; i < src.size(); ++i) {
        out.append(AstBuilder::build(src.at(i), ScriptPosition("test.ERB", i, 0), resolve));
    }
    return out;
}

int run_execution_chain(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);

    qDebug() << "ScriptRunner execution-chain test";
    qDebug() << "================================";

    VariableStorage storage;
    ProcessState state;
    EraParseTable table(&state);
    ExecutionEngine engine(&storage, nullptr);
    engine.setParseTable(&table);

    ExpressionEvaluator evaluator;
    engine.setExpressionEvaluator(&evaluator);
    table.setExpressionEvaluator(&evaluator);
    table.setVariableStorage(&storage);

    ScriptRunner runner(&table, &engine, &state, &storage);
    runner.setExpressionEvaluator(&evaluator);

    // 信号与槽：控制器 continueExecution() -> 执行链 onContinueExecution()
    QObject::connect(&state, &ProcessState::continueExecution,
                     &runner, &ScriptRunner::onContinueExecution);

    // ---- 主脚本 ---------------------------------------------------------
    const QStringList mainSrc = {
        "@MAIN",              // 0
        "AA = 1 + 2 * 3",     // 1
        "IF AA == 7",         // 2
        "BB = 10",            // 3
        "ELSE",               // 4
        "BB = 20",            // 5
        "ENDIF",              // 6
        "REPEAT 3",           // 7
        "CC = CC + 1",        // 8
        "LOOP",               // 9
        "FOR II, 0, 2",       // 10
        "LOOP_DD = LOOP_DD + 1", // 11
        "NEXT",               // 12
        "EE = 0",             // 13
        "WHILE EE < 2",       // 14
        "EE = EE + 1",        // 15
        "WEND",               // 16
        "CALL SUB(5)",        // 17
        "FF = RESULT",        // 18
        "KK = DOUBLE(21)",    // 19
        "GOTO DONE",          // 20
        "BB = 999",           // 21 (应被跳过)
        "$DONE",              // 22 (GOTO 目标是函数内 $标签；@函数标签会终结函数)
        "HH = 1",             // 23
        "",                   // 24
        "@SUB(X)",            // 25
        "RETURN X + 1",       // 26
        "",                   // 27
        "@DOUBLE(V)",         // 28
        "#FUNCTION",          // 29
        "RETURN V * 2"        // 30
    };

    check(table.loadScript("main", buildLines(table, mainSrc)), "loadScript(main)");
    check(table.userFunction("SUB") != nullptr, "user function SUB registered");
    check(table.userFunction("DOUBLE") && table.userFunction("DOUBLE")->isMethod,
          "user function DOUBLE is method (#FUNCTION)");

    // Compile every script before ownership transfers to the finalized table.
    const QStringList waitSrc = {"@WAIT", "ONEINPUT", "JJ = RESULT"};
    const QStringList outSrc = {"@OUT", "VA = 3", "PRINTFORML \"hello\"",
                                "PRINT world", "PRINTFORML HP={VA}"};
    check(table.loadScript("wait", buildLines(table, waitSrc)), "loadScript(wait)");
    check(table.loadScript("out", buildLines(table, outSrc)), "loadScript(out)");

    table.markLoadComplete();
    table.setEntryPoint("MAIN");
    const ExecState st = runner.runToCompletion();

    qDebug() << "\n1) 连续执行 + 控制流";
    check(st == ExecState::Halt, "run finished (Halt)");
    check(storage.getGlobalInt1DInCurrentFrame("AA", 0) == 7, "AA == 1 + 2 * 3 == 7");
    check(storage.getGlobalInt1DInCurrentFrame("BB", 0) == 10, "IF branch taken -> BB == 10");
    check(storage.getGlobalInt1DInCurrentFrame("CC", 0) == 3, "REPEAT 3 -> CC == 3");
    check(storage.getGlobalInt1DInCurrentFrame("LOOP_DD", 0) == 2, "FOR II,0,2 -> LOOP_DD == 2");
    check(storage.getGlobalInt1DInCurrentFrame("EE", 0) == 2, "WHILE EE<2 -> EE == 2");
    check(storage.getGlobalInt1DInCurrentFrame("HH", 0) == 1, "GOTO DONE -> HH == 1");
    check(storage.getGlobalInt1DInCurrentFrame("BB", 0) != 999, "line after GOTO skipped");

    qDebug() << "\n2) 用户自定义函数";
    check(storage.getGlobalInt1DInCurrentFrame("FF", 0) == 6, "CALL SUB(5) -> RETURN 5+1 -> FF == 6");
    check(storage.getGlobalInt1DInCurrentFrame("KK", 0) == 42, "expression func DOUBLE(21) -> KK == 42");

    // ---- IO 挂起（只有等待输入才中断）---------------------------------
    table.setEntryPoint("WAIT");

    qDebug() << "\n3) 只有等待 IO 才挂起";
    const ExecState st2 = runner.runToCompletion();
    check(st2 == ExecState::WaitInput, "ONEINPUT -> suspended WaitInput");
    check(state.getExecState() == ExecState::WaitInput, "central state == WaitInput");
    check(!state.isRunning(), "central state blocks further execution");

    qDebug() << "\n4) 用户输入恢复";
    runner.onInputProvided(42);   // requestResume -> continueExecution -> onContinueExecution
    check(state.getExecState() == ExecState::Halt, "resumed and finished (Halt)");
    check(storage.getGlobalInt1DInCurrentFrame("JJ", 0) == 42, "JJ = RESULT == 42");

    // ---- 输出 -> 显示层（consolePrint 信号）----
    QList<QPair<QString, bool>> printed;
    QObject::connect(&engine, &ExecutionEngine::consolePrint,
                     [&printed](const QString& t, bool nl) { printed.append({t.trimmed(), nl}); });

    table.setEntryPoint("OUT");
    runner.runToCompletion();
    check(printed.size() == 3, "PRINTFORML + PRINT + PRINTFORM -> 3 consolePrint");
    if (printed.size() == 3) {
        // 格式串里的引号只是普通字符（对齐 C# AnalyseFormattedString），会一起输出
        check(printed[0].first == "\"hello\"" && printed[0].second,
              "PRINTFORML \"hello\" -> 原样输出 \"hello\"（引号非格式符）");
        check(printed[1].first == "world" && !printed[1].second, "PRINT world newline=false（纯文本打印）");
        check(printed[2].first == "HP=3" && printed[2].second, "PRINTFORML HP={VA} -> StrForm 求值 HP=3");
    }

    printed.clear();
    table.setEntryPoint("OUT");
    state.setExecState(ExecState::Continue);
    runner.runSlice(4096, 1000);
    check(printed.size() == 3, "one execution slice crosses consecutive print instructions");

    // New cell/single-line signals must count as output in event-loop slices.
    // Use two slices per case to verify the flag is reset after a printing slice.
    for (const QString& command : QStringList{
             "PRINTC payload", "PRINTLC payload", "PRINTCD payload", "PRINTLCD payload",
             "PRINTSINGLE payload", "PRINTSINGLED payload"}) {
        for (const QString& mode : QStringList{"text", "empty", "skip"}) {
            VariableStorage values;
            ProcessState sliceState;
            EraParseTable sliceTable(&sliceState);
            ExpressionEvaluator sliceEvaluator;
            ExecutionEngine sliceEngine(&values, nullptr);
            sliceEngine.setParseTable(&sliceTable);
            sliceEngine.setExpressionEvaluator(&sliceEvaluator);
            sliceTable.setExpressionEvaluator(&sliceEvaluator);
            sliceTable.setVariableStorage(&values);
            ScriptRunner sliceRunner(&sliceTable, &sliceEngine, &sliceState, &values);
            sliceRunner.setExpressionEvaluator(&sliceEvaluator);
            QStringList errors;
            QObject::connect(&sliceEngine, &ExecutionEngine::errorOccurred,
                             [&](const QString& message) { errors.append(message); });
            QObject::connect(&sliceRunner, &ScriptRunner::errorOccurred,
                             [&](const QString& message) { errors.append(message); });
            const QString instruction = mode == "empty" ? command.section(' ', 0, 0) : command;
            const QStringList source = {"@SLICE", "SKIPDISP " + QString(mode == "skip" ? "1" : "0"),
                                        instruction, "ONEINPUT", "ONEINPUT"};
            check(sliceTable.loadScript("slice", buildLines(sliceTable, source)),
                  "load slice fixture: " + command + " / " + mode);
            sliceTable.markLoadComplete();
            sliceTable.setEntryPoint("SLICE");
            sliceState.setExecState(ExecState::Continue);
            check(sliceRunner.runSlice(4096, 1000) == ExecState::WaitInput && errors.isEmpty(),
                  "printing slice reaches ONEINPUT: " + command + " / " + mode);
            check(sliceRunner.printedInSlice() == (mode == "text"),
                  "slice output flag: " + command + " / " + mode);
            sliceRunner.onInputProvided(0);
            check(sliceRunner.runSlice(4096, 1000) == ExecState::WaitInput
                      && !sliceRunner.printedInSlice(),
                  "next slice resets output flag: " + command + " / " + mode);
        }
    }

    // =====================================================================
    // EE 扩展命令的状态语义（ProcessState / ExecutionEngine 侧，可离线断言）
    // =====================================================================
    qDebug() << "\n--- EE 状态语义（FORCE_BEGIN / QUIT 族 / SKIPLOG / FLOWINPUT）---";

    // FORCE_BEGIN：BEGIN 需要 __CAN_BEGIN__ 状态放行，FORCE_BEGIN 跳过该检查
    // （C# Process.State.cs:216 `if (force == true) break;`）。
    // Shop_CallShowShop（@SHOW_SHOP 所在状态）**没有** __CAN_BEGIN__ 位：
    // 这里 BEGIN SHOP 应失败，而 FORCE_BEGIN SHOP 应成功。
    {
        state.setSystemState(SystemStateCode::Shop_CallShowShop);
        check(!state.canBegin(), "Shop_CallShowShop 状态不允许 BEGIN（无 __CAN_BEGIN__）");

        QString err;
        const bool plain = state.setBeginKeyword(QStringLiteral("SHOP"), &err,
                                                 QStringLiteral("@SHOW_SHOP"), false);
        check(!plain && !err.isEmpty(),
              "BEGIN SHOP 在该状态被拒（错误消息：" + err + "）");

        const bool forced = state.setBeginKeyword(QStringLiteral("SHOP"), &err,
                                                  QStringLiteral("@SHOW_SHOP"), true);
        check(forced, "FORCE_BEGIN SHOP 跳过 __CAN_BEGIN__ 检查（成功）");
        state.clearFunctionList();
        state.setSystemState(SystemStateCode::Normal);

        // 关键字合法性先于 force 检查：FORCE_BEGIN 传非法关键字照样报错
        QString err2;
        const bool badKeyword = state.setBeginKeyword(QStringLiteral("0"), &err2,
                                                      QStringLiteral("@X"), true);
        check(!badKeyword && err2.contains(QStringLiteral("未定义")),
              "FORCE_BEGIN 非法关键字仍报错（force 不豁免关键字校验）");
    }

    // QUIT 族：QUIT / FORCE_QUIT 只置 quit；QUIT_AND_RESTART / FORCE_QUIT_AND_RESTART
    // 另置重启标志（宿主据此 reload）。
    {
        ProcessState q;
        q.requestQuit();
        check(q.quitRequested() && !q.restartRequested(), "requestQuit：仅 quit 请求");
        ProcessState r;
        r.requestRestart();
        check(r.quitRequested() && r.restartRequested(),
              "requestRestart：quit + 重启标志（QUIT_AND_RESTART 系）");
        r.clearRestartRequest();
        check(r.restartRequested() == false, "clearRestartRequest 消费重启标志");
    }

    // SKIPLOG -> MesSkip（MESSKIP() 的数据源；引擎默认关闭）
    {
        check(!engine.mesSkip(), "MesSkip 默认关闭");
        engine.setMesSkip(true);
        check(engine.mesSkip(), "SKIPLOG 置位后 mesSkip() = true（MESSKIP() 反映）");
        engine.setMesSkip(false);
        check(!engine.mesSkip(), "SKIPLOG 0 解除跳过状态");
    }

    // FLOWINPUT / FLOWINPUTS：选项落在 ProcessState（不自动复位；由系统层输入消费）
    {
        ProcessState p;
        check(!p.flowInput() && p.flowInputDef() == 0, "flowinput 默认关闭");
        p.setFlowInput(42, true, /*canSkip*/ true, /*forceSkip*/ false);
        check(p.flowInput() && p.flowInputDef() == 42 && p.flowInputCanSkip()
                  && !p.flowInputForceSkip(),
              "FLOWINPUT(42,1,1,0)：缺省 42 / 启用 / 可跳过 / 非强制");
        p.setFlowInputString(true, QStringLiteral("文本"));
        check(p.flowInputString() && p.flowInputDefString() == QStringLiteral("文本"),
              "FLOWINPUTS(1,\"文本\")：字符串模式 + 缺省串");
    }

    // ARRAYCOPY names are string expressions, source first; each dimension
    // uses the overlap and destination cells outside it retain their value.
    {
        VariableStorage values;
        ProcessState copyState;
        EraParseTable copyTable(&copyState);
        ExecutionEngine copyEngine(&values, nullptr);
        ExpressionEvaluator copyEvaluator;
        copyEngine.setParseTable(&copyTable);
        copyEngine.setExpressionEvaluator(&copyEvaluator);
        copyTable.setExpressionEvaluator(&copyEvaluator);
        copyTable.setVariableStorage(&values);
        ScriptRunner copyRunner(&copyTable, &copyEngine, &copyState, &values);
        copyRunner.setExpressionEvaluator(&copyEvaluator);
        QObject::connect(&copyRunner, &ScriptRunner::errorOccurred, [](const QString& message) { qWarning().noquote() << message; });
        QObject::connect(&copyEngine, &ExecutionEngine::errorOccurred, [](const QString& message) { qWarning().noquote() << message; });
        const QStringList source = {
            "@COPY", "#DIM SRC, 2, 3", "#DIM DST, 3, 2", "#DIMS COPY_NAME",
            "#DIMS SS, 1, 2, 2", "#DIMS DS, 2, 2, 1",
            "#DIM SMALL, 2", "#DIM BIG, 3",
            "SRC:1:1 = 71", "SRC:1:2 = 99", "DST:2:1 = 88",
            "COPY_NAME '= \"SRC\"", "ARRAYCOPY COPY_NAME, \"DST\"",
            "SS:0:1:0 '= \"payload%{opaque}\"", "DS:1:1:0 '= \"tail\"",
            "ARRAYCOPY \"SS\", \"DS\"",
            "SMALL:1 = 17", "BIG:2 = 33", "ARRAYCOPY \"SMALL\", \"BIG\"",
            "ARRAYCOPY \"BIG\", \"SMALL\"", "RETURN"};
        copyTable.loadScript("copy", buildLines(copyTable, source));
        copyTable.markLoadComplete();
        copyTable.setEntryPoint("COPY");
        check(copyRunner.runToCompletion() == ExecState::Halt, "ARRAYCOPY program completes");
        // 运行期身份 = 段身份 (脚本名, 段起点)：与装载期名表同一个键
        //（names 参数在安装后已被忽略，这里只是把「当前帧」指向该段）。
        values.setPrivateScope(
            eravar::internName(copyTable.segmentKeyOfLabel(QStringLiteral("copy"),
                                                            QStringLiteral("COPY"))), {});
        check(values.getGlobalInt2DInCurrentFrame("DST", 1, 1) == 71
              && values.getGlobalInt2DInCurrentFrame("DST", 2, 1) == 88,
              "ARRAYCOPY 2D per-axis overlap preserves destination tail");
        check(values.getStringSlotInCurrentFrame("DS", {0, 1, 0}).text == "payload%{opaque}"
              && values.getStringSlotInCurrentFrame("DS", {1, 1, 0}).text == "tail",
              "ARRAYCOPY 3D strings preserve opaque text and destination tail");
        check(values.getGlobalInt1DInCurrentFrame("BIG", 1) == 17 && values.getGlobalInt1DInCurrentFrame("BIG", 2) == 33
              && values.arraySizeInCurrentFrame("SMALL") == 2,
              "ARRAYCOPY 1D clips both directions without growing destination");
        const auto invalid = AstBuilder::build("ARRAYCOPY 1, 2", {},
            [&copyTable](const QString& text) { return copyTable.expressionAst(text); });
        check(!invalid.argument.typeOk, "ARRAYCOPY rejects numeric names at load time");
    }

    qDebug() << "\n================================";
    if (g_failures == 0) {
        qDebug() << "[SUCCESS] execution-chain tests passed";
        return 0;
    }
    qDebug() << "[FAILURE]" << g_failures << "check(s) failed";
    return 1;
}
} // namespace

// ===========================================================================
// 原 test_control_flow.cpp
// ===========================================================================
namespace control_flow {

[[maybe_unused]] static QString scopeKeyOfFunction(const VariableTable& vt, const QString& function) {
    for (const VariableDecl& d : vt.declarations()) {
        if (!d.scopeKey.isEmpty() && d.function.compare(function, Qt::CaseInsensitive) == 0)
            return d.scopeKey;
    }
    return QString();
}

static int failures = 0;
static void run(const QString& name, const QStringList& source, qint64 expected, ExecState expectedState = ExecState::Halt, bool restart = false) {
    VariableStorage storage;
    ProcessState state;
    EraParseTable table(&state);
    ExecutionEngine engine(&storage, nullptr);
    ExpressionEvaluator evaluator;
    engine.setParseTable(&table);
    engine.setExpressionEvaluator(&evaluator);
    table.setExpressionEvaluator(&evaluator);
    table.setVariableStorage(&storage);
    ScriptRunner runner(&table, &engine, &state, &storage);
    runner.setExpressionEvaluator(&evaluator);
    runner.setStepLimit(1000);
    QStringList script = {"@MAIN"};
    script.append(source);
    // 脚本级构建（唯一入口）：声明是前置步骤，字符串赋值在构建期即定成 FORM。
    // BuiltScript = 行 + 它**唯一**的那份声明扫描：装载时不再重扫。
    const declscan::BuiltScript built = table.buildScriptAst("flow", script, "flow.ERB");
    const QList<LogicalLine>& lines = built.lines;
    table.loadScript("flow", built);
    table.markLoadComplete();
    for (int i = 0; i < lines.size(); ++i) {
        const auto* loaded = table.lineAt("flow", i);
        if (!loaded || loaded->functionName != "FUNC") continue;
        bool compiled = !loaded->isError && loaded->argument.typeOk;
        for (const auto& operand : loaded->arguments) compiled &= bool(operand.ast);
        if (!compiled) {
            qCritical() << name << "FUNC not compiled at load time" << i << loaded->errMes();
            ++failures;
            return;
        }
    }
    table.setEntryPoint("MAIN");
    auto result = runner.runToCompletion();
    if (restart) {
        table.setEntryPoint("MAIN");
        result = runner.runToCompletion();
    }
    const qint64 actual = storage.getGlobalInt1DInCurrentFrame("CHECK", 0);
    if (result != expectedState || actual != expected) {
        std::fprintf(stderr, "FAIL %s: state %d expected state %d; actual %lld expected %lld\n",
                     qPrintable(name), int(result), int(expectedState),
                     static_cast<long long>(actual), static_cast<long long>(expected));
        qCritical() << name << "state" << int(result) << "actual" << actual << "expected" << expected;
        ++failures;
    } else qInfo() << "PASS" << name;
}
// Build with a global CONST already visible, then merge a private declaration.
// Finalization must restore the private variable in both FORM and actual args.
static void tryListLoadTime() {
    VariableStorage storage;
    ProcessState state;
    EraParseTable table(&state);
    ExpressionEvaluator evaluator;
    table.setExpressionEvaluator(&evaluator);
    table.setVariableStorage(&storage);
    table.loadScript("globals", {AstBuilder::build("#DIM CONST LIST_NAME = 99",
        ScriptPosition("globals.ERH", 0, 0),
        [&table](const QString& text) { return table.expressionAst(text); })});
    const QStringList source = {"@MAIN", "#DIMS LIST_NAME", "TRYCALLLIST",
        "FUNC %LIST_NAME%(LIST_NAME)", "ENDFUNC", "RETURN"};
    QList<LogicalLine> lines;
    for (int i = 0; i < source.size(); ++i)
        lines.append(AstBuilder::build(source[i], ScriptPosition("list.ERB", i, 0),
            [&table](const QString& text) { return table.expressionAst(text, true); }));
    table.loadScript("list", lines);
    table.markLoadComplete();
    // LIST_NAME 声明在 @MAIN 内（#DIMS），写入与求值都必须用同一个显式作用域，
    // 否则数据落到顶层槽、读取按 MAIN 私有键 → 空串。
    const eravar::ScopeId mainScope = eravar::internName(QStringLiteral("MAIN"));
    storage.setPrivateScope(eravar::internName(scopeKeyOfFunction(table.variableTable(), "MAIN")), {"LIST_NAME"});
    storage.setGlobalStr1DInCurrentFrame("LIST_NAME", 0, "CHOSEN");
    const auto* entry = table.lineAt("list", 3);
    bool good = entry && !entry->isError && entry->argument.typeOk
        && entry->arguments.size() == 2 && entry->arguments[0].ast && entry->arguments[1].ast;
    if (good) {
        good = entry->arguments[0].ast->kind() == NodeKind::StrForm
            && entry->arguments[1].ast->kind() == NodeKind::Variable
            && entry->arguments[1].ast->valueType() == OperandType::Str
            && stringText(evaluator.evaluate(*entry->arguments[0].ast, &storage, nullptr, mainScope)) == "CHOSEN"
            && stringText(evaluator.evaluate(*entry->arguments[1].ast, &storage, nullptr, mainScope)) == "CHOSEN";
    }
    // A missing expression in an unreachable candidate must still fail loading.
    VariableStorage invalidStorage;
    ProcessState invalidState;
    EraParseTable invalid(&invalidState);
    invalid.setExpressionEvaluator(&evaluator);
    invalid.setVariableStorage(&invalidStorage);
    const QStringList badSource = {"@MAIN", "TRYCALLLIST", "FUNC NEVER_{1 +}",
        "FUNC NEVER(1 +)", "ENDFUNC", "RETURN"};
    QList<LogicalLine> badLines;
    for (int i = 0; i < badSource.size(); ++i)
        badLines.append(AstBuilder::build(badSource[i], ScriptPosition("bad.ERB", i, 0),
            [&invalid](const QString& text) { return invalid.expressionAst(text, true); }));
    invalid.loadScript("bad", badLines);
    invalid.markLoadComplete();
    good &= invalid.lineAt("bad", 2)->isError && invalid.lineAt("bad", 3)->isError;
    if (!good) { qCritical() << "TRY list load-time scope/invalid AST regression failed"; ++failures; }
    else qInfo() << "PASS TRY list load-time scope/invalid AST regression";
}
// `#DIM(S) CONST X, N = …` 常数数组的**数组内省**：VARSIZE / FINDELEMENT 必须
// 能读到。常量的元素存在常数表里（不在 VariableStorage），只按存储长度取会得到
// 0 / 空数组 —— FL3.8 的 FLPEDIA 正是用
//   `FINDELEMENT(FLPEDIA_MAIN_CATEGORY, MAIN_CATEGORY) == -1`
// 判类别是否存在，读不到就把每个类别都判成「未定義のカテゴリ」。
// 调试接口的 stack()：C# 用 ProcessState.CalledFunction 报帧，移植侧
// ProcessState::pushFunction() 从来没被调用过（frames 恒 0），真实调用栈只有
// ScriptRunner::m_callContexts 记着。这里锁住「挂起时栈深/标签 == 实际调用层」，
// 以及返回后栈清空 —— 否则 state() 的 depth 和 stack() 的 frames 会互相打架。
// INPUTS 族第 2 实参 = 鼠标输入开关（C# InputRequest.MouseInput，默认 false）。
// FL3.8 `TRAIN/USERCOM_INPUT.ERB:8` 写的是 `INPUTS , 1`，之后 `MOUSE_BTN = RESULT:1`
// 靠它区分左右键 —— 以前只解析不生效。
static void inputsSecondArgumentIsMouseFlag() {
    const auto waitFlag = [](const QString& line) {
        VariableStorage storage;
        ProcessState state;
        EraParseTable table(&state);
        ExecutionEngine engine(&storage, nullptr);
        ExpressionEvaluator evaluator;
        engine.setParseTable(&table);
        engine.setExpressionEvaluator(&evaluator);
        table.setExpressionEvaluator(&evaluator);
        table.setVariableStorage(&storage);
        ScriptRunner runner(&table, &engine, &state, &storage);
        runner.setExpressionEvaluator(&evaluator);
        runner.setStepLimit(100);
        const QStringList source = {"@MAIN", line, "RETURN"};
        QList<LogicalLine> lines;
        for (int i = 0; i < source.size(); ++i)
            lines.append(AstBuilder::build(source[i], ScriptPosition("mi.ERB", i, 0),
                [&table](const QString& text) { return table.expressionAst(text); }));
        table.loadScript("mi", lines);
        table.markLoadComplete();
        table.setEntryPoint("MAIN");
        runner.runToCompletion();
        return runner.waitMouseInput();
    };
    if (!waitFlag("INPUTS , 1")) {
        qCritical() << "INPUTS , 1 应开鼠标输入";
        ++failures;
    } else qInfo() << "PASS INPUTS , 1 打开鼠标输入（RESULT:1 可写按键号）";
    if (waitFlag("INPUTS , 0")) {
        qCritical() << "INPUTS , 0 不应开鼠标输入";
        ++failures;
    } else qInfo() << "PASS INPUTS , 0 关闭鼠标输入";
    if (waitFlag("INPUTS")) {
        qCritical() << "省略第 2 实参时默认不开鼠标输入（C# InputRequest.MouseInput 默认 false）";
        ++failures;
    } else qInfo() << "PASS 省略第 2 实参 = 默认 false";
}

static void callStackReportsRealFrames() {
    VariableStorage storage;
    ProcessState state;
    EraParseTable table(&state);
    ExecutionEngine engine(&storage, nullptr);
    ExpressionEvaluator evaluator;
    engine.setParseTable(&table);
    engine.setExpressionEvaluator(&evaluator);
    table.setExpressionEvaluator(&evaluator);
    table.setVariableStorage(&storage);
    ScriptRunner runner(&table, &engine, &state, &storage);
    runner.setExpressionEvaluator(&evaluator);
    runner.setStepLimit(1000);
    const QStringList source = {"@MAIN", "CALL SUB", "RETURN", "@SUB", "CALL DEEP", "RETURN",
                                "@DEEP", "WAIT", "RETURN"};
    QList<LogicalLine> lines;
    for (int i = 0; i < source.size(); ++i)
        lines.append(AstBuilder::build(source[i], ScriptPosition("cs.ERB", i, 0),
            [&table](const QString& text) { return table.expressionAst(text); }));
    table.loadScript("cs", lines);
    table.markLoadComplete();
    table.setEntryPoint("MAIN");
    runner.runToCompletion();
    const QList<ScriptRunner::StackFrame> frames = runner.callStack();
    if (frames.size() < 2) {
        qCritical() << "挂起时调用栈应至少两层（SUB/DEEP）" << "actual" << frames.size();
        ++failures;
    } else {
        const QString top = frames.last().label;
        if (top != QLatin1String("DEEP") || frames.at(frames.size() - 2).label != QLatin1String("SUB")) {
            qCritical() << "栈顶应为 DEEP、次层为 SUB" << "actual" << top;
            ++failures;
        } else qInfo() << "PASS 挂起时 stack() 报出真实调用层（DEEP <- SUB）";
    }
    // 栈深度要和 parse table 的 depth 一致（两者由同一套 CALL/RETURN 推进）
    if (frames.size() != table.depth()) {
        qCritical() << "栈深应与 table.depth 一致" << "frames" << frames.size()
                    << "depth" << table.depth();
        ++failures;
    } else qInfo() << "PASS 栈深与 EraParseTable::depth 一致";
}

static void constArrayCopyMatrix() {
    struct Case { const char* name; const char* declaration; const char* path; bool isConst; };
    const Case cases[] = {
        {"global const top", "#DIMS CONST CATS = \"a\", \"b\", \"c\"", "T.ERB", true},
        {"global const nested", "#DIMS CONST CATS = \"a\", \"b\", \"c\"", "A/B/T.ERB", true},
        {"global ordinary top", "#DIMS CATS = \"a\", \"b\", \"c\"", "T.ERB", false},
        {"global ordinary nested", "#DIMS CATS = \"a\", \"b\", \"c\"", "A/B/T.ERB", false},
    };
    for (const auto& c : cases) {
        VariableStorage storage;
        ProcessState state;
        EraParseTable table(&state);
        ExecutionEngine engine(&storage, nullptr);
        ExpressionEvaluator evaluator;
        engine.setParseTable(&table);
        engine.setExpressionEvaluator(&evaluator);
        table.setExpressionEvaluator(&evaluator);
        table.setVariableStorage(&storage);
        ScriptRunner runner(&table, &engine, &state, &storage);
        runner.setExpressionEvaluator(&evaluator);
        runner.setStepLimit(1000);
        const QStringList globals = {QString::fromUtf8(c.declaration),
                                     "#DIMS CONST WORDS = \"x\", \"y\", \"z\"",
                                     "#DIMS DST, 3", "#DIMS SDST, 3", "#DIMS FDST, 3", "#DIMS COPY_SOURCE_NAME",
                                     "#DIMS CONST FMT = \"CATS\""};
        table.loadScript("g", table.buildScriptAst("g", globals, "g.ERH", true), true);
        QStringList source = {"@MAIN"};
        if (!c.isConst) source.append("CATS:0 '= \"a\", \"b\", \"c\"");
        source.append({"ARRAYCOPY \"CATS\", \"DST\"", "COPY_SOURCE_NAME '= \"CATS\"",
                       "ARRAYCOPY COPY_SOURCE_NAME, \"SDST\"", "COPY_SOURCE_NAME '= FMT", "ARRAYCOPY COPY_SOURCE_NAME, \"FDST\"",
                       "RETURN"});
        table.loadScript("t", table.buildScriptAst("t", source, QString::fromUtf8(c.path)));
        table.markLoadComplete();
        QVariant resolved;
        bool lookupOk = table.variableTable().resolveNamedArraySize(QStringLiteral("CATS")) == (c.isConst ? 3 : 0);
        if (c.isConst) {
            lookupOk = lookupOk
                && table.variableTable().resolveNamedElement(QStringLiteral("CATS"), 1,
                                                              OperandType::Str, resolved)
                && resolved.toString() == QStringLiteral("b");
        }
        table.setEntryPoint("MAIN");
        const auto result = runner.runToCompletion();
        const QStringList actual = {storage.getGlobalStr1DInCurrentFrame("DST", 0),
                                    storage.getGlobalStr1DInCurrentFrame("DST", 1),
                                    storage.getGlobalStr1DInCurrentFrame("DST", 2)};
        const QStringList stringActual = {storage.getGlobalStr1DInCurrentFrame("SDST", 0),
                                          storage.getGlobalStr1DInCurrentFrame("SDST", 1),
                                          storage.getGlobalStr1DInCurrentFrame("SDST", 2)};
        const QStringList formattedActual = {storage.getGlobalStr1DInCurrentFrame("FDST", 0),
                                             storage.getGlobalStr1DInCurrentFrame("FDST", 1),
                                             storage.getGlobalStr1DInCurrentFrame("FDST", 2)};
        if (!lookupOk || result != ExecState::Halt || actual != QStringList({"a", "b", "c"})
            || stringActual != QStringList({"a", "b", "c"})
            || formattedActual != QStringList({"a", "b", "c"})) {
            qCritical() << "FAIL ARRAYCOPY matrix" << c.name << int(result) << actual << stringActual << formattedActual;
            ++failures;
        } else qInfo() << "PASS ARRAYCOPY matrix" << c.name << "(int+str)";
    }
}

static void evalScopeConstShadowing() {
    VariableStorage storage;
    ProcessState state;
    EraParseTable table(&state);
    ExecutionEngine engine(&storage, nullptr);
    ExpressionEvaluator evaluator;
    engine.setParseTable(&table);
    engine.setExpressionEvaluator(&evaluator);
    table.setExpressionEvaluator(&evaluator);
    table.setVariableStorage(&storage);
    ScriptRunner runner(&table, &engine, &state, &storage);
    runner.setExpressionEvaluator(&evaluator);

    table.loadScript("g", table.buildScriptAst("g", {
        "#DIMS CONST GLOBAL_WORDS = \"global-0\", \"global-1\"",
    }, "g.ERH", true), true);
    table.loadScript("a", table.buildScriptAst("a", {
        "@MAIN", "#DIMS CONST WORDS = \"local-0\", \"local-1\"",
        "CHECK = WORDS:0 == \"local-0\"", "RETURN",
    }, "A/T.ERB"));
    table.markLoadComplete();
    table.setEntryPoint("MAIN");
    const auto result = runner.runToCompletion();
    if (result != ExecState::Halt) {
        qCritical() << "FAIL evalVar scope fixture did not execute" << int(result);
        ++failures;
        return;
    }
    const auto localAst = table.runtimeVariableReference(QStringLiteral("WORDS:0"));
    const auto globalAst = table.runtimeVariableReference(QStringLiteral("GLOBAL_WORDS:0"));
    const QVariant local = evaluator.evaluate(*localAst, &storage, nullptr, table.executionScopeId());
    const QVariant global = evaluator.evaluate(*globalAst, &storage, nullptr, eravar::kGlobalScope);
    if (stringText(local) != QStringLiteral("local-0")
        || stringText(global) != QStringLiteral("global-0")) {
        qCritical() << "FAIL runtime variable evaluation scope" << stringText(local) << stringText(global);
        ++failures;
    } else qInfo() << "PASS evaluator resolves CONST by active scope and global scope";
}

static void namedStorageResolutionMatrix() {
    struct Case {
        QString name;
        QString scope;
        OperandType type;
        int size;
        QVariant expected;
    };
    VariableTable table;
    VariableDecl globalStr;
    globalStr.name = QStringLiteral("GLOBAL_WORDS");
    globalStr.type = OperandType::Str;
    globalStr.dimension = 3;
    globalStr.lengths = {3};
    globalStr.isConst = true;
    table.add(globalStr);
    table.setConstStrArray(globalStr.name, {QStringLiteral("通常"), QStringLiteral("じと"), QStringLiteral("笑")});

    VariableDecl localStr = globalStr;
    localStr.name = QStringLiteral("WORDS");
    localStr.scope = VarScope::Local;
    localStr.scopeKey = QStringLiteral("A");
    localStr.function = QStringLiteral("A");
    table.add(localStr);
    table.setConstStrArray(localStr.name, {QStringLiteral("A0"), QStringLiteral("A1"), QStringLiteral("A2")}, QStringLiteral("A"));

    VariableDecl otherStr = localStr;
    otherStr.scopeKey = QStringLiteral("B");
    otherStr.function = QStringLiteral("B");
    table.add(otherStr);
    table.setConstStrArray(otherStr.name, {QStringLiteral("B0"), QStringLiteral("B1"), QStringLiteral("B2")}, QStringLiteral("B"));

    VariableDecl intConst;
    intConst.name = QStringLiteral("NUMBERS");
    intConst.type = OperandType::Int;
    intConst.dimension = 1;
    intConst.lengths = {3};
    intConst.isConst = true;
    table.add(intConst);
    table.setConstArray(intConst.name, {10, 20, 30});

    VariableDecl ordinary;
    ordinary.name = QStringLiteral("ORDINARY");
    ordinary.type = OperandType::Str;
    ordinary.dimension = 1;
    ordinary.lengths = {3};
    table.add(ordinary);

    VariableDecl dynamic = ordinary;
    dynamic.name = QStringLiteral("DYNAMIC_WORDS");
    dynamic.isDynamic = true;
    table.add(dynamic);

    const Case cases[] = {
        {QStringLiteral("GLOBAL_WORDS"), {}, OperandType::Str, 3, QVariant(QStringLiteral("じと"))},
        {QStringLiteral("WORDS"), QStringLiteral("A"), OperandType::Str, 3, QVariant(QStringLiteral("A1"))},
        {QStringLiteral("WORDS"), QStringLiteral("B"), OperandType::Str, 3, QVariant(QStringLiteral("B1"))},
        {QStringLiteral("NUMBERS"), {}, OperandType::Int, 3, QVariant::fromValue<qint64>(20)},
    };
    for (const Case& c : cases) {
        QVariant actual;
        const bool elementOk = c.expected.isValid()
            ? table.resolveNamedElement(c.name, 1, c.type, actual, c.scope)
                && (c.type == OperandType::Str ? actual.toString() == c.expected.toString()
                                                : actual.toLongLong() == c.expected.toLongLong())
            : !table.resolveNamedElement(c.name, 1, c.type, actual, c.scope);
        const bool ok = table.resolveNamedArraySize(c.name, c.scope) == c.size && elementOk;
        if (!ok) {
            qCritical() << "FAIL named storage matrix" << c.name << c.scope
                        << table.resolveNamedArraySize(c.name, c.scope) << actual;
            ++failures;
        }
    }
    QVariant mutableValue;
    const bool mutableRejected = !table.resolveNamedElement(QStringLiteral("ORDINARY"), 0,
                                                             OperandType::Str, mutableValue);
    const bool dynamicRejected = !table.resolveNamedElement(QStringLiteral("DYNAMIC_WORDS"), 0,
                                                             OperandType::Str, mutableValue);
    if (!mutableRejected || !dynamicRejected) {
        qCritical() << "FAIL named storage matrix mutable arrays must defer to runtime storage";
        ++failures;
    } else {
        qInfo() << "PASS named storage matrix (scope/type/const/dynamic)";
    }
}

static void scriptStorageResolutionAndDiagnostics() {
    VariableStorage storage;
    ProcessState state;
    EraParseTable table(&state);
    ExecutionEngine engine(&storage, nullptr);
    ExpressionEvaluator evaluator;
    engine.setParseTable(&table);
    engine.setExpressionEvaluator(&evaluator);
    table.setExpressionEvaluator(&evaluator);
    table.setVariableStorage(&storage);
    ScriptRunner runner(&table, &engine, &state, &storage);
    runner.setExpressionEvaluator(&evaluator);
    runner.setStepLimit(1000);
    QObject::connect(&runner, &ScriptRunner::errorOccurred, [&state](const QString& message) {
        std::fprintf(stderr, "storage matrix runtime error: %s\n", qPrintable(message));
        state.setErrorState();
    });

    table.loadScript("globals", table.buildScriptAst("globals", {
        "#DIMS CONST GLOBAL_WORDS = \"global-0\", \"global-1\", \"global-2\"",
        "#DIMS CONST IMG_EYE_PATTERN = \"normal\", \"squint\", \"smile\"",
        "#DIMS COPY_NAME",
        "#DIM CONST NUMBER = 42",
        "#DIMS DST, 3", "#DIMS DST_NAME, 3", "#DIMS DST_FORMAT, 3", "#DIMS DST_CONST_FORMAT, 3",
        "#DIM OBS, 8"
    }, "GLOBAL.ERH", true), true);
    const auto built = table.buildScriptAst("script", {
        "@MAIN", "#DIMS CONST WORDS = \"local-0\", \"local-1\", \"local-2\"",
        "#DIMS CONST NAMES = \"EYE\", \"EYE\", \"EYE\"",
        "#DIMS PART", "PART '= \"EYE\"",
        "ARRAYCOPY \"IMG_EYE_PATTERN\", \"DST\"",
        "COPY_NAME '= \"IMG_EYE_PATTERN\"", "ARRAYCOPY COPY_NAME, \"DST_NAME\"",
        "ARRAYCOPY @\"IMG_%PART%_PATTERN\", \"DST_FORMAT\"",
        "ARRAYCOPY @\"IMG_%NAMES:0%_PATTERN\", \"DST_CONST_FORMAT\"",
        "OBS:6 = COPY_NAME == \"IMG_EYE_PATTERN\"",
        "OBS:0 = WORDS:0 == \"local-0\"",
        "OBS:1 = VARSIZE(\"WORDS\")",
        "OBS:2 = WORDS:1 == \"local-1\"",
        "OBS:3 = NUMBER == 42",
        "OBS:4 = NAMES:0 == \"EYE\"",
        "OBS:5 = VARSIZE(\"NAMES\")",
        "RETURN"
    }, "A/B/C.ERB");
    table.loadScript("script", built);
    table.markLoadComplete();
    storage.installPrivateScopeTable(table.variableTable().buildPrivateNameTable());
    // Production load_passes installs these providers after declarations are complete.
    // This hand-built fixture must expose private CONST arrays to expression evaluation too.
    evaluator.setConstArrayChecker([&table](const QString& name, eravar::ScopeId scope) {
        return table.variableTable().resolveNamedArraySize(name, eravar::nameOf(scope)) > 0;
    });
    evaluator.setConstArraySizeProvider([&table](const QString& name, eravar::ScopeId scope) {
        return table.variableTable().resolveNamedArraySize(name, eravar::nameOf(scope));
    });
    evaluator.setConstArrayProvider([&table](const QString& name, int index, eravar::ScopeId scope,
                                              QVariant& out) {
        const QString owner = eravar::nameOf(scope);
        return table.variableTable().resolveNamedElement(name, index,
            table.variableTable().typeOf(name, owner), out, owner);
    });
    table.setEntryPoint("MAIN");
    storage.setPrivateScope(eravar::internName(built.lines.value(0).scopeKey),
                            table.variableTable().localNamesOfRef(built.lines.value(0).scopeKey));
    const auto result = runner.runToCompletion();
    const QStringList expected = {"normal", "squint", "smile"};
    auto copied = [&](const QString& name) {
        return QStringList{storage.getGlobalStr1DInCurrentFrame(name, 0),
                           storage.getGlobalStr1DInCurrentFrame(name, 1),
                           storage.getGlobalStr1DInCurrentFrame(name, 2)};
    };
    bool ok = result == ExecState::Halt && copied("DST") == expected
        && copied("DST_NAME") == expected && copied("DST_FORMAT") == expected
        && copied("DST_CONST_FORMAT") == expected;
    for (int i = 0; i < 7; ++i)
        ok &= storage.getGlobalInt1DInCurrentFrame("OBS", i)
            == ((i == 1 || i == 5) ? 3 : 1);
    if (!ok) {
        QVariant privateConst;
        const auto* namesDecl = table.variableTable().find(QStringLiteral("NAMES"), built.lines.value(1).scopeKey);
        const bool privateConstFound = table.variableTable().resolveNamedElement(
            QStringLiteral("NAMES"), 0, OperandType::Str, privateConst, built.lines.value(1).scopeKey);
        QVariant canonicalConst;
        const bool canonicalConstFound = table.variableTable().resolveNamedElement(
            QStringLiteral("NAMES"), 0, OperandType::Str, canonicalConst,
            eravar::nameOf(eravar::internName(built.lines.value(1).scopeKey)));
        const QString scopeText = eravar::nameOf(eravar::internName(built.lines.value(1).scopeKey));
        qCritical() << "FAIL script/runtime variable resolution" << int(result)
                    << "scopeText" << scopeText
                    << "size" << table.variableTable().constStrArraySize(QStringLiteral("NAMES"), scopeText)
                    << "direct" << table.variableTable().find(QStringLiteral("NAMES"), scopeText)->scopeKey
                    << copied("DST") << copied("DST_NAME") << copied("DST_FORMAT")
                    << copied("DST_CONST_FORMAT") << "scope" << built.lines.value(1).scopeKey
                    << "decl" << (namesDecl != nullptr) << "const" << privateConstFound << privateConst
                    << "canonical" << canonicalConstFound << canonicalConst
                    << "scopeId" << eravar::nameOf(eravar::internName(built.lines.value(1).scopeKey));
        ++failures;
    } else qInfo() << "PASS script/runtime CONST, dynamic names, scope, VARSIZE and direct indexing";

    const auto rejected = [&](const QStringList& lines, const QString& path) {
        ProcessState probeState;
        EraParseTable probe(&probeState);
        ExpressionEvaluator probeEvaluator;
        probe.setExpressionEvaluator(&probeEvaluator);
        const auto script = probe.buildScriptAst(QStringLiteral("probe"), lines, path, false);
        probe.loadScript(QStringLiteral("probe"), script, false, path);
        probe.markLoadComplete();
        bool foundError = !probe.parseDiagnostics().all().isEmpty();
        for (int i = 0; i < script.lines.size(); ++i) {
            const auto* loaded = probe.lineAt(QStringLiteral("probe"), i);
            if (loaded) foundError |= loaded->isError || !loaded->argument.typeOk;
        }
        return foundError;
    };
    if (!rejected({"@MAIN", "#DIM CONST FIXED = 7", "FIXED = 8", "RETURN"}, "const-write.ERB")) {
        qCritical() << "FAIL CONST scalar write was not diagnosed";
        ++failures;
    } else qInfo() << "PASS CONST scalar write diagnosed";
    if (!rejected({"@MAIN", "#DIMS VALUE", "CALL TAKE(VALUE)", "RETURN",
                   "@TAKE(ARG)", "#DIM ARG", "RETURN"}, "str-int.ERB")) {
        qCritical() << "FAIL Str-to-Int call argument was not diagnosed";
        ++failures;
    } else qInfo() << "PASS Str-to-Int call argument diagnosed";
}

static void constArrayIntrospection() {
    VariableStorage storage;
    ProcessState state;
    EraParseTable table(&state);
    ExecutionEngine engine(&storage, nullptr);
    ExpressionEvaluator evaluator;
    engine.setParseTable(&table);
    engine.setExpressionEvaluator(&evaluator);
    table.setExpressionEvaluator(&evaluator);
    table.setVariableStorage(&storage);
    ScriptRunner runner(&table, &engine, &state, &storage);
    runner.setExpressionEvaluator(&evaluator);
    runner.setStepLimit(1000);
    // 文件级（= 广域）常数数组：`CATS:0..2 = a,b,c`
    {
        QList<LogicalLine> globals;
        globals.append(AstBuilder::build("#DIMS CONST CATS = \"a\", \"b\", \"c\"",
            ScriptPosition("g.ERH", 0, 0),
            [&table](const QString& text) { return table.expressionAst(text); }));
        table.loadScript("g", globals, /*isHeaderFile=*/true);   // .ERH 文件级 = 广域
    }
    const QStringList source = {"@MAIN",
        // VARSIZE=3、FINDELEMENT(CATS,\"b\")=1 -> 301；未修复时是 0*100 + (-1) = -1
        "CHECK = VARSIZE(\"CATS\") * 100 + FINDELEMENT(CATS, \"b\")",
        "RETURN"};
    QList<LogicalLine> lines;
    for (int i = 0; i < source.size(); ++i)
        lines.append(AstBuilder::build(source[i], ScriptPosition("cf.ERB", i, 0),
            [&table](const QString& text) { return table.expressionAst(text); }));
    table.loadScript("cf", lines);
    table.markLoadComplete();
    table.setEntryPoint("MAIN");
    runner.runToCompletion();
    const qint64 actual = storage.getGlobalInt1DInCurrentFrame("CHECK", 0);
    if (actual != 301) {
        qCritical() << "常数数组的 VARSIZE/FINDELEMENT" << "actual" << actual << "expected" << 301;
        ++failures;
    } else qInfo() << "PASS 常数数组的 VARSIZE/FINDELEMENT（元素在常数表里）";
}

// C# IdentifierDictionary.cs:413-417 / UserDefinedVariable.cs:178-188:
// a private declaration cannot shadow a user global constant.
static void globalConstShadowedByPrivate() {
    ProcessState state;
    EraParseTable table(&state);
    table.loadScript("consts.ERH", table.buildScriptAst("consts.ERH",
        QStringList{"#DIM CONST SHADOW = 51"}, "consts.ERH", true), true);
    const auto built = table.buildScriptAst("shadow",
        QStringList{"@MAIN", "#DIM SHADOW", "RETURN"}, "shadow.ERB");
    table.loadScript("shadow", built);
    const auto* line = table.lineAt("shadow", 1);
    const auto& diagnostics = table.parseDiagnostics().all();
    if (line && !line->isError && table.variableTable().count() == 1
        && diagnostics.size() == 1 && diagnostics.first().severity == DiagSeverity::Warning
        && diagnostics.first().effect == DiagEffect::ReportOnly)
        qInfo() << "PASS private/global CONST collision warns and preserves the global";
    else { qCritical() << "FAIL private/global CONST declaration not rejected"; ++failures; }
}

// ---------------------------------------------------------------------------
// 存档系四种指令（SAVEDATA/LOADDATA/DELDATA/CHKDATA）的「调用形态」：
//   `CHKDATA L_I` 整行会被归约为 Function(CHKDATA, Variable(L_I))（语句形式的
//   内部函数，见 executeFunctionCall），line.arguments 只有一个「整条调用」。
//   此前 handleChkData 直接把它当实参求值 → 变成 CHKDATA(CHKDATA(L_I))，
//   实参恒为「0/1 的存在判定」：eraH 的读档界面把每个槽位都报成「存在」，
//   空档位也显示 [N] ＯＫ，选中去 LOADDATA 才失败。
// ---------------------------------------------------------------------------
static void chkDataCallForm() {
    VariableStorage storage;
    ProcessState state;
    EraParseTable table(&state);
    ExecutionEngine engine(&storage, nullptr);
    ExpressionEvaluator evaluator;
    engine.setParseTable(&table);
    engine.setExpressionEvaluator(&evaluator);
    table.setExpressionEvaluator(&evaluator);
    table.setVariableStorage(&storage);
    ScriptRunner runner(&table, &engine, &state, &storage);
    runner.setExpressionEvaluator(&evaluator);
    runner.setStepLimit(1000);

    // 只准备 7 号档：7 号应「存在」(RESULT=0)，0/1 号应「不存在」(RESULT=1)
    QTemporaryDir gameDir;
    engine.setGameDataDir(gameDir.path());
    if (!engine.writeSaveSnapshot(7, QStringLiteral("chkdata 调用形态"))) {
        qCritical() << "CHKDATA call form cannot prepare slot 7";
        ++failures;
        return;
    }

    const QStringList script = {
        "@MAIN", "L_I = 7", "CHKDATA L_I", "CHECK += RESULT * 10",
        "L_I = 0", "CHKDATA L_I", "CHECK += RESULT * 100",
        "L_I = 1", "CHKDATA L_I", "CHECK += RESULT * 1000"};
    QList<LogicalLine> lines;
    for (int i = 0; i < script.size(); ++i)
        lines.append(AstBuilder::build(script[i], ScriptPosition("chkdata.ERB", i, 0),
            [&table](const QString& text) { return table.expressionAst(text); }));
    table.loadScript("chkdata", lines);
    table.markLoadComplete();
    table.setEntryPoint("MAIN");
    const auto result = runner.runToCompletion();
    const qint64 actual = storage.getGlobalInt1DInCurrentFrame("CHECK", 0);
    // 7 号存在 -> RESULT=0（+0）；0 号缺失 -> RESULT=1（+100）；1 号缺失 -> +1000
    if (result != ExecState::Halt || actual != 1100) {
        qCritical() << "CHKDATA call form failed" << int(result) << actual;
        ++failures;
    } else qInfo() << "PASS CHKDATA call form uses the slot value, not CHKDATA(CHKDATA())";
}

static void htmlFlow() {
    VariableStorage storage;
    ProcessState state;
    EraParseTable table(&state);
    ExecutionEngine engine(&storage, nullptr);
    ExpressionEvaluator evaluator;
    engine.setParseTable(&table); engine.setExpressionEvaluator(&evaluator);
    table.setExpressionEvaluator(&evaluator); table.setVariableStorage(&storage);
    ScriptRunner runner(&table, &engine, &state, &storage);
    runner.setExpressionEvaluator(&evaluator); runner.setStepLimit(1000);
    QList<PrintTemplate> printed;
    QObject::connect(&engine, &ExecutionEngine::consolePrintTemplate,
        [&](const PrintTemplate& output) { printed.append(output); });
    const QStringList script = {
        "@MAIN", "#DIMS html", "#DIMS copy", "html '= \"\"",
        "FOR LOCAL, 0, 2", "html += HTML_SPACE(2) + HTML_BUTTON(LOCALS, LOCAL)", "NEXT",
        "copy '= html", "HTML_PRINT copy", "HTML_PRINT html", "html '= LOCALS", "HTML_PRINT html",
        "RETURN", "@HTML_SPACE(ARG)", "#FUNCTIONS",
        "RETURNF @\"<shape type='space' param='{50*ARG}'>\"",
        "@HTML_BUTTON(ARGS, ARG)", "#FUNCTIONS",
        "RETURNF @\"<button value='{ARG}' title='tip{ARG}'>\" + @\"[{ARG}]\" + HTML_SPACE(1) + ARGS + \"</button>\""};
    QList<LogicalLine> lines;
    for (int i = 0; i < script.size(); ++i)
        lines.append(AstBuilder::build(script[i], ScriptPosition("html.ERB", i, 0),
            [&table](const QString& text) { return table.expressionAst(text); }));
    const auto ast = table.expressionAst("\"<button value='7'>same</button>\"");
    table.loadScript("html", lines); table.markLoadComplete(); table.setEntryPoint("MAIN");
    // 运行期写入的 HTML 值（`LOCALS` 里的 <button>）被拼进 FOR 循环累加的字符串。
    storage.setLocalStr(0, "<button value='99'>opaque</button>");
    const auto result = runner.runToCompletion();
    bool good = result == ExecState::Halt && printed.size() == 3;
    if (good) {
        // 累加值（`html += HTML_SPACE(2) + HTML_BUTTON(...)` × 2，再经 `copy '= html`
        // 中转）在装载期**无法**证明标签结构：跨函数、跨循环、跨变量中转。
        // 因此打印期按 C# PrintHtml（Html2DisplayLine）对最终字符串分词一次 ——
        // 与装载期是同一个 compileMarkup 词法器。于是被拼进去的 <button> 也是结构
        //（C# 同样如此：它只看最终字符串）。
        for (int output = 0; output < 2; ++output) {
            QStringList values, tips; int spaces = 0; QString text;
            for (const auto& part : printed[output].parts) {
                if (part.kind == PrintTemplatePart::Kind::Button) { values.append(part.buttonValue); tips.append(part.tooltip); }
                if (part.kind == PrintTemplatePart::Kind::Shape) ++spaces;
                if (part.kind == PrintTemplatePart::Kind::Text) text += part.text;
            }
            good &= values == QStringList({"0", "99", "1", "99"})
                && tips == QStringList({"tip0", "", "tip1", ""})
                && spaces == 4 && text == "[0]opaque[1]opaque";
        }
        // 普通运行期写入（`html '= LOCALS`）的值：装载期无法为其构筑标签，
        // 但 C# PrintHtml 本就是**打印时**从最终字符串解析（Html2DisplayLine）——
        // 现与 C# 对齐：coversText 失败 -> parseRuntimeMarkup 补解析，标签生效。
        //（此前是移植特有的「按文本输出」行为。）
        QStringList opaque; for (const auto& part : printed[2].parts)
            if (part.kind == PrintTemplatePart::Kind::Button) opaque.append(part.buttonValue);
            else if (part.kind == PrintTemplatePart::Kind::Text) opaque.append(part.text);
        good &= opaque.size() == 2 && opaque.at(0) == "99" && opaque.at(1) == "opaque";
    }
    if (!good) { qCritical() << "HTML function/accumulation provenance failed" << int(result) << printed.size(); ++failures; }
    else qInfo() << "PASS HTML function/accumulation provenance";
    const auto tracked = evaluator.evaluate(*ast, &storage);
    const auto hasButton = [](const FlatStringValue& value) {
        return std::any_of(value.markup.parts.cbegin(), value.markup.parts.cend(),
            [](const PrintTemplatePart& part) { return part.kind == PrintTemplatePart::Kind::Button; });
    };
    storage.setStringSlotInCurrentFrame("RESULTS", {0}, flatString(tracked));
    good = hasButton(storage.getStringSlotInCurrentFrame("RESULTS", {0}));
    storage.setGlobalStr1DInCurrentFrame("RESULTS", 0, stringText(tracked));
    good &= !hasButton(storage.getStringSlotInCurrentFrame("RESULTS", {0}))
        && storage.getStringSlotInCurrentFrame("RESULTS", {0}).text == stringText(tracked);
    // RESETGLOBAL clears user globals; built-in RESULTS is preserved.
    storage.setStringSlotInCurrentFrame("HTML_GLOBAL", {0}, flatString(tracked));
    storage.resetGlobals();
    good &= storage.getStringSlotInCurrentFrame("HTML_GLOBAL", {0}).text.isEmpty()
        && !hasButton(storage.getStringSlotInCurrentFrame("HTML_GLOBAL", {0}));
    if (!good) { qCritical() << "HTML provenance invalidation failed"; ++failures; }
}

// ---------------------------------------------------------------------------
// EM 私family「变量名字符串化」（GETVAR / GETVARS / SETVAR / EXISTVAR）与
// REGEXPMATCH：**全部住扩展侧**（ExtensionRegistry::regExpr，见 GameProc/fork_em.cpp），
// 因此端到端测试必须像引擎那样把三项服务接上：变量名解析 / 变量属性 / 变量写回
// （见 extension_context.h 的分组说明）。
// 每个断言单独占一个 CHECK 槽（**不叠加**），失败时能一眼看出是哪一项。
// ---------------------------------------------------------------------------
static void emExtensionFunctions() {
    VariableStorage storage;
    ProcessState state;
    EraParseTable table(&state);
    ExecutionEngine engine(&storage, nullptr);
    ExpressionEvaluator evaluator;
    engine.setParseTable(&table);
    engine.setExpressionEvaluator(&evaluator);
    table.setExpressionEvaluator(&evaluator);
    table.setVariableStorage(&storage);
    // 扩展式中函数的求值回调（引擎在装配期接线）
    evaluator.setExtensionFunctionInvoker(
        [&engine](const QString& name, const QList<QVariant>& args,
                  const QList<const execution::Expr*>& nodes, QVariant& out) {
            return engine.extensionDispatcher().runExpression(name, args, nodes, out);
        });
    // GETVAR/GETVARS/SETVAR/EXISTVAR 的三项服务
    engine.extensionContext().parseVariableReference = [&table](const QString& text) { return table.runtimeVariableValue(text); };
    engine.extensionContext().variableFlags = [&table](const QString& name) { return table.variableFlags(name); };
    engine.extensionContext().assignVariable = [&evaluator, &storage](const execution::Expr& target, const QVariant& value) {
            return evaluator.assignNodeValue(target, &storage, nullptr, value);
        };;
    ScriptRunner runner(&table, &engine, &state, &storage);
    runner.setExpressionEvaluator(&evaluator);
    runner.setStepLimit(1000);

    const QStringList source = {"@MAIN",
        "#DIM CONST CONSTANT = 3",
        "#DIMS CONST SINGLE_NAME = \"兽耳\"",
        "#DIM USER_COUNT, 4",
        "#DIMS TEXT",
        "USER_COUNT:1 = 7",
        "TEXT '= \"ok\"",
        "CHECK:0 = EXISTVAR(\"CONSTANT\")",     // 常量 -> 1|4 = 5
        "CHECK:1 = EXISTVAR(\"USER_COUNT\")",        // 可写变量 -> 1
        "CHECK:2 = EXISTVAR(\"TEXT\")",         // 字符串变量 -> 2
        "CHECK:3 = EXISTVAR(\"NOSUCHVAR\")",    // 不存在 -> 0
        "CHECK:4 = GETVAR(\"CONSTANT\")",       // 常量按常数表取值 -> 3
        "CHECK:5 = GETVAR(\"USER_COUNT:1\")",        // 带下标的可写变量 -> 7
        "CHECK:6 = STRLENS(GETVARS(\"TEXT\"))", // 字符串变量 -> 2
        "CHECK:15 = STRLENS(GETVARS(\"SINGLE_NAME\")) * 10 + STRLENS(GETVARS(\"SINGLE_NAME:0\"))", // 单元素 #DIMS CONST 兼容标量/数组访问
        "USER_COUNT:2 = 0",
        "CHECK:7 = SETVAR(\"USER_COUNT:2\", 9)",     // 成功返回 1
        "CHECK:8 = USER_COUNT:2",                    // 真的写进去了 -> 9
        "CHECK:9 = REGEXPMATCH(\"a1 b2 c3\", \"[a-z][0-9]\")",                 // 3 个匹配
        "CHECK:10 = REGEXPMATCH(\"2026-10-07\", \"([0-9]{4})-([0-9]{2})\", 1)", // 1 个匹配
        "CHECK:11 = RESULT:1",                  // 形式 1 的分组个数（0 组 + 2 组 = 3）
        "CHECK:12 = STRLENS(RESULTS:0)",        // RESULTS:0 = 整个匹配 "2026-10"（模式只吃到月）
        // 扩展语句的实参必须是**逗号分隔的表达式项**（C# METHOD_Instruction ->
        // ReduceArguments）：`V + 1` 这类带空白的实参此前被 Raw 按空白切碎，
        // DT_CELL_SET 收到的实参整个错位（FL3.8 的 DT_CELL_SET 全是这种写法）。
        "DT_CREATE \"T\"",
        "DT_COLUMN_ADD \"T\", \"c\", \"int32\"",   // 列类型名须为 int8/16/32/64/string
        "DT_ROW_ADD \"T\"",
        "DT_CELL_SET \"T\", 0, \"c\", 7 + 1",   // 第 5 参是 asId（=1 会按 id 找行）
        "CHECK:13 = DT_CELL_GET(\"T\", 0, \"c\")",
        // REGEXPMATCH 的**语句形态**：返回值按 C# METHOD_Instruction 写 RESULT
        "REGEXPMATCH \"a1 b2\", \"[a-z][0-9]\"",
        "CHECK:14 = RESULT",
        // 读档恢复：EM 私家版存档扩展段（Map/Xml/DT）经 ExtensionSaveAdapter::restore
        // 写回 MAP_*/XML_*/DT_* 的 store —— 下面几条断言看到的是**存档里**的对象。
        "CHECK:16 = DT_ROW_LENGTH(\"R\")",
        "CHECK:17 = DT_CELL_GET(\"R\", 0, \"v\")",
        "CHECK:18 = MAP_SIZE(\"RM\")",
        "CHECK:19 = TOINT(MAP_GET(\"RM\", \"k\"))",
        "CHECK:20 = XML_EXIST(\"RX\")",
        // DT_COLUMN_EXIST reads the declared type, including restored and implicit columns.
        "DT_COLUMN_ADD \"T\", \"tiny\", \"int8\"",
        "DT_COLUMN_ADD \"T\", \"short\", 2",
        "DT_COLUMN_ADD \"T\", \"Name\", \"string\"",
        "DT_COLUMN_ADD \"T\", \"implicit\"",
        "CHECK:21 = DT_COLUMN_EXIST(\"T\", \"tiny\")",
        "CHECK:22 = DT_COLUMN_EXIST(\"T\", \"short\")",
        "CHECK:23 = DT_COLUMN_EXIST(\"R\", \"v\")",
        "CHECK:24 = DT_COLUMN_EXIST(\"T\", \"id\")",
        "CHECK:25 = DT_COLUMN_EXIST(\"T\", \"NAME\")",
        "CHECK:26 = DT_COLUMN_EXIST(\"T\", \"implicit\")",
        "DT_COLUMN_REMOVE \"T\", \"tiny\"",
        "CHECK:27 = DT_COLUMN_EXIST(\"T\", \"tiny\")",
        "DT_RELEASE \"T\"",
        "CHECK:28 = DT_COLUMN_EXIST(\"T\", \"id\")",
        "RETURN"};
    // 模拟「读一份带 EM 扩展段的老档」：decode() 交出的 Document::extensions 原样
    // 交给读档恢复函数（DT 的载荷就是 .NET 的 架构 XML + 数据 XML 这一对）。
    {
        EraBinaryData::Extension dt;
        dt.tag = quint8(EraSave1808::EmTag::DataTable);
        dt.key = QStringLiteral("R");
        // .NET WriteXmlSchema/ReadXmlSchema require a namespace-bound xs prefix.
        // Keep the old row/value oracle, using a valid old-save XSD document.
        dt.strings = {QStringLiteral("<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\"><xs:element name=\"R\"><xs:complexType><xs:sequence>"
                                     "<xs:element name=\"id\" type=\"xs:long\"/>"
                                     "<xs:element name=\"v\" type=\"xs:int\"/>"
                                     "</xs:sequence></xs:complexType></xs:element></xs:schema>"),
                      QStringLiteral("<DocumentElement><R><id>1</id><v>42</v></R></DocumentElement>")};
        EraBinaryData::Extension map;
        map.tag = quint8(EraSave1808::EmTag::Map);
        map.key = QStringLiteral("RM");
        map.pairs = {{QStringLiteral("k"), QStringLiteral("5")}, {QStringLiteral("j"), QStringLiteral("6")}};
        EraBinaryData::Extension xml;
        xml.tag = quint8(EraSave1808::EmTag::Xml);
        xml.key = QStringLiteral("RX");
        xml.strings = {QStringLiteral("<root><x>1</x></root>")};
        auto invalidDt = dt;
        invalidDt.strings[0].remove(" xmlns:xs=\"http://www.w3.org/2001/XMLSchema\"");
        if (ExtensionSaveAdapter::restore(storage, {invalidDt})) {
            std::fprintf(stderr, "DT restore accepted an undeclared xs namespace prefix\n");
            ++failures;
        }
        if (!ExtensionSaveAdapter::restore(storage, {dt, map, xml})) {
            std::fprintf(stderr, "DT/MAP/XML old-save restore failed with valid schema\n");
            qCritical() << "restoreEmExtensions 报告有项解析失败";
            ++failures;
        }

        // 未知 tag 和重复身份都必须在批次应用前拒绝，不能覆盖已有 MAP。
        QVariant beforeDuplicate;
        engine.extensionDispatcher().runExpression(QStringLiteral("MAP_GET"),
            {QStringLiteral("RM"), QStringLiteral("k")}, {}, beforeDuplicate);
        EraBinaryData::Extension replacement = map;
        replacement.pairs = {{QStringLiteral("k"), QStringLiteral("overwritten")}};
        EraBinaryData::Extension unknown;
        unknown.tag = 0x23;
        unknown.key = QStringLiteral("unknown");
        const bool rejectedUnknown = !ExtensionSaveAdapter::restore(storage, {replacement, unknown});
        const bool rejectedDuplicate = !ExtensionSaveAdapter::restore(storage, {replacement, map});
        QVariant afterDuplicate;
        engine.extensionDispatcher().runExpression(QStringLiteral("MAP_GET"),
            {QStringLiteral("RM"), QStringLiteral("k")}, {}, afterDuplicate);
        if (!rejectedUnknown || !rejectedDuplicate || beforeDuplicate != afterDuplicate) {
            qCritical() << "ExtensionSaveAdapter 未原子拒绝未知/重复条目"
                        << rejectedUnknown << rejectedDuplicate << beforeDuplicate << afterDuplicate;
            ++failures;
        }
    }
    QList<LogicalLine> lines;
    for (int i = 0; i < source.size(); ++i)
        lines.append(AstBuilder::build(source[i], ScriptPosition("em.ERB", i, 0),
            [&table](const QString& text) { return table.expressionAst(text); }));
    table.loadScript("em", lines);
    table.markLoadComplete();
    table.setEntryPoint("MAIN");
    runner.runToCompletion();
    // RESULTS:0 = 整个匹配 "2026-10"（7 字符：模式只覆盖到月）
    const QList<qint64> expect = {5, 1, 2, 0, 3, 7, 2, 1, 9, 3, 1, 3, 7, 8, 2, 33,
                                  1, 42, 2, 5, 1, 1, 2, 3, 4, 5, 5, 0, -1};
    bool ok = true;
    for (int i = 0; i < expect.size(); ++i) {
        const qint64 actual = storage.getGlobalInt1DInCurrentFrame("CHECK", i);
        if (actual != expect.at(i)) {
            qCritical() << QString("EM 扩展式中函数 CHECK:%1").arg(i) << "actual" << actual
                        << "expected" << expect.at(i);
            ok = false;
        }
    }
    if (ok) qInfo() << "PASS EM 的 GETVAR/GETVARS/SETVAR/EXISTVAR/REGEXPMATCH（扩展侧实现）";
    else ++failures;
}

// LOADTEXT / SAVETEXT 的**路径形态**（EM 私家版拡張）与 EXISTFILE、HTML_STRING*：
// 路径相对**游戏目录**解析（Utils.GetValidPath：'/'->'\\'、删 "..\\"、绝对路径拒绝），
// 扩展名须在 Config.ValidExtension 内（默认 txt；LOADTEXT 超出 -> ""，
// SAVETEXT 超出 -> 强制改 .txt）。
static void scriptPathFunctions() {
    QTemporaryDir tmp;
    if (!tmp.isValid()) { qCritical() << "无法创建临时目录"; ++failures; return; }
    QDir().mkpath(tmp.path() + "/xml");
    {
        QFile f(tmp.path() + "/xml/data.xml");
        if (!f.open(QIODevice::WriteOnly)) { qCritical() << "无法写出测试文件"; ++failures; return; }
        // BOM + "<root>a</root>" + CRLF：LOADTEXT 保留 BOM（不判编码），删掉 '\r'
        f.write("\xEF\xBB\xBF<root>a</root>\r\n");
    }
    VariableStorage storage;
    ProcessState state;
    EraParseTable table(&state);
    ExecutionEngine engine(&storage, nullptr);
    ExpressionEvaluator evaluator;
    engine.setParseTable(&table);
    engine.setExpressionEvaluator(&evaluator);
    table.setExpressionEvaluator(&evaluator);
    table.setVariableStorage(&storage);
    evaluator.setExtensionFunctionInvoker(
        [&engine](const QString& name, const QList<QVariant>& args,
                  const QList<const execution::Expr*>& nodes, QVariant& out) {
            return engine.extensionDispatcher().runExpression(name, args, nodes, out);
        });
    // 引擎装配期注入：基准目录（= 游戏目录）+ 扩展名白名单（Config.ValidExtension）
    evaluator.setBaseDirectory(tmp.path());
    evaluator.setValidExtensionsProvider([] { return QStringList{QStringLiteral("txt"), QStringLiteral("xml")}; });
    engine.extensionContext().enumFunctionNames = [] { return QStringList(); };
    engine.extensionContext().enumVariableNames = [] { return QStringList(); };
    engine.extensionContext().enumMacroNames = [] { return QStringList(); };
    engine.extensionContext().exeDir = [&tmp] { return tmp.path(); };
    engine.extensionContext().resolveScriptPath = [&tmp](const QString& path) {
        return QDir(tmp.path()).filePath(path);
    };
    engine.extensionContext().fontSize = [] { return 14; };;
    ScriptRunner runner(&table, &engine, &state, &storage);
    runner.setExpressionEvaluator(&evaluator);
    runner.setStepLimit(1000);

    const QStringList source = {"@MAIN",
        "#DIMS DOC",
        "DOC '= LOADTEXT(\"xml/data.xml\")",
        "CHECK:0 = STRLENS(DOC)",                                       // BOM + 14 字符（'\r' 已删）
        "CHECK:1 = STRLENS(LOADTEXT(\"xml/data.bin\"))",                // 白名单外 -> ""
        "CHECK:2 = STRLENS(LOADTEXT(\"/etc/hostname\"))",               // 绝对路径 -> ""
        "CHECK:3 = STRLENS(LOADTEXT(\"../xml/data.xml\"))",             // "..\" 被删 -> 仍读得到
        "CHECK:4 = EXISTFILE(\"xml/data.xml\")",                        // 文件 -> 1
        "CHECK:5 = EXISTFILE(\"xml\")",                                 // **目录 -> 0**（File.Exists 语义）
        "CHECK:6 = EXISTFILE(\"no_such.txt\")",                         // 不存在 -> 0
        "CHECK:7 = SAVETEXT(\"hello\", \"xml/out.txt\")",               // 写盘成功 -> 1
        "DOC '= LOADTEXT(\"xml/out.txt\")",
        "CHECK:8 = STRLENS(DOC)",                                       // round-trip -> 5
        "CHECK:9 = SAVETEXT(\"x\", \"xml/other.bin\")",                 // 扩展名不合法 -> 改 .txt 后仍成功
        "CHECK:10 = HTML_STRINGLEN(\"AB<b>CD</b>\", 0)",                // 标签零宽 -> 4
        "CHECK:11 = HTML_STRINGLEN(\"あ😀e\u0301\", 0)",                  // 两宽一窄 -> 5 列
        "CHECK:12 = HTML_STRINGLINES(\"ABCDE\", 2)",                    // 宽 2 -> 3 行
        "CHECK:13 = HTML_STRINGLINES(\"A<br>B\", 50)",                  // <br> 也断行 -> 2
        // **语句形态**：C# METHOD_Instruction 把返回值写 RESULTS（字符串）/ RESULT（整型）
        // —— FL3.8 的 `LOADTEXT \"XML/SKILL_LIFE.xml\"` + `XML_DOCUMENT ID, RESULTS`
        // 就是靠这一步把读到的 XML 交给 XML_DOCUMENT 的。
        "LOADTEXT \"xml/data.xml\"",
        "CHECK:14 = STRLENS(RESULTS)",
        "SAVETEXT \"xyz\", \"xml/stmt.txt\"",
        "CHECK:15 = RESULT",
        "CHECK:16 = HTML_STRINGLINES(\"あ😀e\u0301\", 4)",
        "HTML_SUBSTRING \"<b>あ😀e\u0301</b>\", 4",
        "CHECK:17 = RESULTS:0 == \"<b>あ😀</b>\" && RESULTS:1 == \"<b>e\u0301</b>\"",
        "RETURN"};
    QList<LogicalLine> lines;
    for (int i = 0; i < source.size(); ++i)
        lines.append(AstBuilder::build(source[i], ScriptPosition("path.ERB", i, 0),
            [&table](const QString& text) { return table.expressionAst(text); }));
    table.loadScript("path", lines);
    table.markLoadComplete();
    table.setEntryPoint("MAIN");
    runner.runToCompletion();
    const QList<qint64> expect = {15, 0, 0, 15, 1, 0, 0, 1, 5, 1, 4, 5, 3, 2, 15, 1, 2, 1};
    bool ok = true;
    for (int i = 0; i < expect.size(); ++i) {
        const qint64 actual = storage.getGlobalInt1DInCurrentFrame("CHECK", i);
        if (actual != expect.at(i)) {
            qCritical() << QString("脚本路径/HTML 函数 CHECK:%1").arg(i) << "actual" << actual
                        << "expected" << expect.at(i);
            ok = false;
        }
    }
    // SAVETEXT 的「扩展名不合法 -> 改 .txt」也要验证落在盘上
    ok = ok && QFile::exists(tmp.path() + "/xml/other.txt")
            && !QFile::exists(tmp.path() + "/xml/other.bin");
    if (ok) qInfo() << "PASS LOADTEXT/SAVETEXT 路径形态 + EXISTFILE + HTML_STRING*";
    else ++failures;
}



static void nonPositiveSliceBudgetsDoNotExecute() {
    const auto checkBudget = [](int instructionBudget, int timeBudgetMs, const QString& name) {
        VariableStorage storage;
        ProcessState state;
        EraParseTable table(&state);
        ExecutionEngine engine(&storage, nullptr);
        ExpressionEvaluator evaluator;
        engine.setParseTable(&table);
        engine.setExpressionEvaluator(&evaluator);
        table.setExpressionEvaluator(&evaluator);
        table.setVariableStorage(&storage);
        ScriptRunner runner(&table, &engine, &state, &storage);
        runner.setExpressionEvaluator(&evaluator);
        const auto built = table.buildScriptAst("budget", {"@MAIN", "CHECK = 1", "RETURN"},
                                                "budget.ERB");
        table.loadScript("budget", built);
        table.markLoadComplete();
        table.setEntryPoint("MAIN");
        int executed = 0;
        QObject::connect(&runner, &ScriptRunner::instructionExecuted,
                         [&executed](const QString&, int) { ++executed; });
        const ExecState result = runner.runSlice(instructionBudget, timeBudgetMs);
        if (result != ExecState::Continue || executed != 0
            || storage.getGlobalInt1DInCurrentFrame("CHECK", 0) != 0) {
            qCritical() << name << "must return without executing" << "state" << int(result)
                        << "executed" << executed;
            ++failures;
        } else {
            qInfo() << "PASS" << name;
        }
    };
    checkBudget(0, 100, "zero instruction budget");
    checkBudget(-1, 100, "negative instruction budget");
    checkBudget(10, 0, "zero time budget");
    checkBudget(10, -1, "negative time budget");
}

int run_control_flow(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    // Failures must remain visible even when the host disables default Qt logs.
    QLoggingCategory::setFilterRules(QStringLiteral("*.critical=true"));
    qInstallMessageHandler([](QtMsgType type, const QMessageLogContext&, const QString& message) {
        if (type == QtCriticalMsg || type == QtFatalMsg)
            std::fprintf(stderr, "%s\n", qPrintable(message));
    });
    chkDataCallForm();
    htmlFlow();
    tryListLoadTime();
    constArrayCopyMatrix();
    evalScopeConstShadowing();
    namedStorageResolutionMatrix();
    scriptStorageResolutionAndDiagnostics();
    constArrayIntrospection();
    callStackReportsRealFrames();
    inputsSecondArgumentIsMouseFlag();
    nonPositiveSliceBudgetsDoNotExecute();
    globalConstShadowedByPrivate();
    emExtensionFunctions();
    scriptPathFunctions();
    // 私有 `#DIM CONST` 只属于声明它的函数：别处的同名私有变量必须仍然读到自己的值。
    // 此前常数表是扁平的 name→value 表、运行期求值按名字命中，`SHADOW` 会读成 51。
    // Script-observable TRY*LIST/loop cases live in example groups 5/43.
    // Retain load-time AST validation, debugger state, budgets and unique cases.
    run("私有的 #DIM CONST 不泄漏到别的函数的同名私有变量", {
        "CALL USERFN", "RETURN",
        "@HOLDER", "#DIM CONST SHADOW = 51", "RETURN",
        "@USERFN", "#DIM SHADOW", "SHADOW = 7", "SHADOW ++", "CHECK = SHADOW", "RETURN"}, 8);
    run("CALL spaced parentheses", {"CALL SUB (2,3)", "RETURN", "@SUB(A,B)", "CHECK = A * 10 + B", "RETURN"}, 23);
    run("ENCODETOUNI expands FORM into RESULT array", {"RESULTS '= \"あA\"", "ENCODETOUNI %RESULTS%",
        "CHECK = (RESULT:0 == 2) && (RESULT:1 == 12354) && (RESULT:2 == 65)"}, 1);
    run("ENCODETOUNI literal punctuation", {"ENCODETOUNI a,b,", "CHECK = RESULT:0 * 1000 + RESULT:4"}, 4044);
    run("ENCODETOUNI literal quotes", {"ENCODETOUNI \"A\"", "CHECK = RESULT:0 * 100 + RESULT:1"}, 334);
    run("ENCODETOUNI empty FORM", {"RESULT = 9", "ENCODETOUNI", "CHECK = RESULT"}, 0);
    for (int value : {1100, 1101, 1106, 1107})
        run(QString("CASE inclusive boundary %1").arg(value),
            {QString("SELECTCASE %1").arg(value), "CASE 1101 TO 1106", "CHECK = 1",
             "CASEELSE", "CHECK = 2", "ENDSELECT"}, value >= 1101 && value <= 1106 ? 1 : 2);
    // 「以指令前缀开头的变量名」自增：C# 命令判定是**精确查表**（GetFunctionIdentifier
    // 查不到即赋值行，ReadAssignmentOperator 把 `X ++` 归约为 Increment）。
    // 此前前缀启发式把 `PRINT_SKILL_NUM ++` 当成 PRINT 族指令，整行失效
    //（FL3.8 的技能计数正是这么写的）。
    run("PRINT 前缀变量名的自增语句", {"#DIM PRINT_SKILL_NUM", "PRINT_SKILL_NUM = 4",
        "PRINT_SKILL_NUM ++", "PRINT_CNT = 1", "PRINT_CNT ++", "PRINT_CNT ++",
        "CHECK = PRINT_SKILL_NUM * 10 + PRINT_CNT"}, 53);   // 5*10 + 3
    // CALL 族（含 TRYCCALLFORM）传**整数组**给 REF 形参：2 维数组的裸名不该被
    // requireIndices 误报「缺少参数或下标维数错误」（C# ConvertArg 对 REF 形参
    // 收的就是整数组变量；FL3.8 _FUNCTION_WEAPON.ERB:106 正是这种写法）。
    run("TRYCCALLFORM 把 2 维整数组传给 REF 形参", {
        "#DIM DYNAMIC WPN_MATERIAL_NEEDS, 2, 3",
        "WPN_MATERIAL_NEEDS:1:2 = 7",
        "TRYCCALLFORM GET_WEAPON_MATERIAL_{1}(WPN_MATERIAL_NEEDS)",
        "CATCH", "ENDCATCH", "RETURN",
        "@GET_WEAPON_MATERIAL_1(NEEDS)", "#DIM REF NEEDS, 0, 0",
        "CHECK = NEEDS:1:2", "RETURN"}, 7);
    run("C9 REF 2D AST write increment decrement preserve caller shape", {
        "#DIM DYNAMIC MATRIX, 2, 3", "MATRIX:1:2 = 7",
        "CALL UPDATE(MATRIX)", "CHECK = MATRIX:1:2", "RETURN",
        "@UPDATE(REF_MATRIX)", "#DIM REF REF_MATRIX, 0, 0",
        "REF_MATRIX:1:2 += 3", "REF_MATRIX:1:2++", "REF_MATRIX:1:2--", "RETURN"}, 10);
    run("C9 REF 3D read write preserve caller shape", {
        "#DIM DYNAMIC CUBE, 2, 3, 4", "CUBE:1:2:3 = 7",
        "CALL UPDATE(CUBE)", "CHECK = CUBE:1:2:3", "RETURN",
        "@UPDATE(REF_CUBE)", "#DIM REF REF_CUBE, 0, 0, 0",
        "REF_CUBE:1:2:3 = REF_CUBE:1:2:3 + 2", "RETURN"}, 9);
    run("nested branches and loops", {"FOR A, 0, 3", "IF A == 1", "CONTINUE", "ELSE", "WHILE 1",
        "SELECTCASE A", "CASE 0", "CHECK += 2", "CASEELSE", "CHECK += 3", "ENDSELECT", "BREAK", "WEND", "ENDIF", "NEXT"}, 5);
    run("DO BREAK", {"DO", "CHECK += 1", "BREAK", "LOOP 1"}, 1);
    run("WHILE initially false skips body", {"WHILE 0", "CHECK = 999", "WEND"}, 0);
    // 形参名必须按**段身份**的形参名表判定（paramNames 的唯一键是段身份文本）：
    // 与同名私有声明共存时，定型仍须把形参判成 Param（运行期读 m_parameters），
    // 不能被收尾重解析按「函数名 -> 段键」查空后退化成私有数组的全局读。
    run("CALL 形参遮蔽同名私有变量", {
        "CALL SUB(5)",
        "RETURN",
        "@SUB(NUM)",
        "#DIM NUM, 3",
        "CHECK = NUM",
        "RETURN"}, 5);
    run("TRY 无 CATCH 未命中 = 静默跳过", {
        "A = 3",
        "TRYCCALLFORM SUB_{A}",
        "CHECK = 1",
        "RETURN",
        "@SUB_1",
        "CHECK = 999",
        "RETURN"}, 1);
    // THROW **不会**被 CATCH 接住：Emuera 文档《异常分支：TRYC / CATCH / ENDCATCH》
    // THROW 中断执行（C# THROW_Instruction -> throw new CodeEE）：
    // TRYC 系的 CATCH 只捕获「函数不存在」，不捕获被调函数里抛出的 THROW。
    // 曾有一段时期这里「只告警不中断」以便观察上游求值缺陷；上游缺陷修完
    // 后已恢复 C# 语义 —— THROW 所在脚本以 Error 状态终止（CHECK = 999）。
    run("THROW 中断执行（CATCH 不捕获，异常体不执行）", {
        "TRYCCALLFORM THROWER",
        "CHECK = 10",
        "CATCH",
        "CHECK = 3",
        "ENDCATCH",
        "RETURN",
        "@THROWER",
        "CHECK = 999",
        "THROW \"boom\"",
        "RETURN"}, 999, ExecState::Error);
    // 终止于 Halt/Error 时调用帧保留给调试接口（与 test_user_functions 的
    // “unfinished frame ... before cleanup” 契约一致）；重载/读档才是回收点，
    // 且必须把 runner 上下文与解析表位置帧一起回收，否则 table.depth()
    // 残留会让下一次装载被当成嵌套调用。
    {
        VariableStorage storage;
        ProcessState state;
        EraParseTable table(&state);
        ExecutionEngine engine(&storage, nullptr);
        ExpressionEvaluator evaluator;
        engine.setParseTable(&table);
        engine.setExpressionEvaluator(&evaluator);
        table.setExpressionEvaluator(&evaluator);
        table.setVariableStorage(&storage);
        ScriptRunner runner(&table, &engine, &state, &storage);
        runner.setExpressionEvaluator(&evaluator);
        runner.setStepLimit(100);
        const QStringList source = {"@MAIN", "CALL FAIL", "RETURN", "@FAIL",
                                    "WHILE 1", "THROW \"boom\"", "WEND", "RETURN"};
        const auto built = table.buildScriptAst("terminal-stack", source, "terminal-stack.ERB");
        table.loadScript("terminal-stack", built);
        table.markLoadComplete();
        table.setEntryPoint("MAIN");
        const ExecState stateAfterThrow = runner.runToCompletion();
        const int depthAfterThrow = table.depth();
        const int framesAfterThrow = runner.callStack().size();
        runner.clearForReload();
        if (stateAfterThrow != ExecState::Error || depthAfterThrow <= 0
            || framesAfterThrow <= 0 || table.depth() != 0
            || !runner.callStack().isEmpty()) {
            qCritical() << "clearForReload must drain call and loop state"
                        << "state" << int(stateAfterThrow)
                        << "depthAfterThrow" << depthAfterThrow
                        << "framesAfterThrow" << framesAfterThrow
                        << "depthAfterReload" << table.depth()
                        << "framesAfterReload" << runner.callStack().size();
            ++failures;
        } else {
            qInfo() << "PASS clearForReload drains call and loop state";
        }
    }
    // CALLF：调用式中関数；对齐 C# CALLF_Instruction（mToken.GetValue(exm)），
    // **返回值被丢弃**，不写 RESULT —— 此前把返回值写进 RESULT / LOCALS:0，
    // LOCALS:0 会覆盖调用者的局部槽（eraTW 的 TEMP_RE_STR 因此恒返回空串）。
    // 这里用副作用验证函数确实被调用。
    run("CALLF 调用式中関数（返回值丢弃，副作用生效）", {
        "CALLF DOUBLE(21)",
        "CHECK = CHECK:1",
        "RETURN",
        "@DOUBLE(N)",
        "#FUNCTION",
        "CHECK:1 = N * 2",
        "RETURNF N * 2"}, 42);
    run("CALLFORMF 格式化函数名（返回值丢弃，副作用生效）", {
        "A = 7",
        "CALLFORMF TRIPLE_{A}(A)",
        "CHECK = CHECK:1",
        "RETURN",
        "@TRIPLE_7(N)",
        "#FUNCTION",
        "CHECK:1 = N * 3",
        "RETURNF N * 3"}, 21);
    run("CALLF quoted and nested comma arguments", {
        "CALLF TAKE_TEXT, \"a,b\"",
        "CALLF TAKE_PAIR(\"x,y\", 7)",
        "RETURN",
        "@TAKE_TEXT(ARGS)",
        "#FUNCTIONS",
        "CHECK = STRLENS(ARGS)",
        "RETURNF ARGS",
        "@TAKE_PAIR(ARGS, ARG)",
        "#FUNCTIONS",
        "CHECK += STRLENS(ARGS) * 10 + ARG",
        "RETURNF TOSTR(ARG)"}, 40);
    run("CALLF dynamic variable argument", {
        "LOCALS '= \"dynamic\"",
        "CALLF TAKE_TEXT, LOCALS",
        "RETURN",
        "@TAKE_TEXT(ARGS)",
        "#FUNCTIONS",
        "CHECK = STRLENS(ARGS)",
        "RETURNF ARGS"}, 7);
    // C# Process.ScriptProc.cs:746-835 evaluates a quoted FORM before binding
    // CALL arguments.  This is the same boundary used by FL3.8 CC_PRINT(TEXT):
    // copying source.raw here preserves @"...%NAME%..." and loses the actor name.
    run("CALL FORM argument is evaluated before user-function binding", {
        "NAME '= \"艾露\"",
        "CALL TAKE_FORM, @\"<%NAME%の攻撃>\"",
        "RETURN",
        "@TAKE_FORM(ARGS)",
        "#FUNCTIONS",
        "IF ARGS == \"<艾露の攻撃>\"",
        "CHECK = 1",
        "ENDIF",
        "RETURN"}, 1);
    // 逗号形式 CALL 的前导省略实参：`CALL F, , 7` 是「第 1 实参省略、第 2 实参 = 7」，
    // 不能把首个逗号之后的空位吃掉导致实参整体左移（对齐 C# ReduceArguments 的 null 占位）。
    run("CALL 逗号形式 前导省略实参不左移", {
        "CALL F, , 7",
        "CHECK = RESULT",
        "RETURN",
        "@F(FIX_A, FIX_B)", "#DIM FIX_A", "#DIM FIX_B", "FIX_A = 100", "RETURN FIX_B"}, 7);
    run("CALL 逗号形式 两个前导省略实参", {
        "CALL F, , , 7",
        "CHECK = RESULT",
        "RETURN",
        "@F(FIX_A, FIX_B, FIX_C)", "#DIM FIX_A", "#DIM FIX_B", "#DIM FIX_C", "FIX_A = 1", "FIX_B = 2", "RETURN FIX_C"}, 7);
    // VARI / VARS：EM（emuera.net）的**语句位置私有变量声明**
    //（FL3.8 的 setting.json 把 UseScopedVariableInstruction 设为 true）。
    // 声明直接挂到函数私有表，初值在运行期写到元素 0。
    // C# IdentifierDictionary.cs:483-499: the current function's private token
    // wins over the system token for every spelling and every access path.
    run("C9 VARI A SET and AST share private storage", {
        "CALL F", "CHECK = RESULT + A:0", "RETURN",
        "@F", "VARI A, 3", "A:0 = 42", "SET A:0, 7", "RETURN A:0"}, 7);
    run("C9 VARI A ARRAYSHIFT reads the private array", {
        "CALL F", "CHECK = RESULT + A:2", "RETURN",
        "@F", "VARI A, 3", "A:0 = 42", "ARRAYSHIFT A, 2", "RETURN A:2"}, 42);
    run("C9 VARI A VARSIZE agrees with SET and AST", {
        "CALL F", "CHECK = RESULT + A:0", "RETURN",
        "@F", "VARI A, 3", "SET A:0, 7",
        "RETURN VARSIZE(\"A\") * 100 + A:0"}, 307);
    run("C9 VARI A inside/outside VARSIZE shapes", {
        "CALL F", "CHECK = RESULT * 10000 + VARSIZE(\"A\")", "RETURN",
        "@F", "VARI A, 3", "RETURN VARSIZE(\"A\")"}, 31000);
    run("C9 VARI A ARRAYSORT uses the private array", {
        "CALL F", "CHECK = RESULT + A:0", "RETURN",
        "@F", "VARI A, 3", "A:0 = 9", "A:1 = 2", "A:2 = 5",
        "ARRAYSORT A", "RETURN A:0 * 100 + A:1 * 10 + A:2"}, 259);
    run("C9 VARI A increment uses the same private target", {
        "CALL F", "CHECK = RESULT + A:0", "RETURN",
        "@F", "VARI A, 3", "SET A:0, 7", "A:0++", "RETURN A:0"}, 8);
    run("C9 VARI A decrement uses the same private target", {
        "CALL F", "CHECK = RESULT + A:0", "RETURN",
        "@F", "VARI A, 3", "SET A:0, 7", "A:0--", "RETURN A:0"}, 6);
    run("C9 VARI A VARSET fills only private elements", {
        "CALL F", "CHECK = RESULT + A:0", "RETURN",
        "@F", "VARI A, 3", "VARSET A, 7", "RETURN A:2"}, 7);
    run("C9 VARS A string elements shadow system integers", {
        "CALL F", "CHECK = RESULT + A:0", "RETURN",
        "@F", "VARS A, 3", "A:0 = hello", "ARRAYSHIFT A, 1", "RETURN STRLENS(A:1)"}, 5);
    run("C9 VARI B does not write the outer system slot", {
        "CALL F", "CHECK = B:0", "RETURN",
        "@F", "VARI B", "B:0 = 5", "RETURN"}, 0);
    run("C9 DIM A collision keeps system A writable", {
        "CALL F", "CHECK = RESULT", "CHECK += A:0", "RETURN",
        "@F", "#DIM A, 3", "SET A:0, 6", "A:0++", "RETURN A:0"}, 14);
    run("C9 VARI DAY private AST and outer system slot", {
        "CALL F", "CHECK = RESULT", "CHECK += DAY", "RETURN",
        "@F", "VARI DAY", "DAY = 99", "RETURN DAY"}, 99);
    run("VARI I 遮蔽系统名 I（函数内）", {
        "CALL F", "CHECK = RESULT", "RETURN",
        "@F", "VARI I", "I = 5", "RETURN I"}, 5);
    run("VARI J 遮蔽系统名 J（函数内）", {
        "CALL F", "CHECK = RESULT", "RETURN",
        "@F", "VARI J", "J = 6", "RETURN J"}, 6);
    run("VARI I 不泄漏到别的函数", {
        "CALL F", "CHECK = I", "RETURN",
        "@F", "VARI I", "I = 5", "RETURN"}, 0);
    run("VARS I 同名字符串私有", {
        "CALL F", "CHECK = RESULT", "RETURN",
        "@F", "VARS I = \"abc\"", "RETURN STRLENS(I)"}, 3);
    run("VARI 同名重复声明不死", {
        "CALL F", "CHECK = RESULT", "RETURN",
        "@F", "VARI FIX_D", "VARI FIX_D", "FIX_D = 2", "RETURN FIX_D"}, 2);
    run("VARS 声明并写初值（标量）", {
        "VARS TITLE = \"hello\"",
        "CHECK = STRLENS(TITLE)",
        "RETURN"}, 5);
    run("VARS marked code and VARI FORM initializer preserve literal text", {
        ";!; VARS FIX_TEXT = \"%FIX_LITERAL%\"",
        "VARI FIX_LENGTH = STRLENS(@\"%FIX_TEXT%\")",
        "CHECK = FIX_LENGTH",
        "RETURN"}, 13);
    run("VARI 声明并写初值（标量）", {
        "VARI USER_COUNT = 7",
        "CHECK = USER_COUNT",
        "RETURN"}, 7);
    run("VARI 无初值 -> 0，声明本身生效", {
        "VARI FIX_X",
        "CHECK = FIX_X + 1",
        "RETURN"}, 1);
    run("VARI 数组形式（不赋初值）", {
        "VARI BUF, 3",
        "BUF:1 = 9",
        "CHECK = BUF:1 * 10 + BUF:0 + BUF:2",
        "RETURN"}, 90);
    run("VARS 在别的函数内声明（CALL 进入后声明生效）", {
        "CALL F",
        "CHECK = RESULT",
        "RETURN",
        "@F", "VARS FIX_T = \"xyz\"", "RETURN STRLENS(FIX_T)"}, 3);
    // `=` 的字符串赋值取**原始文本**（引号算在内），而 VARS 的初值取引号**之间**
    // 的内容 —— 两者不同，正是 C# VARS_Instruction 的语义（不走 FORM 解析）。
    run("VARS 初值去引号，而 = 保留原始文本", {
        "VARS FIX_A = \"abc\"",
        "VARS FIX_B",
        "FIX_B = \"abc\"",
        "CHECK = STRLENS(FIX_A) * 10 + STRLENS(FIX_B)",
        "RETURN"}, 35);
    // 动态私有变量：C# 的 VARI/VARS 是 Static=false，每次进入函数由 ScopeIn
    // 重建（FL3.8 窗口绘制靠这一点把 TEXT/HTML 清零）。若换算成普通 #DIM，
    // 第二次调用会读到上一次调用留下的值。
    run("VARI/VARS 每次调用重新初始化", {
        "CALL F",
        "CALL F",
        "CHECK = RESULT",
        "RETURN",
        "@F", "VARI FIX_N", "VARS FIX_T", "CHECK = FIX_N + STRLENS(FIX_T)", "FIX_N = 5", "FIX_T = \"x\"",
        "RETURN CHECK"}, 0);
    run("CASE mixed forms", {"SELECTCASE 5", "CASE 1, 4 TO 6, IS > 10", "CHECK = 1", "CASEELSE", "CHECK = 999", "ENDSELECT"}, 1);
    run("CASE reversed range", {"SELECTCASE 5", "CASE 6 TO 4", "CHECK = 999", "CASEELSE", "CHECK = 1", "ENDSELECT"}, 1);
    run("string selector compares integer CASE as text", {
        "SELECTCASE \"4294967297\"", "CASE 4294967297", "CHECK = 1", "CASEELSE", "CHECK = 2", "ENDSELECT"}, 1);
    run("integer compound assignment evaluates RHS before indexed LHS", {
        "LOCAL:0 = 0", "LOCAL:3 = 10", "LOCAL:4 = 20",
        "LOCAL:(3 + LOCAL:0++) += (LOCAL:0++ + 5)", "CHECK = LOCAL:4 * 100 + LOCAL:3 * 10 + LOCAL:0"}, 2602);
    run("integer compound assignment saturates overflow", {
        "LOCAL = __INT_MAX__", "LOCAL += 1", "CHECK = LOCAL == __INT_MAX__"}, 1);
    run("REND increments the live COUNT after a body write", {
        "REPEAT 4", "CHECK += 1", "COUNT += 1", "REND", "CHECK = CHECK * 10 + COUNT"}, 24);
    run("nested REPEAT and CONTINUE use the live COUNT", {
        "REPEAT 3", "CHECK += 1", "REPEAT 2", "CONTINUE", "REND", "REND",
        "CHECK = CHECK * 10 + COUNT"}, 13);
    run("REPEAT BREAK increments the live COUNT", {
        "REPEAT 10", "COUNT = 7", "BREAK", "REND", "CHECK = COUNT"}, 8);
    run("REPEAT resolves a private COUNT in the active scope", {
        "COUNT = 41", "CALL BODY", "CHECK = RESULT * 100 + COUNT", "RETURN",
        "@BODY", "VARI COUNT", "REPEAT 3", "COUNT += 1", "REND", "RETURN COUNT"}, 441);
    run("string concat evaluates nested dynamic operands in order", {
        "LOCAL = 0", "LOCALS:0 '= \"[\" + (TOSTR(LOCAL++) + \"猫\") + TOSTR(LOCAL++) + \"]\"",
        "IF LOCALS:0 == \"[0猫1]\"", "CHECK = LOCAL", "ENDIF"}, 2);
    run("CASE string relation", {"SELECTCASE \"abc\"", "CASE IS > \"zzz\"", "CHECK = 999", "CASE IS < \"def\"", "CHECK = 1", "ENDSELECT"}, 1);
    run("CASE quoted TO", {"SELECTCASE \"A TO B\"", "CASE \"X TO Y\"", "CHECK = 999", "CASE \"A TO B\"", "CHECK = 1", "ENDSELECT"}, 1);
    run("CASE string range", {"SELECTCASE \"m\"", "CASE \"a\" TO \"c\"", "CHECK = 999", "CASE \"j\" TO \"z\"", "CHECK = 1", "ENDSELECT"}, 1);
    run("bound IF/ELSEIF preserves string index side effects and short circuit", {
        "LOCALS:0 '= \"字😀\"", "LOCAL = 0",
        "IF LOCALS:(LOCAL++) == \"miss\" && LOCAL++", "CHECK = 999",
        "ELSEIF LOCALS:0 == \"字😀\" || LOCAL++", "CHECK = LOCAL", "ENDIF"}, 1);
    run("literal and dynamic regex patterns preserve replacement and counts", {
        "LOCALS:0 '= \"猫犬猫\"", "LOCALS:1 '= \"犬\"",
        "LOCALS:2 '= REPLACE(LOCALS:0, \"猫\", \"羊\")",
        "IF LOCALS:2 == \"羊犬羊\"",
        "CHECK = STRCOUNT(LOCALS:0, \"[猫]\") * 10 + STRCOUNT(LOCALS:0, LOCALS:1)", "ENDIF"}, 21);
    run("bare RETURN clears RESULT", {"CALL FIRST", "CALL SECOND", "CHECK = RESULT", "RETURN", "@FIRST", "RETURN 9", "@SECOND", "RETURN"}, 0);
    // C# ordinary CALL natural return writes RESULT = 0; only method frames
    // preserve the caller's RESULT while returning their typed default value.
    run("ordinary CALL implicit RETURN clears RESULT", {
        "RESULT = 9", "RESULT:1 = 77", "CALL SUB", "CHECK = RESULT * 100 + RESULT:1", "RETURN",
        "@SUB", "RESULT = 1"
    }, 77);
    run("ordinary CALL implicit RETURN clears menu branch value", {
        "CALL INPUT_LIKE", "IF RESULT == 1", "CHECK = 999", "ENDIF", "CHECK += 1", "RETURN",
        "@INPUT_LIKE", "RESULT = 1"
    }, 1);
    run("#FUNCTION implicit RETURN preserves RESULT", {
        "RESULT = 9", "CALLF METHOD", "CHECK = RESULT", "RETURN",
        "@METHOD", "#FUNCTION"
    }, 9);
    run("SIF skips next logical instruction", {"SIF 0", "", "; comment", "CHECK = 999", "CHECK += 1"}, 1);
    run("branch ending at function boundary", {"IF 0", "CHECK = 999", "ENDIF", "@SECOND", "CHECK = 777"}, 0);
    run("CALL return at function boundary", {"CALL SUB", "@OTHER", "CHECK = 999", "RETURN", "@SUB", "CHECK = 1", "RETURN"}, 1);
    run("nested SELECT", {"SELECTCASE 1", "CASE 1", "SELECTCASE 2", "CASE 2", "CHECK = 1", "CASEELSE", "CHECK = 999", "ENDSELECT", "CASEELSE", "CHECK = 999", "ENDSELECT"}, 1);
    run("callee cannot break caller loop", {"FOR A, 0, 3", "CALL SUB", "CHECK += 1", "NEXT", "RETURN", "@SUB", "BREAK", "RETURN"}, 3);
    run("method loop shares step budget", {"CHECK = SPIN()", "RETURN", "@SPIN", "#FUNCTION", "WHILE 1", "WEND", "RETURNF 0"}, 0, ExecState::Error);
    run("RETURN list", {"CALL SUB", "CHECK = RESULT:0 + RESULT:1 + RESULT:2", "RETURN", "@SUB", "RETURN 1, 2, 4"}, 7);
    run("method RETURNF preserves RESULT", {"RESULT = 9", "CHECK = VALUE()", "CHECK += RESULT", "RETURN", "@VALUE", "#FUNCTION", "RETURNF 2"}, 11);
    run("restart clears unfinished loops", {"CHECK = 0", "WHILE 1", "CHECK += 1", "RETURN", "WEND"}, 1, ExecState::Halt, true);
    std::fprintf(stderr, "control_flow failures=%d\n", failures);
    return failures ? 1 : 0;
}
} // namespace

// ===========================================================================
// 原 test_position_state.cpp
// ===========================================================================
namespace position_state {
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
// test_position_state.cpp
//
// 验收物：位置区（执行位置 + 调用栈）可以**脱离 ExecutionEngine / 解析器**验证。
//
// 1) 前半部分直接驱动 position:: 的自由函数：手搓两个 ScriptData（含
//    LogicalLine.ownerFunction）+ 一张标签索引，拼 ScriptView。
//    不经过 QObject、不经过装载流水线 —— 调用栈/返回地址语义因此可以逐条钉死。
// 2) 后半部分用真的 EraParseTable 验**信号顺序**（Effects 只回答「发哪个」，
//    顺序在 emitEffects 里写死）：callLabel / returnFromCall / jumpToLabel 按
//    规范顺序，clear() 按旧实现的反序（positionChanged 先、callStackChanged 后）。
// ---------------------------------------------------------------------------



static int g_failures = 0;

static void check(bool cond, const QString& what) {
    if (cond) qDebug().noquote() << "  [ok ]" << what;
    else { qDebug().noquote() << "  [FAIL]" << what; ++g_failures; }
}

static void checkInt(int actual, int expected, const QString& what) {
    check(actual == expected, QStringLiteral("%1 (got %2, want %3)")
                                   .arg(what).arg(actual).arg(expected));
}

static void checkStr(const QString& actual, const QString& expected, const QString& what) {
    check(actual == expected, QStringLiteral("%1 (got \"%2\", want \"%3\")")
                                  .arg(what, actual.isEmpty() ? QStringLiteral("<empty>") : actual,
                                       expected.isEmpty() ? QStringLiteral("<empty>") : expected));
}

// Effects 契约的第 10 条：**除期望位之外的位全为 false**。
// 每次操作都用它收尾 —— 多亮一位就是多发一个信号。
static void only(const PositionEffects& fx, bool callStack, bool memorySpace, bool position,
                 bool jump, const QString& what) {
    const bool ok = fx.callStackChanged == callStack && fx.memorySpaceChanged == memorySpace
                    && fx.positionChanged == position && fx.jumpRequested == jump;
    check(ok, QStringLiteral("%1 -> Effects{call:%2 space:%3 pos:%4 jump:%5}")
                  .arg(what)
                  .arg(fx.callStackChanged).arg(fx.memorySpaceChanged)
                  .arg(fx.positionChanged).arg(fx.jumpRequested));
}

// ---------------------------------------------------------------------------
// 夹具：两个脚本 + 一张全局标签索引
//
// A.ERB
//   0  @MAIN            owner=MAIN
//   1  PRINT            owner=MAIN        <- 作用域测试：与 2 同函数
//   2  CALL             owner=MAIN        <- 调用点（返回地址 = 3）
//   3  $PRINT_TITLE     owner=MAIN        <- **$ 标签**：不可被 CALL
//   4  RETURN           owner=MAIN
//   5  @SUB             owner=SUB
//   6  PRINT            owner=SUB
//   7  RETURN           owner=SUB
//
// B.ERB
//   0  @REMOTE          owner=REMOTE
//   1  PRINT            owner=REMOTE
//   2  RETURN           owner=REMOTE
//   3  @PRINT_TITLE     owner=PRINT_TITLE  <- 与 A 的 $PRINT_TITLE 同名（eraMegaten 形态）
//   4  PRINT            owner=PRINT_TITLE
//   5  @MAIN            owner=MAIN          <- 同名标签的第二份声明（"口上"式重复）
//   6  RETURN           owner=MAIN
//   7  @REMOTE_2        owner=REMOTE_2
//   8  RETURN           owner=REMOTE_2
// ---------------------------------------------------------------------------
// 段身份必须由**同一个**构造点给出（eravar::segmentKeyText = (脚本名, 段起点行)）：
// 装载期 loadScript 会按 (脚本名, @ 标签行号) 重算并自检，夹具若自己编一个
// 名字（旧版用 owner 函数名），每一行都会被记成「段身份两侧不一致」刷进 stderr。
static LogicalLine instr(const QString& script, int segmentStart, const QString& name,
                         const QString& owner) {
    LogicalLine ll;
    ll.kind = LineKind::Instruction;
    ll.functionName = name;
    ll.ownerFunction = owner;
    ll.scopeKey = eravar::segmentKeyText(script, segmentStart);
    ll.scopeId = eravar::internName(ll.scopeKey);
    return ll;
}

static LogicalLine funcLabel(const QString& label, const QString& script, int segmentStart) {
    LogicalLine ll;
    ll.kind = LineKind::FunctionLabel;
    ll.labelName = label;
    ll.ownerFunction = label;
    ll.scopeKey = eravar::segmentKeyText(script, segmentStart);
    ll.scopeId = eravar::internName(ll.scopeKey);
    return ll;
}

static LogicalLine gotoLabel(const QString& label, const QString& script, int segmentStart,
                             const QString& owner) {
    LogicalLine ll;
    ll.kind = LineKind::GotoLabel;
    ll.labelName = label;
    ll.ownerFunction = owner;
    ll.scopeKey = eravar::segmentKeyText(script, segmentStart);
    ll.scopeId = eravar::internName(ll.scopeKey);
    return ll;
}

static ScriptData makeScriptA() {
    const QString script = QStringLiteral("A.ERB");
    ScriptData d;
    d.lines = {funcLabel("MAIN", script, 0), instr(script, 0, "PRINT", "MAIN"),
               instr(script, 0, "CALL", "MAIN"),
               gotoLabel("PRINT_TITLE", script, 0, "MAIN"),
               instr(script, 0, "RETURN", "MAIN"),
               funcLabel("SUB", script, 5), instr(script, 5, "PRINT", "SUB"),
               instr(script, 5, "RETURN", "SUB")};
    return d;
}

static ScriptData makeScriptB() {
    const QString script = QStringLiteral("B.ERB");
    ScriptData d;
    d.lines = {funcLabel("REMOTE", script, 0), instr(script, 0, "PRINT", "REMOTE"),
               instr(script, 0, "RETURN", "REMOTE"),
               funcLabel("PRINT_TITLE", script, 3), instr(script, 3, "PRINT", "PRINT_TITLE"),
               funcLabel("MAIN", script, 5), instr(script, 5, "RETURN", "MAIN"),
               funcLabel("REMOTE_2", script, 7), instr(script, 7, "RETURN", "REMOTE_2")};
    return d;
}

struct Fixture {
    QHash<QString, ScriptData> scripts;
    QHash<QString, QList<LabelRef>> labels;

    Fixture() {
        scripts.insert(QStringLiteral("A.ERB"), makeScriptA());
        scripts.insert(QStringLiteral("B.ERB"), makeScriptB());
        // 手工夹具的索引只放 @条目（A 的 $PRINT_TITLE 故意不入索引，
        // 用来验证 CALL 不会落到 $ 标签）；按 (脚本名, 行号) 排序固化 ——
        // 与 markLoadComplete 之后的形状一致。
        labels[QStringLiteral("MAIN")] =
            {LabelRef{QStringLiteral("A.ERB"), 0}, LabelRef{QStringLiteral("B.ERB"), 5}};
        labels[QStringLiteral("SUB")] = {LabelRef{QStringLiteral("A.ERB"), 5}};
        labels[QStringLiteral("REMOTE")] = {LabelRef{QStringLiteral("B.ERB"), 0}};
        labels[QStringLiteral("PRINT_TITLE")] = {LabelRef{QStringLiteral("B.ERB"), 3}};
        labels[QStringLiteral("REMOTE_2")] = {LabelRef{QStringLiteral("B.ERB"), 7}};
    }

    ScriptView view() const {
        ScriptView v;
        v.scripts = &scripts;
        v.labelIndex = &labels;
        return v;
    }
};

// 把状态设到 A.ERB:line（不带 jumped 语义），返回清空后的 fx 由调用方自取。
static void seed(PositionState& s, const ScriptView& view, const QString& script, int line) {
    PositionEffects fx;
    position::setPosition(s, view, script, line, /*jumped=*/true, fx);
}

int run_position_state(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    Fixture f;
    const ScriptView view = f.view();

    // -----------------------------------------------------------------------
    qDebug() << "\n1) setPosition";
    {
        PositionState s;
        PositionEffects fx;
        position::setPosition(s, view, "A.ERB", 2, /*jumped=*/false, fx);
        checkStr(s.script, "A.ERB", "script set");
        checkInt(s.line, 2, "line set");
        check(!s.jumped, "jumped passthrough = false");
        only(fx, false, true, true, false, "empty -> A.ERB 切空间");

        fx = {};
        position::setPosition(s, view, "A.ERB", 5, /*jumped=*/true, fx);
        only(fx, false, false, true, false, "同脚本不亮 memorySpaceChanged");
        check(s.jumped, "jumped passthrough = true");
        checkInt(s.line, 5, "line updated");

        fx = {};
        position::setPosition(s, view, "A.ERB", 5, /*jumped=*/true, fx);
        only(fx, false, false, true, false, "同行 + forceEmit 仍亮 positionChanged");

        fx = {};
        position::setPosition(s, view, "B.ERB", 1, /*jumped=*/false, fx);
        only(fx, false, true, true, false, "换脚本亮 memorySpaceChanged");
        checkStr(s.script, "B.ERB", "script switched");

        fx = {};
        position::setPosition(s, view, QString(), 4, /*jumped=*/false, fx);
        checkStr(s.script, "B.ERB", "空脚本名不切空间");
        only(fx, false, false, true, false, "空脚本名 -> 只定位");
    }

    // -----------------------------------------------------------------------
    qDebug() << "\n2) advance / setLineInternal 的 early-return";
    {
        PositionState s;
        seed(s, view, "A.ERB", 2);
        PositionEffects fx;
        position::advance(s, fx);
        checkInt(s.line, 3, "PC + 1");
        check(!s.jumped, "advance 清 jumped");
        only(fx, false, false, true, false, "advance 只亮 positionChanged");

        fx = {};
        position::setLineInternal(s, 3, /*forceEmit=*/false, fx);
        checkInt(s.line, 3, "line 未变");
        only(fx, false, false, false, false, "line 未变 + 不强制 -> 什么都不亮");

        fx = {};
        position::setLineInternal(s, -7, /*forceEmit=*/false, fx);
        checkInt(s.line, 0, "负数钳到 0");
        only(fx, false, false, true, false, "钳位后位置变化");
    }

    // -----------------------------------------------------------------------
    qDebug() << "\n3) jumpToLine";
    {
        PositionState s;
        seed(s, view, "A.ERB", 2);
        PositionEffects fx;
        check(!position::jumpToLine(s, view, 8, fx), "越界（== 行数）返回 false");
        checkInt(s.line, 2, "越界：PC 不变");
        check(s.jumped, "越界：jumped 不变（seed 的 true）");
        only(fx, false, false, false, false, "越界：不亮位");

        check(!position::jumpToLine(s, view, -1, fx), "负行号返回 false");
        only(fx, false, false, false, false, "负行号：不亮位");

        check(position::jumpToLine(s, view, 6, fx), "合法行号返回 true");
        checkInt(s.line, 6, "PC = 6");
        check(s.jumped, "jumped = true");
        only(fx, false, false, true, false, "只亮 positionChanged");

        PositionState unknown;   // 脚本不存在 -> 行数 0 -> 任意行号都「合法」
        PositionEffects fx2;
        check(position::jumpToLine(unknown, view, 999, fx2), "无脚本时行数为 0（不判越界）");
        only(fx2, false, false, true, false, "无脚本跳转只亮 positionChanged");
    }

    // -----------------------------------------------------------------------
    qDebug() << "\n4) callLabel（返回地址 / 跨脚本）";
    {
        PositionState s;
        seed(s, view, "A.ERB", 2);
        PositionEffects fx;
        check(position::callLabel(s, view, "SUB", /*advanceWasCalled=*/false, fx),
              "callLabel(SUB) 成功");
        checkInt(s.callStack.size(), 1, "压了一帧（栈深 = callStack.size()）");
        const Frame fr = s.callStack.last();
        checkStr(fr.script, "A.ERB", "帧里的返回脚本");
        checkInt(fr.returnLine, 3, "返回地址 = 当前行 + 1");
        checkStr(fr.callLabel, "SUB", "帧里的 callLabel");
        checkInt(fr.entryLine, 5, "帧里的 entryLine");
        check(!fr.isJump, "CALL 帧不是 jump");
        checkInt(s.line, 5, "PC = 函数入口");
        only(fx, true, false, true, false, "同脚本 CALL：callStack + position");

        PositionState s2;
        seed(s2, view, "A.ERB", 2);
        PositionEffects fx2;
        check(position::callLabel(s2, view, "SUB", /*advanceWasCalled=*/true, fx2),
              "advanceWasCalled=true 成功");
        checkInt(s2.callStack.last().returnLine, 2, "advanceWasCalled -> 返回地址 = 当前行");

        PositionState s3;
        seed(s3, view, "A.ERB", 2);
        PositionEffects fx3;
        check(position::callLabel(s3, view, "REMOTE", false, fx3), "跨脚本 CALL 成功");
        checkStr(s3.script, "B.ERB", "内存空间切到 B");
        checkStr(s3.callStack.last().script, "A.ERB", "返回脚本仍是 A");
        only(fx3, true, true, true, false, "跨脚本 CALL：callStack + space + position");

        PositionState s4;
        PositionEffects fx4;
        check(!position::callLabel(s4, view, "NO_SUCH_LABEL", false, fx4), "未知标签返回 false");
        checkInt(s4.callStack.size(), 0, "未知标签不压帧");
        only(fx4, false, false, false, false, "未知标签不亮位");
    }

    // -----------------------------------------------------------------------
    qDebug() << "\n5) 全局函数择一 + $ 标签不可调用";
    {
        // A.ERB:3 是 $PRINT_TITLE（kind != FunctionLabel，所以 CALL 不能落到它）。
        check(f.scripts["A.ERB"].lines.at(3).kind == LineKind::GotoLabel,
              "夹具：A.ERB:3 是 GotoLabel");

        PositionState s;
        seed(s, view, "A.ERB", 2);
        QString target;
        int line = -1;
        check(position::resolveCallableLabel(s, view, "print_title", target, line),
              "$标签不回退成「找不到」，而是落到全局索引");
        checkStr(target, "B.ERB", "$PRINT_TITLE -> 全局索引里的 @PRINT_TITLE 所在脚本");
        checkInt(line, 3, "$PRINT_TITLE -> @PRINT_TITLE 的行号");

        // B 里也有 @MAIN(5)，但全局获胜声明始终是 A.ERB:0。
        PositionState sb;
        seed(sb, view, "B.ERB", 1);
        check(position::resolveCallableLabel(sb, view, "MAIN", target, line), "B 里解析 MAIN");
        checkStr(target, "A.ERB", "当前脚本不覆盖全局索引的第一份");
        checkInt(line, 0, "全局获胜的 @MAIN");

        PositionState sa;
        seed(sa, view, "A.ERB", 2);
        check(position::resolveCallableLabel(sa, view, "MAIN", target, line), "A 里解析 MAIN");
        checkStr(target, "A.ERB", "A 里解析到 A 的 @MAIN");
        checkInt(line, 0, "A 的 @MAIN 在 0");
    }

    // -----------------------------------------------------------------------
    qDebug() << "\n6) jumpLabel（空栈退化 / 非空栈压 isJump 帧）";
    {
        PositionState s;
        seed(s, view, "A.ERB", 2);
        PositionEffects fx;
        check(position::jumpLabel(s, view, "REMOTE", fx), "空栈 jumpLabel 成功");
        checkInt(s.callStack.size(), 0, "空栈：不压帧（只解析 @函数）");
        checkStr(s.script, "B.ERB", "空栈：切到目标脚本");
        checkInt(s.line, 0, "空栈：定位到目标行");
        only(fx, false, true, true, true, "空栈：space + position + jumpRequested");

        PositionState s2;
        seed(s2, view, "A.ERB", 2);
        PositionEffects fx2;
        check(position::callLabel(s2, view, "REMOTE", false, fx2), "先 CALL 到 B（帧 = A.ERB:3）");
        checkInt(s2.line, 0, "现在在 B.ERB:0");
        fx2 = {};
        check(position::jumpLabel(s2, view, "REMOTE_2", fx2), "非空栈 jumpLabel 成功");
        checkInt(s2.callStack.size(), 2, "非空栈：压一帧");
        const Frame jf = s2.callStack.last();
        check(jf.isJump, "新帧 isJump = true");
        checkStr(jf.script, "A.ERB", "新帧 returnScript 继承当前帧（不是当前内存空间 B）");
        checkInt(jf.returnLine, 3, "新帧 returnLine 继承当前帧");
        checkStr(jf.callLabel, "REMOTE_2", "新帧 callLabel = 目标标签");
        checkInt(jf.entryLine, 7, "新帧 entryLine = 目标行");
        checkInt(s2.line, 7, "PC = 目标行");
        only(fx2, true, false, true, false, "非空栈：callStack + position（不亮 jumpRequested）");

        PositionState s3;
        seed(s3, view, "A.ERB", 2);
        PositionEffects fx3;
        check(!position::jumpLabel(s3, view, "NO_SUCH_LABEL", fx3), "空栈 + 未知标签 -> false");
        only(fx3, false, false, false, false, "失败不亮位");

        // 顶层 JUMP 与有帧 JUMP 必须用同一份全局 @目标。
        PositionState top;
        seed(top, view, "B.ERB", 1);
        PositionEffects topFx;
        check(position::jumpLabel(top, view, "MAIN", topFx), "顶层 JUMP 同名函数成功");
        checkStr(top.script, "A.ERB", "顶层 JUMP 不优先当前文件的同名 @MAIN");
        checkInt(top.line, 0, "顶层 JUMP 选择全局获胜声明");
        check(top.callStack.isEmpty(), "顶层 JUMP 不产生返回帧");

        Fixture dollar;
        dollar.labels[QStringLiteral("PRINT_TITLE")].prepend(
            LabelRef{QStringLiteral("A.ERB"), 3, 0, false});
        dollar.labels[QStringLiteral("ONLY_DOLLAR")] = {
            LabelRef{QStringLiteral("A.ERB"), 3, 0, false}};
        const ScriptView dollarView = dollar.view();
        PositionState ds;
        seed(ds, dollarView, "A.ERB", 2);
        PositionEffects dollarFx;
        check(!position::jumpLabel(ds, dollarView, "ONLY_DOLLAR", dollarFx),
              "顶层 JUMP 拒绝只有 $标签的目标");
        checkInt(ds.line, 2, "JUMP 到 $失败后位置不变");
        only(dollarFx, false, false, false, false, "JUMP 到 $失败不亮位");
        check(position::jumpLabel(ds, dollarView, "PRINT_TITLE", dollarFx),
              "顶层 JUMP 跳过同名 $标签");
        checkStr(ds.script, "B.ERB", "顶层 JUMP 命中跨文件 @PRINT_TITLE");
        checkInt(ds.line, 3, "顶层 JUMP 命中 @函数入口");
    }

    // -----------------------------------------------------------------------
    qDebug() << "\n7) returnFromCall";
    {
        PositionState s;
        seed(s, view, "A.ERB", 2);
        PositionEffects fx;
        position::callLabel(s, view, "REMOTE", false, fx);
        fx = {};
        check(position::returnFromCall(s, view, fx), "返回成功");
        checkStr(s.script, "A.ERB", "回到帧里的脚本");
        checkInt(s.line, 3, "回到帧里的返回地址");
        check(!s.jumped, "RETURN 后 jumped = false");
        checkInt(s.callStack.size(), 0, "弹空（栈深 = callStack.size()）");
        only(fx, true, true, true, false, "弹帧 + 切空间 + 定位");

        PositionState s2;
        seed(s2, view, "A.ERB", 2);
        PositionEffects fx2;
        check(!position::returnFromCall(s2, view, fx2), "空栈返回 false");
        checkInt(s2.line, 2, "空栈：PC 不变");
        checkStr(s2.script, "A.ERB", "空栈：脚本不变");
        only(fx2, false, false, false, false, "空栈不亮位");
    }

    // -----------------------------------------------------------------------
    qDebug() << "\n8) callLabelAt";
    {
        PositionState s;
        seed(s, view, "A.ERB", 2);
        PositionEffects fx;
        check(position::callLabelAt(s, view, "B.ERB", 3, "C.ERB", 77, fx), "显式返回地址调用成功");
        const Frame fr = s.callStack.last();
        checkStr(fr.script, "C.ERB", "返回脚本 = 显式参数");
        checkInt(fr.returnLine, 77, "返回地址 = 显式参数");
        checkStr(fr.callLabel, "PRINT_TITLE", "callLabel 取自目标行的 labelName");
        checkInt(fr.entryLine, 3, "entryLine = 目标行");
        check(!fr.returnsToSystem, "普通显式调用保留脚本续点");
        checkStr(s.script, "B.ERB", "切到目标脚本");
        checkInt(s.line, 3, "PC = 目标行");
        only(fx, true, true, true, false, "callStack + space + position");

        PositionState s2;
        seed(s2, view, "A.ERB", 2);
        PositionEffects fx2;
        check(!position::callLabelAt(s2, view, "B.ERB", 99, "C.ERB", 77, fx2), "越界行返回 false");
        checkInt(s2.callStack.size(), 0, "越界：不压帧");
        checkInt(s2.line, 2, "越界：PC 不变");
        checkStr(s2.script, "A.ERB", "越界：脚本不变");
        only(fx2, false, false, false, false, "越界不亮位");

        PositionEffects fx3;
        check(!position::callLabelAt(s2, view, "NO.ERB", 0, "C.ERB", 77, fx3), "未知脚本返回 false");
        only(fx3, false, false, false, false, "未知脚本不亮位");

        PositionEffects systemFx;
        check(position::callLabelAt(s2, view, "B.ERB", 3, "B.ERB", 9, systemFx, true),
              "系统入口调用成功");
        check(s2.callStack.last().returnsToSystem, "系统入口帧记录返回状态机的身份");
        const PositionState saved = s2;
        check(saved.callStack.last().returnsToSystem, "位置快照保留系统入口身份");
    }

    // -----------------------------------------------------------------------
    qDebug() << "\n9) executionScopeId（段身份，无函数名回查）";
    {
        PositionState s;
        PositionEffects fx;
        checkInt(int(position::executionScopeId(s, view)), int(eravar::kGlobalScope),
                 "无位置 -> kGlobalScope");

        position::setPosition(s, view, "A.ERB", 1, true, fx);
        const auto idMain = position::executionScopeId(s, view);
        check(idMain == eravar::internName(eravar::segmentKeyText(QStringLiteral("A.ERB"), 0)),
              "A.ERB:1 的段身份 = (A.ERB,0)（行上的 scopeKey）");
        check(idMain != eravar::kGlobalScope, "MAIN 的 id 不是顶层");

        fx = {};
        position::setPosition(s, view, "A.ERB", 2, false, fx);   // 同一段内换行
        checkInt(int(position::executionScopeId(s, view)), int(idMain),
                 "同段内换行 id 不变");

        fx = {};
        position::setPosition(s, view, "A.ERB", 6, false, fx);   // 换到 @SUB
        const auto idSub = position::executionScopeId(s, view);
        check(idSub == eravar::internName(eravar::segmentKeyText(QStringLiteral("A.ERB"), 5)),
              "A.ERB:6 的段身份 = (A.ERB,5)（@SUB 行）");
        check(idSub != idMain, "换段后 id 变");

        fx = {};
        position::setPosition(s, view, "A.ERB", 3, false, fx);   // 回到 MAIN 段
        checkInt(int(position::executionScopeId(s, view)), int(idMain), "回到 MAIN id 复原");
    }

    // -----------------------------------------------------------------------
    // 信号顺序：Effects 只回答「发哪个」，顺序由 EraParseTable::emitEffects 写死。
    // 这里用真的 EraParseTable（loadScript 只需 LogicalLine 序列）把顺序录下来。
    // -----------------------------------------------------------------------
    qDebug() << "\n10) 信号顺序（壳子）";
    {
        EraParseTable table(nullptr);
        QList<LogicalLine> aLines = makeScriptA().lines;
        QList<LogicalLine> bLines = makeScriptB().lines;
        table.loadScript(QStringLiteral("A.ERB"), aLines);
        table.loadScript(QStringLiteral("B.ERB"), bLines);

        QStringList log;
        QObject::connect(&table, &EraParseTable::callStackChanged,
                         [&log](int d) { log << QStringLiteral("callStack(%1)").arg(d); });
        QObject::connect(&table, &EraParseTable::memorySpaceChanged,
                         [&log](const QString& s) { log << QStringLiteral("space(%1)").arg(s); });
        QObject::connect(&table, &EraParseTable::positionChanged,
                         [&log](const QString& s, int l) {
                             log << QStringLiteral("position(%1,%2)").arg(s).arg(l);
                         });
        QObject::connect(&table, &EraParseTable::jumpRequested,
                         [&log](const QString& s, const QString& l, int p) {
                             log << QStringLiteral("jump(%1,%2,%3)").arg(s, l).arg(p);
                         });

        table.setPosition(QStringLiteral("A.ERB"), 2, true);
        log.clear();

        check(table.callLabel(QStringLiteral("REMOTE")), "壳子：跨脚本 CALL");
        checkStr(log.join(QLatin1Char(' ')),
                 "callStack(1) space(B.ERB) position(B.ERB,0)",
                 "CALL 的 emit 顺序 = callStack -> space -> position");

        log.clear();
        check(table.returnFromCall(), "壳子：RETURN");
        checkStr(log.join(QLatin1Char(' ')),
                 "callStack(0) space(A.ERB) position(A.ERB,3)",
                 "RETURN 的 emit 顺序 = callStack -> space -> position");

        log.clear();
        check(table.jumpToLabel(QStringLiteral("REMOTE")), "壳子：GOTO 跨脚本");
        checkStr(log.join(QLatin1Char(' ')),
                 "space(B.ERB) position(B.ERB,0) jump(B.ERB,REMOTE,0)",
                 "GOTO 的 emit 顺序 = space -> position -> jumpRequested");

        log.clear();
        table.clear();
        checkStr(log.join(QLatin1Char(' ')), "position(,0) callStack(0)",
                 "clear() 例外：positionChanged 先、callStackChanged 后（旧顺序）");
    }

    // -----------------------------------------------------------------------
    // 11) 裸标签只属于一个脚本：唯一索引 + 唯一全序 + 唯一择一规则
    //
    // 6 个脚本都声明 @SHARED（重名），只有 S01 的那份不在 1 行（在 5 行）。
    // 全序 = 脚本名 QString::compare 升序 -> 行号升序，所以答案只有一个：
    // S01.ERB:5。装载顺序反过来（QHash 的插入序、旧实现的遍历序都跟着变）
    // 也必须给出同一个答案。
    // -----------------------------------------------------------------------
    qDebug() << "\n11) 重名裸标签：装载序无关的唯一定序";
    {
        // SHARED 落在第 padCount + 1 行（0 行是 @PAD，中间是 PRINT）。
        auto sharedScript = [](const QString& script, int padCount) {
            QList<LogicalLine> lines;
            lines << funcLabel(QStringLiteral("PAD"), script, 0);
            for (int i = 0; i < padCount; ++i)
                lines << instr(script, 0, QStringLiteral("PRINT"), QStringLiteral("PAD"));
            lines << funcLabel(QStringLiteral("SHARED"), script, padCount + 1);
            lines << instr(script, padCount + 1, QStringLiteral("RETURN"), QStringLiteral("SHARED"));
            return lines;
        };
        const QStringList names = {QStringLiteral("S01.ERB"), QStringLiteral("S02.ERB"),
                                   QStringLiteral("S03.ERB"), QStringLiteral("S04.ERB"),
                                   QStringLiteral("S05.ERB"), QStringLiteral("S06.ERB")};

        // 返回这一轮的可观察结果；两轮（正序 / 逆序装载）必须逐字相同。
        auto run = [&](const QStringList& order) {
            EraParseTable table(nullptr);
            for (const QString& name : order) {
                table.loadScript(name, sharedScript(name, name == QLatin1String("S01.ERB") ? 4 : 0));
            }
            table.loadScript(QStringLiteral("N.ERB"),
                             {funcLabel(QStringLiteral("NEUTRAL"), QStringLiteral("N.ERB"), 0),
                              instr(QStringLiteral("N.ERB"), 0, QStringLiteral("RETURN"),
                                    QStringLiteral("NEUTRAL"))});
            table.markLoadComplete();

            // 中性脚本里没有 SHARED -> 只能跨脚本解析。
            table.setPosition(QStringLiteral("N.ERB"), 0, /*jumped=*/false);
            QString callScript;
            int callLine = -1;
            const bool callOk = table.resolveCallableLabel(QStringLiteral("SHARED"), callScript, callLine);
            int gotoLine = -1;
            const bool gotoOk = table.resolveJumpTarget(QStringLiteral("SHARED"), gotoLine);
            const QString gotoScript = table.getCurrentScript();

            check(callOk && gotoOk, "两轮：SHARED 同时可 CALL 与可 GOTO");
            checkStr(callScript, "S01.ERB", "CALL：全序第一 = 脚本名 compare 最小的脚本");
            checkInt(callLine, 5, "CALL：该脚本内的行号 5");
            checkStr(gotoScript, "S01.ERB", "GOTO：落到同一个脚本");
            checkInt(gotoLine, 5, "GOTO：落到同一行");
            check(callScript == gotoScript && callLine == gotoLine,
                  "CALL 与 GOTO 解析到**同一个** (script, line)（旧实现两条路各答各的）");

            // 索引本身的全序（数据，不是消费者）：S01 -> S06，S01 的行号 5 在 S06 的 1 之前。
            const QList<LabelRef> all = table.labels(QStringLiteral("SHARED"));
            checkInt(int(all.size()), 6, "索引收了全部 6 份声明");
            if (all.size() == 6) {
                checkStr(all.first().script, "S01.ERB", "索引第一条 = S01.ERB");
                checkInt(all.first().line, 5, "索引第一条 = S01.ERB:5（脚本名先于行号）");
                checkStr(all.last().script, "S06.ERB", "索引最后一条 = S06.ERB");
                bool sorted = true;
                for (int i = 1; i < all.size(); ++i) sorted = sorted && labelRefLess(all.at(i - 1), all.at(i));
                check(sorted, "索引按 labelRefLess 全序排列");
            }

            // CALL 始终取全局第一份；显式裸标签跳转 API 仍保留脚本内查询。
            table.setPosition(QStringLiteral("S04.ERB"), 0, /*jumped=*/false);
            QString curScript;
            int curLine = -1;
            check(table.resolveCallableLabel(QStringLiteral("SHARED"), curScript, curLine)
                      && curScript == QLatin1String("S01.ERB") && curLine == 5,
                  "CALL 不受当前脚本限定，始终走 S01.ERB:5");
            int curGoto = -1;
            check(table.resolveJumpTarget(QStringLiteral("SHARED"), curGoto)
                      && table.getCurrentScript() == QLatin1String("S04.ERB") && curGoto == 1,
                  "本脚本优先：GOTO 也走 S04.ERB:1");

            // 入口点：同一个 firstLabel，答案与装载序无关。
            table.setEntryPoint(QStringLiteral("SHARED"));
            checkStr(table.getCurrentScript(), "S01.ERB", "入口脚本 = 全序第一的脚本");
            checkInt(table.currentLine(), 5, "入口行 = 同一条目的行号");

            return QStringLiteral("call=%1:%2 goto=%3:%4 entry=%5:%6 labels=%7")
                .arg(callScript).arg(callLine).arg(gotoScript).arg(gotoLine)
                .arg(table.getCurrentScript()).arg(table.currentLine()).arg(all.size());
        };

        const QString forward = run(names);
        QStringList reversed = names;
        std::reverse(reversed.begin(), reversed.end());
        const QString backward = run(reversed);
        checkStr(backward, forward, "相反装载序 -> CALL/GOTO/入口点/索引全序逐字相同");
    }

    // -----------------------------------------------------------------------
    // 12) 一个名字只有一个行号：getLabelPosition 与 CALL / 索引同解
    //
    // 同一脚本里 @DUP 声明两次（行 0 / 行 3）。旧 ScriptData::labelPositions
    // 是 last-wins（答 3），索引是 first-wins（答 0），CALL 上一刀已改成
    // first-wins —— 本刀删掉前两张表后，三者只能是同一个答案 0。
    // -----------------------------------------------------------------------
    qDebug() << "\n12) 同脚本重复声明：CALL / getLabelPosition / 索引第一条逐值相等";
    {
        const QString script = QStringLiteral("DUP.ERB");
        EraParseTable table(nullptr);
        table.loadScript(script,
                         {funcLabel(QStringLiteral("DUP"), script, 0),
                          instr(script, 0, QStringLiteral("PRINT"), QStringLiteral("DUP")),
                          funcLabel(QStringLiteral("DUP"), script, 2),
                          instr(script, 2, QStringLiteral("PRINT"), QStringLiteral("DUP")),
                          instr(script, 2, QStringLiteral("RETURN"), QStringLiteral("DUP"))});

        // (b) 装载完成**之前**：索引尚未跨脚本排序固化，但同脚本内按行号
        //     追加，因此 onlyScript 查询的答案已是确定的 0。
        const int before = table.getLabelPosition(script, QStringLiteral("DUP"));
        checkInt(before, 0, "markLoadComplete 之前：第一条 = 行 0");

        table.markLoadComplete();
        const int after = table.getLabelPosition(script, QStringLiteral("DUP"));
        checkInt(after, 0, "markLoadComplete 之后：同一个答案（行 0）");
        checkInt(before, after, "装载完成前后答案相同");

        const QList<LabelRef> decls = table.labelIndex().value(QStringLiteral("DUP"));
        checkInt(int(decls.size()), 2, "索引保留两条声明（事件导航需要全部）");
        if (!decls.isEmpty()) checkInt(decls.first().line, 0, "索引第一条 = 行 0（first-wins）");

        table.setPosition(script, 0, /*jumped=*/false);
        QString targetScript;
        int targetLine = -1;
        check(table.resolveCallableLabel(QStringLiteral("DUP"), targetScript, targetLine),
              "resolveCallableLabel(DUP) 成功");
        checkStr(targetScript, script, "CALL 落在同脚本");
        checkInt(targetLine, after, "CALL 目标行 == getLabelPosition == 索引第一条（0）");

        // (c) 大小写不敏感：索引键是大写折叠的。旧 ErbLoader::m_labelPositions
        //     用 "script:label" 原样拼接、大小写敏感；那张表已删，这条钉住回归。
        const QString mixed = QStringLiteral("CASE.ERB");
        check(table.beginIncrementalLoad(), "增量装载 CASE.ERB 前 beginIncrementalLoad");
        table.loadScript(mixed,
                         {funcLabel(QStringLiteral("Foo"), mixed, 0),
                          instr(mixed, 0, QStringLiteral("RETURN"), QStringLiteral("Foo"))});
        const int foo = table.getLabelPosition(mixed, QStringLiteral("foo"));
        const int FOO = table.getLabelPosition(mixed, QStringLiteral("FOO"));
        const int Foo = table.getLabelPosition(mixed, QStringLiteral("Foo"));
        checkInt(foo, 0, "查询 \"foo\" -> 行 0");
        checkInt(FOO, 0, "查询 \"FOO\" -> 行 0");
        checkInt(Foo, foo, "三种大小写同解");
        checkInt(FOO, Foo, "三种大小写同解（全等）");
        checkInt(table.getLabelPosition(QStringLiteral("NO_SUCH.ERB"), QStringLiteral("Foo")), -1,
                 "不存在的脚本 -> -1（空 onlyScript 不会退化成跨脚本查询）");

        // 重复装载同名脚本（LSP 编辑/测试 reload）：索引随 ScriptData 一起替换。
        // 若旧声明留在索引里，firstLabel 会答出一个新版本里不存在的行。
        const QString reloaded = QStringLiteral("RELOAD.ERB");
        EraParseTable r(nullptr);
        r.loadScript(reloaded, {funcLabel(QStringLiteral("OLD"), reloaded, 0),
                                instr(reloaded, 0, QStringLiteral("RETURN"), QStringLiteral("OLD")),
                                funcLabel(QStringLiteral("DUP"), reloaded, 2)});
        // 第二版第一行在**任何 @ 之前**：段起点 = -1（文件头段），与
        // loadScript 的 currentFunctionLine 初值同源。
        r.loadScript(reloaded, {instr(reloaded, -1, QStringLiteral("PRINT"), QString()),
                                funcLabel(QStringLiteral("DUP"), reloaded, 1)});
        checkInt(r.getLabelPosition(reloaded, QStringLiteral("OLD")), -1,
                 "reload 后旧标签从索引消失");
        checkInt(r.getLabelPosition(reloaded, QStringLiteral("DUP")), 1,
                 "reload 后新标签行号生效（不是旧版的 2）");
    }

    // -----------------------------------------------------------------------
    // 13) 栈深只有一个事实来源
    //
    // depth() 是 callStack 的**公开名字**，不是第二份副本：任何时候都必须
    // 等于 callStack().size()。callStackChanged(int) 的实参同样必须是
    // 「发信号那一刻」的栈深 —— 这里逐次录下来，既比较每次的实参，也比较
    // 整条序列，作为「信号值 = 栈深」的唯一证据。
    // -----------------------------------------------------------------------
    qDebug() << "\n13) depth() == callStack().size()（栈深唯一事实来源）";
    {
        EraParseTable table(nullptr);
        table.loadScript(QStringLiteral("A.ERB"), makeScriptA().lines);
        table.loadScript(QStringLiteral("B.ERB"), makeScriptB().lines);

        // 不变量：每个操作之后都查一次。
        auto invariant = [&table](const QString& what) {
            checkInt(table.depth(), int(table.callStack().size()),
                     QStringLiteral("不变量 depth() == callStack().size()：%1").arg(what));
        };

        int signalCount = 0;
        bool payloadMatches = true;
        QList<int> seenDepths;
        // emitEffects 是同步的：lambda 里读到的 table 状态就是发信号那一刻的状态。
        QObject::connect(&table, &EraParseTable::callStackChanged, [&](int d) {
            ++signalCount;
            seenDepths << d;
            if (d != table.depth() || d != table.callStack().size()) payloadMatches = false;
        });

        table.setPosition(QStringLiteral("A.ERB"), 2, true);

        // (a) reset：depth() == 0 且栈空
        table.resetPosition();
        checkInt(table.depth(), 0, "reset 后 depth() == 0");
        check(table.callStack().isEmpty(), "reset 后 callStack 为空");
        checkInt(signalCount, 1, "reset 发一次 callStackChanged");
        invariant(QStringLiteral("reset 后"));

        // (b) 连续三次压帧 -> depth() == 3
        check(table.callLabel(QStringLiteral("REMOTE")), "第 1 次压帧（A.ERB:2 -> B.ERB:REMOTE）");
        checkInt(table.depth(), 1, "压一帧后 depth() == 1");
        check(table.callLabel(QStringLiteral("SUB")), "第 2 次压帧（B.ERB -> A.ERB:SUB）");
        checkInt(table.depth(), 2, "压两帧后 depth() == 2");
        check(table.callLabel(QStringLiteral("REMOTE_2")), "第 3 次压帧（A.ERB -> B.ERB:REMOTE_2）");
        checkInt(table.depth(), 3, "连续三次压帧后 depth() == 3");
        invariant(QStringLiteral("三次压帧后"));

        // (c) 弹两次 -> depth() == 1
        const int beforePops = signalCount;
        check(table.returnFromCall(), "第 1 次弹帧");
        check(table.returnFromCall(), "第 2 次弹帧");
        checkInt(table.depth(), 1, "弹两次后 depth() == 1");
        checkInt(signalCount - beforePops, 2, "两次弹帧各发一次 callStackChanged");
        invariant(QStringLiteral("弹两次后"));

        // (d) 空栈：弹帧失败、depth() == 0、不亮 callStackChanged
        check(table.returnFromCall(), "第 3 次弹帧（弹到空栈）");
        checkInt(table.depth(), 0, "弹到空栈后 depth() == 0");
        const int beforeEmptyPop = signalCount;
        check(!table.returnFromCall(), "空栈 returnFromCall 返回 false");
        checkInt(table.depth(), 0, "空栈弹帧后 depth() 仍为 0");
        checkInt(signalCount - beforeEmptyPop, 0, "空栈弹帧不亮 callStackChanged");
        invariant(QStringLiteral("空栈弹帧后"));

        // (e) 基元层同样：空栈 popFrame 返回默认帧且一位都不亮
        {
            PositionState s;
            PositionEffects fx;
            const Frame fr = position::popFrame(s, fx);
            check(fr.script.isEmpty() && fr.returnLine == 0, "空栈 popFrame 返回默认 Frame");
            check(s.callStack.isEmpty(), "空栈 popFrame 后 callStack 仍为空");
            only(fx, false, false, false, false, "空栈 popFrame 一位都不亮");
        }

        // (f) 信号值 = 发信号那一刻的栈深
        check(signalCount > 0, "本轮至少发过一次 callStackChanged");
        check(payloadMatches, "每次 callStackChanged(int) 的实参都等于当时的 depth()");
        QStringList seen;
        for (int d : seenDepths) seen << QString::number(d);
        checkStr(seen.join(QLatin1Char(' ')), QStringLiteral("0 1 2 3 2 1 0"),
                 "callStackChanged 的实参序列 = reset(0) / 压 1,2,3 / 弹 2,1,0");
    }

    // -----------------------------------------------------------------------
    // 14) executionScopeId 从当前行直接读取装载期 ScopeId
    //
    // 段身份由装载期写好的 LogicalLine::scopeId 决定；函数只读 PositionState。
    // 跟着位置读取已定型的 ID，不回写 state。
    // -----------------------------------------------------------------------
    qDebug() << "\n14) executionScopeId 读取当前位置的段 ID";
    {
        // (a) 同一行连续取两次：结果相同，且都等于对当前行 scopeKey 现 intern 的结果。
        PositionState s;
        PositionEffects fx;
        position::setPosition(s, view, QStringLiteral("A.ERB"), 1, true, fx);
        const auto idMain = position::executionScopeId(s, view);
        const auto idMainAgain = position::executionScopeId(s, view);
        check(idMain == idMainAgain, "同一行取两次：结果相同");
        check(idMain == eravar::internName(makeScriptA().lines.at(1).scopeKey),
              "读取的 ID 与该段身份一致");

        // (b) 换到另一个 @ 标签（SUB）后 id 改变；回到原行后复原。
        fx = {};
        position::setPosition(s, view, QStringLiteral("A.ERB"), 6, false, fx);
        const auto idSub = position::executionScopeId(s, view);
        check(idSub != idMain, "换到另一段（@SUB）后 id 改变");
        check(idSub == eravar::internName(makeScriptA().lines.at(6).scopeKey),
              "@SUB 行的 id == internName(该行 scopeKey)");
        fx = {};
        position::setPosition(s, view, QStringLiteral("A.ERB"), 2, false, fx);
        checkInt(int(position::executionScopeId(s, view)), int(idMain),
                 "回到 @MAIN 段的行后 id 复原");

        // (c) 同名 @MAIN 的第二份声明：段身份是 (脚本, 段起点行)，所以 id 不同。
        //     两个脚本各一行 @MAIN，scopeKey 用真实的 segmentKeyText 构造。
        auto sameNameScript = [](const QString& script) {
            LogicalLine ll;
            ll.kind = LineKind::FunctionLabel;
            ll.labelName = QStringLiteral("MAIN");
            ll.ownerFunction = QStringLiteral("MAIN");
            ll.scopeKey = eravar::segmentKeyText(script, 0);   // 段身份 = (脚本, 0)
            ll.scopeId = eravar::internName(ll.scopeKey);
            ScriptData d;
            d.lines = {ll};
            return d;
        };
        QHash<QString, ScriptData> dupScripts;
        dupScripts.insert(QStringLiteral("D1.ERB"), sameNameScript(QStringLiteral("D1.ERB")));
        dupScripts.insert(QStringLiteral("D2.ERB"), sameNameScript(QStringLiteral("D2.ERB")));
        ScriptView dupView;
        dupView.scripts = &dupScripts;
        PositionState ds;
        position::setPosition(ds, dupView, QStringLiteral("D1.ERB"), 0, true, fx);
        const auto idDup1 = position::executionScopeId(ds, dupView);
        fx = {};
        position::setPosition(ds, dupView, QStringLiteral("D2.ERB"), 0, false, fx);
        const auto idDup2 = position::executionScopeId(ds, dupView);
        check(idDup1 != idDup2, "同名 @MAIN 的另一份声明（另一段身份）id 不同");
        check(idDup2 == eravar::internName(sameNameScript(QStringLiteral("D2.ERB")).lines.at(0).scopeKey),
              "D2.ERB:0 的 id == internName(该行 scopeKey)");
        fx = {};
        position::setPosition(ds, dupView, QStringLiteral("D1.ERB"), 0, false, fx);
        checkInt(int(position::executionScopeId(ds, dupView)), int(idDup1),
                 "回到 D1.ERB 的同名段后 id 复原");

        // (d) 文件头段：段起点行 = -1，身份仍存在（不是 kGlobalScope）。
        LogicalLine header;
        header.kind = LineKind::Instruction;
        header.functionName = QStringLiteral("PRINT");
        header.scopeKey = eravar::segmentKeyText(QStringLiteral("HDR.ERH"), -1);
        header.scopeId = eravar::internName(header.scopeKey);
        QHash<QString, ScriptData> hdrScripts;
        ScriptData hdrData;
        hdrData.lines = {header};
        hdrScripts.insert(QStringLiteral("HDR.ERH"), hdrData);
        ScriptView hdrView;
        hdrView.scripts = &hdrScripts;
        PositionState hs;
        position::setPosition(hs, hdrView, QStringLiteral("HDR.ERH"), 0, true, fx);
        const auto idHeader = position::executionScopeId(hs, hdrView);
        check(idHeader == eravar::internName(header.scopeKey),
              "文件头段 id == internName((HDR.ERH,-1) 的段身份)");
        check(idHeader != eravar::kGlobalScope, "文件头段的 id 不是 kGlobalScope");

        // (e) 没有行就没有段身份：空位置 / 越界 / 负行 / 未知脚本 -> kGlobalScope。
        PositionState none;
        checkInt(int(position::executionScopeId(none, view)), int(eravar::kGlobalScope),
                 "空位置（空 script）-> kGlobalScope");
        PositionState oob;
        oob.script = QStringLiteral("A.ERB");
        oob.line = 999;
        checkInt(int(position::executionScopeId(oob, view)), int(eravar::kGlobalScope),
                 "越界行 -> kGlobalScope");
        oob.line = -7;
        checkInt(int(position::executionScopeId(oob, view)), int(eravar::kGlobalScope),
                 "负行 -> kGlobalScope");
        PositionState unknown;
        unknown.script = QStringLiteral("NO.ERB");
        checkInt(int(position::executionScopeId(unknown, view)), int(eravar::kGlobalScope),
                 "未知脚本 -> kGlobalScope");

        // (f) 编译期证据：签名确实是 const PositionState&。
        static_assert(std::is_same_v<decltype(&position::executionScopeId),
                                     eravar::ScopeId (*)(const PositionState&, const ScriptView&)>,
                      "executionScopeId 必须接受 const PositionState&");
        eravar::ScopeId (*const scopeFn)(const PositionState&, const ScriptView&) =
            &position::executionScopeId;
        const PositionState& constRef = s;
        checkInt(int(scopeFn(constRef, view)), int(idMain),
                 "经 const PositionState& 调用结果不变");
    }

    if (g_failures == 0) qDebug() << "\nALL PASSED";
    else qDebug() << "\nFAILURES:" << g_failures;
    return g_failures == 0 ? 0 : 1;
}
} // namespace

// ===========================================================================
// 原 test_goto_label_lookup.cpp
// ===========================================================================
namespace goto_label_lookup {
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
// test_goto_label_lookup.cpp
//
// 验收物：**GOTO 的 $ 标签解析 = 一次索引查表**。段身份（LabelRef::functionLine）
// 在装载期写进唯一那张标签索引，运行期只做
//     firstGotoLabelPosition(script, 段, 名字)
// 这一次查询，不再从函数入口逐行往下扫。
//
// 两部分：
//   1) 纯函数 position::firstGotoLabel（手搓 ScriptData + 手搓索引，不经装载/
//      执行流水线）—— 段过滤这一条规则可以逐条钉死，报错时一眼看出是哪个
//      过滤条件坏了。
//   2) 真 EraParseTable + AstBuilder + ScriptRunner：同一批脚本真的跑起来，
//      用「哪一行执行了 / 哪个变量被写了 / 错误状态与位置」做断言。
//
// 覆盖 a~e（任务书编号）：
//   a) 同名 $ 标签分处两个函数（同一脚本）-> GOTO 各自命中本函数那一条。
//      旧实现走脚本级 labelPositions（last-wins 一座）会跳进**别的函数**。
//   b) 同一函数内同名 $ 重复声明 -> 固定取该段内行号最小的一条
//      （与 firstLabel 的 first-wins 同一口径）。断言具体行号 3，不是「两者相等」。
//   c) 找不到标签 -> 与旧行为一致：ExecState::Error + errorOccurred，
//      且位置**完全不动**（不发 positionChanged）。
//   d) 装载顺序无关：同一批脚本以相反顺序 loadScript，a/b/e 的断言值逐字相同。
//   e) $ 在第一个 @ 之前（文件头段，functionLine = -1）：从文件头段 GOTO 命中；
//      从函数体内 GOTO 同一个名字不命中（段不同）-> 错误。
//
// 装载协议：loadScript 在 Finalized 后会被拒绝，追加脚本必须先
// beginIncrementalLoad()（见第 2 节末尾的附加断言）。
// ---------------------------------------------------------------------------



static int g_failures = 0;

static void check(bool cond, const QString& what) {
    if (cond) qDebug().noquote() << "  [ok ]" << what;
    else { qDebug().noquote() << "  [FAIL]" << what; ++g_failures; }
}

static void checkInt(int actual, int expected, const QString& what) {
    check(actual == expected, QStringLiteral("%1 (got %2, want %3)")
                                   .arg(what).arg(actual).arg(expected));
}

static void checkStr(const QString& actual, const QString& expected, const QString& what) {
    check(actual == expected, QStringLiteral("%1 (got \"%2\", want \"%3\")")
                                  .arg(what, actual.isEmpty() ? QStringLiteral("<empty>") : actual,
                                       expected.isEmpty() ? QStringLiteral("<empty>") : expected));
}

// 位置命中判据：索引里的指针是否指向 (script, line)。
static void checkRef(const LabelRef* ref, const QString& script, int line, const QString& what) {
    if (!ref) { check(false, what + QStringLiteral(" (got nullptr)")); return; }
    checkInt(ref->line, line, what + QStringLiteral(" [line]"));
    checkStr(ref->script, script, what + QStringLiteral(" [script]"));
}

// ===========================================================================
// 1) 纯函数：position::firstGotoLabel 的段过滤
//
// 手搓两个 ScriptData + 一张与装载收尾同形的索引（同脚本内按行号升序）。
//
// L.ERB                                  索引（名字 -> 声明，全序第一条在前）
//   0  $HEADER      seg = -1              HEADER -> L.ERB:0  seg=-1
//   1  CHECK = 1    seg = -1              LOOP   -> L.ERB:4  seg=2
//   2  @ALPHA       seg = 2                        L.ERB:7  seg=5
//   3  GOTO LOOP    seg = 2                        M.ERB:1  seg=0
//   4  $LOOP        seg = 2   <- ALPHA 的     DUP    -> L.ERB:9  seg=8
//   5  @BETA        seg = 5                        L.ERB:10 seg=8
//   6  GOTO LOOP    seg = 5                        L.ERB:11 seg=8
//   7  $LOOP        seg = 5   <- BETA 的      ALPHA  -> L.ERB:2  seg=2 (@)
//   8  @DUPFN       seg = 8                BETA   -> L.ERB:5  seg=5 (@)
//   9  $DUP         seg = 8                DUPFN  -> L.ERB:8  seg=8 (@)
//  10  $DUP         seg = 8                OTHER  -> M.ERB:0  seg=0 (@)
//  11  $DUP         seg = 8
//
// M.ERB
//   0  @OTHER       seg = 0
//   1  $LOOP        seg = 0   <- 与 L.ERB 同名，但**别的脚本**
// ===========================================================================
static LogicalLine instr(const QString& name, const QString& owner) {
    LogicalLine ll;
    ll.kind = LineKind::Instruction;
    ll.functionName = name;
    ll.ownerFunction = owner;
    return ll;
}

static LogicalLine funcLabel(const QString& label) {
    LogicalLine ll;
    ll.kind = LineKind::FunctionLabel;
    ll.labelName = label;
    ll.ownerFunction = label;
    return ll;
}

static LogicalLine gotoLabel(const QString& label, const QString& owner) {
    LogicalLine ll;
    ll.kind = LineKind::GotoLabel;
    ll.labelName = label;
    ll.ownerFunction = owner;
    return ll;
}

struct GotoFixture {
    QHash<QString, ScriptData> scripts;
    QHash<QString, QList<LabelRef>> labels;

    GotoFixture() {
        ScriptData l;
        l.lines = {gotoLabel("HEADER", QString()),
                   instr("CHECK = 1", QString()),
                   funcLabel("ALPHA"), instr("GOTO LOOP", "ALPHA"),
                   gotoLabel("LOOP", "ALPHA"),
                   funcLabel("BETA"), instr("GOTO LOOP", "BETA"),
                   gotoLabel("LOOP", "BETA"),
                   funcLabel("DUPFN"), gotoLabel("DUP", "DUPFN"),
                   gotoLabel("DUP", "DUPFN"), gotoLabel("DUP", "DUPFN")};
        ScriptData m;
        m.lines = {funcLabel("OTHER"), gotoLabel("LOOP", "OTHER")};
        scripts.insert(QStringLiteral("L.ERB"), l);
        scripts.insert(QStringLiteral("M.ERB"), m);

        // LabelRef{script, line, functionLine, isFunction}
        labels[QStringLiteral("HEADER")] = {LabelRef{QStringLiteral("L.ERB"), 0, -1, false}};
        labels[QStringLiteral("LOOP")] = {LabelRef{QStringLiteral("L.ERB"), 4, 2, false},
                                          LabelRef{QStringLiteral("L.ERB"), 7, 5, false},
                                          LabelRef{QStringLiteral("M.ERB"), 1, 0, false}};
        labels[QStringLiteral("DUP")] = {LabelRef{QStringLiteral("L.ERB"), 9, 8, false},
                                         LabelRef{QStringLiteral("L.ERB"), 10, 8, false},
                                         LabelRef{QStringLiteral("L.ERB"), 11, 8, false}};
        labels[QStringLiteral("ALPHA")] = {LabelRef{QStringLiteral("L.ERB"), 2, 2, true}};
        labels[QStringLiteral("BETA")] = {LabelRef{QStringLiteral("L.ERB"), 5, 5, true}};
        labels[QStringLiteral("DUPFN")] = {LabelRef{QStringLiteral("L.ERB"), 8, 8, true}};
        labels[QStringLiteral("OTHER")] = {LabelRef{QStringLiteral("M.ERB"), 0, 0, true}};
    }

    ScriptView view() const {
        ScriptView v;
        v.scripts = &scripts;
        v.labelIndex = &labels;
        return v;
    }
};

static void testFirstGotoLabelUnit() {
    qDebug() << "\n1) position::firstGotoLabel：段过滤（同脚本 + 同段 + 只认 $）";
    GotoFixture f;
    const ScriptView view = f.view();

    // 同一脚本里两个同名的 $LOOP（段 2 / 段 5）：答案由**传入的段**决定。
    checkRef(position::firstGotoLabel(view, "LOOP", "L.ERB", 2), "L.ERB", 4,
             "段 2（@ALPHA）-> 行 4");
    checkRef(position::firstGotoLabel(view, "LOOP", "L.ERB", 5), "L.ERB", 7,
             "段 5（@BETA）-> 行 7（同一个脚本、同一个名字，只是段不同）");
    // 段过滤：本脚本有 LOOP，但两处都在别的段 -> 不是「跨段找一条」。
    check(position::firstGotoLabel(view, "LOOP", "L.ERB", 0) == nullptr,
          "段 0 里没有 LOOP -> nullptr（不跨段）");
    check(position::firstGotoLabel(view, "LOOP", "L.ERB", 99) == nullptr,
          "不存在的段号 -> nullptr");

    // 脚本过滤：段号相同（0）但脚本不同，不能串。
    checkRef(position::firstGotoLabel(view, "LOOP", "M.ERB", 0), "M.ERB", 1,
             "M.ERB 段 0 -> 行 1（段号相同也不跨脚本）");
    check(position::firstGotoLabel(view, "LOOP", "NO.ERB", 0) == nullptr,
          "不存在的脚本 -> nullptr");
    check(position::firstGotoLabel(view, "NOPE", "L.ERB", 2) == nullptr,
          "不存在的名字 -> nullptr");

    // 只认 $：@ 标签同名也不能被 GOTO 命中。
    check(position::firstGotoLabel(view, "ALPHA", "L.ERB", 2) == nullptr,
          "@ALPHA 不是 GOTO 目标（ref.isFunction -> 跳过）");

    // 名字大小写折叠（索引键的唯一形式）。
    checkRef(position::firstGotoLabel(view, "loop", "L.ERB", 5), "L.ERB", 7,
             "小写 \"loop\" 与 \"LOOP\" 同解");

    // 同段重复声明：取行号最小的一条（first-wins，与 firstLabel 同口径）。
    checkRef(position::firstGotoLabel(view, "DUP", "L.ERB", 8), "L.ERB", 9,
             "同段三条 DUP -> 行 9（行号最小）");
    checkRef(position::firstGotoLabel(view, "dup", "L.ERB", 8), "L.ERB", 9,
             "同段三条 dup（小写）-> 行 9");

    // 文件头段：functionLine = -1。
    checkRef(position::firstGotoLabel(view, "HEADER", "L.ERB", -1), "L.ERB", 0,
             "文件头段（-1）-> 行 0");
    check(position::firstGotoLabel(view, "HEADER", "L.ERB", 2) == nullptr,
          "函数段 2 里没有 HEADER（段不同）-> nullptr");

    // 空索引：不崩、返回 nullptr。
    ScriptView empty;
    check(position::firstGotoLabel(empty, "LOOP", "L.ERB", 2) == nullptr,
          "labelIndex == nullptr -> nullptr");

    // 同一张索引的两个查询：firstLabel 只筛「名字 + 脚本」，firstGotoLabel 多筛「段」。
    const LabelRef* plain = position::firstLabel(view, "LOOP", /*callableOnly=*/false, "L.ERB");
    checkRef(plain, "L.ERB", 4, "firstLabel(LOOP, L.ERB) -> 全序第一条 = 行 4");
    const LabelRef* seg2 = position::firstGotoLabel(view, "LOOP", "L.ERB", 2);
    check(seg2 && plain && seg2->script == plain->script && seg2->line == plain->line,
          "段 2 时两个查询给出**同一条**（段过滤只影响不匹配的段）");
    const LabelRef* seg5 = position::firstGotoLabel(view, "LOOP", "L.ERB", 5);
    check(seg5 && seg5->line == 7 && plain->line == 4,
          "段 5 时 firstGotoLabel(7) != firstLabel(4)：差异只能来自段过滤");

    // 索引里的段字段本身（数据，不是消费者）：GOTO 的目标必须带着声明处的段。
    const QList<LabelRef> loops = f.labels.value(QStringLiteral("LOOP"));
    checkInt(int(loops.size()), 3, "索引收了 3 份 LOOP 声明");
    if (loops.size() == 3) {
        checkInt(loops.at(0).functionLine, 2, "L.ERB:4 的 functionLine = 2");
        checkInt(loops.at(1).functionLine, 5, "L.ERB:7 的 functionLine = 5");
        checkInt(loops.at(2).functionLine, 0, "M.ERB:1 的 functionLine = 0");
        check(!loops.at(0).isFunction && !loops.at(1).isFunction && !loops.at(2).isFunction,
              "$ 标签全部 isFunction = false");
        check(f.labels.value(QStringLiteral("HEADER")).first().functionLine == -1,
              "$HEADER（第一个 @ 之前）的 functionLine = -1");
    }
}

// ===========================================================================
// 2) 真 EraParseTable：装载期把段写进索引 + 运行期一次查表
// ===========================================================================

// ---- 参照脚本（行号写死在下方的断言里）------------------------------------
// a.ERB：两个函数各有一条 $LOOP
//   0  @ALPHA        3  $LOOP（ALPHA 的）      6  @BETA        9  $LOOP（BETA 的）
// b.ERB：同一函数内 $DUP 重复；外加一个必然失败的 @MISSINGFN
//   0  @DUPFN        3  $DUP（第一条）         6  $DUP（第二条）  8  $DUPEND
//  10  @MISSINGFN   11  GOTO NOPE
// h.ERB：$HEADER 在第一个 @ 之前（文件头段）
//   0  GOTO HEADER   1  $HEADER                4  @HEADERFN      5  GOTO HEADER
static QStringList srcA() {
    return {QStringLiteral("@ALPHA"),        // 0
            QStringLiteral("GOTO LOOP"),     // 1
            QStringLiteral("A_AFTER = 99"),  // 2（跳过）
            QStringLiteral("$LOOP"),         // 3  <- ALPHA 的 $LOOP
            QStringLiteral("A_OUT = 10"),    // 4
            QStringLiteral("RETURN"),        // 5
            QStringLiteral("@BETA"),         // 6
            QStringLiteral("GOTO LOOP"),     // 7
            QStringLiteral("B_AFTER = 99"),  // 8（跳过）
            QStringLiteral("$LOOP"),         // 9  <- BETA 的 $LOOP
            QStringLiteral("B_OUT = 20"),    // 10
            QStringLiteral("RETURN")};       // 11
}

static QStringList srcB() {
    return {QStringLiteral("@DUPFN"),        // 0
            QStringLiteral("GOTO DUP"),      // 1
            QStringLiteral("D_AFTER = 99"),  // 2（跳过）
            QStringLiteral("$DUP"),          // 3  <- 第一条声明
            QStringLiteral("D_OUT = 1"),     // 4
            QStringLiteral("GOTO DUPEND"),   // 5
            QStringLiteral("$DUP"),          // 6  <- 第二条声明（永远不该命中）
            QStringLiteral("D_OUT = 2"),     // 7
            QStringLiteral("$DUPEND"),       // 8
            QStringLiteral("RETURN"),        // 9
            QStringLiteral("@MISSINGFN"),    // 10
            QStringLiteral("GOTO NOPE"),     // 11 <- 找不到 -> 错误，位置停在这里
            QStringLiteral("M_AFTER = 99"),  // 12（不执行）
            QStringLiteral("RETURN")};       // 13
}

static QStringList srcH() {
    return {QStringLiteral("GOTO HEADER"),   // 0  <- 文件头段（functionLine = -1）
            QStringLiteral("$HEADER"),       // 1
            QStringLiteral("H_OUT = 7"),     // 2
            QStringLiteral("RETURN"),        // 3  <- 空栈 -> Halt
            QStringLiteral("@HEADERFN"),     // 4
            QStringLiteral("GOTO HEADER"),   // 5  <- 段 4 != -1 -> 必须失败
            QStringLiteral("RETURN")};       // 6
}

// ---- 真装载 + 真执行的夹具 ------------------------------------------------
struct Harness {
    VariableStorage storage;
    ProcessState state;
    EraParseTable table;
    ExpressionEvaluator evaluator;
    ExecutionEngine engine;
    ScriptRunner runner;
    QStringList errors;     // ScriptRunner::errorOccurred
    QStringList positions;  // positionChanged -> "脚本:行"

    Harness()
        : table(&state), engine(&storage, nullptr), runner(&table, &engine, &state, &storage) {
        table.setExpressionEvaluator(&evaluator);
        table.setVariableStorage(&storage);
        engine.setParseTable(&table);
        engine.setExpressionEvaluator(&evaluator);
        runner.setExpressionEvaluator(&evaluator);
        runner.setStepLimit(5000);
        QObject::connect(&runner, &ScriptRunner::errorOccurred,
                         [this](const QString& m) { errors << m; });
        QObject::connect(&table, &EraParseTable::positionChanged,
                         [this](const QString& s, int l) {
                             positions << QStringLiteral("%1:%2").arg(s).arg(l);
                         });
    }

    void load(const QString& name, const QStringList& src) {
        QList<LogicalLine> lines;
        for (int i = 0; i < src.size(); ++i) {
            lines.append(AstBuilder::build(src.at(i), ScriptPosition(name, i, 0),
                                           [this](const QString& text) {
                                               return table.expressionAst(text);
                                           }));
        }
        table.loadScript(name, lines);
    }

    // 按给定顺序装载全部三个脚本（装载序是 d 的自变量）。
    void loadAll(const QStringList& order) {
        for (const QString& name : order) {
            if (name == QLatin1String("a.ERB")) load(name, srcA());
            else if (name == QLatin1String("b.ERB")) load(name, srcB());
            else if (name == QLatin1String("h.ERB")) load(name, srcH());
        }
    }
};

// labels() 只投影 @ 声明（事件导航用），所以 $ 标签的声明列表直接看索引本体。
static QList<LabelRef> decls(const EraParseTable& table, const QString& name) {
    return table.labelIndex().value(name.toUpper());
}

static void testTableAndExecution() {
    // ---- 装载期：索引里带着段 ------------------------------------------------
    qDebug() << "\n2) 装载期：LabelRef::functionLine 由 loadScript 唯一登记点写入";
    Harness h;
    h.loadAll({QStringLiteral("a.ERB"), QStringLiteral("b.ERB"), QStringLiteral("h.ERB")});
    h.table.markLoadComplete();

    // labels() 只投影 @ 声明（事件导航要的是函数），$ 标签直接看索引本体。
    const QList<LabelRef> loops = decls(h.table, QStringLiteral("LOOP"));
    checkInt(int(loops.size()), 2, "a.ERB 的两条 $LOOP 都进索引");
    if (loops.size() == 2) {
        checkInt(loops.at(0).line, 3, "第一条声明 = 行 3");
        checkInt(loops.at(0).functionLine, 0, "行 3 属于 @ALPHA（段 = 0）");
        checkInt(loops.at(1).line, 9, "第二条声明 = 行 9");
        checkInt(loops.at(1).functionLine, 6, "行 9 属于 @BETA（段 = 6）");
    }
    const QList<LabelRef> dups = decls(h.table, QStringLiteral("DUP"));
    checkInt(int(dups.size()), 2, "b.ERB 的两条 $DUP 都进索引（事件导航需要全部）");
    if (dups.size() == 2) {
        checkInt(dups.at(0).line, 3, "索引第一条 = 行 3（first-wins）");
        checkInt(dups.at(0).functionLine, 0, "两条都在 @DUPFN 的段 0");
        checkInt(dups.at(1).functionLine, 0, "第二条也在段 0");
    }
    {
        const QList<LabelRef> headers = decls(h.table, QStringLiteral("HEADER"));
        checkInt(int(headers.size()), 1, "索引收了 1 份 $HEADER 声明");
        if (!headers.isEmpty()) {
            checkInt(headers.first().functionLine, -1,
                     "$HEADER 的 functionLine = -1（第一个 @ 之前）");
        }
    }

    // 一次查表：段 + 名字 -> 行号；脚本不存在 / 段不存在 / 名字不存在 -> -1。
    checkInt(h.table.firstGotoLabelPosition(QStringLiteral("a.ERB"), 0, QStringLiteral("LOOP")), 3,
             "firstGotoLabelPosition(a.ERB, 段0, LOOP) = 3");
    checkInt(h.table.firstGotoLabelPosition(QStringLiteral("a.ERB"), 6, QStringLiteral("LOOP")), 9,
             "firstGotoLabelPosition(a.ERB, 段6, LOOP) = 9");
    checkInt(h.table.firstGotoLabelPosition(QStringLiteral("a.ERB"), 3, QStringLiteral("LOOP")), -1,
             "段 3 不是任何段的起点 -> -1（段身份是 @ 的行号，不是任意行号）");
    checkInt(h.table.firstGotoLabelPosition(QStringLiteral("a.ERB"), 0, QStringLiteral("NOPE")), -1,
             "名字不存在 -> -1");
    checkInt(h.table.firstGotoLabelPosition(QStringLiteral("no.ERB"), 0, QStringLiteral("LOOP")), -1,
             "脚本不存在 -> -1");
    checkInt(h.table.firstGotoLabelPosition(QStringLiteral("h.ERB"), -1, QStringLiteral("HEADER")), 1,
             "文件头段（-1）$HEADER -> 行 1");
    checkInt(h.table.firstGotoLabelPosition(QStringLiteral("h.ERB"), 4, QStringLiteral("HEADER")), -1,
             "@HEADERFN 的段 4 里没有 HEADER -> -1");

    // currentFunctionSegment：无帧时按执行行的 ownerFunction 回查段起点。
    h.table.setPosition(QStringLiteral("a.ERB"), 1, /*jumped=*/false);
    checkInt(h.table.currentFunctionSegment(), 0, "无帧 + 在 @ALPHA 体内 -> 段 0");
    h.table.setPosition(QStringLiteral("a.ERB"), 7, /*jumped=*/false);
    checkInt(h.table.currentFunctionSegment(), 6, "无帧 + 在 @BETA 体内 -> 段 6");
    h.table.setPosition(QStringLiteral("h.ERB"), 0, /*jumped=*/false);
    checkInt(h.table.currentFunctionSegment(), -1, "无帧 + 文件头段 -> -1");

    // ---- 附加：Finalized 之后追加脚本必须先 beginIncrementalLoad ------------
    check(!h.table.loadScript(QStringLiteral("late.ERB"),
                              {funcLabel(QStringLiteral("LATE")),
                               gotoLabel(QStringLiteral("LOOP"), QStringLiteral("LATE"))}),
          "Finalized 后 loadScript 被拒绝（装载协议）");
    check(h.table.beginIncrementalLoad(), "beginIncrementalLoad 打开增量装载");
    check(h.table.loadScript(QStringLiteral("i.ERB"),
                             {funcLabel(QStringLiteral("IFN")),
                              gotoLabel(QStringLiteral("ILOOP"), QStringLiteral("IFN")),
                              instr(QStringLiteral("RETURN"), QStringLiteral("IFN"))}),
          "增量装载 i.ERB");
    checkInt(h.table.firstGotoLabelPosition(QStringLiteral("i.ERB"), 0, QStringLiteral("ILOOP")), 1,
             "增量装载的脚本同样在**同一处**登记段（functionLine = 0）");
    checkInt(h.table.firstGotoLabelPosition(QStringLiteral("i.ERB"), 1, QStringLiteral("ILOOP")), -1,
             "增量装载：段不匹配仍然不命中");
}

// ---- a) 同名 $ 分处两个函数 ------------------------------------------------
static void testA() {
    qDebug() << "\n3) a) 同名 $LOOP 分处 @ALPHA / @BETA：各自命中本函数那一条";
    Harness h;
    h.loadAll({QStringLiteral("a.ERB"), QStringLiteral("b.ERB"), QStringLiteral("h.ERB")});
    h.table.markLoadComplete();

    h.table.setEntryPoint(QStringLiteral("ALPHA"));
    h.positions.clear();
    check(h.runner.runToCompletion() == ExecState::Halt, "ALPHA 正常结束（无跳转错误）");
    checkInt(h.storage.getGlobalInt1DInCurrentFrame(QStringLiteral("A_OUT"), 0), 10,
             "ALPHA 的 GOTO LOOP 落在自己的 $LOOP（行 3）");
    checkInt(h.storage.getGlobalInt1DInCurrentFrame(QStringLiteral("A_AFTER"), 0), 0,
             "GOTO 之后的兜底行没有执行");
    check(h.positions.contains(QStringLiteral("a.ERB:3")), "跳转落点行 = 3");
    check(!h.positions.contains(QStringLiteral("a.ERB:9")),
          "**没有**跳到 @BETA 的 $LOOP（行 9）");

    h.table.setEntryPoint(QStringLiteral("BETA"));
    h.positions.clear();
    check(h.runner.runToCompletion() == ExecState::Halt, "BETA 正常结束");
    checkInt(h.storage.getGlobalInt1DInCurrentFrame(QStringLiteral("B_OUT"), 0), 20,
             "BETA 的 GOTO LOOP 落在自己的 $LOOP（行 9）");
    checkInt(h.storage.getGlobalInt1DInCurrentFrame(QStringLiteral("B_AFTER"), 0), 0,
             "GOTO 之后的兜底行没有执行");
    check(h.positions.contains(QStringLiteral("a.ERB:9")), "跳转落点行 = 9");
    check(!h.positions.contains(QStringLiteral("a.ERB:3")),
          "**没有**跳到 @ALPHA 的 $LOOP（行 3）");
    check(h.errors.isEmpty(), "a 场景没有 errorOccurred");

    // 运行时算出来的段就是索引里的那个（不是「行 0 一律」）。
    checkInt(h.table.firstGotoLabelPosition(QStringLiteral("a.ERB"), 0, QStringLiteral("LOOP")), 3,
             "ALPHA 段 -> 3");
    checkInt(h.table.firstGotoLabelPosition(QStringLiteral("a.ERB"), 6, QStringLiteral("LOOP")), 9,
             "BETA 段 -> 9");
}

// ---- b) 同一函数内重复声明 -------------------------------------------------
static void testB() {
    qDebug() << "\n4) b) 同一函数内 $DUP 重复声明：取段内行号最小的一条（= 3，不是 6）";
    Harness h;
    h.loadAll({QStringLiteral("a.ERB"), QStringLiteral("b.ERB"), QStringLiteral("h.ERB")});
    h.table.markLoadComplete();

    // 直接断言具体行号（与 firstLabel 的 first-wins 同一口径）。
    checkInt(h.table.firstGotoLabelPosition(QStringLiteral("b.ERB"), 0, QStringLiteral("DUP")), 3,
             "firstGotoLabelPosition(b.ERB, 段0, DUP) = 3（第一条声明）");

    h.table.setEntryPoint(QStringLiteral("DUPFN"));
    h.positions.clear();
    check(h.runner.runToCompletion() == ExecState::Halt, "DUPFN 正常结束");
    checkInt(h.storage.getGlobalInt1DInCurrentFrame(QStringLiteral("D_OUT"), 0), 1,
             "GOTO DUP 执行的是行 3 那一段（D_OUT = 1）");
    checkInt(h.storage.getGlobalInt1DInCurrentFrame(QStringLiteral("D_AFTER"), 0), 0,
             "GOTO 之后的兜底行没有执行");
    check(h.positions.contains(QStringLiteral("b.ERB:3")), "落点 = 行 3");
    check(!h.positions.contains(QStringLiteral("b.ERB:6")),
          "**没有**落到第二条声明（行 6）—— 旧实现 last-wins 会答 6");
    check(h.errors.isEmpty(), "b 场景没有 errorOccurred");
}

// ---- A) 同名标签分处两个脚本：答案只能来自唯一索引的全序第一条 ------------
// 被删掉的 ErbLoader 裸名表是「名字 -> (script, line)」的最后一笔写入：
// 键大小写敏感、重复声明 last-wins、没有脚本维度。a.ERB 先装、z.ERB 后装时
// 它会答 z.ERB —— 与唯一索引的口径（脚本名 QString::compare 最小的 a.ERB）
// 相反。这里用真 EraParseTable 装载，钉住索引口径。
static void testSameNameAcrossScripts() {
    qDebug() << "\n2b) 同名标签分处两个脚本：唯一索引口径（脚本名 -> 行号 全序第一条）";
    const auto probe = [](const QStringList& order, const QString& name) -> QString {
        Harness h;
        for (const QString& script : order) {
            if (script == QLatin1String("a.ERB")) {
                h.load(script, {QStringLiteral("@A"), QStringLiteral("$SHARED"),
                                QStringLiteral("RETURN")});
            } else {
                h.load(script, {QStringLiteral("@Z"), QStringLiteral("$SHARED"),
                                QStringLiteral("RETURN")});
            }
        }
        h.table.markLoadComplete();
        ScriptView view;
        view.labelIndex = &h.table.labelIndex();
        const LabelRef* ref = position::firstLabel(view, name, /*callableOnly=*/false);
        return ref ? QStringLiteral("%1:%2").arg(ref->script).arg(ref->line)
                   : QStringLiteral("<none>");
    };
    checkStr(probe({QStringLiteral("a.ERB"), QStringLiteral("z.ERB")}, QStringLiteral("SHARED")),
             QStringLiteral("a.ERB:1"),
             "a 先装 / z 后装 -> a.ERB:1（不是最后写入的 z.ERB）");
    checkStr(probe({QStringLiteral("z.ERB"), QStringLiteral("a.ERB")}, QStringLiteral("SHARED")),
             QStringLiteral("a.ERB:1"), "装载序反过来 -> 仍是 a.ERB:1（全序与装载序无关）");
    checkStr(probe({QStringLiteral("a.ERB"), QStringLiteral("z.ERB")}, QStringLiteral("shArEd")),
             QStringLiteral("a.ERB:1"), "混合大小写查询同解（索引键大写折叠）");
}

// ---- c) 找不到标签 ---------------------------------------------------------
static void testC() {
    qDebug() << "\n5) c) 找不到 $ 标签：进入错误状态且位置不变";
    Harness h;
    h.loadAll({QStringLiteral("a.ERB"), QStringLiteral("b.ERB"), QStringLiteral("h.ERB")});
    h.table.markLoadComplete();

    // 位置显式钉在 GOTO 那一行（b.ERB:11），jumped=true 表示这是执行落点。
    h.table.setPosition(QStringLiteral("b.ERB"), 11, /*jumped=*/true);
    h.positions.clear();
    h.errors.clear();
    const ExecState st = h.runner.runToCompletion();

    check(st == ExecState::Error, "GOTO NOPE -> ExecState::Error");
    check(h.state.getExecState() == ExecState::Error, "ProcessState 进入错误状态");
    // 一次失败只留一条有用的消息：GOTO 的具体消息之后，stepOnce 不再补发
    // 泛化的 "execution error"（旧实现会发两条，宿主显示最后一条时玩家只看到
    // "execution error"）。
    checkInt(int(h.errors.size()), 1, "恰好一条 errorOccurred（不补发泛化 execution error）");
    if (!h.errors.isEmpty()) {
        check(h.errors.first().startsWith(QStringLiteral("b.ERB:11: GOTO label not found: NOPE"))
                  && h.errors.first().endsWith(QStringLiteral("\n    GOTO NOPE")),
              "GOTO 错误包含实际位置与触发指令");
        check(!h.errors.contains(QStringLiteral("execution error")),
              "没有泛化的 \"execution error\"");
    }
    // 位置不变 = 一条 positionChanged 都没发（位置只能经由 setPosition/advance 改变）。
    check(h.positions.isEmpty(), "错误路径不发 positionChanged（位置不变）");
    checkInt(h.table.currentLine(), 11, "PC 仍停在 GOTO 那一行");
    checkStr(h.table.currentScript(), "b.ERB", "脚本不变");
    checkInt(h.table.depth(), 0, "没有压帧（GOTO 不产生返回地址）");
    checkInt(h.storage.getGlobalInt1DInCurrentFrame(QStringLiteral("M_AFTER"), 0), 0,
             "GOTO 的下一行没有执行");
}

// ---- e) 文件头段 ----------------------------------------------------------
static void testE() {
    qDebug() << "\n6) e) $ 在第一个 @ 之前（functionLine = -1）";
    Harness h;
    h.loadAll({QStringLiteral("a.ERB"), QStringLiteral("b.ERB"), QStringLiteral("h.ERB")});
    h.table.markLoadComplete();

    // 从文件头段 GOTO：段身份 -1，$HEADER 的 functionLine 也是 -1 -> 命中。
    h.table.setPosition(QStringLiteral("h.ERB"), 0, /*jumped=*/false);
    checkInt(h.table.currentFunctionSegment(), -1, "文件头段的段身份 = -1");
    h.positions.clear();
    check(h.runner.runToCompletion() == ExecState::Halt, "文件头段脚本正常结束");
    checkInt(h.storage.getGlobalInt1DInCurrentFrame(QStringLiteral("H_OUT"), 0), 7,
             "文件头段的 GOTO HEADER 命中了 $HEADER（行 1）");
    check(h.positions.contains(QStringLiteral("h.ERB:1")), "落点 = 行 1");
    check(h.errors.isEmpty(), "文件头段 GOTO 没有报错");

    // 从函数体内 GOTO 同一个名字：段 4 != -1 -> 不命中 -> 错误。
    Harness h2;
    h2.loadAll({QStringLiteral("a.ERB"), QStringLiteral("b.ERB"), QStringLiteral("h.ERB")});
    h2.table.markLoadComplete();
    h2.table.setEntryPoint(QStringLiteral("HEADERFN"));
    checkInt(h2.table.currentFunctionSegment(), 4, "进入 @HEADERFN 后段身份 = 4");
    h2.positions.clear();
    h2.errors.clear();
    check(h2.runner.runToCompletion() == ExecState::Error,
          "@HEADERFN 里 GOTO HEADER -> 错误（文件头段的 $ 不属于本段）");
    checkInt(int(h2.errors.size()), 1, "恰好一条 errorOccurred（不补发泛化 execution error）");
    check(!h2.errors.isEmpty()
              && h2.errors.first().contains(QStringLiteral("GOTO label not found: HEADER")),
          "错误消息含 \"GOTO label not found: HEADER\"");
    // 入口 @ 标签行会先 advance 到 GOTO 行（唯一一次位置变化），之后不再动。
    checkStr(h2.positions.join(QLatin1Char(',')), QStringLiteral("h.ERB:5"),
             "错误路径的位置轨迹只有「入口标签 -> GOTO 行」这一跳");
    checkInt(h2.table.currentLine(), 5, "PC 停在 GOTO 那一行（h.ERB:5）");
    checkInt(h2.storage.getGlobalInt1DInCurrentFrame(QStringLiteral("H_OUT"), 0), 0,
             "$HEADER 之后的 H_OUT 没有执行（没有跨段跳进文件头段）");
}

// ---- d) 装载顺序无关 ------------------------------------------------------
// 每一轮都把 a/b/h 三个脚本按给定顺序装载，跑同一批程序，把**全部**可观察值
// 拼成一个字符串。正序与逆序的结果必须逐字相同 —— 钉住「与 QHash / 装载序无关」。
static QString stateName(ExecState s) {
    switch (s) {
    case ExecState::Continue: return QStringLiteral("Continue");
    case ExecState::WaitInput: return QStringLiteral("WaitInput");
    case ExecState::WaitSystemInput: return QStringLiteral("WaitSystemInput");
    case ExecState::WaitEvent: return QStringLiteral("WaitEvent");
    case ExecState::Halt: return QStringLiteral("Halt");
    case ExecState::Error: return QStringLiteral("Error");
    }
    return QStringLiteral("?");
}

static QString roundSummary(const QStringList& order) {
    QStringList out;

    // a：两个函数各自的 GOTO 落点（用输出变量 + 位置轨迹双重观察）
    {
        Harness h;
        h.loadAll(order);
        h.table.markLoadComplete();
        h.table.setEntryPoint(QStringLiteral("ALPHA"));
        h.positions.clear();
        const ExecState s1 = h.runner.runToCompletion();
        const QString posA = h.positions.join(QLatin1Char(','));
        h.table.setEntryPoint(QStringLiteral("BETA"));
        h.positions.clear();
        const ExecState s2 = h.runner.runToCompletion();
        const QString posB = h.positions.join(QLatin1Char(','));
        out << QStringLiteral("a[%1|%2|%3|%4|%5|%6|%7|%8]")
                   .arg(h.storage.getGlobalInt1DInCurrentFrame(QStringLiteral("A_OUT"), 0))
                   .arg(h.storage.getGlobalInt1DInCurrentFrame(QStringLiteral("A_AFTER"), 0))
                   .arg(h.storage.getGlobalInt1DInCurrentFrame(QStringLiteral("B_OUT"), 0))
                   .arg(h.storage.getGlobalInt1DInCurrentFrame(QStringLiteral("B_AFTER"), 0))
                   .arg(stateName(s1), stateName(s2), posA, posB);
        out << QStringLiteral("aApi[%1|%2]")
                   .arg(h.table.firstGotoLabelPosition(QStringLiteral("a.ERB"), 0,
                                                       QStringLiteral("LOOP")))
                   .arg(h.table.firstGotoLabelPosition(QStringLiteral("a.ERB"), 6,
                                                       QStringLiteral("LOOP")));
    }

    // b：同函数重复声明 -> 具体行号 + 执行结果
    {
        Harness h;
        h.loadAll(order);
        h.table.markLoadComplete();
        h.table.setEntryPoint(QStringLiteral("DUPFN"));
        h.positions.clear();
        const ExecState s = h.runner.runToCompletion();
        out << QStringLiteral("b[%1|%2|%3|%4|%5|%6]")
                   .arg(h.storage.getGlobalInt1DInCurrentFrame(QStringLiteral("D_OUT"), 0))
                   .arg(h.storage.getGlobalInt1DInCurrentFrame(QStringLiteral("D_AFTER"), 0))
                   .arg(stateName(s))
                   .arg(h.table.firstGotoLabelPosition(QStringLiteral("b.ERB"), 0,
                                                       QStringLiteral("DUP")))
                   .arg(h.positions.join(QLatin1Char(',')))
                   .arg(decls(h.table, QStringLiteral("DUP")).size());
    }

    // e：文件头段命中 + 函数体内不命中
    {
        Harness h;
        h.loadAll(order);
        h.table.markLoadComplete();
        h.table.setPosition(QStringLiteral("h.ERB"), 0, /*jumped=*/false);
        h.positions.clear();
        const ExecState s = h.runner.runToCompletion();
        out << QStringLiteral("eHit[%1|%2|%3|%4|%5]")
                   .arg(h.storage.getGlobalInt1DInCurrentFrame(QStringLiteral("H_OUT"), 0))
                   .arg(stateName(s))
                   .arg(h.positions.join(QLatin1Char(',')))
                   .arg(h.table.firstGotoLabelPosition(QStringLiteral("h.ERB"), -1,
                                                       QStringLiteral("HEADER")))
                   .arg(h.table.firstGotoLabelPosition(QStringLiteral("h.ERB"), 4,
                                                       QStringLiteral("HEADER")));
    }
    {
        Harness h;
        h.loadAll(order);
        h.table.markLoadComplete();
        h.table.setEntryPoint(QStringLiteral("HEADERFN"));
        h.positions.clear();
        const ExecState s = h.runner.runToCompletion();
        out << QStringLiteral("eMiss[%1|%2|%3]")
                   .arg(stateName(s))
                   .arg(h.table.currentLine())
                   .arg(h.errors.isEmpty() ? QStringLiteral("<none>") : h.errors.first());
    }

    return out.join(QLatin1Char(' '));
}

static void testD() {
    qDebug() << "\n7) d) 装载顺序无关：正序 / 逆序 loadScript 的可观察值逐字相同";

    const QStringList forwardOrder = {QStringLiteral("a.ERB"), QStringLiteral("b.ERB"),
                                      QStringLiteral("h.ERB")};
    QStringList reversedOrder = forwardOrder;
    std::reverse(reversedOrder.begin(), reversedOrder.end());

    const QString forward = roundSummary(forwardOrder);
    const QString backward = roundSummary(reversedOrder);

    // 先钉住正序那一轮的具体值，避免「两轮一致地错」也算通过。
    checkStr(forward,
             QStringLiteral("a[10|0|20|0|Halt|Halt|a.ERB:1,a.ERB:3,a.ERB:4,a.ERB:5|"
                            "a.ERB:7,a.ERB:9,a.ERB:10,a.ERB:11] aApi[3|9] "
                            "b[1|0|Halt|3|b.ERB:1,b.ERB:3,b.ERB:4,b.ERB:5,b.ERB:8,b.ERB:9|2] "
                            "eHit[7|Halt|h.ERB:1,h.ERB:2,h.ERB:3|1|-1] "
                            "eMiss[Error|5|h.ERB:5: GOTO label not found: HEADER\n    GOTO HEADER]"),
             "正序装载：a/b/e 的全部断言值");
    checkStr(backward, forward, "逆序装载 -> 完全相同（与 QHash / 装载序无关）");
}

static void testStaticTransfersAfterReload() {
    Harness h;
    const QString main = QStringLiteral("main.ERB");
    const QString first = QStringLiteral("a.ERB");
    const QString second = QStringLiteral("b.ERB");
    h.load(main, {"@MAIN", "TRYCALL mIxEd(4)", "RESULT:1 = RESULT",
                  "GOTOFORM %\"Done\"%", "THROW should have jumped", "$DONE", "RETURN"});
    h.load(second, {"@MIXED(ARG)", "GOTO Go", "THROW should have jumped", "$GO", "RETURN ARG + 20"});
    h.load(first, {"@MIXED(ARG)", "RETURN ARG + 10"});
    h.table.markLoadComplete();
    const auto* call = h.table.lineAt(main, 1);
    check(call && call->staticCallBound && call->staticCallee()
              && call->staticCallee()->script == first,
          "静态调用按装载表选中胜出的声明");
    const auto* form = h.table.lineAt(main, 3);
    check(form && form->staticGotoLine == LogicalLine::kUnboundGoto, "FORM 跳转保留运行期目标");
    const auto* jump = h.table.lineAt(second, 1);
    check(jump && jump->staticGotoLine == 3, "GOTO 在装载期绑定段内行号");
    const auto run = [&](qint64 expected) {
        h.table.setEntryPoint(QStringLiteral("MAIN"));
        check(h.runner.runToCompletion() == ExecState::Halt && h.errors.isEmpty(),
              "调用及 FORM 跳转执行成功");
        checkInt(h.storage.getResult(1), expected, "执行当前获胜声明");
    };
    run(14);
    check(h.table.beginIncrementalLoad() && h.table.loadScript(first, QList<LogicalLine>{}),
          "撤销原先获胜的函数声明");
    h.table.markLoadComplete();
    run(24);
    check(h.table.beginIncrementalLoad() && h.table.loadScript(second, QList<LogicalLine>{}),
          "撤销所有可调用声明");
    h.table.markLoadComplete();
    call = h.table.lineAt(main, 1);
    check(call && call->staticCallBound && !call->staticCallee(), "静态 TRY 记录缺失");
    h.storage.setResult(0, 7);
    run(7);
}

static void testLiteralSelectAfterReload() {
    Harness h;
    const QString script = QStringLiteral("select.ERB");
    const auto load = [&](bool dynamic) {
        h.load(script, {"@MAIN", "SELECTCASE RESULTS",
            dynamic ? "CASE RESULTS:1" : "CASE \"字😀\", \"\"",
            "RETURN 10", "CASE \"字😀\"", "RETURN 20",
            "CASE \"A\"", "RETURN 30", "CASE \"b\"", "RETURN 40",
            "CASE \"c\"", "RETURN 50", "CASE \"d\"", "RETURN 60",
            "CASE \"e\"", "RETURN 70", "CASEELSE", "RETURN 80", "ENDSELECT"});
        h.table.markLoadComplete();
    };
    const auto expect = [&](const QString& value, int expected) {
        h.storage.setGlobalStr1D("RESULTS", 0, value, eravar::kGlobalScope);
        h.table.setEntryPoint(QStringLiteral("MAIN"));
        check(h.runner.runToCompletion() == ExecState::Halt && h.errors.isEmpty(),
              "SELECTCASE completes");
        checkInt(h.storage.getResult(0), expected, "SELECTCASE matches the first applicable arm");
    };
    load(false);
    const auto* sd = h.table.script(script);
    check(sd && sd->ir().stringCases(sd->ir().exit(1)), "large literal SELECTCASE has a load-time lookup");
    expect(QStringLiteral("字😀"), 10);
    expect(QString(), 10);
    expect(QStringLiteral("a"), 80);
    check(h.table.beginIncrementalLoad(), "reopen literal SELECTCASE script");
    load(true);
    sd = h.table.script(script);
    check(sd && !sd->ir().stringCases(sd->ir().exit(1)), "replacement with a dynamic CASE uses ordered evaluation");
    expect(QStringLiteral("字😀"), 20);
}

static void testRepeatWithLiveCountReference() {
    Harness h;
    const QString script = QStringLiteral("repeat-count-ref.ERB");
    h.load(script, {"@MAIN", "REPEAT 3", "CONTINUE", "REND", "RETURN COUNT & 3"});
    h.table.markLoadComplete();
    h.table.setEntryPoint(QStringLiteral("MAIN"));
    h.storage.setCount(0, 41);
    h.storage.setReference(QStringLiteral("COUNT"), QStringLiteral("OTHER"));
    check(h.runner.runToCompletion() == ExecState::Halt && h.errors.isEmpty(),
          "REPEAT resolves a COUNT reference installed after lowering");
    checkInt(h.storage.getResult(0), 3, "masked COUNT reads the referenced cell");
    checkInt(h.storage.getCount(0), 41, "REPEAT leaves the builtin cell alone when COUNT is rebound");
}

static void testIntegerSelectAfterReload() {
    Harness h;
    const QString script = QStringLiteral("integer-select.ERB");
    const auto load = [&](bool dynamic) {
        h.load(script, {"@MAIN", "LOCAL = 0", "SELECTCASE RESULT",
            dynamic ? "CASE LOCAL++" : "CASE 7, 4294967297", "RETURN 10",
            "CASE 7", "RETURN 20 + LOCAL", "CASE 0x8000000000000000", "RETURN 30",
            "CASEELSE", "RETURN 40", "ENDSELECT"});
        h.table.markLoadComplete();
        const auto* sd = h.table.script(script);
        check(sd && sd->ir().integerCaseTarget(sd->ir().exit(2), 0).has_value() == !dynamic,
              "only literal integer equality arms get a typed lookup");
    };
    const auto expect = [&](qint64 value, int expected) {
        h.storage.setResult(0, value);
        h.table.setEntryPoint(QStringLiteral("MAIN"));
        check(h.runner.runToCompletion() == ExecState::Halt && h.errors.isEmpty(),
              "integer SELECTCASE completes");
        checkInt(h.storage.getResult(0), expected, "integer CASE matches in source order");
    };
    load(false);
    expect(7, 10);
    expect(4294967297LL, 10);
    expect(std::numeric_limits<qint64>::min(), 30);
    expect(8, 40);
    check(h.table.beginIncrementalLoad(), "reopen literal integer SELECTCASE script");
    load(true);
    expect(7, 21);
    check(h.table.beginIncrementalLoad(), "replace dynamic CASE with a dense range");
    h.load(script, {"@MAIN", "LOCAL = 0", "SELECTCASE RESULT",
        "CASE -2, 0", "RETURN 10", "CASE 0, 1", "RETURN 20",
        "CASEELSE", "RETURN 40", "ENDSELECT"});
    h.table.markLoadComplete();
    const auto* dense = h.table.script(script);
    check(dense && dense->ir().exit(2).caseLookup == execution::CaseLookup::DenseInteger,
          "a compact integer range lowers to indexed targets");
    expect(-2, 10);
    expect(-1, 40);
    expect(0, 10);
    expect(1, 20);
    expect(std::numeric_limits<qint64>::max(), 40);
    expect(std::numeric_limits<qint64>::min(), 40);
}

static void testExecutableSsaAfterReload() {
    Harness h;
    const QString script = QStringLiteral("ssa-expression.ERB");
    const auto load = [&](const QString& assignment) {
        const QStringList source{
            "@MAIN", "LOCAL:0 = RESULT", "LOCAL:1 = 0", assignment,
            "IF LOCAL:0 < 0", "RETURN -1",
            "ELSEIF LOCAL:0 && ++LOCAL:1", "LOCAL:2 = LOCAL:2 + 10", "ENDIF",
            "WHILE LOCAL:1 < 2", "LOCAL:1++", "WEND",
            "RETURN LOCAL:2 * 10 + LOCAL:1",
            "@DIVZERO", "RESULT:2 = 0", "RESULT = (++RESULT:2) / RESULT:1", "RETURN",
        };
        check(h.table.loadScript(script, h.table.buildScriptAst(script, source)), "load SSA fixture");
        const auto* data = h.table.script(script);
        check(data && data->ir().expression(3) < 0, "unbound execution uses IR without SSA specialization");
        h.table.markLoadComplete();
        data = h.table.script(script);
        for (int pc : {3, 4, 6, 7, 9, 15})
            check(data && data->ir().expression(pc) >= 0, "bound row has an executable SSA value");
    };
    const auto expect = [&](int input, int expected) {
        h.storage.setResult(0, input);
        h.table.setEntryPoint(QStringLiteral("MAIN"));
        check(h.runner.runToCompletion() == ExecState::Halt && h.errors.isEmpty(), "SSA execution completes");
        checkInt(h.storage.getResult(0), expected, "SSA reads live values and takes only the selected operand");
    };
    load(QStringLiteral("LOCAL:2 = LOCAL:0 ? ++LOCAL:1 # 5"));
    expect(0, 52);
    expect(1, 112);
    check(h.table.beginIncrementalLoad(), "reopen executable SSA script");
    load(QStringLiteral("LOCAL:2 = LOCAL:0 + 7"));
    expect(0, 72);
    expect(1, 182);

    QStringList expressionErrors;
    const auto connection = QObject::connect(&h.evaluator, &ExpressionEvaluator::evaluationError,
        [&expressionErrors](const QString&, const QString& error) { expressionErrors.append(error); });
    h.storage.setResult(1, 0);
    h.table.setEntryPoint(QStringLiteral("DIVZERO"));
    check(h.runner.runToCompletion() == ExecState::Error, "SSA division stops the script on error");
    QObject::disconnect(connection);
    check(expressionErrors.contains(QStringLiteral("Division or remainder by zero")), "SSA reports division errors");
    checkInt(h.storage.getResult(2), 0, "zero divisor prevents the left operand's increment");
}

static void testIfLookahead() {
    const auto old = qgetenv("EMUERA_IF_LOOKAHEAD");
    const auto restore = qScopeGuard([&] {
        if (old.isNull()) qunsetenv("EMUERA_IF_LOOKAHEAD");
        else qputenv("EMUERA_IF_LOOKAHEAD", old);
    });
    qputenv("EMUERA_IF_LOOKAHEAD", "1");
    Harness h;
    const QString script = QStringLiteral("if-lookahead.ERB");
    QString sum = QStringLiteral("LOCAL:0");
    for (int i = 0; i < 6; ++i) sum = QStringLiteral("(%1 + %1)").arg(sum);
    const QString costly = sum + QStringLiteral(" == 64");
    const auto source = [&](const QString& condition) -> QStringList {
        return {"@MAIN", "LOCAL:0 = 1", "LOCAL:1 = 7", "LOCAL:1 += 1",
                QStringLiteral("IF ") + condition, "RETURN 10", "ENDIF", "RETURN 20"};
    };
    const auto load = [&](const QString& condition) {
        check(h.table.loadScript(script, h.table.buildScriptAst(script, source(condition))), "load IF lookahead fixture");
        h.table.markLoadComplete();
    };
    const auto start = [&] {
        h.table.setEntryPoint(QStringLiteral("MAIN"));
        h.state.setExecState(ExecState::Continue);
        check(h.runner.runSlice(3, 1000) == ExecState::Continue && h.table.currentLine() == 3,
              "reach the instruction after the planned launch row");
        check(ScriptRunnerIfLookaheadTest::launch(h.runner) == 2,
              "runner launches before executing the IF");
        check(QThreadPool::globalInstance()->waitForDone(5000), "finish launched worker before reaching IF");
    };
    const auto finish = [&](int expected) {
        check(h.runner.runToCompletion() == ExecState::Halt && h.errors.isEmpty(), "IF fixture runs to completion");
        checkInt(h.storage.getResult(0), expected, "IF uses the value valid at arrival");
    };

    load(costly);
    const auto& ir = h.table.script(script)->ir();
    const auto* plan = ir.ifLookahead(2);
    check(!ir.ifLookahead(1) && plan && plan->target == 4 && plan->reads.size() == 1,
          "IR schedules ahead of the IF and deduplicates identical cell reads");
    start();
    if (plan) {
        const auto inputs = plan->snapshot(h.storage, h.evaluator);
        check(inputs && plan->program->evaluate(*inputs) == true, "worker program produces the true predicate from its snapshot");
    }
    finish(10);
    start();
    h.storage.setLocalInt(0, 0);
    finish(20);

    auto* pool = QThreadPool::globalInstance();
    {
        QSemaphore release;
        const int savedThreads = pool->maxThreadCount();
        pool->setMaxThreadCount(1);
        pool->start([&release] { release.acquire(); });
        const auto restorePool = qScopeGuard([&] {
            release.release();
            pool->waitForDone();
            pool->setMaxThreadCount(savedThreads);
        });
        h.table.setEntryPoint(QStringLiteral("MAIN"));
        h.state.setExecState(ExecState::Continue);
        h.runner.runSlice(3, 1000);
        check(ScriptRunnerIfLookaheadTest::launch(h.runner) == -1, "a saturated pool does not queue speculative work");
        finish(10);
    }

    start();
    h.evaluator.setConstArrayChecker([](const QString& name, eravar::ScopeId) { return name == u"LOCAL"; });
    h.evaluator.setConstArrayProvider([](const QString&, int, eravar::ScopeId, QVariant& value) {
        value = QVariant::fromValue<qint64>(0);
        return true;
    });
    finish(20);
    h.evaluator.setTableConstProviders(h.table.variableTable());

    start();
    check(h.table.beginIncrementalLoad(), "reload while a prepared IF result exists");
    load(sum + QStringLiteral(" != 64"));
    // Resume inside the lookahead window without executing its new launch row.
    h.table.setPosition(script, 3, false);
    finish(20);

    check(h.table.beginIncrementalLoad(), "reload an IF with side effects");
    load(costly + QStringLiteral(" && ++LOCAL:1"));
    check(!h.table.script(script)->ir().hasIfLookaheads(), "IR excludes side effects even on a short-circuit operand");

    check(h.table.beginIncrementalLoad(), "reload an IF with a potentially invalid divisor");
    load(sum + QStringLiteral(" / (LOCAL:0 - 1)"));
    start();
    check(h.errors.isEmpty(), "speculative division reports nothing before arrival");
    check(h.runner.runToCompletion() == ExecState::Error && !h.errors.isEmpty(),
          "serial evaluation reports division by zero at IF");
}

static void testExecutionWithoutAst() {
    Harness h;
    const QString script = QStringLiteral("ir-lifetime.ERB");
    const QStringList source{
        "@MAIN", "CALL ADD_ONE(2)", "IF RESULT == 3", "WAIT",
        "RETURN ADD_TWO(RESULT)", "ENDIF", "RETURN -1",
        "@ADD_ONE(ARG)", "RETURN ARG + 1",
        "@ADD_TWO(ARG)", "#FUNCTION", "RETURNF ARG + 2",
    };
    check(h.table.loadScript(script, h.table.buildScriptAst(script, source)), "load IR lifetime fixture");
    h.table.markLoadComplete();
    auto* data = const_cast<ScriptData*>(h.table.script(script));
    if (!data) return;
    const QWeakPointer<ExpressionNode> expression = data->lines.at(2).condition;
    // The debugger and incremental loading normally retain the AST. Drop it
    // here to catch accidental reads through it and hidden ownership by IR.
    data->lines.clear();
    data->beforeOptimization.clear();
    check(expression.isNull(), "IR does not own the parsed condition");
    h.table.setEntryPoint(QStringLiteral("MAIN"));
    check(h.runner.runToCompletion() == ExecState::WaitInput, "IR reaches WAIT after CALL without AST");
    h.state.setExecState(ExecState::Continue);
    check(h.runner.runToCompletion() == ExecState::Halt && h.errors.isEmpty(), "IR resumes and calls a method without AST");
    checkInt(h.storage.getResult(0), 5, "IR retains call arguments and expression metadata");
}

int run_goto_label_lookup(int argc, char** argv) {
    QCoreApplication app(argc, argv);

    qDebug() << "GOTO label lookup (one index query)";
    qDebug() << "====================================";

    testFirstGotoLabelUnit();
    testTableAndExecution();
    testStaticTransfersAfterReload();
    testLiteralSelectAfterReload();
    testIntegerSelectAfterReload();
    testRepeatWithLiveCountReference();
    testExecutableSsaAfterReload();
    testIfLookahead();
    testExecutionWithoutAst();
    testSameNameAcrossScripts();
    testA();
    testB();
    testC();
    testE();
    testD();

    if (g_failures == 0) qDebug() << "\nALL PASSED";
    else qDebug() << "\nFAILURES:" << g_failures;
    return g_failures == 0 ? 0 : 1;
}
} // namespace

// ===========================================================================
// 原 test_jump_markings.cpp
// ===========================================================================
namespace jump_markings {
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
// test_jump_markings.cpp
//
// 验收物：标记区（ScriptData 上的跳转表）可以**脱离 EraParseTable / 解析器**
// 单独构建与查询。
//
// 做法：不用编译器，直接手搓 ScriptData —— LogicalLine 只需要 kind
//（Instruction / FunctionLabel / Null）与 functionName（大写指令名），
// 因为 buildJumpMarkings 只看这两项（isInstruction() 只判 kind）。
// 于是每条配对规则都能用「指令名序列」直接钉死：
//   IF/ELSEIF/ELSE/ENDIF、SIF、SELECTCASE、四种循环、TRYC/CATCH/ENDCATCH、
//   TRY*LIST/FUNC/ENDFUNC、跨函数清栈、幂等、nullptr。
// ---------------------------------------------------------------------------

// 删掉的三张整表副本（endifLines / elseLines / jumpToEnd）的恢复口径：
// 全部从运行期真正在用的 jumpTo / ifBranches 派生（见该头文件顶部的推导）。

static int g_failures = 0;

static void check(bool cond, const QString& what) {
    if (cond) qDebug().noquote() << "  [ok ]" << what;
    else { qDebug().noquote() << "  [FAIL]" << what; ++g_failures; }
}

// 指令名序列 -> ScriptData。
//   "IF" / "CASE" …  -> LineKind::Instruction（functionName = 大写指令名）
//   "@NAME"          -> LineKind::FunctionLabel（函数标签行）
//   "<null>"         -> LineKind::Null（空行/注释）
static ScriptData makeData(const QStringList& names) {
    ScriptData d;
    d.lines.reserve(names.size());
    for (const QString& n : names) {
        LogicalLine ll;
        if (n == QLatin1String("<null>")) {
            ll.kind = LineKind::Null;
        } else if (n.startsWith(QLatin1Char('@'))) {
            ll.kind = LineKind::FunctionLabel;
            ll.labelName = n.mid(1);
        } else {
            ll.kind = LineKind::Instruction;
            ll.functionName = n;
        }
        d.lines.append(ll);
    }
    return d;
}

static QString listText(const QList<int>& v) {
    QStringList parts;
    for (int x : v) parts << QString::number(x);
    return QStringLiteral("[") + parts.join(QLatin1Char(',')) + QStringLiteral("]");
}

// 第 3 项护栏：遍历**全部行**。凡 lines[i].jumpTo >= 0，目标行必须存在
// （0 <= t <= lines.size()，「= size」是脚本结束这个合法位置）且属于同一脚本。
// 行字段就是跳转事实的唯一一份，没有第二张表可漂移。
static void checkWellFormed(const ScriptData& d, const QString& tag) {
    QStringList bad;
    const int nBad = rebuild::countBadJumpTargets(d, &bad);
    check(nBad == 0, QString("%1：jumpTo >= 0 的行，目标行存在且属于同一脚本（遍历 %2 行）")
                         .arg(tag).arg(d.lines.size()));
    for (const QString& s : bad) qDebug().noquote() << "       " << s;
}

// 期望值比对，失败时把实际值打进消息（行号错了要能一眼看出差多少）。
static void checkInt(int actual, int expected, const QString& what) {
    check(actual == expected,
          QString("%1 = %2（期望 %3）").arg(what).arg(actual).arg(expected));
}

static void checkList(const QList<int>& actual, const QList<int>& expected, const QString& what) {
    check(actual == expected,
          QString("%1 = %2（期望 %3）").arg(what, listText(actual), listText(expected)));
}

int run_jump_markings(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);
    qDebug() << "Jump markings (free functions over ScriptData)";
    qDebug() << "=============================================";

    // ---- 1) IF / ELSEIF / ELSE / ENDIF ----
    {
        qDebug() << "\n[1] IF / ELSEIF / ELSE / ENDIF";
        ScriptData d = makeData({"IF", "NOP", "ELSEIF", "NOP", "ELSE", "NOP", "ENDIF", "NOP"});
        jumpmark::buildJumpMarkings(d);
        // 「IF/SIF 行 -> ENDIF+1」现在从 jumpTo 因果地重建（不再有第二份副本）
        checkInt(rebuild::endifLines(d).value(0, -1), 7, "endifLines(IF) <- jumpTo");
        checkInt(rebuild::endifLines(d).value(2, -1), 7, "endifLines(ELSEIF) <- jumpTo");
        checkInt(rebuild::endifLines(d).value(4, -1), 7, "endifLines(ELSE) <- jumpTo");
        checkInt(d.lines[0].jumpTo, 7, "lines[IF].jumpTo 指向 ENDIF 之后那一行");
        checkInt(rebuild::elseLines(d).value(0, -1), 2, "elseLines(IF) <- ifBranches 链");
        checkInt(rebuild::elseLines(d).value(2, -1), 4, "elseLines(ELSEIF) <- ifBranches 链");
        checkList(d.ifBranches.value(0), {2, 4}, "lines.ifBranches[IF]");
        checkInt(jumpmark::jumpTarget(&d, 0), 7, "jumpTarget(IF)");
        checkInt(jumpmark::jumpTarget(&d, 2), 7, "jumpTarget(ELSEIF)");
        checkInt(jumpmark::jumpTarget(&d, 4), 7, "jumpTarget(ELSE)");
        check(d.lines[0].jumpTo == 7 && d.lines[2].jumpTo == 7 && d.lines[4].jumpTo == 7,
              "lines[i].jumpTo 与 jumpTo 表同步（IF/ELSEIF/ELSE = 7）");
        checkWellFormed(d, "IF/ELSEIF/ELSE");
    }

    // ---- 2) SIF：跳过下一行（Null 行要继续往后找）----
    {
        qDebug() << "\n[2] SIF";
        ScriptData d = makeData({"SIF", "<null>", "<null>", "NOP", "NOP"});
        jumpmark::buildJumpMarkings(d);
        checkInt(jumpmark::jumpTarget(&d, 0), 4, "jumpTarget(SIF)（跨过 2 个 Null 行）");
        checkInt(rebuild::elseLines(d).value(0, -1), 4, "elseLines(SIF) == jumpTo（跳过下一行）");
        checkInt(d.lines[0].jumpTo, 4, "lines[SIF].jumpTo");
        checkInt(d.lines[1].lineIndex, 1, "lines[1].lineIndex 显式赋值");
        checkInt(d.lines[1].nextLine, 2, "lines[1].nextLine 显式赋值");
        checkInt(d.lines[4].nextLine, -1, "最后一行 nextLine 保持 -1");

        ScriptData tail = makeData({"SIF", "<null>", "NOP"});
        jumpmark::buildJumpMarkings(tail);
        checkInt(jumpmark::jumpTarget(&tail, 0), 3, "jumpTarget(SIF 在末尾)= lines.size()");
        checkWellFormed(tail, "SIF 在末尾");
    }

    // ---- 3) SELECTCASE / CASE / CASEELSE / ENDSELECT ----
    {
        qDebug() << "\n[3] SELECTCASE";
        ScriptData d = makeData({"SELECTCASE", "CASE", "NOP", "CASEELSE", "NOP", "ENDSELECT", "NOP"});
        jumpmark::buildJumpMarkings(d);
        checkList(d.ifBranches.value(0), {1, 3}, "lines.ifBranches[SELECTCASE]（= CASE 行）");
        checkInt(jumpmark::jumpTarget(&d, 1), 6, "jumpTarget(CASE) = ENDSELECT+1");
        checkInt(jumpmark::jumpTarget(&d, 3), 6, "jumpTarget(CASEELSE) = ENDSELECT+1");
        checkInt(jumpmark::jumpTarget(&d, 0), 6, "jumpTarget(SELECTCASE) = ENDSELECT+1");
        // 旧 jumpToEnd[SELECTCASE] = ENDSELECT 行：现在由 jumpTo-1 反推出同一行，
        // 并核对那一行确实是 ENDSELECT（副本去掉后必须挡住「差一行」的错误）
        checkInt(rebuild::jumpToEnd(d).value(0, -1), 5, "jumpToEnd(SELECTCASE) <- jumpTo-1");
        check(d.lines[5].isInstruction() && d.lines[5].functionName == "ENDSELECT",
              "jumpTo-1 落点就是 ENDSELECT 行");
        check(d.lines[1].jumpTo == 6 && d.lines[3].jumpTo == 6 && d.lines[0].jumpTo == 6,
              "lines[i].jumpTo 与 jumpTo 表同步（CASE/CASEELSE/SELECTCASE = 6）");
        checkWellFormed(d, "SELECTCASE");
    }

    // ---- 4) 四种循环：loopEndLines（运行期读）/ jumpToEnd（重建）/ 回边 ----
    {
        qDebug() << "\n[4] REPEAT/REND、WHILE/WEND、FOR/NEXT、DO/LOOP";
        struct LoopCase { const char* start; const char* end; };
        const LoopCase cases[] = {
            {"REPEAT", "REND"}, {"WHILE", "WEND"}, {"FOR", "NEXT"}, {"DO", "LOOP"},
        };
        for (const LoopCase& c : cases) {
            ScriptData d = makeData({QString::fromLatin1(c.start), "NOP",
                                     QString::fromLatin1(c.end), "NOP"});
            jumpmark::buildJumpMarkings(d);
            const QString tag = QStringLiteral("%1/%2")
                                    .arg(QString::fromLatin1(c.start),
                                         QString::fromLatin1(c.end));
            checkInt(d.loopEndLines.value(0, -1), 2, tag + " loopEndLines[起点]");
            checkInt(rebuild::jumpToEnd(d).value(0, -1), 2, tag + " jumpToEnd[起点] <- 回边");
            checkInt(jumpmark::jumpTarget(&d, 2), 0, tag + " 回边 jumpTarget(终点)");
            checkInt(d.lines[2].jumpTo, 0, tag + " lines[终点].jumpTo");
            check(d.lines[2].isInstruction() && rebuild::isLoopCloserName(d.lines[2].functionName),
                  tag + " jumpTo 目标行就是那个收尾指令");
            checkWellFormed(d, tag);
        }
    }

    // ---- 5) TRYC / CATCH / ENDCATCH（含「没有 CATCH 的 TRYC」）----
    {
        qDebug() << "\n[5] TRYC / CATCH / ENDCATCH";
        ScriptData d = makeData({"TRYCCALL", "NOP", "CATCH", "NOP", "ENDCATCH"});
        jumpmark::buildJumpMarkings(d);
        checkInt(jumpmark::catchTarget(&d, 0), 2, "catchTarget(TRYCCALL)");
        checkInt(jumpmark::endCatchTarget(&d, 2), 4, "endCatchTarget(CATCH)");

        // eraTW 的主流形态：TRYC* 没有 CATCH —— 不产生任何条目。
        ScriptData noCatch = makeData({"TRYCCALL", "NOP", "TRYCGOTO", "NOP"});
        jumpmark::buildJumpMarkings(noCatch);
        check(noCatch.catchLines.isEmpty() && noCatch.endCatchLines.isEmpty(),
              "没有 CATCH 的 TRYC* 不产生 catchLines/endCatchLines 条目");
    }

    // ---- 6) TRYCALLLIST / FUNC×n / ENDFUNC ----
    {
        qDebug() << "\n[6] TRYCALLLIST / FUNC / ENDFUNC";
        ScriptData d = makeData({"TRYCALLLIST", "FUNC", "FUNC", "FUNC", "ENDFUNC"});
        jumpmark::buildJumpMarkings(d);
        checkList(jumpmark::funcEntryLines(&d, 0), {1, 2, 3}, "funcEntryLines(列表行)（顺序）");
        checkInt(jumpmark::endFuncTarget(&d, 0), 4, "endFuncTarget(列表行)");
        checkList(d.funcEntries.value(0), {1, 2, 3}, "lines.funcEntries[列表行]");
        checkInt(d.endFuncLines.value(0, -1), 4, "lines.endFuncLines[列表行]");
    }

    // ---- 7) FunctionLabel 清空 5 个配对栈（跨函数不串）----
    {
        qDebug() << "\n[7] FunctionLabel 清空配对栈";
        ScriptData ifCase = makeData({"IF", "@F", "ENDIF"});
        jumpmark::buildJumpMarkings(ifCase);
        check(rebuild::endifLines(ifCase).isEmpty() && rebuild::jumpFields(ifCase).isEmpty()
                  && ifCase.ifBranches.isEmpty(),
              "IF 跨过 @label 不再与 ENDIF 配对");
        checkWellFormed(ifCase, "IF 跨 @label");

        ScriptData loopCase = makeData({"REPEAT", "@F", "REND"});
        jumpmark::buildJumpMarkings(loopCase);
        check(loopCase.loopEndLines.isEmpty() && rebuild::jumpToEnd(loopCase).isEmpty(),
              "REPEAT 跨过 @label 不再与 REND 配对");
        checkWellFormed(loopCase, "REPEAT 跨 @label");

        ScriptData selCase = makeData({"SELECTCASE", "@F", "ENDSELECT"});
        jumpmark::buildJumpMarkings(selCase);
        checkList(selCase.ifBranches.value(0), {}, "SELECTCASE 跨过 @label 不再与 ENDSELECT 配对");

        ScriptData catchCase = makeData({"TRYCCALL", "@F", "CATCH", "@G", "ENDCATCH"});
        jumpmark::buildJumpMarkings(catchCase);
        check(catchCase.catchLines.isEmpty() && catchCase.endCatchLines.isEmpty(),
              "TRYCCALL 跨过 @label 不再与 CATCH 配对");

        ScriptData listCase = makeData({"TRYCALLLIST", "@F", "FUNC", "ENDFUNC"});
        jumpmark::buildJumpMarkings(listCase);
        check(listCase.funcEntries.isEmpty() && listCase.endFuncLines.isEmpty(),
              "TRYCALLLIST 跨过 @label 不再与 ENDFUNC 配对");
    }

    // ---- 8) 幂等：连续 build 两次，7 张表逐表相等（外加 3 张重建表） ----
    {
        qDebug() << "\n[8] 幂等（重复构建不叠加）";
        ScriptData d = makeData({"IF", "<null>", "ELSE", "SIF", "NOP", "ENDIF",
                                 "SELECTCASE", "CASE", "CASEELSE", "ENDSELECT",
                                 "REPEAT", "REND", "WHILE", "WEND", "FOR", "NEXT",
                                 "DO", "LOOP",
                                 "TRYCCALL", "CATCH", "ENDCATCH",
                                 "TRYCALLLIST", "FUNC", "ENDFUNC",
                                 "@NEXT_FUNC", "IF", "ENDIF"});
        jumpmark::buildJumpMarkings(d);
        const ScriptData once = d;
        jumpmark::buildJumpMarkings(d);
        check(rebuild::endifLines(d) == rebuild::endifLines(once), "endifLines 两次构建相同（重建）");
        check(rebuild::elseLines(d) == rebuild::elseLines(once), "elseLines 两次构建相同（重建）");
        check(d.loopEndLines == once.loopEndLines, "loopEndLines 两次构建相同");
        check(rebuild::jumpFields(d) == rebuild::jumpFields(once), "jumpTo 两次构建相同");
        check(rebuild::jumpToEnd(d) == rebuild::jumpToEnd(once), "jumpToEnd 两次构建相同（重建）");
        check(d.ifBranches == once.ifBranches, "ifBranches 两次构建相同");
        check(d.catchLines == once.catchLines, "catchLines 两次构建相同");
        check(d.endCatchLines == once.endCatchLines, "endCatchLines 两次构建相同");
        check(d.endFuncLines == once.endFuncLines, "endFuncLines 两次构建相同");
        check(d.funcEntries == once.funcEntries, "funcEntries 两次构建相同");
        checkWellFormed(d, "幂等语料");
    }

    // ---- 9) nullptr：读侧全部 nullptr 安全 ----
    {
        qDebug() << "\n[9] nullptr 读侧";
        const ScriptData* none = nullptr;
        checkInt(jumpmark::jumpTarget(none, 0), -1, "jumpTarget(nullptr)");
        check(jumpmark::ifBranches(none, 0).isEmpty(), "ifBranches(nullptr) 为空");
        checkInt(jumpmark::catchTarget(none, 0), -1, "catchTarget(nullptr)");
        checkInt(jumpmark::endCatchTarget(none, 0), -1, "endCatchTarget(nullptr)");
        check(jumpmark::funcEntryLines(none, 0).isEmpty(), "funcEntryLines(nullptr) 为空");
        checkInt(jumpmark::endFuncTarget(none, 0), -1, "endFuncTarget(nullptr)");
        checkInt(jumpmark::loopEndTarget(none, 0), -1, "loopEndTarget(nullptr)");
    }

    // ---- 10) loopEndLines 的契约：唯一 opener -> closer 索引 ----
    //
    // 配对的两个方向各有读者，谁都不能删：
    //   * 开块 -> 收尾：ScriptData::loopEndLines（运行期 5 个读者：
    //     REPEAT / DO / WHILE ×2 / FOR 的入环与跳过、LoopFrame::endLine）；
    //   * 收尾 -> 开块：lines[closer].jumpTo 的回边。
    // 本段钉死两件事：
    //   ① 表必须**恰好**是回边的逆 —— 多一条、少一条、方向反了都要红；
    //   ② 用 jumpTo 反查会给错答案（多对一），所以这张表不能被「由 jumpTo
    //      派生」取代 —— loopEndTarget 注释里的判据就是第 ② 条。
    {
        qDebug() << "\n[10] loopEndLines == 「收尾指令回边」的逆（唯一反查索引）";
        // 四种循环嵌套：REPEAT > FOR > WHILE > DO 各自配对，互不串。
        ScriptData d = makeData({"REPEAT", "FOR", "WHILE", "DO",
                                 "LOOP", "WEND", "NEXT", "REND"});
        jumpmark::buildJumpMarkings(d);
        QHash<int, int> inverse;
        for (int i = 0; i < d.lines.size(); ++i) {
            const LogicalLine& ll = d.lines.at(i);
            if (!ll.isInstruction() || !rebuild::isLoopCloserName(ll.functionName)) continue;
            if (ll.jumpTo >= 0) inverse.insert(ll.jumpTo, i);
        }
        checkInt(inverse.size(), 4, "回边条数（四个收尾各一条）");
        check(d.loopEndLines == inverse,
              QStringLiteral("loopEndLines 逐项 == 回边求逆（表 %1 条 / 回边 %2 条）")
                  .arg(d.loopEndLines.size()).arg(inverse.size()));
        // 每个条目三件事同时成立：键是循环开块、值是**它要求的**收尾、回边指回键。
        int pairMismatch = 0;
        for (auto it = d.loopEndLines.constBegin(); it != d.loopEndLines.constEnd(); ++it) {
            const int opener = it.key();
            const int closer = it.value();
            const bool ok = opener >= 0 && opener < d.lines.size()
                && closer > opener && closer < d.lines.size()
                && d.lines.at(opener).isInstruction()
                && jumpmark::isLoopOpener(d.lines.at(opener).functionName)
                && d.lines.at(closer).isInstruction()
                && d.lines.at(closer).functionName
                       == jumpmark::requiredCloser(d.lines.at(opener).functionName)
                && jumpmark::jumpTarget(&d, closer) == opener
                && jumpmark::loopEndTarget(&d, opener) == closer;
            if (!ok) ++pairMismatch;
        }
        checkInt(pairMismatch, 0, "每个条目：开块/收尾名配对 + 回边指回开块");

        // ② 反查不唯一：IF 的 jumpTo（= ENDIF + 1）正好落在下一行的 REPEAT 上。
        ScriptData amb = makeData({"IF", "NOP", "ENDIF", "REPEAT", "NOP", "REND"});
        jumpmark::buildJumpMarkings(amb);
        checkInt(jumpmark::jumpTarget(&amb, 0), 3,
                 "IF(行 0) 的 jumpTo = 3（ENDIF + 1 正好是 REPEAT 开块行）");
        checkInt(jumpmark::jumpTarget(&amb, 2), -1, "ENDIF 自己没有 jumpTo（跳转在 IF/分支上）");
        QStringList pointingAtRepeat;
        for (int i = 0; i < amb.lines.size(); ++i) {
            if (jumpmark::jumpTarget(&amb, i) == 3) pointingAtRepeat << QString::number(i);
        }
        check(pointingAtRepeat == QStringList({"0", "5"}),
              QStringLiteral("「谁的 jumpTo 指向行 3」有两个答案 %1 = [IF, REND] -> 反查多对一")
                  .arg(pointingAtRepeat.join(QLatin1Char(','))));
        checkInt(jumpmark::loopEndTarget(&amb, 3), 5,
                 "loopEndTarget(REPEAT) = 5（只有配对表能回答；按 jumpTo 反查会拿到 IF）");
    }

    if (g_failures == 0) qDebug() << "\nALL PASSED";
    else qDebug() << "\nFAILURES:" << g_failures;
    return g_failures == 0 ? 0 : 1;
}
} // namespace

// ===========================================================================
// 原 test_structure_pairing.cpp
// ===========================================================================
namespace structure_pairing {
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
// test_structure_pairing.cpp —— 配对语法的**异常形态**护栏
//
// 每个夹具固定三件事（收敛前后都必须成立）：
//   ① 标记区（jumpmark::buildJumpMarkings）产出的表/哨兵值；
//   ② 结构检查（parsecheck::checkStructuresInScript）的诊断：**逐字** message
//      + 行号 + 产生顺序 + code/severity/effect；
//   ③ 运行期读取侧对「没有跳转目标」的处置（settle：jumpTarget 值 +
//      position::setPosition 的负数钳位 = 既有语义）。
//
// 这些形态在五语料里几乎不存在（五份 dump_warnings 里 0 条结构诊断），所以
// 「语料不变」不足以证明收敛没改判据 —— 这张表才是证据。
// ---------------------------------------------------------------------------


// 删掉的三张整表副本（endifLines / elseLines / jumpToEnd）的恢复口径：
// 全部从运行期真正在用的 jumpTo / ifBranches 派生。

static int g_failures = 0;

static void check(bool cond, const QString& what) {
    if (cond) qDebug().noquote() << "  [ok ]" << what;
    else { qDebug().noquote() << "  [FAIL]" << what; ++g_failures; }
}

// 指令名序列 -> ScriptData（每行带位置，诊断能定位）：
//   "IF"/"CASE" …  -> Instruction
//   "@NAME"        -> FunctionLabel
//   "$NAME"        -> GotoLabel
//   "<null>"       -> Null（空行/注释）
static ScriptData makeData(const QStringList& names) {
    static const QString kFile = QStringLiteral("T.ERB");
    ScriptData d;
    d.path = kFile;
    d.lines.reserve(names.size());
    for (int i = 0; i < names.size(); ++i) {
        const QString& n = names.at(i);
        LogicalLine ll;
        ll.position = ScriptPosition(kFile, i + 1, 1);
        if (n == QLatin1String("<null>")) {
            ll.kind = LineKind::Null;
        } else if (n.startsWith(QLatin1Char('@'))) {
            ll.kind = LineKind::FunctionLabel;
            ll.labelName = n.mid(1);
        } else if (n.startsWith(QLatin1Char('$'))) {
            ll.kind = LineKind::GotoLabel;
            ll.labelName = n.mid(1);
        } else {
            ll.kind = LineKind::Instruction;
            ll.functionName = n;
        }
        d.lines.append(ll);
    }
    return d;
}

// 第 3 项护栏（每个夹具都跑）：遍历**全部行**，凡 lines[i].jumpTo >= 0，
// 目标行必须存在（<= lines.size()）且属于同一脚本 —— 删副本时若把钳位/越界
// 那一侧一起改了，这里先红。行字段现在就是唯一一份跳转事实。
static void checkWellFormed(const ScriptData& d, const QString& tag) {
    QStringList bad;
    const int nBad = rebuild::countBadJumpTargets(d, &bad);
    check(nBad == 0, QString("%1：jumpTo >= 0 的行，目标行存在且属于同一脚本（遍历 %2 行）")
                         .arg(tag).arg(d.lines.size()));
    for (const QString& s : bad) qDebug().noquote() << "       " << s;
}

static ParseDiagnostics structureDiags(const ScriptData& d) {
    parsecheck::ParseIrView view;   // 这些夹具不含 RETURNF，不需要函数表
    ParseDiagnostics diags;
    parsecheck::checkStructuresInScript(view, d, diags);
    return diags;
}

// 构建 + 结构检查（装载期真实顺序：先建标记，结构检查读它）。
static ScriptData build(const QStringList& names, ParseDiagnostics* out = nullptr) {
    ScriptData d = makeData(names);
    jumpmark::buildJumpMarkings(d);
    checkWellFormed(d, names.join(QLatin1Char(' ')));
    if (!out) return d;
    *out = structureDiags(d);
    return d;
}

struct Expected {
    int line;            // 1 基（LogicalLine::position.lineNumber）
    const char* message; // 逐字
};

// ② 类断言：条数、顺序、行号、message 逐字、code/severity/effect。
static void expectDiags(const ParseDiagnostics& diags,
                        std::initializer_list<Expected> expected, const QString& tag) {
    const QList<ParseDiagnostic>& all = diags.all();
    const int n = int(expected.size());
    check(all.size() == n,
          QString("%1：诊断条数 = %2（得到 %3）").arg(tag).arg(n).arg(all.size()));
    int i = 0;
    for (const Expected& e : expected) {
        const QString what = QString("%1：第 %2 条").arg(tag).arg(i + 1);
        if (i >= all.size()) { check(false, what + QStringLiteral("（缺）")); ++i; continue; }
        const ParseDiagnostic& d = all.at(i);
        check(d.line == e.line && d.message == QString::fromUtf8(e.message),
              QString("%1 = 行 %2「%3」（得到 行 %4「%5」）")
                  .arg(what).arg(e.line).arg(QString::fromUtf8(e.message))
                  .arg(d.line).arg(d.message));
        check(d.code == QLatin1String(DiagCode::kStructure)
                  && d.severity == DiagSeverity::Error
                  && d.effect == DiagEffect::ReportOnly,
              what + QStringLiteral("：code=structure / severity=Error / effect=ReportOnly"));
        ++i;
    }
}

static QString listText(const QList<int>& v) {
    QStringList parts;
    for (int x : v) parts << QString::number(x);
    return QStringLiteral("[") + parts.join(QLatin1Char(',')) + QStringLiteral("]");
}

static void checkInt(int actual, int expected, const QString& what) {
    check(actual == expected,
          QString("%1 = %2（期望 %3）").arg(what).arg(actual).arg(expected));
}

static void checkList(const QList<int>& actual, const QList<int>& expected, const QString& what) {
    check(actual == expected,
          QString("%1 = %2（期望 %3）").arg(what, listText(actual), listText(expected)));
}

// ③ 类断言：读侧「没有目标」= -1（QHash 缺省），运行期由 setPosition 的负数
// 钳位回到行 0 —— 这是收敛**不改**的既有语义，钉在这里。
static void checkNoJumpRuntime() {
    PositionState st;
    st.script = QStringLiteral("T.ERB");
    st.line = 3;
    PositionEffects fx;
    ScriptView view;   // 不需要脚本表：setPosition 不查行数
    position::setPosition(st, view, QStringLiteral("T.ERB"), -1, /*jumped=*/false, fx);
    checkInt(st.line, 0, "运行期：setPosition(-1) 钳到行 0（「无跳转目标」的既有语义）");
}

int run_structure_pairing(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);
    qDebug() << "Structure pairing: anomaly fixtures (jump tables + diagnostics + runtime)";
    qDebug() << "======================================================================";

    // =====================================================================
    // IF 族
    // =====================================================================
    {
        qDebug() << "\n[IF]";
        // 缺 ENDIF：标记区什么都不产出；P 在函数末尾报在 IF 行。
        ParseDiagnostics p;
        ScriptData d = build({"IF", "NOP"}, &p);
        check(d.ifBranches.isEmpty() && rebuild::jumpFields(d).isEmpty() && rebuild::endifLines(d).isEmpty(),
              "IF 缺 ENDIF：ifBranches/jumpTo/endifLines 全空（静默丢弃）");
        checkInt(jumpmark::jumpTarget(&d, 0), -1, "IF 缺 ENDIF：jumpTarget(IF) = -1");
        expectDiags(p, {{1, "找不到与 IF 对应的 ENDIF"}}, "IF 缺 ENDIF");
        checkNoJumpRuntime();

        // 多 ENDIF：第二个被静默忽略。
        d = build({"IF", "NOP", "ENDIF", "ENDIF"}, &p);
        checkInt(jumpmark::jumpTarget(&d, 0), 3, "多 ENDIF：jumpTarget(IF) = 第一个 ENDIF+1");
        expectDiags(p, {{4, "ENDIF 语句没有对应的 IF"}}, "多 ENDIF");

        // ELSEIF 在 IF 之外：标记区不认；P 报「IF～ENDIFの外」。
        d = build({"ELSEIF", "NOP"}, &p);
        check(rebuild::jumpFields(d).isEmpty() && d.ifBranches.isEmpty(),
              "ELSEIF 在 IF 之外：jumpTo/ifBranches 为空");
        expectDiags(p, {{1, "在 IF～ENDIF 之外使用了 ELSEIF 语句"}}, "ELSEIF 在 IF 之外");

        // ELSE 重复：两份实现都**不报**（P 只认栈顶是 IF）；运行期第二个 ELSE
        // 成为第一个 ELSE 的下一分支。
        d = build({"IF", "NOP", "ELSE", "NOP", "ELSE", "NOP", "ENDIF"}, &p);
        checkList(d.ifBranches.value(0), {2, 4}, "ELSE 重复：ifBranches[IF] = [ELSE1, ELSE2]");
        checkInt(rebuild::elseLines(d).value(2, -1), 4, "ELSE 重复：elseLines[ELSE1] = ELSE2（ifBranches 链）");
        checkInt(jumpmark::jumpTarget(&d, 2), 7, "ELSE 重复：jumpTarget(ELSE1) = ENDIF+1");
        checkInt(jumpmark::jumpTarget(&d, 4), 7, "ELSE 重复：jumpTarget(ELSE2) = ENDIF+1");
        expectDiags(p, {}, "ELSE 重复（两实现都不报）");

        // SIF 后无行：标记区跳到 lines.size()（越过末尾 = 结束），P 报错。
        d = build({"SIF", "<null>"}, &p);
        checkInt(jumpmark::jumpTarget(&d, 0), 2, "SIF 后无行：jumpTarget(SIF) = lines.size() = 2");
        expectDiags(p, {{1, "SIF 语句没有下一行"}}, "SIF 后无行");
    }

    // =====================================================================
    // SELECTCASE 族
    // =====================================================================
    {
        qDebug() << "\n[SELECTCASE]";
        // 缺 ENDSELECT：CASE 行留下「待填」哨兵（jumpTo 表 -1 / 行字段 -2）。
        ParseDiagnostics p;
        // 收敛后占位哨兵已消除：未定型的分支**不进表**（既没有显式 -1 占位行，
        // 也没有 lines[].jumpTo = -2），「没配上」由 structureIssues 记录表达。
        ScriptData d = build({"SELECTCASE", "CASE", "NOP", "CASEELSE", "NOP"}, &p);
        checkInt(rebuild::jumpFields(d).value(1, 12345), 12345, "缺 ENDSELECT：jumpTo 表里没有 CASE1 的条目");
        checkInt(d.lines[1].jumpTo, -1, "缺 ENDSELECT：lines[CASE1].jumpTo 保持默认 -1（无 -2 哨兵）");
        check(d.structureIssues.size() == 1
                  && d.structureIssues.first().kind == StructureIssueKind::UnresolvedOpener,
              "缺 ENDSELECT：未解析事实在 structureIssues 里（UnresolvedOpener）");
        check(d.ifBranches.isEmpty(), "缺 ENDSELECT：ifBranches 为空（未定型）");
        checkInt(jumpmark::jumpTarget(&d, 1), -1, "缺 ENDSELECT：jumpTarget(CASE1) = -1");
        checkInt(jumpmark::jumpTarget(&d, 3), -1, "缺 ENDSELECT：jumpTarget(CASEELSE) = -1（无条目）");
        expectDiags(p, {{1, "找不到与 SELECTCASE 对应的 ENDSELECT"}},
                    "SELECTCASE 缺 ENDSELECT");

        // CASE 在 SELECTCASE 之外：标记区不认；P 报「SELECTCASE～ENDSELECTの外」。
        d = build({"CASE", "NOP"}, &p);
        check(rebuild::jumpFields(d).isEmpty(), "CASE 在 SELECTCASE 之外：jumpTo 为空");
        expectDiags(p, {{1, "在 SELECTCASE～ENDSELECT 之外使用了 CASE 语句"}},
                    "CASE 在 SELECTCASE 之外");

        // CASEELSE 重复：两实现都不报；两条都进 caseLines。
        d = build({"SELECTCASE", "CASE", "NOP", "CASEELSE", "NOP", "CASEELSE", "NOP",
                   "ENDSELECT"}, &p);
        checkList(d.ifBranches.value(0), {1, 3, 5}, "CASEELSE 重复：caseLines = [1,3,5]");
        checkInt(jumpmark::jumpTarget(&d, 5), 8, "CASEELSE 重复：jumpTarget(CASEELSE2) = ENDSELECT+1");
        expectDiags(p, {}, "CASEELSE 重复（两实现都不报）");
    }

    // =====================================================================
    // 四种循环
    // =====================================================================
    {
        qDebug() << "\n[loops]";
        struct One {
            const char* tag;
            QStringList lines;
            const char* message;   // P 的诊断（缺闭合 / 多余）
            bool atOpener;          // 诊断落在开块行（1）还是收尾行（2）
        };
        const One cases[] = {
            {"REPEAT 缺 REND", {"REPEAT", "NOP"}, "找不到与 REPEAT 对应的 REND", true},
            {"REND 多余", {"REND"}, "REND 语句没有对应的 REPEAT", true},
            {"WHILE 缺 WEND", {"WHILE", "NOP"}, "找不到与 WHILE 对应的 WEND", true},
            {"WEND 多余", {"WEND"}, "WEND 语句没有对应的 WHILE", true},
            {"FOR 缺 NEXT", {"FOR", "NOP"}, "找不到与 FOR 对应的 NEXT", true},
            {"NEXT 多余", {"NEXT"}, "NEXT 语句没有对应的 FOR", true},
            {"DO 缺 LOOP", {"DO", "NOP"}, "找不到与 DO 对应的 LOOP", true},
            {"LOOP 多余", {"LOOP"}, "LOOP 语句没有对应的 REPEAT", true},
        };
        for (const One& c : cases) {
            ParseDiagnostics p;
            ScriptData d = build(c.lines, &p);
            check(d.loopEndLines.isEmpty() && rebuild::jumpToEnd(d).isEmpty()
                      && rebuild::jumpFields(d).isEmpty(),
                  QString::fromUtf8(c.tag) + QStringLiteral("：标记区全空（静默丢弃）"));
            expectDiags(p, {{c.atOpener ? 1 : 2, c.message}}, QString::fromUtf8(c.tag));
        }

        // LOOP 与 WHILE 混配对：标记区不认（expected 不符），P 在 LOOP 行报错。
        ParseDiagnostics p;
        ScriptData d = build({"WHILE", "LOOP", "WEND"}, &p);
        // 标记区按族内栈顶判定：LOOP 期望 REPEAT 而栈顶是 WHILE -> 不配对；
        // 中间那个未配对的 LOOP 不阻止随后的 WEND 与 WHILE 配对。
        checkInt(d.loopEndLines.value(0, -1), 2, "WHILE/LOOP/WEND：loopEndLines[WHILE] = WEND");
        checkInt(jumpmark::jumpTarget(&d, 2), 0, "WHILE/LOOP/WEND：WEND 回边到 WHILE");
        checkInt(rebuild::jumpFields(d).value(1, 12345), 12345, "WHILE/LOOP/WEND：LOOP 行无 jumpTo 条目");
        expectDiags(p, {{2, "LOOP 语句没有对应的 REPEAT"}}, "WHILE/LOOP 混配");
    }

    // =====================================================================
    // TRYC / CATCH / ENDCATCH
    // =====================================================================
    {
        qDebug() << "\n[TRYC]";
        // 缺 ENDCATCH：P 报在 **TRYC 行**、名字已被改写成 CATCH。
        ParseDiagnostics p;
        ScriptData d = build({"TRYCCALL", "NOP", "CATCH", "NOP"}, &p);
        checkInt(jumpmark::catchTarget(&d, 0), 2, "缺 ENDCATCH：catchTarget(TRYC) = CATCH 行");
        checkInt(jumpmark::endCatchTarget(&d, 2), -1, "缺 ENDCATCH：endCatchTarget(CATCH) = -1");
        expectDiags(p, {{1, "找不到与 CATCH 对应的 ENDCATCH"}}, "TRYC 缺 ENDCATCH");

        // CATCH 重复：第二个 CATCH 标记区忽略；P 报「対応するTRYC系命令がありません」。
        d = build({"TRYCCALL", "CATCH", "CATCH", "ENDCATCH"}, &p);
        checkInt(jumpmark::catchTarget(&d, 0), 1, "CATCH 重复：catchTarget(TRYC) = CATCH1");
        checkInt(jumpmark::endCatchTarget(&d, 1), 3, "CATCH 重复：endCatchTarget(CATCH1) = ENDCATCH");
        checkInt(jumpmark::endCatchTarget(&d, 2), -1, "CATCH 重复：CATCH2 无配对");
        expectDiags(p, {{3, "没有对应的 TRYC 系命令"}}, "CATCH 重复");

        // ENDCATCH 多余。
        d = build({"ENDCATCH"}, &p);
        check(d.endCatchLines.isEmpty(), "ENDCATCH 多余：endCatchLines 为空");
        expectDiags(p, {{1, "ENDCATCH 语句没有对应的 CATCH"}}, "ENDCATCH 多余");

        // 嵌套（合法）：两份实现都配好。
        d = build({"TRYCCALL", "TRYCGOTO", "CATCH", "ENDCATCH", "CATCH", "ENDCATCH"}, &p);
        checkInt(jumpmark::catchTarget(&d, 0), 4, "嵌套：外层 TRYC -> CATCH(行 5)");
        checkInt(jumpmark::catchTarget(&d, 1), 2, "嵌套：内层 TRYGOTO -> CATCH(行 3)");
        checkInt(jumpmark::endCatchTarget(&d, 2), 3, "嵌套：内层 CATCH -> ENDCATCH");
        checkInt(jumpmark::endCatchTarget(&d, 4), 5, "嵌套：外层 CATCH -> ENDCATCH");
        expectDiags(p, {}, "TRYC 嵌套（合法）");

        // eraTW 主流形态：TRYC 没有 CATCH —— 标记区空、P 报「TRYCCALL に対応する CATCH」。
        d = build({"TRYCCALL", "NOP"}, &p);
        check(d.catchLines.isEmpty() && d.endCatchLines.isEmpty(), "无 CATCH 的 TRYCCALL：标记区空");
        expectDiags(p, {{1, "找不到与 TRYCCALL 对应的 CATCH"}}, "TRYC 无 CATCH");

        // TRYCALL 不是异常开块（eraTW 用了 288 次）：两实现都不管。
        d = build({"TRYCALL", "NOP"}, &p);
        check(d.catchLines.isEmpty(), "TRYCALL（非异常形态）：标记区空");
        expectDiags(p, {}, "TRYCALL 不是异常开块");
    }

    // =====================================================================
    // TRY*LIST / FUNC / ENDFUNC
    // =====================================================================
    {
        qDebug() << "\n[TRY*LIST]";
        ParseDiagnostics p;
        // 缺 ENDFUNC：标记区不产出（列表行没有 endFuncLines），P 报在列表行。
        ScriptData d = build({"TRYCALLLIST", "FUNC", "FUNC"}, &p);
        check(d.funcEntries.isEmpty() && d.endFuncLines.isEmpty(),
              "缺 ENDFUNC：funcEntries/endFuncLines 为空（FUNC 条目也不进表）");
        expectDiags(p, {{1, "找不到与 TRYCALLLIST 对应的 ENDFUNC"}},
                    "TRY*LIST 缺 ENDFUNC");

        // ENDFUNC 多余。
        d = build({"ENDFUNC"}, &p);
        check(d.endFuncLines.isEmpty(), "ENDFUNC 多余：endFuncLines 为空");
        expectDiags(p, {{1, "ENDFUNC 语句没有对应的 TRYCALLLIST"}}, "ENDFUNC 多余");

        // FUNC 在列表之外。
        d = build({"FUNC"}, &p);
        check(d.funcEntries.isEmpty(), "FUNC 在列表之外：funcEntries 为空");
        expectDiags(p, {{1, "FUNC 没有对应的 TRYCALLLIST 系命令"}}, "FUNC 在列表之外");

        // 体内非 FUNC 指令：标记区照旧只收 FUNC，P 报「使用できない命令」。
        d = build({"TRYJUMPLIST", "NOP", "FUNC", "ENDFUNC"}, &p);
        checkList(jumpmark::funcEntryLines(&d, 0), {2}, "体内 NOP：只收 FUNC 条目");
        expectDiags(p, {{2, "TRYJUMPLIST 语法中包含了不能使用的命令“NOP”"}},
                    "TRY*LIST 体内非法指令");

        // GOTOLIST 宽松别名同样收 FUNC。
        d = build({"GOTOLIST", "FUNC", "ENDFUNC"}, &p);
        checkList(jumpmark::funcEntryLines(&d, 0), {1}, "GOTOLIST 别名：funcEntries = [1]");
        expectDiags(p, {}, "GOTOLIST 别名");
    }

    // =====================================================================
    // 跨函数 / 组内嵌套（两实现的一致点与分歧点）
    // =====================================================================
    {
        qDebug() << "\n[cross-family]";
        ParseDiagnostics p;
        // 跨 @label：标记区清栈、P 在标签处收尾报未闭合。
        ScriptData d = build({"IF", "@F", "ENDIF"}, &p);
        check(rebuild::endifLines(d).isEmpty() && rebuild::jumpFields(d).isEmpty()
                  && d.ifBranches.isEmpty(),
              "IF 跨 @label：不配对");
        expectDiags(p, {{1, "找不到与 IF 对应的 ENDIF"},
                        {3, "ENDIF 语句没有对应的 IF"}}, "IF 跨 @label");

        // 交叉嵌套 IF / REPEAT / ENDIF / REND：
        //   标记区按「族内栈顶」各自配对（IF 与 REPEAT 都配上）；
        //   P 是**单一栈**：ENDIF 时栈顶是 REPEAT -> 报错且不弹 IF。
        d = build({"IF", "REPEAT", "ENDIF", "REND"}, &p);
        checkInt(jumpmark::jumpTarget(&d, 0), 3, "交叉嵌套：jumpTarget(IF) = ENDIF+1（标记区仍配对）");
        checkInt(jumpmark::jumpTarget(&d, 3), 1, "交叉嵌套：jumpTarget(REND) = REPEAT（标记区仍配对）");
        checkInt(d.loopEndLines.value(1, -1), 3, "交叉嵌套：loopEndLines[REPEAT] = REND");
        expectDiags(p, {{3, "ENDIF 语句没有对应的 IF"},
                        {1, "找不到与 IF 对应的 ENDIF"}},
                    "交叉嵌套 IF/REPEAT/ENDIF/REND");

        // SELECTCASE 分岐の外に命令。
        d = build({"SELECTCASE", "NOP", "CASE", "ENDSELECT"}, &p);
        checkList(d.ifBranches.value(0), {2}, "SELECTCASE 分岐前 NOP：caseLines = [2]");
        expectDiags(p, {{2, "命令“NOP”出现在 SELECTCASE 语法分支之外"}},
                    "SELECTCASE 分岐の外");
    }

    if (g_failures == 0) qDebug() << "\nALL PASSED";
    else qDebug() << "\nFAILURES:" << g_failures;
    return g_failures == 0 ? 0 : 1;
}
} // namespace

// ===========================================================================
// 原 test_static_targets.cpp
// ===========================================================================
namespace static_targets {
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
// 装载期「运行期跳转/调用目标」静态解析（对齐 C# ErbLoader.setJumpTo）。
//
// 目的：把「运行到那行才炸」的错误提前到装载期。口径与 C# 一致：
//   * 只对**常量目标**下结论（FORM 名 / %…% / [[Rename]] 一律跳过）
//   * TRY* 系（TRYCALL/TRYJUMP/…）语义就是「找不到就跳过」，不报
//   * CALLEVENT 目标缺失静默（引擎事件调用），不报
//   * CALL 走全库标签表，GOTO 走**本函数内**的 $标签
// 以及标签解析的空白容忍：`$ GOOUT` / `@ FOO` 的名字不含前导空白
// （C# 只 ShiftNext 掉符号，名字由 LexicalAnalyzer 读，它会跳空白）。
// ---------------------------------------------------------------------------


static int g_failures = 0;

static void check(bool cond, const QString& what) {
    if (cond) qDebug().noquote() << "  [ok ]" << what;
    else { std::fprintf(stderr, "[FAIL] %s\n", qPrintable(what)); ++g_failures; }
}

// 装载一组脚本并收尾，返回结构化诊断。
static ParseDiagnostics loadScripts(const QList<QPair<QString, QString>>& scripts) {
    ProcessState state;
    EraParseTable table(&state);
    for (const auto& script : scripts) {
        const AstResolver resolve = [&table](const QString& e) { return table.expressionAst(e); };
        const QStringList source = script.second.split(QLatin1Char('\n'));
        QList<LogicalLine> lines;
        for (int i = 0; i < source.size(); ++i)
            lines.append(AstBuilder::build(source.at(i), ScriptPosition(script.first, i + 1, 1), resolve));
        table.loadScript(script.first, lines);
    }
    table.markLoadComplete();
    return table.parseDiagnostics();
}

// 同 loadScripts，但接上 VariableStorage —— 数组边界检查要查 VariableSize
// 配置（默认表随 storage 构造就绪）。
static ParseDiagnostics loadScriptsWithStorage(
        const QList<QPair<QString, QString>>& scripts, VariableStorage* storage) {
    ProcessState state;
    EraParseTable table(&state);
    table.setVariableStorage(storage);
    for (const auto& script : scripts) {
        const AstResolver resolve = [&table](const QString& e) { return table.expressionAst(e); };
        const QStringList source = script.second.split(QLatin1Char('\n'));
        QList<LogicalLine> lines;
        for (int i = 0; i < source.size(); ++i)
            lines.append(AstBuilder::build(source.at(i), ScriptPosition(script.first, i + 1, 1), resolve));
        table.loadScript(script.first, lines);
    }
    table.markLoadComplete();
    return table.parseDiagnostics();
}

// 同上，但在收尾前先对表做配置（例如开启未被调用函数告警）。
static ParseDiagnostics loadScriptsWith(const QList<QPair<QString, QString>>& scripts,
                                       const std::function<void(EraParseTable&)>& configure) {
    ProcessState state;
    EraParseTable table(&state);
    for (const auto& script : scripts) {
        const AstResolver resolve = [&table](const QString& e) { return table.expressionAst(e); };
        const QStringList source = script.second.split(QLatin1Char('\n'));
        QList<LogicalLine> lines;
        for (int i = 0; i < source.size(); ++i)
            lines.append(AstBuilder::build(source.at(i), ScriptPosition(script.first, i + 1, 1), resolve));
        table.loadScript(script.first, lines);
    }
    configure(table);
    table.markLoadComplete();
    return table.parseDiagnostics();
}

static QList<ParseDiagnostic> withCode(const ParseDiagnostics& diagnostics, const QString& code) {
    QList<ParseDiagnostic> out;
    for (const ParseDiagnostic& d : diagnostics.all())
        if (d.code == code) out.append(d);
    return out;
}

int run_static_targets(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);
    qDebug() << "Static jump/call target resolution test";
    qDebug() << "======================================";

    qDebug() << "\n1) 标签名允许 '@'/'$' 后的前导空白（eraTW: `$ GOOUT`）";
    {
        const ParseDiagnostics d = loadScripts({
            {QStringLiteral("a.ERB"),
             QStringLiteral("@MAIN\nGOTO GOOUT\n$ GOOUT\nRETURN\n")}});
        check(withCode(d, DiagCode::kLabelNotFound).isEmpty(),
              "`$ GOOUT` 登记为 GOOUT，`GOTO GOOUT` 可解析");
        const ParseDiagnostics f = loadScripts({
            {QStringLiteral("b.ERB"), QStringLiteral("@ FOO\nGOTO BAR\n$ BAR\nRETURN\n")}});
        check(withCode(f, DiagCode::kLabelNotFound).isEmpty(), "`@ FOO` 的名字是 FOO（无前导空白）");
    }

    qDebug() << "\n2) CALL：常量目标必须存在（C# IsError）";
    {
        const ParseDiagnostics d = loadScripts({
            {QStringLiteral("a.ERB"), QStringLiteral("@MAIN\nCALL MISSING_FN\nRETURN\n")}});
        const auto hits = withCode(d, DiagCode::kLabelNotFound);
        check(hits.size() == 1, QString("CALL 目标缺失 -> 1 条诊断（得到 %1）").arg(hits.size()));
        if (!hits.isEmpty()) {
            check(hits.first().severity == DiagSeverity::Error, "严重度为 error");
            check(hits.first().line == 2, "定位到第 2 行");
            check(hits.first().message.contains(QStringLiteral("@MISSING_FN")), "消息含目标名");
        }
    }
    {
        const ParseDiagnostics d = loadScripts({
            {QStringLiteral("a.ERB"), QStringLiteral("@MAIN\nCALL LATER\nRETURN\n")},
            {QStringLiteral("b.ERB"), QStringLiteral("@LATER\nRETURN\n")}});
        check(withCode(d, DiagCode::kLabelNotFound).isEmpty(), "跨文件定义的 CALL 目标不报");
    }
    {
        const ParseDiagnostics d = loadScripts({
            {QStringLiteral("a.ERB"), QStringLiteral("@MAIN\nCALL GAMEOVER\nRETURN\n")}});
        const auto hits = withCode(d, DiagCode::kLabelNotFound);
        check(hits.size() == 1,
              QString("缺失的宿主名 GAMEOVER 仍按普通 CALL 报告（得到 %1 条）").arg(hits.size()));
        if (hits.size() == 1)
            check(hits.first().message.contains(QStringLiteral("@GAMEOVER")),
                  "GAMEOVER 缺失诊断含目标名");
    }

    qDebug() << "\n3) TRY* 系：目标缺失静默（运行期跳过）";
    {
        const ParseDiagnostics d = loadScripts({
            {QStringLiteral("a.ERB"),
             QStringLiteral("@MAIN\nTRYCALL MISSING_FN\nTRYJUMP MISSING_FN\n"
                            "TRYCALLFORM MISSING_%X%\nRETURN\n")}});
        check(withCode(d, DiagCode::kLabelNotFound).isEmpty(), "TRYCALL/TRYJUMP/TRYCALLFORM 均不报");
    }
    {
        const ParseDiagnostics d = loadScripts({
            {QStringLiteral("a.ERB"),
             QStringLiteral("@MAIN\nCALLFORM NAME_%ABL%_MENU\nJUMPFORM TAG_%X%\nRETURN\n")}});
        check(withCode(d, DiagCode::kLabelNotFound).isEmpty(), "FORM 动态名（含 %）不报");
    }

    qDebug() << "\n4) GOTO：常量 $标签必须在**本函数内**";
    {
        const ParseDiagnostics d = loadScripts({
            {QStringLiteral("a.ERB"), QStringLiteral("@MAIN\nGOTO NOWHERE\nRETURN\n")}});
        const auto hits = withCode(d, DiagCode::kLabelNotFound);
        check(hits.size() == 1, "GOTO 目标缺失 -> 报（当前函数内不存在）");
        if (!hits.isEmpty())
            check(hits.first().message.contains(QStringLiteral("$NOWHERE")), "消息含 $标签名");
    }
    {
        // 另一个函数里有同名 $标签：本函数内没有 -> 仍要报（C# GetLabelDollar 语义）
        const ParseDiagnostics d = loadScripts({
            {QStringLiteral("a.ERB"),
             QStringLiteral("@MAIN\nGOTO LOOP\nRETURN\n@OTHER\n$ LOOP\nRETURN\n")}});
        check(withCode(d, DiagCode::kLabelNotFound).size() == 1,
              "别的函数里的同名 $标签不算数");
    }
    {
        const ParseDiagnostics d = loadScripts({
            {QStringLiteral("a.ERB"),
             QStringLiteral("@MAIN\nGOTO LOOP\n$ LOOP\nRETURN\n@OTHER\nGOTO LOOP\n$ LOOP\nRETURN\n")}});
        check(withCode(d, DiagCode::kLabelNotFound).isEmpty(),
              "两个函数各自的同名 $标签各自解析");
    }

    qDebug() << "\n4b) GOTO 的归属是**段身份**（LabelRef::functionLine），不是函数名";
    {
        // 同名函数的**两份声明是两个段**：第二份里的 $X 不属于第一份。
        // 按函数名分组时这里会「找到 $X」而漏报，运行期却因段不同而失败。
        const ParseDiagnostics d = loadScripts({
            {QStringLiteral("a.ERB"),
             QStringLiteral("@F\n"      // 1 段 A（functionLine = 0）
                            "GOTO X\n"  // 2 段 A 内没有 $X -> 必须报
                            "RETURN\n"  // 3
                            "@F\n"      // 4 段 B（functionLine = 3，同名第二份声明）
                            "$X\n"      // 5 属于段 B
                            "GOTO X\n"  // 6 段 B 内 -> 不报
                            "RETURN\n")}});  // 7
        const auto hits = withCode(d, DiagCode::kLabelNotFound);
        check(hits.size() == 1,
              QString("同名 @F 第二份声明里的 $X 不能让第一份的 GOTO 静默（得到 %1 条）")
                  .arg(hits.size()));
        if (hits.size() == 1) {
            check(hits.first().line == 2, QString("诊断落在第 2 行（得到 %1）")
                                              .arg(hits.first().line));
            check(hits.first().message.contains(QStringLiteral("$X")), "消息含 $X");
            check(hits.first().severity == DiagSeverity::Error, "严重度为 error");
            check(hits.first().effect == DiagEffect::ReportOnly,
                  "effect = report-only（不置 line.isError，运行行为不变）");
        }
    }
    {
        // 不能过度收紧：同名函数的两份声明**各自**声明自己的 $X、各自 GOTO 它。
        const ParseDiagnostics d = loadScripts({
            {QStringLiteral("a.ERB"),
             QStringLiteral("@G\n"       // 1 段 A
                            "GOTO X\n"   // 2 段 A 有自己的 $X
                            "$X\n"       // 3
                            "RETURN\n"   // 4
                            "@G\n"       // 5 段 B
                            "GOTO X\n"   // 6 段 B 有自己的 $X
                            "$X\n"       // 7
                            "RETURN\n")}});  // 8
        check(withCode(d, DiagCode::kLabelNotFound).isEmpty(),
              "同名 @G 的两份声明各用各的 $X -> 一条诊断都不产生");
    }
    {
        // 文件头段（第一个 @ 之前，functionLine = -1）与函数体的段不同。
        const ParseDiagnostics d = loadScripts({
            {QStringLiteral("a.ERB"),
             QStringLiteral("$X\n"      // 1 文件头段（functionLine = -1）
                            "@H\n"      // 2
                            "GOTO X\n"  // 3 段不同 -> 必须报
                            "RETURN\n")}});  // 4
        const auto hits = withCode(d, DiagCode::kLabelNotFound);
        check(hits.size() == 1 && hits.first().line == 3,
              QString("文件头段的 $X 对函数体内的 GOTO 无效（得到 %1 条，行 %2）")
                  .arg(hits.size())
                  .arg(hits.isEmpty() ? -1 : hits.first().line));
    }
    {
        // 同一段内重复声明同一 $：first-wins 是既有口径，不算错。
        const ParseDiagnostics d = loadScripts({
            {QStringLiteral("a.ERB"),
             QStringLiteral("@I\n"       // 1
                            "GOTO X\n"   // 2 段内存在
                            "$X\n"       // 3
                            "RETURN\n"   // 4
                            "$X\n"       // 5 同段重复声明
                            "RETURN\n")}});  // 6
        check(withCode(d, DiagCode::kLabelNotFound).isEmpty(),
              "同一段内重复声明 $X -> 不报（first-wins）");
    }

    {
        // 段身份是**脚本内**的行号：另一个脚本里同名函数的同名段不算数。
        const ParseDiagnostics d = loadScripts({
            {QStringLiteral("a.ERB"),
             QStringLiteral("@F\n"        // 1 段 0（a.ERB 内没有 $X）
                            "GOTO X\n"    // 2 -> 必须报
                            "RETURN\n")}, // 3
            {QStringLiteral("b.ERB"),
             QStringLiteral("@F\n"        // 1 另一个脚本里的同名函数、同名段
                            "$X\n"        // 2
                            "RETURN\n")}});  // 3
        const auto hits = withCode(d, DiagCode::kLabelNotFound);
        check(hits.size() == 1 && hits.first().line == 2,
              QString("别脚本里同名函数同段的 $X 不算数（得到 %1 条，行 %2）")
                  .arg(hits.size())
                  .arg(hits.isEmpty() ? -1 : hits.first().line));
    }

    qDebug() << "\n5) CALLEVENT / BEGIN：C# 不做目标检查（缺失静默）";
    {
        const ParseDiagnostics d = loadScripts({
            {QStringLiteral("a.ERB"),
             QStringLiteral("@MAIN\nCALLEVENT EVENTNOBODY\nRETURN\n")}});
        check(withCode(d, DiagCode::kLabelNotFound).isEmpty(), "CALLEVENT 目标缺失不报");
    }

    qDebug() << "\n6) CALL 语句实参校验（对齐 C# ConvertArg 在 setJumpTo 里做的那次）";
    {
        const ParseDiagnostics d = loadScripts({
            {QStringLiteral("a.ERB"),
             QStringLiteral("@MAIN\nCALL T(1, 2)\nRETURN\n@T(ARG)\nRETURN\n")}});
        const auto hits = withCode(d, DiagCode::kArgCheck);
        check(hits.size() == 1 && hits.first().severity == DiagSeverity::Info
                  && hits.first().effect == DiagEffect::ReportOnly,
              "CALL 多余实参只报告 Info，调用仍有效");
    }
    {
        const ParseDiagnostics d = loadScripts({
            {QStringLiteral("a.ERB"),
             QStringLiteral("@MAIN\nCALL T(\"s\")\nRETURN\n@T(ARG)\nRETURN\n")}});
        const auto hits = withCode(d, DiagCode::kArgCheck);
        check(hits.size() == 1 && hits.first().message.contains(QStringLiteral("实得字符串")),
              "字符串实参 -> 整型形参 -> 报");
    }
    {
        const ParseDiagnostics d = loadScripts({
            {QStringLiteral("a.ERB"),
             QStringLiteral("@MAIN\nCALL T(1)\nRETURN\n@T(ARG)\nRETURN\n")}});
        check(withCode(d, DiagCode::kArgCheck).isEmpty(), "个数/类型都对 -> 不报");
    }
    {
        const ParseDiagnostics d = loadScripts({
            {QStringLiteral("a.ERB"),
             QStringLiteral("@MAIN\nCALL T\nRETURN\n@T\nRETURN\n")}});
        check(withCode(d, DiagCode::kArgCheck).isEmpty(), "无参调用无参函数 -> 不报");
    }
    {
        // REF 形参：省略 / 传字面量都要报（编译期就能确定运行必炸）
        const ParseDiagnostics d = loadScripts({
            {QStringLiteral("a.ERB"),
             QStringLiteral("@MAIN\nCALL R()\nCALL R(1)\nRETURN\n@R(FIX_A)\n#DIM REF FIX_A, 0\nRETURN\n")}});
        const auto hits = withCode(d, DiagCode::kArgCheck);
        check(hits.size() == 2, "REF 形参被省略/传字面量 -> 各报一条");
    }
    {
        // 目标带 %…%（运行期才知道名字）：C# 不判定，这里也不报
        const ParseDiagnostics d = loadScripts({
            {QStringLiteral("a.ERB"),
             QStringLiteral("@MAIN\nCALL T_%X%(1)\nRETURN\n@T_A(ARG)\nRETURN\n")}});
        check(withCode(d, DiagCode::kArgCheck).isEmpty(), "FORM 目标不判定实参");
    }

    qDebug() << "\n7) 结构/配对检查（对齐 C# nestCheck 的诊断部分）";
    {
        const ParseDiagnostics d = loadScripts({
            {QStringLiteral("a.ERB"), QStringLiteral("@MAIN\nIF 1\nPRINTL a\nRETURN\n")}});
        const auto hits = withCode(d, DiagCode::kStructure);
        check(hits.size() == 1 && hits.first().message.contains(QStringLiteral("ENDIF"))
              && hits.first().message.contains(QStringLiteral("找不到")),
              "IF 没有 ENDIF -> 报");
    }
    {
        const ParseDiagnostics d = loadScripts({
            {QStringLiteral("a.ERB"), QStringLiteral("@MAIN\nENDIF\nRETURN\n")}});
        check(withCode(d, DiagCode::kStructure).size() == 1, "孤立 ENDIF -> 报");
    }
    {
        const ParseDiagnostics d = loadScripts({
            {QStringLiteral("a.ERB"),
             QStringLiteral("@MAIN\nIF 1\nELSE\nENDIF\nRETURN\n")}});
        check(withCode(d, DiagCode::kStructure).isEmpty(), "配平的 IF/ELSE/ENDIF -> 不报");
    }
    {
        const ParseDiagnostics d = loadScripts({
            {QStringLiteral("a.ERB"), QStringLiteral("@MAIN\nBREAK\nRETURN\n")}});
        check(withCode(d, DiagCode::kStructure).size() == 1, "循环外 BREAK -> 报");
    }
    {
        const ParseDiagnostics d = loadScripts({
            {QStringLiteral("a.ERB"),
             QStringLiteral("@MAIN\nREPEAT 3\nBREAK\nREND\nRETURN\n")}});
        check(withCode(d, DiagCode::kStructure).isEmpty(), "循环内 BREAK -> 不报");
    }
    {
        // PRINTDATA 里可以连续放多个 DATALIST…ENDLIST（eraTW 的 CASINO.ERB）
        const ParseDiagnostics d = loadScripts({
            {QStringLiteral("a.ERB"),
             QStringLiteral("@MAIN\nPRINTDATAL\nDATALIST\nDATAFORM x\nENDLIST\n"
                            "DATALIST\nDATAFORM y\nENDLIST\nENDDATA\nRETURN\n")}});
        check(withCode(d, DiagCode::kStructure).isEmpty(), "PRINTDATA 内多个 DATALIST -> 不报");
    }
    {
        const ParseDiagnostics d = loadScripts({
            {QStringLiteral("a.ERB"), QStringLiteral("@MAIN\nSIF 1\nSIF 1\nPRINTL a\nRETURN\n")}});
        check(withCode(d, DiagCode::kStructure).size() == 1, "SIF 的次行又是 SIF -> 报");
    }
    {
        const ParseDiagnostics d = loadScripts({
            {QStringLiteral("a.ERB"), QStringLiteral("@MAIN\nRETURNF 1\nRETURN\n")}});
        check(withCode(d, DiagCode::kStructure).size() == 1, "#FUNCTION 之外 RETURNF -> 报");
    }
    {
        const ParseDiagnostics d = loadScripts({
            {QStringLiteral("a.ERB"),
             QStringLiteral("@F\n#FUNCTIONS\nRETURNF 1\n@MAIN\nPRINTV F()\nRETURN\n")}});
        const auto hits = withCode(d, DiagCode::kStructure);
        check(hits.size() == 1 && hits.first().message.contains(QStringLiteral("数值型")),
              "#FUNCTIONS 返回整型 -> 报类型不符");
    }
    {
        const ParseDiagnostics d = loadScripts({
            {QStringLiteral("a.ERB"),
             QStringLiteral("@MAIN\nPRINTDATAL\n$ POINT\nDATAFORM x\nENDDATA\nRETURN\n")}});
        check(withCode(d, DiagCode::kStructure).size() == 1, "PRINTDATA 内定义 $标签 -> 报");
    }

    qDebug() << "\n8) 可静态判定的运行期错误（字面量除零）";
    {
        // 常量被除数（10 / 0）由 3/6 的装载期求值判 RejectLine；6/6 只负责
        // 3/6 看不见的「除数字面 0、被除数含变量」形态。
        const ParseDiagnostics d = loadScripts({
            {QStringLiteral("a.ERB"),
             QStringLiteral("@MAIN\n#DIM FIX_Y\nPRINTV FIX_Y / 0\nPRINTV FIX_Y % 0\nRETURN\n")}});
        check(withCode(d, DiagCode::kStaticValue).size() == 2, "字面量除零 / 取模零 -> 各报一条");
    }
    {
        const ParseDiagnostics d = loadScripts({
            {QStringLiteral("a.ERB"),
             QStringLiteral("@MAIN\n#DIM FIX_Y\nFIX_Y = 2\nPRINTV 10 / FIX_Y\nRETURN\n")}});
        check(withCode(d, DiagCode::kStaticValue).isEmpty(), "除数是变量 -> 不判定");
    }

    qDebug() << "\n9) 未被调用的函数（默认关闭；开启后按 C# 判据）";
    {
        // 默认关闭：什么都不报
        const ParseDiagnostics d = loadScripts({
            {QStringLiteral("a.ERB"),
             QStringLiteral("@MAIN\nRETURN\n@LONELY\nRETURN\n")}});
        check(withCode(d, DiagCode::kNotCalled).isEmpty(), "默认（对齐 C# IGNORE）不报");
    }
    {
        const ParseDiagnostics d = loadScriptsWith({
            {QStringLiteral("a.ERB"),
             QStringLiteral("@SYSTEM_TITLE\nCALL USED\nRETURN\n@USED\nRETURN\n@LONELY\nRETURN\n")}},
            [](EraParseTable& t) { t.setFunctionNotCalledWarning(true); });
        const auto hits = withCode(d, DiagCode::kNotCalled);
        check(hits.size() == 1 && hits.first().message.contains(QStringLiteral("LONELY")),
              "开启后：没人调用的 @LONELY 报一条");
        check(!hits.first().message.contains(QStringLiteral("@USED")), "被 CALL 的函数不报");
    }
    {
        // CALLFORM 出现 -> 名字运行期才知道 -> 整体放弃（与 C# useCallForm 一致）
        const ParseDiagnostics d = loadScriptsWith({
            {QStringLiteral("a.ERB"),
             QStringLiteral("@SYSTEM_TITLE\nCALLFORM USED\nRETURN\n@USED\nRETURN\n@LONELY\nRETURN\n")}},
            [](EraParseTable& t) { t.setFunctionNotCalledWarning(true); });
        check(withCode(d, DiagCode::kNotCalled).isEmpty(), "有 CALLFORM -> 整体放弃该判定");
    }
    {
        // 作用域：只作**别的函数**私有声明的名字，在本函数里解析不到。
        // 对齐 C# IdentifierDictionary.ThrowException（privateDimList ->
        // IdentifierNotFoundCodeEE「変数"X"はこの関数中では定義されていません」）。
        const ParseDiagnostics d = loadScripts({
            {QStringLiteral("a.ERB"),
             QStringLiteral("@HOLDER\n"          // 1
                            "#DIM CONST SHADOW = 51\n"   // 2 HOLDER 的私有常量
                            "RETURN\n"          // 3
                            "@USER\n"           // 4
                            "CHECK = SHADOW\n"  // 5 别的函数 -> 报
                            "RETURN\n"          // 6
                            "@OWNER\n"          // 7
                            "#DIM CONST LOCAL_C = 7\n"   // 8
                            "CHECK = LOCAL_C\n"  // 9 自己的 -> 不报
                            "RETURN\n"          // 10
                            "@SKIPPER\n"        // 11
                            "GOTO DONE\n"       // 12 $标签不是变量 -> 不报
                            "$DONE\n"           // 13
                            "RETURN\n"          // 14
                            // 15-：原始文本实参的语句（ArgKind::Raw）里裸标识符是
                            // **字面字符串**（C# STR_ArgumentBuilder），不做变量解析
                            // —— 即使同名私有声明存在也不该报（eraMegaten 的
                            // `ALIGNMENT LEFT`/`SETCOLORBYNAME Red` 共 362 处）。
                            "@PIC\n"            // 15
                            "#DIMS RAW_LEFT\n"      // 16 LEFT 是内建方法名，改用合法变量名
                            "#DIMS Red\n"       // 17 Red 仍与原始文本颜色实参同名
                            "RETURN\n"          // 18
                            "@DRAWER\n"         // 19
                            "ALIGNMENT LEFT\n"  // 20 关键字，不是变量 -> 不报
                            "SETCOLORBYNAME Red\n"  // 21 颜色名 -> 不报
                            "RETURN\n")},       // 22
        });
        const auto hits = withCode(d, DiagCode::kIdentifierScope);
        check(hits.size() == 1,
              QString("跨函数引用别的函数的私有常量 -> 报一条（得到 %1）").arg(hits.size()));
        check(!hits.isEmpty() && hits.first().message.contains(QStringLiteral("SHADOW")),
              "诊断指向变量 SHADOW");
        check(!hits.isEmpty() && hits.first().line == 5,
              QString("诊断落在使用行（得到 %1，期望 5）")
                  .arg(hits.isEmpty() ? -1 : hits.first().line));
    }

    // ----------------------------------------------------------------------
    // 数组边界条件静态检查（第七轮：把「运行到才知道」的静默失败前移到装载期）。
    // 运行期对这些形态一律宽容（读 0 / 写忽略），不跑游戏完全发现不了；
    // C# 侧 ConstantData.cs 对常量下标是 ParserMediator.Warn + 运行期 CodeEE。
    // ----------------------------------------------------------------------
    qDebug() << "\n11) 数组边界：负常量下标（-1 是 UnaryOp(MINUS,Literal)，非折叠字面量）";
    {
        VariableStorage storage;
        const ParseDiagnostics d = loadScriptsWithStorage({
            {QStringLiteral("a.ERB"), QStringLiteral(
                "@MAIN\n"                     // 1
                "PRINTV UNDECL_BARE:(-1)\n"   // 2 -> 警告（未声明名；X:-1 整体解析失败另报）
                "PRINTV ITEM:(-1)\n"          // 3 -> 警告（系统 1D）
                "PRINTV CFLAG:0:(-1)\n"       // 4 -> 警告（角色系统变量元素位）
                "PRINTV UNDECL_OK:0\n"        // 5 界内不报
                "PRINTV ITEM:100\n")}},        // 6 界内不报
            &storage);
        const auto hits = withCode(d, DiagCode::kStaticValue);
        check(hits.size() == 3, QString("负下标 -> 3 条警告（得到 %1）").arg(hits.size()));
        check(hits.size() == 3 && hits.at(0).line == 2 && hits.at(1).line == 3
                  && hits.at(2).line == 4,
              "定位到使用行（2/3/4）");
        bool allWarn = true;
        for (const auto& h : hits) allWarn = allWarn && h.severity == DiagSeverity::Warning;
        check(allWarn, "严重度全为 warning（只诊断，不禁行）");
    }

    qDebug() << "\n12) 数组边界：系统变量尺寸（VariableSize 默认表；*NAME 名表除外）";
    {
        VariableStorage storage;
        const ParseDiagnostics d = loadScriptsWithStorage({
            {QStringLiteral("a.ERB"), QStringLiteral(
                "@MAIN\n"                    // 1
                "PRINTV ITEM:5000\n"         // 2 -> 警告（ITEM 尺寸 1000）
                "PRINTV FLAG:20000\n"        // 3 -> 警告（FLAG 尺寸 10000）
                "PRINTV CFLAG:0:20000\n"     // 4 -> 警告（CFLAG 元素 10000）
                "PRINTFORM %STR:30000%\n"    // 5 -> 警告（STR 尺寸 20000）
                "PRINTFORM %ABLNAME:500%\n"  // 6 名表变量：真实尺寸=CSV 行数，不判上界
                "PRINTV ITEM:999\n"          // 7 界内不报
                "PRINTV A:0\n")}},           // 8 界内不报
            &storage);
        const auto hits = withCode(d, DiagCode::kStaticValue);
        check(hits.size() == 4, QString("系统尺寸越界 -> 4 条警告（得到 %1）").arg(hits.size()));
        check(hits.size() == 4 && hits.at(0).line == 2 && hits.at(1).line == 3
                  && hits.at(2).line == 4 && hits.at(3).line == 5,
              "定位到使用行（2/3/4/5）");
    }

    qDebug() << "\n13) DT_COLUMN_OPTIONS 的 DEFAULT 表达式纳入装载期校验";
    {
        AstBuilder::registerExtensionStatement(QStringLiteral("DT_COLUMN_OPTIONS"));
        const ParseDiagnostics d = loadScripts({
            {QStringLiteral("a.ERB"), QStringLiteral(
                "@MAIN\n"                                            // 1
                "#DIM A2, 3, 3\n"                                    // 2
                "DT_COLUMN_OPTIONS \"T\", \"C\", DEFAULT, A2:1\n")},  // 3
        });
        // DEFAULT 表达式是运行期逐行求值的普通表达式：维数错误此前完全无诊断
        const auto hits = withCode(d, DiagCode::kArgCheck);
        check(hits.size() == 1,
              QString("DEFAULT 表达式维数错误 -> 1 条（得到 %1）").arg(hits.size()));
        check(!hits.isEmpty() && hits.first().line == 3, "定位到 DT_COLUMN_OPTIONS 行");
    }

    qDebug() << "\n14) FOR/REPEAT 计数器：循环值是「值」不是「下标」（FL3.8 标量计数器回归）";
    {
        // writeLoopCounter 语义：resolveIndices(计数器自身的固定下标) + 写循环值 ——
        // `FOR L_CNT, 0, 10` 写的是 L_CNT:0 = 0..9，不存在「越过尺寸 1」。
        // 第一版把循环值当成了下标，FL3.8 六处标量计数器全部误报 —— 此节锁死。
        // 计数器**自身的**常量下标越界仍要报（走上面的常量下标检查，计数器
        // 操作数也在 line.arguments 里）。
        VariableStorage storage;
        const ParseDiagnostics d = loadScriptsWithStorage({
            {QStringLiteral("a.ERB"), QStringLiteral(
                "@MAIN\n"                // 1
                "#DIM L_CNT\n"           // 2 标量计数器（第一版误报形态）
                "FOR L_CNT, 0, 10\n"      // 3 -> 不报
                "NEXT\n"                  // 4
                "FOR A, 0, 1500\n"        // 5 系统计数器大循环值 -> 不报
                "NEXT\n"                  // 6
                "REPEAT 1500\n"           // 7 COUNT 写的是 COUNT:0 -> 不报
                "REND\n"                  // 8
                "FOR A:1500, 0, 10\n"     // 9 -> 报：固定下标 1500 越过 A 的尺寸 1000
                "NEXT\n")}},              // 10
            &storage);
        const auto hits = withCode(d, DiagCode::kStaticValue);
        check(hits.size() == 1,
              QString("仅计数器自身固定下标越界报 1 条（得到 %1）").arg(hits.size()));
        check(hits.size() == 1 && hits.first().line == 9, "定位到第 9 行");
    }

    qDebug() << "\n15) 字面字符串下标：必须在常数名表中可解析（resolveIndex 否则必抛）";
    {
        QTemporaryDir csvDir;
        {
            QFile f(csvDir.filePath(QStringLiteral("TALENT.CSV")));
            if (f.open(QIODevice::WriteOnly | QIODevice::Text))
                f.write("ATTACK\nDEFENCE\n");   // ASCII 名字：绕开 CSV 编码猜测
        }
        ConstantTable ct;
        ct.loadCsvDirectory(csvDir.path(), false);
        check(ct.count(QStringLiteral("TALENT")) == 2,
              QString("常数名表装载（得到 %1 行）").arg(ct.count(QStringLiteral("TALENT"))));

        const auto loadWithNames = [&ct](const QString& source) {
            ProcessState state;
            EraParseTable table(&state);
            VariableStorage storage;
            table.setVariableStorage(&storage);
            table.setConstantTable(&ct);
            const AstResolver resolve = [&table](const QString& e) { return table.expressionAst(e); };
            const QStringList src = source.split(QLatin1Char('\n'));
            QList<LogicalLine> lines;
            for (int i = 0; i < src.size(); ++i)
                lines.append(AstBuilder::build(src.at(i), ScriptPosition(QStringLiteral("a.ERB"), i + 1, 1), resolve));
            table.loadScript(QStringLiteral("a.ERB"), lines);
            table.markLoadComplete();
            return table.parseDiagnostics();
        };

        const ParseDiagnostics ok = loadWithNames(QStringLiteral("@MAIN\n"
                           "PRINTV TALENT:0:\"ATTACK\"\n"));   // 攻撃 ✓ 表内
        check(withCode(ok, DiagCode::kStaticValue).isEmpty(),
              "表内名字下标 -> 不报（运行期映射到 0）");

        const ParseDiagnostics bad = loadWithNames(QStringLiteral("@MAIN\n"
                           "PRINTV TALENT:0:\"NOPE\"\n"));  // 未定義
        const auto badHits = withCode(bad, DiagCode::kStaticValue);
        check(badHits.size() == 1,
              QString("表外名字下标 -> 1 条（得到 %1）").arg(badHits.size()));
        check(!badHits.isEmpty() && badHits.first().severity == DiagSeverity::Error,
              "严重度为 error（运行到该行必抛，与除零同级）");
        check(!badHits.isEmpty() && badHits.first().message.contains(QStringLiteral("常数名表")),
              "消息说明原因（未在常数名表中定义）");

        // FORM 插值形态：%VAR:…% 的表达式里字符串下标同样要判（walkExpression
        // 会递归 StrForm parts）。用字符串变量（CSTR）—— %..% 是字符串插值，
        // 整型表达式会先命中既有的「FORM插值类型错误」，那是另一条检查。
        const ParseDiagnostics form = loadWithNames(QStringLiteral("@MAIN\n"
                           "PRINTFORM %CSTR:0:\"NOPE\"%\n"));
        check(withCode(form, DiagCode::kStaticValue).size() == 1,
              "FORM 插值内的表外名字下标 -> 1 条");

        const ParseDiagnostics plain = loadWithNames(QStringLiteral("@MAIN\n"
                           "#DIM ARR, 3\n"
                           "PRINTV ARR:\"x\"\n"));
        check(withCode(plain, DiagCode::kStaticValue).size() == 1,
              "无名字表的用户数组 + 字符串下标 -> 1 条（运行期同样必抛）");

        const ParseDiagnostics varsize = loadWithNames(QStringLiteral("@MAIN\n"
                           "#DIM ARR, 3\n"
                           "VARSIZE ARR:\"x\"\n"));
        check(withCode(varsize, DiagCode::kStaticValue).isEmpty(),
              "VARSIZE 只消费数组身份（下标被忽略）-> 不报");
    }

    qDebug() << "\n=============================";
    if (g_failures == 0) {
        qDebug() << "[SUCCESS] static target tests passed";
        return 0;
    }
    qDebug() << "[FAILURE]" << g_failures << "check(s) failed";
    return 1;
}
} // namespace

// ===========================================================================
// 原 test_portrait_flow.cpp
// ===========================================================================
namespace portrait_flow {


static int failures = 0;

static void check(bool ok, const QString& what) {
    if (ok) {
        qInfo().noquote() << "[PASS]" << what;
    } else {
        qCritical().noquote() << "[FAIL]" << what;
        ++failures;
    }
}

int run_portrait_flow(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);
    GraphicsStore::clearAll();

    // 自包含资源夹具：CSV 精灵和真实图片都必须在 setRoot 后可见。
    QTemporaryDir assets;
    check(assets.isValid(), QStringLiteral("建立静态资源夹具"));
    if (!assets.isValid()) return 1;
    const QString resources = assets.filePath(QStringLiteral("RESOURCES"));
    check(QDir().mkpath(resources), QStringLiteral("建立大写 RESOURCES 目录"));

    QImage part(4, 4, QImage::Format_ARGB32);
    part.fill(QColor(255, 0, 255, 255));
    const QString partPath = QDir(resources).filePath(QStringLiteral("part.webp"));
    // 某些 CI 的 Qt 没有 WEBP 编码插件；内容格式比扩展名更重要，读取端仍按
    // 资源文件解码，故用 PNG 内容保存为 .webp，避免测试依赖编码插件。
    check(part.save(partPath, "PNG"), QStringLiteral("写入图像夹具"));
    QFile atlas(QDir(resources).filePath(QStringLiteral("list.csv")));
    check(atlas.open(QIODevice::WriteOnly | QIODevice::Text),
          QStringLiteral("建立 CSV 图集清单"));
    if (atlas.isOpen()) {
        atlas.write(QByteArrayLiteral("UC7_顔,part.webp,0,0,4,4\n"));
        atlas.close();
    }

    ResourceImageProvider::setRoot(assets.path());
    check(ResourceImageProvider::hasResource(QStringLiteral("UC7_顔")),
          QStringLiteral("setRoot 后 SPRITECREATED(UC7_顔) 命中静态图集"));
    ResourceImageProvider provider;
    QSize providerSize;
    const QImage provided = provider.requestImage(QStringLiteral("UC7_顔"), &providerSize, QSize());
    check(!provided.isNull() && providerSize == QSize(4, 4),
          QStringLiteral("provider 返回 UC7_顔 的 4x4 图像"));
    check(!GraphicsStore::spriteImage(QStringLiteral("UC7_顔")).isNull(),
          QStringLiteral("GraphicsStore 可读取静态 UC7_顔"));

    VariableStorage storage;
    ProcessState state;
    EraParseTable table(&state);
    ExecutionEngine engine(&storage, nullptr);
    ExpressionEvaluator evaluator;
    ScriptRunner runner(&table, &engine, &state, &storage);
    table.setExpressionEvaluator(&evaluator);
    table.setVariableStorage(&storage);
    engine.setParseTable(&table);
    engine.setExpressionEvaluator(&evaluator);
    runner.setExpressionEvaluator(&evaluator);
    runner.setStepLimit(1000);

    QStringList errors;
    QObject::connect(&runner, &ScriptRunner::errorOccurred,
                     [&errors](const QString& message) {
                         errors.append(message);
                         qCritical().noquote() << "[SCRIPT ERROR]" << message;
                     });

    const QStringList source = {
        QStringLiteral("@MAIN"),
        QStringLiteral("GCREATE 7001, 4, 4"),
        QStringLiteral("GDRAWSPRITE 7001, \"UC7_顔\", 0, 0, 4, 4"),
        QStringLiteral("SPRITECREATE \"FACE_1\", 7001"),
        QStringLiteral("FACE_CREATED = SPRITECREATED(\"FACE_1\")"),
        QStringLiteral("PIXEL = GGETCOLOR(7001, 0, 0)"),
        QStringLiteral("CALL OVERLAY_GCREATE, 3000, \"UC7_顔\""),
        QStringLiteral("SPRITECREATE @\"颜绘{3000}\", 3000"),
        QStringLiteral("CALL OVERLAY_GCREATE, 2000, \"UC7_顔\""),
        QStringLiteral("SPRITECREATE @\"CUTIN{2000}\", 2000, 1, 0, 2, 3"),
        QStringLiteral("RETURN"),
        // 与恶魔女仆相同：不传画布尺寸，先查询静态精灵再推导尺寸并合成。
        QStringLiteral("@OVERLAY_GCREATE(GRAPHICS_ID, ARGS)"),
        QStringLiteral("#DIM DYNAMIC GRAPHICS_ID"),
        QStringLiteral("#DIM DYNAMIC GRAPHICS_WIDTH"),
        QStringLiteral("#DIM DYNAMIC GRAPHICS_HEIGHT"),
        QStringLiteral("#DIM DYNAMIC LCOUNT"),
        QStringLiteral("#DIM DYNAMIC SPLIT_COUNT"),
        QStringLiteral("#DIMS DYNAMIC SPLIT_STR, 10"),
        QStringLiteral("SPLIT ARGS, \"+\", SPLIT_STR"),
        QStringLiteral("SPLIT_COUNT = RESULT"),
        QStringLiteral("FOR LCOUNT, 0, SPLIT_COUNT"),
        QStringLiteral("IF SPRITECREATED(SPLIT_STR:LCOUNT)"),
        QStringLiteral("GRAPHICS_WIDTH = SPRITEWIDTH(SPLIT_STR:LCOUNT)"),
        QStringLiteral("GRAPHICS_HEIGHT = SPRITEHEIGHT(SPLIT_STR:LCOUNT)"),
        QStringLiteral("BREAK"),
        QStringLiteral("ENDIF"),
        QStringLiteral("NEXT"),
        QStringLiteral("SIF !GRAPHICS_WIDTH || !GRAPHICS_HEIGHT"),
        QStringLiteral("RETURN 0"),
        QStringLiteral("GCREATE GRAPHICS_ID, GRAPHICS_WIDTH, GRAPHICS_HEIGHT"),
        QStringLiteral("FOR LCOUNT, 0, SPLIT_COUNT"),
        QStringLiteral("GDRAWSPRITE GRAPHICS_ID, SPLIT_STR:LCOUNT, 0, 0, GRAPHICS_WIDTH, GRAPHICS_HEIGHT"),
        QStringLiteral("NEXT"),
        QStringLiteral("RETURN 1")
    };
    const auto built = table.buildScriptAst(QStringLiteral("portrait-flow"), source,
                                             QStringLiteral("portrait-flow.ERB"));
    check(table.loadScript(QStringLiteral("portrait-flow"), built),
          QStringLiteral("装载最小立绘合成脚本"));
    check(table.parseWarnings().isEmpty(),
          QStringLiteral("合成脚本无装载告警（%1）").arg(table.parseWarnings().join(" | ")));
    table.markLoadComplete();
    table.setEntryPoint(QStringLiteral("MAIN"));
    const ExecState result = runner.runToCompletion();

    const qint64 faceCreated = storage.getGlobalInt1DInCurrentFrame(QStringLiteral("FACE_CREATED"), 0);
    const qint64 pixel = storage.getGlobalInt1DInCurrentFrame(QStringLiteral("PIXEL"), 0);
    const QImage face = GraphicsStore::spriteImage(QStringLiteral("FACE_1"));
    check(result == ExecState::Halt,
          QStringLiteral("合成脚本运行到 Halt（state=%1，errors=%2）")
              .arg(int(result)).arg(errors.join(" | ")));
    check(errors.isEmpty(), QStringLiteral("合成脚本没有运行期异常"));
    check(faceCreated == 1 && GraphicsStore::spriteCreated(QStringLiteral("FACE_1")),
          QStringLiteral("SPRITECREATE 后 FACE_1 已创建（脚本值=%1）").arg(faceCreated));
    check(!face.isNull() && face.size() == QSize(4, 4),
          QStringLiteral("FACE_1 返回 4x4 运行期图像"));
    check(pixel != 0 && face.pixelColor(0, 0) == QColor(255, 0, 255, 255),
          QStringLiteral("GDRAWSPRITE 后像素非空（GGETCOLOR=%1，FACE_1[0,0]=%2）")
              .arg(pixel).arg(face.pixelColor(0, 0).name(QColor::HexArgb)));

    for (const QString& name : {QStringLiteral("颜绘3000"), QStringLiteral("CUTIN2000")}) {
        check(GraphicsStore::spriteCreated(name), name + QStringLiteral(" 脚本合成成功"));
        const QImage image = provider.requestImage(name, &providerSize, QSize());
        const QSize expected = name.startsWith(QStringLiteral("CUTIN")) ? QSize(2, 3) : QSize(4, 4);
        check(!image.isNull() && providerSize == expected,
              name + QStringLiteral(" provider 返回正确合成/裁切尺寸"));
        check(!image.isNull() && image.pixelColor(0, 0) == QColor(255, 0, 255, 255),
              name + QStringLiteral(" provider 返回真实合成像素"));
    }

    GraphicsStore::clearAll();
    ResourceImageProvider::setRoot(QString());
    if (failures == 0)
        qInfo() << "PASS portrait-flow: static resource -> GDRAWSPRITE -> FACE_1 -> provider pixels";
    else
        qCritical() << "portrait-flow failures:" << failures;
    return failures == 0 ? 0 : 1;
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
    failures += suite_flow::execution_chain::run_execution_chain(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_flow::control_flow::run_control_flow(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_flow::position_state::run_position_state(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_flow::goto_label_lookup::run_goto_label_lookup(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_flow::jump_markings::run_jump_markings(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_flow::structure_pairing::run_structure_pairing(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_flow::static_targets::run_static_targets(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_flow::portrait_flow::run_portrait_flow(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    return failures == 0 ? 0 : 1;
}
