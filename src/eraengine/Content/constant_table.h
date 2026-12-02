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
#ifndef CONSTANT_TABLE_H
#define CONSTANT_TABLE_H

#include <QHash>
#include <QMap>
#include <QString>
#include <QStringList>
#include <functional>

#include "GameData/file_system_io.h"   // DirNode（树版 loadCsvDirectory）

class CsvTextTable;
class VariableTable;

// ---------------------------------------------------------------------------
// ConstantTable —— CSV 常量名表（对齐 C# GameData/ConstantData.cs 的子集）
//
// 用途：把「变量字符串下标」解析为整数下标，例如
//   CFLAG:ARG:１moreフラグ   →  CFLAG:ARG:<CFLAG.CSV 中的行号>
//   ABL:MASTER:@"技能3"      →  ABL:MASTER:<ABL.CSV 中的行号>
//
// C# 的做法：VariableToken 带一个 NameTable（如 FLAGNAME/CFLAGNAME），
// 字符串下标经 ConstantData 查表得到索引。
//
// 本表只做「CSV 文件 → 第 0 列名字列表」，不涉及具体变量语义，
// CSV 由 loadCsvDirectory() 装载；ERD 使用独立字典，由 loadErdDirectory() 装载。
// ---------------------------------------------------------------------------
class ConstantTable {
public:
    ConstantTable() = default;

    // 装载 CSV 目录下的全部 *.csv（recursive = Config.SearchSubdirectory）。
    // 返回成功装载的表数量。m_loadedFiles 记录实际读到的文件。
    int loadCsvDirectory(const QString& csvDir, bool recursive,
                         DirectoryLoadMode order = DirectoryLoadMode::ShallowFirst);

    // 树版：消费 FileSystem::collectTree 预扫描的路径树（零 provider 往返，
    // SAF 多趟遍历是加载耗时大头 —— 见 file_system_io.h 的 DirNode 注释）。
    // 遍历顺序与路径版一致，由共享 DirectoryLoadMode 决定；默认本目录优先。
    // 同名表只取先出现者。三种模式均遵循 recursive；false 只查树根文件。
    // onProgress(done, total)：已处理 / 候选 CSV 文件数（在调用线程触发；
    // 供装载遮罩显示读取进度）。
    // texts：CSV 文本表（见 csv_text_table.h）。传非空时**不再读盘**，从表里取
    // 同一份字节 —— 角色 CSV 等同一批文件随后还要被 CsvLoader 读，共用一次读取。
    // 传空 = 本表自建一个临时表（每个文件仍只读一次，但没有跨消费者共享）。
    int loadCsvDirectory(const DirNode& tree, bool recursive,
                         const std::function<void(int done, int total)>& onProgress = {},
                         CsvTextTable* texts = nullptr,
                         DirectoryLoadMode order = DirectoryLoadMode::ShallowFirst);

    // CSV 文件名（大小写不敏感，可带/不带 .csv）内的名字 → 行号（0 起）
    [[nodiscard]] int indexOf(const QString& csvFileName, const QString& name) const;
    // 行号 → 名字；越界返回空
    [[nodiscard]] QString nameAt(const QString& csvFileName, int index) const;
    [[nodiscard]] int count(const QString& csvFileName) const;
    [[nodiscard]] bool hasTable(const QString& csvFileName) const;
    [[nodiscard]] QStringList tableNames() const;

    // 变量名 → CSV 文件名（对齐 C# VariableCode 的 ～NAME 系变量）。
    // = 原生映射（coreCsvForVariable）优先，其次扩展名表映射
    // （ExtensionAstAdapter::declareNameTable 登记的 fork 兼容映射，如 UP -> PALAM.CSV）。
    [[nodiscard]] static QString csvForVariable(const QString& variableName);
    // 仅原生映射（对齐 C# ConstantData.ResolveName 的固定表）；供扩展 fail-fast
    // 判断「核心是否已映射该变量」。
    [[nodiscard]] static QString coreCsvForVariable(const QString& variableName);

    // 变量 + 名字 → 下标（无对应表/未命中返回 -1）。
    // argumentPosition >= 0：数组访问中的下标位置，argumentCount 用于识别省略角色号；
    // -1：直接查询变量名/显式的 VAR@维度，供 GETNUM/GETNUMB 使用。
    [[nodiscard]] int indexForVariable(const QString& variableName, const QString& name,
                                       int argumentPosition = -1, int argumentCount = -1) const;

    [[nodiscard]] bool isEmpty() const { return m_tables.isEmpty(); }
    [[nodiscard]] int nameCount() const { return m_nameCount; }
    [[nodiscard]] const QStringList& loadedFiles() const { return m_loadedFiles; }

    // C# ErhLoader / ConstantData: ERD names belong to user declarations,
    // independently of built-in CSV name tables. Reload replaces all ERD data.
    bool loadErdDirectory(const QString& erbDir, const QString& csvDir,
                          const VariableTable& variables, bool enabled = true);
    bool loadErdDirectory(const DirNode& erbTree, const DirNode& csvTree,
                          const VariableTable& variables, bool enabled = true);
    [[nodiscard]] QString erdNameAt(const QString& variable, qint64 index) const;

    // C# relationDic: caller supplies templates in NO order; first nonempty alias wins.
    void clearCharacterNames() { m_characterNames.clear(); }
    void addCharacterName(const QString& name, int number) {
        if (!name.isEmpty() && !m_characterNames.contains(name)) m_characterNames.insert(name, number);
    }

    // SK GETCSVNOBY* uses a case-sensitive index for each CSV name field.
    void clearCsvCharacterNames() { m_csvCharacterNames.clear(); }
    void addCsvCharacterName(const QString& field, const QString& name, int number);
    [[nodiscard]] int csvNoByName(const QString& field, const QString& name) const;

    void clear();

private:
    // 解析单个 CSV 为名字表（取每行第 0 列；跳过空行与 ';' 注释）。
    // 字节从 texts 取（同一文件只读一次），解析语义只在这里。
    bool loadCsvFile(const QString& filePath, const QString& tableKey,
                     const QString& aliasPath, CsvTextTable& texts);
    // 解析单行（支持引号包裹与 \" 转义）
    static QStringList parseCsvLine(const QString& line);

    // 表键：CSV 文件名（大写、不含扩展名）
    QHash<QString, int> m_characterNames;
    QHash<QString, QStringList> m_tables;
    QHash<QString, QHash<QString, int>> m_aliases; // Reverse lookup only; never published as *NAME.
    struct ErdVariable {
        int dimension;
        bool characterData;
    };
    QHash<QString, ErdVariable> m_erdVariables;
    QHash<QString, QMap<int, QString>> m_erdNames;
    QHash<QString, QHash<QString, int>> m_erdIndices;
    QStringList m_loadedFiles;
    int m_nameCount = 0;
    QHash<QString, QHash<QString, int>> m_csvCharacterNames;
};

#endif // CONSTANT_TABLE_H
