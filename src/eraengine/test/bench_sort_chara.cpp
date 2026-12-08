/*
 * emuera —— Emuera（ERB 脚本引擎）的 Qt6 + QML/C++ 移植
 * Copyright (C) 2026 yigekuyou
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
// Standalone benchmark: bench_sort_chara [iterations] (default: 20).
// Use this identical source on baseline and candidate revisions. Only existing
// public engine APIs are used; no dependency on test_sort_chara or sort internals.

#include <QCoreApplication>
#include <QDebug>
#include <QStringList>

#include <chrono>
#include <iomanip>
#include <iostream>

#include "ast/eval/expression_evaluator.h"
#include "era_parse_table.h"
#include "execution_engine.h"
#include "process_state.h"
#include "script_runner.h"
#include "variable_storage.h"

namespace {
bool runBenchmark(int count, int iterations)
{
    VariableStorage storage;
    ProcessState state;
    EraParseTable table(&state);
    ExpressionEvaluator evaluator;
    ExecutionEngine engine(&storage, nullptr);
    table.setVariableStorage(&storage);
    table.setExpressionEvaluator(&evaluator);
    engine.setParseTable(&table);
    engine.setExpressionEvaluator(&evaluator);
    ScriptRunner runner(&table, &engine, &state, &storage);
    runner.setExpressionEvaluator(&evaluator);
    runner.setStepLimit(100);
    QStringList errors;
    QObject::connect(&engine, &ExecutionEngine::errorOccurred,
                     [&errors](const QString& error) { errors.append(error); });
    QObject::connect(&runner, &ScriptRunner::errorOccurred,
                     [&errors](const QString& error) { errors.append(error); });

    // Parse/finalize once. Each entry executes exactly one SORTCHARA and RETURN.
    const QString script = QStringLiteral("BENCH_SORT_CHARA.ERB");
    const QString backEntry = QStringLiteral("BENCH_BACK");
    const QString forwardEntry = QStringLiteral("BENCH_FORWARD");
    const QStringList source{
        QStringLiteral("@BENCH_BACK"),
        QStringLiteral("#DIM GLOBAL CHARADATA SORT_KEY, 5"),
        QStringLiteral("#DIMS GLOBAL CHARADATA SORT_TEXT, 8"),
        QStringLiteral("SORTCHARA SORT_KEY:4, BACK"),
        QStringLiteral("RETURN"),
        QStringLiteral("@BENCH_FORWARD"),
        QStringLiteral("SORTCHARA SORT_KEY:4, FORWARD"),
        QStringLiteral("RETURN"),
    };
    const auto built = table.buildScriptAst(script, source);
    if (!table.loadScript(script, built)) {
        qCritical() << "FAIL: benchmark script did not load";
        return false;
    }
    table.markLoadComplete();
    const auto* loadedScript = table.script(script);
    if (!loadedScript) {
        qCritical() << "FAIL: loaded benchmark script missing";
        return false;
    }
    for (const auto& line : loadedScript->lines) {
        if (line.isError) {
            qCritical().noquote() << "FAIL: invalid benchmark line:" << line.raw;
            return false;
        }
    }

    // Unique reverse-ordered keys give an independent, exact identity oracle.
    // A little integer/string payload also checks that whole characters move.
    const QString keyName = QStringLiteral("SORT_KEY");
    const QString noName = QStringLiteral("NO");
    const QString stringName = QStringLiteral("SORT_TEXT");
    QStringList markers;
    markers.reserve(count);
    for (int original = 0; original < count; ++original) {
        markers.append(QStringLiteral("identity-%1").arg(original));
        storage.addChara(100 + original);
        storage.setCharaInt(noName, original, 0, original);
        storage.setCharaInt(keyName, original, 4, count - 1 - original);
        storage.setCharaInt(keyName, original, 3, 1000 + original);
        storage.setCharaStr(stringName, original, 7, markers.at(original));
    }
    const int targetIdentity = 0;
    const int assiIdentity = count / 3;
    storage.setMaster(0, -1);
    storage.setTarget(0, targetIdentity);
    storage.setAssi(0, assiIdentity);

    const auto validate = [&](bool ascending) {
        if (storage.charaNum() != count || storage.getMaster(0) != -1) {
            qCritical() << "FAIL:" << count << "characters: count/MASTER changed";
            return false;
        }
        const qint64 targetPosition = ascending ? count - 1 - targetIdentity : targetIdentity;
        const qint64 assiPosition = ascending ? count - 1 - assiIdentity : assiIdentity;
        if (storage.getTarget(0) != targetPosition || storage.getAssi(0) != assiPosition
            || storage.charaCsvNo(static_cast<int>(targetPosition)) != 100 + targetIdentity
            || storage.charaCsvNo(static_cast<int>(assiPosition)) != 100 + assiIdentity) {
            qCritical() << "FAIL:" << count << "characters: TARGET/ASSI lost identity";
            return false;
        }
        for (int pos = 0; pos < count; ++pos) {
            const int original = ascending ? count - 1 - pos : pos;
            const qint64 expectedKey = ascending ? pos : count - 1 - pos;
            if (storage.charaCsvNo(pos) != 100 + original
                || storage.getCharaInt(noName, pos, 0) != original
                || storage.getCharaInt(keyName, pos, 4) != expectedKey
                || storage.getCharaInt(keyName, pos, 3) != 1000 + original
                || storage.getCharaStr(stringName, pos, 7) != markers.at(original)) {
                qCritical() << "FAIL:" << count << "characters at position" << pos
                            << (ascending ? "FORWARD" : "BACK")
                            << "order/payload mismatch";
                return false;
            }
        }
        return true;
    };
    const auto checkRun = [&](ExecState result, bool ascending) {
        if (result != ExecState::Halt || !errors.isEmpty()) {
            qCritical().noquote() << "FAIL:" << count << "characters: runner failed:"
                                 << errors.join(QStringLiteral("; "));
            return false;
        }
        return validate(ascending);
    };

    // End warmup in ascending order, so the first timed BACK and all following
    // alternating runs must move characters rather than sort an unchanged order.
    // Two full direction pairs also warm the BACK path with real movement.
    for (int warmup = 0; warmup < 4; ++warmup) {
        const bool ascending = (warmup % 2) != 0;
        table.setEntryPoint(ascending ? forwardEntry : backEntry);
        if (!checkRun(runner.runToCompletion(), ascending)) return false;
    }

    using Clock = std::chrono::steady_clock;
    std::chrono::duration<double, std::milli> elapsed{0};
    for (int iteration = 0; iteration < iterations; ++iteration) {
        const bool ascending = (iteration % 2) != 0;
        table.setEntryPoint(ascending ? forwardEntry : backEntry);
        const auto start = Clock::now();
        const ExecState result = runner.runToCompletion();
        const auto finish = Clock::now();
        elapsed += finish - start;
        // Check every iteration, including either final direction for odd counts.
        // Entry selection, parsing, setup, checks and reporting are not timed.
        if (!checkRun(result, ascending)) return false;
    }
    std::cout << "characters=" << count << " iterations=" << iterations
              << " ms/iteration=" << std::fixed << std::setprecision(6)
              << elapsed.count() / iterations << " (BACK/FORWARD, verified)\n";
    return true;
}
} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    const QStringList args = app.arguments();
    int iterations = 20;
    bool valid = args.size() <= 2;
    if (valid && args.size() == 2) iterations = args.at(1).toInt(&valid);
    if (!valid || iterations <= 0) {
        qCritical() << "Usage: bench_sort_chara [positive iterations] (default: 20)";
        return 1;
    }

    // Keep default work bounded; larger counts/iterations can be costly on the
    // baseline. One iteration means one SORTCHARA, alternating BACK/FORWARD.
    for (const int count : {100, 1000, 4000}) {
        if (!runBenchmark(count, iterations)) return 1;
    }
    return 0;
}
