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
import QtQuick
import QtQuick.Controls

// ---------------------------------------------------------------------------
// 移动端侧滑栏拉手
//
// 为什么要有这个组件（旧实现的问题）：
//   * Drawer 自带的 dragMargin 只在「边缘条带」里抢手势，而舞台的滚动条就压在
//     右缘（Console.qml 的 scrollBarSlot 占 root.scrollBarWidth）——把整条边缘
//     交出去换抽屉，等于让滚动条拖不动；
//   * 于是旧做法是留一块**隐形**的透明热区（安卓：右上角 56×72，只认左滑 ≥36px）。
//     结果是双向的坏：用户看不见它，不知道哪里能滑；而它又在游戏右上角吃掉按
//     下事件（MouseArea 抢到 press 后脚本按钮/WAIT/INPUTMOUSEKEY 都收不到），
//     形成一块「点了没反应、游戏也没反应」的静默死区。
//
// 现在的做法：
//   * **显眼标志**：贴所在项右缘、垂直居中的半透明药丸握把，里面三条横杠（用几何
//     图形拼，不依赖字体里有没有 ☰ 这个字形）。配色固定为「深底 + 白杠 + 白描边」，
//     任何主题的前景/背景色下都能看清；
//   * 挂在**舞台里**（Main.qml 的 Stage 子项）：坐标是画布逻辑像素，随舞台一起
//     等比缩放。挂在窗口坐标上会在 contain 的信箱黑边里、不跟随缩放，和画布脱节；
//   * **判定区**：整块 56×128 的热区（比药丸大一圈，手指不必精确压在 26×80 的
//     药丸上）——点按即开；向左拖 ≥ swipeThreshold 也开。阈值与点按容差按
//     **屏幕像素**算（乘上舞台的缩放），否则 0.5x 的舞台上「手指抖一下就变成
//     拖动」，点按会失灵。判定放在**抬手**这一刻，
//     不在拖动途中：模态抽屉在入场过渡里收到那次抬手会被 Qt 当成「点外部」而
//     立刻关掉（详见 onReleased 处的注释）；按下时药丸放大 8% 作为反馈；
//   * 竖直滑动/抖动不算点按（否则想滚动却把抽屉拉出来）；热区只占垂直居中的
//     一小段，右缘其余高度仍然归滚动条；
//   * 首次出现时脉冲三次把注意力引到握把上，之后静止，不打扰阅读。
//
// 依赖：只 import QtQuick / QtQuick.Controls（不 import 应用模块的任何类型），
// 因此可以按路径单独加载，见 src/eraengine/test/qml/tst_drawer_handle.qml。
// ---------------------------------------------------------------------------
Item {
    id: root

    // 要拉开的抽屉（只用到 opened / open()）。为 null 时仍显示标志，但不响应。
    property Drawer drawer: null
    // 把「向左拖」认成开抽屉的最短距离，同时用作点按容差。
    // 单位是**屏幕像素（≈dp）**，不是舞台逻辑像素：见 deviceScale()。
    property int swipeThreshold: 28
    // 首次出现时的脉冲提示（测试里关掉，避免和坐标/时序断言抢时序）。
    property bool attention: true

    // 热区：比药丸大一圈，手指不必压在细细的握把上。
    // 尺寸是**舞台逻辑像素**（本组件挂在 Stage 里，随舞台等比缩放）：26×80 的
    // 药丸在 760×480 的画布上约 4 行字高，手机 0.5x 显示时仍有 ~13×40 dp。
    implicitWidth: 56
    implicitHeight: 128

    // 只响应一次「打开」：已经开着（或正在开）就什么都不做。
    function openDrawer() {
        if (drawer !== null && !drawer.opened)
            drawer.open();
    }

    // 本组件到窗口的缩放倍数（Stage 的 contain 缩放在这里被摊平）。
    // 每次事件现算，不用属性绑定：mapToItem() 不是可绑定属性，舞台缩放变了
    // （转屏、改字号导致舞台尺寸变化）绑定不会重算，会留下过期的倍数。
    function deviceScale() {
        if (root.width <= 0)
            return 1;
        const origin = root.mapToItem(null, 0, 0);
        const right = root.mapToItem(null, root.width, 0);
        return Math.max(0.01, Math.abs(right.x - origin.x) / root.width);
    }

    Rectangle {
        id: grip
        objectName: "drawerHandleGrip"
        anchors.right: parent.right
        anchors.verticalCenter: parent.verticalCenter
        width: 26
        height: 80
        radius: width / 2
        color: Qt.rgba(0, 0, 0, 0.42)
        // 2 逻辑像素的描边：舞台缩到 0.5x 时还剩 1px，不会糊成一圈灰。
        border.width: 2
        border.color: Qt.rgba(1, 1, 1, 0.55)
        // 脉冲动画改的是 scale，这里给一个稳定的基准。
        scale: 1

        Column {
            objectName: "drawerHandleBars"
            anchors.centerIn: parent
            spacing: 5

            Repeater {
                model: 3
                Rectangle {
                    width: 16
                    height: 3
                    radius: 1.5
                    color: "white"
                    opacity: 0.92
                }
            }
        }
    }

    SequentialAnimation {
        id: attentionAnimation
        objectName: "drawerHandleAttention"
        loops: 3
        running: false
        NumberAnimation {
            target: grip
            property: "scale"
            to: 1.14
            duration: 240
            easing.type: Easing.OutQuad
        }
        NumberAnimation {
            target: grip
            property: "scale"
            to: 1.0
            duration: 300
            easing.type: Easing.InQuad
        }
    }

    // 脉冲是否已经播过（只播一次；测试会先清零再验证）。
    property bool attentionPlayed: false
    function playAttention() {
        if (!attention || attentionPlayed)
            return;
        attentionPlayed = true;
        attentionAnimation.start();
    }
    Component.onCompleted: if (visible)
        playAttention()
    onVisibleChanged: if (visible)
        playAttention()

    MouseArea {
        id: sensor
        anchors.fill: parent
        // 热区按下即独占：这个位置本来就没有「游戏点击」的语义，抬手一定开抽屉
        // （旧实现的死区正是因为既不开抽屉、也不把点击还给游戏）。
        preventStealing: true
        objectName: "drawerHandleSensor"

        property real pressX: 0
        property real pressY: 0

        // 按下就给视觉反馈：判定在抬手时才做（原因见下面 onReleased），中间这段
        // 时间必须让用户知道「按到了」。
        onPressed: event => {
            pressX = event.x;
            pressY = event.y;
            grip.scale = 1.08;
        }
        onReleased: event => {
            grip.scale = 1.0;
            // 抬手时才开抽屉，不在拖动途中开：
            // 模态抽屉（Drawer.modal）如果在入场过渡里收到这次抬手，Qt 会把它
            // 当成「点击抽屉外部」而立刻关掉 —— 实测 open() 后 250ms 内抬手，
            // 抽屉先 visible 再自己消失，用户看到的是「滑了没反应」。
            // 因此这里只在手势结束的这一刻判定：
            // 换成屏幕像素再比：舞台缩小后同一份逻辑像素只有一半，手指的抖动
            // 却是恒定的，直接用逻辑像素会把正常点按误判成拖动。
            const scale = root.deviceScale();
            const dx = (pressX - event.x) * scale;   // 向左为正
            const dy = (event.y - pressY) * scale;
            if (dx >= root.swipeThreshold && dx > Math.abs(dy)) {
                root.openDrawer();          // 向左拖 ≥ 阈值
                return;
            }
            // 竖直滑动（用户想滚动）或抖动不算点按。
            if (Math.abs(dx) > root.swipeThreshold || Math.abs(dy) > root.swipeThreshold)
                return;
            root.openDrawer();              // 点按
        }
        onCanceled: grip.scale = 1.0
    }
}
