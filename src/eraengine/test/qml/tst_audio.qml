import QtQuick
import QtTest

TestCase {
    id: tc
    name: "AudioPlayers"
    when: windowShown

    function test_pipelineCountAndVolumeBindings() {
        const audio = consoleFixture.createAudio(tc);
        audio.soundPipelines = 2;
        const component = Qt.createComponent("../../../qml/AudioPlayers.qml");
        verify(component.status === Component.Ready, component.errorString());
        const players = component.createObject(tc, { audio: audio });
        verify(players !== null);
        function slots() {
            return players.children.filter(child => child.objectName === "audioSlot");
        }
        tryVerify(() => slots().length === audio.totalPipelines);
        audio.bgmVolume = 25;
        audio.soundVolume = 70;
        for (const slot of slots()) {
            compare(findChild(slot, "audioPlayer"), null, "空闲管线不创建播放器");
            audio.channelStop(slot.index);
            compare(findChild(slot, "audioPlayer"), null, "停止空闲管线也不创建播放器");
            audio.channelPlay(slot.index, "file:///nonexistent-emuera-audio-file.wav", 100, 1);
            const player = findChild(slot, "audioPlayer");
            verify(player !== null);
            compare(player.audioOutput.volume, slot.index === 0 ? 0.25 : 0.7);
            audio.channelStop(slot.index);
            compare(player.source.toString(), "");
            audio.channelPlay(slot.index, "file:///nonexistent-emuera-audio-file.wav", 100, 1);
            compare(findChild(slot, "audioPlayer"), player, "再次播放复用播放器");
        }
        audio.bgmVolume = 80;
        compare(findChild(slots()[0], "audioPlayer").audioOutput.volume, 0.8);
        audio.soundPipelines = 0;
        tryVerify(() => slots().length === 1);
        players.audio = null;
        tryVerify(() => slots().length === 0);
        players.destroy();
        audio.destroy();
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
