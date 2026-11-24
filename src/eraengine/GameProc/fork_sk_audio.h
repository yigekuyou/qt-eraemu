/*
 * emuera — SK audio v1 command registration.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include "../ExtensionApi/extension_api.h"

namespace SkAudio {

enum class Command { Play, Control, Query, Bus, BusQuery, Duck };

constexpr qint64 unavailable(Command command)
{
    switch (command) {
    case Command::Play: return 0;
    case Command::Query: return -1;
    default: return -2;
    }
}

// The ABI adapter supplies the session's audio command service. The registration
// uses evaluated operands, preserving omitted slots for the command's defaults.
template <typename Dispatch>
void registerExpressions(emuera::extension::Registrar& registrar, Dispatch dispatch)
{
    using namespace emuera::extension;
    const auto add = [&](Command command, const QString& operation, int min, int max,
                         const QString& pattern) {
        registrar.registerCompoundExpression({operation, QStringLiteral("AUDIO_"), {}}, ValueType::Int, min, max,
            [dispatch, command](const Call& call, Runtime& runtime, QVariant& out) {
                QList<QVariant> args;
                args.reserve(call.arguments.size());
                for (const Argument& arg : call.arguments) {
                    if (!arg.stringLiteral && arg.raw == QLatin1String(",")) continue;
                    args.append(arg.omitted ? QVariant{} : arg.value);
                }
                out = QVariant::fromValue<qint64>(dispatch(runtime, command, args));
                return true;
            }, {pattern, {}});
    };
    add(Command::Play,     QStringLiteral("PLAY"),      5, 12, QStringLiteral("ssiiiiiiiii?"));
    add(Command::Control,  QStringLiteral("CTL"),       4,  6, QStringLiteral("ii?iis"));
    add(Command::Query,    QStringLiteral("QUERY"),     2,  2, QStringLiteral("ii"));
    add(Command::Bus,      QStringLiteral("BUS"),       4,  4, QStringLiteral("siii"));
    add(Command::BusQuery, QStringLiteral("BUS_QUERY"), 2,  2, QStringLiteral("si"));
    add(Command::Duck,     QStringLiteral("DUCK"),      3,  5, QStringLiteral("ssiii"));
}

} // namespace SkAudio
