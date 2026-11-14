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

#include <QCoreApplication>
#include <QDebug>

#include "ast/ast_builder.h"
#include "ast/expression_evaluator.h"
#include "ast/name_interner.h"
#include "ast/variable_table.h"
#include "era_parse_table.h"
#include "execution_engine.h"
#include "process_state.h"
#include "script_runner.h"
#include "variable_storage.h"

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

int main(int argc, char* argv[]) {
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
        QStringLiteral("#DIM REF FIX_A, 3"),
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
          "REF formal still aliases the caller array (#DIM REF FIX_A, 3 -> ARR:1 == 7)");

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