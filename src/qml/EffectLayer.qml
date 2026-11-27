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
// 一条管线处理四种目标：ShaderEffectSource → MultiEffect / ShaderEffect。
// Item / Image 的输出在目标旁绘制，保留原有变换、裁剪和兄弟项绘制顺序。
// Rect 将内容根的一块区域绘到矩形覆盖层，Whole 捕获含这些覆盖的舞台。
// 同目标串联时，当前层捕获前一层的效果项并隐藏它；链首捕获原目标。
// 捕获纹理按 renderScale 调整分辨率。params.render 选择渲染路径，缺省取宿主 mode。
// shader 使用 params.shader 或 shaderBase + "/" + params.kind + ".frag.qsb"。
// ---------------------------------------------------------------------------
Item {
    id: effectLayer

    // ---- 接口（EffectHost 注入）----
    property var descriptor: ({})       // EffectController 的描述符
    property Item sourceRoot: null     // Whole 捕获舞台，Rect 捕获内容根
    property Item rectParent: null
    property var targetResolver: null
    property real renderScale: 1.0
    property int mode: EffectController.RenderStub          // 宿主默认渲染路径（层可被 params.render 覆盖）
    // 链式叠加：上一层（同 stackKey）的效果项；null = 链首，直接捕获目标。
    property Item inputItem: null
    // 内置 shader 的前缀（qrc:/shaders 或热调目录）
    property string shaderBase: "qrc:/shaders"

    // ---- 只读诊断（测试/调试用）----
    readonly property int targetKind: descriptor.target !== undefined
                                      ? Number(descriptor.target) : EffectController.Whole
    readonly property string layerId: descriptor.id !== undefined ? String(descriptor.id) : ""
    readonly property real layerZ: descriptor.z !== undefined ? Number(descriptor.z) : 0
    readonly property bool layerLive: descriptor.live === undefined ? true : Boolean(descriptor.live)
    // 绑定到哪个区域（空 = 不是区域层）。区域由 EffectController::defineRegion 定义，
    // 几何（rect）由 C++ 同步投影过来，QML 不再自己算。
    readonly property string regionId: descriptor.region ? String(descriptor.region) : ""
    // 绑定目标的名字（Image / Item）；用于重新解析与诊断。
    readonly property string targetName: descriptor.targetName !== undefined
                                         ? String(descriptor.targetName) : ""

    readonly property var fxParams: descriptor.params || ({})
    // 每层渲染路径：描述符显式给 render 就用它（设置/调用方可以只改一层），
    // 否则用宿主默认值。设置项不再作为全局开关影响所有绑定层。
    readonly property int renderMode: descriptor.renderMode !== undefined
                                      && descriptor.renderMode !== EffectController.RenderInherit
                                      ? descriptor.renderMode : mode
    readonly property string shaderKind: fxParams.kind ? String(fxParams.kind) : ""
    readonly property string shaderUrl: {
        const explicit = fxParams.shader ? String(fxParams.shader) : "";
        if (explicit !== "")
            return explicit;
        return shaderKind !== "" ? shaderBase + "/" + shaderKind + ".frag.qsb" : "";
    }

    readonly property bool namedTarget: targetKind === EffectController.Image
                                        || targetKind === EffectController.Item
    readonly property string stackKey: {
        if (regionId !== "")
            return "region:" + regionId;
        if (namedTarget)
            return (targetKind === EffectController.Item ? "item:" : "image:") + targetName;
        if (targetKind === EffectController.Rect) {
            const r = descriptor.rect;
            return r ? ["rect", r.x, r.y, r.width, r.height].join(":") : "rect:";
        }
        return "whole";
    }

    readonly property bool chained: inputItem !== null
    readonly property Item match: namedTarget && targetResolver ? targetResolver(targetName) : null
    property Item resolvedItem: null
    readonly property Item targetItem: namedTarget ? resolvedItem : sourceRoot

    // 目标树的绑定求值期间不能移动输出项，否则同步触发 childrenChanged。
    onMatchChanged: Qt.callLater(commitMatch)
    function commitMatch() { resolvedItem = match; }

    // 空 rect（宽高 <= 0）在 ShaderEffectSource 里表示「整项」。
    readonly property rect captureRect: {
        const r = descriptor.rect;
        return (targetKind === EffectController.Rect && r && r.width > 0 && r.height > 0)
               ? r : Qt.rect(0, 0, 0, 0);
    }

    // ---- 效果项：本层真正画出来的东西 ----
    // outputItem 是下游（以及 EffectHost 的链）能捕获的东西：
    //   * stub            → MultiEffect
    //   * shader + 有 URL → ShaderEffect
    //   * shader + 无 URL → null（透传，链路跳过本层）
    //   * 编译失败        → null（同上，画面保持上一层/原图，不会黑屏）
    readonly property Item renderItem: renderMode === EffectController.RenderShader
                                       ? (shaderUrl !== "" ? shaderEffect : null)
                                       : (renderMode === EffectController.RenderStub ? stubEffect : null)
    readonly property int shaderStatus: shaderEffect.status
    // 测试/调试用：着色器项本身（确认它被限制在区域几何内）
    readonly property Item shaderEffectItem: shaderEffect
    readonly property bool renders: targetItem !== null && targetItem.visible
                                    && visual.parent !== null && visual.width > 0 && visual.height > 0
                                    && renderItem !== null
                                    && (renderMode !== EffectController.RenderShader
                                        || shaderStatus !== ShaderEffect.Error)
    readonly property Item outputItem: renders ? renderItem : null

    // ---- shader uniform 的诊断镜像（测试用；见下方槽位说明）----
    readonly property real uniformIntensity: shaderEffect.intensity
    readonly property real uniformAmount: shaderEffect.amount
    readonly property real uniformAux0: shaderEffect.aux0
    readonly property real uniformAux1: shaderEffect.aux1
    readonly property vector4d uniformVec0: shaderEffect.vec0

    readonly property alias visualItem: visual
    readonly property alias visualParent: visual.parent
    readonly property alias captureItem: capture

    // 保留 delegate 的归属，只有实际画图的 Item 移进原有场景的合成位置。
    // 捕获的是兄弟项或上一层输出，避免捕获自己的子树。
    Item {
        id: visual
        objectName: "effectOutput"
        parent: effectLayer.namedTarget ? (effectLayer.targetItem ? effectLayer.targetItem.parent : null)
                                 : (effectLayer.targetKind === EffectController.Rect
                                    ? effectLayer.rectParent : effectLayer.parent)
        visible: effectLayer.renders
        x: effectLayer.namedTarget ? (effectLayer.targetItem ? effectLayer.targetItem.x : 0) : effectLayer.captureRect.x
        y: effectLayer.namedTarget ? (effectLayer.targetItem ? effectLayer.targetItem.y : 0) : effectLayer.captureRect.y
        width: effectLayer.namedTarget ? (effectLayer.targetItem ? effectLayer.targetItem.width : 0)
                                 : (effectLayer.targetKind === EffectController.Rect
                                    ? effectLayer.captureRect.width : (parent ? parent.width : 0))
        height: effectLayer.namedTarget ? (effectLayer.targetItem ? effectLayer.targetItem.height : 0)
                                  : (effectLayer.targetKind === EffectController.Rect
                                     ? effectLayer.captureRect.height : (parent ? parent.height : 0))
        z: effectLayer.namedTarget && effectLayer.targetItem ? effectLayer.targetItem.z : effectLayer.layerZ
        scale: effectLayer.namedTarget && effectLayer.targetItem ? effectLayer.targetItem.scale : 1
        rotation: effectLayer.namedTarget && effectLayer.targetItem ? effectLayer.targetItem.rotation : 0
        transformOrigin: effectLayer.namedTarget && effectLayer.targetItem
                         ? effectLayer.targetItem.transformOrigin : Item.Center
        opacity: effectLayer.namedTarget && effectLayer.targetItem ? effectLayer.targetItem.opacity : 1
    }

    function refresh() {
        capture.scheduleUpdate();
    }

    ShaderEffectSource {
        id: capture
        objectName: "effectCapture:" + effectLayer.layerId
        visible: false  // 只作纹理，透传时也不额外画一份原图。
        anchors.fill: visual
        parent: visual
        sourceItem: effectLayer.renders ? (effectLayer.chained ? effectLayer.inputItem : effectLayer.targetItem) : null
        sourceRect: effectLayer.chained ? Qt.rect(0, 0, 0, 0) : effectLayer.captureRect
        live: effectLayer.layerLive
        hideSource: effectLayer.renders
                    && (effectLayer.chained || effectLayer.targetKind !== EffectController.Rect)
    }

    Binding {
        target: capture
        property: "textureSize"
        when: effectLayer.renderScale !== 1 && visual.width > 0 && visual.height > 0
        value: Qt.size(Math.max(1, Math.round(visual.width * effectLayer.renderScale)),
                       Math.max(1, Math.round(visual.height * effectLayer.renderScale)))
    }

    // ---- 效果：stub 用 MultiEffect（无需 qsb）----
    MultiEffect {
        id: stubEffect
        parent: visual
        anchors.fill: parent
        source: capture
        visible: effectLayer.renderMode === EffectController.RenderStub
        // 验证用：整块去色。管线一通，画面立刻变灰；关掉 enabled 恢复。
        saturation: -1.0
    }

    // ---- 效果：自写 shader（需要 .qsb）----
    // 通用 uniform 槽位：QML 无法在运行时新增属性，而 ShaderEffect 只把**已声明的**
    // 属性映射成 uniform，所以参数化 shader 必须用这几个固定名字：
    //   float intensity / amount / aux0 / aux1，vec4 vec0
    // 描述符 params 里的同名键会写进这些槽位。
    // shader 没声明某个名字也无害，Qt 忽略多余属性（找不到 uniform 位置就跳过）。
    ShaderEffect {
        id: shaderEffect
        parent: visual
        anchors.fill: parent
        visible: effectLayer.renderMode === EffectController.RenderShader && effectLayer.shaderUrl !== ""
                 && effectLayer.shaderStatus !== ShaderEffect.Error
        fragmentShader: effectLayer.renderMode === EffectController.RenderShader ? effectLayer.shaderUrl : ""
        property variant source: capture

        // 用声明式绑定而不是 onCompleted 里赋值：delegate 的 descriptor 可能晚于
        // ShaderEffect 完成才赋值，命令式写法会读到默认空 map（且不会再重试）。
        // 注意：这里不能再声明一个 var 型的辅助属性 —— ShaderEffect 把**所有**
        // 声明属性都当 uniform，var 类型会被判为非法 uniform。直接读 effectLayer.fxParams。
        property real intensity: effectLayer.fxParams.intensity !== undefined ? Number(effectLayer.fxParams.intensity) : 0
        property real amount: effectLayer.fxParams.amount !== undefined ? Number(effectLayer.fxParams.amount) : 0
        property real aux0: effectLayer.fxParams.aux0 !== undefined ? Number(effectLayer.fxParams.aux0) : 0
        property real aux1: effectLayer.fxParams.aux1 !== undefined ? Number(effectLayer.fxParams.aux1) : 0
        property vector4d vec0: {
            const v = effectLayer.fxParams.vec0;
            if (!v || v.length < 3)
                return Qt.vector4d(0, 0, 0, 0);
            // 允许只给 rgb：[r,g,b] 时 a 按 1 处理（当作「有这个颜色」）。
            return Qt.vector4d(Number(v[0]), Number(v[1]), Number(v[2]),
                               v.length > 3 ? Number(v[3]) : 1);
        }
    }
}