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

// 渲染层：把引擎的 ConsoleBackend 接到控制台视图。
// 本项铺满上层 Stage（逻辑舞台 = C++ 配置画布）；网格/字号只由舞台决定，
// 呈现缩放（contain）由 Stage 用**一个** Item.scale 完成 —— 这里不做任何
// 尺寸补偿，也不读窗口尺寸。
Item {
    id: eraRender
    anchors.fill: parent

    // 绑定到 C++ 引擎
    property EraEngine engine: null
    // 舞台逻辑尺寸：本项被 Stage 铺满，自身宽高就是舞台逻辑像素。
    // 显式转给 Console，让「网格只由舞台决定」在 QML 里可读（不是窗口像素）。
    readonly property real stageWidth: width
    readonly property real stageHeight: height

    // 舞台 → 设备的缩放系数：Stage 用「一个」Item.scale 做 contain 缩放，
    // 后处理层按它决定捕获分辨率（封顶 2：大窗口下不跟着 4K 一起涨）。
    readonly property real effectScale: {
        let s = 1;
        let item = eraRender;
        while (item) {
            s *= item.scale;
            item = item.parent;
        }
        return Math.min(2, Math.max(1, s));
    }

    // 局部效果在 sceneContent 内合成，矩形覆盖与它一起进入整舞台捕获。
    Item {
        id: stageComposite
        anchors.fill: parent

        Item {
            id: sceneContent
            anchors.fill: parent

            Rectangle {
                anchors.fill: parent
                color: eraRender.engine ? eraRender.engine.gui.backColor : "#101010"
                // 后处理绑定名：任何层的 targetName 写 "background" 就绑定到这块背景。
                readonly property string effectName: "background"
            }

            Console {
                // 与 stage 同尺寸：网格行数按「配置高 / 行高」推导，控制台必须拿到
                // 整块 stage 高度，否则最后一行的行距会被 margin 吃掉（底部削字）。
                anchors.fill: parent
                stageWidth: eraRender.stageWidth
                stageHeight: eraRender.stageHeight
                lineHeight: eraRender.engine ? eraRender.engine.gui.lineHeight : 22
                fontName: eraRender.engine ? eraRender.engine.gui.consoleFontName : "Monospace"
                fontSize: eraRender.engine ? eraRender.engine.gui.fontSize : 16
                foreColor: eraRender.engine ? eraRender.engine.gui.foreColor : "#e0e0e0"
                focusColor: eraRender.engine ? eraRender.engine.gui.focusColor : "#ffff00"
                logColor: eraRender.engine ? eraRender.engine.gui.logColor : "#9a9a9a"
                backend: eraRender.engine ? eraRender.engine.console : null
                // 当前舞台与历史日志使用独立模型；舞台快照在 C++ flush 帧边界发布。
                // stageMode 属于 ConsoleBackend，Console 通过 backend.stageMode 读取。
                // 输入框在 Console 视口覆盖层；正文画布仍预留底部一行。
                onBackendChanged: if (backend) {
                    // C++ gridRows 含覆盖输入行，正文画布少用一行。
                    backend.stageInputRowReserved = true;
                    backend.stageMode = true;
                }
                Component.onCompleted: if (backend) {
                    // C++ gridRows 含覆盖输入行，正文画布少用一行。
                    backend.stageInputRowReserved = true;
                    backend.stageMode = true;
                }
                engine: eraRender.engine
                // 标准标题画面的输入由 TitleScreen 交付。
                titleActive: eraRender.engine ? eraRender.engine.defaultTitleVisible : false
            }

            // 标准标题画面（无 @SYSTEM_TITLE 时）：画在控制台之上，由 QML 全权渲染。
            TitleScreen {
                anchors.fill: parent
                engine: eraRender.engine
            }
        }
    }

    // ---- 后处理层 ----
    // 状态由 C++ 提供（EraEngine.effects），渲染在 EffectHost/EffectLayer。
    // 每层自带 params.render（global-stage 层由设置写入）；宿主 mode 只是
    // 「层没写 render」时的默认路径。设置的「后处理（全局舞台）」只增删/改
    // global-stage 这一层，不再当全局开关用。
    EffectHost {
        objectName: "stageEffectHost"
        anchors.fill: parent
        contentRoot: sceneContent
        stageRoot: stageComposite
        controller: eraRender.engine ? eraRender.engine.effects : null
        mode: "stub"
        renderScale: eraRender.effectScale
    }
}
