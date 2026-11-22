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
// Qt 文档（qmllint / ComponentBehavior: Bound）：SE 槽是 Repeater 的委托（嵌套
// 组件），里面引用外层 root 的 id 与属性在 Bound 下走编译期绑定；模型注入的
// index 必须显式声明为 required property。
pragma ComponentBehavior: Bound

import QtQuick
import QtMultimedia
import io.yigekuoyou.eraengine

// 每条管线使用一个 MediaPlayer：0 为 BGM，其余为音效。
Item {
    id: root
    visible: false
    width: 0
    height: 0

    property AudioPipelinePool audio: null

    function toUrl(s) {
        if (!s)
            return "";
        if (s.indexOf("content:") === 0 || s.indexOf("file:") === 0 || s.indexOf("qrc:") === 0 || s.indexOf("http") === 0)
            return s;
        return "file://" + s;
    }

    property AudioPipelinePool attachedAudio: null
    property var instancePlayers: Object.create(null)

    function bindInstanceTransport(): void {
        if (attachedAudio === audio)
            return;
        if (attachedAudio)
            attachedAudio.detachInstanceTransport(root);
        for (const token of Object.keys(instancePlayers))
            closeInstance(token);
        attachedAudio = audio;
        if (attachedAudio)
            attachedAudio.attachInstanceTransport(root);
    }

    function closeInstance(token: string): void {
        const player = instancePlayers[token];
        if (!player)
            return;
        delete instancePlayers[token];
        player.stop();
        player.destroy();
    }

    onAudioChanged: Qt.callLater(bindInstanceTransport)
    Component.onCompleted: bindInstanceTransport()
    Component.onDestruction: {
        if (attachedAudio)
            attachedAudio.detachInstanceTransport(root);
    }

    component InstancePlayer: MediaPlayer {
        id: instance
        objectName: "audioInstancePlayer"
        required property string token
        property real pendingPosition: -1
        property bool readyToReport: false
        audioOutput: AudioOutput {}

        function setPitchPreservation(wanted: bool): void {
            if (pitchCompensationAvailability === MediaPlayer.Available)
                pitchCompensation = wanted;
        }

        function report(): void {
            if (!readyToReport || !root.attachedAudio || root.instancePlayers[token] !== instance)
                return;
            root.attachedAudio.updateInstanceInfo(token, duration, position,
                playbackState === MediaPlayer.PlayingState,
                pitchCompensationAvailability === MediaPlayer.AlwaysOn
                || (pitchCompensationAvailability === MediaPlayer.Available && pitchCompensation),
                seekable);
        }

        function seekWhenReady(positionMs: real): void {
            pendingPosition = positionMs;
            applySeek();
        }

        function applySeek(): void {
            if (!seekable || pendingPosition < 0)
                return;
            const target = pendingPosition;
            pendingPosition = -1;
            position = target;
        }

        function finish(failed: bool): void {
            if (root.attachedAudio && root.instancePlayers[token] === instance)
                root.attachedAudio.reportInstanceFinished(token, failed);
        }

        onSeekableChanged: {
            applySeek();
            report();
        }
        onPlaybackStateChanged: report()
        onPositionChanged: report()
        onDurationChanged: report()
        onMediaStatusChanged: function(status) {
            if (status === MediaPlayer.InvalidMedia || status === MediaPlayer.EndOfMedia) {
                report();
                finish(status === MediaPlayer.InvalidMedia);
            }
        }
        onErrorOccurred: function(error, message) {
            finish(true);
        }
    }

    Component {
        id: instancePlayerFactory
        InstancePlayer {}
    }

    Connections {
        target: root.attachedAudio
        function onInstancePlay(token, source, gain, loops, rate, preservePitch, paused, position) {
            const player = instancePlayerFactory.createObject(root, { token: token }) as InstancePlayer;
            if (!player) {
                root.attachedAudio.reportInstanceFinished(token, true);
                return;
            }
            root.instancePlayers[token] = player;
            player.loops = loops;
            player.playbackRate = rate;
            player.setPitchPreservation(preservePitch);
            player.audioOutput.volume = gain;
            player.readyToReport = true;
            player.source = source;
            if (root.instancePlayers[token] !== player)
                return;
            player.seekWhenReady(position);
            if (!paused)
                player.play();
            player.report();
        }
        function onInstanceStop(token) {
            root.closeInstance(token);
        }
        function onInstancePause(token, paused) {
            const player = root.instancePlayers[token];
            if (!player)
                return;
            if (paused)
                player.pause();
            else
                player.play();
        }
        function onInstanceSeek(token, position) {
            const player = root.instancePlayers[token];
            if (player)
                player.seekWhenReady(position);
        }
        function onInstanceGain(token, gain) {
            const player = root.instancePlayers[token];
            if (player)
                player.audioOutput.volume = gain;
        }
        function onInstanceRate(token, rate, preservePitch) {
            const player = root.instancePlayers[token];
            if (player) {
                player.setPitchPreservation(preservePitch);
                player.playbackRate = rate;
                player.report();
            }
        }
        function onInstanceLoop(token, loops) {
            const player = root.instancePlayers[token];
            if (player)
                player.loops = loops;
        }
    }

    Repeater {
        model: root.audio ? root.audio.totalPipelines : 0
        delegate: Item {
            id: slot
            objectName: "audioSlot"
            required property int index
            width: 0
            height: 0
            property real gain: 1

            Loader {
                id: playerLoader
                active: false
                sourceComponent: MediaPlayer {
                    id: player
                    objectName: "audioPlayer"
                    audioOutput: AudioOutput { volume: slot.gain }
                    onMediaStatusChanged: function(status) {
                        if (!root.audio)
                            return;
                        if (status === MediaPlayer.InvalidMedia && slot.index === 0) {
                            // BGM 是 loops=-1，永远不会 EndOfMedia；坏文件/不存在的文件
                            // 只能靠 InvalidMedia 回收，否则「播放中」状态永久挂着。
                            root.audio.stopBgm();
                            return;
                        }
                        if (slot.index > 0
                            && (status === MediaPlayer.EndOfMedia || status === MediaPlayer.InvalidMedia))
                            root.audio.reportFinished(slot.index);
                    }
                }
            }

            Timer {
                interval: 50
                repeat: true
                running: playerLoader.active
                onTriggered: {
                    if (!root.audio || !playerLoader.item)
                        return;
                    const player = playerLoader.item as MediaPlayer;
                    root.audio.updateChannelInfo(slot.index, player.duration, player.position,
                                                 player.playbackState === MediaPlayer.PlayingState);
                }
            }

            Connections {
                target: root.audio
                function onLegacyGainChanged(channel, gain) {
                    if (channel === slot.index)
                        slot.gain = gain;
                }
                function onChannelPlay(channel, source, volume, loops) {
                    if (channel !== slot.index)
                        return;
                    // Synchronous activation keeps the first play request intact.
                    // Idle channels never initialize the multimedia backend/device.
                    slot.gain = root.audio.legacyGain(channel);
                    playerLoader.active = true;
                    const player = playerLoader.item as MediaPlayer;
                    if (!player)
                        return;
                    const url = root.toUrl(source);
                    player.stop();
                    player.playbackRate = 1;
                    if (player.pitchCompensationAvailability === MediaPlayer.Available)
                        player.pitchCompensation = true;
                    player.loops = loops === -1 ? MediaPlayer.Infinite : Math.max(1, loops);
                    // 同一文件再次 PLAY（EE：每次 play() 都先 stop() 再从头播）：
                    // 只把 source 赋成同一个 URL，MediaPlayer 视为「没变化」而不重载，
                    // 表现为「点了重播却接着上一半」。同源时显式回到 0 再播。
                    if (player.source.toString() === url) {
                        player.position = 0;
                        player.play();
                        return;
                    }
                    player.source = url;
                    player.play();
                }
                function onChannelPause(channel, paused) {
                    if (channel !== slot.index || !playerLoader.item)
                        return;
                    const player = playerLoader.item as MediaPlayer;
                    if (paused)
                        player.pause();
                    else
                        player.play();
                }
                function onChannelRate(channel, speed, preservePitch) {
                    if (channel !== slot.index || !playerLoader.item)
                        return;
                    const player = playerLoader.item as MediaPlayer;
                    if (player.pitchCompensationAvailability === MediaPlayer.Available)
                        player.pitchCompensation = preservePitch;
                    player.playbackRate = speed / 100.0;
                }
                function onChannelStop(channel) {
                    if (channel !== slot.index || !playerLoader.item)
                        return;
                    const player = playerLoader.item as MediaPlayer;
                    player.stop();
                    player.source = "";
                }
            }
        }
    }
}
