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

// ---------------------------------------------------------------------------
// ExtensionSaveAdapter —— 扩展状态的**存档恢复**（唯一入口）
//
// 原来以自由函数 `forksave::restoreEmExtensions` 躺在 fork_extension.h 里，
// 与「注册入口」混在同一个头文件；现独立成一个类，职责单一：
//   EM 私家版存档扩展段（EraBinaryData::Document::extensions）
//     MAP      -> forkmap::restoreMap
//     XML      -> forkxml::restoreDocument
//     DT       -> forkdt::restoreTable
//
// 调用时机由执行引擎决定：**真正读档**时调用（存档一览 / 快照构建不调用 ——
// 那时不该改运行期 store）。某一项解析失败不阻断其余项。
//
// 写侧现状（不变）：EraBinaryData::encode 仍只写 1809 变量表、不产出本扩展段。
// 因此从 EM 旧档读进来的 MAP/XML/DT 本次会话可用，但再存档不会写回。
// ---------------------------------------------------------------------------
class ExtensionSaveAdapter {
public:
    // 返回 false = 有某一项解析失败（该 store 保持原值），其余项仍然生效。
    static bool restore(const QList<EraBinaryData::Extension>& extensions);
};
