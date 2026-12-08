/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include <QHash>
#include <QString>
#include <QStringView>
#include <optional>

namespace SkAudio {

// Symbolic ERB constants published in the SK audio reference.
[[nodiscard]] inline std::optional<qint64> constant(QStringView name)
{
    if (!name.startsWith(QLatin1String("AUDIO_"), Qt::CaseInsensitive)) return std::nullopt;
    static const QHash<QString, qint64> values{
        {QStringLiteral("AUDIO_BQF_DUCK_DB"), 3},
        {QStringLiteral("AUDIO_BQF_EFFECTIVE_VOLUME"), 1},
        {QStringLiteral("AUDIO_BQF_MUTE"), 2},
        {QStringLiteral("AUDIO_BQF_VOICES"), 4},
        {QStringLiteral("AUDIO_BQF_VOLUME"), 0},
        {QStringLiteral("AUDIO_BUSOP_MUTE"), 1},
        {QStringLiteral("AUDIO_BUSOP_STOP_ALL"), 2},
        {QStringLiteral("AUDIO_BUSOP_VOLUME"), 0},
        {QStringLiteral("AUDIO_BUS_BGM"), 1},
        {QStringLiteral("AUDIO_BUS_MASTER"), 0},
        {QStringLiteral("AUDIO_BUS_SE"), 2},
        {QStringLiteral("AUDIO_BUS_VOICE"), 3},
        {QStringLiteral("AUDIO_FLAG_IF_CHANGED"), 2},
        {QStringLiteral("AUDIO_FLAG_STEAL_NONE"), 1},
        {QStringLiteral("AUDIO_OP_FADE"), 5},
        {QStringLiteral("AUDIO_OP_LOOP"), 8},
        {QStringLiteral("AUDIO_OP_PAUSE"), 1},
        {QStringLiteral("AUDIO_OP_PRIORITY"), 7},
        {QStringLiteral("AUDIO_OP_RATE"), 6},
        {QStringLiteral("AUDIO_OP_RESUME"), 2},
        {QStringLiteral("AUDIO_OP_SEEK"), 3},
        {QStringLiteral("AUDIO_OP_STOP"), 0},
        {QStringLiteral("AUDIO_OP_VOLUME"), 4},
        {QStringLiteral("AUDIO_QF_BUS"), 10},
        {QStringLiteral("AUDIO_QF_DUR"), 2},
        {QStringLiteral("AUDIO_QF_EFFECTIVE_VOLUME"), 5},
        {QStringLiteral("AUDIO_QF_LATENCY"), 9},
        {QStringLiteral("AUDIO_QF_LOOP"), 11},
        {QStringLiteral("AUDIO_QF_PITCH_PRESERVED"), 8},
        {QStringLiteral("AUDIO_QF_POS"), 1},
        {QStringLiteral("AUDIO_QF_PRIORITY"), 6},
        {QStringLiteral("AUDIO_QF_RATE"), 3},
        {QStringLiteral("AUDIO_QF_STATE"), 0},
        {QStringLiteral("AUDIO_QF_STOLEN_BY"), 7},
        {QStringLiteral("AUDIO_QF_VOLUME"), 4},
        {QStringLiteral("AUDIO_STATE_DEFERRED"), 4},
        {QStringLiteral("AUDIO_STATE_ENDED"), 5},
        {QStringLiteral("AUDIO_STATE_FAILED"), 6},
        {QStringLiteral("AUDIO_STATE_PAUSED"), 3},
        {QStringLiteral("AUDIO_STATE_PENDING"), 1},
        {QStringLiteral("AUDIO_STATE_PLAYING"), 2},
        {QStringLiteral("AUDIO_STATE_STOLEN"), 8},
        {QStringLiteral("AUDIO_STATE_STOPPED"), 7},
    };
    const auto it = values.constFind(name.toString().toUpper());
    if (it == values.cend()) return std::nullopt;
    return it.value();
}

} // namespace SkAudio
