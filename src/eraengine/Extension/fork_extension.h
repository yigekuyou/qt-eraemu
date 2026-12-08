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

#include "Extension/extension_api.h"
#include "Extension/extension_context.h"
#include "GameData/era_binary_data.h"

class VariableStorage;
class ExtensionRegistry;     // 前置声明（运行期函数表）

// ---------------------------------------------------------------------------
// EM / Emuera.NET fork 扩展（.NET 系命令）—— 与 EE 一样，只在 ExtensionCatalog 里装入。
//
// 覆盖：MAP_* / ENUM* / XML_* / DT_* / DT_COLUMN_OPTIONS / CALLSHARP。
//
// 实现策略（见 thoughts/design/2026-10-07-dotnet-fork-extension-commands.md）：
// **仿照语义自研**，不引入 SQLite / pugixml 等外部依赖：
//   · MAP_*   -> QHash + 自造 <map><p><k>/<v></p></map>（手写序列化）
//   · ENUM*   -> 引擎名字表（服务注入）+ QDirIterator
//   · XML_*   -> 小 DOM（QXmlStreamReader/Writer，Qt6::Core）+ 自研 XPath 子集
//   · DT_*    -> 内存类型化表（id 主键 / DBNull / 过滤排序子集 / .NET 形状 XML）
//   · CALLSHARP -> calls methods explicitly registered by the C++ host
//
// 语义依据：emuera.em 的 Creator.cs（methodList）与 Creator.Method.cs（实现），
// 以及本仓库 test/data/functions/*.md（逐条语义文档）。
// ---------------------------------------------------------------------------

// EM/Emuera.NET fork 扩展登记入口（定义在 fork_extension.cpp；只由 ExtensionCatalog 调用）
void registerForkExtensions(ExtensionRegistry& ext, ExtensionContext& context);
void registerMapExtensions(emuera::extension::Registrar& registrar);
void registerEnumExtensions(emuera::extension::Registrar& registrar);
void registerCallSharpExtension(ExtensionRegistry& registry, ExtensionContext& context);

// Register before executing scripts. Names are case-insensitive, first registration wins.
// Call and Runtime are borrowed for the callback's duration. Return true on success.
// Use Runtime::assign for writes to variable arguments.
[[nodiscard]] bool registerCallSharpMethod(ExtensionContext& context, const QString& name,
                                          ExtensionContext::CallSharpMethod method);

namespace forkem {
void registerBasicForkExtensions(emuera::extension::Registrar& registrar);
}
namespace forkxml {
void registerBasicXmlExtensions(emuera::extension::Registrar& registrar);
bool document(VariableStorage& owner, const QString& id, const QString& xml);
bool exists(const VariableStorage& owner, const QString& id);
bool release(VariableStorage& owner, const QString& id);
QString toString(const VariableStorage& owner, const QString& id);
}
namespace forkdt {
void registerBasicDataTableExtensions(emuera::extension::Registrar& registrar);
bool create(VariableStorage& owner, const QString& name);
bool exists(const VariableStorage& owner, const QString& name);
void release(VariableStorage& owner, const QString& name);
int clear(VariableStorage& owner, const QString& name);
int setCase(VariableStorage& owner, const QString& name, bool caseSensitive);
int columnCount(const VariableStorage& owner, const QString& name);
int rowCount(const VariableStorage& owner, const QString& name);
}

// ---------------------------------------------------------------------------
// 读档：把存档里的 MAP 段写回 MAP_* 的运行期 store。
//
// XML / DT 两族的恢复入口在各自模块里（forkxml::restoreDocument /
// forkdt::restoreTable）；三者的**统一入口**是 ExtensionSaveAdapter::restore
// （extension_save_adapter.h）—— 执行引擎只调用那一个。
// ---------------------------------------------------------------------------
namespace forkmap {
void restoreMap(VariableStorage& owner, const QString& key, const QList<QPair<QString, QString>>& pairs);
bool create(VariableStorage& owner, const QString& key);
bool exists(const VariableStorage& owner, const QString& key);
void release(VariableStorage& owner, const QString& key);
bool set(VariableStorage& owner, const QString& key, const QString& name, const QString& value);
int has(const VariableStorage& owner, const QString& key, const QString& name);
int remove(VariableStorage& owner, const QString& key, const QString& name);
int clear(VariableStorage& owner, const QString& key);
int size(const VariableStorage& owner, const QString& key);
QString get(const VariableStorage& owner, const QString& key, const QString& name);
QString toXml(const VariableStorage& owner, const QString& key);
bool fromXml(VariableStorage& owner, const QString& key, const QString& xml);
QStringList keys(const VariableStorage& owner, const QString& key);
}
