/*
 * emuera —— Public extension token API
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include <QString>
#include <QStringView>

namespace emuera::extension {

enum class ValueType : quint8 { Unknown, Int, Float, Str };

// Shared spelling rules for typed heads such as LOCAL + S and DIM + F.
[[nodiscard]] inline ValueType typeFromSuffix(QStringView suffix) {
    if (suffix.isEmpty()) return ValueType::Int;
    if (suffix.size() == 1) {
        const QChar code = suffix.front().toUpper();
        if (code == u'S') return ValueType::Str;
        if (code == u'F') return ValueType::Float;
    }
    return ValueType::Unknown;
}

[[nodiscard]] constexpr QChar typeSuffix(ValueType type) {
    return type == ValueType::Str ? QChar(u'S') : type == ValueType::Float ? QChar(u'F') : QChar();
}

[[nodiscard]] inline QString typedSpelling(QString base, ValueType type) {
    const QChar suffix = typeSuffix(type);
    if (!suffix.isNull()) base += suffix;
    return base;
}

// One explicit combination. Prefix and suffix may be empty. The registrar
// normalizes case and accepts only identifier characters in each part.
struct CompoundHead {
    QString base;
    QString prefix;
    QString suffix;

    [[nodiscard]] QString spelling() const { return prefix + base + suffix; }
    bool operator==(const CompoundHead&) const = default;
};

} // namespace emuera::extension
