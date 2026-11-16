/*
 * emuera —— Emuera（ERB 脚本引擎）的 Qt6 + QML/C++ 移植
 * Copyright (C) 2026 yigekuyou
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
// Real load/finalize/ScriptRunner/ExecutionEngine coverage for SORTCHARA.
// Expected orders contain original slot identities, not sorted key values:
// equal keys must stay stable and every character's payload must travel with it.

#include <QCoreApplication>
#include <QDebug>
#include <QList>
#include <QStringList>

#include "ast/expression_evaluator.h"
#include "era_parse_table.h"
#include "execution_engine.h"
#include "process_state.h"
#include "script_runner.h"
#include "variable_storage.h"

namespace {
int failures = 0;
int assertions = 0;

void check(bool ok, const QString& message)
{
    ++assertions;
    if (!ok) {
        ++failures;
        qCritical().noquote() << "FAIL" << message;
    }
}

struct SortCase {
    QString label;
    QList<qint64> keys;
    QStringList stringKeys;
    QStringList commands;
    QList<int> expected;
    qint64 master = -1;
    qint64 target = 0;
    qint64 assi = 0;
};

void runCase(const SortCase& test)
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

    const QString script = QStringLiteral("SORT_CHARA.ERB");
    // ERB sharp declarations must follow a function label. GLOBAL keeps the
    // script binding and host setup/readback on the same unqualified storage key.
    QStringList source{QStringLiteral("@MAIN"),
                       QStringLiteral("#DIM GLOBAL CHARADATA SORT_MATRIX, 2, 3")};
    source.append(test.commands);
    source.append(QStringLiteral("RETURN"));
    const auto built = table.buildScriptAst(script, source);
    const bool loaded = table.loadScript(script, built);
    check(loaded, test.label + QStringLiteral(": loads"));
    if (!loaded) return;
    table.markLoadComplete();
    const auto* loadedScript = table.script(script);
    check(loadedScript != nullptr, test.label + QStringLiteral(": loaded script exists"));
    if (!loadedScript) return;
    for (const auto& line : loadedScript->lines)
        check(!line.isError, test.label + QStringLiteral(": valid finalized line: ") + line.raw);

    // Fail at setup if the public load path ignored or mis-scoped the declaration.
    const auto* matrix = table.variableTable().find(QStringLiteral("SORT_MATRIX"));
    const bool matrixReady = matrix && matrix->scope == VarScope::Global
        && matrix->isCharaData && matrix->type == OperandType::Int
        && matrix->dimension == 2 && matrix->lengths == QList<int>({2, 3})
        && matrix->elementCount == 6
        && storage.isCharaDataVariable(QStringLiteral("SORT_MATRIX"))
        && storage.charaDataDimension(QStringLiteral("SORT_MATRIX")) == 2;
    check(matrixReady, test.label + QStringLiteral(": global 2D CHARADATA declaration finalized"));
    if (!matrixReady) return;

    const int count = static_cast<int>(test.keys.size());
    check(test.expected.size() == count, test.label + QStringLiteral(": complete expected order"));
    if (test.expected.size() != count) return;
    for (int slot = 0; slot < count; ++slot) {
        // Distinct CSV numbers also check the character list, independently of NO.
        storage.addChara(100 + slot);
        storage.setCharaInt(QStringLiteral("NO"), slot, 0, test.keys.at(slot));
        storage.setCharaInt(QStringLiteral("CFLAG"), slot, 4, test.keys.at(slot));
        storage.setCharaInt(QStringLiteral("CFLAG"), slot, 3, 1000 + slot);
        storage.setCharaInt3D(QStringLiteral("SORT_MATRIX"), slot, 1, 2, test.keys.at(slot));
        storage.setCharaInt3D(QStringLiteral("SORT_MATRIX"), slot, 0, 1, 2000 + slot);
        storage.setCharaStr(QStringLiteral("CSTR"), slot, 4, test.stringKeys.value(slot));
        storage.setCharaStr(QStringLiteral("CSTR"), slot, 7,
                            QStringLiteral("marker-%1").arg(slot));
        storage.setCharaStr(QStringLiteral("NAME"), slot, 0,
                            QStringLiteral("name-%1").arg(slot));
    }
    // Read back before sorting so missing geometry or discarded writes cannot
    // turn the multidimensional permutation coverage into zero-only payloads.
    bool matrixSeeded = true;
    for (int slot = 0; slot < count; ++slot) {
        const bool keyReady = storage.getCharaInt3D(QStringLiteral("SORT_MATRIX"), slot, 1, 2)
            == test.keys.at(slot);
        const qint64 marker = storage.getCharaInt3D(QStringLiteral("SORT_MATRIX"), slot, 0, 1);
        const bool markerReady = marker != 0 && marker == 2000 + slot;
        check(keyReady, test.label + QStringLiteral(": seeded 2D key at slot %1").arg(slot));
        check(markerReady, test.label + QStringLiteral(": seeded nonzero 2D marker at slot %1").arg(slot));
        matrixSeeded = matrixSeeded && keyReady && markerReady;
    }
    if (!matrixSeeded) return;

    storage.setMaster(0, test.master);
    storage.setTarget(0, test.target);
    storage.setAssi(0, test.assi);
    table.setEntryPoint(QStringLiteral("MAIN"));
    check(runner.runToCompletion() == ExecState::Halt,
          test.label + QStringLiteral(": script halts"));
    check(errors.isEmpty(), test.label + QStringLiteral(": no runtime errors: ")
                               + errors.join(QStringLiteral("; ")));
    check(storage.charaNum() == count, test.label + QStringLiteral(": character count"));
    check(storage.getMaster(0) == test.master, test.label + QStringLiteral(": MASTER unchanged"));

    // This deliberately uses the explicit expected order, not the production
    // permutation algorithm. Invalid references retain their full qint64 value.
    const auto remapped = [&test, count](qint64 oldSlot) -> qint64 {
        if (oldSlot < 0 || oldSlot >= count) return oldSlot;
        return test.expected.indexOf(static_cast<int>(oldSlot));
    };
    check(storage.getTarget(0) == remapped(test.target),
          test.label + QStringLiteral(": TARGET follows character"));
    check(storage.getAssi(0) == remapped(test.assi),
          test.label + QStringLiteral(": ASSI follows character"));
    for (int pos = 0; pos < count; ++pos) {
        const int original = test.expected.at(pos);
        const QString label = test.label + QStringLiteral(": position %1 original %2: ")
                                                .arg(pos).arg(original);
        check(storage.charaCsvNo(pos) == 100 + original, label + QStringLiteral("CSV identity"));
        check(storage.getCharaInt(QStringLiteral("NO"), pos, 0) == test.keys.at(original),
              label + QStringLiteral("NO"));
        check(storage.getCharaInt(QStringLiteral("CFLAG"), pos, 4) == test.keys.at(original),
              label + QStringLiteral("indexed integer key"));
        check(storage.getCharaInt(QStringLiteral("CFLAG"), pos, 3) == 1000 + original,
              label + QStringLiteral("integer marker"));
        check(storage.getCharaInt3D(QStringLiteral("SORT_MATRIX"), pos, 1, 2) == test.keys.at(original),
              label + QStringLiteral("multidimensional integer key"));
        check(storage.getCharaInt3D(QStringLiteral("SORT_MATRIX"), pos, 0, 1) == 2000 + original,
              label + QStringLiteral("multidimensional integer marker"));
        check(storage.getCharaStr(QStringLiteral("CSTR"), pos, 4) == test.stringKeys.value(original),
              label + QStringLiteral("indexed string key"));
        check(storage.getCharaStr(QStringLiteral("CSTR"), pos, 7)
                  == QStringLiteral("marker-%1").arg(original),
              label + QStringLiteral("string marker"));
        check(storage.getCharaStr(QStringLiteral("NAME"), pos, 0)
                  == QStringLiteral("name-%1").arg(original),
              label + QStringLiteral("scalar string marker"));
    }
}
} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    const QList<SortCase> cases{
        {"default NO forward, long cycle", {4, 1, 3, 0, 2}, {},
         {"SORTCHARA"}, {3, 1, 4, 2, 0}, -1, 0, 3},
        {"default NO back, direction only", {4, 1, 3, 0, 2}, {},
         {"SORTCHARA BACK"}, {0, 2, 4, 1, 3}, -1, 1, 3},
        {"indexed integer forward with duplicate keys", {2, 1, 2, 1, 2}, {},
         {"SORTCHARA CFLAG:4, FORWARD"}, {1, 3, 0, 2, 4}, -1, 0, 3},
        {"indexed integer back with duplicate keys", {2, 1, 2, 1, 2}, {},
         {"SORTCHARA CFLAG:4, BACK"}, {0, 2, 4, 1, 3}, -1, 2, 1},
        {"repeated forward then back preserves equal-key identities", {2, 1, 2, 1, 2}, {},
         {"SORTCHARA CFLAG:4, FORWARD", "SORTCHARA CFLAG:4, BACK"},
         {0, 2, 4, 1, 3}, -1, 3, 0},
        {"all equal back is stable", {7, 7, 7, 7}, {},
         {"SORTCHARA BACK"}, {0, 1, 2, 3}, -1, 2, 0},
        {"already sorted leaves references", {-9, 0, 4, 8}, {},
         {"SORTCHARA FORWARD"}, {0, 1, 2, 3}, -1, 3, 1},
        {"reversed keys with disjoint swaps", {5, 4, 3, 2, 1, 0}, {},
         {"SORTCHARA"}, {5, 4, 3, 2, 1, 0}, -1, 0, 5},
        {"indexed string forward, empty and equal keys", {0, 1, 2, 3, 4},
         {"b", "a", "b", "", "a"}, {"SORTCHARA CSTR:4, FORWARD"},
         {3, 1, 4, 0, 2}, -1, 0, 4},
        {"indexed string back, empty and equal keys", {0, 1, 2, 3, 4},
         {"b", "a", "b", "", "a"}, {"SORTCHARA CSTR:4, BACK"},
         {0, 2, 1, 4, 3}, -1, 3, 2},
        {"MASTER in middle forward", {3, 1, -100, 2, 0}, {},
         {"SORTCHARA"}, {4, 1, 2, 3, 0}, 2, 0, 4},
        {"MASTER in middle back", {3, 1, 100, 2, 0}, {},
         {"SORTCHARA BACK"}, {0, 3, 2, 1, 4}, 2, 1, 3},
        {"MASTER and TARGET same character", {3, 1, 0, 2, 0}, {},
         {"SORTCHARA"}, {4, 1, 2, 3, 0}, 2, 2, 0},
        {"MASTER and ASSI same character, stable ties across MASTER", {2, 1, 99, 2, 1}, {},
         {"SORTCHARA BACK"}, {0, 3, 2, 1, 4}, 2, 3, 2},
        {"string MASTER in middle", {0, 1, 2, 3, 4}, {"b", "a", "", "b", "a"},
         {"SORTCHARA CSTR:4, FORWARD"}, {1, 4, 2, 0, 3}, 2, 0, 3},
        {"MASTER first", {99, 3, 1, 2}, {},
         {"SORTCHARA"}, {0, 2, 3, 1}, 0, 1, 2},
        {"MASTER last", {3, 1, 2, -99}, {},
         {"SORTCHARA"}, {1, 2, 0, 3}, 3, 0, 3},
        {"out-of-range MASTER and invalid wide references", {2, 0, 1}, {},
         {"SORTCHARA"}, {1, 2, 0}, 3, -1, Q_INT64_C(4294967297)},
        {"TARGET and ASSI alias same moving character", {2, 0, 1}, {},
         {"SORTCHARA"}, {1, 2, 0}, -1, 0, 0},
        {"two characters swap", {2, 1}, {},
         {"SORTCHARA"}, {1, 0}, -1, 0, 1},
        {"two characters with MASTER", {2, 1}, {},
         {"SORTCHARA"}, {0, 1}, 1, 0, 1},
        {"zero characters", {}, {},
         {"SORTCHARA", "SORTCHARA CSTR:4, BACK"}, {}, -1, 0, -1},
        {"one character, valid references", {8}, {"solo"},
         {"SORTCHARA", "SORTCHARA CSTR:4, BACK"}, {0}, 0, 0, 0},
        {"one character, invalid references unchanged", {8}, {"solo"},
         {"SORTCHARA BACK"}, {0}, -1, -1, Q_INT64_C(4294967297)},
    };
    for (const auto& test : cases) runCase(test);
    qInfo() << "SORTCHARA:" << cases.size() << "cases," << assertions
            << "checks," << failures << "failures";
    return failures == 0 ? 0 : 1;
}
