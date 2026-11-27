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
// Qt 文档（qmllint / ComponentBehavior: Bound）：LineDelegate、行内区块委托等
// 「嵌套组件」里引用外层 id（root / view / lineItem）在 Bound 下改为**编译期绑定
// 的静态查找**——不再依赖动态作用域，可被 qmlsc 编译进 C++，qmllint 的
// unqualified access 也随之消失。配套要求：外层“属性”（如 backend）在嵌套对象里
// 必须写成 root.backend，模型注入的 model/index 必须声明成 required property。
pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQml.Models
import io.yigekuoyou.eraengine

// 控制台视图 —— ListView 虚拟化渲染
//
//   ConsoleBackend 打印、排版并在帧边界发布文档模型。
//   QML 订阅发布后的模型区间信号，并在事件循环中合并视图更新。
//   「哪些行需要存在、委托何时创建/复用、滚到哪」全部交给 ListView：
//     * 虚拟化：只实例化可见 + cacheBuffer 范围内的委托（Qt 文档：
//       "ListView will only load as many delegate items as needed"）；
//     * reuseItems: true：滚出视口的委托进池复用（pooled/reused）；
//     * cacheBuffer = maxSpanReach × 行高：跨行立絵/负 ypos 图层在锚点行
//       滚出视口后仍保持可见（池化的前提是「完全滚出视口 + cacheBuffer」）。
//
// 委托 = 一个**显示行**（高度恒为一格）：行内每个最小单位区块一个
// ConsoleBlock（Repeater 建出），跨行图/图层靠溢出绘制 + 视口 clip 裁剪。
// 跨行叠放（后打印的图盖住先打印的立絵）由「后打印的行 = 后创建的委托」
// 天然保序 —— 打印顺序 z 随行号单调，与 C# 逐 part 绘制一致。
FocusScope {
    id: root
    objectName: "consoleRoot"     // D-Bus diagBlocks 读取实际 cell/font 用
    // 后处理绑定名：targetName 写 "console" 就能绑定整个控制台视图。
    readonly property string effectName: "console"
    focus: true
    readonly property bool isMobile: Qt.platform.os === "android" || Qt.platform.os === "ios"

    // The Quick window sets the publication cadence. The backend uses FPS as a cap.
    readonly property var pacingWindow: Window.window
    property ConsoleBackend pacingBackend: null
    onPacingWindowChanged: if (pacingBackend) pacingBackend.presentationWindow = pacingWindow
    onBackendChanged: {
        presentationToken = null;
        if (pacingBackend)
            pacingBackend.presentationWindow = null;
        pacingBackend = backend;
        if (pacingBackend)
            pacingBackend.presentationWindow = pacingWindow;
        syncLayout();
    }
    Component.onDestruction: if (pacingBackend) pacingBackend.presentationWindow = null

    // Process the input snapshot after its model notifications reach ListView.
    Connections {
        target: root.backend
        function onPresentationRequested(generation) {
            Qt.callLater(root.prepareInputFrame, root.backend, generation);
        }
    }

    Connections {
        target: root.pacingWindow
        function onFrameSwapped() { root.presentInputFrame(); }
    }

    property var presentationToken: null
    function prepareInputFrame(presenter: ConsoleBackend, generation: var): void {
        if (!presenter || presenter !== backend)
            return;
        if (presenter.waitingInput && !presenter.inputNoFocus)
            showCurrent();
        presentationToken = generation;
        if (pacingWindow) pacingWindow.update();
    }

    function presentInputFrame(): void {
        if (!backend || presentationToken === null)
            return;
        const token = presentationToken;
        presentationToken = null;
        backend.notifyFramePresented(token);
    }

    property ConsoleBackend backend: null   // ConsoleBackend（兼行模型）

    // ---- 工具提示样式（C# TOOLTIP_* 指令族）----
    // Qt 文档 qml-qtquick-controls-tooltip 的「Attached Tool Tips」：所有用
    // 附加属性 ToolTip 的项**共用一个实例**（Qt 为此省资源），`ToolTip.toolTip`
    // 拿到那个共享实例 —— 字体/延迟/颜色写到它上面即可对全部按钮生效。
    // 延迟与显示时长按**每项**存储，所以按钮委托各自绑定 backend.toolTipDelay。
    function applyToolTipStyle(): void {
        if (!backend)
            return;
        const tip = ToolTip.toolTip;
        if (!tip)
            return;
        // OwnerDraw（TOOLTIP_CUSTOM）打开时才用脚本设的字体（C# 的语义：
        // 不打开 OwnerDraw 就是系统默认外观，SetToolTipFont* 只是记下值）。
        // Qt 6.9 起 `Qt.font({})` 会报 “no valid font subproperties specified”
        // 并在首屏日志里打一条 Error：空对象不再被接受。给出明确的 family /
        // pointSize（缺省跟随应用字体）后再赋值。
        if (backend.toolTipCustom) {
            tip.font = Qt.font({
                family: backend.toolTipFontFamily !== ""
                            ? backend.toolTipFontFamily : Application.font.family,
                pointSize: backend.toolTipPointSize > 0
                            ? backend.toolTipPointSize : Application.font.pointSize
            });
        } else {
            tip.font = Application.font;
        }
        tip.delay = backend.toolTipDelay;
        tip.timeout = backend.toolTipDuration;
        // 颜色（TOOLTIP_SETCOLOR）：palette 影响样式提供的标签文字/底色；
        // 主题是否采纳取决于控件样式（Basic/Fusion 会采纳）。
        if (backend.toolTipForeColor.a > 0 || backend.toolTipBackColor.a > 0) {
            if (backend.toolTipForeColor.a > 0)
                tip.palette.windowText = backend.toolTipForeColor;
            if (backend.toolTipBackColor.a > 0)
                tip.palette.window = backend.toolTipBackColor;
        }
    }
    Connections {
        target: root.backend
        function onToolTipStyleChanged() { root.applyToolTipStyle() }
    }
    property var engine: null
    readonly property var lineModel: backend ? backend.documentModel : null
    // 标准标题画面（QML）是否显示：为真时隐藏底部输入行与原始输入层。
    property bool titleActive: false
    property int lineHeight: 19
    property string fontName: ""            // 来自 GuiManager
    property int fontSize: 18
    // 空颜色交给 ConsoleBlock/Qt Controls palette 使用系统主题。
    property string foreColor: ""
    property string focusColor: ""
    property string logColor: ""

    // ---- 网格/字号：只由舞台（C++ 配置画布）决定 ----
    // 舞台尺寸是 C++ 的事实（WindowController.stageWidth/stageHeight =
    // emuera.config 的 ウィンドウ幅/高さ），C++ 用同一对值推导：
    //   * 网格（列 = 舞台宽 ÷ 半角字宽、行 = 舞台高 ÷ 行高）
    //     → ConsoleBackend::gridColumns/gridRows（EraEngine::syncConsoleGrid）
    //   * maxLineUnits（折行/DRAWLINE 宽度）
    //   * GETCLIENTSIZE / CLIENTWIDTH / CLIENTHEIGHT
    // 所以 QML **不再推导网格、也不把网格推给 C++**：读取 backend 的网格，
    // 再把它摊到舞台逻辑像素上得到 cellWidth/cellHeight。
    //
    // 这条边界的意义：同一个游戏在任意窗口尺寸下（475x400 / 760x640 /
    // 1400x750 / 1901x1033）grid、字号、GETCLIENTSIZE 完全相同 —— 呈现层
    // 只把整块舞台等比缩放（Stage.qml 的一个 Item.scale），窗口尺寸不参与
    // 任何排版计算。上一版按窗口像素推导网格是错的：它让脚本看到的画布随
    // 设备而变（Android 窗口 1080x2400 与桌面 760x640 会得到不同列数）。
    //
    // 舞台逻辑尺寸：由 EraRender 从 Stage 注入（生产路径必填）；
    // 默认取自身尺寸，只有独立实例化（QML 单测）才会走到。
    property real stageWidth: width
    property real stageHeight: height
    readonly property real scrollBarWidth: Math.max(10, fontSize * 0.6)
    // 网格来自 C++（舞台推导的唯一一份公式）；backend 尚未接上时给 1，
    // 此时没有任何模型/委托，不会画出错位内容。
    readonly property int gridColumns: backend && backend.gridColumns > 0 ? backend.gridColumns : 1
    readonly property int gridRows: backend && backend.gridRows > 0 ? backend.gridRows : 1
    // 舞台快照的**行数**（C++ 发布，= 画布看得见的行数，见 C++ stageRows）。
    // 它不是 gridRows：画布高 = 舞台高 - 一行（输入条带），行从画布底往上排，
    // 首行可以只露出一部分 —— 本配置 838/14 = 59.86 → 60 行（首行露出 12px）。
    // 舞台快照、ListView 和图片层必须共用这一份行数。
    readonly property int stageRows: backend && backend.stageRows > 0 ? backend.stageRows : gridRows
    // 舞台坐标平面必须覆盖完整 stageWidth。滚动条是独立的呈现控件，
    // 不能从网格宽度扣除，否则 C++ 的 col=POS_X*fontSize/100/(fontSize/2)
    // 与 QML 的 x=col*cellWidth 会产生随列号增长的横向漂移。
    readonly property real gridWidthPx: Math.max(1, stageWidth)
    // 输入栏位于 viewport 的覆盖层，舞台坐标平面仍然是
    // 完整的 stageHeight —— 只把正文视口的下边界压到画布底（见 stageCanvasHeight）。
    readonly property real gridHeightPx: Math.max(1, stageHeight)

    // ---- 画布高度 = C# MainPicBox.Height（舞台减去底部输入行）----
    // C# MainWindow：`mainPicBox.Size = (WindowX, winHeight - menuHeight -
    // LineHeight)`、`richTextBox1 = (0, winHeight - LineHeight)` —— 输入框占
    // 客户端最底**一整行**，主画布并不含它。所以脚本看到的画布是
    //   CLIENTWIDTH  = Config.WindowX                     （像素）
    //   CLIENTHEIGHT = Config.WindowY - Config.LineHeight （像素）
    // 舞台（= 配置画布）比它高一行；这一行就是输入栏在舞台坐标系里的位置
    // （本移植的输入控件在视口覆盖层，默认对应舞台最底这一条带）。
    readonly property real stageCanvasHeight: Math.max(0, stageHeight - Math.max(1, lineHeight))

    // ---- 正文**从画布底往上**排（C# OnPaint 的 pointY）----
    // C#：`pointY = MainPicBox.Height - LineHeight`，最后一条显示行就画在这一
    // 高度，其余行按 -LineHeight 往上退 —— 内容不足一屏时整块贴底、空行留在
    // **顶部**；画布装不下时首行被推到画布上沿之外（只露出零头）。
    //   本配置：画布 838 = 59×14 + 12 → 60 行，首行从 -2 起、露出 12px。
    // 移植侧此前把行放在 row×行高（= 贴顶），于是每条显示行都比理论值高
    // `画布高 - 行数×行高`：55 行画面整体高 68px，且 rect.y 为负的 div 会被
    // 画布上沿裁掉（C# 里它们根本没到上沿）。
    // ListView 的委托 y 由视图管理：装得下时整块下移 stageTopInset，装不下时
    // 由 positionViewAtEnd 把「除不尽的零头」让给首行 —— 行、div、图片层共用
    // 同一份偏移，相对位置不变。
    readonly property int stageRowsFit: Math.max(1, Math.ceil(stageCanvasHeight / cellHeight))
    readonly property int stageShownRows: Math.min(stageRowsFit, view.count)
    readonly property real stageTopInset: Math.max(0,
        stageCanvasHeight - stageShownRows * cellHeight)
    // 单元格 = C# 的排版单位，**不从舞台摊**：
    //   列宽 = 字号/2（ConsoleLayout::columnWidthPx，C# 的 col * (int)(FontSize/2)）
    //   行高 = 配置「一行の高さ」（C# 的 pointY = row * Config.LineHeight）
    // C# 里这两个量都是固定整数，网格除不尽时剩下的零头（< 1 格）就是舞台
    // 底/右侧的空白，**不能**摊进每一格。一旦摊了，所有带坐标的东西（div 的
    // rect、<img> 的 width/height、ypos）都会随行/列号累积漂移：
    // FL3.8 拠点地图 5 行格子理论行距 74.2px（530*14/100），按舞台 852/59 摊
    // 就成了 76.2px —— 整张地图比脚本坐标高 2.7%。
    // 舞台尺寸仍然完整覆盖（gridWidthPx/gridHeightPx 不变），只是右下角留白。
    readonly property real cellWidth: Math.max(1, Math.floor(fontSize / 2))
    readonly property real cellHeight: Math.max(1, lineHeight)
    // 渲染字号：常规情况下 == 配置字号（舞台网格就是按它算出来的）。
    // 只有当配置自相矛盾（行高 < 字号）时才压到行距能容纳的大小 —— 这是
    // 「极端配置不重叠」的兜底，不参与窗口缩放（窗口缩放由 Stage 统一做）。
    readonly property real renderFontSize: Math.max(1, Math.min(fontSize,
                                                     Math.max(cellHeight, lineHeight)))

    readonly property var skImageLayers: backend ? backend.imageLayers : []
    readonly property real documentScrollOrigin: view.contentY - view.originY - view.y
    readonly property real imageLayerScrollOrigin: (backend ? backend.imageLayerTrimmedRows : 0) * cellHeight
        + (view.atYEnd ? (backend ? backend.lineCount : 0) * cellHeight
                       : documentScrollOrigin + stageCanvasHeight)
    // One scroll document. atYEnd is also the input-box placement state.
    function syncPointerViewport(): void {
        if (!backend) return;
        backend.setPointerViewport((view.contentY - view.originY - view.y) / cellHeight);
        backend.atDisplayEnd = view.atYEnd;
    }
    function showCurrent(): void { view.scrollToTail(); }
    function scrollHistory(lines): void { view.scrollByLines(lines); }

    // ---- 委托（一行 = 一个 delegate；行内区块用 Repeater 建出）----
    component LineDelegate: Item {
        id: lineItem
        required property var model
        required property int index
        property bool effectAvailable: true
        ListView.onPooled: effectAvailable = false
        ListView.onReused: effectAvailable = true
        readonly property var blocks: model.blocks
        width: ListView.view.width
        height: root.cellHeight
        Rectangle {
            anchors.fill: parent
            readonly property var background: lineItem.model.textBackground
            visible: background !== undefined && background !== ""
            color: visible ? background : "transparent"
            z: -2
        }
        // 行内区块：文本在行首（col 从 0 算），跨行图/ypos 图层溢出本行绘制，
        // 委托不 clip（Qt 文档禁止 delegate 内 clip），交给 ListView 的 clip。
        ConsoleBlockListModel { id: blockSlots; blocks: lineItem.blocks || [] }
        Repeater {
            model: blockSlots
            delegate: ConsoleBlock {
                id: lineBlock
                required property var blockValue
                blockData: blockValue
                backend: root.backend
                cellWidth: root.cellWidth
                cellHeight: root.cellHeight
                lineHeightPx: root.lineHeight
                columnWidthPx: root.cellWidth
                fontName: root.fontName
                fontSize: root.renderFontSize
                foreColor: root.foreColor
                focusColor: root.focusColor
                logColor: root.logColor
                isBacklog: !view.atYEnd
                stageLayer: root.showingStage
                textInViewport: {
                    if (lineBlock.kind !== "text") return true;
                    if (!lineItem) return false;
                    // Leave rows and graphics in place, but don't paint half a text row.
                    const top = lineItem.y + lineBlock.y - view.contentY;
                    return top >= -0.001 && top + lineBlock.height <= view.height + 0.001;
                }
            }
        }
    }

    // 历史与舞台共用几何、委托和跨行图片显示范围。
    component ConsoleView: ListView {
        // 内容整体下移量（舞台模式：正文贴画布底，见 root.stageTopInset）。
        // 历史视图贴顶（0）——回看时的滚动位置就是内容位置。
        property real topInset: 0
        // 视口下边界：舞台正文只画到画布底（C# MainPicBox），舞台最底那一条带子
        // 是输入框的位置，正文不许压上去。
        property real bottomInset: 0
        anchors.fill: parent
        anchors.topMargin: topInset
        anchors.bottomMargin: bottomInset
        clip: true
        reuseItems: true
        delegateModelAccess: DelegateModel.ReadOnly
        // cacheBuffer 只保留实例；displayMargin 才允许离屏锚点绘制。
        displayMarginBeginning: root.cellHeight * Math.max(2, root.backend ? root.backend.maxSpanReach : 2)
        displayMarginEnd: displayMarginBeginning
        cacheBuffer: Math.max(0, Math.min(displayMarginBeginning, 2 * height))
        delegate: LineDelegate {}
        onContentYChanged: root.syncPointerViewport()
        onOriginYChanged: root.syncPointerViewport()
        onYChanged: root.syncPointerViewport()
        onAtYEndChanged: root.syncPointerViewport()
    }

    // ---- 测试/调试入口（委托按需实例化，可能为 null）----
    // 模型行数（ListView.count 的透传；根 Item 上没有 count）
    readonly property bool showingStage: root.backend && root.backend.stageMode
    readonly property int rowCount: view.count
    // 立即完成 ListView 的挂起布局（同步建出模型变更对应的委托；测试用）
    function syncView() {
        if (backend)
            backend.flush();
        view.forceLayout();
        view.followOutput();
        // Explicit diagnostic/test barrier: the caller requested synchronous
        // layout above. Production tail requests remain coalesced and async.
        view.positionTail();
    }
    function lineItem(row) {
        return view.itemAtIndex(row);
    }
    // 独立舞台图片层的诊断/测试入口，图片顺序就是打印顺序。
    // 正文之上的那一层（普通 <img>、depth <= 0 的 div 图片）。
    function stageImageAt(index) {
        return stageImageLayer.imagesRepeater.itemAt(index);
    }
    // 正文之下的那一层（depth > 0 的 div 图片：拠点地图的底图 / 路径图）。
    function stageBackImageAt(index) {
        return stageBackImageLayer.imagesRepeater.itemAt(index);
    }
    // 第 row 行的第 i 个区块对象（行内顺序 = C++ 打平顺序）
    function blockAt(row, i) {
        const li = view.itemAtIndex(row);
        if (!li)
            return null;
        let n = 0;
        for (let k = 0; k < li.children.length; ++k) {
            const c = li.children[k];
            if (c && c.blockData !== undefined && c.blockData !== null) {
                if (n === i)
                    return c;
                ++n;
            }
        }
        return null;
    }
    // 存活委托里所有区块（诊断用；与 C++ 的 screenBlocks 不同源 —— 只含已建出的）
    function aliveBlockCount() {
        let n = 0;
        const activeView = view;
        for (let r = 0; r < activeView.count; ++r) {
            const li = activeView.itemAtIndex(r);
            if (!li)
                continue;
            for (let k = 0; k < li.children.length; ++k)
                if (li.children[k] && li.children[k].blockData)
                    ++n;
        }
        return n;
    }

    // 把字号/行高/字体推给 C++（C++ 据此动态重算所有区块的位置与尺寸）。
    // 注意：**网格不在这里推**——网格由 C++ 从舞台尺寸推导（唯一一份公式），
    // QML 只是读取它（见上方 gridColumns/gridRows）。
    function syncLayout(): void {
        if (!backend)
            return;
        backend.setDefaultFontName(fontName);
        backend.setFontSize(fontSize);
        backend.setLineHeight(lineHeight);
        backend.setTextboxViewport(Math.round(stageWidth), Math.round(stageCanvasHeight), Math.max(1, lineHeight));
    }
    onStageWidthChanged: syncLayout()
    onStageHeightChanged: syncLayout()
    onShowingStageChanged: syncPointerViewport()
    onFontSizeChanged: syncLayout()
    onFontNameChanged: syncLayout()
    onLineHeightChanged: syncLayout()

    // ---- SETBGIMAGE：背景图层（C# ConsoleBackground）----
    // 贴在正文**后面**：列表深度降序（后画的深度小、盖在上面），保持长宽比
    // 完整放入视口（C# BakeBackground:726 取宽高缩放比较小者；本移植用
    // PreserveAspectFit 的居中版本 —— 无测试游戏使用，视觉差可忽略）。
    Item {
        id: bgLayer
        anchors.fill: parent
        z: -1            // 一切正文之前
        Repeater {
            model: root.backend ? root.backend.backgroundImages : []
            delegate: Image {
                id: backgroundImage
                required property var modelData
                property int spriteRevision: 0
                // 后处理层按资源名接管这一张图（见 EffectHost.findTarget）
                readonly property string resourceName: modelData.name
                readonly property string effectName: "image:" + resourceName
                anchors.fill: parent
                source: "image://emuera/" + encodeURIComponent(modelData.name) + "?v=" + spriteRevision
                // 舞台图片层同样是运行期精灵（合成像/背景）：不吃 URL 缓存
                cache: false
                // C# BakeBackground：按「填满窗口」缩放（`cropHorizontally =
                // bh*scaleW < H` -> 按宽或高取大者），即 cover 而不是 fit；
                // 横向居中（paddingX = (W - newWidth) / 2）、纵向从 y=0 起画。
                fillMode: Image.PreserveAspectCrop
                opacity: modelData.alpha / 255
                asynchronous: true
                retainWhileLoading: true
                verticalAlignment: Image.AlignTop
                Connections {
                    target: root.backend
                    function onSpriteImagesChanged(names) {
                        if (names.includes(backgroundImage.resourceName.trim().toUpperCase()))
                            ++backgroundImage.spriteRevision;
                    }
                }
            }
        }
    }

    // ---- 可视区 ----
    Item {
        id: viewport
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        focus: root.primitiveInput || (root.isMobile && root.anyKeyInput)

        // Pointer tracking does not intercept button presses or clear on exit.
        HoverHandler {
            id: pointerHover
            onPointChanged: {
                if (!hovered || !root.backend) return;
                root.syncPointerViewport();
                root.backend.updateViewportPointer(point.position.x, point.position.y);
            }
        }

        ConsoleInput {
            id: inputOverlay
            objectName: "consoleInputOverlay"
            z: 30
            backend: root.backend
            engine: root.engine
            titleActive: root.titleActive
            fontName: root.fontName
            fontSize: root.fontSize
            lineHeight: root.lineHeight
            foreColor: root.foreColor
            focusColor: root.focusColor
            x: root.backend ? root.backend.textboxRect.x : 0
            y: root.backend ? root.backend.textboxRect.y : root.stageCanvasHeight
            width: root.backend ? root.backend.textboxRect.width : root.stageWidth
            height: root.backend ? root.backend.textboxRect.height : root.lineHeight
        }

        // ---- HTML_PRINT_ISLAND：完全独立的 HTML 层（C# _htmlElementList）----
        // 不随正文滚动：从渲染区顶端 y=0 起按行高排列；C# 在普通文本/CBG 之后
        // 绘制（盖在文字上）、工具提示之前。岛层按钮已由 C++ 禁用（enabled=false），
        // 点击只属于正文 —— 这里按「每岛行 = 一个行委托」复用 ConsoleBlock 渲染。
        Item {
            id: islandLayer
            anchors.top: viewport.top
            anchors.left: viewport.left
            anchors.right: viewport.right
            height: root.cellHeight * (root.backend ? root.backend.htmlIsland.length : 0)
            z: 10                      // 正文（ListView）之上
            visible: height > 0
            Repeater {
                model: root.backend ? root.backend.htmlIsland : []
                delegate: Item {
                    id: islandRow
                    required property var modelData
                    required property int index
                    width: islandLayer.width
                    height: root.cellHeight
                    y: index * root.cellHeight
                    Repeater {
                        model: islandRow.modelData.blocks
                        delegate: ConsoleBlock {
                            required property var modelData
                            blockData: modelData
                            backend: root.backend
                            cellWidth: root.cellWidth
                            cellHeight: root.cellHeight
                            lineHeightPx: root.lineHeight
                            columnWidthPx: root.cellWidth
                            fontName: root.fontName
                            fontSize: root.renderFontSize
                            foreColor: root.foreColor
                            focusColor: root.focusColor
                            logColor: root.logColor
                            isBacklog: false
                        }
                    }
                }
            }
        }

        // 打印图片层与背景分离，位于正文之上、HTML island 之下。
        // 图片保留 sourceRow/点击信息，用同一个 ConsoleBlock 渲染 src/srcb。
        //
        // 为什么是**两层**：C# 把所有 part 按 depth 降序画，`depth > 0` 的 div
        // 内容排在正文（depth 0）之前 —— FL3.8 拠点地图的底图(10)/路径图(3) 在
        // 正文**下面**、节点文字(1) 压在上面。一个图层做不到「一半在上一半在下」，
        // 于是按 C++ 的 behindText 拆成：
        //   stageImageLayer     z = 5    正文之上（普通 <img>、depth <= 0 的 div）
        //   stageBackImageLayer z = -0.5 正文之下、背景之上（depth > 0 的 div）
        component StageImageLayer: Item {
            id: imageLayer
            // Share depth order with SK sprites when present. In that case
            // apply the document scroll yourself in a viewport-clipped plane.
            readonly property bool composite: root.skImageLayers.length > 0
            parent: composite ? viewport : view.contentItem
            x: 0
            y: composite ? 0 : view.originY
            width: view.width
            height: composite ? root.stageCanvasHeight : view.contentHeight
            clip: true
            property var images: []
            property bool behind: false
            // A small prefetch margin avoids delegate churn on tiny scrolls.
            // Query includes offscreen anchors with overlapping image rectangles.
            readonly property int firstRow: Math.floor((view.contentY - view.originY)
                                                       / root.cellHeight) - 4
            readonly property int lastRow: Math.ceil((view.contentY - view.originY + view.height)
                                                     / root.cellHeight) + 4
            function refreshImages(): void {
                const next = root.backend && root.backend.stageMode && visible
                    ? root.backend.imageBlocksInRange(firstRow, lastRow, behind) : [];
                // Keep actual delegates when scrolling leaves the selected images unchanged.
                if (JSON.stringify(next) !== JSON.stringify(images)) images = next;
            }
            onFirstRowChanged: refreshImages()
            onLastRowChanged: refreshImages()
            onVisibleChanged: refreshImages()
            onBehindChanged: refreshImages()
            Component.onCompleted: refreshImages()
            Connections {
                target: root.backend
                function onStageImageBlocksChanged() { imageLayer.refreshImages(); }
                function onStageChanged() { imageLayer.refreshImages(); }
            }
            // 测试/诊断入口：委托按需实例化（顺序 = C++ 发布顺序）
            property alias imagesRepeater: layerRepeater
            // 不依赖 view.count：换帧/清屏期间 ListView 可能暂时为空，
            // 但 C++ 已经发布了图片快照。舞台模式本身才是显示条件。
            visible: root.backend && (root.backend.stageMode || composite)
            // 图片层「全体缩放」：子项一律用**未缩放的配置像素坐标**摆放
            // （1 行 = root.lineHeight，1 列 = root.fontSize/2，与 C++
            // ConsoleLayout::columnWidthPx() 同一基准），整层只套一个 Scale。
            // 这样 title 的 36 条切片共用一次栅格化，条与条的边界落在同一套
            // 连续变换上，不会因逐项取整而在中间留下 1px 暗缝。
            readonly property real unitRow: Math.max(1, root.lineHeight)
            readonly property real imageScale: root.cellHeight / unitRow
            // 画布列宽：舞台真实列宽（root.cellWidth = 舞台宽 / 列数）先除回
            // 整层缩放，缩放之后正好落回舞台的列 —— 图片与文字共用同一套列。
            readonly property real unitCol: Math.max(1, root.cellWidth / imageScale)
            // 用 item.scale + 左上变换原点实现「整层一次缩放」。
            scale: imageScale
            transformOrigin: Item.TopLeft
            Repeater {
                id: layerRepeater
                model: imageLayer.images
                delegate: ConsoleBlock {
                    required property var modelData
                    required property int index
                    z: imageLayer.composite ? -modelData.divDepth + 0.5 : index
                    blockData: modelData
                    stageLayer: true
                    imageOverlay: true
                    backend: root.backend
                    // 未缩放空间的格尺寸；整层 Scale 负责映射到舞台实际像素。
                    cellWidth: imageLayer.unitCol
                    cellHeight: imageLayer.unitRow
                    lineHeightPx: imageLayer.unitRow
                    columnWidthPx: root.cellWidth
                    // 位置按格子、尺寸用图片原始尺寸（满格会把图拉伸几像素）。
                    fixedWidth: modelData.pxWidth !== undefined ? modelData.pxWidth : 0
                    fixedHeight: modelData.pxHeight !== undefined ? modelData.pxHeight : 0
                    fontName: root.fontName
                    fontSize: root.renderFontSize
                    foreColor: root.foreColor
                    focusColor: root.focusColor
                    logColor: root.logColor
                    // Absolute document row plus the original pixel ypos.
                    y: modelData.sourceRow * imageLayer.unitRow
                       + (modelData.pxTop !== undefined
                          ? modelData.pxTop : offsetRows * imageLayer.unitRow)
                       - (imageLayer.composite ? root.documentScrollOrigin : 0)
                }
            }
            Repeater {
                model: root.skImageLayers.filter(layer => (layer.depth > 0) === imageLayer.behind)
                delegate: Image {
                    id: skImage
                    objectName: "skImageLayerSprite"
                    required property var modelData
                    property int spriteRevision: 0
                    readonly property rect paintRect: {
                        // Refresh both pixels and sprite placement on publication.
                        const revision = spriteRevision;
                        return revision >= 0 && root.backend
                            ? root.backend.spritePaintRect(modelData.sprite, modelData.width, modelData.height)
                            : Qt.rect(0, 0, modelData.width, modelData.height);
                    }
                    x: modelData.x + paintRect.x
                    y: root.stageCanvasHeight - modelData.height + modelData.y + paintRect.y
                       - (modelData.followScroll ? root.imageLayerScrollOrigin - modelData.initialScroll : 0)
                    width: paintRect.width
                    height: paintRect.height
                    z: -modelData.depth
                    opacity: modelData.opacity / 255
                    source: "image://emuera/" + encodeURIComponent(modelData.sprite) + "?v=" + spriteRevision
                            + (modelData.matrix ? "&cm=" + modelData.matrix : "")
                    cache: false
                    asynchronous: false
                    Connections {
                        target: root.backend
                        function onSpriteImagesChanged(names) {
                            if (names.includes(skImage.modelData.sprite.trim().toUpperCase()))
                                ++skImage.spriteRevision;
                        }
                    }
                }
            }
        }

        // 正文之上：普通 <img>、depth <= 0 的 div 图片（立絵 / 标题切片 / 地图节点图）。
        StageImageLayer {
            id: stageImageLayer
            objectName: "stageImageLayer"
            z: 5
            behind: false
        }

        // 正文之下：depth > 0 的 div 图片（拠点地图的底图 / 路径图）。
        StageImageLayer {
            id: stageBackImageLayer
            objectName: "stageBackImageLayer"
            z: -0.5
            behind: true
        }

        // Scrollbar overlays the right edge without changing the logical grid.
        // Its thumb is a sibling above the document and below the input box.
        Item {
            id: scrollBarSlot
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            width: root.scrollBarWidth
            z: 20
        }

        ConsoleView {
            id: view
            objectName: "consoleListView"
            model: root.lineModel
            interactive: !root.primitiveInput
            boundsBehavior: Flickable.StopAtBounds
            // Behind every document delegate/image: buttons retain their press
            // handler. As a Flickable child this yields a drag to ListView;
            // only an un-stolen click delivers blank input, never a scroll.
            MouseArea {
                objectName: "blankInputMouse"
                parent: view.contentItem
                z: -1
                x: 0
                y: view.contentY
                width: view.width
                height: view.height
                enabled: root.backend && root.backend.waitingInput
                         && root.backend.mouseInputEnabled
                         && !root.primitiveInput && !root.anyKeyInput
                acceptedButtons: Qt.LeftButton | Qt.RightButton | Qt.MiddleButton
                preventStealing: false
                scrollGestureEnabled: false
                onClicked: event => root.backend.queueBlankClick(event.button, event.modifiers)
            }
            // 历史日志也画在同一块画布上（C# 的 backlog 走 OnPaint，MainPicBox
            // 高 = 舞台高 - 一行），底部输入条带不属于它。
            // 注：历史是**可滚动**视图，末尾由 positionViewAtEnd 贴底；不满一屏时
            // 不做贴底内缩 —— 跨行图（div/<img> 占多行）会让「行数×行高」低估
            // 内容高度，内缩会把整块内容推出视口。
            bottomInset: Math.max(0, root.stageHeight - root.stageCanvasHeight)

            // 普通日志模式跟随新增输出；舞台模式下历史回看位置独立保存。
            // Qt ListView 删除头部行后 originY 可以改变，末尾判断必须减去它。
            readonly property bool atTail: atYEnd
            topInset: root.showingStage ? root.stageTopInset : 0
            property bool followPending: true
            onModelChanged: followPending = true

            // Model and input notifications coalesce tail requests before positioning.
            function scrollToTail() {
                followPending = true;
                positionTail();
            }

            function positionTail() {
                if (dragging || flicking) { followPending = false; return; }
                if (!followPending || count === 0 || height <= 0) return;
                const tailY = originY + Math.max(0, count * root.cellHeight - height);
                // Large jumps use the view's index-based positioning so it
                // can skip the delegates between the viewport and the tail.
                if (Math.abs(tailY - contentY) > height)
                    positionViewAtEnd();
                else
                    contentY = tailY;
                followPending = false;
                root.syncPointerViewport();
            }

            function scrollByLines(lines) {
                forceLayout();
                const first = indexAt(1, contentY + 1);
                const row = first >= 0 ? first : 0;
                positionViewAtIndex(Math.max(0, Math.min(count - 1, row - lines)), ListView.Beginning);
            }

            function followOutput() {
                if (followPending || (!root.showingStage && !(root.backend && root.backend.inputNoFocus)))
                    scrollToTail();
            }

            onHeightChanged: if (atTail) {
                followPending = true;
                Qt.callLater(followOutput);
            }
            Component.onCompleted: scrollToTail()

            // 合并模型通知，布局完成后仅为普通日志模式定位到末尾。
            Connections {
                target: root.lineModel
                function onRowsAboutToBeInserted() { view.followPending = view.followPending || view.atYEnd; }
                function onRowsAboutToBeRemoved() { view.followPending = view.followPending || view.atYEnd; }
                function onRowsInserted() {
                    Qt.callLater(view.followOutput);
                }
                // CLEARLINE 先删除旧页再插入新页。仅监听 rowsInserted 时，
                // ListView 可能在删除阶段保留上一页的 contentY，导致新选择项
                // 只有鼠标悬停时才暴露出来。
                function onRowsRemoved() {
                    Qt.callLater(view.followOutput);
                }
                function onModelReset() {
                    Qt.callLater(view.followOutput);
                }
            }

            // C++/D-Bus/菜单的滚动请求（滚动状态归本视图所有）
            Connections {
                target: root.backend
                function onCleared() {
                    view.followPending = true;
                    Qt.callLater(view.followOutput);
                }
                function onScrollRequested(lines) {
                    root.scrollHistory(lines);
                }
                function onScrollToBottomRequested() {
                    root.showCurrent();
                }
            }

            ScrollBar.vertical: ScrollBar {
                objectName: "consoleScrollBar"
                // attached ScrollBar 仍由 view 提供位置和范围，但实际控件
                // 放在独立槽位中；因此它不会盖住最后一列舞台内容。
                parent: scrollBarSlot
                anchors.fill: parent
                policy: ScrollBar.AsNeeded
                // Normalized Qt Quick range: maximum is the last thumb position.
                readonly property real maximum: Math.max(0, 1 - size)
                property real value: position
                onValueChanged: if (Math.abs(position - value) > 0.00001) position = value
                onPositionChanged: {
                    if (Math.abs(value - position) > 0.00001) value = position;
                }
            }
        }

        WheelHandler {
            target: null
            enabled: !root.primitiveInput
            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
            onWheel: event => {
                if (root.backend)
                    root.backend.requestScrollBy(event.angleDelta.y > 0 || event.pixelDelta.y > 0 ? 3 : -3);
            }
        }

        MouseArea {
            objectName: "primitiveMouse"
            anchors.fill: parent
            z: 10
            enabled: root.primitiveInput
            acceptedButtons: Qt.AllButtons
            onPressed: e => {
                // WinForms MouseButtons values; coordinates relative to the lower left.
                // C#：clientPoint.Y = point.Y - ClientHeight，ClientHeight =
                // MainPicBox.Height = 舞台高 - 一行（输入框占最底那一行），
                // 所以底部输入行里的点不属于画布，y 在画布底边为 -1。
                const button = e.button === Qt.LeftButton ? 1048576 : e.button === Qt.RightButton ? 2097152 : e.button === Qt.MiddleButton ? 4194304 : e.button === Qt.BackButton ? 8388608 : 16777216;
                root.backend.queueMouseKey(1, button, Math.round(e.x), Math.round(e.y - root.stageCanvasHeight), -1);
            }
            onWheel: e => root.backend.queueMouseKey(2, e.angleDelta.y, Math.round(e.x), Math.round(e.y - root.stageCanvasHeight), 0)
        }

        // 任意键型等待（WAIT/WAITANYKEY/FORCEWAIT/ANYKEY）：点击控制台任意处即继续。
        // 对齐 C# MainWindow：IsWaitingEnterKey 时左/右键都走 PressEnterKey。
        MouseArea {
            objectName: "anyKeyMouse"
            anchors.fill: parent
            z: 10
            enabled: root.anyKeyInput
            acceptedButtons: Qt.AllButtons
            onPressed: e => {
                root.backend.queueAnyKey();
                e.accepted = true;
            }
        }

        // 滚轮：交给 ListView（Flickable）原生处理 —— 像素级平滑滚动，
        // 触摸板手势直接可用；委托增删由模型信号驱动，不触碰任何数据。

        Keys.onPressed: e => {
            if (!root.backend)
                return;
            if (root.primitiveInput) {
                // INPUTMOUSEKEY：把**原始 Qt 键码与 Qt 修饰符**交给后端，
                // 由 C++ 的键码模型（GameView/key_map.h）在**编译期**已定死的
                // Qt→Emuera 对应关系换算成 (keycode, keydata)（对齐 C#
                // PressPrimitiveKey）。这里不再出现任何数字键码 —— 旧实现把
                // Qt::Key → WinForms Keys 的映射表、F 键算术、修饰位都硬编码在
                // 本文件里，Windows 之外无处复用；现在对应关系只在 C++ 一份。
                root.backend.queueQtKey(e.key, e.modifiers);
                e.accepted = true;
                return;
            }
            if (root.anyKeyInput) {
                // 任意键型等待：回车即继续（点击由 anyKeyMouse 处理）
                if (e.key === Qt.Key_Return || e.key === Qt.Key_Enter) {
                    root.backend.queueAnyKey();
                    e.accepted = true;
                }
                return;
            }
            // 网格滚动的键盘语义（旧实现的 PageUp/PageDown/End）
            const page = root.gridRows;
            if (e.key === Qt.Key_PageUp) {
                root.scrollHistory(page);
                e.accepted = true;
            } else if (e.key === Qt.Key_PageDown) {
                if (view.atYEnd)
                    root.showCurrent();
                else
                    root.scrollHistory(-page);
                e.accepted = true;
            } else if (e.key === Qt.Key_End) {
                root.showCurrent();
                e.accepted = true;
            }
        }
    }

    // 等待类型分支（与旧实现一致）
    readonly property bool primitiveInput: backend && backend.waitingInput && backend.inputKind === "INPUTMOUSEKEY"
    readonly property bool anyKeyInput: backend && backend.anyKeyInput
    readonly property bool stringInputKind: backend && backend.stringInput

    Component.onCompleted: {
        syncLayout();
        applyToolTipStyle();   // TOOLTIP_SET* 可能在界面出现前就已下发
    }
}
