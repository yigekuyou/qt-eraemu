/*
 * emuera —— EM extension save bridge
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "extension_save_adapter.h"

#include <QSet>
#include <algorithm>
#include <utility>

#include "variable_config.h"
#include "variable_storage.h"

namespace forkmap {
QList<EraBinaryData::Extension> capture(const VariableStorage&, const QStringList&);
void clear(VariableStorage&, const QStringList&);
void restoreMap(VariableStorage&, const QString&, const QList<QPair<QString, QString>>&);
}
namespace forkxml {
QList<EraBinaryData::Extension> capture(const VariableStorage&, const QStringList&);
void clear(VariableStorage&, const QStringList&);
bool validateDocument(const QString&);
bool restoreDocument(VariableStorage&, const QString&, const QString&);
}
namespace forkdt {
QList<EraBinaryData::Extension> capture(const VariableStorage&, const QStringList&);
void clear(VariableStorage&, const QStringList&);
bool validateTable(const QString&, const QString&, const QString&);
bool restoreTable(VariableStorage&, const QString&, const QString&, const QString&);
}

namespace {
QList<emuera::extension::SaveCodec>& codecList()
{
    static QList<emuera::extension::SaveCodec> codecs;
    return codecs;
}

emuera::extension::SaveRecord toPublic(const EraBinaryData::Extension& extension)
{
    return {extension.tag, extension.key, extension.pairs, extension.strings};
}

EraBinaryData::Extension toBinary(const emuera::extension::SaveRecord& record)
{
    EraBinaryData::Extension extension;
    extension.tag = record.tag;
    extension.key = record.key;
    extension.pairs = record.pairs;
    extension.strings = record.strings;
    return extension;
}

QString identity(const emuera::extension::SaveRecord& record)
{
    return QString::number(record.tag) + QLatin1Char(':')
        + QString::number(record.key.size()) + QLatin1Char(':') + record.key;
}

const emuera::extension::SaveCodec* findCodec(quint8 tag)
{
    const auto it = std::find_if(codecList().cbegin(), codecList().cend(),
        [tag](const emuera::extension::SaveCodec& codec) { return codec.tag == tag; });
    return it == codecList().cend() ? nullptr : &*it;
}

emuera::extension::Runtime makeSaveRuntime(const VariableStorage* owner,
                                           VariableStorage* mutableOwner)
{
    emuera::extension::Runtime runtime;
    runtime.save.capture = [owner](quint8 tag, const QStringList& keys) {
        if (!owner) return QList<emuera::extension::SaveRecord>{};
        QList<EraBinaryData::Extension> entries;
        if (tag == quint8(EraSave1808::EmTag::Map)) entries = forkmap::capture(*owner, keys);
        else if (tag == quint8(EraSave1808::EmTag::Xml)) entries = forkxml::capture(*owner, keys);
        else if (tag == quint8(EraSave1808::EmTag::DataTable)) entries = forkdt::capture(*owner, keys);
        QList<emuera::extension::SaveRecord> result;
        for (const auto& entry : entries) result.append(toPublic(entry));
        return result;
    };
    runtime.save.validate = [](quint8 tag, const emuera::extension::SaveRecord& record) {
        if (tag == quint8(EraSave1808::EmTag::Map)) {
            QSet<QString> keys;
            for (const auto& pair : record.pairs) {
                if (keys.contains(pair.first)) return false;
                keys.insert(pair.first);
            }
            return true;
        }
        if (tag == quint8(EraSave1808::EmTag::Xml))
            return record.strings.size() == 1
                && forkxml::validateDocument(record.strings.first());
        return tag == quint8(EraSave1808::EmTag::DataTable)
            && record.strings.size() >= 2
            && forkdt::validateTable(record.key, record.strings.at(0), record.strings.at(1));
    };
    runtime.save.restore = [mutableOwner](quint8 tag,
                                           const emuera::extension::SaveRecord& record) {
        if (!mutableOwner) return false;
        if (tag == quint8(EraSave1808::EmTag::Map)) {
            forkmap::restoreMap(*mutableOwner, record.key, record.pairs);
            return true;
        }
        if (tag == quint8(EraSave1808::EmTag::Xml))
            return record.strings.size() == 1
                && forkxml::restoreDocument(*mutableOwner, record.key, record.strings.first());
        if (tag == quint8(EraSave1808::EmTag::DataTable))
            return record.strings.size() >= 2
                && forkdt::restoreTable(*mutableOwner, record.key,
                                         record.strings.at(0), record.strings.at(1));
        return false;
    };
    runtime.save.clear = [mutableOwner](quint8 tag, const QStringList& keys) {
        if (!mutableOwner) return;
        if (tag == quint8(EraSave1808::EmTag::Map)) forkmap::clear(*mutableOwner, keys);
        else if (tag == quint8(EraSave1808::EmTag::Xml)) forkxml::clear(*mutableOwner, keys);
        else if (tag == quint8(EraSave1808::EmTag::DataTable)) forkdt::clear(*mutableOwner, keys);
    };
    return runtime;
}

void installDefaults()
{
    if (!codecList().isEmpty()) return;
    ExtensionSaveAdapter::registerCodec({
        quint8(EraSave1808::EmTag::Map), QStringLiteral("MAP"),
        [](emuera::extension::Runtime& runtime, const emuera::extension::SaveRecord& record) {
            return runtime.save.validate && runtime.save.validate(record.tag, record);
        },
        [](emuera::extension::Runtime& runtime, const emuera::extension::SaveRecord& record) {
            return runtime.save.restore && runtime.save.restore(record.tag, record);
        },
        [](emuera::extension::Runtime& runtime, const QStringList& keys) {
            return runtime.save.capture ? runtime.save.capture(quint8(EraSave1808::EmTag::Map), keys)
                                        : QList<emuera::extension::SaveRecord>{};
        },
        [](emuera::extension::Runtime& runtime, const QStringList& keys) {
            if (runtime.save.clear) runtime.save.clear(quint8(EraSave1808::EmTag::Map), keys);
        }});
    ExtensionSaveAdapter::registerCodec({
        quint8(EraSave1808::EmTag::Xml), QStringLiteral("XML"),
        [](emuera::extension::Runtime& runtime, const emuera::extension::SaveRecord& record) {
            return runtime.save.validate && runtime.save.validate(record.tag, record);
        },
        [](emuera::extension::Runtime& runtime, const emuera::extension::SaveRecord& record) {
            return runtime.save.restore && runtime.save.restore(record.tag, record);
        },
        [](emuera::extension::Runtime& runtime, const QStringList& keys) {
            return runtime.save.capture ? runtime.save.capture(quint8(EraSave1808::EmTag::Xml), keys)
                                        : QList<emuera::extension::SaveRecord>{};
        },
        [](emuera::extension::Runtime& runtime, const QStringList& keys) {
            if (runtime.save.clear) runtime.save.clear(quint8(EraSave1808::EmTag::Xml), keys);
        }});
    ExtensionSaveAdapter::registerCodec({
        quint8(EraSave1808::EmTag::DataTable), QStringLiteral("DT"),
        [](emuera::extension::Runtime& runtime, const emuera::extension::SaveRecord& record) {
            return runtime.save.validate && runtime.save.validate(record.tag, record);
        },
        [](emuera::extension::Runtime& runtime, const emuera::extension::SaveRecord& record) {
            return runtime.save.restore && runtime.save.restore(record.tag, record);
        },
        [](emuera::extension::Runtime& runtime, const QStringList& keys) {
            return runtime.save.capture ? runtime.save.capture(quint8(EraSave1808::EmTag::DataTable), keys)
                                        : QList<emuera::extension::SaveRecord>{};
        },
        [](emuera::extension::Runtime& runtime, const QStringList& keys) {
            if (runtime.save.clear) runtime.save.clear(quint8(EraSave1808::EmTag::DataTable), keys);
        }});
}
}

void ExtensionSaveAdapter::installDefaultCodecs()
{
    installDefaults();
}

void ExtensionSaveAdapter::registerCodec(emuera::extension::SaveCodec codec)
{
    for (const auto& existing : codecList())
        if (existing.tag == codec.tag || existing.family == codec.family) return;
    codecList().append(std::move(codec));
}

void ExtensionSaveAdapter::clearCodecs()
{
    codecList().clear();
}

bool ExtensionSaveAdapter::validate(const QList<EraBinaryData::Extension>& extensions)
{
    installDefaults();
    emuera::extension::Runtime runtime = makeSaveRuntime(nullptr, nullptr);
    QSet<QString> seen;
    for (const auto& extension : extensions) {
        const auto record = toPublic(extension);
        if (seen.contains(identity(record))) return false;
        seen.insert(identity(record));
        const auto* codec = findCodec(record.tag);
        if (!codec || !codec->validate || !codec->validate(runtime, record)) return false;
    }
    return true;
}

bool ExtensionSaveAdapter::restore(VariableStorage& owner,
                                   const QList<EraBinaryData::Extension>& extensions)
{
    installDefaults();
    emuera::extension::Runtime runtime = makeSaveRuntime(&owner, &owner);
    QSet<QString> seen;
    for (const auto& extension : extensions) {
        const auto record = toPublic(extension);
        if (seen.contains(identity(record))) return false;
        seen.insert(identity(record));
        const auto* codec = findCodec(record.tag);
        if (!codec || !codec->validate || !codec->validate(runtime, record)) return false;
    }
    for (const auto& extension : extensions) {
        const auto record = toPublic(extension);
        const auto* codec = findCodec(record.tag);
        if (!codec || !codec->restore || !codec->restore(runtime, record)) return false;
    }
    return true;
}

QList<EraBinaryData::Extension> ExtensionSaveAdapter::capture(
    const VariableStorage& owner, const VariableConfig& config, EraBinaryData::FileType type)
{
    installDefaults();
    if (type != EraBinaryData::FileType::Normal && type != EraBinaryData::FileType::Global) return {};
    const bool global = type == EraBinaryData::FileType::Global;
    auto runtime = makeSaveRuntime(&owner, nullptr);
    QList<EraBinaryData::Extension> result;
    for (const auto& codec : codecList()) {
        QString family;
        if (codec.tag == quint8(EraSave1808::EmTag::Map)) family = QStringLiteral("MAPS");
        else if (codec.tag == quint8(EraSave1808::EmTag::Xml)) family = QStringLiteral("XMLS");
        else if (codec.tag == quint8(EraSave1808::EmTag::DataTable)) family = QStringLiteral("DTS");
        if (family.isEmpty() || !codec.capture) continue;
        const auto records = codec.capture(runtime, config.extensionKeys(global, family));
        for (const auto& record : records) result.append(toBinary(record));
    }
    return result;
}

void ExtensionSaveAdapter::clear(VariableStorage& owner, const VariableConfig& config,
                                 ResetGroup group)
{
    installDefaults();
    auto runtime = makeSaveRuntime(nullptr, &owner);
    const auto keys = [&](const QString& family) {
        return group == ResetGroup::Static ? config.staticExtensionKeys(family)
            : config.extensionKeys(group == ResetGroup::Global, family);
    };
    for (const auto& codec : codecList()) {
        QString family;
        if (codec.tag == quint8(EraSave1808::EmTag::Map)) family = QStringLiteral("MAPS");
        else if (codec.tag == quint8(EraSave1808::EmTag::Xml)) family = QStringLiteral("XMLS");
        else if (codec.tag == quint8(EraSave1808::EmTag::DataTable)) family = QStringLiteral("DTS");
        if (!family.isEmpty() && codec.clear) codec.clear(runtime, keys(family));
    }
}
