// SPDX-License-Identifier: GPL-3.0-or-later
// fork_qt —— Qt 移植专有的扩展。
#include "fork_qt.h"

#include <QElapsedTimer>
#include <stdexcept>

namespace {
qint64 integer(const QVariant& value) {
    if (!value.isValid() || value.typeId() == QMetaType::QString)
        throw std::runtime_error("ARGB color arguments must be integer expressions");
    bool ok = false;
    const qint64 result = value.toLongLong(&ok);
    if (!ok) throw std::runtime_error("Invalid ARGB integer");
    return result;
}

quint32 argb(const QList<QVariant>& values) {
    if (values.size() == 1) {
        const qint64 packed = integer(values.first());
        if (packed < 0 || packed > 0xffffffffLL)
            throw std::runtime_error("ARGB color must be in 0..0xFFFFFFFF");
        return static_cast<quint32>(packed);
    }
    if (values.size() != 4)
        throw std::runtime_error("ARGB color requires one packed value or four A,R,G,B components");
    quint32 result = 0;
    for (const QVariant& value : values) {
        const qint64 component = integer(value);
        if (component < 0 || component > 255)
            throw std::runtime_error("ARGB components must be in 0..255");
        result = (result << 8) | static_cast<quint32>(component);
    }
    return result;
}
} // namespace

void registerQtExtensions(emuera::extension::Registrar& registry,
                          emuera::extension::Runtime&) {
    registry.registerStatement(QStringLiteral("QTGETTIMEUS"),
        [](const emuera::extension::Call& call, emuera::extension::Runtime& runtime) {
            if (!call.arguments.isEmpty())
                throw std::runtime_error("QTGETTIMEUS takes no arguments");
            static const QElapsedTimer clock = [] {
                QElapsedTimer timer;
                timer.start();
                return timer;
            }();
            runtime.setResult(QVariant::fromValue<qint64>(clock.nsecsElapsed() / 1000), false);
            return true;
        });

    for (const bool background : {false, true}) {
        const QString setter = background ? QStringLiteral("SETBGCOLORARGB") : QStringLiteral("SETCOLORARGB");
        registry.registerStatement(setter,
            [background](const emuera::extension::Call& call,
                         emuera::extension::Runtime& runtime) {
                try {
                    QList<QVariant> values;
                    bool fieldEmpty = true;
                    for (const auto& argument : call.arguments) {
                        if (!argument.stringLiteral && argument.raw == QLatin1String(",")) {
                            if (fieldEmpty) throw std::runtime_error("ARGB component cannot be omitted");
                            fieldEmpty = true;
                            continue;
                        }
                        if (argument.omitted || !argument.evaluate)
                            throw std::runtime_error("ARGB argument requires a load-time expression");
                        values.append(runtime.evaluate(argument));
                        fieldEmpty = false;
                    }
                    if (fieldEmpty && !call.arguments.isEmpty())
                        throw std::runtime_error("ARGB component cannot be omitted");
                    if (!runtime.setConsoleArgb)
                        throw std::runtime_error("ARGB console service unavailable");
                    runtime.setConsoleArgb(background, argb(values));
                    return true;
                } catch (const std::exception& error) {
                    const QString message = call.name + QStringLiteral(" (")
                        + call.location + QStringLiteral("): ")
                        + QString::fromUtf8(error.what());
                    throw std::runtime_error(message.toStdString());
                }
            });

        const QString getter = background ? QStringLiteral("GETBGCOLORARGB") : QStringLiteral("GETCOLORARGB");
        registry.registerExpression(getter, emuera::extension::ValueType::Int, 0, 0,
            [background](const emuera::extension::Call& call,
                         emuera::extension::Runtime& runtime, QVariant& out) {
                if (!call.arguments.isEmpty())
                    throw std::runtime_error("ARGB color getter takes no arguments");
                if (!runtime.consoleArgb)
                    throw std::runtime_error("ARGB console service unavailable");
                out = QVariant::fromValue<qint64>(runtime.consoleArgb(background));
                return true;
            });
    }
}
