/*
 * emuera - Skia/SK extension family implemented on the public extension ABI.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "fork_sk.h"

#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>

#include "fork_extension.h"
#include "variable_storage.h"
#include "fork_support.h"

namespace {
using emuera::extension::ValueType;
using emuera::extension::Call;
using emuera::extension::Runtime;

QVariant integer(qint64 value)
{
    return QVariant::fromValue<qint64>(value);
}

QString stringArgument(const Call& call, int index)
{
    if (index < 0 || index >= call.arguments.size())
        throw std::runtime_error("SK extension argument is missing");
    return call.arguments.at(index).value.toString();
}

qint64 intArgument(const Call& call, int index)
{
    if (index < 0 || index >= call.arguments.size())
        throw std::runtime_error("SK extension argument is missing");
    const auto& value = call.arguments.at(index).value;
    if (value.typeId() == QMetaType::QString)
        throw std::runtime_error("SK extension argument must be an integer");
    return value.toLongLong();
}

qint64 wrapAdd(qint64 a, qint64 b)
{
    const auto ua = static_cast<quint64>(a);
    const auto ub = static_cast<quint64>(b);
    return static_cast<qint64>(ua + ub);
}

qint64 wrapSub(qint64 a, qint64 b)
{
    const auto ua = static_cast<quint64>(a);
    const auto ub = static_cast<quint64>(b);
    return static_cast<qint64>(ua - ub);
}

qint64 wrapMul(qint64 a, qint64 b)
{
    const auto ua = static_cast<quint64>(a);
    const auto ub = static_cast<quint64>(b);
    return static_cast<qint64>(ua * ub);
}

bool isString(const QVariant& value)
{
    return value.typeId() == QMetaType::QString;
}

QVariant numericUnary(const QVariant& value, double (*fn)(double))
{
    if (isString(value))
        throw std::runtime_error("SK numeric extension requires a number");
    if (value.typeId() == QMetaType::Double)
        return QVariant(fn(value.toDouble()));
    return integer(static_cast<qint64>(fn(static_cast<double>(value.toLongLong()))));
}

QString formatFloat(double value, const QString& option)
{
    if (option.isEmpty()) return QString::number(value, 'g', 15);
    const QString upper = option.toUpper();
    if (upper.startsWith(QLatin1Char('F'))) {
        bool ok = false;
        const int precision = upper.mid(1).toInt(&ok);
        if (!ok) throw std::runtime_error("TOSTRF format must use F followed by digits");
        return QString::number(value, 'f', precision);
    }
    if (upper.startsWith(QLatin1Char('E'))) {
        bool ok = false;
        const int precision = upper.size() == 1 ? 6 : upper.mid(1).toInt(&ok);
        if (upper.size() != 1 && !ok)
            throw std::runtime_error("TOSTRF format must use E followed by digits");
        QString result = QString::number(value, 'e', precision).toUpper();
        const int exponent = result.indexOf(QLatin1Char('E'));
        if (exponent >= 0 && result.size() - exponent == 4)
            result.insert(exponent + 2, QLatin1Char('0'));
        return result;
    }
    if (upper.startsWith(QLatin1Char('G'))) {
        bool ok = false;
        const int precision = upper.size() == 1 ? 15 : upper.mid(1).toInt(&ok);
        if (upper.size() != 1 && !ok)
            throw std::runtime_error("TOSTRF format must use G followed by digits");
        return QString::number(value, 'g', precision);
    }
    throw std::runtime_error("Unsupported TOSTRF format");
}

bool mapMatch(const QString& key, const QString& value,
              const QString& wanted, const QString& mode, bool allowNotEqual)
{
    const QString m = mode.toUpper();
    if (m == QLatin1String("KEY_CONTAINS")) return key.contains(wanted);
    if (m == QLatin1String("KEY_PREFIX")) return key.startsWith(wanted);
    if (m == QLatin1String("KEY_SUFFIX")) return key.endsWith(wanted);
    if (m == QLatin1String("VAL_CONTAINS")) return value.contains(wanted);
    if (m == QLatin1String("VAL_EQ")) return value == wanted;
    if (allowNotEqual && m == QLatin1String("VAL_NE")) return value != wanted;
    throw std::runtime_error("Unknown MAP match mode");
}

void registerMath(emuera::extension::Registrar& registrar)
{
    const auto unary = [&registrar](const QString& name, double (*fn)(double)) {
        registrar.registerExpression(name, ValueType::Int, 1, 1,
            [fn](const Call& call, Runtime&, QVariant& out) {
                out = numericUnary(call.arguments.at(0).value, fn);
                return true;
            }, {}, emuera::extension::ResultTypePolicy::NumericPromotion);
    };
    unary(QStringLiteral("SIN"), std::sin);
    unary(QStringLiteral("COS"), std::cos);
    unary(QStringLiteral("TAN"), std::tan);
    unary(QStringLiteral("ASIN"), std::asin);
    unary(QStringLiteral("ACOS"), std::acos);
    unary(QStringLiteral("ATAN"), std::atan);
    unary(QStringLiteral("FLOOR"), std::floor);
    unary(QStringLiteral("CEIL"), std::ceil);
    unary(QStringLiteral("ROUND"), [](double value) { return std::round(value); });

    registrar.registerExpression(QStringLiteral("TOFLOAT"), ValueType::Float, 1, 1,
        [](const Call& call, Runtime&, QVariant& out) {
            bool ok = false;
            const double value = stringArgument(call, 0).toDouble(&ok);
            out = ok ? QVariant(value) : QVariant(0.0);
            return true;
        });
    registrar.registerExpression(QStringLiteral("TOSTRF"), ValueType::Str, 1, 2,
        [](const Call& call, Runtime&, QVariant& out) {
            out = formatFloat(call.arguments.at(0).value.toDouble(),
                              call.arguments.size() == 2 ? stringArgument(call, 1) : QString());
            return true;
        });

    const auto binary = [&registrar](const QString& name, qint64 (*fn)(qint64, qint64)) {
        registrar.registerExpression(name, ValueType::Int, 2, 2,
            [fn](const Call& call, Runtime&, QVariant& out) {
                out = integer(fn(intArgument(call, 0), intArgument(call, 1)));
                return true;
            });
    };
    binary(QStringLiteral("UNCHECKED_ADD"), wrapAdd);
    binary(QStringLiteral("UNCHECKED_SUB"), wrapSub);
    binary(QStringLiteral("UNCHECKED_MUL"), wrapMul);
    registrar.registerExpression(QStringLiteral("UNCHECKED_NEG"), ValueType::Int, 1, 1,
        [](const Call& call, Runtime&, QVariant& out) {
            out = integer(static_cast<qint64>(0) - static_cast<quint64>(intArgument(call, 0)));
            return true;
        });

    registrar.registerExpression(QStringLiteral("GETPLATFORM"), ValueType::Int, 0, 0,
        [](const Call&, Runtime&, QVariant& out) {
#if defined(Q_OS_WIN)
            out = integer(0);
#elif defined(Q_OS_ANDROID)
            out = integer(1);
#elif defined(Q_OS_IOS)
            out = integer(2);
#elif defined(Q_OS_MACOS)
            out = integer(3);
#elif defined(Q_OS_LINUX)
            out = integer(4);
#else
            out = integer(5);
#endif
            return true;
        });
}

void registerMapSk(emuera::extension::Registrar& registrar)
{
    registrar.registerExpression(QStringLiteral("MAP_MERGE"), ValueType::Int, 2, 2,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            const QString dest = stringArgument(call, 0);
            const QString source = stringArgument(call, 1);
            if (!runtime.map.exists || !runtime.map.exists(dest) || !runtime.map.exists(source)) {
                out = integer(0); return true;
            }
            for (const QString& key : runtime.map.keys(source))
                runtime.map.set(dest, key, runtime.map.get(source, key));
            out = integer(1);
            return true;
        });
    registrar.registerExpression(QStringLiteral("MAP_FINDKEY"), ValueType::Str, 3, 3,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            const QString map = stringArgument(call, 0);
            if (!runtime.map.exists || !runtime.map.exists(map)) {
                if (runtime.setResult) runtime.setResult(integer(0), false);
                out = QString(); return true;
            }
            QStringList hits;
            for (const QString& key : runtime.map.keys(map))
                if (mapMatch(key, runtime.map.get(map, key), stringArgument(call, 1), stringArgument(call, 2), false))
                    hits.append(key);
            if (runtime.setResult) runtime.setResult(integer(hits.size()), false);
            out = hits.join(QLatin1Char(','));
            return true;
        });
    registrar.registerExpression(QStringLiteral("MAP_REMOVEIF"), ValueType::Int, 3, 3,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            const QString map = stringArgument(call, 0);
            if (!runtime.map.exists || !runtime.map.exists(map)) {
                out = integer(0); return true;
            }
            const QString wanted = stringArgument(call, 1);
            const QString mode = stringArgument(call, 2);
            QStringList remove;
            for (const QString& key : runtime.map.keys(map))
                if (mapMatch(key, runtime.map.get(map, key), wanted, mode, true)) remove.append(key);
            for (const QString& key : remove) runtime.map.remove(map, key);
            out = integer(remove.size());
            return true;
        });
    registrar.registerExpression(QStringLiteral("MAP_TOSTRING"), ValueType::Str, 1, 3,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            const QString map = stringArgument(call, 0);
            const QString sep = call.arguments.size() > 1 ? stringArgument(call, 1) : QStringLiteral(",");
            const QString kv = call.arguments.size() > 2 ? stringArgument(call, 2) : QStringLiteral("=");
            QStringList entries;
            if (runtime.map.exists && runtime.map.exists(map))
                for (const QString& key : runtime.map.keys(map)) entries.append(key + kv + runtime.map.get(map, key));
            out = entries.join(sep);
            return true;
        });
    registrar.registerExpression(QStringLiteral("MAP_FROMSTRING"), ValueType::Int, 2, 4,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            const QString map = stringArgument(call, 0);
            if (!runtime.map.exists || !runtime.map.exists(map)) { out = integer(0); return true; }
            const QString sep = call.arguments.size() > 2 ? stringArgument(call, 2) : QStringLiteral(",");
            const QString kv = call.arguments.size() > 3 ? stringArgument(call, 3) : QStringLiteral("=");
            int count = 0;
            for (const QString& entry : stringArgument(call, 1).split(sep, Qt::KeepEmptyParts)) {
                const int split = entry.indexOf(kv);
                if (entry.isEmpty() || split <= 0) continue;
                runtime.map.set(map, entry.left(split), entry.mid(split + kv.size()));
                ++count;
            }
            out = integer(count);
            return true;
        });
    const auto values = [](const QString& map, Runtime& runtime) {
        QStringList result;
        if (runtime.map.exists && runtime.map.exists(map))
            for (const QString& key : runtime.map.keys(map)) result.append(runtime.map.get(map, key));
        return result;
    };
    registrar.registerExpression(QStringLiteral("MAP_VALUES"), ValueType::Str, 1, 3,
        [values](const Call& call, Runtime& runtime, QVariant& out) {
            const QStringList items = values(stringArgument(call, 0), runtime);
            if (call.arguments.size() == 1) { out = items.join(QLatin1Char(',')); return true; }
            const int flag = call.arguments.size() == 2 ? 1 : 2;
            if (intArgument(call, flag) == 0) { out = QString(); return true; }
            const QString target = call.arguments.size() == 2 ? QStringLiteral("RESULTS") : call.arguments.at(1).referenceName;
            const int capacity = runtime.variables.arrayCapacity ? runtime.variables.arrayCapacity(target) : 0;
            const int count = capacity > 0 ? qMin(capacity, items.size()) : items.size();
            for (int i = 0; i < count; ++i) if (runtime.variables.writeString) runtime.variables.writeString(target, i, items.at(i));
            if (runtime.setResult) runtime.setResult(integer(items.size()), false);
            out = call.arguments.size() == 2 && !items.isEmpty() ? QVariant(items.first()) : QVariant(QString());
            return true;
        });
}

void registerBitArray(emuera::extension::Registrar& registrar)
{
    registrar.registerExpression(QStringLiteral("BITGET"), ValueType::Int, 2, 2,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            const QString name = call.arguments.at(0).referenceName;
            const qint64 bit = intArgument(call, 1);
            const int capacity = runtime.variables.arrayCapacity ? runtime.variables.arrayCapacity(name) : 0;
            if (name.isEmpty() || bit < 0 || bit >= static_cast<qint64>(capacity) * 64) { out = integer(-1); return true; }
            const qint64 word = runtime.variables.readInt ? runtime.variables.readInt(name, int(bit / 64)) : 0;
            out = integer((static_cast<quint64>(word) >> (bit % 64)) & 1U);
            return true;
        });
    registrar.registerExpression(QStringLiteral("BITSET"), ValueType::Int, 2, 4,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            const QString name = call.arguments.at(0).referenceName;
            const qint64 first = intArgument(call, 1);
            const qint64 value = call.arguments.size() > 2 ? intArgument(call, 2) : 1;
            const qint64 length = call.arguments.size() > 3 ? intArgument(call, 3) : 1;
            const int capacity = runtime.variables.arrayCapacity ? runtime.variables.arrayCapacity(name) : 0;
            if (name.isEmpty() || first < 0 || length < 0 || first + length > static_cast<qint64>(capacity) * 64) { out = integer(-1); return true; }
            for (qint64 bit = first; bit < first + length; ++bit) {
                const int index = int(bit / 64);
                quint64 word = static_cast<quint64>(runtime.variables.readInt(name, index));
                const quint64 mask = quint64(1) << (bit % 64);
                if (value) word |= mask; else word &= ~mask;
                runtime.variables.writeInt(name, index, static_cast<qint64>(word));
            }
            out = integer(1);
            return true;
        });
    registrar.registerExpression(QStringLiteral("BITTOGGLE"), ValueType::Int, 2, 2,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            const QString name = call.arguments.at(0).referenceName;
            const qint64 bit = intArgument(call, 1);
            const int capacity = runtime.variables.arrayCapacity ? runtime.variables.arrayCapacity(name) : 0;
            if (name.isEmpty() || bit < 0 || bit >= static_cast<qint64>(capacity) * 64) { out = integer(-1); return true; }
            const int index = int(bit / 64);
            quint64 word = static_cast<quint64>(runtime.variables.readInt(name, index));
            word ^= quint64(1) << (bit % 64);
            runtime.variables.writeInt(name, index, static_cast<qint64>(word));
            out = integer(1);
            return true;
        });
    registrar.registerExpression(QStringLiteral("BITINDEXOFFIRST"), ValueType::Int, 1, 2,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            const QString name = call.arguments.at(0).referenceName;
            const qint64 wanted = call.arguments.size() > 1 ? intArgument(call, 1) : 1;
            const int capacity = runtime.variables.arrayCapacity ? runtime.variables.arrayCapacity(name) : 0;
            for (qint64 bit = 0; bit < static_cast<qint64>(capacity) * 64; ++bit) {
                const qint64 word = runtime.variables.readInt(name, int(bit / 64));
                if (((static_cast<quint64>(word) >> (bit % 64)) & 1U) == (wanted != 0)) { out = integer(bit); return true; }
            }
            out = integer(-1);
            return true;
        });
}
}

void registerSkExtensions(emuera::extension::Registrar& registrar)
{
    registerMath(registrar);
    registerMapSk(registrar);
    registerBitArray(registrar);
}
