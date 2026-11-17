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
// Public loading paths must apply CSV switches afresh on every reload.
#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QTimer>

#include "eraengine.h"

namespace {
int failures = 0;

void check(bool condition, const QString& label) {
    if (condition) qDebug().noquote() << "  [ok ]" << label;
    else {
        qCritical().noquote() << "  [FAIL]" << label;
        ++failures;
    }
}

bool writeText(const QString& path, const QString& text) {
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) return false;
    QFile file(path);
    const QByteArray bytes = QByteArray::fromHex("efbbbf") + text.toUtf8();
    return file.open(QIODevice::WriteOnly | QIODevice::Truncate)
        && file.write(bytes) == bytes.size();
}

bool createGame(const QTemporaryDir& game) {
    return game.isValid()
        && QDir().mkpath(game.filePath("CSV"))
        && writeText(game.filePath("ERB/MAIN.ERB"),
                     QStringLiteral("@SYSTEM_TITLE\nRETURN 0\n"));
}

bool load(EraEngine& engine, const QString& root, bool async,
          const QString& label) {
    bool completed = false;
    bool succeeded = false;
    QEventLoop loop;
    const auto connection = QObject::connect(
        &engine, &EraEngine::scriptsLoaded, &loop, [&](bool ok) {
            completed = true;
            succeeded = ok;
            loop.quit();
        });
    QTimer guard;
    guard.setSingleShot(true);
    QObject::connect(&guard, &QTimer::timeout, &loop, &QEventLoop::quit);
    if (async) {
        guard.start(10000);
        if (engine.getGameDirectory() == root) engine.reloadAsync();
        else engine.loadAsync(root);
        if (!completed) loop.exec();
    } else {
        if (engine.getGameDirectory() == root) engine.reload();
        else engine.setGameDirectory(root);
    }
    QObject::disconnect(connection);
    const bool ok = completed && succeeded && !engine.hasError();
    check(ok, label + (completed ? ": load succeeds" : ": load did not complete (timeout)"));
    return ok;
}

void renameSwitch(bool async, const QString& mode) {
    QTemporaryDir game;
    if (!createGame(game)
        || !writeText(game.filePath("CSV/_Rename.csv"), QStringLiteral("731,ALIAS\n"))) {
        check(false, mode + ": create isolated Rename fixture");
        return;
    }
    EraEngine engine;
    const auto emptyMap = [&](const QString& label) {
        check(engine.getExecutionEngine()->getErbLoader().preprocessor().renameMap().isEmpty(),
              label + ": Rename map is empty despite CSV being discoverable");
    };
    const auto enabled = [&](const QString& label) {
        if (!load(engine, game.path(), async, label)) return;
        const auto& map = engine.getExecutionEngine()->getErbLoader().preprocessor().renameMap();
        check(map.size() == 1 && map.value(QStringLiteral("[[ALIAS]]")) == "731",
              label + ": Chinese YES loads the numeric alias");
        engine.getParseTable()->setEntryPoint(QStringLiteral("SYSTEM_TITLE"));
        engine.getScriptRunner()->setStepLimit(1000);
        check(engine.getScriptRunner()->runToCompletion() == ExecState::Halt
                  && !engine.hasError(),
              label + ": actual loaded ERB completes");
        check(engine.getVariableStorage()->getResult(0) == 731,
              label + ": RETURN [[ALIAS]] returns the substituted number");
    };

    if (load(engine, game.path(), async, mode + ": Rename default"))
        emptyMap(mode + ": Rename default off");
    if (!writeText(game.filePath("emuera.config"),
                   QStringLiteral("_Rename.csvを利用する:NO\n"))) {
        check(false, mode + ": write explicit Rename NO");
        return;
    }
    if (load(engine, game.path(), async, mode + ": Rename explicit NO"))
        emptyMap(mode + ": Rename explicit NO");

    if (!writeText(game.filePath("emuera.config"), QStringLiteral("启用_Rename.csv:YES\n"))
        || !writeText(game.filePath("ERB/MAIN.ERB"),
                      QStringLiteral("@SYSTEM_TITLE\nRETURN [[ALIAS]]\n"))) {
        check(false, mode + ": enable Rename and write alias ERB");
        return;
    }
    enabled(mode + ": Rename Chinese YES");

    // A neutral ERB keeps disabled loads valid: inspect the map directly to
    // catch auto-discovery, without relying on how an unresolved alias parses.
    if (!writeText(game.filePath("ERB/MAIN.ERB"),
                   QStringLiteral("@SYSTEM_TITLE\nRETURN 0\n"))
        || !writeText(game.filePath("emuera.config"),
                      QStringLiteral("_Rename.csvを利用する:NO\n"))) {
        check(false, mode + ": disable previously enabled Rename");
        return;
    }
    if (load(engine, game.path(), async, mode + ": Rename YES to NO"))
        emptyMap(mode + ": disabling clears old Rename map");

    if (!writeText(game.filePath("emuera.config"), QStringLiteral("启用_Rename.csv:YES\n"))
        || !writeText(game.filePath("ERB/MAIN.ERB"),
                      QStringLiteral("@SYSTEM_TITLE\nRETURN [[ALIAS]]\n"))) {
        check(false, mode + ": re-enable Rename before deletion");
        return;
    }
    enabled(mode + ": Rename re-enabled");
    if (!QFile::remove(game.filePath("CSV/_Rename.csv"))
        || !writeText(game.filePath("ERB/MAIN.ERB"),
                      QStringLiteral("@SYSTEM_TITLE\nRETURN 0\n"))) {
        check(false, mode + ": delete Rename file");
        return;
    }
    if (load(engine, game.path(), async, mode + ": Rename YES with missing file"))
        emptyMap(mode + ": deletion clears old Rename map");
}

void callnameSwitch(bool async, const QString& mode) {
    QTemporaryDir game;
    if (!createGame(game)
        || !writeText(game.filePath("CSV/Chara1.csv"), QStringLiteral("NO,1\nNAME,Alpha\n"))
        || !writeText(game.filePath("CSV/Chara2.csv"),
                      QStringLiteral("NO,2\nNAME,Beta\nCALLNAME,Explicit\n"))) {
        check(false, mode + ": create isolated CALLNAME fixture");
        return;
    }
    EraEngine engine;
    const auto verify = [&](bool fill, const QString& label) {
        if (!load(engine, game.path(), async, label)) return;
        const auto* storage = engine.getVariableStorage();
        check(storage->existCsv(1) && storage->existCsv(2)
                  && storage->csvCharaStr("NAME", 1, 0) == "Alpha"
                  && storage->csvCharaStr("NAME", 2, 0) == "Beta",
              label + ": both character templates are loaded");
        check(storage->csvCharaStr("CALLNAME", 1, 0)
                  == (fill ? QStringLiteral("Alpha") : QString()),
              label + ": missing CALLNAME follows switch in template snapshot");
        check(storage->csvCharaStr("CALLNAME", 2, 0) == "Explicit",
              label + ": explicit CALLNAME is preserved");
    };
    verify(false, mode + ": CALLNAME default false");
    const QString key = QStringLiteral("CALLNAMEが空文字列の時にNAMEを代入する:");
    for (bool fill : {true, false}) {
        if (!writeText(game.filePath("emuera.config"), key + (fill ? "YES\n" : "NO\n"))) {
            check(false, mode + ": write CALLNAME switch");
            return;
        }
        verify(fill, mode + (fill ? ": CALLNAME canonical YES" : ": CALLNAME YES to NO"));
    }
}

void csvSubdirectorySwitch(bool async, const QString& mode) {
    QTemporaryDir game;
    if (!createGame(game)
        || !writeText(game.filePath("CSV/Chara3.csv"), QStringLiteral("NO,3\nNAME,TopCharacter\n"))
        || !writeText(game.filePath("CSV/Talent.csv"), QStringLiteral("5,TopTalent\n"))
        || !writeText(game.filePath("CSV/nested/deeper/Chara7.csv"),
                      QStringLiteral("NO,7\nNAME,NestedCharacter\n"))
        || !writeText(game.filePath("CSV/nested/deeper/Abl.csv"),
                      QStringLiteral("9,NestedAbility\n"))) {
        check(false, mode + ": create isolated CSV subdirectory fixture");
        return;
    }
    EraEngine engine;
    const auto verify = [&](bool recursive, const QString& label) {
        if (!load(engine, game.path(), async, label)) return;
        const auto* storage = engine.getVariableStorage();
        check(engine.searchSubdirectory() == recursive, label + ": effective scan switch");
        check(storage->existCsv(3) && storage->csvCharaStr("NAME", 3, 0) == "TopCharacter",
              label + ": top-level character survives every toggle");
        check(engine.constantTable().indexForVariable("TALENT", "TopTalent") == 5
                  && storage->getGlobalStr1D("TALENTNAME", 5, eravar::kGlobalScope) == "TopTalent",
              label + ": top-level ordinary name table survives every toggle");
        check(storage->existCsv(7) == recursive
                  && storage->csvCharaStr("NAME", 7, 0)
                      == (recursive ? QStringLiteral("NestedCharacter") : QString()),
              label + ": nested character and template follow switch without stale data");
        check(engine.constantTable().indexForVariable("ABL", "NestedAbility") == (recursive ? 9 : -1)
                  && engine.constantTable().hasTable("Abl.csv") == recursive
                  && storage->getGlobalStr1D("ABLNAME", 9, eravar::kGlobalScope)
                      == (recursive ? QStringLiteral("NestedAbility") : QString()),
              label + ": nested ordinary name table and runtime names follow switch");
    };
    verify(false, mode + ": CSV subdirectory default false");
    for (bool recursive : {false, true, false}) {
        if (!writeText(game.filePath("emuera.config"),
                       QStringLiteral("サブディレクトリを検索する:")
                           + (recursive ? "YES\n" : "NO\n"))) {
            check(false, mode + ": write CSV subdirectory switch");
            return;
        }
        verify(recursive, mode + (recursive ? ": CSV recursive YES" : ": CSV top-only NO"));
    }
    // ERB recursion is not wired to this switch yet; this test asserts CSV only.
    // VarExt's independent recursion is covered by the variable CSV tests.
}
} // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    for (bool async : {false, true}) {
        const QString mode = async ? QStringLiteral("async") : QStringLiteral("sync");
        renameSwitch(async, mode);
        callnameSwitch(async, mode);
        csvSubdirectorySwitch(async, mode);
    }
    return failures == 0 ? 0 : 1;
}
