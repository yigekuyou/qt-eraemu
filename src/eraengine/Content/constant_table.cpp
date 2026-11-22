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
#include "constant_table.h"
#include "ast/variable_table.h"
#include "ast/index_bounds.h"
#include "save_variable_map.h"
#include <limits>
#include "csv_text_table.h"           // 同一份 CSV 字节只读一次
#include "GameData/game_paths.h"
#include "GameData/file_system_io.h"   // FileSystem::collectTree

#include <algorithm>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTextStream>
#include <QDebug>
#include <string>
#include <string_view>
#include "system_variables.h"   // sysvar::extensionNameTableCsvOf（扩展名表映射）
#include <QCoreApplication>

namespace {

// 表键：文件名（大写、去扩展名）
QString tableKeyOf(const QString& fileName) {
    QString key = QFileInfo(fileName).completeBaseName().toUpper();
    return key;
}

// ConstantData.loadAliases splits on literal commas. Field two is the exact
// keyword, extra columns are ignored, and the first occurrence of a keyword wins.
QHash<QString, int> readAliases(const QString& path, CsvTextTable& texts) {
    QHash<QString, int> aliases;
    QString text = texts.get(path);
    if (text.startsWith(QChar(0xFEFF))) text.remove(0, 1);
    for (QString line : text.split(QLatin1Char('\n'))) {
        if (line.endsWith(QLatin1Char('\r'))) line.chop(1);
        const auto fields = line.split(QLatin1Char(','));
        if (fields.size() < 2 || fields[1].isEmpty()) continue;
        bool ok = false;
        const int index = fields[0].toInt(&ok);
        if (ok && index >= 0 && index < erasave::kMaxVariableElements
            && !aliases.contains(fields[1])) aliases.insert(fields[1], index);
    }
    return aliases;
}

} // namespace

QStringList ConstantTable::parseCsvLine(const QString& line) {
    QStringList out;
    QString current;
    bool inQuote = false;
    for (int i = 0; i < line.length(); ++i) {
        const QChar c = line.at(i);
        if (inQuote) {
            if (c == QLatin1Char('\\') && i + 1 < line.length()) {
                current += line.at(++i);
                continue;
            }
            if (c == QLatin1Char('"')) { inQuote = false; continue; }
            current += c;
            continue;
        }
        if (c == QLatin1Char('"')) { inQuote = true; continue; }
        if (c == QLatin1Char(',')) { out.append(current.trimmed()); current.clear(); continue; }
        current += c;
    }
    out.append(current.trimmed());
    return out;
}

bool ConstantTable::loadCsvFile(const QString& filePath, const QString& tableKey,
                                const QString& aliasPath, CsvTextTable& texts) {
    // CSV 名表：字节来自 CSV 文本表（同一文件只被读一次；角色 CSV 随后还要被
    // CsvLoader 解析成角色变量，共用这一份）。编码嗅探在表里做。
    bool ok = false;
    QString text = texts.get(filePath, &ok);
    if (!ok) {
        return false;
    }
    if (text.startsWith(QChar(0xFEFF))) text.remove(0, 1);

    QStringList names;
    const QStringList lines = text.split(QLatin1Char('\n'));
    int lineNumber = 0;
    for (QString line : lines) {
        ++lineNumber;
        if (line.endsWith(QLatin1Char('\r'))) line.chop(1);
        const QString trimmed = line.trimmed();
        if (trimmed.isEmpty() || trimmed.startsWith(QLatin1Char(';'))) continue;
        const QStringList cols = parseCsvLine(trimmed);
        if (cols.isEmpty()) continue;
        // 标准 Emuera 名表格式：第 0 列 = 数值下标，第 1 列 = 常量名（其后是注释列）。
        // 名字必须放进「第 0 列声明」的槽位——Base.csv 等存在空缺下标
        // （0,1,2,…,8,10,…），顺序 append 会让整个表错位。
        if (cols.size() >= 2) {
            bool indexOk = false;
            const QString& indexText = cols.first();
            const int declared = indexText.toInt(&indexOk);
            // Conversion failure can mean an overflowing decimal index, not a name.
            qsizetype digit = 0;
            if (indexText.startsWith(QLatin1Char('+'))
                || indexText.startsWith(QLatin1Char('-'))) ++digit;
            bool numericIndex = digit < indexText.size();
            for (; numericIndex && digit < indexText.size(); ++digit) {
                const QChar c = indexText.at(digit);
                numericIndex = c >= QLatin1Char('0') && c <= QLatin1Char('9');
            }
            if (indexOk || numericIndex) {
                if (!indexOk || declared < 0 || declared >= erasave::kMaxVariableElements) {
                    qWarning() << "[load] CSV name table index out of range:"
                               << filePath << "line" << lineNumber << indexText;
                    continue;
                }
                // Validate before adding one or allocating the sparse slots.
                if (names.size() <= declared) names.resize(declared + 1);
                names[declared] = cols.at(1);
                continue;
            }
        }
        // 回退：无下标列的名表（每行第 0 列即名字）
        if (names.size() >= erasave::kMaxVariableElements) {
            qWarning() << "[load] CSV name table element limit exceeded:"
                       << filePath << "line" << lineNumber;
            continue;
        }
        names.append(cols.first());
    }
    // STR.CSV contains values; its keyword table is STRNAME.CSV.
    if (!aliasPath.isEmpty() && tableKey != QLatin1String("STR")) {
        auto aliases = readAliases(aliasPath, texts);
        if (!aliases.isEmpty()) m_aliases.insert(tableKey, std::move(aliases));
    }
    if (names.isEmpty() && !m_aliases.contains(tableKey)) return false;
    m_nameCount += names.size();
    m_tables.insert(tableKey, names);
    m_loadedFiles.append(filePath);
    return true;
}

int ConstantTable::loadCsvDirectory(const QString& csvDir, bool recursive,
                                    DirectoryLoadMode order) {
    // 薄壳：一次预扫描后查树装载（每目录只一次 provider 往返，见 collectTree）。
    // 保留原「目录不存在」告警语义。
    QDir dir(csvDir);
    if (!dir.exists()) {
        qWarning() << QCoreApplication::translate("LoadWarnings", "[load] 常量名表目录不存在:") << csvDir;
        return 0;
    }
    return loadCsvDirectory(FileSystem::collectTree(csvDir), recursive, {}, nullptr, order);
}

int ConstantTable::loadCsvDirectory(const DirNode& tree, bool recursive,
                                    const std::function<void(int done, int total)>& onProgress,
                                    CsvTextTable* texts, DirectoryLoadMode order)
{
    CsvTextTable local;
    CsvTextTable& src = texts ? *texts : local;

    // SAF paths can contain opaque IDs: table keys must use the provider's
    // display name, never QFileInfo(path). File order comes from the shared
    // traversal so constant tables and character templates select identically.
    struct TableFiles { QString key, aliasPath; };
    QHash<QString, TableFiles> candidates;
    const auto collectKeys = [&](const DirNode& node, const auto& self) -> void {
        // Match sibling display names, not paths: SAF URIs may contain opaque IDs.
        QHash<QString, DirEntry> siblings;
        for (const DirEntry& file : node.files) {
            if (!file.name.endsWith(QLatin1String(".als"), Qt::CaseInsensitive)) continue;
            const QString key = tableKeyOf(file.name);
            const auto old = siblings.constFind(key);
            if (old == siblings.cend() || file.name < old->name) siblings.insert(key, file);
        }
        for (const DirEntry& file : node.files) {
            if (!file.name.endsWith(QLatin1String(".csv"), Qt::CaseInsensitive)) continue;
            const QString key = tableKeyOf(file.name);
            if (!key.startsWith(QLatin1Char('_')))
                candidates.insert(file.path, {key, siblings.value(key).path});
        }
        if (recursive)
            for (const DirNode& child : node.subdirs) self(child, self);
    };
    collectKeys(tree, collectKeys);
    const QStringList files = FileSystem::listFilesFromTree(tree, {QStringLiteral(".csv")},
                                                          recursive, order);
    const int total = candidates.size();
    int done = 0;
    int loaded = 0;
    for (const QString& path : files) {
        const auto file = candidates.constFind(path);
        if (file == candidates.cend()) continue; // _Rename/_Replace/_default/_fixed
        ++done;
        if (onProgress) onProgress(done, total);
        if (m_tables.contains(file->key)) continue; // Same-name tables: first wins.
        // Chara*.csv remains included, sharing its bytes with the character loader.
        if (loadCsvFile(path, file->key, file->aliasPath, src)) ++loaded;
    }
    qDebug() << "[load] 常量名表" << tree.path << ":" << loaded
             << "张（累计" << m_tables.size() << "张/" << m_nameCount << "名）";
    if (onProgress && total > 0) onProgress(total, total);
    return loaded;
}

int ConstantTable::indexOf(const QString& csvFileName, const QString& name) const {
    const QString key = tableKeyOf(csvFileName);
    const auto it = m_tables.constFind(key);
    if (it == m_tables.constEnd()) return -1;
    const QStringList& names = it.value();
    for (int i = 0; i < names.size(); ++i) {
        if (names.at(i) == name) return i;
    }
    const auto aliases = m_aliases.constFind(key);
    return aliases == m_aliases.cend() ? -1 : aliases->value(name, -1);
}

QString ConstantTable::nameAt(const QString& csvFileName, int index) const {
    const QString key = tableKeyOf(csvFileName);
    const auto it = m_tables.constFind(key);
    if (it == m_tables.constEnd()) return QString();
    const QStringList& names = it.value();
    if (index < 0 || index >= names.size()) return QString();
    return names.at(index);
}

int ConstantTable::count(const QString& csvFileName) const {
    const auto it = m_tables.constFind(tableKeyOf(csvFileName));
    return it == m_tables.constEnd() ? 0 : it.value().size();
}

bool ConstantTable::hasTable(const QString& csvFileName) const {
    return m_tables.contains(tableKeyOf(csvFileName));
}

QStringList ConstantTable::tableNames() const {
    return m_tables.keys();
}

void ConstantTable::addCsvCharacterName(const QString& field, const QString& name, int number) {
    auto& names = m_csvCharacterNames[field];
    auto existing = names.find(name);
    // SK walks the NO-sorted templates backwards, so the lowest NO wins.
    if (existing == names.end()) names.insert(name, number);
    else if (number < existing.value()) existing.value() = number;
}

int ConstantTable::csvNoByName(const QString& field, const QString& name) const {
    const auto names = m_csvCharacterNames.constFind(field);
    return names == m_csvCharacterNames.cend() ? -1 : names.value().value(name, -1);
}

void ConstantTable::clear() {
    clearCharacterNames();
    clearCsvCharacterNames();
    m_erdNames.clear();
    m_erdIndices.clear();
    m_erdVariables.clear();
    m_tables.clear();
    m_aliases.clear();
    m_loadedFiles.clear();
    m_nameCount = 0;
}

// 原生变量名 → CSV 文件名（对齐 C# VariableCode 的 NameTable 归属）。
// 只含原生映射；fork 专有映射（DAY -> DAY.CSV）由扩展登记，见 csvForVariable。
QString ConstantTable::coreCsvForVariable(const QString& variableName) {
    static const QHash<QString, QString> map = {
        {QStringLiteral("FLAG"),      QStringLiteral("FLAG.CSV")},
        {QStringLiteral("TFLAG"),     QStringLiteral("TFLAG.CSV")},
        {QStringLiteral("CFLAG"),     QStringLiteral("CFLAG.CSV")},
        {QStringLiteral("TCVAR"),     QStringLiteral("TCVAR.CSV")},
        {QStringLiteral("ABL"),       QStringLiteral("ABL.CSV")},
        {QStringLiteral("EXP"),       QStringLiteral("EXP.CSV")},
        {QStringLiteral("TALENT"),    QStringLiteral("TALENT.CSV")},
        {QStringLiteral("MARK"),      QStringLiteral("MARK.CSV")},
        {QStringLiteral("PALAM"),     QStringLiteral("PALAM.CSV")},
        // C# ConstantData.GetKeywordDictionary: TRAINNAME uses trainIndex.
        // Its CSV is TRAIN.CSV; the same-name user-variable fallback cannot apply.
        {QStringLiteral("TRAINNAME"), QStringLiteral("TRAIN.CSV")},
        {QStringLiteral("BASE"),      QStringLiteral("BASE.CSV")},
        {QStringLiteral("MAXBASE"),   QStringLiteral("BASE.CSV")},
        {QStringLiteral("DOWNBASE"),  QStringLiteral("BASE.CSV")},
        {QStringLiteral("CUP"),       QStringLiteral("PALAM.CSV")},
        {QStringLiteral("CDOWN"),     QStringLiteral("PALAM.CSV")},
        {QStringLiteral("SOURCE"),    QStringLiteral("SOURCE.CSV")},
        {QStringLiteral("EX"),        QStringLiteral("EX.CSV")},
        // C# ConstantData.GetKeywordDictionary: JUEL/GOTJUEL share paramIndex
        // with PALAM/CUP/CDOWN; their element names come from Palam.csv.
        {QStringLiteral("JUEL"),      QStringLiteral("PALAM.CSV")},
        {QStringLiteral("GOTJUEL"),   QStringLiteral("PALAM.CSV")},
        {QStringLiteral("NOWEX"),     QStringLiteral("EX.CSV")},
        {QStringLiteral("EQUIP"),     QStringLiteral("EQUIP.CSV")},
        {QStringLiteral("TEQUIP"),    QStringLiteral("TEQUIP.CSV")},
        {QStringLiteral("ITEM"),      QStringLiteral("ITEM.CSV")},
        {QStringLiteral("ITEMSALES"), QStringLiteral("ITEM.CSV")},
        {QStringLiteral("STAIN"),     QStringLiteral("STAIN.CSV")},
        // STR 的**值**来自 Str.csv，但 `STR:名前` 的**名表**是 StrName.csv
        // （C# ConstantData.ResolveName：case VariableCode.STR -> nameToIntDics[strnameIndex],
        //  errPos = "strname.csv"；而 STR.CSV 的逆引き字典被显式跳过「Strは逆引き無用」）。
        // 文档 Variable.html：`STRNAME ← StrName.csv`「Str.csv 指定的是 STR 的内容，
        // 而不是元素的名称」。此前错挂 STR.CSV，导致 `STR:<值文本>` 被当成下标。
        {QStringLiteral("STR"),       QStringLiteral("STRNAME.CSV")},
        {QStringLiteral("CSTR"),      QStringLiteral("CSTR.CSV")},
        {QStringLiteral("SAVESTR"),   QStringLiteral("SAVESTR.CSV")},
        {QStringLiteral("GLOBAL"),    QStringLiteral("GLOBAL.CSV")},
        {QStringLiteral("GLOBALS"),   QStringLiteral("GLOBALS.CSV")},
        {QStringLiteral("TSTR"),      QStringLiteral("TSTR.CSV")},
        // 注：DAY/TIME/MONEY 的名表是 fork（EmueraEM+EE）专有，不在此原生表；
        // 由扩展登记（ee_extension.cpp: ast.declareNameTable("DAY", "DAY.CSV")…）。
    };
    return map.value(variableName.toUpper());
}

// 合并查表：原生优先（核心不得被扩展改写），其次扩展名表映射，
// 最后是**用户变量**的兜底：CSV 文件名 == 变量名（大小写不敏感）。
//
// 为什么需要这条兜底：`#DIM SAVEDATA FLCONFIG, 300` 这类**用户自定义数组**
// 的要素名由 CSV/FLconfig.CSV 定义（101=BGMの音量、102=SEの音量…），
// 而 C# 的 ConstantData 只登记内建 VariableCode，靠 EmueraEM+EE 的
// 「CSV 文件名即变量名」约定接上用户变量。缺这条兜底时：
//   * `FLCONFIG:BGMの音量` 的下标既不是数字也不是已登记关键词，
//     被当成**普通变量名**求值 -> Unknown -> 整型全局 -> 永远 0；
//   * 于是 @INIT_CONFIG_FLCONFIG 里几十条 `FLCONFIG:xx = n` 全写到下标 0，
//     最后一次写入再把它盖成 0；`SETBGMVOLUME FLCONFIG:BGMの音量` 读到的
//     也是 0 -> 游戏在跑、音乐管线在跑，但音量 0 = 用户听不见声音；
//   * `GETNUM(FLCONFIG, "BGMの音量")` 返回 -1（配置页 [変更] 按钮值变成 -1）。
// 这条兜底只在本表里**确实存在**同名 CSV 时生效，不会把普通变量误判成关键词表。
QString ConstantTable::csvForVariable(const QString& variableName) {
    const QString core = coreCsvForVariable(variableName);
    if (!core.isEmpty()) return core;
    const std::string_view ext =
        sysvar::extensionNameTableCsvOf(variableName.toStdString());
    return ext.empty() ? QString() : QString::fromStdString(std::string(ext));
}

int ConstantTable::indexForVariable(const QString& variableName, const QString& name,
                                    int argumentPosition, int argumentCount) const {
    const QString upper = variableName.toUpper();
    if (upper == QLatin1String("NAME") || upper == QLatin1String("CALLNAME")
        || upper == QLatin1String("RELATION")) {
        const auto found = m_characterNames.constFind(name);
        if (found != m_characterNames.cend()) return found.value();
    }
    QString csv = csvForVariable(variableName);
    if (csv.isEmpty()) {
        // 用户变量兜底：CSV 文件名 == 变量名（大小写不敏感）。
        // `#DIM SAVEDATA FLCONFIG, 300` 的要素名由 CSV/FLconfig.CSV 定义
        // （101=BGMの音量、102=SEの音量…）。C# 的 ConstantData 只登记内建
        // VariableCode，用户变量靠 EmueraEM+EE 的「CSV 名即变量名」约定接上；
        // 缺这条兜底时 `FLCONFIG:BGMの音量` 的下标既不是数字也不是已登记关键词，
        // 会被当成**普通变量名**求值（Unknown -> 整型全局 -> 恒 0）：
        //   * @INIT_CONFIG_FLCONFIG 里几十条 `FLCONFIG:xx = n` 全写进下标 0，
        //     最后一次写入再把它盖掉；`SETBGMVOLUME FLCONFIG:BGMの音量` 读到的
        //     同样是 0 —— 音乐管线在跑、解码在跑，音量 0 = 听不见；
        //   * `GETNUM(FLCONFIG, "BGMの音量")` 返回 -1（配置页 [変更] 按钮值 -1）。
        // 只在**本表确实存在同名 CSV** 时生效，不会把普通变量误判成关键词表。
        const QString userKey = tableKeyOf(variableName);
        if (!userKey.isEmpty() && !userKey.startsWith(QLatin1Char('_'))
            && m_tables.contains(userKey))
            csv = userKey;
    }
    if (name.isEmpty()) return -1;
    const int csvIndex = csv.isEmpty() ? -1 : indexOf(csv, name);
    if (csvIndex >= 0) return csvIndex;
    // C# ConstantData.TryKeywordToInteger: CSV first, then all ERD aliases.
    QString erdKey = upper;
    if (argumentPosition >= 0) {
        const auto shape = m_erdVariables.constFind(upper);
        if (shape != m_erdVariables.cend()) {
            const int dimension = indexbounds::elementDimension(argumentPosition, shape->dimension,
                shape->characterData, argumentCount);
            if (dimension < 0 || dimension >= shape->dimension) return -1;
            if (shape->dimension > 1)
                erdKey += QLatin1Char('@') + QString::number(dimension + 1);
        }
    }
    const auto erd = m_erdIndices.constFind(erdKey);
    return erd == m_erdIndices.cend() ? -1 : erd->value(name, -1);
}

// C# ErhLoader.cs:295-330,364-389; ConstantData.cs:721-756,858-874.
bool ConstantTable::loadErdDirectory(const QString& erbDir, const QString& csvDir,
                                      const VariableTable& variables, bool enabled) {
    // Disabled loading still clears the ERD dictionaries, without scanning.
    if (!enabled) return loadErdDirectory(DirNode{}, DirNode{}, variables, false);
    return loadErdDirectory(FileSystem::collectTree(erbDir), FileSystem::collectTree(csvDir),
                            variables, true);
}

bool ConstantTable::loadErdDirectory(const DirNode& erbTree, const DirNode& csvTree,
                                      const VariableTable& variables, bool enabled) {
    m_erdNames.clear();
    m_erdIndices.clear();
    m_erdVariables.clear();
    if (!enabled) return true;
    QHash<QString, QStringList> files;
    const auto collect = [&files](const auto& self, const DirNode& tree,
                                  const QString& extension, bool recursive) -> void {
        auto entries = tree.files;
        std::sort(entries.begin(), entries.end(), [](const DirEntry& a, const DirEntry& b) {
            return a.name < b.name;
        });
        for (const DirEntry& file : entries) {
            if (file.name.endsWith(extension, Qt::CaseInsensitive))
                files[QFileInfo(file.name).completeBaseName().toUpper()].append(file.path);
        }
        if (!recursive) return;
        QList<const DirNode*> subdirs;
        for (const DirNode& child : tree.subdirs) subdirs.append(&child);
        std::sort(subdirs.begin(), subdirs.end(), [](const DirNode* a, const DirNode* b) {
            return a->name < b->name;
        });
        for (const DirNode* child : subdirs) self(self, *child, extension, true);
    };
    collect(collect, erbTree, QStringLiteral(".erd"), true);
    // C# also considers top-level CSV files, but only for declared user variables.
    collect(collect, csvTree, QStringLiteral(".csv"), false);
    CsvTextTable texts;
    QHash<QString, QMap<int, QString>> tables;
    QHash<QString, QHash<QString, int>> indices;
    QHash<QString, ErdVariable> shapes;
    for (const auto& decl : variables.declarationsRef()) {
        if (decl.scope != VarScope::Global || decl.isReference || decl.isArg) continue;
        shapes.insert(decl.name.toUpper(), {decl.dimension, decl.isCharaData});
        for (int dim = 0; dim < decl.lengths.size(); ++dim) {
            QString key = decl.name.toUpper();
            if (decl.dimension > 1) key += QLatin1Char('@') + QString::number(dim + 1);
            if (!files.contains(key)) continue;
            QMap<int, QString> names;
            QHash<QString, int> keywords;
            for (const QString& path : files.value(key)) {
                bool ok = false;
                QString text = texts.get(path, &ok);
                if (!ok) {
                    qWarning() << QCoreApplication::translate("LoadWarnings", "[load] 无法读取 ERD:") << path;
                    return false;
                }
                if (text.startsWith(QChar(0xFEFF))) text.remove(0, 1);
                QMap<int, QString> fileNames;
                for (const QString& line : text.split(QLatin1Char('\n'))) {
                    const QString trimmed = line.trimmed();
                    if (trimmed.isEmpty() || trimmed.startsWith(QLatin1Char(';'))) continue;
                    const QStringList cols = trimmed.split(QLatin1Char(','));
                    if (cols.size() < 2) continue;
                    bool indexOk = false;
                    const int index = cols[0].toInt(&indexOk);
                    if (!indexOk || index < 0 || index >= decl.lengths[dim]) continue;
                    fileNames[index] = cols[1];
                }
                // Per-file slots are overwritten before constructing the keyword dictionary.
                for (auto it = fileNames.cbegin(); it != fileNames.cend(); ++it) {
                    if (it.value().isEmpty()) continue;
                    if (keywords.contains(it.value())) {
                        qWarning() << QCoreApplication::translate("LoadWarnings", "[load] ERD关键字重复:") << key << it.value() << path;
                        return false;
                    }
                    keywords.insert(it.value(), it.key());
                    // First keyword for an index wins across files, as in FirstOrDefault.
                    if (!names.contains(it.key())) names.insert(it.key(), it.value());
                }
            }
            tables.insert(key, names);
            indices.insert(key, keywords);
        }
    }
    m_erdNames = std::move(tables);
    m_erdIndices = std::move(indices);
    m_erdVariables = std::move(shapes);
    return true;
}

QString ConstantTable::erdNameAt(const QString& variable, qint64 index) const {
    if (index < 0 || index > std::numeric_limits<int>::max()) return {};
    const auto it = m_erdNames.constFind(variable.toUpper());
    return it == m_erdNames.cend() ? QString() : it->value(static_cast<int>(index));
}
