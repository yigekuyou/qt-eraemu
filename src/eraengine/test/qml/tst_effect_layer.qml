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

// ---------------------------------------------------------------------------
// 后处理接口的验证（第一阶段：只验证「接口形状 + 接线」，不验证像素）
//
// 覆盖两部分：
//   1. C++ EffectController 的契约（描述符字段、z 排序、覆盖/删除、模式白名单）
//   2. QML EffectHost/EffectLayer 能否把三种目标正确实例化并定位
//
// 像素正确性要等 .qsb 工具链就绪后用真后端跑截图对比，不在这里做。
// ---------------------------------------------------------------------------
TestCase {
    id: tc
    name: "EffectLayerInterface"
    when: windowShown

    // 可独立创建（QML_ELEMENT），不需要引擎实例。
    EffectController { id: ctl }

    Item {
        id: scene
        width: 400
        height: 300

        // 被捕获的「整个输出」
        Item {
            id: content
            anchors.fill: parent

            Rectangle {
                anchors.fill: parent
                color: "#102030"
            }

            // 「指定图片」：委托暴露 resourceName 即可被后处理层接管
            Image {
                id: pic
                property string resourceName: "sample"
                x: 16
                y: 24
                width: 64
                height: 48
                source: ""
            }

            // 兼容路径：老写法（objectName 约定）也应能解析
            Image {
                id: picCompat
                objectName: "emueraImage:compat"
                x: 100
                y: 24
                width: 32
                height: 32
                source: ""
            }
        }
    }

    property var hostComponent: null
    property var fx: null
    property var rectLayer: null

    function initTestCase() {
        hostComponent = Qt.createComponent("file://" + effectQmlPath + "/EffectHost.qml");
        if (hostComponent.status !== Component.Ready)
            fail("EffectHost.qml 加载失败：" + hostComponent.errorString());
    }

    function init() {
        if (fx) {
            fx.destroy();
            fx = null;
        }
        ctl.clearLayers();
        ctl.enabled = true;
        ctl.mode = "stub";
    }

    function makeHost(extra) {
        const props = {
            contentRoot: content,
            controller: ctl,
            mode: "stub",
            forceEnabled: true,     // 测试环境是 offscreen/software，强制打开
            width: scene.width,     // 真实用法是 anchors.fill: parent
            height: scene.height
        };
        if (extra) {
            for (const key in extra)
                props[key] = extra[key];
        }
        fx = hostComponent.createObject(scene, props);
        verify(fx !== null, "EffectHost 创建失败");
        return fx;
    }

    // ---------------- 1. C++ 契约 ----------------

    function test_descriptor_fields() {
        ctl.setLayer("w", EffectController.Whole, "", Qt.rect(0, 0, 0, 0), { kind: "crt" }, false, 7);
        compare(ctl.layerIds().length, 1);

        const d = ctl.layer("w");
        compare(d.id, "w");
        compare(d.target, EffectController.Whole);
        compare(d.targetName, "");
        compare(d.params.kind, "crt");
        compare(d.live, false);
        compare(d.z, 7);
        compare(ctl.layers.length, 1);
    }

    function test_z_order_stable() {
        ctl.setLayer("high", EffectController.Whole, "", Qt.rect(0, 0, 0, 0), {}, true, 5);
        ctl.setLayer("low", EffectController.Whole, "", Qt.rect(0, 0, 0, 0), {}, true, 1);
        ctl.setLayer("same-a", EffectController.Whole, "", Qt.rect(0, 0, 0, 0), {}, true, 3);
        ctl.setLayer("same-b", EffectController.Whole, "", Qt.rect(0, 0, 0, 0), {}, true, 3);

        compare(ctl.layerIds(),
                ["low", "same-a", "same-b", "high"],
                "按 z 升序；同 z 保持加入顺序");
    }

    function test_update_in_place_and_remove() {
        ctl.setLayer("w", EffectController.Whole, "", Qt.rect(0, 0, 0, 0), { v: 1 });
        ctl.setLayer("w", EffectController.Whole, "", Qt.rect(0, 0, 0, 0), { v: 2 });
        compare(ctl.layerIds().length, 1, "同 id 是覆盖，不是新增");
        compare(ctl.layer("w").params.v, 2);
        verify(ctl.layer("w").rect instanceof Object);

        ctl.removeLayer("w");
        compare(ctl.layerIds().length, 0);

        ctl.setLayer("a", EffectController.Whole, "", Qt.rect(0, 0, 0, 0), {});
        ctl.clearLayers();
        compare(ctl.layers.length, 0);
    }

    function test_mode_whitelist() {
        ctl.mode = "shader";
        compare(ctl.mode, "shader");
        ctl.mode = "off";
        compare(ctl.mode, "off");
        // 拼错保持原值，不落到未知模式
        ctl.mode = "garbage";
        compare(ctl.mode, "off");
    }

    function test_empty_id_ignored() {
        ctl.setLayer("", EffectController.Whole, "", Qt.rect(0, 0, 0, 0), {});
        compare(ctl.layers.length, 0);
    }

    // ---------------- 2. QML 接线 ----------------

    function test_host_builds_three_targets() {
        makeHost();
        compare(fx.layerCount, 0, "没有层时不实例化");

        ctl.setLayer("whole", EffectController.Whole, "", Qt.rect(0, 0, 0, 0), {});
        ctl.setLayer("img", EffectController.Image, "sample", Qt.rect(0, 0, 0, 0), {});
        ctl.setLayer("zone", EffectController.Rect, "", Qt.rect(40, 50, 120, 60), {});

        tryCompare(fx, "layerCount", 3);

        // z 全为 0：保持加入顺序
        const ids = [fx.layerAt(0).layerId, fx.layerAt(1).layerId, fx.layerAt(2).layerId];
        compare(ids, ["whole", "img", "zone"]);

        // Whole：铺满宿主
        compare(fx.layerAt(0).width, scene.width);
        compare(fx.layerAt(0).height, scene.height);

        // Image：解析到具体图片并跟随它的几何
        compare(fx.layerAt(1).targetItem, pic);
        compare(fx.layerAt(1).x, 16);
        compare(fx.layerAt(1).y, 24);
        compare(fx.layerAt(1).width, 64);
        compare(fx.layerAt(1).height, 48);

        // Rect：按舞台坐标落到矩形上，且捕获区就是该矩形
        const zoneLayer = fx.layerAt(2);
        compare(zoneLayer.x, 40);
        compare(zoneLayer.y, 50);
        compare(zoneLayer.width, 120);
        compare(zoneLayer.height, 60);
        compare(zoneLayer.captureRect, Qt.rect(40, 50, 120, 60));
    }

    function test_image_target_objectname_compat() {
        makeHost();
        ctl.setLayer("img", EffectController.Image, "compat", Qt.rect(0, 0, 0, 0), {});
        tryCompare(fx, "layerCount", 1);
        compare(fx.layerAt(0).targetItem, picCompat);
        compare(fx.layerAt(0).x, 100);
    }

    function test_unresolved_image_is_skipped() {
        makeHost();
        ctl.setLayer("img", EffectController.Image, "no-such-image", Qt.rect(0, 0, 0, 0), {});
        tryCompare(fx, "layerCount", 1);
        const layer = fx.layerAt(0);
        compare(layer.targetItem, null);
        compare(layer.visible, false, "解析不到图片时不渲染，也不报错");
    }

    function test_enabled_and_mode_gate() {
        makeHost();
        ctl.setLayer("w", EffectController.Whole, "", Qt.rect(0, 0, 0, 0), {});
        tryCompare(fx, "layerCount", 1);

        ctl.enabled = false;
        tryCompare(fx, "layerCount", 0);

        ctl.enabled = true;
        tryCompare(fx, "layerCount", 1);

        fx.mode = "off";
        tryCompare(fx, "layerCount", 0);
    }

    function test_live_flag_and_refresh() {
        makeHost();
        ctl.setLayer("w", EffectController.Whole, "", Qt.rect(0, 0, 0, 0), {}, false);
        tryCompare(fx, "layerCount", 1);
        compare(fx.layerAt(0).layerLive, false);
        // 只验证接口存在（真实的纹理更新要真后端才有意义）
        fx.refreshAll();
        verify(true);
    }

    function test_render_scale_feeds_texture_size() {
        makeHost({ renderScale: 2 });
        ctl.setLayer("w", EffectController.Whole, "", Qt.rect(0, 0, 0, 0), {});
        tryCompare(fx, "layerCount", 1);
        // 捕获纹理按 renderScale 放大，避免大窗口下文字被位图放大
        const tex = fx.layerAt(0).children[0].textureSize;
        compare(tex.width, Math.round(scene.width * 2));
        compare(tex.height, Math.round(scene.height * 2));
    }
}