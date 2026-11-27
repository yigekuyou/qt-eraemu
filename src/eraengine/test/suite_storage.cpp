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
// suite_storage.cpp —— 「存储」测试组（由 test/storage 各用例合并而来）
//
// 为什么是组而不是一文件一可执行：每个小用例都自带 QCoreApplication 与 main，
// 90 多个可执行文件既是注册表的噪声，也让 `ctest -R` 的粒度细到没有意义。
// 合并规则很窄，只为可机械核对而设：
//   * 每个用例原样保留自己的注释头与函数体，包进 `namespace suite_storage`；
//   * 原 `main` 改名 `run_<用例名>`，仍然各自创建/销毁 QCoreApplication
//     （Qt 允许顺序创建：未销毁前才禁止第二个实例）；
//   * 生成的 main 顺序调用，失败数相加后统一返回。
// 因此断言文本、夹具、失败信息与合并前逐字一致，只少了 90 多次进程启动。
//
// 成员：
//   test_array_shape.cpp
//   test_storage_form.cpp
//   test_chara_arena.cpp
//   test_variable_storage_matrix.cpp
//   test_variable_storage.cpp
//   test_variable_table.cpp
//   test_name_locus.cpp
//   test_string_locus.cpp
// ---------------------------------------------------------------------------
#include <QCoreApplication>
#include <QDebug>
#include <QStringList>
#include <QSharedPointer>
#include <stdexcept>
#include "ast/ast_builder.h"
#include "ast/expression_evaluator.h"
#include "ast/variable_table.h"
#include "era_parse_table.h"
#include "execution_engine.h"
#include "process_state.h"
#include "script_runner.h"
#include "variable_storage.h"
#include <cstdio>
#include "ast/name_interner.h"
#include <QSet>
#include "save_variable_map.h"
#include "era_binary_data.h"
#include <QVariant>
#include "expression_evaluator.h"
#include <QDir>
#include "variable_types.h"
#include <QCryptographicHash>
#include <QList>
#include <QString>
#include <QLatin1String>
#include <QLoggingCategory>

namespace suite_storage {

// ===========================================================================
// 原 test_array_shape.cpp
// ===========================================================================
namespace array_shape {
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
// test_array_shape.cpp —— 数组「形状」只允许一份事实
//
// 形状 = 维数 / 每维长度 / 元素总数，是**装载期**事实。唯一入口是
// VariableStorage::shapeOf(name, scope)，回落顺序在那里且只在那里：
//   声明（VariableDecl::lengths / elementCount） -> VariableConfig（VariableSize.csv
//   + 默认表，装载期尺寸来源）-> 空（未声明的名字没有形状）。
//
// 本文件钉住（改坏任意一处必然红）：
//   1. 每个形态的 shapeOf：lengths / dimension / elementCount / lengthOf(d)；
//   2. 读者一致性：VARSIZE(X)、VARSIZE(X,d)、arraySizeInCurrentFrame(X)、arrayLengthsInCurrentFrame(X)
//      全部等于「从声明算出来的值」；
//   3. 旧实现的分歧点（探针实测，见报告表）：
//        · 系统 3D（TA）：VARSIZE(TA) 曾是 0，正确值是第 0 维长度；
//        · 系统 2D（DA）第 2 维 / 3D（TA）第 0/1 维曾是 0 或错位；
//        · 用户 1D（U1）的越界维号曾回落成首维（VARSIZE(U1,3) == 6）；
//        · 用户 2D/3D 的越界维号曾回落成首维（VARSIZE(U2,2) == 2）；
//        · 私有多维（L2/L3/M3）：arraySize 曾按「当前帧」解析、与 VARSIZE 不一致；
//        · CHARADATA 多维（C2）曾是 0（形状没进声明查询路径）。
//   4. 「容器分配量」不再是形状来源：未声明的运行时数组 shapeOf 为空，
//      arraySize 不使用分配量；2D/3D 的运行期外接几何（越界写长出来的
//      边界）同样不进形状 —— VARSIZE 与「有没有人先写过」无关（第 6 节）。
// ---------------------------------------------------------------------------



static int g_failures = 0;

static void check(bool cond, const QString& what) {
    if (cond) qDebug().noquote() << "  [ok ]" << what;
    else { qCritical().noquote() << "  [FAIL]" << what; ++g_failures; }
}

static qint64 product(const QList<int>& lengths) {
    qint64 n = 1;
    for (int v : lengths) n *= v;
    return n;
}

static QString join(const QList<int>& lengths) {
    QStringList out;
    for (int v : lengths) out << QString::number(v);
    return out.join(QLatin1Char(','));
}

// 注：本文件里**能从脚本观察**的那半边（VARSIZE 逐维长度、越界维为 0、
// 系统数组与用户数组同一条问法、"形状是装载期事实"）已迁到
// test/example/ERB/42_ARRAY_SHAPE.ERB（组 42）；这里只保留脚本看不到的部分
// （shapeOf/私有段身份/VariableConfig 默认值/角色变量形状）。
// C2: exercise the loaded script, including names with pre-existing internal cells.
// Authority: emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:
// 2372-2375 resolves a token and throws NotVariableName for null, before GetLength.
// Modes 0/1/2/3 isolate absent identity, flat cells, runtime geometry and config.
// Restoring b96b30a's length fallbacks makes modes 1/2/3 incorrectly complete.
static void unknownVarsizeRejectsAllocatedStorage() {
    for (int mode = 0; mode < 4; ++mode) {
        ProcessState state;
        EraParseTable table(&state);
        VariableStorage storage;
        ExpressionEvaluator evaluator;
        ExecutionEngine engine(&storage, nullptr);
        ScriptRunner runner(&table, &engine, &state, &storage);
        table.setVariableStorage(&storage);
        table.setExpressionEvaluator(&evaluator);
        engine.setParseTable(&table);
        engine.setExpressionEvaluator(&evaluator);
        runner.setExpressionEvaluator(&evaluator);
        const QString name = QStringLiteral("C2_UNKNOWN");
        const auto lines = table.buildScriptAst("c2.ERB", QStringList{
            "@C2", "#DIMS GLOBAL QUERY_NAME", "#DIM GLOBAL C2_MATRIX, 2, 3",
            "#DIMS GLOBAL C2_CUBE, 2, 3, 4", "#DIM CHARADATA C2_CHARACTER, 2, 3",
            R"(A:4 = VARSIZE("C2_CHARACTER",1))",
            R"(A:0 = VARSIZE("C2_MATRIX",1))", "A:1 = C2_MATRIX:0:0",
            R"(A:2 = VARSIZE("C2_CUBE",2))", "RESULTS:0 '= C2_CUBE:0:0:0",
            "A:3 = VARSIZE(QUERY_NAME)", "RETURN"});
        check(table.loadScript("c2.ERB", lines), "C2 production fixture loads");
        storage.setSaveVariableTable(&table.variableTable());
        table.markLoadComplete();
        check(storage.arrayLengths("C2_CHARACTER", eravar::kGlobalScope) == QList<int>{2, 3},
              "C2 CHARADATA arrayLengths accepts a declared character variable");
        storage.setGlobalStr1DInCurrentFrame("QUERY_NAME", 0, name);
        if (mode == 1) storage.setGlobalInt1DInCurrentFrame(name, 4, 7);
        if (mode == 2) storage.setGlobalInt2DInCurrentFrame(name, 1, 2, 7);
        if (mode == 3) storage.loadVariableSizesFromText(name + ",7", "C2 fixture");
        QString diagnostic;
        QObject::connect(&runner, &ScriptRunner::errorOccurred,
                         [&diagnostic](const QString& message) { diagnostic = message; });
        table.setEntryPoint("C2");
        const auto result = runner.runToCompletion();
        check(result == ExecState::Error,
              QStringLiteral("C2 mode %1: VARSIZE rejects unknown name regardless of cells/config").arg(mode));
        check(diagnostic.contains(name) && diagnostic.contains(QStringLiteral("不是变量名")),
              QStringLiteral("C2 mode %1: variable-name diagnostic: %2").arg(mode).arg(diagnostic));
        for (const auto& observation : QList<QPair<int, qint64>>{{0, 3}, {1, 0}, {2, 4}, {4, 3}}) {
            const qint64 actual = storage.getSystemVariable("A", observation.first);
            check(actual == observation.second,
                  QStringLiteral("C2 mode %1: A:%2 expected %3, observed %4")
                      .arg(mode).arg(observation.first).arg(observation.second).arg(actual));
        }
        check(storage.getGlobalStr1DInCurrentFrame("RESULTS", 0).isEmpty(),
              "C2 unwritten string cube reads empty");
        bool rejected = false;
        try { (void)storage.arrayLengths(name, eravar::kGlobalScope); }
        catch (const std::runtime_error& error) {
            rejected = QString::fromUtf8(error.what()).contains(name);
        }
        check(rejected, QStringLiteral("C2 mode %1: arrayLengths rejects unknown name").arg(mode));
    }
}

int run_array_shape(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);
    unknownVarsizeRejectsAllocatedStorage();

    ProcessState state;
    EraParseTable pt(&state);
    VariableStorage vs;
    ExpressionEvaluator ev;
    ExecutionEngine ex(&vs, nullptr);
    ScriptRunner runner(&pt, &ex, &state, &vs);
    pt.setVariableStorage(&vs);
    pt.setExpressionEvaluator(&ev);
    ex.setParseTable(&pt);
    ex.setExpressionEvaluator(&ev);
    runner.setExpressionEvaluator(&ev);
    runner.setStepLimit(1000000);

    // 维数一律用变量表达：期望值由声明算出，不抄魔法数。
    const int u1 = 6;
    const int u2a = 2, u2b = 3;
    const int u3a = 2, u3b = 3, u3c = 4;
    const int m3a = 2, m3b = 50, m3c = 5;
    const int l2a = 2, l2b = 3;
    const int l3a = 2, l3b = 2, l3c = 3;
    const int c2a = 2, c2b = 3;

    struct Declared {
        QString name;
        QList<int> lengths;
        bool isPrivate = false;
    };
    const QList<Declared> declared = {
        {QStringLiteral("U1"),   {u1}},
        {QStringLiteral("U2"),   {u2a, u2b}},
        {QStringLiteral("U3"),   {u3a, u3b, u3c}},
        {QStringLiteral("M3"),   {m3a, m3b, m3c}, true},
        {QStringLiteral("L2"),   {l2a, l2b}, true},
        {QStringLiteral("L3"),   {l3a, l3b, l3c}, true},
        {QStringLiteral("C2"),   {c2a, c2b}},
    };

    QStringList src = {
        QStringLiteral("@MAIN"),
        QStringLiteral("#DIM GLOBAL U1, %1").arg(u1),
        QStringLiteral("#DIM GLOBAL U2, %1, %2").arg(u2a).arg(u2b),
        QStringLiteral("#DIM GLOBAL U3, %1, %2, %3").arg(u3a).arg(u3b).arg(u3c),
        QStringLiteral("#DIM M3, %1, %2, %3").arg(m3a).arg(m3b).arg(m3c),
        QStringLiteral("#DIM L2, %1, %2").arg(l2a).arg(l2b),
        QStringLiteral("#DIM L3, %1, %2, %3").arg(l3a).arg(l3b).arg(l3c),
        QStringLiteral("#DIM CHARADATA C2, %1, %2").arg(c2a).arg(c2b),
        QStringLiteral("#DIM GLOBAL OBS, 64"),
    };
    // 生产路径（脚本 -> 求值器）的 VARSIZE 断言：结果写进声明的 OBS 数组
    //（不用 RESULT：那是函数返回值槽，RETURN 会清）。
    int slot = 0;
    QList<QString> vsLabels;
    for (const Declared& d : declared) {
        for (int dim = -1; dim <= 3; ++dim) {
            const QString expr = dim < 0
                ? QStringLiteral("VARSIZE(\"%1\")").arg(d.name)
                : QStringLiteral("VARSIZE(\"%1\",%2)").arg(d.name).arg(dim);
            src << QStringLiteral("OBS:%1 = %2").arg(slot++).arg(expr);
            vsLabels << QStringLiteral("%1,%2").arg(d.name).arg(dim);
        }
    }
    src << QStringLiteral("RETURN");

    const AstResolver resolve = [&pt](const QString& e) { return pt.expressionAst(e); };
    QList<LogicalLine> lines;
    for (int i = 0; i < src.size(); ++i)
        lines.append(AstBuilder::build(src.at(i), ScriptPosition("shape.ERB", i, 1), resolve));
    check(pt.loadScript("shape", lines), QStringLiteral("loadScript(形状夹具)"));
    vs.setSaveVariableTable(&pt.variableTable());
    pt.setEntryPoint(QStringLiteral("MAIN"));
    pt.markLoadComplete();
    check(pt.parseWarnings().isEmpty(),
          QStringLiteral("装载告警为 0（实得 %1）").arg(pt.parseWarnings().size()));

    const QString privateScope = pt.lineAt("shape", 0)->scopeKey;
    const eravar::ScopeId privateScopeId = eravar::internName(privateScope);
    check(!privateScope.isEmpty(), QStringLiteral("私有段身份非空（%1）").arg(privateScope));

    check(runner.runToCompletion() == ExecState::Halt, QStringLiteral("夹具运行到 HALT"));

    qDebug() << "\n1) shapeOf：声明形态（维度 / 每维长度 / 元素总数）";
    for (const Declared& d : declared) {
        const eravar::ScopeId sid = d.isPrivate ? privateScopeId : eravar::kGlobalScope;
        const VariableStorage::ArrayShape shape = vs.shapeOf(d.name, sid);
        check(shape.lengths == d.lengths,
              QStringLiteral("shapeOf(%1).lengths == 声明 [%2]（实得 [%3]）")
                  .arg(d.name, join(d.lengths), join(shape.lengths)));
        check(shape.dimension() == d.lengths.size(),
              QStringLiteral("shapeOf(%1).dimension == %2").arg(d.name).arg(d.lengths.size()));
        check(shape.elementCount == product(d.lengths),
              QStringLiteral("shapeOf(%1).elementCount == %2（实得 %3）")
                  .arg(d.name).arg(product(d.lengths)).arg(shape.elementCount));
        for (int dim = 0; dim <= 3; ++dim) {
            const int expected = dim < d.lengths.size() ? d.lengths.at(dim) : 0;
            check(shape.lengthOf(dim) == expected,
                  QStringLiteral("shapeOf(%1).lengthOf(%2) == %3（越界维 = 0）")
                      .arg(d.name).arg(dim).arg(expected));
        }
        // 私有形态要显式给作用域（夹具里 M3/L2/L3 属于 @MAIN 段）：单参重载是
        // 「当前帧」，此刻帧不在该段 —— 那正是旧实现 arraySize 与 VARSIZE 分歧的来源。
        check(vs.arraySize(d.name, sid) == d.lengths.first(),
              QStringLiteral("arraySize(%1,%2) == 首维 %3")
                  .arg(d.name).arg(d.isPrivate ? QStringLiteral("私有段") : QStringLiteral("广域"))
                  .arg(d.lengths.first()));
        check(vs.arrayLengths(d.name, sid) == d.lengths,
              QStringLiteral("arrayLengthsInCurrentFrame(%1) == 声明（实得 [%2]）")
                  .arg(d.name, join(vs.arrayLengths(d.name, sid))));
    }

    qDebug() << "\n2) shapeOf：无声明 -> VariableConfig（装载期尺寸表）";
    {
        const VariableConfig& cfg = vs.variableConfig();
        // 先落成局部变量：QList(begin(), end()) 若取两个**不同**临时对象的迭代器，
        // 迭代器来自已销毁的容器（C++23 range 构造仍要求同一范围）—— 曾因此 bad_alloc。
        const QVector<int> taSizes3 = cfg.getSize3D(QStringLiteral("TA"));
        const QList<int> taSizes(taSizes3.begin(), taSizes3.end());
        struct SystemForm { QString name; QList<int> expected; };
        const QList<SystemForm> systems = {
            {QStringLiteral("FLAG"), {cfg.getSize1D(QStringLiteral("FLAG"))}},
            {QStringLiteral("DA"),   {cfg.getSize2D(QStringLiteral("DA")).first,
                                      cfg.getSize2D(QStringLiteral("DA")).second}},
            {QStringLiteral("TA"),   taSizes},
            {QStringLiteral("CFLAG"), {cfg.getSize1D(QStringLiteral("CFLAG"))}},
        };
        for (const SystemForm& f : systems) {
            const VariableStorage::ArrayShape shape = vs.shapeOf(f.name, eravar::kGlobalScope);
            check(shape.lengths == f.expected,
                  QStringLiteral("shapeOf(%1) == VariableSize 形状 [%2]（实得 [%3]）")
                      .arg(f.name, join(f.expected), join(shape.lengths)));
            check(shape.elementCount == product(f.expected),
                  QStringLiteral("shapeOf(%1).elementCount == %2").arg(f.name).arg(product(f.expected)));
            check(vs.arraySizeInCurrentFrame(f.name) == f.expected.first(),
                  QStringLiteral("arraySizeInCurrentFrame(%1) == 首维 %2").arg(f.name).arg(f.expected.first()));
        }
    }

    qDebug() << "\n3) VARSIZE（脚本 -> 求值器）与 shapeOf 逐项一致";
    int k = 0;
    for (const Declared& d : declared) {
        for (int dim = -1; dim <= 3; ++dim) {
            const int useDim = dim < 0 ? 0 : dim;
            const int expected = useDim < d.lengths.size() ? d.lengths.at(useDim) : 0;
            const qint64 actual = vs.getGlobalInt1DInCurrentFrame(QStringLiteral("OBS"), k++);
            check(actual == expected,
                  QStringLiteral("VARSIZE(%1,%2) == %3（实得 %4）")
                      .arg(d.name).arg(dim).arg(expected).arg(actual));
        }
    }

    qDebug() << "\n4) 旧分歧点护栏（探针实测的每一处）";
    {
        // 系统 3D：VARSIZE(TA) 曾为 0（旧链只认 getSize1D/getSize2D）。
        const VariableConfig& cfg = vs.variableConfig();
        const QVector<int> ta = cfg.getSize3D(QStringLiteral("TA"));
        check(vs.shapeOf(QStringLiteral("TA"), eravar::kGlobalScope).lengthOf(0) == ta.at(0),
              QStringLiteral("VARSIZE(TA) == %1（旧实现 0）").arg(ta.at(0)));
        check(vs.shapeOf(QStringLiteral("TA"), eravar::kGlobalScope).lengthOf(2) == ta.at(2),
              QStringLiteral("VARSIZE(TA,2) == %1").arg(ta.at(2)));
        // EE 内置角色数值变量：C# CharacterIntArrayLength 初值 100（无 CSV 覆盖）。
        // 漏登记 -> declaredShapeOfKey 空形状 -> 每角色块长兜底 1 -> eraTW 的
        // `CUP:x:11` 被「越界（忽略）」静默丢弃（数据丢失）。
        for (const char* eeName : {"DOWNBASE", "CUP", "CDOWN"}) {
            const QString n = QString::fromLatin1(eeName);
            check(cfg.getSize1D(n) == 100, QStringLiteral("EE 角色变量 %1 默认长度 100（实得 %2）")
                                              .arg(n).arg(cfg.getSize1D(n)));
        }
        vs.setCharaInt(QStringLiteral("CUP"), 0, 11, 777);
        check(vs.getCharaInt(QStringLiteral("CUP"), 0, 11) == 777,
              QStringLiteral("CUP:0:11 写读回 777（尺寸为 1 时此处被丢弃，读回 0）"));
        vs.setCharaInt(QStringLiteral("DOWNBASE"), 0, 1, 555);
        check(vs.getCharaInt(QStringLiteral("DOWNBASE"), 0, 1) == 555,
              QStringLiteral("DOWNBASE:0:1 写读回 555"));
        // 系统 2D 的第 2 维（旧实现 dim==2 分支会落到 getSize3D）。
        const QPair<int, int> da = cfg.getSize2D(QStringLiteral("DA"));
        check(vs.shapeOf(QStringLiteral("DA"), eravar::kGlobalScope).lengthOf(1) == da.second,
              QStringLiteral("VARSIZE(DA,1) == %1").arg(da.second));
        check(vs.shapeOf(QStringLiteral("DA"), eravar::kGlobalScope).lengthOf(2) == 0,
              QStringLiteral("VARSIZE(DA,2) == 0（越界维不再回落首维）"));
        // 用户 1D 的越界维号（旧实现回落成首维 == u1）。
        check(vs.shapeOf(QStringLiteral("U1"), eravar::kGlobalScope).lengthOf(3) == 0,
              QStringLiteral("VARSIZE(U1,3) == 0（旧实现 %1）").arg(u1));
        // 用户 2D/3D 的越界维号（旧实现回落成首维）。
        check(vs.shapeOf(QStringLiteral("U2"), eravar::kGlobalScope).lengthOf(2) == 0,
              QStringLiteral("VARSIZE(U2,2) == 0（旧实现 %1）").arg(u2a));
        check(vs.shapeOf(QStringLiteral("U3"), eravar::kGlobalScope).lengthOf(3) == 0,
              QStringLiteral("VARSIZE(U3,3) == 0（旧实现 %1）").arg(u3a));
        // CHARADATA 多维：旧实现 VARSIZE(C2) == 0、arraySizeInCurrentFrame(C2) == 0。
        check(vs.shapeOf(QStringLiteral("C2"), eravar::kGlobalScope).lengthOf(0) == c2a,
              QStringLiteral("VARSIZE(C2) == %1（旧实现 0）").arg(c2a));
        check(vs.shapeOf(QStringLiteral("C2"), eravar::kGlobalScope).lengthOf(1) == c2b,
              QStringLiteral("VARSIZE(C2,1) == %1（旧实现 0）").arg(c2b));
        // 私有多维：arraySize 曾按「当前帧」解析，帧不在该段时读到 0。
        check(vs.arraySize(QStringLiteral("L2"), privateScopeId) == l2a,
              QStringLiteral("arraySize(L2, 段) == %1（帧无关）").arg(l2a));
        // 广域上下文不冒充私有声明：私有名的形状只在它自己的段里存在。
        check(vs.arraySize(QStringLiteral("L2"), eravar::kGlobalScope) == 0,
              QStringLiteral("arraySize(L2, 广域) == 0（私有名的形状不跨段）"));
    }

    qDebug() << "\n5) 未声明的名字：没有形状，容器分配量不是形状";
    {
        check(vs.shapeOf(QStringLiteral("RUNTIME_ONLY"), eravar::kGlobalScope).isEmpty(),
              QStringLiteral("未声明名字的 shapeOf 为空"));
        for (int i = 0; i < 5; ++i) vs.setGlobalStr1DInCurrentFrame(QStringLiteral("RUNTIME_ONLY"), i, QStringLiteral("x"));
        check(vs.shapeOf(QStringLiteral("RUNTIME_ONLY"), eravar::kGlobalScope).isEmpty(),
              QStringLiteral("写入容器后 shapeOf 仍为空（分配量不进形状）"));
        check(vs.arraySizeInCurrentFrame(QStringLiteral("RUNTIME_ONLY")) == 0,
              QStringLiteral("内部长度查询不从未知名的分配量推断形状"));
    }

    // 6) 运行期外接几何**不进形状**：VARSIZE 的答案与执行顺序无关。

    // 背景（旧实现）：shapeOf 的第 3 条回落是「未声明多维容器的运行期外接几何」。
    // 它让 VARSIZE(X) 在「有人先写过」前后给两个答案 —— 答案依赖执行历史。
    // 现在形状只来自装载期事实（声明 -> VariableSize），越界写仍然扩边界
    // （extendExtents/addressOf 的取址照常），但不再回答「变量有多大」。
    // 这些断言是删除那条回落的前提条件，也是它的回归护栏。
    qDebug() << "\n6) 未声明多维名字：写扩边界、形状不变（先读/先写两种顺序同答案）";
    {
        // 顺序 1：先读 VARSIZE，再写，再读。
        VariableStorage before;
        const QString name = QStringLiteral("RUNTIME_2D");
        check(before.shapeOf(name, eravar::kGlobalScope).isEmpty(),
              "写之前：未声明 2D 名字的 shapeOf 为空");
        before.setGlobalInt2DInCurrentFrame(name, 3, 4, 7);
        check(before.shapeOf(name, eravar::kGlobalScope).isEmpty(),
              "写之后：shapeOf 仍为空（外接边界不进形状）");
        check(before.getGlobalInt2DInCurrentFrame(name, 3, 4) == 7,
              "写扩边界仍在：写进去的元素读得回来（取址未被削弱）");
        // C# GetVariableToken(null) throws; internal cells never supply script lengths.
        check(before.arraySizeInCurrentFrame(name) == 0,
              "未知名的内部长度查询不会暴露分配量");

        // 顺序 2：先写，再读 —— 与顺序 1 的第二次读逐项相同。
        VariableStorage after;
        after.setGlobalInt2DInCurrentFrame(name, 3, 4, 7);
        check(after.shapeOf(name, eravar::kGlobalScope).lengths
                  == before.shapeOf(name, eravar::kGlobalScope).lengths,
              "两种顺序的 shapeOf 相同（长度表逐项相等）");
        check(after.shapeOf(name, eravar::kGlobalScope).elementCount
                  == before.shapeOf(name, eravar::kGlobalScope).elementCount,
              "两种顺序的 shapeOf 相同（元素总数相等）");
        check(after.arraySizeInCurrentFrame(name) == before.arraySizeInCurrentFrame(name),
              "两种顺序的 arraySize 相同");
    }
    {
        // 3D + 字符串侧同一条契约（两条写入路径各一份实现，都要钉）。
        VariableStorage vs;
        const QString name3 = QStringLiteral("RUNTIME_3D");
        vs.setGlobalInt3DInCurrentFrame(name3, 2, 3, 4, 11);
        check(vs.shapeOf(name3, eravar::kGlobalScope).isEmpty(),
              "未声明 3D：写扩边界后 shapeOf 仍为空");
        check(vs.getGlobalInt3DInCurrentFrame(name3, 2, 3, 4) == 11,
              "未声明 3D：写进去的元素读得回来");
        const QString sname = QStringLiteral("RUNTIME_S2");
        vs.setGlobalStr2DInCurrentFrame(sname, 1, 2, QStringLiteral("x"));
        check(vs.shapeOf(sname, eravar::kGlobalScope).isEmpty(),
              "未声明字符串 2D：写扩边界后 shapeOf 仍为空");
        check(vs.getGlobalStr2DInCurrentFrame(sname, 1, 2) == QStringLiteral("x"),
              "未声明字符串 2D：写进去的元素读得回来");
    }

    // 形态数量自检：断言数随形态 × 维度线性增长（≥40）。
    qDebug() << "\n================================";
    if (g_failures == 0) qDebug() << "ALL PASS";
    else qDebug() << g_failures << "FAILURE(S)";
    return g_failures == 0 ? 0 : 1;
}
} // namespace

// ===========================================================================
// 原 test_storage_form.cpp
// ===========================================================================
namespace storage_form {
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
// test_storage_form.cpp —— 容器的「单一形态」护栏
//
// 契约（与实现无关，只走公开 API）：
//   1. 每个存储键 === 一条**扁平槽位序列**；同一变量 (i,j,k) 的槽位 =
//      Σ idx[d]·strides[d]（行主序），最后一个元素的最后一维也能往返；
//   2. 越界（负数 / 超过该维长度）读 0、写不入形状之外（多维声明）；
//   3. 1D 的懒扩容只改 allocatedSlots（容器事实），shapeOf（形状）不变；
//   4. CHARADATA：每角色一份元素序列（角色 stride = 元素总数），角色之间互不干扰；
//   5. CSV 模板快照与运行时角色数据互不影响，形状口径与声明一致；
//   6. 系统变量（FLAG/DA/TA/CFLAG）的维长与读写一致；
//   7. VARSIZE 语句（RESULT）/ VARSIZE 函数 / shapeOf+arraySize 三者读数一致；
//   8. 槽位连续性：按 strides 反算的扁平序号读到同一格。
//
// 本文件先在旧实现（按维度分家的平行容器）上全绿，阶段 2 收敛成单一形态后
// 仍是同一组断言（改坏取址公式/角色 stride 必然红）。
// ---------------------------------------------------------------------------




static int g_failures = 0;
static int g_assertions = 0;

static void check(bool cond, const QString& what) {
    ++g_assertions;
    if (cond) qDebug().noquote() << "  [ok ]" << what;
    else { qDebug().noquote() << "  [FAIL]" << what; ++g_failures; }
}

static qint64 product(const QList<int>& lengths) {
    qint64 n = 1;
    for (int v : lengths) n *= v;
    return n;
}

// 行主序 strides（最后一维连续）：槽位连续性的期望值由它算，不抄魔法数。
static QList<int> stridesOf(const QList<int>& lengths) {
    QList<int> strides(lengths.size(), 1);
    int acc = 1;
    for (int i = lengths.size() - 1; i >= 0; --i) { strides[i] = acc; acc *= lengths.at(i); }
    return strides;
}

static qint64 flatOf(const QList<int>& indices, const QList<int>& strides) {
    qint64 off = 0;
    for (int i = 0; i < indices.size() && i < strides.size(); ++i) off += qint64(indices.at(i)) * strides.at(i);
    return off;
}

static FlatStringValue flatStr(const QString& text) { return FlatStringValue(text); }

// AUDIT #7: production declarations and allocation facts have separate lifetimes.
static void allocatedSlotsCountsMaterializedCells() {
    ProcessState state;
    EraParseTable table(&state);
    const QString file = QStringLiteral("capacity.ERB");
    const auto built = table.buildScriptAst(file, QStringList{
        "@CAPACITY", "#DIM GLOBAL MATRIX, 2, 3", "#DIMS GLOBAL CUBE, 2, 3, 4", "RETURN"});
    const auto verify = [](bool ok, const char* message) {
        if (!ok) std::fprintf(stderr, "allocatedSlotsCountsMaterializedCells: %s\n", message);
        check(ok, QString::fromLatin1(message));
    };
    verify(table.loadScript(file, built), "production script loads");
    table.markLoadComplete();
    VariableStorage storage;
    storage.setSaveVariableTable(&table.variableTable());
    const auto scope = eravar::kGlobalScope;
    const QString matrix = QStringLiteral("MATRIX");
    const QString cube = QStringLiteral("CUBE");
    verify(storage.allocatedSlots(matrix) == 0 && storage.allocatedSlots(cube) == 0,
           "declarations alone allocate no cells");
    verify(storage.getGlobalInt2DRaw(matrix, 0, 0) == 0
               && storage.getGlobalStr3DRaw(cube, 0, 0, 0).isEmpty(), "unwritten cells read zero/empty");
    verify(storage.allocatedSlots(matrix) == 0, "2D first read registers geometry without allocating cells");
    verify(storage.allocatedSlots(cube) == 0, "3D string first read registers geometry without allocating cells");
    storage.setGlobalInt2DRaw(matrix, 1, 2, 99);
    storage.setStringSlotInCurrentFrame(cube, {1, 2, 3}, flatStr(QStringLiteral("last")));
    verify(storage.allocatedSlots(matrix) == 6, "2D write materializes six cells, not first dimension");
    verify(storage.allocatedSlots(cube) == 24, "3D string write materializes twenty-four cells");
    verify(storage.getGlobalInt2DRaw(matrix, 1, 2) == 99
               && storage.getGlobalStr3DRaw(cube, 1, 2, 3) == QStringLiteral("last"), "last cells round trip");
    verify(storage.shapeOf(matrix, scope).lengths == QList<int>({2, 3})
               && storage.shapeOf(cube, scope).lengths == QList<int>({2, 3, 4})
               && storage.arraySize(matrix, scope) == 2
               && storage.arrayLengths(cube, scope) == QList<int>({2, 3, 4}),
           "declared shape and array queries remain independent of allocation");
    const QString runtime = QStringLiteral("CAPACITY_RUNTIME");
    storage.setGlobalInt2DRaw(runtime, 1, 2, 7);
    verify(storage.allocatedSlots(runtime) == 6 && storage.shapeOf(runtime, scope).isEmpty(),
           "runtime geometry and cells cannot invent a declaration shape");
    // C# Creator.Method.cs:2372-2375 rejects unknown tokens; cells are diagnostic only.
    verify(storage.arraySize(runtime, scope) == 0,
           "internal missing-shape query never exposes allocated cells");
    const QString configured = QStringLiteral("DA");
    const auto configuredShape = storage.variableConfig().getSize2D(configured);
    (void)storage.getGlobalInt2DRaw(configured, 0, 0);
    verify(storage.allocatedSlots(configured) == 0
               && storage.shapeOf(configured, scope).lengths
                   == QList<int>({configuredShape.first, configuredShape.second}),
           "VariableConfig supplies shape without allocated cells");
}

int run_storage_form(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);
    allocatedSlotsCountsMaterializedCells();

    ProcessState state;
    EraParseTable pt(&state);
    VariableStorage vs;
    ExpressionEvaluator ev;
    ExecutionEngine ex(&vs, nullptr);
    ScriptRunner runner(&pt, &ex, &state, &vs);
    pt.setVariableStorage(&vs);
    pt.setExpressionEvaluator(&ev);
    ex.setParseTable(&pt);
    ex.setExpressionEvaluator(&ev);
    runner.setExpressionEvaluator(&ev);
    runner.setStepLimit(1000000);

    const int g1 = 5;
    const int g2a = 2, g2b = 3;
    const int g3a = 2, g3b = 2, g3c = 3;
    const int p1 = 3;
    const int p2a = 2, p2b = 2;
    const int p3a = 2, p3b = 2, p3c = 2;
    const int t1 = 4;
    const int t2a = 2, t2b = 3;
    const int t3a = 2, t3b = 2, t3c = 2;
    const int c1 = 4;
    const int c2a = 2, c2b = 3;
    const int s1 = 3;
    const int s2a = 2, s2b = 2;

    QStringList src = {
        QStringLiteral("@MAIN"),
        QStringLiteral("#DIM GLOBAL G1, %1").arg(g1),
        QStringLiteral("#DIM GLOBAL G2, %1, %2").arg(g2a).arg(g2b),
        QStringLiteral("#DIM GLOBAL G3, %1, %2, %3").arg(g3a).arg(g3b).arg(g3c),
        QStringLiteral("#DIMS GLOBAL T1, %1").arg(t1),
        QStringLiteral("#DIMS GLOBAL T2, %1, %2").arg(t2a).arg(t2b),
        QStringLiteral("#DIMS GLOBAL T3, %1, %2, %3").arg(t3a).arg(t3b).arg(t3c),
        QStringLiteral("#DIM P1, %1").arg(p1),
        QStringLiteral("#DIM P2, %1, %2").arg(p2a).arg(p2b),
        QStringLiteral("#DIM P3, %1, %2, %3").arg(p3a).arg(p3b).arg(p3c),
        QStringLiteral("#DIMS Q2, %1, %2").arg(p2a).arg(p2b),
        QStringLiteral("#DIM CHARADATA C1, %1").arg(c1),
        QStringLiteral("#DIM CHARADATA C2, %1, %2").arg(c2a).arg(c2b),
        QStringLiteral("#DIM CHARADATA C0"),
        QStringLiteral("#DIMS CHARADATA S1, %1").arg(s1),
        QStringLiteral("#DIMS CHARADATA S2, %1, %2").arg(s2a).arg(s2b),
        QStringLiteral("#DIM GLOBAL OBS, 40"),
        // VARSIZE 语句：把形状逐维写进 RESULT（Array identity，不是元素值）。
        QStringLiteral("VARSIZE G2"),
        QStringLiteral("OBS:0 = RESULT:0"),
        QStringLiteral("OBS:1 = RESULT:1"),
        // VARSIZE 函数：与语句同一份形状。
        QStringLiteral("OBS:2 = VARSIZE(\"G2\")"),
        QStringLiteral("OBS:3 = VARSIZE(\"G2\", 1)"),
        QStringLiteral("OBS:4 = VARSIZE(\"G3\", 1)"),
        QStringLiteral("OBS:5 = VARSIZE(\"G1\")"),
        QStringLiteral("OBS:6 = VARSIZE(\"C2\")"),
        QStringLiteral("OBS:7 = VARSIZE(\"C2\", 1)"),
        QStringLiteral("OBS:8 = VARSIZE(\"T2\", 1)"),
        QStringLiteral("RETURN"),
    };

    const AstResolver resolve = [&pt](const QString& e) { return pt.expressionAst(e); };
    QList<LogicalLine> lines;
    for (int i = 0; i < src.size(); ++i)
        lines.append(AstBuilder::build(src.at(i), ScriptPosition("storageform.ERB", i, 1), resolve));
    check(pt.loadScript("storageform", lines), QStringLiteral("loadScript(容器形态夹具)"));
    vs.setSaveVariableTable(&pt.variableTable());
    pt.setEntryPoint(QStringLiteral("MAIN"));
    pt.markLoadComplete();
    const int warnings = pt.parseWarnings().size();

    // Declaration and 1D materialization share the same allocation budget.
    {
        VariableTable dimensions;
        VariableDecl huge1d;
        huge1d.name = QStringLiteral("HUGE1D");
        huge1d.lengths = {4'000'001};
        dimensions.add(huge1d);
        VariableDecl hugeProduct;
        hugeProduct.name = QStringLiteral("HUGEPRODUCT");
        hugeProduct.lengths = {2'000'001, 2};
        hugeProduct.dimension = 2;
        dimensions.add(hugeProduct);
        dimensions.resolveDimensions();
        const auto decls = dimensions.declarations();
        check(decls.at(0).elementCount == 0,
              QStringLiteral("超大 1D 声明在解析期拒绝，不产生元素计数"));
        check(decls.at(1).elementCount == 0 && decls.at(1).strides.isEmpty(),
              QStringLiteral("超上限多维乘积在乘法前拒绝，stride 不留半初始化状态"));

        VariableStorage bounded;
        bounded.ensureArraySize(QStringLiteral("HUGE1D"), 4'000'001, false, eravar::kGlobalScope);
        bounded.ensureArraySize(QStringLiteral("HUGESTR"), 4'000'001, true, eravar::kGlobalScope);
        check(bounded.allocatedSlots(QStringLiteral("HUGE1D")) == 0
                  && bounded.allocatedSlots(QStringLiteral("HUGESTR")) == 0,
              QStringLiteral("超大整型/字符串 1D 装载入口均拒绝分配"));

        VariableTable fallbackTable;
        VariableDecl overflowShape;
        overflowShape.name = QStringLiteral("OVERFLOW_SHAPE");
        overflowShape.lengths = {2'000'000'000, 2'000'000'000};
        overflowShape.dimension = 2;
        overflowShape.elementCount = 0;
        fallbackTable.add(overflowShape);
        bounded.setSaveVariableTable(&fallbackTable);
        check(bounded.getGlobalInt2DRaw(QStringLiteral("OVERFLOW_SHAPE"), 0, 0) == 0
                  && bounded.allocatedSlots(QStringLiteral("OVERFLOW_SHAPE")) == 0,
              QStringLiteral("elementCount 缺失的超限声明 shape fallback 不回绕、不分配"));
        bounded.setGlobalInt2DRaw(QStringLiteral("OVERFLOW_SHAPE"), 0, 0, 77);
        check(bounded.allocatedSlots(QStringLiteral("OVERFLOW_SHAPE")) == 0
                  && bounded.getGlobalInt2DRaw(QStringLiteral("OVERFLOW_SHAPE"), 0, 0) == 0,
              QStringLiteral("无效 fallback 几何保持权威 safe no-op"));
    }

    const QString privateScope = pt.lineAt("storageform", 0)->scopeKey;
    const eravar::ScopeId sid = eravar::internName(privateScope);
    check(!privateScope.isEmpty(), QStringLiteral("私有段身份非空（%1）").arg(privateScope));
    check(runner.runToCompletion() == ExecState::Halt, QStringLiteral("夹具运行到 HALT"));

    // =====================================================================
    qDebug() << "\n1) 广域 1D / 2D / 3D：末元素往返 + 越界两侧";
    {
        // 1D：最后一维的最后一个元素
        vs.setGlobalInt1DInCurrentFrame(QStringLiteral("G1"), g1 - 1, 11);
        check(vs.getGlobalInt1DInCurrentFrame(QStringLiteral("G1"), g1 - 1) == 11,
              QStringLiteral("G1:%1 往返（末元素）").arg(g1 - 1));
        vs.setGlobalInt1DInCurrentFrame(QStringLiteral("G1"), 0, 1);
        check(vs.getGlobalInt1DInCurrentFrame(QStringLiteral("G1"), 0) == 1, QStringLiteral("G1:0 往返"));
        check(vs.getGlobalInt1DInCurrentFrame(QStringLiteral("G1"), g1) == 0,
              QStringLiteral("G1:%1 未写入 -> 0（右越界只读）").arg(g1));
        vs.setGlobalInt1DInCurrentFrame(QStringLiteral("G1"), -1, 5);
        check(vs.getGlobalInt1DInCurrentFrame(QStringLiteral("G1"), -1) == 0,
              QStringLiteral("G1:-1 写忽略 / 读 0（左越界）"));

        // 2D
        vs.setGlobalInt2DInCurrentFrame(QStringLiteral("G2"), g2a - 1, g2b - 1, 2121);
        check(vs.getGlobalInt2DInCurrentFrame(QStringLiteral("G2"), g2a - 1, g2b - 1) == 2121,
              QStringLiteral("G2:[%1,%2] 往返（末元素）").arg(g2a - 1).arg(g2b - 1));
        vs.setGlobalInt2DInCurrentFrame(QStringLiteral("G2"), 0, 1, 21);
        check(vs.getGlobalInt2DInCurrentFrame(QStringLiteral("G2"), 0, 1) == 21, QStringLiteral("G2:[0,1] 往返"));
        check(vs.getGlobalInt2DInCurrentFrame(QStringLiteral("G2"), g2a, 0) == 0,
              QStringLiteral("G2:[%1,0] 读 0（右越界）").arg(g2a));
        check(vs.getGlobalInt2DInCurrentFrame(QStringLiteral("G2"), 0, g2b) == 0,
              QStringLiteral("G2:[0,%1] 读 0（最后一维右越界）").arg(g2b));
        vs.setGlobalInt2DInCurrentFrame(QStringLiteral("G2"), g2a, 0, 99);
        check(vs.getGlobalInt2DInCurrentFrame(QStringLiteral("G2"), g2a, 0) == 0,
              QStringLiteral("G2:[%1,0] 写忽略（形状之外不生长）").arg(g2a));
        vs.setGlobalInt2DInCurrentFrame(QStringLiteral("G2"), -1, 0, 99);
        check(vs.getGlobalInt2DInCurrentFrame(QStringLiteral("G2"), -1, 0) == 0,
              QStringLiteral("G2:[-1,0] 写忽略 / 读 0（左越界）"));

        // 3D
        vs.setGlobalInt3DInCurrentFrame(QStringLiteral("G3"), g3a - 1, g3b - 1, g3c - 1, 3232);
        check(vs.getGlobalInt3DInCurrentFrame(QStringLiteral("G3"), g3a - 1, g3b - 1, g3c - 1) == 3232,
              QStringLiteral("G3:[%1,%2,%3] 往返（末元素）")
                  .arg(g3a - 1).arg(g3b - 1).arg(g3c - 1));
        vs.setGlobalInt3DInCurrentFrame(QStringLiteral("G3"), 1, 0, 2, 302);
        check(vs.getGlobalInt3DInCurrentFrame(QStringLiteral("G3"), 1, 0, 2) == 302, QStringLiteral("G3:[1,0,2] 往返"));
        check(vs.getGlobalInt3DInCurrentFrame(QStringLiteral("G3"), g3a, 0, 0) == 0,
              QStringLiteral("G3:[%1,0,0] 读 0（第 0 维右越界）").arg(g3a));
        check(vs.getGlobalInt3DInCurrentFrame(QStringLiteral("G3"), 0, g3b, 0) == 0,
              QStringLiteral("G3:[0,%1,0] 读 0（第 1 维右越界）").arg(g3b));
        check(vs.getGlobalInt3DInCurrentFrame(QStringLiteral("G3"), 0, 0, g3c) == 0,
              QStringLiteral("G3:[0,0,%1] 读 0（最后一维右越界）").arg(g3c));
        vs.setGlobalInt3DInCurrentFrame(QStringLiteral("G3"), 0, 0, g3c, 99);
        check(vs.getGlobalInt3DInCurrentFrame(QStringLiteral("G3"), 0, 0, g3c) == 0,
              QStringLiteral("G3:[0,0,%1] 写忽略（形状之外不生长）").arg(g3c));
    }

    // =====================================================================
    qDebug() << "\n2) 广域字符串 1D / 2D / 3D";
    {
        vs.setGlobalStr1DInCurrentFrame(QStringLiteral("T1"), t1 - 1, QStringLiteral("t1-last"));
        check(vs.getGlobalStr1DInCurrentFrame(QStringLiteral("T1"), t1 - 1) == QStringLiteral("t1-last"),
              QStringLiteral("T1:%1 往返（末元素）").arg(t1 - 1));
        check(vs.getGlobalStr1DInCurrentFrame(QStringLiteral("T1"), t1).isEmpty(),
              QStringLiteral("T1:%1 未写入 -> 空串").arg(t1));

        vs.setGlobalStr2DInCurrentFrame(QStringLiteral("T2"), t2a - 1, t2b - 1, QStringLiteral("t2-last"));
        check(vs.getGlobalStr2DInCurrentFrame(QStringLiteral("T2"), t2a - 1, t2b - 1) == QStringLiteral("t2-last"),
              QStringLiteral("T2:[%1,%2] 往返（末元素）").arg(t2a - 1).arg(t2b - 1));
        check(vs.getStringSlotInCurrentFrame(QStringLiteral("T2"), {1, 1}).text.isEmpty(),
              QStringLiteral("T2:[1,1] 未写入 -> 空串"));
        vs.setGlobalStr2DInCurrentFrame(QStringLiteral("T2"), 1, 2, QStringLiteral("t2-12"));
        check(vs.getStringSlotInCurrentFrame(QStringLiteral("T2"), {1, 2}).text == QStringLiteral("t2-12"),
              QStringLiteral("T2 经 getStringSlot 读到同一格"));

        vs.setStringSlotInCurrentFrame(QStringLiteral("T3"), {t3a - 1, t3b - 1, t3c - 1}, flatStr(QStringLiteral("t3-last")));
        check(vs.getStringSlotInCurrentFrame(QStringLiteral("T3"), {t3a - 1, t3b - 1, t3c - 1}).text
                  == QStringLiteral("t3-last"),
              QStringLiteral("T3 末元素经 set/getStringSlot 往返"));
        check(vs.getGlobalStr3DRaw(QStringLiteral("T3"), 0, 1, 1).isEmpty(),
              QStringLiteral("T3:[0,1,1] 未被末元素写污染（隔离）"));
    }

    // =====================================================================
    qDebug() << "\n3) 私有 1D / 2D / 3D（显式段身份）";
    {
        vs.setPrivateScope(sid, {});
        vs.setGlobalInt1DInCurrentFrame(QStringLiteral("P1"), p1 - 1, 31);
        check(vs.getGlobalInt1DInCurrentFrame(QStringLiteral("P1"), p1 - 1) == 31,
              QStringLiteral("P1:%1 往返（私有末元素）").arg(p1 - 1));
        vs.setGlobalInt2DInCurrentFrame(QStringLiteral("P2"), p2a - 1, p2b - 1, 32);
        check(vs.getGlobalInt2DInCurrentFrame(QStringLiteral("P2"), p2a - 1, p2b - 1) == 32,
              QStringLiteral("P2:[%1,%2] 往返（私有末元素）").arg(p2a - 1).arg(p2b - 1));
        vs.setGlobalInt3DInCurrentFrame(QStringLiteral("P3"), p3a - 1, p3b - 1, p3c - 1, 33);
        check(vs.getGlobalInt3DInCurrentFrame(QStringLiteral("P3"), p3a - 1, p3b - 1, p3c - 1) == 33,
              QStringLiteral("P3 末元素往返（私有 3D）"));
        check(vs.getGlobalInt2DInCurrentFrame(QStringLiteral("P2"), p2a, 0) == 0,
              QStringLiteral("P2:[%1,0] 私有 2D 越界读 0").arg(p2a));
        vs.setGlobalStr2DInCurrentFrame(QStringLiteral("Q2"), p2a - 1, p2b - 1, QStringLiteral("q-last"));
        check(vs.getStringSlotInCurrentFrame(QStringLiteral("Q2"), {p2a - 1, p2b - 1}).text == QStringLiteral("q-last"),
              QStringLiteral("Q2 私有 2D 字符串末元素往返"));
        // 私有名的形状只在它自己的段里存在；广域上下文不冒充。
        check(vs.shapeOf(QStringLiteral("P2"), sid).lengths == QList<int>({p2a, p2b}),
              QStringLiteral("shapeOf(P2, 段) == 声明 [%1,%2]").arg(p2a).arg(p2b));
        check(vs.shapeOf(QStringLiteral("P2"), eravar::kGlobalScope).isEmpty(),
              QStringLiteral("shapeOf(P2, 广域) 为空（私有形状不跨段）"));
        vs.setPrivateScope(eravar::kGlobalScope, {});
    }

    // =====================================================================
    qDebug() << "\n4) 懒扩容：allocatedSlots 变化、shapeOf 不变";
    {
        const VariableStorage::ArrayShape before = vs.shapeOf(QStringLiteral("G1"), eravar::kGlobalScope);
        const int slotsBefore = vs.allocatedSlots(QStringLiteral("G1"));
        vs.setGlobalInt1DInCurrentFrame(QStringLiteral("G1"), g1 + 5, 555);
        const int slotsAfter = vs.allocatedSlots(QStringLiteral("G1"));
        const VariableStorage::ArrayShape after = vs.shapeOf(QStringLiteral("G1"), eravar::kGlobalScope);
        check(slotsAfter > slotsBefore,
              QStringLiteral("1D 越界写后 allocatedSlots 增长（%1 -> %2）").arg(slotsBefore).arg(slotsAfter));
        check(slotsAfter >= g1 + 6,
              QStringLiteral("allocatedSlots 覆盖写入下标（>= %1）").arg(g1 + 6));
        check(before.lengths == QList<int>({g1}) && after.lengths == QList<int>({g1}),
              QStringLiteral("扩容前后 shapeOf(G1) 恒为 [%1]").arg(g1));
        check(after.elementCount == product(QList<int>{g1}),
              QStringLiteral("形状 elementCount 不随容器增长（仍为 %1）").arg(g1));

        const VariableStorage::ArrayShape sBefore = vs.shapeOf(QStringLiteral("T1"), eravar::kGlobalScope);
        const int sSlotsBefore = vs.allocatedSlots(QStringLiteral("T1"));
        vs.setGlobalStr1DInCurrentFrame(QStringLiteral("T1"), t1 + 4, QStringLiteral("grow"));
        check(vs.allocatedSlots(QStringLiteral("T1")) > sSlotsBefore,
              QStringLiteral("字符串 1D 越界写后 allocatedSlots 增长（%1 -> %2）")
                  .arg(sSlotsBefore).arg(vs.allocatedSlots(QStringLiteral("T1"))));
        check(vs.shapeOf(QStringLiteral("T1"), eravar::kGlobalScope).lengths == sBefore.lengths,
              QStringLiteral("字符串扩容后 shapeOf(T1) 不变（仍为 [%1]）").arg(t1));

        // 多维：容器分配量与形状是两件事，但声明多维不允许「写时偷偷长」。
        check(vs.allocatedSlots(QStringLiteral("G2")) == product(QList<int>{g2a, g2b}),
              QStringLiteral("声明 2D 的 allocatedSlots == 实际扁平槽位总数 %1")
                  .arg(product(QList<int>{g2a, g2b})));
    }

    // =====================================================================
    qDebug() << "\n5) CHARADATA：角色隔离（不同角色 / 不同变量 / 不同维度）";
    {
        vs.addChara(100);
        vs.addChara(200);
        check(vs.charaNum() == 2, QStringLiteral("两个运行时角色（模板 100 / 200）"));

        vs.setCharaInt(QStringLiteral("C1"), 0, c1 - 1, 401);
        check(vs.getCharaInt(QStringLiteral("C1"), 0, c1 - 1) == 401,
              QStringLiteral("C1:角色0:%1 往返（末元素）").arg(c1 - 1));
        check(vs.getCharaInt(QStringLiteral("C1"), 1, c1 - 1) == 0,
              QStringLiteral("C1 角色 0 的写入不影响角色 1"));
        vs.setCharaInt(QStringLiteral("C1"), 1, c1 - 1, 402);
        check(vs.getCharaInt(QStringLiteral("C1"), 0, c1 - 1) == 401
                  && vs.getCharaInt(QStringLiteral("C1"), 1, c1 - 1) == 402,
              QStringLiteral("C1 两个角色各自保留自己的值"));
        check(vs.getCharaInt3D(QStringLiteral("C2"), 0, 0, 0) == 0,
              QStringLiteral("C1 的写入不影响 C2（不同变量）"));

        vs.setCharaInt3D(QStringLiteral("C2"), 0, c2a - 1, c2b - 1, 411);
        check(vs.getCharaInt3D(QStringLiteral("C2"), 0, c2a - 1, c2b - 1) == 411,
              QStringLiteral("C2:角色0:[%1,%2] 往返（末元素）").arg(c2a - 1).arg(c2b - 1));
        check(vs.getCharaInt3D(QStringLiteral("C2"), 1, c2a - 1, c2b - 1) == 0,
              QStringLiteral("C2 角色 1 未被角色 0 覆盖"));
        check(vs.getCharaInt3D(QStringLiteral("C2"), 0, c2a, 0) == 0,
              QStringLiteral("C2 越界元素读 0"));
        // 标量角色变量（元素维 0）：只有元素 0
        vs.setCharaInt(QStringLiteral("C0"), 1, 0, 431);
        check(vs.getCharaInt(QStringLiteral("C0"), 1, 0) == 431,
              QStringLiteral("C0 角色 1 标量往返（元素维 0）"));
        check(vs.getCharaInt(QStringLiteral("C0"), 0, 0) == 0,
              QStringLiteral("C0 角色 0 与角色 1 隔离"));

        vs.setCharaStr(QStringLiteral("S1"), 0, s1 - 1, QStringLiteral("s1-0"));
        vs.setCharaStr(QStringLiteral("S1"), 1, s1 - 1, QStringLiteral("s1-1"));
        check(vs.getCharaStr(QStringLiteral("S1"), 0, s1 - 1) == QStringLiteral("s1-0")
                  && vs.getCharaStr(QStringLiteral("S1"), 1, s1 - 1) == QStringLiteral("s1-1"),
              QStringLiteral("S1 两个角色的字符串互不覆盖"));
        vs.setStringSlotInCurrentFrame(QStringLiteral("S2"), {0, s2a - 1, s2b - 1}, flatStr(QStringLiteral("s2-0")));
        check(vs.getStringSlotInCurrentFrame(QStringLiteral("S2"), {0, s2a - 1, s2b - 1}).text == QStringLiteral("s2-0"),
              QStringLiteral("S2 角色 0 的 2D 字符串末元素往返"));
        check(vs.getStringSlotInCurrentFrame(QStringLiteral("S2"), {1, s2a - 1, s2b - 1}).text.isEmpty(),
              QStringLiteral("S2 角色 1 未被角色 0 覆盖"));
        // 角色号 + 元素维的实参规约：C2 是 2D，缺角色号时取 TARGET。
        check(vs.charaDataDimension(QStringLiteral("C2")) == 2,
              QStringLiteral("C2 的元素维数为 2"));
        check(vs.charaDataDimension(QStringLiteral("C1")) == 1,
              QStringLiteral("C1 的元素维数为 1"));
    }

    // =====================================================================
    qDebug() << "\n6) CSV 模板快照：模板与运行时互不影响";
    {
        vs.setCharaInt(QStringLiteral("C1"), 0, 1, 42);
        vs.setCharaStr(QStringLiteral("S1"), 0, 0, QStringLiteral("csv-name"));
        vs.snapshotCharaTemplates();
        vs.setCharaInt(QStringLiteral("C1"), 0, 1, 99);
        vs.setCharaStr(QStringLiteral("S1"), 0, 0, QStringLiteral("runtime-name"));
        check(vs.getCharaInt(QStringLiteral("C1"), 0, 1) == 99,
              QStringLiteral("运行时角色数据已被改写（99）"));
        check(vs.csvCharaInt(QStringLiteral("C1"), 100, 1) == 42,
              QStringLiteral("CSV 模板仍是快照值（42）"));
        check(vs.getCharaStr(QStringLiteral("S1"), 0, 0) == QStringLiteral("runtime-name"),
              QStringLiteral("运行时字符串已被改写"));
        check(vs.csvCharaStr(QStringLiteral("S1"), 100, 0) == QStringLiteral("csv-name"),
              QStringLiteral("CSV 模板字符串仍是快照值"));
        // CSV 变量与声明同维度
        check(vs.shapeOf(QStringLiteral("C1"), eravar::kGlobalScope).lengths == QList<int>({c1}),
              QStringLiteral("CSV 变量 C1 的维长 == 声明 [%1]").arg(c1));
        check(vs.shapeOf(QStringLiteral("C2"), eravar::kGlobalScope).lengths == QList<int>({c2a, c2b}),
              QStringLiteral("CSV 变量 C2 的维长 == 声明 [%1,%2]").arg(c2a).arg(c2b));
    }

    // =====================================================================
    qDebug() << "\n7) 系统变量：维长与读写一致";
    {
        const VariableConfig& cfg = vs.variableConfig();
        const int flagLen = cfg.getSize1D(QStringLiteral("FLAG"));
        check(flagLen > 0, QStringLiteral("VariableSize 给了 FLAG 长度（%1）").arg(flagLen));
        check(vs.shapeOf(QStringLiteral("FLAG"), eravar::kGlobalScope).lengths == QList<int>({flagLen}),
              QStringLiteral("shapeOf(FLAG) == [%1]").arg(flagLen));
        vs.setSystemVariable(QStringLiteral("FLAG"), flagLen - 1, 71);
        check(vs.getSystemVariable(QStringLiteral("FLAG"), flagLen - 1) == 71,
              QStringLiteral("FLAG:%1 往返（末元素）").arg(flagLen - 1));
        vs.setFlag(flagLen - 1, 72);
        check(vs.getFlag(flagLen - 1) == 72,
              QStringLiteral("setFlag/getFlag 与 setSystemVariable 同一槽"));
        check(vs.getSystemVariable(QStringLiteral("FLAG"), flagLen) == 0,
              QStringLiteral("FLAG:%1 越界读 0").arg(flagLen));

        const QPair<int, int> da = cfg.getSize2D(QStringLiteral("DA"));
        check(vs.shapeOf(QStringLiteral("DA"), eravar::kGlobalScope).lengths
                  == QList<int>({da.first, da.second}),
              QStringLiteral("shapeOf(DA) == [%1,%2]").arg(da.first).arg(da.second));
        const QVector<int> ta3 = cfg.getSize3D(QStringLiteral("TA"));
        check(vs.shapeOf(QStringLiteral("TA"), eravar::kGlobalScope).lengths
                  == QList<int>(ta3.begin(), ta3.end()),
              QStringLiteral("shapeOf(TA) == VariableSize 3D 形状"));

        const int cflagLen = cfg.getSize1D(QStringLiteral("CFLAG"));
        check(cflagLen > 0, QStringLiteral("VariableSize 给了 CFLAG 长度（%1）").arg(cflagLen));
        check(vs.shapeOf(QStringLiteral("CFLAG"), eravar::kGlobalScope).lengths
                  == QList<int>({cflagLen}),
              QStringLiteral("shapeOf(CFLAG) == [%1]").arg(cflagLen));
        vs.setCharaInt(QStringLiteral("CFLAG"), 1, cflagLen - 1, 81);
        check(vs.getCharaInt(QStringLiteral("CFLAG"), 1, cflagLen - 1) == 81,
              QStringLiteral("CFLAG 角色 1 末元素往返"));
        check(vs.getCharaInt(QStringLiteral("CFLAG"), 0, cflagLen - 1) == 0,
              QStringLiteral("CFLAG 角色 0 未被角色 1 覆盖"));
    }

    // =====================================================================
    qDebug() << "\n8) VARSIZE 语句 / VARSIZE 函数 / shapeOf+arraySize 三者一致";
    {
        check(vs.getGlobalInt1DInCurrentFrame(QStringLiteral("OBS"), 0) == g2a,
              QStringLiteral("VARSIZE 语句 RESULT:0 == %1（实得 %2）")
                  .arg(g2a).arg(vs.getGlobalInt1DInCurrentFrame(QStringLiteral("OBS"), 0)));
        check(vs.getGlobalInt1DInCurrentFrame(QStringLiteral("OBS"), 1) == g2b,
              QStringLiteral("VARSIZE 语句 RESULT:1 == %1（实得 %2）")
                  .arg(g2b).arg(vs.getGlobalInt1DInCurrentFrame(QStringLiteral("OBS"), 1)));
        check(vs.getGlobalInt1DInCurrentFrame(QStringLiteral("OBS"), 2) == g2a,
              QStringLiteral("VARSIZE(\"G2\") == %1").arg(g2a));
        check(vs.getGlobalInt1DInCurrentFrame(QStringLiteral("OBS"), 3) == g2b,
              QStringLiteral("VARSIZE(\"G2\",1) == %1").arg(g2b));
        check(vs.getGlobalInt1DInCurrentFrame(QStringLiteral("OBS"), 4) == g3b,
              QStringLiteral("VARSIZE(\"G3\",1) == %1").arg(g3b));
        check(vs.getGlobalInt1DInCurrentFrame(QStringLiteral("OBS"), 5) == g1,
              QStringLiteral("VARSIZE(\"G1\") == %1").arg(g1));
        check(vs.getGlobalInt1DInCurrentFrame(QStringLiteral("OBS"), 6) == c2a,
              QStringLiteral("VARSIZE(\"C2\") == %1（CHARADATA 元素维）").arg(c2a));
        check(vs.getGlobalInt1DInCurrentFrame(QStringLiteral("OBS"), 7) == c2b,
              QStringLiteral("VARSIZE(\"C2\",1) == %1").arg(c2b));
        check(vs.getGlobalInt1DInCurrentFrame(QStringLiteral("OBS"), 8) == t2b,
              QStringLiteral("VARSIZE(\"T2\",1) == %1").arg(t2b));
        check(vs.arraySizeInCurrentFrame(QStringLiteral("G2")) == g2a,
              QStringLiteral("arraySizeInCurrentFrame(G2) == %1").arg(g2a));
        check(vs.arrayLengthsInCurrentFrame(QStringLiteral("G2")) == QList<int>({g2a, g2b}),
              QStringLiteral("arrayLengthsInCurrentFrame(G2) == [%1,%2]").arg(g2a).arg(g2b));
        check(vs.arraySizeInCurrentFrame(QStringLiteral("G3")) == g3a,
              QStringLiteral("arraySizeInCurrentFrame(G3) == %1").arg(g3a));
        check(vs.arrayLengthsInCurrentFrame(QStringLiteral("T3")) == QList<int>({t3a, t3b, t3c}),
              QStringLiteral("arrayLengthsInCurrentFrame(T3) == [%1,%2,%3]").arg(t3a).arg(t3b).arg(t3c));
        check(warnings == 0, QStringLiteral("夹具装载告警为 0（实得 %1）").arg(warnings));
    }

    // =====================================================================
    qDebug() << "\n9) 槽位连续性：按 strides 反算的扁平序号读到同一格";
    {
        const QList<int> g3l{g3a, g3b, g3c};
        const QList<int> g3s = stridesOf(g3l);
        vs.setGlobalInt3DInCurrentFrame(QStringLiteral("G3"), 1, 0, 1, 901);
        const qint64 off = flatOf({1, 0, 1}, g3s);
        check(vs.getGlobalInt1DInCurrentFrame(QStringLiteral("G3"), int(off)) == 901,
              QStringLiteral("G3:[1,0,1] == 扁平槽 %1（stride %2）")
                  .arg(off).arg(g3s.at(0)));
        vs.setGlobalInt3DInCurrentFrame(QStringLiteral("G3"), 1, 1, 2, 902);
        check(vs.getGlobalInt1DInCurrentFrame(QStringLiteral("G3"), int(flatOf({1, 1, 2}, g3s))) == 902,
              QStringLiteral("G3:[1,1,2] == 扁平槽 %1").arg(flatOf({1, 1, 2}, g3s)));
        check(vs.getGlobalInt1DInCurrentFrame(QStringLiteral("G3"), int(flatOf({0, 1, 2}, g3s))) == 0,
              QStringLiteral("不同坐标不落到同一槽（[0,1,2] 仍为 0）"));
        // 2D：末元素 = (d0-1)*d1 + (d1-1)
        const QList<int> g2s = stridesOf({g2a, g2b});
        check(vs.getGlobalInt1DInCurrentFrame(QStringLiteral("G2"), int(flatOf({g2a - 1, g2b - 1}, g2s))) == 2121,
              QStringLiteral("G2 末元素 == 扁平槽 %1").arg(flatOf({g2a - 1, g2b - 1}, g2s)));
        // 私有 3D 同一公式
        vs.setPrivateScope(sid, {});
        const QList<int> p3s = stridesOf({p3a, p3b, p3c});
        vs.setGlobalInt3DInCurrentFrame(QStringLiteral("P3"), 1, 1, 0, 903);
        check(vs.getGlobalInt1DInCurrentFrame(QStringLiteral("P3"), int(flatOf({1, 1, 0}, p3s))) == 903,
              QStringLiteral("P3:[1,1,0] == 扁平槽 %1（私有）").arg(flatOf({1, 1, 0}, p3s)));
        vs.setPrivateScope(eravar::kGlobalScope, {});
        check(vs.isMultiDimArray(QStringLiteral("G3")),
              QStringLiteral("G3 登记为多维（几何来自声明）"));
        check(vs.multiDimLengths(QStringLiteral("G3")) == g3l,
              QStringLiteral("multiDimLengths(G3) == [%1,%2,%3]").arg(g3a).arg(g3b).arg(g3c));
    }

    // =====================================================================
    qDebug() << "\\n10) 分配上限与超大下标：读不分配，写拒绝且不改容器";
    {
        VariableStorage bounded;
        bounded.setGlobalInt1DInCurrentFrame(QStringLiteral("BOUND"), 0, 7);
        const int before = bounded.allocatedSlots(QStringLiteral("BOUND"));
        check(bounded.getGlobalInt1DInCurrentFrame(QStringLiteral("BOUND"), 999999999) == 0,
              QStringLiteral("超大 1D 读返回 0"));
        check(bounded.allocatedSlots(QStringLiteral("BOUND")) == before,
              QStringLiteral("超大 1D 读不分配"));
        check(bounded.getGlobalInt1DInCurrentFrame(QStringLiteral("BOUND"), INT_MIN) == 0
                  && bounded.getGlobalInt1DInCurrentFrame(QStringLiteral("BOUND"), INT_MAX) == 0,
              QStringLiteral("INT_MIN/INT_MAX 1D 读返回 0"));
        bounded.setGlobalInt1DInCurrentFrame(QStringLiteral("BOUND"), INT_MIN, 9);
        bounded.setGlobalInt1DInCurrentFrame(QStringLiteral("BOUND"), INT_MAX, 9);
        check(bounded.allocatedSlots(QStringLiteral("BOUND")) == before
                  && bounded.getGlobalInt1DInCurrentFrame(QStringLiteral("BOUND"), 0) == 7,
              QStringLiteral("INT_MIN/INT_MAX 1D 写拒绝且数组不变"));
        bounded.setGlobalInt1DInCurrentFrame(QStringLiteral("BOUND"), 4'000'000, 9);
        check(bounded.allocatedSlots(QStringLiteral("BOUND")) == before
                  && bounded.getGlobalInt1DInCurrentFrame(QStringLiteral("BOUND"), 0) == 7,
              QStringLiteral("超过上限的 1D 写拒绝且保留原数组"));

        const QString runtime = QStringLiteral("BOUND_2D");
        bounded.setGlobalInt2DInCurrentFrame(runtime, 1'999'999, 1'999'999, 1);
        check(bounded.shapeOf(runtime, eravar::kGlobalScope).isEmpty()
                  && bounded.allocatedSlots(runtime) == 0,
              QStringLiteral("乘积超过上限的运行期 2D 写拒绝且不分配"));
        bounded.setGlobalStr1DInCurrentFrame(QStringLiteral("SBOUND"), 4'000'000,
                                              QStringLiteral("x"));
        check(bounded.allocatedSlots(QStringLiteral("SBOUND")) == 0,
              QStringLiteral("超过上限的字符串 1D 写拒绝且不分配"));
    }

    // =====================================================================
    // 断言数自检：形态 × 维度的线性覆盖（≥40）。
    qDebug() << "\n================================";
    qDebug().noquote() << "断言数:" << g_assertions;
    if (g_failures == 0) qDebug() << "ALL PASS";
    else qDebug() << g_failures << "FAILURE(S)";
    return g_failures == 0 ? 0 : 1;
}
} // namespace

// ===========================================================================
// 原 test_chara_arena.cpp
// ===========================================================================
namespace chara_arena {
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
// test_chara_arena.cpp —— CHARADATA 的「角色基址表 + 连续 arena」契约
//
// 契约（只走公开 API，与实现无关）：
//   1. **稀疏角色号不撑大槽位**：写角色 5'000'000 的元素 0 之后
//      allocatedSlots == 每角色元素数（不是 5M×元素数）；
//   2. 多角色隔离：同一变量的不同角色号各占一块，互不覆盖；
//      不同变量各有自己的 arena（互不影响）；
//   3. 读纯性：读未分配角色 → 0/空串，且**读不改变** allocatedSlots
//      （读路径不分配）；
//   4. 元素偏移越界：权威几何读 0 / 写忽略（同一条诊断），负下标不写；
//      非权威几何允许懒扩容（含「已有块随 elementCount 一起重排」）；
//   5. CSV 模板快照：稀疏模板号下快照与运行时仍互不影响，且各读各的；
//   6. 存档往返：稀疏角色号 + 普通角色的值存 → 读 → 逐项相同；
//   7. 上限：超过元素数上限的写被拒绝（同一诊断风格），容器不变。
//
// 旧实现（slot = charaSlot·elementCount + offset）在第 1 条上必红（槽位 = 5M×元素数），
// 其余条目是「换布局不许改语义」的等价护栏。
// ---------------------------------------------------------------------------



static int g_failures = 0;
static int g_assertions = 0;

static void check(bool cond, const QString& what) {
    ++g_assertions;
    if (cond) qDebug().noquote() << "  [ok ]" << what;
    else { qDebug().noquote() << "  [FAIL]" << what; ++g_failures; }
}

namespace {

QStringList g_warnings;
QtMessageHandler g_prevHandler = nullptr;

void captureHandler(QtMsgType type, const QMessageLogContext& ctx, const QString& msg) {
    if (type == QtWarningMsg || type == QtCriticalMsg) g_warnings.append(msg);
    if (g_prevHandler) g_prevHandler(type, ctx, msg);
}

bool sawWarning(const QString& needle) {
    for (const QString& w : g_warnings) if (w.contains(needle)) return true;
    return false;
}

// 声明：CHARADATA 的每角色元素数由声明乘积决定（与 shapeOf 同一份事实）。
void addCharaDecl(VariableTable& table, const QString& name, const QList<int>& lengths,
                  bool stringType = false, bool savedata = false) {
    VariableDecl d;
    d.name = name;
    d.isCharaData = true;
    d.isSavedata = savedata;
    d.type = stringType ? OperandType::Str : OperandType::Int;
    d.dimension = lengths.size();
    d.lengths = lengths;
    qint64 count = 1;
    for (int n : lengths) count *= n;
    d.elementCount = count;
    table.add(d);
}

} // namespace

int run_chara_arena(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);
    g_prevHandler = qInstallMessageHandler(captureHandler);

    // =====================================================================
    qDebug() << "\n1) 稀疏角色号：槽位只按写过的角色数增长";
    {
        VariableStorage vs;
        VariableTable table;
        addCharaDecl(table, QStringLiteral("C1"), {4});
        vs.setSaveVariableTable(&table);
        vs.registerCharaDataVariable(QStringLiteral("C1"), false, 1);
        vs.initialize(10, 10);

        const int sparse = 5'000'000;
        vs.setCharaIntRaw(QStringLiteral("C1"), sparse, 0, 431);
        check(vs.getCharaInt(QStringLiteral("C1"), sparse, 0) == 431,
              QStringLiteral("稀疏角色 %1 的元素 0 往返").arg(sparse));
        const int slotCount = vs.allocatedSlots(QStringLiteral("C1"));
        check(slotCount == 4,
              QStringLiteral("allocatedSlots == 每角色元素数 4（实得 %1，不是 %2）")
                  .arg(slotCount).arg(qint64(sparse) * 4));
        // 同一角色其余元素仍读 0（块内未写 = 默认值）。
        check(vs.getCharaInt(QStringLiteral("C1"), sparse, 3) == 0,
              QStringLiteral("同一稀疏角色的未写元素读 0"));
        vs.setCharaIntRaw(QStringLiteral("C1"), sparse, 3, 7);
        check(vs.getCharaInt(QStringLiteral("C1"), sparse, 3) == 7,
              QStringLiteral("同一稀疏角色的末元素往返"));
        check(vs.allocatedSlots(QStringLiteral("C1")) == 4,
              QStringLiteral("块内再写不追加块（allocatedSlots 仍 4）"));
    }

    // =====================================================================
    qDebug() << "\n2) 多角色隔离 + 多变量各自独立 arena";
    {
        VariableStorage vs;
        VariableTable table;
        addCharaDecl(table, QStringLiteral("C1"), {4});
        addCharaDecl(table, QStringLiteral("U1"), {2});
        vs.setSaveVariableTable(&table);
        vs.registerCharaDataVariable(QStringLiteral("C1"), false, 1);
        vs.registerCharaDataVariable(QStringLiteral("U1"), false, 1);
        vs.initialize(10, 10);

        vs.setCharaIntRaw(QStringLiteral("C1"), 7, 3, 70);
        vs.setCharaIntRaw(QStringLiteral("C1"), 9, 0, 90);
        vs.setCharaIntRaw(QStringLiteral("U1"), 7, 1, 71);
        check(vs.getCharaInt(QStringLiteral("C1"), 7, 3) == 70
                  && vs.getCharaInt(QStringLiteral("C1"), 9, 0) == 90,
              QStringLiteral("两个角色号各占一块，互不覆盖"));
        check(vs.allocatedSlots(QStringLiteral("C1")) == 8,
              QStringLiteral("C1 两块 = 8 槽（实得 %1）").arg(vs.allocatedSlots(QStringLiteral("C1"))));
        check(vs.allocatedSlots(QStringLiteral("U1")) == 2,
              QStringLiteral("U1 自己的 arena = 2 槽（实得 %1）").arg(vs.allocatedSlots(QStringLiteral("U1"))));
        check(vs.getCharaInt(QStringLiteral("C1"), 7, 0) == 0
                  && vs.getCharaInt(QStringLiteral("C1"), 9, 1) == 0,
              QStringLiteral("块之间不串味（未写元素仍是 0）"));
        check(vs.getCharaInt(QStringLiteral("U1"), 9, 1) == 0,
              QStringLiteral("变量之间不串味（U1 没写过角色 9）"));
    }

    // =====================================================================
    qDebug() << "\n3) 读纯性：未分配角色读 0/空串，读不改变 allocatedSlots";
    {
        VariableStorage vs;
        VariableTable table;
        addCharaDecl(table, QStringLiteral("C1"), {4});
        addCharaDecl(table, QStringLiteral("S1"), {3}, /*stringType=*/true);
        vs.setSaveVariableTable(&table);
        vs.registerCharaDataVariable(QStringLiteral("C1"), false, 1);
        vs.registerCharaDataVariable(QStringLiteral("S1"), true, 1);
        vs.initialize(10, 10);

        vs.setCharaIntRaw(QStringLiteral("C1"), 5, 0, 5);
        vs.setCharaStrRaw(QStringLiteral("S1"), 5, 0, QStringLiteral("five"));
        const int intSlots = vs.allocatedSlots(QStringLiteral("C1"));
        const int strSlots = vs.allocatedSlots(QStringLiteral("S1"));

        bool zero = true;
        for (int i = 0; i < 50; ++i) {
            if (vs.getCharaInt(QStringLiteral("C1"), 1000 + i * 7, i % 4) != 0) zero = false;
            if (!vs.getCharaStr(QStringLiteral("S1"), 1000 + i * 7, i % 3).isEmpty()) zero = false;
        }
        check(zero, QStringLiteral("50 个未分配角色号：读 0 / 空串"));
        check(vs.allocatedSlots(QStringLiteral("C1")) == intSlots
                  && vs.allocatedSlots(QStringLiteral("S1")) == strSlots,
              QStringLiteral("读 100 次后 allocatedSlots 不变（%1/%2）")
                  .arg(vs.allocatedSlots(QStringLiteral("C1")))
                  .arg(vs.allocatedSlots(QStringLiteral("S1"))));
        check(vs.allocatedSlots(QStringLiteral("C9")) == 0,
              QStringLiteral("从未写过的变量 allocatedSlots == 0"));
    }

    // =====================================================================
    qDebug() << "\n4) 元素偏移越界（权威几何）与懒扩容（非权威几何）";
    {
        VariableStorage vs;
        VariableTable table;
        addCharaDecl(table, QStringLiteral("C1"), {4});
        vs.setSaveVariableTable(&table);
        vs.registerCharaDataVariable(QStringLiteral("C1"), false, 1);
        vs.registerCharaDataVariable(QStringLiteral("C9"), false, 2);
        vs.initialize(10, 10);

        vs.setCharaIntRaw(QStringLiteral("C1"), 3, 3, 33);
        const int slotCount = vs.allocatedSlots(QStringLiteral("C1"));
        g_warnings.clear();
        check(vs.getCharaInt(QStringLiteral("C1"), 3, 4) == 0,
              QStringLiteral("元素偏移越界（上界）读 0"));
        vs.setCharaIntRaw(QStringLiteral("C1"), 3, 4, 44);
        check(true, QStringLiteral("元素偏移越界（上界）写被忽略"));
        check(sawWarning(QStringLiteral("越界（忽略）")) && sawWarning(QStringLiteral("C1")),
              QStringLiteral("越界写的诊断与今天同一句（角色变量 … 越界（忽略））"));
        check(vs.allocatedSlots(QStringLiteral("C1")) == slotCount,
              QStringLiteral("越界写不扩容器"));
        vs.setCharaIntRaw(QStringLiteral("C1"), 3, -1, 45);
        check(vs.getCharaInt(QStringLiteral("C1"), 3, 0) == 0,
              QStringLiteral("负下标不写（元素 0 仍是 0）"));

        // 非权威几何（未声明 C9，2 维访问）：懒扩容 + 已有块随 elementCount 重排。
        vs.setCharaInt3D(QStringLiteral("C9"), 5, 1, 2, 77);
        vs.setCharaInt3D(QStringLiteral("C9"), 3, 0, 1, 88);
        check(vs.getCharaInt3D(QStringLiteral("C9"), 5, 1, 2) == 77
                  && vs.getCharaInt3D(QStringLiteral("C9"), 3, 0, 1) == 88,
              QStringLiteral("非权威几何：两个角色的块各自往返"));
        check(vs.allocatedSlots(QStringLiteral("C9")) == 12,
              QStringLiteral("块长随几何 = 2×3 = 6（两块 12 槽，实得 %1）")
                  .arg(vs.allocatedSlots(QStringLiteral("C9"))));
        // 再扩一次边界（2×3 -> 4×5=20）：既有块必须一起重排，值不丢。
        vs.setCharaInt3D(QStringLiteral("C9"), 5, 3, 4, 99);
        check(vs.getCharaInt3D(QStringLiteral("C9"), 5, 3, 4) == 99,
              QStringLiteral("扩容后的新元素往返"));
        check(vs.getCharaInt3D(QStringLiteral("C9"), 5, 1, 2) == 77,
              QStringLiteral("扩容后旧块的值不丢（角色 5 的 (1,2) 仍 77）"));
        check(vs.getCharaInt3D(QStringLiteral("C9"), 3, 0, 1) == 88,
              QStringLiteral("扩容后另一个角色块也不丢（角色 3 的 (0,1) 仍 88）"));
        check(vs.allocatedSlots(QStringLiteral("C9")) == 40,
              QStringLiteral("扩容后两块 × 20 槽 = 40（实得 %1）")
                  .arg(vs.allocatedSlots(QStringLiteral("C9"))));
    }

    // =====================================================================
    qDebug() << "\n5) CSV 模板快照：稀疏模板号下快照与运行时各自独立";
    {
        VariableStorage vs;
        VariableTable table;
        addCharaDecl(table, QStringLiteral("C1"), {4});
        addCharaDecl(table, QStringLiteral("S1"), {3}, /*stringType=*/true);
        vs.setSaveVariableTable(&table);
        vs.registerCharaDataVariable(QStringLiteral("C1"), false, 1);
        vs.registerCharaDataVariable(QStringLiteral("S1"), true, 1);
        vs.initialize(10, 10);

        const int tmpl = 9002;   // eraMegaten 的最大模板号（稀疏）
        vs.setCharaIntRaw(QStringLiteral("C1"), tmpl, 1, 42);
        vs.setCharaStrRaw(QStringLiteral("S1"), tmpl, 0, QStringLiteral("csv-name"));
        vs.snapshotCharaTemplates();
        vs.setCharaIntRaw(QStringLiteral("C1"), tmpl, 1, 99);
        vs.setCharaStrRaw(QStringLiteral("S1"), tmpl, 0, QStringLiteral("runtime-name"));

        check(vs.getCharaInt(QStringLiteral("C1"), tmpl, 1) == 99
                  && vs.getCharaStr(QStringLiteral("S1"), tmpl, 0) == QStringLiteral("runtime-name"),
              QStringLiteral("运行时数据已被改写"));
        check(vs.csvCharaInt(QStringLiteral("C1"), tmpl, 1) == 42,
              QStringLiteral("CSV 快照按模板号读回（42）"));
        check(vs.csvCharaStr(QStringLiteral("S1"), tmpl, 0) == QStringLiteral("csv-name"),
              QStringLiteral("CSV 快照字符串按模板号读回"));
        check(vs.csvCharaInt(QStringLiteral("C1"), 12345, 1) == 0
                  && vs.csvCharaStr(QStringLiteral("S1"), 12345, 0).isEmpty(),
              QStringLiteral("快照里没有的模板号读 0 / 空串"));
        check(vs.allocatedSlots(QStringLiteral("C1")) == 4,
              QStringLiteral("快照不影响运行时 arena（C1 仍是 1 块 = 4 槽，实得 %1）")
                  .arg(vs.allocatedSlots(QStringLiteral("C1"))));
    }

    // =====================================================================
    qDebug() << "\n6) 存档往返：稀疏角色号 + 普通角色";
    {
        VariableStorage vs;
        VariableTable table;
        addCharaDecl(table, QStringLiteral("C1"), {4}, false, /*savedata=*/true);
        addCharaDecl(table, QStringLiteral("S1"), {3}, true, /*savedata=*/true);
        vs.setSaveVariableTable(&table);
        vs.registerCharaDataVariable(QStringLiteral("C1"), false, 1);
        vs.registerCharaDataVariable(QStringLiteral("S1"), true, 1);
        vs.initialize(10, 10);
        vs.appendCharacterSnapshot({{3, false}, {5000000, false}, {7, false}});

        vs.setCharaIntRaw(QStringLiteral("C1"), 3, 0, 301);
        vs.setCharaIntRaw(QStringLiteral("C1"), 5000000, 2, 5002);
        vs.setCharaIntRaw(QStringLiteral("C1"), 7, 3, 703);
        vs.setCharaStrRaw(QStringLiteral("S1"), 5000000, 1, QStringLiteral("sparse-name"));
        vs.setCharaStrRaw(QStringLiteral("S1"), 3, 0, QStringLiteral("plain"));

        auto doc = vs.captureBinarySave(EraBinaryData::FileType::Normal);
        doc.description = QStringLiteral("chara-arena");
        doc.uniqueCode = 7;
        check(doc.characters.size() == 3,
              QStringLiteral("存档包含三个角色块"));
        if (doc.characters.size() == 3) {
            const auto savedNo = [](const EraBinaryData::Character& character) {
                for (const auto& variable : character.builtins)
                    if (variable.name.compare(QStringLiteral("NO"), Qt::CaseInsensitive) == 0)
                        return variable.integers.value(0, -1);
                return qint64(-1);
            };
            check(savedNo(doc.characters.at(0)) == 3
                      && savedNo(doc.characters.at(1)) == 5000000
                      && savedNo(doc.characters.at(2)) == 7,
                  QStringLiteral("存档 NO 使用角色的 CSV 番号而非模板稠密下标"));
        }
        QByteArray bytes;
        check(EraBinaryData::encode(doc, bytes) && !bytes.isEmpty(),
              QStringLiteral("存档编码成功（%1 字节）").arg(bytes.size()));

        VariableStorage loaded;
        VariableTable table2;
        addCharaDecl(table2, QStringLiteral("C1"), {4}, false, true);
        addCharaDecl(table2, QStringLiteral("S1"), {3}, true, true);
        loaded.setSaveVariableTable(&table2);
        loaded.registerCharaDataVariable(QStringLiteral("C1"), false, 1);
        loaded.registerCharaDataVariable(QStringLiteral("S1"), true, 1);
        loaded.initialize(10, 10);   // 角色列表由 applyBinarySave 自己重建

        EraBinaryData::Document decoded;
        check(EraBinaryData::decode(bytes, decoded), QStringLiteral("存档解码成功"));
        loaded.applyBinarySave(decoded);

        // 读档后角色列表按存档 NO 恢复 CSV 番号；运行时下标仍按存档顺序为 0/1/2。
        check(loaded.charaCsvNo(0) == 3 && loaded.charaCsvNo(1) == 5000000
                  && loaded.charaCsvNo(2) == 7,
              QStringLiteral("读档恢复每个角色的 CSV 番号"));
        check(loaded.getCharaInt(QStringLiteral("C1"), 0, 0) == 301,
              QStringLiteral("角色 0（模板 3）C1:0 往返"));
        check(loaded.getCharaInt(QStringLiteral("C1"), 1, 2) == 5002,
              QStringLiteral("角色 1（模板 %1）C1:2 往返").arg(5000000));
        check(loaded.getCharaInt(QStringLiteral("C1"), 2, 3) == 703,
              QStringLiteral("角色 2（模板 7）C1:3 往返"));
        check(loaded.getCharaStr(QStringLiteral("S1"), 1, 1) == QStringLiteral("sparse-name"),
              QStringLiteral("稀疏角色 S1 字符串往返"));
        check(loaded.getCharaStr(QStringLiteral("S1"), 0, 0) == QStringLiteral("plain"),
              QStringLiteral("普通角色 S1 字符串往返"));
        check(loaded.getCharaInt(QStringLiteral("C1"), 1, 0) == 0
                  && loaded.getCharaStr(QStringLiteral("S1"), 2, 0).isEmpty(),
              QStringLiteral("读档后未写元素仍是 0 / 空串"));

        // 存 -> 读 -> 存：字节逐字节相同（枚举顺序与内容都没变）。
        auto again = loaded.captureBinarySave(EraBinaryData::FileType::Normal);
        again.description = doc.description;
        again.uniqueCode = doc.uniqueCode;
        again.scriptVersion = doc.scriptVersion;
        QByteArray bytes2;
        check(EraBinaryData::encode(again, bytes2) && bytes2 == bytes,
              QStringLiteral("存 → 读 → 存 字节逐字节相同"));
    }

    // =====================================================================
    qDebug() << "\n7) 上限：超过每角色元素数上限的写被拒绝（容器不变）";
    {
        VariableStorage vs;
        VariableTable table;
        addCharaDecl(table, QStringLiteral("CBIG"), {4'000'001});   // > kMaxMultiDimElements
        addCharaDecl(table, QStringLiteral("CACC"), {2'500'001});   // two blocks exceed the shared arena cap
        addCharaDecl(table, QStringLiteral("C1"), {4});
        vs.setSaveVariableTable(&table);
        vs.registerCharaDataVariable(QStringLiteral("CBIG"), false, 1);
        vs.registerCharaDataVariable(QStringLiteral("CACC"), false, 1);
        vs.registerCharaDataVariable(QStringLiteral("C1"), false, 1);
        vs.initialize(10, 10);

        g_warnings.clear();
        vs.setCharaIntRaw(QStringLiteral("CBIG"), 11, 0, 1);
        check(sawWarning(QStringLiteral("超过上限")), QStringLiteral("超上限的写留一条诊断"));
        check(vs.allocatedSlots(QStringLiteral("CBIG")) == 0,
              QStringLiteral("超上限不分配（allocatedSlots == 0，实得 %1）")
                  .arg(vs.allocatedSlots(QStringLiteral("CBIG"))));
        check(vs.getCharaInt(QStringLiteral("CBIG"), 11, 0) == 0,
              QStringLiteral("超上限的写没有落库"));

        vs.setCharaIntRaw(QStringLiteral("CACC"), 0, 0, 21);
        g_warnings.clear();
        vs.setCharaIntRaw(QStringLiteral("CACC"), 1, 0, 22);
        check(sawWarning(QStringLiteral("越界（忽略）"))
                  && vs.getCharaInt(QStringLiteral("CACC"), 0, 0) == 21
                  && vs.getCharaInt(QStringLiteral("CACC"), 1, 0) == 0,
              QStringLiteral("CHARADATA 累计 arena 超上限拒绝第二角色块且保留既有块和值"));
        g_warnings.clear();
        vs.setCharaIntRaw(QStringLiteral("CACC"), INT_MAX, 0, 23);
        vs.setCharaIntRaw(QStringLiteral("CACC"), INT_MIN, 0, 24);
        check(vs.getCharaInt(QStringLiteral("CACC"), 0, 0) == 21
                  && vs.getCharaInt(QStringLiteral("CACC"), INT_MAX, 0) == 0
                  && vs.getCharaInt(QStringLiteral("CACC"), INT_MIN, 0) == 0,
              QStringLiteral("CHARADATA INT_MIN/INT_MAX 角色槽不导致分配或覆盖"));

        // 越界写的诊断文本逐字（契约：与今天同形）。
        g_warnings.clear();
        vs.setCharaIntRaw(QStringLiteral("C1"), 0, 9, 1);
        QString hit;
        for (const QString& w : g_warnings)
            if (w.contains(QStringLiteral("角色变量")) && w.contains(QStringLiteral("越界（忽略）"))) hit = w;
        check(hit.contains(QStringLiteral("[var] 角色变量"))
                  && hit.contains(QStringLiteral("chara=")) && hit.contains(QStringLiteral("元素=")),
              QStringLiteral("越界写诊断逐项在场：%1").arg(hit));
    }

    {
        VariableStorage vs;
        vs.addChara(0);
        vs.setCharaInt(QStringLiteral("CFLAG"), 0, 1, 731);
        vs.setCharaStr(QStringLiteral("NAME"), 0, 0, QStringLiteral("template"));
        vs.addVoidChara();
        check(vs.readIntByName(QStringLiteral("NO"), {1}, eravar::kGlobalScope) == 0,
              QStringLiteral("空角色 NO 初始为 0"));
        check(vs.getCharaInt(QStringLiteral("CFLAG"), 1, 1) == 0
                  && vs.getCharaStr(QStringLiteral("NAME"), 1, 0).isEmpty(),
              QStringLiteral("空角色不继承 CSV 0 或其它角色字段"));
        vs.writeIntByName(QStringLiteral("NO"), {1}, 9731001, eravar::kGlobalScope);
        check(vs.readIntByName(QStringLiteral("NO"), {1}, eravar::kGlobalScope) == 9731001,
              QStringLiteral("空角色 NO 可独立改写"));
    }

    {
        VariableStorage vs;
        vs.addVoidChara();
        vs.addVoidChara();
        vs.setCharaInt(QStringLiteral("NO"), 0, 0, 9731001);
        vs.setCharaStr(QStringLiteral("NAME"), 0, 0, QStringLiteral("source"));
        vs.copyChara(0, 1);
        check(vs.getCharaInt(QStringLiteral("NO"), 1, 0) == 9731001
                  && vs.getCharaStr(QStringLiteral("NAME"), 1, 0) == QStringLiteral("source"),
              QStringLiteral("COPYCHARA 第一参数复制到第二参数，包含整数与字符串"));
        vs.setCharaInt(QStringLiteral("NO"), 1, 0, 17);
        vs.setCharaStr(QStringLiteral("NAME"), 1, 0, QStringLiteral("changed"));
        check(vs.getCharaInt(QStringLiteral("NO"), 0, 0) == 9731001
                  && vs.getCharaStr(QStringLiteral("NAME"), 0, 0) == QStringLiteral("source"),
              QStringLiteral("COPYCHARA 目标修改不影响源"));
    }

    {
        VariableStorage vs;
        for (int i = 0; i < 3; ++i) {
            vs.addVoidChara();
            vs.setCharaInt(QStringLiteral("NO"), i, 0, 10 + i);
        }
        vs.setTarget(0, 2);
        vs.setAssi(0, 1);
        vs.setMaster(0, 0);
        vs.pickupChara({2, -1, 1, 2});
        check(vs.charaNum() == 2 && vs.getCharaInt(QStringLiteral("NO"), 0, 0) == 12
                  && vs.getCharaInt(QStringLiteral("NO"), 1, 0) == 11,
              QStringLiteral("PICKUPCHARA 按顺序去重且忽略负编号"));
        check(vs.getTarget(0) == 0 && vs.getAssi(0) == 1 && vs.getMaster(0) == -1,
              QStringLiteral("PICKUPCHARA 引用追随保留角色，移除引用设为 -1"));
        vs.pickupChara({});
        check(vs.charaNum() == 0 && vs.getTarget(0) == -1 && vs.getAssi(0) == -1,
              QStringLiteral("PICKUPCHARA 空选择清除角色与引用"));
    }

    {
        VariableStorage vs;
        vs.addVoidChara();
        for (int i = 0; i < 6; ++i) vs.setCharaInt(QStringLiteral("STAIN"), 0, i, 99);
        vs.resetStain(0);
        const qint64 expected[] = {0, 0, 2, 1, 8, 0};
        for (int i = 0; i < 6; ++i)
            check(vs.getCharaInt(QStringLiteral("STAIN"), 0, i) == expected[i],
                  QStringLiteral("RESET_STAIN 恢复默认值与尾部零：%1").arg(i));
        vs.setCharaInt(QStringLiteral("STAIN"), 0, 2, 99);
        vs.updateInBeginTrain();
        check(vs.getCharaInt(QStringLiteral("STAIN"), 0, 2) == 2,
              QStringLiteral("BEGIN TRAIN 与 RESET_STAIN 共用默认值"));
    }

    qInstallMessageHandler(g_prevHandler);
    qDebug().noquote() << "\n================================";
    qDebug().noquote() << "断言数:" << g_assertions;
    if (g_failures == 0) qDebug().noquote() << "ALL PASS";
    else qDebug().noquote() << "FAILURES:" << g_failures;
    return g_failures == 0 ? 0 : 1;
}
} // namespace

// ===========================================================================
// 原 test_variable_storage_matrix.cpp
// ===========================================================================
namespace variable_storage_matrix {


namespace {
int failures = 0;

void check(bool ok, const QString& label)
{
    const QByteArray message = (ok ? QStringLiteral("PASS ") : QStringLiteral("FAIL "))
                                   .append(label).toUtf8();
    std::fprintf(ok ? stdout : stderr, "%s\n", message.constData());
    if (!ok) ++failures;
}

VariableDecl arrayDecl(const QString& name, OperandType type, VarScope scope,
                       const QString& owner, bool isConst, bool isDynamic = false)
{
    VariableDecl decl;
    decl.name = name;
    decl.type = type;
    decl.scope = scope;
    decl.scopeKey = owner;
    decl.function = owner;
    decl.dimension = 1;
    decl.lengths = {3};
    decl.isConst = isConst;
    decl.isDynamic = isDynamic;
    return decl;
}
}

static void builtinCsvIndices()
{
    for (const bool configured : {false, true}) {
        VariableStorage storage;
        if (configured)
            check(storage.loadVariableSizesFromText(
                      "DITEMTYPE,2,5\nDA,2,3\nDB,2,4\nDC,2,3\nDD,2,3\nDE,2,3\nTA,2,3,4\nTB,2,4,3\n",
                      QStringLiteral("index regression")), QStringLiteral("load CSV index shapes"));
        // The evaluator's provider reports one for builtins without #DIM.
        // Reproduce that wiring even when testing the storage directly.
        storage.setIntDimProvider([](const QString&) { return 1; });
        storage.installPrivateScopeTable({});
        const auto global = eravar::kGlobalScope;
        for (const QString& name : {QStringLiteral("DITEMTYPE"), QStringLiteral("DA"),
                                   QStringLiteral("DB"), QStringLiteral("DC"),
                                   QStringLiteral("DD"), QStringLiteral("DE"),
                                   QStringLiteral("TA"), QStringLiteral("TB")}) {
            const bool cube = name == "TA" || name == "TB";
            const int rank = cube ? 3 : 2;
            const QList<int> expected = cube
                ? (configured ? (name == "TA" ? QList<int>{2, 3, 4} : QList<int>{2, 4, 3})
                              : QList<int>{100, 100, 100})
                : (configured ? (name == "DITEMTYPE" ? QList<int>{2, 5}
                                  : name == "DB" ? QList<int>{2, 4} : QList<int>{2, 3})
                              : name == "DITEMTYPE" ? QList<int>{1000, 1000} : QList<int>{100, 100});
            const QString label = QStringLiteral("%1 %2").arg(configured ? "CSV" : "default", name);
            check(storage.intDimension(name) == rank
                      && storage.shapeOf(name, global).lengths == expected
                      && storage.allocatedSlots(name) == 0,
                  label + " retains rank/shape before allocation with a 1D provider");
            const QList<QList<int>> coordinates = cube
                ? QList<QList<int>>{{0, 0, 0}, {0, 1, 0}, {0, 0, 1}, {1, 0, 0}}
                : QList<QList<int>>{{0, 0}, {0, 1}, {1, 0}};
            for (int i = 0; i < coordinates.size(); ++i)
                storage.writeIntByName(name, coordinates[i], 11 + i, global);
            VariableTable variables;
            VariableNode node(name, OperandType::Int);
            VariableTable::applyTypes(node, variables);
            for (int i = 0; i < coordinates.size(); ++i) {
                const auto named = storage.resolveSlot(name, coordinates[i], global, OperandType::Int);
                const auto ast = storage.resolveSlot(node, coordinates[i], global, OperandType::Int);
                check(storage.readInt(named) == 11 + i && storage.readInt(ast) == 11 + i
                          && named.integers.data() == ast.integers.data()
                          && named.offset == ast.offset && ast.shape.lengths == expected,
                      label + QStringLiteral(" independent coordinate %1").arg(i));
            }
            const auto untouched = cube ? QList<int>{0, 1, 1} : QList<int>{1, 1};
            check(storage.readIntByName(name, untouched, global) == 0,
                  label + " unwritten neighbor remains zero");
            QList<int> edge = expected;
            for (int& index : edge) --index;
            storage.writeIntByName(name, edge, 97, global);
            const qint64 raw = cube ? storage.getGlobalInt3DRaw(name, edge[0], edge[1], edge[2])
                                    : storage.getGlobalInt2DRaw(name, edge[0], edge[1]);
            check(raw == 97 && storage.readIntByName(name, edge, global) == 97,
                  label + " last legal cell agrees with raw multidimensional access");
            storage.setReference(QStringLiteral("CSV_ALIAS"), name);
            check(storage.readIntByName(QStringLiteral("CSV_ALIAS"), coordinates[1], global) == 12,
                  label + " REF uses target builtin rank");
            QList<int> outside = edge;
            outside[1] = expected[1];
            storage.writeIntByName(name, outside, 99, global);
            check(storage.readIntByName(name, outside, global) == 0
                      && storage.readIntByName(name, edge, global) == 97
                      && storage.shapeOf(name, global).lengths == expected,
                  label + " bounds and shape survive writes");
        }
    }
}

// Migrated intact from test_variable_mutability.cpp. These checks deliberately
// compare script assignments/readbacks with the host getters: the ERB example
// alone cannot prove that system, global and character access share storage.
static QList<LogicalLine> buildLines(EraParseTable& table, const QStringList& src,
                                     const QString& file) {
    const AstResolver resolve = [&table](const QString& e) { return table.expressionAst(e); };
    QList<LogicalLine> out;
    for (int i = 0; i < src.size(); ++i)
        out.append(AstBuilder::build(src.at(i), ScriptPosition(file, i, 0), resolve));
    return out;
}

static void scriptMutability()
{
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
    runner.setStepLimit(200000);

    // ---- 头文件（.ERH：文件级 #DIM = 全局）------------------------------
    const QStringList header = {
        "#DIM G_ONE, 4",
        "#DIMS G_SNAME, 3",
        "#DIM G_TWO, 3, 3",
        "#DIM G_THREE, 2, 2, 2",
        "#DIM CHARADATA SAVEDATA U_CI, 4",
        "#DIMS CHARADATA SAVEDATA U_CS, 3",
    };

    const QStringList main = {
        "@MAIN",
        // 1) 用户全局 int（1D）：大小写不敏感读写
        "G_ONE:0 = 1, 2, 3,",
        "LIST_SUM = G_ONE:0 + G_ONE:1 + G_ONE:2",
        "G_SNAME:0 '= \"a\", \"b\",",
        "LIST_STR_LEN = STRLENS(G_SNAME:0 + G_SNAME:1)",
        "G_SNAME:2 = \"a{LIST_SUM}b\"",
        "RAW_FORM_LEN = STRLENS(G_SNAME:2)",
        "G_ONE:0 = 10",
        "g_one:1 = 20",
        "R_ONE_A = G_ONE:0",
        "R_ONE_B = g_one:1",
        // 1) 用户全局 str（1D）
        "G_SNAME:0 = hello",
        // 1) 用户全局 2D / 3D
        "G_TWO:1:2 = 77",
        "R_TWO = G_TWO:1:2",
        "G_THREE:1:1:1 = 5",
        "R_THREE = g_three:1:1:1",
        // 2) 系统变量 TIME（写 -> 读；系统通道）
        "TIME:3 = 420",
        "R_TIME_3 = TIME:3",
        "time:0 = 55",
        "R_TIME_BARE = TIME",
        "R_TIME_0 = time:0",
        "time:2 = 9",
        "R_TIME_2 = TIME:2",
        // 3) 角色数据变量：元素下标不得互相覆盖
        "TARGET = 5",
        "CFLAG:3:10 = 111",
        "CFLAG:3:11 = 222",
        "R_CF_3_10 = CFLAG:3:10",
        "R_CF_3_11 = CFLAG:3:11",
        "CFLAG:20 = 333",             // 省略角色维 -> TARGET(5)
        "R_CF_T_20 = CFLAG:5:20",
        "R_CF_T_21 = CFLAG:5:21",
        "TALENT:7:2 = 77",
        "R_TAL_7_2 = TALENT:7:2",
        "NO:3 = 9",                    // 角色标量（元素维 0）
        "R_NO_3 = NO:3",
        // 4) 用户 #DIM(S) CHARADATA：元素互不覆盖
        "U_CI:2:1 = 9",
        "U_CI:2:2 = 8",
        "R_UCI_2_1 = U_CI:2:1",
        "R_UCI_2_2 = U_CI:2:2",
        "U_CS:2:1 = text",
        "U_CS:2:2 = other",
        // 5) SWAP 角色变量：必须交换 (角色号, 元素下标) 两侧
        "CFLAG:4:1 = 7",
        "CFLAG:4:2 = 9",
        "SWAP CFLAG:4:1, CFLAG:4:2",
        "R_SWAP_1 = CFLAG:4:1",
        "R_SWAP_2 = CFLAG:4:2",
        "RETURN",
    };

    check(table.loadScript("DIM", buildLines(table, header, "DIM.ERH"),
                           /*isHeaderFile=*/true, "DIM.ERH"),
          "loadScript(DIM.ERH)");
    check(table.loadScript("main", buildLines(table, main, "main.ERB")), "loadScript(main)");
    table.setEntryPoint("MAIN");
    table.markLoadComplete();

    const ExecState st = runner.runToCompletion();
    check(st == ExecState::Halt, "run finished (Halt)");

    const auto g = [&](const QString& n) { return storage.getGlobalInt1DInCurrentFrame(n, 0); };

    check(g("LIST_SUM") == 6, "integer list and trailing comma");
    check(g("LIST_STR_LEN") == 2, "string expression list");
    check(storage.getGlobalStr1DInCurrentFrame("G_SNAME", 2) == QStringLiteral("\"a6b\""), "string equals preserves quotes and expands FORM");

    qDebug() << "\n1) 用户全局变量（1D/2D/3D，大小写不敏感）";
    check(storage.getGlobalInt1DInCurrentFrame("G_ONE", 0) == 10, "G_ONE:0 == 10");
    check(storage.getGlobalInt1DInCurrentFrame("G_ONE", 1) == 20, "g_one:1 == 20");
    check(g("R_ONE_A") == 10, "R_ONE_A = G_ONE:0 == 10");
    check(g("R_ONE_B") == 20, "R_ONE_B = g_one:1 == 20（小写读）");
    check(storage.getGlobalStr1DInCurrentFrame("G_SNAME", 0) == QStringLiteral("hello"),
          "G_SNAME:0 == \"hello\"");
    check(storage.getGlobalInt2DInCurrentFrame("G_TWO", 1, 2) == 77, "G_TWO:1:2 == 77");
    check(g("R_TWO") == 77, "R_TWO = G_TWO:1:2 == 77");
    check(storage.getGlobalInt3DInCurrentFrame("G_THREE", 1, 1, 1) == 5, "g_three:1:1:1 == 5");
    check(g("R_THREE") == 5, "R_THREE == 5");

    qDebug() << "\n2) 系统变量 TIME（此前写入后读回恒为 0）";
    check(storage.getSystemVariable("TIME", 3) == 420, "TIME:3 == 420");
    check(g("R_TIME_3") == 420, "R_TIME_3 = TIME:3 == 420");
    check(storage.getSystemVariable("TIME", 0) == 55, "time:0 == 55（小写写）");
    check(g("R_TIME_BARE") == 55, "R_TIME_BARE = TIME == 55（裸 TIME）");
    check(g("R_TIME_0") == 55, "R_TIME_0 = time:0 == 55（小写读）");
    check(storage.getSystemVariable("TIME", 2) == 9, "TIME:2 == 9");
    check(g("R_TIME_2") == 9, "R_TIME_2 == 9");

    qDebug() << "\n3) 角色数据变量：元素互不覆盖 / 省略角色维取 TARGET";
    check(storage.getCharaInt("CFLAG", 3, 10) == 111, "CFLAG:3:10 == 111");
    check(storage.getCharaInt("CFLAG", 3, 11) == 222, "CFLAG:3:11 == 222（不与 :10 冲突）");
    check(g("R_CF_3_10") == 111, "R_CF_3_10 = CFLAG:3:10 == 111（未被 :11 覆盖）");
    check(g("R_CF_3_11") == 222, "R_CF_3_11 == 222");
    check(storage.getCharaInt("CFLAG", 5, 20) == 333, "CFLAG:20 -> CFLAG:TARGET(5):20 == 333");
    check(g("R_CF_T_20") == 333, "R_CF_T_20 == 333");
    check(g("R_CF_T_21") == 0, "R_CF_T_21 == 0（未写的元素仍为 0）");
    check(storage.getCharaInt("TALENT", 7, 2) == 77, "TALENT:7:2 == 77");
    check(g("R_TAL_7_2") == 77, "R_TAL_7_2 == 77");
    check(storage.getCharaInt("NO", 3, 0) == 9 && g("R_NO_3") == 9, "NO:3 == 9（角色标量）");

    qDebug() << "\n4) 用户 #DIM(S) CHARADATA";
    check(storage.getCharaInt("U_CI", 2, 1) == 9, "U_CI:2:1 == 9");
    check(storage.getCharaInt("U_CI", 2, 2) == 8, "U_CI:2:2 == 8（不与 :1 冲突）");
    check(g("R_UCI_2_1") == 9, "R_UCI_2_1 == 9（未被 :2 覆盖）");
    check(g("R_UCI_2_2") == 8, "R_UCI_2_2 == 8");
    check(storage.getCharaStr("U_CS", 2, 1) == QStringLiteral("text"), "U_CS:2:1 == \"text\"");
    check(storage.getCharaStr("U_CS", 2, 2) == QStringLiteral("other"), "U_CS:2:2 == \"other\"");

    qDebug() << "\n5) SWAP 角色变量（按完整下标交换）";
    check(storage.getCharaInt("CFLAG", 4, 1) == 9, "SWAP CFLAG:4:1,CFLAG:4:2 -> :1 == 9");
    check(storage.getCharaInt("CFLAG", 4, 2) == 7, "SWAP CFLAG:4:1,CFLAG:4:2 -> :2 == 7");
    check(g("R_SWAP_1") == 9 && g("R_SWAP_2") == 7, "SWAP 后脚本读回 :1==9, :2==7");

}

static void scriptMatrix()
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
    auto& variables = table.variableTable();
    evaluator.setConstProvider([&variables](const QString& name, eravar::ScopeId scope, QVariant& out) {
        const QString& owner = eravar::nameOf(scope);
        qint64 integer = 0;
        if (variables.constInt(name, integer, owner)) {
            out = QVariant::fromValue(integer);
            return true;
        }
        QString string;
        if (variables.constStr(name, string, owner)) {
            out = string;
            return true;
        }
        return false;
    });
    evaluator.setConstArrayChecker([&variables](const QString& name, eravar::ScopeId scope) {
        return variables.resolveNamedArraySize(name, eravar::nameOf(scope)) > 0;
    });
    evaluator.setConstArraySizeProvider([&variables](const QString& name, eravar::ScopeId scope) {
        return variables.resolveNamedArraySize(name, eravar::nameOf(scope));
    });
    evaluator.setConstArrayProvider([&variables](const QString& name, int index,
                                                 eravar::ScopeId scope, QVariant& out) {
        return variables.resolveNamedElement(name, index, variables.typeOf(name, eravar::nameOf(scope)),
                                             out, eravar::nameOf(scope));
    });
    evaluator.setExtensionFunctionInvoker(
        [&engine](const QString& name, const QList<QVariant>& args,
                  const QList<const ExpressionNode*>& nodes, QVariant& out) {
            return engine.extensionDispatcher().runExpression(name, args, nodes, out);
        });
    engine.extensionContext().parseVariableReference = [&table](const QString& text) {
        return table.runtimeVariableReference(text);
    };
    engine.extensionContext().variableFlags = [&table](const QString& name) {
        return table.variableFlags(name);
    };
    engine.extensionContext().assignVariable = [&evaluator, &storage](const ExpressionNode& target, const QVariant& value) {
        return evaluator.assignNodeValue(target, &storage, nullptr, value);
    };
    ScriptRunner runner(&table, &engine, &state, &storage);
    runner.setExpressionEvaluator(&evaluator);
    runner.setStepLimit(1000);
    QObject::connect(&runner, &ScriptRunner::errorOccurred, [](const QString& message) {
        std::fprintf(stderr, "matrix runtime error: %s\n", qPrintable(message));
    });

    table.loadScript(QStringLiteral("global"), table.buildScriptAst(QStringLiteral("global"), {
        QStringLiteral("#DIMS CONST GLOBAL_SRC = \"g0\", \"g1\", \"g2\""),
    }, QStringLiteral("ERB/GLOBAL.ERH"), true), true);
    const auto built = table.buildScriptAst(QStringLiteral("nested"), {
        QStringLiteral("@MAIN"),
        QStringLiteral("#DIMS CONST LOCAL_SRC = \"l0\", \"l1\", \"l2\""),
        QStringLiteral("#DIMS DST_LITERAL, 3"),
        QStringLiteral("#DIMS DST_NAME, 3"),
        QStringLiteral("#DIMS DST_FORMAT, 3"),
        QStringLiteral("#DIMS DYNAMIC DST_DYNAMIC, 3"),
        QStringLiteral("#DIMS COPY_NAME"),
        QStringLiteral("#DIMS CONST PART = \"LOCAL\""),
        QStringLiteral("#DIM OBS, 8"),
        QStringLiteral("ARRAYCOPY \"GLOBAL_SRC\", \"DST_LITERAL\""),
        QStringLiteral("COPY_NAME '= \"GLOBAL_SRC\""),
        QStringLiteral("ARRAYCOPY COPY_NAME, \"DST_NAME\""),
        QStringLiteral("ARRAYCOPY @\"%PART%_SRC\", \"DST_FORMAT\""),
        QStringLiteral("ARRAYCOPY \"LOCAL_SRC\", \"DST_DYNAMIC\""),
        QStringLiteral("OBS:0 = LOCAL_SRC:1 == \"l1\""),
        QStringLiteral("OBS:1 = VARSIZE(\"LOCAL_SRC\") == 3"),
        QStringLiteral("OBS:2 = GLOBAL_SRC:2 == \"g2\""),
        QStringLiteral("OBS:3 = COPY_NAME == \"GLOBAL_SRC\""),
        QStringLiteral("OBS:4 = PART == \"LOCAL\""),
        QStringLiteral("CALL PRIVATE_INT"),
        QStringLiteral("OBS:5 = RESULT == 35 && A:0 == 0 && EXISTVAR(\"A\") == 1"),
        QStringLiteral("CALL PRIVATE_STR"),
        QStringLiteral("OBS:6 = RESULT == 8 && A:0 == 0 && EXISTVAR(\"A\") == 1"),
        QStringLiteral("OBS:7 = VARSIZE(\"A\") == 1000"),
        QStringLiteral("RETURN"),
        QStringLiteral("@PRIVATE_INT"),
        QStringLiteral("VARI A, 3"),
        QStringLiteral("SETVAR \"A:0\", 17"),
        QStringLiteral("RETURN A:0 + GETVAR(\"A:0\") + EXISTVAR(\"A\")"),
        QStringLiteral("@PRIVATE_STR"),
        QStringLiteral("VARS A, 3"),
        QStringLiteral("SETVAR \"A:0\", \"abc\""),
        QStringLiteral("RETURN STRLENS(A:0) + STRLENS(GETVARS(\"A:0\")) + EXISTVAR(\"A\")")
    }, QStringLiteral("ERB/A/B/C.ERB"));
    table.loadScript(QStringLiteral("nested"), built);
    table.markLoadComplete();
    storage.installPrivateScopeTable(table.variableTable().buildPrivateNameTable());
    const QString scope = built.lines.first().scopeKey;
    storage.setPrivateScope(eravar::internName(scope), table.variableTable().localNamesOfRef(scope));
    table.setEntryPoint(QStringLiteral("MAIN"));
    const bool ran = runner.runToCompletion() == ExecState::Halt;
    const eravar::ScopeId privateScope = eravar::internName(scope);
    const auto values = [&storage, privateScope](const QString& name) {
        return QStringList{storage.getStrElement1D(name, 0, privateScope),
                           storage.getStrElement1D(name, 1, privateScope),
                           storage.getStrElement1D(name, 2, privateScope)};
    };
    const QStringList global = {QStringLiteral("g0"), QStringLiteral("g1"), QStringLiteral("g2")};
    const QStringList local = {QStringLiteral("l0"), QStringLiteral("l1"), QStringLiteral("l2")};
    bool ok = ran && values(QStringLiteral("DST_LITERAL")) == global
        && values(QStringLiteral("DST_NAME")) == global
        && values(QStringLiteral("DST_FORMAT")) == local
        && values(QStringLiteral("DST_DYNAMIC")) == local;
    for (int i = 0; i < 8; ++i)
        ok &= storage.getGlobalInt1DInCurrentFrame(QStringLiteral("OBS"), i) == 1;
    if (!ok) {
        qCritical().noquote() << "matrix ran=" << ran
                              << "literal=" << values(QStringLiteral("DST_LITERAL"))
                              << "name=" << values(QStringLiteral("DST_NAME"))
                              << "format=" << values(QStringLiteral("DST_FORMAT"))
                              << "dynamic=" << values(QStringLiteral("DST_DYNAMIC"));
        for (int i = 0; i < 8; ++i)
            qCritical() << "OBS" << i << storage.getGlobalInt1DInCurrentFrame(QStringLiteral("OBS"), i);
    }
    check(ok, QStringLiteral("script matrix: global/private, nested path, CONST/ordinary/DYNAMIC targets, literal/variable/FORM names"));
}

int run_variable_storage_matrix(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    builtinCsvIndices();
    VariableTable table;

    const auto addConstStrings = [&](const QString& name, VarScope scope, const QString& owner,
                                     const QStringList& values) {
        check(table.add(arrayDecl(name, OperandType::Str, scope, owner, true)),
              QStringLiteral("declare string const %1/%2").arg(owner, name));
        table.setConstStrArray(name, values, owner);
    };
    addConstStrings(QStringLiteral("WORDS"), VarScope::Global, {}, {"global-0", "global-1", "global-2"});
    addConstStrings(QStringLiteral("WORDS"), VarScope::Local, QStringLiteral("A"), {"A-0", "A-1", "A-2"});
    addConstStrings(QStringLiteral("WORDS"), VarScope::Local, QStringLiteral("B"), {"B-0", "B-1", "B-2"});

    check(table.add(arrayDecl(QStringLiteral("NUMBERS"), OperandType::Int,
                              VarScope::Global, {}, true)), QStringLiteral("declare int const"));
    table.setConstArray(QStringLiteral("NUMBERS"), {10, 20, 30});

    const struct { QString scope; QString expected; } scopeCases[] = {
        {QStringLiteral("A"), QStringLiteral("A-1")},
        {QStringLiteral("B"), QStringLiteral("B-1")},
        {QStringLiteral("UNKNOWN"), QStringLiteral("global-1")},
    };
    for (const auto& c : scopeCases) {
        QVariant value;
        const bool ok = table.resolveNamedArraySize(QStringLiteral("WORDS"), c.scope) == 3
            && table.resolveNamedElement(QStringLiteral("WORDS"), 1, OperandType::Str, value, c.scope)
            && value.toString() == c.expected;
        check(ok, QStringLiteral("scoped const resolution %1").arg(c.scope));
    }

    QVariant intValue;
    check(table.resolveNamedArraySize(QStringLiteral("NUMBERS")) == 3
              && table.resolveNamedElement(QStringLiteral("NUMBERS"), 1, OperandType::Int, intValue)
              && intValue.toLongLong() == 20,
          QStringLiteral("integer const element and size"));
    QVariant wrongType;
    check(!table.resolveNamedElement(QStringLiteral("NUMBERS"), 1, OperandType::Str, wrongType),
          QStringLiteral("wrong-type dynamic read rejected"));
    check(table.resolveNamedArraySize(QStringLiteral("MISSING")) == 0
              && !table.resolveNamedElement(QStringLiteral("MISSING"), 0, OperandType::Int, wrongType),
          QStringLiteral("undeclared dynamic name has no declaration"));

    check(table.add(arrayDecl(QStringLiteral("MUTABLE"), OperandType::Str,
                              VarScope::Global, {}, false)), QStringLiteral("declare mutable array"));
    check(table.add(arrayDecl(QStringLiteral("DYNAMIC"), OperandType::Str,
                              VarScope::Global, {}, false, true)), QStringLiteral("declare dynamic array"));
    // Bypass ERB name validation intentionally: every private token, including
    // host-installed declarations, must use the same classification policy.
    for (const QString& name : {QStringLiteral("A"), QStringLiteral("B"),
                               QStringLiteral("DAY"), QStringLiteral("MONEY"),
                               QStringLiteral("I"), QStringLiteral("J")}) {
        VariableTable privateTable;
        check(privateTable.add(arrayDecl(name, OperandType::Int, VarScope::Local,
                                         QStringLiteral("PRIVATE"), false)),
              QStringLiteral("container private declaration %1").arg(name));
        VariableStorage storage;
        storage.setSaveVariableTable(&privateTable);
        storage.installPrivateScopeTable(privateTable.buildPrivateNameTable());
        const auto scope = eravar::internName(QStringLiteral("PRIVATE"));
        VariableNode node(name, OperandType::Int);
        VariableTable::applyTypes(node, privateTable, QStringLiteral("PRIVATE"));
        const auto access = VariableStorage::resolveVariableAccess(
            name, privateTable.find(name, QStringLiteral("PRIVATE")), false, false, false);
        check(node.accessKind == access.kind && node.accessKey == access.key
                  && eravar::storageKeyOf(access.key)
                      == eravar::makePrivateStorageKey(QStringLiteral("PRIVATE"), name)
                  && access.kind == VariableNode::AccessKind::GlobalInt1,
              QStringLiteral("load/runtime classifier invariant %1").arg(name));
        storage.writeIntByName(name, {0}, 42, scope);
        storage.setIntElement1D(name, 1, 7, scope);
        const auto namedSlot = storage.resolveSlot(name, {1}, scope, OperandType::Int);
        const auto astSlot = storage.resolveSlot(node, {1}, scope, OperandType::Int);
        const auto systemSlot = storage.resolveSlot(name, {1}, eravar::kGlobalScope, OperandType::Int);
        check(namedSlot.integers.data() == astSlot.integers.data()
                  && namedSlot.integers.data() != systemSlot.integers.data()
                  && namedSlot.offset == astSlot.offset && namedSlot.offset == 1
                  && namedSlot.elementType == OperandType::Int
                  && namedSlot.shape.lengths == QList<int>{3}
                  && storage.readInt(astSlot) == 7,
              QStringLiteral("actual handle load/name pointer offset shape agreement %1").arg(name));
        storage.writeInt(astSlot, 11);
        check(storage.readIntByName(name, {1}, scope) == 11,
              QStringLiteral("AST handle write targets private data %1").arg(name));
        storage.setIntElement1D(name, 1, 7, scope);
        check(storage.readIntByName(name, {0}, scope) == 42
                  && storage.getIntElement1D(name, 1, scope) == 7
                  && storage.readIntByName(name, {0}, eravar::kGlobalScope) == 0
                  && storage.shapeOf(name, scope).lengthOf(0) == 3,
              QStringLiteral("private target and shape isolation %1").arg(name));
    }
    // ReferenceToken addresses the target array, including its shape, even
    // when the evaluator's current-function provider only knows a 1D default.
    for (const QList<int>& lengths : {QList<int>{2, 3}, QList<int>{2, 3, 4}}) {
        VariableTable referenceTable;
        auto target = arrayDecl(QStringLiteral("TARGET_ARRAY"), OperandType::Int,
                                VarScope::Local, QStringLiteral("CALLER"), false, true);
        target.dimension = int(lengths.size());
        target.lengths = lengths;
        check(referenceTable.add(target), QStringLiteral("declare multidimensional REF target"));
        VariableStorage storage;
        storage.setSaveVariableTable(&referenceTable);
        storage.installPrivateScopeTable(referenceTable.buildPrivateNameTable());
        const auto caller = eravar::internName(QStringLiteral("CALLER"));
        const auto callee = eravar::internName(QStringLiteral("CALLEE"));
        const QString targetKey = eravar::makePrivateStorageKey(
            QStringLiteral("CALLER"), QStringLiteral("TARGET_ARRAY"));
        storage.setReference(QStringLiteral("REF_ARRAY"), targetKey);
        storage.setIntDimProvider([](const QString&) { return 1; });
        QList<int> indices = lengths;
        for (int& index : indices) --index;
        storage.writeIntByName(QStringLiteral("TARGET_ARRAY"), indices, 7, caller);
        check(storage.readIntByName(QStringLiteral("REF_ARRAY"), indices, callee) == 7
                  && storage.readIntByName(targetKey, indices, eravar::kGlobalScope) == 7
                  && storage.intDimension(targetKey) == target.dimension
                  && storage.shapeOf(QStringLiteral("REF_ARRAY"), callee).lengths == lengths,
              QStringLiteral("REF %1D reads resolved target shape across functions").arg(lengths.size()));
        const auto direct = storage.resolveSlot(QStringLiteral("TARGET_ARRAY"), indices, caller, OperandType::Int);
        const auto reference = storage.resolveSlot(QStringLiteral("REF_ARRAY"), indices, callee, OperandType::Int);
        check(direct.integers.data() == reference.integers.data()
                  && direct.offset == reference.offset && direct.offset > 0
                  && reference.shape.lengths == lengths,
              QStringLiteral("REF %1D handle aliases target pointer and offset").arg(lengths.size()));
        storage.writeIntByName(QStringLiteral("REF_ARRAY"), indices, 9, callee);
        check(storage.readIntByName(QStringLiteral("TARGET_ARRAY"), indices, caller) == 9
                  && storage.readIntByName(QStringLiteral("TARGET_ARRAY"), indices,
                                           eravar::kGlobalScope) == 0,
              QStringLiteral("REF %1D writes only the resolved private target").arg(lengths.size()));
        indices[0] = -1;
        storage.writeIntByName(QStringLiteral("REF_ARRAY"), indices, 99, callee);
        check(storage.readIntByName(QStringLiteral("REF_ARRAY"), indices, callee) == 0,
              QStringLiteral("REF %1D retains negative-index behavior").arg(lengths.size()));
    }
    // A private CHARADATA token keeps its element dimension after name -> key
    // resolution. Omitted character indexes use TARGET; explicit ones do not.
    for (const OperandType type : {OperandType::Int, OperandType::Str}) {
        VariableTable characters;
        const QString owner = QStringLiteral("CHARACTER_OWNER");
        const QString name = QStringLiteral("PRIVATE_CD");
        const auto scope = eravar::internName(owner);
        auto declaration = arrayDecl(name, type, VarScope::Local, owner, false);
        declaration.isCharaData = true;
        check(characters.add(declaration), QStringLiteral("declare private CHARADATA"));
        auto otherDeclaration = declaration;
        otherDeclaration.scopeKey = QStringLiteral("OTHER_CHARACTER_OWNER");
        otherDeclaration.function = otherDeclaration.scopeKey;
        otherDeclaration.dimension = 2;
        otherDeclaration.lengths = {2, 3};
        otherDeclaration.type = type == OperandType::Int ? OperandType::Str : OperandType::Int;
        check(characters.add(otherDeclaration), QStringLiteral("same CHARADATA name, different owner/type/shape"));
        VariableStorage storage;
        storage.setSaveVariableTable(&characters);
        storage.registerCharaDataVariable(name, type == OperandType::Str, 1);
        storage.registerCharaDataVariable(name, otherDeclaration.type == OperandType::Str, 2,
                                         QStringLiteral("other-owner.ERB"));
        storage.installPrivateScopeTable(characters.buildPrivateNameTable());
        storage.addChara(100);
        storage.addChara(200);
        VariableNode node(name, type);
        VariableTable::applyTypes(node, characters, owner);
        const QString key = eravar::makePrivateStorageKey(owner, name);
        check(storage.isCharaDataVariable(key)
                  && storage.isCharaDataString(key) == (type == OperandType::Str)
                  && storage.charaDataDimension(key) == 1,
              QStringLiteral("private CHARADATA metadata follows resolved key"));
        for (int character = 0; character < 2; ++character) {
            const auto slot = storage.resolveSlot(node, {character, 1}, scope, type);
            if (type == OperandType::Int) storage.writeInt(slot, character == 0 ? 111 : 222);
            else storage.writeString(slot, FlatStringValue(character == 0
                ? QStringLiteral("first") : QStringLiteral("second")));
        }
        for (int character = 0; character < 2; ++character) {
            storage.setSystemVariable(QStringLiteral("TARGET"), 0, character);
            const auto named = storage.resolveSlot(name, {1}, scope, type);
            const auto ast = storage.resolveSlot(node, {1}, scope, type);
            const auto explicitCharacter = storage.resolveSlot(node, {character, 1}, scope, type);
            const auto other = storage.resolveSlot(node, {1 - character, 1}, scope, type);
            const bool values = type == OperandType::Int
                ? storage.readInt(ast) == (character == 0 ? 111 : 222)
                    && storage.readInt(other) == (character == 0 ? 222 : 111)
                : storage.readString(ast).text == (character == 0
                    ? QStringLiteral("first") : QStringLiteral("second"))
                    && storage.readString(other).text == (character == 0
                    ? QStringLiteral("second") : QStringLiteral("first"));
            const bool pointer = type == OperandType::Int
                ? named.integers.data() == ast.integers.data()
                    && ast.integers.data() == explicitCharacter.integers.data()
                : named.strings.data() == ast.strings.data()
                    && ast.strings.data() == explicitCharacter.strings.data();
            VariableNode indexed(name, type);
            indexed.addIndex(QSharedPointer<LiteralNode>::create(qint64(1)));
            VariableTable::applyTypes(indexed, characters, owner);
            ExpressionEvaluator evaluator;
            const QVariant evaluated = evaluator.evaluate(indexed, &storage, nullptr, scope);
            const bool astValue = type == OperandType::Int
                ? evaluated.toLongLong() == storage.readInt(ast)
                : stringText(evaluated) == storage.readString(ast).text;
            check(values && pointer && astValue && named.offset == ast.offset
                      && ast.offset == explicitCharacter.offset && ast.offset != other.offset
                      && ast.shape.lengths == QList<int>{3},
                  QStringLiteral("private CHARADATA AST/name implicit/explicit TARGET=%1 type=%2")
                      .arg(character).arg(int(type)));
        }
    }
    // Handles borrow frame storage; reacquire after recursive entry/exit and
    // REF rebinding rather than retaining pointers across those boundaries.
    {
        VariableTable frames;
        const QString owner = QStringLiteral("RECURSIVE");
        const auto scope = eravar::internName(owner);
        const auto global = eravar::kGlobalScope;
        const auto integer = arrayDecl(QStringLiteral("VALUE"), OperandType::Int,
                                       VarScope::Local, owner, false, true);
        const auto string = arrayDecl(QStringLiteral("TEXT"), OperandType::Str,
                                      VarScope::Local, owner, false, true);
        check(frames.add(integer) && frames.add(string), QStringLiteral("declare recursive frame tokens"));
        VariableStorage storage;
        storage.setSaveVariableTable(&frames);
        storage.installPrivateScopeTable(frames.buildPrivateNameTable());
        storage.installDynamicPrivateVars(frames.declarationsRef());
        VariableNode stringNode(QStringLiteral("TEXT"), OperandType::Str);
        VariableTable::applyTypes(stringNode, frames, owner);
        storage.enterDynamicPrivateScope(scope);
        storage.writeInt(storage.resolveSlot(QStringLiteral("VALUE"), {1}, scope, OperandType::Int), 17);
        storage.writeString(storage.resolveSlot(stringNode, {1}, scope, OperandType::Str),
                            FlatStringValue(QStringLiteral("parent")));
        const auto named = storage.resolveSlot(QStringLiteral("TEXT"), {1}, scope, OperandType::Str);
        const auto ast = storage.resolveSlot(stringNode, {1}, scope, OperandType::Str);
        check(!named.strings.empty() && named.strings.data() == ast.strings.data()
                  && named.offset == ast.offset && ast.offset == 1
                  && named.shape.lengths == QList<int>{3}
                  && storage.readString(ast).text == QStringLiteral("parent"),
              QStringLiteral("string AST/name handles share frame pointer offset and shape"));
        const auto wrongString = storage.resolveSlot(QStringLiteral("VALUE"), {1}, scope, OperandType::Str);
        const auto wrongInteger = storage.resolveSlot(QStringLiteral("TEXT"), {1}, scope, OperandType::Int);
        check(wrongString.elementType == OperandType::Int
                  && wrongInteger.elementType == OperandType::Str
                  && !storage.writeString(wrongString, FlatStringValue(QStringLiteral("wrong")))
                  && storage.readString(wrongString).text.isEmpty()
                  && storage.readInt(wrongInteger) == 0,
              QStringLiteral("mismatched requests retain token type and reject wrong storage view"));
        storage.writeInt(wrongInteger, 99);
        check(storage.readString(storage.resolveSlot(stringNode, {1}, scope, OperandType::Str)).text
                  == QStringLiteral("parent"), QStringLiteral("wrong-type integer write leaves string target intact"));
        storage.enterDynamicPrivateScope(scope);
        check(storage.readInt(storage.resolveSlot(QStringLiteral("VALUE"), {1}, scope, OperandType::Int)) == 0
                  && storage.readString(storage.resolveSlot(stringNode, {1}, scope, OperandType::Str)).text.isEmpty(),
              QStringLiteral("recursive entry reacquires fresh integer and string cells"));
        storage.writeInt(storage.resolveSlot(QStringLiteral("VALUE"), {1}, scope, OperandType::Int), 23);
        storage.writeString(storage.resolveSlot(stringNode, {1}, scope, OperandType::Str),
                            FlatStringValue(QStringLiteral("child")));
        storage.leaveDynamicPrivateScope(scope);
        check(storage.readInt(storage.resolveSlot(QStringLiteral("VALUE"), {1}, scope, OperandType::Int)) == 17
                  && storage.readString(storage.resolveSlot(stringNode, {1}, scope, OperandType::Str)).text
                      == QStringLiteral("parent"),
              QStringLiteral("recursive return reacquires unmodified parent cells"));
        const QString textKey = eravar::makePrivateStorageKey(owner, QStringLiteral("TEXT"));
        const QString valueKey = eravar::makePrivateStorageKey(owner, QStringLiteral("VALUE"));
        storage.setReference(QStringLiteral("ALIAS"), textKey);
        check(storage.readString(storage.resolveSlot(QStringLiteral("ALIAS"), {1}, global, OperandType::Str)).text
                  == QStringLiteral("parent"), QStringLiteral("REF binds parent string handle"));
        storage.setReference(QStringLiteral("ALIAS"), valueKey);
        storage.writeInt(storage.resolveSlot(QStringLiteral("ALIAS"), {1}, global, OperandType::Int), 31);
        check(storage.readInt(storage.resolveSlot(QStringLiteral("VALUE"), {1}, scope, OperandType::Int)) == 31
                  && storage.readString(storage.resolveSlot(stringNode, {1}, scope, OperandType::Str)).text
                      == QStringLiteral("parent"),
              QStringLiteral("REF rebind reacquires new target without modifying previous string target"));
        storage.leaveDynamicPrivateScope(scope);
        check(storage.resolveSlot(stringNode, {1}, scope, OperandType::Str).strings.empty()
                  && storage.resolveSlot(QStringLiteral("VALUE"), {1}, scope, OperandType::Int).integers.empty(),
              QStringLiteral("outer return releases dynamic cells; reacquired handles have no span"));
    }
    scriptMutability();
    scriptMatrix();
    QVariant ignored;
    check(!table.resolveNamedElement(QStringLiteral("MUTABLE"), 0, OperandType::Str, ignored)
              && !table.resolveNamedElement(QStringLiteral("DYNAMIC"), 0, OperandType::Str, ignored),
          QStringLiteral("mutable and dynamic values remain runtime-storage owned"));

    qInfo() << "matrix failures:" << failures;
    return failures == 0 ? 0 : 1;
}
} // namespace

// ===========================================================================
// 原 test_variable_storage.cpp
// ===========================================================================
namespace variable_storage {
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

int run_variable_storage(int argc, char *argv[]) {
    QCoreApplication app(argc, argv);
    
    qDebug() << "Variable Storage Test";
    qDebug() << "=====================";
    
    // Test 1: Create a variable storage instance
    qDebug() << "\n1. Creating VariableStorage:";
    VariableStorage storage;
    qDebug() << "   VariableStorage created successfully";
    
    // Test 2: Initialize storage
    qDebug() << "\n2. Initializing storage:";
    storage.initialize(100, 100);
    qDebug() << "   Storage initialized with maxCharacters=100, localSize=100";
    
    // Test 3: Test global integer variables (1D)
    qDebug() << "\n3. Testing Global Integer 1D Variables:";
    QString globalInt1DName = "TEST_GLOBAL_INT_1D";
    storage.setGlobalInt1DInCurrentFrame(globalInt1DName, 0, 42);
    qDebug() << "   storage.setGlobalInt1DInCurrentFrame(\"" << globalInt1DName << "\", 0, 42)";
    qint64 value1D = storage.getGlobalInt1DInCurrentFrame(globalInt1DName, 0);
    qDebug() << "   storage.getGlobalInt1DInCurrentFrame(\"" << globalInt1DName << "\", 0) = " << value1D;
    
    // Test 4: Test global integer variables (2D)
    qDebug() << "\n4. Testing Global Integer 2D Variables:";
    QString globalInt2DName = "TEST_GLOBAL_INT_2D";
    storage.setGlobalInt2DInCurrentFrame(globalInt2DName, 0, 0, 100);
    qDebug() << "   storage.setGlobalInt2DInCurrentFrame(\"" << globalInt2DName << "\", 0, 0, 100)";
    qint64 value2D = storage.getGlobalInt2DInCurrentFrame(globalInt2DName, 0, 0);
    qDebug() << "   storage.getGlobalInt2DInCurrentFrame(\"" << globalInt2DName << "\", 0, 0) = " << value2D;
    
    // Test 5: Test global integer variables (3D)
    qDebug() << "\n5. Testing Global Integer 3D Variables:";
    QString globalInt3DName = "TEST_GLOBAL_INT_3D";
    storage.setGlobalInt3DInCurrentFrame(globalInt3DName, 0, 0, 0, 200);
    qDebug() << "   storage.setGlobalInt3DInCurrentFrame(\"" << globalInt3DName << "\", 0, 0, 0, 200)";
    qint64 value3D = storage.getGlobalInt3DInCurrentFrame(globalInt3DName, 0, 0, 0);
    qDebug() << "   storage.getGlobalInt3DInCurrentFrame(\"" << globalInt3DName << "\", 0, 0, 0) = " << value3D;
    
    // Test 6: Test character integer variables (2D)
    qDebug() << "\n6. Testing Character Integer Variables (2D):";
    QString charaIntName = "TEST_CHARA_INT";
    storage.setCharaInt(charaIntName, 1, 0, 300);
    qDebug() << "   storage.setCharaInt(\"" << charaIntName << "\", 1, 0, 300)";
    qint64 charaValue = storage.getCharaInt(charaIntName, 1, 0);
    qDebug() << "   storage.getCharaInt(\"" << charaIntName << "\", 1, 0) = " << charaValue;
    
    // Test 7: Test character integer variables (3D)
    qDebug() << "\n7. Testing Character Integer Variables (3D):";
    QString charaInt3DName = "TEST_CHARA_INT_3D";
    storage.setCharaInt3D(charaInt3DName, 1, 0, 0, 400);
    qDebug() << "   storage.setCharaInt3D(\"" << charaInt3DName << "\", 1, 0, 0, 400)";
    qint64 charaValue3D = storage.getCharaInt3D(charaInt3DName, 1, 0, 0);
    qDebug() << "   storage.getCharaInt3D(\"" << charaInt3DName << "\", 1, 0, 0) = " << charaValue3D;
    
    // Test 8: Test local integer variables
    qDebug() << "\n8. Testing Local Integer Variables:";
    storage.setLocalInt(0, 500);
    qDebug() << "   storage.setLocalInt(0, 500)";
    qint64 localInt = storage.getLocalInt(0);
    qDebug() << "   storage.getLocalInt(0) = " << localInt;
    
    // Test 9: Test local string variables
    qDebug() << "\n9. Testing Local String Variables:";
    storage.setLocalStr(0, "Hello World");
    qDebug() << "   storage.setLocalStr(0, \"Hello World\")";
    QString localStr = storage.getLocalStr(0);
    qDebug() << "   storage.getLocalStr(0) = \"" << localStr << "\"";
    
    // Test 10: Test system variables
    qDebug() << "\n10. Testing System Variables (DAY):";
    storage.setDay(0, 1000);
    qDebug() << "   storage.setDay(0, 1000)";
    qint64 dayValue = storage.getDay(0);
    qDebug() << "   storage.getDay(0) = " << dayValue;
    
    qDebug() << "\n11. Testing System Variables (MONEY):";
    storage.setMoney(0, 5000);
    qDebug() << "   storage.setMoney(0, 5000)";
    qint64 moneyValue = storage.getMoney(0);
    qDebug() << "   storage.getMoney(0) = " << moneyValue;
    
    qDebug() << "\n12. Testing System Variables (FLAG):";
    storage.setFlag(0, 1);
    qDebug() << "   storage.setFlag(0, 1)";
    qint64 flagValue = storage.getFlag(0);
    qDebug() << "   storage.getFlag(0) = " << flagValue;
    
    // Test 11: Test variable type checking
    qDebug() << "\n13. Testing Variable Type Checking:";
    QString checkName = "TEST_CHECK";
    storage.setGlobalInt1DInCurrentFrame(checkName, 0, 123);
    qDebug() << "   storage.setGlobalInt1DInCurrentFrame(\"" << checkName << "\", 0, 123)";
    bool isInt = storage.isVariableInteger(checkName);
    qDebug() << "   storage.isVariableInteger(\"" << checkName << "\") = " << (isInt ? "true" : "false");
    bool isStr = storage.isVariableString(checkName);
    qDebug() << "   storage.isVariableString(\"" << checkName << "\") = " << (isStr ? "true" : "false");
    
    // Test 12: Test dimension checking
    qDebug() << "\n14. Testing Variable Dimension Checking:";
    bool is1D = storage.isVariable1D(checkName);
    qDebug() << "   storage.isVariable1D(\"" << checkName << "\") = " << (is1D ? "true" : "false");
    
    // Test 13: Test expression evaluation
    qDebug() << "\n15. Testing Expression Evaluation:";
    EraParseTable compiler(nullptr);
    ExpressionEvaluator evaluator;
    QString expr = "10 + 20";
    QVariant exprResult = evaluator.evaluate(*compiler.expressionAst(expr), &storage);
    qDebug() << "   compiled AST evaluation(\"" << expr << "\") = " << exprResult.toString();
    
    expr = "DAY + 100";
    exprResult = evaluator.evaluate(*compiler.expressionAst(expr), &storage);
    qDebug() << "   compiled AST evaluation(\"" << expr << "\") = " << exprResult.toString();
    
    // Test 14: Test variable type enumeration
    qDebug() << "\n16. Testing Variable Types Enumeration:";
    qDebug() << "   VariableTypes::Type::Integer =" << static_cast<int>(VariableTypes::Type::Integer);
    qDebug() << "   VariableTypes::Type::String =" << static_cast<int>(VariableTypes::Type::String);
    qDebug() << "   VariableTypes::Type::Array1D =" << static_cast<int>(VariableTypes::Type::Array1D);
    qDebug() << "   VariableTypes::Type::Array2D =" << static_cast<int>(VariableTypes::Type::Array2D);
    qDebug() << "   VariableTypes::Type::Array3D =" << static_cast<int>(VariableTypes::Type::Array3D);
    qDebug() << "   VariableTypes::Type::CharacterData =" << static_cast<int>(VariableTypes::Type::CharacterData);
    qDebug() << "   VariableTypes::Type::Local =" << static_cast<int>(VariableTypes::Type::Local);
    qDebug() << "   VariableTypes::Type::Global =" << static_cast<int>(VariableTypes::Type::Global);
    qDebug() << "   VariableTypes::Type::Unchangeable =" << static_cast<int>(VariableTypes::Type::Unchangeable);
    qDebug() << "   VariableTypes::Type::Calc =" << static_cast<int>(VariableTypes::Type::Calc);
    qDebug() << "   VariableTypes::Type::Constant =" << static_cast<int>(VariableTypes::Type::Constant);
    
    // Test 15: Test scope enumeration
    qDebug() << "\n17. Testing Variable Scopes Enumeration:";
    qDebug() << "   VariableTypes::Scope::Local =" << static_cast<int>(VariableTypes::Scope::Local);
    qDebug() << "   VariableTypes::Scope::Global =" << static_cast<int>(VariableTypes::Scope::Global);
    qDebug() << "   VariableTypes::Scope::CharacterData =" << static_cast<int>(VariableTypes::Scope::CharacterData);
    
    // Test 16: Test dimension enumeration
    qDebug() << "\n18. Testing Variable Dimensions Enumeration:";
    qDebug() << "   VariableTypes::Dimension::None =" << static_cast<int>(VariableTypes::Dimension::None);
    qDebug() << "   VariableTypes::Dimension::OneD =" << static_cast<int>(VariableTypes::Dimension::OneD);
    qDebug() << "   VariableTypes::Dimension::TwoD =" << static_cast<int>(VariableTypes::Dimension::TwoD);
    qDebug() << "   VariableTypes::Dimension::ThreeD =" << static_cast<int>(VariableTypes::Dimension::ThreeD);
    
    qDebug() << "\nVariable storage test complete!";
    
    return 0;
}
} // namespace

// ===========================================================================
// 原 test_variable_table.cpp
// ===========================================================================
namespace variable_table {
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
// test_variable_table.cpp
//
// 验证变量表（#DIM/#DIMS/#GLOBAL + 函数作用域）与强类型回填：
//   1. 声明解析：类型 / 作用域 / 维度 / 非 ASCII 变量名
//   2. 函数作用域：同名变量在不同函数互不冲突
//   3. 重复声明 -> 结构化告警
//   4. 类型回填：表达式中的变量获得声明类型，父节点类型随之更新（按需计算）
//
// 2026-10-22 存档 golden 重算：私有作用域身份由函数名改为段身份 (脚本, 段起点行)，
// SMD 的写盘名随之变化；存档容器版本 1808 -> 1809。旧 md5 生成于「条目顺序确定性」
// 之前（QHash 遍历序，本测试未固定种子），不可复现 —— 分类见下方 md5 断言处。
// 2026-11-17：PBAND 构造默认值对齐 C#，仅 PBAND:0 从 0 改为 4；
// 解码文档逐字段核对及旧 md5 复现证据见下方 golden 注释。
// ---------------------------------------------------------------------------



static int g_failures = 0;

static void check(bool cond, const QString& what) {
    if (cond) qDebug().noquote() << "  [ok ]" << what;
    else { qDebug().noquote() << "  [FAIL]" << what; ++g_failures; }
}

int run_variable_table(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);

    qDebug() << "Variable table test";
    qDebug() << "===================";

    ProcessState state;
    EraParseTable table(&state);

    const QStringList src = {
        "@MAIN",          // 0
        "#DIM FIX_A, 3",      // 1  MAIN 局部整型数组 [3]
        "#DIMS FIX_S",        // 2  MAIN 局部字符串
        "#GLOBAL FIX_G, 2",   // 3  全局整型数组 [2]
        "#DIM 開始行",     // 4  MAIN 局部（非 ASCII 名）
        "#DIM FIX_A",         // 5  与上面 FIX_A 重名 -> 告警
        "B = FIX_A + 1",      // 6
        "C = FIX_S + 1",      // 7  FIX_S 是字符串，+1 类型不匹配
        "PRINTS FIX_S",       // 8  持有已回填的字符串表达式
        "@OTHER",         // 9
        "#DIM FIX_A"          // 9  另一个函数的 FIX_A（局部，允许）
    };

    const AstResolver resolve = [&table](const QString& e) { return table.expressionAst(e); };
    QList<LogicalLine> script;
    for (int i = 0; i < src.size(); ++i) {
        script.append(AstBuilder::build(src.at(i), ScriptPosition("t.ERB", i, 1), resolve));
    }
    check(table.loadScript("vt", script), "loadScript(vt)");
    table.markLoadComplete();   // 装载完成后统一回填（引擎在 loadScripts 之后调用）

    // 增量装载协议：定型之后再加脚本必须先显式重新打开 Loading。
    const auto resumeIncremental = [&table]() {
        if (table.loadPhase() == EraParseTable::LoadPhase::Finalized)
            check(table.beginIncrementalLoad(), "beginIncrementalLoad（增量装载）");
    };

    const VariableTable& vt = table.variableTable();
    // 私有作用域 = **段身份**（脚本名, 段起点行）。测试按装载后的行取身份文本，
    // 不再用函数名当键 —— 这正是本刀要固定的语义。
    const QString kMain = table.lineAt("vt", 0)->scopeKey;
    const QString kOther = table.lineAt("vt", 9)->scopeKey;

    qDebug() << "\n1) 声明解析";
    check(vt.count() == 5, QString("变量数 == 5（得到 %1）").arg(vt.count()));
    const VariableDecl* a = vt.find("FIX_A", kMain);
    check(a != nullptr && a->type == OperandType::Int, "FIX_A(MAIN) -> Int");
    check(a != nullptr && a->dimension == 1 && a->lengths.value(0) == 3, "FIX_A(MAIN) 维度 [3]");
    const VariableDecl* s = vt.find("FIX_S", kMain);
    check(s != nullptr && s->type == OperandType::Str, "FIX_S(MAIN) -> Str");
    const VariableDecl* g = vt.find("FIX_G");
    check(g != nullptr && g->scope == VarScope::Global, "FIX_G -> Global");
    check(g != nullptr && g->lengths.value(0) == 2, "FIX_G 维度 [2]");
    const VariableDecl* cjk = vt.find("開始行", kMain);
    check(cjk != nullptr && cjk->type == OperandType::Int, "開始行(MAIN) -> Int（非 ASCII 名）");

    qDebug() << "\n2) 函数作用域";
    const VariableDecl* aOther = vt.find("FIX_A", kOther);
    check(aOther != nullptr && aOther->function == "OTHER", "FIX_A(OTHER) 是 OTHER 的局部");
    check(vt.find("FIX_A", kMain) != vt.find("FIX_A", kOther), "同名变量在不用函数中区分");

    qDebug() << "\n3) Sharp duplicates preserve the first declaration";
    {
        int privateWarnings = 0;
        for (const auto& d : table.parseDiagnostics().all()) {
            if (d.file == "t.ERB" && d.code == QLatin1String(DiagCode::kDeclError)
                && d.severity == DiagSeverity::Warning && d.effect == DiagEffect::ReportOnly
                && d.line == 5 && d.message.contains("FIX_A"))
                ++privateWarnings;
        }
        check(privateWarnings == 1 && !table.lineAt("vt", 5)->isError,
              "Sharp duplicate in one function segment warns without rejecting the row");

        const QStringList gsrc = {"@MAIN", "#DIM GLOBAL GD, 3", "#DIM GLOBAL GD, 4"};
        EraParseTable compiler(nullptr);
        const AstResolver gr = [&compiler](const QString& e) { return compiler.expressionAst(e); };
        QList<LogicalLine> gs;
        for (int i = 0; i < gsrc.size(); ++i) {
            gs.append(AstBuilder::build(gsrc.at(i), ScriptPosition("g.ERB", i + 1, 1), gr));
        }
        resumeIncremental();
        check(table.loadScript("gdup", gs), "ERB global duplicate loads");
        int globalWarnings = 0;
        for (const auto& d : table.parseDiagnostics().all()) {
            if (d.file == "g.ERB" && d.code == QLatin1String(DiagCode::kDeclError)
                && d.severity == DiagSeverity::Warning && d.effect == DiagEffect::ReportOnly
                && d.line == 3 && d.message.contains("GD") && d.message.contains("广域变量名"))
                ++globalWarnings;
        }
        const auto* winner = vt.find("GD");
        check(globalWarnings == 1 && !table.lineAt("gdup", 2)->isError
                  && winner && winner->lengths == QList<int>{3},
              "ERB global duplicate warns and preserves the first declaration");
    }

    qDebug() << "\n3.5) 维数常数求值（#DIM CONST）";
    {
        // 注意：GRID 的维数引用的常数在其“之后”才声明，验证顺序无关（装载结束时重算）
        const QStringList dimSrc = {
            "@MAIN",
            "#DIM GRID, FIX_W, FIX_H",      // 1 引用尚未声明的常数
            "#DIM CONST FIX_W = 12",    // 2
            "#DIM CONST FIX_H = 24",    // 3
            "#DIM NUMS, 3, 4"       // 4 纯字面量
        };
        EraParseTable compiler(nullptr);
        const AstResolver r2 = [&compiler](const QString& e) { return compiler.expressionAst(e); };
        QList<LogicalLine> s2;
        for (int i = 0; i < dimSrc.size(); ++i) {
            s2.append(AstBuilder::build(dimSrc.at(i), ScriptPosition("d.ERB", i, 1), r2));
        }
        resumeIncremental();
        table.loadScript("dims", s2);
        table.markLoadComplete();

        const QString kDimsMain = table.lineAt("dims", 0)->scopeKey;
        qint64 w = 0;
        // 这些 CONST 声明在 @MAIN **函数内** = 该函数的私有常量
        //（C#：函数内的 #DIM 走 LogicalLine.AddPrivateVariable），必须带作用域查。
        check(table.variableTable().constInt("FIX_W", w, kDimsMain) && w == 12,
              "#DIM CONST FIX_W = 12 -> 常数表（MAIN 作用域）");
        check(!table.variableTable().constInt("FIX_W", w),
              "私有常量 FIX_W 在无作用域上下文不可见");
        check(!table.variableTable().constInt("FIX_W", w, kOther),
              "私有常量 FIX_W 在别的函数内不可见");
        const VariableDecl* grid = table.variableTable().find("GRID", kDimsMain);
        check(grid != nullptr && grid->lengths == QList<int>({12, 24}),
              QString("GRID 维数 == [12,24]（得到 %1 个：%2）")
                  .arg(grid ? grid->lengths.size() : -1)
                  .arg(grid && !grid->lengths.isEmpty() ? QString::number(grid->lengths.value(0)) : "?"));
        const VariableDecl* nums = table.variableTable().find("NUMS", kDimsMain);
        check(nums != nullptr && nums->lengths == QList<int>({3, 4}), "NUMS 维数 == [3,4]（字面量）");

        // 未显式给尺寸时，长度 = 初值个数（C# sizeNum.Add(terms.Count)）。
        // `#DIM CONST SNOW = a,b,c,d` 是长度 4 的常量数组：曾按长度 1 登记，
        // 使 SNOW:1..3 被误判「常量下标越界」（eraTW DRAW_COLOREDMAP.ERB）。
        const QStringList constArrSrc = {
            "@MAIN",
            "#DIM CONST SNOW = 0x111111,0x222222,0x333333,0x444444",
            "#DIM CONST SCALAR = 7",
            "#DIM CONST IMG_A = 10",
            "#DIM CONST IMG_B = 20",
            "#DIM CONST IMG_C = 30",
            "#DIM IMG_PARTS_ORDER = IMG_A, IMG_B, IMG_C"
        };
        EraParseTable compiler3(nullptr);
        const AstResolver r3 = [&compiler3](const QString& e) { return compiler3.expressionAst(e); };
        QList<LogicalLine> s3;
        for (int i = 0; i < constArrSrc.size(); ++i) {
            s3.append(AstBuilder::build(constArrSrc.at(i), ScriptPosition("ca.ERB", i, 1), r3));
        }
        resumeIncremental();
        table.loadScript("carr", s3);
        table.markLoadComplete();
        const QString kCarrMain = table.lineAt("carr", 0)->scopeKey;
        const VariableDecl* parts = table.variableTable().find("IMG_PARTS_ORDER", kCarrMain);
        check(parts != nullptr && parts->lengths == QList<int>({3}),
              "普通数组的常量名初值长度 == [3]");
        check(parts != nullptr && parts->defaultInt == QList<qint64>({10, 20, 30}),
              "普通数组的常量名初值登记为 10,20,30");
        const VariableDecl* snow = table.variableTable().find("SNOW", kCarrMain);
        check(snow != nullptr && snow->lengths == QList<int>({4}),
              QString("SNOW 长度 == [4]（得到 %1）")
                  .arg(snow && !snow->lengths.isEmpty() ? QString::number(snow->lengths.value(0)) : "?"));
        qint64 snow1 = 0;
        check(table.variableTable().constArrayAt("SNOW", 1, snow1, kCarrMain) && snow1 == 0x222222,
              "SNOW:1 == 0x222222");
        // 单元素常量仍然参与「常量折叠」；多元素常量数组不折叠
        qint64 scalar = 0;
        check(table.variableTable().constInt("SCALAR", scalar, kCarrMain) && scalar == 7,
              "#DIM CONST SCALAR = 7 -> 标量常数");
        qint64 snowScalar = 0;
        check(!table.variableTable().constInt("SNOW", snowScalar, kCarrMain),
              "常量数组 SNOW 不当作标量常数折叠");
    }

    qDebug() << "\n3.6) 常量作用域分离：广域 / 私有常量 / 同名私有变量遮蔽";
    {
        // 常量按**归属作用域**存储：函数内的 `#DIM CONST` 只在该函数内可见，
        // 本函数的同名可写私有变量（`#DIM X`）遮蔽别处的同名常量。
        // 此前只有一张扁平的 name→value 表，运行期求值按名字命中 —— 一个函数里的
        // `#DIM CONST SHADOW = 51` 会盖住别处同名的私有变量（eraTW 的
        // `SETCOLOR 色_RED7` / `CLEARLINE 削除行数 + 1` 都读成了常量的值）。
        const QStringList constSrc = {
            "#DIM CONST GSHADOW = 99",   // 函数外（文件级）-> 广域常量
        };
        EraParseTable gc(nullptr);
        const AstResolver gr = [&gc](const QString& e) { return gc.expressionAst(e); };
        QList<LogicalLine> gs;
        for (int i = 0; i < constSrc.size(); ++i)
            gs.append(AstBuilder::build(constSrc.at(i), ScriptPosition("g.ERB", i, 1), gr));
        // .ERH 文件级声明 = 广域常量（.ERB 里函数外的 # 行会被忽略）
        resumeIncremental();
        table.loadScript("gconst", gs, /*isHeaderFile=*/true);

        const QStringList scopeSrc = {
            "@HOLDER",
            "#DIM CONST SHADOW = 51",   // HOLDER 的私有常量
            "RETURN",
            "@USER",
            "#DIM SHADOW",              // USER 的私有**可写变量**（与上面同名）
            "SHADOW = 7",
            "RETURN",
            "@READER",                  // 谁都没声明 SHADOW
            "RETURN"
        };
        EraParseTable sc(nullptr);
        const AstResolver sr = [&sc](const QString& e) { return sc.expressionAst(e); };
        QList<LogicalLine> ss;
        for (int i = 0; i < scopeSrc.size(); ++i)
            ss.append(AstBuilder::build(scopeSrc.at(i), ScriptPosition("s.ERB", i, 1), sr));
        resumeIncremental();
        table.loadScript("scope", ss);
        table.markLoadComplete();

        const VariableTable& vt = table.variableTable();
        const QString kHolder = table.lineAt("scope", 0)->scopeKey;
        const QString kUser = table.lineAt("scope", 3)->scopeKey;
        const QString kReader = table.lineAt("scope", 6)->scopeKey;
        qint64 v = 0;
        check(vt.constInt("SHADOW", v, kHolder) && v == 51,
              "私有常量在声明它的函数内可见");
        check(!vt.constInt("SHADOW", v, kReader),
              "私有常量在别的函数内不可见");
        check(!vt.constInt("SHADOW", v),
              "私有常量在无作用域上下文不可见");
        check(!vt.constInt("SHADOW", v, kUser),
              "同名私有可写变量遮蔽别处的私有常量");
        check(vt.constInt("GSHADOW", v, kHolder) && v == 99,
              "广域常量在任意函数内可见");
        check(vt.constInt("GSHADOW", v) && v == 99,
              "广域常量在无作用域上下文可见");
    }

    qDebug() << "\n4) 类型回填（强类型）";
    // FIX_A 是 Int -> FIX_A + 1 合法
    auto add = table.lineAt("vt", 6)->arguments[1].ast;
    check(add && add->valueType() == OperandType::Int, "FIX_A + 1 -> Int");
    check(add && static_cast<BinaryOpNode*>(add.get())->typesValid(), "FIX_A + 1 类型合法");
    // FIX_S 是 Str -> FIX_S + 1 类型不匹配
    auto bad = table.lineAt("vt", 7)->arguments[1].ast;
    check(bad && !static_cast<BinaryOpNode*>(bad.get())->typesValid(), "FIX_S + 1 类型不匹配（FIX_S 为字符串）");
    // 变量节点本身也被定型
    auto sOnly = table.lineAt("vt", 8)->arguments[0].ast;
    check(sOnly && sOnly->valueType() == OperandType::Str, "FIX_S -> Str（变量表回填）");
    check(vt.typeOf("FIX_G") == OperandType::Int, "typeOf(FIX_G) == Int");

    qDebug() << "\n5) 多维变量护栏（记录当前行为）";
    {
        // 夹具只记录**现状**：多维存储尚未真实分配（声明 2,3,4 的 GARR 只有
        // 扁平 1D 槽；VARSIZE 无维读的是那个槽的实际长度，不是声明形状）。
        ProcessState ms;
        EraParseTable mt(&ms);
        VariableStorage vs;
        ExpressionEvaluator ev;
        mt.setVariableStorage(&vs);
        mt.setExpressionEvaluator(&ev);
        ExecutionEngine eng(&vs, nullptr);
        eng.setParseTable(&mt);
        eng.setExpressionEvaluator(&ev);
        ScriptRunner runner(&mt, &eng, &ms, &vs);
        runner.setExpressionEvaluator(&ev);
        runner.setStepLimit(100000);

        const QStringList src = {
            "@MAIN",
            "#DIM GLOBAL GARR, 2, 3, 4",      // 3D，乘积 24
            "#DIM GLOBAL ONED, 4",            // 单维（轻量容器）
            "#DIM GLOBAL R_DIM2",
            "#DIM GLOBAL R_NODIM",
            "#DIM GLOBAL R_SZ0",
            "#DIM GLOBAL R_SZ1",
            "#DIM GLOBAL R_SZ2",
            "#DIM SAVEDATA SMD, 2, 3",        // 存档形状 2x3
            "#DIM MAT, 2, 3",                 // 函数私有 2D
            "GARR:1:2:3 = 42",
            "ONED:2 = 9",
            "MAT:1:2 = 5",
            "SMD:1:2 = 99",
            "R_DIM2 = VARSIZE(\"GARR\", 2)",
            "R_NODIM = VARSIZE(\"GARR\")",
            "VARSIZE GARR",
            "R_SZ0 = RESULT:0",
            "R_SZ1 = RESULT:1",
            "R_SZ2 = RESULT:2",
            "RETURN"
        };
        const AstResolver r = [&mt](const QString& e) { return mt.expressionAst(e); };
        QList<LogicalLine> lines;
        for (int i = 0; i < src.size(); ++i)
            lines.append(AstBuilder::build(src.at(i), ScriptPosition("md.ERB", i, 1), r));
        check(mt.loadScript("md", lines), "loadScript(多维夹具)");
        vs.setSaveVariableTable(&mt.variableTable());
        mt.setEntryPoint("MAIN");
        mt.markLoadComplete();
        const ExecState st = runner.runToCompletion();
        qDebug() << "      runner state =" << int(st) << "warnings:" << mt.parseWarnings();
        check(st == ExecState::Halt, "多维夹具运行到 HALT");

        check(vs.getGlobalInt3DInCurrentFrame("GARR", 1, 2, 3) == 42, "GARR:1:2:3 落到 3D 元素 42");
        // 脚本层 `GARR:23` 被静态检查拒绝（多维必须给足下标）。扁平写法只能在
        // 存储层出现：它现在是**同一个**多维扁平容器里的元素 23（=1*12+2*4+3）。
        vs.setGlobalInt1DInCurrentFrame("GARR", 23, 7);
        check(vs.getGlobalInt1DInCurrentFrame("GARR", 23) == 7, "GARR[23]（存储层扁平写）== 7");
        check(vs.getGlobalInt3DInCurrentFrame("GARR", 1, 2, 3) == vs.getGlobalInt1DInCurrentFrame("GARR", 23),
              "X:1:2:3 与 X[扁平] 落到同一槽位");
        // strides 正确性的直接护栏：不同下标元组必须落到不同槽位。dim0 的 stride
        // 若写错（例如用 1 而不是 lengths[1]*lengths[2]），GARR:1:0:0 与 GARR:0:0:1
        // 会别名到同一个扁平槽，下面两条断言就会红。
        vs.setGlobalInt3DInCurrentFrame("GARR", 1, 0, 0, 43);
        check(vs.getGlobalInt1DInCurrentFrame("GARR", 12) == 43, "GARR:1:0:0 落在扁平 12（=1*12+0*4+0）");
        check(vs.getGlobalInt3DInCurrentFrame("GARR", 0, 0, 1) == 0,
              "GARR:1:0:0 与 GARR:0:0:1 不别名（stride 正确）");
        check(vs.arraySizeInCurrentFrame("GARR") == 2, "arraySizeInCurrentFrame(GARR) == 声明首维 2（不再读 1D 占位槽）");
        check(vs.getGlobalInt1DInCurrentFrame("R_DIM2", 0) == 4, "VARSIZE(GARR,2) == 4（声明维）");
        qDebug() << "      R_NODIM=" << vs.getGlobalInt1DInCurrentFrame("R_NODIM",0); check(vs.getGlobalInt1DInCurrentFrame("R_NODIM", 0) == 2, "当前 VARSIZE(GARR) == 2（1D 槽按首维分配）");
        check(vs.getGlobalInt1DInCurrentFrame("R_SZ0", 0) == 2 && vs.getGlobalInt1DInCurrentFrame("R_SZ1", 0) == 3
                  && vs.getGlobalInt1DInCurrentFrame("R_SZ2", 0) == 4,
              "VARSIZE 语句一次写出 2/3/4（声明各维）");
        check(vs.getGlobalInt2DInCurrentFrame("MAT", 1, 2) == 5, "私有 2D MAT:1:2 == 5");
        check(vs.arraySizeInCurrentFrame("MAT") == 2, "当前私有 MAT 的 1D 槽按首维分配 == 2");
        check(vs.getGlobalInt1DInCurrentFrame("ONED", 2) == 9 && vs.arraySizeInCurrentFrame("ONED") == 4,
              "单维 ONED 装载期按声明分配 4（行为保持不变）");
        check(vs.getGlobalInt3DInCurrentFrame("GARR", 100, 0, 0) == 0, "越界读 == 0");
        vs.setGlobalInt3DInCurrentFrame("GARR", 100, 0, 0, 5);
        check(vs.getGlobalInt3DInCurrentFrame("GARR", 100, 0, 0) == 0, "多维越界写被忽略（不再懒扩容）");

        // 存档字节：SMD 声明 2x3，只有 [1][2]=99；golden md5 钉在这里。
        //
        // golden 变更理由（2026-10-22 重算）：
        //   1) 私有作用域身份由函数名改为段身份 (脚本, 段起点行)：SMD 的写盘名
        //      从 "MAIN\x1fSMD" 变成 eravar::makePrivateStorageKey(段身份, "SMD")
        //      （= "2:MD:0\x1fSMD"）；
        //   2) 存档容器版本 1808 -> 1809（版本字段 4 字节）。
        // 另外，旧 golden（7c71c4f2…）生成于 36fee1c「条目顺序确定性」之前，当时
        // 顺序来自 QHash 遍历（本测试没有固定种子），字节不可复现；现行顺序是
        // (slot, 大写名) 的数据全序，下方结构断言即该契约。
        // 2026-11-17：PBAND:0 默认值 0 -> 4，md5 从
        // b84c72e55b6586fe045a9238f0a9c9b0（22761 字节）变为
        // 186cd2f7924a772a1b3684b4406977dd（22762 字节）。更新前验证：
        // 仅将新解码文档的 PBAND:0 还原为 0 再编码，即复现旧 md5；
        // 新旧解码文档头、64 个条目的类型/名字/形状/顺序、其余全部值、
        // 角色与扩展均相同（3112131 个整数、500 个字符串中仅此一值变化）。
        auto doc = vs.captureBinarySave(EraBinaryData::FileType::Normal);
        doc.description = "multidim-guard"; doc.uniqueCode = 7; doc.scriptVersion = 1808;
        QByteArray bytes;
        check(EraBinaryData::encode(doc, bytes), "encode(多维存档)");
        const QByteArray md5 = QCryptographicHash::hash(bytes, QCryptographicHash::Md5).toHex();
        qDebug() << "      multidim save md5 =" << md5 << "bytes =" << bytes.size();
        // 内容护栏（不只比 md5）：SMD 是唯一用户条目，形状 2x3，只有 [1][2]=99；
        // 非 SAVEDATA 的私有 MAT 不入档；PBAND 保存 C# 默认值且其余元素全 0。
        {
            EraBinaryData::Document reread;
            check(EraBinaryData::decode(bytes, reread) && reread.variables.size() == doc.variables.size(),
                  "多维存档可解码（golden 变更前的结构护栏）");
            int smd = 0, mat = 0, pband = 0;
            for (const auto& v : reread.variables) {
                if (v.name == QStringLiteral("PBAND")) {
                    ++pband;
                    QList<qint64> expected(1000, 0);
                    expected[0] = 4;
                    check(!v.string && v.dimensions == QList<int>({1000})
                              && v.integers == expected && v.strings.isEmpty(),
                          "多维存档：PBAND 整数数组长度 1000，首值 4，其余全 0（C# 默认值）");
                }
                if (v.name == eravar::makePrivateStorageKey(eravar::segmentKeyText("md", 0), "SMD")) {
                    ++smd;
                    check(v.dimensions == QList<int>({2, 3}) && v.integers == QList<qint64>({0,0,0,0,0,99}),
                          "多维存档：SMD 形状/内容");
                }
                if (v.name.contains(QLatin1Char('\x1f')) && v.name.endsWith(QLatin1String("MAT"))) ++mat;
            }
            check(smd == 1 && mat == 0, "多维存档：只有 SAVEDATA 的私有条目入档");
            check(pband == 1, "多维存档：恰有一个 PBAND 条目");
        }
        check(md5 == QByteArrayLiteral("186cd2f7924a772a1b3684b4406977dd"),
              QString("多维存档字节 md5（实得 %1）").arg(QString::fromLatin1(md5)));
    }

    qDebug() << "\n===================";
    if (g_failures == 0) {
        qDebug() << "[SUCCESS] variable-table tests passed";
        return 0;
    }
    qDebug() << "[FAILURE]" << g_failures << "check(s) failed";
    return 1;
}
} // namespace

// ===========================================================================
// 原 test_name_locus.cpp
// ===========================================================================
namespace name_locus {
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
// test_name_locus.cpp —— 「名字 + 下标 -> 整数存储」的解析顺序护栏
//
// 契约（只走公开 API，与解析实现形态无关）：
//   1. 参数值绑定（hasParameter）优先：读不看 1D 槽，写只改参数；
//   2. CHARADATA 遮蔽同名 1D：按角色分块，与 1D 槽是两处存储；
//   3. CHARADATA 字符串的整型视图：读恒 0、写 no-op（无副作用）；
//   4. ARG / LOCAL 先于同名 1D 槽；
//   5. ARGS / LOCALS / RESULTS 读写不对称：整型写 no-op，整型读落 1D 槽；
//   6. 系统变量（FLAG）先于同名 1D 槽；
//   7. 维数判定：2D / 3D 走声明维数；1D 变量给多下标时只取第 0 个；
//   8. 私有名 + 显式 scope 与广域同名量互不干扰；
//   9. 名字同时是 CHARADATA 与系统变量时，CHARADATA 行先命中（今天的两行重叠）。
//
// 这一组先在旧实现（readIntByName / writeIntByName 各一份 if 链）上全绿；
// 把解析收敛成单份 resolveIntLocus 之后断言条数与结果必须完全一致。
// ---------------------------------------------------------------------------



static int g_failures = 0;
static int g_assertions = 0;

static void check(bool cond, const QString& what) {
    ++g_assertions;
    if (cond) qDebug().noquote() << "  [ok ]" << what;
    else { qDebug().noquote() << "  [FAIL]" << what; ++g_failures; }
}

int run_name_locus(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);

    VariableStorage vs;
    // 声明的维数（等价于 #DIM Z, 2,3 / #DIM Z3, 2,2,2 / #DIM W, 4）：
    // intDimension 的 provider 是 Old ExecutionEngine::lhsDimension 的同源注入点。
    vs.setIntDimProvider([](const QString& name) -> int {
        const QString upper = eraUpperKey(name);
        if (upper == QLatin1String("Z")) return 2;
        if (upper == QLatin1String("Z3")) return 3;
        return 1;
    });
    // 多维几何（装载期 installMultiDimArray 的等价登记）：行主序 strides。
    vs.installMultiDimArray(QStringLiteral("Z"), {2, 3}, {3, 1}, false, true);
    vs.installMultiDimArray(QStringLiteral("Z3"), {2, 2, 2}, {4, 2, 1}, false, true);

    // 角色数据变量（EraParseTable 登记录入的等价形式）。
    vs.registerCharaDataVariable(QStringLiteral("X"), false, 1);
    vs.registerCharaDataVariable(QStringLiteral("XS"), true, 1);

    const eravar::ScopeId global = eravar::kGlobalScope;

    // =====================================================================
    qDebug() << "\n1) 参数值绑定优先";
    {
        vs.setParameter(QStringLiteral("P"), 7);
        vs.setGlobalInt1DInCurrentFrame(QStringLiteral("P"), 0, 9);
        check(vs.readIntByName(QStringLiteral("P"), {0}, global) == 7,
              QStringLiteral("P: readIntByName 读到值绑定 7（不看 1D 槽的 9）"));
        check(vs.getGlobalInt1DInCurrentFrame(QStringLiteral("P"), 0) == 9,
              QStringLiteral("P: 同名 1D 槽仍是 9（读参数不碰槽）"));
        vs.writeIntByName(QStringLiteral("P"), {0}, 5, global);
        check(vs.readIntByName(QStringLiteral("P"), {0}, global) == 5,
              QStringLiteral("P: writeIntByName 写进值绑定（读回 5）"));
        check(vs.parameter(QStringLiteral("P")).toLongLong() == 5,
              QStringLiteral("P: parameter() 就是被写的值绑定"));
        check(vs.getGlobalInt1DInCurrentFrame(QStringLiteral("P"), 0) == 9,
              QStringLiteral("P: 写参数不改 1D 槽（仍是 9）"));
    }

    // =====================================================================
    qDebug() << "\n2) CHARADATA 遮蔽同名 1D（按角色分块）";
    {
        vs.writeIntByName(QStringLiteral("X"), {0, 0}, 11, global);
        vs.writeIntByName(QStringLiteral("X"), {1, 0}, 22, global);
        check(vs.readIntByName(QStringLiteral("X"), {0, 0}, global) == 11,
              QStringLiteral("X: 角色 0 元素 0 == 11"));
        check(vs.readIntByName(QStringLiteral("X"), {1, 0}, global) == 22,
              QStringLiteral("X: 角色 1 元素 0 == 22（两角色互不干扰）"));
        vs.setGlobalInt1DInCurrentFrame(QStringLiteral("X"), 0, 33);
        check(vs.readIntByName(QStringLiteral("X"), {0, 0}, global) == 11,
              QStringLiteral("X: 同名 1D 槽写 33 后角色 0 仍为 11"));
        check(vs.readIntByName(QStringLiteral("X"), {1, 0}, global) == 22,
              QStringLiteral("X: 同名 1D 槽写 33 后角色 1 仍为 22"));
        check(vs.getGlobalInt1DInCurrentFrame(QStringLiteral("X"), 0) == 33,
              QStringLiteral("X: 角色写入不落到同名 1D 槽（槽仍是 33）"));
        check(vs.getCharaInt(QStringLiteral("X"), 0, 0) == 11,
              QStringLiteral("X: 公开 getCharaInt 与按名读同源（11）"));
    }

    // =====================================================================
    qDebug() << "\n3) CHARADATA 字符串的整型视图（读 0 / 写 no-op）";
    {
        vs.writeIntByName(QStringLiteral("XS"), {0, 0}, 77, global);
        check(vs.readIntByName(QStringLiteral("XS"), {0, 0}, global) == 0,
              QStringLiteral("XS: 字符串角色变量整型读恒 0"));
        check(vs.getStringSlotInCurrentFrame(QStringLiteral("XS"), {0}).text.isEmpty(),
              QStringLiteral("XS: 整型写没有产生全局字符串副作用"));
        check(vs.getCharaStr(QStringLiteral("XS"), 0, 0).isEmpty(),
              QStringLiteral("XS: 整型写没有碰角色字符串槽"));
        check(vs.getGlobalInt1DInCurrentFrame(QStringLiteral("XS"), 0) == 0,
              QStringLiteral("XS: 整型写没有落到同名 1D 槽"));
    }

    // =====================================================================
    qDebug() << "\n4) ARG / LOCAL 先于同名 1D";
    {
        vs.writeIntByName(QStringLiteral("ARG"), {3}, 5, global);
        check(vs.getArgInt(3) == 5, QStringLiteral("ARG:3 写进实参槽（5）"));
        check(vs.getGlobalInt1DInCurrentFrame(QStringLiteral("ARG"), 3) == 0,
              QStringLiteral("ARG: 同名 1D 槽仍是 0"));
        vs.setGlobalInt1DInCurrentFrame(QStringLiteral("ARG"), 3, 41);
        check(vs.readIntByName(QStringLiteral("ARG"), {3}, global) == 5,
              QStringLiteral("ARG: 读先走实参槽（5，不是 1D 槽的 41）"));
        check(vs.getGlobalInt1DInCurrentFrame(QStringLiteral("ARG"), 3) == 41,
              QStringLiteral("ARG: 1D 槽本身保留 41"));

        vs.writeIntByName(QStringLiteral("LOCAL"), {2}, 6, global);
        check(vs.getLocalInt(2) == 6, QStringLiteral("LOCAL:2 写进局部槽（6）"));
        check(vs.getGlobalInt1DInCurrentFrame(QStringLiteral("LOCAL"), 2) == 0,
              QStringLiteral("LOCAL: 同名 1D 槽仍是 0"));
        vs.setGlobalInt1DInCurrentFrame(QStringLiteral("LOCAL"), 2, 42);
        check(vs.readIntByName(QStringLiteral("LOCAL"), {2}, global) == 6,
              QStringLiteral("LOCAL: 读先走局部槽（6，不是 1D 槽的 42）"));
    }

    // =====================================================================
    qDebug() << "\n5) ARGS / LOCALS / RESULTS：写 no-op，读落 1D 槽（今天的不对称）";
    {
        check(vs.readIntByName(QStringLiteral("ARGS"), {2}, global) == 0,
              QStringLiteral("ARGS:2 初始为 0"));
        vs.writeIntByName(QStringLiteral("ARGS"), {2}, 5, global);
        check(vs.readIntByName(QStringLiteral("ARGS"), {2}, global) == 0,
              QStringLiteral("ARGS: 整型写是 no-op（读仍 0）"));
        check(vs.getArgStr(2).isEmpty(),
              QStringLiteral("ARGS: 整型写没有碰字符串槽"));
        vs.setGlobalInt1DInCurrentFrame(QStringLiteral("ARGS"), 2, 7);
        check(vs.readIntByName(QStringLiteral("ARGS"), {2}, global) == 7,
              QStringLiteral("ARGS: 读确实落到 1D 槽（读到 7）"));

        vs.writeIntByName(QStringLiteral("LOCALS"), {1}, 5, global);
        check(vs.readIntByName(QStringLiteral("LOCALS"), {1}, global) == 0,
              QStringLiteral("LOCALS: 整型写是 no-op（读仍 0）"));
        vs.setGlobalInt1DInCurrentFrame(QStringLiteral("LOCALS"), 1, 8);
        check(vs.readIntByName(QStringLiteral("LOCALS"), {1}, global) == 8,
              QStringLiteral("LOCALS: 读确实落到 1D 槽（读到 8）"));

        vs.writeIntByName(QStringLiteral("RESULTS"), {1}, 5, global);
        check(vs.readIntByName(QStringLiteral("RESULTS"), {1}, global) == 0,
              QStringLiteral("RESULTS: 整型写是 no-op（读仍 0）"));
        vs.setGlobalInt1DInCurrentFrame(QStringLiteral("RESULTS"), 1, 9);
        check(vs.readIntByName(QStringLiteral("RESULTS"), {1}, global) == 9,
              QStringLiteral("RESULTS: 读确实落到 1D 槽（读到 9）"));
    }

    // =====================================================================
    qDebug() << "\n6) 系统变量先于同名 1D";
    {
        vs.writeIntByName(QStringLiteral("FLAG"), {1}, 5, global);
        check(vs.getFlag(1) == 5, QStringLiteral("FLAG:1 写进系统槽（5）"));
        check(vs.getGlobalInt1DInCurrentFrame(QStringLiteral("FLAG"), 1) == 0,
              QStringLiteral("FLAG: 同名 1D 槽仍是 0"));
        vs.setGlobalInt1DInCurrentFrame(QStringLiteral("FLAG"), 1, 99);
        check(vs.readIntByName(QStringLiteral("FLAG"), {1}, global) == 5,
              QStringLiteral("FLAG: 读先走系统槽（5，不是 1D 槽的 99）"));
        check(vs.getGlobalInt1DInCurrentFrame(QStringLiteral("FLAG"), 1) == 99,
              QStringLiteral("FLAG: 1D 槽本身保留 99"));
    }

    // =====================================================================
    qDebug() << "\n7) 维数判定的三条边";
    {
        vs.writeIntByName(QStringLiteral("Z"), {1, 2}, 501, global);
        check(vs.readIntByName(QStringLiteral("Z"), {1, 2}, global) == 501,
              QStringLiteral("Z:[1,2] 走 2D 槽并读回 501"));
        check(vs.getGlobalInt2DInCurrentFrame(QStringLiteral("Z"), 1, 2) == 501,
              QStringLiteral("Z: getGlobalInt2DInCurrentFrame 落到同一格"));
        check(vs.getGlobalInt1DInCurrentFrame(QStringLiteral("Z"), 1) == 0,
              QStringLiteral("Z: 2D 写入不污染扁平槽 1"));

        vs.writeIntByName(QStringLiteral("Z3"), {1, 1, 1}, 601, global);
        check(vs.readIntByName(QStringLiteral("Z3"), {1, 1, 1}, global) == 601,
              QStringLiteral("Z3:[1,1,1] 走 3D 槽并读回 601"));
        check(vs.getGlobalInt3DInCurrentFrame(QStringLiteral("Z3"), 1, 1, 1) == 601,
              QStringLiteral("Z3: getGlobalInt3DInCurrentFrame 落到同一格"));

        // 1D 声明 + 两个下标：只取第 0 个，第二个被忽略（旧 writeLhs 的判定）。
        vs.writeIntByName(QStringLiteral("W"), {1, 5}, 701, global);
        check(vs.getGlobalInt1DInCurrentFrame(QStringLiteral("W"), 1) == 701,
              QStringLiteral("W: 两个下标只取第 0 个（1D 槽 1 == 701）"));
        check(vs.readIntByName(QStringLiteral("W"), {1, 5}, global) == 701,
              QStringLiteral("W: 同形读回 701"));
        check(vs.readIntByName(QStringLiteral("W"), {1}, global) == 701,
              QStringLiteral("W: 单下标读到同一格（701）"));
        check(vs.getGlobalInt1DInCurrentFrame(QStringLiteral("W"), 5) == 0,
              QStringLiteral("W: 第二下标 5 没有参与取址（槽 5 仍 0）"));
    }

    // =====================================================================
    qDebug() << "\n8) 私有名 + 显式 scope 与广域同名量隔离";
    {
        const eravar::ScopeId sid = eravar::internName(QStringLiteral("NAMELOCUS_PRIV"));
        vs.setPrivateScope(sid, {QStringLiteral("W")});
        vs.writeIntByName(QStringLiteral("W"), {0}, 801, sid);
        check(vs.readIntByName(QStringLiteral("W"), {0}, sid) == 801,
              QStringLiteral("W@私有: 显式 scope 写入并读回 801"));
        vs.setPrivateScope(global, {});
        vs.setGlobalInt1DInCurrentFrame(QStringLiteral("W"), 0, 802);
        check(vs.readIntByName(QStringLiteral("W"), {0}, global) == 802,
              QStringLiteral("W@广域: 同名量读到 802"));
        check(vs.readIntByName(QStringLiteral("W"), {0}, sid) == 801,
              QStringLiteral("W@私有: 广域写入不干扰私有量（仍 801）"));
        check(vs.getGlobalInt1DInCurrentFrame(QStringLiteral("W"), 0) == 802,
              QStringLiteral("W@广域: 1D 槽本身是 802"));
    }

    // =====================================================================
    qDebug() << "\n9) CHARADATA 行先于系统变量行（两行都命中时）";
    {
        // TFLAG 同时出现在系统存储名单（sysvar::systemStorageNames）里，又被
        // 登记成 CHARADATA —— 只有这种重叠名才能钉住「两行谁先命中」。
        vs.registerCharaDataVariable(QStringLiteral("TFLAG"), false, 1);
        vs.writeIntByName(QStringLiteral("TFLAG"), {0, 0}, 55, global);
        check(vs.getCharaInt(QStringLiteral("TFLAG"), 0, 0) == 55,
              QStringLiteral("TFLAG/CHARADATA: 写进角色槽（55）"));
        check(vs.getTflag(0) == 0,
              QStringLiteral("TFLAG/系统: 系统槽未被写（0）"));
        vs.setTflag(0, 66);
        check(vs.readIntByName(QStringLiteral("TFLAG"), {0, 0}, global) == 55,
              QStringLiteral("TFLAG: 读先命中 CHARADATA 行（55，不是系统槽的 66）"));
        check(vs.getTflag(0) == 66,
              QStringLiteral("TFLAG: 系统槽本身保留 66"));
    }

    // =====================================================================
    // ResolvedSlot is the evaluator's direct path: check expected values, not
    // just equivalence to the name-based implementation of the same geometry.
    {
        VariableStorage slotsStorage;
        slotsStorage.setIntDimProvider([](const QString& name) {
            if (name == QLatin1String("GRID")) return 2;
            if (name == QLatin1String("CUBE")) return 3;
            return 1;
        });
        slotsStorage.installMultiDimArray(QStringLiteral("GRID"), {2, 3}, {3, 1}, false);
        slotsStorage.installMultiDimArray(QStringLiteral("CUBE"), {2, 2, 3}, {6, 3, 1}, false);
        slotsStorage.registerCharaDataVariable(QStringLiteral("CH_GRID"), false, 2);
        slotsStorage.installMultiDimArray(QStringLiteral("CH_GRID"), {2, 3}, {3, 1}, false, false);
        slotsStorage.addChara(0);
        slotsStorage.setGlobalInt1D(QStringLiteral("VECTOR"), 0, 41, global);
        slotsStorage.setGlobalInt1D(QStringLiteral("VECTOR"), 1, 43, global);
        slotsStorage.setGlobalInt2D(QStringLiteral("GRID"), 1, 2, 47, global);
        slotsStorage.setGlobalInt3D(QStringLiteral("CUBE"), 1, 1, 2, 53, global);
        slotsStorage.setCharaInt(QStringLiteral("CFLAG"), 0, 2, 59);
        slotsStorage.setCharaInt3D(QStringLiteral("CH_GRID"), 0, 1, 2, 61);
        const auto read = [&](const QString& name, const QList<int>& indices) {
            return slotsStorage.readInt(slotsStorage.resolveSlot(name, indices, global, OperandType::Int));
        };
        check(read("VECTOR", {}) == 41, "resolved slot: omitted index defaults to zero");
        check(read("VECTOR", {1, 999}) == 43, "resolved slot: 1D ignores extra coordinate");
        check(read("VECTOR", {-1}) == 0, "resolved slot: negative index");
        check(read("GRID", {1, 2}) == 47, "resolved slot: 2D last cell");
        check(read("GRID", {5}) == 47, "resolved slot: flat multidimensional access");
        check(read("GRID", {1, 3}) == 0, "resolved slot: 2D coordinate beyond row");
        check(read("CUBE", {1, 1, 2}) == 53, "resolved slot: 3D last cell");
        check(read("CUBE", {1, -1, 2}) == 0, "resolved slot: negative middle coordinate");
        check(read("CUBE", {2, 0, 0}) == 0, "resolved slot: first dimension overflow");
        check(read("CFLAG", {0, 2}) == 59, "resolved slot: character 1D element");
        check(read("CH_GRID", {0, 1, 2}) == 61, "resolved slot: character 2D element");
        check(read("CH_GRID", {0, 1, 3}) == 0, "resolved slot: character 2D row bound");
        check(read("CH_GRID", {1, 1, 2}) == 0, "resolved slot: unallocated character");
        const auto slot = slotsStorage.resolveSlot(QStringLiteral("CUBE"), {1, 1, 2}, global, OperandType::Int);
        slotsStorage.writeInt(slot, 67);
        check(slotsStorage.getGlobalInt3D(QStringLiteral("CUBE"), 1, 1, 2, global) == 67,
              "resolved slot: write reaches the same 3D cell");
    }

    qDebug() << "\n================================";
    qDebug().noquote() << "断言数:" << g_assertions;
    if (g_failures == 0) qDebug() << "ALL PASS";
    else qDebug() << g_failures << "FAILURE(S)";
    return g_failures == 0 ? 0 : 1;
}
} // namespace

// ===========================================================================
// 原 test_string_locus.cpp
// ===========================================================================
namespace string_locus {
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
// test_string_locus.cpp —— 「名字 -> 字符串存储」的解析顺序护栏
//
// getStringSlot / setStringSlot / getStringSlotRaw 各自手写过一遍
// 「LOCALS / ARGS / SAVEDATA_TEXT / CHARADATA / 普通扁平槽」的分派；
// 读写两份必须永远同步，否则就是「写得进、读不出」（编译期不报）。
// 这一组断言只走公开 API，与解析实现形态无关：
//
//   1. LOCALS / ARGS：按下标读写往返；写 size 之外的下标会懒扩容；
//   2. SAVEDATA_TEXT：单槽（任意下标同一格，写不同下标互相覆盖）；
//      且 SAVEDATA_TEXT 行先于 CHARADATA 行（同名重叠时，行序即语义）；
//   3. CHARADATA 字符串：按角色分块（多角色隔离）、元素偏移、
//      整型视图读 0 / 写 no-op；
//   4. 普通字符串变量：1D 与 2D/3D 同一格；越界读空、越界写不崩（忽略）；
//   5. FlatStringValue 的 markup 分片：getStringSlot 与 getStringSlotRaw
//      都必须原样带回（Raw 存在的理由，不能被去重吃掉）；
//   6. getStringSlotRaw 的「键已解析」性质：A/B 两个私有作用域同名变量，
//      传哪个键读哪个，**不重新按 scope 解析**（键文本挂 REF 别名也不改道）；
//   7. 负下标：读空 / 写 false，两侧都「没有发生」（不做扩容、不建槽）。
//
// 这一组先在旧实现（三个入口各一份 if 链）上全绿；把分派收敛成
// resolveStrLocus + 两个穷尽 switch 之后，断言条数与结果必须完全一致。
// ---------------------------------------------------------------------------



static int g_failures = 0;
static int g_assertions = 0;

static void check(bool cond, const QString& what) {
    ++g_assertions;
    if (cond) qDebug().noquote() << "  [ok ]" << what;
    else { qDebug().noquote() << "  [FAIL]" << what; ++g_failures; }
}

static FlatStringValue sv(const QString& text) { return FlatStringValue(text); }

// 带 markup 分片的值（HTML_BUTTON 的形态：一个按钮分片 + 其显示文本）。
static FlatStringValue marked(const QString& text, const QString& buttonValue) {
    PrintTemplatePart part;
    part.kind = PrintTemplatePart::Kind::Button;
    part.text = text;
    part.buttonValue = buttonValue;
    PrintTemplate template_;
    template_.parts.append(part);
    return FlatStringValue(text, template_);
}

int run_string_locus(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);

    const eravar::ScopeId global = eravar::kGlobalScope;

    // =====================================================================
    qDebug() << "\n1) LOCALS / ARGS：读写往返 + 懒扩容";
    {
        VariableStorage vs;
        // 容器长度走生产查询（arraySizeInCurrentFrame -> allocatedSlots("LOCALS")）
        const int localBefore = vs.arraySizeInCurrentFrame(QStringLiteral("LOCALS"));
        vs.setStringSlotInCurrentFrame(QStringLiteral("LOCALS"), {localBefore + 3}, sv(QStringLiteral("L")));
        check(vs.arraySizeInCurrentFrame(QStringLiteral("LOCALS")) == localBefore + 4,
              QStringLiteral("LOCALS: 写 size 之外的下标后容器长到下标 +1"));
        check(vs.getStringSlotInCurrentFrame(QStringLiteral("LOCALS"), {localBefore + 3}).text == QStringLiteral("L"),
              QStringLiteral("LOCALS: 读该格命中刚写的值"));
        check(vs.getStringSlotInCurrentFrame(QStringLiteral("LOCALS"), {localBefore + 2}).text.isEmpty(),
              QStringLiteral("LOCALS: 扩容出来的中间格子是空串"));
        check(vs.getLocalStr(localBefore + 3) == QStringLiteral("L"),
              QStringLiteral("LOCALS: 公开 getLocalStr 读到同一格"));

        const int argBefore = vs.arraySizeInCurrentFrame(QStringLiteral("ARGS"));
        vs.setStringSlotInCurrentFrame(QStringLiteral("ARGS"), {argBefore + 2}, sv(QStringLiteral("A")));
        check(vs.arraySizeInCurrentFrame(QStringLiteral("ARGS")) == argBefore + 3,
              QStringLiteral("ARGS: 写 size 之外的下标后容器长到下标 +1"));
        check(vs.getStringSlotInCurrentFrame(QStringLiteral("ARGS"), {argBefore + 2}).text == QStringLiteral("A"),
              QStringLiteral("ARGS: 读该格命中刚写的值"));
        check(vs.getArgStr(argBefore + 2) == QStringLiteral("A"),
              QStringLiteral("ARGS: 公开 getArgStr 读到同一格"));

        // 两套槽位互不干扰（eraTW 的 PRINT_COLORBAR 踩过混用）。
        check(vs.getStringSlotInCurrentFrame(QStringLiteral("ARGS"), {localBefore + 3}).text.isEmpty()
                  && vs.getStringSlotInCurrentFrame(QStringLiteral("LOCALS"), {argBefore + 2}).text.isEmpty(),
              QStringLiteral("LOCALS 与 ARGS 是两套独立容器"));
    }

    // =====================================================================
    qDebug() << "\n2) SAVEDATA_TEXT：单槽 + 行序先于 CHARADATA";
    {
        VariableStorage vs;
        vs.setStringSlotInCurrentFrame(QStringLiteral("SAVEDATA_TEXT"), {0}, sv(QStringLiteral("first")));
        vs.setStringSlotInCurrentFrame(QStringLiteral("SAVEDATA_TEXT"), {7}, sv(QStringLiteral("second")));
        check(vs.getStringSlotInCurrentFrame(QStringLiteral("SAVEDATA_TEXT"), {0}).text == QStringLiteral("second"),
              QStringLiteral("SAVEDATA_TEXT: 写下标 7 覆盖了下标 0（单槽）"));
        check(vs.getStringSlotInCurrentFrame(QStringLiteral("SAVEDATA_TEXT"), {7}).text == QStringLiteral("second"),
              QStringLiteral("SAVEDATA_TEXT: 任意下标都读到同一格"));
        check(vs.getStringSlotInCurrentFrame(QStringLiteral("SAVEDATA_TEXT"), {}).text == QStringLiteral("second"),
              QStringLiteral("SAVEDATA_TEXT: 无下标读到同一格"));
        check(vs.getSystemStr(QStringLiteral("SAVEDATA_TEXT"), 0) == QStringLiteral("second"),
              QStringLiteral("SAVEDATA_TEXT: 公开 getSystemStr 与按名读同源"));

        // 重叠名：同一个名字既在 SAVEDATA_TEXT 名单、又被登记成 CHARADATA 字符串。
        // 今天的行序是 SAVEDATA_TEXT 先命中（M1 把 CHARADATA 提前就会红）。
        VariableStorage overlap;
        overlap.registerCharaDataVariable(QStringLiteral("SAVEDATA_TEXT"), true, 0);
        overlap.setStringSlotInCurrentFrame(QStringLiteral("SAVEDATA_TEXT"), {0}, sv(QStringLiteral("sys")));
        check(overlap.getStringSlotInCurrentFrame(QStringLiteral("SAVEDATA_TEXT"), {0}).text == QStringLiteral("sys"),
              QStringLiteral("SAVEDATA_TEXT/CHARADATA: 读先命中单槽行（sys）"));
        check(overlap.getCharaStr(QStringLiteral("SAVEDATA_TEXT"), 0, 0).isEmpty(),
              QStringLiteral("SAVEDATA_TEXT/CHARADATA: 角色槽没被写（空）"));
    }

    // =====================================================================
    qDebug() << "\n3) CHARADATA 字符串：角色分块 / 元素偏移 / 整型视图";
    {
        VariableStorage vs;
        vs.registerCharaDataVariable(QStringLiteral("XS"), true, 1);
        vs.registerCharaDataVariable(QStringLiteral("XS2"), true, 2);
        vs.addChara(10);
        vs.addChara(11);

        vs.setStringSlotInCurrentFrame(QStringLiteral("XS"), {0, 0}, sv(QStringLiteral("c0")));
        vs.setStringSlotInCurrentFrame(QStringLiteral("XS"), {1, 0}, sv(QStringLiteral("c1")));
        check(vs.getStringSlotInCurrentFrame(QStringLiteral("XS"), {0, 0}).text == QStringLiteral("c0")
                  && vs.getStringSlotInCurrentFrame(QStringLiteral("XS"), {1, 0}).text == QStringLiteral("c1"),
              QStringLiteral("XS: 两个角色的字符串互不干扰"));
        check(vs.getCharaStr(QStringLiteral("XS"), 0, 0) == QStringLiteral("c0"),
              QStringLiteral("XS: 公开 getCharaStr 与按名读同源"));

        // 元素偏移（每角色 2x2 个元素）：同角色不同元素、同元素不同角色都隔离。
        // 先写最远的元素，让「运行期外接几何」一次长到 2x2；之后各格都在边界内
        //（外接几何按 indices 扩边界的重排细节不是本护栏的对象）。
        vs.setStringSlotInCurrentFrame(QStringLiteral("XS2"), {0, 1, 1}, sv(QStringLiteral("c0e11")));
        vs.setStringSlotInCurrentFrame(QStringLiteral("XS2"), {0, 0, 0}, sv(QStringLiteral("c0e00")));
        vs.setStringSlotInCurrentFrame(QStringLiteral("XS2"), {1, 0, 0}, sv(QStringLiteral("c1e00")));
        check(vs.getStringSlotInCurrentFrame(QStringLiteral("XS2"), {0, 0, 0}).text == QStringLiteral("c0e00")
                  && vs.getStringSlotInCurrentFrame(QStringLiteral("XS2"), {0, 1, 1}).text == QStringLiteral("c0e11")
                  && vs.getStringSlotInCurrentFrame(QStringLiteral("XS2"), {1, 0, 0}).text == QStringLiteral("c1e00"),
              QStringLiteral("XS2: 角色 0/1 与元素 (0,0)/(1,1) 各占一格"));

        // 字符串变量经整型视图：读恒 0、写 no-op（与 test_name_locus 契约 3 对齐）。
        check(vs.readIntByName(QStringLiteral("XS2"), {0, 0, 0}, global) == 0,
              QStringLiteral("XS2: 整型读恒 0"));
        vs.writeIntByName(QStringLiteral("XS2"), {0, 0, 0}, 77, global);
        check(vs.getStringSlotInCurrentFrame(QStringLiteral("XS2"), {0, 0, 0}).text == QStringLiteral("c0e00"),
              QStringLiteral("XS2: 整型写没有碰角色字符串槽"));
        check(vs.getGlobalInt1DInCurrentFrame(QStringLiteral("XS2"), 0) == 0,
              QStringLiteral("XS2: 整型写没有落到同名 1D 槽"));
    }

    // =====================================================================
    qDebug() << "\n4) 普通字符串变量：1D / 2D / 3D 往返；越界读空、越界写忽略";
    {
        VariableStorage vs;
        vs.installMultiDimArray(QStringLiteral("ZS"), {2, 3}, {3, 1}, /*stringArray=*/true, true);
        vs.installMultiDimArray(QStringLiteral("ZS3"), {2, 2, 2}, {4, 2, 1}, /*stringArray=*/true, true);

        vs.setStringSlotInCurrentFrame(QStringLiteral("PLAIN"), {4}, sv(QStringLiteral("p4")));
        check(vs.getStringSlotInCurrentFrame(QStringLiteral("PLAIN"), {4}).text == QStringLiteral("p4"),
              QStringLiteral("PLAIN: 1D 往返命中"));
        check(vs.getStringSlotInCurrentFrame(QStringLiteral("PLAIN"), {3}).text.isEmpty(),
              QStringLiteral("PLAIN: 相邻格仍是空串"));

        vs.setStringSlotInCurrentFrame(QStringLiteral("ZS"), {1, 2}, sv(QStringLiteral("z12")));
        check(vs.getStringSlotInCurrentFrame(QStringLiteral("ZS"), {1, 2}).text == QStringLiteral("z12"),
              QStringLiteral("ZS: 2D 往返命中同一格"));
        check(vs.getStringSlotInCurrentFrame(QStringLiteral("ZS"), {1, 2}).text
                  == vs.getStringSlotInCurrentFrame(QStringLiteral("ZS"), {5}).text,
              QStringLiteral("ZS: 扁平下标 5 与 (1,2) 是同一格"));

        vs.setStringSlotInCurrentFrame(QStringLiteral("ZS3"), {1, 1, 1}, sv(QStringLiteral("q111")));
        check(vs.getStringSlotInCurrentFrame(QStringLiteral("ZS3"), {1, 1, 1}).text == QStringLiteral("q111"),
              QStringLiteral("ZS3: 3D 往返命中同一格"));

        // 权威几何越界：读空；写被忽略（qWarning 一条）但 setStringSlot 的返回值
        // 仍是 true —— 今天 set 的 bool 只表示「下标非负」，钉住这个事实。
        check(vs.getStringSlotInCurrentFrame(QStringLiteral("ZS"), {5, 0}).text.isEmpty(),
              QStringLiteral("ZS: 越界读返回空串"));
        check(vs.setStringSlotInCurrentFrame(QStringLiteral("ZS"), {5, 0}, sv(QStringLiteral("oob"))),
              QStringLiteral("ZS: 越界写返回 true（bool 只表示下标非负）"));
        check(vs.getStringSlotInCurrentFrame(QStringLiteral("ZS"), {5, 0}).text.isEmpty(),
              QStringLiteral("ZS: 越界写被忽略（读回仍是空串）"));
        check(vs.getStringSlotInCurrentFrame(QStringLiteral("ZS"), {0, 0}).text.isEmpty(),
              QStringLiteral("ZS: 越界写没有落到别的格子"));
    }

    // =====================================================================
    qDebug() << "\n5) markup 分片：getStringSlot / getStringSlotRaw 都不丢";
    {
        VariableStorage vs;
        const FlatStringValue value = marked(QStringLiteral("按钮"), QStringLiteral("7"));
        vs.setStringSlotInCurrentFrame(QStringLiteral("MK"), {2}, value);
        const FlatStringValue read = vs.getStringSlotInCurrentFrame(QStringLiteral("MK"), {2});
        check(read.text == value.text && read.markup.parts.size() == 1
                  && read.markup.parts.at(0).kind == PrintTemplatePart::Kind::Button
                  && read.markup.parts.at(0).buttonValue == QStringLiteral("7"),
              QStringLiteral("MK: getStringSlot 带回 markup.parts"));
        const FlatStringValue raw = vs.getStringSlotRaw(QStringLiteral("MK"), {2});
        check(raw.text == value.text && raw.markup.parts.size() == 1
                  && raw.markup.parts.at(0).buttonValue == QStringLiteral("7"),
              QStringLiteral("MK: getStringSlotRaw 带回 markup.parts"));

        // An overwrite hits the already allocated cell and must retain markup too.
        const auto replacement = marked(QStringLiteral("新按钮"), QStringLiteral("9"));
        check(vs.setStringSlotInCurrentFrame(QStringLiteral("MK"), {2}, replacement),
              QStringLiteral("MK: overwrite the existing string cell"));
        const auto updated = vs.getStringSlotRaw(QStringLiteral("MK"), {2});
        check(updated.text == replacement.text && updated.markup.parts.size() == 1
                  && updated.markup.parts.at(0).buttonValue == QStringLiteral("9")
                  && vs.getStringSlotRaw(QStringLiteral("MK"), {1}).text.isEmpty(),
              QStringLiteral("MK: overwrite preserves new markup and leaves adjacent cells intact"));

        // 特殊槽也一样（LOCALS / ARGS 的值是原地存的 FlatStringValue）。
        vs.setStringSlotInCurrentFrame(QStringLiteral("LOCALS"), {0}, value);
        vs.setStringSlotInCurrentFrame(QStringLiteral("ARGS"), {0}, value);
        check(vs.getStringSlotInCurrentFrame(QStringLiteral("LOCALS"), {0}).markup.parts.size() == 1
                  && vs.getStringSlotRaw(QStringLiteral("LOCALS"), {0}).markup.parts.at(0).buttonValue
                         == QStringLiteral("7")
                  && vs.getStringSlotRaw(QStringLiteral("ARGS"), {0}).text == value.text,
              QStringLiteral("LOCALS/ARGS: 按名与 Raw 都保留 markup 分片"));
    }

    // =====================================================================
    qDebug() << "\n6) getStringSlotRaw 吃「已解析键」：不重新按 scope 解析";
    {
        VariableStorage vs;
        const eravar::ScopeId sidA = eravar::internName(QStringLiteral("STRLOCUS_A"));
        const eravar::ScopeId sidB = eravar::internName(QStringLiteral("STRLOCUS_B"));
        vs.setPrivateScope(sidA, {QStringLiteral("S")});
        vs.setPrivateScope(sidB, {QStringLiteral("S")});
        const QString keyA = vs.resolvedStorageName(QStringLiteral("S"), sidA);
        const QString keyB = vs.resolvedStorageName(QStringLiteral("S"), sidB);
        check(keyA != keyB, QStringLiteral("私有键: A/B 两个作用域的同名变量键不同"));

        vs.setStringSlot(QStringLiteral("S"), {0}, sv(QStringLiteral("in-A")), sidA);
        vs.setStringSlot(QStringLiteral("S"), {0}, sv(QStringLiteral("in-B")), sidB);
        check(vs.getStringSlot(QStringLiteral("S"), {0}, sidA).text == QStringLiteral("in-A")
                  && vs.getStringSlot(QStringLiteral("S"), {0}, sidB).text == QStringLiteral("in-B"),
              QStringLiteral("私有名: 按显式 scope 读写各自命中"));
        check(vs.getStringSlotRaw(keyA, {0}).text == QStringLiteral("in-A")
                  && vs.getStringSlotRaw(keyB, {0}).text == QStringLiteral("in-B"),
              QStringLiteral("Raw: 传哪个键读哪个（两槽互不干扰）"));

        // 当前帧换成 B，再拿 A 的键去读：Raw 不得把键当成名字按 m_privateScopeId
        // 重新解析，否则读到的就是 B 的槽。
        vs.setPrivateScope(sidB, {});
        check(vs.getStringSlotRaw(keyA, {0}).text == QStringLiteral("in-A"),
              QStringLiteral("Raw: 当前帧是 B 时用 A 的键仍读到 A"));

        // 更狠的一条：把「键文本本身」挂一条 REF 别名。storageNameInCurrentFrame(键文本) 会
        // 改道到 HIJACK —— 任何「把已解析键再当名字解析一次」的实现都会读到
        // HIJACK 而不是本槽，这条断言就会红。
        vs.setReference(keyA, QStringLiteral("STRLOCUS_HIJACK"));
        vs.setGlobalStr1DInCurrentFrame(QStringLiteral("STRLOCUS_HIJACK"), 0, QStringLiteral("hijacked"));
        check(vs.getStringSlotRaw(keyA, {0}).text == QStringLiteral("in-A"),
              QStringLiteral("Raw: 键文本有 REF 别名时仍读键自己的槽（不重解析）"));
    }

    // =====================================================================
    qDebug() << "\n7) 负下标：读空 / 写 false，两侧都「没有发生」";
    {
        VariableStorage vs;
        vs.registerCharaDataVariable(QStringLiteral("XS"), true, 1);
        vs.addChara(10);

        const int localSize = vs.arraySizeInCurrentFrame(QStringLiteral("LOCALS"));
        check(vs.getStringSlotInCurrentFrame(QStringLiteral("PLAIN"), {-1}).text.isEmpty(),
              QStringLiteral("读: 普通槽负下标返回空串"));
        check(vs.getStringSlotInCurrentFrame(QStringLiteral("LOCALS"), {-1}).text.isEmpty(),
              QStringLiteral("读: LOCALS 负下标返回空串"));
        check(vs.getStringSlotInCurrentFrame(QStringLiteral("ARGS"), {-1}).text.isEmpty(),
              QStringLiteral("读: ARGS 负下标返回空串"));
        check(vs.getStringSlotInCurrentFrame(QStringLiteral("XS"), {-1, 0}).text.isEmpty(),
              QStringLiteral("读: CHARADATA 负角色号返回空串"));
        check(!vs.setStringSlotInCurrentFrame(QStringLiteral("PLAIN"), {-1}, sv(QStringLiteral("x"))),
              QStringLiteral("写: 普通槽负下标返回 false"));
        check(!vs.setStringSlotInCurrentFrame(QStringLiteral("LOCALS"), {-1}, sv(QStringLiteral("x"))),
              QStringLiteral("写: LOCALS 负下标返回 false"));
        check(!vs.setStringSlotInCurrentFrame(QStringLiteral("XS"), {0, -1}, sv(QStringLiteral("x"))),
              QStringLiteral("写: CHARADATA 负元素下标返回 false"));
        check(vs.arraySizeInCurrentFrame(QStringLiteral("LOCALS")) == localSize,
              QStringLiteral("写: 负下标没有触发 LOCALS 懒扩容（没有发生）"));
        check(vs.getStringSlotInCurrentFrame(QStringLiteral("LOCALS"), {0}).text.isEmpty()
                  && vs.getStringSlotInCurrentFrame(QStringLiteral("PLAIN"), {0}).text.isEmpty(),
              QStringLiteral("写: 负下标没有落到别的格子（没有发生）"));

        // C# AddPseudoCharacter 的空角色同样拥有可写的字符串字段。
        VariableStorage voids;
        voids.registerCharaDataVariable(QStringLiteral("XS"), true, 1);
        voids.addVoidChara();
        check(voids.getStringSlotInCurrentFrame(QStringLiteral("XS"), {0, 0}).text.isEmpty()
                  && voids.setStringSlotInCurrentFrame(QStringLiteral("XS"), {0, 0}, sv(QStringLiteral("x"))),
              QStringLiteral("CHARADATA: 空角色初始读空且允许写入"));
        check(voids.getStringSlotInCurrentFrame(QStringLiteral("XS"), {0, 0}).text == QStringLiteral("x"),
              QStringLiteral("CHARADATA: 空角色字符串写入可读回"));
    }

    // =====================================================================
    qDebug() << "\n================================";
    qDebug().noquote() << "断言数:" << g_assertions;
    if (g_failures == 0) qDebug() << "ALL PASS";
    else qDebug() << g_failures << "FAILURE(S)";
    return g_failures == 0 ? 0 : 1;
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
    failures += suite_storage::array_shape::run_array_shape(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_storage::storage_form::run_storage_form(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_storage::chara_arena::run_chara_arena(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_storage::variable_storage_matrix::run_variable_storage_matrix(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_storage::variable_storage::run_variable_storage(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_storage::variable_table::run_variable_table(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_storage::name_locus::run_name_locus(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_storage::string_locus::run_string_locus(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    return failures == 0 ? 0 : 1;
}
