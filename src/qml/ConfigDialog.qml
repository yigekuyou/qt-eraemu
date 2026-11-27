pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import io.yigekuoyou.eraengine

Dialog {
    id: dlg
    required property var engine
    property GuiManager gui: engine.gui
    property var items: engine.configItems()
    property var edits: ({})
    property string saveError: ""
    title: qsTr("配置 / 设置")
    modal: true
    parent: Overlay.overlay
    anchors.centerIn: parent
    width: Math.min(parent.width - 24, 720)
    height: Math.min(parent.height - 24, 620)

    readonly property var groups: {
        const byId = {};
        for (const item of items)
            byId[item.groupId] = item.group;
        return Object.keys(byId).map(id => ({ id: Number(id), label: byId[id] }));
    }

    function labelFor(key) {
        const item = items.find(entry => entry.key === key);
        return item ? item.label : key;
    }

    function edit(item, value) {
        const next = Object.assign({}, edits);
        if (item.value === value)
            delete next[item.key];
        else
            next[item.key] = value;
        edits = next;
    }

    function commit() {
        engine.applyConfigEdits(edits);
    }
    Connections {
        target: dlg.engine
        function onConfigEditsFinished(ok) {
            if (ok) dlg.accept();
            else dlg.saveError = qsTr("无法保存配置。请检查输入、固定配置和游戏目录的写入权限。");
        }
    }

    onAboutToShow: {
        items = engine.configItems();
        saveError = "";
    }
    onClosed: edits = ({})

    contentItem: ColumnLayout {
        TabBar {
            id: tabs
            objectName: "configTabs"
            Layout.fillWidth: true
            Repeater {
                model: dlg.groups
                TabButton {
                    required property var modelData
                    text: modelData.label
                }
            }
        }
        ScrollView {
            id: scroll
            Layout.fillWidth: true
            Layout.fillHeight: true
            contentWidth: availableWidth
            clip: true

            ColumnLayout {
                width: scroll.availableWidth
                Repeater {
                    model: tabs.currentIndex < 0 || tabs.currentIndex >= dlg.groups.length ? []
                           : dlg.items.filter(item => item.groupId === dlg.groups[tabs.currentIndex].id)
                    delegate: RowLayout {
                        id: row
                        required property var modelData
                        readonly property var value: dlg.edits.hasOwnProperty(modelData.key)
                                                     ? dlg.edits[modelData.key] : modelData.value
                        Layout.fillWidth: true
                        Label {
                            text: row.modelData.label
                            Layout.fillWidth: true
                            wrapMode: Text.WordWrap
                            HoverHandler { id: labelHover }
                            ToolTip.visible: labelHover.hovered
                            ToolTip.delay: 400
                            ToolTip.text: row.modelData.locked
                                          ? qsTr("%1（由游戏配置固定）").arg(row.modelData.key)
                                          : row.modelData.key
                        }
                        Loader {
                            enabled: !row.modelData.locked
                            Layout.preferredWidth: Math.min(230, dlg.width / 2 - 24)
                            sourceComponent: {
                                switch (row.modelData.editor) {
                                case EraEngine.BoolEditor: return boolEditor;
                                case EraEngine.IntEditor: return intEditor;
                                case EraEngine.EnumEditor: return enumEditor;
                                case EraEngine.FontEditor: return fontEditor;
                                default: return textEditor;
                                }
                            }
                        }
                        Component {
                            id: boolEditor
                            CheckBox {
                                checked: row.value
                                onToggled: dlg.edit(row.modelData, checked)
                            }
                        }
                        Component {
                            id: intEditor
                            SpinBox {
                                from: row.modelData.minimum
                                to: row.modelData.maximum
                                editable: true
                                value: Number(row.value)
                                onValueModified: dlg.edit(row.modelData, value)
                            }
                        }
                        Component {
                            id: enumEditor
                            ComboBox {
                                objectName: row.modelData.key === "DirectoryLoadMode" ? "directoryLoadModeCombo"
                                            : row.modelData.key === "RealRounding" ? "realRoundingCombo" : ""
                                model: row.modelData.choices
                                textRole: "label"
                                valueRole: "value"
                                currentIndex: model.findIndex(choice => choice.value === row.value)
                                onActivated: index => dlg.edit(row.modelData, valueAt(index))
                            }
                        }
                        Component {
                            id: fontEditor
                            ComboBox {
                                objectName: "fontFamilyComboBox"
                                model: dlg.gui.availableFontFamilies()
                                currentIndex: {
                                    const index = model.findIndex(family => family.toLowerCase() === String(row.value).toLowerCase());
                                    return index >= 0 ? index : model.indexOf(dlg.gui.consoleFontName);
                                }
                                onActivated: index => dlg.edit(row.modelData, textAt(index))
                            }
                        }
                        Component {
                            id: textEditor
                            TextField {
                                text: row.value
                                onTextEdited: dlg.edit(row.modelData, text)
                            }
                        }
                    }
                }
            }
        }
        Label {
            Layout.fillWidth: true
            visible: dlg.saveError.length > 0
            wrapMode: Text.WordWrap
            text: dlg.saveError
        }
    }

    footer: Pane {
        // Nest the button box so Dialog does not auto-accept before saving.
        contentItem: DialogButtonBox {
            standardButtons: DialogButtonBox.Save | DialogButtonBox.Cancel
            onAccepted: dlg.commit()
            onRejected: dlg.reject()
        }
    }
}
