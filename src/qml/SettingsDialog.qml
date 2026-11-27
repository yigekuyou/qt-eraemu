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
// Qt 文档（qmllint / ComponentBehavior: Bound）：颜色行的 delegate 与它的子对象
// 访问外层（dlg / picker）一律用 id；委托自己的 modelData 也要用委托的 id 限定。
pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import io.yigekuoyou.eraengine

// 设置对话框：字号 / 行高 / 制表符宽度 / 字体 / 颜色（文字/背景/选中/历史）。
// 另外一项「后处理（全局舞台）」：off / 验证(去色) / 着色器 —— 只作用于
// **global-stage 这一层**（整块舞台），按钮/图片/背景各自的绑定层不受它影响
// （绑定层由调用方用 EffectController.setLayer(..., Target.Item, 名字, ...) 管理）。
// 直接绑定 GuiManager 的属性（改即生效，控制台实时预览）；
// 「恢复默认」调 gui.resetToDefaults()，「保存」写回 emuera.config。
Dialog {
    id: dlg

    property GuiManager gui: null
    property var engine: null
    Connections {
        target: dlg.engine
        function onConfigSaveFinished(written) {
            if (written > 0) dlg.previewSnapshot = dlg.snapshot();
        }
    }
    readonly property var itemSpecs: engine ? engine.configItems() : []
    readonly property var previewProperties: ["fontName", "fontSize", "lineHeight", "tabWidth", "fps",
                                              "maxLog", "postEffectMode", "foreColor", "backColor",
                                              "focusColor", "logColor", "scrollLines", "sizableWindow",
                                              "maximized", "windowWidth", "windowHeight"]
    property var previewSnapshot: ({})

    function configSpec(key) {
        return itemSpecs.find(item => item.key === key);
    }
    function unlocked(key) {
        const spec = configSpec(key);
        return gui !== null && (!spec || !spec.locked);
    }
    function snapshot() {
        const values = {};
        if (gui) {
            for (const property of previewProperties)
                values[property] = gui[property];
        }
        return values;
    }
    onAboutToShow: previewSnapshot = snapshot()
    onRejected: {
        if (gui) {
            for (const key of Object.keys(previewSnapshot))
                gui[key] = previewSnapshot[key];
        }
    }

    title: qsTr("设置")
    modal: true
    parent: Overlay.overlay
    anchors.centerIn: parent
    margins: 12
    focus: true
    width: Math.max(0, Math.min(460, parent.width - 24))
    height: Math.min(implicitHeight, Math.max(0, parent.height - 24))
    standardButtons: Dialog.Ok | Dialog.Cancel

    // 取色器：目标属性名（"fore"/"back"/"focus"/"log"）
    ColorDialog {
        id: picker
        property string which: "fore"
        onAccepted: dlg.applyColor(which, selectedColor)
    }

    function colorOf(which) {
        if (!gui)
            return "#000000";
        if (which === "fore")
            return gui.foreColor;
        if (which === "back")
            return gui.backColor;
        if (which === "focus")
            return gui.focusColor;
        return gui.logColor;
    }
    function applyColor(which, c) {
        if (!gui)
            return;
        if (which === "fore")
            gui.foreColor = c;
        else if (which === "back")
            gui.backColor = c;
        else if (which === "focus")
            gui.focusColor = c;
        else
            gui.logColor = c;
    }

    contentItem: ScrollView {
        id: settingsScroll
        contentWidth: availableWidth
        implicitHeight: settingsContent.implicitHeight
        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

        Column {
            id: settingsContent
            spacing: 8
            width: settingsScroll.availableWidth

            Grid {
                id: settingsGrid
                width: parent.width
                columns: width < 320 ? 1 : 2
                columnSpacing: 12
                rowSpacing: 8

                Label {
                    text: qsTr("字号")
                }
                SpinBox {
                    readonly property var spec: dlg.configSpec("フォントサイズ")
                    enabled: dlg.unlocked("フォントサイズ")
                    from: spec ? spec.minimum : 6
                    to: spec ? spec.maximum : 128
                    value: dlg.gui ? dlg.gui.fontSize : 18
                    onValueModified: if (dlg.gui)
                        dlg.gui.fontSize = value
                }

                Label {
                    text: qsTr("行高")
                }
                SpinBox {
                    readonly property var spec: dlg.configSpec("一行の高さ")
                    enabled: dlg.unlocked("一行の高さ")
                    from: spec ? spec.minimum : 6
                    to: spec ? spec.maximum : 200
                    value: dlg.gui ? dlg.gui.lineHeight : 19
                    onValueModified: if (dlg.gui)
                        dlg.gui.lineHeight = value
                }

                Label {
                    text: qsTr("制表符宽度（半角列）")
                }
                SpinBox {
                    objectName: "tabWidthSpinBox"
                    readonly property var spec: dlg.configSpec("タブ幅")
                    enabled: dlg.unlocked("タブ幅")
                    from: spec ? spec.minimum : 0
                    to: spec ? spec.maximum : 64
                    editable: true
                    value: dlg.gui ? dlg.gui.tabWidth : 0
                    onValueModified: if (dlg.gui)
                        dlg.gui.tabWidth = value
                }

                Label {
                    text: qsTr("刷新帧率")
                }
                SpinBox {
                    readonly property var spec: dlg.configSpec("フレーム毎秒")
                    enabled: dlg.unlocked("フレーム毎秒")
                    from: spec ? spec.minimum : 1
                    to: spec ? spec.maximum : 120
                    value: dlg.gui ? dlg.gui.fps : 60
                    onValueModified: if (dlg.gui)
                        dlg.gui.fps = value
                }

                Label {
                    text: qsTr("历史行数")
                }
                SpinBox {
                    readonly property var spec: dlg.configSpec("履歴ログの行数")
                    enabled: dlg.unlocked("履歴ログの行数")
                    from: spec ? spec.minimum : 100
                    to: spec ? spec.maximum : 1000000
                    stepSize: 100
                    value: dlg.gui ? dlg.gui.maxLog : 5000
                    onValueModified: if (dlg.gui)
                        dlg.gui.maxLog = value
                }

                Label {
                    text: qsTr("后处理（全局舞台）")
                }
                ComboBox {
                    id: effectModeBox
                    enabled: dlg.unlocked("PostEffectMode")
                    // 只管理全局舞台那一层（id=global-stage）：
                    // 改这里不会动按钮/图片/背景的绑定层。
                    // off = 关闭；stub = MultiEffect（无需 .qsb，用来验证管线）；
                    // shader = 自写 .frag.qsb。
                    readonly property var modes: ["off", "stub", "shader"]
                    readonly property var labels: [
                        qsTr("关闭"),
                        qsTr("验证（去色）"),
                        qsTr("着色器")
                    ]
                    width: Math.max(0, Math.min(240, settingsGrid.columns === 1
                                                 ? settingsGrid.width : settingsGrid.width - 100))
                    model: labels
                    Component.onCompleted: syncFromGui()
                    function syncFromGui() {
                        const mode = dlg.gui ? dlg.gui.postEffectMode : "off";
                        currentIndex = Math.max(0, modes.indexOf(mode));
                    }
                    onActivated: function(index) {
                        if (dlg.gui)
                            dlg.gui.postEffectMode = effectModeBox.modes[index];
                    }
                    Connections {
                        target: dlg.gui
                        ignoreUnknownSignals: true
                        function onPostEffectModeChanged() { effectModeBox.syncFromGui(); }
                    }
                }

                Label {
                    text: qsTr("字体")
                }
                FontFamilyComboBox {
                    gui: dlg.gui
                    enabled: dlg.unlocked("フォント名")
                    width: Math.max(0, Math.min(240, settingsGrid.columns === 1
                                                 ? settingsGrid.width : settingsGrid.width - 100))
                }
            }

            Label {
                width: parent.width
                wrapMode: Text.WordWrap
                text: qsTr("设为 0 时，制表符固定占两个半角列。设为正数时，制表符推进到下一个制表位。")
            }

            // ---- 颜色 ----
            Repeater {
                model: [
                    {
                        key: "fore",
                        configKey: "文字色",
                        label: qsTr("文字色")
                    },
                    {
                        key: "back",
                        configKey: "背景色",
                        label: qsTr("背景色")
                    },
                    {
                        key: "focus",
                        configKey: "選択中文字色",
                        label: qsTr("选中文字色")
                    },
                    {
                        key: "log",
                        configKey: "履歴文字色",
                        label: qsTr("历史文字色")
                    }
                ]
                delegate: Flow {
                    id: colorRow
                    required property var modelData
                    spacing: 8
                    width: settingsContent.width
                    Label {
                        text: colorRow.modelData.label
                        width: 90
                    }
                    Rectangle {
                        width: 48
                        height: 32
                        border.color: "#888888"
                        color: dlg.colorOf(colorRow.modelData.key)
                    }
                    Label {
                        text: dlg.gui ? dlg.gui.colorToString(dlg.colorOf(colorRow.modelData.key)) : ""
                        width: 90
                    }
                    Button {
                        text: qsTr("选择…")
                        enabled: dlg.unlocked(colorRow.modelData.configKey)
                        height: Math.max(48, implicitHeight)
                        onClicked: {
                            picker.which = colorRow.modelData.key;
                            picker.selectedColor = dlg.colorOf(colorRow.modelData.key);
                            picker.open();
                        }
                    }
                }
            }

            Flow {
                width: parent.width
                spacing: 8
                Button {
                    text: qsTr("恢复默认")
                    onClicked: {
                        if (dlg.engine)
                            dlg.engine.resetAppearance();
                        else if (dlg.gui)
                            dlg.gui.resetToDefaults();
                    }
                }
                Button {
                    text: qsTr("保存到配置文件")
                    enabled: dlg.gui !== null
                    onClicked: {
                        if (dlg.engine) dlg.engine.saveConfigFiles();
                    }
                }
            }

            Label {
                width: parent.width
                wrapMode: Text.WordWrap
                text: qsTr("※ 修改即时生效；「保存到配置文件」写入 emuera.config")
                color: "#909090"
                font.pixelSize: 11
            }
        }

    }

    // 供「保存到配置文件」使用（由 Main.qml 注入）
}
