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
#ifndef CSV_LOADER_H
#define CSV_LOADER_H

#include <QObject>
#include <QString>
#include <QHash>
#include <QList>
#include <QFile>
#include <QTextStream>
#include <functional>

#include "GameData/file_system_io.h"   // DirNode（树版 loadCharaDirectory）

// CSV data loader - loads CSV files for game data
class ConstantTable;
class VariableStorage;
class CsvTextTable;
class CsvLoader : public QObject {
    Q_OBJECT

public:
    explicit CsvLoader(QObject* parent = nullptr);

    // 同一份 CSV 字节的唯一消费者入口：文本已由 CsvTextTable 读过（一次），
    // 这里只解析、不再读盘（GameBase.csv / Item.csv 与常量名表共用同一次读取）。
    // filePath 只提供逻辑表名，表键统一大写；SAF 调用方传显示名，不能从 URI 猜名字。
    void loadContent(const QString& filePath, const QString& content);

    // 角色 CSV（<Csv> 下 Chara*.csv -> NAME/CALLNAME/BASE/ABL/…）：
    // 返回成功解析的模板文件数（包括已诊断的重复 NO）。发现范围对齐 C#
    // ConstantData.loadCharacterData 的 `Config.GetFiles(csvDir, "CHARA*.CSV")`：
    // **扫描 CSV 目录下所有
    // 名为 Chara*.csv 的文件**，recursive = Config.SearchSubdirectory；
    // 不是只找名为 Chara 的子目录。eraTW 把角色 CSV 放在 CSV/Chara/ 下，
    // eraH 则按种族分放在 CSV/人間/** 与 CSV/悪魔/** 下，两种布局都要能找到。）
    static int loadCharaDirectory(const QString& csvDir,
                                  ConstantTable* constants,
                                  VariableStorage* storage,
                                  bool recursive = false,
                                  DirectoryLoadMode order = DirectoryLoadMode::ShallowFirst);

    // 树版：消费 FileSystem::collectTree 预扫描的路径树（零 provider 往返）。
    // 遍历顺序由共享 DirectoryLoadMode 决定；默认 EM 的本目录文件优先。
    // 三种模式均遵循 recursive。所有完整路径都读取，不按 basename 去重。
    // 每个文件独立解析模板；同文件第二个 NO 警告并忽略，后续字段仍属首个 NO。
    // 跨文件同 NO 每次警告，按上述扫描顺序保留首个完整模板，不合并字段。
    // 依据两套 C# GetCharacterTemplate 的首项查询；EM UseSp 的二分查询在重复
    // NO 下未保证选择顺序。别名按 NO 排序从全部独立模板构建（同 NO 保持文件序）。
    // fillEmptyCallname：配置启用时，在名称别名/快照前将空 CALLNAME 补为 NAME。
    // onProgress(done, total)：已处理 / 待读取的角色 CSV 文件数（在调用线程
    // 触发；供装载遮罩显示读取进度）。
    // texts：CSV 文本表（见 csv_text_table.h）。非空时角色 CSV 的字节从表里取
    // —— 常量名表已经读过同一批文件（Chara*.csv 也会被收录为 CHARAxx 名表），
    // **共用一次读取**；为空 = 自建临时表（每文件仍只读一次）。
    static int loadCharaDirectory(const DirNode& tree,
                                  ConstantTable* constants,
                                  VariableStorage* storage,
                                  bool recursive = false,
                                  const std::function<void(int done, int total)>& onProgress = {},
                                  CsvTextTable* texts = nullptr,
                                  bool fillEmptyCallname = false,
                                  DirectoryLoadMode order = DirectoryLoadMode::ShallowFirst);

    // Access data
    QVariant getValue(const QString& tableName, int row, int col);
    QString getString(const QString& tableName, int row, int col);

    // Get table info
    QStringList getTableNames() const;
    int getRowCount(const QString& tableName) const;

private:
    // Parse a single CSV line
		QStringList parseLine(const QString& line);

    // CSV data storage: table name -> rows -> columns
    QHash<QString, QList<QList<QString>>> m_data;
};

#endif // CSV_LOADER_H
