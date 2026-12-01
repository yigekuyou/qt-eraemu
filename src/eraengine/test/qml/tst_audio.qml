import QtQuick
import QtMultimedia
import QtTest

TestCase {
    id: tc
    name: "AudioPlayers"
    when: windowShown

    function test_lazyChannelAndVolumeBindings() {
        const audio = consoleFixture.createAudio(tc);
        const component = Qt.createComponent("../../../qml/AudioPlayers.qml");
        verify(component.status === Component.Ready, component.errorString());
        const players = component.createObject(tc, { audio: audio });
        verify(players !== null);
        try {
            verify(players.legacyPlayers[0] === undefined, "空闲管线不创建播放器");
            audio.channelStop(0, "unused");
            verify(players.legacyPlayers[0] === undefined, "停止空闲管线也不创建播放器");
            audio.bgmVolume = 25;
            consoleFixture.playBgm(audio, Qt.resolvedUrl("../../../../test/example/sound/bgm01.wav").toString());
            const player = players.legacyPlayers[0];
            verify(player !== undefined);
            fuzzyCompare(player.audioOutput.volume, 0.25, 0.00001);
            audio.bgmVolume = 80;
            fuzzyCompare(player.audioOutput.volume, 0.8, 0.00001);
            players.audio = null;
            compare(players.legacyPlayers[0], undefined);
        } finally {
            players.destroy();
            audio.destroy();
        }
    }

    function test_lateCallbackAfterSameSourceReplay() {
        const audio = consoleFixture.createAudio(tc);
        const component = Qt.createComponent("../../../qml/AudioPlayers.qml");
        verify(component.status === Component.Ready, component.errorString());
        const players = component.createObject(tc, { audio: audio });
        verify(players !== null);
        try {
            const source = Qt.resolvedUrl("../../../../test/example/sound/bgm01.wav").toString();
            consoleFixture.playBgm(audio, source);
            const retired = players.legacyPlayers[0];
            verify(retired !== undefined);
            consoleFixture.playBgm(audio, source);
            const current = players.legacyPlayers[0];
            verify(current !== undefined && current !== retired);
            compare(current.source.toString(), retired.source.toString());
            verify(current.token !== retired.token);

            // Deliver old Qt status and an old transport stop before deferred deletion.
            retired.mediaStatusChanged(MediaPlayer.InvalidMedia);
            audio.channelStop(0, retired.token);
            verify(!retired.finished);
            compare(players.legacyPlayers[0], current);
            verify(audio.bgmPlaying);
            compare(audio.activeChannels, 1);

            current.mediaStatusChanged(MediaPlayer.EndOfMedia);
            verify(audio.bgmPlaying, "BGM loops indefinitely");
            current.mediaStatusChanged(MediaPlayer.InvalidMedia);
            compare(players.legacyPlayers[0], undefined);
            verify(!audio.bgmPlaying);
            compare(audio.activeChannels, 0);
        } finally {
            players.destroy();
            audio.destroy();
        }
    }

    // BGM 是 loops=-1，不存在「自然播完」；只有 InvalidMedia 能证明这条流已经废了。
    // 若不回收，池的 bgmPlaying/activeChannels 会永久为真（状态灯一直亮「播放中」）。
    function test_invalidMediaReleasesBgm() {
        const audio = consoleFixture.createAudio(tc);
        const component = Qt.createComponent("../../../qml/AudioPlayers.qml");
        verify(component.status === Component.Ready, component.errorString());
        const players = component.createObject(tc, { audio: audio });
        verify(players !== null);
        try {
            consoleFixture.playBgm(audio, "file:///nonexistent-emuera-audio-file.wav");
            verify(audio.bgmPlaying, "池先接受这次播放请求");
            tryVerify(() => !audio.bgmPlaying, 5000);
            compare(audio.activeChannels, 0);
        } finally {
            players.destroy();
            audio.destroy();
        }
    }

    function test_instanceEntryOptionsAndCleanup() {
        const audio = consoleFixture.createAudio(tc);
        const component = Qt.createComponent("../../../qml/AudioPlayers.qml");
        verify(component.status === Component.Ready, component.errorString());
        const players = component.createObject(tc, { audio: audio });
        verify(players !== null);
        try {
            const token = "test-instance";
            audio.instancePlay(token, "file:///nonexistent-emuera-audio-file.wav",
                               0.36, -1, 1.25, false, true, -1);
            const player = players.instancePlayers[token];
            verify(player !== undefined);
            compare(player.playbackRate, 1.25);
            compare(player.loops, -1);
            fuzzyCompare(player.audioOutput.volume, 0.36, 0.00001);
            audio.instanceGain(token, 0.7);
            fuzzyCompare(player.audioOutput.volume, 0.7, 0.00001);
            audio.instanceRate(token, 0.75, true);
            compare(player.playbackRate, 0.75);
            audio.instanceStop(token);
            compare(players.instancePlayers[token], undefined);
        } finally {
            players.destroy();
            audio.destroy();
        }
    }

}
