/*
 * emuera - Skia/SK extension family implemented on the public extension ABI.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "ast/word.h"
#include "fork_sk.h"
#include "fork_sk_audio.h"
#include "fork_sk_csv.h"
#include "fork_sk_graphics.h"
#include "fork_sk_method.h"
#include "extension_ast_adapter.h"

#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>

#include <QRegularExpression>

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

int argumentCount(const Call& call)
{
    int count = 0;
    for (const auto& argument : call.arguments)
        if (argument.stringLiteral || argument.raw != QLatin1String(",")) ++count;
    return count;
}

const emuera::extension::Argument& argumentAt(const Call& call, int index)
{
    int logicalIndex = 0;
    for (const auto& argument : call.arguments) {
        if (!argument.stringLiteral && !argument.raw.isEmpty()
            && argument.raw == QLatin1String(",")) continue;
        if (logicalIndex++ == index) return argument;
    }
    throw std::runtime_error("SK extension argument is missing");
}

QString stringArgument(const Call& call, int index)
{
    return argumentAt(call, index).value.toString();
}

qint64 intArgument(const Call& call, int index)
{
    const auto& value = argumentAt(call, index).value;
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
    // .NET custom fixed-point masks use `0` for required digits.
    static const QRegularExpression zeroMask(QStringLiteral(R"(\A(0+)(?:\.(0+))?\z)"));
    const auto match = zeroMask.match(option);
    if (match.hasMatch()) {
        const int precision = static_cast<int>(match.capturedLength(2));
        QString result = QString::number(value, 'f', precision);
        if (std::isfinite(value)) {
            const qsizetype offset = result.startsWith(QLatin1Char('-')) ? 1 : 0;
            const qsizetype point = result.indexOf(QLatin1Char('.'));
            const qsizetype digits = (point < 0 ? result.size() : point) - offset;
            if (digits < match.capturedLength(1))
                result.insert(offset, QString(match.capturedLength(1) - digits, QLatin1Char('0')));
        }
        return result;
    }
    throw std::runtime_error("Unsupported TOSTRF format");
}

enum class MapMatchMode { Invalid, KeyContains, KeyPrefix, KeySuffix, ValueContains, ValueEqual, ValueNotEqual };

MapMatchMode mapMatchMode(const QString& mode, bool allowNotEqual)
{
    const QString upper = mode.toUpper();
    if (upper == QLatin1String("KEY_CONTAINS")) return MapMatchMode::KeyContains;
    if (upper == QLatin1String("KEY_PREFIX")) return MapMatchMode::KeyPrefix;
    if (upper == QLatin1String("KEY_SUFFIX")) return MapMatchMode::KeySuffix;
    if (upper == QLatin1String("VAL_CONTAINS")) return MapMatchMode::ValueContains;
    if (upper == QLatin1String("VAL_EQ")) return MapMatchMode::ValueEqual;
    if (allowNotEqual && upper == QLatin1String("VAL_NE")) return MapMatchMode::ValueNotEqual;
    return MapMatchMode::Invalid;
}

bool mapMatch(const QString& key, const QString& value,
              const QString& wanted, MapMatchMode mode)
{
    switch (mode) {
    case MapMatchMode::KeyContains: return key.contains(wanted);
    case MapMatchMode::KeyPrefix: return key.startsWith(wanted);
    case MapMatchMode::KeySuffix: return key.endsWith(wanted);
    case MapMatchMode::ValueContains: return value.contains(wanted);
    case MapMatchMode::ValueEqual: return value == wanted;
    case MapMatchMode::ValueNotEqual: return value != wanted;
    case MapMatchMode::Invalid: return false;
    }
    return false;
}

void registerDynamicEvaluation(emuera::extension::Registrar& registrar)
{
    registrar.registerExpression(QStringLiteral("ARGLEN"), ValueType::Int, 0, 0,
        [](const Call&, Runtime& runtime, QVariant& out) {
            out = integer(runtime.variadicArgumentCount ? runtime.variadicArgumentCount() : 0);
            return true;
        });
    registrar.registerExpression(TypedWordToken{QLatin1String("EVAL"), OperandType::Int}.spelling(), ValueType::Int, 1, 2,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            const qint64 fallback = argumentCount(call) > 1 ? intArgument(call, 1) : 0;
            if (!runtime.evaluateExpression) { out = integer(fallback); return true; }
            QString error;
            const QVariant value = runtime.evaluateExpression(stringArgument(call, 0), error);
            if (!error.isEmpty() || !value.isValid() || value.typeId() == QMetaType::QString) {
                out = integer(fallback);
                return true;
            }
            out = integer(value.toLongLong());
            return true;
        });
    registrar.registerExpression(TypedWordToken{QLatin1String("EVAL"), OperandType::Float}.spelling(), ValueType::Float, 1, 2,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            const double fallback = argumentCount(call) > 1 ? argumentAt(call, 1).value.toDouble() : 0.0;
            if (!runtime.evaluateExpression) { out = QVariant(fallback); return true; }
            QString error;
            const QVariant value = runtime.evaluateExpression(stringArgument(call, 0), error);
            if (!error.isEmpty() || !value.isValid() || value.typeId() == QMetaType::QString) {
                out = QVariant(fallback);
                return true;
            }
            out = QVariant(value.toDouble());
            return true;
        });
    registrar.registerExpression(TypedWordToken{QLatin1String("EVAL"), OperandType::Str}.spelling(), ValueType::Str, 1, 2,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            const QString fallback = argumentCount(call) > 1 ? stringArgument(call, 1) : QString();
            if (!runtime.evaluateExpression) { out = fallback; return true; }
            QString error;
            const QVariant value = runtime.evaluateExpression(stringArgument(call, 0), error);
            if (!error.isEmpty() || !value.isValid() || value.typeId() != QMetaType::QString) {
                out = fallback;
                return true;
            }
            out = value.toString();
            return true;
        });
}

void registerVariableFunctions(emuera::extension::Registrar& registrar)
{
    registrar.registerExpression(TypedWordToken{QLatin1String("GETVAR"), OperandType::Float}.spelling(), ValueType::Float, 1, 1,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            const QString name = stringArgument(call, 0);
            if (runtime.isFloatVariable && !runtime.isFloatVariable(name))
                throw std::runtime_error("GETVARF requires a floating-point variable");
            if (!runtime.variables.readFloat)
                throw std::runtime_error("GETVARF floating-point storage is unavailable");
            out = QVariant(runtime.variables.readFloat(name, 0));
            return true;
        });

}

void registerMatchAll(emuera::extension::Registrar& registrar)
{
    const auto registerSearch = [&registrar](const QString& name, bool named) {
        registrar.registerExpression(name, ValueType::Int, 2, 5,
            [named](const Call& call, Runtime& runtime, QVariant& out) {
                const QString arrayName = named ? stringArgument(call, 0)
                                                : argumentAt(call, 0).referenceName;
                if (arrayName.isEmpty() || !runtime.variables.arrayCapacity)
                    throw std::runtime_error("MATCHALL requires an array variable");
                const int capacity = runtime.variables.arrayCapacity(arrayName);
                const qint64 wanted = argumentAt(call, 1).value.toLongLong();
                const int begin = argumentCount(call) > 2 ? intArgument(call, 2) : 0;
                const int end = argumentCount(call) > 3 ? intArgument(call, 3) : capacity;
                const int first = qBound(0, begin, capacity);
                const int last = qBound(first, end, capacity);
                const QString output = argumentCount(call) > 4
                    ? argumentAt(call, 4).referenceName : QString();
                const int outputCapacity = output.isEmpty() ? 0 : runtime.variables.arrayCapacity(output);
                int matches = 0;
                int written = 0;
                for (int index = first; index < last; ++index) {
                    bool equal = false;
                    const QVariant sample = argumentAt(call, 1).value;
                    if (sample.typeId() == QMetaType::Double && runtime.variables.readFloat)
                        equal = runtime.variables.readFloat(arrayName, index) == sample.toDouble();
                    else if (sample.typeId() == QMetaType::QString && runtime.variables.readString)
                        equal = runtime.variables.readString(arrayName, index) == sample.toString();
                    else if (runtime.variables.readInt)
                        equal = runtime.variables.readInt(arrayName, index) == wanted;
                    if (!equal) continue;
                    ++matches;
                    if (!output.isEmpty() && written < outputCapacity && runtime.variables.writeInt)
                        runtime.variables.writeInt(output, written++, index);
                }
                out = integer(matches);
                return true;
            }, named ? emuera::extension::ArgumentShape{"sa", "saiiw"}
                    : emuera::extension::ArgumentShape{"va", "vaiiw"});
    };
    registerSearch(QStringLiteral("MATCHALL"), false);
    registerSearch(QStringLiteral("MATCHALLEX"), true);
}

void registerMath(emuera::extension::Registrar& registrar)
{
    const auto unary = [&registrar](const QString& name, double (*fn)(double), bool unitDomain = false) {
        registrar.registerExpression(name, ValueType::Int, 1, 1,
            [fn, unitDomain](const Call& call, Runtime&, QVariant& out) {
                const auto& value = argumentAt(call, 0).value;
                if (unitDomain && !isString(value)) {
                    const double number = value.toDouble();
                    if (!(number >= -1.0 && number <= 1.0))
                        throw std::runtime_error((call.name + QStringLiteral(": argument must be in [-1, 1]")).toStdString());
                }
                out = numericUnary(value, fn);
                return true;
            }, {}, emuera::extension::ResultTypePolicy::NumericPromotion);
    };
    unary(QStringLiteral("SIN"), std::sin);
    unary(QStringLiteral("COS"), std::cos);
    unary(QStringLiteral("TAN"), std::tan);
    unary(QStringLiteral("ASIN"), std::asin, true);
    unary(QStringLiteral("ACOS"), std::acos, true);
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
    registrar.registerExpression(TypedWordToken{QLatin1String("TOSTR"), OperandType::Float}.spelling(), ValueType::Str, 1, 2,
        [](const Call& call, Runtime&, QVariant& out) {
            out = formatFloat(argumentAt(call, 0).value.toDouble(),
                              argumentCount(call) == 2 ? stringArgument(call, 1) : QString());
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
            const auto mode = mapMatchMode(stringArgument(call, 2), false);
            if (mode == MapMatchMode::Invalid || !runtime.map.exists || !runtime.map.exists(map)) {
                if (runtime.setResult) runtime.setResult(integer(0), false);
                out = QString(); return true;
            }
            const QString wanted = stringArgument(call, 1);
            QStringList hits;
            for (const QString& key : runtime.map.keys(map))
                if (mapMatch(key, runtime.map.get(map, key), wanted, mode))
                    hits.append(key);
            if (runtime.setResult) runtime.setResult(integer(hits.size()), false);
            out = hits.join(QLatin1Char(','));
            return true;
        });
    registrar.registerExpression(QStringLiteral("MAP_REMOVEIF"), ValueType::Int, 3, 3,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            const QString map = stringArgument(call, 0);
            const auto mode = mapMatchMode(stringArgument(call, 2), true);
            if (mode == MapMatchMode::Invalid) {
                out = integer(-1); return true;
            }
            if (!runtime.map.exists || !runtime.map.exists(map)) {
                out = integer(0); return true;
            }
            const QString wanted = stringArgument(call, 1);
            QStringList remove;
            for (const QString& key : runtime.map.keys(map))
                if (mapMatch(key, runtime.map.get(map, key), wanted, mode)) remove.append(key);
            for (const QString& key : remove) runtime.map.remove(map, key);
            out = integer(remove.size());
            return true;
        });
    registrar.registerExpression(QStringLiteral("MAP_TOSTRING"), ValueType::Str, 1, 3,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            const QString map = stringArgument(call, 0);
            const QString sep = argumentCount(call) > 1 ? stringArgument(call, 1) : QStringLiteral(",");
            const QString kv = argumentCount(call) > 2 ? stringArgument(call, 2) : QStringLiteral("=");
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
            const QString sep = argumentCount(call) > 2 ? stringArgument(call, 2) : QStringLiteral(",");
            const QString kv = argumentCount(call) > 3 ? stringArgument(call, 3) : QStringLiteral("=");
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
            if (argumentCount(call) == 1) { out = items.join(QLatin1Char(',')); return true; }
            const int flag = argumentCount(call) == 2 ? 1 : 2;
            if (intArgument(call, flag) == 0) { out = QString(); return true; }
            const QString target = argumentCount(call) == 2 ? QStringLiteral("RESULTS") : argumentAt(call, 1).referenceName;
            const int capacity = runtime.variables.arrayCapacity ? runtime.variables.arrayCapacity(target) : 0;
            const int count = capacity > 0 ? qMin(capacity, items.size()) : items.size();
            for (int i = 0; i < count; ++i) if (runtime.variables.writeString) runtime.variables.writeString(target, i, items.at(i));
            if (runtime.setResult) runtime.setResult(integer(items.size()), false);
            out = argumentCount(call) == 2 && !items.isEmpty() ? QVariant(items.first()) : QVariant(QString());
            return true;
        });
}

qint64 layerInteger(const Call& call, int index, qint64 fallback = 0)
{
    if (index >= call.arguments.size() || call.arguments.at(index).omitted) return fallback;
    const QVariant& value = call.arguments.at(index).value;
    if (value.typeId() != QMetaType::LongLong && value.typeId() != QMetaType::Int)
        throw std::runtime_error("Image layer argument must be an integer");
    return value.toLongLong();
}

void registerImageLayers(emuera::extension::Registrar& registrar)
{
    for (const bool lineRelative : {false, true}) {
        registrar.registerStatement(lineRelative ? QStringLiteral("SETIMAGELAYERL") : QStringLiteral("SETIMAGELAYER"),
            [lineRelative](const Call& call, Runtime& runtime) {
                if (call.arguments.size() < 2 || call.arguments.size() > (lineRelative ? 8 : 9)
                    || call.arguments[0].value.typeId() != QMetaType::QString || call.arguments[1].omitted)
                    throw std::runtime_error("SETIMAGELAYER requires a sprite name and depth");
                emuera::extension::ImageLayer layer;
                layer.sprite = call.arguments[0].value.toString();
                layer.depth = layerInteger(call, 1);
                layer.x = static_cast<int>(layerInteger(call, 2));
                layer.y = static_cast<int>(layerInteger(call, 3));
                layer.width = static_cast<int>(layerInteger(call, 4));
                layer.height = static_cast<int>(layerInteger(call, 5));
                layer.opacity = static_cast<int>(qBound(qint64{0}, layerInteger(call, 6, 255), qint64{255}));
                if (const auto matrix = call.arguments.value(7).readColorMatrix) layer.colorMatrix = matrix();
                layer.followScroll = lineRelative || layerInteger(call, 8) != 0;
                layer.lineRelative = lineRelative;
                if (runtime.rendering.addImageLayer) runtime.rendering.addImageLayer(layer);
                return true;
            });
    }
    registrar.registerStatement(QStringLiteral("CLEARIMAGELAYER"),
        [](const Call& call, Runtime& runtime) {
            if (call.arguments.size() != 1 || call.arguments[0].omitted)
                throw std::runtime_error("CLEARIMAGELAYER requires one depth");
            if (runtime.rendering.clearImageLayers) runtime.rendering.clearImageLayers(layerInteger(call, 0));
            return true;
        });
    registrar.registerStatement(QStringLiteral("CLEARIMAGELAYER_ALL"),
        [](const Call& call, Runtime& runtime) {
            if (!call.arguments.isEmpty()) throw std::runtime_error("CLEARIMAGELAYER_ALL takes no arguments");
            if (runtime.rendering.clearImageLayers) runtime.rendering.clearImageLayers(std::nullopt);
            return true;
        });
    registrar.registerExpression(QStringLiteral("EXISTSIMAGELAYER"), ValueType::Int, 1, 1,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            out = integer(runtime.rendering.hasImageLayer && runtime.rendering.hasImageLayer(intArgument(call, 0)));
            return true;
        }, {"i", {}});
    registrar.registerExpression(QStringLiteral("GETLINEY"), ValueType::Int, 1, 1,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            const qint64 line = intArgument(call, 0);
            if (line < 0) throw std::runtime_error("GETLINEY line number cannot be negative");
            out = integer(runtime.rendering.lineY ? runtime.rendering.lineY(line) : 0);
            return true;
        }, {"i", {}});
}

void registerAudio(emuera::extension::Registrar& registrar)
{
    SkAudio::registerExpressions(registrar,
        [](Runtime& runtime, SkAudio::Command command, const QList<QVariant>& args) {
            return runtime.audio.skCommand ? runtime.audio.skCommand(command, args) : SkAudio::unavailable(command);
        });
    registrar.registerExpression(QStringLiteral("SOUNDCONTROL"), ValueType::Int, 2, 4,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            const int channel = static_cast<int>(intArgument(call, 0));
            const int action = static_cast<int>(intArgument(call, 1));
            const int speed = argumentCount(call) > 2 ? static_cast<int>(intArgument(call, 2)) : 100;
            const bool preservePitch = argumentCount(call) <= 3 || intArgument(call, 3) != 0;
            out = integer(runtime.audio.controlSound
                ? runtime.audio.controlSound(channel, action, speed, preservePitch) : -1);
            return true;
        });
    registrar.registerExpression(QStringLiteral("BGMCONTROL"), ValueType::Int, 1, 3,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            const int action = static_cast<int>(intArgument(call, 0));
            const int speed = argumentCount(call) > 1 ? static_cast<int>(intArgument(call, 1)) : 100;
            const bool preservePitch = argumentCount(call) <= 2 || intArgument(call, 2) != 0;
            out = integer(runtime.audio.controlBgm
                ? runtime.audio.controlBgm(action, speed, preservePitch) : -1);
            return true;
        });
    registrar.registerExpression(QStringLiteral("GETSOUNDORBGMINFO"), ValueType::Int, 1, 2,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            const int channel = static_cast<int>(intArgument(call, 0));
            const int infoType = argumentCount(call) > 1 ? static_cast<int>(intArgument(call, 1)) : 0;
            if (infoType == 0) {
                for (int i = 1; i <= 5; ++i)
                    if (runtime.setResultAt)
                        runtime.setResultAt(i - 1, integer(runtime.audio.channelInfo
                            ? runtime.audio.channelInfo(channel, i) : -1), false);
                out = integer(runtime.audio.channelInfo
                    ? runtime.audio.channelInfo(channel, 1) : -1);
                return true;
            }
            out = integer(runtime.audio.channelInfo
                ? runtime.audio.channelInfo(channel, infoType) : -1);
            return true;
        });
    registrar.registerExpression(QStringLiteral("ISPLAYINGSOUND"), ValueType::Int, 0, 1,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            const int channel = argumentCount(call) == 0 ? -1 : static_cast<int>(intArgument(call, 0));
            out = integer(runtime.audio.isPlayingSound
                ? runtime.audio.isPlayingSound(channel) : -1);
            return true;
        });
    registrar.registerExpression(QStringLiteral("ISPLAYINGBGM"), ValueType::Int, 0, 0,
        [](const Call&, Runtime& runtime, QVariant& out) {
            out = integer(runtime.audio.isPlayingBgm ? runtime.audio.isPlayingBgm() : 0);
            return true;
        });
}

void registerInput(emuera::extension::Registrar& registrar)
{
    const auto registerMacroToggle = [&](const QString& name, bool enabled) {
        registrar.registerExpression(name, ValueType::Int, 0, 0,
            [enabled](const Call&, Runtime& runtime, QVariant& out) {
                if (runtime.setInputMacroEnabled) runtime.setInputMacroEnabled(enabled);
                out = integer(0);
                return true;
            });
    };
    registerMacroToggle(QStringLiteral("DISABLE_INPUT_MACRO"), false);
    registerMacroToggle(QStringLiteral("ENABLE_INPUT_MACRO"), true);

    registrar.registerExpression(QStringLiteral("SEQUENCEINPUT"), ValueType::Int, 1, 1,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            if (runtime.sequenceInput) runtime.sequenceInput(stringArgument(call, 0));
            out = integer(0);
            return true;
        }, {QStringLiteral("s"), {}});
}

void registerRendering(emuera::extension::Registrar& registrar)
{
    registrar.registerExpression(QStringLiteral("GETANIMETIMER"), ValueType::Int, 0, 0,
        [](const Call&, Runtime& runtime, QVariant& out) {
            out = integer(runtime.animeTimer ? runtime.animeTimer() : 0);
            return true;
        });

    registrar.registerStatement(QStringLiteral("BITMAP_CACHE_ENABLE"),
        [](const Call& call, Runtime& runtime) {
            if (argumentCount(call) != 1) throw std::runtime_error("BITMAP_CACHE_ENABLE requires one integer");
            if (runtime.rendering.setBitmapCacheEnabled)
                runtime.rendering.setBitmapCacheEnabled(call.arguments.first().value.toLongLong() != 0);
            return true;
        });

    registrar.registerStatement(QStringLiteral("TEXT_BGC_ON"),
        [](const Call& call, Runtime& runtime) {
            if (argumentCount(call) != 4) throw std::runtime_error("TEXT_BGC_ON requires R,G,B,Alpha%");
            const int r = qBound(0, int(intArgument(call, 0)), 255);
            const int g = qBound(0, int(intArgument(call, 1)), 255);
            const int b = qBound(0, int(intArgument(call, 2)), 255);
            const int a = qBound(0, int(intArgument(call, 3)), 100);
            if (runtime.rendering.setTextBackground)
                runtime.rendering.setTextBackground(QColor(r, g, b, a * 255 / 100));
            return true;
        });
    registrar.registerStatement(QStringLiteral("TEXT_BGC_OFF"),
        [](const Call&, Runtime& runtime) {
            if (runtime.rendering.clearTextBackground) runtime.rendering.clearTextBackground();
            return true;
        });

    registrar.registerExpression(QStringLiteral("SET_TEXT_DRAWING_MODE"), ValueType::Int, 1, 1,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            const int mode = int(call.arguments.first().value.toLongLong());
            const bool valid = mode == 1 || mode == 3;
            if (valid && runtime.rendering.setTextDrawingMode) runtime.rendering.setTextDrawingMode(mode);
            out = integer(valid ? 1 : 0);
            return true;
        });
    registrar.registerExpression(QStringLiteral("GET_TEXT_DRAWING_MODE"), ValueType::Int, 0, 0,
        [](const Call&, Runtime& runtime, QVariant& out) {
            out = integer(runtime.rendering.textDrawingMode ? runtime.rendering.textDrawingMode() : 3);
            return true;
        });
    registrar.registerExpression(QStringLiteral("SET_SKIA_QUALITY"), ValueType::Int, 1, 3,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            const int quality = int(argumentAt(call, 0).value.toLongLong());
            const int hinting = argumentCount(call) > 1 ? int(argumentAt(call, 1).value.toLongLong()) : -1;
            const int edging = argumentCount(call) > 2 ? int(argumentAt(call, 2).value.toLongLong()) : -1;
            const bool valid = quality >= 0 && quality <= 3
                && (hinting < 0 || hinting <= 3) && (edging < 0 || edging <= 2);
            if (valid && runtime.rendering.setSkiaQuality)
                runtime.rendering.setSkiaQuality(quality, hinting, edging);
            out = integer(valid ? 1 : 0);
            return true;
        });
    registrar.registerExpression(QStringLiteral("GET_SKIA_QUALITY"), ValueType::Int, 1, 1,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            const int type = int(call.arguments.first().value.toLongLong());
            out = integer(runtime.rendering.skiaQuality ? runtime.rendering.skiaQuality(type) : -1);
            return true;
        });
    registrar.registerExpression(QStringLiteral("STRICT_FONT_FALLBACK"), ValueType::Int, 1, 1,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            const bool enabled = call.arguments.first().value.toLongLong() != 0;
            if (runtime.rendering.setStrictFontFallback) runtime.rendering.setStrictFontFallback(enabled);
            out = integer(enabled ? 1 : 0);
            return true;
        });
}

void registerBitArray(emuera::extension::Registrar& registrar)
{
    registrar.registerExpression(QStringLiteral("BITGET"), ValueType::Int, 2, 2,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            const QString name = argumentAt(call, 0).referenceName;
            const qint64 bit = intArgument(call, 1);
            const int capacity = runtime.variables.arrayCapacity ? runtime.variables.arrayCapacity(name) : 0;
            if (name.isEmpty() || bit < 0 || bit >= static_cast<qint64>(capacity) * 64) { out = integer(-1); return true; }
            const qint64 word = runtime.variables.readInt ? runtime.variables.readInt(name, int(bit / 64)) : 0;
            out = integer((static_cast<quint64>(word) >> (bit % 64)) & 1U);
            return true;
        });
    registrar.registerExpression(QStringLiteral("BITSET"), ValueType::Int, 2, 4,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            const QString name = argumentAt(call, 0).referenceName;
            const qint64 first = intArgument(call, 1);
            const qint64 value = argumentCount(call) > 2 ? intArgument(call, 2) : 1;
            const qint64 length = argumentCount(call) > 3 ? intArgument(call, 3) : 1;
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
            const QString name = argumentAt(call, 0).referenceName;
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
            const QString name = argumentAt(call, 0).referenceName;
            const qint64 wanted = argumentCount(call) > 1 ? intArgument(call, 1) : 1;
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

void registerSkExtensions(emuera::extension::Registrar& registrar, ExtensionAstAdapter& ast)
{
    // These commands transfer control in ScriptRunner. Their spellings are
    // derived from the same prefix/keyword/suffix structure as the AST token.
    for (const auto prefix : {QLatin1String(""), QLatin1String("TRY"), QLatin1String("TRYC")}) {
        for (const auto keyword : {QLatin1String("CALL"), QLatin1String("JUMP")}) {
            ast.declareStatement(QString(prefix) + keyword + QLatin1String("STR"));
        }
    }
    registerSkGraphicsExtensions(registrar);
    ast.declareVariable(TypedWordToken{QLatin1String("RESULT"), OperandType::Float}.spelling(), OperandType::Float);
    registerSkMethodExtensions(registrar);
    registerDynamicEvaluation(registrar);
    registerVariableFunctions(registrar);
    registerMatchAll(registrar);
    registerMath(registrar);
    registerAudio(registrar);
    registerSkCsvExtensions(registrar);
    registerImageLayers(registrar);
    registerMapSk(registrar);
    registerBitArray(registrar);
    registerRendering(registrar);
    registerInput(registrar);
}
