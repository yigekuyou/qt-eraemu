/*
 * emuera - SK character CSV reverse lookup on the public extension API.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include "ExtensionApi/extension_api.h"

#include <stdexcept>

inline void registerSkCsvExtensions(emuera::extension::Registrar& registrar)
{
    using namespace emuera::extension;

    // The extension dispatcher also invokes registered expressions as commands
    // and writes their integer return value to RESULT.
    for (const QString& field : {QStringLiteral("NAME"), QStringLiteral("CALLNAME"),
                                 QStringLiteral("NICKNAME"), QStringLiteral("MASTERNAME")}) {
        registrar.registerExpression(QStringLiteral("GETCSVNOBY") + field,
            ValueType::Int, 1, 1,
            [field](const Call& call, Runtime& runtime, QVariant& out) {
                if (call.arguments.size() != 1 || call.arguments.front().value.typeId() != QMetaType::QString)
                    throw std::runtime_error("GETCSVNOBY requires one string argument");
                const QString name = call.arguments.front().value.toString();
                out = QVariant::fromValue<qint64>(runtime.csvNoByName ? runtime.csvNoByName(field, name) : -1);
                return true;
            }, {"s", {}});
    }
}
