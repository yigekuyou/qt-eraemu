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
// 角色 CSV 装载（对齐 C# GameData/ConstantData.cs 的 CharacterTemplate 读取）
//
//   <Csv>/Chara/*.csv 每行: <类型>[, <名字或下标>[, <值>]]
//     番号,N            -> 角色番号
//     名前/NAME         -> NAME 标量
//     呼び名/CALLNAME   -> CALLNAME 标量
//     あだ名/NICKNAME   -> NICKNAME 标量
//     主人の呼び方      -> MASTERNAME 标量
//     基礎/BASE         -> BASE + MAXBASE[i]   （名字表 Base.csv）
//     能力/ABL          -> ABL[i]              （Abl.csv）
//     素質/TALENT       -> TALENT[i]           （Talent.csv；值缺省 1）
//     経験/EXP          -> EXP[i]              （exp.csv）
//     刻印/MARK         -> MARK[i]             （Mark.csv）
//     相性/RELATION     -> RELATION[对方番号]  （下标只能是数字）
//     フラグ/CFLAG      -> CFLAG[i]            （CFLAG.csv）
//     装着物/EQUIP      -> EQUIP[i]            （Equip.csv）
//     珠/JUEL           -> JUEL[i]             （Palam.csv）
//     CSTR              -> CSTR[i]
//   下标可写数字或 CSV 名字表里的名字；数值行的值缺省/非数字按 C# 语义置 1。
// ---------------------------------------------------------------------------
#include "csv_loader.h"
#include "constant_table.h"
#include "csv_text_table.h"           // 同一份 CSV 字节只读一次
#include "GameData/Variable/variable_storage.h"

#include <QDir>
#include <QFileInfo>
#include <QDebug>
#include <QSet>
#include <algorithm>
#include <climits>
#include <functional>
#include <utility>
#include <QCoreApplication>

namespace {

// 行内注释（`;` 之后）与首尾空白/引号剥离
QString cleanCell(QString cell) {
    const int semi = cell.indexOf(QLatin1Char(';'));
    if (semi >= 0) cell.truncate(semi);
    cell = cell.trimmed();
    if (cell.size() >= 2 && cell.startsWith(QLatin1Char('"')) && cell.endsWith(QLatin1Char('"')))
        cell = cell.mid(1, cell.size() - 2);
    return cell;
}

// tokens[1] 是数字下标还是名字；数字下标直接用
bool asIndex(const QString& cell, int& out) {
    if (cell.isEmpty()) return false;
    bool ok = false;
    const qlonglong v = cell.toLongLong(&ok);
    if (ok && v >= 0 && v <= INT_MAX) { out = static_cast<int>(v); return true; }
    return false;
}

// Each file owns a fresh sparse template, as in both C# ConstantData trees.
// Never parse a second file directly into the first file's character slots.
struct CharacterTemplate {
    int number = -1;
    QString location;
    QHash<QString, QHash<int, qint64>> integers;
    QHash<QString, QHash<int, QString>> strings;
};

} // namespace

int CsvLoader::loadCharaDirectory(const QString& csvDir,
                                  ConstantTable* constants,
                                  VariableStorage* storage,
                                  bool recursive, DirectoryLoadMode order) {
    // 薄壳：一次预扫描后查树装载（每目录只一次 provider 往返，见 collectTree）。
    if (!storage) return 0;
    QDir dir(csvDir);
    if (!dir.exists()) return 0;
    return loadCharaDirectory(FileSystem::collectTree(csvDir), constants, storage,
                              recursive, {}, nullptr, false, order);
}

int CsvLoader::loadCharaDirectory(const DirNode& tree,
                                  ConstantTable* constants,
                                  VariableStorage* storage,
                                  bool recursive,
                                  const std::function<void(int done, int total)>& onProgress,
                                  CsvTextTable* texts,
                                  bool fillEmptyCallname, DirectoryLoadMode order) {
    if (!storage) return 0;
    // 文本表的唯一副本：调用方给了就共用（常量名表已读过同一批 Chara*.csv），
    // 没给就自建一个（测试/独立调用方；每文件仍只读一次）。
    CsvTextTable local;
    CsvTextTable& src = texts ? *texts : local;

    // 对齐 C# `Config.GetFiles(csvDir, "CHARA*.CSV")`：**文件名以 Chara 开头**
    // 的 *.csv，而不是「名为 Chara 的子目录」。
    //
    // 默认对齐 EM 的本目录优先；DeepFirst 先子目录，Configured 同浅层顺序。
    // 三种模式均遵循 recursive；basename 相同不代表角色 NO 相同。
    // recursive=false 时只收集根目录。
    // Emuera/GameData/ConstantData.cs:906-914 的普通查询取首个完整模板；
    // emuera.em/Emuera/Runtime/Script/Data/ConstantData.cs:1196-1204 同样如此。
    // 两套 loadCharacterData 的重复 NO 都是警告，
    // 不是逐字段合并或后文件替换。EM 的 UseSp 二分查询不能保证重复项选择，
    // 此处按选定的共享遍历顺序确定性地保留首个模板。
    const QStringList files = FileSystem::listFilesFromTree(
        tree, QStringList{QStringLiteral("Chara*.csv")}, recursive, order);

    if (constants) {
        constants->clearCharacterNames();
        constants->clearCsvCharacterNames();
    }
    const QString nameFields[] = {QStringLiteral("NAME"), QStringLiteral("CALLNAME"),
                                  QStringLiteral("NICKNAME"), QStringLiteral("MASTERNAME")};
    int loadedChars = 0;
    QList<CharacterTemplate> templates;
    QHash<int, QString> firstDefinitions;
    QSet<QString> reportedUnknownTypes;   // 未知类型只留痕一次（同名去重）
    int fileIndex = 0;
    const int fileTotal = files.size();
    if (onProgress && fileTotal > 0) onProgress(0, fileTotal);
    for (const QString& charaPath : files) {
        ++fileIndex;
        if (onProgress) onProgress(fileIndex, fileTotal);
        bool ok = false;
        QString content = src.get(charaPath, &ok);
        if (!ok || content.isEmpty()) continue;
        if (content.startsWith(QChar(0xFEFF))) content.remove(0, 1);   // UTF-8 BOM

        CharacterTemplate tmpl;
        int lineNumber = 0;
        QStringList lines = content.split(QLatin1Char('\n'));
        for (QString& l : lines) l.remove(QLatin1Char('\r'));
        for (const QString& rawLine : lines) {
            ++lineNumber;
            const int hash = rawLine.indexOf(QLatin1Char(';'));
            if (hash == 0) continue;                      // 整行注释
            const QString line = cleanCell(hash >= 0 ? rawLine.left(hash) : rawLine);
            if (line.isEmpty()) continue;
            const QStringList tokens = line.split(QLatin1Char(','));
            if (tokens.isEmpty()) continue;
            const QString type = tokens.at(0).trimmed().toUpper();

            // 番号
            if (type == QStringLiteral("番号") || type == QLatin1String("NO")) {
                const QString location = charaPath + QLatin1Char(':') + QString::number(lineNumber);
                // C# loadCharacterDataFile ignores a second NO in the same file,
                // even if its value is invalid; later fields still belong to the first NO.
                if (tmpl.number >= 0) {
                    qWarning().noquote() << QCoreApplication::translate("LoadWarnings", "[load] 角色 CSV 编号重复定义：")
                        << location << "NO" << tmpl.number << QCoreApplication::translate("LoadWarnings", "首次定义:") << tmpl.location;
                    continue;
                }
                bool okNo = false;
                const qint64 no = tokens.value(1).toLongLong(&okNo);
                if (okNo && no >= 0 && no <= INT_MAX) {
                    tmpl.number = static_cast<int>(no);
                    tmpl.location = location;
                }
                continue;
            }
            // 字符串标量
            QString strVar;
            if (type == QLatin1String("NAME") || type == QStringLiteral("名前")) strVar = QStringLiteral("NAME");
            else if (type == QLatin1String("CALLNAME") || type == QStringLiteral("呼び名")) strVar = QStringLiteral("CALLNAME");
            else if (type == QLatin1String("NICKNAME") || type == QStringLiteral("あだ名")) strVar = QStringLiteral("NICKNAME");
            else if (type == QLatin1String("MASTERNAME") || type == QStringLiteral("主人の呼び方")) strVar = QStringLiteral("MASTERNAME");
            if (!strVar.isEmpty()) {
                if (tmpl.number >= 0 && tokens.size() >= 2)
                    tmpl.strings[strVar].insert(0, cleanCell(tokens.at(1)));
                continue;
            }

            // 数值/字符串数组记录
            QString var;
            bool isStr = false;
            if (type == QLatin1String("BASE") || type == QStringLiteral("基礎")) var = QStringLiteral("BASE");
            else if (type == QLatin1String("ABL") || type == QStringLiteral("能力")) var = QStringLiteral("ABL");
            else if (type == QLatin1String("TALENT") || type == QStringLiteral("素質")) var = QStringLiteral("TALENT");
            else if (type == QLatin1String("EXP") || type == QStringLiteral("経験")) var = QStringLiteral("EXP");
            else if (type == QLatin1String("MARK") || type == QStringLiteral("刻印")) var = QStringLiteral("MARK");
            else if (type == QLatin1String("CFLAG") || type == QStringLiteral("フラグ")) var = QStringLiteral("CFLAG");
            else if (type == QLatin1String("EQUIP") || type == QStringLiteral("装着物")) var = QStringLiteral("EQUIP");
            else if (type == QLatin1String("JUEL") || type == QStringLiteral("珠")) var = QStringLiteral("JUEL");
            else if (type == QLatin1String("CSTR")) { var = QStringLiteral("CSTR"); isStr = true; }
            else if (type == QLatin1String("RELATION") || type == QStringLiteral("相性")) var = QStringLiteral("RELATION");
            else {
                // C# 对未知类型有告警（CharaData 解析失败可见）；此前静默 continue，
                // 整个条目被丢掉却毫无痕迹 —— 至少留痕一次（同名去重）。
                if (!reportedUnknownTypes.contains(type)) {
                    reportedUnknownTypes.insert(type);
                    qWarning() << QCoreApplication::translate("LoadWarnings", "[未完成] 角色 CSV 的未知类型（条目被跳过）:") << type
                               << QCoreApplication::translate("LoadWarnings", "行:") << line;
                }
                continue;
            }

            if (tmpl.number < 0 || tokens.size() < 2) continue;
            const QString nameCell = cleanCell(tokens.at(1));

            int index = -1;
            if (var == QLatin1String("RELATION")) {
                // 相性的下标是对方角色番号（无名字表）
                if (!asIndex(nameCell, index)) continue;
            } else if (!asIndex(nameCell, index)) {
                index = constants ? constants->indexForVariable(var, nameCell) : -1;
                if (index < 0) continue;                   // 名字表里没有该名字
            }

            if (isStr) {
                tmpl.strings[var].insert(index, cleanCell(tokens.value(2)));
            } else {
                // C#：值缺省/非数字 -> 1（素質/フラグ 的常见两列写法）
                qint64 value = 1;
                if (tokens.size() >= 3) {
                    bool okV = false;
                    const qint64 v = cleanCell(tokens.at(2)).toLongLong(&okV);
                    if (okV) value = v;
                }
                tmpl.integers[var].insert(index, value);
                // 基礎 同时初始化 MAXBASE（C# 基礎 写 Maxbase，BASE 由此派生）
                if (var == QLatin1String("BASE"))
                    tmpl.integers[QStringLiteral("MAXBASE")].insert(index, value);
            }
        }
        if (tmpl.number < 0) continue;
        ++loadedChars; // Count valid files, including diagnosed duplicate definitions.
        // Index explicit fields by CSV number. SK looks up each field
        // independently, including an explicitly empty field, before CALLNAME fallback.
        if (constants) {
            for (const QString& field : nameFields) {
                const auto values = tmpl.strings.constFind(field);
                if (values != tmpl.strings.cend())
                    constants->addCsvCharacterName(field, values.value().value(0), tmpl.number);
            }
        }
        if (fillEmptyCallname && tmpl.strings.value(QStringLiteral("CALLNAME")).value(0).isEmpty())
            tmpl.strings[QStringLiteral("CALLNAME")].insert(0,
                tmpl.strings.value(QStringLiteral("NAME")).value(0));

        const auto first = firstDefinitions.constFind(tmpl.number);
        if (first != firstDefinitions.cend()) {
            // Both C# loadCharacterData implementations issue a level-1 warning
            // for every additional definition. Include both physical NO locations.
            qWarning().noquote() << QCoreApplication::translate("LoadWarnings", "[load] 角色 CSV 番号") << tmpl.number
                << QCoreApplication::translate("LoadWarnings", "的角色被多次定义：") << tmpl.location
                << QCoreApplication::translate("LoadWarnings", "首次定义:") << first.value() << QCoreApplication::translate("LoadWarnings", "保留首次定义的完整模板");
        } else {
            firstDefinitions.insert(tmpl.number, tmpl.location);
            for (auto var = tmpl.integers.cbegin(); var != tmpl.integers.cend(); ++var)
                for (auto cell = var.value().cbegin(); cell != var.value().cend(); ++cell)
                    storage->setCharaInt(var.key(), tmpl.number, cell.key(), cell.value());
            for (auto var = tmpl.strings.cbegin(); var != tmpl.strings.cend(); ++var)
                for (auto cell = var.value().cbegin(); cell != var.value().cend(); ++cell)
                    storage->setCharaStr(var.key(), tmpl.number, cell.key(), cell.value());
            storage->markCsvExists(tmpl.number);
        }
        templates.append(std::move(tmpl));
    }
    // EM ConstantData.cs:702-716 builds relationDic from ALL independent templates,
    // including duplicate NOs, in NO order. Keep file order for equal NOs so alias
    // ownership is deterministic; aliases must never read the selected storage slots.
    if (constants) {
        std::stable_sort(templates.begin(), templates.end(),
            [](const CharacterTemplate& left, const CharacterTemplate& right) {
                return left.number < right.number;
            });
        for (const CharacterTemplate& tmpl : templates) {
            for (const char* field : {"NAME", "CALLNAME", "NICKNAME", "MASTERNAME"})
                constants->addCharacterName(tmpl.strings.value(QString::fromLatin1(field)).value(0),
                    tmpl.number);
        }
    }
    qDebug() << "[load] 角色 CSV" << tree.path << (recursive ? "(含子目录)" : "") << ":"
             << loadedChars << "个模板 /" << files.size() << "文件";
    return loadedChars;
}
