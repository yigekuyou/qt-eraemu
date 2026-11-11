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
#pragma once

#include <QList>
#include <QString>

#include "GameData/era_binary_data.h"

// EM 扩展的采集/恢复边界。采集按 VariableSize.csv 的 SAVE_* / GLOBAL_*
// 名单顺序，依次写 MAP / XML / DT；恢复先验证全批再改 owner 的 store。
// owner 必须与运行 ExtensionContext.storage 相同；空恢复保持已有对象。
class VariableConfig;
class VariableStorage;
class ExtensionSaveAdapter {
public:
    static QList<EraBinaryData::Extension> capture(const VariableStorage& owner, const VariableConfig& config, EraBinaryData::FileType type);
    // 生命周期清理不同于 restore overlay。C# VariableData.cs:1089-1162：
    // MAP/DT 清内容但保留对象（DT 保留列），XML 删除对象；只处理指定名单。
    enum class ResetGroup { Save, Global, Static };
    static void clear(VariableStorage& owner, const VariableConfig& config, ResetGroup group);
    static bool validate(const QList<EraBinaryData::Extension>& extensions);
    // 返回 false = 任一项解析失败；失败时整个扩展批次不改动运行期 store。
    static bool restore(VariableStorage& owner, const QList<EraBinaryData::Extension>& extensions);
};
