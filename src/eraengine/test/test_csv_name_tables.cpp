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
#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QString>
#include <QTemporaryDir>

#include "constant_table.h"
#include "ast/expression_evaluator.h"
#include "era_parse_table.h"
#include "execution_engine.h"
#include "process_state.h"
#include "script_runner.h"
#include "variable_storage.h"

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

int main(int argc, char* argv[]) {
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
