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

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QStringList>

#include "eraengine.h"
#include "era_parse_table.h"
#include "parse_diagnostic.h"
#include "process_state.h"
#include "execution_engine.h"
#include "script_runner.h"
#include "variable_storage.h"
#include "ast/expression_evaluator.h"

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

    // `CLEAR` 是**故意**留在 28_DOC_FLOW.ERB 里的「报错探针」（C# 只有
    // CLEARLINE，没有 CLEAR）：用来验证未知指令会不会被报出来。这条断言把
    // 「报错是否正常」变成自动化检查 —— 探针被误删、或者检测坏掉，这里都会红。
    QStringList unknownInstructions;
    for (const ParseDiagnostic& d : all) {
        if (d.code == DiagCode::kUnknownInstruction)
            unknownInstructions << QStringLiteral("%1:%2 %3").arg(d.file).arg(d.line).arg(d.message);
    }
    check(unknownInstructions.size() == 1
              && unknownInstructions.first().contains(QLatin1String("28_DOC_FLOW.ERB"))
              && unknownInstructions.first().contains(QLatin1String("CLEAR")),
          QStringLiteral("1) 未知指令探针（28_DOC_FLOW.ERB 的 CLEAR）仍被报出（得到 %1 条：%2）")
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

int main(int argc, char** argv) {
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
