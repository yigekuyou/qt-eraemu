import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import io.yigekuoyou.eraengine

Dialog {
    id: dlg
    required property EraEngine engine
    title: qsTr("デバッグウインドウ / 调试")
    modal: false
    parent: Overlay.overlay
    anchors.centerIn: parent
    width: Math.min(parent.width - 24, 700)
    height: Math.min(parent.height - 24, 500)
    standardButtons: Dialog.Close

    ColumnLayout {
        anchors.fill: parent
        GroupBox {
            title: qsTr("装载诊断")
            Layout.fillWidth: true
            Layout.fillHeight: true
            ScrollView {
                anchors.fill: parent
                clip: true
                Column {
                    width: parent.width
                    spacing: 4
                    Repeater {
                        model: dlg.engine.parseDiagnosticTexts()
                        delegate: Label {
                            required property string modelData
                            width: parent.width
                            text: modelData
                            wrapMode: Text.Wrap
                        }
                    }
                }
            }
        }
    }
}