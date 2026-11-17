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
// CSV values must reach runtime storage through both public loading paths.
#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QTemporaryDir>
#include <QTimer>

#include "eraengine.h"
#include "variable_storage.h"

namespace {
int failures = 0;

void check(bool condition, const QString& label) {
    if (condition) qDebug().noquote() << "  [ok ]" << label;
    else {
        qCritical().noquote() << "  [FAIL]" << label;
        ++failures;
    }
}

bool writeFile(const QString& path, const QByteArray& bytes) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly | QIODevice::Truncate)
        && file.write(bytes) == bytes.size();
}

bool createFixture(const QString& root) {
    const QString csv = QDir(root).filePath("CSV");
    const QString erb = QDir(root).filePath("ERB");
    if (!QDir().mkpath(csv) || !QDir().mkpath(erb)) return false;
    // STR:20500 lies above its default capacity (20000), but within the
    // explicit size. Filling STR before VariableSize silently loses this value.
    if (!writeFile(QDir(csv).filePath("VariableSize.csv"),
                   "STR,21000\nITEMPRICE,4\nCDFLAG,3,4\n")
        || !writeFile(QDir(csv).filePath("Str.csv"),
                      "0,ValueZero\n20500,ValueAboveDefault\n")
        || !writeFile(QDir(csv).filePath("StrName.csv"),
                      "0,NameZero\n17,NameSeventeen\n")
        || !writeFile(QDir(erb).filePath("MAIN.ERB"),
                      "@SYSTEM_TITLE\nRETURN\n")) return false;

    // Cover ordinary NAME arrays as well as the non-suffix CDFLAG mappings.
    const struct NameTable {
        const char* file;
        const char* text;
    } names[] = {
        {"Abl.csv", "0,AbilityZero\n3,AbilityThree\n"},
        {"Talent.csv", "0,TalentZero\n"},
        {"Train.csv", "0,TrainZero\n"},
        {"CFlag.csv", "0,CharacterFlagZero\n"},
        {"CStr.csv", "0,CharacterStringZero\n"},
        {"CDFLAG1.csv", "0,FirstFlagDimension\n"},
        {"CDFLAG2.csv", "0,SecondFlagDimension\n"},
    };
    for (const auto& name : names) {
        if (!writeFile(QDir(csv).filePath(QString::fromLatin1(name.file)), name.text))
            return false;
    }

    // Rows are not element indices: repeated index 0 pushes the final valid
    // rows past both the configured capacity and the default capacity (1000).
    QByteArray items("0,EarlyItem,1\n");
    for (int row = 0; row < 1001; ++row) items += "0,RepeatedItem,2\n";
    items += "-1,NegativeIndex,900\n"
             "99999,OutOfRangeIndex,901\n"
             "invalid,InvalidIndex,902\n"
             "0,FinalItem,3141592653\n"
             "1,NoPrice\n"
             "2,LateItem,2718281828\n"
             "2,InvalidPrice,not-a-price\n";
    return writeFile(QDir(csv).filePath("Item.csv"), items);
}

bool load(EraEngine& engine, const QString& root, bool async) {
    if (!async) {
        engine.setGameDirectory(root);
        return !engine.hasError();
    }
    QEventLoop loop;
    QTimer guard;
    guard.setSingleShot(true);
    bool completed = false;
    bool succeeded = false;
    QObject::connect(&engine, &EraEngine::scriptsLoaded, &loop, [&](bool ok) {
        completed = true;
        succeeded = ok;
        loop.quit();
    });
    QObject::connect(&guard, &QTimer::timeout, &loop, &QEventLoop::quit);
    guard.start(20000);
    engine.loadAsync(root);
    if (!completed) loop.exec();
    return completed && succeeded && !engine.hasError();
}

// Public loaders must snapshot one complete character template, rather than
// merge records from duplicate NO files. Reference: Emuera ConstantData.cs:906,
// 952-985 and EM ConstantData.cs:1196, 1239-1281 (EM file traversal is root first).
void checkDuplicateCharacters(bool async, const QString& mode) {
    QTemporaryDir game;
    if (!game.isValid() || !QDir().mkpath(game.filePath("CSV/child"))
        || !QDir().mkpath(game.filePath("ERB"))
        || !writeFile(game.filePath("emuera.config"),
                      QStringLiteral("サブディレクトリを検索する:YES\n"
                                     "CALLNAMEが空文字列の時にNAMEを代入する:YES\n").toUtf8())
        || !writeFile(game.filePath("ERB/MAIN.ERB"), "@SYSTEM_TITLE\nRETURN\n")
        || !writeFile(game.filePath("CSV/CharaSame.csv"),
                      "NO,37\nNAME,First\nABL,0,7\n")
        || !writeFile(game.filePath("CSV/child/CharaSame.csv"),
                      "NO,37\nNAME,Second\nBASE,1,123\nCFLAG,1,456\nCSTR,1,SecondString\n")) {
        check(false, mode + ": create duplicate character fixture");
        return;
    }
    EraEngine engine;
    if (!load(engine, game.path(), async)) {
        check(false, mode + ": duplicate NO warns without failing public loading");
        return;
    }
    auto* storage = engine.getVariableStorage();
    check(storage->existCsv(37) && storage->csvCharaStr("NAME", 37, 0) == "First"
              && storage->csvCharaStr("CALLNAME", 37, 0) == "First"
              && storage->csvCharaInt("ABL", 37, 0) == 7,
          mode + ": duplicate NO selects the first complete template before snapshot");
    check(storage->csvCharaInt("BASE", 37, 1) == 0
              && storage->csvCharaInt("MAXBASE", 37, 1) == 0
              && storage->csvCharaInt("CFLAG", 37, 1) == 0
              && storage->csvCharaStr("CSTR", 37, 1).isEmpty(),
          mode + ": duplicate NO cannot fill missing fields in the selected snapshot");
    storage->addChara(37);
    check(storage->charaNum() == 1 && storage->getCharaStr("NAME", 0, 0) == "First"
              && storage->getCharaStr("CALLNAME", 0, 0) == "First"
              && storage->getCharaInt("ABL", 0, 0) == 7
              && storage->getCharaInt("BASE", 0, 1) == 0
              && storage->getCharaStr("CSTR", 0, 1).isEmpty(),
          mode + ": ADDCHARA receives the same complete template as CSV functions");

    // Removing the winner and reloading must expose the previously independent
    // second file: its omitted ABL must not inherit the old first file's ABL.
    if (!QFile::remove(game.filePath("CSV/CharaSame.csv"))) {
        check(false, mode + ": remove the first duplicate template");
        return;
    }
    bool reloaded = false;
    if (async) {
        QEventLoop loop;
        QTimer guard;
        guard.setSingleShot(true);
        bool completed = false;
        QObject::connect(&engine, &EraEngine::scriptsLoaded, &loop, [&](bool ok) {
            completed = true;
            reloaded = ok;
            loop.quit();
        });
        QObject::connect(&guard, &QTimer::timeout, &loop, &QEventLoop::quit);
        guard.start(20000);
        engine.reloadAsync();
        if (!completed) loop.exec();
        reloaded = completed && reloaded && !engine.hasError();
    } else {
        engine.reload();
        reloaded = !engine.hasError();
    }
    check(reloaded, mode + ": reload after deleting the first duplicate succeeds");
    if (!reloaded) return;
    check(storage->charaNum() == 0 && storage->csvCharaStr("NAME", 37, 0) == "Second"
              && storage->csvCharaStr("CALLNAME", 37, 0) == "Second"
              && storage->csvCharaInt("ABL", 37, 0) == 0
              && storage->csvCharaInt("BASE", 37, 1) == 123
              && storage->csvCharaInt("MAXBASE", 37, 1) == 123
              && storage->csvCharaInt("CFLAG", 37, 1) == 456
              && storage->csvCharaStr("CSTR", 37, 1) == "SecondString",
          mode + ": second file remains independent and reload clears omitted old fields");
    storage->addChara(37);
    check(storage->getCharaStr("NAME", 0, 0) == "Second"
              && storage->getCharaInt("ABL", 0, 0) == 0
              && storage->getCharaInt("BASE", 0, 1) == 123
              && storage->getCharaStr("CSTR", 0, 1) == "SecondString",
          mode + ": ADDCHARA after reload uses only the newly selected file");
}

void checkStorage(EraEngine& engine, const QString& mode) {
    const auto* storage = engine.getVariableStorage();
    const auto stringAt = [&](const QString& name, int index) {
        return storage->getGlobalStr1D(name, index, eravar::kGlobalScope);
    };
    check(storage->variableConfig().getSize1D("STR") == 21000,
          mode + ": VariableSize expands STR before CSV values are copied");
    check(stringAt("STR", 0) == "ValueZero", mode + ": STR receives Str.csv values");
    check(stringAt("STR", 20500) == "ValueAboveDefault",
          mode + ": STR retains a CSV value above its default capacity");
    check(stringAt("STR", 1).isEmpty(), mode + ": sparse STR hole stays empty");
    check(stringAt("STRNAME", 0) == "NameZero"
              && stringAt("STRNAME", 17) == "NameSeventeen",
          mode + ": STRNAME receives StrName.csv, independently of STR values");
    check(stringAt("STR", 17).isEmpty(),
          mode + ": StrName.csv does not populate STR values");

    const struct ExpectedName {
        const char* variable;
        int index;
        const char* value;
    } names[] = {
        {"ABLNAME", 0, "AbilityZero"},
        {"ABLNAME", 3, "AbilityThree"},
        {"TALENTNAME", 0, "TalentZero"},
        {"TRAINNAME", 0, "TrainZero"},
        {"CFLAGNAME", 0, "CharacterFlagZero"},
        {"CSTRNAME", 0, "CharacterStringZero"},
        {"CDFLAGNAME1", 0, "FirstFlagDimension"},
        {"CDFLAGNAME2", 0, "SecondFlagDimension"},
    };
    for (const auto& name : names) {
        check(stringAt(QString::fromLatin1(name.variable), name.index)
                  == QString::fromLatin1(name.value),
              mode + ": runtime " + QString::fromLatin1(name.variable)
                  + ":" + QString::number(name.index) + " receives its CSV name");
    }
    check(stringAt("ABLNAME", 1).isEmpty(), mode + ": sparse NAME hole stays empty");
    check(storage->variableConfig().getSize1D("ITEMPRICE") == 4,
          mode + ": ITEMPRICE honors its configured capacity");
    check(storage->getSystemVariable("ITEMPRICE", 0) == 3141592653LL,
          mode + ": late duplicate price wins and retains 64-bit precision");
    check(storage->getSystemVariable("ITEMPRICE", 1) == 0,
          mode + ": missing price remains zero");
    check(storage->getSystemVariable("ITEMPRICE", 2) == 2718281828LL,
          mode + ": valid price after repeated rows is loaded; invalid price is skipped");
    check(storage->getSystemVariable("ITEMPRICE", 3) == 0,
          mode + ": untouched price slot remains zero");
}
} // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    QTemporaryDir game;
    if (!game.isValid() || !createFixture(game.path())) {
        qCritical() << "Unable to create CSV loading fixture";
        return 2;
    }
    for (bool async : {false, true}) {
        const QString mode = async ? QStringLiteral("async") : QStringLiteral("sync");
        EraEngine engine;
        const bool loaded = load(engine, game.path(), async);
        check(loaded, mode + ": public game loading succeeds");
        if (loaded) checkStorage(engine, mode);
        checkDuplicateCharacters(async, mode);
    }
    return failures == 0 ? 0 : 1;
}
