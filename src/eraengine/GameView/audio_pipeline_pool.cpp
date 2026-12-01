#include "../GameData/game_paths.h"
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
#include "audio_pipeline_pool.h"
#include "../GameData/file_system_io.h"
#include "../GameProc/fork_sk_audio.h"

#include <QDir>
#include <QFileInfo>

#include <algorithm>
#include <cmath>
#include <limits>

namespace {

// 名称无扩展名时按常见音频格式依次探测（EE 的 Sound 支持 wav/ogg/其它 MF 格式）。
const QStringList& audioSuffixes() {
    static const QStringList kSuffixes = {
        QStringLiteral("wav"), QStringLiteral("ogg"), QStringLiteral("mp3"),
        QStringLiteral("wma"), QStringLiteral("m4a"), QStringLiteral("opus"),
        QStringLiteral("flac"),
    };
    return kSuffixes;
}

int clampVolume(int v) { return qBound(0, v, 100); }   // EE: Math.Clamp(volume, 0, 100)

}  // namespace

AudioPipelinePool::AudioPipelinePool(QObject* parent) : QObject(parent) {
    connect(this, &AudioPipelinePool::stateChanged, this, [this] { ++m_publicationVersion; });
    connect(this, &AudioPipelinePool::volumeChanged, this, [this] { ++m_publicationVersion; });
    connect(this, &AudioPipelinePool::capacityChanged, this, [this] { ++m_publicationVersion; });
    connect(this, &AudioPipelinePool::soundDirectoryChanged, this, [this] { ++m_publicationVersion; });
    m_mixerTimer.setParent(this);
    m_clock.start();
    m_mixerTimer.setInterval(16);
    connect(&m_mixerTimer, &QTimer::timeout, this, &AudioPipelinePool::advanceMixer);
    m_duckRules[Voice][Bgm].db = -12;
}

AudioPipelinePool::Command AudioPipelinePool::publication() const {
    return [version = m_publicationVersion, m_skCapabilities = m_skCapabilities, m_buses = m_buses, m_duckRules = m_duckRules, m_instances = m_instances, m_terminal = m_terminal, m_transportHandles = m_transportHandles, m_lastHandle = m_lastHandle, m_lastTransportToken = m_lastTransportToken, m_clock = m_clock, m_soundPipelines = m_soundPipelines, m_soundDirectory = m_soundDirectory, m_bgm = m_bgm, m_sounds = m_sounds, m_bgmVolume = m_bgmVolume, m_soundVolume = m_soundVolume](AudioPipelinePool& target) {
        if (version <= target.m_appliedPublicationVersion) return;
        target.m_appliedPublicationVersion = version;
        const bool capacity = target.m_soundPipelines != m_soundPipelines;
        target.m_skCapabilities = m_skCapabilities;
        target.m_buses = m_buses;
        target.m_duckRules = m_duckRules;
        target.m_instances = m_instances;
        target.m_terminal = m_terminal;
        target.m_transportHandles = m_transportHandles;
        target.m_lastHandle = m_lastHandle;
        target.m_lastTransportToken = m_lastTransportToken;
        target.m_clock = m_clock;
        target.m_soundPipelines = m_soundPipelines;
        target.m_soundDirectory = m_soundDirectory;
        target.m_bgm = m_bgm;
        target.m_sounds = m_sounds;
        target.m_bgmVolume = m_bgmVolume;
        target.m_soundVolume = m_soundVolume;
        if (capacity) emit target.capacityChanged();
        emit target.stateChanged();
        emit target.volumeChanged();
        emit target.soundDirectoryChanged();
    };
}

int AudioPipelinePool::activeChannels() const {
    int n = m_bgm.playing ? 1 : 0;
    for (const Channel& c : m_sounds)
        if (c.playing) ++n;
    for (const Instance& instance : m_instances)
        if (instance.live()) ++n;
    return n;
}

void AudioPipelinePool::setSoundPipelines(quint32 value) {
    if (m_soundPipelines == value) return;
    // Retire removed playbacks before dropping their tokens.
    for (quint32 ch = m_soundPipelines; ch > value; --ch) stopLegacyChannel(ch);
    m_soundPipelines = value;
    m_sounds.resize(value);
    emit capacityChanged();
    refreshMixer();
    touch();
}

void AudioPipelinePool::setSoundDirectory(const QString& dir) {
    if (m_soundDirectory == dir) return;
    m_soundDirectory = dir;
    emit soundDirectoryChanged();
}

QString AudioPipelinePool::resolveInDirectory(const QString& source) const {
    if (source.isEmpty()) return {};
    QString normalized = source;
    normalized.replace(u'\\', u'/');
    const auto tryOne = [this](const QString& base, const QString& path) -> QString {
        if (m_fileSystem)
            return m_fileSystem->resolveRelativePath(base, path);
        // Standalone users have no injected snapshot; keep the central local
        // resolver as their fallback instead of duplicating case lookup here.
        const QString hit = FileSystem::resolvePathCase(GamePaths::join(base, path));
        const QFileInfo info(hit);
        return info.isFile() ? info.absoluteFilePath() : QString();
    };
    const QFileInfo direct(normalized);
    if (GamePaths::isContent(normalized) || direct.isAbsolute()) {
        if (m_fileSystem) return m_fileSystem->resolvePath(normalized);
        return tryOne({}, normalized);
    }

    // EE searches sound/ first; also accept files in the configured directory
    // itself and its BGM/SE subdirectories. Case variants share one tree lookup.
    static const QStringList kSubdirs = {
        QStringLiteral("sound"), QString(), QStringLiteral("BGM"), QStringLiteral("SE"),
    };
    const bool hasNameSuffix = !QFileInfo(normalized).suffix().isEmpty();
    for (const QString& sub : kSubdirs) {
        if (sub.isEmpty() && m_soundDirectory.isEmpty()) continue;
        const QString relative = sub.isEmpty() ? normalized : sub + QLatin1Char('/') + normalized;
        if (hasNameSuffix) {
            if (const QString hit = tryOne(m_soundDirectory, relative); !hit.isEmpty()) return hit;
        } else {
            for (const QString& ext : audioSuffixes()) {
                if (const QString hit = tryOne(m_soundDirectory, relative + QLatin1Char('.') + ext); !hit.isEmpty())
                    return hit;
            }
        }
    }
    return {};
}

QString AudioPipelinePool::resolveSource(const QString& source) const {
    const QString hit = resolveInDirectory(source);
    // 找不到磁盘文件时原样返回：让 QML 后端自己再报错（留痕），而不是静默丢弃请求。
    return hit.isEmpty() ? source.trimmed() : hit;
}

bool AudioPipelinePool::sourceExists(const QString& source) const {
    return !resolveInDirectory(source).isEmpty();
}

QString AudioPipelinePool::playBgm(const QString& source) {
    const QString resolved = resolveSource(source);
    if (resolved.isEmpty()) return {};
    // 每次 PLAYBGM 都要重新发起（对齐 EE `Sound.play()`：先 stop() 再打开文件）。
    // 同一文件再播 = 从 0:00 重新开始，而不是「当作已在播就忽略」—— 脚本用
    // `PLAYBGM "theme"` 回到标题曲时，期望的是从头播，不是接着上一半。
    startLegacyChannel(kBgmChannel, m_bgm, resolved, /*loops*/ -1);   // EE: repeat=-1
    return resolved;
}

void AudioPipelinePool::stopBgm() {
    if (m_commandSink) { m_commandSink([](AudioPipelinePool& t) { t.stopBgm(); }); return; }
    if (!m_bgm.playing && m_bgm.source.isEmpty()) return;
    stopLegacyChannel(kBgmChannel);
    refreshMixer();
    touch();
}

int AudioPipelinePool::findFreeSoundChannel() const {
    for (int i = 0; i < static_cast<int>(m_sounds.size()); ++i)
        if (!m_sounds.at(i).playing) return i;
    return -1;
}

QString AudioPipelinePool::playSound(const QString& source, int repeat) {
    const QString resolved = resolveSource(source);
    if (resolved.isEmpty()) return {};
    if (m_sounds.empty()) return resolved;   // 没有 SE 管线（audioPipelines=0）：不播
    int slot = findFreeSoundChannel();
    // EE：找不到空闲就用 0 号（覆盖最旧的一条），不报错
    if (slot < 0) slot = 0;
    const quint32 channel = static_cast<quint32>(slot) + 1;
    startLegacyChannel(channel, m_sounds.at(slot), resolved, qMax(1, repeat));
    return resolved;
}

void AudioPipelinePool::stopSounds() {
    for (int i = 0; i < static_cast<int>(m_sounds.size()); ++i) {
        if (!m_sounds.at(i).playing) continue;
        stopLegacyChannel(static_cast<quint32>(i) + 1);
    }
    refreshMixer();
    touch();
}

void AudioPipelinePool::setBgmVolume(int volume) {
    if (m_commandSink) { m_commandSink([volume](AudioPipelinePool& t) { t.setBgmVolume(volume); }); return; }
    const int v = clampVolume(volume);
    if (m_bgmVolume == v) return;
    m_bgmVolume = v;
    m_buses[Bgm].volume = v;
    refreshMixer();
    emit channelVolume(kBgmChannel, v);
    emit volumeChanged();
}

void AudioPipelinePool::setSoundVolume(int volume) {
    if (m_commandSink) { m_commandSink([volume](AudioPipelinePool& t) { t.setSoundVolume(volume); }); return; }
    const int v = clampVolume(volume);
    if (m_soundVolume == v) return;
    m_soundVolume = v;
    m_buses[Se].volume = v;
    refreshMixer();
    for (quint32 ch = 1; ch <= m_soundPipelines; ++ch) emit channelVolume(ch, v);
    emit volumeChanged();
}

void AudioPipelinePool::reportFinished(quint32 channel, const QString& token, bool failed) {
    if (m_commandSink) {
        m_commandSink([channel, token, failed](AudioPipelinePool& t) {
            t.reportFinished(channel, token, failed);
        });
        return;
    }
    // BGM loops indefinitely; only a failure is terminal.
    if ((channel == kBgmChannel && !failed) || !currentLegacyPlayback(channel, token)) return;
    stopLegacyChannel(channel);
    refreshMixer();
    touch();
}

int AudioPipelinePool::controlSound(int channelId, int action, int speed, bool preservePitch) {
    if (channelId < 0 || channelId >= static_cast<int>(m_sounds.size())) return -1;
    if (action < 0 || action > 3) return -2;
    Channel& channel = m_sounds.at(channelId);
    const quint32 qmlChannel = static_cast<quint32>(channelId) + 1;
    if (action == 0 || action == 1) {
        channel.paused = action == 0;
        if (channel.playing) emit channelPause(qmlChannel, channel.token, channel.paused);
    } else if (action == 2) {
        stopLegacyChannel(qmlChannel);
    } else {
        if (speed <= 0) return -2;
        channel.speed = speed;
        if (channel.playing) emit channelRate(qmlChannel, channel.token, speed, preservePitch);
    }
    refreshMixer();
    touch();
    return 1;
}

int AudioPipelinePool::controlBgm(int action, int speed, bool preservePitch) {
    if (action < 0 || action > 3) return -2;
    if (action == 0 || action == 1) {
        m_bgm.paused = action == 0;
        if (m_bgm.playing) emit channelPause(kBgmChannel, m_bgm.token, m_bgm.paused);
    } else if (action == 2) {
        stopBgm();
        return 1;
    } else {
        if (speed <= 0) return -2;
        m_bgm.speed = speed;
        if (m_bgm.playing) emit channelRate(kBgmChannel, m_bgm.token, speed, preservePitch);
    }
    refreshMixer();
    touch();
    return 1;
}

qint64 AudioPipelinePool::channelInfo(int channelId, int infoType) const {
    const Channel* channel = nullptr;
    if (channelId < -1) return -1;
    if (channelId == -1) channel = &m_bgm;
    else if (channelId < static_cast<int>(m_sounds.size())) channel = &m_sounds.at(channelId);
    else return -1;
    if (infoType < 1 || infoType > 5) return -1;
    switch (infoType) {
    case 1: return channel->duration;
    case 2: return channel->position;
    case 3: return channel->playing && !channel->paused ? 1 : 0;
    case 4: return channelId < 0 ? m_bgmVolume : m_soundVolume;
    case 5: return channel->speed;
    }
    return -1;
}

int AudioPipelinePool::isPlayingSound(int channelId) const {
    if (channelId >= 0) {
        if (channelId >= static_cast<int>(m_sounds.size())) return -1;
        const Channel& channel = m_sounds.at(channelId);
        return channel.playing && !channel.paused ? channelId : -1;
    }
    for (int i = 0; i < static_cast<int>(m_sounds.size()); ++i) {
        const Channel& channel = m_sounds.at(i);
        if (channel.playing && !channel.paused) return i;
    }
    return -1;
}

void AudioPipelinePool::updateChannelInfo(quint32 channel, const QString& token, qint64 duration,
                                          qint64 position, bool playing) {
    if (m_commandSink) {
        m_commandSink([channel, token, duration, position, playing](AudioPipelinePool& t) {
            t.updateChannelInfo(channel, token, duration, position, playing);
        });
        return;
    }
    Channel* target = currentLegacyPlayback(channel, token);
    if (!target) return;
    target->duration = qMax<qint64>(0, duration);
    target->position = qMax<qint64>(0, position);
    Q_UNUSED(playing);
    touch();
}

namespace {
qint64 integerArg(const QList<QVariant>& args, qsizetype index, qint64 fallback = 0) {
    const auto value = args.value(index);
    return value.isValid() ? value.toLongLong() : fallback;
}

int playerLoops(int loop) { return loop == 0 ? 1 : -1; }

bool isNumeric(const QVariant& value) {
    const int type = value.typeId();
    return type == QMetaType::Int || type == QMetaType::UInt || type == QMetaType::LongLong
        || type == QMetaType::ULongLong || type == QMetaType::Double || type == QMetaType::Float;
}
} // namespace

qreal AudioPipelinePool::Ramp::value(qint64 now) const {
    if (!running(now)) return to;
    qreal t = qreal(now - start) / qreal(duration);
    switch (curve) {
    case Curve::Log: t = std::log10(1 + 9 * t); break;
    case Curve::Sine: t = (1 - std::cos(t * 3.14159265358979323846)) / 2; break;
    case Curve::Linear: break;
    }
    return from + (to - from) * t;
}

void AudioPipelinePool::Ramp::retarget(qreal target, qint64 now, qint64 ms, Curve shape) {
    from = value(now);
    to = target;
    start = now;
    duration = from == to ? 0 : ms;
    curve = shape;
}

void AudioPipelinePool::setSkCapabilities(SkCapabilities capabilities) {
    m_skCapabilities = capabilities;
    resetSkAudio();
}

void AudioPipelinePool::resetSkAudio() {
    const auto tokens = m_transportHandles.keys();
    m_transportHandles.clear();
    m_instances.clear();
    m_terminal.clear();
    m_buses = {};
    m_buses[Bgm].volume = m_bgmVolume;
    m_buses[Se].volume = m_soundVolume;
    m_duckRules = {};
    if (m_skCapabilities.buses) m_duckRules[Voice][Bgm].db = -12;
    // Keep the sequence monotonic for the lifetime of the pool so old script
    // handles cannot accidentally address players in a new session.
    for (const auto& token : tokens) emit instanceStop(token);
    refreshMixer();
    touch();
}

AudioPipelinePool::BusId AudioPipelinePool::parseBus(const QString& name) {
    const auto bus = name.trimmed().toLower();
    if (bus == QLatin1String("master")) return Master;
    if (bus == QLatin1String("bgm")) return Bgm;
    if (bus == QLatin1String("se")) return Se;
    if (bus == QLatin1String("voice")) return Voice;
    return InvalidBus;
}

bool AudioPipelinePool::busAvailable(BusId bus) const {
    return bus == Bgm || bus == Se || m_skCapabilities.buses;
}

qint64 AudioPipelinePool::skCommand(SkAudio::Command command, const QList<QVariant>& args) {
    using SkAudio::Command;
    if (!m_skCapabilities.instances) return SkAudio::unavailable(command);
    switch (command) {
    case Command::Play: return playInstance(args);
    case Command::Control: return controlInstance(args);
    case Command::Query: return queryInstance(integerArg(args, 0), integerArg(args, 1, -1));
    case Command::Bus:
        return controlBus(parseBus(args.value(0).toString()), integerArg(args, 1, -1),
                          integerArg(args, 2), integerArg(args, 3));
    case Command::BusQuery:
        return queryBus(parseBus(args.value(0).toString()), integerArg(args, 1, -1));
    case Command::Duck:
        return configureDuck(parseBus(args.value(0).toString()), parseBus(args.value(1).toString()),
                             integerArg(args, 2, 1), integerArg(args, 3, 80), integerArg(args, 4, 300));
    }
    return -1;
}

qint64 AudioPipelinePool::playInstance(const QList<QVariant>& args) {
    const BusId bus = parseBus(args.value(1).toString());
    const qint64 volume = integerArg(args, 2, -1);
    const qint64 loop = integerArg(args, 3, -2);
    const qint64 fadeMs = integerArg(args, 4, -1);
    const qint64 priority = integerArg(args, 5);
    const qint64 maxInstances = integerArg(args, 6);
    const qint64 flags = integerArg(args, 7);
    const qint64 crossfadeFrom = integerArg(args, 8);
    const qint64 crossfadeMs = integerArg(args, 9, fadeMs);
    const QVariant rateArg = args.value(11);
    const qreal rate = rateArg.isValid() ? rateArg.toDouble() : 1;
    const bool ifChanged = (flags & 2) != 0;
    if (bus <= Master || !busAvailable(bus) || volume < 0 || volume > 100 || loop < -1 || loop > 1
        || fadeMs < 0 || maxInstances < 0 || flags < 0 || flags > 3 || crossfadeFrom < -1
        || crossfadeMs < 0 || (ifChanged && crossfadeFrom != 0)
        || (rateArg.isValid() && !isNumeric(rateArg)) || !std::isfinite(rate) || rate < 0.1 || rate > 10
        || m_lastHandle == std::numeric_limits<qint64>::max()) return 0;

    QString mediaFile = args.value(0).toString().trimmed();
    if (mediaFile.startsWith(QLatin1String("file:"))) mediaFile = QUrl(mediaFile).toLocalFile();
    const QString path = resolveInDirectory(mediaFile);
    if (path.isEmpty() || (!GamePaths::isContent(path) && !QFileInfo(path).isFile())) return 0;
    const QUrl source = GamePaths::isContent(path) ? QUrl(path) : QUrl::fromLocalFile(path);
    qint64 crossfade = crossfadeFrom;
    if (crossfade == -1) {
        crossfade = 0;
        for (auto it = m_instances.cbegin(); it != m_instances.cend(); ++it) {
            if (it->live() && it->bus == bus && !it->stopping) { crossfade = it.key(); break; }
        }
    } else if (crossfade > 0) {
        const auto it = m_instances.constFind(crossfade);
        if (it == m_instances.cend() || !it->live() || it->stopping) return 0;
    }

    // Admission is transactional. Prefer the lowest priority, then oldest;
    // per-media admission first ensures one eviction can satisfy both limits.
    QList<qint64> candidates;
    QList<qint64> matching;
    for (auto it = m_instances.cbegin(); it != m_instances.cend(); ++it) {
        if (!it->live() || it->stopping || it.key() == crossfade) continue;
        candidates.append(it.key());
        if (it->bus != bus || it->source != source) continue;
        if (ifChanged) return it.key();
        matching.append(it.key());
    }
    QList<qint64> victims;
    const auto selectVictim = [&](const QList<qint64>& group) {
        qint64 victim = 0;
        for (const auto handle : group) {
            if (victims.contains(handle)) continue;
            const auto candidatePriority = m_instances.constFind(handle)->priority;
            if (candidatePriority > priority) continue;
            if (victim == 0 || candidatePriority < m_instances.constFind(victim)->priority)
                victim = handle;
        }
        if (victim != 0) victims.append(victim);
        return victim != 0;
    };
    if (maxInstances > 0) {
        while (matching.size() - victims.size() >= maxInstances) {
            if ((flags & 1) || !selectVictim(matching)) return 0;
        }
    }
    // Keep transition tails bounded too. Each hard-stop removes one audible
    // tail; the regular admission count excludes these outgoing voices.
    int active = 0;
    qint64 oldestTail = 0;
    for (auto it = m_instances.cbegin(); it != m_instances.cend(); ++it) {
        if (!it->live()) continue;
        ++active;
        if (it->stopping && oldestTail == 0) oldestTail = it.key();
    }
    if (candidates.size() - victims.size() >= kMaxVoices) {
        if ((flags & 1) || !selectVictim(candidates)) return 0;
    }

    const qint64 handle = ++m_lastHandle;
    Instance instance;
    instance.bus = bus;
    instance.source = source;
    instance.priority = priority;
    instance.volume = int(volume);
    instance.loop = loop == 0 ? 0 : 1;
    instance.ratePercent = rate * 100;
    instance.preservePitch = integerArg(args, 10, 1) != 0;
    const auto entryFade = m_skCapabilities.transitions ? (crossfade != 0 ? crossfadeMs : fadeMs) : 0;
    instance.pendingFade = entryFade;
    instance.gain.from = instance.gain.to = entryFade > 0 ? 0.0 : volume / 100.0;
    m_instances.insert(handle, instance);
    for (const qint64 victim : victims) finishInstance(victim, State::Stolen, handle);
    if (active - victims.size() >= 2 * kMaxVoices && oldestTail)
        finishInstance(oldestTail, State::Stopped);
    if (crossfade) stopInstance(crossfade, m_skCapabilities.transitions ? crossfadeMs : 0);
    startTransport(handle);
    refreshMixer();
    touch();
    return handle;
}

qint64 AudioPipelinePool::controlInstance(const QList<QVariant>& args) {
    const qint64 handle = integerArg(args, 0);
    auto it = m_instances.find(handle);
    if (it == m_instances.end() || !it->live()) return -1;
    Instance& instance = it.value();
    const qint64 op = integerArg(args, 1, -1);
    const qint64 duration = integerArg(args, 3);
    const QVariant value = args.value(2);
    const auto now = m_clock.elapsed();
    const auto curveName = args.value(5).toString().trimmed().toLower();
    Curve curve = Curve::Linear;
    if (op == 0 || op == 5) {
        if (duration < 0) return -1;
        if (curveName == QLatin1String("log")) curve = Curve::Log;
        else if (curveName == QLatin1String("sine")) curve = Curve::Sine;
        else if (!curveName.isEmpty() && curveName != QLatin1String("linear")) return -1;
    }
    switch (op) {
    case 0: // STOP
        if (instance.stopping && duration > 0) return 0;
        stopInstance(handle, m_skCapabilities.transitions ? duration : 0, curve);
        break;
    case 1: // PAUSE
    case 2: // RESUME
        if (instance.paused == (op == 1)) return 0;
        instance.paused = op == 1;
        if (!instance.token.isEmpty()) {
            instance.state = instance.paused ? State::Paused : State::Pending;
            emit instancePause(instance.token, instance.paused);
        }
        break;
    case 3: { // SEEK
        if (!m_skCapabilities.transitions) return -2;
        if (!isNumeric(value) || !std::isfinite(value.toDouble()) || value.toDouble() < 0) return -1;
        if (instance.reported && !instance.seekable && instance.state != State::Pending) return -2;
        const qint64 pos = value.toLongLong();
        instance.position = instance.duration >= 0 ? qMin(pos, instance.duration) : pos;
        if (!instance.token.isEmpty()) emit instanceSeek(instance.token, instance.position);
        break;
    }
    case 4: // VOLUME
    case 5: { // FADE
        if (!isNumeric(value) || !std::isfinite(value.toDouble()) || value.toDouble() < 0
            || value.toDouble() > 100 || (op == 5 && !args.value(3).isValid())) return -1;
        if (instance.stopping) return 0;
        const qint64 fade = op == 5 && m_skCapabilities.transitions ? duration : 0;
        instance.volume = value.toInt();
        if (instance.state == State::Deferred || instance.state == State::Pending) {
            instance.pendingFade = fade;
            instance.pendingCurve = curve;
            if (fade == 0) instance.gain.retarget(instance.volume / 100.0, now, 0);
        } else {
            instance.gain.retarget(instance.volume / 100.0, now, fade, curve);
        }
        break;
    }
    case 6: { // RATE
        if (!isNumeric(value)) return -1;
        const qreal rate = value.toDouble() / 100.0;
        if (!std::isfinite(rate) || rate < 0.1 || rate > 10) return -1;
        instance.ratePercent = value.toDouble();
        instance.preservePitch = integerArg(args, 4, 1) != 0;
        if (!instance.token.isEmpty()) emit instanceRate(instance.token, rate, instance.preservePitch);
        break;
    }
    case 7: // PRIORITY
        if (!isNumeric(value) || !std::isfinite(value.toDouble())) return -1;
        instance.priority = value.toLongLong();
        break;
    case 8: { // LOOP
        if (!isNumeric(value) || (value.toDouble() != -1 && value.toDouble() != 0 && value.toDouble() != 1)) return -1;
        instance.loop = value.toInt() == 0 ? 0 : 1;
        if (!instance.token.isEmpty()) emit instanceLoop(instance.token, playerLoops(instance.loop));
        break;
    }
    default: return -1;
    }
    refreshMixer();
    touch();
    return 1;
}

qint64 AudioPipelinePool::queryInstance(qint64 handle, qint64 field) const {
    const auto it = m_instances.constFind(handle);
    if (it == m_instances.cend()) return -1;
    switch (field) {
    case 0: return qint64(it->state);
    case 1: return m_skCapabilities.feedback ? it->position : -1;
    case 2: return m_skCapabilities.feedback ? it->duration : -1;
    case 3: return qRound64(it->ratePercent);
    case 4: return it->volume;
    case 5:
        return m_skCapabilities.meta && m_skCapabilities.feedback && it->reported
            ? qRound64(instanceGainAt(it.value(), m_clock.elapsed()) * 100) : -1;
    case 6: return it->priority;
    case 7: return it->stolenBy;
    case 8: return m_skCapabilities.meta && m_skCapabilities.feedback ? it->reportedPitch : -1;
    case 9: return -1; // QML's MediaPlayer does not expose device latency.
    case 10: return it->bus;
    case 11: return it->loop;
    default: return -1;
    }
}

qint64 AudioPipelinePool::controlBus(BusId bus, qint64 op, qint64 value, qint64 duration) {
    if (bus == InvalidBus || op < 0 || op > 2 || duration < 0) return -1;
    if (!busAvailable(bus)) return -2;
    if (op == 0) {
        if (value < 0 || value > 100) return -1;
        if (m_buses[bus].volume == value) return 0;
        if (bus == Bgm) setBgmVolume(int(value));
        else if (bus == Se) setSoundVolume(int(value));
        else {
            m_buses[bus].volume = int(value);
            refreshMixer();
        }
        return 1;
    }
    if (value < 0 || value > 1) return -1;
    if (op == 1) {
        if (m_buses[bus].muted == bool(value)) return 0;
        m_buses[bus].muted = bool(value);
        refreshMixer();
        return 1;
    }
    if (!m_skCapabilities.transitions) duration = 0;
    const bool includePaused = value != 0;
    QList<qint64> handles;
    for (auto it = m_instances.cbegin(); it != m_instances.cend(); ++it) {
        if (it->live() && (bus == Master || bus == it->bus) && (includePaused || !it->paused)
            && (!it->stopping || duration == 0)) handles.append(it.key());
    }
    const auto now = m_clock.elapsed();
    bool affected = !handles.isEmpty();
    const auto stopLegacy = [&](quint32 slot, Channel& channel) {
        if (!channel.playing || (!includePaused && channel.paused) || (duration && channel.stopping)) return;
        affected = true;
        if (!duration || channel.paused) stopLegacyChannel(slot);
        else {
            channel.stopping = true;
            channel.gain.retarget(0, now, duration);
        }
    };
    if (bus == Master || bus == Bgm) stopLegacy(kBgmChannel, m_bgm);
    if (bus == Master || bus == Se) {
        for (quint32 i = 0; i < m_soundPipelines; ++i) stopLegacy(i + 1, m_sounds[i]);
    }
    for (const auto handle : handles) stopInstance(handle, duration);
    if (affected) {
        refreshMixer();
        touch();
    }
    return affected ? 1 : 0;
}

qint64 AudioPipelinePool::queryBus(BusId bus, qint64 field) const {
    if (bus == InvalidBus || field < 0 || field > 4) return -1;
    if (!busAvailable(bus)) return -2;
    switch (field) {
    case 0: return m_buses[bus].volume;
    case 1:
        return m_skCapabilities.meta && m_skCapabilities.feedback
            ? qRound64(busGain(bus, m_clock.elapsed()) * 100) : -1;
    case 2: return m_buses[bus].muted ? 1 : 0;
    case 3: {
        int db = 0;
        if (m_skCapabilities.buses) {
            for (int source = Bgm; source < BusCount; ++source) {
                if (busPlaying(BusId(source))) db = qMin(db, m_duckRules[source][bus].db);
            }
        }
        return -10 * db;
    }
    case 4: {
        if (bus == Master) return activeChannels();
        qint64 voices = 0;
        if (bus == Bgm && m_bgm.playing) ++voices;
        if (bus == Se) for (const auto& channel : m_sounds) if (channel.playing) ++voices;
        for (const auto& instance : m_instances) if (instance.live() && instance.bus == bus) ++voices;
        return voices;
    }
    }
    return -1;
}

qint64 AudioPipelinePool::configureDuck(BusId source, BusId target, qint64 db,
                                        qint64 attack, qint64 release) {
    if (source <= Master || target <= Master || source == target || db < -80 || db > 0
        || attack < 0 || release < 0) return -1;
    if (!m_skCapabilities.buses) return -2;
    auto& rule = m_duckRules[source][target];
    if (rule.db == db && (db == 0 || (rule.attack == attack && rule.release == release))) return 0;
    rule.db = int(db);
    rule.attack = attack;
    rule.release = release;
    refreshMixer();
    return 1;
}

bool AudioPipelinePool::busPlaying(BusId bus) const {
    // A queued play has VM intent already, while a requested pause lifts ducking
    // even if the transport has yet to acknowledge it.
    for (const auto& instance : m_instances)
        if (instance.live() && !instance.paused && instance.bus == bus) return true;
    if (bus == Bgm) return m_bgm.playing && !m_bgm.paused;
    return bus == Se && std::any_of(m_sounds.begin(), m_sounds.end(),
        [](const Channel& channel) { return channel.playing && !channel.paused; });
}

qreal AudioPipelinePool::busGain(BusId bus, qint64 now) const {
    const auto& master = m_buses[Master];
    const auto& target = m_buses[bus];
    if (master.muted || target.muted) return 0;
    if (bus == Master) return master.volume / 100.0;
    qreal duck = 1;
    for (int source = Bgm; source < BusCount; ++source)
        duck = qMin(duck, m_duckRules[source][bus].gain.value(now));
    return (master.volume / 100.0) * (target.volume / 100.0) * duck;
}

qreal AudioPipelinePool::instanceGainAt(const Instance& instance, qint64 now) const {
    if (!instance.live()) return 0;
    return instance.gain.value(now) * busGain(instance.bus, now);
}

qreal AudioPipelinePool::legacyGain(quint32 channel) const {
    const auto now = m_clock.elapsed();
    if (channel == kBgmChannel) return m_bgm.gain.value(now) * busGain(Bgm, now);
    if (channel > m_soundPipelines) return 0;
    return m_sounds[channel - 1].gain.value(now) * busGain(Se, now);
}

void AudioPipelinePool::refreshMixer() {
    const auto now = m_clock.elapsed();
    for (int source = Bgm; source < BusCount; ++source) {
        const bool active = m_skCapabilities.buses && busPlaying(BusId(source));
        for (int target = Bgm; target < BusCount; ++target) {
            auto& rule = m_duckRules[source][target];
            const qreal gain = active ? std::pow(10.0, rule.db / 20.0) : 1;
            if (gain != rule.gain.to)
                rule.gain.retarget(gain, now, gain < rule.gain.to ? rule.attack : rule.release);
        }
    }
    advanceMixer();
}

void AudioPipelinePool::advanceMixer() {
    const auto now = m_clock.elapsed();
    bool running = false;
    QList<qint64> stopped;
    for (auto it = m_instances.cbegin(); it != m_instances.cend(); ++it) {
        if (!it->live()) continue;
        const bool ramping = it->gain.running(now);
        if (it->stopping && !ramping) stopped.append(it.key());
        else {
            running |= ramping;
            if (!it->token.isEmpty()) emit instanceGain(it->token, instanceGainAt(it.value(), now));
        }
    }
    for (const auto handle : stopped) finishInstance(handle, State::Stopped);
    bool legacyStopped = false;
    const auto updateLegacy = [&](quint32 id, const Channel& channel) {
        const bool ramping = channel.gain.running(now);
        if (channel.stopping && !ramping) {
            stopLegacyChannel(id);
            legacyStopped = true;
        } else {
            running |= ramping;
            if (channel.playing) emit legacyGainChanged(id, channel.token, legacyGain(id));
        }
    };
    updateLegacy(kBgmChannel, m_bgm);
    for (quint32 i = 0; i < m_soundPipelines; ++i) updateLegacy(i + 1, m_sounds[i]);
    if (legacyStopped || !stopped.isEmpty()) {
        refreshMixer();
        touch();
        return;
    }
    for (const auto& targets : m_duckRules)
        for (const auto& rule : targets) running |= rule.gain.running(now);
    if (running && !m_mixerTimer.isActive()) m_mixerTimer.start();
    else if (!running && m_mixerTimer.isActive()) m_mixerTimer.stop();
}

AudioPipelinePool::Channel* AudioPipelinePool::currentLegacyPlayback(quint32 channel, const QString& token) {
    if (token.isEmpty() || channel > m_soundPipelines) return nullptr;
    Channel& state = channel == kBgmChannel ? m_bgm : m_sounds[channel - 1];
    return state.token == token ? &state : nullptr;
}

void AudioPipelinePool::startLegacyChannel(quint32 channel, Channel& state, const QString& source, int loops) {
    const QString token = QStringLiteral("legacy:") + QString::number(++m_lastPlaybackId);
    state = Channel{};
    state.token = token;
    state.source = source;
    state.playing = true;
    refreshMixer();
    emit channelPlay(channel, token, source, legacyGain(channel), loops);
    touch();
}

void AudioPipelinePool::stopLegacyChannel(quint32 channel) {
    Channel& state = channel == kBgmChannel ? m_bgm : m_sounds[channel - 1];
    const QString token = state.token;
    state = Channel{};
    if (!token.isEmpty()) emit channelStop(channel, token);
}

void AudioPipelinePool::attachInstanceTransport(QObject* owner) {
    if (m_commandSink) {
        m_commandSink([](AudioPipelinePool& target) { target.attachInstanceTransport(new QObject(&target)); });
        return;
    }
    if (!owner || owner == m_transportOwner) return;
    if (m_transportOwner) detachInstanceTransport(m_transportOwner);
    m_transportOwner = owner;
    m_transportDestroyed = connect(owner, &QObject::destroyed, this, [this] { deferTransport(); });
    const auto handles = m_instances.keys();
    for (const auto handle : handles) startTransport(handle);
    touch();
}

void AudioPipelinePool::detachInstanceTransport(QObject* owner) {
    if (m_commandSink) { m_commandSink([](AudioPipelinePool& t) { t.detachInstanceTransport(t.m_transportOwner); }); return; }
    if (!owner || owner != m_transportOwner) return;
    disconnect(m_transportDestroyed);
    m_transportOwner.clear();
    deferTransport();
}

void AudioPipelinePool::deferTransport() {
    const auto tokens = m_transportHandles.keys();
    m_transportHandles.clear();
    for (auto& instance : m_instances) {
        if (!instance.live()) continue;
        instance.token.clear();
        instance.reported = false;
        instance.reportedPitch = -1;
        instance.seekable = false;
        instance.state = State::Deferred;
    }
    for (const auto& token : tokens) emit instanceStop(token);
    touch();
}

void AudioPipelinePool::startTransport(qint64 handle) {
    auto it = m_instances.find(handle);
    if (!m_transportOwner || it == m_instances.end() || !it->live() || !it->token.isEmpty()) return;
    Instance& instance = it.value();
    instance.token = QString::number(++m_lastTransportToken);
    m_transportHandles.insert(instance.token, handle);
    instance.state = instance.paused ? State::Paused : State::Pending;
    const auto token = instance.token;
    const auto source = instance.source;
    emit instancePlay(token, source, instanceGainAt(instance, m_clock.elapsed()), playerLoops(instance.loop),
                      instance.ratePercent / 100.0, instance.preservePitch, instance.paused, instance.position);
}

void AudioPipelinePool::finishInstance(qint64 handle, State end, qint64 stolenBy) {
    auto it = m_instances.find(handle);
    if (it == m_instances.end() || !it->live()) return;
    const auto token = it->token;
    it->state = end;
    it->stolenBy = stolenBy;
    it->token.clear();
    m_terminal.enqueue(handle);
    while (m_terminal.size() > kMaxTerminal) m_instances.remove(m_terminal.dequeue());
    if (!token.isEmpty()) {
        m_transportHandles.remove(token);
        emit instanceStop(token);
    }
}

void AudioPipelinePool::stopInstance(qint64 handle, qint64 duration, Curve curve) {
    auto it = m_instances.find(handle);
    if (it == m_instances.end() || !it->live()) return;
    if (!duration || it->paused || it->token.isEmpty()) finishInstance(handle, State::Stopped);
    else {
        it->stopping = true;
        it->pendingFade = 0;
        it->gain.retarget(0, m_clock.elapsed(), duration, curve);
    }
}

void AudioPipelinePool::updateInstanceInfo(const QString& token, qint64 duration, qint64 position,
                                           bool playing, bool pitchPreserved, bool seekable) {
    if (m_commandSink) { m_commandSink([token, duration, position, playing, pitchPreserved, seekable](AudioPipelinePool& t) { t.updateInstanceInfo(token, duration, position, playing, pitchPreserved, seekable); }); return; }
    auto it = m_instances.find(m_transportHandles.value(token));
    if (it == m_instances.end()) return;
    const auto previous = it->state;
    it->reported = true;
    if (duration > 0) it->duration = duration;
    if (position >= 0) it->position = position;
    it->reportedPitch = pitchPreserved ? 1 : 0;
    it->seekable = seekable;
    if (playing && !it->paused) {
        it->state = State::Playing;
        if (it->pendingFade > 0) {
            it->gain.retarget(it->volume / 100.0, m_clock.elapsed(), it->pendingFade, it->pendingCurve);
            it->pendingFade = 0;
            refreshMixer();
        }
    }
    if (it->state != previous) touch();
}

void AudioPipelinePool::reportInstanceFinished(const QString& token, bool failed) {
    if (m_commandSink) { m_commandSink([token, failed](AudioPipelinePool& t) { t.reportInstanceFinished(token, failed); }); return; }
    const auto handle = m_transportHandles.value(token);
    if (handle == 0) return;
    finishInstance(handle, failed ? State::Failed : State::Ended);
    refreshMixer();
    touch();
}
