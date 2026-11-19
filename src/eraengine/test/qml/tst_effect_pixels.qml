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
import QtTest
import io.yigekuoyou.eraengine

TestCase {
    name: "EffectPixels"
    when: windowShown
    visible: true
    width: 120
    height: 120

    EffectController { id: ctl }
    Item {
        id: scene
        anchors.fill: parent
        Item {
            id: composite
            anchors.fill: parent
            Item {
                id: content
                anchors.fill: parent

                Rectangle {
                    anchors.fill: parent
                    color: "red"
                    readonly property string effectName: "background"
                }
                Item {
                    id: viewport
                    x: 10; y: 15
                    width: 30; height: 50
                    clip: true
                    Item {
                        id: document
                        Rectangle {
                            x: 5; width: 45; height: 50
                            color: "blue"
                            readonly property string effectName: "image:blue"
                            readonly property string resourceName: "blue"
                        }
                    }
                }
                Rectangle {
                    x: 40; y: 15; width: 35; height: 50
                    color: "lime"
                }
                Rectangle {
                    id: hiddenTarget
                    visible: false
                    x: 80; y: 15; width: 25; height: 25
                    color: "magenta"
                    readonly property string effectName: "title"
                    MouseArea {
                        anchors.fill: parent
                        onClicked: ++scene.clicks
                    }
                }
            }
        }
        property int clicks: 0
    }

    property Item host: null
    readonly property int api: GraphicsInfo.api

    function initTestCase() {
        const component = Qt.createComponent("file://" + effectQmlPath + "/EffectHost.qml");
        compare(component.status, Component.Ready, component.errorString());
        host = component.createObject(scene, { width: scene.width, height: scene.height,
            contentRoot: content, stageRoot: composite, controller: ctl });
        verify(host);
    }

    function init() {
        if (!host.effectAllowed || api === GraphicsInfo.Unknown)
            skip("需要可编程 Qt Quick 图形后端");
        ctl.clearLayers();
        hiddenTarget.visible = false;
        document.x = 0;
        scene.clicks = 0;
    }

    function bind(name, params) {
        ctl.setLayer("bound", EffectController.Item, name, Qt.rect(0, 0, 0, 0), params || {});
    }

    function pixelIs(x, y, color) {
        tryVerify(() => grabImage(scene).pixel(x, y).toString() === color,
                  1500, `(${x}, ${y}) expected ${color}`);
    }

    function grayAt(x, y, gray) {
        tryVerify(() => {
            const image = grabImage(scene);
            const r = image.red(x, y);
            return Math.abs(r - gray) <= 1 && r === image.green(x, y) && r === image.blue(x, y);
        }, 1500, `(${x}, ${y}) expected gray near ${gray}`);
    }

    function test_background_preserves_foreground() {
        bind("background");
        grayAt(5, 5, 76);
        pixelIs(50, 30, "#00ff00");
    }

    function test_target_keeps_parent_clip_and_scroll() {
        bind("image:blue");
        grayAt(20, 30, 29);
        grayAt(38, 30, 29);
        pixelIs(40, 30, "#00ff00");
        document.x -= 25;
        pixelIs(38, 30, "#ff0000");
        grayAt(20, 30, 29);
    }

    function test_hidden_target_and_input() {
        bind("title");
        compare(host.layerAt(0).targetItem, null);
        pixelIs(90, 30, "#ff0000");
        hiddenTarget.visible = true;
        tryCompare(host.layerAt(0), "targetItem", hiddenTarget);
        grayAt(90, 30, 105);
        mouseClick(scene, 90, 30);
        compare(scene.clicks, 1);
        hiddenTarget.visible = false;
        pixelIs(90, 30, "#ff0000");
    }

    function test_off_layer_does_not_draw_or_hide_source() {
        bind("background", { render: "off" });
        tryCompare(host.layerAt(0), "targetItem", content.children[0]);
        compare(host.layerAt(0).captureItem.sourceItem, null);
        pixelIs(5, 5, "#ff0000");
        pixelIs(50, 30, "#00ff00");
    }

    function test_failed_shader_keeps_source() {
        bind("background", { render: "shader", kind: "missing-effect-pixel-test" });
        tryVerify(() => host.layerAt(0).shaderStatus === ShaderEffect.Error);
        compare(host.layerAt(0).outputItem, null);
        pixelIs(5, 5, "#ff0000");
        pixelIs(50, 30, "#00ff00");
    }

    function test_whole_captures_local_and_rect_outputs() {
        if (!hasEffectShaders)
            skip("构建未提供内置着色器");
        bind("background");
        ctl.setLayer("rect", EffectController.Rect, "", Qt.rect(45, 20, 20, 20), {});
        ctl.setGlobalStage("shader");
        tryVerify(() => {
            const image = grabImage(scene);
            // 左上背景和矩形内的绿色都先去色，再由 CRT 处理。
            return image.red(5, 5) > 0 && image.red(5, 5) < 76
                   && image.red(5, 5) === image.green(5, 5)
                   && image.red(50, 30) > 0 && image.red(50, 30) === image.green(50, 30)
                   && image.green(70, 30) > 0 && image.red(70, 30) === 0;
        });
        ctl.setGlobalStage("off");
        grayAt(5, 5, 76);
        grayAt(50, 30, 150);
        pixelIs(70, 30, "#00ff00");
    }
}
