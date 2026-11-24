#pragma once

#include <QList>
#include <QStringList>
#include <limits>
#include <span>

namespace eraengine {

enum class ConfigType { Bool, Int, Int64, Text, Color, Char, IntList, Enum, Font };
enum class ConfigGroup { Hidden, General, Appearance, Loading, Compatibility, Clipboard, Dictionary, Debug };

struct ConfigChoice {
    const char* value;
    const char* label;
};

struct ConfigSpec {
    QString key;
    QString defaultValue;
    ConfigType type;
    QString engText;
    QString codeName;
    QStringList aliases;
    bool readableInErb;
    bool replacement;
    ConfigGroup group;
    const char* label;
    std::span<const ConfigChoice> choices = {};
    int minimum = std::numeric_limits<int>::min();
    int maximum = std::numeric_limits<int>::max();
};

const QList<ConfigSpec>& configSpecs();
const ConfigSpec* findConfigSpec(const QString& key);
const ConfigSpec* findErbConfigSpec(const QString& key);
QString canonicalConfigKey(const QString& key);
const char* configGroupLabel(ConfigGroup group);

} // namespace eraengine
