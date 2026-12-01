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
#pragma once

#include <QElapsedTimer>
#include <QHash>
#include <QMap>
#include <QObject>
#include <QPointer>
#include <QQueue>
#include <QStringList>
#include <QTimer>
#include <functional>
#include <QUrl>
#include <QVariant>
#include <QtQml/qqmlregistration.h>

#include <array>
#include <vector>

namespace SkAudio { enum class Command; }

// ---------------------------------------------------------------------------
// AudioPipelinePool —— 音频播放「管线池」（C++ 侧控制端）
//
// 分工（音频不在 C# 原版内，属 EE 扩展能力）：
//   * **C++ 控制**：本类只决定「第几条管线该播什么、音量多少、循环几次」，
//     并以信号广播给 QML；不直接持有任何音频后端。
//   * **QML 维护播放**：监听本类信号开始/停止播放。每次播放有独立 token，
//     QML 回传带 token 的状态或终止事件，C++ 只接受当前播放的回调。
//
// 数量**不硬编码**：由扩展在装配时声明（`ExtensionContext::Audio::soundPipelines`）。
// 数值对齐 EE 源码（emuera.em）`Instraction.Child.cs`：
//     public static Sound[] sound = new Sound[10];   // 10 条音效(SE)管线
//     public static Sound bgm = new();               // 1 条独立 BGM 管线
// 即：soundPipelines() = 10（音效），BGM 另占 1 条，二者都是 quint32
// （4 字节无符号；没有程序同时播 2^32-1 条 BGM，故不会溢出）。
//
// 管线编号（对齐 EE 的「sound 数组 + bgm 单例」）：
//   0            = BGM（EE 的 `bgm`，PLAYBGM/STOPBGM/SETBGMVOLUME）
//   1..soundPipelines() = 音效 SE（EE 的 `sound[10]`，PLAYSOUND/STOPSOUND/SETSOUNDVOLUME）
// soundPipelines() == 0 表示音频能力被禁用（不产生任何信号）。
// ---------------------------------------------------------------------------
class FileSystem;

class AudioPipelinePool : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(AudioPipelinePool)

    // 音效(SE)管线数（4 字节无符号；0 = 禁用）。QML 用它决定维护几条 SE 播放器。
    Q_PROPERTY(quint32 soundPipelines READ soundPipelines WRITE setSoundPipelines
                   NOTIFY capacityChanged)
    // 总管线数 = soundPipelines + 1（BGM）
    Q_PROPERTY(quint32 totalPipelines READ totalPipelines NOTIFY capacityChanged)
    Q_PROPERTY(quint32 bgmChannel READ bgmChannel CONSTANT)

    // BGM 状态（QML/状态灯可读）
    Q_PROPERTY(QString bgmSource READ bgmSource NOTIFY stateChanged)
    Q_PROPERTY(bool bgmPlaying READ bgmPlaying NOTIFY stateChanged)
    Q_PROPERTY(int bgmVolume READ bgmVolume WRITE setBgmVolume NOTIFY volumeChanged)
    Q_PROPERTY(int soundVolume READ soundVolume WRITE setSoundVolume NOTIFY volumeChanged)
    // 当前处于「播放中」的管线数（0 表示没有音频在响；状态灯用）
    Q_PROPERTY(int activeChannels READ activeChannels NOTIFY stateChanged)

    // 音频资源检索目录（引擎在 setGameDirectory 之后设置；对应 EE 的 Program.SoundDir）
    Q_PROPERTY(QString soundDirectory READ soundDirectory WRITE setSoundDirectory
                   NOTIFY soundDirectoryChanged)

public:
    struct SkCapabilities {
        bool instances = true;
        bool buses = true;
        bool transitions = true;
        bool meta = true;
        bool feedback = true;
    };

    explicit AudioPipelinePool(QObject* parent = nullptr);
    using Command = std::function<void(AudioPipelinePool&)>;
    Command publication() const;
    void setCommandSink(std::function<void(Command)> sink) { m_commandSink = std::move(sink); }

    [[nodiscard]] quint32 soundPipelines() const { return m_soundPipelines; }
    void setSoundPipelines(quint32 value);
    [[nodiscard]] quint32 totalPipelines() const { return m_soundPipelines + 1; }
    [[nodiscard]] quint32 bgmChannel() const { return kBgmChannel; }

    [[nodiscard]] QString bgmSource() const { return m_bgm.source; }
    [[nodiscard]] bool bgmPlaying() const { return m_bgm.playing; }
    [[nodiscard]] int bgmVolume() const { return m_bgmVolume; }
    [[nodiscard]] int soundVolume() const { return m_soundVolume; }
    [[nodiscard]] int activeChannels() const;

    [[nodiscard]] QString soundDirectory() const { return m_soundDirectory; }
    void setSoundDirectory(const QString& dir);
    // Borrowed; the engine owns the shared game-directory snapshot.
    void setFileSystem(FileSystem* fileSystem) { m_fileSystem = fileSystem; }

    // ---- C++ 控制 API（扩展的音频命令调用）--------------------------------
    // 返回「实际使用的资源名」：命中磁盘时是绝对路径，否则原样返回（空串 = 参数为空）。
    QString playBgm(const QString& source);              // 循环播放 BGM
    void stopBgm();                                       // STOPBGM
    // PLAYSOUND：挑一条空闲 SE 管线（全忙则用 0 号，对齐 EE `if (i >= sound.Length) i = 0`）；
    // repeat 为播放次数（EE 的 `Opt`，>=1）。
    QString playSound(const QString& source, int repeat = 1);
    void stopSounds();                                   // STOPSOUND（停全部 SE）
    void setBgmVolume(int volume);                       // 0..100（EE Math.Clamp）
    void setSoundVolume(int volume);                     // 0..100
    [[nodiscard]] bool sourceExists(const QString& source) const;   // EXISTSOUND
    [[nodiscard]] QString resolveSource(const QString& source) const;

    // SK 音频控制与查询。channelId 使用 SK 的编号，0..N-1 为 SE，BGM 单独使用。
    [[nodiscard]] int controlSound(int channelId, int action, int speed = 100,
                                    bool preservePitch = true);
    [[nodiscard]] int controlBgm(int action, int speed = 100,
                                 bool preservePitch = true);
    [[nodiscard]] qint64 channelInfo(int channelId, int infoType) const;
    [[nodiscard]] int isPlayingSound(int channelId = -1) const;
    [[nodiscard]] int isPlayingBgm() const { return m_bgm.playing && !m_bgm.paused ? 1 : 0; }

    // The in-process QML transport offers v1 by default. A host can set the
    // negotiated subset before starting a session.
    void setSkCapabilities(SkCapabilities capabilities);
    void resetSkAudio();
    [[nodiscard]] qint64 skCommand(SkAudio::Command command, const QList<QVariant>& args);

    // Opaque tokens distinguish players for the same handle on reattach.
    Q_INVOKABLE void attachInstanceTransport(QObject* owner);
    Q_INVOKABLE void detachInstanceTransport(QObject* owner);
    Q_INVOKABLE void updateInstanceInfo(const QString& token, qint64 duration, qint64 position,
                                        bool playing, bool pitchPreserved, bool seekable);
    Q_INVOKABLE void reportInstanceFinished(const QString& token, bool failed);
    Q_INVOKABLE qreal legacyGain(quint32 channel) const;

    // Legacy channel feedback uses a per-play token, independent of SK instance tokens.
    Q_INVOKABLE void reportFinished(quint32 channel, const QString& token, bool failed);
    Q_INVOKABLE void updateChannelInfo(quint32 channel, const QString& token, qint64 duration,
                                       qint64 position, bool playing);

signals:
    // 交给 QML 播放维护层（由 QML 真正驱动音频后端）。
    // loops：-1 = 无限循环（BGM / 长音效），否则为播放次数（>=1）。
    void channelPlay(quint32 channel, const QString& token, const QString& source, qreal gain, int loops);
    void channelStop(quint32 channel, const QString& token);
    void channelPause(quint32 channel, const QString& token, bool paused);
    void channelRate(quint32 channel, const QString& token, int speed, bool preservePitch);
    void channelVolume(quint32 channel, int volume);

    void legacyGainChanged(quint32 channel, const QString& token, qreal gain);

    void instancePlay(const QString& token, const QUrl& source, qreal gain, int loops,
                      qreal rate, bool preservePitch, bool paused, qint64 position);
    void instanceStop(const QString& token);
    void instancePause(const QString& token, bool paused);
    void instanceSeek(const QString& token, qint64 position);
    void instanceGain(const QString& token, qreal gain);
    void instanceRate(const QString& token, qreal rate, bool preservePitch);
    void instanceLoop(const QString& token, int loops);

    void capacityChanged();
    void stateChanged();
    void volumeChanged();
    void soundDirectoryChanged();

private:
    quint64 m_publicationVersion = 1;
    quint64 m_appliedPublicationVersion = 0;
    std::function<void(Command)> m_commandSink;
    enum BusId { Master, Bgm, Se, Voice, BusCount, InvalidBus = -1 };
    enum class State { Pending = 1, Playing, Paused, Deferred, Ended, Failed, Stopped, Stolen };
    enum class Curve { Linear, Log, Sine };
    struct Ramp {
        qreal from = 1;
        qreal to = 1;
        qint64 start = 0;
        qint64 duration = 0;
        Curve curve = Curve::Linear;
        [[nodiscard]] bool running(qint64 now) const { return now - start < duration; }
        [[nodiscard]] qreal value(qint64 now) const;
        void retarget(qreal target, qint64 now, qint64 duration, Curve curve = Curve::Linear);
    };
    struct Bus {
        int volume = 100;
        bool muted = false;
    };
    struct DuckRule {
        int db = 0;
        qint64 attack = 80;
        qint64 release = 300;
        Ramp gain;
    };
    struct Instance {
        BusId bus = Se;
        State state = State::Deferred;
        QUrl source;
        QString token;
        qint64 priority = 0;
        qint64 stolenBy = 0;
        qint64 position = -1;
        qint64 duration = -1;
        qreal ratePercent = 100;
        int volume = 100;
        int loop = 0;
        bool preservePitch = true;
        bool paused = false;
        int reportedPitch = -1;
        bool seekable = false;
        bool reported = false;
        bool stopping = false;
        Ramp gain;
        qint64 pendingFade = 0;
        Curve pendingCurve = Curve::Linear;
        [[nodiscard]] bool live() const { return state < State::Ended; }
    };
    struct Channel {
        QString source;
        QString token;
        bool playing = false;
        bool paused = false;
        qint64 duration = 0;
        qint64 position = 0;
        int speed = 100;
        Ramp gain;
        bool stopping = false;
    };

    static BusId parseBus(const QString& name);
    [[nodiscard]] qint64 playInstance(const QList<QVariant>& args);
    [[nodiscard]] qint64 controlInstance(const QList<QVariant>& args);
    [[nodiscard]] qint64 queryInstance(qint64 handle, qint64 field) const;
    [[nodiscard]] qint64 controlBus(BusId bus, qint64 op, qint64 value, qint64 duration);
    [[nodiscard]] qint64 queryBus(BusId bus, qint64 field) const;
    [[nodiscard]] qint64 configureDuck(BusId source, BusId target, qint64 db,
                                       qint64 attack, qint64 release);
    [[nodiscard]] bool busAvailable(BusId bus) const;
    [[nodiscard]] bool busPlaying(BusId bus) const;
    [[nodiscard]] qreal busGain(BusId bus, qint64 now) const;
    [[nodiscard]] qreal instanceGainAt(const Instance& instance, qint64 now) const;
    void refreshMixer();
    void advanceMixer();
    void startTransport(qint64 handle);
    void deferTransport();
    void finishInstance(qint64 handle, State end, qint64 stolenBy = 0);
    void stopInstance(qint64 handle, qint64 duration, Curve curve = Curve::Linear);
    [[nodiscard]] Channel* currentLegacyPlayback(quint32 channel, const QString& token);
    void startLegacyChannel(quint32 channel, Channel& state, const QString& source, int loops);
    void stopLegacyChannel(quint32 channel);

    // The admission limit applies only to v1 instances.
    static constexpr int kMaxVoices = 64;
    static constexpr int kMaxTerminal = 256;
    SkCapabilities m_skCapabilities;
    std::array<Bus, BusCount> m_buses{};
    std::array<std::array<DuckRule, BusCount>, BusCount> m_duckRules{};
    QMap<qint64, Instance> m_instances;
    QQueue<qint64> m_terminal;
    QHash<QString, qint64> m_transportHandles;
    QPointer<QObject> m_transportOwner;
    QMetaObject::Connection m_transportDestroyed;
    qint64 m_lastHandle = 0;
    quint64 m_lastTransportToken = 0;
    QElapsedTimer m_clock;
    QTimer m_mixerTimer;

    [[nodiscard]] int findFreeSoundChannel() const;
    [[nodiscard]] QString resolveInDirectory(const QString& source) const;
    void touch() { emit stateChanged(); }

    static constexpr quint32 kBgmChannel = 0;   // BGM 固定占用 0 号管线

    quint32 m_soundPipelines = 0;    // SE 管线数（4 字节无符号；由扩展登记，EE = 10）
    QString m_soundDirectory;
    FileSystem* m_fileSystem = nullptr;
    quint64 m_lastPlaybackId = 0;
    Channel m_bgm;
    std::vector<Channel> m_sounds;   // 大小 = soundPipelines()
    int m_bgmVolume = 100;
    int m_soundVolume = 100;
};
