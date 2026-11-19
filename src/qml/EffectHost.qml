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
import io.yigekuoyou.eraengine

// ---------------------------------------------------------------------------
// EffectHost —— 后处理层的**容器**（接口在这一层汇合）
//
//   C++ EffectController（状态）  →  EffectHost（实例化）  →  EffectLayer（渲染）
//
// 位置约束（Qt 的硬约束，不是风格问题）：
//   本项必须是 contentRoot 的**兄弟**，不能是它的后代 —— 否则后处理层捕获到
//   自己的输出，形成反馈。
//
// 叠加（stacking）：
//   同一目标（EffectLayer.stackKey 相同）的多层按 z 升序串成一条链：
//   链首捕获 contentRoot / 目标图片 / 区域，之后每一层捕获**前一层效果项**的输出。
//   所以「crt 然后 tint」是真的逐层叠加；把 z 改一改，链序跟着变（见
//   EffectController::moveLayer 与调试窗口的上下层列表）。
//   stacking=false 时各层互相独立（都捕获原图），用于 A/B 对比排查。
//
// 区域：
//   矩形层可以直接给 rect，也可以先 defineRegion(id, rect) 再 setRegionLayer()
//   绑定 —— 后者只存区域 id，几何由 C++ 同步过来，改区域时所有绑定层一起动。
//   本容器不需要区分二者：两者都是 Rect 层，只是 stackKey 用区域 id 而不是几何。
//
// 降级：
//   * mode === "off"           → 全部不建；
//   * 软件后端（GraphicsInfo.Software）→ ShaderEffect/MultiEffect 都不渲染，
//     自动跳过（forceEnabled 仅供测试/调试强制打开）。
//
// 按钮/图片/背景目标解析：
//   在内容树里递归查找 `effectName === <名字>` 的项 —— 任何 QML 项都能被绑定
//   （按钮是 ConsoleBlock、背景是 Rectangle、图片是 Image，名称由各自组件声明）。
//   为兼容旧写法也接受 `resourceName === <名字>` 与
//   `objectName === "emueraEffect:<名字>"` / `"emueraImage:<名字>"`。
//   名字以 `*` 结尾时按前缀匹配**第一个**项（调试窗口用它演示「绑定任意按钮」）。
//   都匹配不到就静默跳过、不报错 —— 加后处理不需要一次性改完所有委托。
// ---------------------------------------------------------------------------
Item {
    id: host

    property Item contentRoot: null
    property EffectController controller: null
    property string mode: "stub"        // 层未声明 params.render 时的默认渲染路径
    property real renderScale: 1.0      // 舞台 → 设备的缩放系数（封顶 2，由调用方给）
    property bool forceEnabled: false   // 测试/调试：忽略后端检测
    property bool stacking: true        // 同一目标的多层是否逐层叠加
    property string shaderBase: "qrc:/shaders"  // 内置 .frag.qsb 的位置（热调可换成目录）

    // 软件渲染后端没有可编程管线；ShaderEffect 在那里根本不渲染。
    // 注意：这里**不再**看 mode —— 设置里的「后处理（全局舞台）」只包含
    // global-stage 一层，不能顺手把按钮/图片/背景的绑定层一起关掉。
    readonly property bool effectAllowed: forceEnabled
                                          || GraphicsInfo.api !== GraphicsInfo.Software
    readonly property int layerCount: repeater.count

    function layerAt(index) {
        return repeater.itemAt(index);
    }

    // 两个层是不是同一个目标。Item（按钮/图片/背景）按**项身份**判断：
    // 同名项可能被回收重建，只有当前解析到的同一个 Item 才能串成一条链。
    function sameTarget(a, b) {
        if (!a || !b)
            return false;
        const aItem = a.targetKind === EffectController.Item;
        const bItem = b.targetKind === EffectController.Item;
        if (aItem || bItem)
            return aItem && bItem && a.targetItem !== null
                   && a.targetItem === b.targetItem;
        return a.stackKey === b.stackKey;
    }

    // 链：本层该捕获谁。往回找同一目标的最近一个**真的会渲染**的层
    // （透传层没有 outputItem，直接跳过），都没有就是 null（链首）。
    function previousOutput(index) {
        const self = layerAt(index);
        if (!self)
            return null;
        for (let i = index - 1; i >= 0; --i) {
            const prev = layerAt(i);
            if (!prev || !sameTarget(prev, self))
                continue;
            if (prev.outputItem)
                return prev.outputItem;
        }
        return null;
    }

    // 诊断/调试用：当前实例化出来的层 id（顺序 = z 顺序）。
    function layerIds() {
        const ids = [];
        for (let i = 0; i < layerCount; ++i) {
            const item = layerAt(i);
            if (item)
                ids.push(item.layerId);
        }
        return ids;
    }

    // 内容树里按名字找可绑定项（深度优先）。找不到返回 null。
    // 顺序：effectName（新）→ resourceName（旧）→ objectName 约定（兼容）。
    function findTarget(name) {
        if (!contentRoot || !name)
            return null;
        const raw = String(name);
        const wildcard = raw.endsWith("*");
        const wanted = wildcard ? raw.slice(0, -1) : raw;
        if (wanted === "")
            return null;
        const wantedEffectObject = "emueraEffect:" + wanted;
        const wantedImageObject = "emueraImage:" + wanted;
        const stack = [contentRoot];
        while (stack.length > 0) {
            const item = stack.pop();
            if (!item)
                continue;
            const effectName = item.effectName !== undefined ? String(item.effectName) : "";
            const resourceName = item.resourceName !== undefined ? String(item.resourceName) : "";
            const objectName = item.objectName !== undefined ? String(item.objectName) : "";
            if (wildcard) {
                if ((effectName !== "" && effectName.startsWith(wanted))
                    || (resourceName !== "" && resourceName.startsWith(wanted)))
                    return item;
            } else if (effectName === wanted || resourceName === wanted
                       || objectName === wantedEffectObject
                       || objectName === wantedImageObject) {
                return item;
            }
            const kids = item.children;
            for (let i = 0; i < kids.length; ++i)
                stack.push(kids[i]);
        }
        return null;
    }

    // live=false 的层需要显式重捕获：新文本落地、精灵帧更新时调用。
    function refreshAll() {
        for (let i = 0; i < layerCount; ++i) {
            const item = layerAt(i);
            if (item)
                item.refresh();
        }
    }

    Repeater {
        id: repeater
        model: (host.controller && host.controller.enabled && host.effectAllowed)
               ? host.controller.layers : []
        delegate: EffectLayer {
            objectName: "effectLayer:" + layerId
            descriptor: modelData
            contentRoot: host.contentRoot
            imageResolver: host.findTarget
            renderScale: host.renderScale
            mode: host.mode
            shaderBase: host.shaderBase
            // index 来自 Repeater：链首为 null，其余指向同目标上一层。
            inputItem: host.stacking ? host.previousOutput(index) : null
        }
    }
}