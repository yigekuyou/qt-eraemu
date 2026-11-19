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
//   * Image：sourceItem = 解析到的图片，sourceRect 空，hideSource = true
//   * Item ：sourceItem = 解析到的任意绑定项（按钮/背景/标题……），语义同 Image
//   * Rect ：sourceItem = 内容根，sourceRect = 目标矩形，hideSource = false
//            （Qt 只能整项隐藏，不能只隐藏一块 —— 所以矩形层是「覆盖」而不是
//              「替换」，底下那份原图仍会画一次，属于可接受的重复绘制。）
//
// 区域（descriptor.region）就是 Rect 的一个特例：几何来自
// EffectController::defineRegion 定义的区域，QML 只按名字认流。区域移动时
// C++ 把新的 rect 投影到层上，这里跟着 syncGeometry() 走，不需要额外代码。
//
// 为什么不直接用 Item.layer.effect：layer 捕获的是**整项**，没有 sourceRect，
// 表达不了 Rect；统一走 ShaderEffectSource 可以让三种目标共用一个实现。
//
// 叠加（inputItem）：
//   同一个目标（stackKey 相同）的多层按 z 串成一条链 —— 后一层捕获前一层
//   **效果项**的输出来代替内容根，所以是真正的逐层叠加（crt → tint），
//   而不是各自拿原图各画一遍。链的解析在 EffectHost.previousOutput()。
//   inputItem === null 表示链首：直接捕获 targetItem。
//
// 坐标：本项由 EffectHost 注入几何，全部是**舞台逻辑像素**。
// 分辨率：textureSize = 舞台尺寸 × renderScale（renderScale 由调用方按窗口
//         缩放系数给，封顶 2），所以窗口放大不会把文字糊掉，窗口缩小也不浪费。
//
// 渲染路径（params.render，缺省取宿主 mode）：
//   "stub"   —— 用 MultiEffect（Qt 自带，无需 qsb）验证管线，肉眼可辨（去色）
//   "shader" —— 用 ShaderEffect + .qsb（构建期由 qt_add_shaders 烘好）
//   "off"    —— 本层透传（不渲染、不隐藏来源；其它层照常）
// 设置里的「后处理（全局舞台）」只写 global-stage 这一层的 render，
// 不会改到按钮/图片/背景的绑定层。
//
// shader 解析（params）：
//   params.shader —— 显式 URL（可以是 file: 热调目录），优先
//   params.kind   —— 内置名：拼成 shaderBase + "/" + kind + ".frag.qsb"
//                    例如 kind: "crt" → qrc:/shaders/crt.frag.qsb
// 都没给（或 kind 拼错）时本层是「透传」：不渲染、不隐藏上游，链路跳过它。
//
// 目标（descriptor.targetName）解析：
//   Image / Item 都通过 EffectHost.findTarget() 在内容树里按名字找项；
//   项被回收/重建（ListView 委托）时本层会重新解析，绝不抓着已销毁的 Item。
// ---------------------------------------------------------------------------
Item {
    id: layer

    // ---- 接口（EffectHost 注入）----
    property var descriptor: ({})       // EffectController 的描述符
    property Item contentRoot: null     // 被捕获的内容根
    property var imageResolver: null    // function(name) -> Item
    property real renderScale: 1.0
    property string mode: "stub"          // 宿主默认渲染路径（层可被 params.render 覆盖）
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
    readonly property string renderMode: fxParams.render !== undefined
                                         ? String(fxParams.render) : mode
    readonly property string shaderKind: fxParams.kind ? String(fxParams.kind) : ""
    readonly property string shaderUrl: {
        const explicit = fxParams.shader ? String(fxParams.shader) : "";
        if (explicit !== "")
            return explicit;
        return shaderKind !== "" ? shaderBase + "/" + shaderKind + ".frag.qsb" : "";
    }

    // 叠加的「流」：只有目标完全相同（同一区域 / 同一整块 / 同一图片 / 同一项 /
    // 同一矩形）才串成一条链，否则上一层输出的几何与本层对不上。Item 的最终
    // 判断由 EffectHost.sameTarget() 按项身份做（同名项可能被回收重建）。
    readonly property string stackKey: {
        if (regionId !== "")
            return "region:" + regionId;
        if (targetKind === EffectController.Item)
            return "item:" + targetName;
        if (targetKind === EffectController.Image)
            return "image:" + targetName;
        if (targetKind === EffectController.Rect) {
            const r = descriptor.rect;
            return r ? ["rect", r.x, r.y, r.width, r.height].join(":") : "rect:";
        }
        return "whole";
    }

    readonly property bool chained: inputItem !== null

    // ---- 目标项解析（Image / Item）----
    // 用属性 + 函数而不是纯绑定：委托被回收后需要**重新解析**，而函数式绑定
    // 不会因为内容树变化自动重跑。destroyed 时清空并排一次重解析。
    property Item resolvedItem: null

    function resolveTarget() {
        if (targetKind !== EffectController.Image && targetKind !== EffectController.Item) {
            resolvedItem = contentRoot;
            return;
        }
        const item = imageResolver && targetName !== "" ? imageResolver(targetName) : null;
        if (item !== resolvedItem)
            resolvedItem = item;
    }

    readonly property Item targetItem: resolvedItem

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
    readonly property Item renderItem: renderMode === "shader"
                                       ? (shaderUrl !== "" ? shaderEffect : null)
                                       : (renderMode === "stub" ? stubEffect : null)
    readonly property int shaderStatus: shaderEffect.status
    // 测试/调试用：着色器项本身（确认它被限制在区域几何内）
    readonly property Item shaderEffectItem: shaderEffect
    readonly property bool renders: targetItem !== null
                                    && renderItem !== null
                                    && (renderMode !== "shader"
                                        || shaderStatus !== ShaderEffect.Error)
    readonly property Item outputItem: renders ? renderItem : null

    // ---- shader uniform 的诊断镜像（测试用；见下方槽位说明）----
    readonly property real uniformIntensity: shaderEffect.intensity
    readonly property real uniformAmount: shaderEffect.amount
    readonly property real uniformAux0: shaderEffect.aux0
    readonly property real uniformAux1: shaderEffect.aux1
    readonly property vector4d uniformVec0: shaderEffect.vec0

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
        if (targetKind === EffectController.Image || targetKind === EffectController.Item) {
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
    onInputItemChanged: syncGeometry()
    onContentRootChanged: {
        resolveTarget();
        syncGeometry();
    }
    onDescriptorChanged: resolveTarget()
    Component.onCompleted: {
        resolveTarget();
        syncGeometry();
    }

    // 目标项被回收/重建（ListView 委托、舞台刷新）：不要抓着一个已销毁的项。
    // 先清空再排一次重解析 —— 委托通常在同一轮事件循环里重建。
    Connections {
        target: layer.resolvedItem
        ignoreUnknownSignals: true
        function onDestroyed() {
            layer.resolvedItem = null;
            Qt.callLater(layer.resolveTarget);
        }
    }

    // 目标项可能晚于本层出现（新舞台的委托、异步建的按钮）：解析不到时
    // 低频重试，直到绑定到真正的对象。只对 Image / Item 生效 —— Whole/Rect
    // 不需要找项。这让「只处理绑定的对象」在委托回收后仍然成立。
    Timer {
        interval: 500
        repeat: true
        running: (layer.targetKind === EffectController.Image
                  || layer.targetKind === EffectController.Item)
                 && layer.targetName !== "" && layer.resolvedItem === null
        onTriggered: layer.resolveTarget()
    }

    // 图片目标的几何会随委托回收/滚动改变；内容根尺寸变化（窗口缩放）同理。
    // 链式叠加时上一层与本层同几何，所以同样盯住它。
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
    // 链式叠加的上游也是 live=false 的话，需要一并刷新（上层刷新会重新读下层纹理）。
    function refresh() {
        capture.scheduleUpdate();
        if (inputItem && inputItem.refresh)
            inputItem.refresh();
    }

    // ---- 唯一的捕获源 ----
    // 链首（inputItem === null）捕获目标本身；链中捕获上一层效果项（整块，无 sourceRect）。
    ShaderEffectSource {
        id: capture
        objectName: "effectCapture:" + layer.layerId
        anchors.fill: parent
        sourceItem: layer.chained ? layer.inputItem : layer.targetItem
        sourceRect: layer.chained ? Qt.rect(0, 0, 0, 0) : layer.captureRect
        live: layer.layerLive
        // Rect 不能只隐藏一块内容，只能覆盖；Whole/Image 用替换语义。
        // 本层不渲染（透传/编译失败）时别隐藏来源，否则上游就被藏没了。
        hideSource: layer.renders
                    && (layer.chained || layer.targetKind !== EffectController.Rect)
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
        visible: layer.renderMode === "stub"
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
        anchors.fill: parent
        visible: layer.renderMode === "shader" && layer.shaderUrl !== ""
                 && layer.shaderStatus !== ShaderEffect.Error
        fragmentShader: layer.shaderUrl
        property variant source: capture

        // 用声明式绑定而不是 onCompleted 里赋值：delegate 的 descriptor 可能晚于
        // ShaderEffect 完成才赋值，命令式写法会读到默认空 map（且不会再重试）。
        // 注意：这里不能再声明一个 var 型的辅助属性 —— ShaderEffect 把**所有**
        // 声明属性都当 uniform，var 类型会被判为非法 uniform。直接读 layer.fxParams。
        property real intensity: layer.fxParams.intensity !== undefined ? Number(layer.fxParams.intensity) : 0
        property real amount: layer.fxParams.amount !== undefined ? Number(layer.fxParams.amount) : 0
        property real aux0: layer.fxParams.aux0 !== undefined ? Number(layer.fxParams.aux0) : 0
        property real aux1: layer.fxParams.aux1 !== undefined ? Number(layer.fxParams.aux1) : 0
        property vector4d vec0: {
            const v = layer.fxParams.vec0;
            if (!v || v.length < 3)
                return Qt.vector4d(0, 0, 0, 0);
            // 允许只给 rgb：[r,g,b] 时 a 按 1 处理（当作「有这个颜色」）。
            return Qt.vector4d(Number(v[0]), Number(v[1]), Number(v[2]),
                               v.length > 3 ? Number(v[3]) : 1);
        }
    }
}