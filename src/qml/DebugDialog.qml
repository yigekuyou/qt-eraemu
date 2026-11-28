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
import QtQuick.Controls
import QtQuick.Layouts
import io.yigekuoyou.eraengine

// ---------------------------------------------------------------------------
// 调试窗口
//
//   装载诊断 —— 解析期诊断文本（装载失败/警告）
//   后处理层 —— EffectController 的可视化：模式（全局舞台设置）、层的上下移动与
//               删除，以及「叠加测试」（整屏 crt → tint）和「区域测试」
//               （先定义区域，再把 crt → tint 绑到区域上）。
//
// 同目标按列表的 z 顺序串联，跨目标按舞台合成顺序处理。
// 移动按钮走 EffectController::moveLayer()，它会把 z 按新顺序重新编号。
// 区域列表显示「区域 id @ x,y 宽×高」；区域一动，绑定它的层跟着动。
// ---------------------------------------------------------------------------
Dialog {
    id: dlg
    required property var engine
    property bool diagnosticsOnly: false
    title: diagnosticsOnly ? qsTr("装载诊断") : qsTr("调试窗口")
    modal: false
    parent: Overlay.overlay
    anchors.centerIn: parent
    width: Math.min(parent.width - 24, 700)
    height: Math.min(parent.height - 24, 500)
    standardButtons: Dialog.Close

    readonly property var effects: dlg.engine ? dlg.engine.effects : null
    readonly property var modeModel: ["off", "stub", "shader"]

    // 装载诊断的纯文本。诊断是给人看/往 issue 里贴的，所以整块做成只读、
    // 可选择的文本（不再是一条条 Label：跨行选择、Ctrl+C、右键复制都要能用）。
    readonly property string diagnosticsText:
        dlg.engine ? dlg.engine.parseDiagnosticTexts().join("\n") : ""

    function copyDiagnostics(): void {
        if (dlg.diagnosticsText.length === 0)
            return;
        // 走引擎既有的剪贴板出口（与「复制日志到剪贴板」同一路径），
        // 不依赖文本区当前是否有选区/焦点。
        if (dlg.engine)
            dlg.engine.copyTextToClipboard(dlg.diagnosticsText);
    }

    // 层序的可读形式。绑定里显式读 effects.layers，才能在 layersChanged 时刷新
    // （layerIds() 是 C++ 方法，QML 不追踪它的内部读取）。
    readonly property string orderText: {
        const ctl = dlg.effects;
        if (!ctl)
            return "";
        const layers = ctl.layers;
        if (layers.length === 0)
            return qsTr("（当前没有层）");
        const ids = [];
        for (let i = 0; i < layers.length; ++i)
            ids.push(layers[i].id);
        return ids.join("  →  ");
    }

    // 已定义区域（区域是舞台逻辑坐标里的一块：先定义区域，再把层绑上去）。
    readonly property string regionText: {
        const ctl = dlg.effects;
        if (!ctl)
            return "";
        const regions = ctl.regions;
        if (regions.length === 0)
            return qsTr("（没有区域）");
        const parts = [];
        for (let i = 0; i < regions.length; ++i) {
            const r = regions[i].rect;
            parts.push(regions[i].id + " @ " + r.x + "," + r.y
                       + " " + r.width + "×" + r.height);
        }
        return parts.join("    ");
    }

    // 目标/参数的可读描述（列表里一行放下，超出省略）
    function describeTarget(d) {
        if (!d)
            return "";
        if (d.region)
            return qsTr("区域 %1").arg(d.region);
        const target = Number(d.target);
        if (target === EffectController.Item)
            return qsTr("绑定项 %1").arg(d.targetName || "");
        if (target === EffectController.Image)
            return qsTr("图片 %1").arg(d.targetName || "");
        if (target === EffectController.Rect) {
            const r = d.rect || ({});
            return qsTr("矩形 %1,%2 %3×%4").arg(r.x).arg(r.y).arg(r.width).arg(r.height);
        }
        return qsTr("整屏");
    }

    function isGlobalStage(d) {
        return d && d.globalStage;
    }

    function describeParams(d) {
        const p = (d && d.params) ? d.params : ({});
        const parts = [];
        if (p.render !== undefined)
            parts.push("render=" + p.render);
        if (p.kind !== undefined)
            parts.push("kind=" + p.kind);
        if (p.shader !== undefined)
            parts.push("shader=" + p.shader);
        for (const key of ["intensity", "amount", "aux0", "aux1"]) {
            if (p[key] !== undefined)
                parts.push(key + "=" + Number(p[key]).toFixed(2));
        }
        if (p.vec0 !== undefined)
            parts.push("vec0=[" + p.vec0.join(", ") + "]");
        return parts.join(" ");
    }

    ColumnLayout {
        anchors.fill: parent

        TabBar {
            id: tabs
            visible: !dlg.diagnosticsOnly
            Layout.fillWidth: true
            TabButton { text: qsTr("装载诊断") }
            TabButton { text: qsTr("后处理层") }
        }

        StackLayout {
            currentIndex: dlg.diagnosticsOnly ? 0 : tabs.currentIndex
            Layout.fillWidth: true
            Layout.fillHeight: true

            // ---- 装载诊断 ----
            ColumnLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                spacing: 4

                RowLayout {
                    Layout.fillWidth: true
                    Layout.leftMargin: 8
                    Layout.rightMargin: 8
                    Layout.topMargin: 8
                    spacing: 8

                    Label {
                        Layout.fillWidth: true
                        elide: Text.ElideRight
                        color: palette.mid
                        text: dlg.diagnosticsText.length === 0
                              ? qsTr("没有装载诊断。")
                              : qsTr("可选择文本（Ctrl+C 或右键）后复制")
                    }
                    Button {
                        text: qsTr("复制全部")
                        enabled: dlg.diagnosticsText.length > 0
                        onClicked: dlg.copyDiagnostics()
                    }
                }

                ScrollView {
                    id: diagnosticsScroll
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.leftMargin: 8
                    Layout.rightMargin: 8
                    Layout.bottomMargin: 8
                    clip: true

                    TextArea {
                        id: diagnosticsArea
                        // TextArea 的 implicitWidth 跟着最长行走，不显式跟随
                        // 视口的话换行失效、横向滚动条常驻。
                        width: diagnosticsScroll.availableWidth
                        text: dlg.diagnosticsText
                        textFormat: TextEdit.PlainText
                        readOnly: true
                        selectByMouse: true
                        // 点「复制全部」后焦点移走，选区仍然可见。
                        persistentSelection: true
                        wrapMode: TextArea.Wrap

                        // Qt Quick Controls 的 TextArea 不自带右键菜单，
                        // 这里补上「复制 / 全选」，与桌面端习惯一致。
                        TapHandler {
                            acceptedButtons: Qt.RightButton
                            onTapped: {
                                diagnosticsArea.forceActiveFocus();
                                diagnosticsMenu.popup();
                            }
                        }
                        Menu {
                            id: diagnosticsMenu
                            MenuItem {
                                text: qsTr("复制")
                                enabled: diagnosticsArea.selectedText !== ""
                                onTriggered: diagnosticsArea.copy()
                            }
                            MenuItem {
                                text: qsTr("全选")
                                enabled: diagnosticsArea.length > 0
                                onTriggered: diagnosticsArea.selectAll()
                            }
                            MenuItem {
                                text: qsTr("复制全部")
                                enabled: dlg.diagnosticsText.length > 0
                                onTriggered: dlg.copyDiagnostics()
                            }
                        }
                    }
                }
            }

            // ---- 后处理层 ----
            ColumnLayout {
                spacing: 8

                RowLayout {
                    Layout.fillWidth: true
                    Layout.margins: 8
                    // 控件自己会命令式改 checked/currentIndex（会打断绑定），
                    // 所以两个方向都显式同步。
                    Switch {
                        id: enabledSwitch
                        text: qsTr("启用")
                        Component.onCompleted: checked = dlg.effects ? dlg.effects.enabled : false
                        onToggled: if (dlg.effects) dlg.effects.enabled = checked
                        Connections {
                            target: dlg.effects
                            ignoreUnknownSignals: true
                            function onEnabledChanged() {
                                enabledSwitch.checked = dlg.effects.enabled;
                            }
                        }
                    }
                    Label { text: qsTr("全局舞台") }
                    ComboBox {
                        id: modeBox
                        model: dlg.modeModel
                        enabled: dlg.engine !== null
                        // 模式是**全局舞台设置**（GuiManager.postEffectMode）：
                        // 改这里等于改设置，会随「保存到配置文件」写进 emuera.config。
                        function syncFromSetting() {
                            const mode = dlg.engine ? dlg.engine.gui.postEffectMode : "off";
                            currentIndex = Math.max(0, dlg.modeModel.indexOf(mode));
                        }
                        Component.onCompleted: syncFromSetting()
                        onActivated: function(index) {
                            if (dlg.engine)
                                dlg.engine.gui.postEffectMode = dlg.modeModel[index];
                        }
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("全局舞台设置：与「设置」窗口里的「后处理（全局舞台）」是同一项")
                        Connections {
                            target: dlg.engine ? dlg.engine.gui : null
                            ignoreUnknownSignals: true
                            function onPostEffectModeChanged() { modeBox.syncFromSetting(); }
                        }
                    }
                    Item { Layout.fillWidth: true }
                    Button {
                        text: qsTr("叠加测试（crt → tint）")
                        enabled: dlg.effects !== null
                        onClicked: if (dlg.effects) dlg.effects.installStackDemo()
                    }
                    Button {
                        text: qsTr("区域测试")
                        enabled: dlg.effects !== null
                        onClicked: if (dlg.effects) {
                            // 区域放在舞台中央（舞台尺寸就是配置的 窗口宽/高）
                            const w = dlg.engine ? dlg.engine.gui.windowWidth : 760;
                            const h = dlg.engine ? dlg.engine.gui.windowHeight : 480;
                            const rw = Math.max(40, Math.round(w * 0.5));
                            const rh = Math.max(30, Math.round(h * 0.4));
                            dlg.effects.installRegionDemo(
                                Qt.rect(Math.round((w - rw) / 2), Math.round((h - rh) / 2),
                                        rw, rh));
                        }
                    }
                    Button {
                        text: qsTr("清空")
                        enabled: dlg.effects !== null
                                 && (dlg.effects.layers.some(d => !dlg.isGlobalStage(d))
                                     || dlg.effects.regions.length > 0)
                        onClicked: if (dlg.effects) {
                            for (const d of dlg.effects.layers) {
                                if (!dlg.isGlobalStage(d))
                                    dlg.effects.removeLayer(d.id);
                            }
                            dlg.effects.clearRegions();
                        }
                    }
                }

                // 绑定演示：绑定层只处理**被点名的对象**（见各自组件的
                // effectName）。取消绑定 = 删除对应 id 的层。
                RowLayout {
                    Layout.fillWidth: true
                    Layout.leftMargin: 8
                    Layout.rightMargin: 8
                    Label {
                        text: qsTr("绑定：")
                        color: palette.mid
                    }
                    Button {
                        text: qsTr("背景")
                        enabled: dlg.effects !== null
                        onClicked: if (dlg.effects)
                            dlg.effects.setLayer("bind-bg", EffectController.Item, "background",
                                                 Qt.rect(0, 0, 0, 0),
                                                 { render: "shader", kind: "tint", amount: 0.5,
                                                   vec0: [0.4, 0.7, 1.0, 1.0] }, true, 10)
                    }
                    Button {
                        text: qsTr("控制台")
                        enabled: dlg.effects !== null
                        onClicked: if (dlg.effects)
                            dlg.effects.setLayer("bind-console", EffectController.Item, "console",
                                                 Qt.rect(0, 0, 0, 0),
                                                 { render: "shader", kind: "crt", intensity: 0.35,
                                                   amount: 0.45 }, true, 11)
                    }
                    Button {
                        text: qsTr("任意按钮")
                        enabled: dlg.effects !== null
                        onClicked: if (dlg.effects)
                            dlg.effects.setLayer("bind-button", EffectController.Item, "button:*",
                                                 Qt.rect(0, 0, 0, 0),
                                                 { render: "shader", kind: "tint", amount: 0.6,
                                                   vec0: [1.0, 1.0, 0.3, 1.0] }, true, 12)
                    }
                    Item { Layout.fillWidth: true }
                    Label {
                        Layout.fillWidth: true
                        elide: Text.ElideRight
                        color: palette.mid
                        text: qsTr("只处理绑定的对象；未解析到目标时该层不渲染。")
                    }
                }

                Label {
                    Layout.leftMargin: 8
                    Layout.rightMargin: 8
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    color: palette.mid
                    text: qsTr("同一目标按列表顺序串联。先合成局部效果，再处理整块舞台。") + " "
                          + dlg.orderText
                }

                Label {
                    Layout.leftMargin: 8
                    Layout.rightMargin: 8
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    color: palette.mid
                    text: qsTr("区域：") + dlg.regionText
                }

                ListView {
                    id: layerList
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.margins: 8
                    clip: true
                    spacing: 2
                    model: dlg.effects ? dlg.effects.layers : []

                    delegate: Rectangle {
                        id: layerRow
                        required property var modelData
                        required property int index

                        width: layerList.width
                        height: 36
                        color: layerRow.index % 2 === 0 ? palette.base : palette.alternateBase

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 6
                            anchors.rightMargin: 6
                            spacing: 6

                            Label {
                                text: "#" + layerRow.index
                                color: palette.mid
                                Layout.preferredWidth: 28
                            }
                            Label {
                                Layout.fillWidth: true
                                elide: Text.ElideRight
                                text: layerRow.modelData.id + "  ·  " + dlg.describeTarget(layerRow.modelData)
                                      + "  ·  " + dlg.describeParams(layerRow.modelData)
                            }
                            Button {
                                text: "↑"
                                implicitWidth: 34
                                enabled: layerRow.index > 0 && !dlg.isGlobalStage(layerRow.modelData)
                                         && !dlg.isGlobalStage(dlg.effects.layers[layerRow.index - 1])
                                onClicked: dlg.effects.moveLayer(layerRow.modelData.id, -1)
                            }
                            Button {
                                text: "↓"
                                implicitWidth: 34
                                enabled: layerRow.index < layerList.count - 1 && !dlg.isGlobalStage(layerRow.modelData)
                                         && !dlg.isGlobalStage(dlg.effects.layers[layerRow.index + 1])
                                onClicked: dlg.effects.moveLayer(layerRow.modelData.id, 1)
                            }
                            Button {
                                text: "✕"
                                implicitWidth: 34
                                enabled: !dlg.isGlobalStage(layerRow.modelData)
                                onClicked: dlg.effects.removeLayer(layerRow.modelData.id)
                            }
                        }
                    }
                }
            }
        }
    }
}