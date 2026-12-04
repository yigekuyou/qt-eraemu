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
// suite_scope.cpp —— 「作用域」测试组（由 test/scope 各用例合并而来）
//
// 为什么是组而不是一文件一可执行：每个小用例都自带 QCoreApplication 与 main，
// 90 多个可执行文件既是注册表的噪声，也让 `ctest -R` 的粒度细到没有意义。
// 合并规则很窄，只为可机械核对而设：
//   * 每个用例原样保留自己的注释头与函数体，包进 `namespace suite_scope`；
//   * 原 `main` 改名 `run_<用例名>`，仍然各自创建/销毁 QCoreApplication
//     （Qt 允许顺序创建：未销毁前才禁止第二个实例）；
//   * 生成的 main 顺序调用，失败数相加后统一返回。
// 因此断言文本、夹具、失败信息与合并前逐字一致，只少了 90 多次进程启动。
//
// 成员：
//   test_scope_plumbing.cpp
//   test_bind_defaults.cpp
//   test_private_scope_table.cpp
//   test_segment_scope.cpp
//   test_condition_scope.cpp
//   test_runtime_ref_cache.cpp
// ---------------------------------------------------------------------------
#include <QCoreApplication>
#include <QDebug>
#include <QLatin1Char>
#include <QStringList>
#include "ast/ast_builder.h"
#include "ast/expression_evaluator.h"
#include "ast/name_interner.h"
#include "process_state.h"
#include "era_parse_table.h"
#include "execution_engine.h"
#include "script_runner.h"
#include "variable_storage.h"
#include <cstdio>
#include "ast/print_template.h"
#include "ast/variable_table.h"
#include <QByteArray>
#include <QHash>
#include <QSet>
#include "era_binary_data.h"
#include "save_variable_map.h"
#include "system_state_machine.h"
#include "ast/expression_ast.h"
#include <stdexcept>
#include <QDir>
#include <QLoggingCategory>

namespace suite_scope {

// ===========================================================================
// 原 test_scope_plumbing.cpp
// ===========================================================================
namespace scope_plumbing {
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
// test_scope_plumbing.cpp —— 「谁的作用域」护栏（运行期端到端）
//
// 「名字 + 下标 -> 存储」的解析已经收敛成单份（resolveIntLocus / resolveStrLocus），
// 但解析需要**一个作用域**。存储层为兼容旧调用方保留了「隐式当前帧」的单参
// 重载（storageNameInCurrentFrame(name) = storageName(name, m_privateScopeId)）。运行期有一批
// 调用点在**已经知道正确作用域**、或**参数已经是解析后的键**的情况下用了它：
//
//   · 隐式当前帧 ≠ 被调段的帧      -> 私有名在调用者名表里查不到 -> 落到裸名
//                                     （写的是全局槽 / 调用者的槽，不是被调段的）；
//   · 参数已经是解析后的键          -> 被当成名字再解析一次，REF 别名会让它改道。
//
// 这一组只走**可观察事实**（脚本自己读回 + 公开存储 API），与实现形态无关：
//
//   1. 元素形参 `@F(FIX_S:0, SS:0)`：被调段私有变量被写入，调用者同名私有变量不变，
//      且没有创建同名的大写裸全局槽；
//   2. 同上，整型路径（1D `FIX_V:0` + 2D `FIX_W:0:1`）；
//   3. 形参默认值 / 省略实参：落到被调段私有变量（语句 CALL 与式中调用两条绑定
//      路径），而不是裸全局；落在私有槽里的值在段内读到、在段外不可见；
//   4. REF 别名：别名的目标是**广域裸名**、而被调段恰好有同名私有变量时，
//      经别名读写的必须是那个广域变量（已解析的键不得被当前帧的私有名表改道）；
//   5. 三层嵌套（caller -> mid -> leaf）各有同名私有变量：每层读到自己那份。
//
// 观测点选择说明：1/2/5 在写侧（形参绑定）与读侧（表达式求值）都要正确，
// 因此用「段内读回」+「段外用显式 scope 读私有槽」两侧夹住；3 覆盖 bindArguments
// 与 invokeUserFunction 两条绑定路径；4 是唯一能把「已解析键被二次解析」变成
// 可观察差异的最小形态（目标裸名 + 被调段同名私有名）。
// ---------------------------------------------------------------------------



static int g_failures = 0;
static int g_assertions = 0;

static void check(bool cond, const QString& what) {
    ++g_assertions;
    if (cond) qDebug().noquote() << "  [ok ]" << what;
    else { qDebug().noquote() << "  [FAIL]" << what; ++g_failures; }
}

static QList<LogicalLine> buildLines(EraParseTable& table, const QStringList& src,
                                     const QString& file) {
    const AstResolver resolve = [&table](const QString& e) { return table.expressionAst(e); };
    QList<LogicalLine> out;
    for (int i = 0; i < src.size(); ++i)
        out.append(AstBuilder::build(src.at(i), ScriptPosition(file, i, 0), resolve));
    return out;
}

// 段身份文本 = (脚本名, 段起点行)。测试侧按脚本源码里的 @标签 行号算出来
// —— 生产代码不做这种映射（运行期一律读行上的 scopeKey）。
static QString segmentKeyOf(const QStringList& src, const QString& label,
                            const QString& file) {
    for (int i = 0; i < src.size(); ++i) {
        QString line = src.at(i).trimmed();
        if (!line.startsWith(QLatin1Char('@'))) continue;
        line.remove(0, 1);
        int cut = line.size();
        for (int k = 0; k < line.size(); ++k) {
            const QChar c = line.at(k);
            if (c == QLatin1Char('(') || c == QLatin1Char(',') || c.isSpace()) { cut = k; break; }
        }
        if (line.left(cut).compare(label, Qt::CaseInsensitive) == 0)
            return eravar::segmentKeyText(file, i);
    }
    return QString();
}

// 一个装载好的脚本 + 引擎全套（与 test_user_functions 的夹具同形）。
struct Fixture {
    VariableStorage storage;
    ProcessState state;
    EraParseTable table;
    ExpressionEvaluator evaluator;
    ExecutionEngine engine;
    ScriptRunner runner;

    Fixture()
        : table(&state), engine(&storage, nullptr),
          runner(&table, &engine, &state, &storage) {
        table.setExpressionEvaluator(&evaluator);
        table.setVariableStorage(&storage);
        engine.setParseTable(&table);
        engine.setExpressionEvaluator(&evaluator);
        runner.setExpressionEvaluator(&evaluator);
        runner.setStepLimit(200000);
    }

    bool load(const QString& file, const QStringList& src, const QString& entry) {
        const bool ok = table.loadScript(file, buildLines(table, src, file));
        if (!ok) return false;
        table.setEntryPoint(entry);
        table.markLoadComplete();
        return true;
    }

    bool loadHeader(const QString& file, const QStringList& src) {
        return table.loadScript(file, buildLines(table, src, file), /*isHeaderFile=*/true);
    }

    ExecState run() { return runner.runToCompletion(); }
    qint64 globalInt(const QString& name, int x = 0) const {
        return storage.getGlobalInt1DInCurrentFrame(name, x);
    }
    eravar::ScopeId scopeOf(const QStringList& src, const QString& label,
                            const QString& file) {
        return eravar::internName(segmentKeyOf(src, label, file));
    }
};

int run_scope_plumbing(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);

    qDebug() << "Scope plumbing regression (implicit current frame)";
    qDebug() << "================================================";

    // =====================================================================
    qDebug() << "\n1) 元素形参（#DIMS SS）不得写到裸全局 / 调用者帧";
    {
        Fixture f;
        const QString file = QStringLiteral("scope1.ERB");
        const QStringList src = {
            QStringLiteral("@MAIN"),
            QStringLiteral("#DIM FIX_S, 3"),
            QStringLiteral("#DIMS SS, 3"),
            QStringLiteral("FIX_S = 100"),
            QStringLiteral("SS '= \"caller\""),
            QStringLiteral("CALL STR_TARGET, 7, \"from-caller\""),
            QStringLiteral("IF FIX_S == 100"),
            QStringLiteral("  M_S_KEPT = 1"),
            QStringLiteral("ENDIF"),
            QStringLiteral("IF SS == \"caller\""),
            QStringLiteral("  M_SS_KEPT = 1"),
            QStringLiteral("ENDIF"),
            QStringLiteral("RETURN"),
            QStringLiteral("@STR_TARGET(FIX_S:0, SS:0)"),
            QStringLiteral("#DIM FIX_S, 3"),
            QStringLiteral("#DIMS SS, 3"),
            QStringLiteral("IF FIX_S == 7"),
            QStringLiteral("  T_S_SEEN = 1"),
            QStringLiteral("ENDIF"),
            QStringLiteral("IF SS == \"from-caller\""),
            QStringLiteral("  T_SS_SEEN = 1"),
            QStringLiteral("ENDIF"),
            QStringLiteral("FIX_S = 200"),
            QStringLiteral("SS '= \"callee\""),
            QStringLiteral("RETURN")
        };
        check(f.load(file, src, QStringLiteral("MAIN")), "1) 装载");
        check(f.run() == ExecState::Halt, "1) 脚本结束");
        const eravar::ScopeId mainScope = f.scopeOf(src, QStringLiteral("MAIN"), file);
        const eravar::ScopeId calleeScope = f.scopeOf(src, QStringLiteral("STR_TARGET"), file);
        check(mainScope != eravar::kGlobalScope && calleeScope != eravar::kGlobalScope
                  && mainScope != calleeScope,
              "1) MAIN / STR_TARGET 是两个不同的段身份");

        check(f.globalInt(QStringLiteral("T_S_SEEN")) == 1,
              QString("1) 被调段读到元素形参写入的整型 FIX_S == 7（得到 T_S_SEEN=%1）")
                  .arg(f.globalInt(QStringLiteral("T_S_SEEN"))));
        check(f.globalInt(QStringLiteral("T_SS_SEEN")) == 1,
              "1) 被调段读到元素形参写入的字符串 SS == \"from-caller\"");
        check(f.globalInt(QStringLiteral("M_S_KEPT")) == 1, "1) 调用者的同名私有 FIX_S 未被改写");
        check(f.globalInt(QStringLiteral("M_SS_KEPT")) == 1, "1) 调用者的同名私有 SS 未被改写");

        check(f.storage.readIntByName(QStringLiteral("FIX_S"), {0}, calleeScope) == 200,
              QString("1) 被调段私有 FIX_S:0 == 200（得到 %1）")
                  .arg(f.storage.readIntByName(QStringLiteral("FIX_S"), {0}, calleeScope)));
        check(f.storage.getStringSlot(QStringLiteral("SS"), {0}, calleeScope).text
                  == QStringLiteral("callee"),
              QString("1) 被调段私有 SS:0 == \"callee\"（得到 \"%1\"）")
                  .arg(f.storage.getStringSlot(QStringLiteral("SS"), {0}, calleeScope).text));
        check(f.storage.readIntByName(QStringLiteral("FIX_S"), {0}, mainScope) == 100,
              "1) 调用者私有 FIX_S:0 仍是 100");
        check(f.storage.getStringSlot(QStringLiteral("SS"), {0}, mainScope).text
                  == QStringLiteral("caller"),
              "1) 调用者私有 SS:0 仍是 \"caller\"");

        // 「写错位置」的直接证据：没有任何裸全局槽被创建。
        check(f.storage.getGlobalInt1DRaw(QStringLiteral("FIX_S"), 0) == 0,
              QString("1) 不存在裸全局槽 FIX_S（得到 %1）")
                  .arg(f.storage.getGlobalInt1DRaw(QStringLiteral("FIX_S"), 0)));
        check(f.storage.getStringSlotRaw(QStringLiteral("SS"), {0}).text.isEmpty(),
              QString("1) 不存在裸全局槽 SS（得到 \"%1\"）")
                  .arg(f.storage.getStringSlotRaw(QStringLiteral("SS"), {0}).text));
    }

    // =====================================================================
    qDebug() << "\n2) 整型元素形参（1D FIX_V:0 / 2D FIX_W:0:1）";
    {
        Fixture f;
        const QString file = QStringLiteral("scope2.ERB");
        const QStringList src = {
            QStringLiteral("@MAIN"),
            QStringLiteral("#DIM FIX_V, 3"),
            QStringLiteral("#DIM FIX_W, 2, 3"),
            QStringLiteral("FIX_V:0 = 100"),
            QStringLiteral("FIX_W:0:1 = 101"),
            QStringLiteral("CALL INT_TARGET, 11, 22"),
            QStringLiteral("IF FIX_V:0 == 100"),
            QStringLiteral("  M_V_KEPT = 1"),
            QStringLiteral("ENDIF"),
            QStringLiteral("IF FIX_W:0:1 == 101"),
            QStringLiteral("  M_W_KEPT = 1"),
            QStringLiteral("ENDIF"),
            QStringLiteral("RETURN"),
            QStringLiteral("@INT_TARGET(FIX_V:0, FIX_W:0:1)"),
            QStringLiteral("#DIM FIX_V, 3"),
            QStringLiteral("#DIM FIX_W, 2, 3"),
            QStringLiteral("T_V_SEEN = FIX_V:0"),
            QStringLiteral("T_W_SEEN = FIX_W:0:1"),
            QStringLiteral("FIX_V:0 = 111"),
            QStringLiteral("FIX_W:0:1 = 222"),
            QStringLiteral("RETURN")
        };
        check(f.load(file, src, QStringLiteral("MAIN")), "2) 装载");
        check(f.run() == ExecState::Halt, "2) 脚本结束");
        const eravar::ScopeId mainScope = f.scopeOf(src, QStringLiteral("MAIN"), file);
        const eravar::ScopeId calleeScope = f.scopeOf(src, QStringLiteral("INT_TARGET"), file);

        check(f.globalInt(QStringLiteral("T_V_SEEN")) == 11,
              QString("2) 被调段 FIX_V:0 == 11（得到 %1）")
                  .arg(f.globalInt(QStringLiteral("T_V_SEEN"))));
        check(f.globalInt(QStringLiteral("T_W_SEEN")) == 22,
              QString("2) 被调段 FIX_W:0:1 == 22（得到 %1）")
                  .arg(f.globalInt(QStringLiteral("T_W_SEEN"))));
        check(f.globalInt(QStringLiteral("M_V_KEPT")) == 1
                  && f.globalInt(QStringLiteral("M_W_KEPT")) == 1,
              "2) 调用者的同名私有 FIX_V:0 / FIX_W:0:1 未被改写");
        check(f.storage.readIntByName(QStringLiteral("FIX_V"), {0}, calleeScope) == 111,
              "2) 被调段私有 FIX_V:0 == 111");
        check(f.storage.readIntByName(QStringLiteral("FIX_W"), {0, 1}, calleeScope) == 222,
              QString("2) 被调段私有 FIX_W:0:1 == 222（得到 %1）")
                  .arg(f.storage.readIntByName(QStringLiteral("FIX_W"), {0, 1}, calleeScope)));
        check(f.storage.readIntByName(QStringLiteral("FIX_V"), {0}, mainScope) == 100
                  && f.storage.readIntByName(QStringLiteral("FIX_W"), {0, 1}, mainScope) == 101,
              "2) 调用者的私有 FIX_V:0 / FIX_W:0:1 保持原值");
        check(f.storage.getGlobalInt1DRaw(QStringLiteral("FIX_V"), 0) == 0
                  && f.storage.getGlobalInt2DRaw(QStringLiteral("FIX_W"), 0, 1) == 0,
              "2) 不存在裸全局槽 FIX_V / FIX_W");
    }

    // =====================================================================
    qDebug() << "\n3) 形参默认值 / 省略实参：落到被调段私有变量";
    {
        Fixture f;
        const QString file = QStringLiteral("scope3.ERB");
        const QStringList src = {
            QStringLiteral("@MAIN"),
            QStringLiteral("CALL DEF_TARGET"),
            QStringLiteral("CALL DEF_TARGET2, 9"),
            QStringLiteral("R_FN = FN_TARGET()"),
            QStringLiteral("RETURN"),
            QStringLiteral("@DEF_TARGET(FIX_V:1 = 40, FIX_U = 41)"),
            QStringLiteral("#DIM FIX_V, 3"),
            QStringLiteral("#DIM FIX_U"),
            QStringLiteral("D_V_SEEN = FIX_V:1"),
            QStringLiteral("D_U_SEEN = FIX_U"),
            QStringLiteral("FIX_V:1 = 99"),
            QStringLiteral("FIX_U = 98"),
            QStringLiteral("RETURN"),
            QStringLiteral("@DEF_TARGET2(FIX_A, FIX_V:1 = 40)"),
            QStringLiteral("#DIM FIX_A"),
            QStringLiteral("#DIM FIX_V, 3"),
            QStringLiteral("D2_A_SEEN = FIX_A"),
            QStringLiteral("D2_V_SEEN = FIX_V:1"),
            QStringLiteral("RETURN"),
            QStringLiteral("@FN_TARGET(FIX_V:1 = 55)"),
            QStringLiteral("#FUNCTION"),
            QStringLiteral("#DIM FIX_V, 3"),
            QStringLiteral("FN_CALLED = 1"),
            QStringLiteral("D3_V_SEEN = FIX_V:1"),
            QStringLiteral("RETURN 1")
        };
        check(f.load(file, src, QStringLiteral("MAIN")), "3) 装载");
        check(f.run() == ExecState::Halt, "3) 脚本结束");
        const eravar::ScopeId defScope = f.scopeOf(src, QStringLiteral("DEF_TARGET"), file);
        const eravar::ScopeId def2Scope = f.scopeOf(src, QStringLiteral("DEF_TARGET2"), file);
        const eravar::ScopeId fnScope = f.scopeOf(src, QStringLiteral("FN_TARGET"), file);

        check(f.globalInt(QStringLiteral("D_V_SEEN")) == 40,
              QString("3) 省略实参 + 元素形参默认值 FIX_V:1 = 40（得到 %1）")
                  .arg(f.globalInt(QStringLiteral("D_V_SEEN"))));
        check(f.globalInt(QStringLiteral("D_U_SEEN")) == 41,
              QString("3) 省略实参 + 标量形参默认值 FIX_U = 41（得到 %1）")
                  .arg(f.globalInt(QStringLiteral("D_U_SEEN"))));
        check(f.storage.readIntByName(QStringLiteral("FIX_V"), {1}, defScope) == 99,
              QString("3) 默认值落在 DEF_TARGET 的私有 FIX_V:1（段内写 99 后读到 %1）")
                  .arg(f.storage.readIntByName(QStringLiteral("FIX_V"), {1}, defScope)));
        // 标量形参是**值绑定**（m_parameters），本来就没有自己的槽；这里只钉住
        // 「它没有被错写成同名私有槽」这一条可观察事实。
        check(f.storage.readIntByName(QStringLiteral("FIX_U"), {0}, defScope) == 0,
              QString("3) 标量形参 FIX_U 没有被错写成私有槽（得到 %1）")
                  .arg(f.storage.readIntByName(QStringLiteral("FIX_U"), {0}, defScope)));
        check(f.globalInt(QStringLiteral("FN_CALLED")) == 1,
              "3) 式中调用 FN_TARGET() 确实执行到了函数体");
        check(f.globalInt(QStringLiteral("D2_A_SEEN")) == 9
                  && f.globalInt(QStringLiteral("D2_V_SEEN")) == 40,
              "3) 部分实参 + 其余默认值（FIX_A=9, FIX_V:1=40）各自到位");
        check(f.storage.readIntByName(QStringLiteral("FIX_V"), {1}, def2Scope) == 40,
              "3) DEF_TARGET2 的私有 FIX_V:1 == 40");
        check(f.globalInt(QStringLiteral("D3_V_SEEN")) == 55,
              QString("3) 式中调用的默认值 FIX_V:1 = 55（得到 %1）")
                  .arg(f.globalInt(QStringLiteral("D3_V_SEEN"))));
        check(f.storage.readIntByName(QStringLiteral("FIX_V"), {1}, fnScope) == 55,
              "3) FN_TARGET 的私有 FIX_V:1 == 55");
        check(f.storage.getGlobalInt1DRaw(QStringLiteral("FIX_U"), 0) == 0
                  && f.storage.getGlobalInt1DRaw(QStringLiteral("FIX_V"), 1) == 0,
              "3) 默认值没有创建同名裸全局槽 FIX_U / FIX_V");
    }

    // =====================================================================
    qDebug() << "\n4) REF 别名：目标裸名 + 被调段同名私有变量，不得改道";
    {
        Fixture f;
        const QString headerFile = QStringLiteral("scope4.ERH");
        const QStringList header = {
            QStringLiteral("#DIM RG, 3"),
            QStringLiteral("#DIMS RGS, 3")
        };
        check(f.loadHeader(headerFile, header), "4) 头文件（广域 RG / RGS）");
        const QString file = QStringLiteral("scope4.ERB");
        const QStringList src = {
            QStringLiteral("@MAIN"),
            QStringLiteral("RG:0 = 5"),
            QStringLiteral("RGS:0 '= \"global\""),
            QStringLiteral("CALL REF_TARGET, RG, RGS"),
            QStringLiteral("IF RG:0 == 77"),
            QStringLiteral("  M_REF_G = 1"),
            QStringLiteral("ENDIF"),
            QStringLiteral("IF RGS:0 == \"through-ref\""),
            QStringLiteral("  M_REF_GS = 1"),
            QStringLiteral("ENDIF"),
            QStringLiteral("RETURN"),
            QStringLiteral("@REF_TARGET(FIX_P, PS)"),
            QStringLiteral("#DIM REF FIX_P"),
            QStringLiteral("#DIMS REF PS"),
            QStringLiteral("#DIM PRIVATE_RG, 3"),
            QStringLiteral("#DIMS PRIVATE_RGS, 3"),
            QStringLiteral("FIX_P:0 = 77"),
            QStringLiteral("PS:0 '= \"through-ref\""),
            QStringLiteral("IF FIX_P:0 == 77"),
            QStringLiteral("  T_REF_P = 1"),
            QStringLiteral("ENDIF"),
            QStringLiteral("IF PS:0 == \"through-ref\""),
            QStringLiteral("  T_REF_PS = 1"),
            QStringLiteral("ENDIF"),
            QStringLiteral("PRIVATE_RG:0 = 500"),
            QStringLiteral("PRIVATE_RGS:0 '= \"private\""),
            QStringLiteral("RETURN")
        };
        check(f.load(file, src, QStringLiteral("MAIN")), "4) 装载");
        check(f.run() == ExecState::Halt, "4) 脚本结束");
        const eravar::ScopeId calleeScope = f.scopeOf(src, QStringLiteral("REF_TARGET"), file);

        check(f.globalInt(QStringLiteral("M_REF_G")) == 1,
              QString("4) 经 REF 写入的是广域 RG:0 = 77（得到 %1）")
                  .arg(f.globalInt(QStringLiteral("RG"), 0)));
        check(f.globalInt(QStringLiteral("M_REF_GS")) == 1,
              QString("4) 经 REF 写入的是广域 RGS:0 == \"through-ref\"（得到 \"%1\"）")
                  .arg(f.storage.getGlobalStr1DRaw(QStringLiteral("RGS"), 0)));
        check(f.globalInt(QStringLiteral("T_REF_P")) == 1,
              QString("4) 段内经别名读回 FIX_P:0 == 77（得到 %1）")
                  .arg(f.storage.readIntByName(QStringLiteral("FIX_P"), {0}, calleeScope)));
        check(f.globalInt(QStringLiteral("T_REF_PS")) == 1,
              "4) 段内经别名读回 PS:0 == \"through-ref\"");
        check(f.storage.readIntByName(QStringLiteral("PRIVATE_RG"), {0}, calleeScope) == 500,
              QString("4) 被调段同名**私有** RG:0 只受段内语句影响（== 500，得到 %1）")
                  .arg(f.storage.readIntByName(QStringLiteral("PRIVATE_RG"), {0}, calleeScope)));
        check(f.storage.getStringSlot(QStringLiteral("PRIVATE_RGS"), {0}, calleeScope).text
                  == QStringLiteral("private"),
              "4) 被调段同名**私有** RGS:0 == \"private\"");
        check(f.globalInt(QStringLiteral("RG"), 0) == 77,
              QString("4) 广域 RG:0 仍是 77（得到 %1）")
                  .arg(f.globalInt(QStringLiteral("RG"), 0)));
        check(f.storage.getGlobalStr1DRaw(QStringLiteral("RGS"), 0)
                  == QStringLiteral("through-ref"),
              "4) 广域 RGS:0 仍是 \"through-ref\"");
    }

    // =====================================================================
    qDebug() << "\n5) 三层嵌套：每层读到自己那份同名私有变量";
    {
        Fixture f;
        const QString file = QStringLiteral("scope5.ERB");
        const QStringList src = {
            QStringLiteral("@MAIN"),
            QStringLiteral("#DIM FIX_N, 3"),
            QStringLiteral("#DIMS NS, 3"),
            QStringLiteral("FIX_N:0 = 1"),
            QStringLiteral("NS:0 '= \"one\""),
            QStringLiteral("CALL MID, 2, \"two\""),
            QStringLiteral("M_AFTER_N = FIX_N:0"),
            QStringLiteral("IF NS:0 == \"one\""),
            QStringLiteral("  M_AFTER_NS = 1"),
            QStringLiteral("ENDIF"),
            QStringLiteral("RETURN"),
            QStringLiteral("@MID(FIX_N:0, NS:0)"),
            QStringLiteral("#DIM FIX_N, 3"),
            QStringLiteral("#DIMS NS, 3"),
            QStringLiteral("D_MID_N = FIX_N:0"),
            QStringLiteral("IF NS:0 == \"two\""),
            QStringLiteral("  D_MID_NS = 1"),
            QStringLiteral("ENDIF"),
            QStringLiteral("CALL LEAF, 3, \"three\""),
            QStringLiteral("L_MID_N = FIX_N:0"),
            QStringLiteral("IF NS:0 == \"two\""),
            QStringLiteral("  L_MID_NS = 1"),
            QStringLiteral("ENDIF"),
            QStringLiteral("RETURN"),
            QStringLiteral("@LEAF(FIX_N:0, NS:0)"),
            QStringLiteral("#DIM FIX_N, 3"),
            QStringLiteral("#DIMS NS, 3"),
            QStringLiteral("D_LEAF_N = FIX_N:0"),
            QStringLiteral("IF NS:0 == \"three\""),
            QStringLiteral("  D_LEAF_NS = 1"),
            QStringLiteral("ENDIF"),
            QStringLiteral("FIX_N:0 = 30"),
            QStringLiteral("NS:0 '= \"leaf\""),
            QStringLiteral("RETURN")
        };
        check(f.load(file, src, QStringLiteral("MAIN")), "5) 装载");
        check(f.run() == ExecState::Halt, "5) 脚本结束");
        const eravar::ScopeId leafScope = f.scopeOf(src, QStringLiteral("LEAF"), file);

        check(f.globalInt(QStringLiteral("D_MID_N")) == 2
                  && f.globalInt(QStringLiteral("D_MID_NS")) == 1,
              "5) mid 读到自己那份（FIX_N=2, NS=\"two\"）");
        check(f.globalInt(QStringLiteral("D_LEAF_N")) == 3
                  && f.globalInt(QStringLiteral("D_LEAF_NS")) == 1,
              "5) leaf 读到自己那份（FIX_N=3, NS=\"three\"）");
        check(f.globalInt(QStringLiteral("L_MID_N")) == 2
                  && f.globalInt(QStringLiteral("L_MID_NS")) == 1,
              QString("5) leaf 返回后 mid 仍读到 2 / \"two\"（得到 %1）")
                  .arg(f.globalInt(QStringLiteral("L_MID_N"))));
        check(f.globalInt(QStringLiteral("M_AFTER_N")) == 1
                  && f.globalInt(QStringLiteral("M_AFTER_NS")) == 1,
              "5) 回到 MAIN 后仍是 1 / \"one\"");
        check(f.storage.readIntByName(QStringLiteral("FIX_N"), {0}, leafScope) == 30,
              "5) leaf 的私有 FIX_N:0 被自己写成 30（不是 3，也不是 1）");
        check(f.storage.getGlobalInt1DRaw(QStringLiteral("FIX_N"), 0) == 0
                  && f.storage.getStringSlotRaw(QStringLiteral("NS"), {0}).text.isEmpty(),
              "5) 三层调用没有创建裸全局槽 FIX_N / NS");
    }

    // =====================================================================
    qDebug() << "\n6) REF 写路径：别名写入落到 REF 目标（与读路径对照）";
    {
        Fixture f;
        const QString headerFile = QStringLiteral("scope6.ERH");
        const QStringList header = {QStringLiteral("#DIM GQ, 3")};
        check(f.loadHeader(headerFile, header), "6) 头文件（广域 GQ）");
        const QString file = QStringLiteral("scope6.ERB");
        const QStringList src = {
            QStringLiteral("@MAIN"),
            QStringLiteral("GQ:0 = 1"),
            QStringLiteral("CALL W_TARGET, GQ"),
            QStringLiteral("W_AFTER = GQ:0"),
            QStringLiteral("RETURN"),
            QStringLiteral("@W_TARGET(FIX_Q)"),
            QStringLiteral("#DIM REF FIX_Q"),
            QStringLiteral("FIX_Q:0 = 42"),
            QStringLiteral("RETURN")
        };
        check(f.load(file, src, QStringLiteral("MAIN")), "6) 装载");
        check(f.run() == ExecState::Halt, "6) 脚本结束");
        // 写侧证据：形参名 FIX_Q 不是槽名 —— 它只是指向广域 GQ 的别名。
        check(f.globalInt(QStringLiteral("GQ"), 0) == 42,
              QString("6) 段内 `FIX_Q:0 = 42` 落到 REF 目标广域 GQ:0（得到 %1）")
                  .arg(f.globalInt(QStringLiteral("GQ"), 0)));
        check(f.globalInt(QStringLiteral("W_AFTER")) == 42,
              "6) 回到调用者后读到 REF 写入的值（读写同一目标）");
        check(f.storage.getGlobalInt1DRaw(QStringLiteral("FIX_Q"), 0) == 0,
              QString("6) 写路径没有创建形参名的裸全局槽 FIX_Q（得到 %1）")
                  .arg(f.storage.getGlobalInt1DRaw(QStringLiteral("FIX_Q"), 0)));
    }

    // =====================================================================
    qDebug() << "\n7) 角色字符串经求值器路径（直接 / 经 REF 别名）读得到";
    {
        Fixture f;
        f.storage.addChara(0);
        f.storage.setCharaStr(QStringLiteral("CSTR"), 0, 0, QStringLiteral("chara-text"));
        check(f.storage.getCharaStr(QStringLiteral("CSTR"), 0, 0) == QStringLiteral("chara-text"),
              "7) 前置：CSTR:0:0 已写入（直接读回）");
        const QString headerFile = QStringLiteral("scope7.ERH");
        const QStringList header = {
            QStringLiteral("#DIMS DIRECT, 2"),
            QStringLiteral("#DIMS VIA_REF, 2")
        };
        check(f.loadHeader(headerFile, header), "7) 头文件（广域 DIRECT / VIA_REF）");
        const QString file = QStringLiteral("scope7.ERB");
        const QStringList src = {
            QStringLiteral("@MAIN"),
            QStringLiteral("DIRECT '= CSTR:0:0"),
            QStringLiteral("CALL R_TARGET, CSTR"),
            QStringLiteral("RETURN"),
            QStringLiteral("@R_TARGET(PS)"),
            QStringLiteral("#DIMS REF PS"),
            QStringLiteral("VIA_REF '= PS:0"),
            QStringLiteral("RETURN")
        };
        check(f.load(file, src, QStringLiteral("MAIN")), "7) 装载");
        check(f.run() == ExecState::Halt, "7) 脚本结束");
        // 角色字符串的「角色号 + 元素」定位不在扁平字符串容器里 —— 任何把它
        // 当普通扁平槽（GlobalStr）的读法在这里都会得到空串。
        check(f.storage.getGlobalStr1DInCurrentFrame(QStringLiteral("DIRECT"), 0) == QStringLiteral("chara-text"),
              QString("7) 直接经求值器读 CSTR:0:0（得到 \"%1\"）")
                  .arg(f.storage.getGlobalStr1DInCurrentFrame(QStringLiteral("DIRECT"), 0)));
        check(f.storage.getGlobalStr1DInCurrentFrame(QStringLiteral("VIA_REF"), 0) == QStringLiteral("chara-text"),
              QString("7) 经 REF 别名读同一角色字符串（得到 \"%1\"）")
                  .arg(f.storage.getGlobalStr1DInCurrentFrame(QStringLiteral("VIA_REF"), 0)));
    }

    // =====================================================================
    qDebug() << "\n8) 顺序无关：bindArguments 先于 enterCall，元素形参仍写进被调段";
    {
        // 「谁是当前帧」不再是形参绑定的前提。这里用测试开关把
        // enterCall 挪到 bindArguments 之后，两次运行（正常 / 颠倒）必须
        // 得到**完全相同**的观察值。只观察元素形参 / 默认值 / 省略实参
        //（标量形参走帧内 LocalContext，本来就随帧切换，不属本命题）。
        const QString file = QStringLiteral("scope8.ERB");
        const QStringList src = {
            QStringLiteral("@MAIN"),
            QStringLiteral("#DIM FIX_S, 3"),
            QStringLiteral("#DIMS SS, 3"),
            QStringLiteral("#DIM FIX_V, 3"),
            QStringLiteral("#DIM FIX_W, 2, 3"),
            QStringLiteral("FIX_S:0 = 1"),
            QStringLiteral("SS:0 '= \"main\""),
            QStringLiteral("FIX_V:0 = 2"),
            QStringLiteral("FIX_W:0:1 = 3"),
            QStringLiteral("CALL MID, 7, \"seven\", 8, 9"),
            QStringLiteral("CALL DEFS"),
            QStringLiteral("O_AFTER_S = FIX_S:0"),
            QStringLiteral("IF SS:0 == \"main\""),
            QStringLiteral("  O_AFTER_SS = 1"),
            QStringLiteral("ENDIF"),
            QStringLiteral("O_AFTER_V = FIX_V:0"),
            QStringLiteral("O_AFTER_W = FIX_W:0:1"),
            QStringLiteral("RETURN"),
            QStringLiteral("@MID(FIX_S:0, SS:0, FIX_V:0, FIX_W:0:1)"),
            QStringLiteral("#DIM FIX_S, 3"),
            QStringLiteral("#DIMS SS, 3"),
            QStringLiteral("#DIM FIX_V, 3"),
            QStringLiteral("#DIM FIX_W, 2, 3"),
            QStringLiteral("O_MID_S = FIX_S:0"),
            QStringLiteral("IF SS:0 == \"seven\""),
            QStringLiteral("  O_MID_SS = 1"),
            QStringLiteral("ENDIF"),
            QStringLiteral("O_MID_V = FIX_V:0"),
            QStringLiteral("O_MID_W = FIX_W:0:1"),
            QStringLiteral("CALL LEAF, 11, \"eleven\""),
            QStringLiteral("RETURN"),
            QStringLiteral("@LEAF(FIX_S:0, SS:0)"),
            QStringLiteral("#DIM FIX_S, 3"),
            QStringLiteral("#DIMS SS, 3"),
            QStringLiteral("O_LEAF_S = FIX_S:0"),
            QStringLiteral("IF SS:0 == \"eleven\""),
            QStringLiteral("  O_LEAF_SS = 1"),
            QStringLiteral("ENDIF"),
            QStringLiteral("RETURN"),
            QStringLiteral("@DEFS(FIX_V:0 = 42, FIX_W:0:1 = 43)"),
            QStringLiteral("#DIM FIX_V, 3"),
            QStringLiteral("#DIM FIX_W, 2, 3"),
            QStringLiteral("O_DEF_V = FIX_V:0"),
            QStringLiteral("O_DEF_W = FIX_W:0:1"),
            QStringLiteral("RETURN")
        };
        struct Observed {
            qint64 midS = -1, midSS = -1, midV = -1, midW = -1;
            qint64 leafS = -1, leafSS = -1;
            qint64 defV = -1, defW = -1;
            qint64 afterS = -1, afterSS = -1, afterV = -1, afterW = -1;
        };
        auto observe = [&](bool reorder, bool& loaded) {
            Fixture f;
            f.runner.setTestBindBeforeEnter(reorder);
            loaded = f.load(file, src, QStringLiteral("MAIN"));
            Observed o;
            if (!loaded) return o;
            f.run();
            o.midS = f.globalInt(QStringLiteral("O_MID_S"));
            o.midSS = f.globalInt(QStringLiteral("O_MID_SS"));
            o.midV = f.globalInt(QStringLiteral("O_MID_V"));
            o.midW = f.globalInt(QStringLiteral("O_MID_W"));
            o.leafS = f.globalInt(QStringLiteral("O_LEAF_S"));
            o.leafSS = f.globalInt(QStringLiteral("O_LEAF_SS"));
            o.defV = f.globalInt(QStringLiteral("O_DEF_V"));
            o.defW = f.globalInt(QStringLiteral("O_DEF_W"));
            o.afterS = f.globalInt(QStringLiteral("O_AFTER_S"));
            o.afterSS = f.globalInt(QStringLiteral("O_AFTER_SS"));
            o.afterV = f.globalInt(QStringLiteral("O_AFTER_V"));
            o.afterW = f.globalInt(QStringLiteral("O_AFTER_W"));
            return o;
        };
        bool loaded = false;
        const Observed normal = observe(false, loaded);
        check(loaded, "8) 正常顺序装载");
        check(normal.midS == 7 && normal.midSS == 1 && normal.midV == 8 && normal.midW == 9,
              QString("8) 正常顺序：MID 的元素形参 FIX_S=%1 SS=%2 FIX_V=%3 FIX_W=%4")
                  .arg(normal.midS).arg(normal.midSS).arg(normal.midV).arg(normal.midW));
        check(normal.leafS == 11 && normal.leafSS == 1,
              "8) 正常顺序：嵌套 LEAF 的元素形参");
        check(normal.defV == 42 && normal.defW == 43,
              QString("8) 正常顺序：省略实参 + 元素形参默认值 FIX_V=%1 FIX_W=%2")
                  .arg(normal.defV).arg(normal.defW));

        const Observed reordered = observe(true, loaded);
        check(loaded, "8) 颠倒顺序装载");
        check(reordered.midS == 7 && reordered.midSS == 1 && reordered.midV == 8
                  && reordered.midW == 9,
              QString("8) 颠倒顺序：MID 的元素形参仍写进被调段 FIX_S=%1 SS=%2 FIX_V=%3 FIX_W=%4")
                  .arg(reordered.midS).arg(reordered.midSS).arg(reordered.midV).arg(reordered.midW));
        check(reordered.leafS == 11 && reordered.leafSS == 1,
              QString("8) 颠倒顺序：嵌套两层仍各自到位 LEAF FIX_S=%1 SS=%2")
                  .arg(reordered.leafS).arg(reordered.leafSS));
        check(reordered.defV == 42 && reordered.defW == 43,
              QString("8) 颠倒顺序：省略实参 + 默认值仍写进被调段 FIX_V=%1 FIX_W=%2")
                  .arg(reordered.defV).arg(reordered.defW));
        check(reordered.afterS == 1 && reordered.afterSS == 1 && reordered.afterV == 2
                  && reordered.afterW == 3,
              QString("8) 颠倒顺序：调用者同名私有变量未被改写 FIX_S=%1 SS=%2 FIX_V=%3 FIX_W=%4")
                  .arg(reordered.afterS).arg(reordered.afterSS).arg(reordered.afterV)
                  .arg(reordered.afterW));
        check(reordered.midS == normal.midS && reordered.midSS == normal.midSS
                  && reordered.midV == normal.midV && reordered.midW == normal.midW
                  && reordered.leafS == normal.leafS && reordered.leafSS == normal.leafSS
                  && reordered.defV == normal.defV && reordered.defW == normal.defW,
              "8) 两种顺序的观察值逐项相同（顺序无关）");
    }

    // =====================================================================
    qDebug() << "\n================================";
    qDebug().noquote() << "断言数:" << g_assertions;
    if (g_failures == 0) qDebug() << "ALL PASS";
    else qDebug() << g_failures << "FAILURE(FIX_S)";
    return g_failures == 0 ? 0 : 1;
}
} // namespace

// ===========================================================================
// 原 test_bind_defaults.cpp
// ===========================================================================
namespace bind_defaults {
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
// test_bind_defaults.cpp —— 元素形参的**默认值**：两条绑定路径必须同一语义
//
// 元素形参（`@F(FIX_A:0)` / `@F(FIX_A:0:1)`）的实参绑定在 script_runner.cpp 里有**两份**
// 实现，分别服务两种调用形态：
//
//   · 语句 `CALL F, …`        -> ScriptRunner::bindArguments / 内部 bindOne
//   · 表达式内调用 `F(…)`      -> ScriptRunner::invokeUserFunction / bindDefault
//
// 同一件事两份实现就会有「其中一份缺一半」。这里钉住的契约是**两路一致**：
// 同一个 `@F(SS:0 = "x")`，`CALL F` 与式子里的 `F()` 读到的形参值必须相同；
// 而且都必须是声明里的默认值，既不是空串、也不是整数化的 "0"。
//
// 覆盖（每组的 CALL 路径与式子路径成对出现，核心断言是成对相等）：
//   1. 字符串元素形参 `SS:0 = "x"`   —— 省略实参取默认值；两路结果相同
//   2. 同一形参**给实参**时实参覆盖默认值（两路）；再次省略仍回到默认值
//   3. 整型元素形参 `FIX_V:0 = 40` 同款（只修串不丢整）
//   4. 多维字符串元素形参 `FIX_A:0:1 = "md"`（下标不得被塌缩成 FIX_A:0）
//   5. 无默认值 + 省略实参 -> 空串（不凭空造值、不读到大域同名变量）
//   6. 默认值的文本形态：含中文、含空格、空串 `""`（空串不得整数化成 "0"）
//   7. 写入位置：默认值落在**被调段**的私有元素上（显式段身份），调用者的同名
//      私有元素不受影响 —— 上一刀「作用域永远是参数」的形状。
//   9. 非零 2D/3D 元素的显式段存储身份；脚本读回行为已由组48覆盖。
//      污染后重调，直接核对被调段目标、邻居与调用者的独立存储。
//
// 观测点：默认值由被调段自己的语句读回（`G_*_SEEN '= SS:0`）写入大域观测变量，
// 另有「按显式段身份直接读存储槽」的写侧证据。两条路径的观测值直接比较。
// ---------------------------------------------------------------------------



static int g_failures = 0;
static int g_assertions = 0;

static void check(bool cond, const QString& what) {
    ++g_assertions;
    if (cond) qDebug().noquote() << "  [ok ]" << what;
    else { std::fprintf(stderr, "[FAIL] %s\n", qPrintable(what)); ++g_failures; }
}

static QList<LogicalLine> buildLines(EraParseTable& table, const QStringList& src,
                                     const QString& file) {
    const AstResolver resolve = [&table](const QString& e) { return table.expressionAst(e); };
    QList<LogicalLine> out;
    for (int i = 0; i < src.size(); ++i)
        out.append(AstBuilder::build(src.at(i), ScriptPosition(file, i, 0), resolve));
    return out;
}

// 段身份文本 = (脚本名, 段起点行)。测试侧按脚本源码里的 @标签 行号算出来
// —— 生产代码不做这种映射（运行期一律读行上的 scopeKey）。
static QString segmentKeyOf(const QStringList& src, const QString& label,
                            const QString& file) {
    for (int i = 0; i < src.size(); ++i) {
        QString line = src.at(i).trimmed();
        if (!line.startsWith(QLatin1Char('@'))) continue;
        line.remove(0, 1);
        int cut = line.size();
        for (int k = 0; k < line.size(); ++k) {
            const QChar c = line.at(k);
            if (c == QLatin1Char('(') || c == QLatin1Char(',') || c.isSpace()) { cut = k; break; }
        }
        if (line.left(cut).compare(label, Qt::CaseInsensitive) == 0)
            return eravar::segmentKeyText(file, i);
    }
    return QString();
}

// 观测用的**大域**字符串变量声明（每组的 CALL / 式子两路各一个槽）。
// 显式声明而不是靠「未声明赋值」：字符串侧的装载期校验比整数侧严，
// 观测点必须是确定存在的大域槽，否则「读不到」会与「没写」混为一谈。
static const QStringList kObserverHeader = {
    QStringLiteral("#DIMS OBS_G1_CALL_SEEN, 2"),
    QStringLiteral("#DIMS OBS_G1_EXPR_SEEN, 2"),
    QStringLiteral("#DIMS OBS_G2_CALL_SEEN, 2"),
    QStringLiteral("#DIMS OBS_G2_EXPR_SEEN, 2"),
    QStringLiteral("#DIMS OBS_G2_CALL_GIVEN, 2"),
    QStringLiteral("#DIMS OBS_G2_EXPR_GIVEN, 2"),
    QStringLiteral("#DIMS OBS_G2_EXPR_OMIT2, 2"),
    QStringLiteral("#DIMS OBS_G4_CALL_SEEN, 2"),
    QStringLiteral("#DIMS OBS_G4_EXPR_SEEN, 2"),
    QStringLiteral("#DIMS OBS_G4_CALL_GIVEN, 2"),
    QStringLiteral("#DIMS OBS_G4_EXPR_GIVEN, 2"),
    QStringLiteral("#DIMS OBS_G4_EXPR_OMIT2, 2"),
    QStringLiteral("#DIMS OBS_G5_CALL_SEEN, 2"),
    QStringLiteral("#DIMS OBS_G5_EXPR_SEEN, 2"),
    QStringLiteral("#DIMS G6_CALL_CJK, 2"),
    QStringLiteral("#DIMS OBS_G6_EXPR_CJK, 2"),
    QStringLiteral("#DIMS G6_CALL_EMPTY, 2"),
    QStringLiteral("#DIMS OBS_G6_EXPR_EMPTY, 2"),
    QStringLiteral("#DIMS OBS_G7_CALL_SEEN, 2"),
    QStringLiteral("#DIMS OBS_G7_EXPR_SEEN, 2"),
    QStringLiteral("#DIMS OBS_G8_OMIT_MSG, 2"),
    QStringLiteral("#DIMS OBS_G8_GIVEN_MSG, 2"),
    // 组 5 的「大域同名变量」：被调段的私有同名元素不得读到它
    QStringLiteral("#DIMS GLOBAL_NSTR, 3")
};

// 一个装载好的脚本 + 引擎全套（与 test_scope_plumbing 的夹具同形）。
struct Fixture {
    VariableStorage storage;
    ProcessState state;
    EraParseTable table;
    ExpressionEvaluator evaluator;
    ExecutionEngine engine;
    ScriptRunner runner;

    Fixture()
        : table(&state), engine(&storage, nullptr),
          runner(&table, &engine, &state, &storage) {
        table.setExpressionEvaluator(&evaluator);
        table.setVariableStorage(&storage);
        engine.setParseTable(&table);
        engine.setExpressionEvaluator(&evaluator);
        runner.setExpressionEvaluator(&evaluator);
        runner.setStepLimit(200000);
    }

    bool loadHeader(const QString& file, const QStringList& src) {
        return table.loadScript(file, buildLines(table, src, file), /*isHeaderFile=*/true);
    }

    bool load(const QString& file, const QStringList& src, const QString& entry) {
        if (!loadHeader(QStringLiteral("bind_defaults.ERH"), kObserverHeader)) return false;
        const bool ok = table.loadScript(file, buildLines(table, src, file));
        if (!ok) return false;
        table.setEntryPoint(entry);
        table.markLoadComplete();
        return true;
    }

    ExecState run() { return runner.runToCompletion(); }

    qint64 globalInt(const QString& name) const {
        return storage.getGlobalInt1DInCurrentFrame(name, 0);
    }
    // 大域字符串观测槽：显式段身份 = kGlobalScope（不读「谁是当前帧」）
    QString globalStr(const QString& name) const {
        return storage.getStringSlot(name, {0}, eravar::kGlobalScope).text;
    }
    // 被调段的私有元素：显式段身份直读存储槽
    QString calleeStr(const QString& var, const QList<int>& indices,
                      const QStringList& src, const QString& label, const QString& file) {
        return storage.getStringSlot(var, indices, scopeOf(src, label, file)).text;
    }
    qint64 calleeInt(const QString& var, const QList<int>& indices,
                     const QStringList& src, const QString& label, const QString& file) {
        return storage.readIntByName(var, indices, scopeOf(src, label, file));
    }
    eravar::ScopeId scopeOf(const QStringList& src, const QString& label,
                            const QString& file) {
        return eravar::internName(segmentKeyOf(src, label, file));
    }
};

int run_bind_defaults(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);

    qDebug() << "Element-parameter defaults: statement CALL vs expression call";
    qDebug() << "===========================================================";

    // =====================================================================
    qDebug() << "\n1) 核心：`@F(SS:0 = \"x\")` 两条绑定路径结果相同";
    {
        Fixture f;
        const QString file = QStringLiteral("bind1.ERB");
        const QStringList src = {
            QStringLiteral("@MAIN"),
            QStringLiteral("CALL G1_CALL"),                 // 语句 CALL，省略实参
            QStringLiteral("OBS_G1_LEN = STRLENS(G1_FN())"),    // 表达式内调用，省略实参
            QStringLiteral("RETURN"),
            QStringLiteral("@G1_CALL(SS:0 = \"x\")"),
            QStringLiteral("#DIMS SS, 3"),
            QStringLiteral("OBS_G1_CALL_SEEN '= SS:0"),
            QStringLiteral("RETURN"),
            QStringLiteral("@G1_FN(SS:0 = \"x\")"),
            QStringLiteral("#FUNCTIONS"),
            QStringLiteral("#DIMS SS, 3"),
            QStringLiteral("OBS_G1_EXPR_SEEN '= SS:0"),
            QStringLiteral("RETURNF SS:0")
        };
        check(f.load(file, src, QStringLiteral("MAIN")), "1) 装载");
        check(f.run() == ExecState::Halt, "1) 脚本结束");

        const QString callSeen = f.globalStr(QStringLiteral("OBS_G1_CALL_SEEN"));
        const QString exprSeen = f.globalStr(QStringLiteral("OBS_G1_EXPR_SEEN"));
        check(callSeen == QStringLiteral("x"),
              QString("1) 语句 CALL 省略实参 -> SS:0 == 默认值 \"x\"（得到 \"%1\"）").arg(callSeen));
        check(exprSeen == QStringLiteral("x"),
              QString("1) 式子调用省略实参 -> SS:0 == 默认值 \"x\"（得到 \"%1\"）").arg(exprSeen));
        // 本刀的核心断言：同一份声明、同一个省略实参，两路必须给出同一结果。
        check(callSeen == exprSeen,
              QString("1) 【核心】两条绑定路径结果相同（CALL=\"%1\" / 式子=\"%2\"）")
                  .arg(callSeen, exprSeen));
        check(f.globalInt(QStringLiteral("OBS_G1_LEN")) == 1,
              QString("1) 式子调用的默认值同样到了返回路径（STRLENS == %1）")
                  .arg(f.globalInt(QStringLiteral("OBS_G1_LEN"))));
        check(f.calleeStr(QStringLiteral("SS"), {0}, src, QStringLiteral("G1_CALL"), file)
                  == QStringLiteral("x"),
              "1) 写侧：G1_CALL 段私有 SS:0 == \"x\"（显式段身份直读）");
        check(f.calleeStr(QStringLiteral("SS"), {0}, src, QStringLiteral("G1_FN"), file)
                  == QStringLiteral("x"),
              "1) 写侧：G1_FN 段私有 SS:0 == \"x\"（显式段身份直读）");
        check(f.storage.getStringSlotRaw(QStringLiteral("SS"), {0}).text.isEmpty(),
              QString("1) 没有创建同名裸全局槽 SS（得到 \"%1\"）")
                  .arg(f.storage.getStringSlotRaw(QStringLiteral("SS"), {0}).text));
    }

    // =====================================================================
    qDebug() << "\n2) 字符串元素形参：省略取默认值、给实参覆盖默认值（两路）";
    {
        Fixture f;
        const QString file = QStringLiteral("bind2.ERB");
        const QStringList src = {
            QStringLiteral("@MAIN"),
            QStringLiteral("CALL G2_CALL"),                  // 省略 -> "x"
            QStringLiteral("CALL G2_CALL_GIVEN, \"y\""),     // 给实参 -> "y"
            QStringLiteral("OBS_G2_A = STRLENS(G2_FN())"),       // 省略 -> "x"
            QStringLiteral("OBS_G2_B = STRLENS(G2_FN_GIVEN(\"yy\"))"),  // 给实参 -> "yy"
            QStringLiteral("OBS_G2_C = STRLENS(G2_FN_OMIT2())"),         // 再省略 -> "x"
            QStringLiteral("RETURN"),
            QStringLiteral("@G2_CALL(SS:0 = \"x\")"),
            QStringLiteral("#DIMS SS, 3"),
            QStringLiteral("OBS_G2_CALL_SEEN '= SS:0"),
            QStringLiteral("RETURN"),
            QStringLiteral("@G2_CALL_GIVEN(SS:0 = \"x\")"),
            QStringLiteral("#DIMS SS, 3"),
            QStringLiteral("OBS_G2_CALL_GIVEN '= SS:0"),
            QStringLiteral("RETURN"),
            QStringLiteral("@G2_FN(SS:0 = \"x\")"),
            QStringLiteral("#FUNCTIONS"),
            QStringLiteral("#DIMS SS, 3"),
            QStringLiteral("OBS_G2_EXPR_SEEN '= SS:0"),
            QStringLiteral("RETURNF SS:0"),
            QStringLiteral("@G2_FN_GIVEN(SS:0 = \"x\")"),
            QStringLiteral("#FUNCTIONS"),
            QStringLiteral("#DIMS SS, 3"),
            QStringLiteral("OBS_G2_EXPR_GIVEN '= SS:0"),
            QStringLiteral("RETURNF SS:0"),
            QStringLiteral("@G2_FN_OMIT2(SS:0 = \"x\")"),
            QStringLiteral("#FUNCTIONS"),
            QStringLiteral("#DIMS SS, 3"),
            QStringLiteral("OBS_G2_EXPR_OMIT2 '= SS:0"),
            QStringLiteral("RETURNF SS:0")
        };
        check(f.load(file, src, QStringLiteral("MAIN")), "2) 装载");
        check(f.run() == ExecState::Halt, "2) 脚本结束");

        const QString callOmit = f.globalStr(QStringLiteral("OBS_G2_CALL_SEEN"));
        const QString exprOmit = f.globalStr(QStringLiteral("OBS_G2_EXPR_SEEN"));
        const QString callGiven = f.globalStr(QStringLiteral("OBS_G2_CALL_GIVEN"));
        const QString exprGiven = f.globalStr(QStringLiteral("OBS_G2_EXPR_GIVEN"));
        check(callOmit == QStringLiteral("x") && exprOmit == QStringLiteral("x"),
              QString("2) 省略实参两路都取默认值 \"x\"（CALL=\"%1\" / 式子=\"%2\"）")
                  .arg(callOmit, exprOmit));
        check(callOmit == exprOmit, "2) 省略实参：两路结果相同");
        check(callGiven == QStringLiteral("y"),
              QString("2) 语句 CALL 给实参覆盖默认值（得到 \"%1\"）").arg(callGiven));
        check(exprGiven == QStringLiteral("yy"),
              QString("2) 式子调用给实参覆盖默认值（得到 \"%1\"）").arg(exprGiven));
        check(f.globalInt(QStringLiteral("OBS_G2_A")) == 1
                  && f.globalInt(QStringLiteral("OBS_G2_B")) == 2
                  && f.globalInt(QStringLiteral("OBS_G2_C")) == 1,
              QString("2) 式子调用返回值长度 省略=%1 / 实参=%2 / 再省略=%3")
                  .arg(f.globalInt(QStringLiteral("OBS_G2_A")))
                  .arg(f.globalInt(QStringLiteral("OBS_G2_B")))
                  .arg(f.globalInt(QStringLiteral("OBS_G2_C"))));
        check(f.calleeStr(QStringLiteral("SS"), {0}, src, QStringLiteral("G2_FN_GIVEN"), file)
                  == QStringLiteral("yy"),
              "2) 写侧：G2_FN_GIVEN 段私有 SS:0 == \"yy\"（实参覆盖，显式段身份）");
        check(f.globalStr(QStringLiteral("OBS_G2_EXPR_OMIT2")) == QStringLiteral("x"),
              QString("2) 再次省略实参仍回到默认值（得到 \"%1\"）")
                  .arg(f.globalStr(QStringLiteral("OBS_G2_EXPR_OMIT2"))));
    }

    // =====================================================================
    qDebug() << "\n3) 整型元素形参 `FIX_V:0 = 40` 同款（防止只修串丢整）";
    {
        Fixture f;
        const QString file = QStringLiteral("bind3.ERB");
        const QStringList src = {
            QStringLiteral("@MAIN"),
            QStringLiteral("CALL G3_CALL"),
            QStringLiteral("CALL G3_CALL_GIVEN, 8"),
            QStringLiteral("OBS_G3_A = G3_FN()"),
            QStringLiteral("OBS_G3_B = G3_FN_GIVEN(9)"),
            QStringLiteral("OBS_G3_C = G3_FN_OMIT2()"),
            QStringLiteral("RETURN"),
            QStringLiteral("@G3_CALL(FIX_V:0 = 40)"),
            QStringLiteral("#DIM FIX_V, 3"),
            QStringLiteral("OBS_G3_CALL_SEEN = FIX_V:0"),
            QStringLiteral("RETURN"),
            QStringLiteral("@G3_CALL_GIVEN(FIX_V:0 = 40)"),
            QStringLiteral("#DIM FIX_V, 3"),
            QStringLiteral("OBS_G3_CALL_GIVEN = FIX_V:0"),
            QStringLiteral("RETURN"),
            QStringLiteral("@G3_FN(FIX_V:0 = 40)"),
            QStringLiteral("#FUNCTION"),
            QStringLiteral("#DIM FIX_V, 3"),
            QStringLiteral("OBS_G3_EXPR_SEEN = FIX_V:0"),
            QStringLiteral("RETURNF FIX_V:0"),
            QStringLiteral("@G3_FN_GIVEN(FIX_V:0 = 40)"),
            QStringLiteral("#FUNCTION"),
            QStringLiteral("#DIM FIX_V, 3"),
            QStringLiteral("OBS_G3_EXPR_GIVEN = FIX_V:0"),
            QStringLiteral("RETURNF FIX_V:0"),
            QStringLiteral("@G3_FN_OMIT2(FIX_V:0 = 40)"),
            QStringLiteral("#FUNCTION"),
            QStringLiteral("#DIM FIX_V, 3"),
            QStringLiteral("OBS_G3_EXPR_OMIT2 = FIX_V:0"),
            QStringLiteral("RETURNF FIX_V:0")
        };
        check(f.load(file, src, QStringLiteral("MAIN")), "3) 装载");
        check(f.run() == ExecState::Halt, "3) 脚本结束");

        const qint64 callOmit = f.globalInt(QStringLiteral("OBS_G3_CALL_SEEN"));
        const qint64 exprOmit = f.globalInt(QStringLiteral("OBS_G3_EXPR_SEEN"));
        check(callOmit == 40 && exprOmit == 40,
              QString("3) 省略实参两路都取默认值 40（CALL=%1 / 式子=%2）")
                  .arg(callOmit).arg(exprOmit));
        check(callOmit == exprOmit, "3) 省略实参：两路结果相同（整数）");
        check(f.globalInt(QStringLiteral("OBS_G3_CALL_GIVEN")) == 8,
              QString("3) 语句 CALL 给实参覆盖默认值（得到 %1）")
                  .arg(f.globalInt(QStringLiteral("OBS_G3_CALL_GIVEN"))));
        check(f.globalInt(QStringLiteral("OBS_G3_EXPR_GIVEN")) == 9,
              QString("3) 式子调用给实参覆盖默认值（得到 %1）")
                  .arg(f.globalInt(QStringLiteral("OBS_G3_EXPR_GIVEN"))));
        check(f.globalInt(QStringLiteral("OBS_G3_A")) == 40 && f.globalInt(QStringLiteral("OBS_G3_B")) == 9
                  && f.globalInt(QStringLiteral("OBS_G3_C")) == 40,
              QString("3) 式子调用返回值 省略=%1 / 实参=%2 / 再省略=%3")
                  .arg(f.globalInt(QStringLiteral("OBS_G3_A")))
                  .arg(f.globalInt(QStringLiteral("OBS_G3_B")))
                  .arg(f.globalInt(QStringLiteral("OBS_G3_C"))));
        check(f.calleeInt(QStringLiteral("FIX_V"), {0}, src, QStringLiteral("G3_FN"), file) == 40,
              "3) 写侧：G3_FN 段私有 FIX_V:0 == 40（显式段身份）");
        check(f.globalInt(QStringLiteral("OBS_G3_EXPR_OMIT2")) == 40,
              QString("3) 再次省略实参仍回到默认值 40（得到 %1）")
                  .arg(f.globalInt(QStringLiteral("OBS_G3_EXPR_OMIT2"))));
    }

    // =====================================================================
    qDebug() << "\n4) 多维字符串元素形参 `MX:0:1 = \"md\"`（下标不得被塌缩）";
    {
        Fixture f;
        const QString file = QStringLiteral("bind4.ERB");
        const QStringList src = {
            QStringLiteral("@MAIN"),
            QStringLiteral("CALL G4_CALL"),
            QStringLiteral("CALL G4_CALL_GIVEN, \"zz\""),
            QStringLiteral("OBS_G4_A = STRLENS(G4_FN())"),
            QStringLiteral("OBS_G4_B = STRLENS(G4_FN_GIVEN(\"yy\"))"),
            QStringLiteral("OBS_G4_C = STRLENS(G4_FN_OMIT2())"),
            QStringLiteral("RETURN"),
            QStringLiteral("@G4_CALL(MX:0:1 = \"md\")"),
            QStringLiteral("#DIMS MX, 2, 3"),
            QStringLiteral("OBS_G4_CALL_SEEN '= MX:0:1"),
            QStringLiteral("RETURN"),
            QStringLiteral("@G4_CALL_GIVEN(MX:0:1 = \"md\")"),
            QStringLiteral("#DIMS MX, 2, 3"),
            QStringLiteral("OBS_G4_CALL_GIVEN '= MX:0:1"),
            QStringLiteral("RETURN"),
            QStringLiteral("@G4_FN(MX:0:1 = \"md\")"),
            QStringLiteral("#FUNCTIONS"),
            QStringLiteral("#DIMS MX, 2, 3"),
            QStringLiteral("OBS_G4_EXPR_SEEN '= MX:0:1"),
            QStringLiteral("RETURNF MX:0:1"),
            QStringLiteral("@G4_FN_GIVEN(MX:0:1 = \"md\")"),
            QStringLiteral("#FUNCTIONS"),
            QStringLiteral("#DIMS MX, 2, 3"),
            QStringLiteral("OBS_G4_EXPR_GIVEN '= MX:0:1"),
            QStringLiteral("RETURNF MX:0:1"),
            QStringLiteral("@G4_FN_OMIT2(MX:0:1 = \"md\")"),
            QStringLiteral("#FUNCTIONS"),
            QStringLiteral("#DIMS MX, 2, 3"),
            QStringLiteral("OBS_G4_EXPR_OMIT2 '= MX:0:1"),
            QStringLiteral("RETURNF MX:0:1")
        };
        check(f.load(file, src, QStringLiteral("MAIN")), "4) 装载");
        check(f.run() == ExecState::Halt, "4) 脚本结束");

        const QString callOmit = f.globalStr(QStringLiteral("OBS_G4_CALL_SEEN"));
        const QString exprOmit = f.globalStr(QStringLiteral("OBS_G4_EXPR_SEEN"));
        check(callOmit == QStringLiteral("md") && exprOmit == QStringLiteral("md"),
              QString("4) 省略实参两路都取默认值 \"md\"（CALL=\"%1\" / 式子=\"%2\"）")
                  .arg(callOmit, exprOmit));
        check(callOmit == exprOmit, "4) 省略实参：两路结果相同（多维）");
        check(f.globalStr(QStringLiteral("OBS_G4_CALL_GIVEN")) == QStringLiteral("zz"),
              QString("4) 语句 CALL 给实参覆盖（得到 \"%1\"）")
                  .arg(f.globalStr(QStringLiteral("OBS_G4_CALL_GIVEN"))));
        check(f.globalStr(QStringLiteral("OBS_G4_EXPR_GIVEN")) == QStringLiteral("yy"),
              QString("4) 式子调用给实参覆盖（得到 \"%1\"）")
                  .arg(f.globalStr(QStringLiteral("OBS_G4_EXPR_GIVEN"))));
        check(f.globalStr(QStringLiteral("OBS_G4_EXPR_OMIT2")) == QStringLiteral("md"),
              QString("4) 再次省略实参仍回到默认值 \"md\"（得到 \"%1\"）")
                  .arg(f.globalStr(QStringLiteral("OBS_G4_EXPR_OMIT2"))));
        check(f.globalInt(QStringLiteral("OBS_G4_A")) == 2 && f.globalInt(QStringLiteral("OBS_G4_B")) == 2
                  && f.globalInt(QStringLiteral("OBS_G4_C")) == 2,
              QString("4) 返回值长度 省略=%1 / 实参=%2 / 再省略=%3")
                  .arg(f.globalInt(QStringLiteral("OBS_G4_A")))
                  .arg(f.globalInt(QStringLiteral("OBS_G4_B")))
                  .arg(f.globalInt(QStringLiteral("OBS_G4_C"))));
        const eravar::ScopeId fnScope = f.scopeOf(src, QStringLiteral("G4_FN"), file);
        check(f.storage.getStringSlot(QStringLiteral("MX"), {0, 1}, fnScope).text
                  == QStringLiteral("md"),
              "4) 写侧：G4_FN 段私有 MX:0:1 == \"md\"");
        check(f.storage.getStringSlot(QStringLiteral("MX"), {0, 0}, fnScope).text.isEmpty(),
              "4) 下标未被塌缩：G4_FN 段私有 MX:0:0 仍为空");
    }

    // =====================================================================
    qDebug() << "\n5) 无默认值 + 省略实参 -> 空串（不凭空造值、不读同名大域）";
    {
        Fixture f;
        const QString file = QStringLiteral("bind5.ERB");
        const QStringList src = {
            QStringLiteral("@MAIN"),
            QStringLiteral("GLOBAL_NSTR:0 '= \"stale-global\""),   // 同名大域变量有残值
            QStringLiteral("CALL G5_CALL"),
            QStringLiteral("OBS_G5_LEN = STRLENS(G5_FN())"),
            QStringLiteral("RETURN"),
            QStringLiteral("@G5_CALL(NSTR:0)"),
            QStringLiteral("#DIMS NSTR, 3"),               // 被调段同名私有元素
            QStringLiteral("OBS_G5_CALL_SEEN '= NSTR:0"),
            QStringLiteral("RETURN"),
            QStringLiteral("@G5_FN(NSTR:0)"),
            QStringLiteral("#FUNCTIONS"),
            QStringLiteral("#DIMS NSTR, 3"),
            QStringLiteral("OBS_G5_EXPR_SEEN '= NSTR:0"),
            QStringLiteral("RETURNF NSTR:0")
        };
        check(f.load(file, src, QStringLiteral("MAIN")), "5) 装载");
        check(f.run() == ExecState::Halt, "5) 脚本结束");

        const QString callSeen = f.globalStr(QStringLiteral("OBS_G5_CALL_SEEN"));
        const QString exprSeen = f.globalStr(QStringLiteral("OBS_G5_EXPR_SEEN"));
        check(callSeen.isEmpty(),
              QString("5) 语句 CALL 无默认值 + 省略 -> 空串（得到 \"%1\"）").arg(callSeen));
        check(exprSeen.isEmpty(),
              QString("5) 式子调用无默认值 + 省略 -> 空串（得到 \"%1\"）").arg(exprSeen));
        check(callSeen == exprSeen, "5) 无默认值：两路结果相同");
        check(f.globalInt(QStringLiteral("OBS_G5_LEN")) == 0,
              QString("5) 式子返回值长度 == 0（得到 %1）")
                  .arg(f.globalInt(QStringLiteral("OBS_G5_LEN"))));
        check(f.storage.getStringSlot(QStringLiteral("GLOBAL_NSTR"), {0}, eravar::kGlobalScope).text
                  == QStringLiteral("stale-global"),
              "5) 同名大域变量仍是 \"stale-global\"（没有读到/写到大域）");
    }

    // =====================================================================
    qDebug() << "\n6) 默认值文本：含中文 / 含空格 / 空串 \"\"（不得整数化成 \"0\"）";
    {
        Fixture f;
        const QString file = QStringLiteral("bind6.ERB");
        const QStringList src = {
            QStringLiteral("@MAIN"),
            QStringLiteral("CALL G6_CALL_CJK"),
            QStringLiteral("CALL G6_CALL_EMPTY"),
            // STRLENS 按「语言编码的字节数」计（C# LangManager.GetStrlenLang），
            // 含中文时用 STRLENSU 数码元，断言才与语言编码无关。
            QStringLiteral("OBS_G6_A = STRLENSU(G6_FN_CJK())"),
            QStringLiteral("OBS_G6_B = STRLENSU(G6_FN_EMPTY())"),
            QStringLiteral("RETURN"),
            QStringLiteral("@G6_CALL_CJK(FIX_A:0 = \"中文 值\")"),
            QStringLiteral("#DIMS FIX_A, 3"),
            QStringLiteral("G6_CALL_CJK '= FIX_A:0"),
            QStringLiteral("RETURN"),
            QStringLiteral("@G6_CALL_EMPTY(FIX_A:0 = \"\")"),
            QStringLiteral("#DIMS FIX_A, 3"),
            QStringLiteral("G6_CALL_EMPTY '= FIX_A:0"),
            QStringLiteral("RETURN"),
            QStringLiteral("@G6_FN_CJK(FIX_A:0 = \"中文 值\")"),
            QStringLiteral("#FUNCTIONS"),
            QStringLiteral("#DIMS FIX_A, 3"),
            QStringLiteral("OBS_G6_EXPR_CJK '= FIX_A:0"),
            QStringLiteral("RETURNF FIX_A:0"),
            QStringLiteral("@G6_FN_EMPTY(FIX_A:0 = \"\")"),
            QStringLiteral("#FUNCTIONS"),
            QStringLiteral("#DIMS FIX_A, 3"),
            QStringLiteral("OBS_G6_EXPR_EMPTY '= FIX_A:0"),
            QStringLiteral("RETURNF FIX_A:0")
        };
        check(f.load(file, src, QStringLiteral("MAIN")), "6) 装载");
        check(f.run() == ExecState::Halt, "6) 脚本结束");

        const QString callCjk = f.globalStr(QStringLiteral("G6_CALL_CJK"));
        const QString exprCjk = f.globalStr(QStringLiteral("OBS_G6_EXPR_CJK"));
        check(callCjk == QStringLiteral("中文 值") && exprCjk == QStringLiteral("中文 值"),
              QString("6) 含中文+空格的默认值两路一致（CALL=\"%1\" / 式子=\"%2\"）")
                  .arg(callCjk, exprCjk));
        check(f.globalInt(QStringLiteral("OBS_G6_A")) == 4,
              QString("6) 中文默认值长度 4 码元（得到 %1）")
                  .arg(f.globalInt(QStringLiteral("OBS_G6_A"))));

        const QString callEmpty = f.globalStr(QStringLiteral("G6_CALL_EMPTY"));
        const QString exprEmpty = f.globalStr(QStringLiteral("OBS_G6_EXPR_EMPTY"));
        check(callEmpty.isEmpty(),
              QString("6) 空串默认值：语句 CALL 得到空串（得到 \"%1\"，整数化会得到 \"0\"）")
                  .arg(callEmpty));
        check(exprEmpty.isEmpty(),
              QString("6) 空串默认值：式子调用得到空串（得到 \"%1\"）").arg(exprEmpty));
        check(callEmpty == exprEmpty, "6) 空串默认值：两路结果相同");
        check(f.globalInt(QStringLiteral("OBS_G6_B")) == 0,
              QString("6) 空串默认值返回长度 == 0（得到 %1）")
                  .arg(f.globalInt(QStringLiteral("OBS_G6_B"))));
    }

    // =====================================================================
    qDebug() << "\n7) 写入位置：默认值落在被调段私有元素，调用者同名私有不受影响";
    {
        Fixture f;
        const QString file = QStringLiteral("bind7.ERB");
        const QStringList src = {
            QStringLiteral("@MAIN"),
            QStringLiteral("#DIMS SS, 3"),
            QStringLiteral("SS:0 '= \"main-own\""),
            QStringLiteral("CALL G7_CALL"),
            QStringLiteral("OBS_G7_LEN = STRLENS(G7_FN())"),
            QStringLiteral("IF SS:0 == \"main-own\""),
            QStringLiteral("  OBS_G7_MAIN_KEPT = 1"),
            QStringLiteral("ENDIF"),
            QStringLiteral("RETURN"),
            QStringLiteral("@G7_CALL(SS:0 = \"x\")"),
            QStringLiteral("#DIMS SS, 3"),
            QStringLiteral("OBS_G7_CALL_SEEN '= SS:0"),
            QStringLiteral("RETURN"),
            QStringLiteral("@G7_FN(SS:0 = \"x\")"),
            QStringLiteral("#FUNCTIONS"),
            QStringLiteral("#DIMS SS, 3"),
            QStringLiteral("OBS_G7_EXPR_SEEN '= SS:0"),
            QStringLiteral("RETURNF SS:0")
        };
        check(f.load(file, src, QStringLiteral("MAIN")), "7) 装载");
        check(f.run() == ExecState::Halt, "7) 脚本结束");

        const QString callSeen = f.globalStr(QStringLiteral("OBS_G7_CALL_SEEN"));
        const QString exprSeen = f.globalStr(QStringLiteral("OBS_G7_EXPR_SEEN"));
        check(callSeen == QStringLiteral("x") && exprSeen == QStringLiteral("x"),
              QString("7) 两路都读到默认值 \"x\"（CALL=\"%1\" / 式子=\"%2\"）")
                  .arg(callSeen, exprSeen));
        check(callSeen == exprSeen, "7) 两路结果相同");
        check(f.globalInt(QStringLiteral("OBS_G7_MAIN_KEPT")) == 1,
              QString("7) 调用者私有 SS:0 未被默认值改写（得到 OBS_G7_MAIN_KEPT=%1）")
                  .arg(f.globalInt(QStringLiteral("OBS_G7_MAIN_KEPT"))));
        check(f.calleeStr(QStringLiteral("SS"), {0}, src, QStringLiteral("G7_CALL"), file)
                  == QStringLiteral("x")
                  && f.calleeStr(QStringLiteral("SS"), {0}, src, QStringLiteral("G7_FN"), file)
                         == QStringLiteral("x"),
              "7) 写侧：两个被调段的私有 SS:0 都是 \"x\"（显式段身份）");
        check(f.calleeStr(QStringLiteral("SS"), {0}, src, QStringLiteral("MAIN"), file)
                  == QStringLiteral("main-own"),
              "7) 写侧：MAIN 段私有 SS:0 仍是 \"main-own\"");
        check(f.storage.getStringSlotRaw(QStringLiteral("SS"), {0}).text.isEmpty(),
              "7) 没有创建同名裸全局槽 SS");
    }


    // =====================================================================
    qDebug() << "\n8) eraTW 真实形状：末尾 `ARGS:1 = \"\"` 的省略实参";
    {
        // eraTW/ERB/COMMON.ERB:574 `@RECOVER_PERMIL(ARG,回復割合,ARGS,回復速度の影響,ARGS:1="")`
        // 把 ARGS:1 原样转交 @RECOVER，后者用 `ARGS:1 == ""` 判断「要不要打提示」
        //（552 行：小额回复 + 无自定义文案 -> 直接 RETURN）。旧实现把省略的空串
        // 缺省值整数化成 "0"，这个判断恒为假 —— 每次小额回复都会弹出带「（0）」的提示。
        Fixture f;
        const QString file = QStringLiteral("bind8.ERB");
        const QStringList src = {
            QStringLiteral("@MAIN"),
            QStringLiteral("CALL G8_OMIT, 0, 50, \"体力\", 1"),                 // 末尾省略
            QStringLiteral("CALL G8_GIVEN, 0, 50, \"体力\", 1, \"カスタム\""),  // 显式给
            QStringLiteral("RETURN"),
            QStringLiteral("@G8_OMIT(ARG, 回復割合, ARGS, 回復速度の影響, ARGS:1 = \"\")"),
            QStringLiteral("#DIM 回復割合"),
            QStringLiteral("#DIM 回復速度の影響"),
            QStringLiteral("OBS_G8_OMIT_MSG '= ARGS:1"),
            QStringLiteral("OBS_G8_TAKEN = 0"),
            QStringLiteral("IF ARGS:1 == \"\""),
            QStringLiteral("  OBS_G8_TAKEN = 1"),
            QStringLiteral("ENDIF"),
            QStringLiteral("RETURN"),
            QStringLiteral("@G8_GIVEN(ARG, 回復割合, ARGS, 回復速度の影響, ARGS:1 = \"\")"),
            QStringLiteral("#DIM 回復割合"),
            QStringLiteral("#DIM 回復速度の影響"),
            QStringLiteral("OBS_G8_GIVEN_MSG '= ARGS:1"),
            QStringLiteral("RETURN")
        };
        check(f.load(file, src, QStringLiteral("MAIN")), "8) 装载");
        check(f.run() == ExecState::Halt, "8) 脚本结束");

        const QString omitMsg = f.globalStr(QStringLiteral("OBS_G8_OMIT_MSG"));
        check(omitMsg.isEmpty(),
              QString("8) 省略末尾实参 -> ARGS:1 是空串（得到 \"%1\"，整数化会得到 \"0\"）")
                  .arg(omitMsg));
        check(f.globalInt(QStringLiteral("OBS_G8_TAKEN")) == 1,
              QString("8) `ARGS:1 == \"\"` 分支被走到（得到 OBS_G8_TAKEN=%1）")
                  .arg(f.globalInt(QStringLiteral("OBS_G8_TAKEN"))));
        check(f.globalStr(QStringLiteral("OBS_G8_GIVEN_MSG")) == QStringLiteral("カスタム"),
              QString("8) 显式给的第 5 个实参覆盖空串缺省值（得到 \"%1\"）")
                  .arg(f.globalStr(QStringLiteral("OBS_G8_GIVEN_MSG"))));
    }

    // =====================================================================
    // 组48覆盖16种组合的实参/空位/省略读回；这里只保留显式段身份的存储检查。
    qDebug() << "\n9) 非零 2D/3D 元素：显式段身份的存储隔离";
    for (const bool stringElement : {false, true}) {
        for (const int rank : {2, 3}) {
            for (const bool expressionCall : {false, true}) {
                for (const bool withDefault : {false, true}) {
                    Fixture f;
                    const QString context = QStringLiteral("9) %1D %2 %3 %4")
                        .arg(rank)
                        .arg(stringElement ? QStringLiteral("字符串") : QStringLiteral("整数"))
                        .arg(expressionCall ? QStringLiteral("式中调用") : QStringLiteral("CALL"))
                        .arg(withDefault ? QStringLiteral("有默认值") : QStringLiteral("无默认值"));
                    const QString file = QStringLiteral("bind9.ERB");
                    const QString variable = QStringLiteral("MD");
                    const QList<int> indices = rank == 2 ? QList<int>{1, 2} : QList<int>{1, 2, 3};
                    const QList<int> neighbor = rank == 2 ? QList<int>{1, 0} : QList<int>{1, 2, 0};
                    const QString target = rank == 2 ? QStringLiteral("MD:1:2") : QStringLiteral("MD:1:2:3");
                    const QString other = rank == 2 ? QStringLiteral("MD:1:0") : QStringLiteral("MD:1:2:0");
                    const QString declaration = (stringElement ? QStringLiteral("#DIMS MD, 3, 4")
                                                               : QStringLiteral("#DIM MD, 3, 4"))
                        + (rank == 3 ? QStringLiteral(", 5") : QString());
                    const QString assignment = stringElement ? QStringLiteral(" '= ") : QStringLiteral(" = ");
                    const QString poison = stringElement ? QStringLiteral("\"stale\"") : QStringLiteral("99");
                    const QString sentinel = stringElement ? QStringLiteral("\"neighbor\"") : QStringLiteral("17");
                    const QString initial = stringElement ? QStringLiteral("\"caller\"") : QStringLiteral("901");
                    const QString defaultValue = stringElement ? QStringLiteral("\"md\"") : QStringLiteral("40");
                    const QString first = stringElement ? QStringLiteral("\"given\"") : QStringLiteral("71");
                    const QString again = stringElement ? QStringLiteral("\"again\"") : QStringLiteral("81");
                    // 第 0、3 次调用污染目标；后续空位必须覆盖残值。
                    // 第 1 次是中间显式空位，第 2、4 次只给观测序号，省略尾部实参。
                    QStringList src = {QStringLiteral("@MAIN"), declaration,
                                       target + assignment + initial};
                    const QStringList actuals = {
                        QStringLiteral("0, ") + first,
                        QStringLiteral("1, , 9"),
                        QStringLiteral("2"),
                        QStringLiteral("3, ") + again,
                        QStringLiteral("4")
                    };
                    for (const QString& actual : actuals) {
                        src.append(expressionCall
                            ? QStringLiteral("OBS_MD_RESULT = BIND_MD(") + actual + QLatin1Char(')')
                            : QStringLiteral("CALL BIND_MD, ") + actual);
                    }
                    src.append(QStringLiteral("RETURN"));
                    src.append(QStringLiteral("@BIND_MD(ARG:0, ") + target
                        + (withDefault ? QStringLiteral(" = ") + defaultValue : QString())
                        + QStringLiteral(", ARG:1 = 9)"));
                    if (expressionCall) src.append(QStringLiteral("#FUNCTION"));
                    src.append(declaration);
                    src.append(QStringLiteral("IF ARG:0 == 0 || ARG:0 == 3"));
                    src.append(target + assignment + poison);
                    src.append(other + assignment + sentinel);
                    src.append(QStringLiteral("ENDIF"));
                    src.append(expressionCall ? QStringLiteral("RETURNF 1") : QStringLiteral("RETURN"));
                    if (!f.load(file, src, QStringLiteral("MAIN"))) {
                        check(false, context + QStringLiteral(" 装载"));
                        continue;
                    }
                    check(f.run() == ExecState::Halt, context + QStringLiteral(" 脚本结束"));
                    const auto scope = f.scopeOf(src, QStringLiteral("BIND_MD"), file);
                    if (stringElement) {
                        check(f.storage.getStringSlot(variable, indices, scope).text
                                  == (withDefault ? QStringLiteral("md") : QString()),
                              context + QStringLiteral(" 写侧：最终目标恢复默认值/空串"));
                        check(f.storage.getStringSlot(variable, neighbor, scope).text == QStringLiteral("neighbor"),
                              context + QStringLiteral(" 邻居未被错误清空"));
                        check(f.calleeStr(variable, indices, src, QStringLiteral("MAIN"), file)
                                  == QStringLiteral("caller"),
                              context + QStringLiteral(" 调用者同名数组未被改写"));
                    } else {
                        check(f.storage.readIntByName(variable, indices, scope) == (withDefault ? 40 : 0),
                              context + QStringLiteral(" 写侧：最终目标恢复默认值/零"));
                        check(f.storage.readIntByName(variable, neighbor, scope) == 17,
                              context + QStringLiteral(" 邻居未被错误清零"));
                        check(f.calleeInt(variable, indices, src, QStringLiteral("MAIN"), file) == 901,
                              context + QStringLiteral(" 调用者同名数组未被改写"));
                    }
                }
            }
        }
    }

    // =====================================================================
    qDebug() << "\n================================";
    qDebug().noquote() << "断言数:" << g_assertions;
    if (g_failures == 0) qDebug() << "ALL PASS";
    else qDebug() << g_failures << "FAILURE(S)";
    return g_failures == 0 ? 0 : 1;
}
} // namespace

// ===========================================================================
// 原 test_private_scope_table.cpp
// ===========================================================================
namespace private_scope_table {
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
// test_private_scope_table.cpp
//
// 私有作用域名表：**装载期建表 == 运行期旧表**。
//
// 旧实现（VariableStorage::setPrivateScope）在第一次进入某函数时，按调用方
// 传进来的名字表构建「名字 -> FUNC\x1fNAME」；新实现由声明（VariableTable 的
// Local 声明）在装载收尾一次性建好并 install 给存储层。
//
// 本测试锁定以下语义：
//   1. 两条路径对同一 (函数, 名字) 得到的存储键**逐字节相同**（含大小写规范化）；
//   2. 运行期写进去的值，在旧路径算出的键下也能读到（值没有搬到别的槽位）；
//   3. 安装后 setPrivateScope 的 names 参数被忽略（空名字表也能解析私有名），
//      但安装前仍按旧行为建表（测试的手工路径不崩）；REF 形参语义不变。
//   4. RESULT / RESULTS 始终是全局共享槽；私有整数 / 字符串仅对应 scope 可见。
// ---------------------------------------------------------------------------



[[maybe_unused]] static QString scopeKeyOfFunction(const VariableTable& vt, const QString& function) {
    for (const VariableDecl& d : vt.declarations()) {
        if (!d.scopeKey.isEmpty() && d.function.compare(function, Qt::CaseInsensitive) == 0)
            return d.scopeKey;
    }
    return QString();
}

static int g_failures = 0;

// 测试侧：函数名 -> 段身份文本（声明表是唯一事实来源；同名第二份取第一份）。
// 生产代码不做这种映射：运行期一律读行上的 scopeKey。

static void check(bool cond, const QString& what) {
    if (cond) qDebug().noquote() << "  [ok ]" << what;
    else { qDebug().noquote() << "  [FAIL]" << what; ++g_failures; }
}

static QList<LogicalLine> buildLines(EraParseTable& table, const QStringList& source) {
    QList<LogicalLine> out;
    for (int i = 0; i < source.size(); ++i) {
        out.append(AstBuilder::build(source.at(i), ScriptPosition("private.ERB", i, 0),
            [&table](const QString& text) { return table.expressionAst(text); }));
    }
    return out;
}

int run_private_scope_table(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);
    qDebug() << "Private scope name table: load-time == runtime(legacy)";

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
    runner.setStepLimit(100000);

    // 装载前用名字 id 走旧路径；装载后用**段身份** id（下面 markLoadComplete 后重绑）。
    eravar::ScopeId firstScope = eravar::internName(QStringLiteral("FIRST"));
    eravar::ScopeId secondScope = eravar::internName(QStringLiteral("SECOND"));

    // ---- 1) 安装前：旧路径仍可用（测试手工 setPrivateScope 的入口） ----
    qDebug() << "\n1) 安装前的旧路径";
    check(!storage.privateScopeTableInstalled(), "fresh storage: load-time table not installed");
    check(storage.storageName(QStringLiteral("ALPHA"), firstScope) == QStringLiteral("ALPHA"),
          "no table yet: private name resolves to the bare key");
    storage.setPrivateScope(eravar::internName(QStringLiteral("FIRST")),
                            {QStringLiteral("ALPHA"), QStringLiteral("GHOST")});
    check(!storage.privateScopeTableInstalled(), "manual setPrivateScope does not mark the table installed");
    // 这是一个**合成的**作用域 id（文本 "FIRST"，不是任何函数段）：只为验证
    // 「安装前的 setPrivateScope 仍按调用方名字表建表」。键文本仍经唯一构造点。
    check(storage.storageName(QStringLiteral("ALPHA"), firstScope) ==
              eravar::makePrivateStorageKey(QStringLiteral("FIRST"), QStringLiteral("ALPHA")),
          "pre-install manual setPrivateScope builds the legacy table");

    // ---- 2) 装载 + 收尾（安装点 = finalizeBindings 末尾） ----
    qDebug() << "\n2) 装载收尾安装";
    const QStringList source = {
        QStringLiteral("@MAIN"),
        QStringLiteral("#DIM ARR, 3"),
        QStringLiteral("ARR:1 = 7"),
        QStringLiteral("CALL FIRST"),
        QStringLiteral("CALL SECOND"),
        QStringLiteral("CALL TAKE(ARR)"),
        QStringLiteral("RETURN"),
        QStringLiteral("@FIRST"),
        QStringLiteral("#DIM ALPHA"),
        QStringLiteral("#DIMS BETA"),
        QStringLiteral("ALPHA = 11"),
        QStringLiteral("BETA '= \"aaa\""),
        QStringLiteral("RETURN"),
        QStringLiteral("@SECOND"),
        QStringLiteral("#DIM ALPHA"),
        QStringLiteral("#DIM TWO, 2, 2"),
        QStringLiteral("ALPHA = 22"),
        QStringLiteral("RETURN"),
        QStringLiteral("@TAKE(FIX_A)"),
        QStringLiteral("#DIM REF FIX_A, 0"),
        QStringLiteral("CHECK = FIX_A:1"),
        QStringLiteral("RETURN")
    };
    check(table.loadScript(QStringLiteral("private"), buildLines(table, source)), "loadScript");
    table.setEntryPoint(QStringLiteral("MAIN"));
    table.markLoadComplete();
    // 运行期身份 = 段身份 (脚本名, 段起点)：id 由同一个文本 intern 得到。
    const QString firstKey = scopeKeyOfFunction(table.variableTable(), QStringLiteral("FIRST"));
    firstScope = eravar::internName(firstKey);
    secondScope = eravar::internName(scopeKeyOfFunction(table.variableTable(), QStringLiteral("SECOND")));
    check(storage.privateScopeTableInstalled(), "markLoadComplete installs the load-time table");
    check(runner.runToCompletion() == ExecState::Halt, "script completes");

    // ---- 3) 安装后 names 参数被忽略（单一真相 = 声明） ----
    qDebug() << "\n3) 安装后 setPrivateScope 只记录当前帧";
    storage.setPrivateScope(firstScope, {});   // 空名字表
    check(storage.storageName(QStringLiteral("ALPHA"), firstScope) ==
              eravar::makePrivateStorageKey(firstKey, QStringLiteral("ALPHA")),
          "installed table: empty names list still resolves FIRST/ALPHA");
    check(storage.getGlobalInt1DInCurrentFrame(QStringLiteral("ALPHA"), 0) == 11,
          "FIRST/ALPHA == 11 (written by the frame that ran with the load-time table)");
    check(storage.getStringSlotInCurrentFrame(QStringLiteral("BETA"), {}).text == QStringLiteral("aaa"),
          "FIRST/BETA == \"aaa\"");
    // 安装前手工塞进去的 GHOST 不在声明里 -> 安装整表替换后不再有映射。
    check(storage.storageName(QStringLiteral("GHOST"), firstScope) == QStringLiteral("GHOST"),
          "pre-install manual-only name GHOST is dropped by the installed table");
    storage.setPrivateScope(secondScope, {});
    check(storage.getGlobalInt1DInCurrentFrame(QStringLiteral("ALPHA"), 0) == 22,
          "SECOND/ALPHA == 22 (same name, own private slot)");
    check(storage.storageName(QStringLiteral("ALPHA"), firstScope) !=
              storage.storageName(QStringLiteral("ALPHA"), secondScope),
          "cross-function same-name privates get distinct storage keys");
    check(storage.getGlobalInt1DInCurrentFrame(QStringLiteral("CHECK"), 0) == 7,
          "REF formal still aliases the caller array (#DIM REF FIX_A, 0 -> ARR:1 == 7)");

    // ---- 4) 装载期表 == 旧路径重建的表（逐项） ----
    qDebug() << "\n4) 装载期表 == 运行期旧表（逐项）";
    const VariableTable& vt = table.variableTable();
    int compared = 0;
    int mismatched = 0;
    const QStringList functions = {QStringLiteral("MAIN"), QStringLiteral("FIRST"),
                                   QStringLiteral("SECOND"), QStringLiteral("TAKE")};
    for (const QString& function : functions) {
        // 旧路径：一个干净的存储对象，按调用方（ScriptRunner 同款）名字表建表。
        VariableStorage legacy;
        const QString scopeKey = scopeKeyOfFunction(vt, function);
        legacy.setPrivateScope(eravar::internName(scopeKey), vt.localNamesOfRef(scopeKey));
        const eravar::ScopeId scope = eravar::internName(scopeKey);
        int declared = 0;
        for (const VariableDecl& decl : vt.localsOf(scopeKey)) {
            if (decl.isConst) continue;
            ++declared;
            const QString keyOld = legacy.storageName(decl.name, scope);
            const QString keyNew = storage.storageName(decl.name, scope);
            ++compared;
            if (keyOld != keyNew) {
                ++mismatched;
                qCritical().noquote() << "  MISMATCH" << function << decl.name
                                      << "old=" << keyOld << "new=" << keyNew;
            }
        }
        check(declared > 0, QStringLiteral("%1 declares private variables (%2)").arg(function).arg(declared));
    }
    check(mismatched == 0 && compared >= 4,
          QStringLiteral("old vs load-time table: %1 keys compared, %2 mismatches")
              .arg(compared).arg(mismatched));

    // 负向：一个函数里没声明的名字在另一函数作用域内仍是裸名（两边一致）。
    VariableStorage legacyFirst;
    const QString secondKey = scopeKeyOfFunction(vt, QStringLiteral("SECOND"));
    legacyFirst.setPrivateScope(eravar::internName(secondKey), vt.localNamesOfRef(secondKey));
    check(legacyFirst.storageName(QStringLiteral("BETA"), secondScope) ==
              storage.storageName(QStringLiteral("BETA"), secondScope),
          "name declared only in FIRST stays bare in SECOND (both paths agree)");

    // 值也对齐：旧路径算出的键在安装后的存储上读得到运行期写入的值。
    VariableStorage legacyValues;
    // 旧路径与装载期表用**同一个段身份**（id 不是函数名）：只有名字来源不同。
    legacyValues.setPrivateScope(firstScope, vt.localNamesOfRef(firstKey));
    const QString legacyAlphaKey = legacyValues.storageName(QStringLiteral("ALPHA"), firstScope);
    check(storage.getGlobalInt1DInCurrentFrame(legacyAlphaKey, 0) == 11,
          "value written at runtime is readable under the legacy-computed key");

    // ---- 5) RESETDATA 不能把装载期名表一起清掉 ----
    // resetForNewGame 会 purge 私有存储键（数据回默认），名表是**装载期元数据**，
    // 必须留下 —— 否则安装标记还为 true 而表已空，所有私有名静默退化成裸名。
    qDebug() << "\n5) RESETDATA 之后名表仍在";
    storage.resetForNewGame();
    check(storage.privateScopeTableInstalled(), "resetForNewGame keeps the table installed");
    storage.setPrivateScope(firstScope, {});
    check(storage.storageName(QStringLiteral("ALPHA"), firstScope) ==
              eravar::makePrivateStorageKey(firstKey, QStringLiteral("ALPHA")),
          "private name still resolves after resetForNewGame");
    check(storage.getGlobalInt1DInCurrentFrame(QStringLiteral("ALPHA"), 0) == 0,
          "private value is back to its declared default after resetForNewGame");

    // ---- 6) RESULT / RESULTS 是全局槽，不能误归入函数私有作用域 ----
    qDebug() << "\n6) RESULT / RESULTS 全局共享，私有整数 / 字符串不泄露";
    {
        VariableStorage resultStorage;
        for (int i = 0; i < 3; ++i) {
            check(resultStorage.getGlobalInt1D(QStringLiteral("RESULT"), i, eravar::kGlobalScope) == 0,
                  QStringLiteral("fresh global RESULT:%1 == 0").arg(i));
            check(resultStorage.getGlobalStr1D(QStringLiteral("RESULTS"), i, eravar::kGlobalScope).isEmpty(),
                  QStringLiteral("fresh global RESULTS:%1 is empty").arg(i));
        }

        ProcessState resultState;
        EraParseTable resultTable(&resultState);
        ExecutionEngine resultEngine(&resultStorage, nullptr);
        ExpressionEvaluator resultEvaluator;
        resultEngine.setParseTable(&resultTable);
        resultEngine.setExpressionEvaluator(&resultEvaluator);
        resultTable.setExpressionEvaluator(&resultEvaluator);
        resultTable.setVariableStorage(&resultStorage);
        ScriptRunner resultRunner(&resultTable, &resultEngine, &resultState, &resultStorage);
        resultRunner.setExpressionEvaluator(&resultEvaluator);
        resultRunner.setStepLimit(100000);

        // 普通 RETURN 会写 RESULT；显式返回已有的三个槽，避免裸 RETURN
        // 清零 RESULT:0。RETURNF 的返回值与 RESULT / RESULTS 全局副作用分开验证。
        const QStringList resultSource = {
            QStringLiteral("@RESULT_MAIN"),
            QStringLiteral("#DIM PRIVATE_INT"),
            QStringLiteral("#DIMS PRIVATE_STR"),
            QStringLiteral("#DIM SEEN_INT, 6"),
            QStringLiteral("#DIMS SEEN_STR, 6"),
            QStringLiteral("#DIMS METHOD_RETURN"),
            QStringLiteral("PRIVATE_INT = 101"),
            QStringLiteral("PRIVATE_STR '= \"main-private\""),
            QStringLiteral("CALL RESULT_WRITER"),
            QStringLiteral("SEEN_INT:0 = RESULT:0"),
            QStringLiteral("SEEN_INT:1 = RESULT:1"),
            QStringLiteral("SEEN_INT:2 = RESULT:2"),
            QStringLiteral("SEEN_STR:0 '= RESULTS:0"),
            QStringLiteral("SEEN_STR:1 '= RESULTS:1"),
            QStringLiteral("SEEN_STR:2 '= RESULTS:2"),
            QStringLiteral("METHOD_RETURN '= RESULT_METHOD()"),
            QStringLiteral("SEEN_INT:3 = RESULT:0"),
            QStringLiteral("SEEN_INT:4 = RESULT:1"),
            QStringLiteral("SEEN_INT:5 = RESULT:2"),
            QStringLiteral("SEEN_STR:3 '= RESULTS:0"),
            QStringLiteral("SEEN_STR:4 '= RESULTS:1"),
            QStringLiteral("SEEN_STR:5 '= RESULTS:2"),
            QStringLiteral("RETURN RESULT:0, RESULT:1, RESULT:2"),
            QStringLiteral("@RESULT_WRITER"),
            QStringLiteral("#DIM PRIVATE_INT"),
            QStringLiteral("#DIMS PRIVATE_STR"),
            QStringLiteral("PRIVATE_INT = 202"),
            QStringLiteral("PRIVATE_STR '= \"writer-private\""),
            QStringLiteral("RESULT:0 = 31"),
            QStringLiteral("RESULT:1 = 32"),
            QStringLiteral("RESULT:2 = 33"),
            QStringLiteral("RESULTS:0 '= \"call-0\""),
            QStringLiteral("RESULTS:1 '= \"call-1\""),
            QStringLiteral("RESULTS:2 '= \"call-2\""),
            QStringLiteral("RETURN RESULT:0, RESULT:1, RESULT:2"),
            QStringLiteral("@RESULT_METHOD"),
            QStringLiteral("#FUNCTIONS"),
            QStringLiteral("#DIM PRIVATE_INT"),
            QStringLiteral("#DIMS PRIVATE_STR"),
            QStringLiteral("#DIM SEEN_INT, 3"),
            QStringLiteral("#DIMS SEEN_STR, 3"),
            QStringLiteral("PRIVATE_INT = 303"),
            QStringLiteral("PRIVATE_STR '= \"method-private\""),
            QStringLiteral("SEEN_INT:0 = RESULT:0"),
            QStringLiteral("SEEN_INT:1 = RESULT:1"),
            QStringLiteral("SEEN_INT:2 = RESULT:2"),
            QStringLiteral("SEEN_STR:0 '= RESULTS:0"),
            QStringLiteral("SEEN_STR:1 '= RESULTS:1"),
            QStringLiteral("SEEN_STR:2 '= RESULTS:2"),
            QStringLiteral("RESULT:0 = 41"),
            QStringLiteral("RESULT:1 = 42"),
            QStringLiteral("RESULT:2 = 43"),
            QStringLiteral("RESULTS:0 '= \"method-0\""),
            QStringLiteral("RESULTS:1 '= \"method-1\""),
            QStringLiteral("RESULTS:2 '= \"method-2\""),
            QStringLiteral("RETURNF \"method-return\"")
        };
        check(resultTable.loadScript(QStringLiteral("result_scope"), buildLines(resultTable, resultSource)),
              "RESULT scope regression: loadScript");
        resultTable.setEntryPoint(QStringLiteral("RESULT_MAIN"));
        resultTable.markLoadComplete();
        const auto mainResultScope = eravar::internName(
            scopeKeyOfFunction(resultTable.variableTable(), QStringLiteral("RESULT_MAIN")));
        const auto writerResultScope = eravar::internName(
            scopeKeyOfFunction(resultTable.variableTable(), QStringLiteral("RESULT_WRITER")));
        const auto methodResultScope = eravar::internName(
            scopeKeyOfFunction(resultTable.variableTable(), QStringLiteral("RESULT_METHOD")));
        check(mainResultScope != eravar::kGlobalScope && writerResultScope != eravar::kGlobalScope
                  && methodResultScope != eravar::kGlobalScope
                  && mainResultScope != writerResultScope && mainResultScope != methodResultScope
                  && writerResultScope != methodResultScope,
              "script functions have distinct non-global scopes");
        check(resultRunner.runToCompletion() == ExecState::Halt, "RESULT scope regression: script completes");

        for (int i = 0; i < 3; ++i) {
            const QString callText = QStringLiteral("call-%1").arg(i);
            const QString methodText = QStringLiteral("method-%1").arg(i);
            check(resultStorage.getGlobalInt1D(QStringLiteral("SEEN_INT"), i, mainResultScope) == 31 + i
                      && resultStorage.getGlobalStr1D(QStringLiteral("SEEN_STR"), i, mainResultScope) == callText,
                  QStringLiteral("CALL shares RESULT / RESULTS slot %1 with its caller").arg(i));
            check(resultStorage.getGlobalInt1D(QStringLiteral("SEEN_INT"), i, methodResultScope) == 31 + i
                      && resultStorage.getGlobalStr1D(QStringLiteral("SEEN_STR"), i, methodResultScope) == callText,
                  QStringLiteral("expression method sees the preceding CALL's global slot %1").arg(i));
            check(resultStorage.getGlobalInt1D(QStringLiteral("SEEN_INT"), i + 3, mainResultScope) == 41 + i
                      && resultStorage.getGlobalStr1D(QStringLiteral("SEEN_STR"), i + 3, mainResultScope) == methodText,
                  QStringLiteral("RETURNF preserves RESULT / RESULTS side effects in slot %1").arg(i));
            // 显式 kGlobalScope 是核心断言，不能用当前帧读值代替。
            check(resultStorage.getGlobalInt1D(QStringLiteral("RESULT"), i, eravar::kGlobalScope) == 41 + i
                      && resultStorage.getGlobalStr1D(QStringLiteral("RESULTS"), i, eravar::kGlobalScope) == methodText,
                  QStringLiteral("after completion RESULT / RESULTS slot %1 is global").arg(i));
            for (const auto scope : {mainResultScope, writerResultScope, methodResultScope}) {
                check(resultStorage.getGlobalInt1D(QStringLiteral("RESULT"), i, scope) == 41 + i
                          && resultStorage.getGlobalStr1D(QStringLiteral("RESULTS"), i, scope) == methodText,
                      QStringLiteral("RESULT / RESULTS slot %1 stays global in scope %2").arg(i).arg(scope));
            }
        }
        check(resultStorage.getGlobalStr1D(QStringLiteral("METHOD_RETURN"), 0, mainResultScope)
                  == QStringLiteral("method-return"),
              "expression RETURNF delivers its string return independently of RESULTS");

        const QList<eravar::ScopeId> scopes = {mainResultScope, writerResultScope, methodResultScope};
        const QList<qint64> privateInts = {101, 202, 303};
        const QStringList privateStrings = {QStringLiteral("main-private"), QStringLiteral("writer-private"),
                                            QStringLiteral("method-private")};
        for (int i = 0; i < scopes.size(); ++i) {
            // 保持当前帧指向另一个函数：显式 scope 不能跟着当前帧走。
            resultStorage.setPrivateScope(scopes.at((i + 1) % scopes.size()), {});
            check(resultStorage.getGlobalInt1D(QStringLiteral("PRIVATE_INT"), 0, scopes.at(i)) == privateInts.at(i)
                      && resultStorage.getGlobalStr1D(QStringLiteral("PRIVATE_STR"), 0, scopes.at(i)) == privateStrings.at(i),
                  QStringLiteral("private integer / string belong only to function scope %1").arg(i));
            check(resultStorage.getGlobalInt1D(QStringLiteral("PRIVATE_INT"), 0, eravar::kGlobalScope) == 0
                      && resultStorage.getGlobalStr1D(QStringLiteral("PRIVATE_STR"), 0, eravar::kGlobalScope).isEmpty(),
                  "explicit global scope never exposes the current function's private integer / string");
        }
    }

    qDebug() << "\n================================";
    if (g_failures == 0) qDebug() << "ALL PASS";
    else qDebug() << g_failures << "FAILURE(S)";
    return g_failures == 0 ? 0 : 1;
}
} // namespace

// ===========================================================================
// 原 test_segment_scope.cpp
// ===========================================================================
namespace segment_scope {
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
// test_segment_scope.cpp —— 私有变量作用域身份 = **段身份 (脚本, 段起点行)**
//
// 之前：私有域的唯一键是**函数名**。同名 @F 的两份声明（口上补丁覆盖、同一
// 脚本里重复定义、两个脚本各定义一次）共用一份私有存储 —— 第二份的
// `#DIM FIX_X` 与第一份是同一个变量，第二份读得到第一份写进去的值。
//
// 现在：唯一键是段身份 = (脚本名, 段起点行)，段起点行 = 该段 @ 标签在预处理后
// 行序里的下标（文件头段 = -1）。同名 @F 的两份是两个不同的段 id、两个不同的
// 存储槽、两个不同的写盘名。
//
// 本文件锁定（每条夹具的注释里都写明「旧实现读到什么」）：
//   1. 同名 @F 各声明 `#DIM FIX_X`：各段各读各的（同脚本两段 + 两个脚本各一段）；
//   2. 只有第二段声明 `#DIM FIX_Y`：第一段读到的是**全局同名** FIX_Y，不是第二段的私有 FIX_Y；
//   3. 私有 `#DIM CONST` 5 / 7：常数表按段身份分桶，各段读自己的；
//   4. 私有 `#DIMS` 与私有 `#DIM A, 3`：字符串/数组也互不串值；
//   5. 同段内递归共享同一个 FIX_X，跳到另一个同名段读不到；
//   6. 存档往返：save -> load -> save 字节逐字节相同，写盘名可还原成
//      (脚本, 段起点行)（eravar::splitPrivateStorageKey + parseSegmentKey）；
//   7. 装载期自检：所有 Local 声明的 scopeKey 非空、可还原、同名两段不同、
//      不同名函数互不相同；与 EraParseTable::segmentKeyOfLabel 交叉核对；
//   8. 文件头段（段起点行 = -1）的段身份独立存在，不会退化成空串（= 广域）；
//   9. （发现真缺陷后补的红断言）系统入口调用（SystemStateMachine::
//      callLabelRef）必须按**段身份**应用私有初值 `#DIM FIX_X = 7`。
//
// 测试不做任何名字 -> 段身份的映射（生产代码也没有）：期望值一律由
// eravar::segmentKeyText(脚本, 标签行) 现算 —— 那是段身份文本的唯一构造点。
// ---------------------------------------------------------------------------



static int g_failures = 0;

static void check(bool cond, const QString& what) {
    if (cond) qDebug().noquote() << "  [ok ]" << what;
    else { qDebug().noquote() << "  [FAIL]" << what; ++g_failures; }
}

namespace {

// 一台最小运行时：存储 / 状态 / 解析表 / 执行引擎 / 求值器 / 执行链。
// 接线方式与 test_private_scope_table.cpp 相同（生产代码的接线在 Application）。
struct Session {
    VariableStorage storage;
    ProcessState state;
    EraParseTable table{&state};
    ExecutionEngine engine{&storage, nullptr};
    ExpressionEvaluator evaluator;
    ScriptRunner runner{&table, &engine, &state, &storage};

    Session() {
        engine.setParseTable(&table);          // 顺带把 VariableTable 接到存储层（存档映射用）
        engine.setExpressionEvaluator(&evaluator);
        table.setExpressionEvaluator(&evaluator);
        table.setVariableStorage(&storage);
        runner.setExpressionEvaluator(&evaluator);
        runner.setStepLimit(200000);
    }

    bool load(const QString& scriptName, const QStringList& source, bool isHeaderFile = false) {
        QList<LogicalLine> lines;
        lines.reserve(source.size());
        for (int i = 0; i < source.size(); ++i) {
            lines.append(AstBuilder::build(source.at(i), ScriptPosition(scriptName, i, 0),
                [this](const QString& text) { return table.expressionAst(text); }));
        }
        return table.loadScript(scriptName, lines, isHeaderFile);
    }

    // 从某段的 @ 标签行直接执行（系统入口形态：没有调用帧，作用域取自行）。
    ExecState runSegment(const QString& scriptName, int labelLine) {
        table.setPosition(scriptName, labelLine, /*jumped=*/true);
        return runner.runToCompletion();
    }

    // 私有变量的存储键 = 唯一构造点；读用 Raw（不套用「当前作用域」，不会串到别的段）。
    QString privateKey(const QString& scriptName, int labelLine, const QString& var) const {
        return eravar::makePrivateStorageKey(eravar::segmentKeyText(scriptName, labelLine), var);
    }
    qint64 privateInt(const QString& scriptName, int labelLine, const QString& var, int index = 0) const {
        return storage.getGlobalInt1DRaw(privateKey(scriptName, labelLine, var), index);
    }
    QString privateStr(const QString& scriptName, int labelLine, const QString& var, int index = 0) const {
        return storage.getGlobalStr1DRaw(privateKey(scriptName, labelLine, var), index);
    }
    // 脚本写出来的结果（广域整型/字符串，名字大写 -> 裸键）。
    qint64 captured(const QString& name) const {
        return storage.getGlobalInt1DRaw(name.toUpper(), 0);
    }
    QString capturedStr(const QString& name) const {
        return storage.getGlobalStr1DRaw(name.toUpper(), 0);
    }
};

} // namespace

int run_segment_scope(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);
    qDebug() << "私有作用域身份 = 段身份 (脚本, 段起点行)";

    // =====================================================================
    // 夹具 1~5、7、8、9 共用一台运行时：多脚本共存本身就要求「同一名字在
    // 不同段各有一份」，同一张表里能同时观察所有不变量。
    // =====================================================================
    Session s;
    qDebug() << "\n0) 装载";
    {
        // 文件头段（段起点行 = -1）的 .ERH；HV 在头文件里是广域（ERH 语义）。
        check(s.load(QStringLiteral("DEFS.ERH"),
                     {QStringLiteral("#DIM GLOBAL_Y"),      // 夹具 2 的广域同名 FIX_Y
                      QStringLiteral("#DIMS AR_S"),   // 夹具 4 的结果槽（广域字符串）
                      QStringLiteral("#DIMS AR_S2")}, // 夹具 4 段 B 的结果槽
                     /*isHeaderFile=*/true),
              "loadScript DEFS.ERH (#DIM FIX_Y / #DIMS AR_S 广域)");
        check(s.load(QStringLiteral("HDR.ERH"), {
                  QStringLiteral("#DIM HV"),      // 0  文件头段（-1）
                  QStringLiteral("@HF"),          // 1  段起点 = 1
                  QStringLiteral("#DIM PV"),      // 2
                  QStringLiteral("RETURN")        // 3
              }, /*isHeaderFile=*/true), "loadScript HDR.ERH");

        // 夹具 1a：同一个脚本里两个同名 @DUPF，各自 #DIM FIX_X。
        check(s.load(QStringLiteral("DUP.ERB"), {
                  QStringLiteral("@DUPF"),        // 0  段 A（段起点 0）
                  QStringLiteral("#DIM FIX_X"),       // 1
                  QStringLiteral("FIX_X = 11"),       // 2
                  QStringLiteral("DUP_A = FIX_X"),    // 3
                  QStringLiteral("RETURN"),       // 4
                  QStringLiteral("@DUPF"),        // 5  段 B（段起点 5）
                  QStringLiteral("#DIM FIX_X"),       // 6
                  QStringLiteral("DUP_B = FIX_X"),    // 7  未赋值 -> 应是 0（旧实现 11）
                  QStringLiteral("RETURN")        // 8
              }), "loadScript DUP.ERB (同名 @DUPF 两份)");

        // 夹具 1b：两个脚本各一份同名 @D2。
        check(s.load(QStringLiteral("D2A.ERB"), {
                  QStringLiteral("@D2"),          // 0
                  QStringLiteral("#DIM FIX_X"),       // 1
                  QStringLiteral("FIX_X = 11"),       // 2
                  QStringLiteral("DUP_C = FIX_X"),    // 3
                  QStringLiteral("RETURN")        // 4
              }), "loadScript D2A.ERB (@D2)");
        check(s.load(QStringLiteral("D2B.ERB"), {
                  QStringLiteral("@D2"),          // 0
                  QStringLiteral("#DIM FIX_X"),       // 1
                  QStringLiteral("DUP_D = FIX_X"),    // 2  旧实现（作用域=函数名 D2）读到 11
                  QStringLiteral("RETURN")        // 3
              }), "loadScript D2B.ERB (@D2)");

        // 夹具 2：只有第二段声明 #DIM FIX_Y（FIX_Y 另有广域同名声明）。
        check(s.load(QStringLiteral("VIS.ERB"), {
                  QStringLiteral("@V1"),          // 0  段 A（无 FIX_Y 的私有声明）
                  QStringLiteral("VIS_FIRST = GLOBAL_Y"),// 1  旧实现读到 22，新实现读广域 FIX_Y = 0
                  QStringLiteral("RETURN"),       // 2
                  QStringLiteral("@V1"),          // 3  段 B
                  QStringLiteral("#DIM FIX_Y"),       // 4
                  QStringLiteral("FIX_Y = 22"),       // 5
                  QStringLiteral("RETURN")        // 6
              }), "loadScript VIS.ERB (只有第二段声明 FIX_Y)");

        // 夹具 3：同名私有常数 5 / 7。
        check(s.load(QStringLiteral("CONST.ERB"), {
                  QStringLiteral("@C1"),              // 0
                  QStringLiteral("#DIM CONST IC = 5"),// 1
                  QStringLiteral("CON_A = IC"),       // 2
                  QStringLiteral("RETURN"),           // 3
                  QStringLiteral("@C1"),              // 4
                  QStringLiteral("#DIM CONST IC = 7"),// 5
                  QStringLiteral("CON_B = IC"),       // 6
                  QStringLiteral("RETURN")            // 7
              }), "loadScript CONST.ERB (私有 CONST 5 / 7)");

        // 夹具 4：私有字符串 + 私有整型数组。
        check(s.load(QStringLiteral("ARR.ERB"), {
                  QStringLiteral("@A1"),          // 0
                  QStringLiteral("#DIMS FIX_S"),      // 1
                  QStringLiteral("#DIM AR, 3"),   // 2
                  QStringLiteral("FIX_S '= \"one\""), // 3
                  QStringLiteral("AR:1 = 41"),    // 4
                  QStringLiteral("AR_S '= FIX_S"),    // 5  广域字符串 <= 私有字符串
                  QStringLiteral("AR_I = AR:1"),  // 6
                  QStringLiteral("RETURN"),       // 7
                  QStringLiteral("@A1"),          // 8
                  QStringLiteral("#DIMS FIX_S"),      // 9
                  QStringLiteral("#DIM AR, 3"),   // 10
                  QStringLiteral("AR_S2 '= FIX_S"),   // 11 旧实现读到 "one"
                  QStringLiteral("AR_I2 = AR:1"), // 12 旧实现读到 41
                  QStringLiteral("RETURN")        // 13
              }), "loadScript ARR.ERB (私有 #DIMS / #DIM A,3)");

        // 夹具 5：同段递归 + 跨段不可见。
        check(s.load(QStringLiteral("REC.ERB"), {
                  QStringLiteral("@REC"),         // 0  段 A
                  QStringLiteral("#DIM FIX_X"),       // 1
                  QStringLiteral("IF FIX_X == 0"),    // 2
                  QStringLiteral("FIX_X = 1"),        // 3
                  QStringLiteral("CALL REC"),     // 4  同段递归（第一份 @REC = 段 A）
                  QStringLiteral("REC_AFTER = FIX_X"),// 5  同段共享 -> 1
                  QStringLiteral("ENDIF"),        // 6
                  QStringLiteral("RETURN"),       // 7
                  QStringLiteral("@REC"),         // 8  段 B
                  QStringLiteral("#DIM FIX_X"),       // 9
                  QStringLiteral("REC_OTHER = FIX_X"),// 10 旧实现读到 1
                  QStringLiteral("RETURN")        // 11
              }), "loadScript REC.ERB (同名 @REC 两份)");

        // 夹具 9：系统入口调用的私有初值。
        check(s.load(QStringLiteral("SYS.ERB"), {
                  QStringLiteral("@EVENTFIRST"),     // 0
                  QStringLiteral("#DIM FIX_X = 7"),      // 1  每次进入都必须回到 7
                  QStringLiteral("FIX_X = FIX_X + 1"),       // 2
                  QStringLiteral("SYS_SEEN = FIX_X"),    // 3  期望 8（旧身份实现/缺陷实现 9）
                  QStringLiteral("RETURN")           // 4
              }), "loadScript SYS.ERB (#DIM FIX_X = 7)");

        s.table.setEntryPoint(QStringLiteral("DUPF"));
        s.table.markLoadComplete();
        check(s.table.isFinalized(), "markLoadComplete -> Finalized");
        check(s.storage.privateScopeTableInstalled(),
              "装载收尾把「段身份 -> 私有名表」装进了存储层");
    }

    // ---------------------------------------------------------------------
    qDebug() << "\n1) 同名 @F 的两段：#DIM FIX_X 各读各的";
    {
        // 段 A：FIX_X = 11；段 B 只读不写。旧实现（作用域=函数名 DUPF）两段共用
        // 一份 FIX_X -> DUP_B 读到 11。新实现两段两个槽 -> DUP_B = 0。
        check(s.runSegment(QStringLiteral("DUP.ERB"), 0) == ExecState::Halt,
              "1a 段 A 执行到 Halt");
        check(s.captured(QStringLiteral("DUP_A")) == 11, "1a 段 A 内读 FIX_X = 11");
        check(s.privateInt(QStringLiteral("DUP.ERB"), 0, QStringLiteral("FIX_X")) == 11,
              "1a 段 A 的 FIX_X 落在 (DUP.ERB,0) 的私有槽");
        check(s.captured(QStringLiteral("FIX_X")) == 0,
              "1a 私有 FIX_X 没有漏进广域裸名 FIX_X（广域 FIX_X 仍为 0）");

        check(s.runSegment(QStringLiteral("DUP.ERB"), 5) == ExecState::Halt,
              "1a 段 B 执行到 Halt");
        check(s.captured(QStringLiteral("DUP_B")) == 0,
              "1a 段 B 读 FIX_X = 0（旧实现 11：两段共用函数名的私有槽）");
        check(s.privateInt(QStringLiteral("DUP.ERB"), 5, QStringLiteral("FIX_X")) == 0,
              "1a 段 B 的 FIX_X 在 (DUP.ERB,5) 的私有槽，与段 A 的槽不同");
        check(s.privateKey(QStringLiteral("DUP.ERB"), 0, QStringLiteral("FIX_X"))
                  != s.privateKey(QStringLiteral("DUP.ERB"), 5, QStringLiteral("FIX_X")),
              "1a 两段的私有存储键不同");

        // 1b：两个脚本各一份 @D2。旧实现按函数名 intern -> 两边同一个作用域名 D2。
        check(s.runSegment(QStringLiteral("D2A.ERB"), 0) == ExecState::Halt,
              "1b D2A 执行到 Halt");
        check(s.captured(QStringLiteral("DUP_C")) == 11, "1b D2A 内读 FIX_X = 11");
        check(s.runSegment(QStringLiteral("D2B.ERB"), 0) == ExecState::Halt,
              "1b D2B 执行到 Halt");
        check(s.captured(QStringLiteral("DUP_D")) == 0,
              "1b 另一脚本的同名 @D2 读 FIX_X = 0（旧实现 11：跨脚本共用函数名作用域）");
        check(s.privateInt(QStringLiteral("D2A.ERB"), 0, QStringLiteral("FIX_X")) == 11
                  && s.privateInt(QStringLiteral("D2B.ERB"), 0, QStringLiteral("FIX_X")) == 0,
              "1b 两个脚本的 @D2 各有自己的 FIX_X 槽");
    }

    // ---------------------------------------------------------------------
    qDebug() << "\n2) 只有第二段声明 #DIM FIX_Y：第一段看到的是广域 FIX_Y";
    {
        // 声明可见性是**词法/按段**的：第一段的源码里没有 FIX_Y 的声明，段内就
        // 解析不到 FIX_Y 的私有域 -> 落到广域同名声明（DEFS.ERH 的 `#DIM FIX_Y`，值 0）。
        // 旧实现（作用域=函数名 V1）把两段的声明合并成一张名字表，于是第一段
        // 的 FIX_Y 被重映射成 V1 的私有槽 —— 读到第二段写进去的 22。
        const QString keyA = eravar::segmentKeyText(QStringLiteral("VIS.ERB"), 0);
        const QString keyB = eravar::segmentKeyText(QStringLiteral("VIS.ERB"), 3);
        const VariableTable& vt = s.table.variableTable();
        const VariableDecl* inA = vt.find(QStringLiteral("GLOBAL_Y"), keyA);
        const VariableDecl* inB = vt.find(QStringLiteral("FIX_Y"), keyB);
        check(inA != nullptr && inA->scope == VarScope::Global && inA->scopeKey.isEmpty(),
              "2 段 A 里 FIX_Y 解析到广域声明（不是第二段的私有声明）");
        check(inB != nullptr && inB->scope == VarScope::Local && inB->scopeKey == keyB,
              "2 段 B 里 FIX_Y 解析到本段的私有声明");

        check(s.runSegment(QStringLiteral("VIS.ERB"), 0) == ExecState::Halt,
              "2 段 A 执行到 Halt");
        check(s.captured(QStringLiteral("VIS_FIRST")) == 0,
              "2 段 A 读 FIX_Y = 0（旧实现 22：第二段的私有值）");
        check(s.runSegment(QStringLiteral("VIS.ERB"), 3) == ExecState::Halt,
              "2 段 B 执行到 Halt");
        check(s.privateInt(QStringLiteral("VIS.ERB"), 3, QStringLiteral("FIX_Y")) == 22,
              "2 段 B 的 FIX_Y = 22 落在 (VIS.ERB,3) 的私有槽");
        check(s.captured(QStringLiteral("VIS_FIRST")) == 0 && s.captured(QStringLiteral("FIX_Y")) == 0,
              "2 第二段写私有 FIX_Y 不影响第一段与广域 FIX_Y");
    }

    // ---------------------------------------------------------------------
    qDebug() << "\n3) 私有 #DIM CONST 5 / 7：常数表按段身份分桶";
    {
        check(s.runSegment(QStringLiteral("CONST.ERB"), 0) == ExecState::Halt,
              "3 段 A 执行到 Halt");
        check(s.captured(QStringLiteral("CON_A")) == 5, "3 段 A 读到 IC = 5");
        check(s.runSegment(QStringLiteral("CONST.ERB"), 4) == ExecState::Halt,
              "3 段 B 执行到 Halt");
        check(s.captured(QStringLiteral("CON_B")) == 7,
              "3 段 B 读到 IC = 7（旧实现：两段同名 -> 同一个常数桶，两段都读到 5 或都读到 7）");
    }

    // ---------------------------------------------------------------------
    qDebug() << "\n4) 私有 #DIMS 与私有 #DIM A, 3：字符串与数组也互不串值";
    {
        check(s.runSegment(QStringLiteral("ARR.ERB"), 0) == ExecState::Halt,
              "4 段 A 执行到 Halt");
        check(s.capturedStr(QStringLiteral("AR_S")) == QStringLiteral("one"),
              "4 段 A 的私有字符串 FIX_S = \"one\"");
        check(s.captured(QStringLiteral("AR_I")) == 41, "4 段 A 的私有数组 AR:1 = 41");
        check(s.privateStr(QStringLiteral("ARR.ERB"), 0, QStringLiteral("FIX_S"))
                  == QStringLiteral("one"),
              "4 段 A 的 FIX_S 落在自己的私有槽");
        check(s.privateInt(QStringLiteral("ARR.ERB"), 0, QStringLiteral("AR"), 1) == 41,
              "4 段 A 的 AR:1 落在自己的私有槽");

        check(s.runSegment(QStringLiteral("ARR.ERB"), 8) == ExecState::Halt,
              "4 段 B 执行到 Halt");
        check(s.capturedStr(QStringLiteral("AR_S2")).isEmpty(),
              "4 段 B 的私有字符串 FIX_S = \"\"（旧实现 \"one\"）");
        check(s.captured(QStringLiteral("AR_I2")) == 0,
              "4 段 B 的私有数组 AR:1 = 0（旧实现 41）");
        check(s.privateStr(QStringLiteral("ARR.ERB"), 8, QStringLiteral("FIX_S")).isEmpty()
                  && s.privateInt(QStringLiteral("ARR.ERB"), 8, QStringLiteral("AR"), 1) == 0,
              "4 段 B 的 FIX_S / AR 与自己段的槽一致（不是段 A 的值）");
        check(s.privateStr(QStringLiteral("ARR.ERB"), 0, QStringLiteral("FIX_S"))
                  == QStringLiteral("one"),
              "4 段 B 的读/写没有覆盖段 A 的私有字符串");
    }

    // ---------------------------------------------------------------------
    qDebug() << "\n5) 同段递归共享，跨段互不可见";
    {
        // Emuera 的函数私有变量是「按函数（这里：按段）静态」的：同段递归
        // 看见的是同一份 FIX_X；换到另一段（另一个段身份）则是另一份。
        check(s.runSegment(QStringLiteral("REC.ERB"), 0) == ExecState::Halt,
              "5 段 A 执行到 Halt（递归没有失控）");
        check(s.captured(QStringLiteral("REC_AFTER")) == 1,
              "5 递归返回后同段读 FIX_X = 1（同段共享）");
        check(s.privateInt(QStringLiteral("REC.ERB"), 0, QStringLiteral("FIX_X")) == 1,
              "5 段 A 的 FIX_X 槽 = 1");
        check(s.runSegment(QStringLiteral("REC.ERB"), 8) == ExecState::Halt,
              "5 段 B 执行到 Halt");
        check(s.captured(QStringLiteral("REC_OTHER")) == 0,
              "5 同名另一段读 FIX_X = 0（旧实现 1）");
        check(s.privateInt(QStringLiteral("REC.ERB"), 8, QStringLiteral("FIX_X")) == 0,
              "5 段 B 的 FIX_X 槽与段 A 不同");
    }

    // ---------------------------------------------------------------------
    qDebug() << "\n6) 存档往返：写盘名可还原 + 字节确定性";
    {
        Session save;
        check(save.load(QStringLiteral("SAVE.ERB"), {
                  QStringLiteral("@SAVF"),                // 0
                  QStringLiteral("#DIM SAVEDATA SV, 2"),  // 1
                  QStringLiteral("SV:0 = 5"),             // 2
                  QStringLiteral("SV:1 = 6"),             // 3
                  QStringLiteral("RETURN"),               // 4
                  QStringLiteral("@SAVF"),                // 5  第二份同名段
                  QStringLiteral("#DIM SAVEDATA SV, 2"),  // 6
                  QStringLiteral("SV:0 = 7"),             // 7
                  QStringLiteral("SV:1 = 8"),             // 8
                  QStringLiteral("RETURN")                // 9
              }), "6 loadScript SAVE.ERB");
        save.table.setEntryPoint(QStringLiteral("SAVF"));
        save.table.markLoadComplete();
        check(save.runSegment(QStringLiteral("SAVE.ERB"), 0) == ExecState::Halt,
              "6 段 A 执行到 Halt");
        check(save.runSegment(QStringLiteral("SAVE.ERB"), 5) == ExecState::Halt,
              "6 段 B 执行到 Halt");
        check(save.privateInt(QStringLiteral("SAVE.ERB"), 0, QStringLiteral("SV"), 1) == 6
                  && save.privateInt(QStringLiteral("SAVE.ERB"), 5, QStringLiteral("SV"), 1) == 8,
              "6 两段的 SV:1 各是 6 / 8");

        const QList<LabelRef> decls = save.table.labels(QStringLiteral("SAVF"));
        check(decls.size() == 2 && decls.at(0).line == 0 && decls.at(1).line == 5,
              "6 同名 @SAVF 在标签索引里是 0 / 5 两份声明");

        const erasave::Map map = erasave::Map::build(save.storage.variableConfig(),
                                                     &save.table.variableTable(),
                                                     EraBinaryData::FileType::Normal);
        QString nameA, nameB;
        for (const erasave::Entry& e : map.entries()) {
            if (!eravar::isPrivateStorageKey(e.name)) continue;
            if (!e.name.endsWith(QLatin1String("\x1fSV"))) continue;
            const QString prefix = eravar::makePrivateStorageKey(
                eravar::segmentKeyText(QStringLiteral("SAVE.ERB"), 0), QStringLiteral("SV"));
            if (e.name == prefix) nameA = e.name;
            else nameB = e.name;
        }
        check(!nameA.isEmpty() && !nameB.isEmpty(), "6 两个段各有一条私有 SAVEDATA 写盘条目");
        check(nameA != nameB, "6 同名 @SAVF 两段的写盘名不同（旧实现同一个名字）");

        // 写盘名 = 段身份文本 + 0x1F + 名字；拆开后必须还原回 (脚本, 段起点行)，
        // 且段起点行与标签索引里的行号逐一对上（不新造任何字符串解析）。
        for (const QString& name : {nameA, nameB}) {
            QString scopeText, varName, script;
            int line = -2;
            eravar::splitPrivateStorageKey(name, scopeText, varName);
            const bool parsed = eravar::parseSegmentKey(scopeText, script, line);
            bool matchesLabel = false;
            for (const LabelRef& r : decls) matchesLabel = matchesLabel || r.line == line;
            check(varName == QStringLiteral("SV") && parsed
                      && script == QStringLiteral("SAVE.ERB") && matchesLabel,
                  QStringLiteral("6 写盘名 %1 还原为 (SAVE.ERB, %2) 且与标签行号一致")
                      .arg(scopeText.section(QLatin1Char(':'), 1, 1)).arg(line));
        }

        QByteArray bytes;
        const EraBinaryData::Document doc =
            save.storage.captureBinarySave(EraBinaryData::FileType::Normal);
        check(EraBinaryData::encode(doc, bytes), "6 存档编码成功");
        EraBinaryData::Document decoded;
        check(EraBinaryData::decode(bytes, decoded), "6 存档解码成功");
        bool sawA = false, sawB = false;
        for (const EraBinaryData::Variable& v : decoded.variables) {
            sawA = sawA || (v.name == nameA);
            sawB = sawB || (v.name == nameB);
        }
        check(sawA && sawB, "6 两条私有条目都以段身份写进了存档（不是裸名 SV）");

        VariableStorage restored;
        restored.initialize(10, 10);
        restored.setSaveVariableTable(&save.table.variableTable());
        restored.applyBinarySave(decoded);
        check(restored.getGlobalInt1DRaw(
                  eravar::makePrivateStorageKey(eravar::segmentKeyText(QStringLiteral("SAVE.ERB"), 0),
                                                QStringLiteral("SV")), 1) == 6,
              "6 读回后段 A 的 SV:1 = 6");
        check(restored.getGlobalInt1DRaw(
                  eravar::makePrivateStorageKey(eravar::segmentKeyText(QStringLiteral("SAVE.ERB"), 5),
                                                QStringLiteral("SV")), 1) == 8,
              "6 读回后段 B 的 SV:1 = 8（没有互相覆盖）");

        QByteArray again;
        const EraBinaryData::Document reread =
            restored.captureBinarySave(EraBinaryData::FileType::Normal);
        check(EraBinaryData::encode(reread, again), "6 回读后再存成功");
        check(again == bytes, "6 save -> load -> save 逐字节相同");
    }

    // ---------------------------------------------------------------------
    qDebug() << "\n7) 装载期自检：Local 声明的段身份";
    {
        const VariableTable& vt = s.table.variableTable();
        int locals = 0;
        int emptyKeys = 0;
        int unparsable = 0;
        QHash<QString, QSet<QString>> keysByFunction;
        for (const VariableDecl& d : vt.declarations()) {
            if (d.scope != VarScope::Local) continue;
            ++locals;
            if (d.scopeKey.isEmpty()) { ++emptyKeys; continue; }
            QString script;
            int line = -2;
            if (!eravar::parseSegmentKey(d.scopeKey, script, line)
                || s.table.script(script) == nullptr || line < 0) {
                ++unparsable;
            }
            keysByFunction[d.function.toUpper()].insert(d.scopeKey);
        }
        check(locals > 0, QStringLiteral("7 表里有 %1 条 Local 声明").arg(locals));
        check(emptyKeys == 0, "7 所有 Local 声明的 scopeKey 非空（空串 = 广域，会退化成裸名）");
        check(unparsable == 0, "7 所有 scopeKey 都能还原成 (存在的脚本, 非负段起点行)");

        // 同名 @F 的两份 = 两个段身份。
        const QStringList duplicated = {QStringLiteral("DUPF"), QStringLiteral("D2"),
                                        QStringLiteral("C1"), QStringLiteral("A1"),
                                        QStringLiteral("REC")};
        // V1 的分支不对称（第一段没有 FIX_Y 的声明），单独核对：只有一个段身份。
        check(keysByFunction.value(QStringLiteral("V1")).size() == 1
                  && keysByFunction.value(QStringLiteral("V1")).contains(
                         eravar::segmentKeyText(QStringLiteral("VIS.ERB"), 3)),
              "7 @V1 的私有声明只挂在声明了 FIX_Y 的那一段 (VIS.ERB,3) 上");
        for (const QString& fn : duplicated) {
            check(keysByFunction.value(fn).size() == 2,
                  QStringLiteral("7 同名 @%1 的声明分属 %2 个段身份（应为 2）")
                      .arg(fn).arg(keysByFunction.value(fn).size()));
        }
        // 不同名函数的段身份互不相同（不存在「相邻两段撞同一个键」）。
        QSet<QString> seen;
        int crossDuplicates = 0;
        for (auto it = keysByFunction.cbegin(); it != keysByFunction.cend(); ++it) {
            for (const QString& key : it.value()) {
                if (seen.contains(key)) ++crossDuplicates;
                else seen.insert(key);
            }
        }
        check(crossDuplicates == 0, "7 不同函数之间没有任何共享的段身份");

        // 只用测试/诊断的 segmentKeyOfLabel 交叉核对：名字 -> 第一份声明的段身份。
        const int dupFirst = s.table.getLabelPosition(QStringLiteral("DUP.ERB"), QStringLiteral("DUPF"));
        check(dupFirst == 0, "7 getLabelPosition(DUP.ERB, DUPF) = 第一份 @DUPF 的行 0");
        check(s.table.segmentKeyOfLabel(QStringLiteral("DUP.ERB"), QStringLiteral("DUPF"))
                  == eravar::segmentKeyText(QStringLiteral("DUP.ERB"), dupFirst),
              "7 segmentKeyOfLabel 与 (脚本, 标签行) 现算的段身份一致");
        check(keysByFunction.value(QStringLiteral("DUPF")).contains(
                  eravar::segmentKeyText(QStringLiteral("DUP.ERB"), 5)),
              "7 第二份 @DUPF 的声明挂在 (DUP.ERB,5) 的段身份上");
        // 解析线程两侧写同一字段：装载期自检必须为 0。
        check(s.table.segmentIdentityMismatches() == 0,
              "7 装载期「解析线程 vs loadScript」段身份自检 0 条不一致");
    }

    // ---------------------------------------------------------------------
    qDebug() << "\n8) 文件头段（段起点行 = -1）的身份独立";
    {
        const LogicalLine* headerLine = s.table.lineAt(QStringLiteral("HDR.ERH"), 0);
        const LogicalLine* labelLine  = s.table.lineAt(QStringLiteral("HDR.ERH"), 1);
        const QString expectedHeader = eravar::segmentKeyText(QStringLiteral("HDR.ERH"), -1);
        check(headerLine != nullptr && headerLine->scopeKey == expectedHeader,
              "8 文件头段的行带 (HDR.ERH,-1) 的段身份");
        check(headerLine != nullptr && !headerLine->scopeKey.isEmpty(),
              "8 文件头段的段身份非空（空串 = 无私有域 = 广域，那才是退化）");
        QString script;
        int line = -2;
        check(eravar::parseSegmentKey(expectedHeader, script, line)
                  && script == QStringLiteral("HDR.ERH") && line == -1,
              "8 (HDR.ERH,-1) 的段身份能还原回段起点行 -1");
        check(eravar::internName(expectedHeader) != eravar::kGlobalScope,
              "8 文件头段的 ScopeId 不是顶层（kGlobalScope）");
        check(eravar::internName(QString()) == eravar::kGlobalScope,
              "8 对照：只有空文本才是 kGlobalScope —— 文件头段不是它");
        check(labelLine != nullptr
                  && labelLine->scopeKey == eravar::segmentKeyText(QStringLiteral("HDR.ERH"), 1)
                  && labelLine->scopeKey != expectedHeader,
              "8 @HF 行属于它自己开启的新段，与文件头段是两个身份");
        check(s.table.segmentKeyOfLabel(QStringLiteral("HDR.ERH"), QStringLiteral("HF"))
                  == eravar::segmentKeyText(QStringLiteral("HDR.ERH"), 1),
              "8 segmentKeyOfLabel(HDR.ERH, HF) = (HDR.ERH,1)");

        // 文件头段没有私有域（.ERH 的 #DIM 按头文件语义是广域）——
        // 这是**声明归属**的规则，不是身份退化：身份仍然存在（上面 6 条）。
        check(s.table.variableTable().localsOf(expectedHeader).isEmpty(),
              "8 文件头段没有任何私有声明（.ERH 的 #DIM 是广域）");
        const VariableDecl* hv = s.table.variableTable().find(QStringLiteral("HV"), QString());
        check(hv != nullptr && hv->scope == VarScope::Global && hv->scopeKey.isEmpty(),
              "8 #DIM HV 按 .ERH 语义登记为广域（scopeKey 为空）");
        const VariableDecl* pv = s.table.variableTable().find(QStringLiteral("PV"), QString());
        check(pv == nullptr,
              "8 .ERH 的非法 @HF 行之后不登记 #DIM PV");

        // 逆函数必须真的校验格式，否则上面「能还原」等于没断言。
        QString badScript;
        int badLine = 0;
        check(!eravar::parseSegmentKey(QStringLiteral("HDR.ERH"), badScript, badLine),
              "8 非段身份格式的文本被 parseSegmentKey 拒绝");
    }

    // ---------------------------------------------------------------------
    qDebug() << "\n9) 系统入口调用按段身份应用私有初值";
    {
        // 缺陷护栏：SystemStateMachine::callLabelRef 曾把**函数名**传给
        // applyPrivateVariableDefaults(scopeKey) —— 段身份改造之后那个参数
        // 已经是段身份文本，函数名查不到任何私有声明 -> 私有初值静默不生效。
        // 症状：每次进入函数都该把 `#DIM FIX_X = 7` 写回，第二次进来却读到上次的 8。
        Session sys;
        check(sys.load(QStringLiteral("EVENTS.ERB"), {
                  QStringLiteral("@EVENTFIRST"),  // 0
                  QStringLiteral("#DIM FIX_X = 7"),   // 1
                  QStringLiteral("FIX_X = FIX_X + 1"),    // 2
                  QStringLiteral("SYS_SEEN = FIX_X"), // 3  期望 8，缺陷实现第二次是 9
                  QStringLiteral("BEGIN SHOP"),   // 4
                  QStringLiteral("RETURN"),       // 5
                  QStringLiteral("@SHOW_SHOP"),   // 6
                  QStringLiteral("ONEINPUT")      // 7  停在这里
              }), "9 loadScript EVENTS.ERB");
        sys.table.setEntryPoint(QStringLiteral("EVENTFIRST"));
        sys.table.markLoadComplete();

        SystemStateMachine machine(&sys.state, &sys.table);
        machine.setVariableStorage(&sys.storage);
        machine.setScriptRunner(&sys.runner);
        sys.runner.setSystemStateMachine(&machine);

        sys.state.setSystemState(SystemStateCode::First_Begin);
        check(machine.run() == ExecState::WaitInput,
              "9 第一次 BEGIN FIRST 跑到 @SHOW_SHOP 的 ONEINPUT");
        check(sys.captured(QStringLiteral("SYS_SEEN")) == 8,
              QStringLiteral("9 第一次进入：私有初值 7 + 1 = 8（读到 %1；缺陷实现 1：初值从未生效）")
                  .arg(sys.captured(QStringLiteral("SYS_SEEN"))));

        // 第二次系统入口调用：状态机再次从 First_Begin 起（run() 会复位位置）。
        sys.state.setSystemState(SystemStateCode::First_Begin);
        sys.state.setExecState(ExecState::Continue);
        check(machine.run() == ExecState::WaitInput,
              "9 第二次 BEGIN FIRST 又跑到 @SHOW_SHOP 的 ONEINPUT");
        check(sys.captured(QStringLiteral("SYS_SEEN")) == 8,
              QStringLiteral("9 第二次进入：私有初值重新生效（读到 %1；期望 8）")
                  .arg(sys.captured(QStringLiteral("SYS_SEEN"))));
    }

    // ---------------------------------------------------------------------
    qDebug() << "\n10) 小写脚本名：CALL 后私有名表按段身份原文查（不经 nameOf 大写往返）";
    {
        // 缺陷护栏：enterCall 曾用 eravar::nameOf(scope)（intern 表里已被大写）去查
        // localNamesOfRef —— 那张表按段身份**原文**做键（大小写敏感）。脚本名含小写
        // 字母时必然 miss，存储层收到一张空名表，私有变量退化成广域裸名。
        // 装载收尾安装的名表会掩盖它（安装后 setPrivateScope 不再按名建表），
        // 这里用 initialize() 回到「重载后、装载收尾之前」的合法阶段让 miss 可见。
        Session lc;
        check(lc.load(QStringLiteral("Test.erb"), {
                  QStringLiteral("@MAIN"),           // 0
                  QStringLiteral("CALL F"),          // 1  -> Test.erb@F（段起点 5）
                  QStringLiteral("CALL G"),          // 2  -> Test.erb@G（段起点 10）
                  QStringLiteral("CALL F"),          // 3  再进一次：CNT 应仍是 F 自己的
                  QStringLiteral("RETURN"),          // 4
                  QStringLiteral("@F"),              // 5
                  QStringLiteral("#DIM CNT"),        // 6
                  QStringLiteral("CNT = CNT + 1"),   // 7
                  QStringLiteral("LOWER_F = CNT"),   // 8
                  QStringLiteral("RETURN"),          // 9
                  QStringLiteral("@G"),              // 10
                  QStringLiteral("#DIM CNT"),        // 11
                  QStringLiteral("CNT = CNT + 10"),  // 12
                  QStringLiteral("LOWER_G = CNT"),   // 13
                  QStringLiteral("RETURN")           // 14
              }), "10 loadScript Test.erb（脚本名含小写字母）");
        lc.table.setEntryPoint(QStringLiteral("MAIN"));
        lc.table.markLoadComplete();
        lc.storage.initialize(0, 0);     // 名表作废 = 「重载后、收尾前」的阶段
        lc.runner.clearForReload();
        check(!lc.storage.privateScopeTableInstalled(),
              "10 已回到未安装名表的阶段（大小写 miss 在这里才会露出来）");
        check(lc.runSegment(QStringLiteral("Test.erb"), 0) == ExecState::Halt,
              "10 @MAIN 执行到 RETURN");
        check(lc.captured(QStringLiteral("LOWER_F")) == 2,
              QStringLiteral("10 @F 的私有 CNT 只算自己的（2；名字表 miss 时 12）——读到 %1")
                  .arg(lc.captured(QStringLiteral("LOWER_F"))));
        check(lc.captured(QStringLiteral("LOWER_G")) == 10,
              QStringLiteral("10 @G 的私有 CNT 与 @F 互不串值（10；miss 时 11）——读到 %1")
                  .arg(lc.captured(QStringLiteral("LOWER_G"))));
        check(lc.storage.getGlobalInt1DRaw(QStringLiteral("CNT"), 0) == 0,
              "10 没有被写坏的广域裸名 CNT（miss 时私有 CNT 会落到这里）");
        const eravar::ScopeId fScope =
            eravar::internName(eravar::segmentKeyText(QStringLiteral("Test.erb"), 5));
        const eravar::ScopeId gScope =
            eravar::internName(eravar::segmentKeyText(QStringLiteral("Test.erb"), 10));
        const QString keyF = lc.storage.storageName(QStringLiteral("CNT"), fScope);
        const QString keyG = lc.storage.storageName(QStringLiteral("CNT"), gScope);
        check(keyF != QStringLiteral("CNT"),
              QStringLiteral("10 Test.erb@F 的 CNT 解析成私有键（得到 %1）").arg(keyF));
        check(!keyF.isEmpty() && keyF != keyG,
              QStringLiteral("10 两段同名私有 CNT 的存储键不同（%1 vs %2）").arg(keyF, keyG));
    }

    qDebug() << "\n================================";
    if (g_failures == 0) qDebug() << "ALL PASS";
    else qDebug() << g_failures << "FAILURE(FIX_S)";
    return g_failures == 0 ? 0 : 1;
}
} // namespace

// ===========================================================================
// 原 test_condition_scope.cpp
// ===========================================================================
namespace condition_scope {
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
// test_condition_scope.cpp
//
// 刀 B1 护栏：IF/SIF/ELSEIF/WHILE/REPEAT 条件的「是否需要执行位置」在
// **装载期**定完（LogicalLine::conditionNeedsScope），运行期只读一次。
//
// 判据 = 条件 AST 里任一 VariableNode 的 kind 属于
//        {Param, Chara, Const, Dynamic}（VariableNode::needsExecutionScope）。
// 其余 kind（10 类自带键 + Pseudo/System）忽略 scope。
//
// 这里钉住：
//   1. 纯键类条件（FLAG:0 / 函数内 #DIM 私有数组 / LOCAL）-> false
//   2. 私有 CHARADATA / 内建 CFLAG -> true
//   3. 私有 #DIM CONST（标量与数组）-> true
//   4. Dynamic 回退（TA） -> true；无变量条件 -> false
//   5. 混合条件（FLAG && CFLAG）-> true
//   6. 语义靶子：同名私有量在 @A/@B 各取各的（可写私有量 / CONST / CONST 数组）；
//      CHARADATA 条件在两个角色上各取各的。
//   7. 字符串形参的**带下标**读取（readStringParameterAlias 的 aliased && Str
//      分支）消费 scope：`S:1` 必须取本函数私有槽，不能取 m_parameters 的值绑定
//      或裸名槽 —— 三者给三个不同的值，用 GP 记录实际读到哪一个。
//
// 结构证据（见报告，不在生产代码里放计数器）：
//   evaluateCondition 里 executionScopeId() **只出现一次**，就是
//   `ll->conditionNeedsScope ? executionScopeId() : eravar::kGlobalScope`
//   这一处三元判定；evaluateAst 显式收 ScopeId（无默认参数）。
// ---------------------------------------------------------------------------



static int g_failures = 0;

static void check(bool cond, const QString& what) {
    if (cond) qDebug().noquote() << "  [ok ]" << what;
    else { qDebug().noquote() << "  [FAIL]" << what; ++g_failures; }
}

// ---- 编译期：判定表本身（needsExecutionScope 是 constexpr）----------------
static_assert(!VariableNode::needsExecutionScope(VariableNode::AccessKind::GlobalInt1),
              "键自足的 GlobalInt1 不需要执行位置");
static_assert(!VariableNode::needsExecutionScope(VariableNode::AccessKind::GlobalStr3),
              "键自足的 GlobalStr3 不需要执行位置");
static_assert(!VariableNode::needsExecutionScope(VariableNode::AccessKind::LocalSlot),
              "LOCAL 槽位不需要执行位置");
static_assert(!VariableNode::needsExecutionScope(VariableNode::AccessKind::System),
              "System（有存储槽）不需要执行位置");
static_assert(VariableNode::needsExecutionScope(VariableNode::AccessKind::Chara),
              "Chara 需要执行位置");
static_assert(VariableNode::needsExecutionScope(VariableNode::AccessKind::Const),
              "Const 需要执行位置");
static_assert(VariableNode::needsExecutionScope(VariableNode::AccessKind::Dynamic),
              "Dynamic 回退需要执行位置");
// 新契约：字符串形参的私有槽解析（readStringParameterAlias 的
// resolvedStorageName / getStringSlotInCurrentFrame(…, scope)）要 scope，所以 Param 属于
// true 分支 —— 这条 static_assert 就是「Param 不许再退回 false」的编译期证据。
static_assert(VariableNode::needsExecutionScope(VariableNode::AccessKind::Param),
              "形参（字符串私有槽解析）需要执行位置");
static_assert(!VariableNode::needsExecutionScope(VariableNode::AccessKind::Pseudo),
              "Pseudo 由名字命中的原语处理，不需要执行位置");

static QSharedPointer<ExpressionNode> compileFixture(EraParseTable& runtime, const QString& text) {
    // 与 test_statements 同型：AST 由独立的装载表编译，运行表提供声明/类型。
    EraParseTable compiler(nullptr);
    auto ast = compiler.expressionAst(text);
    const auto* current = runtime.lineAt(runtime.currentScript(), runtime.currentLine());
    if (ast) VariableTable::applyTypes(*ast, runtime.variableTable(),
                                       current ? current->scopeKey : QString());
    return ast;
}

static QList<LogicalLine> buildLines(EraParseTable& table, const QStringList& src) {
    const AstResolver resolve = [&table](const QString& e) { return compileFixture(table, e); };
    QList<LogicalLine> out;
    for (int i = 0; i < src.size(); ++i) {
        out.append(AstBuilder::build(src.at(i), ScriptPosition("cond_scope.ERB", i, 0), resolve));
    }
    return out;
}

// 按源码原文找装载后的行（raw 是装载期原文，裁剪后逐字比较）。
static const LogicalLine* findLine(const EraParseTable& table, const QString& script,
                                   const QString& raw) {
    const ScriptData* sd = table.script(script);
    if (!sd) return nullptr;
    for (const LogicalLine& ll : sd->lines) {
        if (ll.raw.trimmed() == raw) return &ll;
    }
    return nullptr;
}

int run_condition_scope(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);

    qDebug() << "Condition scope datum (load-time) regression";
    qDebug() << "===========================================";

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

    // 两个运行时角色（CHARADATA 语义靶子用）。
    storage.addChara(100);
    storage.addChara(200);

    const QStringList src = {
        QStringLiteral("@MAIN"),
        QStringLiteral("CALL A"),
        QStringLiteral("CALL B"),
        QStringLiteral("RETURN"),
        QStringLiteral("@A"),
        QStringLiteral("#DIM SHAREDV = 11"),          // 私有可写变量（键自带作用域）
        QStringLiteral("#DIM CONST PRIVC = 11"),      // 私有常数（标量）
        QStringLiteral("#DIM CONST ARR, 2 = 11, 12"), // 私有常数数组
        QStringLiteral("#DIM CHARADATA CD, 2"),       // 私有 CHARADATA
        QStringLiteral("CD:0:0 = 111"),
        QStringLiteral("CD:1:0 = 222"),
        QStringLiteral("GA = 0"),
        QStringLiteral("GA2 = 0"),
        QStringLiteral("GA3 = 0"),
        QStringLiteral("GA4 = 0"),
        QStringLiteral("GA5 = 0"),
        QStringLiteral("GA6 = 0"),
        QStringLiteral("GA7 = 0"),
        QStringLiteral("GA8 = 0"),
        QStringLiteral("IF SHAREDV == 11"),           // 纯键类
        QStringLiteral("GA = 1"),
        QStringLiteral("ENDIF"),
        QStringLiteral("IF PRIVC == 11"),             // Const
        QStringLiteral("GA2 = 1"),
        QStringLiteral("ENDIF"),
        QStringLiteral("IF ARR:0 == 11"),             // Const 数组
        QStringLiteral("GA3 = 1"),
        QStringLiteral("ENDIF"),
        QStringLiteral("TARGET = 0"),
        QStringLiteral("IF CD:0 == 111"),             // 私有 CHARADATA（角色 0）
        QStringLiteral("GA4 = 1"),
        QStringLiteral("ENDIF"),
        QStringLiteral("TARGET = 1"),
        QStringLiteral("IF CD:0 == 222"),             // 私有 CHARADATA（角色 1）
        QStringLiteral("GA5 = 1"),
        QStringLiteral("ENDIF"),
        QStringLiteral("IF FLAG:0 == 0"),             // System
        QStringLiteral("GA6 = 1"),
        QStringLiteral("ENDIF"),
        QStringLiteral("IF CFLAG:0 == 0"),            // 内建角色变量
        QStringLiteral("GA7 = 1"),
        QStringLiteral("ENDIF"),
        QStringLiteral("IF TA:0:0:0 == 0"),           // Dynamic 回退（TA 是 3 维）
        QStringLiteral("GA8 = 1"),
        QStringLiteral("ENDIF"),
        QStringLiteral("TARGET = 0"),
        QStringLiteral("RETURN"),
        QStringLiteral("@B"),
        QStringLiteral("#DIM SHAREDV = 22"),
        QStringLiteral("#DIM CONST PRIVC = 22"),
        QStringLiteral("#DIM CONST ARR, 2 = 21, 22"),
        QStringLiteral("GB = 0"),
        QStringLiteral("GB2 = 0"),
        QStringLiteral("GB3 = 0"),
        QStringLiteral("IF SHAREDV == 22"),
        QStringLiteral("GB = 1"),
        QStringLiteral("ENDIF"),
        QStringLiteral("IF PRIVC == 22"),
        QStringLiteral("GB2 = 1"),
        QStringLiteral("ENDIF"),
        QStringLiteral("IF ARR:0 == 21"),
        QStringLiteral("GB3 = 1"),
        QStringLiteral("ENDIF"),
        QStringLiteral("RETURN"),
    };

    check(table.loadScript("cond_scope", buildLines(table, src)), "loadScript(cond_scope)");
    table.setEntryPoint("MAIN");
    table.markLoadComplete();

    // ------------------------------------------------------------------
    qDebug() << "\n1) 装载期 datum：哪些条件需要执行位置";
    // ------------------------------------------------------------------
    struct Expect { const char* raw; bool needs; const char* why; };
    const Expect expects[] = {
        {"IF SHAREDV == 11",     false, "函数私有可写变量：键自带作用域"},
        {"IF FLAG:0 == 0",       false, "FLAG 是 System（有存储槽）"},
        {"IF PRIVC == 11",       true,  "私有 #DIM CONST 标量"},
        {"IF ARR:0 == 11",       true,  "私有 #DIM CONST 数组"},
        {"IF CD:0 == 111",       true,  "私有 #DIM CHARADATA"},
        {"IF CFLAG:0 == 0",      true,  "内建角色变量 CFLAG"},
        {"IF TA:0:0:0 == 0",     true,  "Dynamic 回退（有系统元数据、无存储槽）"},
        {"IF SHAREDV == 22",     false, "@B 的私有可写变量同样不需要位置"},
        {"IF PRIVC == 22",       true,  "@B 的私有常数需要位置"},
        {"IF ARR:0 == 21",       true,  "@B 的私有常数数组需要位置"},
    };
    for (const Expect& e : expects) {
        const LogicalLine* ll = findLine(table, "cond_scope", QString::fromUtf8(e.raw));
        check(ll != nullptr, QString("找到条件行：%1").arg(QString::fromUtf8(e.raw)));
        if (ll) check(ll->conditionNeedsScope == e.needs,
                      QString("%1 -> conditionNeedsScope=%2（%3）")
                          .arg(QString::fromUtf8(e.raw))
                          .arg(ll->conditionNeedsScope ? "true" : "false")
                          .arg(QString::fromUtf8(e.why)));
    }

    // 混合条件：任一引用需要位置 -> true。
    {
        // 在独立脚本里加一行混合条件（A/B 两段已定型，不能再增行）。
        VariableStorage ms;
        ProcessState mps;
        EraParseTable mt(&mps);
        ExpressionEvaluator mev;
        mt.setExpressionEvaluator(&mev);
        mt.setVariableStorage(&ms);
        const QStringList mixed = {
            QStringLiteral("@M"),
            QStringLiteral("IF FLAG:0 == 0 && CFLAG:0 == 0"),
            QStringLiteral("MX = 1"),
            QStringLiteral("ENDIF"),
            QStringLiteral("IF 1 == 1"),
            QStringLiteral("MX2 = 1"),
            QStringLiteral("ENDIF"),
            QStringLiteral("RETURN"),
        };
        check(mt.loadScript("mixed", buildLines(mt, mixed)), "loadScript(mixed)");
        mt.setEntryPoint("M");
        mt.markLoadComplete();
        const LogicalLine* mix = findLine(mt, "mixed", QStringLiteral("IF FLAG:0 == 0 && CFLAG:0 == 0"));
        check(mix && mix->conditionNeedsScope, "混合条件 FLAG && CFLAG -> true");
        const LogicalLine* literals = findLine(mt, "mixed", QStringLiteral("IF 1 == 1"));
        check(literals && !literals->conditionNeedsScope,
              "无变量条件 IF 1 == 1 -> false（不取位置）");
        // 非条件行没有 datum（保持默认 false）。
        const LogicalLine* setter = findLine(mt, "mixed", QStringLiteral("MX = 1"));
        check(setter && !setter->conditionNeedsScope, "非条件行 conditionNeedsScope 恒 false");
    }

    // ------------------------------------------------------------------
    qDebug() << "\n1b) 字符串形参（带下标）：readStringParameterAlias 消费 scope";
    // ------------------------------------------------------------------
    {
        VariableStorage ps;
        ProcessState pps;
        EraParseTable pt(&pps);
        ExpressionEvaluator pev;
        pt.setExpressionEvaluator(&pev);
        pt.setVariableStorage(&ps);
        ExecutionEngine peng(&ps, nullptr);
        peng.setParseTable(&pt);
        peng.setExpressionEvaluator(&pev);
        ScriptRunner prun(&pt, &peng, &pps, &ps);
        prun.setExpressionEvaluator(&pev);
        prun.setStepLimit(200000);

        // 三份不同的值，GP 记录条件实际读到哪一份：
        //   m_parameters 的值绑定 = "実引数"（无 scope 时 readParameter 先命中）
        //   全局裸名槽 S:1        = "裸名槽"（无 scope 时按名解析的终局）
        //   本函数私有槽 S:1      = "私槽"  ← 唯一正确的一份
        const QStringList psrc = {
            QStringLiteral("@MAIN"),
            QStringLiteral("#DIMS GLOBAL GLOBAL_S, 3"),      // 全局（裸名）字符串数组
            QStringLiteral("GLOBAL_S:1 '= \"裸名槽\""),
            QStringLiteral("GP = 0"),
            QStringLiteral("CALL PSCOPE(\"実引数\")"),
            QStringLiteral("IF GLOBAL_S:1 == \"裸名槽\""),    // 形参读写没有碰过裸名槽
            QStringLiteral("GQ = 1"),
            QStringLiteral("ENDIF"),
            QStringLiteral("RETURN"),
            QStringLiteral("@PSCOPE(FIX_S)"),             // 字符串形参（传值绑定）
            // 私有字符串数组（形参私有槽）：初值 = 私有槽的内容（每次进函数按计划
            // 重写；形参的实参另走 m_parameters 值绑定，两者互不覆盖 —— 注意
            // writeStructuredValue 对 hasParameter 的名字一律写值绑定，
            // 所以私有槽只能靠声明初值，不能靠 FIX_S:1 '= …）
            QStringLiteral("#DIMS FIX_S, 3 = \"x\", \"私槽\", \"y\""),
            QStringLiteral("SIF FIX_S:1 == \"私槽\""),     // ← 本缺口：带下标的字符串形参
            QStringLiteral("GP = 1"),
            QStringLiteral("SIF FIX_S:1 == \"実引数\""),   // 无 scope 的旧读法 1：值绑定
            QStringLiteral("GP = 2"),
            QStringLiteral("SIF FIX_S:1 == \"裸名槽\""),   // 无 scope 的旧读法 2：裸名槽
            QStringLiteral("GP = 3"),
            QStringLiteral("RETURN"),
        };
        check(pt.loadScript("param_scope", buildLines(pt, psrc)), "loadScript(param_scope)");
        pt.setEntryPoint("MAIN");
        pt.markLoadComplete();

        const LogicalLine* paramCond =
            findLine(pt, "param_scope", QStringLiteral("SIF FIX_S:1 == \"私槽\""));
        check(paramCond != nullptr, "找到字符串形参条件行");
        if (paramCond)
            check(paramCond->conditionNeedsScope,
                  "字符串形参 FIX_S:1 的条件 -> conditionNeedsScope=true（Param 消费 scope）");

        check(prun.runToCompletion() == ExecState::Halt, "param_scope 程序正常结束");
        const qint64 gp = ps.getGlobalInt1DInCurrentFrame("GP", 0);
        check(gp == 1,
              QStringLiteral("条件里的 FIX_S:1 取到形参私有槽 \"私槽\"（GP=%1；"
                             "2 = 读成了 m_parameters 值绑定，"
                             "3 = 读成了全局裸名槽）").arg(gp));
        check(ps.getGlobalInt1DInCurrentFrame("GQ", 0) == 1, "裸名槽 FIX_S:1 未被形参的读写碰过");
        check(ps.getStringSlot(QStringLiteral("GLOBAL_S"), {1}, eravar::kGlobalScope).text
                  == QStringLiteral("裸名槽"),
              "全局裸名槽 FIX_S:1 仍是 \"裸名槽\"");
    }

    // ------------------------------------------------------------------
    qDebug() << "\n2) 语义靶子：同名私有量在 @A/@B 各取各的";
    // ------------------------------------------------------------------
    check(runner.runToCompletion() == ExecState::Halt, "cond_scope 程序正常结束");
    check(storage.getGlobalInt1DInCurrentFrame("GA", 0) == 1,
          "@A 的 IF SHAREDV 取到本段私有值 11（key 自带作用域）");
    check(storage.getGlobalInt1DInCurrentFrame("GB", 0) == 1,
          "@B 的 IF SHAREDV 取到本段私有值 22（key 自带作用域）");
    check(storage.getGlobalInt1DInCurrentFrame("GA2", 0) == 1,
          "@A 的 IF PRIVC 取到本段私有常数 11（scope 参数）");
    check(storage.getGlobalInt1DInCurrentFrame("GB2", 0) == 1,
          "@B 的 IF PRIVC 取到本段私有常数 22（scope 参数）");
    check(storage.getGlobalInt1DInCurrentFrame("GA3", 0) == 1,
          "@A 的 IF ARR:0 取到本段私有常数数组 11（scope 参数）");
    check(storage.getGlobalInt1DInCurrentFrame("GB3", 0) == 1,
          "@B 的 IF ARR:0 取到本段私有常数数组 21（scope 参数）");

    // ------------------------------------------------------------------
    qDebug() << "\n3) 语义靶子：CHARADATA 条件在两个角色上各取各的";
    // ------------------------------------------------------------------
    check(storage.getGlobalInt1DInCurrentFrame("GA4", 0) == 1,
          "TARGET=0 时 IF CD:0 读到角色 0 的 111");
    check(storage.getGlobalInt1DInCurrentFrame("GA5", 0) == 1,
          "TARGET=1 时 IF CD:0 读到角色 1 的 222（角色隔离）");

    // ------------------------------------------------------------------
    qDebug() << "\n4) 语义靶子：忽略位置的 kind 条件仍然为真";
    // ------------------------------------------------------------------
    check(storage.getGlobalInt1DInCurrentFrame("GA6", 0) == 1, "IF FLAG:0 == 0（System）为真");
    check(storage.getGlobalInt1DInCurrentFrame("GA7", 0) == 1, "IF CFLAG:0 == 0（Chara）为真");
    check(storage.getGlobalInt1DInCurrentFrame("GA8", 0) == 1, "IF TA:0:0:0 == 0（Dynamic 回退）为真");

    // ------------------------------------------------------------------
    qDebug() << "\n5) evaluateAst 显式作用域：同一条件 AST 两个 scope 各取各的";
    // ------------------------------------------------------------------
    {
        EraParseTable astCompiler(nullptr);
        const QSharedPointer<ExpressionNode> sharedAst = astCompiler.expressionAst("PRIVC");
        const QString scopeA = table.segmentKeyOfLabel(QStringLiteral("cond_scope"), QStringLiteral("A"));
        const QString scopeB = table.segmentKeyOfLabel(QStringLiteral("cond_scope"), QStringLiteral("B"));
        bool needs = false;
        VariableTable::applyTypes(*sharedAst, table.variableTable(), scopeA,
                                  nullptr, {}, &needs);
        check(needs, "applyTypes 的 needsScope 出参：私有常数 -> true");
        const eravar::ScopeId idA = eravar::internName(scopeA);
        const eravar::ScopeId idB = eravar::internName(scopeB);
        check(evaluator.evaluate(*sharedAst, &storage, nullptr, idA).toLongLong() == 11,
              "显式 scope=A -> PRIVC=11");
        check(evaluator.evaluate(*sharedAst, &storage, nullptr, idB).toLongLong() == 22,
              "显式 scope=B -> PRIVC=22");
    }

    qDebug() << "\n===========================================";
    if (g_failures == 0) {
        qDebug() << "[SUCCESS] condition scope tests passed";
        return 0;
    }
    qDebug() << "[FAILURE]" << g_failures << "check(s) failed";
    return 1;
}
} // namespace

// ===========================================================================
// 原 test_runtime_ref_cache.cpp
// ===========================================================================
namespace runtime_ref_cache {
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
// GETVAR / GETVARS / SETVAR 的「名字文本 -> 变量项」缓存：**契约测试**
//
// 被锁住的东西（每一条都是缓存可能引入的新失效面，与实现无关）：
//   1. 同一文本连续执行 N 次：结果相同，且第 2..N 次都命中（缓存真的生效）。
//   2. 同名但不同段（不同 scopeKey）：互不串（私有变量按段分离）。
//   3. 文本相同、段相同、**脚本被替换**之后：必须拿到新结果（失效点③/④）。
//   4. prepare 对合法输入是 no-op（markupTemplate 恒空）—— 所以缓存不需要
//      为「打印模板」单列一个键维度；而 ignoreTripleSymbols 变了必须整表作废。
//   5. 容量上限 512：满了淘汰最久未用，淘汰后重新解析的结果不变。
//   SETVAR 后立即 GETVAR 的值更新由组48检查；这里保留缓存结构与失效契约。
//
// 全部走 ExtensionRegistry 的**真实调用路径**（与引擎装配同形），不直接调用
// 内部函数 —— 缓存若改变了 GETVAR 的可观察行为，这里必红。
// ---------------------------------------------------------------------------


static int checks = 0;
static int failures = 0;
static void check(bool ok, const QString& what) {
    ++checks;
    if (ok) {
        qInfo().noquote() << "PASS" << what;
    } else {
        ++failures;
        qCritical().noquote() << "FAIL" << what;
    }
}

// 与 EraEngine 装配期相同的接线：解析表提供「名字 -> AST / 属性」，求值器提供
// 「写回」，ExecutionEngine 自己提供 evaluateNode。
struct Rig {
    VariableStorage storage;
    ProcessState state;
    EraParseTable table;
    ExecutionEngine engine;
    ExpressionEvaluator evaluator;

    Rig()
        : table(&state), engine(&storage, nullptr) {
        engine.setParseTable(&table);
        engine.setExpressionEvaluator(&evaluator);
        table.setExpressionEvaluator(&evaluator);
        table.setVariableStorage(&storage);
        evaluator.setExtensionFunctionInvoker(
            [this](const QString& name, const QList<QVariant>& args,
                   const QList<const execution::Expr*>& nodes, QVariant& out) {
                return engine.extensionDispatcher().runExpression(name, args, nodes, out);
            });
        engine.extensionContext().parseVariableReference = [this](const QString& text) { return table.runtimeVariableValue(text); };
        engine.extensionContext().variableFlags = [this](const QString& name) { return table.variableFlags(name); };
        engine.extensionContext().assignVariable = [this](const execution::Expr& target, const QVariant& value) {
                return evaluator.assignNodeValue(target, &storage, nullptr, value);
            };;
    }

    void load(const QString& script, const QStringList& source, bool header = false) {
        QList<LogicalLine> lines;
        lines.reserve(source.size());
        for (int i = 0; i < source.size(); ++i) {
            lines.append(AstBuilder::build(source.at(i), ScriptPosition(script, i, 0),
                [this](const QString& text) { return table.expressionAst(text); }));
        }
        table.loadScript(script, lines, header);
    }

    // 真实调用路径：`GETVAR("...")`。失败时把错误文本放进 *err。
    QVariant get(const QString& fn, const QString& text, QString* err = nullptr) {
        QVariant out;
        try {
            if (!engine.extensionDispatcher().runExpression(fn, {QVariant(text)}, {}, out)) return QVariant();
        } catch (const std::exception& e) {
            if (err) *err = QString::fromUtf8(e.what());
            return QVariant();
        }
        return out;
    }
    qint64 getvar(const QString& text, QString* err = nullptr) {
        return get(QStringLiteral("GETVAR"), text, err).toLongLong();
    }
    QString getvars(const QString& text, QString* err = nullptr) {
        return get(QStringLiteral("GETVARS"), text, err).toString();
    }
    bool setvar(const QString& text, const QVariant& value) {
        QVariant out;
        try {
            return engine.extensionDispatcher().runExpression(QStringLiteral("SETVAR"),
                                                     {QVariant(text), value}, {}, out);
        } catch (const std::exception&) {
            return false;
        }
    }
};

// 行号按 raw 文本找（不手写魔术下标）。
static int lineOf(const EraParseTable& table, const QString& script, const QString& prefix) {
    const ScriptData* sd = table.script(script);
    if (!sd) return -1;
    for (int i = 0; i < sd->lines.size(); ++i) {
        if (sd->lines.at(i).raw.trimmed().startsWith(prefix)) return i;
    }
    return -1;
}

int run_runtime_ref_cache(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);

    // ---- 1) 同一文本连续 N 次：结果相同 + 命中 N-1 -------------------------
    {
        Rig rig;
        // TESTARR 声明在头文件里 = 广域：测试可以直接写存储，不必先跑脚本。
        rig.load(QStringLiteral("g.ERH"), {QStringLiteral("#DIM TESTARR, 4")}, /*header=*/true);
        rig.load(QStringLiteral("cache.ERB"), {
            QStringLiteral("@MAIN"),
            QStringLiteral("RETURN"),
        });
        rig.table.markLoadComplete();
        const int mainLine = lineOf(rig.table, QStringLiteral("cache.ERB"), QStringLiteral("@MAIN"));
        check(mainLine >= 0, QStringLiteral("1.0 找到 @MAIN 段"));
        rig.table.setPosition(QStringLiteral("cache.ERB"), mainLine, false);
        rig.storage.setGlobalInt1D(QStringLiteral("TESTARR"), 1, 7, eravar::kGlobalScope);
        check(rig.storage.getGlobalInt1D(QStringLiteral("TESTARR"), 1, eravar::kGlobalScope) == 7,
              QStringLiteral("1.0b 存储写入生效（否则本节是空测）"));

        bool allSame = true;
        for (int i = 0; i < 10; ++i) allSame &= rig.getvar(QStringLiteral("TESTARR:1")) == 7;
        check(allSame, QStringLiteral("1.1 同一 GETVAR(\"TESTARR:1\") 连续 10 次都是 7"));
        check(rig.table.runtimeRefCacheSize() == 1,
              QStringLiteral("1.3 只解析出一条缓存条目（按 (文本, 段) 去重）"));
        // 空白差异 = 同一个输入（解析入口自己也只 trim）→ 不应产生第二条。
        check(rig.getvar(QStringLiteral("  TESTARR:1 ")) == 7 && rig.table.runtimeRefCacheSize() == 1,
              QStringLiteral("1.4 前后空白不制造第二条缓存"));
        const auto lowered = rig.table.runtimeVariableValue(QStringLiteral("TESTARR:1"));
        check(lowered && lowered == rig.table.runtimeVariableValue(QStringLiteral("  TESTARR:1 ")),
              QStringLiteral("1.4b 同一缓存条目复用已生成的 IR"));
        // 失败解析（空文本 -> 空 AST）不写缓存，也不影响既有条目。
        QString err;
        rig.getvar(QStringLiteral(""), &err);
        check(err.contains(QStringLiteral("不是变量")) && rig.table.runtimeRefCacheSize() == 1,
              QStringLiteral("1.5 空文本报「不是变量」且不写缓存"));
        check(rig.getvar(QStringLiteral("1+2"), &err) == 0
                  && err.contains(QStringLiteral("不是变量")),
              QStringLiteral("1.6 非变量表达式「1+2」报「不是变量」"));
    }

    // ---- 2) 同名不同段：互不串 ---------------------------------------------
    {
        Rig rig;
        rig.load(QStringLiteral("scope.ERB"), {
            QStringLiteral("@MAIN"),
            QStringLiteral("RETURN"),          // 1
            QStringLiteral("@SEG_A"),          // 2
            QStringLiteral("#DIM PRIVX"),      // 3
            QStringLiteral("COUNT:0 = 0"),     // 4
            QStringLiteral("RETURN"),          // 5
            QStringLiteral("@SEG_B"),          // 6
            QStringLiteral("#DIM PRIVX"),      // 7
            QStringLiteral("COUNT:0 = 0"),     // 8
            QStringLiteral("RETURN"),          // 9
        });
        rig.table.markLoadComplete();
        const int a = lineOf(rig.table, QStringLiteral("scope.ERB"), QStringLiteral("@SEG_A")) + 2;
        const int b = lineOf(rig.table, QStringLiteral("scope.ERB"), QStringLiteral("@SEG_B")) + 2;
        check(a > 0 && b > 0, QStringLiteral("2.0 找到两段的语句行"));

        rig.table.setPosition(QStringLiteral("scope.ERB"), a, false);
        check(rig.setvar(QStringLiteral("PRIVX"), qint64(5)), QStringLiteral("2.1 SETVAR 写 A 段 PRIVX"));
        rig.table.setPosition(QStringLiteral("scope.ERB"), b, false);
        check(rig.setvar(QStringLiteral("PRIVX"), qint64(9)), QStringLiteral("2.2 SETVAR 写 B 段 PRIVX"));

        // 组48交替调用A/B段检查值隔离；这里核对缓存条目及AST访问键。
        check(rig.table.runtimeRefCacheSize() == 2,
              QStringLiteral("2.4 同名不同段 = 两条缓存条目"));
        // 段身份必须真的进了键：直接看 AST 的访问键。
        rig.table.setPosition(QStringLiteral("scope.ERB"), a, false);
        const auto astA = rig.table.runtimeVariableReference(QStringLiteral("PRIVX"));
        rig.table.setPosition(QStringLiteral("scope.ERB"), b, false);
        const auto astB = rig.table.runtimeVariableReference(QStringLiteral("PRIVX"));
        const auto* va = astA ? static_cast<const VariableNode*>(astA.data()) : nullptr;
        const auto* vb = astB ? static_cast<const VariableNode*>(astB.data()) : nullptr;
        check(va && vb && va->accessKey.debugKeyText() != vb->accessKey.debugKeyText(),
              QStringLiteral("2.5 两段的 AST 访问键不同（段身份确实在键里）"));
    }

    // ---- 3) 脚本替换后必须失效（最容易漏的一条）----------------------------
    // 用一个**能被 GETVAR 看见**的差异：`#DIM CONST` 的加入会改变下标的解析
    // （CONSTIDX 从「未声明变量 -> 0」变成「常量 -> 1」），于是同一个文本
    // "ARR:CONSTIDX" 必须读到另一个元素。AST 若被旧缓存复用，答案就是旧的。
    {
        Rig rig;
        rig.load(QStringLiteral("g.ERH"), {QStringLiteral("#DIM ARR, 4")}, /*header=*/true);
        rig.load(QStringLiteral("main.ERB"), {
            QStringLiteral("@MAIN"),
            QStringLiteral("RETURN"),
        });
        rig.load(QStringLiteral("late.ERH"), {QStringLiteral("; 还没有 CONSTIDX")}, /*header=*/true);
        rig.table.markLoadComplete();
        const int mainLine = lineOf(rig.table, QStringLiteral("main.ERB"), QStringLiteral("@MAIN"));
        rig.table.setPosition(QStringLiteral("main.ERB"), mainLine, false);
        rig.storage.setGlobalInt1DInCurrentFrame(QStringLiteral("ARR"), 0, 10);
        rig.storage.setGlobalInt1DInCurrentFrame(QStringLiteral("ARR"), 1, 20);

        check(rig.getvar(QStringLiteral("ARR:CONSTIDX")) == 10,
              QStringLiteral("3.1 装载①：CONSTIDX 未声明 -> 下标 0 -> 10"));
        check(rig.table.runtimeRefCacheSize() == 1, QStringLiteral("3.2 条目已进缓存"));

        // 增量装载：late.ERH 加上 `#DIM CONST CONSTIDX = 1`。
        check(rig.table.beginIncrementalLoad(), QStringLiteral("3.3 beginIncrementalLoad"));
        rig.load(QStringLiteral("late.ERH"),
                 {QStringLiteral("#DIM CONST CONSTIDX = 1")}, /*header=*/true);
        rig.table.markLoadComplete();
        rig.table.setPosition(QStringLiteral("main.ERB"), mainLine, false);

        check(rig.getvar(QStringLiteral("ARR:CONSTIDX")) == 20,
              QStringLiteral("3.4 装载②：同一文本必须拿到新结论（下标 1 -> 20）"));
        // 3.5（原「旧缓存条目没有复活」）由 3.4 的结果本身证明：缓存若复活，这里会读成 10。
        check(rig.getvar(QStringLiteral("CONSTIDX")) == 1,
              QStringLiteral("3.6 新常量本身也认得（GETVAR(\"CONSTIDX\") = 1）"));
    }

    // ---- 4) print 模板：prepare 对合法输入是 no-op；开关变了整表作废 --------
    {
        Rig rig;
        rig.load(QStringLiteral("tpl.ERB"), {
            QStringLiteral("@MAIN"),
            QStringLiteral("#DIMS S"),
            QStringLiteral("S '= \"x\""),
            QStringLiteral("RETURN"),
        });
        rig.table.markLoadComplete();
        const int line = lineOf(rig.table, QStringLiteral("tpl.ERB"), QStringLiteral("S '="));
        rig.table.setPosition(QStringLiteral("tpl.ERB"), line, false);
        const auto ast = rig.table.runtimeVariableReference(QStringLiteral("S"));
        check(ast && ast->kind() == NodeKind::Variable,
              QStringLiteral("4.1 \"S\" 解析为单个变量项"));
        check(ast && ast->markupTemplate.isNull(),
              QStringLiteral("4.2 合法输入的 prepare 是 no-op（markupTemplate 空）"));
        const auto again = rig.table.runtimeVariableReference(QStringLiteral("S"));
        check(again.data() == ast.data(),
              QStringLiteral("4.3 第二次拿到的是**同一个** AST（共享，不深拷贝）"));

        // ignoreTripleSymbols 是 StrForm **解析**的输入，但它只在**世代边界**
        // 快照（每次调用去问 provider 实测 ~10 µs，见 syncRuntimeRefCache 的注释；
        // 而它对 GETVAR 族合法输入没有可观察影响：StrForm 文本一律「不是变量」）。
        // 于是两条断言一起锁住这个取舍：同一世代内不查 provider；下一次装载重读。
        bool triple = false;
        rig.evaluator.setFormIgnoreProvider([&triple] { return triple; });
        (void)rig.table.runtimeVariableReference(QStringLiteral("S"));
        triple = true;
        const auto sameGen = rig.table.runtimeVariableReference(QStringLiteral("S"));
        check(sameGen.data() == ast.data(),
              QStringLiteral("4.4 同一世代内命中同一条 AST（不重新解析 → 不逐次查 provider）"));
        // 世代边界（增量装载）重新快照 provider -> 整表作废。
        check(rig.table.beginIncrementalLoad(), QStringLiteral("4.5 进入下一装载世代"));
        rig.load(QStringLiteral("tpl.ERB"), {
            QStringLiteral("@MAIN"),
            QStringLiteral("#DIMS S"),
            QStringLiteral("S '= \"x\""),
            QStringLiteral("RETURN"),
        });
        rig.table.markLoadComplete();
        rig.table.setPosition(QStringLiteral("tpl.ERB"), line, false);
        const auto afterReload = rig.table.runtimeVariableReference(QStringLiteral("S"));
        check(afterReload.data() != ast.data(),
              QStringLiteral("4.6 装载世代边界重新快照并作废（同文本重新解析出新 AST）"));
    }

    // ---- 5) 容量上限与淘汰 -------------------------------------------------
    {
        Rig rig;
        // CAPARR:0 是**有值的广域数组元素**：它的答案（111）与洪水里的
        // 未声明名（恒 0）不同 —— 旧条目被别的 AST 顶替时这里立刻读成 0。
        rig.load(QStringLiteral("cap.ERH"),
                 {QStringLiteral("#DIM CAPARR, 2")}, /*header=*/true);
        rig.load(QStringLiteral("cap.ERB"), {
            QStringLiteral("@MAIN"),
            QStringLiteral("RETURN"),
        });
        rig.table.markLoadComplete();
        const int line = lineOf(rig.table, QStringLiteral("cap.ERB"), QStringLiteral("@MAIN"));
        rig.table.setPosition(QStringLiteral("cap.ERB"), line, false);
        rig.storage.setGlobalInt1D(QStringLiteral("CAPARR"), 0, 111, eravar::kGlobalScope);

        const int cap = EraParseTable::kRuntimeRefCacheCapacity;
        check(cap == 512, QStringLiteral("5.0 容量上限 = 512"));
        check(rig.getvar(QStringLiteral("CAPARR:0")) == 111,
              QStringLiteral("5.0b 先建立一条「有值」的条目（=111）"));

        for (int i = 0; i < cap + 100; ++i) {
            rig.getvar(QStringLiteral("GEN_%1:0").arg(i));
        }
        check(rig.table.runtimeRefCacheSize() == cap,
              QStringLiteral("5.1 溢出后条目数保持在上限内（%1）").arg(cap));
        // 最近插入的仍在表内：再读一次不改变条目数（未越过上限、未被误伤）。
        rig.getvar(QStringLiteral("GEN_%1:0").arg(cap + 99));
        check(rig.table.runtimeRefCacheSize() == cap,
              QStringLiteral("5.2 最近插入的条目仍在表内（LRU 不误伤新条目）"));
        // 最早的已被淘汰：重新解析，但结果必须仍然正确。
        check(rig.getvar(QStringLiteral("GEN_0:0")) == 0,
              QStringLiteral("5.3 被淘汰的条目重新解析，结果正确"));
        // 淘汰后同一个键必须拿到**它自己的**解析结果（不能被别的名字的 AST 顶替）。
        check(rig.getvar(QStringLiteral("CAPARR:0")) == 111,
              QStringLiteral("5.4 被淘汰的键重新解析出自己的值（111，不是别人的 0）"));
    }

    // 组41/42覆盖数组排序、填充的脚本结果。保留共享AST下标不可被写操作改写的契约。
    {
        Rig rig;
        rig.load("arrays.ERB", {"@MAIN", "#DIM KEYS, 4", "#DIM MATRIX, 4, 2", "RETURN"});
        rig.table.markLoadComplete();
        rig.table.setPosition("arrays.ERB", lineOf(rig.table, "arrays.ERB", "RETURN"), false);
        const auto cached = rig.table.runtimeVariableReference("MATRIX:1:1");
        check(cached && cached->kind() == NodeKind::Variable, "cache multidimensional variable AST");
        if (cached && cached->kind() == NodeKind::Variable) {
            const auto eval = [&](const QString& text) {
                const auto ast = rig.table.runtimeVariableReference(text);
                if (!ast) throw std::runtime_error("array fixture failed to parse");
                return rig.evaluator.evaluate(*ast, &rig.storage);
            };
            check(rig.setvar("KEYS:0", qint64(30)) && rig.setvar("KEYS:1", qint64(10))
                      && rig.setvar("KEYS:2", qint64(20)), "initialize sort fixture");
            (void)eval("ARRAYMSORT(KEYS,MATRIX)");
            (void)eval("VARSETEX(\"MATRIX:1:1\",7,1,0,2)");
            check(rig.table.runtimeVariableReference("MATRIX:1:1").data() == cached.data(),
                  "array writes preserve cached AST identity");
            const auto& cachedVar = static_cast<const VariableNode&>(*cached);
            check(cachedVar.indices().size() == 2
                && rig.evaluator.evaluate(*cachedVar.indices()[0], &rig.storage).toLongLong() == 1
                && rig.evaluator.evaluate(*cachedVar.indices()[1], &rig.storage).toLongLong() == 1,
                "array writes leave cached reference indices intact");
        }
    }

    qInfo().noquote() << QStringLiteral("---- %1 条断言，%2 条失败").arg(checks).arg(failures);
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
    failures += suite_scope::scope_plumbing::run_scope_plumbing(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_scope::bind_defaults::run_bind_defaults(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_scope::private_scope_table::run_private_scope_table(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_scope::segment_scope::run_segment_scope(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_scope::condition_scope::run_condition_scope(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_scope::runtime_ref_cache::run_runtime_ref_cache(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    return failures == 0 ? 0 : 1;
}
