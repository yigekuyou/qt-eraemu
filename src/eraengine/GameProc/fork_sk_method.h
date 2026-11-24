/*
 * emuera - SK dynamic method lookup on the public extension API.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include "ast/word.h"
#include "ExtensionApi/extension_api.h"

#include <stdexcept>

inline void registerSkMethodExtensions(emuera::extension::Registrar& registrar)
{
    using namespace emuera::extension;

    // The dispatcher also accepts this expression as a command and writes RESULTF.
    registrar.registerExpression(TypedWordToken{QLatin1String("GETMETH"), OperandType::Float}.spelling(), ValueType::Float, 1, -1,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            if (call.arguments.isEmpty() || call.arguments.front().value.typeId() != QMetaType::QString)
                throw std::runtime_error("GETMETHF requires a string method name");
            if (!runtime.invokeUserMethod)
                throw std::runtime_error("GETMETHF requires a script method host");

            const QString name = call.arguments.front().value.toString();
            if (const auto result = runtime.invokeUserMethod(name, ValueType::Float, 2)) {
                if (!result->isValid())
                    throw std::runtime_error("GETMETHF method evaluation failed");
                // A #FUNCTIONF with no return expression uses the typed zero.
                out = QVariant(result->typeId() == QMetaType::Double ? result->toDouble() : 0.0);
                return true;
            }

            if (call.arguments.size() < 2 || call.arguments.at(1).omitted)
                throw std::runtime_error(QStringLiteral("GETMETHF could not find method %1").arg(name).toStdString());
            const Argument& fallback = call.arguments.at(1);
            const QVariant value = fallback.evaluate ? fallback.evaluate() : fallback.value;
            if (!value.isValid())
                throw std::runtime_error("GETMETHF fallback evaluation failed");
            if (value.typeId() != QMetaType::Double)
                throw std::runtime_error("GETMETHF fallback must be a float");
            out = value;
            return true;
        }, {QStringLiteral("s~"), {}});
}
