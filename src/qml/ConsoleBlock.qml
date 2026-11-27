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
// Qt 文档（qmllint / ComponentBehavior: Bound）：委托、内联组件等「嵌套组件」
// 里引用外层 id（本文件的 `block`）在 Bound 下改为**编译期绑定的静态查找**——
// 消除动态作用域查找（更快、可被 qmlsc 编译进 C++），也消除 qmllint 的
// unqualified access 告警。代价：不能再享受「动态作用域」，访问外层的东西必须
// 用它的 id（或做成 required property）；本文件用的都是 id，故只需这一行。
pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import io.yigekuoyou.eraengine


// 最小单位区块（QML 侧的「一个区块对象」）
//
// C++ 只给**相对网格坐标与格子数**（单位 = 区块长 / 区块高）：
//   col / row        —— 绝对网格坐标（相对 root 全平面）
//   relCol / relRow  —— 相对网格坐标（相对所属行）
//   cols / rows      —— 占几个单位（动态测量出来的格子数）
// 水平位置采用 C++ 发布的精确像素，列和行用于逻辑网格与垂直步进。
//
//   spanKind === ConsoleBackend.TextSpan  → Text（**可点击 span 也是 Text**，只是多一层悬停高亮）
//   spanKind === ConsoleBackend.ImageSpan → Image（source: image://emuera/<资源名>；取不到退化成 altText）
//   spanKind === ConsoleBackend.ShapeSpan → Rectangle（space / rect / line）
//
// 点击由区块自己上报：同一个「段」的多个区块共享同一份点击值，
// 所以点哪个区块都等价（对齐 C# 的「先命中 part，再映射到 ConsoleButtonString」）。
//
// 按钮 span **不再套原生 Button**（00097c1 引入，已移除）：Qt Quick Controls 的
// Button 有自己的内边距/最小尺寸/居中文本，画出来比文字宽，且与按网格排布的
// 相邻区块对不齐。Emuera 的按钮就是「文字 + 换色 + tooltip」，所以这里统一按
// 网格逐字排布，只保留悬停高亮；命中仍只有一个入口 blockButtonMouse
// （「命中 → clickAt → submitInput」，与 C++ 世代校验同源）。
Item {
    id: block
    objectName: "consoleBlock"

    property var blockData: ({})
    property ConsoleBackend backend: null
    // ---- 单元格大小（由容器决定）----
    property real cellWidth: 9
    property real cellHeight: 19
    // 引擎侧「一行」的像素高（ConsoleLayout::lineHeight）：把 C++ 给的裁剪像素
    // 换算到本组件的格子系统时要用（cellHeight 是缩放后的行高）。
    property real lineHeightPx: 19
    // 逻辑列宽来自舞台配置，不能从渲染字号反推。
    required property real columnWidthPx
    // 空字体/颜色表示使用系统主题默认值；C++ 只在模板显式指定时提供覆盖值。
    property string fontName: ""
    // real：极端窗口下 Console 会按 cellHeight-1 给出非整数字号
    property real fontSize: 16
    property string foreColor: ""
    property string focusColor: ""
    property string logColor: ""
    property bool isBacklog: false
    property bool textInViewport: true
    // 舞台图片层由 Console.qml 独立 overlay 绘制；图片委托本身必须可见。
    property bool stageLayer: false
    property real fixedWidth: 0
    property real fixedHeight: 0
    property bool imageOverlay: false
    visible: !(stageLayer && spanKind === ConsoleBackend.ImageSpan) || imageOverlay
    SystemPalette { id: systemPalette }

    readonly property string effectiveFontName: blockData && blockData.fontName
                                                ? blockData.fontName : fontName
    readonly property color effectiveFocusColor: blockData && blockData.buttonColor
                                                ? blockData.buttonColor
                                                : (focusColor !== "" ? focusColor : systemPalette.highlight)
    readonly property color effectiveTextColor: {
        const d = blockData || ({});
        if (hovered) return effectiveFocusColor;
        if (isBacklog && d.colorChanged === false && logColor !== "") return logColor;
        if (d.color) return d.color;
        return foreColor !== "" ? foreColor : systemPalette.text;
    }

    // SETBGCOLOR 的文字背景色（span style.bgColor；无效 = 透明 = 主题背景）
    readonly property color effectiveBgColor: (blockData && blockData.bgColor)
                                              ? blockData.bgColor : "transparent"

    readonly property bool inputEcho: blockData && blockData.inputEcho === true
    readonly property int spanKind: blockData && blockData.spanKind !== undefined
                                    ? blockData.spanKind : ConsoleBackend.TextSpan
    readonly property bool effectAvailable: spanKind !== ConsoleBackend.TextSpan || textInViewport
    // 后处理绑定名（opt-in）：按钮 = "button:<按钮文字>"，图片 = "image:<资源名>"。
    // 没有这一项的区块永远是空串 —— 后处理层只会绑定到真正声明了名字的对象，
    // 不会把效果扩散到整块控制台。
    readonly property string effectName: {
        if (!blockData)
            return "";
        if (blockData.isButton === true)
            return "button:" + String(blockData.text || "");
        if (spanKind === ConsoleBackend.ImageSpan)
            return "image:" + String(blockData.text || "");
        return "";
    }
    readonly property int gridCol: blockData && blockData.col !== undefined ? blockData.col : 0
    readonly property int gridRow: blockData && blockData.row !== undefined ? blockData.row : 0
    readonly property int gridCols: blockData && blockData.cols !== undefined ? blockData.cols : 0
    readonly property int gridRows: blockData && blockData.rows > 0 ? blockData.rows : 1
    // 「这一块现在能不能点」= 按钮自身状态（C++ 区块数据）∧ 世代未过期 ∧
    // **输入裁决**。输入裁决的两个属性都只是 ConsoleBackend::buttonValueAccepted
    // 的取值（C# SelectedString 接受任意按钮、SelectedInteger 才拒字符串按钮），
    // QML 这里只做「按按钮形态挑一个」，不重算规则。
    // C# 的 ToolTip 用 TextRenderer 画**纯文本**，Title 里夹带的 ERB 标记会原样
    // 露出来。FL3.8 起居室的立绘就是这样：HOUSING_MAIN.ERB 把「【角色名】<br>
    // 行动描述」直接塞进 画像セット_P 的 TITLE，而行动描述本身可能是给正文用的
    // 着色串（如 `@C:16776960@i@C@@C:16711808@i@/C@`）。呈现层把这些标记收掉：
    // <br> 转换行，HTML/ERB 标记删掉；清完为空就当作没有提示（也不开 hover）。
    function plainTooltip(raw) {
        if (!raw)
            return "";
        let t = String(raw);
        t = t.replace(/<br\s*\/?>/gi, "\n");
        t = t.replace(/<\/?[A-Za-z][^>]*>/g, "");
        t = t.replace(/@\/?[A-Za-z][^@\n]*@/g, "");
        return t.replace(/[ \t]+$/gm, "").trim();
    }
    readonly property string tooltipText: plainTooltip(blockData ? blockData.tooltip : "")
    readonly property bool clickable: blockData && backend
        ? blockData.clickable === true && blockData.generation === backend.clickableGeneration
          && (blockData.isInteger ? backend.acceptsIntegerButtons : backend.acceptsStringButtons)
        : false
    readonly property bool hovered: mouse.containsMouse && clickable
    // 图片区块是否有 `<img srcb='…'>` 按钮替换图（纯数据判定）。
    // 两张 Image 的可见性必须**同时**从这个只依赖 blockData 的属性推导：
    // 若 B 写 `imageItem.visible && …`、A 写 `!imageItemB.visible`，两者互为输入，
    // QML 会报 "Binding loop detected for property visible"。
    readonly property bool hasImageButton: blockData
        ? (blockData.imageButton || "") !== "" : false
    // 按钮替换图的绘制时机：C# ConsoleImagePart.cImageB 在 isSelecting||isFocus
    // （本组件对应 hovered）时改画 srcb，否则画 src。
    readonly property bool showImageButton: block.spanKind === ConsoleBackend.ImageSpan && hasImageButton && hovered

    // 图片的 `<img ypos=N>`：C++ 折算成「行数」的纵向偏移（负 = 往上盖）。
    // eraTW 的画像枠/時間停止/特效各自在被打印的那一行，靠它拉回来盖在立絵边缘。
    readonly property real offsetRows: blockData && blockData.offsetRows ? blockData.offsetRows : 0

    readonly property real layoutColumn: blockData && blockData.layoutCol !== undefined
                                          ? blockData.layoutCol : gridCol
    readonly property bool pixelLayout: blockData && blockData.pixelLayout === true
    x: pixelLayout && blockData.pxLeft !== undefined
       ? blockData.pxLeft * cellWidth / columnWidthPx : layoutColumn * cellWidth
    y: pixelLayout && blockData.pxTop !== undefined
       ? blockData.pxTop * cellHeight / lineHeightPx : offsetRows * cellHeight
    readonly property real imageWidthPx: spanKind === ConsoleBackend.ImageSpan && blockData.pxWidth !== undefined
                                         ? blockData.pxWidth : 0
    // ---- `<div>` 自身的盒子（C# ConsoleDivPart.DrawTo -> BoxBorder.DrawBorder）----
    // C++ 把「背景填充 + 四边边框」拆成若干条盒子区块，几何是**引擎像素**
    // （divW × divH 与每条边的宽高），不参与网格推进。宽度按「像素 -> 本地格」
    // 同一套折算（px / columnWidthPx * cellWidth）。
    readonly property real boxWidthPx: blockData && blockData.boxW !== undefined
                                       ? blockData.boxW : 0
    readonly property real boxHeightPx: blockData && blockData.boxH !== undefined
                                        ? blockData.boxH : 0
    readonly property bool isBox: block.spanKind === ConsoleBackend.BoxSpan
    // 四角圆角（C# BoxBorder 的 radius）：引擎像素 -> 本地像素（× 缩放）。
    readonly property var boxRadii: (blockData && blockData.radii && blockData.radii.length === 4)
                                    ? blockData.radii : []
    readonly property real boxScale: Math.max(1, lineHeightPx) > 0
                                     ? cellHeight / Math.max(1, lineHeightPx) : 1

    // ---- 所属 <div> 的绘制裁剪（C# ConsoleDivPart.DrawTo 的 graph.SetClip(内容框)）----
    // C++ 给出**引擎像素**的剩余可见宽/高（-1 = 不裁）。本组件的宽高有两条口径：
    //   * 图片（imageWidthPx / fixedWidth）= 图片原始**引擎像素** → 系数 1；
    //   * 网格区块 = 格数 × 格宽 → 系数 cellWidth / columnWidthPx
    //     （纵向 cellHeight / lineHeightPx）。
    // 只裁绘制：排版推进由 C++ 定好，被裁掉的区块照旧占着它的格子。
    readonly property real clipWidthPx: blockData && blockData.clipWidth !== undefined
                                        ? blockData.clipWidth : -1
    readonly property real clipHeightPx: blockData && blockData.clipHeight !== undefined
                                         ? blockData.clipHeight : -1
    readonly property real enginePxToLocalW: (imageWidthPx > 0 || fixedWidth > 0)
                                             ? 1 : cellWidth / columnWidthPx
    readonly property real enginePxToLocalH: (imageWidthPx > 0 || fixedHeight > 0)
                                             ? 1 : cellHeight / Math.max(1, lineHeightPx)
    readonly property real clipWidthLimit: clipWidthPx >= 0 ? clipWidthPx * enginePxToLocalW : -1
    readonly property real clipHeightLimit: clipHeightPx >= 0 ? clipHeightPx * enginePxToLocalH : -1
    // 完全落在 rect 外（limit == 0）也算「被裁」——宽度 0 时本来什么也画不出来。
    readonly property bool divClipped: clipWidthLimit >= 0 || clipHeightLimit >= 0
    // 绘制内容必须保留裁剪前的自然布局尺寸。父 Item 的 width/height 是裁剪
    // 容器尺寸；让 Image 读取它们会把原图缩放到剩余可见区域，改变 src/srcb
    // 的绘制大小。Image 保持 naturalLayoutWidth/Height，超出的部分由父 Item
    // 的 clip 丢弃。
    readonly property real naturalLayoutWidth: isBox
                                                ? boxWidthPx * cellWidth / columnWidthPx
                                                : fixedWidth > 0
                                                ? fixedWidth
                                                : imageWidthPx > 0 ? imageWidthPx
                                                : pixelLayout && blockData.width !== undefined
                                                ? blockData.width * cellWidth / columnWidthPx
                                                : gridCols * cellWidth
    readonly property real naturalLayoutHeight: isBox
                                                 ? boxHeightPx * cellHeight / Math.max(1, lineHeightPx)
                                                 : fixedHeight > 0
                                                 ? fixedHeight
                                                 : (imageWidthPx > 0 && blockData.pxHeight > 0
                                                    ? blockData.pxHeight
                                                    : gridRows * cellHeight)
    clip: divClipped
    width: clipWidthLimit >= 0
           ? Math.max(0, Math.min(naturalLayoutWidth, clipWidthLimit))
           : naturalLayoutWidth
    height: clipHeightLimit >= 0
            ? Math.max(0, Math.min(naturalLayoutHeight, clipHeightLimit))
            : naturalLayoutHeight
    // 叠放顺序 = 控制台打印顺序（C++ 给的扁平 z）。三个 Instantiator 共用同一个
    // 父 Item 后，靠它把 text/image/shape 按真正的绘制顺序交叠 —— 对齐 C#
    // 「逐 part 顺序绘制」：图可压住先打印的字，后打印的字也能盖住先打印的图。
    //
    // Keep paint and hit order consistent: a window background is itself a
    // button, but must remain behind later nonbutton labels and task buttons.
    z: blockData && blockData.z !== undefined ? blockData.z : 0

    // ---- 悬停高亮（可点击区块，含按钮 span）----
    Rectangle {
        anchors.fill: parent
        visible: block.hovered
        color: block.effectiveFocusColor
        opacity: 0.22
        radius: 2
    }

    // div 自身的盒子（背景填充 / 一条边框）：C# BoxBorder.DrawBorder 画在子内容
    // 之前，所以这里也先于内容绘制（同 z 下按声明顺序）。
    Rectangle {
        objectName: "divBox"
        anchors.fill: parent
        visible: block.isBox
        // 有边框时（borderW > 0）blockData.color 是**边框色**、fill 是背景填充；
        // 没有边框时 color 就是填充色。环内没有 color 时必须透空 ——
        // 整块涂边框色会让拠点地图的格子变成灰色实心块（C# BoxBorder 是「环」）。
        readonly property int boxBorderW: (block.blockData && block.blockData.borderW)
                                          ? block.blockData.borderW : 0
        readonly property color boxFill: (block.blockData && block.blockData.fill)
                                          ? block.blockData.fill
                                          : (boxBorderW > 0 ? "transparent"
                                                            : (block.blockData && block.blockData.color
                                                               ? block.blockData.color : "transparent"))
        color: boxFill
        // 边框环交给 Rectangle.border 画：它跟着 per-corner 圆角走，且宽度计在
        // 自身尺寸**以内**（与 C# 的「rect 内画环」一致）。
        border.width: boxBorderW > 0
                      ? Math.max(1, Math.round(boxBorderW * block.boxScale)) : 0
        border.color: (block.blockData && block.blockData.color)
                      ? block.blockData.color : "transparent"
        // radius：左上/右上/右下/左下（Qt 6.7+ 的 per-corner 属性）。引擎像素按
        // 与宽高同一套 scale 折算成本地像素。
        topLeftRadius: block.boxRadii.length === 4 ? block.boxRadii[0] * block.boxScale : 0
        topRightRadius: block.boxRadii.length === 4 ? block.boxRadii[1] * block.boxScale : 0
        bottomRightRadius: block.boxRadii.length === 4 ? block.boxRadii[2] * block.boxScale : 0
        bottomLeftRadius: block.boxRadii.length === 4 ? block.boxRadii[3] * block.boxScale : 0
    }

    // SETBGCOLOR 背景（画在文字之后，z = -1）
    Rectangle {
        objectName: "spanBg"
        visible: block.spanKind === ConsoleBackend.TextSpan && block.effectiveBgColor.a > 0
        color: block.effectiveBgColor
        anchors.fill: parent
        z: -1
    }

    // Shape each run at its natural size. Ink overhang is allowed, as in Qt text layout.
    component ConsoleGlyph: Text {
        objectName: "gridGlyph"
        textFormat: Text.PlainText
        font.family: block.effectiveFontName
        font.pixelSize: block.fontSize > 0 ? block.fontSize : undefined
        renderType: block.backend && block.backend.textDrawingMode === 1
                    ? Text.NativeRendering : Text.QtRendering
        readonly property rect ink: block.blockData.inkRect || Qt.rect(0, 0, 0, 0)
        readonly property real inkTop: baselineOffset + ink.y
        y: Math.max(-inkTop,
                    Math.min((parent.height - (block.blockData.fontHeight || 0)) / 2,
                             parent.height - (inkTop + ink.height)))
        color: block.effectiveTextColor
        font.bold: block.blockData.bold === true
        font.italic: block.blockData.italic === true
        font.underline: block.blockData.underline === true
        font.strikeout: block.blockData.strike === true
    }

    Loader {
        objectName: "textCells"
        width: block.naturalLayoutWidth
        height: block.gridRows * block.cellHeight
        visible: block.spanKind === ConsoleBackend.TextSpan && (!block.inputEcho || block.blockData.textRuns !== undefined) && block.textInViewport
        // Keep the shaped Text in its pooled line delegate across viewport moves.
        active: block.spanKind === ConsoleBackend.TextSpan && block.blockData && (!block.inputEcho || block.blockData.textRuns !== undefined) && !!block.blockData.text
        sourceComponent: block.blockData.textRuns === undefined ? plainText : tabbedText
    }
    Component {
        id: plainText
        Item {
            ConsoleGlyph { text: block.blockData.text }
        }
    }
    Component {
        id: tabbedText
        Item {
            Repeater {
                model: block.blockData.textRuns
                delegate: ConsoleGlyph {
                    required property var modelData
                    required property int index
                    objectName: "tabGlyph" + index
                    text: modelData.text
                    x: modelData.x * block.enginePxToLocalW
                    transform: Scale { xScale: modelData.scaleX ?? 1 }
                }
            }
        }
    }

    // This editor paints a real document span. Its parent row already supplies
    // the line height and coordinates; no extra input row or offset is added.
    Loader {
        anchors.fill: parent
        active: block.inputEcho && block.blockData.textRuns === undefined
        visible: block.textInViewport
        sourceComponent: TextField {
            objectName: "consoleInputEcho"
            text: block.inputEcho ? block.blockData.text : ""
            readOnly: true
            activeFocusOnPress: false
            padding: 0
            background: null
            font.family: block.effectiveFontName
            font.pixelSize: block.fontSize > 0 ? block.fontSize : undefined
            renderType: block.backend && block.backend.textDrawingMode === 1
                        ? Text.NativeRendering : Text.QtRendering
            font.bold: block.blockData ? block.blockData.bold === true : false
            font.italic: block.blockData ? block.blockData.italic === true : false
            font.underline: block.blockData ? block.blockData.underline === true : false
            font.strikeout: block.blockData ? block.blockData.strike === true : false
            color: block.effectiveTextColor
            verticalAlignment: TextInput.AlignVCenter
        }
    }

    // C++ 在模型刷新完成时把「这一轮像素变了的精灵名」推过来（缓冲合并后只发一次）。
    //
    // 为什么要「卸载再装」：Qt 文档 Image Caching 明确「同一个 image:// URL 命中
    // 缓存后不再回调 provider」——provider 侧虽然每次现读源 G 的最新像素，
    // 但 URL 没变，Image 就不会再问它。Image 没有 invalidate API，唯一可用的
    // 手段是让 source 变一次（"" → 原 URL），配合 cache:false 真正回调 provider。
    //
    // 实现上**必须保持声明式，且不能依赖任何延迟还原**：
    //   * 早期版本 `imageItem.source = ""` + Qt.callLater 里 Qt.binding 还原 ——
    //     闭包所在 delegate 被模型刷新销毁后还原永不发生（合成像整块空白）；
    //   * 改成「布尔量 + Timer 跨帧还原」仍然错：模型刷新期间信号连续到来，
    //     restart() 不断重置计时器，source 就永久停在 ""（整页缩略图全空）。
    // 现在只在同一个 tick 内翻转两次布尔量：source 的绑定始终有效，卸载与装回
    // 之间没有任何窗口期可以被打断，也就没有「卡在空图」的状态。
    // QQuickImageSource 收到 "" 会 resetSource()，紧随其后的 URL 赋值因此一定
    // 被当作「改了 URL」→ 重新加载；配 cache:false 必然真正回调 provider。
    property bool imagesUnloaded: false
    property int spriteRevision: 0
    function spritePaintRect(name: string, w: real, h: real, revision: int): rect {
        return name && backend ? backend.spritePaintRect(name, w, h) : Qt.rect(0, 0, w, h);
    }
    Connections {
        target: block.spanKind === ConsoleBackend.ImageSpan && block.visible ? block.backend : null
        function onSpriteImagesChanged(names) {
            const n1 = String(block.blockData.text || "").toUpperCase()
            const n2 = String(block.blockData.imageButton || "").toUpperCase()
            if (names.length > 0 && names.indexOf(n1) < 0 && names.indexOf(n2) < 0) return
            ++block.spriteRevision;
            block.imagesUnloaded = true
            block.imagesUnloaded = false
        }
    }

    // <img srcb='...'>：按钮选中/悬停态替换图（C# ConsoleImagePart.cImageB：
    // isSelecting||isFocus 时**改画 srcb**，不是叠加 —— 平时 src、指向时 srcb）。
    // 两张 Image 同几何叠放，按 hovered 切换可见性；无 srcb 时退化为单张。
    Image {
        id: imageItemB
        objectName: "blockImageButton"   // 供 QML 测试 findChild 命中
        // 后处理层按资源名接管（srcb）；objectName 留给测试，不复用。
        readonly property string resourceName: (block.spanKind === ConsoleBackend.ImageSpan && block.blockData)
                                               ? (block.blockData.imageButton || "") : ""
        readonly property string effectName: resourceName !== "" ? "image:" + resourceName : ""
        visible: block.showImageButton
        // <img srcb> 的 URL：保留为属性，供像素变更后重载（见下方 Connections）
        readonly property string imageButtonUrl: (block.spanKind === ConsoleBackend.ImageSpan && visible
                                                  && block.blockData && block.blockData.imageButton)
                                                 ? ("image://emuera/" + encodeURIComponent(block.blockData.imageButton)) : ""
        // imagesUnloaded = 本帧被要求重新取图（见上）；绑定本身永远不断。
        source: block.imagesUnloaded ? "" : imageButtonUrl
        // 运行期精灵的像素会随合成变化（FL3.8 FACE_*），不能吃 URL 级 pixmap 缓存：
        // 文档（Image Caching）：cache=false 时每次都回调 provider。
        cache: false
        // 绘制尺寸 = C# 的目标矩形（ConsoleImagePart.destRect = 引擎算出的
        // wPx × hPx）：`<img width='300px' height='400px'>` 在 C# 里是
        // `Graphics.DrawImage(bmp, destRect, …)` —— **拉伸填满**，不保纵横比。
        // 用 PreserveAspectFit 会把 3:2 的图缩成 300×200 留在 300×400 的框里，
        // 拠点地图的路径图就只盖住上半截。（只写一边时引擎已按固有纵横比补另一边，
        // 所以这里的框本身就是正确比例。）
        readonly property real drawWidth: block.blockData && block.blockData.pxWidth > 0
                                          ? block.blockData.pxWidth : block.naturalLayoutWidth
        readonly property real drawHeight: block.blockData && block.blockData.pxHeight > 0
                                           ? block.blockData.pxHeight : block.naturalLayoutHeight
        readonly property rect paintRect: block.spritePaintRect(resourceName,
            Math.max(1, drawWidth), Math.max(1, drawHeight), block.spriteRevision)
        x: paintRect.x
        y: paintRect.y
        width: paintRect.width
        height: paintRect.height
        fillMode: Image.Stretch
        verticalAlignment: Image.AlignTop
        // Qt 文档（Images）：「Enable image.smooth only if required」——
        // 原尺寸显示时 smooth 无视觉效果还会更慢，仅在缩放时开启。
        smooth: width < imageItemB.implicitWidth || height < imageItemB.implicitHeight
        asynchronous: true
        retainWhileLoading: true
    }

    Image {
        id: imageItem
        objectName: "blockImage"          // 供 QML 测试 findChild 命中
        // 后处理层按资源名接管（src）。
        readonly property string resourceName: (block.spanKind === ConsoleBackend.ImageSpan && block.blockData)
                                               ? (block.blockData.text || "") : ""
        readonly property string effectName: resourceName !== "" ? "image:" + resourceName : ""
        visible: block.spanKind === ConsoleBackend.ImageSpan && !block.showImageButton
        // QQuickImageProvider（Qt 文档）："image:" scheme + provider 标识 + id；
        // provider 名不区分大小写，id 其余部分保留大小写 —— 非 ASCII 资源名必须
        // 先 encodeURIComponent（C++ 侧 normalizeId 再 QUrl::fromPercentEncoding 还原）。
        readonly property string imageUrl: (block.spanKind === ConsoleBackend.ImageSpan && visible
                                            && block.blockData && block.blockData.text)
                                           ? ("image://emuera/" + encodeURIComponent(block.blockData.text)) : ""
        source: block.imagesUnloaded ? "" : imageUrl
        cache: false
        // ConsoleLayout supplies grid dimensions.  Keep the Image item at the
        // same size as its span so a loaded resource cannot paint into the
        // following line or leave a zero-sized QML item.
        //
        // 网格区块保留资源纵横比，图片的垂直起点由区块的 offsetRows 与精灵的输出偏移决定。
        // 裁剪容器可以比图片小，但不能反过来改变图片的绘制尺寸。
        // 同 imageItemB：目标矩形 = C# destRect，拉伸填满（见上）。
        readonly property real drawWidth: block.blockData && block.blockData.pxWidth > 0
                                          ? block.blockData.pxWidth : block.naturalLayoutWidth
        readonly property real drawHeight: block.blockData && block.blockData.pxHeight > 0
                                           ? block.blockData.pxHeight : block.naturalLayoutHeight
        readonly property rect paintRect: block.spritePaintRect(resourceName,
            Math.max(1, drawWidth), Math.max(1, drawHeight), block.spriteRevision)
        x: paintRect.x
        y: paintRect.y
        width: paintRect.width
        height: paintRect.height
        fillMode: Image.Stretch
        verticalAlignment: Image.AlignTop
        smooth: width < imageItem.implicitWidth || height < imageItem.implicitHeight
        asynchronous: true
        // 文档：source 变化时默认立即丢弃旧图（异步加载会闪一下）；
        // 立絵/表情切换频繁，保留旧图直到新图就绪可避免闪烁。
        retainWhileLoading: true

        // 资源取不到时按文本回退（对齐 C#：把 <img src='…'> 当文字画）
        Text {
            visible: imageItem.status === Image.Error
            textFormat: Text.PlainText
            text: block.blockData ? (block.blockData.altText || "") : ""
            color: block.effectiveTextColor
            font.family: block.effectiveFontName
            font.pixelSize: block.fontSize > 0 ? block.fontSize : undefined
            anchors.verticalCenter: parent.verticalCenter
        }
    }

    Rectangle {
        id: shapeRect
        visible: block.spanKind === ConsoleBackend.ShapeSpan
        // C# rect coordinates are pixel offsets from the current line origin.
        // Convert them back to the logical grid used by the scaled QML stage.
        // The block's offsetRows already includes shapeY.
        x: block.blockData && block.blockData.shapeWidth !== undefined
           ? block.blockData.shapeX * block.cellWidth / block.columnWidthPx : 0
        width: block.blockData && block.blockData.shapeWidth !== undefined
               ? block.blockData.shapeWidth * block.cellWidth / block.columnWidthPx
               : block.width
        height: block.blockData && block.blockData.shapeHeight !== undefined
                ? block.blockData.shapeHeight * block.cellHeight / Math.max(1, block.lineHeightPx)
                : block.height
        opacity: (block.blockData && block.blockData.transparentShape === true) ? 0 : 1
        color: block.effectiveTextColor
    }

    MouseArea {
        id: mouse
        objectName: "blockButtonMouse"      // 供 QML 测试 findChild 命中
        z: 1
        anchors.fill: parent
        // Only buttons and titled nonbutton spans need hover tracking.
        hoverEnabled: block.clickable || block.tooltipText !== ""
        enabled: hoverEnabled
        // 只有「按钮」且本次等待开了鼠标输入时才接受右/中键：
        // C# 的 IsWaintingInputWithMouse 分支就是右/中键进 RESULT:1 的前提。
        // 左键始终接受（普通 INPUT 的按钮点击）。
        acceptedButtons: block.clickable
                         ? (block.backend && block.backend.mouseInputEnabled
                            ? Qt.LeftButton | Qt.RightButton | Qt.MiddleButton
                            : Qt.LeftButton)
                         : Qt.NoButton
        // Qt 文档（MouseArea::preventStealing）：MouseArea 位于 Flickable
        // （历史视图本身是 ListView）内部时，父项一旦识别出拖动手势就会把
        // 鼠标事件夺走，本区域收到 canceled 而不是 clicked。按钮按下即提交
        // （见 onPressed），不允许被夺走才是 C# 的语义。
        preventStealing: true
        cursorShape: block.clickable ? Qt.PointingHandCursor : Qt.ArrowCursor
        // C# MainWindow.mainPicBox_MouseDown 在按下时提交选择。
        // 不等待松开：限时输入可能在按住期间超时或重绘并替换委托，
        // 此时 MouseArea 不会再发 clicked，导致有效的按下被丢弃。
        onPressed: event => {
            if (block.backend && block.clickable && block.blockData)
                // 复制发布时的身份和 Qt 按键号。C++ 在队列中解析按钮，
                // 并使用按下时记录的 KeyDown 修饰键。
                block.backend.queueBlockClick(block.blockData, event.button);
        }
        // 按钮的 Title（C# ButtonString.Title）——以前挂在原生 Button 上，
        // 去掉按钮样式后改挂在命中区上，行为不变。
        ToolTip.visible: mouse.containsMouse && block.tooltipText !== ""
        // 延迟/时长来自 TOOLTIP_SETDELAY / TOOLTIP_SETDURATION（C# WinForms
        // ToolTip 的 InitialDelay / AutoPopDelay，默认 500 / 5000ms）；
        // 附加属性的这两个值按**项**存储，所以每个按钮委托各绑一次。
        ToolTip.delay: block.backend ? block.backend.toolTipDelay : 500
        ToolTip.timeout: block.backend ? block.backend.toolTipDuration : 5000
        ToolTip.text: block.tooltipText
    }
}
