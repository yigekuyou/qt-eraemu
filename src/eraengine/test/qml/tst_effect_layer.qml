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
// 后处理接口的验证（接口形状 + 接线 + 叠加链，不验证像素）
//
// 覆盖三部分：
//   1. C++ EffectController 的契约（描述符字段、z 排序、覆盖/删除、模式白名单、
//      上下移动）
//   2. QML EffectHost/EffectLayer 能否把四种目标正确实例化并定位
//   3. 着色器接线与多层叠加：params.kind → *.frag.qsb 的 URL 解析、uniform 槽位、
//      同目标的层按 z 串成链（后一层捕获前一层输出）
//
// 像素正确性要真后端 + 截图对比，不在这里做；.frag 能否编译由构建期的
// qt_add_shaders（qsb）保证。
// ---------------------------------------------------------------------------
TestCase {
    id: tc
    name: "EffectLayerInterface"
    when: windowShown
    visible: true

    // 可独立创建（QML_ELEMENT），不需要引擎实例。
    EffectController { id: ctl }

    Item {
        id: scene
        width: 400
        height: 300

        Item {
            id: composite
            anchors.fill: parent

            // 被捕获的「整个输出」
            Item {
                id: content
                anchors.fill: parent

                Rectangle {
                    id: backgroundRect
                    anchors.fill: parent
                    color: "#102030"
                    readonly property string effectName: "background"
                }

                // 「按钮」：不必是 Image，任何声明 effectName 的项都能被绑定。
                Rectangle {
                    id: buttonOk
                    readonly property string effectName: "button:ok"
                    x: 200
                    y: 120
                    width: 80
                    height: 28
                    color: "#405060"
                }

                // 未绑定的对象：没有 effectName / resourceName —— 后处理不该碰它。
                Rectangle {
                    id: unbound
                    x: 300
                    y: 200
                    width: 50
                    height: 20
                    color: "#203040"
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
    }

    Component {
        id: temporaryTarget
        Rectangle {
            property string effectName: "temp"
            width: 40
            height: 20
            color: "#304050"
        }
    }

    Component {
        id: engineComponent
        EraEngine {}
    }

    property var hostComponent: null
    property var fx: null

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
        ctl.clearRegions();
        ctl.enabled = true;
        ctl.mode = "stub";
    }

    function makeHost(extra) {
        const props = {
            contentRoot: content,
            stageRoot: composite,
            controller: ctl,
            mode: EffectController.RenderStub,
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

    // ---------------- 1b. 设置只作用于全局舞台层 ----------------

    function test_global_stage_only_touches_its_own_layer() {
        // 先绑一个按钮层（模拟调用方/调试窗口的绑定）。
        ctl.setLayer("btn", EffectController.Item, "button:ok", Qt.rect(0, 0, 0, 0),
                     { kind: "tint", amount: 0.4 }, true, 5);
        const before = ctl.layer("btn");

        ctl.setGlobalStage("stub");
        compare(ctl.layerIds().indexOf("global-stage") >= 0, true);
        compare(ctl.layer("global-stage").params.render, "stub");
        compare(ctl.layer("global-stage").target, EffectController.Whole);
        // 绑定层原封不动：参数、顺序、目标都没被设置项改掉。
        compare(JSON.stringify(ctl.layer("btn")), JSON.stringify(before), "设置不改绑定层");

        ctl.setGlobalStage("shader");
        compare(ctl.layer("global-stage").params.render, "shader");
        compare(ctl.layer("global-stage").renderMode, EffectController.RenderShader);
        verify(ctl.layer("global-stage").globalStage);
        compare(ctl.layer("global-stage").params.kind, "crt");
        compare(JSON.stringify(ctl.layer("btn")), JSON.stringify(before), "切换样式也不改绑定层");

        ctl.setGlobalStage("off");
        compare(ctl.layerIds().indexOf("global-stage"), -1, "关闭只删全局舞台层");
        compare(JSON.stringify(ctl.layer("btn")), JSON.stringify(before), "绑定层仍在");
        compare(ctl.layerIds(), ["btn"]);

        // 非法模式不改动任何东西。
        ctl.setGlobalStage("nonsense");
        compare(ctl.layerIds(), ["btn"]);
    }

    // ---------------- 2. QML 接线 ----------------

    function test_engine_setting_reaches_stage_host() {
        const engine = createTemporaryObject(engineComponent, scene);
        verify(engine);
        const component = Qt.createComponent("file://" + effectQmlPath + "/EraRender.qml");
        compare(component.status, Component.Ready, component.errorString());
        const render = createTemporaryObject(component, scene, { engine: engine });
        verify(render);
        const host = findChild(render, "stageEffectHost");
        verify(host);
        host.forceEnabled = true;

        engine.effects.setLayer("local", EffectController.Item, "background", Qt.rect(0, 0, 0, 0), {});
        engine.gui.postEffectMode = "stub";
        tryCompare(host, "layerCount", 2);
        compare(host.layerAt(0).layerId, "global-stage");
        compare(host.layerAt(0).captureItem.sourceItem, host.stageRoot);
        tryCompare(host.layerAt(1).visualItem, "parent", host.contentRoot);
        engine.gui.postEffectMode = "off";
        tryCompare(host, "layerCount", 1);
        compare(host.layerAt(0).layerId, "local");
        compare(host.layerAt(0).renderMode, EffectController.RenderStub);
    }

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
        compare(fx.layerAt(0).visualItem.width, scene.width);
        compare(fx.layerAt(0).visualItem.height, scene.height);

        // Image：解析到具体图片并跟随它的几何
        tryCompare(fx.layerAt(1), "targetItem", pic);
        compare(fx.layerAt(1).visualItem.x, 16);
        compare(fx.layerAt(1).visualItem.y, 24);
        compare(fx.layerAt(1).visualItem.width, 64);
        compare(fx.layerAt(1).visualItem.height, 48);

        // Rect：按舞台坐标落到矩形上，且捕获区就是该矩形
        const zoneLayer = fx.layerAt(2);
        compare(zoneLayer.visualItem.x, 40);
        compare(zoneLayer.visualItem.y, 50);
        compare(zoneLayer.visualItem.width, 120);
        compare(zoneLayer.visualItem.height, 60);
        compare(zoneLayer.captureRect, Qt.rect(40, 50, 120, 60));
    }

    function test_item_target_binds_button_background() {
        makeHost();
        ctl.setLayer("bg", EffectController.Item, "background", Qt.rect(0, 0, 0, 0), {});
        ctl.setLayer("btn", EffectController.Item, "button:ok", Qt.rect(0, 0, 0, 0), {});
        tryCompare(fx, "layerCount", 2);

        const bg = fx.layerAt(0);
        const btn = fx.layerAt(1);
        compare(bg.targetKind, EffectController.Item);
        tryCompare(bg, "targetItem", backgroundRect);
        compare(bg.visualItem.width, scene.width, "背景项按自身几何捕获");
        tryCompare(btn, "targetItem", buttonOk);
        compare(btn.visualItem.x, 200);
        compare(btn.visualItem.y, 120);
        compare(btn.visualItem.width, 80);
        compare(btn.visualItem.height, 28);
        verify(bg.outputItem !== null, "绑定项在 stub 下正常渲染");
    }

    function test_item_target_wildcard_is_debug_only_but_resolves() {
        makeHost();
        ctl.setLayer("btn", EffectController.Item, "button:*", Qt.rect(0, 0, 0, 0), {});
        tryCompare(fx, "layerCount", 1);
        tryCompare(fx.layerAt(0), "targetItem", buttonOk);
    }

    function test_only_bound_objects_are_processed() {
        makeHost();
        // 没有绑定任何名字 → 后处理层一个都不存在。
        compare(fx.layerCount, 0);

        // 只绑定按钮：未绑定的对象不受影响（targetItem 指向按钮本身）。
        ctl.setLayer("btn", EffectController.Item, "button:ok", Qt.rect(0, 0, 0, 0), {});
        tryCompare(fx, "layerCount", 1);
        tryCompare(fx.layerAt(0), "targetItem", buttonOk);
        verify(fx.layerAt(0).targetItem !== unbound, "未绑定对象不会被捕获");

        // 绑定一个不存在的名字：层存在但不渲染（宁可不画，也不画错对象）。
        ctl.setLayer("missing", EffectController.Item, "button:nope", Qt.rect(0, 0, 0, 0), {});
        tryCompare(fx, "layerCount", 2);
        compare(fx.layerAt(1).targetItem, null);
        compare(fx.layerAt(1).visualItem.visible, false);
        compare(fx.layerAt(1).outputItem, null);
    }

    function test_item_target_follows_geometry_and_survives_rebuild() {
        makeHost();
        const tempTarget = temporaryTarget.createObject(content, { x: 10, y: 10 });
        ctl.setLayer("temp", EffectController.Item, "temp", Qt.rect(0, 0, 0, 0), {});
        tryCompare(fx, "layerCount", 1);
        const layer = fx.layerAt(0);
        tryCompare(layer, "targetItem", tempTarget);
        compare(layer.visualItem.x, 10);

        tempTarget.x = 24;
        tryCompare(layer.visualItem, "x", 24);

        tempTarget.effectName = "reused";
        tryCompare(layer, "targetItem", null);
        tempTarget.effectName = "temp";
        tryCompare(layer, "targetItem", tempTarget);

        // 模拟委托回收：旧项销毁后重新解析到新建的同名项。
        tempTarget.destroy();
        const replacement = createTemporaryObject(temporaryTarget, content,
                                                  { x: 12, y: 34, width: 56 });
        tryVerify(function() { return layer.targetItem === replacement; }, 3000,
                  "旧目标销毁后重解析到新项");
        compare(layer.visualItem.x, 12);
    }

    function test_item_layers_stack_by_identity() {
        makeHost();
        ctl.setLayer("a", EffectController.Item, "button:ok", Qt.rect(0, 0, 0, 0), {});
        ctl.setLayer("b", EffectController.Item, "button:*", Qt.rect(0, 0, 0, 0), {});
        ctl.setLayer("c", EffectController.Item, "background", Qt.rect(0, 0, 0, 0), {});
        tryCompare(fx, "layerCount", 3);

        tryCompare(fx.layerAt(0), "targetItem", buttonOk);
        tryCompare(fx.layerAt(1), "inputItem", fx.layerAt(0).outputItem);
        compare(fx.layerAt(2).inputItem, null, "不同按钮/背景不串联");
    }

    function test_image_target_objectname_compat() {
        makeHost();
        ctl.setLayer("img", EffectController.Image, "compat", Qt.rect(0, 0, 0, 0), {});
        tryCompare(fx, "layerCount", 1);
        tryCompare(fx.layerAt(0), "targetItem", picCompat);
        compare(fx.layerAt(0).visualItem.x, 100);
    }

    function test_unresolved_image_is_skipped() {
        makeHost();
        ctl.setLayer("img", EffectController.Image, "no-such-image", Qt.rect(0, 0, 0, 0), {});
        tryCompare(fx, "layerCount", 1);
        const layer = fx.layerAt(0);
        compare(layer.targetItem, null);
        compare(layer.visualItem.visible, false, "解析不到图片时不渲染，也不报错");
    }

    function test_enabled_and_mode_gate() {
        makeHost();
        ctl.setLayer("w", EffectController.Whole, "", Qt.rect(0, 0, 0, 0), {});
        tryCompare(fx, "layerCount", 1);

        ctl.enabled = false;
        tryCompare(fx, "layerCount", 0);

        ctl.enabled = true;
        tryCompare(fx, "layerCount", 1);

        // mode 只是「层没写 params.render」时的默认路径，不再是全局总开关：
        // 设置里的后处理关闭不能顺手把绑定层也删掉/关掉。
        fx.mode = EffectController.RenderOff;
        tryCompare(fx, "layerCount", 1);
        verify(fx.layerAt(0).outputItem === null, "默认路径 off → 本层透传");
        ctl.setLayer("w", EffectController.Whole, "", Qt.rect(0, 0, 0, 0), { render: "stub" });
        tryVerify(() => fx.layerAt(0) && fx.layerAt(0).renderMode === EffectController.RenderStub);
        ctl.setLayer("w", EffectController.Whole, "", Qt.rect(0, 0, 0, 0), { render: "unknown" });
        tryVerify(() => fx.layerAt(0) && fx.layerAt(0).renderMode === EffectController.RenderOff);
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
        const tex = fx.layerAt(0).captureItem.textureSize;
        compare(tex.width, Math.round(scene.width * 2));
        compare(tex.height, Math.round(scene.height * 2));
    }

    // ---------------- 3. 着色器接线 ----------------

    function test_shader_url_from_kind() {
        makeHost({ mode: EffectController.RenderShader });
        ctl.setLayer("crt", EffectController.Whole, "", Qt.rect(0, 0, 0, 0), { kind: "crt" });
        tryCompare(fx, "layerCount", 1);
        compare(fx.layerAt(0).shaderKind, "crt");
        compare(fx.layerAt(0).shaderUrl, "qrc:/shaders/crt.frag.qsb",
                "params.kind 拼成内置 .qsb 的 URL（构建期 qt_add_shaders 的产物）");
    }

    function test_shader_url_explicit_and_base() {
        makeHost({ shaderBase: "/tmp/emuera-fx" });
        ctl.setLayer("tint", EffectController.Whole, "", Qt.rect(0, 0, 0, 0), { kind: "tint" });
        ctl.setLayer("custom", EffectController.Whole, "", Qt.rect(0, 0, 0, 0),
                     { kind: "crt", shader: "file:///tmp/hot/foo.frag.qsb" });
        tryCompare(fx, "layerCount", 2);

        compare(fx.layerAt(0).shaderUrl, "/tmp/emuera-fx/tint.frag.qsb",
                "shaderBase 可换成热调目录");
        compare(fx.layerAt(1).shaderUrl, "file:///tmp/hot/foo.frag.qsb",
                "params.shader 显式 URL 优先于 kind");
    }

    function test_shader_mode_maps_uniforms() {
        makeHost({ mode: EffectController.RenderShader });
        ctl.setLayer("tint", EffectController.Whole, "", Qt.rect(0, 0, 0, 0), {
            kind: "tint", intensity: 0.2, amount: 0.5, aux0: 1, aux1: -0.5,
            vec0: [0.1, 0.2, 0.3, 0.4]
        });
        tryCompare(fx, "layerCount", 1);

        const layer = fx.layerAt(0);
        // 参数走固定槽位，即使未构建内置着色器也要正确绑定。
        fuzzyCompare(layer.uniformIntensity, 0.2, 0.0001);
        fuzzyCompare(layer.uniformAmount, 0.5, 0.0001);
        fuzzyCompare(layer.uniformAux0, 1, 0.0001);
        fuzzyCompare(layer.uniformAux1, -0.5, 0.0001);
        fuzzyCompare(layer.uniformVec0.x, 0.1, 0.0001);
        fuzzyCompare(layer.uniformVec0.y, 0.2, 0.0001);
        fuzzyCompare(layer.uniformVec0.z, 0.3, 0.0001);
        fuzzyCompare(layer.uniformVec0.w, 0.4, 0.0001);
    }

    function test_vec0_accepts_rgb_only() {
        makeHost({ mode: EffectController.RenderShader });
        ctl.setLayer("tint", EffectController.Whole, "", Qt.rect(0, 0, 0, 0),
                     { kind: "tint", vec0: [1, 0.5, 0.25] });
        tryCompare(fx, "layerCount", 1);
        const v = fx.layerAt(0).uniformVec0;
        fuzzyCompare(v.x, 1, 0.0001);
        fuzzyCompare(v.w, 1, 0.0001);
    }

    function test_install_stack_demo() {
        makeHost();
        ctl.installStackDemo();
        compare(ctl.layerIds(), ["demo-crt", "demo-tint"]);
        compare(ctl.layer("demo-crt").params.kind, "crt");
        compare(ctl.layer("demo-tint").params.kind, "tint");
        compare(ctl.layer("demo-tint").params.vec0.length, 4);

        tryCompare(fx, "layerCount", 2);
        compare(fx.layerAt(0).renderMode, EffectController.RenderShader);
        compare(fx.layerAt(1).renderMode, EffectController.RenderShader);
    }

    // ---------------- 4. 多层叠加 ----------------

    function test_stack_chains_whole_layers() {
        makeHost();
        ctl.setLayer("crt", EffectController.Whole, "", Qt.rect(0, 0, 0, 0), { kind: "crt" });
        ctl.setLayer("tint", EffectController.Whole, "", Qt.rect(0, 0, 0, 0), { kind: "tint" });
        ctl.setLayer("grain", EffectController.Whole, "", Qt.rect(0, 0, 0, 0), { kind: "tint" });
        tryCompare(fx, "layerCount", 3);

        const first = fx.layerAt(0);
        const second = fx.layerAt(1);
        const third = fx.layerAt(2);

        compare(first.inputItem, null, "链首直接捕获内容根");
        verify(first.outputItem !== null, "stub 模式下每层都有输出项");
        compare(second.inputItem, first.outputItem, "第二层吃第一层的输出");
        compare(third.inputItem, second.outputItem, "第三层吃第二层的输出");
        compare(first.stackKey, "whole");
    }

    function test_stack_isolated_by_target() {
        makeHost();
        ctl.setLayer("whole", EffectController.Whole, "", Qt.rect(0, 0, 0, 0), {});
        ctl.setLayer("img", EffectController.Image, "sample", Qt.rect(0, 0, 0, 0), {});
        ctl.setLayer("zone", EffectController.Rect, "", Qt.rect(40, 50, 120, 60), {});
        ctl.setLayer("zone2", EffectController.Rect, "", Qt.rect(40, 50, 120, 60), {});
        tryCompare(fx, "layerCount", 4);

        compare(fx.layerAt(0).stackKey, "whole");
        compare(fx.layerAt(1).stackKey, "image:sample");
        compare(fx.layerAt(2).stackKey, "rect:40:50:120:60");
        compare(fx.layerAt(1).inputItem, null, "不同目标不串联");
        compare(fx.layerAt(2).inputItem, null);
        compare(fx.layerAt(3).inputItem, fx.layerAt(2).outputItem,
                "目标完全相同（同一矩形）才串成一条链");
    }

    function test_stack_skips_passthrough_layer() {
        makeHost({ mode: EffectController.RenderShader });
        // shader 模式下「没有 URL」= 整层透传（kind 拼错时的降级）
        ctl.setLayer("broken", EffectController.Whole, "", Qt.rect(0, 0, 0, 0), {});
        ctl.setLayer("tint", EffectController.Whole, "", Qt.rect(0, 0, 0, 0), { kind: "tint" });
        tryCompare(fx, "layerCount", 2);

        const broken = fx.layerAt(0);
        compare(broken.shaderUrl, "");
        tryVerify(function() { return broken.outputItem === null; }, 2000,
                  "没有 URL 的层是透传，不隐藏上游");
        compare(fx.layerAt(1).inputItem, null, "链路跳过透传层，回到链首");
    }

    function test_stacking_can_be_disabled() {
        makeHost();
        ctl.setLayer("a", EffectController.Whole, "", Qt.rect(0, 0, 0, 0), {});
        ctl.setLayer("b", EffectController.Whole, "", Qt.rect(0, 0, 0, 0), {});
        tryCompare(fx, "layerCount", 2);
        verify(fx.layerAt(1).inputItem !== null);

        fx.stacking = false;
        tryVerify(function() { return fx.layerAt(1).inputItem === null; }, 2000,
                  "关掉叠加后各层独立捕获原图（A/B 对比用）");
    }

    function test_move_layer_reorders_chain() {
        makeHost();
        ctl.setLayer("a", EffectController.Whole, "", Qt.rect(0, 0, 0, 0), {}, true, 5);
        ctl.setLayer("b", EffectController.Whole, "", Qt.rect(0, 0, 0, 0), {}, true, 1);
        tryCompare(fx, "layerCount", 2);

        compare(ctl.layerIds(), ["b", "a"], "先按 z 排序");
        compare(fx.layerAt(0).layerId, "b");
        compare(fx.layerAt(0).inputItem, null);
        compare(fx.layerAt(1).inputItem, fx.layerAt(0).outputItem);

        verify(ctl.moveLayer("b", 1), "下移一层");
        compare(ctl.layerIds(), ["a", "b"]);
        // 链方向跟着新顺序变：a 变成链首
        tryVerify(function() {
            return fx.layerAt(0).layerId === "a"
                && fx.layerAt(0).inputItem === null
                && fx.layerAt(1).layerId === "b"
                && fx.layerAt(1).inputItem === fx.layerAt(0).outputItem;
        }, 2000, "调换上下层后叠加方向也跟着换");
    }

    function test_move_layer_bounds_and_renumber() {
        ctl.setLayer("a", EffectController.Whole, "", Qt.rect(0, 0, 0, 0), {}, true, 0);
        ctl.setLayer("b", EffectController.Whole, "", Qt.rect(0, 0, 0, 0), {}, true, 0);
        ctl.setLayer("c", EffectController.Whole, "", Qt.rect(0, 0, 0, 0), {}, true, 0);
        compare(ctl.layerIds(), ["a", "b", "c"], "同 z 保持加入顺序");

        verify(!ctl.moveLayer("a", -1), "已经在顶端的不能再上移");
        verify(!ctl.moveLayer("c", 1), "已经在底端的不能再下移");
        verify(!ctl.moveLayer("nope", 1), "不存在的 id 不改动");
        compare(ctl.layerIds(), ["a", "b", "c"]);

        verify(ctl.moveLayer("a", 1));
        compare(ctl.layerIds(), ["b", "a", "c"]);
        compare(ctl.layer("b").z, 0, "移动后 z 按新顺序重新编号");
        compare(ctl.layer("a").z, 1);
        compare(ctl.layer("c").z, 2);

        verify(ctl.moveLayer("a", 1));
        compare(ctl.layerIds(), ["b", "c", "a"]);
    }

    // ---------------- 5. 区域：先定义区域，再绑着色器 ----------------

    function test_region_define_and_bind() {
        makeHost({ mode: EffectController.RenderShader });
        const area = Qt.rect(120, 80, 300, 200);
        verify(ctl.defineRegion("zone", area));
        compare(ctl.regionIds(), ["zone"]);
        verify(ctl.setRegionLayer("zone-crt", "zone", { kind: "crt" }), "区域存在才建层");
        tryCompare(fx, "layerCount", 1);

        const layer = fx.layerAt(0);
        compare(layer.layerId, "zone-crt");
        compare(layer.regionId, "zone");
        compare(layer.targetKind, EffectController.Rect, "区域层在渲染侧就是 Rect");
        compare(layer.stackKey, "region:zone", "同区域才算同一条叠加流");
        compare(layer.shaderUrl, "qrc:/shaders/crt.frag.qsb");

        // 几何 = 区域（舞台逻辑像素），着色器项本身就被限制在区域内
        compare(layer.visualItem.x, 120);
        compare(layer.visualItem.y, 80);
        compare(layer.visualItem.width, 300);
        compare(layer.visualItem.height, 200);
        compare(layer.shaderEffectItem.width, 300);
        compare(layer.shaderEffectItem.height, 200);

        // 区域内是「覆盖」不是「替换」：不能把整个内容根藏掉
        const capture = layer.captureItem;
        verify(!capture.hideSource, "区域层不隐藏内容根");
        compare(capture.sourceRect.x, 120);
        compare(capture.sourceRect.y, 80);
        compare(capture.sourceRect.width, 300);
        compare(capture.sourceRect.height, 200);
    }

    function test_region_moves_bound_layers() {
        makeHost();
        ctl.defineRegion("zone", Qt.rect(10, 20, 100, 50));
        ctl.setRegionLayer("fx", "zone", {});
        tryCompare(fx, "layerCount", 1);
        compare(fx.layerAt(0).visualItem.x, 10);

        verify(ctl.defineRegion("zone", Qt.rect(30, 40, 120, 60)), "同 id 覆盖 = 移动区域");
        compare(ctl.layer("fx").rect.x, 30);
        tryVerify(function() {
            return fx.layerAt(0).visualItem.x === 30 && fx.layerAt(0).visualItem.height === 60;
        }, 2000, "区域动，绑定它的层跟着动（几何只存区域一处）");
    }

    function test_region_stacking_and_removal() {
        makeHost();
        ctl.defineRegion("zone", Qt.rect(0, 0, 200, 100));
        ctl.defineRegion("other", Qt.rect(0, 0, 200, 100));  // 同几何，不同区域
        verify(ctl.setRegionLayer("a", "zone", {}, true, 0));
        verify(ctl.setRegionLayer("b", "zone", {}, true, 1));
        verify(ctl.setRegionLayer("c", "other", {}, true, 2));
        tryCompare(fx, "layerCount", 3);

        compare(fx.layerAt(1).inputItem, fx.layerAt(0).outputItem, "同一区域叠成一条链");
        compare(fx.layerAt(2).inputItem, null, "几何相同但区域不同：不串联");
        compare(fx.layerAt(2).stackKey, "region:other");

        verify(!ctl.setRegionLayer("d", "missing", {}), "区域不存在时拒绝建层");
        compare(ctl.layerIds(), ["a", "b", "c"]);

        ctl.removeRegion("zone");
        compare(ctl.regionIds(), ["other"]);
        compare(ctl.layerIds(), ["c"], "绑定被删区域的层一起删掉");
        tryCompare(fx, "layerCount", 1);
    }

    function test_region_rejects_bad_input() {
        verify(!ctl.defineRegion("", Qt.rect(0, 0, 10, 10)), "空 id 不建区域");
        verify(!ctl.defineRegion("zero", Qt.rect(0, 0, 0, 10)), "零宽度不建区域");
        verify(!ctl.defineRegion("neg", Qt.rect(0, 0, -5, 10)), "负尺寸不建区域");
        compare(ctl.regionIds(), []);
    }

    function test_install_region_demo() {
        makeHost();
        ctl.installRegionDemo(Qt.rect(50, 60, 200, 120));
        compare(ctl.regionIds(), ["demo-region"]);
        compare(ctl.layerIds(), ["region-crt", "region-tint"]);
        compare(ctl.layer("region-crt").rect.width, 200);
        tryCompare(fx, "layerCount", 2);
        compare(fx.layerAt(0).renderMode, EffectController.RenderShader);
        compare(fx.layerAt(1).renderMode, EffectController.RenderShader);
    }
}