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
import QtQuick.Effects
import io.yigekuoyou.eraengine

// ---------------------------------------------------------------------------
// EffectLayer —— 一个后处理层的**渲染实现**
//
// 三个目标统一成同一条管线（因此只有一套代码）：
//
//   ShaderEffectSource{ sourceItem, sourceRect, live, hideSource } → 效果项
//
//   * Whole：sourceItem = 内容根，sourceRect 空（整块），hideSource = true
//   * Image：sourceItem = 解析到的 Image，sourceRect 空，hideSource = true
//   * Rect ：sourceItem = 内容根，sourceRect = 目标矩形，hideSource = false
//            （Qt 只能整项隐藏，不能只隐藏一块 —— 所以矩形层是「覆盖」而不是
//              「替换」，底下那份原图仍会画一次，属于可接受的重复绘制。）
//
// 为什么不直接用 Item.layer.effect：layer 捕获的是**整项**，没有 sourceRect，
// 表达不了 Rect；统一走 ShaderEffectSource 可以让三种目标共用一个实现。
//
// 坐标：本项由 EffectHost 注入几何，全部是**舞台逻辑像素**。
// 分辨率：textureSize = 舞台尺寸 × renderScale（renderScale 由调用方按窗口
//         缩放系数给，封顶 2），所以窗口放大不会把文字糊掉，窗口缩小也不浪费。
//
// mode：
//   "stub"   —— 用 MultiEffect（Qt 自带，无需 qsb）验证管线，肉眼可辨（去色）
//   "shader" —— 用 ShaderEffect + .qsb（等工具链就绪后启用）
// ---------------------------------------------------------------------------
Item {
    id: layer

    // ---- 接口（EffectHost 注入）----
    property var descriptor: ({})       // EffectController 的描述符
    property Item contentRoot: null     // 被捕获的内容根
    property var imageResolver: null    // function(name) -> Item
    property real renderScale: 1.0
    property string mode: "stub"

    // ---- 只读诊断（测试/调试用）----
    readonly property int targetKind: descriptor.target !== undefined
                                      ? Number(descriptor.target) : EffectController.Whole
    readonly property string layerId: descriptor.id !== undefined ? String(descriptor.id) : ""
    readonly property real layerZ: descriptor.z !== undefined ? Number(descriptor.z) : 0
    readonly property bool layerLive: descriptor.live === undefined ? true : Boolean(descriptor.live)
    readonly property string shaderUrl: (descriptor.params && descriptor.params.shader)
                                        ? String(descriptor.params.shader) : ""

    readonly property Item targetItem: {
        if (targetKind === EffectController.Image)
            return imageResolver ? imageResolver(String(descriptor.targetName || "")) : null;
        return contentRoot;
    }

    // 空 rect（宽高 <= 0）在 ShaderEffectSource 里表示「整项」。
    readonly property rect captureRect: {
        const r = descriptor.rect;
        return (targetKind === EffectController.Rect && r && r.width > 0 && r.height > 0)
               ? r : Qt.rect(0, 0, 0, 0);
    }

    z: layerZ
    visible: targetItem !== null && width > 0 && height > 0

    // ---- 几何：三种目标各自的定位 ----
    function syncGeometry() {
        if (!parent)
            return;
        if (targetKind === EffectController.Rect) {
            const r = descriptor.rect;
            if (r && r.width > 0 && r.height > 0) {
                x = r.x; y = r.y; width = r.width; height = r.height;
                return;
            }
        }
        if (targetKind === EffectController.Image) {
            const item = targetItem;
            if (item) {
                const p = item.mapToItem(parent, 0, 0);
                x = p.x; y = p.y;
                width = item.width;
                height = item.height;
                return;
            }
        }
        // Whole：铺满宿主（宿主与内容根同尺寸）
        x = 0; y = 0;
        width = parent.width;
        height = parent.height;
    }

    onTargetItemChanged: syncGeometry()
    Component.onCompleted: syncGeometry()

    // 图片目标的几何会随委托回收/滚动改变；内容根尺寸变化（窗口缩放）同理。
    Connections {
        target: layer.targetItem
        ignoreUnknownSignals: true
        function onXChanged() { layer.syncGeometry(); }
        function onYChanged() { layer.syncGeometry(); }
        function onWidthChanged() { layer.syncGeometry(); }
        function onHeightChanged() { layer.syncGeometry(); }
    }
    Connections {
        target: layer.contentRoot
        ignoreUnknownSignals: true
        function onWidthChanged() { layer.syncGeometry(); }
        function onHeightChanged() { layer.syncGeometry(); }
    }
    // 宿主尺寸变化（窗口缩放、布局）也要重定位：Whole 是铺满宿主。
    Connections {
        target: layer.parent
        ignoreUnknownSignals: true
        function onWidthChanged() { layer.syncGeometry(); }
        function onHeightChanged() { layer.syncGeometry(); }
    }

    // live=false 时由调用方显式触发重捕获（例如新文本落地、精灵帧变化）。
    function refresh() {
        capture.scheduleUpdate();
    }

    // ---- 唯一的捕获源 ----
    ShaderEffectSource {
        id: capture
        objectName: "effectCapture:" + layer.layerId
        anchors.fill: parent
        sourceItem: layer.targetItem
        sourceRect: layer.captureRect
        live: layer.layerLive
        // Rect 不能只隐藏一块内容，只能覆盖；Whole/Image 用替换语义。
        hideSource: layer.targetKind !== EffectController.Rect
    }

    // 捕获分辨率：renderScale==1 时不设，交给 Qt 用源尺寸（显式 Qt.size(0,0)
    // 会被当成字面 0×0，得到空纹理 —— 效果就是整块黑）。
    Binding {
        target: capture
        property: "textureSize"
        when: layer.renderScale !== 1 && layer.width > 0 && layer.height > 0
        value: Qt.size(Math.max(1, Math.round(layer.width * layer.renderScale)),
                       Math.max(1, Math.round(layer.height * layer.renderScale)))
    }

    // ---- 效果：stub 用 MultiEffect（无需 qsb）----
    MultiEffect {
        id: stubEffect
        anchors.fill: parent
        source: capture
        visible: layer.mode === "stub"
        // 验证用：整块去色。管线一通，画面立刻变灰；关掉 enabled 恢复。
        saturation: -1.0
    }

    // ---- 效果：自写 shader（需要 .qsb）----
    // 通用 uniform 槽位：QML 无法在运行时新增属性，而 ShaderEffect 只把**已声明的**
    // 属性映射成 uniform，所以参数化 shader 必须用这几个固定名字：
    //   float intensity / amount / aux0 / aux1，vec4 vec0
    // 描述符 params 里的同名键会写进这些槽位（见 Component.onCompleted）。
    // shader 没声明某个名字也无害，Qt 忽略多余属性。
    ShaderEffect {
        id: shaderEffect
        anchors.fill: parent
        visible: layer.mode === "shader" && layer.shaderUrl !== ""
        fragmentShader: layer.shaderUrl
        property variant source: capture

        // 用声明式绑定而不是 onCompleted 里赋值：delegate 的 descriptor 可能晚于
        // ShaderEffect 完成才赋值，命令式写法会读到默认空 map（且不会再重试）。
        readonly property var fxParams: layer.descriptor.params || ({})

        property real intensity: fxParams.intensity !== undefined ? Number(fxParams.intensity) : 0
        property real amount: fxParams.amount !== undefined ? Number(fxParams.amount) : 0
        property real aux0: fxParams.aux0 !== undefined ? Number(fxParams.aux0) : 0
        property real aux1: fxParams.aux1 !== undefined ? Number(fxParams.aux1) : 0
        property vector4d vec0: {
            const v = fxParams.vec0;
            if (v && v.length === 4)
                return Qt.vector4d(Number(v[0]), Number(v[1]), Number(v[2]), Number(v[3]));
            return Qt.vector4d(0, 0, 0, 0);
        }
    }
}