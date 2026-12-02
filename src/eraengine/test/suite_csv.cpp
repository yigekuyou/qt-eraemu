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
// suite_csv.cpp —— 「CSV」测试组（由 test/csv 各用例合并而来）
//
// 为什么是组而不是一文件一可执行：每个小用例都自带 QCoreApplication 与 main，
// 90 多个可执行文件既是注册表的噪声，也让 `ctest -R` 的粒度细到没有意义。
// 合并规则很窄，只为可机械核对而设：
//   * 每个用例原样保留自己的注释头与函数体，包进 `namespace suite_csv`；
//   * 原 `main` 改名 `run_<用例名>`，仍然各自创建/销毁 QCoreApplication
//     （Qt 允许顺序创建：未销毁前才禁止第二个实例）；
//   * 生成的 main 顺序调用，失败数相加后统一返回。
// 因此断言文本、夹具、失败信息与合并前逐字一致，只少了 90 多次进程启动。
//
// 成员：
//   test_csv_loading.cpp
//   test_csv_name_tables.cpp
//   test_csv_switches.cpp
//   test_variable_csv_config.cpp
// ---------------------------------------------------------------------------
#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QTemporaryDir>
#include <QTimer>
#include "eraengine.h"
#include "variable_storage.h"
#include <QString>
#include "constant_table.h"
#include "ast/expression_evaluator.h"
#include "era_parse_table.h"
#include "execution_engine.h"
#include "process_state.h"
#include "script_runner.h"
#include <QFileInfo>
#include "variable_config.h"
#include <QStringList>
#include <algorithm>
#include <cstdio>
#include <QLoggingCategory>

namespace suite_csv {

// ===========================================================================
// 原 test_csv_loading.cpp
// ===========================================================================
namespace csv_loading {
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
                      "@SYSTEM_TITLE\n"
                      "ADDCHARA 0\n"
                      "CDFLAG:0:AxisShared:AxisShared = 12\n"
                      "RESULT:1 = CDFLAG:0:1:2\n"
                      "RESULT:2 = CDFLAG:0:\"AxisShared\":\"AxisShared\"\n"
                      "RESULT:3 = GETNUM(CDFLAGNAME1, \"AxisShared\")\n"
                      "RESULT:4 = GETNUMB(\"CDFLAGNAME2\", \"AxisShared\")\n"
                      "RESULT:5 = GETNUM(DAY, \"CalendarDay\")\n"
                      "RETURN\n")) return false;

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
        {"CDFLAG1.csv", "0,FirstFlagDimension\n1,AxisShared\n"},
        {"CDFLAG2.csv", "0,SecondFlagDimension\n2,AxisShared\n"},
        {"CDFLAGNAME1.csv", "2,AxisShared\n"},
        {"CDFLAGNAME2.csv", "1,AxisShared\n"},
        {"Day.csv", "2,CalendarDay\n"},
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

void checkCsvReverseLookup() {
    QTemporaryDir game;
    if (!game.isValid() || !QDir().mkpath(game.filePath("CSV"))
        || !QDir().mkpath(game.filePath("ERB"))
        || !writeFile(game.filePath("emuera.config"),
                      QStringLiteral("CALLNAMEが空文字列の時にNAMEを代入する:YES\n").toUtf8())
        || !writeFile(game.filePath("CSV/CharaA.csv"),
                      "NO,5\nNAME,Shared\nCALLNAME,Shared\nNICKNAME,Nick\nMASTERNAME,Master\n")
        || !writeFile(game.filePath("CSV/CharaB.csv"),
                      "NO,40\nNAME,Shared\nNICKNAME,Other\n")
        || !writeFile(game.filePath("CSV/CharaC.csv"),
                      QStringLiteral("番号,0\n名前,海\nNICKNAME,\n").toUtf8())
        || !writeFile(game.filePath("ERB/MAIN.ERB"), QStringLiteral(R"erb(@SYSTEM_TITLE
RESULT:1 = GETCSVNOBYNAME("Shared")
RESULT:2 = GETCSVNOBYCALLNAME("Sha" + "red")
RESULT:3 = GETCSVNOBYNICKNAME("Nick")
RESULT:4 = GETCSVNOBYMASTERNAME("Master")
GETCSVNOBYNAME "海"
RESULT:5 = RESULT
GETCSVNOBYCALLNAME "Shared"
RESULT:6 = RESULT
GETCSVNOBYNICKNAME "Other"
RESULT:7 = RESULT
GETCSVNOBYMASTERNAME "Master"
RESULT:8 = RESULT
RESULT:9 = GETCSVNOBYNAME("shared")
RESULT:10 = GETCSVNOBYNAME("Nick")
RESULT:11 = GETCSVNOBYCALLNAME("海")
RESULT:12 = GETCSVNOBYNICKNAME("")
RETURN
)erb").toUtf8())) {
        check(false, "SK: create CSV reverse lookup fixture");
        return;
    }

    EraEngine engine;
    const auto run = [&](int sharedNo, int otherNo) {
        auto* storage = engine.getVariableStorage();
        check(storage->charaNum() == 0, "SK: reverse lookup needs no registered characters");
        engine.getParseTable()->setEntryPoint(QStringLiteral("SYSTEM_TITLE"));
        engine.getScriptRunner()->setStepLimit(1000);
        if (engine.getScriptRunner()->runToCompletion() != ExecState::Halt || engine.hasError()) {
            check(false, "SK: CSV reverse lookup script completes");
            return;
        }
        check(storage->getResult(1) == sharedNo && storage->getResult(2) == 5
                  && storage->getResult(3) == 5 && storage->getResult(4) == 5,
              "SK: expressions use field-specific names and lowest duplicate CSV NO");
        check(storage->getResult(5) == 0 && storage->getResult(6) == 5
                  && storage->getResult(7) == otherNo && storage->getResult(8) == 5,
              "SK: all four commands write the CSV NO or -1 to RESULT");
        check(storage->getResult(9) == -1 && storage->getResult(10) == -1,
              "SK: missing or differently cased names return -1 without searching other fields");
        check(storage->csvCharaStr("CALLNAME", 0, 0) == QStringLiteral("海")
                  && storage->getResult(11) == -1 && storage->getResult(12) == 0,
              "SK: reverse lookup sees explicit empty fields and precedes CALLNAME fallback");
    };
    if (!load(engine, game.path(), false)) {
        check(false, "SK: load CSV reverse lookup fixture");
        return;
    }
    run(5, 40);
    if (!QFile::remove(game.filePath("CSV/CharaB.csv"))) {
        check(false, "SK: remove the last character template before reloading");
        return;
    }
    engine.reload();
    if (engine.hasError()) {
        check(false, "SK: reload CSV reverse lookup fixture");
        return;
    }
    run(5, -1);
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

    engine.getParseTable()->setEntryPoint(QStringLiteral("SYSTEM_TITLE"));
    engine.getScriptRunner()->setStepLimit(1000);
    check(engine.getScriptRunner()->runToCompletion() == ExecState::Halt && !engine.hasError(),
          mode + ": CSV keyword script completes");
    check(storage->getResult(1) == 12 && storage->getResult(2) == 12,
          mode + ": CDFLAG resolves identical keywords separately on each axis");
    check(storage->getResult(3) == 1 && storage->getResult(4) == 2,
          mode + ": GETNUM and GETNUMB use CDFLAG1/2.csv for each NAME variable");
    check(storage->getResult(5) == 2 && stringAt("DAYNAME", 2) == "CalendarDay",
          mode + ": EE registers the DAY keyword mapping and publishes DAYNAME");
}
} // namespace

int run_csv_loading(int argc, char** argv) {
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
    checkCsvReverseLookup();
    return failures == 0 ? 0 : 1;
}
} // namespace

// ===========================================================================
// 原 test_csv_name_tables.cpp
// ===========================================================================
namespace csv_name_tables {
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
// test_csv_name_tables.cpp —— CSV 名表 / STR 变量语义（依据 ecd/docs 规范）
//
// 文档依据（仓库内 ecd/docs）：
//   * guide/EraBasic_Variables.html：
//       「STR —— 文本数据。string[]0~19999，**Str.csv 的数据保存在这里**」
//   * reference/CSV_File_Format.html：
//       「Str.csv 的格式：第一栏字符串编号，第二栏字符串」
//   * reference/Variable.html：
//       「STRNAME ← StrName.csv」「**Str.csv 指定的是 STR 的内容，而不是元素的名称**」
// 对齐实现（C# GameData/ConstantData.cs）：
//   * loadDataTo("STR.CSV", strIndex)      -> STR 的**值**
//   * loadDataTo("STRNAME.CSV", strnameIndex) -> STRNAME（STR 的**名表**）
//   * 逆引き辞書の構築で i == 10 を skip（注释「Strは逆引き無用」）
//   * ResolveName: case VariableCode.STR -> nameToIntDics[strnameIndex]（errPos strname.csv）
// 即：`STR:名前` 的名表是 **StrName.csv**，不是 Str.csv。
// ---------------------------------------------------------------------------


static int g_failures = 0;
static QStringList g_csvWarnings;

static void check(bool cond, const QString& what) {
    if (cond) {
        qDebug().noquote() << "  [ok ]" << what;
    } else {
        qDebug().noquote() << "  [FAIL]" << what;
        ++g_failures;
    }
}

static bool writeFile(const QString& path, const QString& content) {
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
    f.write(content.toUtf8());
    return true;
}

int run_csv_name_tables(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);

    qDebug() << "CSV 名表与 STR 变量测试（依据 ecd/docs 规范）";
    qDebug() << "==============================================";

    // ---- 1) 变量 -> 名表 CSV 的映射 ----------------------------------------
    // 对齐 C# ConstantData.ResolveName / 文档 Variable.html 的「CSV 文件」列。
    qDebug() << "\n1) csvForVariable 映射（变量:名字 用哪张名表）";
    check(ConstantTable::csvForVariable(QStringLiteral("STR"))
              == QStringLiteral("STRNAME.CSV"),
          "STR 的名表是 StrName.csv（不是 Str.csv）");
    check(ConstantTable::csvForVariable(QStringLiteral("TSTR"))
              == QStringLiteral("TSTR.CSV"),
          "TSTR 的名表是 TSTR.CSV");
    check(ConstantTable::csvForVariable(QStringLiteral("SAVESTR"))
              == QStringLiteral("SAVESTR.CSV"),
          "SAVESTR 的名表是 SAVESTR.CSV");
    check(ConstantTable::csvForVariable(QStringLiteral("CFLAG"))
              == QStringLiteral("CFLAG.CSV"),
          "CFLAG 的名表是 CFLAG.CSV");
    check(ConstantTable::csvForVariable(QStringLiteral("TALENT"))
              == QStringLiteral("TALENT.CSV"),
          "TALENT 的名表是 TALENT.CSV");

    check(ConstantTable::csvForVariable(QStringLiteral("TRAINNAME"))
              == QStringLiteral("TRAIN.CSV"),
          "TRAINNAME 的名表是 Train.csv，不是 TRAINNAME.csv");
    check(ConstantTable::csvForVariable(QStringLiteral("trainname"))
              == QStringLiteral("TRAIN.CSV"),
          "TRAINNAME 映射不区分变量名大小写");

    // ---- 2) 装载临时 CSV 目录：值表与名表刻意不同 --------------------------
    qDebug() << "\n2) Str.csv（值）与 StrName.csv（名）分离";
    QTemporaryDir tmp;
    if (!tmp.isValid()) {
        qDebug() << "  [FAIL] 无法创建临时目录";
        return 1;
    }
    const QString csvDir = tmp.path();
    const bool okWrite =
        writeFile(QDir(csvDir).filePath(QStringLiteral("Str.csv")),
                  QStringLiteral("6001,\u503c6001\n6002,\u503c6002\n"))
        && writeFile(QDir(csvDir).filePath(QStringLiteral("StrName.csv")),
                     QStringLiteral("6001,\u540d6001\n6002,\u540d6002\n"));
    check(okWrite, "写入 Str.csv / StrName.csv");

    ConstantTable ct;
    const int loaded = ct.loadCsvDirectory(csvDir, false);
    check(loaded >= 2, "装载至少 2 张表");

    // 值：来自 Str.csv（文档「Str.csv 的数据保存在这里」）
    check(ct.nameAt(QStringLiteral("STR.CSV"), 6001) == QStringLiteral("\u503c6001"),
          "Str.csv 提供 STR 的值：STR[6001] == 值6001");
    check(ct.nameAt(QStringLiteral("STR.CSV"), 6002) == QStringLiteral("\u503c6002"),
          "Str.csv 提供 STR 的值：STR[6002] == 值6002");

    // 名：来自 StrName.csv（文档「Str.csv 指定的是 STR 的内容，而不是元素的名称」）
    check(ct.nameAt(QStringLiteral("STRNAME.CSV"), 6001) == QStringLiteral("\u540d6001"),
          "StrName.csv 提供 STRNAME 的名");
    check(ct.indexForVariable(QStringLiteral("STR"), QStringLiteral("\u540d6001")) == 6001,
          "STR:名6001 —— 名字取自 StrName.csv -> 下标 6001");
    check(ct.indexForVariable(QStringLiteral("STR"), QStringLiteral("\u503c6001")) == -1,
          "STR:值6001 —— Str.csv 的值文本**不能**当名字（逆引き無用）");

    // ---- 3) 缺 StrName.csv 时：STR 的名字解析应失败（返回 -1），值仍可用 ----
    qDebug() << "\n3) 只有 Str.csv（eraTW 的情形：没有 StrName.csv）";
    QTemporaryDir tmp2;
    if (!tmp2.isValid()) {
        qDebug() << "  [FAIL] 无法创建临时目录";
        return 1;
    }
    const QString csvDir2 = tmp2.path();
    writeFile(QDir(csvDir2).filePath(QStringLiteral("Str.csv")),
              QStringLiteral("6001,\u503c6001\n"));
    ConstantTable ct2;
    ct2.loadCsvDirectory(csvDir2, false);
    check(ct2.nameAt(QStringLiteral("STR.CSV"), 6001) == QStringLiteral("\u503c6001"),
          "无 StrName.csv 时 STR 的值仍来自 Str.csv");
    check(ct2.indexForVariable(QStringLiteral("STR"), QStringLiteral("\u540d6001")) == -1,
          "无 StrName.csv 时 STR:名 不可解析（返回 -1）");

    // ---- 4) EE 用户变量 CSV 查表层及保留名表边界 -----------------------------
    // EmueraEM+EE 文档把“ERH 中声明的一维变量 + 变量名.csv”定义为完整
    // 功能；本测试只覆盖 ConstantTable 的最后一级查表层，因为它不持有
    // VariableTable，不能单独证明声明来源或维数限制。核心/扩展显式映射
    // 必须优先，保留的 _*.csv 不进入名表。
    qDebug() << "\n4) EE 用户变量同名 CSV 兜底";
    QTemporaryDir tmp3;
    if (!tmp3.isValid()) {
        qDebug() << "  [FAIL] 无法创建临时目录";
        return 1;
    }
    const QString csvDir3 = tmp3.path();
    const bool okWrite3 =
        writeFile(QDir(csvDir3).filePath(QStringLiteral("FLCONFIG.csv")),
                  QStringLiteral("101,BGM音量\n102,SE音量\n"))
        && writeFile(QDir(csvDir3).filePath(QStringLiteral("_Rename.csv")),
                     QStringLiteral("1,不要作为名表\n"))
        && writeFile(QDir(csvDir3).filePath(QStringLiteral("CFLAG.csv")),
                     QStringLiteral("0,核心零\n1,核心一\n"));
    check(okWrite3, "写入用户变量、保留文件和核心同名 CSV");

    ConstantTable ct3;
    ct3.loadCsvDirectory(csvDir3, false);
    check(ct3.indexForVariable(QStringLiteral("FLCONFIG"), QStringLiteral("BGM音量")) == 101,
          "EE 用户变量名 == CSV 文件名时可解析字符串下标");
    check(ct3.indexForVariable(QStringLiteral("FLCONFIG"), QStringLiteral("SE音量")) == 102,
          "EE 用户变量第二个名称保持声明行号");
    check(ct3.indexForVariable(QStringLiteral("FLCONFIG"), QStringLiteral("不要作为名表")) == -1,
          "_Rename.csv 等保留文件不参与用户变量名表");
    check(ct3.indexForVariable(QStringLiteral("CFLAG"), QStringLiteral("核心一")) == 1,
          "核心变量映射优先于同名用户 CSV 兜底");
    check(ct3.indexForVariable(QStringLiteral("NO_SUCH_VARIABLE"), QStringLiteral("BGM音量")) == -1,
          "无同名 CSV 的普通变量不会借用其他表");

    // ---- 5) TRAINNAME 显式映射优先于同名 CSV 兜底 -------------------------
    // C# ConstantData.GetKeywordDictionary: TRAINNAME -> trainIndex (TRAIN.CSV).
    QTemporaryDir trainDir;
    if (!trainDir.isValid()) return 1;
    check(writeFile(QDir(trainDir.path()).filePath("tRaIn.CsV"),
                    "2,TrainAlpha\n17,TrainBeta\n")
              && writeFile(QDir(trainDir.path()).filePath("TRAINNAME.csv"),
                           "2,DecoyOnly\n91,TrainBeta\n"),
          "写入稀疏混合大小写 Train.csv 与冲突的同名 CSV");
    ConstantTable trains;
    check(trains.indexForVariable("TRAINNAME", "TrainBeta") == -1,
          "没有加载 Train.csv 时 TRAINNAME 名称查询返回 -1");
    check(trains.loadCsvDirectory(trainDir.path(), false) == 2,
          "加载 Train 与 TRAINNAME 两张不同的表");
    check(trains.nameAt("TRAIN.CSV", 17) == "TrainBeta"
              && trains.nameAt("TRAIN.CSV", 3).isEmpty(),
          "TRAIN.CSV 按声明编号存放，空洞保持空字符串");
    check(trains.indexForVariable("TRAINNAME", "TrainAlpha") == 2
              && trains.indexForVariable("trainname", "TrainBeta") == 17,
          "TRAINNAME 通过 Train.csv 反查稀疏编号，不使用同名 CSV 的 91");
    check(trains.indexForVariable("TRAINNAME", "DecoyOnly") == -1,
          "TRAINNAME.csv 独有名称不能成为 TRAINNAME 的名称下标");
    check(trains.indexForVariable("TRAINNAME", "MissingTrain") == -1
              && trains.indexForVariable("TRAINNAME", "") == -1,
          "TRAINNAME 缺失名称和空名称返回 -1");
    trains.clear();
    check(trains.loadCsvDirectory(csvDir2, false) >= 1
              && trains.indexForVariable("TRAINNAME", "TrainBeta") == -1,
          "清空再加载无 Train.csv 的目录后不残留训练名表");

    // ---- 6) JUEL / GOTJUEL 共用 Palam.csv，包含 eraH 私有字符串下标复现 ----
    // 原版 Emuera/GameData/ConstantData.cs:GetKeywordDictionary 将这两个变量
    // 与 PALAM/CUP/CDOWN 归入 paramIndex；不存在独立的 JUEL 名表。
    QTemporaryDir palamDir;
    if (!palamDir.isValid()) return 1;
    check(writeFile(palamDir.filePath("pAlAm.CsV"), "10,欲情\n29,抑郁\n"),
          "写入仅含 Palam.csv 的稀疏名称表");
    ConstantTable palams;
    check(palams.loadCsvDirectory(palamDir.path(), false) == 1,
          "不需要 Juel.csv 即可装载珠名称表");
    for (const QString& variable : {QStringLiteral("JUEL"), QStringLiteral("GOTJUEL")}) {
        check(ConstantTable::csvForVariable(variable) == QStringLiteral("PALAM.CSV"),
              variable + " 名表映射为 Palam.csv");
        check(palams.indexForVariable(variable.toLower(), "抑郁") == 29,
              variable + " 从 Palam.csv 反查抑郁的稀疏编号29");
    }

    // 走真实加载/定型/CALL/赋值路径，防止仅修正查询函数但漏掉脚本读写。
    VariableStorage storage;
    ProcessState state;
    EraParseTable table(&state);
    ExpressionEvaluator evaluator;
    ExecutionEngine engine(&storage, nullptr);
    engine.setParseTable(&table);
    engine.setExpressionEvaluator(&evaluator);
    table.setVariableStorage(&storage);
    table.setExpressionEvaluator(&evaluator);
    table.setConstantTable(&palams);
    evaluator.setConstantTable(&palams);
    ScriptRunner runner(&table, &engine, &state, &storage);
    runner.setExpressionEvaluator(&evaluator);
    runner.setStepLimit(1000);
    const QStringList source = {
        "@MAIN",
        "ADDCHARA 0",
        "ADDCHARA 1",
        "JUEL:0:29 = 101",
        "JUEL:1:29 = 307",
        "JUEL:1:10 = 509",
        "GOTJUEL:1:29 = 43",
        "CALL DELJUEL(1)",
        "RETURN",
        "@DELJUEL(ARG=-1)",
        "#DIMS L_STR_SOUSAI_BASE",
        "L_STR_SOUSAI_BASE = 抑郁",
        "RESULT:10 = JUEL:ARG:L_STR_SOUSAI_BASE",
        "RESULT:11 = GOTJUEL:ARG:L_STR_SOUSAI_BASE",
        "RESULT:12 = JUEL:ARG:抑郁",
        "JUEL:ARG:L_STR_SOUSAI_BASE -= 7",
        "GOTJUEL:ARG:L_STR_SOUSAI_BASE += 5",
        "RESULT:13 = JUEL:ARG:L_STR_SOUSAI_BASE",
        "RESULT:14 = GOTJUEL:ARG:L_STR_SOUSAI_BASE",
        "RETURN"
    };
    const auto built = table.buildScriptAst("juel", source, "juel.ERB");
    check(table.loadScript("juel", built), "装载 eraH 珠名称下标缩微脚本");
    table.markLoadComplete();
    table.setEntryPoint("MAIN");
    check(runner.runToCompletion() == ExecState::Halt, "私有字符串作为珠下标时脚本正常结束");
    check(storage.getResult(10) == 307 && storage.getResult(11) == 43,
          "JUEL/GOTJUEL:ARG:私有字符串读取正确角色与元素");
    check(storage.getResult(12) == 307, "JUEL:ARG:裸名称也使用 Palam.csv");
    check(storage.getResult(13) == 300 && storage.getResult(14) == 48,
          "字符串名称下标支持珠变量的复合赋值");
    check(storage.getCharaInt("JUEL", 0, 29) == 101
              && storage.getCharaInt("JUEL", 1, 10) == 509,
          "珠名称读写不影响其他角色及相邻元素");

    // 同名 CSV 不能覆盖核心映射；缺失名称和重新装载不能借用旧表。
    check(writeFile(palamDir.filePath("Juel.csv"), "3,抑郁\n8,DecoyJuel\n")
              && writeFile(palamDir.filePath("GotJuel.csv"), "4,抑郁\n9,DecoyGotJuel\n"),
          "写入与 Palam.csv 冲突的 Juel/GotJuel 同名表");
    palams.clear();
    check(palams.loadCsvDirectory(palamDir.path(), false) == 3,
          "加载 Palam 与两张冲突同名表");
    for (const QString& variable : {QStringLiteral("JUEL"), QStringLiteral("GOTJUEL")}) {
        check(palams.indexForVariable(variable, "抑郁") == 29
                  && palams.indexForVariable(variable, "DecoyJuel") == -1
                  && palams.indexForVariable(variable, "DecoyGotJuel") == -1,
              variable + " 核心 Palam 映射不被同名 CSV 覆盖");
        check(palams.indexForVariable(variable, "MissingPalam") == -1
                  && palams.indexForVariable(variable, "") == -1,
              variable + " 未定义或空名称保持查询失败");
    }
    palams.clear();
    check(palams.loadCsvDirectory(csvDir2, false) >= 1
              && palams.indexForVariable("JUEL", "抑郁") == -1
              && palams.indexForVariable("GOTJUEL", "抑郁") == -1,
          "清空并重载后不残留珠名称映射");

    // ---- 7) Numeric CSV indices must be bounded before resize or name fallback.
    qDebug() << "\n7) CSV numeric index allocation limits";
    QTemporaryDir boundedDir;
    if (!boundedDir.isValid()) return 1;
    const QStringList rejectedIndices = {
        "2147483647", "2147483648", "9223372036854775807",
        "9223372036854775808", "9999999999999999999999999999999999999999",
        "-1", "-2147483649", "-9999999999999999999999999999999999999999",
        "4000000", "+4000000"
    };
    QString invalidRows;
    for (const QString& index : rejectedIndices)
        invalidRows += index + ",Rejected_" + index + "\n";
    const QString boundedPath = boundedDir.filePath("Bounded.csv");
    check(writeFile(boundedPath,
                    "0,Zero\n" + invalidRows
                        + "17,Sparse,comment\nPlainName\nNameWithComment,comment\n"
                          "+20,PlusIndex\n123\n00022,LeadingZero\nAfterSparse\n")
              && writeFile(boundedDir.filePath("InvalidOnly.csv"), invalidRows),
          "write invalid numeric indices, sparse slots and unindexed rows");
    ConstantTable bounded;
    g_csvWarnings.clear();
    const QtMessageHandler previousHandler = qInstallMessageHandler(
        [](QtMsgType type, const QMessageLogContext&, const QString& message) {
            if (type == QtWarningMsg) g_csvWarnings.append(message);
        });
    const int boundedLoaded = bounded.loadCsvDirectory(boundedDir.path(), false);
    qInstallMessageHandler(previousHandler);
    check(boundedLoaded == 1 && !bounded.hasTable("InvalidOnly.csv"),
          "a table containing only invalid indices is not loaded");
    check(bounded.count("Bounded.csv") == 24 && bounded.nameCount() == 24,
          "rejected indices neither inflate the table nor append slots");
    check(bounded.nameAt("Bounded.csv", 0) == "Zero"
              && bounded.nameAt("Bounded.csv", 1).isEmpty()
              && bounded.nameAt("Bounded.csv", 17) == "Sparse"
              && bounded.indexOf("Bounded.csv", "Sparse") == 17,
          "valid sparse slots and reverse lookup retain declared indices");
    check(bounded.nameAt("Bounded.csv", 18) == "PlainName"
              && bounded.nameAt("Bounded.csv", 19) == "NameWithComment"
              && bounded.nameAt("Bounded.csv", 20) == "PlusIndex"
              && bounded.nameAt("Bounded.csv", 21) == "123"
              && bounded.nameAt("Bounded.csv", 22) == "LeadingZero"
              && bounded.nameAt("Bounded.csv", 23) == "AfterSparse",
          "unindexed rows, comment columns and signed/zero-padded indices remain compatible");
    check(g_csvWarnings.size() == rejectedIndices.size() * 2,
          "every rejected indexed row emits a warning");
    for (qsizetype i = 0; i < rejectedIndices.size(); ++i) {
        const QString& index = rejectedIndices.at(i);
        check(bounded.indexOf("Bounded.csv", index) == -1
                  && bounded.indexOf("Bounded.csv", "Rejected_" + index) == -1,
              "invalid numeric row never becomes a name: " + index);
        bool warned = false;
        for (const QString& warning : g_csvWarnings) {
            if (warning.contains(boundedPath)
                && warning.contains("line " + QString::number(i + 2) + " ")
                && warning.contains(index)) warned = true;
        }
        check(warned, "warning identifies file, line and rejected index: " + index);
    }
    // Exercise both sides of the allocation boundary; this fixture is released
    // immediately so it does not retain four million QString slots for the suite.
    {
        QTemporaryDir edgeDir;
        if (!edgeDir.isValid()) return 1;
        check(writeFile(edgeDir.filePath("Edge.csv"), "3999999,LastAllowed\nUnindexedPastLimit\n0,FirstAfterFull\n"),
              "write the last permitted sparse index");
        ConstantTable edge;
        check(edge.loadCsvDirectory(edgeDir.path(), false) == 1
                  && edge.count("Edge.csv") == 4'000'000
                  && edge.nameAt("Edge.csv", 3'999'999) == "LastAllowed"
                  && edge.nameAt("Edge.csv", 3'999'998).isEmpty()
                  && edge.nameAt("Edge.csv", 0) == "FirstAfterFull"
                  && edge.indexOf("Edge.csv", "UnindexedPastLimit") == -1,
              "the last legal slot works, excess append is rejected and existing slots stay writable");
    }

    qDebug() << "\n==============================";
    if (g_failures == 0) {
        qDebug() << "[SUCCESS] CSV 名表 / STR 测试通过";
        return 0;
    }
    qDebug() << "[FAILURE]" << g_failures << "check(s) failed";
    return 1;
}
} // namespace

// ===========================================================================
// 原 test_csv_switches.cpp
// ===========================================================================
namespace csv_switches {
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

int run_csv_switches(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    for (bool async : {false, true}) {
        const QString mode = async ? QStringLiteral("async") : QStringLiteral("sync");
        renameSwitch(async, mode);
        callnameSwitch(async, mode);
        csvSubdirectorySwitch(async, mode);
    }
    return failures == 0 ? 0 : 1;
}
} // namespace

// ===========================================================================
// 原 test_variable_csv_config.cpp
// ===========================================================================
namespace variable_csv_config {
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
// VariableSize.csv parsing and ConstantData.cs main/name size reconciliation.


namespace {
int failures = 0;

void check(bool ok, const QString& message)
{
    if (!ok) {
        std::fprintf(stderr, "[FAIL] %s\n", qPrintable(message));
        ++failures;
    }
}

void nativeDimensions()
{
    VariableConfig config;
    check(config.loadFromText(QStringLiteral(
              "; comment\r\n# comment\n"
              "RESULTS,4,700,800\n"
              "FLAG,5,not-a-dimension\n"
              "CSTRNAME,6,7,8\n"
              "DA,2,3,999\n"
              "DB,3,4, ; comment,with,commas\r\n"
              "TA,2,3,4,999\n"
              "TB,3,4,5, ; trailing padding\n"
              "LOCAL,7,8\n")), "native dimensions: load succeeds");
    check(config.getSize1D("RESULTS") == 4
              && config.getSize2D("RESULTS") == qMakePair(0, 0)
              && config.getSize3D("RESULTS").isEmpty(),
          "known 1D remains 1D with two extra numeric fields");
    check(config.getSize1D("FLAG") == 5 && config.getSize1D("FLAGNAME") == 5,
          "extra non-integer 1D field is ignored and pairing still applies");
    check(config.getSize1D("CSTR") == 6 && config.getSize1D("CSTRNAME") == 6,
          "name declaration remains 1D with extra fields");
    check(config.getSize2D("DA") == qMakePair(2, 3)
              && config.getSize3D("DA").isEmpty(),
          "native 2D ignores extra fields instead of becoming 3D");
    check(config.getSize2D("DB") == qMakePair(3, 4),
          "2D accepts inline comments and trailing padding");
    check(config.getSize3D("TA") == QVector<int>({2, 3, 4})
              && config.getSize3D("TB") == QVector<int>({3, 4, 5}),
          "native 3D accepts legal dimensions and ignores extras");
    check(config.getSize1D("LOCAL") == 7 && config.getSize2D("LOCAL") == qMakePair(0, 0),
          "native metadata fixes rank even when default map has no entry");

    config.loadFromText("DA,9\nTA,9,8\n");
    check(config.getSize2D("DA") == qMakePair(2, 3)
              && config.getSize3D("TA") == QVector<int>({2, 3, 4}),
          "missing required dimensions preserve previous native shapes");
    config.loadFromText("RESULTS,700, \t; comment,with,commas\r\n");
    check(config.getSize1D("RESULTS") == 700,
          "existing RESULTS trailing-comment regression remains supported");
}

void invalidIntegers()
{
    VariableConfig config;
    const int resultDefault = config.getSize1D("RESULT");
    config.loadFromText("RESULT,not-an-int\nDA,2,3\nTA,2,3,4\nRESULTS,4\n");
    check(config.getSize1D("RESULT") == resultDefault,
          "invalid initial integer preserves default length");
    for (const QString& row : QStringList{
             "RESULTS,nope", "RESULTS,2147483648", "RESULTS,-2147483649",
             "RESULTS,1.5", "RESULTS,,9", "RESULTS,", "RESULTS"}) {
        config.loadFromText(row);
        check(config.getSize1D("RESULTS") == 4,
              "invalid 1D declaration preserves prior length: " + row);
    }
    for (const QString& row : QStringList{
             "DA,nope,8", "DA,8,nope", "DA,8,2147483648", "DA,,8", "DA,8,"}) {
        config.loadFromText(row);
        check(config.getSize2D("DA") == qMakePair(2, 3),
              "invalid 2D declaration is atomic: " + row);
    }
    for (const QString& row : QStringList{
             "TA,nope,8,9", "TA,8,nope,9", "TA,8,9,nope",
             "TA,8,9,2147483648", "TA,8,,9", "TA,8,9,"}) {
        config.loadFromText(row);
        check(config.getSize3D("TA") == QVector<int>({2, 3, 4}),
              "invalid 3D declaration is atomic: " + row);
    }
    config.loadFromText("RESULTS, +12 ,extra\n");
    check(config.getSize1D("RESULTS") == 12, "trimmed signed integer remains valid");
    config.loadFromText("RESULTS,0\n");
    check(config.getSize1D("RESULTS") == 0, "zero length compatibility is retained");
    config.loadFromText("RESULTS,-3\n");
    check(config.getSize1D("RESULTS") == -3, "existing negative length semantics are retained");
}

void simpleSizePairs()
{
    // Exact simple-pair list from ConstantData.decideActualArraySize.
    const QStringList names{
        "ABL", "TALENT", "EXP", "MARK", "BASE", "SOURCE", "EX", "EQUIP",
        "TEQUIP", "FLAG", "TFLAG", "CFLAG", "TCVAR", "CSTR", "STAIN",
        "STR", "TSTR", "SAVESTR", "GLOBAL", "GLOBALS"};
    for (const QString& main : names) {
        const QString name = main + "NAME";
        VariableConfig defaults;
        check(defaults.getSize1D(main) > 0
                  && defaults.getSize1D(name) == defaults.getSize1D(main),
              main + ": name table has main default length");
        VariableConfig invalidOnly;
        invalidOnly.loadFromText(main + ",invalid\n" + name + ",2147483648");
        check(invalidOnly.getSize1D(main) == defaults.getSize1D(main)
                  && invalidOnly.getSize1D(name) == defaults.getSize1D(name),
              main + ": invalid-only declarations preserve both defaults");

        const auto expectPair = [&](const QString& text, int expected, const QString& scenario) {
            VariableConfig config;
            config.loadFromText(text);
            check(config.getSize1D(main) == expected && config.getSize1D(name) == expected,
                  main + ": " + scenario);
        };
        expectPair(main + ",4", 4, "single main declaration shrinks both below defaults");
        expectPair(name + ",7", 7, "single name declaration resizes both");
        expectPair(main + ",4\n" + name + ",7", 7, "larger name wins dual declaration");
        expectPair(name + ",4\n" + main + ",7", 7, "larger main wins dual declaration");
        expectPair(main + ",4\n" + name + ",invalid", 4,
                   "invalid name declaration cannot contribute its default");
        expectPair(name + ",4\n" + main + ",invalid", 4,
                   "invalid main declaration cannot contribute its default");
        expectPair(main + ",4\n" + main + ",invalid\n" + name + ",3", 4,
                   "invalid duplicate preserves earlier valid declaration");
        expectPair(main + ",7\n" + main + ",4\n" + name + ",3", 4,
                   "last valid duplicate wins before pair reconciliation");
        expectPair(name + ",0", 0, "single zero declaration synchronizes both");
        expectPair(main + ",0\n" + name + ",4", 4, "zero and nonzero take larger size");

        VariableConfig reloaded;
        reloaded.loadFromText(main + ",4");
        reloaded.loadFromText(name + ",3");
        check(reloaded.getSize1D(main) == 3 && reloaded.getSize1D(name) == 3,
              main + ": explicit declaration tracking is local to each load");
        reloaded.loadDefaults();
        check(reloaded.getSize1D(main) == defaults.getSize1D(main)
                  && reloaded.getSize1D(name) == defaults.getSize1D(name),
              main + ": loadDefaults resets main and name lengths");
    }
}

void unknownCompatibility()
{
    VariableConfig config;
    config.loadFromText("FORK_ONE,4, ; padding\nFORK_TWO,2,3\nFORK_THREE,2,3,4,99\n");
    check(config.getSize1D("FORK_ONE") == 4, "unknown 1D field-count compatibility");
    check(config.getSize2D("FORK_TWO") == qMakePair(2, 3), "unknown 2D compatibility");
    check(config.getSize3D("FORK_THREE") == QVector<int>({2, 3, 4}),
          "unknown 3D compatibility and ignored fourth dimension");
    config.loadFromText("FORK_ONE,5,6\nFORK_TWO,7\nFORK_THREE,8,nope,10\n");
    check(config.getSize2D("FORK_ONE") == qMakePair(5, 6)
              && config.getSize1D("FORK_TWO") == 7,
          "unknown names still infer rank anew on subsequent declarations");
    check(config.getSize3D("FORK_THREE") == QVector<int>({2, 3, 4}),
          "invalid unknown multidimensional declaration preserves earlier size");

    config.loadFromText("FORK_INVALID,2,nope\n");
    check(config.getSize1D("FORK_INVALID") == 0
              && config.getSize2D("FORK_INVALID") == qMakePair(0, 0)
              && config.getSize3D("FORK_INVALID").isEmpty(),
          "invalid unknown name is not registered with zero dimensions");
}

void palamSizeGroup()
{
    // Literal expectations from both ConstantData.decideActualArraySize
    // implementations. In particular, the three arrays need not be equal.
    const struct Scenario {
        const char* text;
        int palam;
        int juel;
        int names;
        const char* label;
    } scenarios[] = {
        {"", 200, 200, 200, "defaults"},
        {"PALAM,100", 100, 200, 200, "single PALAM shrink keeps JUEL"},
        {"PALAM,300", 300, 200, 300, "single PALAM growth raises names"},
        {"JUEL,100", 200, 100, 200, "single JUEL shrink keeps PALAM"},
        {"JUEL,300", 200, 300, 300, "single JUEL growth raises names"},
        {"PALAMNAME,100", 100, 200, 200, "name-only shrink sets PALAM before JUEL floor"},
        {"PALAMNAME,300", 300, 200, 300, "name-only growth leaves JUEL unchanged"},
        {"PALAM,100\nJUEL,150", 100, 150, 150, "both numeric arrays can shrink names"},
        {"PALAM,150\nJUEL,100", 150, 100, 150, "larger PALAM supplies names"},
        {"PALAM,300\nPALAMNAME,400", 400, 200, 400, "larger names extend only largest PALAM"},
        {"JUEL,300\nPALAMNAME,400", 200, 400, 400, "larger names extend only largest JUEL"},
        {"PALAM,100\nPALAMNAME,400", 100, 400, 400, "unchanged JUEL can be the largest array"},
        {"JUEL,100\nPALAMNAME,400", 400, 100, 400, "unchanged PALAM can be the largest array"},
        {"PALAM,300\nJUEL,300\nPALAMNAME,400", 400, 400, 400, "numeric tie extends both"},
        {"PALAM,200\nPALAMNAME,400", 400, 400, 400, "tie with unchanged JUEL extends both"},
        {"PALAM,300\nJUEL,100\nPALAMNAME,150", 300, 100, 300, "short names cannot shrink numeric arrays"},
        {"PALAM,100\nJUEL,300\nPALAMNAME,150", 100, 300, 300, "short names follow larger JUEL"},
        {"PALAM,300\nJUEL,100\nPALAMNAME,300", 300, 100, 300, "matching maximum preserves unequal arrays"},
        {"PALAM,100\nJUEL,150\nPALAMNAME,300", 100, 300, 300, "three explicit lengths preserve smaller PALAM"},
        {"PALAM,150\nJUEL,100\nPALAMNAME,300", 300, 100, 300, "three explicit lengths preserve smaller JUEL"},
        {"PALAMNAME,100\nPALAM,invalid\nJUEL,2147483648", 100, 200, 200,
         "invalid numeric rows do not switch name-only semantics"},
        {"PALAM,100\nJUEL,150\nPALAMNAME,invalid", 100, 150, 150,
         "invalid name row does not impose default name capacity"},
    };
    for (const auto& scenario : scenarios) {
        // Reconciliation uses the complete declaration set, not row order.
        const QStringList lines = QString::fromLatin1(scenario.text).split('\n');
        for (bool reverse : {false, true}) {
            QStringList ordered = lines;
            if (reverse) std::reverse(ordered.begin(), ordered.end());
            VariableConfig config;
            check(config.loadFromText(ordered.join('\n')),
                  QStringLiteral("PALAM: load succeeds: ") + scenario.label);
            check(config.getSize1D("PALAM") == scenario.palam
                      && config.getSize1D("JUEL") == scenario.juel
                      && config.getSize1D("PALAMNAME") == scenario.names,
                  QStringLiteral("PALAM: ") + scenario.label + (reverse ? " (reversed)" : ""));
        }
    }

    VariableConfig duplicates;
    duplicates.loadFromText("PALAM,300\nPALAM,100\nPALAM,invalid\nJUEL,150");
    check(duplicates.getSize1D("PALAM") == 100 && duplicates.getSize1D("JUEL") == 150
              && duplicates.getSize1D("PALAMNAME") == 150,
          "PALAM: last valid duplicate wins before reconciliation");

    VariableConfig config;
    config.loadFromText("JUEL,300");
    config.loadFromText("PALAMNAME,100");
    check(config.getSize1D("PALAM") == 100 && config.getSize1D("JUEL") == 300
              && config.getSize1D("PALAMNAME") == 300,
          "PALAM: declaration tracking resets on each load, retaining current JUEL floor");
    config.loadDefaults();
    check(config.getSize1D("PALAM") == 200 && config.getSize1D("JUEL") == 200
              && config.getSize1D("PALAMNAME") == 200,
          "PALAM: defaults reset all group members");
}

void itemSizeGroup()
{
    const struct Scenario {
        const char* text;
        int item;
        int namesAndPrices;
    } scenarios[] = {
        {"", 1000, 1000},
        {"ITEM,100", 100, 1000},
        {"ITEMNAME,100", 1000, 100},
        {"ITEMPRICE,300", 1000, 300},
        {"ITEMNAME,300\nITEMPRICE,100", 1000, 100},
        {"ITEMPRICE,100\nITEMNAME,300", 1000, 300},
        {"ITEM,400\nITEMPRICE,100\nITEMNAME,300", 400, 300},
        {"ITEMNAME,300\nITEMPRICE,100\nITEM,400", 400, 100},
        {"ITEMNAME,100\nITEMPRICE,invalid", 1000, 100},
        {"ITEMPRICE,100\nITEMNAME,2147483648", 1000, 100},
        {"ITEMNAME,300\nITEMPRICE,100\nITEMNAME,invalid", 1000, 100},
        {"ITEM,invalid\nITEMNAME,2147483648\nITEMPRICE,invalid", 1000, 1000},
        {"ITEMPRICE,300\nITEMNAME,100\nITEMPRICE,200", 1000, 200},
    };
    for (const auto& scenario : scenarios) {
        VariableConfig config;
        check(config.loadFromText(QString::fromLatin1(scenario.text)), "ITEM: load succeeds");
        check(config.getSize1D("ITEM") == scenario.item
                  && config.getSize1D("ITEMNAME") == scenario.namesAndPrices
                  && config.getSize1D("ITEMPRICE") == scenario.namesAndPrices,
              QStringLiteral("ITEM: independent inventory, last valid name/price wins: ") + scenario.text);
    }
    VariableConfig config;
    config.loadFromText("ITEMNAME,300");
    config.loadFromText("ITEMPRICE,100");
    check(config.getSize1D("ITEMNAME") == 100 && config.getSize1D("ITEMPRICE") == 100
              && config.getSize1D("ITEM") == 1000,
          "ITEM: alias override works across loads");
    config.loadDefaults();
    check(config.getSize1D("ITEM") == 1000 && config.getSize1D("ITEMNAME") == 1000
              && config.getSize1D("ITEMPRICE") == 1000, "ITEM: defaults reset all members");
}

void cdflagSizeGroup()
{
    const struct Scenario {
        const char* text;
        int first;
        int second;
    } scenarios[] = {
        {"", 1, 1},
        {"CDFLAG,2,3", 2, 3},
        {"CDFLAGNAME1,100", 100, 1},
        {"CDFLAGNAME2,200", 1, 200},
        {"CDFLAGNAME1,100\nCDFLAGNAME2,200", 100, 200},
        {"CDFLAG,100,200\nCDFLAGNAME1,100\nCDFLAGNAME2,200", 100, 200},
        {"CDFLAG,100,1\nCDFLAGNAME1,100", 100, 1},
        {"CDFLAG,1,200\nCDFLAGNAME2,200", 1, 200},
        {"CDFLAG,2,3\nCDFLAGNAME1,invalid\nCDFLAGNAME2,2147483648", 2, 3},
        {"CDFLAG,invalid,7\nCDFLAGNAME1,100", 100, 1},
        {"CDFLAG,2\nCDFLAGNAME2,200", 1, 200},
        {"CDFLAG,2\nCDFLAGNAME1,invalid\nCDFLAGNAME2,2147483648", 1, 1},
        {"CDFLAGNAME1,1000\nCDFLAGNAME2,1000", 1000, 1000},
    };
    for (const auto& scenario : scenarios) {
        QStringList lines = QString::fromLatin1(scenario.text).split('\n');
        for (bool reverse : {false, true}) {
            if (reverse) std::reverse(lines.begin(), lines.end());
            VariableConfig config;
            check(config.loadFromText(lines.join('\n')), "CDFLAG: compatible declarations load");
            check(config.getSize2D("CDFLAG") == qMakePair(scenario.first, scenario.second)
                      && config.getSize1D("CDFLAGNAME1") == scenario.first
                      && config.getSize1D("CDFLAGNAME2") == scenario.second,
                  QStringLiteral("CDFLAG: main/name dimensions agree: ") + scenario.text);
        }
    }

    for (const QString& text : QStringList{
             "CDFLAG,100,200\nCDFLAGNAME1,300\nCDFLAGNAME2,200",
             "CDFLAG,100,200\nCDFLAGNAME1,100\nCDFLAGNAME2,300",
             // Naming either axis also declares the current other axis (1).
             "CDFLAG,100,200\nCDFLAGNAME1,100",
             "CDFLAG,100,200\nCDFLAGNAME2,200",
             "CDFLAGNAME1,1001\nCDFLAGNAME2,1000",
             // A 32-bit product wraps here; reject with widened arithmetic.
             "CDFLAGNAME1,65536\nCDFLAGNAME2,65536",
             "CDFLAGNAME1,2147483647\nCDFLAGNAME2,2147483647"}) {
        QStringList lines = text.split('\n');
        for (bool reverse : {false, true}) {
            if (reverse) std::reverse(lines.begin(), lines.end());
            VariableConfig config;
            config.loadFromText("FLAG,120\nITEMNAME,130\nPALAMNAME,140");
            check(!config.loadFromText("FLAG,300\nITEMPRICE,400\nPALAM,500\n"
                                      + lines.join('\n')),
                  "CDFLAG: inconsistent or oversized names reject load: " + text);
            check(config.getSize2D("CDFLAG") == qMakePair(1, 1)
                      && config.getSize1D("CDFLAGNAME1") == 1
                      && config.getSize1D("CDFLAGNAME2") == 1
                      && config.getSize1D("FLAG") == 120 && config.getSize1D("FLAGNAME") == 120
                      && config.getSize1D("ITEMNAME") == 130 && config.getSize1D("ITEMPRICE") == 130
                      && config.getSize1D("PALAM") == 140 && config.getSize1D("PALAMNAME") == 200,
                  "CDFLAG: failed load preserves all previous reconciled sizes");
            check(config.loadFromText("CDFLAG,2,3"), "CDFLAG: valid load recovers after rejection");
        }
    }

    VariableConfig config;
    config.loadFromText("CDFLAG,2,3");
    check(config.loadFromText("CDFLAGNAME1,100")
              && config.getSize2D("CDFLAG") == qMakePair(100, 3),
          "CDFLAG: name-only reload uses the other current dimension");
    check(config.loadFromText("CDFLAG,4,3\nCDFLAGNAME1,4")
              && config.getSize2D("CDFLAG") == qMakePair(4, 3),
          "CDFLAG: mixed reload compares unnamed axis to current names");
    check(!config.loadFromText("CDFLAG,4,5\nCDFLAGNAME1,4")
              && config.getSize2D("CDFLAG") == qMakePair(4, 3)
              && config.getSize1D("CDFLAGNAME2") == 3,
          "CDFLAG: mixed reload cannot silently update an undeclared name axis");
    check(config.loadFromText("CDFLAGNAME1,300\nCDFLAGNAME1,100\nCDFLAGNAME1,invalid")
              && config.getSize2D("CDFLAG") == qMakePair(100, 3),
          "CDFLAG: last valid duplicate remains effective");
    config.loadDefaults();
    check(config.getSize2D("CDFLAG") == qMakePair(1, 1)
              && config.getSize1D("CDFLAGNAME1") == 1 && config.getSize1D("CDFLAGNAME2") == 1,
          "CDFLAG: defaults reset main and both name dimensions");
}
} // namespace

int run_variable_csv_config(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
    nativeDimensions();
    invalidIntegers();
    simpleSizePairs();
    unknownCompatibility();
    palamSizeGroup();
    itemSizeGroup();
    cdflagSizeGroup();
    std::fprintf(stderr, "VariableSize.csv config: %s\n", failures ? "FAILED" : "PASS");
    return failures ? 1 : 0;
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
    failures += suite_csv::csv_loading::run_csv_loading(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_csv::csv_name_tables::run_csv_name_tables(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_csv::csv_switches::run_csv_switches(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_csv::variable_csv_config::run_variable_csv_config(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    return failures == 0 ? 0 : 1;
}
