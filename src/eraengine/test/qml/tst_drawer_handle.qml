/*
 * emuera —— Emuera（ERB 脚本引擎）的 Qt6 + QML/C++ 移植
 * Copyright (C) 2026  yigekuyou
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
import QtQuick
import QtQuick.Controls
import QtTest

// DrawerHandle.qml（移动端侧滑栏拉手）的行为回归：
//   * 标志必须真的可见、贴右缘、垂直居中，热区比药丸大；
//   * 判定区点按即开、向左拖 ≥ 阈值也开；
//   * 竖直滑动（用户想滚动）不能把抽屉拉出来 —— 换成看得见的握把后，这里最
//     容易出现的回归就是「划哪儿都开」；
//   * 判定必须发生在抬手这一刻：拖动途中就 open() 的话，模态抽屉在入场过渡里
//     收到那次抬手会被 Qt 判成「点击外部」而立刻关掉（实测用例见
//     test_dragOnReleaseOnly...）。
//
// DrawerHandle 属于应用模块 io.yigekuoyou.appemuera，测试二进制没有链接它，
// 因此和 tst_replace_ui.qml 一样按文件路径加载（该文件只依赖 QtQuick）。
TestCase {
    id: tc
    name: "DrawerHandle"
    when: windowShown

    // consoleQmlPath = …/src/qml/Console.qml（test_qml_console.cpp 注入）；
    // 拉手与它同目录。
    readonly property string qmlDir: consoleQmlPath.replace(/Console\.qml$/, "")

    ApplicationWindow {
        id: win
        width: 480
        height: 800
        visible: true

        Drawer {
            id: drawer
            width: 320
            height: win.height
            edge: Qt.RightEdge
            modal: true
        }

        // 模拟 Main.qml 的真实用法：拉手是「舞台」（被等比缩放的画布）的子项。
        Item {
            id: stageLike
            width: 300
            height: 400
            scale: 0.5
            x: 40
            y: 40

            Loader {
                id: scaledLoader
                source: "file://" + tc.qmlDir + "DrawerHandle.qml"
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                active: false
            }
        }

        Loader {
            id: handleLoader
            source: "file://" + tc.qmlDir + "DrawerHandle.qml"
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            // 每个用例重建：拉手里有「脉冲只播一次」的记忆，不能跨用例复用。
            active: false
        }
    }

    property var handle: null

    function init() {
        failOnWarning(/TypeError:/);
        handleLoader.active = true;
        if (handleLoader.status !== Loader.Ready) {
            // Loader 没有 errorString()：错误文本挂在 sourceComponent 上。
            const error = handleLoader.sourceComponent
                ? handleLoader.sourceComponent.errorString() : qsTr("(未知)");
            fail("DrawerHandle.qml 加载失败: " + error);
            return;
        }
        handle = handleLoader.item;
        verify(handle !== null);
        handle.drawer = drawer;
        // 创建时那次脉冲已经跑起来了：停掉，别让它改 scale 和坐标/时序断言抢时序。
        handle.attention = false;
        const pulse = findChild(handle, "drawerHandleAttention");
        if (pulse !== null)
            pulse.stop();
        wait(0);
    }

    function cleanup() {
        if (drawer.visible) {
            drawer.close();
            // 等退出过渡真的跑完：否则下一个用例一开始就看得见「上一轮还开着」。
            tryCompare(drawer, "visible", false);
        }
        handleLoader.active = false;
        handle = null;
        wait(0);
    }

    // 舞台里的那份拉手（Main.qml 的真实用法：Stage 的子项，随舞台缩放）。
    function activateScaledHandle() {
        scaledLoader.active = true;
        compare(scaledLoader.status, Loader.Ready);
        const scaled = scaledLoader.item;
        verify(scaled !== null);
        scaled.drawer = drawer;
        scaled.attention = false;
        const pulse = findChild(scaled, "drawerHandleAttention");
        if (pulse !== null)
            pulse.stop();
        wait(0);
        return scaled;
    }

    // 握把（显眼标志）真的画出来了：贴所在项（舞台）右缘、垂直居中、热区比药丸大。
    function test_indicatorIsVisibleAndAnchoredToRightEdge() {
        const grip = findChild(handle, "drawerHandleGrip");
        verify(grip !== null, "握把必须存在（旧实现是一块隐形热区）");
        verify(grip.visible);
        verify(grip.width >= 20 && grip.height >= 56,
               "握把太小、不够显眼: " + grip.width + "×" + grip.height);
        verify(grip.opacity > 0.5);

        // 贴所在项右缘（handle 是 Loader 的 item，自身坐标从 0 起，换到窗口坐标再比）
        const handlePos = handle.mapToItem(win.contentItem, 0, 0);
        compare(Math.round(handlePos.x + handle.width), Math.round(win.contentItem.width));
        const gripPos = grip.mapToItem(win.contentItem, 0, 0);
        compare(Math.round(gripPos.x + grip.width), Math.round(win.contentItem.width));
        // 垂直居中
        verify(Math.abs(handlePos.y + handle.height / 2 - win.contentItem.height / 2) <= 1);

        // 热区比药丸大一圈：手指不必压在 24px 宽的药丸上
        verify(handle.width > grip.width && handle.height > grip.height);
        verify(handle.width >= 40 && handle.height >= 80);

        // 三条横杠用几何图形拼（不依赖字体有没有 ☰ 字形）：
        // Repeater 本身是 0×0 的 Item，只数画出来的那三条。
        const bars = findChild(grip, "drawerHandleBars");
        verify(bars !== null);
        let drawn = 0;
        for (let i = 0; i < bars.children.length; ++i) {
            const bar = bars.children[i];
            if (bar.width > 0 && bar.height > 0 && bar.opacity > 0)
                ++drawn;
        }
        compare(drawn, 3);
    }

    // 点按握把即开抽屉（旧实现的死区：点了没反应，游戏也没收到）。
    function test_tapOpensDrawer() {
        verify(!drawer.visible);
        mouseClick(handle, handle.width - 6, handle.height / 2);
        tryCompare(drawer, "opened", true);
    }

    // 向左拖 ≥ 阈值：抬手后开。
    function test_leftDragOpensDrawer() {
        const startX = handle.width - 6;
        const y = handle.height / 2;
        const targetX = startX - handle.swipeThreshold - 8;

        mousePress(handle, startX, y);
        const grip = findChild(handle, "drawerHandleGrip");
        verify(grip.scale > 1.0, "按下时握把要有反馈");
        mouseMove(handle, targetX, y, -1, Qt.LeftButton);
        // 拖动途中不开（开了也会被 Qt 在抬手时关掉，见下个用例）。
        verify(!drawer.visible);
        mouseRelease(handle, targetX, y);
        tryCompare(drawer, "opened", true);
    }

    // 回归护栏：入场过渡里的抬手会被 Qt 当成「点击外部」把模态抽屉关掉，
    // 所以判定必须在抬手这一刻 —— 这条用例把「拖动途中 open()」的写法钉死。
    function test_dragOpensOnlyOnReleaseSoItStaysOpen() {
        const startX = handle.width - 6;
        const y = handle.height / 2;
        const targetX = startX - handle.swipeThreshold - 8;

        mousePress(handle, startX, y);
        mouseMove(handle, targetX, y, -1, Qt.LeftButton);
        mouseRelease(handle, targetX, y);
        tryCompare(drawer, "opened", true);
        // 抬手之后再等一会儿：不会自己关掉。
        wait(400);
        verify(drawer.opened, "抬手后抽屉必须留在打开状态");
    }

    // 竖直滑动 = 用户想滚动列表：抬手也不能把抽屉拉出来。
    function test_verticalSwipeDoesNotOpenDrawer() {
        const x = handle.width - 6;
        mousePress(handle, x, 10);
        mouseMove(handle, x, 70, -1, Qt.LeftButton);
        mouseRelease(handle, x, 70);
        wait(50);
        verify(!drawer.visible, "竖直滑动不应开抽屉");
    }

    // 横向 8px（< swipeThreshold）、纵向 30px：既不是左拖也不是点按。
    function test_shortDiagonalFlickDoesNotOpenDrawer() {
        const x = handle.width - 6;
        mousePress(handle, x, 8);
        mouseMove(handle, x - 8, 38, -1, Qt.LeftButton);
        mouseRelease(handle, x - 8, 38);
        wait(50);
        verify(!drawer.visible);
    }

    // 热区在不可用时必须彻底闭嘴（Main.qml 用 enabled: visible 关它）。
    function test_disabledHandleIgnoresInput() {
        handle.enabled = false;
        mouseClick(handle, handle.width - 6, handle.height / 2);
        wait(50);
        verify(!drawer.visible);
        handle.enabled = true;
    }

    // drawer 还没接上时不能崩（QML 里可能先建拉手后建抽屉）。
    function test_missingDrawerIsInert() {
        handle.drawer = null;
        mouseClick(handle, handle.width - 6, handle.height / 2);
        wait(20);
        verify(!drawer.visible);
        handle.drawer = drawer;
    }

    // 拉手是**舞台的子项**（Main.qml 的 Stage）：坐标是画布逻辑像素，随舞台
    // 等比缩放。这条用例把「缩放真的生效」和「缩放后判定区仍然点得中」钉住 ——
    // 这两件事只有放在舞台里才成立，挂在窗口坐标上就做不到。
    function test_insideScaledStageScalesAndStillOpens() {
        const scaledHandle = activateScaledHandle();

        // 可见宽度 = 逻辑宽度 × 舞台缩放（0.5）：跟随缩放，不是固定屏幕尺寸。
        const left = scaledHandle.mapToItem(win.contentItem, 0, 0);
        const right = scaledHandle.mapToItem(win.contentItem, scaledHandle.width, 0);
        verify(Math.abs(right.x - left.x - scaledHandle.width * stageLike.scale) < 1,
               "拉手必须跟随舞台缩放");
        // 贴在舞台的可见右缘上（不在信箱黑边里）
        const stageRight = stageLike.mapToItem(win.contentItem, stageLike.width, 0);
        verify(Math.abs(right.x - stageRight.x) < 1, "拉手必须贴在舞台右缘");

        // 缩放过之后判定区依然命中（Item.scale 的逆变换由 Qt 负责）
        mouseClick(scaledHandle, scaledHandle.width - 6, scaledHandle.height / 2);
        tryCompare(drawer, "opened", true);

        scaledLoader.active = false;
        wait(0);
    }

    // 舞台缩小后「手指抖一下」不能把点按吃掉：容差按屏幕像素算（0.5x 舞台上
    // 40 逻辑像素只等于 20 屏幕像素，仍在 28 的容差内 → 仍然是点按）。
    function test_tapDriftOnScaledStageStillOpens() {
        const scaled = activateScaledHandle();
        const x = scaled.width - 6;
        const y = scaled.height / 2;
        mousePress(scaled, x, y);
        mouseMove(scaled, x - 40, y, -1, Qt.LeftButton);
        mouseRelease(scaled, x - 40, y);
        tryCompare(drawer, "opened", true);
        scaledLoader.active = false;
        wait(0);
    }

    // 脉冲只播一次：之后不再抢注意力（不打扰阅读）。
    function test_attentionPulseRunsOnceOnly() {
        handle.attention = true;
        handle.attentionPlayed = false;
        let plays = 0;
        const animation = findChild(handle, "drawerHandleAttention");
        verify(animation !== null, "脉冲动画必须存在（显眼标志的第一次引导）");
        animation.started.connect(function () { ++plays; });
        animation.stop();
        wait(0);
        handle.playAttention();
        compare(plays, 1);
        handle.playAttention();
        compare(plays, 1, "同一个拉手只脉冲一次");
        handle.attention = false;
        animation.stop();
    }
}