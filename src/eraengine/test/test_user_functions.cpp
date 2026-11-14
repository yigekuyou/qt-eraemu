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
// test_user_functions.cpp
//
// 验证「用户自定义函数」在 AST 中的建模（对齐 C# FunctionLabelLine +
// ErbLoader.parseLabel / Process.callFunction）：
//   1. 形参归类 classifyUserParam（ARG / ARGS / 私有变量）
//   2. 标签两种语法的解析：@F(A,B) 与 @F, ARGS, ARG, ARGS:1
//   3. 声明节点：名字 / 形参表 / #FUNCTION(FIX_S) 返回类型 / #SINGLE 等 / 体区间
//   4. 作用域与参数绑定：CALL 语句调用 + 式中调用（表达式函数）
//   5. 实参个数校验（解析期告警）
// ---------------------------------------------------------------------------

#include <QCoreApplication>
#include <QDebug>
#include <QStringList>

#include "ast/ast_builder.h"
#include "ast/user_function.h"
#include "ast/expression_evaluator.h"
#include "process_state.h"
#include "era_parse_table.h"
#include "execution_engine.h"
#include "script_runner.h"
#include "variable_storage.h"

static int g_failures = 0;

static void check(bool cond, const QString& what) {
    if (cond) qDebug().noquote() << "  [ok ]" << what;
    else { qDebug().noquote() << "  [FAIL]" << what; ++g_failures; }
}

static QList<LogicalLine> buildLines(EraParseTable& table, const QStringList& src) {
    const AstResolver resolve = [&table](const QString& e) { return table.expressionAst(e); };
    QList<LogicalLine> out;
    for (int i = 0; i < src.size(); ++i) {
        out.append(AstBuilder::build(src.at(i), ScriptPosition("test.ERB", i, 0), resolve));
    }
    return out;
}

// C# GetNonEventLabel selects one global declaration; the caller's file cannot
// change its body, parameter binding or private scope. Exercise both directory
// load indices and the direct-loader filename fallback, including synchronous
// expression calls and TRY-list return addresses.
static void testDuplicateFunctionCalls() {
    struct Case { QStringList body; bool jumps = false; bool method = false; };
    const QList<Case> cases = {
        {{"CALL TARGET(23)"}},
        {{"TRYCALL TARGET(23)"}},
        {{"CALLFORM TARGET(23)"}},
        {{"TRYCALLFORM TARGET(23)"}},
        {{"TRYCALLLIST", "FUNC MISSING", "FUNC TARGET(23)", "ENDFUNC"}},
        {{"JUMP TARGET(23)"}, true},
        {{"JUMPFORM TARGET(23)"}, true},
        {{"TRYJUMP TARGET(23)"}, true},
        {{"TRYJUMPFORM TARGET(23)"}, true},
        {{"TRYJUMPLIST", "FUNC MISSING", "FUNC TARGET(23)", "ENDFUNC"}, true},
        {{"FLAG:3 = TARGET(23)"}, false, true},
    };
    for (bool indexed : {false, true}) {
        for (bool bindBefore : {false, true}) {
            for (const Case& test : cases) {
                VariableStorage vars;
                ProcessState state;
                EraParseTable table(&state);
                ExecutionEngine engine(&vars, nullptr);
                ExpressionEvaluator evaluator;
                table.setVariableStorage(&vars);
                table.setExpressionEvaluator(&evaluator);
                engine.setParseTable(&table);
                engine.setExpressionEvaluator(&evaluator);
                ScriptRunner runner(&table, &engine, &state, &vars);
                runner.setExpressionEvaluator(&evaluator);
                runner.setTestBindBeforeEnter(bindBefore);
                runner.setStepLimit(200);
                // Explicit load order intentionally contradicts filename order.
                const QString winner = indexed ? "z-first.ERB" : "a-first.ERB";
                const QString caller = indexed ? "a-caller.ERB" : "z-caller.ERB";
                const auto load = [&](const QString& name, const QStringList& source, qint64 index) {
                    const auto built = table.buildScriptAst(name, source, name);
                    check(table.loadScript(name, built.lines, false, name, &built.scan, index),
                          "load duplicate-function fixture " + name);
                };
                QStringList target = {"@TARGET(VALUE:0)", "#DIM VALUE", "#DIM SCRATCH = 17"};
                if (test.method) target << "#FUNCTION";
                target << "FLAG:0 = VALUE" << "FLAG:1 = SCRATCH" << "GOTO DONE"
                       << "FLAG:0 = 998" << "$DONE" << "RETURN VALUE";
                load(winner, target, indexed ? 0 : -1);
                QStringList source = {"@MAIN"};
                if (test.jumps) source << "CALL DISPATCH" << "FLAG:2 = 1" << "RETURN" << "@DISPATCH";
                source << test.body << "FLAG:4 = 1" << "RETURN"
                       << "@TARGET(VALUE:0)" << "#DIM VALUE" << "#DIM SCRATCH = 99";
                if (test.method) source << "#FUNCTION";
                source << "FLAG:0 = 999" << "FLAG:1 = SCRATCH" << "$DONE" << "RETURN 999";
                load(caller, source, indexed ? 1 : -1);
                table.markLoadComplete();
                table.setEntryPoint("MAIN");
                const QString context = QString("%1 indexed=%2 bindBefore=%3")
                    .arg(test.body.join(" / ")).arg(indexed).arg(bindBefore);
                const UserFunctionDecl* info = table.userFunction("TARGET");
                check(info && info->script == winner, context + " selects global declaration");
                check(runner.runToCompletion() == ExecState::Halt, context + " terminates");
                check(vars.getFlag(0) == 23, context + " executes winner with bound private parameter");
                check(vars.getFlag(1) == 17, context + " uses winner's private initialization and GOTO scope");
                check(vars.getFlag(4) == (test.jumps ? 0 : 1), context + " preserves return address");
                if (test.jumps) check(vars.getFlag(2) == 1, context + " returns to dispatch caller");
                if (test.method) check(vars.getFlag(3) == 23, context + " returns expression result");
            }
        }
    }
}

int main(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);

    testDuplicateFunctionCalls();

    qDebug() << "User-defined function (AST) test";
    qDebug() << "================================";

    // =====================================================================
    qDebug() << "\n1) 形参归类 classifyUserParam";
    {
        const UserParamDecl a = classifyUserParam(QStringLiteral("ARG"));
        check(a.target == UserParamTarget::Arg && a.index == 0 && a.type == OperandType::Int,
              "ARG -> Arg(0) Int");
        const UserParamDecl a3 = classifyUserParam(QStringLiteral("ARG:2"));
        check(a3.target == UserParamTarget::Arg && a3.index == 2, "ARG:2 -> Arg(2)");
        const UserParamDecl s = classifyUserParam(QStringLiteral("ARGS"));
        check(s.target == UserParamTarget::Args && s.index == 0 && s.type == OperandType::Str,
              "ARGS -> Args(0) Str");
        const UserParamDecl s1 = classifyUserParam(QStringLiteral("ARGS:1"));
        check(s1.target == UserParamTarget::Args && s1.index == 1, "ARGS:1 -> Args(1)");
        const UserParamDecl v = classifyUserParam(QStringLiteral("PNAME"));
        check(v.target == UserParamTarget::LocalVar && v.varName == QStringLiteral("PNAME"),
              "PNAME -> 私有变量");
    }

    // =====================================================================
    qDebug() << "\n2) 标签语法解析（两种形参写法）";
    {
        ProcessState state;
        EraParseTable table(&state);
        VariableStorage storage;
        table.setVariableStorage(&storage);

        const AstResolver resolve = [&table](const QString& e) { return table.expressionAst(e); };

        const LogicalLine paren = AstBuilder::build(
            QStringLiteral("@F(A, B)"), ScriptPosition(QStringLiteral("t.ERB"), 0, 0), resolve);
        check(paren.kind == LineKind::FunctionLabel && paren.labelName == QStringLiteral("F"),
              "@F(A, B) -> labelName == F");
        check(paren.labelArgs() == QStringList({QStringLiteral("A"), QStringLiteral("B")}),
              "@F(A, B) -> labelArgs == [A, B]");

        const LogicalLine comma = AstBuilder::build(
            QStringLiteral("@IN_ROOM_MEMBER, ARGS, ARG, ARGS:1, ARG:1"),
            ScriptPosition(QStringLiteral("t.ERB"), 0, 0), resolve);
        check(comma.labelName == QStringLiteral("IN_ROOM_MEMBER"),
              "@IN_ROOM_MEMBER, ARGS, ... -> labelName == IN_ROOM_MEMBER");
        check(comma.labelArgs()
                  == QStringList({QStringLiteral("ARGS"), QStringLiteral("ARG"),
                                  QStringLiteral("ARGS:1"), QStringLiteral("ARG:1")}),
              "逗号式形参表解析正确");

        const LogicalLine defv = AstBuilder::build(
            QStringLiteral("@K17_RS, ARGS, ARGS:1 = \"/\", ARG = 1"),
            ScriptPosition(QStringLiteral("t.ERB"), 0, 0), resolve);
        check(defv.labelName == QStringLiteral("K17_RS"), "带默认值的形参表 -> labelName == K17_RS");
        check(defv.labelArgs()
                  == QStringList({QStringLiteral("ARGS"), QStringLiteral("ARGS:1"),
                                  QStringLiteral("ARG")}),
              "默认值 '=' 被剥离（ARGS / ARGS:1 / ARG）");

        const LogicalLine noArg = AstBuilder::build(
            QStringLiteral("@PLAIN"), ScriptPosition(QStringLiteral("t.ERB"), 0, 0), resolve);
        check(noArg.labelName == QStringLiteral("PLAIN") && noArg.labelArgs().isEmpty(),
              "@PLAIN -> 无形参");
    }

    // =====================================================================
    qDebug() << "\n3) 声明节点（形参 / 返回类型 / 标志 / 体区间）";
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
    QObject::connect(&state, &ProcessState::continueExecution,
                     &runner, &ScriptRunner::onContinueExecution);

    const QStringList src = {
        QStringLiteral("@MAIN"),                       // 0
        QStringLiteral("CALL STR_FN(3, \"hi\")"),       // 1  ARG<-3, ARGS<-"hi"
        QStringLiteral("AFTER_ARG = ARG"),                  // 2  ARG 应指向 LOCAL[0]
        QStringLiteral("AFTER_ARGS = STRLENS(ARGS)"),        // 3  ARGS 应指向 LOCALS[0]
        QStringLiteral("LOCAL = INT_FN(4)"),           // 4  式中调用
        QStringLiteral("RETURN"),                      // 5
        QStringLiteral("@STR_FN, ARG, ARGS"),          // 6  逗号式：arg0->ARG, arg1->ARGS
        QStringLiteral("OUT1 = ARG"),
        QStringLiteral("OUT2 = STRLENS(ARGS)"),                      // 7
        QStringLiteral("RETURN"),                      // 8
        QStringLiteral("@INT_FN(FIX_X)"),                  // 9  #FUNCTION
        QStringLiteral("#DIM FIX_X"),                      // 私有整型变量 -> Int
        QStringLiteral("#FUNCTION"),                   // 10
        QStringLiteral("RETURN FIX_X * 10"),               // 11
        QStringLiteral("@EVT()"),                      // 12 #SINGLE
        QStringLiteral("#SINGLE"),                     // 13
        QStringLiteral("RETURN")                       // 14
    };

    check(table.loadScript("main", buildLines(table, src)), "loadScript(main)");
    // 形参/返回类型要在 markLoadComplete（变量声明全部就绪）之后才定下来
    table.markLoadComplete();

    const UserFunctionDecl* strFn = table.userFunction("STR_FN");
    check(strFn != nullptr, "STR_FN 已注册");
    if (strFn) {
        check(strFn->paramCount() == 2, "STR_FN 形参 2 个");
        check(strFn->params.at(0).target == UserParamTarget::Arg
                  && strFn->params.at(0).index == 0, "形参0 -> ARG:0");
        check(strFn->params.at(1).target == UserParamTarget::Args
                  && strFn->params.at(1).index == 0, "形参1 -> ARGS:0");
        check(strFn->maxArgIndex == 0 && strFn->maxArgsIndex == 0, "maxArg/maxArgs 下标 == 0");
        check(!strFn->isMethod, "STR_FN 不是 #FUNCTION（语句函数）");
        check(strFn->labelLine == 6 && strFn->endLine == 9,
              QString("STR_FN 体区间 [%1, %2] == [6, 9]").arg(strFn->labelLine).arg(strFn->endLine));
    }

    const UserFunctionDecl* intFn = table.userFunction("INT_FN");
    check(intFn && intFn->isMethod && intFn->returnType == OperandType::Int,
          "INT_FN 是 #FUNCTION，返回 Int");
    check(intFn && intFn->paramCount() == 1 && intFn->params.at(0).target == UserParamTarget::LocalVar,
          "INT_FN 形参 FIX_X 归为私有变量");
    check(intFn && intFn->params.at(0).typeKnown && intFn->params.at(0).type == OperandType::Int,
          "INT_FN 形参 FIX_X 类型由 #DIM 回填为 Int（强类型）");

    const UserFunctionDecl* evt = table.userFunction("EVT");
    check(evt && evt->isSingle, "EVT 带 #SINGLE 标志");

    qDebug() << "\n4) 作用域与参数绑定（CALL 语句 + 式中调用）";
    table.setEntryPoint("MAIN");
    const ExecState st = runner.runToCompletion();
    check(st == ExecState::Halt, "执行到 Halt");
    check(storage.getGlobalInt1DInCurrentFrame("OUT1", 0) == 3, "ARG 收到第 1 个实参 3（ARG 目标）");
    check(storage.getGlobalInt1DInCurrentFrame("OUT2", 0) == 2,
          "ARGS 收到第 2 个实参 \"hi\"（STRLENS == 2）");
    check(storage.getLocalInt(0) == 40, "式中调用 INT_FN(4) -> 40（LOCAL 是用户函数局部槽）");

    check(storage.getGlobalInt1DInCurrentFrame("AFTER_ARG", 0) == 0, "CALL restores caller integer locals");
    check(storage.getGlobalInt1DInCurrentFrame("AFTER_ARGS", 0) == 0, "CALL restores caller string locals");

    // =====================================================================
    qDebug() << "\n5) 实参个数校验（解析期）";
    {
        ProcessState s2;
        EraParseTable t2(&s2);
        VariableStorage st2;
        t2.setVariableStorage(&st2);
        const QStringList bad = {
            QStringLiteral("@A"),
            QStringLiteral("B = ONE(1, 2, 3)"),   // ONE 只有 1 个形参 -> 实参过多
            QStringLiteral("RETURN"),
            QStringLiteral("@ONE(FIX_X)"),
            QStringLiteral("#FUNCTION"),
            QStringLiteral("RETURN FIX_X")
        };
        t2.loadScript("bad", buildLines(t2, bad));
        t2.markLoadComplete();
        const QString joined = t2.parseWarnings().join(QLatin1Char('\n'));
        check(joined.contains(QStringLiteral("实参过多")), "式中调用实参过多 -> 解析告警");
        check(joined.contains(QStringLiteral("ONE")), "告警含函数名 ONE");
    }

    // =====================================================================
    qDebug() << "\n6) 强类型：形参类型 / 返回类型 / 调用点校验";
    {
        ProcessState s3;
        EraParseTable t3(&s3);
        VariableStorage st3;
        t3.setVariableStorage(&st3);
        const QStringList typed = {
            QStringLiteral("@MAIN"),                 // 0
            QStringLiteral("R1 = TYPED(1, \"s\")"),  // 1 正确
            QStringLiteral("R2 = BAD(\"str\")"),     // 2 Str -> Int 形参：错误
            QStringLiteral("R3 = AUTOCONV(42)"),     // 3 Int -> Str 形参：允许（自动 TOSTR）
            QStringLiteral("R4 = TOOMANY(1, 2, 3)"), // 4 实参过多
            QStringLiteral("RETURN"),                // 5
            QStringLiteral("@TYPED(FIX_N, FIX_S)"),          // 6
            QStringLiteral("#DIM FIX_N"),                // 7
            QStringLiteral("#DIMS FIX_S"),               // 8
            QStringLiteral("#FUNCTION"),             // 9
            QStringLiteral("RETURN FIX_N"),              // 10
            QStringLiteral("@BAD(FIX_X)"),               // 11
            QStringLiteral("#DIM FIX_X"),                // 12
            QStringLiteral("#FUNCTION"),             // 13
            QStringLiteral("RETURN FIX_X"),              // 14
            QStringLiteral("@AUTOCONV(S2)"),         // 15
            QStringLiteral("#DIMS S2"),              // 16
            QStringLiteral("#FUNCTIONS"),            // 17
            QStringLiteral("RETURNF S2"),            // 18
            QStringLiteral("@TOOMANY(A)"),           // 19
            QStringLiteral("OUT1 = ARG"),
        QStringLiteral("OUT2 = STRLENS(ARGS)"),                // 20
            QStringLiteral("#FUNCTION"),             // 21
            QStringLiteral("RETURN A"),              // 22
            QStringLiteral("@CONCAT"), QStringLiteral("RESULTS = AUTOCONV(1) + \"x\"")
        };
        t3.loadScript(QStringLiteral("typed"), buildLines(t3, typed));
        t3.markLoadComplete();

        const UserFunctionDecl* tdecl = t3.userFunction("TYPED");
        check(tdecl && tdecl->paramCount() == 2, "TYPED 形参 2 个");
        check(tdecl && tdecl->params.at(0).typeKnown && tdecl->params.at(0).type == OperandType::Int,
              "形参 FIX_N（#DIM）-> Int");
        check(tdecl && tdecl->params.at(1).typeKnown && tdecl->params.at(1).type == OperandType::Str,
              "形参 FIX_S（#DIMS）-> Str");
        check(tdecl && tdecl->isMethod && tdecl->returnType == OperandType::Int,
              "TYPED #FUNCTION -> 返回 Int");

        const UserFunctionDecl* adecl = t3.userFunction("AUTOCONV");
        check(adecl && adecl->isMethod && adecl->returnType == OperandType::Str,
              "AUTOCONV #FUNCTIONS -> 返回 Str");
        check(adecl && adecl->params.at(0).typeKnown && adecl->params.at(0).type == OperandType::Str,
              "AUTOCONV 形参 S2（#DIMS）-> Str");

        const QString joined = t3.parseWarnings().join(QLatin1Char('\n'));

        check(joined.contains(QStringLiteral("BAD")) && joined.contains(QStringLiteral("字符串")),
              "Str 实参 -> Int 形参：报错（不能从字符串转换为整数）");
        check(!joined.contains(QStringLiteral("AUTOCONV")),
              "Int 实参 -> Str 形参：允许（自动 TOSTR，无告警）");
        check(!joined.contains(QStringLiteral("TYPED")), "类型匹配的调用无告警");
        check(joined.contains(QStringLiteral("TOOMANY")) && joined.contains(QStringLiteral("实参过多")),
              "实参过多：报错");

        // 式中调用：返回类型进入 AST 强类型
        const QSharedPointer<ExpressionNode> intCall = t3.lineAt("typed", 1)->arguments.at(1).ast;
        check(intCall && intCall->valueType() == OperandType::Int, "TYPED(...) 的 AST 类型 == Int");
        const QSharedPointer<ExpressionNode> strCall = t3.lineAt("typed", 3)->arguments.at(1).ast;
        check(strCall && strCall->valueType() == OperandType::Str, "AUTOCONV(...) 的 AST 类型 == Str");
        // 字符串返回值可直接参与字符串运算（强类型传播）
        const QSharedPointer<ExpressionNode> concat =
            t3.lineAt("typed", typed.size() - 1)->arguments.at(1).ast;
        check(concat && concat->valueType() == OperandType::Str, "AUTOCONV(1) + \"x\" -> Str");
    }

    // Rendering-style nested calls: parameters must survive LOCAL loops and
    // both implicit return forms (next function label and physical EOF).
    {
        VariableStorage vars;
        ProcessState ps;
        EraParseTable pt(&ps);
        ExecutionEngine ex(&vars, nullptr);
        ExpressionEvaluator ev;
        ex.setParseTable(&pt);
        ex.setExpressionEvaluator(&ev);
        pt.setVariableStorage(&vars);
        pt.setExpressionEvaluator(&ev);
        ScriptRunner run(&pt, &ex, &ps, &vars);
        run.setExpressionEvaluator(&ev);
        run.setStepLimit(10000);
        const QStringList program = {
            "@MAIN", "LOCAL = 99", "CALL ROW(7, 9)",
            "PRESERVED = LOCAL", "CALL COUNTER", "CALL COUNTER", "RETURN",
            "@COUNTER", "LOCAL = LOCAL + 1", "PERSISTED_LOCAL = LOCAL", "RETURN",
            "@ROW(ROWNUM, OTHER)", "#DIM ROWNUM", "#DIM OTHER",
            "FOR LOCAL:0, 0, 12", "FOR LOCAL:1, 0, 3",
            "CALL COLOR(ROWNUM, OTHER)", "CELLS = CELLS + 1", "NEXT", "NEXT",
            "AFTER_ROW = ROWNUM", "RETURN",
            "@COLOR(COLORNUM, SECOND)", "#DIM COLORNUM", "#DIM SECOND",
            "LOCAL = 123", "COLORNUM = COLORNUM + 1", "CALL LAST(COLORNUM, SECOND)",
            "AFTER_COLOR = COLORNUM",
            "@LAST(VALUE, SECOND)", "#DIM VALUE", "#DIM SECOND",
            "SEEN = VALUE * 100 + SECOND", "LOCAL = 456"
        };
        check(pt.loadScript("regression", buildLines(pt, program)), "load nested rendering regression");
        pt.markLoadComplete();
        pt.setEntryPoint("MAIN");
        check(run.runToCompletion() == ExecState::Halt, "nested rendering terminates");
        check(vars.getGlobalInt1DInCurrentFrame("CELLS", 0) == 36, "12 columns x 3 cells despite callee LOCAL writes");
        check(vars.getGlobalInt1DInCurrentFrame("SEEN", 0) == 809, "all call arguments evaluated in caller context");
        check(vars.getGlobalInt1DInCurrentFrame("AFTER_COLOR", 0) == 8, "EOF return restores named parameter");
        check(vars.getGlobalInt1DInCurrentFrame("AFTER_ROW", 0) == 7, "function-label return restores named parameter");
        check(vars.getGlobalInt1DInCurrentFrame("PRESERVED", 0) == 99, "explicit return restores caller LOCAL");
        check(vars.getGlobalInt1DInCurrentFrame("PERSISTED_LOCAL", 0) == 2, "function LOCAL persists between calls");
        check(!vars.hasParameter("ROWNUM") && !vars.hasParameter("VALUE"), "parameters do not leak after return");
    }
    {
        VariableStorage vars;
        ProcessState ps;
        EraParseTable pt(&ps);
        ExecutionEngine ex(&vars, nullptr);
        ExpressionEvaluator ev;
        ex.setParseTable(&pt); ex.setExpressionEvaluator(&ev);
        pt.setVariableStorage(&vars); pt.setExpressionEvaluator(&ev);
        ScriptRunner run(&pt, &ex, &ps, &vars);
        run.setExpressionEvaluator(&ev); run.setStepLimit(1000);
        const QStringList program = {
            "@MAIN", "FOR LOCAL, 0, 12", "ASCENDING_COUNT = ASCENDING_COUNT + 1", "NEXT",
            "FOR LOCAL, 3, -1, -1", "DESCENDING_COUNT = DESCENDING_COUNT + 1", "NEXT",
            "FOR LOCAL, 4, 4", "BAD = BAD + 1", "NEXT",
            "FOR LOCAL, 4, 4, -1", "BAD = BAD + 1", "NEXT",
            "FOR LOCAL, 0, 10, 0", "BAD = BAD + 1", "NEXT", "RETURN"
        };
        pt.loadScript("bounds", buildLines(pt, program)); pt.markLoadComplete(); pt.setEntryPoint("MAIN");
        check(run.runToCompletion() == ExecState::Halt, "FOR edge cases terminate");
        check(vars.getGlobalInt1DInCurrentFrame("ASCENDING_COUNT", 0) == 12, "FOR positive bound is exclusive");
        check(vars.getGlobalInt1DInCurrentFrame("DESCENDING_COUNT", 0) == 4, "FOR negative bound is exclusive");
        check(vars.getGlobalInt1DInCurrentFrame("BAD", 0) == 0, "equal bounds and zero step skip loop body");
    }

    {
        VariableStorage vars;
        ProcessState ps;
        EraParseTable pt(&ps);
        ExecutionEngine ex(&vars, nullptr);
        ExpressionEvaluator ev;
        ex.setParseTable(&pt); ex.setExpressionEvaluator(&ev);
        pt.setVariableStorage(&vars); pt.setExpressionEvaluator(&ev);
        ScriptRunner run(&pt, &ex, &ps, &vars);
        run.setExpressionEvaluator(&ev); run.setStepLimit(1000);
        const QStringList program = {
            "@MAIN", "CALL OUTER(6, 3)", "CALL OUTER(8, 4)", "RETURN",
            "@OUTER(POS:0, POS:1)", "#DIM POS, 2", "#DIM TEMP, 2",
            "TEMP:0 = POS:0 + 1", "TEMP:1 = POS:1 + 2",
            "CALL INNER(TEMP:0, TEMP:1)",
            "SEEN_X = POS:0", "SEEN_Y = POS:1", "SEEN_TEMP = TEMP:0", "RETURN",
            "@INNER(POS:0, POS:1)", "#DIM POS, 2", "#DIM TEMP, 2",
            "INNER_X = POS:0", "INNER_Y = POS:1", "TEMP:0 = 99", "RETURN"
        };
        pt.loadScript("private_arrays", buildLines(pt, program)); pt.markLoadComplete(); pt.setEntryPoint("MAIN");
        check(run.runToCompletion() == ExecState::Halt, "private array calls terminate");
        check(vars.getGlobalInt1DInCurrentFrame("SEEN_X", 0) == 8 && vars.getGlobalInt1DInCurrentFrame("SEEN_Y", 0) == 4,
              "nested collision helper preserves caller coordinate array");
        check(vars.getGlobalInt1DInCurrentFrame("SEEN_TEMP", 0) == 9, "same-name private scratch arrays isolated");
        check(vars.getGlobalInt1DInCurrentFrame("INNER_X", 0) == 9 && vars.getGlobalInt1DInCurrentFrame("INNER_Y", 0) == 6,
              "repeated CALL evaluates original argument AST on each invocation");
    }

    // NEXT must advance the actual variable after assignments in the body,
    // including nonzero LOCAL/ARG and global array slots.
    for (const QString& counter : QStringList{"LOCAL:0", "LOCAL:2", "ARG:1", "LOOP_COUNTER:2"}) {
        VariableStorage vars;
        ProcessState ps;
        EraParseTable pt(&ps);
        ExecutionEngine ex(&vars, nullptr);
        ExpressionEvaluator ev;
        ex.setParseTable(&pt); ex.setExpressionEvaluator(&ev);
        pt.setVariableStorage(&vars); pt.setExpressionEvaluator(&ev);
        ScriptRunner run(&pt, &ex, &ps, &vars);
        run.setExpressionEvaluator(&ev); run.setStepLimit(1000);
        const QStringList program = {
            "@MAIN", QString("FOR %1, 3, 0, -1").arg(counter),
            "DESCENDING_COUNT += 1", "SIF DESCENDING_COUNT == 1",
            QString("%1 += 1").arg(counter), "NEXT",
            QString("DESCENDING_FINAL = %1").arg(counter),
            QString("FOR %1, 0, 3, 1").arg(counter),
            "ASCENDING_COUNT += 1", "SIF ASCENDING_COUNT == 1",
            QString("%1 -= 1").arg(counter), "NEXT",
            QString("ASCENDING_FINAL = %1").arg(counter), "RETURN"
        };
        check(pt.loadScript("modified_counter", buildLines(pt, program)), "load counter assignment regression");
        pt.markLoadComplete(); pt.setEntryPoint("MAIN");
        check(run.runToCompletion() == ExecState::Halt, counter + " modified loops terminate");
        check(vars.getGlobalInt1DInCurrentFrame("DESCENDING_COUNT", 0) == 4,
              counter + " descending FOR rechecks counter incremented by first body");
        check(vars.getGlobalInt1DInCurrentFrame("ASCENDING_COUNT", 0) == 4,
              counter + " ascending FOR rechecks counter decremented by first body");
        check(vars.getGlobalInt1DInCurrentFrame("DESCENDING_FINAL", 0) == 0
                  && vars.getGlobalInt1DInCurrentFrame("ASCENDING_FINAL", 0) == 3,
              counter + " modified loops retain exclusive bounds");
    }

    // eraTetris CHECK_STAGE_LINE / DELETE_STAGE_LINE pattern, with each
    // STAGE entry holding the occupied-cell count of one row. Adjacent full
    // rows must both be cleared by revisiting the row shifted down by CALL.
    {
        VariableStorage vars;
        ProcessState ps;
        EraParseTable pt(&ps);
        ExecutionEngine ex(&vars, nullptr);
        ExpressionEvaluator ev;
        ex.setParseTable(&pt); ex.setExpressionEvaluator(&ev);
        pt.setVariableStorage(&vars); pt.setExpressionEvaluator(&ev);
        ScriptRunner run(&pt, &ex, &ps, &vars);
        run.setExpressionEvaluator(&ev); run.setStepLimit(1000);
        const QStringList program = {
            "@MAIN", "STAGE:0 = 4", "STAGE:1 = 10", "STAGE:2 = 10",
            "CALL CHECK_STAGE_LINE", "RETURN",
            "@CHECK_STAGE_LINE", "FOR LOCAL:0, 2, -1, -1",
            "VISITS += 1", "CALL CHECK_STAGE_LINE_MINO_COUNT(LOCAL:0)",
            "IF RESULT:0 == 10", "CALL DELETE_STAGE_LINE(LOCAL:0)",
            "CLEARED += 1", "LOCAL:0 += 1", "ENDIF", "NEXT", "RETURN",
            "@CHECK_STAGE_LINE_MINO_COUNT(ROW)", "#DIM ROW", "RETURN STAGE:ROW",
            "@DELETE_STAGE_LINE(ROW)", "#DIM ROW", "FOR LOCAL:0, ROW, 0, -1",
            "STAGE:(LOCAL:0) = STAGE:(LOCAL:0 - 1)", "NEXT", "STAGE:0 = 0", "RETURN"
        };
        check(pt.loadScript("clear_lines", buildLines(pt, program)), "load shifted-row regression");
        pt.markLoadComplete(); pt.setEntryPoint("MAIN");
        check(run.runToCompletion() == ExecState::Halt, "shifted-row clearing terminates");
        check(vars.getGlobalInt1DInCurrentFrame("CLEARED", 0) == 2, "both adjacent full rows are cleared");
        check(vars.getGlobalInt1DInCurrentFrame("VISITS", 0) == 5, "each cleared row is rechecked after shifting");
        check(vars.getGlobalInt1DInCurrentFrame("STAGE", 0) == 0 && vars.getGlobalInt1DInCurrentFrame("STAGE", 1) == 0
                  && vars.getGlobalInt1DInCurrentFrame("STAGE", 2) == 4,
              "partial row shifts to bottom and vacated rows are empty");
    }

    // eraTW new-game menu: indexed string parameters are collected into a
    // private array and passed by REF to a loop bounded by VARSIZE.
    {
        VariableStorage vars;
        ProcessState ps;
        EraParseTable pt(&ps);
        ExecutionEngine ex(&vars, nullptr);
        ExpressionEvaluator ev;
        ex.setParseTable(&pt); ex.setExpressionEvaluator(&ev);
        pt.setVariableStorage(&vars); pt.setExpressionEvaluator(&ev);
        ScriptRunner run(&pt, &ex, &ps, &vars);
        run.setExpressionEvaluator(&ev); run.setStepLimit(1000);
        const QStringList program = {
            "@MAIN", "CALL COLLECT(\"START\", \"ROLE\")", "RETURN",
            "@COLLECT(choices:0=\"\", choices:1=\"\")", "#DIMS choices, 10",
            "OUTER_SIZE = VARSIZE(\"choices\")", "CALL INSPECT(choices)", "RETURN",
            "@INSPECT(refChoices, cancel=-1)", "#DIMS REF refChoices, 0", "#DIMS html", "#DIM DYNAMIC cancel",
            "REF_SIZE = VARSIZE(\"refChoices\")", "FOR LOCAL, 0, VARSIZE(\"refChoices\")",
            "IF refChoices:LOCAL != \"\"", "html += refChoices:LOCAL", "NONEMPTY += 1", "ENDIF",
            "NEXT", "HTML_LEN = STRLENS(html)", "RETURN"
        };
        check(pt.loadScript("ref_menu", buildLines(pt, program)), "load REF menu regression");
        pt.markLoadComplete(); pt.setEntryPoint("MAIN");
        check(run.runToCompletion() == ExecState::Halt, "REF menu loop terminates");
        qDebug() << "  measured OUTER_SIZE=" << vars.getGlobalInt1DInCurrentFrame("OUTER_SIZE", 0)
                 << "REF_SIZE=" << vars.getGlobalInt1DInCurrentFrame("REF_SIZE", 0)
                 << "NONEMPTY=" << vars.getGlobalInt1DInCurrentFrame("NONEMPTY", 0);
        check(vars.getGlobalInt1DInCurrentFrame("REF_SIZE", 0) == 10, "VARSIZE follows REF private array");
        qDebug() << "  measured HTML_LEN=" << vars.getGlobalInt1DInCurrentFrame("HTML_LEN", 0);
        check(vars.getGlobalInt1DInCurrentFrame("NONEMPTY", 0) == 2, "REF reads indexed string parameters");
        const UserFunctionDecl* inspect = pt.userFunction("INSPECT");
        check(inspect && inspect->params.value(0).isReference, "#DIMS REF annotates matching parameter");
        check(inspect && inspect->params.value(1).hasDefault
                  && inspect->params.value(1).defaultInt == -1,
              "function default parameter is retained in AST");
        EraParseTable compiler(nullptr);
        const auto ast = compiler.expressionAst(QStringLiteral("\"ROLE\" + \"!\""));
        check(ast && ast->valueType() == OperandType::Str && ast->isStaticallyTyped(),
              "string concatenation remains statically string-typed");
    }

    {
        ProcessState ps;
        EraParseTable pt(&ps);
        VariableStorage vs;
        ExpressionEvaluator ev;
        pt.setVariableStorage(&vs);
        pt.setExpressionEvaluator(&ev);
        ExecutionEngine ex(&vs, nullptr);
        ex.setParseTable(&pt);
        ex.setExpressionEvaluator(&ev);
        ScriptRunner run(&pt, &ex, &ps, &vs);
        run.setExpressionEvaluator(&ev);
        const QStringList source = {
            "@MAIN", "CALL TWO", "CALL THREE", "RETURN",
            "@TWO", "#DIM GRID, 2, 3", "GRID:1:0 = 17", "GRID:1:2 = 29",
            "OUT2D = GRID:1:2", "OUT2DINC = ++GRID:1:2", "OUT2DZERO = GRID:1:0", "RETURN",
            "@THREE", "#DIM GRID, 2, 3, 4", "GRID:1:2:0 = 41", "GRID:1:2:3 = 53",
            "OUT3D = GRID:1:2:3", "OUT3DINC = ++GRID:1:2:3", "OUT3DZERO = GRID:1:2:0", "RETURN"
        };
        pt.loadScript("scoped", buildLines(pt, source));
        pt.markLoadComplete();
        pt.setEntryPoint("MAIN");
        check(run.runToCompletion() == ExecState::Halt, "scoped arrays complete");
        check(vs.getGlobalInt1DInCurrentFrame("OUT2D", 0) == 29 && vs.getGlobalInt1DInCurrentFrame("OUT2DINC", 0) == 30
                  && vs.getGlobalInt1DInCurrentFrame("OUT2DZERO", 0) == 17, "private 2D read and increment preserve second index");
        check(vs.getGlobalInt1DInCurrentFrame("OUT3D", 0) == 53 && vs.getGlobalInt1DInCurrentFrame("OUT3DINC", 0) == 54
                  && vs.getGlobalInt1DInCurrentFrame("OUT3DZERO", 0) == 41, "same name in another scope uses 3D indices");
    }

    // =====================================================================
    // 标签名大小写不敏感（对齐 C# ErbLoader.LabelDic 以 ToUpper 为键）
    // 回归：eraTW `@ForagePlaceName`（混大小写）经式子 `%ForagePlaceName(x)%`
    // 调用，曾因求值回调把名字 toUpper 后去查**大小写敏感**的 labelPositions
    // 而恒返回 0 —— 「採集場所一覧」选项全显示成 0、输入 99 无法返回。
    qDebug() << "\n7) 标签名大小写不敏感（式子调用混大小写用户函数）";
    {
        VariableStorage vs;
        ProcessState ps;
        EraParseTable pt(&ps);
        ExecutionEngine ex(&vs, nullptr);
        ExpressionEvaluator ev;
        ex.setParseTable(&pt);
        ex.setExpressionEvaluator(&ev);
        pt.setVariableStorage(&vs);
        pt.setExpressionEvaluator(&ev);
        ScriptRunner run(&pt, &ex, &ps, &vs);
        run.setExpressionEvaluator(&ev);
        run.setStepLimit(10000);
        const QStringList program = {
            QStringLiteral("@MAIN"),
            QStringLiteral("MIXED_LEN = STRLENS(MixStr())"),   // 式子调用混大小写 #FUNCTIONS
            QStringLiteral("LOWER_LEN = STRLENS(mixstr())"),   // 全小写调用（大小写不敏感）
            QStringLiteral("CALL PlainFn"),                    // 语句调用（对照）
            QStringLiteral("RETURN"),
            QStringLiteral("@MixStr()"),
            QStringLiteral("#FUNCTIONS"),
            QStringLiteral("RETURNF \"ok\""),
            QStringLiteral("@PLAINFN"),
            QStringLiteral("PLAIN_OUT = 7"),
            QStringLiteral("RETURN")
        };
        check(pt.loadScript("case", buildLines(pt, program)), "load mixed-case function script");
        pt.markLoadComplete();
        pt.setEntryPoint("MAIN");
        check(run.runToCompletion() == ExecState::Halt, "mixed-case function script completes");
        check(vs.getGlobalInt1DInCurrentFrame("MIXED_LEN", 0) == 2,
              "式子 %MixStr()% -> \"ok\"（STRLENS == 2，混大小写标签能查到）");
        check(vs.getGlobalInt1DInCurrentFrame("LOWER_LEN", 0) == 2,
              "式子 %mixstr()% 大小写不敏感 -> 2");
        check(vs.getGlobalInt1DInCurrentFrame("PLAIN_OUT", 0) == 7, "CALL PlainFn 语句调用正常");
    }

    // =====================================================================
    // REF 形参绑定到**系统变量**（对齐 C#：实参可以是系统变量）
    // 回归：eraTW `@PRINT_TARGET_IMAGE(ターゲット)` 用 `#DIM REF ターゲット`
    // 接收系统变量 TARGET（`CALL PRINT_TARGET_IMAGE(TARGET)`）。此前 REF 别名
    // 只在用户全局槽生效，系统变量按名字分派到各自数组（m_target）—— 函数内
    // `SIF !ターゲット` 恒读 0 提前 RETURN，「画像表示设定」的示例立絵整块消失
    // （`1,0,400,97` 界面图片没有）。修复：系统变量的读写/长度先经引用表解析。
    qDebug() << "\n8) REF 形参 ← 系统变量 TARGET（eraTW 画像表示回归）";
    {
        VariableStorage vs;
        ProcessState ps;
        EraParseTable pt(&ps);
        ExecutionEngine ex(&vs, nullptr);
        ExpressionEvaluator ev;
        ex.setParseTable(&pt);
        ex.setExpressionEvaluator(&ev);
        pt.setVariableStorage(&vs);
        pt.setExpressionEvaluator(&ev);
        ScriptRunner run(&pt, &ex, &ps, &vs);
        run.setExpressionEvaluator(&ev);
        run.setStepLimit(10000);
        const QStringList program = {
            QStringLiteral("@MAIN"),
            QStringLiteral("TARGET = 7"),        // 系统变量 TARGET（非用户全局）
            QStringLiteral("TARGET:5 = 55"),
            QStringLiteral("CALL Grab(TARGET)"),  // REF 形参接收系统变量
            QStringLiteral("RETURN"),
            QStringLiteral("@Grab(ターゲット)"),
            QStringLiteral("#DIM REF ターゲット"),
            QStringLiteral("OUT_SCALAR = ターゲット"),     // 读标量（下标 0）
            QStringLiteral("OUT_ELEM = ターゲット:5"),     // 读元素（REF 数组）
            QStringLiteral("ターゲット:2 = 22")            // 经 REF 写回系统变量
        };
        check(pt.loadScript("case", buildLines(pt, program)), "load REF-to-system-variable script");
        pt.markLoadComplete();
        pt.setEntryPoint("MAIN");
        check(run.runToCompletion() == ExecState::Halt, "REF-to-system-variable script completes");
        check(vs.getGlobalInt1DInCurrentFrame("OUT_SCALAR", 0) == 7,
              "REF 形参读到系统变量 TARGET=7（此前恒 0 → 图片没有）");
        check(vs.getGlobalInt1DInCurrentFrame("OUT_ELEM", 0) == 55,
              "REF 形参数组元素 ターゲット:5 -> 55（经系统变量 TARGET 解析）");
        check(vs.getSystemVariable(QStringLiteral("TARGET"), 2) == 22,
              "经 REF 写回系统变量 TARGET:2 = 22");
    }

    // ---- `#DIM DYNAMIC` 私有变量：每次 CALL 重新初始化（C# ScopeIn/ScopeOut）----
    // FL3.8 的缩略图排版把 COL/ROW 声明成 DYNAMIC，靠「进来就是 0」算 rect。
    // 移植侧此前把所有私有变量当 STATIC，COL/ROW 会带着上一次调用的值继续涨，
    // 缩略图因此整体偏移并分到两条视觉行上（按钮点击位置跟着错）。
    {
        VariableStorage vars;
        ProcessState ps;
        EraParseTable pt(&ps);
        ExecutionEngine ex(&vars, nullptr);
        ExpressionEvaluator ev;
        ex.setParseTable(&pt); ex.setExpressionEvaluator(&ev);
        pt.setVariableStorage(&vars); pt.setExpressionEvaluator(&ev);
        ScriptRunner run(&pt, &ex, &ps, &vars);
        run.setExpressionEvaluator(&ev); run.setStepLimit(1000);
        const QStringList program = {
            QStringLiteral("@MAIN"),
            QStringLiteral("CALL THUMBS(3)"),
            QStringLiteral("FIRST = LAST_COL"),      // 第 1 次调用结束时的 COL
            QStringLiteral("CALL THUMBS(3)"),
            QStringLiteral("SECOND = FIRST_COL"),    // 第 2 次调用**进入时**的 COL
            QStringLiteral("RETURN"),
            QStringLiteral("@THUMBS(FIX_N)"),
            QStringLiteral("#DIM FIX_N"),
            QStringLiteral("#DIM DYNAMIC COL"),
            QStringLiteral("#DIM DYNAMIC ROW"),
            QStringLiteral("#DIM STATIC KEEP"),
            QStringLiteral("FIRST_COL = COL"),       // DYNAMIC：每次进入都应是 0
            QStringLiteral("FIRST_ROW = ROW"),
            QStringLiteral("KEEP_AT_ENTRY = KEEP"),  // STATIC：第二次进入应是上一轮的值
            QStringLiteral("FOR LOCAL, 0, FIX_N"),
            QStringLiteral("COL = COL + 1"),
            QStringLiteral("KEEP = KEEP + 1"),
            QStringLiteral("NEXT"),
            QStringLiteral("LAST_COL = COL"),
            QStringLiteral("KEEP_AT_END = KEEP"),
            QStringLiteral("RETURN")
        };
        check(pt.loadScript("case", buildLines(pt, program)), "load DYNAMIC private variable script");
        pt.markLoadComplete();
        pt.setEntryPoint("MAIN");
        check(run.runToCompletion() == ExecState::Halt, "DYNAMIC private variable script completes");
        check(vars.getGlobalInt1DInCurrentFrame("FIRST_COL", 0) == 0,
              QString("DYNAMIC 私有变量第二次调用进入时归 0（实得 %1）")
                  .arg(vars.getGlobalInt1DInCurrentFrame("FIRST_COL", 0)));
        check(vars.getGlobalInt1DInCurrentFrame("FIRST_ROW", 0) == 0,
              "DYNAMIC 私有变量 ROW 也从 0 开始");
        check(vars.getGlobalInt1DInCurrentFrame("FIRST", 0) == 3,
              QString("caller 看到第 1 次调用结束时的 COL=3（实得 %1）")
                  .arg(vars.getGlobalInt1DInCurrentFrame("FIRST", 0)));
        // 普通 #DIM（= STATIC）：第二次进入时带着上一轮结束时的 3，循环后到 6。
        check(vars.getGlobalInt1DInCurrentFrame("KEEP_AT_ENTRY", 0) == 3,
              QString("普通 #DIM 跨调用保留：第二次进入 KEEP=3（实得 %1）")
                  .arg(vars.getGlobalInt1DInCurrentFrame("KEEP_AT_ENTRY", 0)));
        check(vars.getGlobalInt1DInCurrentFrame("KEEP_AT_END", 0) == 6,
              QString("普通 #DIM 继续累加到 6（实得 %1）")
                  .arg(vars.getGlobalInt1DInCurrentFrame("KEEP_AT_END", 0)));
    }

    // ---- 非正常退出也必须回收 DYNAMIC 调用帧快照 ----
    // THROW 会停止执行而不经过 RETURN；随后重载/读档会清理调用栈。
    // 若清理只丢弃 m_callContexts，动态槽会把被调帧的值泄漏到下一轮。
    {
        VariableStorage vars;
        ProcessState ps;
        EraParseTable pt(&ps);
        ExecutionEngine ex(&vars, nullptr);
        ExpressionEvaluator ev;
        ex.setParseTable(&pt); ex.setExpressionEvaluator(&ev);
        pt.setVariableStorage(&vars); pt.setExpressionEvaluator(&ev);
        ScriptRunner run(&pt, &ex, &ps, &vars);
        run.setExpressionEvaluator(&ev); run.setStepLimit(1000);
        const QStringList program = {
            QStringLiteral("@MAIN"),
            QStringLiteral("CALL FAIL_DYNAMIC"),
            QStringLiteral("RETURN"),
            QStringLiteral("@FAIL_DYNAMIC"),
            QStringLiteral("#DIM DYNAMIC LEAK"),
            QStringLiteral("LEAK = 9"),
            QStringLiteral("THROW \"abort\"")
        };
        check(pt.loadScript("dynamic-unwind", buildLines(pt, program)),
              "load DYNAMIC unwind script");
        pt.markLoadComplete();
        pt.setEntryPoint("MAIN");
        check(run.runToCompletion() == ExecState::Error,
              "THROW leaves an unfinished dynamic call frame");
        check(vars.getGlobalInt1DInCurrentFrame(QStringLiteral("LEAK"), 0) == 9,
              "unfinished frame has modified DYNAMIC value before cleanup");
        run.clearForReload();
        check(vars.getGlobalInt1DInCurrentFrame(QStringLiteral("LEAK"), 0) == 0,
              "clearForReload restores/removes unfinished DYNAMIC frame");
    }

    // Dynamic method lookup and ConvertArg, through real loader and execution chain.
    // C#: IdentifierDictionary:580; CalledFunction:154; ErbLoader:634.
    {
        struct Case { QString expression; QVariant expected; QString error; bool shadow = false; };
        const QList<Case> cases = {
            {"EXISTMETH(\"GETSECOND\")", 0, {}},
            {"GETMETH(\"ABS\", -9, -5)", -9, {}},
            {"GETMETHS(\"TOUPPER\", \"fallback\", \"a\")", "fallback", {}},
            {"GETMETH(\"ABS\", -9, -5)", 95, {}, true},
            {"GETMETHS(\"TOUPPER\", \"fallback\", \"a\")", "user:a", {}, true},
            {"EXISTMETH(\"ABS\")", 1, {}, true},
            {"EXISTMETH(\"TOUPPER\")", 2, {}, true},
            {"EXISTMETH(\"PLAIN\")", 0, {}},
            {"GETMETH(\"PLAIN\", -9)", {}, "不是行内函数"},
            {"GETMETHS(\"PLAIN\", \"fallback\")", {}, "不是行内函数"},
            {"GETMETH(\"MISSING\")", {}, "没有找到行内函数"},
            {"GETMETHS(\"MISSING\")", {}, "没有找到行内函数"},
            {"GETMETH(\"F\", -9, 3)", 4, {}},
            {"GETMETH(\"F\", -9, 3, 4)", {}, "实参过多"},
            {"GETMETH(\"F\", -9, \"text\")", {}, "字符串"},
            {"GETMETHS(\"FIX_S\", \"fallback\", \"a\", \"b\")", {}, "实参过多"},
            {"GETMETHS(\"FIX_S\", \"fallback\", 3)", {}, "类型不正确"},
            {"GETMETH(\"FIX_S\", -9)", {}, "返回值的类型"},
            {"GETMETHS(\"F\", \"fallback\")", {}, "返回值的类型"},
            {"GETMETH(\"F\", -9)", 1, {}},
            {"GETMETHS(\"FIX_S\", \"fallback\")", "", {}},
            {"EXISTMETH(\"F\")", 1, {}},
            {"EXISTMETH(\"FIX_S\")", 2, {}},
            {"GETMETH(\"DEFAULT_I\", -9)", 72, {}},
            {"GETMETH(\"DEFAULT_I\", -9, , 3)", 73, {}},
            {"GETMETHS(\"DEFAULT_S\", \"fallback\", , \"!\")", "default!", {}},
            {"GETMETH(\"REQUIRED\", -9)", {}, "不能省略"},
            {"GETMETHS(\"REQUIRED_S\", \"fallback\")", {}, "不能省略"},
            {"EXISTMETH(\"REQUIRED\")", 0, {}},
            {"EXISTMETH(\"REQUIRED_S\")", 0, {}},
            {"EXISTMETH(\"RI\")", 0, {}},
            {"EXISTMETH(\"RS\")", 0, {}},
            {"GETMETH(\"RI\", -9)", {}, "REF"},
            {"GETMETHS(\"RS\", \"fallback\")", {}, "REF"},
            {"GETMETH(\"RI\", -9, , 1)", {}, "REF"},
            {"GETMETHS(\"RS\", \"fallback\", , 1)", {}, "REF"},
            {"GETMETH(\"RI\", -9, 3)", {}, "REF"},
            {"GETMETHS(\"RS\", \"fallback\", \"text\")", {}, "REF"},
            {"GETMETH(\"RI\", -9, TEXTS)", {}, "REF"},
            {"GETMETHS(\"RS\", \"fallback\", NUMBERS)", {}, "REF"},
            {"GETMETH(\"RI\", -9, MATRIX)", {}, "REF"},
            {"GETMETH(\"RI\", -9, LIMITS)", {}, "REF"},
            {"GETMETH(\"RI\", -9, ABL)", {}, "REF"},
            {"GETMETHS(\"RS\", \"fallback\", TEXT_MATRIX)", {}, "REF"},
            {"GETMETH(\"RI\", -9, NUMBERS)", 42, {}},
            {"GETMETHS(\"RS\", \"fallback\", TEXTS)", "ref", {}},
            {"GETMETH(\"R2\", -9, MATRIX)", 87, {}}
        };
        for (const auto& test : cases) {
            VariableStorage vars;
            ProcessState ps;
            EraParseTable pt(&ps);
            ExecutionEngine ex(&vars, nullptr);
            ExpressionEvaluator ev;
            ex.setParseTable(&pt); ex.setExpressionEvaluator(&ev);
            pt.setVariableStorage(&vars); pt.setExpressionEvaluator(&ev);
            ScriptRunner run(&pt, &ex, &ps, &vars);
            run.setExpressionEvaluator(&ev); run.setStepLimit(1000);
            QString error;
            QObject::connect(&ev, &ExpressionEvaluator::evaluationError, &ev,
                [&error](const QString&, const QString& message) { error += message; });
            const bool text = test.expression.startsWith("GETMETHS");
            QStringList program = {
                "@MAIN", "#DIM NUMBERS, 2", "#DIMS TEXTS, 2", "#DIM CONST LIMITS, 2 = 1, 2",
                "#DIM MATRIX, 2, 2", "#DIMS TEXT_MATRIX, 2, 2",
                // buildLines has no declaration view for bare string FORM assignment.
                // Use an explicit string expression and verify it before REF binding.
                "NUMBERS:0 = 42", "TEXTS:0 '= \"ref\"", "MATRIX:0:0 = 87",
                "FLAG:3 = TEXTS:0 == \"ref\"", "FLAG:0 = 0",
                (text ? "SAVESTR:2 '= " : "FLAG:2 = ") + test.expression, "RETURN",
                "@F(FIX_X)", "#FUNCTION", "#DIM FIX_X", "FLAG:0 = 1", "RETURNF FIX_X + 1",
                "@FIX_S(FIX_X)", "#FUNCTIONS", "#DIMS FIX_X", "FLAG:0 = 1", "RETURNF FIX_X",
                "@DEFAULT_I(FIX_X = 7, FIX_Y = 2)", "#FUNCTION", "#DIM FIX_X", "#DIM FIX_Y", "RETURNF FIX_X * 10 + FIX_Y",
                "@DEFAULT_S(FIX_X = \"default\", FIX_Y = \"?\")", "#FUNCTIONS", "#DIMS FIX_X", "#DIMS FIX_Y", "RETURNF FIX_X + FIX_Y",
                "@REQUIRED(FLAG:1)", "#FUNCTION", "FLAG:0 = 1", "RETURNF FLAG:1",
                "@REQUIRED_S(SAVESTR:0)", "#FUNCTIONS", "FLAG:0 = 1", "RETURNF SAVESTR:0",
                "@RI(FIX_X, ARG)", "#FUNCTION", "#DIM REF FIX_X, 0", "FLAG:0 = 1", "RETURNF FIX_X:0",
                "@RS(FIX_X, ARG)", "#FUNCTIONS", "#DIMS REF FIX_X, 0", "FLAG:0 = 1", "RETURNF FIX_X:0",
                "@R2(FIX_X)", "#FUNCTION", "#DIM REF FIX_X, 0, 0", "RETURNF FIX_X:0:0",
                "@PLAIN", "FLAG:0 = 1", "RETURN"
            };
            if (test.shadow) program.append({
                "@ABS(ARG)", "#FUNCTION", "RETURNF 100 + ARG",
                "@TOUPPER(ARGS)", "#FUNCTIONS", "RETURNF \"user:\" + ARGS"
            });
            check(pt.loadScript("dynamic-method", buildLines(pt, program)), test.expression + " loads");
            pt.markLoadComplete();
            pt.setEntryPoint("MAIN");
            const ExecState result = run.runToCompletion();
            check(vars.getFlag(3) == 1, test.expression + " initializes caller string array");
            if (!test.error.isEmpty()) {
                check(result == ExecState::Error && error.contains(test.error),
                      test.expression + " rejects: " + error);
                check(vars.getFlag(0) == 0,
                      test.expression + " does not execute method body");
            } else {
                check(result == ExecState::Halt && error.isEmpty(), test.expression + " completes: " + error);
                const QVariant actual = text ? QVariant(vars.getGlobalStr1DInCurrentFrame("SAVESTR", 2))
                    : QVariant::fromValue<qint64>(vars.getFlag(2));
                check(actual.toString() == test.expected.toString(),
                      test.expression + " returns " + actual.toString() + " expected " + test.expected.toString());
                if (test.expression.startsWith("GETMETH(\"F\"")
                    || test.expression.startsWith("GETMETHS(\"FIX_S\"")
                    || test.expression.startsWith("GETMETH(\"RI\"")
                    || test.expression.startsWith("GETMETHS(\"RS\""))
                    check(vars.getFlag(0) == 1,
                          test.expression + " executes method body (positive control)");
            }
        }
    }

    qDebug() << "\n================================";
    if (g_failures == 0) {
        qDebug() << "[SUCCESS] user function tests passed";
        return 0;
    }
    qDebug() << "[FAILURE]" << g_failures << "check(s) failed";
    return 1;
}
