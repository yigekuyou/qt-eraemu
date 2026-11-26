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
// suite_parse.cpp —— 「解析诊断」测试组（由 test/parse 各用例合并而来）
//
// 为什么是组而不是一文件一可执行：每个小用例都自带 QCoreApplication 与 main，
// 90 多个可执行文件既是注册表的噪声，也让 `ctest -R` 的粒度细到没有意义。
// 合并规则很窄，只为可机械核对而设：
//   * 每个用例原样保留自己的注释头与函数体，包进 `namespace suite_parse`；
//   * 原 `main` 改名 `run_<用例名>`，仍然各自创建/销毁 QCoreApplication
//     （Qt 允许顺序创建：未销毁前才禁止第二个实例）；
//   * 生成的 main 顺序调用，失败数相加后统一返回。
// 因此断言文本、夹具、失败信息与合并前逐字一致，只少了 90 多次进程启动。
//
// 成员：
//   test_era_parse_table.cpp
//   test_parse_table_ast.cpp
//   test_parse_checks.cpp
//   test_index_bounds.cpp
//   test_erb_preprocessor.cpp
//   test_diagnostic_limits.cpp
// ---------------------------------------------------------------------------
#include <QCoreApplication>
#include <QDebug>
#include <QStringList>
#include "ast/logical_line.h"
#include "process_state.h"
#include "era_parse_table.h"
#include "program_analysis.h"
#include <QString>
#include "ast/ast_builder.h"
#include "jump_markings_rebuild.h"
#include "variable_storage.h"
#include "ast/expression_lexer.h"
#include "ast/expression_parser.h"
#include "ast/expression_evaluator.h"
#include <QList>
#include "ast/parse_diagnostic.h"
#include "parse_checks.h"
#include <QVariant>
#include <optional>
#include "ast/expression_ast.h"
#include "ast/index_bounds.h"
#include "constant_table.h"
#include <QSet>
#include "erb_preprocessor.h"
#include <QDir>
#include "eraengine.h"
#include "parse_diagnostic.h"
#include "execution_engine.h"
#include "script_runner.h"
#include <QLoggingCategory>

namespace suite_parse {

// ===========================================================================
// 原 test_era_parse_table.cpp
// ===========================================================================
namespace era_parse_table {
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
// test_era_parse_table.cpp
//
// 任务 3 的验证：EraParseTable 的“位置区”。
//   - m_currentScript / m_currentLine(PC) / m_callStack / m_depth
//   - 位置变换槽：advance / jumpToLine / jumpToLabel / callLabel /
//     returnFromCall / setPosition / resetPosition
//   - 位置区信号：positionChanged / callStackChanged
//
// 不依赖 Qt Test，直接断言并在失败时返回非零退出码。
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

static LogicalLine makeLabel(const QString& label, int lineNo) {
    LogicalLine ll;
    ll.kind = LineKind::FunctionLabel;
    ll.labelName = label;
    ll.position = ScriptPosition("test.ERB", lineNo, 0);
    ll.raw = "@" + label;
    return ll;
}

static LogicalLine makeInstr(const QString& name, const QStringList& args, int lineNo) {
    LogicalLine ll;
    ll.kind = LineKind::Instruction;
    ll.functionName = name.toUpper();
    ll.position = ScriptPosition("test.ERB", lineNo, 0);
    for (const QString& a : args) {
        ll.arguments.append(Operand(a));
    }
    return ll;
}

int run_era_parse_table(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);

    qDebug() << "EraParseTable position-region test";
    qDebug() << "=================================";

    ProcessState state;
    EraParseTable table(&state);

    // ---- 信号计数 ----
    int positionChangedCount = 0;
    int maxDepth = 0;
    int lastDepth = -1;
    QObject::connect(&table, &EraParseTable::positionChanged,
                     [&](const QString&, int) { ++positionChangedCount; });
    QObject::connect(&table, &EraParseTable::callStackChanged,
                     [&](int depth) {
                         lastDepth = depth;
                         if (depth > maxDepth) maxDepth = depth;
                     });

    // ---- 只读区：装载两个脚本 ----
    QList<LogicalLine> main;
    main << makeLabel("MAIN", 0)
         << makeInstr("PRINT", {"\"main\""}, 1)
         << makeInstr("GOTO", {"SUB"}, 2)
         << makeLabel("SUB", 3)
         << makeInstr("RETURN", {}, 4);

    QList<LogicalLine> other;
    other << makeLabel("OTHER_ENTRY", 0)
          << makeInstr("PRINT", {"\"other\""}, 1);

    check(table.loadScript("main", main), "loadScript(\"main\")");
    check(table.loadScript("other", other), "loadScript(\"other\")");

    qDebug() << "\n1) entry point positions the PC";
    table.setEntryPoint("MAIN");
    check(table.currentScript() == "main", "currentScript == main");
    check(table.currentLine() == 0, QString("currentLine == 0 (got %1)").arg(table.currentLine()));
    check(table.depth() == 0, "depth == 0");
    check(table.hasPosition(), "hasPosition()");

    qDebug() << "\n2) advance() moves the PC";
    table.advance();
    check(table.currentLine() == 1, QString("currentLine == 1 (got %1)").arg(table.currentLine()));

    qDebug() << "\n3) jumpToLine() bounds checking";
    check(table.jumpToLine(4), "jumpToLine(4) ok");
    check(table.currentLine() == 4, "currentLine == 4");
    check(!table.jumpToLine(99), "jumpToLine(99) rejected");
    check(!table.jumpToLine(-1), "jumpToLine(-1) rejected");
    check(table.currentLine() == 4, "currentLine unchanged after rejected jumps");

    qDebug() << "\n4) jumpToLabel() within a script does not push";
    check(table.jumpToLabel("SUB"), "jumpToLabel(SUB) ok");
    check(table.currentLine() == 3, "currentLine == 3");
    check(table.depth() == 0, "depth still 0");

    qDebug() << "\n5) callLabel() pushes a frame and records return address";
    check(table.callLabel("SUB"), "callLabel(SUB) ok");
    check(table.depth() == 1, "depth == 1");
    check(table.currentLine() == 3, "currentLine == 3 (callee)");
    check(table.currentFrame().script == "main", "frame.script == main");
    check(table.currentFrame().returnLine == 4, "frame.returnLine == 4 (caller line + 1)");
    check(table.currentFrame().callLabel == "SUB", "frame.callLabel == SUB");

    qDebug() << "\n6) callLabel() across scripts";
    check(table.callLabel("OTHER_ENTRY"), "callLabel(OTHER_ENTRY) ok");
    check(table.currentScript() == "other", "switched to other");
    check(table.currentLine() == 0, "currentLine == 0 in other");
    check(table.depth() == 2, "depth == 2");
    check(table.callStack().size() == 2, "callStack().size() == 2");

    qDebug() << "\n7) returnFromCall() pops and restores position";
    check(table.returnFromCall(), "returnFromCall() #1");
    check(table.currentScript() == "main", "back to main");
    check(table.currentLine() == 4, "currentLine == 4 (return address)");
    check(table.depth() == 1, "depth == 1");

    check(table.returnFromCall(), "returnFromCall() #2");
    check(table.depth() == 0, "depth == 0");
    check(table.currentLine() == 4, "currentLine == 4");

    check(!table.returnFromCall(), "returnFromCall() on empty stack rejected");

    qDebug() << "\n8) resetPosition() clears the call stack and PC";
    table.advance();
    table.callLabel("SUB");
    table.resetPosition();
    check(table.currentLine() == 0, "currentLine == 0");
    check(table.depth() == 0, "depth == 0");
    check(table.callStack().isEmpty(), "callStack empty");

    qDebug() << "\n9) setPosition() switches script and line";
    table.setPosition("other", 1);
    check(table.currentScript() == "other", "currentScript == other");
    check(table.currentLine() == 1, "currentLine == 1");

    qDebug() << "\n10) signals";
    check(positionChangedCount > 0, QString("positionChanged emitted %1 times").arg(positionChangedCount));
    check(maxDepth == 2, QString("callStackChanged reached depth 2 (got %1)").arg(maxDepth));
    check(lastDepth == 0, QString("last callStackChanged depth == 0 (got %1)").arg(lastDepth));

    qDebug() << "\n11) EXISTFUNCTION 语义（C# ExistFunctionMethod）";
    // 两条路的结果集合相同：**大小写无关**，且只认非事件函数（GetNonEventLabel）。
    // 旧实现把「第 2 引数不写」当成大小写敏感，退化成逐个比对 originalName 的
    // 线性扫描 —— FL3.8 的 @FL_INIT_LOADER 扫 6000 次 × 11000 个函数 = 6600 万次
    // 字符串比较，选「重新開始」后几十秒不动，看起来就是状态机死了。
    {
        const auto makePre = [](const QString& raw, int lineNo) {
            LogicalLine ll;
            ll.kind = LineKind::Preprocessor;
            ll.raw = raw;
            ll.position = ScriptPosition("test.ERB", lineNo, 0);
            return ll;
        };
        QList<LogicalLine> funcs;
        funcs << makeLabel("PLAIN_FUNC", 0)
              << makeLabel("EXIST_METHOD", 1) << makePre("#FUNCTION", 2)
              << makeLabel("EXIST_METHODS", 3) << makePre("#FUNCTIONS", 4)
              << makeLabel("EVENTFIRST", 5);
        EraParseTable fnTable(&state);
        check(fnTable.loadScript("funcs", funcs), "loadScript(\"funcs\")");
        check(fnTable.functionExistsKind(QStringLiteral("PLAIN_FUNC"), true) == 1,
              "通常関数 -> 1");
        check(fnTable.functionExistsKind(QStringLiteral("plain_func"), true) == 1,
              "大小写无关（默认路径不再按 originalName 线性扫描）");
        check(fnTable.functionExistsKind(QStringLiteral("EXIST_METHOD"), true) == 2,
              "#FUNCTION -> 2");
        check(fnTable.functionExistsKind(QStringLiteral("exist_methods"), true) == 3,
              "#FUNCTIONS -> 3（大小写无关）");
        check(fnTable.functionExistsKind(QStringLiteral("EVENTFIRST"), true) == 0,
              "事件函数不算（GetNonEventLabel）");
        check(fnTable.functionExistsKind(QStringLiteral("NOT_DEFINED"), true) == 0,
              "未定义 -> 0");
    }

    qDebug() << "\n12) 跨文件 CALL / JUMP 的标签解析（m_labelIndex 全局索引）";
    // 旧实现：当前脚本没命中就 for(m_scripts) 扫全部脚本 + 每脚本一次
    // label.toUpper()。eraTW/FL3.8 有 1500+ 个脚本，跨文件 CALL / 式中调用
    // 每次都要付这个 O(n)（eraTW 地图逐格 TRYCALLFORM 一次上万次）。
    // resolveCallableLabel 改查 m_labelIndex（装载期就建好的全局索引），
    // 此处锁行为：全局函数择一、跨文件命中、$ 标签不可调用。
    {
        const auto makeGoto = [](const QString& label, int lineNo) {
            LogicalLine ll;
            ll.kind = LineKind::GotoLabel;
            ll.labelName = label;
            ll.position = ScriptPosition("other2.ERB", lineNo, 0);
            ll.raw = "$" + label;
            return ll;
        };
        QList<LogicalLine> other2;
        other2 << makeLabel("REMOTE_FUNC", 0)
               << makeInstr("RETURN", {}, 1)
               << makeGoto("REMOTE_GOTO", 2);       // 同脚本里同名 $ 标签
        // 第三个脚本：与 other2 同名（同名多份取排序后第一份，确定可复现）
        QList<LogicalLine> other3;
        other3 << makeLabel("REMOTE_FUNC", 0)
               << makeInstr("RETURN", {}, 1);

        EraParseTable ct(&state);
        check(ct.loadScript("main.ERB", main), "loadScript(main.ERB)");
        check(ct.loadScript("other2.ERB", other2), "loadScript(other2.ERB)");
        check(ct.loadScript("other3.ERB", other3), "loadScript(other3.ERB)");
        ct.markLoadComplete();
        ct.setEntryPoint("MAIN");
        check(ct.currentScript() == "main.ERB", "entry in main.ERB");

        // 跨文件 CALL：目标在 other2/other3（$REMOTE_GOTO 不可调用）
        check(ct.callLabel("REMOTE_FUNC"), "跨文件 callLabel 命中 @REMOTE_FUNC");
        check(ct.currentScript() != "main.ERB"
                  && ct.currentLine() == 0
                  && ct.currentFrame().callLabel == "REMOTE_FUNC",
              "callLabel 落在目标函数标签行（非 $ 标签）");
        check(ct.returnFromCall(), "returnFromCall 回到 main.ERB");

        // 式中调用（callLabelWithReturn）：显式返回地址
        check(ct.callLabelWithReturn("REMOTE_FUNC", 1),
              "跨文件 callLabelWithReturn 命中");
        check(ct.currentLine() == 0, "callLabelWithReturn 落在目标首行");
        check(ct.returnFromCall(), "callLabelWithReturn 返回");

        // JUMP（有帧时继承返回地址）
        ct.advance();
        ct.callLabel("SUB", true);
        check(ct.jumpLabel("REMOTE_FUNC"), "跨文件 jumpLabel 命中");
        check(ct.currentFrame().isJump, "JUMP 帧标记 isJump");
        while (ct.returnFromCall()) {}
        ct.setPosition("main.ERB", 0, false);

        // @SUB 的全局获胜声明位于 main.ERB。
        check(ct.callLabel("SUB"), "命中全局 @SUB（main.ERB）");
        check(ct.currentScript() == "main.ERB", "callLabel(SUB) 未跨脚本");
        ct.returnFromCall();

        // $ 标签不可 CALL：other2 只有 $REMOTE_GOTO（无同名 @）
        check(!ct.callLabel("REMOTE_GOTO"), "$ 标签不可被 CALL 命中");
        // 未定义名字
        check(!ct.callLabel("NO_SUCH_LABEL"), "未定义标签 -> false");

        // labels() 装载收尾后已排序固化：同名多份按 (脚本名, 行号)
        const QList<LabelRef> refs = ct.labels("REMOTE_FUNC");
        check(refs.size() == 2, "同名 @REMOTE_FUNC 两份都在索引里");
        check(refs.size() == 2
                  && refs.at(0).script == "other2.ERB" && refs.at(1).script == "other3.ERB",
              "同名多份按 (脚本名, 行号) 排序固化（不再每次调用重排）");

        // TRY 系探针（hasCallableLabel）：与 callLabel 同源判定，O(1)。
        // 旧 hasLabel 是「@/$ 通吃 + 按名字缓存」，动态 FORM 名（TRYCALLFORM
        // 逐个试）每次都缓存 miss -> for(m_scripts) 全量扫描（eraTW 的
        // @SETLIST_EXIST 一轮 2435 次失败探针实测 830ms）。
        check(ct.hasCallableLabel("REMOTE_FUNC"), "hasCallableLabel：@标签 -> true");
        check(ct.hasCallableLabel("remote_func"), "hasCallableLabel：大小写无关");
        check(!ct.hasCallableLabel("REMOTE_GOTO"), "$ 标签不可 CALL（旧路径走到 callLabel 才失败）");
        check(!ct.hasCallableLabel("NO_SUCH_LABEL"), "未定义 -> false");
    }

    qDebug() << "\n=================================";
    if (g_failures == 0) {
        qDebug() << "[SUCCESS] position-region tests passed";
        return 0;
    }
    qDebug() << "[FAILURE]" << g_failures << "check(s) failed";
    return 1;
}
} // namespace

// ===========================================================================
// 原 test_parse_table_ast.cpp
// ===========================================================================
namespace parse_table_ast {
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
// test_parse_table_ast.cpp
//
// 验证「完整 AST + 拍平」改造：
//   1. AstBuilder 把每个物理行编译为 ast::LogicalLine（实参/条件为表达式 AST）
//   2. EraParseTable 只读区保存扁平 AST 行；标记区给出 O(1) 跳转
//   3. AST 缓存去重共享（同一表达式只解析一次）
//   4. 表达式解析优先级与运算符对齐 C# OperatorCode / OperatorManager
// ---------------------------------------------------------------------------


// 删掉的三张整表副本（endifLines / elseLines / jumpToEnd）的恢复口径。

static int g_failures = 0;

static void check(bool cond, const QString& what) {
    if (cond) {
        qDebug().noquote() << "  [ok ]" << what;
    } else {
        qDebug().noquote() << "  [FAIL]" << what;
        ++g_failures;
    }
}

static QString parseToString(const QString& expr) {
    ExpressionLexer lexer;
    const QList<ExpressionToken> tokens = lexer.tokenize(expr, 1);
    ExpressionParser parser;
    const QSharedPointer<ExpressionNode> ast = parser.parse(tokens);
    return ast ? ast->toString() : QStringLiteral("<null>");
}

int run_parse_table_ast(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);

    qDebug() << "EraParseTable complete-AST test";
    qDebug() << "===============================";

    ProcessState state;
    EraParseTable table(&state);
    VariableStorage storage;
    table.setVariableStorage(&storage);

    // ---- 用 AstBuilder 从源码构建完整 AST（装载与表达式解析同一流水线）----
    const QStringList source = {
        "@MAIN",            // 0
        "A = 1 + 2 * 3",    // 1
        "IF 1 == 1",        // 2
        "PRINT seven",      // 3
        "ELSE",             // 4
        "PRINT \"other\"",  // 5
        "ENDIF",            // 6
        "REPEAT 3",         // 7
        "PRINT \"x\"",      // 8
        "LOOP",             // 9
        "WHILE 1 == 0",     // 10
        "PRINT \"w\"",      // 11
        "WEND",             // 12
        "FOR LOCAL, 0, 2",  // 13
        "PRINT \"f\"",      // 14
        "NEXT",             // 15
        "SIF 1 == 0",       // 16
        "PRINT \"sif\""     // 17
    };

    const AstResolver resolve = [&table](const QString& e) {
        return table.expressionAst(e);
    };

    QList<LogicalLine> script;
    for (int i = 0; i < source.size(); ++i) {
        script.append(AstBuilder::build(source.at(i), ScriptPosition("test.ERB", i, 0), resolve));
    }

    check(table.loadScript("test", script), "loadScript(test)");

    const ScriptData* data = table.script("test");
    check(data != nullptr, "script(test) available");
    if (!data) { return 1; }

    // 数据段必须在 loadScript 返回时就已建好，覆盖分组、空段、各后缀及重装载。
    for (const QString& consumer : QStringList{
             "PRINTDATA", "PRINTDATAL", "PRINTDATAW", "PRINTDATAD", "PRINTDATADL",
             "PRINTDATADW", "PRINTDATAK", "PRINTDATAKL", "PRINTDATAKW",
             "STRDATA", "STRDATAL", "STRDATAW"}) {
        const QStringList blockSource = {
            "@DATA_MAIN", consumer, "DATA first", "DATALIST", "DATA second",
            "DATAFORM third", "ENDLIST", "DATALIST", "ENDLIST", "ENDDATA", "RETURN"
        };
        QList<LogicalLine> block;
        for (int i = 0; i < blockSource.size(); ++i)
            block.append(AstBuilder::build(blockSource.at(i), ScriptPosition("data.ERB", i, 0), resolve));
        check(table.loadScript("data", block), consumer + " loadScript");
        const LogicalLine& indexed = table.script("data")->lines.at(1);
        check(indexed.printDataGroups() == QList<QList<int>>{{2}, {4, 5}, {}},
              consumer + " groups built before execution");
        check(indexed.printDataEndLine() == 9, consumer + " ENDDATA indexed before execution");
        // 传入已有索引的 LogicalLine 也必须重建，避免重复追加。
        const QList<LogicalLine> indexedLines = table.script("data")->lines;
        table.loadScript("data", indexedLines);
        check(table.script("data")->lines.at(1).printDataGroups() == QList<QList<int>>{{2}, {4, 5}, {}},
              consumer + " reload rebuilds groups");
    }

    data = table.script("test");
    qDebug() << "\n1) 完整 AST：lines 即 LogicalLine 数组";
    check(data->lines.size() == source.size(), "lines.size() == source lines");
    check(data->lines[0].kind == LineKind::FunctionLabel, "line0 is FunctionLabel");
    check(data->lines[0].labelName == "MAIN", "line0 labelName == MAIN");
    check(table.getLabelPosition("test", "MAIN") == 0, "getLabelPosition(test, MAIN) == 0（唯一索引）");
    check(data->lines[3].kind == LineKind::Instruction, "line3 is Instruction");
    check(data->lines[3].functionName == "PRINT", "line3 functionName == PRINT");
    check(data->lines[3].arguments.size() == 1 && data->lines[3].arguments[0].isString,
          "line3 arg is string literal");
    check(data->lines[3].arguments[0].raw == "seven", "PRINT 字面文本 == seven（无引号）");

    qDebug() << "\n2) AST：赋值语句实参预编译";
    const LogicalLine& assign = data->lines[1];
    check(assign.isInstruction() && assign.functionName == "=", "line1 functionName == '='");
    check(assign.assignOperator == "=", "line1 assignOperator == '='");
    check(assign.arguments.size() == 2, "assignment has lhs/rhs");
    check(assign.arguments[0].raw == "A", "lhs raw == A");
    check(!assign.arguments[1].ast.isNull(), "rhs has compiled AST");
    if (assign.arguments[1].ast) {
        check(assign.arguments[1].ast->toString() == "BinaryOp(Literal(1), +, BinaryOp(Literal(2), *, Literal(3)))",
              "rhs AST is 1 + (2 * 3)");
    }

    qDebug() << "\n3) 条件预编译为 AST";
    check(!data->lines[2].condition.isNull(), "IF condition compiled");
    check(!data->lines[10].condition.isNull(), "WHILE condition compiled");
    check(!data->lines[16].condition.isNull(), "SIF condition compiled");

    qDebug() << "\n4) 标记区 / O(1) 跳转";
    // 三张「整表副本」已删：下面三行按 test/jump_markings_rebuild.h 的口径
    // 从 jumpTo / ifBranches 重建同一事实（断言强度不变：值必须相同）。
    check(rebuild::elseLines(*data).value(2, -1) == 4, "elseLines[IF] == ELSE line（重建）");
    check(data->ifBranches.value(2, QList<int>()) == QList<int>{4}, "ifBranches[IF] == [ELSE]");
    check(rebuild::jumpFields(*data).value(2, -1) == 7, "jumpTo[IF] == ENDIF+1 (no branch taken)");
    check(rebuild::endifLines(*data).value(2, -1) == 7, "endifLines[IF] == ENDIF+1（重建）");
    check(rebuild::jumpFields(*data).value(4, -1) == 7, "jumpTo[ELSE] == ENDIF+1");
    check(data->loopEndLines.value(7, -1) == 9, "loopEndLines[REPEAT] == LOOP");
    check(rebuild::jumpToEnd(*data).value(7, -1) == 9, "jumpToEnd[REPEAT] == LOOP（重建）");
    check(rebuild::jumpFields(*data).value(9, -1) == 7, "jumpTo[LOOP] back-edge == REPEAT");
    check(data->loopEndLines.value(10, -1) == 12, "loopEndLines[WHILE] == WEND");
    check(rebuild::jumpFields(*data).value(12, -1) == 10, "jumpTo[WEND] back-edge == WHILE");
    check(data->loopEndLines.value(13, -1) == 15, "loopEndLines[FOR] == NEXT");
    check(rebuild::jumpFields(*data).value(15, -1) == 13, "jumpTo[NEXT] back-edge == FOR");
    check(rebuild::jumpFields(*data).value(16, -1) == 18, "jumpTo[SIF] == skip next line");
    {
        // 第 3 项护栏：遍历这个脚本的**全部行**，jumpTo 落点必须存在且同脚本。
        QStringList bad;
        check(rebuild::countBadJumpTargets(*data, &bad) == 0,
              QString("jumpTo >= 0 的行，目标行存在且属于同一脚本（遍历 %1 行）")
                  .arg(data->lines.size()));
        for (const QString& s : bad) qDebug().noquote() << "   " << s;
    }
    // 扁平控制流字段（等价 C# NextLine / JumpTo）
    check(data->lines[2].jumpTo == 7, "line[IF].jumpTo == 7 (ENDIF+1)");
    check(data->lines[1].nextLine == 2, "line1.nextLine == 2");

    qDebug() << "\n5) 文档语法的按钮、输入与 CASE AST";
    {
        const QStringList documented = {
            "PRINTBUTTON \"开始\", 42",
            "INPUT",
            "INPUTS",
            "CASE IS >= 10",
            "CASE 1 TO 3",
            "CASE 4, 5"
        };
        QList<LogicalLine> documentedLines;
        for (int i = 0; i < documented.size(); ++i) {
            documentedLines.append(AstBuilder::build(documented.at(i),
                                                      ScriptPosition("docs.ERB", i), resolve));
        }
        check(documentedLines[0].argument.kind == ArgKind::Button,
              "PRINTBUTTON is typed as Button");
        check(documentedLines[0].argument.typeOk
                  && documentedLines[0].argument.params.size() == 2,
              "PRINTBUTTON keeps text/value operands");
        check(documentedLines[1].functionName == "INPUT"
                  && documentedLines[1].argument.kind == ArgKind::Expressions,
              "INPUT is preserved as an input instruction");
        check(documentedLines[2].functionName == "INPUTS"
                  && documentedLines[2].argument.kind == ArgKind::Expressions,
              "INPUTS is preserved as an input instruction");
        check(documentedLines[3].argument.kind == ArgKind::Case
                  && documentedLines[3].argument.cases.size() == 1,
              "CASE IS keeps one structured case operand");
        check(documentedLines[4].argument.kind == ArgKind::Case
                  && documentedLines[4].argument.cases.size() == 1,
              "CASE TO keeps one structured case operand");
        check(documentedLines[5].argument.kind == ArgKind::Case
                  && documentedLines[5].argument.cases.size() == 2,
              "CASE comma list keeps both case operands");
    }

    qDebug() << "\n6) AST 缓存去重共享";
    const QSharedPointer<ExpressionNode> a1 = table.expressionAst("1 + 2 * 3");
    const QSharedPointer<ExpressionNode> a2 = table.expressionAst(" 1 + 2 * 3 ");
    check(a1 && a2 && a1 != a2 && a1->toString() == a2->toString(), "load compiler builds independent equivalent ASTs");
    check(assign.arguments[1].ast && a1->toString() == assign.arguments[1].ast->toString(), "compiled argument owns equivalent AST");

    qDebug() << "\n6) 条件求值走缓存 AST";
    bool condTrue = false, condFalse = true;
    check(table.evaluateCondition("test", 2, condTrue), "evaluateCondition(IF 1==1) ok");
    check(condTrue, "IF 1 == 1 -> true");
    check(table.evaluateCondition("test", 16, condFalse), "evaluateCondition(SIF 1==0) ok");
    check(!condFalse, "SIF 1 == 0 -> false");

    qDebug() << "\n7) 字符串赋值：原文、插值、作用域与真正未定义函数";
    {
        ProcessState stringState;
        EraParseTable stringTable(&stringState);
        const QStringList stringSource = {
            "@TEXT_CASE(ARG)",
            "#DIMS LOCAL_TEXT",
            "LOCAL_TEXT = 白狼天狗服(色固定)",
            "LOCAL_TEXT = 妖怪之山 {ARG}",
            "LOCAL_TEXT '= 既定の文字列",
            "LOCAL_TEXT = %TOSTR(ARG)%",
            "LOCAL_TEXT '= missing_function(ARG)"
        };
        // 脚本级构建（唯一入口）：#DIMS LOCAL_TEXT 在构建期可见，`LOCAL_TEXT = …`
        // 于是**在这一步**就定成 StrForm，收尾不再重解。
        const declscan::BuiltScript stringBuilt =
            stringTable.buildScriptAst("strings", stringSource, "strings.ERB");
        check(stringTable.loadScript("strings", stringBuilt), "load string assignment script");
        stringTable.markLoadComplete();
        const ScriptData* strings = stringTable.script("strings");
        check(strings != nullptr, "string assignment script available");
        if (strings) {
            check(strings->lines[2].arguments[1].ast
                      && strings->lines[2].arguments[1].ast->kind() == NodeKind::StrForm,
                  "plain parenthesized text is a StrForm, not a function call");
            check(strings->lines[3].arguments[1].ast
                      && strings->lines[3].arguments[1].ast->kind() == NodeKind::StrForm,
                  "brace interpolation keeps the surrounding text as StrForm");
            check(strings->lines[4].assignOperator == "'=",
                  "C# string expression assignment preserves '= operator");
            check(strings->lines[4].arguments[1].ast
                      && strings->lines[4].arguments[1].ast->kind() != NodeKind::StrForm,
                  "'= keeps typed expression semantics");
            check(strings->lines[5].arguments[1].ast
                      && strings->lines[5].arguments[1].ast->kind() == NodeKind::StrForm,
                  "percent interpolation is parsed as StrForm");
            bool hasMissing = false;
            for (const QString& warning : stringTable.parseWarnings()) {
                if (warning.contains("MISSING_FUNCTION", Qt::CaseInsensitive)) hasMissing = true;
                check(!warning.contains("白狼天狗服") && !warning.contains("妖怪之山"),
                      "plain string text has no undefined-function warning");
            }
            check(hasMissing, "true undefined function remains diagnosed");
        }
    }

    {
        ProcessState ps;
        VariableStorage vars;
        ExpressionEvaluator evaluator;
        EraParseTable boundary(&ps);
        boundary.setVariableStorage(&vars);
        boundary.setExpressionEvaluator(&evaluator);
        const QStringList source = {"@BOUNDARY", "#DIM GRID, 2, 3", "A = 0 && (1 / 0)",
            "B = 1 ? 7 # (1 / 0)", "C = 1 ? 1 # \"bad\"", "D = 1,,2",
            "E = GRID:1", "F = GRID:2:0"};
        QList<LogicalLine> lines;
        for (int i = 0; i < source.size(); ++i)
            lines.append(AstBuilder::build(source[i], ScriptPosition("boundary.ERB", i),
                [&](const QString& e) { return boundary.expressionAst(e); }));
        boundary.loadScript("boundary", lines);
        boundary.markLoadComplete();
        const auto* data = boundary.script("boundary");
        for (int i : {2, 3, 4, 5, 6, 7})
            check(data && !data->lines[i].argument.typeOk, QStringLiteral("load rejects boundary line %1").arg(i));
    }

    qDebug() << "\n8) 表达式优先级/运算符对齐 C#";
    check(parseToString("1 + 2 * 3") == "BinaryOp(Literal(1), +, BinaryOp(Literal(2), *, Literal(3)))",
          "'*' 高于 '+'");
    check(parseToString("(1 + 2) * 3") == "BinaryOp(BinaryOp(Literal(1), +, Literal(2)), *, Literal(3))",
          "括号分组");
    check(parseToString("A == B && C") == "BinaryOp(BinaryOp(Variable(A), ==, Variable(B)), &&, Variable(C))",
          "'==' 高于 '&&'");
    check(parseToString("A && B || C") == "BinaryOp(BinaryOp(Variable(A), &&, Variable(B)), ||, Variable(C))",
          "'&&' 与 '||' 同优先级左结合");
    check(parseToString("A & B | C") == "BinaryOp(BinaryOp(Variable(A), &, Variable(B)), |, Variable(C))",
          "位运算同优先级左结合");
    check(parseToString("~A") == "UnaryOp(~, Variable(A))", "按位取反");
    check(parseToString("A ? 1 # 2") == "If(Variable(A), Literal(1), Literal(2))", "三元 cond ? a # b");
    check(parseToString("1 << 2") == "BinaryOp(Literal(1), <<, Literal(2))", "移位运算符");
    check(parseToString("A = B") == "<null>", "'=' 不是表达式运算符（赋值由指令层处理）");
    check(parseToString("") == "<null>", "空表达式解析为空");

    qDebug() << "\n9) 字符串赋值 '= 的行内注释 + 变量槽实参";
    {
        // `'=` 是字符串赋值运算符，不是引号：其后的 ';' 必须仍然剥成注释，
        // 否则右值整段解析失败（eraTW _List.ERB「赋值右值无法解析或包含空项」）。
        ProcessState st2;
        EraParseTable t2(&st2);
        VariableStorage vs2;
        t2.setVariableStorage(&vs2);
        const AstResolver r2 = [&t2](const QString& e) { return t2.expressionAst(e); };
        const LogicalLine assign =
            AstBuilder::build("X '= SUBSTRINGU(Y, 0, 1); 这里是注释",
                              ScriptPosition("s.ERB", 1, 0), r2);
        check(assign.isInstruction() && assign.assignOperator == "'=",
              "'= 识别为字符串赋值运算符");
        check(assign.arguments.size() == 2 && assign.arguments[1].raw == "SUBSTRINGU(Y, 0, 1)",
              QString("'= 右值剥离行内注释（实得 %1）")
                  .arg(assign.arguments.size() > 1 ? assign.arguments[1].raw : QStringLiteral("<无>")));
    }
    {
        // 2 维数组整数组出现在「变量槽」实参（VARSET / CALL 的 REF 实参）里不该要求下标；
        // MAXARRAY 的 RefInt1D 也接受角色一维数组（TCVAR）。
        ProcessState st3;
        EraParseTable t3(&st3);
        VariableStorage vs3;
        t3.setVariableStorage(&vs3);
        const AstResolver r3 = [&t3](const QString& e) { return t3.expressionAst(e); };
        const QStringList vsrc = {
            "@MAIN",
            "#DIM 集合, 100, 3",
            "VARSET 集合",
            "RESULT = MAXARRAY(TCVAR, 390, 394)"
        };
        QList<LogicalLine> vlines;
        for (int i = 0; i < vsrc.size(); ++i)
            vlines.append(AstBuilder::build(vsrc.at(i), ScriptPosition("v.ERB", i + 1, 0), r3));
        t3.loadScript("v", vlines);
        t3.markLoadComplete();
        for (const QString& w : t3.parseWarnings()) qDebug().noquote() << "      warn:" << w;
        check(t3.parseWarningCount() == 0,
              QString("变量槽实参不误报（实得 %1 条告警）").arg(t3.parseWarningCount()));
    }

    {
        ProcessState htmlState;
        EraParseTable htmlTable(&htmlState);
        const AstResolver htmlResolve = [&htmlTable](const QString& e) { return htmlTable.expressionAst(e); };
        const QString source = QString::fromUtf8(R"ERB(HTML_PRINT "<button title='say \"hello\"; keep &amp; tail'>START</button><br>" ; comment)ERB");
        const auto line = AstBuilder::build(source, {}, htmlResolve);
        check(line.arguments.size() == 1 && line.arguments.first().ast,
              "HTML escaped quotes and entity semicolons survive load-time comment stripping");
        if (!line.arguments.isEmpty() && line.arguments.first().ast) {
            ExpressionEvaluator htmlEval;
            VariableStorage htmlStorage;
            check(stringText(htmlEval.evaluate(*line.arguments.first().ast, &htmlStorage))
                  == QString::fromUtf8("<button title='say \"hello\"; keep &amp; tail'>START</button><br>"),
                  "complete HTML suffix survives comment stripping");
        }
    }

    qDebug() << "\n===============================";
    if (g_failures == 0) {
        qDebug() << "[SUCCESS] parse-table complete-AST tests passed";
        return 0;
    }
    qDebug() << "[FAILURE]" << g_failures << "check(s) failed";
    return 1;
}
} // namespace

// ===========================================================================
// 原 test_parse_checks.cpp
// ===========================================================================
namespace parse_checks {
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
// test_parse_checks.cpp
//
// 验收物：装载收尾的三个**只读**步骤（4 静态目标 / 5 结构配对 / 6 可静态判定的
// 运行期错误）可以**脱离 EraParseTable** 单独调用。
//
// 做法：
//   1. 正常装载一小段脚本并收尾（拿定型的 IR）；
//   2. 手工拼只读视图（或直接用 EraParseTable 的 public getter）；
//   3. 直接调 parsecheck::checkXxx(view, diags)，断言条数 / code / 行号；
//   4. 再走 EraParseTable 的同名 forwarder，按 origin 切片比对两条路径的诊断
//      —— 证明「搬出去」是逐字搬运，没有改逻辑；重跑只替换自己的切片。
// ---------------------------------------------------------------------------


static int g_failures = 0;

static void check(bool cond, const QString& what) {
    if (cond) qDebug().noquote() << "  [ok ]" << what;
    else { qDebug().noquote() << "  [FAIL]" << what; ++g_failures; }
}

// 装载一个脚本（完整 AST + 收尾），返回已定型的表。
// 用栈上的对象会不好返回，故返回调用方传进来的引用，函数只负责填充。
static void loadInto(EraParseTable& table, const QString& name, const QString& source) {
    const AstResolver resolve = [&table](const QString& e) { return table.expressionAst(e); };
    const QStringList lines = source.split(QLatin1Char('\n'));
    QList<LogicalLine> built;
    for (int i = 0; i < lines.size(); ++i)
        built.append(AstBuilder::build(lines.at(i), ScriptPosition(name, i + 1, 1), resolve));
    table.loadScript(name, built);
    table.markLoadComplete();
}

// 只登记脚本、不做收尾（用于「装载顺序 != 名字序」的多脚本夹具）。
static void loadOnly(EraParseTable& table, const QString& name, const QString& source) {
    const AstResolver resolve = [&table](const QString& e) { return table.expressionAst(e); };
    const QStringList lines = source.split(QLatin1Char('\n'));
    QList<LogicalLine> built;
    for (int i = 0; i < lines.size(); ++i)
        built.append(AstBuilder::build(lines.at(i), ScriptPosition(name, i + 1, 1), resolve));
    table.loadScript(name, built);
}

static QList<ParseDiagnostic> withCode(const ParseDiagnostics& d, const QString& code) {
    QList<ParseDiagnostic> out;
    for (const ParseDiagnostic& x : d.all())
        if (x.code == code) out.append(x);
    return out;
}

static ParseDiagnostics withOrigin(const ParseDiagnostics& d, DiagOrigin origin) {
    ParseDiagnostics out;
    for (const ParseDiagnostic& x : d.all())
        if (x.origin == origin) out.add(x);
    return out;
}

// 两条路径的诊断逐字段比对（含**产生顺序**）：文件/行/列/code/severity/effect/message。
static bool sameDiagnostics(const ParseDiagnostics& a, const ParseDiagnostics& b) {
    if (a.size() != b.size()) return false;
    for (int i = 0; i < a.size(); ++i) {
        const ParseDiagnostic& x = a.all().at(i);
        const ParseDiagnostic& y = b.all().at(i);
        if (x.file != y.file || x.line != y.line || x.column != y.column || x.code != y.code
            || x.severity != y.severity || x.effect != y.effect
            || x.message != y.message || x.snippet != y.snippet)
            return false;
    }
    return true;
}

int run_parse_checks(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);
    qDebug() << "Read-only parse checks (free functions over ParseIrView)";
    qDebug() << "=======================================================";

    ProcessState state;
    EraParseTable table(&state);
    VariableStorage storage;
    table.setVariableStorage(&storage);

    // 故意造出三类问题：
    //   2 ELSE       -> 结构（IF～ENDIF 之外）
    //   3 A / 0      -> 可静态判定的运行期错误（被除数含变量 -> 6/6 的残余）
    //   4 CALL 缺失  -> 静态目标不存在
    //   5 IF 1       -> 结构（函数末尾未闭合）
    const QString source = QStringLiteral(
        "@MAIN\n"        // 1
        "ELSE\n"         // 2
        "PRINTV A / 0\n" // 3
        "CALL MISSING_FN\n" // 4
        "IF 1\n"         // 5
        "PRINTV 2\n");   // 6
    loadInto(table, QStringLiteral("a.ERB"), source);

    const int baselineTotal = table.parseDiagnostics().size();
    check(baselineTotal > 0, QString("收尾本身产生了诊断（%1 条）").arg(baselineTotal));

    // ---- 手工构造只读视图：只用 public getter，不碰任何私有状态 ----
    parsecheck::ParseIrView view;
    view.scripts = &table.scripts();
    view.labelIndex = &table.labelIndex();
    view.variables = &table.variableTable();
    view.constantTable = table.constantTable();
    view.storage = table.variableStorage();
    view.functions = &table.userFunctions();

    // ---- 1) 结构检查：直接调自由函数 ----
    ParseDiagnostics structures;
    parsecheck::checkStructures(view, structures);
    const auto structureHits = withCode(structures, DiagCode::kStructure);
    check(structures.size() == 2,
          QString("checkStructures(view, diags) 单独调用 -> 2 条（得到 %1）").arg(structures.size()));
    check(structureHits.size() == 2, "两条都是 structure code");
    check(structureHits.size() == 2 && structureHits.at(0).line == 2
              && structureHits.at(1).line == 5,
          "定位到第 2 行（ELSE 在 IF 外）与第 5 行（IF 未闭合）");
    check(structureHits.size() == 2
              && structureHits.at(0).message.contains(QStringLiteral("在 IF～ENDIF 之外"))
              && structureHits.at(1).message.contains(QStringLiteral("ENDIF")),
          "消息说清了位置（在 IF～ENDIF 之外 / 找不到与 IF 对应的 ENDIF）");

    // ---- 2) 静态目标：直接调自由函数 ----
    ParseDiagnostics targets;
    parsecheck::resolveStaticTargets(view, targets);
    const auto labelHits = withCode(targets, DiagCode::kLabelNotFound);
    check(labelHits.size() == 1,
          QString("resolveStaticTargets(view, diags) 单独调用 -> 1 条（得到 %1）").arg(labelHits.size()));
    check(labelHits.size() == 1 && labelHits.first().line == 4
              && labelHits.first().message.contains(QStringLiteral("@MISSING_FN"))
              && labelHits.first().snippet == QStringLiteral("CALL MISSING_FN"),
          "定位到第 4 行，包含目标名和触发指令");

    // ---- 3) 可静态判定的运行期错误：直接调自由函数 ----
    ParseDiagnostics values;
    parsecheck::checkStaticValues(view, values);
    const auto valueHits = withCode(values, DiagCode::kStaticValue);
    check(valueHits.size() == 1,
          QString("checkStaticValues(view, diags) 单独调用 -> 1 条（得到 %1）").arg(valueHits.size()));
    check(valueHits.size() == 1 && valueHits.first().line == 3
              && valueHits.first().severity == DiagSeverity::Error
              && valueHits.first().effect == DiagEffect::ReportOnly,
          "定位到第 3 行；severity=Error、effect=ReportOnly（与改造前一致）");

    // ---- 4) 视图只读：同一视图重复调用，结果恒定（没有隐藏状态被写坏）----
    ParseDiagnostics again;
    parsecheck::checkStructures(view, again);
    check(sameDiagnostics(structures, again), "同一只读视图重复调用 -> 诊断完全相同");

    // ---- 5) forwarder 按 origin 切片等价（证明搬出去是逐字搬运，且重跑只换自己的切片）----
    table.checkStructures();
    check(sameDiagnostics(structures,
                          withOrigin(table.parseDiagnostics(), DiagOrigin::Pass5)),
          "EraParseTable::checkStructures() 的 Pass5 切片与自由函数逐字段（含顺序）相同");

    table.resolveStaticTargets();
    check(sameDiagnostics(targets,
                          withOrigin(table.parseDiagnostics(), DiagOrigin::Pass4)),
          "EraParseTable::resolveStaticTargets() 的 Pass4 切片与自由函数逐字段相同");

    table.checkStaticValues();
    check(sameDiagnostics(values,
                          withOrigin(table.parseDiagnostics(), DiagOrigin::Pass6)),
          "EraParseTable::checkStaticValues() 的 Pass6 切片与自由函数逐字段相同");

    // ---- 6) 三步合起来的条数 == 收尾时的条数（这三步就是收尾里的那三步）----
    ParseDiagnostics all;
    parsecheck::resolveStaticTargets(view, all);
    parsecheck::checkStructures(view, all);
    parsecheck::checkStaticValues(view, all);
    check(all.size() == baselineTotal,
          QString("4+5+6 三步合计 %1 条 == 收尾诊断总数 %2 条")
              .arg(all.size()).arg(baselineTotal));

    // ---- 7) 并行化之后的三条契约：确定性 / 归并顺序 = 脚本名序 / 逐脚本入口 ----
    //
    // 上面 1~6 测的是「拆函数没改内容」；这里测「拆成并行驱动后仍然可复现」：
    //   * 同一份只读输入连跑两次，诊断**逐字段且逐位置**相同（并行化之前这条
    //     恒成立只是因为单线程；现在它钉住「归并顺序不依赖线程调度」）；
    //   * 归并顺序 = 脚本名序（QString::compare 序），不是装载序、也不是哈希序；
    //   * 逐脚本入口只处理自己那个脚本（新 public API 的契约）。
    //
    // 4 个脚本 + 装载序 D,C,B,A（倒序）：
    //   脚本数 >= kMinScriptsForParallel(4)，会真的走并行驱动（本机线程池 > 1）；
    //   万一只有 1 个核，走的是串行直跑分支 —— 此时归并顺序断言仍然有意义
    //   （串行分支也按排好序的 names 走）。
    {
        ProcessState state2;
        EraParseTable table2(&state2);
        VariableStorage storage2;
        table2.setVariableStorage(&storage2);

        // 每个脚本各造一条：结构（ELSE 在 IF 外）、静态目标（CALL 缺失）、
        // 可静态判定的运行期错误（A / 0；常量 10/0 归 3/6）。
        const QString multi = QStringLiteral(
            "@MAIN\n"          // 1
            "ELSE\n"           // 2 -> checkStructures
            "CALL MISSING_FN\n"// 3 -> resolveStaticTargets
            "PRINTV A / 0\n"); // 4 -> checkStaticValues
        // **装载顺序与名字序相反**：D 先、A 最后。
        for (const QString& n : {QStringLiteral("D.ERB"), QStringLiteral("C.ERB"),
                                 QStringLiteral("B.ERB"), QStringLiteral("A.ERB")})
            loadOnly(table2, n, multi);
        table2.markLoadComplete();   // 全部脚本登记完只收尾一次

        parsecheck::ParseIrView view2;
        view2.scripts = &table2.scripts();
        view2.labelIndex = &table2.labelIndex();
        view2.variables = &table2.variableTable();
        view2.constantTable = table2.constantTable();
        view2.storage = table2.variableStorage();
        view2.functions = &table2.userFunctions();
        check(table2.scripts().size() == 4, "多脚本夹具装载了 4 个脚本");

        // 7a) 确定性：每个 pass 连跑两次，逐字段 + 逐位置相同。
        struct PassCase {
            const char* name;
            QString code;
            void (*run)(const parsecheck::ParseIrView&, ParseDiagnostics&);
        };
        const PassCase cases[] = {
            {"resolveStaticTargets", DiagCode::kLabelNotFound, &parsecheck::resolveStaticTargets},
            {"checkStructures", DiagCode::kStructure, &parsecheck::checkStructures},
            {"checkStaticValues", DiagCode::kStaticValue, &parsecheck::checkStaticValues},
        };
        for (const PassCase& c : cases) {
            ParseDiagnostics d1;
            ParseDiagnostics d2;
            c.run(view2, d1);
            c.run(view2, d2);
            const auto hits = withCode(d1, c.code);
            check(hits.size() == 4,
                  QString("%1 在 4 个脚本上各产生 1 条（得到 %2）")
                      .arg(QLatin1String(c.name)).arg(hits.size()));
            check(sameDiagnostics(d1, d2),
                  QString("%1 连跑两次 -> 逐字段（file/line/column/code/severity/effect/"
                          "message/snippet）且逐位置相同")
                      .arg(QLatin1String(c.name)));
            // 归并顺序 = 脚本名序 A,B,C,D（而不是装载序 D,C,B,A / 哈希序）。
            const bool ordered = hits.size() == 4
                && hits.at(0).file == QStringLiteral("A.ERB")
                && hits.at(1).file == QStringLiteral("B.ERB")
                && hits.at(2).file == QStringLiteral("C.ERB")
                && hits.at(3).file == QStringLiteral("D.ERB");
            check(ordered,
                  QString("%1 的归并顺序 = 脚本名序（A.ERB 在 B.ERB 之前；装载序是 D,C,B,A）")
                      .arg(QLatin1String(c.name)));
        }

        // 7b) 逐脚本入口：只产出自己那个脚本的诊断（新 public API 的契约），
        //     且与「全库驱动里该脚本那一段」逐字段相同。
        const auto aIt = table2.scripts().constFind(QStringLiteral("A.ERB"));
        check(aIt != table2.scripts().constEnd(), "能按名字取到 A.ERB 的 ScriptData");
        if (aIt != table2.scripts().constEnd()) {
            ParseDiagnostics oneScript;
            parsecheck::checkStructuresInScript(view2, aIt.value(), oneScript);
            check(oneScript.size() == 1 && oneScript.all().first().file == QStringLiteral("A.ERB")
                      && oneScript.all().first().code == DiagCode::kStructure,
                  "checkStructuresInScript(A.ERB) -> 只有 A.ERB 自己那条结构诊断");

            ParseDiagnostics whole;
            parsecheck::checkStructures(view2, whole);
            ParseDiagnostics justA;
            for (const ParseDiagnostic& d : whole.all())
                if (d.file == QStringLiteral("A.ERB")) justA.add(d);
            check(sameDiagnostics(oneScript, justA),
                  "逐脚本结果 == 全库驱动结果中属于 A.ERB 的那一段");
        }
    }

    // 8) HTML 结构问题的装载期边界：**只有** verified（整串一次分词）的静态模板
    //    能在这里报 UnexpectedCloseTag / UnclosedTag。已证明的赋值链由静态分析检查。
    {
        ProcessState state;
        EraParseTable table(&state);
        // The unresolved buffer flag forces completion of an already compiled template.
        loadInto(table, QStringLiteral("H.ERB"),
                 QStringLiteral("HTML_PRINT @\"<font>x\", MISSING_FLAG()\n"
                                "HTML_PRINT_ISLAND @\"<b>y</b></font>\"\n"
                                "HTML_PRINT @\"<font>z</font>\"\n"
                                "LOCALS =  <font>\n"
                                "HTML_PRINT LOCALS\n"
                                "HTML_PRINT @\"<b>%LOCALS:0%text</font></b>\"\n"
                                "HTML_PRINT_ISLAND @\"<b>%LOCALS:0%text</font></b>\", MISSING_FLAG()\n"));
        QList<ParseDiagnostic> html;
        for (const ParseDiagnostic& d : table.parseDiagnostics().all())
            if (d.message.contains(QLatin1String("UnclosedTag"))
                || d.message.contains(QLatin1String("UnexpectedCloseTag")))
                html.append(d);
        check(html.size() == 2, QStringLiteral("装载期只报可静态证明的 HTML 结构问题（实得 %1 条）")
                                    .arg(html.size()));
        check(html.size() == 2 && html.at(0).positionText() == QLatin1String("H.ERB:1:1")
                  && html.at(0).message.contains(QLatin1String("UnclosedTag <font>"))
                  && html.at(0).snippet == QLatin1String("HTML_PRINT @\"<font>x\", MISSING_FLAG()")
                  && html.at(0).severity == DiagSeverity::Warning
                  && html.at(0).effect == DiagEffect::ReportOnly,
              "未闭合标签只报一次，含位置和源码");
        check(html.size() == 2 && html.at(1).positionText() == QLatin1String("H.ERB:2:1")
                  && html.at(1).message.contains(QLatin1String("UnexpectedCloseTag </font>"))
                  && html.at(1).snippet == QLatin1String("HTML_PRINT_ISLAND @\"<b>y</b></font>\""),
              "HTML_PRINT_ISLAND 同样含位置和源码");
    }

    // 9) Reverse tracing can prove tag pairing only for fully literal write chains.
    {
        const auto htmlProblemsOf = [](EraParseTable& t) {
            int n = 0;
            for (const ParseDiagnostic& d : t.parseDiagnostics().all())
                if (d.message.contains(QLatin1String("UnclosedTag"))
                    || d.message.contains(QLatin1String("UnexpectedCloseTag")))
                    ++n;
            return n;
        };
        // 先装载 AST，再由 markLoadComplete 生成静态分析事实与诊断。
        const auto loadStaged = [](EraParseTable& table, const QString& name,
                                   const QString& source) {
            const AstResolver resolve = [&table](const QString& e) { return table.expressionAst(e); };
            const QStringList lines = source.split(QLatin1Char('\n'));
            QList<LogicalLine> built;
            for (int i = 0; i < lines.size(); ++i)
                built.append(AstBuilder::build(lines.at(i), ScriptPosition(name, i + 1, 1), resolve));
            table.loadScript(name, built);
        };
        ProcessState balancedState;
        EraParseTable balanced(&balancedState);
        loadStaged(balanced, QStringLiteral("T.ERB"),
                   QStringLiteral("LOCALS = <font color='red'>\n"
                                  "LOCALS += @\"[y]\"\n"
                                  "LOCALS += @\"</font>\"\n"
                                  "HTML_PRINT LOCALS\n"));
        balanced.markLoadComplete();
        const auto* balancedFacts = balanced.astAnalysisResults().find<astanalysis::ProgramFacts>();
        check(balancedFacts && balancedFacts->htmlStrings.size() == 1
                  && balancedFacts->htmlStrings.first().candidates.size() == 1
                  && balancedFacts->htmlStrings.first().candidates.first().text == "<font color='red'>[y]</font>",
              "静态分析从赋值链得到完整字符串");
        check(htmlProblemsOf(balanced) == 0, "配平的追踪链 -> 装载期 0 条结构诊断");

        ProcessState brokenState;
        EraParseTable broken(&brokenState);
        loadStaged(broken, QStringLiteral("U.ERB"),
                 QStringLiteral("LOCALS = <font color='red'>\n"
                                "LOCALS += @\"[y]\"\n"
                                "HTML_PRINT LOCALS\n"));
        broken.markLoadComplete();
        check(htmlProblemsOf(broken) == 1,
              "追踪链缺闭标签 -> 装载期报 UnclosedTag（不必等到打印期）");

        // IF 合流：两条路径写入完全相同的片段时，反向追踪可以证明同一骨架。
        ProcessState sameIfState;
        EraParseTable sameIf(&sameIfState);
        loadStaged(sameIf, QStringLiteral("SAME_IF.ERB"),
                   QStringLiteral("IF LOCAL:0\n"
                                  "LOCALS = @\"<b>\"\n"
                                  "ELSE\n"
                                  "LOCALS = @\"<b>\"\n"
                                  "ENDIF\n"
                                  "LOCALS += @\"x</b>\"\n"
                                  "HTML_PRINT LOCALS\n"));
        sameIf.markLoadComplete();
        const auto* sameIfFacts = sameIf.astAnalysisResults().find<astanalysis::ProgramFacts>();
        check(sameIfFacts && sameIfFacts->htmlStrings.size() == 1
                  && sameIfFacts->htmlStrings.first().candidates.size() == 1,
              "IF 两个分支写入相同片段 -> 装载期合流");

        // Same tag skeleton, but choosing its attribute again would replay the IF.
        ProcessState parameterIfState;
        EraParseTable parameterIf(&parameterIfState);
        loadStaged(parameterIf, QStringLiteral("PARAMETER_IF.ERB"),
                   QStringLiteral("IF LOCAL:0\n"
                                  "LOCALS = @\"<button value='1'>x</button>\"\n"
                                  "ELSE\n"
                                  "LOCALS = @\"<button value='2'>x</button>\"\n"
                                  "ENDIF\n"
                                  "LOCALS += @\"<br>\"\n"
                                  "HTML_PRINT LOCALS\n"));
        parameterIf.markLoadComplete();
        const auto parameterIfLine = parameterIf.lineAt(QStringLiteral("PARAMETER_IF.ERB"), 6);
        check(parameterIfLine && !parameterIfLine->arguments.isEmpty()
                  && parameterIfLine->arguments.first().ast
                  && parameterIfLine->arguments.first().ast->kind() == NodeKind::Variable,
              "differing literal branch attributes keep the stored value instead of replaying IF");

        // 标签结构不同的分支仍保留运行时变量读取。
        ProcessState differentIfState;
        EraParseTable differentIf(&differentIfState);
        loadStaged(differentIf, QStringLiteral("DIFFERENT_IF.ERB"),
                   QStringLiteral("IF LOCAL:0\n"
                                  "LOCALS = @\"<b>x</b>\"\n"
                                  "ELSE\n"
                                  "LOCALS = @\"<i>x</i>\"\n"
                                  "ENDIF\n"
                                  "HTML_PRINT LOCALS\n"));
        differentIf.markLoadComplete();
        const auto differentIfLine = differentIf.lineAt(QStringLiteral("DIFFERENT_IF.ERB"), 5);
        check(differentIfLine && !differentIfLine->arguments.isEmpty()
                  && differentIfLine->arguments.first().ast
                  && differentIfLine->arguments.first().ast->kind() == NodeKind::Variable,
              "IF 分支结果不同 -> 保留变量 AST 交运行期解析");
    }

    if (g_failures == 0) qDebug() << "\nALL PASSED";
    else qDebug() << "\nFAILURES:" << g_failures;
    return g_failures == 0 ? 0 : 1;
}
} // namespace

// ===========================================================================
// 原 test_index_bounds.cpp
// ===========================================================================
namespace index_bounds {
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
// test_index_bounds.cpp —— 「下标/尺寸越界」两处判定的护栏
//
// 背景：3/6（validateExpression）与 6/6（checkStaticValues）都判越界。
// 本测试把每个形态的**两处产物**逐字钉住，并锁死收敛后的契约：
//   * 每类事实只有一个生产者（indexbounds::issuePolicy 的 producer）；
//   * 6/6 是 3/6 的残余：同一行不允许既有 Pass3 的 RejectLine 又有 Pass6 的
//     ReportOnly（历史矛盾：`10 / 0` 曾同时得到两条）；
//   * 判定函数（下界、维度映射、常量下标、常量子树）只有 index_bounds 一份。
//
// 形态覆盖（数字 = 脚本行号）：
//   4  已声明数组的纯字面量越界        Pass3 RejectLine + 同趟告警；Pass6 让位
//   5  已声明数组的负字面量            Pass6 Warning/ReportOnly（3/6 看不见）
//   6  字面字符串下标（名表未命中）    Pass6 Error/ReportOnly
//   7  系统变量字面量越过尺寸          Pass6 Warning/ReportOnly（lengths 被清空）
//   8  系统变量负字面量                Pass6 Warning/ReportOnly
//   9  常量除零                        Pass3 RejectLine（唯一生产者；Pass6 让位）
//   10 除数字面 0、被除数含变量        Pass6 Error/ReportOnly（3/6 不求值）
//   11 二维数组缺下标                  Pass3 RejectLine
//   12 二维数组多下标                  Pass3 RejectLine
//   13 下标项数 > 3                    表达式解析先拒（3/6 的 n>3 分支用直接构造的 AST 锁）
//   14/15 常量表达式下标（10+0 / -1+0）与 18-25：装载期算出**一个字段**
//        （ExpressionNode::constantIndex），两趟只读它 —— 非负归 3/6、
//        负值归 6/6、求值失败归 3/6（见 indexbounds::issuePolicy）
//   16 VARSIZE 的下标被语言忽略        两趟都不判
//   26 复合赋值列表 / 27 赋值 const    只设 typeError、**没有** A 级拒绝诊断
//        -> validateArguments 的通用出口照常输出（抑制范围不含这两类）
//   28 赋值 const + 越界下标           同一行既有 A（越界）又有 B（const），
//        文本不同 = 不同事实 -> 两条都留（「本行有拒绝就抑制 B」会在这里红）
//
// 抑制契约（刀 57）：同一行、同一 typeError 现象的**镜像**只报一次。
//   A = 3/6 的 RejectLine 诊断（带 snippet，说的是真正原因）；
//   B = validateArguments 的通用出口 "%1 (%2)"（message 相同 + 原文后缀）。
// 判据是数据：ParseDiagnostics 把每条 RejectLine 登记成 (文件, 行, 消息) 的
// 拒绝事实；B 输出前查 hasRejectFact(file, line, typeError) —— 命中即抑制。
// 因此 4/9/11/12/14/17/18/19/21/23 各只剩 A；26/27 的 B 仍可见（它们没有
// 同文本的 A），28 行上「A + 不同文本的 B」也照常各留一条。
// ---------------------------------------------------------------------------



static int g_failures = 0;

static void check(bool cond, const QString& what) {
    if (cond) qDebug().noquote() << "  [ok ]" << what;
    else { qDebug().noquote() << "  [FAIL]" << what; ++g_failures; }
}

namespace {

const QString kFile = QStringLiteral("bounds.ERB");

QString serialize(const ParseDiagnostic& d) {
    return QStringList{
        QString::number(static_cast<int>(d.origin)),   // DiagOrigin 的稳定数值（无名字视图）
        QString::fromLatin1(diagSeverityName(d.severity)),
        QString::number(static_cast<int>(d.effect)),   // DiagEffect 的稳定数值
        d.code,
        QString::number(d.line),
        d.message,
    }.join(QLatin1Char('\t'));
}

QStringList serializeAll(const ParseDiagnostics& d) {
    QStringList out;
    for (const ParseDiagnostic& x : d.all()) out.append(serialize(x));
    return out;
}

QList<ParseDiagnostic> onLine(const ParseDiagnostics& d, int line) {
    QList<ParseDiagnostic> out;
    for (const ParseDiagnostic& x : d.all())
        if (x.file == kFile && x.line == line) out.append(x);
    return out;
}

QList<ParseDiagnostic> withOriginOnLine(const ParseDiagnostics& d, int line, DiagOrigin origin) {
    QList<ParseDiagnostic> out;
    for (const ParseDiagnostic& x : onLine(d, line))
        if (x.origin == origin) out.append(x);
    return out;
}

QStringList expectRow(DiagOrigin origin, DiagSeverity sev, DiagEffect effect, const char* code,
                      int line, const QString& message) {
    return {QString::number(static_cast<int>(origin)),
            QString::fromLatin1(diagSeverityName(sev)),
            QString::number(static_cast<int>(effect)),
            QString::fromLatin1(code),
            QString::number(line),
            message};
}

// 把「该行的产物」序列化后与期望逐条（顺序敏感）比对。
bool lineEquals(const ParseDiagnostics& d, int line, const QList<QStringList>& expected,
                QString* actualText = nullptr) {
    QStringList actual;
    for (const ParseDiagnostic& x : onLine(d, line)) actual.append(serialize(x));
    QStringList wanted;
    for (const QStringList& row : expected) wanted.append(row.join(QLatin1Char('\t')));
    if (actualText) *actualText = actual.join(QStringLiteral(" ⏎ "));
    return actual == wanted;
}

}  // namespace

int run_index_bounds(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);
    qDebug() << "Index/static bounds: one fact, one producer, two views";

    ProcessState state;
    EraParseTable table(&state);
    VariableStorage storage;
    ExpressionEvaluator evaluator;
    ConstantTable constantTable;   // 空表：任何名字都映射不到 -> 字符串下标必报
    table.setVariableStorage(&storage);
    table.setExpressionEvaluator(&evaluator);
    table.setConstantTable(&constantTable);

    const QStringList source = {
        QStringLiteral("@MAIN"),                    // 1
        QStringLiteral("#DIM ARR, 10"),             // 2
        QStringLiteral("#DIM A2, 3, 3"),            // 3
        QStringLiteral("PRINTV ARR:10"),            // 4
        QStringLiteral("PRINTV ARR:(-1)"),          // 5
        QStringLiteral("PRINTV ARR:\"x\""),         // 6
        QStringLiteral("PRINTV ITEM:5000"),         // 7
        QStringLiteral("PRINTV ITEM:(-1)"),         // 8
        QStringLiteral("PRINTV 10 / 0"),            // 9
        QStringLiteral("PRINTV A / 0"),             // 10
        QStringLiteral("PRINTV A2:1"),              // 11
        QStringLiteral("PRINTV A2:1:1:1"),          // 12
        QStringLiteral("PRINTV A2:1:1:1:1"),        // 13
        QStringLiteral("PRINTV ARR:(10+0)"),        // 14
        QStringLiteral("PRINTV ARR:(-1+0)"),        // 15
        QStringLiteral("VARSIZE ARR:500"),          // 16
        QStringLiteral("ARR:10 = 1"),               // 17 左值越界（另一条 3/6 路径）
        // ---- 常量表达式下标（本刀把「是不是常量、值是多少」收成装载期字段）----
        QStringLiteral("PRINTV ARR:LIDX"),          // 18 常量名（consts.ERH 的 LIDX=10）
        QStringLiteral("PRINTV ARR:(2*5)"),         // 19 常量算术（无空格）
        QStringLiteral("PRINTV ARR:(10-10)"),       // 20 常量算术（界内，负对照）
        QStringLiteral("PRINTV ARR:(10+0)"),        // 21 常量算术（越界）
        QStringLiteral("PRINTV ARR:(-1+0)"),        // 22 常量算术（负）
        QStringLiteral("PRINTV ARR:(1/0)"),         // 23 常量表达式求值失败
        QStringLiteral("PRINTV ITEM:(5000+0)"),     // 24 系统变量 + 常量算术越界
        QStringLiteral("PRINTV ITEM:(LIDX+1)"),     // 25 系统变量 + 常量名（界内，负对照）
        // ---- 抑制范围（刀 57）：只有「同一行 + 同一文本」的镜像被抑制 ----
        QStringLiteral("ARR += 1, 2"),              // 26 复合赋值列表：只设 typeError，无 A
        QStringLiteral("LIDX = 5"),                 // 27 赋值 const：只设 typeError，无 A
        QStringLiteral("LIDX:10 = 5"),              // 28 const + 越界下标：A 与 B 是两条不同事实
    };
    const AstResolver resolve = [&table](const QString& e) { return table.expressionAst(e); };
    QList<LogicalLine> lines;
    for (int i = 0; i < source.size(); ++i)
        lines.append(AstBuilder::build(source.at(i), ScriptPosition(kFile, i + 1, 1), resolve));
    // 常量放在头文件（文件级 #DIM 才是广域常量；.ERB 的 # 行必须紧跟 @label）。
    const QList<LogicalLine> constLines = {
        AstBuilder::build(QStringLiteral("#DIM CONST LIDX = 10"),
                          ScriptPosition(QStringLiteral("consts.ERH"), 1, 1), resolve),
    };
    check(table.loadScript(QStringLiteral("consts.ERH"), constLines, /*isHeaderFile=*/true),
          "常量头文件装载成功");
    check(table.loadScript(kFile, lines), "夹具装载成功");
    table.markLoadComplete();

    const ParseDiagnostics& diags = table.parseDiagnostics();
    const ScriptData* script = table.script(kFile);
    check(script != nullptr, "能取到夹具脚本");

    // ------------------------------------------------------------------
    // 1) 每行的 Pass3 / Pass6 产物（逐字、逐顺序）
    // ------------------------------------------------------------------
    qDebug() << "\n1) 形态 × 两处判定";

    const QString kArrOob = QStringLiteral("变量 ARR 常量下标越界");
    const QString kDivZero = QStringLiteral("发生了除以 0（运行到该行会失败）");
    const QString kNegArr = QStringLiteral("变量 ARR 的常量下标 -1 为负（下标下界恒为 0；运行期该访问静默失败）");
    const QString kNegItem = QStringLiteral("变量 ITEM 的常量下标 -1 为负（下标下界恒为 0；运行期该访问静默失败）");
    const QString kArrStr = QStringLiteral("变量 ARR 的字符串下标 \"x\" 未在常数名表中定义（运行到该行会失败）");
    const QString kItemSize = QStringLiteral("变量 ITEM 的常量下标 5000 越过其尺寸 1000（运行期读取为 0、写入被忽略）");
    const QString kDim = QStringLiteral("变量 A2 缺少参数或下标维数错误");
    const QString kTooMany = QStringLiteral("变量下标超过三项");
    const QString kLvalueOob = QStringLiteral("赋值左值必须为有效变量项（ARR:10：变量 ARR 常量下标越界）");

    // 3：3/6 判定（RejectLine）。validateArguments 的结构告警是同一事实的
    //    **镜像**（同文本 + 原文后缀），已由拒绝事实登记表抑制；6/6 让位。
    check(lineEquals(diags, 4, {
              expectRow(DiagOrigin::Pass3, DiagSeverity::Error, DiagEffect::RejectLine,
                        DiagCode::kArgCheck, 4, kArrOob),
          }), "4  声明数组纯字面量越界 -> 只 1 条 Pass3 RejectLine（镜像告警被抑制）；Pass6 0 条");
    check(withOriginOnLine(diags, 4, DiagOrigin::Pass6).isEmpty(),
          "4  Pass6 对已 RejectLine 的行不再产任何事实");

    // 4：3/6 的纯字面量检查看不见 -1（UnaryOp），6/6 唯一生产者。
    check(lineEquals(diags, 5, {
              expectRow(DiagOrigin::Pass6, DiagSeverity::Warning, DiagEffect::ReportOnly,
                        DiagCode::kStaticValue, 5, kNegArr),
          }), "5  负字面量 -> 仅 Pass6 Warning/ReportOnly（3/6 看不见）");

    // 5：字符串下标只有 6/6 看。
    check(lineEquals(diags, 6, {
              expectRow(DiagOrigin::Pass6, DiagSeverity::Error, DiagEffect::ReportOnly,
                        DiagCode::kStaticValue, 6, kArrStr),
          }), "6  字面字符串下标未命中名表 -> 仅 Pass6 Error/ReportOnly");

    // 6/7：系统变量尺寸与负下标都只有 6/6 看（3/6 的 lengths 被 walkApply 清空）。
    check(lineEquals(diags, 7, {
              expectRow(DiagOrigin::Pass6, DiagSeverity::Warning, DiagEffect::ReportOnly,
                        DiagCode::kStaticValue, 7, kItemSize),
          }), "7  系统变量尺寸越界 -> 仅 Pass6 Warning/ReportOnly");
    check(lineEquals(diags, 8, {
              expectRow(DiagOrigin::Pass6, DiagSeverity::Warning, DiagEffect::ReportOnly,
                        DiagCode::kStaticValue, 8, kNegItem),
          }), "8  系统变量负下标 -> 仅 Pass6 Warning/ReportOnly");

    // 8：历史矛盾点。旧行为 = Pass3 的泛化文案 RejectLine + Pass6 的除零
    //    ReportOnly（同一行两种 effect）。现在 3/6 是唯一生产者，文案也统一。
    check(lineEquals(diags, 9, {
              expectRow(DiagOrigin::Pass3, DiagSeverity::Error, DiagEffect::RejectLine,
                        DiagCode::kArgCheck, 9, kDivZero),
          }), "9  常量除零 -> 只 1 条 Pass3 RejectLine（唯一生产者，镜像告警被抑制）；Pass6 0 条");
    check(withOriginOnLine(diags, 9, DiagOrigin::Pass6).isEmpty(),
          "9  同一行不再出现 Pass3 RejectLine + Pass6 ReportOnly（历史矛盾已收敛）");

    // 9：被除数含变量时 3/6 的装载期求值不参与，6/6 是唯一生产者。
    check(lineEquals(diags, 10, {
              expectRow(DiagOrigin::Pass6, DiagSeverity::Error, DiagEffect::ReportOnly,
                        DiagCode::kStaticValue, 10, kDivZero),
          }), "10 动态除零（A / 0）-> 仅 Pass6 Error/ReportOnly");

    // 11/12/13：维数/项数由 3/6 判；6/6 对 n != full 直接返回。
    check(lineEquals(diags, 11, {
              expectRow(DiagOrigin::Pass3, DiagSeverity::Error, DiagEffect::RejectLine,
                        DiagCode::kArgCheck, 11, kDim),
          }), "11 二维数组缺下标 -> 1 条 Pass3 RejectLine（镜像被抑制）；Pass6 让位");
    check(lineEquals(diags, 12, {
              expectRow(DiagOrigin::Pass3, DiagSeverity::Error, DiagEffect::RejectLine,
                        DiagCode::kArgCheck, 12, kDim),
          }), "12 二维数组多下标 -> 1 条 Pass3 RejectLine（镜像被抑制）；Pass6 让位");
    // 13：四项下标在**表达式解析**阶段就被拒（test_expression_types 锁过），
    // 3/6 的 n>3 分支在正常源码路径上不可达 —— 这里记录“两趟都没有事实”的现状；
    // n>3 的判定本身在第 4 节用直接构造的 AST 锁住。
    check(onLine(diags, 13).isEmpty(),
          "13 四项下标被表达式解析先拒 -> 两趟都没有诊断（记录现状）");

    // 14/15 + 18-25：常量表达式的唯一定值在装载期字段里；两趟只读它。
    // 非负常量（含常量名/算术）在 lengths 已知时由 3/6 判上界、RejectLine；
    // 负值（3/6 不看下界）由 6/6 报；求值失败由 3/6 按 ConstantDivisionByZero /
    // ConstantIndexInvalid 处置。
    const auto row3 = [&](int line, const QString& msg) {
        return expectRow(DiagOrigin::Pass3, DiagSeverity::Error, DiagEffect::RejectLine,
                         DiagCode::kArgCheck, line, msg);
    };
    const auto warn3 = [&](int line, const QString& msg) {
        return expectRow(DiagOrigin::Pass3, DiagSeverity::Warning, DiagEffect::ReportOnly,
                         DiagCode::kArgCheck, line, msg);
    };
    const auto row6 = [&](int line, const QString& msg) {
        return expectRow(DiagOrigin::Pass6, DiagSeverity::Warning, DiagEffect::ReportOnly,
                         DiagCode::kStaticValue, line, msg);
    };
    check(lineEquals(diags, 14, {row3(14, kArrOob)}),
          "14 ARR:(10+0) -> 常量值 10 越界：1 条 Pass3 RejectLine（镜像被抑制）");
    check(lineEquals(diags, 15, {row6(15, kNegArr)}),
          "15 ARR:(-1+0) -> 常量值 -1：仅 Pass6 Warning/ReportOnly（下界归 6/6）");
    check(onLine(diags, 16).isEmpty(), "16 VARSIZE ARR:500 -> 两趟都不判（语言忽略其下标）");
    check(lineEquals(diags, 18, {row3(18, kArrOob)}),
          "18 ARR:LIDX（#DIM CONST 名 = 10）-> 1 条 Pass3 RejectLine（镜像被抑制）");
    check(lineEquals(diags, 19, {row3(19, kArrOob)}),
          "19 ARR:(2*5) -> 常量值 10 越界：1 条 Pass3 RejectLine（镜像被抑制）");
    check(onLine(diags, 20).isEmpty(), "20 ARR:(10-10) -> 常量值 0 界内：0 条");
    check(lineEquals(diags, 21, {row3(21, kArrOob)}),
          "21 ARR:(10+0) -> 常量值 10 越界：1 条 Pass3 RejectLine（镜像被抑制）");
    check(lineEquals(diags, 22, {row6(22, kNegArr)}),
          "22 ARR:(-1+0) -> 常量值 -1：仅 Pass6 Warning/ReportOnly");
    check(lineEquals(diags, 23, {
              expectRow(DiagOrigin::Pass3, DiagSeverity::Error, DiagEffect::RejectLine,
                        DiagCode::kArgCheck, 23, kDivZero),
          }), "23 ARR:(1/0) -> 装载期求值失败（除零），1 条 Pass3 RejectLine；文案不变、镜像被抑制");
    check(withOriginOnLine(diags, 23, DiagOrigin::Pass6).isEmpty(),
          "23 常量除零行上 Pass6 让位");
    check(lineEquals(diags, 24, {row6(24, kItemSize)}),
          "24 ITEM:(5000+0) -> 常量值 5000 越过系统尺寸：仅 Pass6");
    check(onLine(diags, 25).isEmpty(),
          "25 ITEM:(LIDX+1) -> 常量值 11 界内：0 条");
    check(lineEquals(diags, 17, {
              // 同一条事实在 3/6 内部有两个入口（实参循环 + 赋值左值专用诊断）——
              // 这是既有的**同趟 A/A 重复**，本刀不动（只抑制 A/B 镜像）；记录现状。
              expectRow(DiagOrigin::Pass3, DiagSeverity::Error, DiagEffect::RejectLine,
                        DiagCode::kArgCheck, 17, kArrOob),
              expectRow(DiagOrigin::Pass3, DiagSeverity::Error, DiagEffect::RejectLine,
                        DiagCode::kArgCheck, 17, kLvalueOob),
          }), "17 赋值左值越界 -> 2 条 Pass3 RejectLine；同文本镜像告警被抑制");

    // ------------------------------------------------------------------
    // 1b) 抑制范围 = 只吃「同一行 + 同一文本」的镜像（一份判定、一个查表）
    //
    //   17：A 在、B（kLvalueOob + 原文后缀）被抑制 —— 同一条事实只报一次；
    //   26：复合赋值列表，只设 typeError、没有 A -> B 照常输出；
    //   27/28：赋值 const 由只读事实直接拒绝；不再追加通用左值/下标诊断。
    // ------------------------------------------------------------------
    check(lineEquals(diags, 26, {
              warn3(26, QStringLiteral("复合赋值不允许列表 (ARR += 1, 2)")),
          }), "26 复合赋值不允许列表：没有 A，B 照常输出");
    check(lineEquals(diags, 27, {
              expectRow(DiagOrigin::Pass3, DiagSeverity::Error, DiagEffect::RejectLine,
                        DiagCode::kArgCheck, 27, QStringLiteral("赋值语句左边不能是只读变量")),
          }), "27 不能赋值 const：只保留一条 error");

    check(lineEquals(diags, 28, {
              expectRow(DiagOrigin::Pass3, DiagSeverity::Error, DiagEffect::RejectLine,
                        DiagCode::kArgCheck, 28, QStringLiteral("赋值语句左边不能是只读变量")),
          }), "28 const + 越界下标：只保留 const error");

    // 判据本身是数据：拒绝事实 = (文件, 行, 消息)。查表直接断言，不靠文本猜测。
    check(diags.hasRejectFact(kFile, 17, kLvalueOob),
          "查表：17 行登记了「左值无效」这条拒绝事实（B 因此被抑制）");
    check(diags.hasRejectFact(kFile, 17, kArrOob),
          "查表：17 行同时登记了「常量下标越界」这条拒绝事实（A/A 各一条都在）");
    check(!diags.hasRejectFact(kFile, 26, QStringLiteral("复合赋值不允许列表")),
          "查表：26 行没有拒绝事实（B 的文本未被登记）");
    check(diags.hasRejectFact(kFile, 27, QStringLiteral("赋值语句左边不能是只读变量")),
          "查表：27 行登记了 const 拒绝事实");
    check(diags.hasRejectFact(kFile, 28, QStringLiteral("赋值语句左边不能是只读变量")),
          "查表：28 行登记了 const 拒绝事实");
    check(!diags.hasRejectFact(kFile, 4, kLvalueOob),
          "查表：键含行号 —— 4 行不命中 17 行的事实");

    // ------------------------------------------------------------------
    // 2) 运行期事实：line.isError / argument.typeOk
    // ------------------------------------------------------------------
    qDebug() << "\n2) 运行期事实（line.isError / typeOk）";
    if (script) {
        const auto expectLineState = [script](int line, bool isError, bool typeOk, const char* what) {
            const LogicalLine& l = script->lines.at(line - 1);
            check(l.isError == isError && l.argument.typeOk == typeOk, QString::fromLatin1(what));
        };
        expectLineState(4, true, false, "4  RejectLine -> isError=true / typeOk=false");
        expectLineState(5, false, true, "8  仅 Pass6 -> isError=false / typeOk=true");
        expectLineState(6, false, true, "8  仅 Pass6 -> isError=false / typeOk=true");
        expectLineState(7, false, true, "8  仅 Pass6 -> isError=false / typeOk=true");
        expectLineState(8, false, true, "8  仅 Pass6 -> isError=false / typeOk=true");
        expectLineState(9, true, false, "9  常量除零 -> isError=true / typeOk=false");
        expectLineState(10, false, true, "10 动态除零 -> isError=false / typeOk=true");
        expectLineState(11, true, false, "11 缺下标 -> isError=true / typeOk=false");
        expectLineState(12, true, false, "12 多下标 -> isError=true / typeOk=false");
        expectLineState(13, false, true, "13 四项下标（解析期先拒）-> 不置错");
        expectLineState(14, true, false, "14 常量表达式越界 -> isError=true / typeOk=false");
        expectLineState(15, false, true, "15 常量表达式负下标（仅 6/6）-> 不置错");
        expectLineState(16, false, true, "16 VARSIZE -> 不置错");
        expectLineState(17, true, false, "17 左值越界 -> isError=true / typeOk=false");
        expectLineState(18, true, false, "18 常量名越界 -> isError=true / typeOk=false");
        expectLineState(19, true, false, "19 常量算术越界 -> isError=true / typeOk=false");
        expectLineState(20, false, true, "20 常量算术（界内）-> 不置错");
        expectLineState(21, true, false, "21 常量算术（越界）-> isError=true / typeOk=false");
        expectLineState(22, false, true, "22 常量算术（负，仅 6/6）-> 不置错");
        expectLineState(23, true, false, "23 常量除零 -> isError=true / typeOk=false");
        expectLineState(24, false, true, "24 系统变量常量算术越界（仅 6/6）-> 不置错");
        expectLineState(25, false, true, "25 系统变量常量名（界内）-> 不置错");
        expectLineState(26, true, false, "26 复合赋值列表（无 A）-> isError=true / typeOk=false");
        expectLineState(27, true, false, "27 赋值 const（A+B 不同文本）-> isError=true / typeOk=false");
    }

    // ------------------------------------------------------------------
    // 3) 合并后的最终列表：条数 + 顺序 + 每条字段
    // ------------------------------------------------------------------
    qDebug() << "\n3) 合并后的最终诊断列表";
    const QStringList all = serializeAll(diags);
    const QStringList expectedAll = {
        row3(4, kArrOob).join(QLatin1Char('\t')),
        row6(5, kNegArr).join(QLatin1Char('\t')),
        expectRow(DiagOrigin::Pass6, DiagSeverity::Error, DiagEffect::ReportOnly,
                  DiagCode::kStaticValue, 6, kArrStr).join(QLatin1Char('\t')),
        row6(7, kItemSize).join(QLatin1Char('\t')),
        row6(8, kNegItem).join(QLatin1Char('\t')),
        row3(9, kDivZero).join(QLatin1Char('\t')),
        expectRow(DiagOrigin::Pass6, DiagSeverity::Error, DiagEffect::ReportOnly,
                  DiagCode::kStaticValue, 10, kDivZero).join(QLatin1Char('\t')),
        row3(11, kDim).join(QLatin1Char('\t')),
        row3(12, kDim).join(QLatin1Char('\t')),
        row3(14, kArrOob).join(QLatin1Char('\t')),
        row6(15, kNegArr).join(QLatin1Char('\t')),
        row3(17, kArrOob).join(QLatin1Char('\t')),
        row3(17, kLvalueOob).join(QLatin1Char('\t')),
        row3(18, kArrOob).join(QLatin1Char('\t')),
        row3(19, kArrOob).join(QLatin1Char('\t')),
        row3(21, kArrOob).join(QLatin1Char('\t')),
        row6(22, kNegArr).join(QLatin1Char('\t')),
        row3(23, kDivZero).join(QLatin1Char('\t')),
        row6(24, kItemSize).join(QLatin1Char('\t')),
        // 复合赋值列表仍保留通用告警；CONST 行各只保留一条 error。
        warn3(26, QStringLiteral("复合赋值不允许列表 (ARR += 1, 2)")).join(QLatin1Char('\t')),
        expectRow(DiagOrigin::Pass3, DiagSeverity::Error, DiagEffect::RejectLine,
                  DiagCode::kArgCheck, 27, QStringLiteral("赋值语句左边不能是只读变量")).join(QLatin1Char('\t')),
        expectRow(DiagOrigin::Pass3, DiagSeverity::Error, DiagEffect::RejectLine,
                  DiagCode::kArgCheck, 28, QStringLiteral("赋值语句左边不能是只读变量")).join(QLatin1Char('\t')),
    };
    check(all.size() == 22, QString("最终列表 22 条（得到 %1）").arg(all.size()));
    check(all == expectedAll, "最终列表逐条（origin/severity/effect/code/line/message）且顺序一致");
    if (all != expectedAll) {
        qDebug().noquote() << "    expected:" << expectedAll.join(QStringLiteral(" | "));
        qDebug().noquote() << "    actual  :" << all.join(QStringLiteral(" | "));
    }

    // 核心不变量：任何一行只要 Pass3 判了 RejectLine，Pass6 就必须 0 条。
    bool noCrossPassConflict = true;
    for (int line = 1; line <= source.size(); ++line) {
        bool rejected = false;
        for (const ParseDiagnostic& x : withOriginOnLine(diags, line, DiagOrigin::Pass3))
            if (x.effect == DiagEffect::RejectLine) rejected = true;
        if (rejected && !withOriginOnLine(diags, line, DiagOrigin::Pass6).isEmpty())
            noCrossPassConflict = false;
    }
    check(noCrossPassConflict, "全表：Pass3 RejectLine 的行上 Pass6 一条也没有");

    // ------------------------------------------------------------------
    // 4) 处置表本身是数据：改一个 kind 的 effect，这里立即红
    // ------------------------------------------------------------------
    qDebug() << "\n4) 处置表（issuePolicy）";
    const auto& tooManyP = indexbounds::issuePolicy(indexbounds::Kind::TooManyIndices);
    check(tooManyP.severity == DiagSeverity::Error && tooManyP.effect == DiagEffect::RejectLine
              && tooManyP.producer == DiagOrigin::Pass3,
          "TooManyIndices -> Error/RejectLine/Pass3");
    const auto& declP = indexbounds::issuePolicy(indexbounds::Kind::DeclaredLiteralOutOfRange);
    check(declP.severity == DiagSeverity::Error && declP.effect == DiagEffect::RejectLine
              && declP.producer == DiagOrigin::Pass3,
          "DeclaredLiteralOutOfRange -> Error/RejectLine/Pass3");
    const auto& negP = indexbounds::issuePolicy(indexbounds::Kind::NegativeConstantIndex);
    check(negP.severity == DiagSeverity::Warning && negP.effect == DiagEffect::ReportOnly
              && negP.producer == DiagOrigin::Pass6,
          "NegativeConstantIndex -> Warning/ReportOnly/Pass6");
    const auto& sysP = indexbounds::issuePolicy(indexbounds::Kind::SystemSizeExceeded);
    check(sysP.severity == DiagSeverity::Warning && sysP.effect == DiagEffect::ReportOnly
              && sysP.producer == DiagOrigin::Pass6,
          "SystemSizeExceeded -> Warning/ReportOnly/Pass6");
    const auto& strP = indexbounds::issuePolicy(indexbounds::Kind::UnknownStringIndex);
    check(strP.severity == DiagSeverity::Error && strP.effect == DiagEffect::ReportOnly
              && strP.producer == DiagOrigin::Pass6,
          "UnknownStringIndex -> Error/ReportOnly/Pass6");
    const auto& constDivP = indexbounds::issuePolicy(indexbounds::Kind::ConstantDivisionByZero);
    check(constDivP.severity == DiagSeverity::Error && constDivP.effect == DiagEffect::RejectLine
              && constDivP.producer == DiagOrigin::Pass3,
          "ConstantDivisionByZero -> Error/RejectLine/Pass3（3/6 是唯一生产者）");
    const auto& dynDivP = indexbounds::issuePolicy(indexbounds::Kind::DynamicDivisionByZero);
    check(dynDivP.severity == DiagSeverity::Error && dynDivP.effect == DiagEffect::ReportOnly
              && dynDivP.producer == DiagOrigin::Pass6,
          "DynamicDivisionByZero -> Error/ReportOnly/Pass6");

    // 判定函数本身：唯一一份下界/维度规则。
    check(indexbounds::isOutOfRange(-1, 10) && indexbounds::isOutOfRange(10, 10)
              && !indexbounds::isOutOfRange(9, 10) && !indexbounds::isOutOfRange(5000, 0),
          "isOutOfRange：下界 0 / 上界 size / size<=0 不判");
    check(indexbounds::elementDimension(0, 2, true, 3) == -1
              && indexbounds::elementDimension(1, 2, true, 3) == 0
              && indexbounds::elementDimension(0, 2, false, 2) == 0,
          "elementDimension：角色号位不占元素维");
    const auto* arrOobNode = dynamic_cast<const VariableNode*>(lines.at(3).arguments.first().ast.data());
    const auto* arrNegNode = dynamic_cast<const VariableNode*>(lines.at(4).arguments.first().ast.data());
    const auto litIndex = arrOobNode && !arrOobNode->indices().isEmpty()
        ? arrOobNode->indices().first() : QSharedPointer<ExpressionNode>();
    const auto negIndex = arrNegNode && !arrNegNode->indices().isEmpty()
        ? arrNegNode->indices().first() : QSharedPointer<ExpressionNode>();
    check(litIndex && litIndex->constantIndex.isValid() && litIndex->constantIndex.value == 10,
          "constantIndex 字段：字面量 10（Value）");
    check(negIndex && negIndex->constantIndex.isValid() && negIndex->constantIndex.value == -1,
          "constantIndex 字段：负字面量 -1（Value，含符号）");

    const auto constIndexField = [&lines](int lineNo) -> indexbounds::ConstantIndex {
        const auto* v = dynamic_cast<const VariableNode*>(
            lines.at(lineNo - 1).arguments.first().ast.data());
        if (!v || v->indices().isEmpty() || !v->indices().first()) return {};
        return v->indices().first()->constantIndex;
    };
    check(constIndexField(18).isValid() && constIndexField(18).value == 10,
          "constantIndex 字段：18 常量名 LIDX -> Value 10");
    check(constIndexField(19).isValid() && constIndexField(19).value == 10,
          "constantIndex 字段：19 (2*5) -> Value 10");
    check(constIndexField(20).isValid() && constIndexField(20).value == 0,
          "constantIndex 字段：20 (10-10) -> Value 0");
    check(constIndexField(21).isValid() && constIndexField(21).value == 10,
          "constantIndex 字段：21 (10+0) -> Value 10");
    check(constIndexField(22).isValid() && constIndexField(22).value == -1,
          "constantIndex 字段：22 (-1+0) -> Value -1");
    check(constIndexField(23).isInvalid(),
          "constantIndex 字段：23 (1/0) -> Invalid（是常量但求值失败）");
    check(constIndexField(24).isValid() && constIndexField(24).value == 5000,
          "constantIndex 字段：24 (5000+0) -> Value 5000");
    check(constIndexField(25).isValid() && constIndexField(25).value == 11,
          "constantIndex 字段：25 (LIDX+1) -> Value 11");

    // 运行期行为不受影响：常量表达式下标本来就求值正确；本刀只新增装载期字段，
    // evaluate() 的路径一字不改。这里直接求值下标节点，锁住结果。
    const auto indexNodeOf = [&lines](int lineNo) -> QSharedPointer<ExpressionNode> {
        const auto* v = dynamic_cast<const VariableNode*>(lines.at(lineNo - 1).arguments.first().ast.data());
        return v && !v->indices().isEmpty() ? v->indices().first() : QSharedPointer<ExpressionNode>();
    };
    const auto evalIndex = [&](int lineNo) -> std::optional<qint64> {
        const auto node = indexNodeOf(lineNo);
        if (!node) return std::nullopt;
        const QVariant v = evaluator.evaluate(*node, &storage, nullptr,
                                              eravar::internName(QStringLiteral("MAIN")));
        return v.isValid() && v.canConvert<qint64>()
            ? std::optional<qint64>(v.value<qint64>()) : std::nullopt;
    };
    check(evalIndex(18) == 10, "运行期 18 ARR:LIDX 的下标求值 = 10（#DIM CONST 名）");
    check(evalIndex(19) == 10, "运行期 19 ARR:(2*5) 的下标求值 = 10");
    check(evalIndex(20) == 0,  "运行期 20 ARR:(10-10) 的下标求值 = 0");
    check(evalIndex(21) == 10, "运行期 21 ARR:(10+0) 的下标求值 = 10");
    check(evalIndex(22) == -1, "运行期 22 ARR:(-1+0) 的下标求值 = -1");
    check(evalIndex(24) == 5000, "运行期 24 ITEM:(5000+0) 的下标求值 = 5000");
    check(evalIndex(25) == 11, "运行期 25 ITEM:(LIDX+1) 的下标求值 = 11");

    // n>3 的判定本身（正常源码路径上表达式解析会先拒，见第 1 节 13 行）：
    VariableNode fourIndices(QStringLiteral("A2"));
    for (int i = 0; i < 4; ++i)
        fourIndices.addIndex(QSharedPointer<LiteralNode>::create(qint64(i)));
    check(validateExpression(fourIndices) == kTooMany,
          "validateExpression：下标项数 > 3 -> \"变量下标超过三项\"（3/6 的 RejectLine 事实）");

    // ------------------------------------------------------------------
    // 5) 重复运行幂等：两趟各自的切片不因再跑一次而改变
    // ------------------------------------------------------------------
    qDebug() << "\n5) 幂等";
    const QString before = all.join(QLatin1Char('\n'));
    table.checkStaticValues();
    check(serializeAll(table.parseDiagnostics()).join(QLatin1Char('\n')) == before,
          "checkStaticValues 重跑一次 -> 整份诊断逐字节相同");

    if (g_failures == 0) qDebug() << "\nALL PASSED";
    else qDebug() << "\nFAILURES:" << g_failures;
    return g_failures == 0 ? 0 : 1;
}
} // namespace

// ===========================================================================
// 原 test_erb_preprocessor.cpp
// ===========================================================================
namespace erb_preprocessor {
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
// test_erb_preprocessor.cpp
//
// 验证 ERB 行读入与预处理（对齐 C# Sub/EraStreamReader.ReadEnabledLine
// + GameProc/ErbLoader.PPState）：
//   1. '{' ... '}' 行连接（逻辑行取 '{' 所在物理行号，被吞并行留空）
//   2. [SKIPSTART]/[SKIPEND] 区域禁用
//   3. [IF]/[ELSEIF]/[ELSE]/[ENDIF] 宏开关（宏来自 .ERH 的 #DEFINE）
//   4. [IF_DEBUG]/[IF_NDEBUG]
//   5. _Rename.csv 替换（[[X]] -> 值）
//   6. 告警：'{' 未闭合 / [ENDIF] 不对应 / 括号后有多余内容
// ---------------------------------------------------------------------------



static int g_failures = 0;

static void check(bool cond, const QString& what) {
    if (cond) qDebug().noquote() << "  [ok ]" << what;
    else { qDebug().noquote() << "  [FAIL]" << what; ++g_failures; }
}

// 把处理结果拼成 "行号:文本" 便于断言
static QStringList dump(const QList<ErbSourceLine>& lines) {
    QStringList out;
    for (const ErbSourceLine& l : lines) {
        out << QStringLiteral("%1:%2").arg(l.physicalLine).arg(l.text);
    }
    return out;
}

int run_erb_preprocessor(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);

    qDebug() << "ErbPreprocessor test";
    qDebug() << "====================";

    qDebug() << "\n1) '{' ... '}' 行连接";
    {
        ErbPreprocessor pp;
        QStringList warns;
        const QString src =
            "@F(ARG)\n"
            "{\n"
            "#DIM A, 1, 2\n"
            "}\n"
            "#DIM B\n"
            "A = 1\n";
        const QList<ErbSourceLine> out = pp.process(src, &warns, "t.ERB").materialize();
        check(out.size() == 6, QString("物理行数 == 6（得到 %1）").arg(out.size()));
        check(out.size() > 1 && out[1].text == QStringLiteral("#DIM A, 1, 2"),
              QString("{ 行合并为 #DIM A, 1, 2（得到 %1）")
                  .arg(out.size() > 1 ? out[1].text : QString()));
        check(out.size() > 2 && out[2].text.isEmpty(), "被吞并行（#DIM A,1,2）为空");
        check(out.size() > 3 && out[3].text.isEmpty(), "'} ' 行本身为空");
        check(out.size() > 4 && out[4].text == QStringLiteral("#DIM B"), "合并结束后行号继续对齐");
        check(warns.isEmpty(), QString("无告警（得到 %1 条）").arg(warns.size()));
        check(dump(out).value(1).startsWith(QStringLiteral("2:")), "合并行取 '{' 所在的物理行号 2");
    }

    qDebug() << "\n1b) CRLF 续行不把 '\\r' 带进逻辑行";
    {
        ErbPreprocessor pp;
        QStringList warns;
        const QString src = "@F(ARG)\r\n{\r\n    PRINTFORML %ARG%\r\n}\r\n";
        const QList<ErbSourceLine> out = pp.process(src, &warns, "t.ERB").materialize();
        const QString joined = out.value(1).text;
        check(!joined.contains(QLatin1Char('\r')),
              QString("续行不含 CR（得到 %1）").arg(joined.toHtmlEscaped()));
        check(joined.contains(QStringLiteral("PRINTFORML %ARG%")),
              "续行正文保留（缩进是否保留由 FORM 语义决定）");
        check(warns.isEmpty(), "CRLF 续行无告警");
    }

    qDebug() << "\n2) [SKIPSTART] / [SKIPEND]";
    {
        ErbPreprocessor pp;
        QStringList warns;
        const QString src =
            "A = 1\n"
            "[SKIPSTART]\n"
            "CASE\n"
            "BROKEN EXPRESSION ###\n"
            "[SKIPEND]\n"
            "B = 2\n";
        const QList<ErbSourceLine> out = pp.process(src, &warns, "t.ERB").materialize();
        check(out.size() == 6, "行数保持（6）");
        check(out[0].text == QStringLiteral("A = 1"), "SKIPSTART 之前正常");
        check(out[2].text.isEmpty(), "SKIPSTART 区域内容被禁用");
        check(out[3].text.isEmpty(), "SKIPSTART 区域内容被禁用(2)");
        check(out[5].text == QStringLiteral("B = 2"), "SKIPEND 之后恢复");
    }

    qDebug() << "\n2b) 禁用区先识别结束指令，花括号与宏正文只在活动区处理";
    {
        ErbPreprocessor pp;
        pp.setMacroTable(ErbPreprocessor::collectMacroTable(QStringLiteral(
            "#DEFINE LOOPY LOOPY LOOPY\n"
            "#DEFINE SKIPEND BROKEN\n"
            "#DEFINE PRESENT 123\n")));
        pp.setMacros(QSet<QString>{QStringLiteral("PRESENT")});
        QStringList warns;
        const QString src = QStringLiteral(
            "[IF MISSING]\n"
            "[SKIPSTART]\n"
            "}\n"
            "LOOPY\n"
            "{\n"
            "  ;!;[SKIPEND]\n"
            "A = 1\n"
            "[ELSE]\n"
            "A = 2\n"
            "[ENDIF]\n"
            "[IF PRESENT]\n"
            "B = PRESENT\n"
            "[ENDIF]\n"
            "}\n");
        const QList<ErbSourceLine> out = pp.process(src, &warns, "t.ERB").materialize();
        check(dump(out) == QStringList({"1:", "2:", "3:", "4:", "5:", "6:", "7:", "8:",
                                       "9:A = 2", "10:", "11:", "12:B = 123", "13:", "14:"}),
              "SKIPEND 恢复外层禁用状态，ELSE 后恢复正文，IF 查询原宏名，物理行号对齐");
        check(warns == QStringList{QStringLiteral("t.ERB:14: 意外的行连接终止符 '}'")},
              QStringLiteral("只有活动区的 '}' 告警（得到 %1）").arg(warns.join(QLatin1String(" / "))));
    }

    qDebug() << "\n3) [IF 宏] / [ELSE] / [ENDIF]";
    {
        const QString src =
            "[IF DEBUG]\n"
            "PRINTDEBUG\n"
            "[ELSE]\n"
            "PRINTNORMAL\n"
            "[ENDIF]\n";
        {
            ErbPreprocessor pp;   // DEBUG 未定义
            QStringList warns;
            const QList<ErbSourceLine> out = pp.process(src, &warns, "t.ERB").materialize();
            check(out[1].text.isEmpty(), "未定义宏 -> 第一分支禁用");
            check(out[3].text == QStringLiteral("PRINTNORMAL"), "某分支启用");
        }
        {
            ErbPreprocessor pp;
            QStringList warns;
            pp.setMacros(QSet<QString>{QStringLiteral("DEBUG")});
            const QList<ErbSourceLine> out = pp.process(src, &warns, "t.ERB").materialize();
            check(out[1].text == QStringLiteral("PRINTDEBUG"), "定义了宏 -> 第一分支启用");
            check(out[3].text.isEmpty(), "ELSE 分支禁用");
        }
    }

    qDebug() << "\n4) [IF_DEBUG]";
    {
        const QString src = "[IF_DEBUG]\nA = 1\n[ELSE]\nB = 2\n[ENDIF]\n";
        ErbPreprocessor on;
        on.setDebugMode(true);
        QStringList w1;
        const QList<ErbSourceLine> r1 = on.process(src, &w1, "t.ERB").materialize();
        check(r1[1].text == QStringLiteral("A = 1"), "调试模式 -> IF_DEBUG 分支启用");

        ErbPreprocessor off;
        QStringList w2;
        const QList<ErbSourceLine> r2 = off.process(src, &w2, "t.ERB").materialize();
        check(r2[3].text == QStringLiteral("B = 2"), "非调试模式 -> ELSE 分支启用");
    }

    qDebug() << "\n5) _Rename.csv（[[X]] -> 值）";
    {
        const QString csv =
            ";comment\n"
            "0 , 你\n"
            "4 , 魅魔\n"
            "126 , 紫苑\n"
            "A\\,B , 带逗号\n"
            "noComma\n";
        const ErbPreprocessor::RenameMap map = ErbPreprocessor::parseRenameCsv(csv);
        check(map.value(QStringLiteral("[[你]]")) == QStringLiteral("0"), "[[你]] -> 0");
        check(map.value(QStringLiteral("[[魅魔]]")) == QStringLiteral("4"), "[[魅魔]] -> 4");
        check(map.value(QStringLiteral("[[带逗号]]")) == QStringLiteral("A,B"),
              QString("转义逗号：[[带逗号]] -> A,B（得到 %1）")
                  .arg(map.value(QStringLiteral("[[带逗号]]"))));
        check(!map.contains(QStringLiteral("[[noComma]]")), "无逗号的行被忽略");

        ErbPreprocessor pp;
        pp.setRenameMap(map);
        QStringList warns;
        const QList<ErbSourceLine> out =
            pp.process(QStringLiteral("FLAG:[[魅魔]] = [[你]]\n"), &warns, "t.ERB").materialize();
        check(out.value(0).text == QStringLiteral("FLAG:4 = 0"),
              QString("行内替换（得到 %1）").arg(out.value(0).text));
    }

    qDebug() << "\n6) #DEFINE 收集";
    {
        const QString erh =
            "#DEFINE 時間帯 TIME:2\n"
            "#DIM CONST X = 1\n"
            "#DEFINE GO_OUT_MAX_NO 10\n"
            ";#DEFINE IGNORED 1\n";
        const QSet<QString> macros = ErbPreprocessor::collectDefines(erh);
        check(macros.contains(QStringLiteral("時間帯")), "收集到 時間帯");
        check(macros.contains(QStringLiteral("GO_OUT_MAX_NO")), "收集到 GO_OUT_MAX_NO");
        check(!macros.contains(QStringLiteral("IGNORED")), "注释行不算");
        check(macros.size() == 2, QString("宏数 == 2（得到 %1）").arg(macros.size()));
    }

    qDebug() << "\n7) 告警";
    {
        ErbPreprocessor pp;
        QStringList warns;
        (void)pp.process(QStringLiteral("{\nA = 1\n"), &warns, "t.ERB");
        check(!warns.isEmpty() && warns.first().contains(QStringLiteral("缺少对应的 '}'")),
              "未闭合的 '{' 告警");

        warns.clear();
        (void)pp.process(QStringLiteral("[ENDIF]\n"), &warns, "t.ERB");
        check(!warns.isEmpty(), "[ENDIF] 不对应时告警");

        warns.clear();
        (void)pp.process(QStringLiteral("[SKIPSTART extra]\n"), &warns, "t.ERB");
        check(!warns.isEmpty(), "[SKIPSTART] 多余参数时告警");
    }

    qDebug() << "\n8) 宏自引用膨胀防护（fuel）";
    {
        // 头文件 `#DEFINE A A A`：每轮翻倍 —— 仅限 32 轮的旧实现会让装载期卡死
        // （实测 15s 不返回）。现在按体积上限截断：process 必须**返回**、给出告警、
        // 且该行按原文保留。
        ErbPreprocessor pp;
        ErbPreprocessor::MacroTable t;
        ErbPreprocessor::MacroDef def;
        def.body = QStringLiteral("A A");       // 替换体含宏名自身
        t.insert(QStringLiteral("A"), def);
        pp.setMacroTable(t);

        QStringList warns;
        const QList<ErbSourceLine> out = pp.process(QStringLiteral("PRINTL A\n"), &warns, "t.ERB").materialize();
        check(out.size() == 1, "自引用宏：process 正常返回（未卡死）");
        if (out.size() == 1) {
            check(out.first().text == QStringLiteral("PRINTL A"),
                  "超限后本行按原文保留（不产出膨胀文本）");
        }
        bool warned = false;
        for (const QString& w : warns) {
            if (w.contains(QStringLiteral("自我引用")) || w.contains(QStringLiteral("宏展开超过"))) {
                warned = true;
                break;
            }
        }
        check(warned, "宏展开触顶时给出告警（对齐 C# 疑似自我引用/循环引用宏）");
    }

    qDebug() << "\n9) #DEFINE 替换体不得吞掉行尾 ';' 注释";
    {
        // 回归：_SYSTEM_RPG.ERH 的宏体后带 `;注释`，收集时若不剥离，展开到
        // 语句中间会把本行剩余部分整段注释掉 —— 报「未识别的指令」且赋值被丢弃。
        const QString erh =
            "#DEFINE DG_フィルタ1\t\t 0250\t;フィルタ\n"
            "#DEFINE DEFRPG_EVENT_DB\t\tTRPG_FLAG_EVENT:(FLAG:RPG_進行中イベント)\t\t;イベント\n"
            "#DEFINE DEFRPG_CHARA_ALL_NUM (7000 + 100)\t;総キャラ数\n"
            "#DEFINE QUOTED \"a;b\"\t;字符串里的分号要保留\n";
        const ErbPreprocessor::MacroTable t = ErbPreprocessor::collectMacroTable(erh);

        check(t.value(QStringLiteral("DG_フィルタ1")).body == QStringLiteral("0250"),
              QString("对象宏体剥掉注释（得到 '%1'）")
                  .arg(t.value(QStringLiteral("DG_フィルタ1")).body));
        check(t.value(QStringLiteral("DEFRPG_EVENT_DB")).body
                  == QStringLiteral("TRPG_FLAG_EVENT:(FLAG:RPG_進行中イベント)"),
              QString("含下标/括号的宏体剥掉注释（得到 '%1'）")
                  .arg(t.value(QStringLiteral("DEFRPG_EVENT_DB")).body));
        check(t.value(QStringLiteral("DEFRPG_CHARA_ALL_NUM")).body
                  == QStringLiteral("(7000 + 100)"),
              QString("括号表达式宏体不被截断（得到 '%1'）")
                  .arg(t.value(QStringLiteral("DEFRPG_CHARA_ALL_NUM")).body));
        check(t.value(QStringLiteral("QUOTED")).body == QStringLiteral("\"a;b\""),
              QString("字符串字面量内的 ';' 保留（得到 '%1'）")
                  .arg(t.value(QStringLiteral("QUOTED")).body));

        // 端到端：`DEFRPG_EVENT_DB:0 = 0001` 展开后必须仍是完整赋值语句
        ErbPreprocessor pp;
        pp.setMacroTable(t);
        QStringList warns;
        const QList<ErbSourceLine> out =
            pp.process(QStringLiteral("DEFRPG_EVENT_DB:0 = 0001\n"), &warns, "t.ERB").materialize();
        check(out.value(0).text
                  == QStringLiteral("TRPG_FLAG_EVENT:(FLAG:RPG_進行中イベント):0 = 0001"),
              QString("展开后赋值语句完整（得到 '%1'）").arg(out.value(0).text));

        // 宏体里的 ';' 若属于注释，展开到表达式中同样不得截断后续代码
        QStringList w2;
        const QList<ErbSourceLine> out2 =
            pp.process(QStringLiteral("FOR L_I, 0, DEFRPG_CHARA_ALL_NUM\n"), &w2, "t.ERB").materialize();
        check(out2.value(0).text == QStringLiteral("FOR L_I, 0, (7000 + 100)"),
              QString("表达式位置展开不被截断（得到 '%1'）").arg(out2.value(0).text));
    }

    {
        const QString literal = QString::fromUtf8(R"ERB("<button title='say \"hello\"; &amp; tail'>START</button><br>")ERB");
        const auto macros = ErbPreprocessor::collectMacroTable(
            QStringLiteral("#DEFINE HTML_TEXT ") + literal + QStringLiteral(" ; comment\n"));
        check(macros.value(QStringLiteral("HTML_TEXT")).body == literal,
              "HTML macro escaped quotes do not expose entity semicolons to comments");
    }

    // C8: LexicalAnalyzer.cs:1198-1204 recursively lexes FORM expressions;
    // :1028-1029 expands their macros, but never the literal text segments.
    {
        ErbPreprocessor pp;
        pp.setMacroTable(ErbPreprocessor::collectMacroTable(QStringLiteral(
            "#DEFINE FIX_MACRO 42\n"
            "#DEFINE FIX_ADD(a,b) (a+b)\n"
            "#DEFINE FIX_TEXT \"x,(y)\"\n"
            "#DEFINE FIX_ID(a) a\n"
            "#DEFINE FIX_SELF FIX_SELF FIX_SELF\n")));
        const QList<QPair<QString, QString>> cases = {
            {R"ERB(@"{FIX_MACRO}")ERB", R"ERB(@"{42}")ERB"},
            {R"ERB(@"%FIX_MACRO%")ERB", R"ERB(@"%42%")ERB"},
            {R"ERB(@"{FIX_ADD(1,2)}")ERB", R"ERB(@"{(1+2)}")ERB"},
            {R"ERB(@"{FIX_ADD(FIX_MACRO,1)}")ERB", R"ERB(@"{(42+1)}")ERB"},
            {R"ERB(@"{FIX_ADD(1,{FIX_MACRO})}")ERB", R"ERB(@"{(1+{42})}")ERB"},
            {R"ERB("FIX_MACRO")ERB", R"ERB("FIX_MACRO")ERB"},
            {R"ERB("a{FIX_MACRO}b")ERB", R"ERB("a{FIX_MACRO}b")ERB"},
            {R"ERB(@"FIX_MACRO {FIX_MACRO} FIX_MACRO")ERB", R"ERB(@"FIX_MACRO {42} FIX_MACRO")ERB"},
            {R"ERBX(@"%FIX_TEXT% {FIX_MACRO}")ERBX", R"ERBX(@"%"x,(y)"% {42}")ERBX"},
            {R"ERBX(@"%FIX_ID("x,(y)")% {FIX_MACRO}")ERBX", R"ERBX(@"%"x,(y)"% {42}")ERBX"},
            {R"ERB(@"%FIX_ID(@"{FIX_MACRO}")%")ERB", R"ERB(@"%@"{42}"%")ERB"},
            {R"ERB(\@ FIX_MACRO ? FIX_MACRO {FIX_MACRO} # %FIX_MACRO% \@)ERB",
             R"ERB(\@ 42 ? FIX_MACRO {42} # %42% \@)ERB"},
            {R"ERB(@"\{FIX_MACRO\} \%FIX_MACRO")ERB", R"ERB(@"\{FIX_MACRO\} \%FIX_MACRO")ERB"},
        };
        for (const auto& [source, expected] : cases)
            check(pp.expandMacros(source) == expected, "C8 FORM macro boundaries: " + source);
        ErbPreprocessor::MacroAbort abort = ErbPreprocessor::MacroAbort::None;
        const QString self = QStringLiteral("@\"{FIX_SELF}\"");
        check(pp.expandMacros(self, &abort) == self && abort == ErbPreprocessor::MacroAbort::Count,
              "C8 FORM recursive macro retains per-line expansion fuel");
        auto large = pp.macroTable();
        large.insert("FIX_HUGE", { QString(ErbPreprocessor::kMaxExpandedLineLength + 1, 'x'), {} });
        pp.setMacroTable(large);
        abort = ErbPreprocessor::MacroAbort::None;
        const QString huge = QStringLiteral("@\"{FIX_HUGE}\"");
        check(pp.expandMacros(huge, &abort) == huge && abort == ErbPreprocessor::MacroAbort::Size,
              "C8 FORM macro retains expanded size fuel");
    }

    qDebug() << "\n====================";
    if (g_failures == 0) {
        qDebug() << "[SUCCESS] preprocessor tests passed";
        return 0;
    }
    qDebug() << "[FAILURE]" << g_failures << "check(s) failed";
    return 1;
}
} // namespace

// ===========================================================================
// 原 test_diagnostic_limits.cpp
// ===========================================================================
namespace diagnostic_limits {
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
// test_diagnostic_limits.cpp
//
// 「诊断的产量与出口」的规格。三件以前只靠人工看日志判断的事，现在是断言：
//
//   1. 装载期诊断的**产量**：`test/example` 自己必须干净 —— 不许出现
//      「函数声明之外使用了 # 行」与「变量未声明」两类诊断。
//      这两类意味着夹具里有**非法 ERB**（C# ErbLoader 同样不认），
//      症状是「断言悄悄不跑、整组假绿」，正是我们反复踩过的坑。
//      同时保留正向对照（同一套诊断必须仍能报出来），防止靠关掉检查把门变绿。
//   2. 加载期已定案的行在**运行期**的出口：不允许再冒成
//      「二元运算类型错误」「赋值左值必须为有效变量项」这类看不出病因的报错，
//      也不允许静默通过 —— 必须是可定位的加载期诊断文本。
//   3. `TRYC` / `TRYCALLFORM` 缺目标的**日志产量**：告警必须限流（同一目标
//      只报一次 + 一行汇总），否则一个 O(n²) 的初始化循环就能刷出几万行，
//      把真正要看的信息埋掉（eraTW 实测 79,026 行）。
// ---------------------------------------------------------------------------



// 夹具目录（组 0..57 的 ERB/CSV）：由 CMake 传入，避免相对 cwd 猜路径。
#ifndef ERA_TEST_EXAMPLE_DIR
#define ERA_TEST_EXAMPLE_DIR "test/example"
#endif

namespace {

int failures = 0;

void check(bool ok, const QString& what) {
    if (ok) {
        qInfo().noquote() << "PASS" << what;
    } else {
        qCritical().noquote() << "[FAIL]" << what;
        ++failures;
    }
}

// ---- 消息抓取：只在需要区间内安装，退出作用域立刻还原 ----------------
class MessageCapture {
public:
    MessageCapture() {
        m_prev = qInstallMessageHandler(&MessageCapture::handler);
        instance() = this;
    }
    ~MessageCapture() {
        qInstallMessageHandler(m_prev);
        instance() = nullptr;
    }
    [[nodiscard]] int count(const QString& needle) const {
        int n = 0;
        for (const QString& m : m_lines)
            if (m.contains(needle)) ++n;
        return n;
    }
    [[nodiscard]] QStringList matching(const QString& needle) const {
        QStringList out;
        for (const QString& m : m_lines)
            if (m.contains(needle)) out << m;
        return out;
    }
    [[nodiscard]] QString tail(int n) const { return m_lines.mid(-n).join(QLatin1String(" | ")); }

private:
    static MessageCapture*& instance() {
        static MessageCapture* s = nullptr;
        return s;
    }
    static void handler(QtMsgType, const QMessageLogContext&, const QString& msg) {
        if (instance()) instance()->m_lines << msg;
    }
    QStringList m_lines;
    QtMessageHandler m_prev = nullptr;
};

// ---- 装载 test/example：走生产路径（EraEngine::setGameDirectory）----
int testExampleIsDiagnosticClean() {
    qInfo().noquote() << "\n1) test/example 的装载期诊断必须干净";
    EraEngine engine;
    engine.setGameDirectory(QString::fromUtf8(ERA_TEST_EXAMPLE_DIR));
    const EraParseTable* table = engine.getParseTable();
    check(table != nullptr, "1) 解析表可查");
    if (!table) return failures;
    check(table->scriptCount() >= 50,
          QStringLiteral("1) 夹具确实装载了（%1 个脚本，≥50 才算真跑）").arg(table->scriptCount()));

    const QList<ParseDiagnostic> all = table->parseDiagnostics().all();
    QStringList sharpLines;
    QStringList undefined;
    for (const ParseDiagnostic& d : all) {
        if (d.code == DiagCode::kSharpLine)
            sharpLines << QStringLiteral("%1:%2 %3").arg(d.file).arg(d.line).arg(d.message);
        else if (d.code == DiagCode::kIdentifierUndefined)
            undefined << QStringLiteral("%1:%2 %3").arg(d.file).arg(d.line).arg(d.message);
    }
    if (!sharpLines.isEmpty())
        qCritical().noquote() << "  # 行在函数外：" << sharpLines.join(QLatin1String(" ; "));
    if (!undefined.isEmpty())
        qCritical().noquote() << "  未声明标识符：" << undefined.join(QLatin1String(" ; "));
    check(sharpLines.isEmpty(),
          QStringLiteral("1) 夹具里没有「函数声明之外使用了 # 行」（得到 %1 条）")
              .arg(sharpLines.size()));
    check(undefined.isEmpty(),
          QStringLiteral("1) 夹具里没有「变量未声明」（得到 %1 条）").arg(undefined.size()));

    // `CLEAR` 是**故意**留在 05_CONTROL.ERB 里的「报错探针」（C# 只有
    // CLEARLINE，没有 CLEAR）：用来验证未知指令会不会被报出来。这条断言把
    // 「报错是否正常」变成自动化检查 —— 探针被误删、或者检测坏掉，这里都会红。
    QStringList unknownInstructions;
    for (const ParseDiagnostic& d : all) {
        if (d.code == DiagCode::kUnknownInstruction)
            unknownInstructions << QStringLiteral("%1:%2 %3").arg(d.file).arg(d.line).arg(d.message);
    }
    check(unknownInstructions.size() == 1
              && unknownInstructions.first().contains(QLatin1String("05_CONTROL.ERB"))
              && unknownInstructions.first().contains(QLatin1String("CLEAR")),
          QStringLiteral("1) 未知指令探针（05_CONTROL.ERB 的 CLEAR）仍被报出（得到 %1 条：%2）")
              .arg(unknownInstructions.size())
              .arg(unknownInstructions.join(QLatin1String(" ; "))));

    // 正向对照：同一套诊断在构造出来的坏脚本上仍必须报出来。
    // 否则「夹具干净」可以靠关掉检查达成 —— 那种绿毫无意义。
    ProcessState probeState;
    EraParseTable probeTable(&probeState);
    probeTable.setStrictLoadDiagnostics(true);
    const QStringList badSource{
        QStringLiteral("#DIMS ORPHAN, 4"),
        QStringLiteral("@MAIN"),
        QStringLiteral("ORPHAN:0 = 1"),
        QStringLiteral("MISSING_ONE = 2"),
        QStringLiteral("RETURN"),
    };
    const auto built = probeTable.buildScriptAst(QStringLiteral("bad.ERB"), badSource,
                                                 QStringLiteral("bad.ERB"));
    probeTable.loadScript(QStringLiteral("bad.ERB"), built, false, QStringLiteral("bad.ERB"));
    probeTable.markLoadComplete();
    int sharp = 0;
    int unknown = 0;
    for (const ParseDiagnostic& d : probeTable.parseDiagnostics().all()) {
        if (d.code == DiagCode::kSharpLine) ++sharp;
        if (d.code == DiagCode::kIdentifierUndefined) ++unknown;
    }
    check(sharp == 1 && unknown == 2,
          QStringLiteral("1) 正向对照：坏脚本仍报出 1 条 # 行 + 2 条未声明（得到 %1 / %2）")
              .arg(sharp).arg(unknown));

    // 加载期已定案的行：不许在运行期变成「看不出病因」的报错。
    const QStringList badSource2{
        QStringLiteral("#DIMS ORPHAN, 2"),
        QStringLiteral("@MAIN"),
        QStringLiteral("ORPHAN:0 = 1"),
        QStringLiteral("RETURN"),
    };
    bool anyMisleading = false;
    bool reportedAtLoadPosition = false;
    {
        MessageCapture cap;
        ProcessState state;
        VariableStorage storage;
        EraParseTable table2(&state);
        ExecutionEngine engine2(&storage, nullptr);
        ExpressionEvaluator evaluator;
        engine2.setParseTable(&table2);
        engine2.setExpressionEvaluator(&evaluator);
        table2.setExpressionEvaluator(&evaluator);
        table2.setVariableStorage(&storage);
        table2.setStrictLoadDiagnostics(true);
        ScriptRunner runner2(&table2, &engine2, &state, &storage);
        runner2.setExpressionEvaluator(&evaluator);
        runner2.setStepLimit(100);
        const auto built2 = table2.buildScriptAst(QStringLiteral("bad2.ERB"), badSource2,
                                                  QStringLiteral("bad2.ERB"));
        table2.loadScript(QStringLiteral("bad2.ERB"), built2, false, QStringLiteral("bad2.ERB"));
        table2.markLoadComplete();
        table2.setEntryPoint(QStringLiteral("MAIN"));
        runner2.runToCompletion();
        anyMisleading = cap.count(QStringLiteral("二元运算类型错误")) > 0
            || cap.count(QStringLiteral("赋值左值必须为有效变量项")) > 0;
        reportedAtLoadPosition = cap.count(QStringLiteral("bad2.ERB:3")) > 0;
        if (anyMisleading || !reportedAtLoadPosition)
            qCritical().noquote() << "  运行期消息：" << cap.tail(6);
    }
    check(!anyMisleading, "1) 加载期失效的行在运行期不再冒成「二元运算类型错误」等误导报错");
    check(reportedAtLoadPosition, "1) 提示仍带文件名:行号（可定位到加载期结论）");
    return failures;
}

// ---- TRYC 缺目标的日志产量 ----
int testTrycLogVolume() {
    qInfo().noquote() << "\n2) TRYC / TRYCALLFORM 缺目标的告警必须限流";
    constexpr int kCalls = 100;
    QStringList source{QStringLiteral("@MAIN")};
    for (int i = 0; i < kCalls; ++i) source << QStringLiteral("TRYCALL NOSUCH_TARGET");
    source << QStringLiteral("RETURN");

    int trycLines = 0;
    QString tail;
    int state = -1;
    {
        MessageCapture cap;
        ProcessState st;
        VariableStorage storage;
        EraParseTable table(&st);
        ExecutionEngine engine(&storage, nullptr);
        ExpressionEvaluator evaluator;
        engine.setParseTable(&table);
        engine.setExpressionEvaluator(&evaluator);
        table.setExpressionEvaluator(&evaluator);
        table.setVariableStorage(&storage);
        ScriptRunner runner(&table, &engine, &st, &storage);
        runner.setExpressionEvaluator(&evaluator);
        runner.setStepLimit(kCalls * 4 + 50);
        const auto built = table.buildScriptAst(QStringLiteral("tryc.ERB"), source,
                                                QStringLiteral("tryc.ERB"));
        table.loadScript(QStringLiteral("tryc.ERB"), built, false, QStringLiteral("tryc.ERB"));
        table.markLoadComplete();
        table.setEntryPoint(QStringLiteral("MAIN"));
        state = int(runner.runToCompletion());
        trycLines = cap.count(QStringLiteral("NOSUCH_TARGET"));
        tail = cap.tail(4);
    }
    if (trycLines > 30) qCritical().noquote() << "  告警：" << tail;
    check(trycLines >= 1, "2) 缺目标仍会留下可查的痕迹（不是完全静默）");
    check(trycLines <= 30,
          QStringLiteral("2) %1 次同一目标的失败 ≤ 30 行告警（得到 %2 行）").arg(kCalls).arg(trycLines));
    check(state == int(ExecState::Halt) || state == int(ExecState::Continue),
          QStringLiteral("2) 缺目标不改变执行结果（state=%1）").arg(state));
    return failures;
}

} // namespace

int run_diagnostic_limits(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    qInfo().noquote() << "诊断产量与出口的规格（装载诊断 / 运行期出口 / TRYC 限流）";
    testExampleIsDiagnosticClean();
    testTrycLogVolume();
    if (failures == 0) {
        qInfo().noquote() << "\n[SUCCESS] 诊断产量契约全部通过";
        return 0;
    }
    qCritical().noquote() << QStringLiteral("\n[FAILED] %1 条不满足").arg(failures);
    return 1;
}
} // namespace
#undef ERA_TEST_EXAMPLE_DIR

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
    failures += suite_parse::era_parse_table::run_era_parse_table(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_parse::parse_table_ast::run_parse_table_ast(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_parse::parse_checks::run_parse_checks(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_parse::index_bounds::run_index_bounds(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_parse::erb_preprocessor::run_erb_preprocessor(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_parse::diagnostic_limits::run_diagnostic_limits(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    return failures == 0 ? 0 : 1;
}
