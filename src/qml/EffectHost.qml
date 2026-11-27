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
pragma ComponentBehavior: Bound

import QtQuick
import io.yigekuoyou.eraengine

// ---------------------------------------------------------------------------
// EffectHost —— 后处理层的**容器**（接口在这一层汇合）
//
//   C++ EffectController（状态）  →  EffectHost（实例化）  →  EffectLayer（渲染）
//
// contentRoot 包含原始舞台和在各目标位置合成的局部效果。
// stageRoot 同时包含 contentRoot 与矩形覆盖层。Whole 捕获 stageRoot，
// Whole 的输出留在外侧的宿主里，避免把自己的输出再次捕获。
// 同一目标上的层按 z 升序串联，透传层跳过。
// 软件后端停用捕获，forceEnabled 仅供测试使用。
// ---------------------------------------------------------------------------
Item {
    id: host

    property Item contentRoot: null
    property Item stageRoot: null
    property EffectController controller: null
    property int mode: EffectController.RenderStub        // 层未声明 params.render 时的默认渲染路径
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
    // itemAt() 是命令式查询。显式订阅 Repeater 的增删通知，以便链首晚建立时重连。
    property int delegateRevision: 0

    function layerAt(index) {
        return repeater.itemAt(index);
    }

    function sameTarget(a, b) {
        if (a.namedTarget || b.namedTarget)
            return a.namedTarget && b.namedTarget && a.targetItem !== null
                   && a.targetItem === b.targetItem;
        return a.stackKey === b.stackKey;
    }

    // 绑定传入当前 delegate，避免在其创建途中用 itemAt(index) 读到 null。
    function previousOutput(layer, index) {
        for (let i = index - 1; i >= 0; --i) {
            const prev = layerAt(i);
            if (prev && sameTarget(prev, layer) && prev.outputItem)
                return prev.outputItem;
        }
        return null;
    }

    // 同一目标的输出要按模型顺序占据目标原有的绘制位置。
    // 从后往前依次插在目标后，可保留原来的兄弟项顺序。
    function stackNamedOutputs() {
        if (!controller)
            return;
        for (let i = layerCount - 1; i >= 0; --i) {
            const layer = layerAt(i);
            if (layer && layer.namedTarget && layer.targetItem)
                controller.stackOutputAfter(layer.visualItem, layer.targetItem);
        }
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

    // QML 绑定订阅遍历经过的 children、visibility 与名字。委托出现、
    // 隐藏或改名（含复用）时重新解析。末尾 * 匹配第一个前缀命中项。
    function findTarget(name) {
        if (!contentRoot || !name)
            return null;
        const wildcard = name.endsWith("*");
        const wanted = wildcard ? name.slice(0, -1) : name;
        if (wanted === "")
            return null;
        const stack = [contentRoot];
        while (stack.length > 0) {
            const item = stack.pop();
            if (item.objectName === "effectOutput" || !item.visible
                    || item.effectAvailable === false)
                continue;
            const effectName = item.effectName || "";
            const resourceName = item.resourceName || "";
            const objectName = item.objectName;
            if (wildcard) {
                if (effectName.startsWith(wanted) || resourceName.startsWith(wanted)
                    || objectName.startsWith("emueraEffect:" + wanted)
                    || objectName.startsWith("emueraImage:" + wanted))
                    return item;
            } else if (effectName === wanted || resourceName === wanted
                       || objectName === "emueraEffect:" + wanted
                       || objectName === "emueraImage:" + wanted) {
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

    Item {
        id: rectOverlay
        parent: host.stageRoot
        anchors.fill: parent
    }

    Repeater {
        id: repeater
        model: (host.controller && host.controller.enabled && host.effectAllowed)
               ? host.controller.layers : []
        onItemAdded: {
            ++host.delegateRevision;
            Qt.callLater(host.stackNamedOutputs);
        }
        onItemRemoved: ++host.delegateRevision
        delegate: EffectLayer {
            id: pass
            required property int index
            required property var modelData
            objectName: "effectLayer:" + layerId
            descriptor: modelData
            sourceRoot: targetKind === EffectController.Whole ? host.stageRoot : host.contentRoot
            rectParent: rectOverlay
            targetResolver: host.findTarget
            renderScale: host.renderScale
            mode: host.mode
            shaderBase: host.shaderBase
            inputItem: {
                return host.stacking && host.delegateRevision !== 0
                       ? host.previousOutput(pass, index) : null;
            }
            onTargetItemChanged: Qt.callLater(host.stackNamedOutputs)
            onVisualParentChanged: Qt.callLater(host.stackNamedOutputs)
        }
    }
}
