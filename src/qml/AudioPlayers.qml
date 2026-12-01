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
pragma ComponentBehavior: Bound

import QtQuick
import QtMultimedia
import io.yigekuoyou.eraengine

// 每条活跃的管线最多有一个当前播放器：0 为 BGM，其余为音效。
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

    onAudioChanged: {
        for (const channel of Object.keys(legacyPlayers))
            closeLegacy(channel);
        Qt.callLater(bindInstanceTransport);
    }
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

    // The play/stop stream owns these slots. In threaded mode it can arrive
    // before the corresponding capacity/state snapshot reaches the GUI pool.
    property var legacyPlayers: Object.create(null)

    function closeLegacy(channel: int): void {
        const player = legacyPlayers[channel] as LegacyPlayer;
        if (!player)
            return;
        delete legacyPlayers[channel];
        player.stop();
        player.destroy();
    }

    function currentLegacy(channel: int, token: string): LegacyPlayer {
        const player = legacyPlayers[channel] as LegacyPlayer;
        return player && player.token === token ? player : null;
    }

    component LegacyPlayer: MediaPlayer {
        id: legacy
        objectName: "audioPlayer"
        required property int channel
        required property string token
        required property AudioPipelinePool owner
        property bool finished: false
        audioOutput: AudioOutput {}

        function isCurrent(): bool {
            return root.audio === owner && root.legacyPlayers[channel] === legacy;
        }

        function finish(failed: bool): void {
            if (finished || !isCurrent())
                return;
            finished = true;
            owner.reportFinished(channel, token, failed);
        }

        property Timer feedbackTimer: Timer {
            interval: 50
            repeat: true
            running: !legacy.finished
            onTriggered: {
                if (legacy.isCurrent())
                    legacy.owner.updateChannelInfo(legacy.channel, legacy.token, legacy.duration,
                                                   legacy.position, legacy.playbackState === MediaPlayer.PlayingState);
            }
        }

        onMediaStatusChanged: function(status) {
            if (status === MediaPlayer.InvalidMedia || (status === MediaPlayer.EndOfMedia && channel !== 0))
                finish(status === MediaPlayer.InvalidMedia);
        }
        onErrorOccurred: finish(true)
    }

    Component {
        id: legacyPlayerFactory
        LegacyPlayer {}
    }

    Connections {
        target: root.audio
        function onChannelPlay(channel, token, source, gain, loops) {
            // Never reassign a MediaPlayer's source, even for a same-file replay.
            // Qt status/error signals only identify the player, so each play needs its own.
            root.closeLegacy(channel);
            const owner = root.audio;
            const player = legacyPlayerFactory.createObject(root, {
                channel: channel, token: token, owner: owner
            }) as LegacyPlayer;
            if (!player) {
                owner.reportFinished(channel, token, true);
                return;
            }
            root.legacyPlayers[channel] = player;
            player.audioOutput.volume = gain;
            player.loops = loops;
            if (player.pitchCompensationAvailability === MediaPlayer.Available)
                player.pitchCompensation = true;
            player.source = root.toUrl(source);
            if (player.isCurrent() && !player.finished)
                player.play();
        }
        function onChannelStop(channel, token) {
            if (root.currentLegacy(channel, token))
                root.closeLegacy(channel);
        }
        function onChannelPause(channel, token, paused) {
            const player = root.currentLegacy(channel, token);
            if (!player || player.finished)
                return;
            if (paused)
                player.pause();
            else
                player.play();
        }
        function onChannelRate(channel, token, speed, preservePitch) {
            const player = root.currentLegacy(channel, token);
            if (!player)
                return;
            if (player.pitchCompensationAvailability === MediaPlayer.Available)
                player.pitchCompensation = preservePitch;
            player.playbackRate = speed / 100.0;
        }
        function onLegacyGainChanged(channel, token, gain) {
            const player = root.currentLegacy(channel, token);
            if (player)
                player.audioOutput.volume = gain;
        }
    }
}
