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
#include "config_loader.h"
#include "config_spec.h"
#include "GameData/game_paths.h"
#include "GameData/file_system_io.h"   // FileSystem::resolvePathCase（加载前还原真实大小写）

#include <QFile>
#include <QColor>
#include <QSaveFile>
#include <algorithm>
#include <optional>

using namespace eraengine;
#include <QFileInfo>
#include <QDebug>
#include <QCoreApplication>

namespace {

// 拆一行：返回 false 表示不是配置行。
// 分隔符优先 ':'（C# Emuera 的 emuera.config 就是 key:value），其次 '='。
// 注意：值里可能含 ':'（例如 TextEditor 的 `C:\path\notepad.exe`），
// 只按**第一个**分隔符切分（对齐 C# `line.Split(':')` 后再拼回 tokens[1..]）。
bool splitConfigLine(const QString& line, QString& key, QString& value) {
    int sep = -1;
    for (int i = 0; i < line.length(); ++i) {
        const QChar c = line.at(i);
        if (c == QLatin1Char(':')) { sep = i; break; }
        // '=' 仅在没有更靠前的 ':' 时作为分隔符
        if (c == QLatin1Char('=')) break;
    }
    if (sep < 0) {
        sep = line.indexOf(QLatin1Char('='));
    }
    if (sep <= 0) return false;

    key = line.left(sep).trimmed();
    value = line.mid(sep + 1).trimmed();
    if (key.isEmpty()) return false;
    // 剥掉值两侧的引号
    if (value.length() >= 2
        && ((value.startsWith(QLatin1Char('"')) && value.endsWith(QLatin1Char('"')))
            || (value.startsWith(QLatin1Char('\'')) && value.endsWith(QLatin1Char('\''))))) {
        value = value.mid(1, value.length() - 2);
    }
    return true;
}

bool isFixedPath(const QString& path)
{
    const auto name = QFileInfo(path).fileName().toLower();
    return name == QStringLiteral("_fixed.config") || name == QStringLiteral("fixed.config");
}

void put(ConfigFile& file, const QString& spelling, const QString& value)
{
    const QString key = canonicalConfigKey(spelling);
    if (!file.spellings.contains(key)) file.spellings.insert(key, spelling);
    file.config.insert(key, value);
}

std::optional<qint64> packedColor(const QString& text)
{
    const auto rgb = text.split(u',');
    if (rgb.size() == 3) {
        qint64 packed = 0;
        for (const auto& channel : rgb) {
            bool ok = false;
            const int value = channel.toInt(&ok);
            if (!ok || value < 0 || value > 255) return std::nullopt;
            packed = (packed << 8) | value;
        }
        return packed;
    }
    const QColor color = QColor::fromString(text);
    if (color.isValid()) return color.rgb() & 0xffffff;
    return std::nullopt;
}

} // namespace

ConfigLoader::ConfigLoader(QObject *parent)
    : QObject(parent)
{
    rebuildValues();
}

bool ConfigLoader::parseConfigFile(const QString& filePath, ConfigFile& config)
{
    // 文本文件编码：嗅探（BOM → UTF-8 → Shift-JIS → Latin-1），内部统一 Unicode
    bool ok = false;
    TextEncoding detected = TextEncoding::Auto;
    // 大小写：加载前把路径逐段还原成磁盘上的真实名字（Windows→Linux 移植问题）。
    const QString text = TextCodecUtil::readFile(FileSystem::resolvePathCase(filePath),
                                                 m_readEncoding, &detected, &ok);
    if (!ok) {
        qDebug() << "[ConfigLoader] 无法读取配置文件:" << filePath;
        return false;
    }
    config.detectedEncoding = detected;
    config.hadBom = (detected == TextEncoding::Utf8Bom);

    const QStringList lines = text.split(QLatin1Char('\n'));
    int count = 0;
    for (QString line : lines) {
        if (line.endsWith(QLatin1Char('\r'))) line.chop(1);
        const QString trimmed = line.trimmed();
        if (trimmed.isEmpty() || trimmed.startsWith(QLatin1Char(';'))) continue;
        QString key, value;
        if (!splitConfigLine(trimmed, key, value)) continue;
        put(config, key, value);
        ++count;
    }
    qDebug() << "[ConfigLoader]" << QFileInfo(filePath).fileName()
             << "编码:" << TextCodecUtil::name(detected) << "配置项:" << count;
    return true;
}

bool ConfigLoader::loadConfigFile(const QString& filePath, int precedence)
{
    ConfigFile config;
    config.filePath = filePath;
    config.precedence = precedence;
    config.isFixed = isFixedPath(filePath);

    if (!parseConfigFile(filePath, config)) {
        return false;
    }
    m_configFiles.append(config);
    rebuildValues();
    if (precedence >= 0) {
        for (auto it = config.config.constBegin(); it != config.config.constEnd(); ++it) {
            emit configChanged(it.key(), it.value());
        }
    }
    return true;
}

void ConfigLoader::mergeConfig(const QString& filePath, int precedence)
{
    ConfigFile config;
    config.filePath = filePath;
    config.precedence = precedence;
    config.isFixed = isFixedPath(filePath);

    if (!parseConfigFile(filePath, config)) {
        return;
    }
    m_configFiles.append(config);
    rebuildValues();
}

bool ConfigLoader::loadReplaceFile(const QString& filePath)
{
    bool ok = false;
    const QString text = TextCodecUtil::readFile(FileSystem::resolvePathCase(filePath),
                                                m_readEncoding, nullptr, &ok);
    if (!ok) return false;
    QHash<QString, QString> values;
    const auto lines = text.split(QLatin1Char('\n'));
    for (qsizetype i = 0; i < lines.size(); ++i) {
        const QString line = lines.at(i).trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char(';'))) continue;
        // Keep everything after the first comma/colon, including further
        // delimiters and quotes (strings in _Replace.csv are literal text).
        const qsizetype comma = line.indexOf(QLatin1Char(','));
        const qsizetype colon = line.indexOf(QLatin1Char(':'));
        const qsizetype sep = comma < 0 ? colon : colon < 0 ? comma : qMin(comma, colon);
        if (sep <= 0) continue;
        const QString key = line.left(sep).trimmed();
        const auto* item = findConfigSpec(key);
        QString value = line.mid(sep + 1).trimmed();
        if (!item || !item->replacement || value.isEmpty()) continue;
        bool valid = true;
        switch (item->type) {
        case ConfigType::Int: value.toInt(&valid); break;
        case ConfigType::Int64: value.toLongLong(&valid); break;
        case ConfigType::Char: valid = value.size() == 1; break;
        case ConfigType::Bool: {
            const int number = value.toInt(&valid);
            const QString upper = value.toUpper();
            if (valid) value = number ? QStringLiteral("1") : QStringLiteral("0");
            else if (upper == "YES" || upper == "TRUE" || value == QStringLiteral("前")) {
                value = QStringLiteral("1"); valid = true;
            } else if (upper == "NO" || upper == "FALSE" || value == QStringLiteral("後")) {
                value = QStringLiteral("0"); valid = true;
            }
            break;
        }
        case ConfigType::IntList:
            for (const QString& part : value.split(QLatin1Char('/'))) {
                part.trimmed().toLongLong(&valid);
                if (!valid) break;
            }
            break;
        default: break;
        }
        if (valid) values.insert(item->key, value);
        else qWarning().noquote() << QStringLiteral("%1:%2: invalid _Replace.csv value for %3")
                                        .arg(filePath).arg(i + 1).arg(key);
    }
    m_replaceValues = std::move(values);
    rebuildValues();
    return true;
}

QString ConfigLoader::getConfig(const QString& key) const
{
    return m_values.value(canonicalConfigKey(key));
}

bool ConfigLoader::setConfig(const QString& key, const QString& value)
{
    const QString canonical = canonicalConfigKey(key);
    if (isLocked(canonical)) return false;
    m_edits.insert(canonical, value);
    rebuildValues();
    emit configChanged(canonical, value);
    return true;
}

bool ConfigLoader::hasConfig(const QString& key) const
{
    return m_values.contains(canonicalConfigKey(key));
}

bool ConfigLoader::isLocked(const QString& key) const
{
    const QString canonical = canonicalConfigKey(key);
    return m_fixedKeys.contains(canonical) || m_replaceValues.contains(canonical);
}

bool ConfigLoader::parseBool(const QString& value, bool defaultValue)
{
    const QString v = value.trimmed().toUpper();
    if (v == QLatin1String("YES") || v == QLatin1String("TRUE") || v == QLatin1String("ON")
        || v == QLatin1String("1")) {
        return true;
    }
    if (v == QLatin1String("NO") || v == QLatin1String("FALSE") || v == QLatin1String("OFF")
        || v == QLatin1String("0")) {
        return false;
    }
    return defaultValue;
}

bool ConfigLoader::getBool(const QString& key, bool defaultValue) const
{
    // 同 getInt：没有该键时 .value 就返回 defaultValue，守卫是多余的第二跳
    return m_boolValues.value(canonicalConfigKey(key), defaultValue);
}

bool ConfigLoader::allowSpCharacters() const
{
    return getBool(QStringLiteral("SPキャラを使用する"));
}

int ConfigLoader::getInt(const QString& key, int defaultValue) const
{
    // 摊平表 m_intValues 只由「文件里真实存在的键」建出来，没有该键时
    // .value(key, ...) 本来就返回 defaultValue —— 这里不再先跳一次 hasConfig。
    return m_intValues.value(canonicalConfigKey(key), defaultValue);
}

qint64 ConfigLoader::getColor(const QString& key, qint64 fallback) const
{
    return m_colors.value(canonicalConfigKey(key), fallback);
}

QString ConfigLoader::configText(const QString& key) const
{
    const auto* item = findConfigSpec(key);
    return item ? m_values.value(item->key, item->defaultValue) : getConfig(key);
}

int ConfigLoader::configInt(const QString& key) const
{
    bool ok = false;
    const int value = configText(key).trimmed().toInt(&ok);
    return ok ? value : configIntDefault(key);
}

bool ConfigLoader::configBool(const QString& key) const
{
    const ConfigSpec* item = findConfigSpec(key);
    if (!item) return getBool(key, false);
    // 整型/文本项被当 bool 问时按宽松语义解析（YES/NO/TRUE/FALSE/ON/OFF/1/0）
    return parseBool(configText(key), parseBool(item->defaultValue, false));
}

int ConfigLoader::configIntDefault(const QString& key)
{
    const ConfigSpec* item = findConfigSpec(key);
    return item ? item->defaultValue.toInt() : 0;
}

bool ConfigLoader::isErbConfigKey(const QString& key)
{
    return findErbConfigSpec(key) != nullptr;
}

void ConfigLoader::rebuildValues()
{
    m_values.clear();
    m_fixedKeys.clear();
    QList<const ConfigFile*> ordered;
    for (const auto& file : m_configFiles) ordered.append(&file);
    std::stable_sort(ordered.begin(), ordered.end(), [](const auto* a, const auto* b) {
        return a->precedence < b->precedence;
    });
    for (const auto* file : ordered)
        if (!file->isFixed) m_values.insert(file->config);
    m_values.insert(m_edits);
    m_values.insert(m_replaceValues);
    for (const auto* file : ordered) {
        if (!file->isFixed) continue;
        m_values.insert(file->config);
        for (auto it = file->config.cbegin(); it != file->config.cend(); ++it)
            m_fixedKeys.insert(it.key());
    }

    m_intValues.clear();
    m_boolValues.clear();
    m_colors.clear();
    for (auto it = m_values.cbegin(); it != m_values.cend(); ++it) {
        bool ok = false;
        const int number = it.value().toInt(&ok);
        if (ok) m_intValues.insert(it.key(), number);
        const bool boolean = parseBool(it.value(), false);
        if (boolean || !parseBool(it.value(), true)) m_boolValues.insert(it.key(), boolean);
        if (const auto color = packedColor(it.value())) m_colors.insert(it.key(), *color);
    }

    m_erbValues.clear();
    m_erbIntegerValues.clear();
    for (const auto& item : configSpecs()) {
        if (!item.readableInErb) continue;
        QString value = m_values.value(item.key, item.defaultValue);
        switch (item.type) {
        case ConfigType::Bool:
            value = QString::number(parseBool(value, parseBool(item.defaultValue, false)) ? 1 : 0);
            break;
        case ConfigType::Color:
            value = QString::number(packedColor(value).value_or(packedColor(item.defaultValue).value_or(0)));
            break;
        default: break;
        }
        m_erbValues.insert(item.key, value);
        if (item.type == ConfigType::Int || item.type == ConfigType::Int64
            || item.type == ConfigType::Color || item.type == ConfigType::Bool) {
            bool ok = false;
            const auto number = value.toLongLong(&ok);
            m_erbIntegerValues.insert(item.key, ok ? number : item.defaultValue.toLongLong());
        }
    }
}

bool ConfigLoader::integerConfigValueInErb(const QString& key, qint64& out) const
{
    // 查表前先把 ERB 传进来的名字解析成表项（英文键 / 大小写不同都算命中），
    // 缓存本身只按规范键存一份。
    const ConfigSpec* item = findErbConfigSpec(key);
    if (!item) return false;
    const auto found = m_erbIntegerValues.constFind(item->key);
    if (found == m_erbIntegerValues.constEnd()) return false;
    out = found.value();
    return true;
}

bool ConfigLoader::configValueInErb(const QString& key, QString& out) const
{
    const ConfigSpec* item = findErbConfigSpec(key);
    if (!item) return false;
    const auto it = m_erbValues.constFind(item->key);
    if (it == m_erbValues.constEnd()) return false;
    out = it.value();
    return true;
}

QString ConfigLoader::serialize(const ConfigFile& file)
{
    auto keys = file.config.keys();
    keys.sort(Qt::CaseInsensitive);
    QString out;
    for (const auto& key : keys) {
        out += file.spellings.value(key, key);
        out += u':';
        out += file.config.value(key);
        out += u'\n';
    }
    return out;
}

bool ConfigLoader::saveConfigFile(const QString& filePath, TextEncoding enc)
{
    if (filePath.isEmpty()) return false;
    for (auto it = m_configFiles.crbegin(); it != m_configFiles.crend(); ++it) {
        if (it->filePath != filePath) continue;
        auto file = *it;
        if (!file.isFixed && QFileInfo(filePath).fileName().compare(QLatin1String("emuera.config"), Qt::CaseInsensitive) == 0)
            file.config.insert(m_edits);
        return TextCodecUtil::writeFile(filePath, serialize(file), enc == TextEncoding::Auto ? m_writeEncoding : enc);
    }
    ConfigFile merged;
    for (const auto& file : m_configFiles) {
        merged.config.insert(file.config);
        merged.spellings.insert(file.spellings);
    }
    merged.config.insert(m_edits);
    return TextCodecUtil::writeFile(filePath, serialize(merged), enc == TextEncoding::Auto ? m_writeEncoding : enc);
}

bool ConfigLoader::saveUserConfig(const QString& filePath, const QHash<QString, QString>& changes)
{
    if (changes.isEmpty()) return true;
    if (filePath.isEmpty() || isFixedPath(filePath)) return false;
    ConfigFile user;
    user.filePath = filePath;
    user.precedence = 1;
    qsizetype index = -1;
    for (qsizetype i = 0; i < m_configFiles.size(); ++i) {
        if (m_configFiles.at(i).filePath != filePath) continue;
        if (m_configFiles.at(i).isFixed) return false;
        index = i;
        user = m_configFiles.at(i);
    }
    // Keep existing entries if the destination was created since loading the game.
    QStringList lines;
    if (QFile::exists(filePath)) {
        bool readOk = false;
        const auto previous = TextCodecUtil::readFile(filePath, m_readEncoding, nullptr, &readOk);
        if (!readOk) return false;
        lines = previous.split(u'\n');
        if (!lines.isEmpty() && lines.last().isEmpty()) lines.removeLast();
        user.config.clear();
        user.spellings.clear();
    }
    QHash<QString, qsizetype> lastLine;
    for (qsizetype i = 0; i < lines.size(); ++i) {
        const QString line = lines.at(i).trimmed();
        if (line.isEmpty() || line.startsWith(u';')) continue;
        QString spelling, value;
        if (!splitConfigLine(line, spelling, value)) continue;
        put(user, spelling, value);
        lastLine.insert(canonicalConfigKey(spelling), i);
    }
    const auto declaration = [](const QString& key, const QString& value) {
        // The reader trims unquoted whitespace and removes one pair of quotes.
        const bool quoted = value.size() >= 2 &&
            ((value.startsWith(u'"') && value.endsWith(u'"')) || (value.startsWith(u'\'') && value.endsWith(u'\'')));
        return key + u':' + (quoted || value.trimmed() != value ? u'"' + value + u'"' : value);
    };
    auto keys = changes.keys();
    keys.sort(Qt::CaseInsensitive);
    for (const auto& spelling : keys) {
        const QString& value = changes[spelling];
        if (isLocked(spelling) || value.contains(u'\n') || value.contains(u'\r')) return false;
        const QString key = canonicalConfigKey(spelling);
        const auto previous = lastLine.constFind(key);
        if (previous != lastLine.cend()) {
            auto& line = lines[*previous];
            QString original, ignored;
            splitConfigLine(line.trimmed(), original, ignored);
            const bool crlf = line.endsWith(u'\r');
            line = declaration(original, value);
            if (crlf) line += u'\r';
        } else {
            lines.append(declaration(user.spellings.value(key, spelling), value));
        }
        put(user, spelling, value);
    }

    bool ok = false;
    const auto bytes = TextCodecUtil::encode(lines.join(u'\n') + u'\n', m_writeEncoding, &ok);
    if (!ok) return false;
    QSaveFile file(filePath);
    // Android document providers may only permit direct writes to their URI.
    if (GamePaths::isContent(filePath)) file.setDirectWriteFallback(true);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) return false;
    user.detectedEncoding = m_writeEncoding;
    user.hadBom = m_writeEncoding == TextEncoding::Utf8Bom;

    if (index >= 0) m_configFiles[index] = user;
    else m_configFiles.append(user);
    for (auto it = changes.cbegin(); it != changes.cend(); ++it) m_edits.remove(canonicalConfigKey(it.key()));
    rebuildValues();
    for (auto it = changes.cbegin(); it != changes.cend(); ++it)
        emit configChanged(canonicalConfigKey(it.key()), getConfig(it.key()));
    return true;
}

bool ConfigLoader::setConfigValueInFile(const QString& filePath, const QString& key,
                                        const QString& value, TextEncoding enc)
{
    if (filePath.isEmpty() || key.isEmpty()) return false;
    const TextEncoding writeEnc = (enc == TextEncoding::Auto) ? m_writeEncoding : enc;

    // 原样读入所有行（保留注释/空行/顺序）
    bool ok = false;
    TextEncoding detected = TextEncoding::Auto;
    const QString existing = TextCodecUtil::readFile(filePath, m_readEncoding, &detected, &ok);

    QStringList lines;
    if (ok && !existing.isEmpty()) {
        lines = existing.split(QLatin1Char('\n'));
        if (!lines.isEmpty() && lines.last().isEmpty()) lines.removeLast();
    }

    const QString normalizedKey = canonicalConfigKey(key);
    const QString newLine = key + QLatin1Char(':') + value;
    bool replaced = false;
    for (QString& line : lines) {
        QString l = line;
        if (l.endsWith(QLatin1Char('\r'))) l.chop(1);
        const QString trimmed = l.trimmed();
        if (trimmed.isEmpty() || trimmed.startsWith(QLatin1Char(';'))) continue;
        QString k, v;
        if (!splitConfigLine(trimmed, k, v)) continue;
        if (canonicalConfigKey(k).compare(normalizedKey, Qt::CaseInsensitive) == 0) {
            line = newLine;
            replaced = true;
        }
    }
    if (!replaced) lines << newLine;

    QString out = lines.join(QLatin1Char('\n'));
    if (!out.isEmpty()) out += QLatin1Char('\n');
    if (!TextCodecUtil::writeFile(filePath, out, writeEnc)) {
        qWarning() << QCoreApplication::translate("LoadWarnings", "[ConfigLoader] 无法写入配置项:") << filePath << key;
        return false;
    }
    // 同步内存视图（若该文件已加载）
    for (ConfigFile& f : m_configFiles) {
        if (f.filePath == filePath) put(f, key, value);
    }
    rebuildValues();
    qDebug() << "[ConfigLoader]" << (replaced ? "更新" : "追加") << "配置项"
             << key << "->" << value << "于" << QFileInfo(filePath).fileName()
             << "编码:" << TextCodecUtil::name(writeEnc);
    return true;
}

int ConfigLoader::saveAll()
{
    int n = 0;
    for (const ConfigFile& f : m_configFiles) {
        if (f.filePath.isEmpty()) continue;
        if (saveConfigFile(f.filePath, m_writeEncoding)) ++n;
    }
    return n;
}

QList<ConfigFile> ConfigLoader::getConfigFiles() const
{
    return m_configFiles;
}

TextEncoding ConfigLoader::encodingOf(const QString& filePath) const
{
    for (const ConfigFile& f : m_configFiles) {
        if (f.filePath == filePath) return f.detectedEncoding;
    }
    return TextEncoding::Auto;
}
