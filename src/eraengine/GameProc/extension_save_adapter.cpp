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
// extension_save_adapter.cpp —— 读档恢复 EM 扩展段
//
// C# `VariableData.SaveEMDataToStreamBinary` 把 DataStringMaps / DataXmlDocument /
// DataDataTables 三本字典按 [tag][key][payload] 写在变量表之后。本移植那三本
// 字典的实现就是 fork_extension.cpp 的 mapStore、fork_xml 的 docStore、
// fork_datatable 的 tableStore —— 所以读档就是按键写回去，不需要再做一次格式翻译。
//
// 三族各自提供 restore*（本文件只做 tag 分派），因此本类不需要认识任何 store。
// ---------------------------------------------------------------------------
#include "extension_save_adapter.h"

#include <QSet>
#include "variable_config.h"

namespace {
QString extensionIdentity(const EraBinaryData::Extension& extension)
{
    return QString::number(extension.tag) + QLatin1Char(':')
        + QString::number(extension.key.size()) + QLatin1Char(':') + extension.key;
}
}

// ---- 三族 store 的恢复入口（定义在各自 .cpp；签名在此集中声明）------------
namespace forkmap {
QList<EraBinaryData::Extension> capture(const VariableStorage& owner, const QStringList& keys);
void clear(VariableStorage& owner, const QStringList& keys);
void restoreMap(VariableStorage& owner, const QString& key, const QList<QPair<QString, QString>>& pairs);
}
namespace forkxml {
QList<EraBinaryData::Extension> capture(const VariableStorage& owner, const QStringList& keys);
void clear(VariableStorage& owner, const QStringList& keys);
bool validateDocument(const QString& outerXml);
bool restoreDocument(VariableStorage& owner, const QString& id, const QString& outerXml);
}
namespace forkdt {
QList<EraBinaryData::Extension> capture(const VariableStorage& owner, const QStringList& keys);
void clear(VariableStorage& owner, const QStringList& keys);
bool validateTable(const QString& key, const QString& schemaXml, const QString& dataXml);
bool restoreTable(VariableStorage& owner, const QString& key, const QString& schemaXml, const QString& dataXml);
}

bool ExtensionSaveAdapter::validate(const QList<EraBinaryData::Extension>& extensions)
{
    // Validate every payload before changing any store.  A later malformed item
    // must not leave earlier items from the same save applied.
    QSet<QString> seen;
    for (const EraBinaryData::Extension& e : extensions) {
        switch (e.emTag()) {
        case EraSave1808::EmTag::Map: {
            // C# EraBinaryDataReader.cs:233-241 uses Dictionary.Add, not indexer
            // assignment: duplicate serialized keys are invalid, never last-wins.
            QSet<QString> keys;
            for (const auto& pair : e.pairs) {
                if (keys.contains(pair.first)) return false;
                keys.insert(pair.first);
            }
            break;
        }
        case EraSave1808::EmTag::Xml:
            if (e.strings.isEmpty() || !forkxml::validateDocument(e.strings.first())) return false;
            break;
        case EraSave1808::EmTag::DataTable:
            if (e.strings.size() < 2
                || !forkdt::validateTable(e.key, e.strings.at(0), e.strings.at(1))) return false;
            break;
        default:
            return false;
        }
        if (seen.contains(extensionIdentity(e))) return false;
        seen.insert(extensionIdentity(e));
    }

    return true;
}

bool ExtensionSaveAdapter::restore(VariableStorage& owner, const QList<EraBinaryData::Extension>& extensions)
{
    if (!validate(extensions)) return false;
    for (const EraBinaryData::Extension& e : extensions) {
        switch (e.emTag()) {
        case EraSave1808::EmTag::Map:
            forkmap::restoreMap(owner, e.key, e.pairs);
            break;
        case EraSave1808::EmTag::Xml:
            (void)forkxml::restoreDocument(owner, e.key, e.strings.first());
            break;
        case EraSave1808::EmTag::DataTable:
            (void)forkdt::restoreTable(owner, e.key, e.strings.at(0), e.strings.at(1));
            break;
        }
    }
    return true;
}

QList<EraBinaryData::Extension> ExtensionSaveAdapter::capture(const VariableStorage& owner, const VariableConfig& config, EraBinaryData::FileType type)
{
    if (type != EraBinaryData::FileType::Normal && type != EraBinaryData::FileType::Global) return {};
    const bool global = type == EraBinaryData::FileType::Global;
    auto entries = forkmap::capture(owner, config.extensionKeys(global, QStringLiteral("MAPS")));
    entries.append(forkxml::capture(owner, config.extensionKeys(global, QStringLiteral("XMLS"))));
    entries.append(forkdt::capture(owner, config.extensionKeys(global, QStringLiteral("DTS"))));
    return entries;
}

void ExtensionSaveAdapter::clear(VariableStorage& owner, const VariableConfig& config, ResetGroup group)
{
    const auto keys = [&](const QString& family) {
        return group == ResetGroup::Static ? config.staticExtensionKeys(family)
            : config.extensionKeys(group == ResetGroup::Global, family);
    };
    forkmap::clear(owner, keys(QStringLiteral("MAPS")));
    forkxml::clear(owner, keys(QStringLiteral("XMLS")));
    forkdt::clear(owner, keys(QStringLiteral("DTS")));
}
