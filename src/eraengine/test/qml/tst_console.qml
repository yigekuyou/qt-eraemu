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
import QtQuick.Controls
import QtTest
import io.yigekuoyou.eraengine

// QML 侧测试：只验证“接线/呈现”，逻辑在 C++（test_console_backend）已覆盖。
// 视图形态：ListView（一行一委托，行内 Repeater 建区块）——
// 夹具经 context property 注入（consoleFixture / consoleQmlPath）。
TestCase {
    id: tc
    name: "ConsoleView"
    when: windowShown

    // 需要一个真实窗口，鼠标事件才能送达（并触发 MouseArea）
    Window {
        id: win
        width: 400
        height: 300
        visible: true
        Item { id: host; anchors.fill: parent }
    }

    property var backend: consoleFixture.create(tc)
    property var comp: null
    property var view: null
    property var inputBar: null

    function init() {
        comp = Qt.createComponent("file://" + consoleQmlPath);
        verify(comp.status === Component.Ready, comp.errorString());
        view = comp.createObject(host, {
            "backend": backend,
            "lineHeight": 20,
            "width": 320,
            "height": 200
        });
        verify(view !== null, "Console.qml 创建失败");
        // Console 只读网格（唯一推导在 C++：列 = 舞台宽 ÷ 半角字宽、
        // 行 = 舞台高 ÷ 行高）。夹具必须给出与 320x200 舞台一致的一组，
        // 否则测的就不是生产里那种「舞台 ↔ 网格同源」的状态。
        backend.setGridColumns(Math.floor(320 / Math.max(1, view.fontSize / 2)));
        backend.setGridRows(Math.floor(200 / Math.max(1, view.lineHeight)));
        // 画布行数 = (舞台高 - 1) / 行高（C#：画布 = 舞台高 - 一行，首行可只露一半）
        backend.stageCanvasRows = Math.floor((200 - 1) / Math.max(1, view.lineHeight));
        inputBar = findChild(view, "consoleInputOverlay");
        verify(inputBar !== null);


    }

    function cleanup() {
        consoleFixture.clearTextbox(backend);
        consoleFixture.finishInput(backend);
        consoleFixture.redraw(backend, 1);
        backend.stageMode = false;
        backend.stageInputRowReserved = false;
        backend.resumeTextbox();
        backend.atDisplayEnd = true;
        inputBar = null;
        if (view) { view.destroy(); view = null; }
        backend.clearAll();
        backend.setTabWidth(0);
    }

    // 打印 n 行并等模型/视图同步（flush 一帧 + 事件循环）
    function printLines(n) {
        backend.clearAll();
        for (let i = 0; i < n; ++i) {
            backend.print("L" + i);
            backend.newline();
        }
        backend.flush(); view.syncView();
    }

    function test_inputOverlayTracksLogicalClientAndIgnoresScroll() {
        const field = findChild(inputBar, "consoleInputField");
        const list = findChild(view, "consoleListView");
        compare(inputBar.parent, list.parent.parent, "input overlay is outside the clipped canvas");
        verify(list.parent.clip && inputBar.z > list.parent.z);
        compare(backend.textboxRect, Qt.rect(0, 180, 320, 20));
        printLines(40);
        wait(1);
        const position = inputBar.mapToItem(host, 0, 0);
        list.contentY = list.originY;
        wait(1);
        compare(inputBar.mapToItem(host, 0, 0), position);
        verify(field.visible && field.enabled);
        backend.moveTextbox(0, 0, 120);
        compare(inputBar.mapToItem(host, 0, 0), position, "backlog defers new rectangle");
        backend.requestScrollToBottom();
        wait(1);
        compare(backend.textboxRect, Qt.rect(0, 160, 120, 20));
        compare(inputBar.width, 120);
        backend.resumeTextbox();
        compare(backend.textboxRect, Qt.rect(0, 180, 320, 20));
        compare(inputBar.mapToItem(host, 0, 0), position);
    }

    function test_hoverAndInjectionSharePointerState() {
        backend.clearAll();
        backend.printButton("target", 42);
        backend.newline();
        backend.print("plain");
        backend.flush(); view.syncView();
        const button = view.blockAt(0, 0);
        verify(button !== null);
        mouseMove(button, button.width / 2, button.height / 2);
        wait(1);
        compare(backend.pointingButton(), "42");
        mouseMove(view.blockAt(1, 0), 2, 2);
        wait(1);
        compare(backend.pointingButton(), "");
    }

    // 正文**最底一行**属于舞台：C# 的 richTextBox1 在 MainPicBox 之下，
    // MainPicBox.Height 已经不含它 —— 正文最后一行就画在画布最底那一行
    // （OnPaint 的 pointY 从 MainPicBox.Height - LineHeight 起往上退）。
    // 所以「预留输入行」只让舞台少显示一行，不能把最底一行搬进输入栏：
    // 搬了整屏会逐行差一行，分栏窗的底边（最底一行）也会跑出舞台。
    function test_bottomLineStaysOnStage() {
        backend.stageInputRowReserved = true;
        backend.stageMode = true;
        backend.clearAll();
        const cap = backend.stageRows;          // 舞台正文行数（gridRows - 输入行）
        const field = findChild(inputBar, "consoleInputField");
        verify(findChild(inputBar, "consoleInputEcho") === null, "输入栏不再有回显层");
        // 正好装满舞台：全部都在舞台上
        for (let i = 0; i < cap; ++i) {
            backend.print("E" + i);
            backend.newline();
        }
        backend.flush();
        view.syncView();
        compare(view.rowCount, cap, "正文正好一屏：cap 行全在舞台上");
        compare(view.blockAt(cap - 1, 0).blockData.text, "E" + (cap - 1),
                "最底一行（最新行）占舞台最后一行");

        // 再打一行 -> 镜头下移一行，最新行仍占舞台最后一行（不搬出舞台）
        backend.print("＞");
        backend.flush();
        view.syncView();
        compare(view.rowCount, cap + 1, "统一文档保留滚出视口的 E0");
        compare(backend.stageModel.rowCount(), cap, "当前舞台快照仍是 cap 行");
        const document = findChild(view, "consoleListView");
        compare(document.indexAt(1, document.contentY + 1), 1, "可视首行上移到 E1");
        compare(view.blockAt(1, 0).blockData.text, "E1");
        compare(view.blockAt(cap, 0).blockData.text, "＞",
                "最新一行（＞）占舞台最后一行，不搬进输入栏");
        compare(view.lineItem(cap).mapToItem(view, 0, 0).y + view.cellHeight,
                view.stageCanvasHeight, "最新行底边仍是画布底");

        // 输入栏贴舞台左边缘占满整行（回显层已随「摘行」一起去掉）
        compare(field.mapToItem(host, 0, 0).x, inputBar.mapToItem(host, 0, 0).x,
                "输入栏贴左边缘");
        compare(field.width, inputBar.width, "输入栏占满整行");
    }

    // C# EmueraConsole.OnPaint：画布高 = 舞台高 - 一行，`pointY` 从画布底往上退 ——
    // 画布高不是行高整数倍时，**首行只露出一部分**（838 = 59×14 + 12 → 60 行，
    // 首行从 -2 起）。舞台因此要：
    //   ① 正文视口止于画布底（不许压到输入条带）；
    //   ② 行数 = ceil(画布高 / 行高)，滚到末尾把零头让给首行。
    function test_stageClipsTopRowLikeCppPaint() {
        backend.stageInputRowReserved = true;
        backend.stageMode = true;
        backend.clearAll();
        // 舞台 195 / 行高 20 → 画布 175 = 8×20 + 15：9 行，首行露出 15px
        view.stageHeight = 195;
        view.height = 195;    // 生产里 stageHeight == 舞台高；测试也要一起改
        view.syncView();
        wait(1);   // 视口高度变化 → positionStage 走 Qt.callLater
        compare(view.stageCanvasHeight, 175, "画布高 = 舞台高 - 一行");
        const cap = backend.stageRows;
        compare(cap, 9, "画布容得下 9 行（ceil(175 / 20)）");
        for (let i = 0; i < cap; ++i) {
            backend.print("P" + i);
            backend.newline();
        }
        backend.flush();
        view.syncView();
        wait(1);
        compare(view.rowCount, cap, "舞台快照 = 画布行数");
        compare(view.stageTopInset, 0,
                "装不下（9×20 > 175）时不留顶部空白：零头留给首行");
        const first = view.lineItem(0);
        compare(first.mapToItem(view, 0, 0).y, 175 - cap * view.cellHeight,
                "首行上移到画布外（露出 15px）");
        const last = view.lineItem(cap - 1);
        compare(last.mapToItem(view, 0, 0).y + view.cellHeight, 175,
                "末行底边 = 画布底");
    }

    // 舞台几何必须**随行高变化重算**（换游戏/改字号 → 配置行高变了）：
    // 画布高、可见行数、贴底偏移都不能是启动时算一次就冻住的常量。
    function test_stageGeometryFollowsLineHeight() {
        backend.stageInputRowReserved = true;
        backend.stageMode = true;
        backend.clearAll();
        view.stageHeight = 200;
        view.height = 200;
        view.lineHeight = 20;               // 画布 180，容纳 9 行
        view.syncView();
        compare(view.cellHeight, 20);
        compare(view.stageCanvasHeight, 180);
        compare(view.stageRowsFit, 9);
        const five = 5;
        for (let i = 0; i < five; ++i) {
            backend.print("L" + i);
            backend.newline();
        }
        backend.flush(); view.syncView(); wait(1);
        compare(view.stageTopInset, 180 - five * 20, "5 行贴画布底");
        // 行高改成 25（= 换一份配置）：画布 175、容纳 7 行、5 行时贴底 50
        view.lineHeight = 25;
        view.syncView(); wait(1);
        compare(view.cellHeight, 25, "单元格高跟着行高走");
        compare(view.stageCanvasHeight, 175, "画布高 = 舞台高 - 新行高");
        compare(view.stageRowsFit, 7, "可见行数按新行高重算");
        compare(view.stageTopInset, 175 - five * 25, "贴底偏移按新行高重算");
        const last = view.lineItem(five - 1);
        compare(last.mapToItem(view, 0, 0).y + view.cellHeight, 175,
                "末行底边仍在画布底（几何是算出来的，不是缓存的）");
    }

    // 起居室立绘的 TITLE（HOUSING_MAIN.ERB:171-183 经 画像セット_P）自带
    // <br> 与 ERB 色标：`@C:16776960@i@C@@C:16711808@i@/C@`。C# 用 TextRenderer
    // 画纯文本会原样吐出标记，引擎在发布区块前将其清理。
    function test_tooltipStripsErbAndHtmlMarkup() {
        backend.stageInputRowReserved = true;
        backend.stageMode = true;
        backend.clearAll();
        consoleFixture.printHtml(backend,
            "<button value='7' title='【艾露】<br>@C:16776960@i@C@@C:16711808@i@/C@'>立绘</button>");
        consoleFixture.request(backend, "INPUT");
        backend.flush(); view.syncView(); wait(1);
        const b = view.blockAt(backend.lineCount - 1, 0);
        verify(b !== null, "区块发布到舞台");
        compare(b.blockData.tooltip, "【艾露】\nii", "后端发布已处理的纯文本提示");
        compare(b.tooltipText, b.blockData.tooltip);
        verify(b.clickable, "仍然是可点按钮");
    }

    // C++ 传来的 tooltip 必须真的弹出来，而不只是躺在 blockData 里：
    // C# ButtonString.Title → WinForms ToolTip（InitialDelay/AutoPopDelay 由
    // TOOLTIP_SETDELAY/SETDURATION 控制）。这里钉住「悬停 → 弹出 → 文本一致」，
    // 并确认不可点的 <nonbutton title> 也能出提示（C# 里 Title 与可点无关）。
    function test_tooltipPopsUpForTitledSpan() {
        backend.stageInputRowReserved = true;
        backend.stageMode = true;
        backend.clearAll();
        consoleFixture.printHtml(backend, "<nonbutton title='这是提示'>T</nonbutton>");
        consoleFixture.request(backend, "INPUT");
        backend.flush(); view.syncView(); wait(1);
        const b = view.blockAt(backend.lineCount - 1, 0);
        verify(b !== null, "区块发布到舞台");
        compare(b.blockData.tooltip, "这是提示", "C++ 的 tooltip 到达委托");
        compare(b.clickable, false, "nonbutton 不可点");
        mouseMove(b, b.width / 2, b.height / 2);
        tryVerify(function() { return ToolTip.toolTip !== null && ToolTip.toolTip.visible; },
                  3000, "悬停后 tooltip 弹出");
        compare(ToolTip.toolTip.text, "这是提示", "弹出的文本 = C++ 传来的 title");
    }

    // 图片层与正文行共用同一份纵向偏移：内容溢出画布时首行被推到画布外
    // （contentY = 内容高 - 画布高，不是行高的整数倍），图片必须跟着上移同样的
    // 像素，否则立絵会与它所在的行错开几个像素（C#：rect.Y = pointY + top）。
    function test_imageLayerSharesClippedTopOffset() {
        backend.stageInputRowReserved = true;
        backend.stageMode = true;
        backend.clearAll();
        consoleFixture.printHtml(backend,
            "<div rect='80px,20px,80px,80px'><img src='offset_atlas' width='80px' height='80px'></div>");
        consoleFixture.request(backend, "INPUT");
        backend.flush(); view.syncView();
        while (backend.lineCount < view.stageRows) backend.newline();
        backend.flush(); view.syncView();
        view.stageHeight = 195;          // 画布 175 = 8×20 + 15 → 首行上移 5px
        view.height = 195;
        view.syncView(); wait(1);
        compare(view.stageTopInset, 0, "画布装不下时不留顶部空白");
        const rowY = view.lineItem(0).mapToItem(view, 0, 0).y;
        compare(rowY, 175 - view.stageRows * view.cellHeight,
                "首行被推到画布外（露出 15px）");
        const img = view.stageImageAt(0);
        verify(img !== null, "舞台有图片层委托");
        tryCompare(findChild(img, "blockImage"), "status", Image.Ready);
        compare(img.y, img.blockData.sourceRow * view.cellHeight + img.blockData.pxTop,
                "图片使用内容坐标，不补偿 contentY");
        compare(img.mapToItem(view, 0, 0).y, rowY + img.blockData.pxTop,
                "渲染后的图片随首行一起上移同一像素");
    }

    function test_shortStagePaintsImageAboveFirstRow() {
        backend.stageMode = true;
        consoleFixture.makePointerImage();
        consoleFixture.printHtml(backend, "<button value='7'><img src='pointer_blue'"
            + " width='20px' height='20px' ypos='-30px'></button>");
        view.syncView();
        compare(view.rowCount, 1);
        const row = view.lineItem(0);
        const block = view.stageImageAt(0);
        verify(row !== null && block !== null);
        tryCompare(findChild(block, "blockImage"), "status", Image.Ready);
        const rowTop = row.mapToItem(view, 0, 0).y;
        const top = block.mapToItem(view, 0, 0).y;
        compare(top, rowTop - 30);
        verify(top >= 0 && top + 20 < rowTop);
        tryVerify(() => {
            const painted = grabImage(view);
            return painted.blue(10, top + 10) === 255 && painted.red(10, top + 10) === 0;
        }, 1000, "negative ypos must paint in the canvas area above the first row");
        mouseMove(view, 10, top + 10);
        tryVerify(() => backend.pointingButton() === "7", 1000,
                  "C++ must hit the same image in canvas coordinates");
    }

    function test_timedRedrawKeepsInputGeometryAndFocus() {
        win.requestActivate();
        tryCompare(win, "active", true);
        consoleFixture.request(backend, "TINPUTS");
        const field = findChild(inputBar, "consoleInputField");
        tryCompare(field, "visible", true);
        field.forceActiveFocus();
        tryCompare(field, "activeFocus", true);
        const height = view.cellHeight;
        for (let i = 0; i < 20; ++i) {
            consoleFixture.finishInput(backend);
            backend.clearAll();
            backend.print("RESET: " + i);
            backend.newline();
            consoleFixture.request(backend, "TINPUTS");
            compare(field.visible, true);
            compare(view.cellHeight, height);
            verify(field.activeFocus);
            tryCompare(view, "rowCount", 1);
            tryVerify(function() {
                const block = view.blockAt(0, 0);
                return block !== null && block.blockData.text === "RESET: " + i;
            });
        }
        // A subsequent input request must not steal focus from another control.
        host.forceActiveFocus();
        consoleFixture.finishInput(backend);
        consoleFixture.request(backend, "TINPUTS");
        wait(1);
        verify(!field.activeFocus);
    }

    function test_inputKindsFollowBackend() {
        const kinds = ["WAIT", "WAITANYKEY", "FORCEWAIT", "ANYKEY", "TWAIT", "INPUT", "INPUTS", "TINPUTS"];
        for (let i = 0; i < kinds.length; ++i) {
            consoleFixture.request(backend, kinds[i]);
            compare(view.anyKeyInput, i < 5);
            compare(view.stringInputKind, i >= 6);
            consoleFixture.finishInput(backend);
            compare(view.anyKeyInput, false);
            compare(view.stringInputKind, false);
        }
    }

    function test_inputEchoCountsOneDisplayRow_data() {
        return [
            {tag: "short-stage", height: 200, rows: 4, scale: 1},
            {tag: "full-stage", height: 200, rows: 9, scale: 1},
            {tag: "partial-top-scaled", height: 195, rows: 12, scale: 0.75}
        ];
    }

    function test_inputEchoCountsOneDisplayRow(data) {
        view.height = data.height;
        view.scale = data.scale;
        backend.stageMode = true;
        backend.stageInputRowReserved = true;
        printLines(data.rows - 2);
        backend.printImage("offset_atlas", 100, 100);
        backend.printButton("[7]", 7);
        backend.newline(); backend.flush();
        consoleFixture.request(backend, "INPUT");
        view.syncView();
        const lastRow = data.rows - 1;
        const before = view.blockAt(lastRow, 0).mapToItem(view, 0, 0);
        const imageBefore = view.stageImageAt(0).mapToItem(view, 0, 0);
        const imageSourceRow = view.stageImageAt(0).blockData.sourceRow;
        const onSubmit = function() { consoleFixture.finishInputCommitted(backend); };
        backend.inputSubmitted.connect(onSubmit);
        try {
            const field = findChild(inputBar, "consoleInputField");
            field.text = "123";
            inputBar.submit();
            tryCompare(backend, "lineCount", data.rows + 1);
            backend.flush(); view.syncView();
            compare(backend.lineCount, data.rows + 1, "echo counts as one real display line");
            compare(view.rowCount, backend.lineCount, "QML uses the same counted rows as C++");
            compare(backend.logicalLineCount, backend.lineCount, "no separate virtual input ledger");
            compare(backend.lineText(data.rows), "123");
            const buttonAfter = view.blockAt(lastRow, 0).mapToItem(view, 0, 0);
            compare(buttonAfter.x, before.x);
            compare(buttonAfter.y, before.y - view.cellHeight,
                    "one echo moves preceding rows by exactly one line, not two");
            compare(view.stageImageAt(0).blockData.sourceRow, imageSourceRow);
            const imageAfter = view.stageImageAt(0).mapToItem(view, 0, 0);
            compare(imageAfter.y, imageBefore.y - view.cellHeight,
                    "image and button use the same single-row movement");
            const echoBlock = view.blockAt(data.rows, 0);
            verify(echoBlock.inputEcho);
            const echo = findChild(echoBlock, "consoleInputEcho");
            verify(echo !== null && echo.visible);
            compare(echo.text, "123");
            compare(field.text, "");
            backend.clearLines(1); backend.flush(); view.syncView();
            compare(backend.lineCount, data.rows, "CLEARLINE removes the actual echo row");
            compare(view.blockAt(lastRow, 0).mapToItem(view, 0, 0), before);
        } finally {
            backend.inputSubmitted.disconnect(onSubmit);
        }
    }

    function test_skImageLayers() {
        const engine = consoleFixture.createImageLayerEngine(tc);
        verify(engine !== null);
        const previous = backend;
        backend = engine.console;
        view.backend = backend;
        try {
            backend.stageMode = true;
            backend.flush(); view.syncView();
            verify(!engine.hasError);
            compare(consoleFixture.intResult(engine, 1), 1);
            compare(consoleFixture.intResult(engine, 2), 0);
            compare(consoleFixture.intResult(engine, 3), 0);
            compare(consoleFixture.intResult(engine, 4), 0);
            compare(backend.imageLayers.length, 3);
            compare(backend.imageLayers[0].depth, 8);
            compare(backend.imageLayers[1].depth, -8);
            compare(backend.imageLayers[2].depth, -8);
            compare(backend.imageLayers[0].x, 0);
            compare(backend.imageLayers[0].opacity, 64);
            verify(backend.imageLayers[1].followScroll && backend.imageLayers[2].followScroll);
            const front = findChild(view, "stageImageLayer");
            const back = findChild(view, "stageBackImageLayer");
            verify(front.z > 0 && back.z < 0);
            const tinted = findChild(front, "skImageLayerSprite");
            verify(tinted !== null);
            tryCompare(tinted, "status", Image.Ready);
            fuzzyCompare(tinted.x, 45, 0.01);
            tryVerify(() => {
                const at = tinted.mapToItem(view, tinted.width / 2, tinted.height / 2);
                if (at.y < 0 || at.y >= view.stageCanvasHeight) return false;
                const pixels = grabImage(view);
                return pixels.red(Math.floor(at.x), Math.floor(at.y)) === 255;
            });
            const fixed = findChild(back, "skImageLayerSprite");
            verify(fixed !== null);
            const fixedY = fixed.y;
            const tintY = tinted.y;
            backend.setMaxLog(1);
            backend.print("Next line");
            backend.newline();
            backend.flush(); view.syncView();
            tryVerify(() => Math.abs(tinted.y - (tintY - view.lineHeight)) < 0.01);
            compare(fixed.y, fixedY);
            backend.submitAnyKey();
            tryVerify(() => backend.imageLayers.length === 0);
        } finally {
            view.backend = previous;
            backend = previous;
            engine.destroy();
            consoleFixture.loadResources();
        }
    }

    function test_forkQtArgb_data() {
        return [{tag: "transparent", alpha: 0}, {tag: "half", alpha: 128}, {tag: "opaque", alpha: 255}];
    }

    function test_forkQtArgb(data) {
        const engine = consoleFixture.createArgbEngine(data.alpha, tc);
        verify(engine !== null);
        const previous = backend;
        backend = engine.console;
        view.backend = backend;
        const backing = Qt.createQmlObject('import QtQuick; Rectangle { color: "blue"; z: -10 }', host);
        backing.width = host.width; backing.height = host.height;
        try {
            backend.flush(); view.syncView();
            tryVerify(function() { return view.blockAt(0, 0) !== null; });
            const block = view.blockAt(0, 0);
            fuzzyCompare(block.effectiveTextColor.a, data.alpha / 255, 0.001);
            const background = findChild(block, "spanBg");
            verify(background !== null);
            fuzzyCompare(background.color.a, data.alpha / 255, 0.001);
            compare(background.visible, data.alpha > 0);
            // Space glyphs leave a clean background pixel for SourceOver verification.
            wait(20);
            const at = block.mapToItem(view, block.width / 2, block.height / 2);
            const image = grabImage(view);
            fuzzyCompare(image.red(Math.floor(at.x), Math.floor(at.y)), data.alpha, 1);
            fuzzyCompare(image.blue(Math.floor(at.x), Math.floor(at.y)), 255 - data.alpha, 1);
        } finally {
            backend = previous;
            view.backend = previous;
            backing.destroy();
            engine.destroy();
        }
    }

    function test_engineEchoRemainsCountedThroughNextWait() {
        const engine = consoleFixture.createMouseInputSequence("INPUTS", "WAIT", tc);
        verify(engine !== null);
        const previous = backend;
        backend = engine.console;
        view.backend = backend;
        try {
            const first = backend.lineCount;
            const field = findChild(inputBar, "consoleInputField");
            field.text = "accepted";
            inputBar.submit();
            tryCompare(backend, "inputKind", "WAIT");
            backend.flush(); view.syncView();
            compare(backend.lineCount, first + 1);
            compare(view.rowCount, backend.lineCount);
            compare(backend.lineText(first), "accepted");
            compare(findChild(view.blockAt(first, 0), "consoleInputEcho").text, "accepted");
            compare(field.text, "");
            backend.clearLines(1); backend.flush(); view.syncView();
            compare(view.rowCount, first);
        } finally {
            backend = previous;
            view.backend = previous;
            engine.destroy();
        }
    }

    function test_train70FullPath_data() {
        return [{tag: "buttons", buttons: true}, {tag: "keyboard", buttons: false}];
    }

    // The CLI's numeric commands bypass ConsoleInput. Exercise the unchanged
    // five-round ERB through real pointer events and through the Return key.
    function test_train70FullPath(data) {
        const engine = consoleFixture.createExampleEngine(tc);
        verify(engine !== null);
        const previous = backend;
        const oldWidth = win.width;
        const oldHeight = win.height;
        backend = engine.console;
        view.backend = backend;
        win.width = 1100;
        win.height = 800;
        view.width = 1000;
        view.height = 700;
        backend.setGridColumns(100);
        backend.setGridRows(35);
        const field = findChild(inputBar, "consoleInputField");
        function enter(text) {
            field.forceActiveFocus();
            tryCompare(field, "activeFocus", true);
            for (const digit of text)
                keyClick(digit);
            compare(field.text, text, "TRAIN waits for Return, not the first digit");
            keyClick(Qt.Key_Return);
            tryCompare(field, "text", "");
        }
        function clickValue(value) {
            backend.flush();
            view.syncView();
            let blockData = null;
            for (const block of backend.screenBlocks().reverse()) {
                if (block.isButton && block.clickable && Number(block.btnValue) === value) {
                    blockData = block;
                    break;
                }
            }
            verify(blockData !== null, "current button " + value + " exists");
            // A padded PRINTC segment may flatten into several blocks.
            const blocks = backend.lineBlocks(blockData.lineIndex);
            const index = blocks.findIndex(function(block) {
                return block.isButton && block.segmentIndex === blockData.segmentIndex;
            });
            verify(index >= 0);
            view.showCurrent();
            tryVerify(function() {
                const candidate = view.blockAt(blockData.lineIndex, index);
                return candidate !== null && candidate.clickable;
            }, 2000, "button delegate is clickable: round=" + engine.variableStorage.getFlag(701)
                + " row=" + blockData.lineIndex + " block=" + index
                + " rows=" + view.rowCount + " data=" + JSON.stringify(blocks));
            const item = view.blockAt(blockData.lineIndex, index);
            const area = findChild(item, "blockButtonMouse");
            verify(area !== null);
            const round = engine.variableStorage.getFlag(701);
            mouseClick(area, area.width / 2, area.height / 2);
            tryVerify(function() { return engine.variableStorage.getFlag(701) !== round || !backend.waitingInput; });
        }
        try {
            win.requestActivate();
            tryCompare(win, "active", true);
            // The scene runs its HTML checks before entering the five-round
            // training flow; exercise the same public entry as the CLI.
            enter("28");
            if (!data.buttons) {
                const lines = backend.lineCount;
                for (const text of ["", "abc", "9223372036854775808"]) {
                    enter(text);
                    compare(field.text, "");
                    compare(backend.waitingInput, true);
                    compare(backend.lineCount, lines, "invalid input is not echoed");
                    compare(engine.variableStorage.getFlag(701), 1);
                    compare(engine.variableStorage.getFlag(704), 0);
                    compare(engine.variableStorage.getFlag(705), 0);
                    compare(engine.variableStorage.getFlag(707), 0);
                }
            }
            for (let round = 1; round <= 5; ++round) {
                compare(engine.variableStorage.getFlag(701), round);
                compare(backend.waitingInput, true);
                compare(backend.inputKind, "INPUT");
                const value = round === 1 || round === 4 ? 166 : 440;
                if (data.buttons)
                    clickValue(value);
                else
                    enter(String(value));
            }
            // QUIT queues game unload; the final document remains available.
            let completed = 0;
            let known = 0;
            for (let row = 0; row < backend.lineCount; ++row) {
                const line = backend.lineText(row);
                verify(!line.startsWith("[FAIL]"), line);
                if (line === "[TRAIN70] completed rounds=5 assertions=70 failures=0")
                    ++completed;
                if (line === "[KNOWN BUG] TRAIN70 input=166 native=440 backup=0 printed=愛撫 final=0")
                    ++known;
            }
            compare(completed, 1, "all five rounds and layout assertions completed");
            compare(known, 1, "native 166 reproduces the SOURCE restore bug through either UI path");
            compare(engine.hasError, false);
        } finally {
            backend = previous;
            view.backend = previous;
            win.width = oldWidth;
            win.height = oldHeight;
            engine.destroy();
        }
    }

    function test_textMapScene24KeepsGlyphsOnTheirColumns_data() {
        // WinForms TextRenderer (MS Gothic) under Wine, using the original ERB map.
        return [
            {tag: "18px", fontSize: 18, half: 9, rowWidth: 702},
            {tag: "19px", fontSize: 19, half: 10, rowWidth: 780}
        ];
    }

    function test_textMapScene24KeepsGlyphsOnTheirColumns(data) {
        const engine = consoleFixture.createTextMapEngine(tc);
        verify(engine !== null);
        const previous = backend;
        try {
            backend = engine.console;
            view.width = 820;
            view.height = 500;
            view.backend = backend;
            view.fontSize = data.fontSize;
            backend.setGridColumns(91);
            view.syncView();
            compare(backend.lineCount, 23);
            compare(backend.inputKind, "INPUT");

            // Every row contains 39 full-width cells in the reference. Some
            // rows substitute pairs of half-width blanks, pipes or digits.
            for (let row = 0; row < backend.lineCount; ++row) {
                const blocks = backend.lineBlocks(row);
                let cursor = 0;
                for (const block of blocks) {
                    fuzzyCompare(block.pxLeft, cursor, 0.01);
                    cursor += block.width;
                }
                fuzzyCompare(cursor, data.rowWidth, 0.01, "right edge of map row " + row);
            }

            let button = null;
            for (let i = 0; view.blockAt(3, i) !== null; ++i) {
                const block = view.blockAt(3, i);
                if (block.blockData.isButton && Number(block.blockData.btnValue) === 56) {
                    button = block;
                    break;
                }
            }
            verify(button !== null, "scene 24 prints location 56");
            compare(button.blockData.text, "56");
            fuzzyCompare(button.width, 2 * data.half, 0.01);
            const second = findChild(button, "tabGlyph1");
            if (second !== null) {
                fuzzyCompare(second.mapToItem(button, 0, 0).x, data.half, 0.01);
            } else {
                const run = findChild(button, "gridGlyph");
                verify(run !== null);
                const metrics = createTemporaryQmlObject('import QtQuick; FontMetrics {}', tc);
                metrics.font = run.font;
                fuzzyCompare(metrics.advanceWidth("5"), data.half, 0.01);
            }
        } finally {
            view.backend = previous;
            backend = previous;
            engine.destroy();
        }
    }

    function test_mapSpacesAndSymbolsAgreeWithWineTextRenderer() {
        view.fontName = "ＭＳ ゴシック";
        // The C# probe measured this as 117px, both as a run and per glyph.
        const tiles = "| \u00a0\u2002—▪█│■\u3000";
        const widths = [9, 9, 9, 9, 9, 9, 9, 18, 18, 18];
        backend.print(tiles);
        backend.printButton("END", 42);
        backend.newline();
        for (let i = 0; i < tiles.length; ++i) {
            backend.setColor(i % 2 ? "#008000" : "#800000");
            backend.print(tiles[i]);
        }
        backend.resetColor();
        backend.printButton("END", 42);
        backend.newline();
        view.syncView();

        fuzzyCompare(view.blockAt(0, 0).width, 117, 0.01);
        fuzzyCompare(view.blockAt(0, 1).x, 117, 0.01);
        let x = 0;
        for (let i = 0; i < tiles.length; ++i) {
            const tile = view.blockAt(1, i);
            compare(tile.blockData.text, tiles[i]);
            fuzzyCompare(tile.x, x, 0.01);
            fuzzyCompare(tile.width, widths[i], 0.01);
            const glyph = findChild(tile, "tabGlyph0") ?? findChild(tile, "gridGlyph");
            verify(glyph !== null);
            const metrics = createTemporaryQmlObject('import QtQuick; FontMetrics {}', tc);
            metrics.font = glyph.font;
            const inkEnd = glyph.mapToItem(tile, metrics.advanceWidth(tiles[i]), 0).x;
            fuzzyCompare(inkEnd, tile.width, 0.01, "painted advance at index " + i);
            x += widths[i];
        }
        fuzzyCompare(view.blockAt(1, tiles.length).x, 117, 0.01);
    }

    function test_printcScene29OnScaledStage() {
        const engine = consoleFixture.createExampleEngine(tc);
        verify(engine !== null);
        try {
            verify(engine.setConfigValue("PRINTCの文字数", "28"));
            verify(engine.setConfigValue("PRINTCを並べる数", "4"));
            engine.gui.windowWidth = 1100;
            const qml = "file://" + consoleQmlPath;
            const stageComponent = Qt.createComponent(qml.replace("Console.qml", "Stage.qml"));
            const renderComponent = Qt.createComponent(qml.replace("Console.qml", "EraRender.qml"));
            compare(stageComponent.status, Component.Ready, stageComponent.errorString());
            compare(renderComponent.status, Component.Ready, renderComponent.errorString());
            const stage = createTemporaryObject(stageComponent, host, {
                stageWidth: engine.gui.windowWidth, stageHeight: engine.gui.windowHeight
            });
            verify(stage !== null);
            const render = createTemporaryObject(renderComponent, stage, {engine: engine});
            verify(render !== null);
            const console = findChild(render, "consoleRoot");
            verify(console !== null);
            const output = engine.console;
            compare(console.gridColumns, 122);
            compare(console.cellWidth, 9);
            verify(stage.stageScale > 0 && stage.stageScale < 1);

            function sync() {
                output.flush();
                console.syncView();
            }
            function clickAt(row, x) {
                const line = console.lineItem(row);
                verify(line !== null, "display row " + row + " exists");
                const point = line.mapToItem(host, x, console.cellHeight / 2);
                verify(point.x >= 0 && point.x < host.width && point.y >= 0 && point.y < host.height);
                const lineCount = output.lineCount;
                mouseClick(host, point.x, point.y);
                tryVerify(function() { return output.lineCount !== lineCount || !output.waitingInput; });
                sync();
                console.showCurrent();
            }
            function findRow(text, exact = false) {
                for (let row = output.lineCount - 1; row >= 0; --row) {
                    const line = output.lineText(row);
                    if (exact ? line === text : line.includes(text))
                        return row;
                }
                return -1;
            }
            win.requestActivate();
            tryCompare(win, "active", true);
            const field = findChild(console, "consoleInputField");
            verify(field !== null);
            field.forceActiveFocus();
            tryCompare(field, "activeFocus", true);
            keyClick("2"); keyClick("9"); keyClick(Qt.Key_Return);
            tryCompare(field, "text", "");
            sync();
            compare(output.inputKind, "INPUT");
            clickAt(findRow("结束调教[999]"), 24 * 9);

            compare(output.inputKind, "INPUTS");
            // Clicking the actual nonbutton text must deliver blank input.
            clickAt(findRow(" ".repeat(25) + "abc", true), 26 * 9);
            compare(output.inputKind, "INPUT");

            const first = findRow("甲[300]");
            const second = findRow("戊[304]");
            verify(first >= 0);
            compare(second, first + 1);
            const firstLine = console.lineItem(first);
            const secondLine = console.lineItem(second);
            verify(firstLine !== null && secondLine !== null);
            compare(secondLine.y - firstLine.y, console.cellHeight);
            for (let row = first; row <= second; ++row) {
                const blocks = output.lineBlocks(row);
                let previousRight = 0;
                for (let col = 0; col < 4; ++col) {
                    const value = 300 + (row - first) * 4 + col;
                    const index = blocks.findIndex(block => Number(block.btnValue) === value);
                    verify(index >= 0, "missing button " + value);
                    const cell = console.blockAt(row, index);
                    verify(cell !== null && cell.clickable, "button " + value);
                    compare(cell.x, previousRight);
                    previousRight = cell.x + cell.width;
                    const point = cell.mapToItem(host, 4, cell.height / 2);
                    mouseMove(host, point.x, point.y);
                    compare(output.pointingButton(), String(value), "padding hit for " + value);
                }
            }
            const lastIndex = output.lineBlocks(second).findIndex(block => Number(block.btnValue) === 307);
            const last = console.blockAt(second, lastIndex);
            clickAt(second, last.x + last.width / 2);
            const done = findRow("[PRINTC74] completed");
            let failures = [];
            for (let row = 0; row < output.lineCount; ++row) {
                const line = output.lineText(row);
                if (line.includes("[FAIL]"))
                    failures.push(line);
            }
            verify(done >= 0, failures.join("\n"));
            compare(output.lineText(done), "[PRINTC74] completed failures=0", failures.join("\n"));
            compare(engine.hasError, false);
        } finally {
            engine.destroy();
        }
    }

    // Private MainWindow.cs:739-776 clears before EmueraConsole.cs:952-953
    // rejects an integer. Exercise the actual ConsoleInput Return key path.
    function test_invalidIntegerClearsBeforeValidation() {
        const field = findChild(inputBar, "consoleInputField");
        const submitted = Qt.createQmlObject('import QtTest 1.0; SignalSpy {}', tc);
        submitted.target = backend;
        submitted.signalName = "inputSubmitted";
        consoleFixture.request(backend, "INPUT");
        const originalLines = backend.lineCount;
        win.requestActivate();
        tryCompare(win, "active", true);
        try {
            for (const text of ["abc", "9223372036854775808", "   "]) {
                backend.setTextboxText(text);
                field.forceActiveFocus();
                tryCompare(field, "activeFocus", true);
                keyClick(Qt.Key_Return);
                compare(field.text, "", "C# clears before integer validation");
                compare(backend.textboxText(), "");
                compare(backend.waitingInput, true, "invalid text keeps the same wait");
                compare(submitted.count, 0, "invalid text does not resume script");
                compare(backend.lineCount, originalLines, "invalid text is not echoed");
            }
            backend.setTextboxText("42");
            keyClick(Qt.Key_Return);
            tryCompare(submitted, "count", 1, 5000, "valid retry still submits in the same wait");
            compare(submitted.signalArguments[0][0], 42);
            compare(field.text, "");
        } finally {
            submitted.destroy();
        }
    }

    // 模型行数与视图行数一致（小内容时委托全部存活）
    function test_modelRowsAndDelegates() {
        printLines(3);
        compare(view.rowCount, 3, "模型 3 行");
        for (let r = 0; r < 3; ++r)
            verify(view.lineItem(r) !== null, "第 " + r + " 行委托已创建");
        const b = view.blockAt(0, 0);
        verify(b !== null, "第 0 行有区块对象");
        verify(b.blockData.text === "L0", "区块数据来自模型");
    }

    // 位置/尺寸来自 C++（绝对列 x、动态尺寸），委托行高恒一格
    function test_blockGeometryFromCpp() {
        backend.clearAll();
        backend.print("hello");
        backend.newline();
        backend.flush(); view.syncView();

        const line = view.lineItem(0);
        verify(line !== null, "第 0 行委托");
        compare(line.height, view.cellHeight, "行高恒为一格（图片溢出绘制，不推挤后续行）");
        const b = view.blockAt(0, 0);
        verify(b !== null, "no block item");
        verify(b.blockData.col !== undefined && b.blockData.row !== undefined, "区块带网格坐标 col/row");
        compare(b.x, b.blockData.col * view.cellWidth);
        compare(b.y, 0, "无 ypos 的区块 y == 0（锚点行即所属委托）");
        fuzzyCompare(b.width, 5 * view.cellWidth, 0.01);
        compare(b.blockData.cols, Math.round(b.width / view.cellWidth));
    }

    function test_csLineAlignmentUsesPixelWidth_data() {
        // emuera.em/Emuera/UI/Game/ConsoleDisplayLine.cs 的 SetAlignment 使用
        // DrawableWidth。TEXTRENDERER 模式下它等于 320px 的窗口宽度。
        return [
            { tag: "left", align: "left", expectedX: 0 },
            { tag: "center", align: "center", expectedX: 151 },  // 320 / 2 - 18 / 2
            { tag: "right", align: "right", expectedX: 302 }    // 320 - 18
        ];
    }

    function test_csLineAlignmentUsesPixelWidth(data) {
        consoleFixture.printHtml(backend, "<p align='" + data.align + "'>"
            + "<img src='offset_atlas' width='18px' height='18px'></p>");
        view.syncView();

        compare(view.rowCount, 1);
        const block = view.blockAt(0, 0);
        verify(block !== null, "对齐行的图片委托已创建");
        tryCompare(findChild(block, "blockImage"), "status", Image.Ready);
        compare(block.mapToItem(view, 0, 0).x, data.expectedX,
                data.align + " 按 C# 的整行像素宽度定位图片");
    }

    function test_csInlineImagesAdvanceByPixelWidth() {
        // emuera.em/Emuera/UI/Game/ConsoleImagePart.cs 直接采用 width 的像素值，
        // ConsoleButtonString.CalcPointX 逐个累加 Width。两个相邻的图在 x=14px 接缝。
        backend.stageMode = true;
        consoleFixture.printHtml(backend, "<img src='offset_atlas' width='14px' height='18px'>"
            + "<img src='offset_atlas' width='18px' height='18px'>");
        view.syncView();

        compare(view.rowCount, 1);
        const first = view.stageImageAt(0);
        const second = view.stageImageAt(1);
        verify(first !== null && second !== null, "同一行的两张图片都进入舞台图片层");
        tryCompare(findChild(first, "blockImage"), "status", Image.Ready);
        tryCompare(findChild(second, "blockImage"), "status", Image.Ready);
        compare(first.mapToItem(view, first.width, 0).x, 14, "第一张图片的右边缘");
        compare(second.mapToItem(view, 0, 0).x, 14, "第二张图片应紧贴第一张的右边缘");
    }

    function test_htmlMapTilesUseImageBoundsForButtons() {
        const tile = "<button value='%1'><img src='offset_atlas' width='16px' height='16px'></button>";
        consoleFixture.printHtml(backend, "<nobr>" + tile.replace("%1", "1")
            + tile.replace("%1", "2") + "<br>" + tile.replace("%1", "3") + "</nobr>");
        consoleFixture.request(backend, "INPUT");
        view.syncView();

        compare(view.rowCount, 2);
        const first = view.blockAt(0, 0);
        const second = view.blockAt(0, 1);
        const next = view.blockAt(1, 0);
        verify(first !== null && second !== null && next !== null);
        compare(second.mapToItem(first, 0, 0).x, 16);
        compare(next.mapToItem(first, 0, 0).y, view.cellHeight);
        // ConsoleImagePart.Bottom = Top + image height. The gap between rows
        // stays outside the QML button even when the row itself is taller.
        const hitArea = findChild(first, "blockButtonMouse");
        verify(hitArea !== null);
        compare(hitArea.height, 16);
        const submitted = createTemporaryQmlObject('import QtTest; SignalSpy {}', tc);
        submitted.target = backend;
        submitted.signalName = "inputSubmitted";
        const gap = first.mapToItem(view, 8, 18);
        mouseClick(view, gap.x, gap.y);
        compare(submitted.count, 0, "the gap between map rows is not clickable");
        mouseClick(hitArea, 8, 8);
        tryCompare(submitted, "count", 1);
        compare(submitted.signalArguments[0][0], 1);
    }

    function test_htmlDivAdvanceKeepsFractionalPixelsAcrossColorSpans() {
        view.fontName = "DejaVu Sans";
        const div = "<div rect='13px,11px,100px,50px'>";
        const end = "<img src='offset_atlas' width='18px' height='18px' ypos='3px'></div>";
        consoleFixture.printHtml(backend, div + "iiiiiiii" + end);
        consoleFixture.printHtml(backend, div + "<font color='#ff0000'>i</font>".repeat(8) + end);
        view.syncView();

        const first = view.blockAt(0, 1);
        const second = view.blockAt(1, 8);
        verify(first !== null && second !== null);
        fuzzyCompare(first.x, 13 + 8 * view.cellWidth, 0.01);
        fuzzyCompare(second.x, first.x, 0.01);
        fuzzyCompare(second.blockData.clipWidth, first.blockData.clipWidth, 0.01);
        compare(first.y, 14);
        compare(second.y, 14);
    }

    function test_textAlignmentUsesLogicalColumns_data() {
        return [ { tag: "left", alignment: 0 }, { tag: "center", alignment: 1 }, { tag: "right", alignment: 2 } ];
    }

    function test_textAlignmentUsesLogicalColumns(data) {
        view.fontName = "DejaVu Sans";
        const text = "Wiあ";
        consoleFixture.setTextAlignment(backend, data.alignment);
        backend.print(text);
        backend.newline();
        consoleFixture.setTextAlignment(backend, 0);
        view.syncView();

        compare(view.rowCount, 1);
        const block = view.blockAt(0, 0);
        verify(block !== null && block.spanKind === ConsoleBackend.TextSpan);
        compare(findChild(block, "gridGlyph").text, text);
        const remaining = backend.gridColumns * view.cellWidth - 4 * view.cellWidth;
        const offset = data.alignment === 0 ? 0 : data.alignment === 1 ? remaining / 2 : remaining;
        compare(block.blockData.col, Math.round(offset / view.cellWidth));
        fuzzyCompare(block.mapToItem(view, 0, 0).x, offset, 0.01);
    }

    function test_defaultTabAdvancesTwoColumns() {
        view.fontName = "DejaVu Sans";
        backend.print("a\tb");
        backend.printButton("NEXT", 42);
        backend.newline();
        view.syncView();

        compare(view.rowCount, 1);
        const label = view.blockAt(0, 1);
        verify(label !== null && label.spanKind === ConsoleBackend.TextSpan);
        compare(findChild(label, "gridGlyph").text, "NEXT");
        const first = view.blockAt(0, 0);
        const bLeft = 3 * view.cellWidth;
        fuzzyCompare(first.blockData.textRuns[1].x, bLeft, 0.01);
        fuzzyCompare(label.mapToItem(view, 0, 0).x, bLeft + view.cellWidth, 0.01);
        compare(first.blockData.textRuns[1].text, "b");
    }

    function test_wrapUsesMeasuredPrefixWithTabs() {
        view.fontName = "DejaVu Sans";
        const text = "WWWiiii WWW\tAe\u0301";
        const prefixWidth = 15 * view.cellWidth;
        backend.setGridColumns(15);
        consoleFixture.printWrappedLine(backend, text + "W");
        view.syncView();

        compare(view.rowCount, 2);
        const first = view.blockAt(0, 0);
        fuzzyCompare(first.width, prefixWidth, 0.01);
        compare(first.blockData.textRuns[1].text, "Ae\u0301");
        compare(backend.lineText(0), text);
        compare(backend.lineText(1), "W");
    }

    function test_fixedColumnLayoutIgnoresProportionalFontWidths() {
        view.fontSize = 19;
        view.fontName = "DejaVu Sans";
        const count = 12;
        for (let n = 0; n < count; ++n) {
            backend.setColor(n % 2 ? "#ff0000" : "#00ffff");
            backend.print("i");
        }
        backend.printButton("WW", 42);
        backend.newline();
        view.syncView();
        const button = view.blockAt(0, count);
        fuzzyCompare(button.x, count * view.cellWidth, 0.01);
        fuzzyCompare(button.width, 2 * view.cellWidth, 0.01);
        compare(findChild(button, "gridGlyph").scale, 1);
    }

    function test_fixedColumnPrintCellsAlignAndKeepScriptText() {
        view.fontName = "DejaVu Sans";
        verify(consoleFixture.printWithEngine(backend, ["PRINTLC ii", "PRINTLC WW", "PRINTL",
                                                       "PRINTC ii", "PRINTC WW", "PRINTL"]));
        view.syncView();
        const cell = 6 * view.cellWidth;
        for (let row = 0; row < 2; ++row) {
            for (let column = 0; column < 2; ++column) {
                const block = view.blockAt(row, column);
                const label = column === 0 ? "ii" : "WW";
                const glyph = findChild(block, "tabGlyph0");
                compare(glyph.text, label);
                fuzzyCompare(block.x, column * cell, 0.01);
                fuzzyCompare(block.width, cell, 0.01);
                const expected = row === 0 ? 0 : 4 * view.cellWidth;
                fuzzyCompare(glyph.mapToItem(block, 0, 0).x, expected, 0.01);
            }
        }
        compare(backend.lineText(0), "ii    WW    ");
        compare(backend.lineText(1), "    ii    WW");
    }

    function test_fixedColumnHtmlCellsShareThePrintRow() {
        view.fontName = "DejaVu Sans";
        verify(consoleFixture.printWithEngine(backend, ["PRINT P",
            "HTML_PRINTC \"&lt;<b>X</b>\"",
            "HTML_PRINTLC \"<button value='7'>Y</button>\", 33",
            "PRINT T"]));
        compare(backend.lineCount, 0);
        verify(consoleFixture.printWithEngine(backend, ["PRINTL"]));
        view.syncView();
        compare(backend.lineCount, 1);
        compare(backend.lineText(0), "P<XYT");
        const unit = view.cellWidth;
        const first = view.blockAt(0, 1);
        const bold = view.blockAt(0, 2);
        const button = view.blockAt(0, 3);
        const tail = view.blockAt(0, 4);
        fuzzyCompare(first.blockData.pxLeft, 5 * unit, 0.01);
        fuzzyCompare(bold.blockData.pxLeft, 6 * unit, 0.01);
        verify(bold.blockData.bold);
        fuzzyCompare(button.blockData.pxLeft, 7 * unit, 0.01);
        compare(button.blockData.btnValue, 7);
        fuzzyCompare(tail.blockData.pxLeft, 7 * unit + 33, 0.01);
    }

    function test_drawLineFillsByLogicalColumnsWithoutWrapping() {
        view.fontName = "DejaVu Sans";
        backend.setGridColumns(8);
        verify(consoleFixture.printWithEngine(backend, ["CUSTOMDRAWLINE iW"]));
        view.syncView();
        compare(view.rowCount, 1);
        const block = view.blockAt(0, 0);
        compare(block.blockData.text, "iWiWiWiW");
        fuzzyCompare(block.width, backend.gridColumns * view.cellWidth, 0.01);
    }

    function test_gridGlyphBounds() {
        view.fontSize = 19;
        view.fontName = "DejaVu Sans";
        backend.clearAll();
        backend.print("WWiii■■□　");
        backend.printButton("[HOLD]", 8);
        backend.newline(); backend.flush(); view.syncView();
        // 格宽 = C# 的排版单位（字号/2），不是「舞台宽 ÷ 列数」——除不尽的零头
        // 留在舞台右侧，摊进格子会让 x 随列号漂移（见 Console.qml 的 cellWidth）。
        compare(view.cellWidth, Math.floor(view.fontSize / 2));
        const block = view.blockAt(0, 0);
        const row = findChild(block, "textCells");
        const glyph = findChild(row, "gridGlyph");
        verify(glyph !== null);
        const start = glyph.mapToItem(glyph.parent, 0, 0);
        const end = glyph.mapToItem(glyph.parent, 1, 1);
        const scaleX = end.x - start.x;
        const scaleY = end.y - start.y;
        verify(Math.abs(scaleX - scaleY) < 0.001, "text keeps its aspect ratio");
        verify(scaleX > 0 && scaleX <= 1.001);
        compare(scaleX, 1, "glyph size does not depend on the column projection");
        compare(glyph.text, "WWiii■■□　");
        fuzzyCompare(row.width, block.blockData.cols * view.cellWidth, 0.01);
        compare(row.width, block.width);
        const next = view.blockAt(0, 1);
        verify(next !== null, "同一行还有第二个区块（按钮）");
        fuzzyCompare(next.x, block.x + block.width, 0.01);
    }

    function test_textKeepsSizeWhenInkFits() {
        view.fontName = "DejaVu Serif";
        view.fontSize = 18;
        view.lineHeight = 19;
        backend.clearAll();
        backend.print("I");
        backend.newline(); backend.flush(); view.syncView();

        const glyph = findChild(view.blockAt(0, 0), "gridGlyph");
        verify(glyph !== null);
        const ink = glyph.ink;
        verify(ink.height > 0 && ink.height <= view.cellHeight);
        const origin = glyph.mapToItem(glyph.parent, 0, 0);
        const end = glyph.mapToItem(glyph.parent, 1, 1);
        compare(end.x - origin.x, 1, "text fits without horizontal scaling");
        compare(end.y - origin.y, 1, "font line spacing alone must not shrink the ink");
    }

    // 契约（2026-10-25 二次修正）：舞台是 C++ 的事实，窗口只决定呈现缩放。
    //   * 舞台尺寸 = 配置 ウィンドウ幅/高さ（C++ 推导网格/maxLineUnits/GETCLIENTSIZE）；
    //   * Console 读取 backend 的网格，再摊到舞台逻辑像素上得到 cell；
    //   * **同一个舞台在任意窗口尺寸下 grid / cell / 字号逐字相同**
    //     （窗口尺寸不是网格的输入 —— 这正是本测试钉住的回归点）；
    //   * 内容不越出舞台（舞台固定 ⇒ 与窗口无关）。
    // 旧契约（上一版）把窗口像素当网格输入，四尺寸的 grid 各不相同 —— 那正是
    // 用户指出的错误：同一游戏在不同设备上脚本看到不同画布。
    function test_stageGridInvariantAcrossWindowSizes() {
        // 舞台 = 两个真实游戏的配置；窗口 = 验收要求的四例（含 Android 小窗和大屏）
        const stages = [
            { w: 760,  h: 640, f: 18, lh: 19 },   // eraTetris 配置
            { w: 1400, h: 750, f: 16, lh: 16 },   // eraTW 配置（行高 == 字号）
        ];
        const windows = [[475, 400], [760, 640], [1400, 750], [1901, 1033]];
        for (const st of stages) {
            view.stageWidth = st.w;
            view.stageHeight = st.h;
            view.fontSize = st.f;
            view.lineHeight = st.lh;
            // C++（EraEngine::syncConsoleGrid）从舞台推导的那份网格
            backend.setGridColumns(Math.floor(st.w / Math.max(1, st.f / 2)));
            backend.setGridRows(Math.floor(st.h / Math.max(1, st.lh)));
            wait(1);
            const cols = view.gridColumns;
            const rows = view.gridRows;
            const cw = view.cellWidth;
            const ch = view.cellHeight;
            const fs = view.renderFontSize;
            const stageTag = "stage " + st.w + "x" + st.h + " font " + st.f + " lh " + st.lh;
            compare(cols, backend.gridColumns, "QML 网格取自 C++ @ " + stageTag);
            compare(rows, backend.gridRows, "QML 网格取自 C++ @ " + stageTag);
            verify(Math.abs(fs - st.f) < 1e-6,
                   "字号被缩小 " + fs + " != " + st.f + " @ " + stageTag);
            // 格 = C# 的排版单位：宽 = 字号/2、高 = 配置行高（整数，不摊余量）。
            compare(cw, Math.floor(st.f / 2), "格宽 = 字号/2 @ " + stageTag);
            compare(ch, st.lh, "格高 = 配置行高 @ " + stageTag);
            for (const win of windows) {
                view.width = win[0];
                view.height = win[1];
                wait(1);
                const tag = stageTag + " in window " + win[0] + "x" + win[1];
                compare(view.gridColumns, cols, "列随窗口变了 @ " + tag);
                compare(view.gridRows, rows, "行随窗口变了 @ " + tag);
                verify(Math.abs(view.cellWidth - cw) < 1e-9, "格宽随窗口变了 @ " + tag);
                verify(Math.abs(view.cellHeight - ch) < 1e-9, "格高随窗口变了 @ " + tag);
                verify(Math.abs(view.renderFontSize - fs) < 1e-9, "字号随窗口变了 @ " + tag);
                verify(cols * cw <= st.w + 1e-6, "内容右缘越过舞台 @ " + tag);
                verify(rows * ch <= st.h + 1e-6, "内容下缘越过舞台 @ " + tag);
                // 正文行不再「摊满」舞台：C# 的 pointY = row × LineHeight 是整数
                // 倍，摊满舞台会给每个坐标叠上随行号增长的漂移（拠点地图整张
                // 图高 2.7%）。允许的余量就是网格除不尽的那不到一行/一列的零头。
                verify(st.h - view.stageRows * ch < st.lh, "正文行余量不足一行 @ " + tag);
            }
        }
    }

    // 契约：舞台正文**贴画布底**（C# OnPaint：`pointY = MainPicBox.Height -
    // LineHeight`，从这一行往上退）。画布 = 舞台高 - 一行（最底一行是输入框）。
    //   * 内容不足一屏：整块落到画布底部，空行留在**顶部**；
    //   * 满屏：首行落在 画布高 - 行数×行高（本配置 838 - 59×14 = 12px）。
    // 变异：回到「贴顶排」（y = row×行高）→ 本用例红。
    function test_stageContentSitsAtCanvasBottom() {
        backend.stageInputRowReserved = true;
        backend.stageMode = true;
        view.stageWidth = 320;
        view.stageHeight = 200;
        backend.setGridColumns(Math.floor(320 / Math.max(1, view.fontSize / 2)));
        backend.setGridRows(Math.floor(200 / Math.max(1, view.lineHeight)));
        // 画布行数 = (舞台高 - 1) / 行高（C#：画布 = 舞台高 - 一行，首行可只露一半）
        backend.stageCanvasRows = Math.floor((200 - 1) / Math.max(1, view.lineHeight));
        wait(1);
        const canvas = view.stageCanvasHeight;
        compare(canvas, 200 - view.lineHeight,
                "画布高 = 舞台高 - 一行（C# MainPicBox.Height）");
        backend.clearAll();
        for (let i = 0; i < 3; ++i) {
            backend.print("L" + i);
            backend.newline();
        }
        backend.flush(); view.syncView();
        tryCompare(view, "showingStage", true);
        compare(view.stageShownRows, 3);
        compare(view.stageTopInset, canvas - 3 * view.cellHeight,
                "整块正文贴画布底");
        const first = view.lineItem(0);
        const last = view.lineItem(2);
        verify(first !== null && last !== null);
        compare(first.mapToItem(view, 0, 0).y, view.stageTopInset, "首行落在顶部留白之下");
        compare(last.mapToItem(view, 0, 0).y + view.cellHeight, canvas,
                "末行底边 = 画布底（pointY + LineHeight）");
    }

    // 契约（2026-10-25 二次修正）：呈现层 = 舞台的一个等比缩放（contain）。
    //   * scale = min(窗口宽/舞台宽, 窗口高/舞台高)，窗口可小于或远大于舞台；
    //   * 舞台完整可见（缩放后包围盒不超出窗口，至少一边贴边 = 无内容裁剪）；
    //   * 居中：缩放后包围盒中心 == 窗口中心；letterbox = 多出来的那一边的一半。
    // 变异：把 scale 改成非等比（例如两个方向各取各的）→ 本用例红。
    function test_stageScaleContainsStage() {
        const comp = Qt.createComponent("file://" + consoleQmlPath.replace("Console.qml", "Stage.qml"));
        verify(comp.status === Component.Ready, comp.errorString ? comp.errorString() : "Stage.qml");
        const host = Qt.createQmlObject('import QtQuick; Item { width: 0; height: 0 }', tc);
        const stage = comp.createObject(host, { "stageWidth": 760, "stageHeight": 640 });
        verify(stage !== null, "Stage.qml 创建失败");
        compare(stage.width, 760, "舞台逻辑宽 = C++ 配置值");
        compare(stage.height, 640, "舞台逻辑高 = C++ 配置值");

        const windows = [[475, 400], [760, 640], [1400, 750], [1901, 1033]];
        for (const win of windows) {
            host.width = win[0];
            host.height = win[1];
            wait(1);
            const expect = Math.min(win[0] / 760, win[1] / 640);
            const tag = "stage 760x640 in " + win[0] + "x" + win[1];
            verify(Math.abs(stage.stageScale - expect) < 1e-9,
                   "scale " + stage.stageScale + " != " + expect + " @ " + tag);
            // 等比：两个方向同一个系数（非等比缩放会在这里红）
            verify(Math.abs(stage.scale - expect) < 1e-9, "Item.scale != contain scale @ " + tag);
            verify(Math.abs(760 * stage.stageScale - stage.width * stage.scale) < 1e-6);
            // 完整可见（contain 永不裁内容）
            verify(760 * stage.stageScale <= win[0] + 1e-6, "舞台宽越界 @ " + tag);
            verify(640 * stage.stageScale <= win[1] + 1e-6, "舞台高越界 @ " + tag);
            // 居中：缩放后包围盒中心 == 窗口中心
            const boxCx = stage.x + stage.width / 2;
            const boxCy = stage.y + stage.height / 2;
            verify(Math.abs(boxCx - win[0] / 2) < 1e-6, "水平未居中 @ " + tag);
            verify(Math.abs(boxCy - win[1] / 2) < 1e-6, "垂直未居中 @ " + tag);
            // 黑边：至少一边为 0（贴边），另一边 = 差值的一半
            verify(Math.abs(stage.letterboxX) < 1e-6 || Math.abs(stage.letterboxY) < 1e-6,
                   "contain 应至少贴住一边 @ " + tag);
            verify(Math.abs(stage.letterboxX - (win[0] - 760 * stage.stageScale) / 2) < 1e-6,
                   "左右黑边 @ " + tag);
            verify(Math.abs(stage.letterboxY - (win[1] - 640 * stage.stageScale) / 2) < 1e-6,
                   "上下黑边 @ " + tag);
        }
        // 小窗 vs 大窗：缩放确实跨过 1（舞台可以缩小显示、也可以放大显示）
        host.width = 475; host.height = 400; wait(1);
        verify(stage.stageScale < 1, "小窗应缩小舞台");
        host.width = 1901; host.height = 1033; wait(1);
        verify(stage.stageScale > 1, "大窗应放大舞台（不设上限）");
        stage.destroy();
        host.destroy();
    }

    // 契约（2026-10-25 二次修正）：缩放后的舞台仍按「舞台本地坐标」收事件。
    // 舞台缩小显示（Android）时如果命中/坐标没走逆变换，按钮会点不中或点偏。
    // 这里用**窗口坐标**发一次点击（与舞台本地坐标相差 scale 倍），验证
    // Qt 文档（Item::scale）承诺的逆变换：MouseArea 收到的仍是舞台本地坐标。
    function test_stageScaledClickMapsToStageCoordinates() {
        const comp = Qt.createComponent("file://" + consoleQmlPath.replace("Console.qml", "Stage.qml"));
        verify(comp.status === Component.Ready);
        const stage = comp.createObject(host, { "stageWidth": 760, "stageHeight": 640 });
        verify(stage !== null, "Stage.qml 创建失败");
        const area = Qt.createQmlObject(
            'import QtQuick; MouseArea { objectName: "probeArea"; x: 100; y: 200; width: 200; height: 60;'
            + ' property real hitX: -1; property real hitY: -1;'
            + ' onClicked: function(m) { hitX = m.x; hitY = m.y; } }', stage);
        wait(1);
        const s = stage.stageScale;
        verify(s > 0 && s < 1, "夹具应缩小显示（scale=" + s + "）");
        // 目标：舞台本地 (150, 230) -> MouseArea 本地 (50, 30)。
        // 缩放原点是舞台中心（transformOrigin: Item.Center），所以舞台本地
        // 坐标到窗口坐标的映射 = 中心 + (本地 - 中心) × scale。
        const wx = stage.x + stage.width / 2 + (150 - stage.width / 2) * s;
        const wy = stage.y + stage.height / 2 + (230 - stage.height / 2) * s;
        mouseClick(host, wx, wy);      // host 未缩放：host 局部坐标 == 窗口坐标
        wait(1);
        verify(Math.abs(area.hitX - 50) <= 1, "命中坐标 x=" + area.hitX + "（应为 50）");
        verify(Math.abs(area.hitY - 30) <= 1, "命中坐标 y=" + area.hitY + "（应为 30）");
        stage.destroy();
    }

    function test_tabStopsShareGeometryWithButtons() {
        backend.setTabWidth(8);
        backend.print("月A");
        backend.print("\t");
        backend.printButton("B\tC", 42);
        backend.newline(); backend.flush(); view.syncView();
        const gap = view.blockAt(0, 1);
        const button = view.blockAt(0, 2);
        const firstStop = 8 * view.cellWidth;
        fuzzyCompare(gap.width, firstStop - 3 * view.cellWidth, 0.01);
        fuzzyCompare(button.x, firstStop, 0.01);
        const runs = button.blockData.textRuns;
        compare(runs[0].text, "B");
        compare(runs[1].text, "C");
        const glyphC = findChild(button, "tabGlyph1");
        verify(glyphC !== null);
        fuzzyCompare(glyphC.mapToItem(view, 0, 0).x, 2 * firstStop, 0.01);
        fuzzyCompare(button.width, firstStop + view.cellWidth, 0.01);
        mouseMove(button, button.width - 1, button.height / 2);
        wait(1);
        compare(backend.pointingButton(), "42");
    }

    function test_tabWidthSettingsUpdateConsole() {
        const gui = consoleFixture.createGui(backend, tc);
        const settingsComponent = Qt.createComponent("file://" + consoleQmlPath.replace("Console.qml", "SettingsDialog.qml"));
        compare(settingsComponent.status, Component.Ready, settingsComponent.errorString());
        const settings = createTemporaryObject(settingsComponent, host, {"gui": gui});
        verify(settings !== null);
        const spin = findChild(settings, "tabWidthSpinBox");
        verify(spin !== null);
        compare(spin.value, 0);
        verify(spin.editable);
        backend.print("月A"); backend.setColor("red"); backend.print("\t");
        backend.printButton("B\tC", 42); backend.newline(); backend.flush(); view.syncView();
        settings.open();
        tryCompare(settings, "opened", true);
        spin.forceActiveFocus();
        tryCompare(spin, "activeFocus", true);
        for (let i = 0; i < 4; ++i)
            keyClick(Qt.Key_Up);
        compare(gui.tabWidth, 4);
        const firstStop = 4 * view.cellWidth;
        tryVerify(() => view.blockAt(0, 2)?.blockData.textRuns[1].x === firstStop);
        const gap = view.blockAt(0, 1);
        fuzzyCompare(gap.width, firstStop - 3 * view.cellWidth, 0.01);
        const button = view.blockAt(0, 2);
        fuzzyCompare(button.width, firstStop + view.cellWidth, 0.01);
        fuzzyCompare(findChild(button, "tabGlyph1").mapToItem(view, 0, 0).x, 2 * firstStop, 0.01);
        const defaultWidth = 4 * view.cellWidth;
        gui.resetToDefaults();
        compare(gui.tabWidth, 0);
        compare(spin.value, 0);
        tryVerify(() => Math.abs(view.blockAt(0, 2)?.width - defaultWidth) < 0.01);
        settings.close(); settings.destroy(); gui.destroy();
    }

    function test_mixedCharactersAdvanceByLayoutWidth() {
        backend.setGridColumns(22);
        const text = "A·—♥▪█■あＡｶ😀e\u0301";
        backend.print(text);
        backend.printButton("X", 42);
        backend.newline(); backend.flush(); view.syncView();

        const block = view.blockAt(0, 0);
        fuzzyCompare(block.width, block.blockData.cols * view.cellWidth, 0.01);
        compare(block.blockData.cols, Math.round(block.width / view.cellWidth));
        const glyph = findChild(block, "gridGlyph");
        verify(glyph !== null);
        compare(glyph.text, text, "mixed text is shaped and drawn as one span");
        const button = view.blockAt(0, 1);
        fuzzyCompare(button.x, block.x + block.width, 0.01);
        compare(button.blockData.col, block.blockData.cols);
        fuzzyCompare(button.width, view.cellWidth, 0.01);
        mouseMove(button, button.width / 2, button.height / 2);
        tryVerify(() => backend.pointingButton() === "42");
    }

    // 按钮 span 按「网格文字」渲染（不用原生 Button —— 对不齐）。
    function test_buttonSpanIsGridText() {
        backend.clearAll();
        backend.printButton("[HOLD]", 8);
        backend.newline(); backend.flush(); view.syncView();

        const block = view.blockAt(0, 0);
        verify(block !== null && block.blockData.isButton === true, "按钮区块");
        const row = findChild(block, "textCells");
        verify(row !== null && row.visible, "按钮 span 用网格文字容器渲染");
        compare(findChild(row, "gridGlyph").text, block.blockData.text);
        fuzzyCompare(block.width, block.blockData.cols * view.cellWidth, 0.01);
        compare(block.height, view.cellHeight);
    }

    function test_singleLineClipsAtViewportEdge() {
        view.width = 80;
        view.fontSize = 20;
        view.foreColor = "white";
        backend.setGridColumns(8);
        const background = createTemporaryQmlObject(
            'import QtQuick; Rectangle { anchors.fill: parent; color: "black"; z: -1 }', host);
        verify(background !== null);
        consoleFixture.printSingleLine(backend, "1234567890123456");
        backend.flush(); view.syncView();
        tryVerify(() => view.blockAt(0, 0) !== null);
        compare(backend.lineCount, 1);
        const block = view.blockAt(0, 0);
        compare(block.blockData.text, "1234567890123456");
        verify(block.width > view.width);
        const image = grabImage(host);
        const origin = block.mapToItem(host, 0, 0);
        let painted = false;
        for (let y = Math.round(origin.y); y < Math.round(origin.y + block.height); ++y) {
            for (let x = 0; x < 80; ++x)
                painted = painted || image.red(x, y) > 0;
            for (let x = 80; x < 160; ++x)
                compare(image.red(x, y), 0, "no glyph is painted beyond the viewport");
        }
        verify(painted);
    }

    function test_edgeTextRespectsViewport() {
        view.width = 80;
        view.height = 90;
        view.fontSize = 20;
        view.lineHeight = 19;
        backend.setGridColumns(8);
        backend.stageMode = true;
        const background = createTemporaryQmlObject(
            'import QtQuick; Rectangle { anchors.fill: parent; color: "black"; z: -1 }', host);
        verify(background !== null);
        backend.setFontName("DejaVu Serif");
        backend.setColor("white");
        backend.setFontStyle(true, true, false, false);
        try {
            for (const indent of ["", "", "  ", "     "]) {
                if (indent) backend.print(indent);
                backend.print("jWf");
                backend.newline();
            }
            backend.flush(); view.syncView();
        } finally {
            backend.setFontName("");
            backend.resetColor();
            backend.setFontStyle(false, false, false, false);
        }
        const first = view.blockAt(0, 0);
        const left = view.blockAt(1, 0);
        const middle = view.blockAt(2, 1);
        const right = view.blockAt(3, 1);
        verify(first !== null && left !== null && middle !== null && right !== null);
        verify(first.mapToItem(view, 0, 0).y < 0);
        verify(!findChild(first, "textCells").visible, "a partially visible row must not paint half a label");
        const screenshot = grabImage(view);
        const leftTop = Math.round(left.mapToItem(view, 0, 0).y);
        for (let y = 0; y < leftTop; ++y)
            for (let x = 0; x < first.width; ++x)
                compare(screenshot.red(x, y), 0, "no text pixels in the clipped row");
        for (const block of [left, middle, right]) {
            const glyph = findChild(block, "gridGlyph");
            verify(glyph !== null && glyph.visible);
            compare(glyph.scale, 1, "italic overhang must not shrink glyphs");
            const top = Math.round(block.mapToItem(view, 0, 0).y);
            let painted = false;
            for (let y = top; y < top + view.cellHeight; ++y)
                for (let x = Math.ceil(block.x); x < Math.min(view.width, block.x + block.width); ++x)
                    painted = painted || screenshot.red(x, y) > 0;
            verify(painted, "the visible run still paints");
        }
    }

    function test_automaticRefreshKeepsTextAndPixelsIndependent() {
        const sprite = "pointer_blue";
        backend.stageMode = true;
        compare(backend.frameMs, 16, "default publication interval");
        const changed = createTemporaryQmlObject('import QtTest; SignalSpy {}', tc);
        changed.target = backend;
        changed.signalName = "spriteImagesChanged";
        const layoutChanged = createTemporaryQmlObject('import QtTest; SignalSpy {}', tc);
        layoutChanged.target = backend;
        layoutChanged.signalName = "stageImageBlocksChanged";
        try {
            consoleFixture.makePointerImage();
            backend.printImage(sprite, 200, 100);
            backend.newline();
            backend.print("first");
            // No flush or input request: both changes are published by the frame timer.
            tryCompare(view, "rowCount", 2);
            tryVerify(function() { return view.stageImageAt(0) && view.blockAt(1, 0); });
            const textBlock = view.blockAt(1, 0);
            const spriteBlock = view.stageImageAt(0);
            const image = findChild(spriteBlock, "blockImage");
            tryCompare(image, "status", Image.Ready);
            changed.clear();
            layoutChanged.clear();
            backend.resetPerfCounters();
            verify(consoleFixture.fillPointerImageSource("red"));
            verify(consoleFixture.fillPointerImageSource("lime"));
            changed.wait();
            const pixel = spriteBlock.mapToItem(view, 1, 1);
            tryVerify(function() {
                return grabImage(view).green(Math.floor(pixel.x), Math.floor(pixel.y)) === 255;
            });
            compare(changed.count, 1, "same-frame pixel writes are coalesced");
            compare(layoutChanged.count, 0);
            verify(backend.perfReport().endsWith("documentRowBuilds=0"));
            compare(view.blockAt(1, 0), textBlock);
            compare(view.stageImageAt(0), spriteBlock);

            backend.print(" second");
            tryVerify(function() {
                const first = view.blockAt(1, 0);
                const second = view.blockAt(1, 1);
                return first && (first.blockData.text === "first second"
                    || (second && first.blockData.text + second.blockData.text === "first second"));
            });
            compare(view.stageImageAt(0), spriteBlock);
            compare(changed.count, 1, "text-only publication does not reload sprite pixels");
            compare(layoutChanged.count, 0);

            consoleFixture.redraw(backend, 0);
            verify(consoleFixture.fillPointerImageSource("red"));
            wait(backend.frameMs * 3);
            compare(changed.count, 1, "REDRAW 0 defers automatic sprite updates");
            consoleFixture.redraw(backend, 1);
            changed.wait(2);
            compare(changed.count, 2, "resuming redraw publishes pending pixels");
        } finally {
            backend.clearAll();
            consoleFixture.disposePointerImageSource(true);
        }
    }

    function test_spanStyleOverridesAndDefaults() {
        backend.clearAll();
        backend.print("A"); backend.newline(); backend.flush(); view.syncView();
        const block = view.blockAt(0, 0);
        const original = block.blockData;
        block.blockData = Object.assign({}, original, {
            fontName: "DejaVu Serif", color: "#123456", buttonColor: "#abcdef",
            bold: true, italic: true, underline: true, strike: true
        });
        const glyph = findChild(block, "gridGlyph");
        verify(glyph !== null);
        compare(glyph.font.family, "DejaVu Serif");
        compare(glyph.color, "#123456");
        compare(block.effectiveFocusColor, "#abcdef");
        verify(glyph.font.bold && glyph.font.italic && glyph.font.underline && glyph.font.strikeout);
        compare(block.height, view.cellHeight);
        block.fontName = "DejaVu Sans";
        block.blockData = original;
        compare(glyph.font.family, "DejaVu Sans");
        verify(!glyph.font.bold && !glyph.font.italic);
    }

    // 图片区块：image://emuera/<资源名>（QQuickImageProvider），非 ASCII 资源名
    // 必须 encodeURIComponent；真实资源能解码并画出像素。
    function test_imageLayer() {
        backend.clearAll();
        backend.print("A");
        backend.printImage("off_base", 40, 40);
        backend.newline();
        backend.flush(); view.syncView();

        compare(view.rowCount, 2);
        compare(view.blockAt(0, 0).blockData.text, "A");
        const block = view.blockAt(1, 0);
        verify(block !== null, "图片另起一行");
        compare(block.x, 0);
        compare(block.blockData.text, "off_base");
        const image = findChild(block, "blockImage");
        verify(image !== null, "图片区块里有 Image 元素");
        compare(image.source, "image://emuera/off_base");
        // C# ConsoleImagePart.DrawTo 是 `Graphics.DrawImage(bmp, destRect, …)`：
        // 目标矩形由引擎算好（只写一边时另一边按固有纵横比补），绘制时**拉伸填满**
        // 这个矩形 —— 不是「按比例塞进去」。用 PreserveAspectFit 会让
        // `<img width='300px' height='400px'>` 的 3:2 图片只占 300×200。
        compare(image.fillMode, Image.Stretch);
        verify(image.asynchronous, "异步加载（QImage provider 支持）");

        // 非 ASCII（eraTW 的立絵资源名就是日文）：编码一次，provider 侧还原
        backend.clearAll();
        backend.printImage("立絵_服_通常_55", 40, 40);
        backend.newline(); backend.flush(); view.syncView();
        const image2 = findChild(view.blockAt(0, 0), "blockImage");
        verify(image2 !== null);
        // QUrl 会自己规范化百分号编码，所以比较「前缀 + 解码后的名字」。
        const src2 = ("" + image2.source);
        verify(src2.indexOf("image://emuera/") === 0, "provider scheme 前缀");
        compare(decodeURIComponent(src2.substring("image://emuera/".length)),
                "立絵_服_通常_55");

        // 「真的能渲染」：example/resources/offset_atlas.png 是 8×8 的真实文件
        backend.clearAll();
        backend.printImage("offset_atlas", 100, 100);
        backend.newline(); backend.flush(); view.syncView();
        const real = findChild(view.blockAt(0, 0), "blockImage");
        verify(real !== null);
        tryCompare(real, "status", Image.Ready);
        verify(real.paintedWidth > 0 && real.paintedHeight > 0,
               "真实图片被解码并绘制（paintedWidth/Height > 0）");
    }

    function test_missingImageSkipsProvider() {
        failOnWarning(/Failed to get image from provider.*off_missing/);
        consoleFixture.printHtml(backend, "<img src='off_missing' width='40px' height='24px'>");
        backend.newline(); backend.flush(); view.syncView();
        const missing = findChild(view.blockAt(0, 0), "blockImage");
        compare(String(missing.source), "");
        compare(missing.status, Image.Null);

        backend.clearAll();
        backend.printImage("off_missing", 100, 100);
        backend.newline(); backend.flush(); view.syncView();
        compare(String(findChild(view.blockAt(0, 0), "blockImage").source), "");

        backend.clearAll();
        consoleFixture.printHtml(backend, "<button value='7'><img src='offset_atlas' srcb='off_missing' width='40px' height='24px'></button>");
        backend.newline(); backend.flush(); view.syncView();
        consoleFixture.request(backend, "INPUT");
        const button = view.blockAt(0, 0);
        mouseMove(button, button.width / 2, button.height / 2);
        tryCompare(button, "hovered", true);
        compare(String(findChild(button, "blockImageButton").source), "");
        tryCompare(findChild(button, "blockImage"), "status", Image.Ready);
    }

    // QUIT -> closeGame() 会 setRoot("") 卸载资源根，而最后一屏的 <img> 区块
    // 仍留在窗口上（QML 是异步按名取图）。区块生成时必须把像素钉住，否则就是
    // 「QML Image: Failed to get image from provider」。
    function test_imageSurvivesResourceTeardown() {
        backend.clearAll();
        backend.printImage("offset_atlas", 100, 100);
        backend.newline(); backend.flush(); view.syncView();
        const block = view.blockAt(0, 0);
        verify(block !== null, "钉住用例：图片区块存在");
        const image = findChild(block, "blockImage");
        verify(image !== null);
        tryCompare(image, "status", Image.Ready);

        // 模拟 QUIT：资源根清空（图集/解码缓存随之释放）
        consoleFixture.unloadResources();
        view.syncView();
        const image2 = findChild(view.blockAt(0, 0), "blockImage");
        verify(image2 !== null);
        tryCompare(image2, "status", Image.Ready);
        verify(image2.paintedWidth > 0,
               "资源根卸载后仍画出像素（区块生成时已钉住）");

        // 清屏后钉住的副本释放，再取图应失败（不常驻）
        backend.clearAll();
        verify(!consoleFixture.hasImage("offset_atlas"),
               "清屏后钉住的副本已释放");
        consoleFixture.loadResources();      // 复原资源根，后续用例还要取图
    }

    function test_stageKeepsOverflowingImageAcrossRefresh() {
        backend.stageMode = true;
        backend.printImage("offset_atlas", 400, 400);
        backend.newline();
        // Move the anchor above the last gridRows lines while its bottom
        // still reaches into the stage. The anchor must remain in the model.
        for (let i = 0; i < backend.gridRows; ++i) {
            backend.print("line " + i);
            backend.newline();
        }
        backend.flush(); view.syncView();
        compare(backend.stageStart, 0);
        const stage = findChild(view, "consoleListView");
        tryCompare(stage, "atYEnd", true);
        const block = view.blockAt(0, 0);
        verify(block !== null, "stage retains the overlapping image anchor");
        compare(block.visible, false, "stage image is rendered only by the overlay");
        compare("" + findChild(block, "blockImage").source, "");
        const image = findChild(view.stageImageAt(0), "blockImage");
        tryCompare(image, "status", Image.Ready);
        const point = image.mapToItem(stage, 0, image.height);
        verify(point.y > 0, "image bottom still overlaps the viewport");

        // An unchanged frame must not reposition; explicitly returning to the
        // current stage restores the viewport through the Qt positioning API.
        stage.contentY = 0;
        backend.flush();
        wait(1);
        compare(stage.contentY, 0);
        backend.requestScrollToBottom();
        tryCompare(stage, "atYEnd", true);

        // Once its entire extent is above the viewport, drop the anchor.
        for (let i = 0; i < 4; ++i) {
            backend.print("next " + i);
            backend.newline();
        }
        backend.flush(); view.syncView();
        verify(backend.stageStart > 0);
    }

    function test_stageKeepsOverflowingDivAnchor() {
        backend.stageMode = true;
        backend.clearAll();
        // FL3.8 拠点地图的缩影：`<div rect>` 的 ypos/height 把内容画到锚定行
        // 下面很多行；锚定行随后被正文顶出视口，但 div 的像素范围仍在视口内。
        // C# ConsoleEscapedParts.GetPartsInRange 对 div 用「像素范围与视口
        // 相交」判定 —— 它不随锚定行一起进历史。
        const lh = view.lineHeight;
        consoleFixture.printHtml(backend,
            "<div rect='0px," + (lh * 5) + "px,80px," + (lh * 2) + "px' "
            + "border='1px' bcolor='#ffffff'><button value='7'>MAP</button></div>");
        for (let i = 0; i < backend.gridRows; ++i) {
            backend.print("line " + i);
            backend.newline();
        }
        backend.flush(); view.syncView();
        compare(backend.stageStart, 0, "div 像素范围盖到视口：锚定行留在舞台");
        let map = null;
        for (let i = 0; i < 8 && !map; ++i) {
            const b = view.blockAt(0, i);
            if (b && b.blockData && b.blockData.text === "MAP")
                map = b;
        }
        verify(map !== null, "锚定行的 div 内容仍在舞台快照里");
        const stage = findChild(view, "consoleListView");
        tryCompare(stage, "atYEnd", true);
        const point = map.mapToItem(stage, 0, 0);
        verify(point.y >= 0 && point.y < stage.height,
               "div 内容画在视口内（y=" + point.y + "）");
    }

    function test_stageTextNeverRequestsImages() {
        backend.stageMode = true;
        const lines = ["━━━━━━━━━━━━", "eraThe World", "2013～2022",
                       "汉化版仅为学习日语的交流之用", "[0] 初次遊玩", "[1] 存檔再開"];
        for (const text of lines) {
            backend.print(text);
            backend.newline();
        }
        backend.flush(); view.syncView();
        tryCompare(view, "showingStage", true);
        compare(backend.stageImageBlocks.length, 0);
        for (let row = 0; row < lines.length; ++row) {
            const block = view.blockAt(row, 0);
            verify(block !== null);
            compare(block.spanKind, ConsoleBackend.TextSpan);
            compare("" + findChild(block, "blockImage").source, "",
                    "text must not be passed to the image provider");
            compare("" + findChild(block, "blockImageButton").source, "");
        }
    }

    function test_stageImageOverlayAlignmentAndHistory() {
        view.fontSize = view.lineHeight;
        backend.stageMode = true;
        const stage = findChild(view, "consoleListView");
        const overlay = findChild(view, "stageImageLayer");
        for (const align of ["left", "center"]) {
            backend.clearAll();
            backend.print("▼示例▼"); backend.newline();
            consoleFixture.printHtml(backend, "<p align='" + align
                + "'><nobr><img src='offset_atlas' height='400'></nobr></p>");
            consoleFixture.printHtml(backend, "<p align='" + align
                + "'><nobr><img src='offset_atlas' height='400' ypos='-100'></nobr></p>");
            backend.flush(); view.syncView();
            tryCompare(view, "showingStage", true);
            compare(backend.stageImageBlocks.length, 2);
            const face = view.stageImageAt(0);
            const frame = view.stageImageAt(1);
            verify(face !== null && frame !== null);
            tryCompare(findChild(face, "blockImage"), "status", Image.Ready);
            compare(face.parent, overlay);
            compare(frame.parent, overlay);
            verify(frame.z > face.z, "later printed image covers earlier image");
            // 图片层整层套了一个 Scale（消除逐条取整造成的接缝），因此断言
            // 必须取「渲染后的舞台坐标」，不能直接读未缩放子项的 y。
            const faceTop = face.mapToItem(view, 0, 0).y;
            const frameTop = frame.mapToItem(view, 0, 0).y;
            verify(Math.abs(faceTop - frameTop) < 0.01, "negative ypos aligns frame with portrait");
            // 尺寸用图片**原始尺寸**（C++ 量出来的 pxWidth/pxHeight），
            // 不是「满格」：满格会把 180×180 的画像枠画成 184×176。
            verify(Math.abs(face.width - face.blockData.pxWidth) < 0.01,
                   "宽度 = 图片原始尺寸（不是满格 cols×列宽）");
            verify(Math.abs(face.height - face.blockData.pxHeight) < 0.01,
                   "高度 = 图片原始尺寸（不是满格 rows×行高）");
            const title = view.blockAt(0, 0).mapToItem(view, 0, 0);
            verify(Math.abs(faceTop - title.y - view.cellHeight) < 0.01,
                   "portrait starts exactly one line below title for both alignments");
            const oldTop = face.mapToItem(view, 0, 0).y;
            stage.contentY += view.cellHeight;
            verify(Math.abs(face.mapToItem(view, 0, 0).y - (oldTop - view.cellHeight)) < 0.01,
                   "overlay follows the same viewport displacement");
            // 历史仍重建同一来源行和 ypos；切换不会丢掉图片。
            backend.stageMode = false; view.syncView();
            tryCompare(overlay, "visible", false);
            const historyFace = view.blockAt(1, 0);
            const historyFrame = view.blockAt(2, 0);
            verify(historyFace !== null && historyFrame !== null);
            tryCompare(findChild(historyFace, "blockImage"), "status", Image.Ready);
            compare(historyFace.blockData.text, "offset_atlas");
            compare(historyFrame.blockData.offsetRows, -1);
            compare(backend.stageImageBlocks.length, 0);
            backend.stageMode = true;
        }
    }

    // 可点击部分：`<div rect>` 里的 `<button><img>` 必须「看得见的图片矩形」
    // 和「鼠标命中矩形」是同一个矩形。
    // 以前 x 走 col×格宽（80/7 逐段取整 -> 0,11,23,34…），图片层又被整体
    // Scale 缩放，于是命中区和画面在第 3 张以后差出一整格：看起来点中了，
    // 实际落在隔壁按钮上（或哪里都不是）。现在 C++ 只给一次累计像素 pxLeft，
    // QML 折算一次，图片层与命中区都读同一个值。
    function test_divButtonHitRectMatchesVisibleImage() {
        view.fontSize = 14;
        view.lineHeight = 14;      // imageScale = 1 -> 未缩放空间 == 舞台像素
        backend.stageMode = true;
        backend.clearAll();
        backend.print("▼"); backend.newline();
        consoleFixture.printHtml(backend,
            "<div rect='160px,0px,80px,80px'><button value='7'>"
            + "<img src='offset_atlas' width='80px' height='80px'></button></div>");
        backend.flush(); view.syncView();
        tryCompare(view, "showingStage", true);
        compare(backend.stageImageBlocks.length, 1);
        const block = view.stageImageAt(0);
        verify(block !== null, "div 按钮图片进入舞台图片层");
        compare(block.blockData.pxLeft, 160);
        compare(block.blockData.clickable, true);
        // 图片层整层套一个 Scale，子项坐标是**未缩放**空间。x 必须等于
        // 「累计像素 / 列像素宽 × 未缩放列宽」——只是把 C++ 的像素原点换回本层
        // 的单位，中间不再有任何一次取整（col 那份量化值不参与定位）。
        const overlayLayer = findChild(view, "stageImageLayer");
        const expected = block.blockData.pxLeft / (view.fontSize / 2) * overlayLayer.unitCol;
        verify(Math.abs(block.x - expected) < 0.01,
               "图片左边界 = 累计像素折算值（不是 col×格宽）：x=" + block.x
               + " 期望=" + expected + " col×格宽=" + (block.blockData.col * overlayLayer.unitCol));
        verify(Math.abs(block.width - block.blockData.pxWidth) < 0.01,
               "命中宽度 = 图片原始宽度（按钮矩形 == 图片矩形）");
        const mouse = findChild(block, "blockButtonMouse");
        verify(mouse !== null, "div 按钮图片带命中区");
        // 命中区必须铺满整个可见图片矩形（否则图片右/下边缘点不动）。
        // 是否**当下**可点由 generation 闸门决定（另有专门测试），这里只锁几何。
        verify(Math.abs(mouse.width - block.width) < 0.01
               && Math.abs(mouse.height - block.height) < 0.01,
               "命中区与图片同尺寸：" + mouse.width + "x" + mouse.height
               + " vs " + block.width + "x" + block.height);
        compare(mouse.width, block.width);
        compare(mouse.height, block.height);
    }

    // ypos 是**像素**位移，加在行首之上；不是「负几格再乘行高」。
    // eraTW 的 字号 16 / 行高 20 就是这样：画像枠被拉回 16px，而不是 20px，
    // 所以它比立絵低 4px（C# 同样如此，差的是 4px，不是一整格）。
    function test_yposIsPixelShiftOnGridNotRows() {
        backend.stageMode = true;
        backend.clearAll();
        view.lineHeight = 20;
        view.fontSize = 16;
        backend.print("▼"); backend.newline();
        consoleFixture.printHtml(backend, "<p align='left'><nobr><img src='offset_atlas' height='400'></nobr></p>");
        consoleFixture.printHtml(backend, "<p align='left'><nobr><img src='offset_atlas' height='400' ypos='-100'></nobr></p>");
        backend.flush(); view.syncView();
        tryCompare(view, "showingStage", true);
        const overlay = findChild(view, "stageImageLayer");
        const face = view.stageImageAt(0);
        const frame = view.stageImageAt(1);
        verify(face !== null && frame !== null);
        compare(backend.stageImageBlocks[1].pxTop, -16, "C++ 递交的是像素位移 -16");
        const scale = view.cellHeight / 20;
        const gap = frame.mapToItem(view, 0, 0).y - face.mapToItem(view, 0, 0).y;
        verify(Math.abs(gap - (20 - 16) * scale) < 0.01,
               "位移按像素（4px × 整层缩放），而不是被当成负一格（应为 0）");
        verify(Math.abs(gap) > 0.5, "确实不是「正好一格」的对齐");
        view.lineHeight = view.fontSize;
        backend.stageMode = false;
        backend.clearAll(); view.syncView();
    }

    // eraTW 的画像枠（图像边框）在**另一行**打印：@画像セット 把立絵放到
    // レイヤー階数 0、枠放到 最大レイヤー数（=1），两个层各是一次 HTML_PRINT，
    // 所以框在立絵的下一行，靠 ypos 的 `-(LINECOUNT-描画開始行数+階数)*(行高/字号)`
    // 拉回来。左右对齐（<p align='left'|'center'>）作用于**整行**，而 eraTW 给
    // 立絵和框的 width/height 是同一个值（都是 默认角色画像横幅*比率/字号），
    // 两行的内容宽度一模一样 —— 所以居中和左对齐都必须让框贴着立絵走，
    // 不能因为「按行宽平移」把框推开。
    // 行高 == 字号（eraTW 的 emuera.config：フォントサイズ16 / 一行の高さ16）时，
    // 一层正好是一行、ypos 正好抵消一行，框与立絵上下也重合。
    function test_alignmentKeepsFrameOnPortrait() {
        backend.stageMode = true;
        view.lineHeight = 16;              // eraTW：一行の高さ 16
        view.fontSize = 16;                // eraTW：フォントサイズ 16
        backend.setGridColumns(Math.floor(320 / 8));
        const overlay = findChild(view, "stageImageLayer");
        const left = {};
        for (const align of ["left", "center"]) {
            backend.clearAll();
            backend.print("▼"); backend.newline();
            // 第 0 层：立絵（资源固有 180×180 = eraTW の立絵サイズ）
            consoleFixture.printHtml(backend, "<shape type='space' param='0'><p align='" + align + "'>"
                + "<img src='transparent' width='1125' height='1125'>");
            // 第 1 层：画像枠（资源固有 16×16，和立絵完全不同 —— 若把固有尺寸
            // 漏进行宽/摆放，两行的宽度就会不同，居中时框会被推歪）
            consoleFixture.printHtml(backend, "<shape type='space' param='0'><p align='" + align + "'>"
                + "<img src='webp_atlas' width='1125' height='1125' ypos='-100'>");
            backend.flush(); view.syncView();
            tryCompare(view, "showingStage", true);
            const face = view.stageImageAt(0);
            const frame = view.stageImageAt(1);
            verify(face !== null && frame !== null);
            tryCompare(findChild(face, "blockImage"), "status", Image.Ready);
            compare(frame.blockData.col, face.blockData.col,
                    align + "：框与立絵同一列（行宽相同，整行平移相同）");
            compare(frame.blockData.cols, face.blockData.cols, "框与立絵占同样多的格子");
            const fx = face.mapToItem(overlay.parent, 0, 0).x;
            const gx = frame.mapToItem(overlay.parent, 0, 0).x;
            verify(Math.abs(fx - gx) < 0.01, align + "：框与立絵左边缘重合");
            const fy = face.mapToItem(view, 0, 0).y;
            const gy = frame.mapToItem(view, 0, 0).y;
            verify(Math.abs(fy - gy) < 0.01,
                   align + "：行高 == 字号时 ypos 正好抵消一整行");
            left[align] = fx;
            left[align + "Frame"] = gx;
        }
        // 居中相对左对齐整体右移，而且立絵和框**移动同样的距离**。
        const shiftFace = left["center"] - left["left"];
        const shiftFrame = left["centerFrame"] - left["leftFrame"];
        verify(shiftFace > 0.5, "居中确实把整行右移（不是没生效）");
        verify(Math.abs(shiftFace - shiftFrame) < 0.01,
               "立絵和框被平移同样的距离（对齐不改变两者相对位置）");
        view.lineHeight = 20;
        view.fontSize = 18;
        backend.setGridColumns(Math.floor(320 / 9));
        backend.stageMode = false;
        backend.clearAll(); view.syncView();
    }

    function test_stageImageOverlayFollowsTrimmedOrigin() {
        backend.stageMode = true;
        backend.setMaxLog(12);
        for (let i = 0; i < 7; ++i) {
            backend.print("before " + i); backend.newline();
        }
        backend.printImage("offset_atlas", 200, 400); backend.newline();
        backend.flush(); view.syncView();
        const stage = findChild(view, "consoleListView");
        const overlay = findChild(view, "stageImageLayer");
        for (let i = 0; i < 8; ++i) {
            backend.print("after " + i); backend.newline(); backend.flush(); view.syncView();
            wait(1);
            const face = view.stageImageAt(0);
            verify(face !== null, "overlapping portrait survives trimming");
            const index = face.blockData.sourceRow;
            const line = stage.itemAtIndex(index);
            verify(line !== null);
            const anchor = line.mapToItem(overlay, 0, 0);
            verify(Math.abs(face.y - anchor.y - face.offsetRows * view.cellHeight) < 0.01,
                   "image and source row use the same ListView origin after trimming");
        }
        backend.setMaxLog(5000);
    }

    function test_positionedShapeUsesLayoutPixels() {
        // HTML uses the configured font size (19), but the glyphs are rendered
        // at 12 px to fit the line. Neither font may rescale a pixel coordinate.
        backend.setFontSize(19);
        backend.setLineHeight(12);
        view.fontSize = 19;
        view.lineHeight = 12;
        backend.clearAll();
        const background = createTemporaryQmlObject(
            'import QtQuick; Rectangle { anchors.fill: parent; color: "blue"; z: -1 }', host);
        verify(background !== null);
        try {
            consoleFixture.printHtml(backend,
                "<nobr><nonbutton pos='200'><shape type='rect' param='0,15,100,35' color='#ff0000'></nonbutton></nobr>");
            backend.flush(); view.syncView();
            compare(view.renderFontSize, 12);
            const block = view.blockAt(0, 0);
            verify(block !== null);
            compare(block.x, 38);
            const top = Math.round(view.lineItem(0).mapToItem(view, 0, 0).y);
            const image = grabImage(view);
            for (const x of [38, 56]) {
                compare(image.red(x, top + 2), 255, "inside the rectangle's top edge");
                compare(image.red(x, top + 7), 255, "inside the rectangle's bottom edge");
            }
            for (const x of [37, 57])
                compare(image.blue(x, top + 4), 255, "outside the rectangle horizontally");
            compare(image.blue(40, top + 1), 255, "above the rectangle");
            compare(image.blue(40, top + 8), 255, "below the rectangle");
        } finally {
            backend.setFontSize(18);
            backend.setLineHeight(20);
        }
    }

    function test_positionedWindowBackgroundStaysBehindLabels() {
        backend.clearAll();
        consoleFixture.printHtml(backend,
            "<nobr><button value='0' pos='0'><shape type='rect' param='0,0,1500,100' color='#000000'></button>"
            + "<nonbutton pos='100' title='label tip'>Guild</nonbutton>"
            + "<button pos='800' value='7'>Quest</button></nobr>");
        consoleFixture.request(backend, "INPUT");
        backend.flush(); view.syncView();
        const background = view.blockAt(0, 0);
        const label = view.blockAt(0, 1);
        const task = view.blockAt(0, 2);
        verify(background !== null && label !== null && task !== null);
        verify(label.z > background.z, "background button must not cover nonbutton text");
        verify(task.z > background.z, "task button stays above window background");
        compare(label.clickable, false);
        verify(findChild(label, "blockButtonMouse").hoverEnabled, "nonbutton title supports hover");
        const spy = Qt.createQmlObject('import QtTest 1.0; SignalSpy {}', tc);
        spy.target = backend;
        spy.signalName = "inputSubmitted";
        mouseClick(findChild(task, "blockButtonMouse"), task.width / 2, task.height / 2);
        tryCompare(spy, "count", 1);
        compare(spy.signalArguments[0][0], 7);
        spy.destroy();
    }

    function test_boxPointerMatchesPaint_data() {
        return [
            {tag: "cover-origin", x: 5, y: 5, depth: 0, boxFirst: false, clipped: false, expected: "", covered: true},
            {tag: "cover-far", x: 100, y: 40, depth: 0, boxFirst: false, clipped: false, expected: "", covered: true},
            {tag: "cover-right-inside", x: 119, y: 40, depth: 0, boxFirst: false, clipped: false, expected: "", covered: true},
            {tag: "cover-bottom-inside", x: 100, y: 59, depth: 0, boxFirst: false, clipped: false, expected: "", covered: true},
            {tag: "cover-right-edge", x: 120, y: 40, depth: 0, boxFirst: false, clipped: false, expected: "7", covered: false},
            {tag: "cover-bottom-edge", x: 100, y: 60, depth: 0, boxFirst: false, clipped: false, expected: "7", covered: false},
            {tag: "background-depth-origin", x: 5, y: 5, depth: 10, boxFirst: false, clipped: false, expected: "7", covered: false},
            {tag: "background-depth-far", x: 100, y: 40, depth: 10, boxFirst: false, clipped: false, expected: "7", covered: false},
            {tag: "later-button", x: 100, y: 40, depth: 0, boxFirst: true, clipped: false, expected: "7", covered: false},
            {tag: "clip-inside", x: 79, y: 39, depth: 0, boxFirst: true, clipped: true, expected: "7", covered: false},
            {tag: "clip-right-edge", x: 80, y: 39, depth: 0, boxFirst: true, clipped: true, expected: "", covered: true},
            {tag: "clip-bottom-edge", x: 79, y: 40, depth: 0, boxFirst: true, clipped: true, expected: "", covered: true}
        ];
    }

    function test_boxPointerMatchesPaint(data) {
        backend.stageMode = false;
        backend.clearAll();
        // Opaque red div background and an opaque blue button image. Assert the
        // actual composited pixel before comparing MOUSEB, not just model z.
        consoleFixture.makePointerImage();
        const boxHtml = "<div rect='0px,0px,120px,60px' depth='" + data.depth
                      + "' color='#ff0000'></div>";
        const buttonHtml = "<div rect='0px,0px," + (data.clipped ? "80px,40px" : "160px,80px")
                         + "'><button value='7'><img src='pointer_blue' width='160px' height='80px'></button></div>";
        consoleFixture.printHtml(backend, data.boxFirst ? boxHtml + buttonHtml : buttonHtml + boxHtml);
        backend.flush(); view.syncView();
        const first = view.blockAt(0, 0);
        verify(first !== null);
        // Convert engine pixels through the rendered row, including scroll origin.
        const point = first.parent.mapToItem(view, data.x * view.cellWidth / (view.fontSize / 2),
                                             data.y * view.cellHeight / view.lineHeight);
        wait(20);
        const image = grabImage(view);
        compare(image.red(Math.floor(point.x), Math.floor(point.y)), data.covered ? 255 : 0, "paint red");
        compare(image.blue(Math.floor(point.x), Math.floor(point.y)), data.covered ? 0 : 255, "paint blue");
        mouseMove(view, point.x, point.y);
        wait(1);
        compare(backend.pointingButton(), data.expected, "viewport hover must match painted box/button and clipping");
    }

    // 同一 rect 内先画非按钮底图、再画按钮图片时，按钮命中区必须位于
    // 底图之上；这是 FL3.8 肖像缩略图的实际 HTML 结构。
    function test_overlappingThumbnailButtonWinsHitTest() {
        backend.stageMode = false;
        backend.clearAll();
        consoleFixture.printHtml(backend,
            "<div rect='0px,0px,80px,80px'><img src='offset_atlas' width='80px' height='80px'></div>"
            + "<div rect='0px,0px,80px,80px'><button value='7'><img src='transparent' width='80px' height='80px'></button></div>");
        backend.flush(); view.syncView();
        consoleFixture.request(backend, "INPUT");
        backend.flush(); view.syncView();
        const base = view.blockAt(0, 0);
        const button = view.blockAt(0, 1);
        verify(base !== null && button !== null, "重叠缩略图区块存在");
        compare(base.blockData.clickable, false);
        compare(button.blockData.clickable, true);
        verify(button.z > base.z, "按钮区块位于底图区块之上");
        const spy = Qt.createQmlObject('import QtTest 1.0; SignalSpy {}', tc);
        spy.target = backend;
        spy.signalName = "inputSubmitted";
        mouseClick(findChild(button, "blockButtonMouse"), button.width / 2, button.height / 2);
        tryCompare(spy, "count", 1, 5000, "重叠图片上的按钮仍可点击");
        compare(spy.signalArguments[0][0], 7);
        spy.destroy();
    }

    function test_positionedThumbnailLayersDoNotWrap() {
        backend.stageMode = true;
        let html = "";
        for (let i = 0; i < 7; ++i) {
            const rect = "<div rect='" + (i * 80) + "px,0px,80px,80px'>";
            html += rect + "<img src='offset_atlas' width='80px' height='80px'></div>";
            html += rect + "<button value='" + i + "'><img src='transparent' width='80px' height='80px'></button></div>";
        }
        consoleFixture.printHtml(backend, html);
        backend.flush(); view.syncView();
        compare(backend.stageImageBlocks.length, 14);
        for (let i = 0; i < 7; ++i) {
            const base = backend.stageImageBlocks[i * 2];
            const feature = backend.stageImageBlocks[i * 2 + 1];
            compare(base.sourceRow, 0, "positioned children stay on the source line");
            compare(feature.sourceRow, 0);
            compare(base.col, feature.col);
            compare(base.col, Math.round(i * 80 / Math.floor(view.fontSize / 2)));
        }
    }

    function test_divClipCutsOversizedDrawing() {
        backend.stageMode = false;
        // C# ConsoleDivPart.DrawTo：SetClip(内容框)。300px 宽的图放进 200px 宽的
        // rect，只画前 200px；排版推进仍是 300px（后面的兄弟 div 不会左移）。
        consoleFixture.printHtml(backend,
            "<div rect='0px,0px,200px,60px'>"
            + "<img src='offset_atlas' width='300px' height='60px'></div>"
            + "<div rect='400px,0px,200px,60px'>"
            + "<img src='transparent' width='150px' height='60px'></div>");
        backend.flush(); view.syncView();
        const clipped = view.blockAt(0, 0);
        verify(clipped !== null, "rect 内的图区块存在");
        compare(clipped.clip, true);
        compare(clipped.divClipped, true);
        compare(clipped.blockData.clipWidth, 200);
        // 图片区块的宽高就是图片原始**引擎像素**（divImageWidth），所以裁剪上限
        // 也是引擎像素：min(300px 原始宽, 200px 裁剪上限) = 200px。
        verify(Math.abs(clipped.width - 200) < 0.51,
               "rect 外的绘制被裁到 200px（实得 " + clipped.width + "）");
        const clippedImage = findChild(clipped, "blockImage");
        verify(clippedImage !== null, "裁剪区块仍有图片绘制项");
        verify(Math.abs(clipped.naturalLayoutWidth - 300) < 0.51,
               "自然布局宽度保留原图 300px");
        verify(Math.abs(clippedImage.width - 300) < 0.51,
               "Image 绘制宽度保持原值，不随裁剪容器缩小（实得 "
               + clippedImage.width + "/" + clipped.width + "）");
        verify(Math.abs(clippedImage.height - 60) < 0.51,
               "Image 绘制高度保持原值，不随裁剪容器缩小");
        verify(clippedImage.width > clipped.width,
               "Image 可超出裁剪容器，由容器负责裁剪");
        // 没越界的图：同样在 div 里、clip: true，但裁剪上限要大于自身宽高 ——
        // 一个像素都不能被切掉（上限是 200px，150px 的图还剩 50px 余量）。
        const intact = view.blockAt(0, 1);
        verify(intact !== null, "第二个 div 的图存在");
        compare(intact.divClipped, true);
        compare(intact.blockData.clipWidth, 200);
        verify(intact.width <= intact.clipWidthLimit + 0.01 && intact.width > 100,
               "没越界时宽度不受裁剪影响（实得 " + intact.width + "/" + intact.clipWidthLimit + "）");
        // div 外的正文不裁剪。
        backend.clearAll();
        consoleFixture.printHtml(backend, "<div><img src='offset_atlas' width='300px' height='60px'></div>");
        backend.flush(); view.syncView();
        const free = view.blockAt(0, 0);
        verify(free !== null);
        compare(free.clip, false);
        compare(free.blockData.clipWidth, -1);
    }

    function test_divImagesShareAnchorInStageAndHistory() {
        backend.stageMode = true;
        consoleFixture.printHtml(backend,
            "<div rect='80px,20px,80px,80px'><img src='offset_atlas' width='80px' height='80px'></div>"
            + "<div rect='80px,20px,80px,80px'><img src='transparent' width='80px' height='80px'></div>"
            + "<div rect='80px,20px,80px,80px'><button value='7'><img src='webp_atlas' width='80px' height='80px'></button></div>");
        consoleFixture.request(backend, "INPUT");
        backend.flush(); view.syncView();
        // 舞台正文按 C# OnPaint 贴**画布底**：内容不足一屏时整块落到画布底部，
        // 只剩 1 行时这 3 张 80px 的图会被推出画布（C# 里同样画在画布外，
        // 被 clip 掉）。这里把正文补满一屏，div 才落在画布可见区域，
        // 下面的锚点/层序/命中断言才有意义。
        while (backend.lineCount < view.stageRows) backend.newline();
        backend.flush(); view.syncView();
        compare(view.stageTopInset, 0, "满屏时正文顶到画布顶（画布高 180 < 行数×行高）");
        tryCompare(view, "showingStage", true);
        compare(backend.stageImageBlocks.length, 3);
        const images = [];
        for (let i = 0; i < 3; ++i) {
            const block = view.stageImageAt(i);
            verify(block.visible, "overlay image is visible");
            tryCompare(findChild(block, "blockImage"), "status", Image.Ready);
            compare(block.width, 80);
            compare(block.height, 80);
            compare(block.blockData.sourceRow * view.lineHeight + block.blockData.pxTop, 20);
            images.push(block);
        }
        compare(images[0].x, images[1].x);
        compare(images[0].y, images[1].y);
        compare(images[0].x, images[2].x);
        compare(images[0].y, images[2].y);
        verify(images[2].z > images[1].z && images[1].z > images[0].z);
        mouseMove(images[2], 40, 40);
        tryVerify(function() { return images[2].hovered; });
        backend.stageMode = false; view.syncView();
        // C# ConsoleDivPart：div 的 rect.y 决定它落在**哪一行**（PointY 是绝对像素），
        // 同一 rect 的兄弟 div 落在同一行、同一位置。这里不再假定是第 0 行 ——
        // 行号由 rect.y/行高 决定，三个 div 必须同源同行。
        let histRow = -1;
        for (let r = 0; r < 12 && histRow < 0; ++r) {
            let n = 0;
            for (let i = 0; i < 8; ++i) if (view.blockAt(r, i) !== null) ++n;
            if (n >= 3) histRow = r;
        }
        verify(histRow >= 0, "sibling divs with the same rect share one row (C# PointY)");
        for (let i = 0; i < 3; ++i) {
            const block = view.blockAt(histRow, i);
            verify(block !== null && block.visible, "history retains each image");
            tryCompare(findChild(block, "blockImage"), "status", Image.Ready);
            compare(block.x, view.blockAt(histRow, 0).x);
            compare(block.y, view.blockAt(histRow, 0).y);
        }
        backend.stageMode = true; view.syncView();
        tryCompare(findChild(view.stageImageAt(0), "blockImage"), "status", Image.Ready);
    }

    function test_stageImageSnapshotHonorsRedrawAndButtons() {
        backend.stageMode = true;
        consoleFixture.printHtml(backend,
            "<button value='7' title='portrait'><img src='offset_atlas' srcb='transparent' height='200'></button>");
        consoleFixture.request(backend, "INPUT");
        view.syncView();
        tryCompare(view, "showingStage", true);
        const face = view.stageImageAt(0);
        verify(face !== null);
        compare(face.blockData.tooltip, "portrait");
        const swap = findChild(face, "blockImageButton");
        mouseMove(face, face.width / 2, face.height / 2);
        tryVerify(function() { return face.hovered; });
        compare("" + swap.source, "image://emuera/transparent");
        const submitted = Qt.createQmlObject('import QtTest; SignalSpy {}', tc);
        submitted.target = backend;
        submitted.signalName = "inputSubmitted";
        mousePress(face, face.width / 2, face.height / 2, Qt.LeftButton);
        tryCompare(submitted, "count", 1, 5000, "overlay button submits input");
        compare(submitted.signalArguments[0][0], 7);
        mouseRelease(face, face.width / 2, face.height / 2, Qt.LeftButton);
        submitted.destroy();
        consoleFixture.finishInput(backend);
        const published = backend.stageImageBlocks.length;
        consoleFixture.redraw(backend, 0);
        backend.printImage("offset_atlas", 100, 100); backend.newline(); backend.flush();
        compare(backend.stageImageBlocks.length, published, "REDRAW 0 keeps published images");
        consoleFixture.redraw(backend, 3);
        tryVerify(function() { return backend.stageImageBlocks.length === published + 1; }, 5000, "forced frame publishes image and text together");
    }

    function test_stageAndHistoryShareScrollingDocument() {
        backend.stageMode = true;
        backend.clearAll();
        for (let i = 0; i < 30; ++i) { backend.print("old " + i); backend.newline(); }
        backend.printImage("offset_atlas", 200, 400); backend.newline();
        for (let i = 0; i < 5; ++i) { backend.print("new " + i); backend.newline(); }
        backend.flush(); view.syncView(); wait(1);
        const document = findChild(view, "consoleListView");
        const layer = findChild(view, "stageImageLayer");
        const back = findChild(view, "stageBackImageLayer");
        const image = view.stageImageAt(0);
        compare(document.visible, true);
        compare(layer.parent, document.contentItem);
        compare(back.parent, document.contentItem);
        compare(layer.z, 5);
        compare(back.z, -0.5);
        verify(image !== null && image.visible);
        const y = image.mapToItem(view, 0, 0).y;
        const contentY = document.contentY;
        const overlayPosition = inputBar.mapToItem(host, 0, 0);
        backend.requestScrollBy(3);
        wait(1);
        verify(document.contentY < contentY);
        compare(view.stageImageAt(0), image, "scroll retains the actual image item");
        verify(layer.visible && image.visible, "backlog never hides stage images");
        verify(Math.abs(image.mapToItem(view, 0, 0).y - y
                        - (contentY - document.contentY)) < 0.01);
        compare(inputBar.mapToItem(host, 0, 0), overlayPosition);
        verify(inputBar.z > document.z);
        verify(!backend.atDisplayEnd);

        const bar = findChild(view, "consoleScrollBar");
        verify(bar !== null && bar.visible);
        compare(bar.policy, ScrollBar.AsNeeded);
        verify(bar.maximum > 0);
        const first = document.indexAt(1, document.contentY + 1);
        bar.value = 0;
        wait(1);
        verify(document.indexAt(1, document.contentY + 1) < first,
               "setting scrollbar value changes the visible first row");
        // Drag the real thumb too, so writable diagnostic aliases cannot mask a broken control.
        mouseDrag(bar, bar.width / 2, 3, 0, bar.height / 2,
                  Qt.LeftButton, Qt.NoModifier, 100);
        verify(document.contentY > document.originY);
        backend.requestScrollToBottom();
        tryCompare(document, "atYEnd", true);
        compare(backend.atDisplayEnd, true);
    }

    function test_longHistoryImageWindow() {
        backend.setMaxLog(12000);
        backend.stageMode = true;
        for (let row = 0; row < 10000; ++row) {
            if (row % 10 === 0) backend.printImage("offset_atlas", 100, 100);
            else backend.print("history " + row);
            backend.newline();
        }
        const started = Date.now();
        backend.flush(); view.syncView(); wait(1);
        const layer = findChild(view, "stageImageLayer");
        const list = findChild(view, "consoleListView");
        console.log("IMAGE_BENCH rows=10000 images=1000 publish_layout_ms="
                    + (Date.now() - started) + " instances=" + layer.imagesRepeater.count);
        verify(layer.imagesRepeater.count < 30, "only viewport and overhang images instantiated");
        list.positionViewAtBeginning(); wait(1);
        const first = view.stageImageAt(0);
        verify(first !== null);
        compare(first.blockData.sourceRow, 0, "scrolling back reconstructs old image");
        tryCompare(findChild(first, "blockImage"), "status", Image.Ready);
        backend.clearAll(); backend.print("short"); backend.newline();
        backend.flush(); view.syncView(); wait(1);
        compare(layer.imagesRepeater.count, 0, "clear releases visible and historical images");
        verify(list.atYEnd, "short page follows the new tail after clear");
        backend.setMaxLog(5000);
    }

    function test_oldStageImagesRemainInHistoryDocument() {
        backend.stageMode = true;
        backend.clearAll();
        backend.printImage("offset_atlas", 100, 100); backend.newline();
        for (let i = 0; i < 60; ++i) { backend.print("later " + i); backend.newline(); }
        backend.flush(); view.syncView(); wait(1);
        verify(backend.stageStart > 0);
        compare(backend.stageImageBlocks.length, 0, "current-stage snapshot keeps its boundary");
        compare(backend.documentImageBlocks.length, 1, "history retains the older image");
        const document = findChild(view, "consoleListView");
        document.positionViewAtBeginning();
        wait(1);
        const image = view.stageImageAt(0);
        verify(image !== null && image.visible && image.parent.visible);
        compare(image.blockData.sourceRow, 0);
        compare(image.mapToItem(view, 0, 0).y, 0);
    }

    function test_frameUpdatesDoNotChangeGeometryOrPosition() {
        backend.stageMode = true;
        printLines(8);
        wait(1);
        const stage = findChild(view, "consoleListView");
        const width = view.cellWidth;
        const height = view.cellHeight;
        const changed = Qt.createQmlObject('import QtTest; SignalSpy {}', tc);
        changed.target = backend;
        changed.signalName = "gridChanged";
        const moved = Qt.createQmlObject('import QtTest; SignalSpy {}', tc);
        moved.target = stage;
        moved.signalName = "contentYChanged";
        const published = Qt.createQmlObject('import QtTest; SignalSpy {}', tc);
        published.target = backend;
        published.signalName = "stageChanged";
        for (let frame = 0; frame < 5; ++frame) {
            consoleFixture.finishInput(backend);
            consoleFixture.redraw(backend, 0);
            backend.clearLines(8);
            for (let row = 0; row < 8; ++row) {
                backend.print(row === 4 ? "piece " + frame : "L" + row);
                backend.newline();
            }
            consoleFixture.request(backend, "TONEINPUT");
            wait(20);
            compare(view.cellWidth, width);
            compare(view.cellHeight, height);
        }
        compare(changed.count, 0, "frames do not notify UI grid dimensions");
        compare(published.count, 0, "same stage boundary does not request positioning");
        compare(moved.count, 0, "content updates do not move the viewport");
        changed.destroy();
        moved.destroy();
        published.destroy();
    }

    function test_stageDoubleBufferPreservesUnchangedDelegates() {
        backend.stageMode = true;
        printLines(3);
        const first = view.lineItem(0);
        const block = view.blockAt(0, 0);
        const reset = Qt.createQmlObject('import QtTest; SignalSpy {}', tc);
        reset.target = backend.stageModel;
        reset.signalName = "modelReset";
        const changed = Qt.createQmlObject('import QtTest; SignalSpy {}', tc);
        changed.target = backend.stageModel;
        changed.signalName = "dataChanged";
        backend.flush();
        wait(1);
        compare(changed.count, 0, "unchanged snapshot emits no data update");
        backend.print("new tail");
        backend.newline();
        backend.flush();
        view.syncView();
        wait(1);
        compare(reset.count, 0, "stage publication never resets all delegates");
        compare(changed.count, 0, "append leaves existing rows unchanged");
        compare(view.lineItem(0), first);
        compare(view.blockAt(0, 0), block);
        reset.destroy();
        changed.destroy();
    }

    function test_textBlockSlotSurvivesTailUpdatesAndAppend() {
        backend.clearAll();
        backend.print("start");
        backend.flush(); view.syncView();
        const line = view.lineItem(0);
        const block = view.blockAt(0, 0);
        verify(block !== null);
        for (let n = 0; n < 12; ++n) {
            backend.print(".");
            backend.flush(); view.syncView();
            compare(view.lineItem(0), line);
            compare(view.blockAt(0, 0), block, "appending a span retains the common delegate slots");
            compare(block.blockData.text, "start");
            compare(view.blockAt(0, n + 1).blockData.text, ".");
        }
        view.fontSize = 19;
        backend.flush(); view.syncView();
        compare(view.blockAt(0, 0), block, "metric updates change values without replacing delegate slots");
        backend.newline();
        backend.print("second"); backend.newline();
        backend.flush(); view.syncView();
        compare(view.blockAt(0, 0), block, "inserting another row leaves the first block intact");
    }

    function test_bufferedBoardPublishesOnlyAtInputBoundary() {
        backend.stageMode = true;
        printLines(8);
        consoleFixture.request(backend, "TONEINPUT");
        view.syncView();
        const first = view.lineItem(0);
        const firstBlock = view.blockAt(0, 0);
        const changed = Qt.createQmlObject('import QtTest; SignalSpy {}', tc);
        changed.target = backend.stageModel;
        changed.signalName = "dataChanged";
        const reset = Qt.createQmlObject('import QtTest; SignalSpy {}', tc);
        reset.target = backend.stageModel;
        reset.signalName = "modelReset";
        consoleFixture.redraw(backend, 0);
        consoleFixture.finishInput(backend);
        backend.clearLines(8);
        backend.flush();
        wait(30);
        compare(view.rowCount, 8, "previous full stage remains during CLEARLINE");
        for (let i = 0; i < 8; ++i) {
            backend.print(i === 4 ? "moved piece" : "L" + i);
            backend.newline();
            backend.flush();
            wait(20); // Allow multiple timer/render frames during board construction.
            compare(view.rowCount, 8);
            compare(changed.count, 0, "partially built board is never published");
            compare(view.blockAt(0, 0), firstBlock);
        }
        consoleFixture.request(backend, "TONEINPUT");
        view.syncView();
        wait(1);
        compare(changed.count, 1, "complete frame updates only the changed row");
        compare(reset.count, 0);
        compare(view.lineItem(0), first);
        compare(view.blockAt(0, 0), firstBlock);
        changed.destroy();
        reset.destroy();
    }

    function test_inputTransitionsKeepStageAndButtonObjects() {
        backend.stageMode = true;
        backend.print("board");
        backend.newline();
        backend.printButton("left", 4);
        backend.newline();
        consoleFixture.request(backend, "TONEINPUT", "SHOP/SHOP.ERB:179");
        view.syncView();
        const field = findChild(inputBar, "consoleInputField");
        const stage = findChild(view, "consoleListView");
        const line = view.lineItem(1);
        const button = view.blockAt(1, 0);
        const height = stage.height;
        const y = stage.contentY;
        const changed = Qt.createQmlObject('import QtTest; SignalSpy {}', tc);
        changed.target = backend.stageModel;
        changed.signalName = "dataChanged";
        verify(button.clickable);
        consoleFixture.finishInput(backend);
        wait(1);
        compare(button.clickable, false);
        compare(changed.count, 0, "input completion only updates interaction properties");
        compare(view.lineItem(1), line);
        compare(view.blockAt(1, 0), button);
        compare(field.visible, true);
        compare(stage.height, height);
        compare(stage.contentY, y);
        consoleFixture.request(backend, "TONEINPUT", "SHOP/SHOP.ERB:179");
        wait(1);
        // C# newGeneration() 对同一脚本行的同类输入保留当前按钮世代。
        compare(changed.count, 0, "same input request keeps the stage snapshot unchanged");
        compare(view.blockAt(1, 0), button);
        compare(button.clickable, true, "on-screen button stays clickable for this input");
        // Reproduce CLEARLINE + full board redraw with only one text row changed.
        consoleFixture.finishInput(backend);
        backend.clearLines(2);
        backend.print("board moved");
        backend.newline();
        backend.printButton("left", 4);
        backend.newline();
        consoleFixture.request(backend, "TONEINPUT", "SHOP/SHOP.ERB:179");
        view.syncView();
        wait(1);
        compare(view.lineItem(1), line, "same stage row survives board replacement");
        compare(view.blockAt(1, 0).clickable, true);
        compare(stage.height, height);
        compare(field.visible, true);
        changed.destroy();
    }

    function test_noFocusInputKeepsHistoryPosition() {
        backend.stageMode = true;
        printLines(512);
        const document = findChild(view, "consoleListView");
        view.scrollHistory(160);
        tryCompare(document, "atYEnd", false);
        const first = document.indexAt(1, document.contentY + 1);
        const presented = createTemporaryQmlObject('import QtTest; SignalSpy {}', tc);
        presented.target = backend;
        presented.signalName = "framePresented";
        consoleFixture.requestNoFocus(backend);
        tryCompare(backend, "inputNoFocus", true);
        tryCompare(presented, "count", 1);
        compare(document.indexAt(1, document.contentY + 1), first);
        consoleFixture.finishInput(backend);
        backend.clearLines(2);
        backend.print("next frame");
        backend.newline();
        consoleFixture.requestNoFocus(backend);
        tryCompare(presented, "count", 2);
        compare(document.indexAt(1, document.contentY + 1), first);
        consoleFixture.finishInput(backend);
        consoleFixture.request(backend, "TINPUTS");
        tryCompare(presented, "count", 3);
        tryCompare(document, "atYEnd", true);
        tryVerify(() => view.blockAt(document.count - 1, 0)?.blockData.text === "next frame");
    }

    function test_historyPositionSurvivesStagePublication() {
        backend.stageMode = true;
        printLines(80);
        const history = findChild(view, "consoleListView");
        const stage = findChild(view, "consoleListView");
        backend.requestScrollBy(10);
        tryCompare(history, "visible", true);
        compare(stage, history, "one document serves stage and history");
        history.forceLayout();
        const y = history.contentY;
        const first = history.indexAt(1, y + 1);
        const reset = Qt.createQmlObject('import QtTest; SignalSpy {}', tc);
        reset.target = backend.historyModel;
        reset.signalName = "modelReset";
        backend.flush();
        wait(1);
        compare(reset.count, 0, "unchanged stage must not reset history");
        compare(history.contentY, y);
        backend.print("next");
        backend.newline();
        backend.flush();
        wait(1);
        compare(reset.count, 0, "moving stage boundary uses filter row updates");
        compare(history.indexAt(1, history.contentY + 1), first);
        compare(stage.visible, true);
        backend.requestScrollToBottom();
        tryCompare(stage, "atYEnd", true);
        compare(history.visible, true);
        backend.clearAll();
        backend.print("short page");
        backend.newline();
        backend.flush();
        // 删除长文档、插入短页和 topInset 改变在同一轮发生；ListView
        // 在下一次 polish 才完成委托创建，1ms 不保证经历过布局帧。
        // 等实际首行，不手动 syncView/定位，以覆盖生产的自动跟随路径。
        tryCompare(stage, "count", 1);
        tryVerify(function() { return stage.itemAtIndex(0) !== null; }, 5000,
                "short-page layout before waiting: " + JSON.stringify({
                    count: stage.count, height: stage.height, width: stage.width,
                    topInset: stage.topInset, contentHeight: stage.contentHeight,
                    contentY: stage.contentY, originY: stage.originY,
                    atYEnd: stage.atYEnd, followPending: stage.followPending,
                    visible: stage.visible
                }));
        const shortLine = stage.itemAtIndex(0);
        verify(shortLine.visible, "short page first row is instantiated and visible");
        tryCompare(stage, "atYEnd", true);
        compare(shortLine.mapToItem(view, 0, 0).y, view.stageTopInset);
        compare(shortLine.mapToItem(view, 0, 0).y + shortLine.height,
                view.stageCanvasHeight, "short page remains bottom aligned after clearing history");
        reset.destroy();
    }

    function test_wheelScrollsUnifiedDocument() {
        backend.stageMode = true;
        printLines(80);
        const document = findChild(view, "consoleListView");
        tryCompare(document, "atYEnd", true);
        const y = document.contentY;
        mouseWheel(document, document.width / 2, document.height / 2, 0, 120);
        tryVerify(function() { return document.contentY < y; });
        verify(document.visible);
        verify(!backend.atDisplayEnd);
        backend.requestScrollToBottom();
        tryCompare(document, "atYEnd", true);
        verify(backend.atDisplayEnd);
    }

    // `<img srcb='…'>`：按钮选中/悬停态的替换图（C# ConsoleImagePart.cImageB，
    // 悬停时**改画 srcb**，不是叠加 —— 同一时刻只有一张可见）。
    //
    // 回归背景：两张 Image 的 visible 曾经互为输入（A 读 `!imageItemB.visible`、
    // B 读 `imageItem.visible && …`），运行期报
    //   QML Image: Binding loop detected for property "visible"
    // 成环时 QML 仍会算出一个看得过去的值，所以只断言取值抓不到回归 —— 告警
    // 必须一并断言（夹具把 qWarning 收集起来，见 test_qml_console.cpp）。
    function test_imageButtonSwapsOnHoverWithoutBindingLoop() {
        consoleFixture.clearBindingLoopWarnings();
        backend.clearAll();
        const sel = "transparent";
        consoleFixture.printHtml(backend, "<button value='7'><img src='offset_atlas' srcb='" + sel + "' width='32px' height='30px'></button>");
        backend.newline(); backend.flush(); view.syncView();

        consoleFixture.request(backend, "INPUT");
        const block = view.blockAt(0, 0);
        verify(block !== null, "第 0 行有区块对象");

        const plain = findChild(block, "blockImage");
        const swap = findChild(block, "blockImageButton");
        verify(plain !== null && swap !== null, "src 与 srcb 各一张 Image");
        compare(block.hasImageButton, true);
        compare(block.showImageButton, false, "未悬停：画 src");
        compare(plain.visible, true);
        compare(swap.visible, false, "未悬停：srcb 不可见");
        compare("" + plain.source, "image://emuera/offset_atlas");
        compare("" + swap.source, "", "不可见的那张不加载 source");

        // 悬停 -> 改画 srcb
        mouseMove(block, block.width / 2, block.height / 2);
        tryVerify(function() { return block.hovered; });
        compare(block.showImageButton, true, "悬停：改画 srcb");
        compare(plain.visible, false, "悬停：src 让位");
        compare(swap.visible, true);
        compare("" + swap.source, "image://emuera/" + sel);
        compare("" + plain.source, "", "让位的那张不再持有 source");

        // 移开 -> 回到 src（换一张 Image 承载，不叠加）
        mouseMove(view, view.width - 2, view.height - 2);
        tryVerify(function() { return !block.hovered; });
        compare(plain.visible, true);
        compare(swap.visible, false);

        // 没有 srcb 的图片区块退化成单张：B 永远不参与
        block.blockData = { spanKind: ConsoleBackend.ImageSpan, text: "offset_atlas", col: 0, row: 0, cols: 1, rows: 1 };
        compare(block.hasImageButton, false);
        compare(block.showImageButton, false);
        compare(swap.visible, false);
        compare(plain.visible, true);

        const loops = consoleFixture.bindingLoopWarnings();
        compare(loops.length, 0, "Image.visible 不得成环：" + loops.join(" | "));
    }

    // 模型记录图片覆盖的行数，绘制和命中使用图片像素高度。
    // 行高恒一格：图片溢出绘制，不推挤后续行。
    function test_imageBlockSpansRowsAndYpos() {
        backend.clearAll();
        backend.printImage("face_01", 400, 400);   // 400% × 18px = 72px，覆盖 4 行
        backend.newline();
        backend.flush(); view.syncView();

        const b = view.blockAt(0, 0).blockData;
        compare(b.rows, 4, "C++ 给出 rows == 4");
        const item = view.blockAt(0, 0);
        compare(item.height, 72, "区块使用图片原始像素高度");
        compare(view.lineItem(0).height, view.cellHeight, "行高仍是一格");

        // ypos：C++ 折算成行数偏移（负 = 往上盖）；y 在**行内**相对定位
        backend.clearAll();
        backend.printImage("frame", 400, 400, -800);
        backend.newline();
        backend.flush(); view.syncView();
        const f = view.blockAt(0, 0).blockData;
        // 夹具用 fontSize 18 / lineHeight 20：top = -800*18/100 = -144px -> -144/20 = -7.2 行
        verify(Math.abs(f.offsetRows - (-7.2)) < 0.001, "ypos=-800 -> offsetRows == -7.2");
        const fitem = view.blockAt(0, 0);
        compare(fitem.y, f.offsetRows * view.cellHeight,
                "y 应用 offsetRows（行内相对坐标，负 = 往上探出本行）");
    }

    // 模型行数随缓冲受控；虚拟化下委托按需创建
    function test_boundedWindow() {
        printLines(50);
        compare(view.rowCount, 50, "模型行数 == 缓冲行数");
        compare(view.cellWidth, Math.floor(view.fontSize / 2), "格宽 = 字号/2");
        compare(view.cellHeight, view.lineHeight, "格高 = 配置行高");
        // 虚拟化：只实例化可见 + cacheBuffer 的委托，50 行不会全部创建
        let alive = 0;
        for (let r = 0; r < 50; ++r)
            if (view.lineItem(r) !== null) ++alive;
        verify(alive < 50, "虚拟化：存活委托 < 总行数（reuseItems 生效前提）");
        verify(alive >= 1, "至少可见行已创建");
    }

    function test_mouseButtonEventMetadata_data() {
        return [
            {tag: "integer-left", kind: "INPUT", button: Qt.LeftButton, number: 1, modifier: Qt.NoModifier},
            {tag: "integer-right", kind: "INPUT", button: Qt.RightButton, number: 2, modifier: Qt.NoModifier},
            {tag: "integer-middle", kind: "INPUT", button: Qt.MiddleButton, number: 3, modifier: Qt.NoModifier},
            {tag: "string-left", kind: "INPUTS", button: Qt.LeftButton, number: 1, modifier: Qt.NoModifier},
            {tag: "string-right-control", kind: "INPUTS", button: Qt.RightButton, number: 2, modifier: Qt.ControlModifier},
            {tag: "string-middle-shift", kind: "INPUTS", button: Qt.MiddleButton, number: 3, modifier: Qt.ShiftModifier}
        ];
    }

    function test_mouseButtonEventMetadata(data) {
        const engine = consoleFixture.createMouseInputEngine(data.kind, tc);
        verify(engine !== null);
        const previous = backend;
        backend = engine.console;
        view.backend = backend;
        try {
            backend.flush(); view.syncView();
            compare(backend.mouseInputEnabled, true);
            const item = view.blockAt(0, 0);
            verify(item !== null && item.clickable);
            const mouse = findChild(item, "blockButtonMouse");
            verify(mouse !== null);
            const submitted = Qt.createQmlObject('import QtTest; SignalSpy {}', tc);
            submitted.target = backend;
            submitted.signalName = data.kind === "INPUT" ? "inputSubmitted" : "inputSubmittedString";
            // C# records modifiers on KeyDown, clears them on KeyUp.
            // A mouse event alone does not create that optional record.
            if (data.modifier !== Qt.NoModifier)
                keyPress(Qt.Key_A, data.modifier);
            const at = mouse.mapToItem(host, mouse.width / 2, mouse.height / 2);
            mousePress(host, at.x, at.y, data.button, data.modifier);
            // Always release before assertions: failure must not leave a grab.
            mouseRelease(host, at.x, at.y, data.button, data.modifier);
            if (data.modifier !== Qt.NoModifier)
                keyRelease(Qt.Key_A, data.modifier);
            tryCompare(submitted, "count", 1, 5000, "one primary submission through real QML press");
            compare(submitted.signalArguments[0][0], data.kind === "INPUT" ? 42 : "42");
            compare(engine.variableStorage.getResult(1), data.number, "RESULT:1 identifies the pressed button");
            compare(engine.variableStorage.getResult(3), 0);
            compare(consoleFixture.resultString(engine, 1), "42", "RESULTS:1 contains button text");
            compare(engine.variableStorage.getResult(2), data.modifier === Qt.ControlModifier ? 131072
                : data.modifier === Qt.ShiftModifier ? 65536 : 123);
            if (data.kind === "INPUT")
                compare(engine.variableStorage.getResult(0), 42);
            else
                compare(consoleFixture.resultString(engine, 0), "42");
            submitted.destroy();
        } finally {
            backend = previous;
            view.backend = previous;
            engine.destroy();
        }
    }

    // MainWindow.cs uses nullable Keys: recorded zero is different from null.
    // Deliver keys through Qt Quick, then press the production button MouseArea.
    function test_mouseModifierPresence_data() {
        let rows = [];
        for (const kind of ["INPUT", "INPUTS"]) {
            rows.push({tag: kind + "-unrecorded", kind: kind, press: false,
                release: false, modifier: Qt.NoModifier, expected: 131072});
            rows.push({tag: kind + "-recorded-zero", kind: kind, press: true,
                release: false, modifier: Qt.NoModifier, expected: 0});
            rows.push({tag: kind + "-keyup-clears-zero", kind: kind, press: true,
                release: true, modifier: Qt.NoModifier, expected: 131072});
            rows.push({tag: kind + "-keyup-clears-control", kind: kind, press: true,
                release: true, modifier: Qt.ControlModifier, expected: 131072});
        }
        return rows;
    }

    function test_mouseModifierPresence(data) {
        const engine = consoleFixture.createMouseInputEngine(data.kind, tc, 131072);
        verify(engine !== null);
        const previous = backend;
        backend = engine.console;
        view.backend = backend;
        let held = false;
        try {
            backend.flush(); view.syncView();
            compare(engine.variableStorage.getResult(2), 131072, "seed old Ctrl result");
            const item = view.blockAt(0, 0);
            verify(item !== null && item.clickable);
            const area = findChild(item, "blockButtonMouse");
            verify(area !== null);
            if (data.press) {
                keyPress(Qt.Key_A, data.modifier);
                held = true;
                if (data.release) {
                    keyRelease(Qt.Key_A, data.modifier);
                    held = false;
                }
            }
            const at = area.mapToItem(host, area.width / 2, area.height / 2);
            mousePress(host, at.x, at.y, Qt.LeftButton);
            mouseRelease(host, at.x, at.y, Qt.LeftButton);
            tryVerify(function() { return engine.variableStorage.getResult(1) === 1; }, 5000,
                      "real button delivered mouse extras");
            compare(consoleFixture.resultString(engine, 1), "42");
            if (data.kind === "INPUT")
                compare(engine.variableStorage.getResult(0), 42);
            else
                compare(consoleFixture.resultString(engine, 0), "42");
            compare(engine.variableStorage.getResult(2), data.expected,
                "KeyDown zero replaces Ctrl; absent/cleared record preserves Ctrl");
        } finally {
            if (held)
                keyRelease(Qt.Key_A, data.modifier);
            backend = previous;
            view.backend = previous;
            engine.destroy();
        }
    }

    function test_survivingButtonAfterHeadTrim_data() {
        return [
            {tag: "history-one", stage: false, trim: 1},
            {tag: "history-two", stage: false, trim: 2},
            {tag: "stage-one", stage: true, trim: 1},
            {tag: "stage-two", stage: true, trim: 2}
        ];
    }

    function test_survivingButtonAfterHeadTrim(data) {
        backend.clearAll();
        backend.setMaxLog(4);
        backend.stageMode = data.stage;
        const spy = Qt.createQmlObject('import QtTest; SignalSpy {}', tc);
        spy.target = backend;
        spy.signalName = "inputSubmitted";
        try {
            for (let i = 0; i < 2; ++i) {
                backend.print("old" + i);
                backend.newline();
            }
            backend.printButton("survivor", 42);
            backend.newline();
            backend.print("plain");
            backend.newline();
            consoleFixture.request(backend, "INPUT");
            backend.flush(); view.syncView();
            const before = backend.lineBlocks(2);
            compare(before[0].lineIndex, 2);
            verify(view.blockAt(2, 0) !== null);

            for (let i = 0; i < data.trim; ++i) {
                backend.print("new" + i);
                backend.newline();
                backend.flush(); view.syncView();
            }
            wait(1);
            const row = 2 - data.trim;
            const item = view.blockAt(row, 0);
            verify(item !== null && item.clickable);
            compare(item.blockData.text, "survivor");
            compare(view.lineItem(row).index, row, "surviving delegate follows the current model row");
            compare(item.blockData.lineIndex, row, "QML press must use the current address before any explicit backend read");
            compare(item.blockData.row, row);
            const mouse = findChild(item, "blockButtonMouse");
            verify(mouse !== null);
            mouseClick(mouse);
            tryCompare(spy, "count", 1, 5000, "surviving button submits through QML after trimFront");
            compare(spy.signalArguments[0][0], 42);
            backend.resetPerfCounters();
            const after = backend.lineBlocks(row);
            compare(backend.lineBlocks(row)[0].lineIndex, row);
            verify(backend.perfReport().indexOf("lineFlattenBuilds=0\n") === 0,
                   "address refresh and repeated reads do not rebuild stable content");
            compare(after[0].row, row);
            compare(after[0].lineIndex, row);
            compare(item.blockData.lineIndex, row);
            compare(before[0].lineIndex, 2, "previously published value remains a snapshot");
        } finally {
            backend.setMaxLog(5000);
            spy.destroy();
        }
    }

    function test_stalePublishedButtonCannotSelectReplacement_data() {
        return [{tag: "replace", trim: false}, {tag: "trim", trim: true}];
    }

    function test_stalePublishedButtonCannotSelectReplacement(data) {
        backend.stageMode = true;
        backend.setMaxLog(data.trim ? 1 : 5000);
        const spy = Qt.createQmlObject('import QtTest; SignalSpy {}', tc);
        spy.target = backend;
        spy.signalName = "inputSubmitted";
        try {
            // Create both buttons within one input generation: the generation
            // gate alone cannot detect a reused row/segment address.
            consoleFixture.request(backend, "INPUT");
            backend.printButton("old", 99);
            backend.newline(); backend.flush(); view.syncView();
            wait(1);
            const oldItem = view.blockAt(0, 0);
            verify(oldItem !== null && oldItem.clickable);
            const identity = oldItem.blockData.clickIdentity;
            verify(typeof identity === "string" && identity.length > 0);
            consoleFixture.redraw(backend, 0);
            if (!data.trim) backend.clearLines(1);
            backend.printButton("new", 1);
            backend.newline(); backend.flush(); view.syncView();
            wait(1);
            const stale = view.blockAt(0, 0);
            compare(stale.blockData.text, "old", "REDRAW 0 retains the published button");
            compare(stale.blockData.clickIdentity, identity);
            verify(stale.clickable, "same generation cannot reveal the stale address");
            mouseClick(findChild(stale, "blockButtonMouse"));
            wait(1);
            compare(spy.count, 0, "stale press must not submit the replacement value");
            verify(backend.waitingInput);
            consoleFixture.redraw(backend, 3);
            view.syncView(); wait(1);
            const fresh = view.blockAt(0, 0);
            compare(fresh.blockData.text, "new");
            verify(fresh.blockData.clickIdentity !== identity);
            mouseClick(findChild(fresh, "blockButtonMouse"));
            tryCompare(spy, "count", 1);
            compare(spy.signalArguments[0][0], 1);
        } finally {
            backend.setMaxLog(5000);
            spy.destroy();
        }
    }

    function test_waitClosesUnterminatedButtonLine() {
        backend.print("[99] old");
        consoleFixture.request(backend, "WAIT");
        backend.flush(); view.syncView();
        compare(backend.lineCount, 1);
        consoleFixture.finishInputCommitted(backend);
        backend.print("[1] new");
        consoleFixture.request(backend, "INPUT");
        backend.flush(); view.syncView(); wait(1);
        compare(backend.lineCount, 2);
        compare(view.blockAt(0, 0).blockData.text, "[99] old");
        compare(view.blockAt(1, 0).blockData.text, "[1] new");
        // WAIT preserves the button generation, as in C# newGeneration().
        compare(view.blockAt(0, 0).clickable, true);
        compare(view.blockAt(1, 0).clickable, true);
        const spy = Qt.createQmlObject('import QtTest; SignalSpy {}', tc);
        spy.target = backend;
        spy.signalName = "inputSubmitted";
        mouseClick(findChild(view.blockAt(1, 0), "blockButtonMouse"));
        tryCompare(spy, "count", 1);
        compare(spy.signalArguments[0][0], 1);
        spy.destroy();
    }

    // 按钮命中 -> ConsoleBackend::clickAt -> inputSubmitted
    function test_buttonClick() {
        const spy = Qt.createQmlObject('import QtTest 1.0; SignalSpy {}', tc);
        spy.target = backend;
        spy.signalName = "inputSubmitted";

        backend.clearAll();
        backend.printButton("[1] 选择", 1);
        backend.newline();
        backend.flush(); view.syncView();

        consoleFixture.request(backend, "INPUT");
        backend.flush(); view.syncView();
        const item = view.blockAt(0, 0);
        verify(item !== null && item !== undefined, "no block item");
        compare(item.clickable, true, "区块应可点击");

        const mouse = findChild(item, "blockButtonMouse");
        verify(mouse !== null, "找不到区块 MouseArea");

        // 等待整数输入后，按钮可命中并提交
        mouseClick(mouse);
        tryCompare(spy, "count", 1, 5000, "点击应触发 1 次 inputSubmitted");
        compare(spy.signalArguments[0][0], 1, "按钮值应为 1");
    }
    // 舞台模式（eraTetris 的 PRINTBUTTON + TONEINPUT 循环）下按钮必须可点：
    // 游戏先打印 [←][↓][→] 等按钮，再进入限时输入；玩家看到的是**舞台**快照，
    // 点击命中统一文档中的当前舞台行。
    function test_stageButtonsAreClickableDuringTimedInput() {
        const spy = Qt.createQmlObject('import QtTest 1.0; SignalSpy {}', tc);
        spy.target = backend;
        spy.signalName = "inputSubmitted";

        backend.stageMode = true;
        backend.clearAll();
        backend.printButton("[←]", 4);
        backend.printButton("[→]", 6);
        backend.newline();
        backend.flush(); view.syncView();

        consoleFixture.request(backend, "TONEINPUT");
        backend.flush(); view.syncView();

        const stage = findChild(view, "consoleListView");
        compare(stage.visible, true, "舞台视图应可见");
        const item = view.blockAt(0, 0);
        verify(item !== null && item !== undefined, "舞台没有区块");
        compare(item.clickable, true, "舞台按钮应可点击");
        compare(item.blockData.isInteger, true, "PRINTBUTTON 是整数按钮");

        mouseClick(findChild(item, "blockButtonMouse"));
        tryCompare(spy, "count", 1, 5000, "舞台按钮点击应提交 1 次");
        compare(spy.signalArguments[0][0], 4, "按钮值应为 4");
        spy.destroy();
    }

    // 按下即提交必须挺过「按下之后整屏重画、按钮委托被销毁重建」：
    // eraTetris 每次落下或输入超时都会 CLEARLINE 重画（PRINTBUTTON 重新打印），
    // 绑在 clicked（按下 + 松开）上的提交会因为松开时委托已换人而丢失。
    function test_queuedPressSurvivesRefreshAndHeadTrim() {
        backend.stageMode = true;
        backend.setMaxLog(2);
        const spy = createTemporaryQmlObject('import QtTest; SignalSpy {}', tc);
        spy.target = backend;
        spy.signalName = "inputSubmitted";
        try {
            backend.print("old log"); backend.newline();
            backend.printButton("keep", 42); backend.newline();
            consoleFixture.request(backend, "INPUT", "menu:1");
            view.syncView();
            const mouse = findChild(view.blockAt(1, 0), "blockButtonMouse");
            verify(mouse !== null);
            const at = mouse.mapToItem(host, mouse.width / 2, mouse.height / 2);
            mousePress(host, at.x, at.y);
            compare(spy.count, 0, "the QML handler only queues the press");
            consoleFixture.finishInput(backend);
            backend.print("trim old log"); backend.newline();
            wait(1);
            compare(spy.count, 0, "delivery waits while the script is between inputs");
            consoleFixture.request(backend, "INPUT", "menu:1");
            mouseRelease(host, at.x, at.y);
            tryCompare(spy, "count", 1);
            compare(spy.signalArguments[0][0], 42);
            tryVerify(function() { return view.blockAt(0, 0)?.blockData.text === "keep"; });
        } finally {
            backend.setMaxLog(5000);
        }
    }

    function test_queuedPressRejectsExpiredButtonBeforeDelivery() {
        backend.stageMode = true;
        const spy = createTemporaryQmlObject('import QtTest; SignalSpy {}', tc);
        spy.target = backend;
        spy.signalName = "inputSubmitted";
        consoleFixture.request(backend, "INPUT");
        backend.printButton("old", 99); backend.newline();
        view.syncView();
        const mouse = findChild(view.blockAt(0, 0), "blockButtonMouse");
        verify(mouse !== null);
        const at = mouse.mapToItem(host, mouse.width / 2, mouse.height / 2);
        mousePress(host, at.x, at.y);
        compare(spy.count, 0);
        backend.clearLines(1);
        backend.printButton("replacement", 1); backend.newline();
        mouseRelease(host, at.x, at.y);
        tryVerify(function() { return view.blockAt(0, 0)?.blockData.text === "replacement"; });
        compare(spy.count, 0, "queued press cannot hit a replacement at the same address");
        mouseClick(findChild(view.blockAt(0, 0), "blockButtonMouse"));
        tryCompare(spy, "count", 1);
        compare(spy.signalArguments[0][0], 1);
    }

    function test_pressCommitsEvenWhenFrameIsRedrawnBeforeRelease() {
        const spy = Qt.createQmlObject('import QtTest 1.0; SignalSpy {}', tc);
        spy.target = backend;
        spy.signalName = "inputSubmitted";

        backend.stageMode = true;
        backend.clearAll();
        backend.printButton("[←]", 4);
        backend.newline();
        consoleFixture.request(backend, "TONEINPUT");
        view.syncView();

        const item = view.blockAt(0, 0);
        verify(item !== null, "舞台没有区块");
        const mouse = findChild(item, "blockButtonMouse");
        const px = mouse.width / 2;
        const py = mouse.height / 2;
        const at = mouse.mapToItem(host, px, py);   // 松开时按屏幕坐标投递

        mousePress(mouse, px, py);
        tryCompare(spy, "count", 1, 5000, "按下就应提交");
        compare(spy.signalArguments[0][0], 4);

        // 下一帧：CLEARLINE + 重新打印 + 新的限时输入（委托全部重建）
        backend.clearAll();
        backend.print("frame");
        backend.newline();
        backend.printButton("[→]", 6);
        backend.newline();
        consoleFixture.request(backend, "TONEINPUT");
        backend.flush(); view.syncView();

        mouseRelease(host, at.x, at.y);
        wait(1);
        compare(spy.count, 1, "松开不得再提交一次");
        spy.destroy();
    }

    // 「字符串等待时整数按钮不可点」曾经是**写反的**规则：C# EmueraConsole.SelectedString
    // 接受任意按钮（整数按钮的 Inputs = 十进制文本），只有 SelectedInteger 才拒
    // 字符串按钮。这里按 C# 语义核对：整数背景按钮在 TINPUTS 下可点，点击交 "0"。
    function test_stringWaitKeepsIntegerButtonsClickable() {
        backend.clearAll();
        backend.printButton("                                                                                ", 0);
        backend.newline();
        consoleFixture.request(backend, "TINPUTS");
        backend.flush(); view.syncView();

        const spy = Qt.createQmlObject('import QtTest 1.0; SignalSpy {}', tc);
        spy.target = backend;
        spy.signalName = "inputSubmittedString";

        const item = view.blockAt(0, 0);
        verify(item !== null && item.blockData.isButton === true);
        compare(item.blockData.isInteger, true);
        compare(item.clickable, true, "字符串等待时整数背景按钮可点击（C# SelectedString）");

        const mouse = findChild(item, "blockButtonMouse");
        verify(mouse !== null, "按钮没有命中区");
        mouseClick(mouse, 2, mouse.height / 2);
        tryCompare(spy, "count", 1, 5000, "点击整数按钮交付字符串");
        compare(spy.signalArguments[0][0], "0", "交付按钮值的十进制文本");

        backend.clearAll();
        backend.printButton("next", 1);
        backend.newline();
        backend.flush(); view.syncView();
        compare(view.blockAt(0, 0).clickable, true,
                "字符串等待时整数菜单按钮同样可点");
        spy.destroy();
        consoleFixture.finishInput(backend);
    }

    function test_consecutiveInputKinds() {
        let ints = 0;
        let strings = 0;
        function next() {
            ++ints;
            backend.clearAll();
            backend.printButtonStr("next", "accepted");
            backend.newline();
            consoleFixture.request(backend, "INPUTS");
            view.syncView();   // 信号回调里重建的委托要同步布局
        }
        view.syncView();
        function done(value) { compare(value, "accepted"); ++strings; }
        backend.inputSubmitted.connect(next);
        backend.inputSubmittedString.connect(done);
        backend.printButton("start", 0);
        backend.newline();
        consoleFixture.request(backend, "INPUT");
        view.syncView();
        mouseClick(findChild(view.blockAt(0, 0), "blockButtonMouse"));
        tryVerify(function() { return ints === 1; });
        compare(view.blockAt(0, 0).clickable, true);
        mouseClick(findChild(view.blockAt(0, 0), "blockButtonMouse"));
        tryVerify(function() { return strings === 1; });
        compare(view.blockAt(0, 0).clickable, false, "submitted buttons are visibly inactive");
        backend.inputSubmitted.disconnect(next);
        backend.inputSubmittedString.disconnect(done);
    }

    function test_inputFrameIsReportedBackToBackend() {
        const presented = Qt.createQmlObject('import QtTest; SignalSpy {}', tc);
        presented.target = backend;
        presented.signalName = "framePresented";
        const requested = Qt.createQmlObject('import QtTest; SignalSpy {}', tc);
        requested.target = backend;
        requested.signalName = "presentationRequested";
        const rows = Qt.createQmlObject('import QtTest; SignalSpy {}', tc);
        rows.target = backend.documentModel;
        rows.signalName = "rowsInserted";
        compare(backend.framePacingAttached, true);
        backend.stageMode = true;
        backend.clearAll();
        backend.flush();
        rows.clear();
        const before = backend.documentModel.rowCount();
        backend.printButton("[←]", 4);
        backend.newline();
        backend.print("second");
        backend.newline();
        consoleFixture.request(backend, "TONEINPUT");
        compare(backend.documentModel.rowCount(), before);
        compare(requested.count, 0);
        tryCompare(requested, "count", 1);
        tryCompare(presented, "count", 1);
        compare(backend.documentModel.rowCount(), before + 2);
        compare(rows.count, 1);
        backend.notifyFramePresented();
        compare(presented.count, 1, "duplicate acknowledgements do not release another request");
        presented.destroy();
        requested.destroy();
        rows.destroy();
    }

    function test_printFloodPublishesOneBoundedBatch() {
        backend.clearAll();
        backend.flush();
        const spy = Qt.createQmlObject('import QtTest; SignalSpy {}', tc);
        spy.target = backend;
        spy.signalName = "rowsInserted";
        backend.setMaxLog(32);
        try {
            for (let i = 0; i < 1000; ++i) {
                backend.print("batch-" + i);
                backend.newline();
            }
            compare(backend.lineCount, 32);
            compare(backend.rowCount(), 0);
            compare(spy.count, 0);
            tryCompare(spy, "count", 1);
            compare(backend.rowCount(), 32);
            compare(backend.documentModel.rowCount(), 32);
            compare(backend.lineText(0), "batch-968");
            compare(backend.lineText(31), "batch-999");
        } finally {
            backend.setMaxLog(5000);
            spy.destroy();
        }
    }

    function test_workerPublishesWithoutPresenter() {
        const engine = consoleFixture.createThreadedScriptEngine([
            '@SYSTEM_TITLE',
            'SELECTCASE 7',
            'CASE 1 TO 9',
            'PRINTL direct',
            'CASEELSE',
            'PRINTL wrong',
            'ENDSELECT',
            'SELECTCASE 7',
            'CASE LOCAL:0++, 7',
            'PRINTFORML ordered-{LOCAL:0}',
            'ENDSELECT',
            'LOCAL:1 = 0 && LOCAL:0++',
            'PRINTFORML final-{LOCAL:0}-{LOCAL:1}-{STRLENU(TOUPPER("a中"))}',
            'WAIT'
        ].join("\n") + "\n", tc);
        verify(engine !== null);
        try {
            // No view is attached to this console. Delivery must wake QML on its own.
            const detached = engine.console;
            tryCompare(detached, "inputKind", "WAIT");
            const last = detached.lineCount - 1;
            compare(detached.lineText(last - 2), "direct");
            compare(detached.lineText(last - 1), "ordered-1");
            compare(detached.lineText(last), "final-1-0-2");
            compare(engine.publicationQueueDepth(), 0);
        } finally {
            consoleFixture.destroyThreadedEngine(engine);
            consoleFixture.loadResources();
        }
    }

    function test_workerPublishesPreparedPrintAndCaseTail() {
        const engine = consoleFixture.createThreadedScriptEngine([
            '@SYSTEM_TITLE',
            'LOCAL:0 = 3',
            'SELECTCASE LOCAL:0',
            'CASE 1, 2, 4, 5',
            'THROW unexpected prefix match',
            'CASE LOCAL:1++, 3',
            'PRINTVL 12345, "中", 67890',
            'CASEELSE',
            'THROW unexpected default',
            'ENDSELECT',
            'PRINTFORML tail-{LOCAL:1}',
            'PRINTFORMW ready-{STRLENU(TOUPPER("a中"))}'
        ].join("\n") + "\n", tc);
        verify(engine !== null);
        try {
            const detached = engine.console;
            tryCompare(detached, "waitingInput", true);
            const last = detached.lineCount - 1;
            compare(detached.lineText(last - 2), "12345中67890");
            compare(detached.lineText(last - 1), "tail-1");
            compare(detached.lineText(last), "ready-2");
            compare(engine.executionThread(), "Emuera interpreter");
        } finally {
            consoleFixture.destroyThreadedEngine(engine);
            consoleFixture.loadResources();
        }
    }

    function test_workerQueuesKeystrokesBetweenTimedFrames() {
        const engine = consoleFixture.createThreadedScriptEngine([
            '@SYSTEM_TITLE',
            'REPEAT 3',
            'TONEINPUT 1, 0, 0',
            'PRINTFORML frame-{COUNT}-{RESULT}',
            'AWAIT 450',
            'REND',
            'INPUT',
            'PRINTFORML menu-{RESULT}',
            'WAIT'
        ].join("\n") + "\n", tc);
        verify(engine !== null);
        const previous = backend;
        backend = engine.console;
        view.backend = backend;
        try {
            tryVerify(() => !backend.waitingInput && backend.acceptsTextboxInput && backend.oneInput
                            && backend.lineText(backend.lineCount - 1) === "frame-0-0");
            const field = findChild(inputBar, "consoleInputField");
            win.requestActivate();
            field.forceActiveFocus();
            tryCompare(field, "activeFocus", true);
            keyClick("4");
            keyClick("6");
            keyClick("7");   // The last key has no compatible frame to consume it.
            tryCompare(backend, "inputKind", "INPUT");
            let text = "";
            for (let row = 0; row < backend.lineCount; ++row) text += backend.lineText(row) + "\n";
            verify(text.includes("frame-1-4\n"), text);
            verify(text.includes("frame-2-6\n"), text);
            backend.queueTextboxText("8");
            tryCompare(backend, "inputKind", "WAIT");
            compare(backend.lineText(backend.lineCount - 1), "menu-8");
        } finally {
            backend = previous;
            view.backend = previous;
            consoleFixture.destroyThreadedEngine(engine);
            consoleFixture.loadResources();
        }
    }

    function test_workerQueuesButtonAcrossTimedRedraw() {
        const engine = consoleFixture.createThreadedScriptEngine([
            '@SYSTEM_TITLE',
            'REPEAT 2',
            'PRINTBUTTON "[Left]", 4',
            'PRINTL',
            'TONEINPUT 1, 0, 0',
            'PRINTFORML frame-{COUNT}-{RESULT}',
            'IF COUNT == 0',
            'AWAIT 600',
            'CLEARLINE 3',
            'ENDIF',
            'REND',
            'WAIT'
        ].join("\n") + "\n", tc);
        verify(engine !== null);
        const previous = backend;
        backend = engine.console;
        view.backend = backend;
        try {
            tryVerify(() => !backend.waitingInput && backend.acceptsTextboxInput && backend.oneInput
                            && backend.lineText(backend.lineCount - 1) === "frame-0-0");
            tryVerify(() => view.blockAt(0, 0) !== null);
            const button = view.blockAt(0, 0);
            verify(button.clickable, "The displayed timed-frame button can queue a press between waits");
            mouseClick(findChild(button, "blockButtonMouse"));
            tryCompare(backend, "inputKind", "WAIT");
            compare(backend.lineText(backend.lineCount - 1), "frame-1-4");
        } finally {
            backend = previous;
            view.backend = previous;
            consoleFixture.destroyThreadedEngine(engine);
            consoleFixture.loadResources();
        }
    }

    function test_workerOwnsTextboxAndInputMacros() {
        const engine = consoleFixture.createThreadedScriptEngine(
            "@SYSTEM_TITLE\nSETTEXTBOX \"preset\"\nPRINTL editing\nAWAIT 150\nPRINTFORML live-{GETTEXTBOX()}\nINPUTS\nPRINTFORML text-%RESULTS%\nINPUT\nPRINTFORML second-{RESULT}\nSETTEXTBOX \"discard\"\nCLEARTEXTBOX\nPRINTFORML clear-{GETTEXTBOX()}\nWAIT\n", tc);
        verify(engine !== null);
        const previous = backend;
        backend = engine.console;
        view.backend = backend;
        const ack = Qt.createQmlObject('import QtTest; SignalSpy {}', tc);
        ack.target = backend;
        ack.signalName = "framePresented";
        const config = Qt.createQmlObject('import QtTest; SignalSpy {}', tc);
        config.target = engine;
        config.signalName = "configDialogRequested";
        try {
            tryVerify(function() { return backend.lineCount >= 1; });
            const field = findChild(inputBar, "consoleInputField");
            tryCompare(field, "text", "preset");
            backend.updateTextboxText("user-edit");
            tryCompare(backend, "inputKind", "INPUTS");
            tryVerify(function() { return ack.count > 0; });
            compare(backend.lineText(1), "live-user-edit");
            field.text = "  \\  cOnFiG arg  ";
            inputBar.submit();
            tryCompare(config, "count", 1);
            compare(field.text, "");
            verify(backend.acceptsTextboxInput && backend.stringInput);

            // CONFIGURATION is script text; \\n separates two queued inputs.
            field.text = "\\CONFIGURATION\\n7";
            inputBar.submit();
            tryCompare(backend, "inputKind", "WAIT");
            let text = "";
            for (let row = 0; row < backend.lineCount; ++row) text += backend.lineText(row) + "\n";
            verify(text.includes("text-\\CONFIGURATION\n"), text);
            compare(config.count, 1);
            verify(text.indexOf("second-7") >= 0, text);
            verify(text.indexOf("clear-\n") >= 0, text);
            compare(backend.textboxText(), "");
        } finally {
            config.destroy();
            ack.destroy();
            backend = previous;
            view.backend = previous;
            consoleFixture.destroyThreadedEngine(engine);
            consoleFixture.loadResources();
        }
    }

    function test_workerPublishesSpritePixelsAndInvalidation() {
        const engine = consoleFixture.createThreadedScriptEngine(
            "@SYSTEM_TITLE\nGCREATE(7777,18,18)\nGCLEAR(7777,0xFFFF0000)\nSPRITECREATE(\"thread_pixel\",7777)\nPRINT_IMG \"thread_pixel\"\nPRINTL\nWAIT\nGDISPOSE(7777)\nPRINTL disposed\nWAIT\n", tc);
        verify(engine !== null);
        const previous = backend;
        backend = engine.console;
        view.backend = backend;
        try {
            tryCompare(backend, "inputKind", "WAIT");
            tryVerify(function() { return view.blockAt(0, 0) !== null; });
            const image = findChild(view.blockAt(0, 0), "blockImage");
            verify(image !== null);
            tryCompare(image, "status", Image.Ready);
            backend.queueAnyKey();
            tryVerify(function() { return backend.lineCount >= 2; });
            compare(backend.lineText(1), "disposed");
            tryCompare(image, "status", Image.Null);
            compare(String(image.source), "");
        } finally {
            backend = previous;
            view.backend = previous;
            consoleFixture.destroyThreadedEngine(engine);
            consoleFixture.loadResources();
        }
    }

    function test_workerAnimatesRuntimeSpriteInHtml() {
        const engine = consoleFixture.createThreadedScriptEngine([
            '@SYSTEM_TITLE',
            'GCREATE(7777, 4, 4)',
            'GCLEAR(7777, 0xFFFF0000)',
            'GCREATE(7778, 4, 4)',
            'GCLEAR(7778, 0xFF0000FF)',
            'SPRITEANIMECREATE("scene19_animation", 4, 4)',
            'SPRITEANIMEADDFRAME("scene19_animation", 7777, 0, 0, 4, 4, 0, 0, 300)',
            'SPRITEANIMEADDFRAME("scene19_animation", 7778, 0, 0, 4, 4, 0, 0, 500)',
            'SETANIMETIMER 50',
            "HTML_PRINT @\"<img src='scene19_animation' width='16px' height='16px'>\"",
            'WAIT',
            'SETANIMETIMER 0',
            'PRINTL stopped',
            'WAIT'
        ].join("\n") + "\n", tc);
        verify(engine !== null);
        const previous = backend;
        backend = engine.console;
        view.backend = backend;
        try {
            tryCompare(backend, "waitingInput", true);
            tryVerify(() => view.blockAt(0, 0) !== null);
            const block = view.blockAt(0, 0);
            const image = findChild(block, "blockImage");
            verify(image !== null);
            tryCompare(image, "status", Image.Ready);
            const point = image.mapToItem(view, image.width / 2, image.height / 2);
            const x = Math.floor(point.x), y = Math.floor(point.y);
            tryVerify(() => grabImage(view).red(x, y) === 255);
            tryVerify(() => grabImage(view).blue(x, y) === 255);
            backend.queueAnyKey();
            tryVerify(() => backend.lineText(1) === "stopped");
            const revision = block.spriteRevision;
            wait(150);
            compare(block.spriteRevision, revision);
        } finally {
            backend = previous;
            view.backend = previous;
            consoleFixture.destroyThreadedEngine(engine);
            consoleFixture.loadResources();
        }
    }

    function test_workerAnimatesCsvSpritesInQml() {
        const engine = consoleFixture.createThreadedScriptEngine(
            "@SYSTEM_TITLE\nSETANIMETIMER 20\nCBGSETSPRITE \"worker_atlas_animation\", 20, -10, -5, 120, 120\nSETIMAGELAYER \"worker_atlas_animation\", 10, 170, -10, 24, 24\nHTML_PRINT \"<img src='worker_atlas_offset' width='40px' height='50px'>\"\nWAIT\nSETANIMETIMER 0\nPRINTL stopped\nWAIT\nCBGREMOVERANGE -5, -5\nWAIT\n", tc);
        verify(engine !== null);
        const previous = backend;
        backend = engine.console;
        view.backend = backend;
        try {
            tryCompare(backend, "inputKind", "WAIT");
            tryCompare(backend, "waitingInput", true);
            const front = findChild(view, "stageImageLayer");
            tryVerify(() => findChild(front, "skImageLayerSprite") !== null);
            tryVerify(() => backend.imageLayers.length === 2);
            const sprite = findChild(front, "skImageLayerSprite");
            tryCompare(sprite, "status", Image.Ready);
            const point = sprite.mapToItem(view, 25, 25);
            const x = Math.floor(point.x), y = Math.floor(point.y);
            tryVerify(() => view.blockAt(0, 0) !== null);
            const offsetSprite = findChild(view.blockAt(0, 0), "blockImage");
            verify(offsetSprite !== null);
            tryCompare(offsetSprite, "status", Image.Ready);
            compare(offsetSprite.x, 20);
            compare(offsetSprite.y, 30);
            compare(offsetSprite.width, 10);
            compare(offsetSprite.height, 10);
            tryVerify(() => grabImage(view).red(x, y) === 255);
            tryVerify(() => grabImage(view).blue(x, y) === 255);
            backend.queueAnyKey();
            tryVerify(() => backend.lineText(1) === "stopped");
            const revision = sprite.spriteRevision;
            wait(150);
            compare(sprite.spriteRevision, revision);
            backend.queueAnyKey();
            tryVerify(() => backend.imageLayers.length === 1);
            compare(backend.imageLayers[0].depth, 10);
        } finally {
            backend = previous;
            view.backend = previous;
            consoleFixture.destroyThreadedEngine(engine);
            consoleFixture.loadResources();
        }
    }

    function test_workerDeadlineSurvivesHiddenWindow() {
        const engine = consoleFixture.createThreadedEngine(tc);
        verify(engine !== null);
        const previous = backend;
        backend = engine.console;
        view.backend = backend;
        try {
            win.visible = false;
            tryCompare(backend, "inputKind", "INPUT");
            compare(backend.lineText(1), "deadline-fired");
            verify(engine.publicationQueuePeak() <= 3);
        } finally {
            win.visible = true;
            backend = previous;
            view.backend = previous;
            consoleFixture.destroyThreadedEngine(engine);
            consoleFixture.loadResources();
        }
    }

    function test_workerThousandButtonsStayBounded() {
        const engine = consoleFixture.createThreadedScriptEngine(
            "@SYSTEM_TITLE\nREPEAT 1000\nPRINTBUTTON \"[X]\",COUNT\nREND\nPRINTL\nINPUT\nPRINTFORML chosen-{RESULT}\nWAIT\n", tc);
        verify(engine !== null);
        const previous = backend;
        backend = engine.console;
        view.backend = backend;
        try {
            tryCompare(backend, "inputKind", "INPUT");
            let buttons = 0;
            for (let row = 0; row < backend.lineCount; ++row) {
                const blocks = backend.lineBlocks(row);
                for (let i = 0; i < blocks.length; ++i) if (blocks[i].isButton) ++buttons;
            }
            compare(buttons, 1000);
            verify(engine.publicationQueuePeak() <= 3);
            backend.queueTextboxText("999");
            tryCompare(backend, "inputKind", "WAIT");
            compare(backend.lineText(backend.lineCount - 1), "chosen-999");
        } finally {
            backend = previous;
            view.backend = previous;
            consoleFixture.destroyThreadedEngine(engine);
            consoleFixture.loadResources();
        }
    }

    function test_workerTimingAndInputWithoutPresenter() {
        const engine = consoleFixture.createThreadedEngine(tc);
        verify(engine !== null);
        try {
            const output = engine.console;
            compare(output.framePacingAttached, false);
            tryCompare(output, "inputKind", "INPUT");
            compare(output.lineText(0), "ready");
            compare(output.lineText(1), "deadline-fired");
            compare(engine.executionThread(), "Emuera interpreter");
            output.submitIntegerText("0073");
            tryVerify(function() { return output.lineCount >= 4; });
            compare(output.lineText(2), "0073");
            compare(output.lineText(3), "echo-73");
            tryCompare(output, "inputKind", "WAIT");
            verify(engine.publicationQueuePeak() <= 3);
        } finally {
            consoleFixture.destroyThreadedEngine(engine);
            consoleFixture.loadResources();
        }
    }

    function test_oneInputSubmitsOnFirstCharacter() {
        const spy = Qt.createQmlObject('import QtTest 1.0; SignalSpy {}', tc);
        spy.target = backend;
        spy.signalName = "inputSubmitted";
        const field = findChild(inputBar, "consoleInputField");
        win.requestActivate();
        tryCompare(win, "active", true);

        consoleFixture.request(backend, "TONEINPUT");
        tryCompare(field, "visible", true);
        field.forceActiveFocus();
        tryCompare(field, "activeFocus", true);

        keyClick("7");
        tryCompare(spy, "count", 1, 5000, "收到第 1 个字符就提交");
        compare(spy.signalArguments[0][0], 7);
        compare(field.text, "", "单字符提交在发送信号前清空输入栏");
        // Model a following wait without an engine receiver.
        consoleFixture.finishInput(backend);
        consoleFixture.request(backend, "TONEINPUT");
        compare(field.text, "", "下一次等待开始时清空输入栏");
        spy.destroy();
    }

    // 字符串型 ONEINPUT（ONEINPUTS / TONEINPUTS）同为单字符即时提交
    function test_oneInputStringSubmitsOnFirstCharacter() {
        const spy = Qt.createQmlObject('import QtTest 1.0; SignalSpy {}', tc);
        spy.target = backend;
        spy.signalName = "inputSubmittedString";
        const field = findChild(inputBar, "consoleInputField");
        win.requestActivate();
        tryCompare(win, "active", true);

        consoleFixture.request(backend, "TONEINPUTS");
        tryCompare(field, "visible", true);
        field.forceActiveFocus();
        tryCompare(field, "activeFocus", true);

        keyClick("a");
        tryCompare(spy, "count", 1, 5000, "字符串型 OneInput 也是单字符即时提交");
        compare(spy.signalArguments[0][0], "a");
        spy.destroy();
    }

    // 普通输入（TINPUT/INPUT）必须回车：单字符不得提前提交
    function test_normalInputWaitsForEnter() {
        const spy = Qt.createQmlObject('import QtTest 1.0; SignalSpy {}', tc);
        spy.target = backend;
        spy.signalName = "inputSubmitted";
        const field = findChild(inputBar, "consoleInputField");
        win.requestActivate();
        tryCompare(win, "active", true);

        consoleFixture.request(backend, "TINPUT");
        tryCompare(field, "visible", true);
        field.forceActiveFocus();
        tryCompare(field, "activeFocus", true);

        keyClick("7");
        compare(spy.count, 0, "普通输入打完字符不能即时提交");
        keyClick(Qt.Key_Return);
        tryCompare(spy, "count", 1, 5000, "回车才提交");
        compare(spy.signalArguments[0][0], 7);
        spy.destroy();
    }

    function test_mouseBlankInput_data() {
        return [
            {tag: "string", kind: "INPUTS", button: Qt.RightButton, number: 2},
            {tag: "integer", kind: "INPUT", button: Qt.MiddleButton, number: 3},
            {tag: "timed-integer", kind: "TINPUT", button: Qt.LeftButton, number: 1},
            {tag: "timed-string", kind: "TINPUTS", button: Qt.RightButton, number: 2},
            {tag: "timed-one-integer", kind: "TONEINPUT", button: Qt.MiddleButton, number: 3},
            {tag: "timed-one-string", kind: "TONEINPUTS", button: Qt.LeftButton, number: 1}
        ];
    }

    function test_mouseBlankInput(data) {
        const engine = consoleFixture.createMouseInputEngine(data.kind, tc);
        verify(engine !== null);
        const previous = backend;
        backend = engine.console;
        view.backend = backend;
        try {
            backend.flush(); view.syncView();
            const cancel = Qt.createQmlObject('import QtTest; SignalSpy {}', tc);
            cancel.target = backend;
            cancel.signalName = "timedWaitCancelRequested";
            const submitted = Qt.createQmlObject('import QtTest; SignalSpy {}', tc);
            submitted.target = backend;
            const stringInput = data.kind.endsWith("S");
            submitted.signalName = stringInput ? "inputSubmittedString" : "inputSubmitted";
            // Empty canvas below the button; dispatch to the real window scene.
            mouseClick(view, 260, 120, data.button, Qt.ShiftModifier);
            tryCompare(cancel, "count", 1, 5000, "blank click cancels the old timed wait");
            compare(engine.variableStorage.getResult(1), data.number);
            compare(engine.variableStorage.getResult(2), 65536);
            compare(consoleFixture.resultString(engine, 1), "");
            compare(submitted.count, stringInput ? 1 : 0);
            if (stringInput) {
                compare(submitted.signalArguments[0][0], "");
                compare(backend.inputKind, "WAIT");
                const result = engine.variableStorage.getResult(0);
                mouseClick(view, 260, 120);
                compare(engine.variableStorage.getResult(0), result, "WAIT preserves RESULT");
                compare(engine.variableStorage.getResult(1), data.number, "WAIT does not write mouse slots");
            } else {
                wait(120); // beyond TINPUT's original 60ms deadline
                compare(backend.inputKind, data.kind, "integer blank click keeps waiting without timeout");
                compare(submitted.count, 0);
            }
            cancel.destroy();
            submitted.destroy();
        } finally {
            backend = previous;
            view.backend = previous;
            engine.destroy();
        }
    }

    function test_blankCancelDoesNotCancelNextTimedWait_data() {
        return [
            {tag: "ordinary-string", kind: "INPUTS"},
            {tag: "timed-string", kind: "TINPUTS"},
            {tag: "timed-one-string", kind: "TONEINPUTS"}
        ];
    }

    function test_blankCancelDoesNotCancelNextTimedWait(data) {
        const engine = consoleFixture.createMouseInputSequence(
            data.kind, 'TINPUT 90,9,0,""', tc);
        verify(engine !== null);
        const previous = backend;
        backend = engine.console;
        view.backend = backend;
        const cancel = Qt.createQmlObject('import QtTest; SignalSpy {}', tc);
        cancel.target = backend;
        cancel.signalName = "timedWaitCancelRequested";
        try {
            backend.flush(); view.syncView();
            mouseClick(view, 260, 120);
            tryCompare(cancel, "count", 1);
            compare(backend.inputKind, "TINPUT", "synchronous resume starts the next wait");
            compare(backend.mouseInputEnabled, false, "omitted Mouse resets the previous flag");
            mouseClick(view, 260, 120);
            compare(cancel.count, 1, "next wait with omitted Mouse ignores blank clicks");
            tryCompare(backend, "inputKind", "WAIT");
            compare(engine.variableStorage.getResult(0), 9, "next timer still delivers its default");
        } finally {
            cancel.destroy();
            backend = previous;
            view.backend = previous;
            engine.destroy();
        }
    }

    function test_timedMouseOptionIsFifthField_data() {
        const rows = [];
        for (const kind of ["TINPUT", "TINPUTS", "TONEINPUT", "TONEINPUTS"]) {
            const def = kind.endsWith("S") ? '"next"' : "9";
            for (const option of ["omitted", "0", "1", "2", "-1", "empty-middle"]) {
                const suffix = option === "omitted" ? ',0,""'
                    : option === "empty-middle" ? ',,,1' : ',0,"",' + option;
                rows.push({tag: kind + "-" + option, kind: kind,
                    next: kind + " 90," + def + suffix,
                    enabled: option === "1" || option === "empty-middle"});
            }
        }
        return rows;
    }

    function test_timedMouseOptionIsFifthField(data) {
        // The first wait enables Mouse; the next must read its own option.
        const engine = consoleFixture.createMouseInputSequence("INPUTS", data.next, tc);
        verify(engine !== null);
        const previous = backend;
        backend = engine.console;
        view.backend = backend;
        const cancel = Qt.createQmlObject('import QtTest; SignalSpy {}', tc);
        cancel.target = backend;
        cancel.signalName = "timedWaitCancelRequested";
        try {
            backend.flush(); view.syncView();
            mouseClick(view, 260, 120);
            tryCompare(backend, "inputKind", data.kind);
            compare(backend.mouseInputEnabled, data.enabled, "fifth field uses C# ==1 contract");
            mouseClick(view, 260, 120);
            if (data.enabled)
                tryCompare(cancel, "count", 2);
            else
                wait(1);
            compare(cancel.count, data.enabled ? 2 : 1,
                "only the enabled next wait accepts a real blank click");
        } finally {
            cancel.destroy();
            backend = previous;
            view.backend = previous;
            engine.destroy();
        }
    }

    function test_mouseBlankEmptyDocumentAndDrag() {
        const submitted = Qt.createQmlObject('import QtTest; SignalSpy {}', tc);
        submitted.target = backend;
        submitted.signalName = "inputSubmittedString";
        consoleFixture.requestMouse(backend, "INPUTS");
        mouseClick(view, 260, 120);
        tryCompare(submitted, "count", 1, 5000, "empty document also accepts blank input");
        consoleFixture.finishInput(backend);
        printLines(80);
        consoleFixture.requestMouse(backend, "INPUTS");
        const list = findChild(view, "consoleListView");
        wait(1);
        const before = list.contentY;
        mouseDrag(view, 260, 35, 0, 110);
        wait(20);
        compare(submitted.count, 1, "scroll drag must not submit blank input");
        verify(list.contentY < before, "ListView retains the drag gesture");
        list.cancelFlick();
        submitted.destroy();
    }

    function test_textboxEditingAndNextWait() {
        const field = findChild(inputBar, "consoleInputField");
        win.requestActivate();
        tryCompare(win, "active", true);
        backend.setTextboxText("abc");
        consoleFixture.request(backend, "INPUTS");
        compare(field.text, "abc", "script preset survives wait entry");
        field.forceActiveFocus();
        field.selectAll();
        keyClick("x"); keyClick("y"); keyClick("z");
        compare(backend.textboxText(), "xyz", "GETTEXTBOX sees real user edits");
        keyClick(Qt.Key_Return);
        tryCompare(field, "text", "");
        compare(backend.textboxText(), "", "C# updateInputs clears before resume");
        consoleFixture.finishInput(backend);
        consoleFixture.request(backend, "INPUTS");
        compare(field.text, "", "next wait retains the cleared textbox");
        compare(backend.textboxText(), "");
        backend.setTextboxText("preset");
        consoleFixture.finishInput(backend);
        consoleFixture.request(backend, "INPUTS");
        compare(field.text, "preset");
        consoleFixture.clearTextbox(backend);
        compare(field.text, "");
        compare(backend.textboxText(), "", "CLEARTEXTBOX updates GETTEXTBOX");
    }

    function test_textboxOneInputSyncDoesNotReenter() {
        const field = findChild(inputBar, "consoleInputField");
        const submitted = Qt.createQmlObject('import QtTest; SignalSpy {}', tc);
        submitted.target = backend;
        submitted.signalName = "inputSubmittedString";
        win.requestActivate();
        tryCompare(win, "active", true);
        backend.setTextboxText("a");
        consoleFixture.request(backend, "ONEINPUTS");
        compare(submitted.count, 0, "script preset is not a user edit");
        field.forceActiveFocus();
        field.cursorPosition = field.text.length;
        function next() {
            consoleFixture.finishInput(backend);
            consoleFixture.request(backend, "ONEINPUTS");
        }
        backend.inputSubmittedString.connect(next);
        try {
            keyClick("b");
            tryCompare(submitted, "count", 1, 5000, "one edit submits exactly once across synchronous next wait");
            compare(submitted.signalArguments[0][0], "b");
            compare(field.text, "");
            compare(backend.textboxText(), "");
            keyClick("c");
            tryCompare(submitted, "count", 2);
            compare(submitted.signalArguments[1][0], "c");
        } finally {
            backend.inputSubmittedString.disconnect(next);
            submitted.destroy();
        }
    }

    // Clearing after signal delivery would erase SETTEXTBOX in a synchronous
    // next wait. Both the engine and standalone backend must preserve it.
    function test_submitPreservesSynchronousNextTextbox() {
        const field = findChild(inputBar, "consoleInputField");
        function next() {
            consoleFixture.finishInputCommitted(backend);
            backend.setTextboxText("next preset");
            consoleFixture.request(backend, "INPUTS");
        }
        consoleFixture.request(backend, "INPUTS");
        backend.inputSubmittedString.connect(next);
        try {
            backend.submitStringText("first");
            compare(field.text, "next preset");
            compare(backend.textboxText(), "next preset");
        } finally {
            backend.inputSubmittedString.disconnect(next);
        }
    }

    function test_primitiveMouseAndKey() {
        const spy = Qt.createQmlObject('import QtTest 1.0; SignalSpy {}', tc);
        spy.target = backend;
        spy.signalName = "mouseKeySubmitted";
        consoleFixture.request(backend, "INPUTMOUSEKEY");
        verify(backend.primitiveInput);
        verify(!backend.acceptsTextboxInput);
        const mouse = findChild(view, "primitiveMouse");
        mouseClick(mouse, 12, 15, Qt.LeftButton);
        tryCompare(spy, "count", 1);
        compare(spy.signalArguments[0][0], 1);
        compare(spy.signalArguments[0][1], 1048576);
        compare(spy.signalArguments[0][2], 12);
        // C#：clientPoint.Y = point.Y - ClientHeight，ClientHeight 是
        // MainPicBox.Height = 舞台高 - 一行（最底一行是输入框），不是整个舞台。
        compare(spy.signalArguments[0][3], 15 - view.stageCanvasHeight);
        consoleFixture.request(backend, "INPUTMOUSEKEY");
        win.requestActivate();
        tryCompare(win, "active", true);
        mouse.parent.forceActiveFocus();
        tryCompare(mouse.parent, "activeFocus", true);
        consoleFixture.pressLeft(mouse);
        tryCompare(spy, "count", 2);
        compare(spy.signalArguments[1][0], 3);
        compare(spy.signalArguments[1][1], 37);
        spy.destroy();
    }

    // 历史满（MaxLog）时头部逐行裁剪也在改 contentY —— 每次刷新照样停在末尾。
    function test_followsTailWhileTrimming() {
        const lv = findChild(view, "consoleListView");
        backend.setMaxLog(30);          // <= kTrimBatch：溢出即逐行裁头部
        backend.clearAll();
        for (let i = 0; i < 80; ++i) {
            backend.print("L" + i);
            backend.newline();
            backend.flush();
            wait(1);
            // 坐标系：Flickable 的 contentY 相对 contentItem 顶端，而 ListView
            // 的 contentHeight 相对「模型原点」；头部委托被 cacheBuffer 释放后
            // originY 会带走一段偏移（格高为非整数时是亚像素量，本例 -1.1px）。
            // 判「在末尾」必须把 originY 补回去（与 Console.qml 的 atTail 同式）。
            verify(lv.contentY - lv.originY + lv.height >= lv.contentHeight - 1,
                   "第 " + i + " 行刷新后仍停在末尾（contentY=" + lv.contentY
                   + " originY=" + lv.originY + " contentHeight=" + lv.contentHeight + "）");
        }
        verify(lv.atTail, "头部裁剪没有打断跟随");
        backend.setMaxLog(5000);
    }

    // 每次刷新（flush 发布新行）之后都停在末尾：最新行在视口里，而不是每次
    // 差最新那一行（ListView::forceLayout 之后再 positionViewAtEnd）。
    // 走真实路径：只 flush，不手动 syncView，等 Qt.callLater 的锚底跑完。
    function test_followsTailOnEveryFlush() {
        const lv = findChild(view, "consoleListView");
        verify(lv !== null, "ListView 已创建");
        backend.clearAll();
        view.syncView();

        const n = 60;   // 远超一屏
        for (let i = 0; i < n; ++i) {
            backend.print("L" + i);
            backend.newline();
            backend.flush();
            wait(1);    // 事件循环：Qt.callLater(scrollToTail)
            // 同上：contentHeight 相对模型原点，contentY 相对 contentItem，
            // 两者之间差一个 originY（头部委托释放后非零）。
            verify(lv.contentY - lv.originY + lv.height >= lv.contentHeight - 1,
                   "第 " + i + " 次刷新后停在末尾（contentY=" + lv.contentY
                   + " originY=" + lv.originY + " contentHeight=" + lv.contentHeight + "）");
        }

        compare(view.rowCount, n, "模型行数");
        const last = view.lineItem(n - 1);
        verify(last !== null, "最新行委托已创建");
        const top = last.y - lv.contentY;
        verify(top >= 0 && top + view.cellHeight <= lv.height + 1,
               "最新行落在视口内（top=" + top + " viewport=" + lv.height + "）");

        // 用户上滚 = 履历（回看）状态；但下一次输出（C# verticalScrollBarUpdate
        // 的 move > 0）立刻贴回最新行 —— C# 没有「上滚就退出跟随」的粘滞开关。
        mouseDrag(lv, lv.width / 2, lv.height / 2, 0, 60,
                  Qt.LeftButton, Qt.NoModifier, 200);
        tryCompare(lv, "moving", false);
        verify(lv.contentY + lv.height < lv.contentHeight - 1, "上滚后离开末尾");
        verify(!lv.atTail, "上滚 = 履历（isBacklog）状态");

        backend.print("L" + n);
        backend.newline(); backend.flush(); wait(1);
        verify(lv.contentY - lv.originY + lv.height >= lv.contentHeight - 1,
               "新行一来即贴回最新行（contentY=" + lv.contentY
               + " originY=" + lv.originY + "）");
        verify(lv.atTail, "回到末尾");

        // 菜单/C++ 的「滚动到底部」（requestScrollToBottom）同样贴底
        backend.print("L" + (n + 1));
        backend.newline(); backend.flush(); wait(1);
        backend.requestScrollBy(3);               // D-Bus/菜单滚动：向上 3 行
        verify(lv.contentY + lv.height < lv.contentHeight - 1, "向上滚动后离开末尾");
        backend.requestScrollToBottom(); wait(1);
        verify(lv.contentY - lv.originY + lv.height >= lv.contentHeight - 1,
               "滚动到底部请求生效（contentY=" + lv.contentY + " originY=" + lv.originY + "）");
        verify(lv.atTail, "回到末尾");
    }

    function test_clothes71HtmlReplayImage() {
        consoleFixture.makePointerImage();
        consoleFixture.redraw(backend, 0);
        consoleFixture.printHtml(backend,
            "<p align='left'><nobr><img src='pointer_blue' width='32px' height='16px'></nobr></p>");
        let html = backend.htmlPrintedStr(0);
        verify(html.indexOf("pointer_blue") >= 0);
        backend.clearLines(1);
        backend.print("CLO71_MENU"); backend.newline();
        let menu = backend.htmlPrintedStr(0)
            .replace("<p align='left'><nobr>", "<nonbutton pos='0'>")
            .replace("</nobr>", "</nonbutton></nobr>");
        backend.clearLines(1);
        consoleFixture.printHtml(backend, html.replace("</nobr></p>", "") + menu);
        consoleFixture.redraw(backend, 1);
        view.syncView();
        tryVerify(function() { return view.blockAt(0, 0) !== null; });
        const image = findChild(view.blockAt(0, 0), "blockImage");
        verify(image !== null);
        tryCompare(image, "status", Image.Ready);
        compare(image.width, 32);
        compare(image.height, 16);
        compare(consoleFixture.imagePixelColor("pointer_blue"), "#ff0000ff");
        verify(backend.htmlPrintedStr(0).indexOf("CLO71_MENU") >= 0);
    }

    function test_spriteSourceDisposeRecreate_data() {
        return [{ tag: "printImage", html: false }, { tag: "printHtml", html: true }];
    }

    // Exercise the real store -> console publication -> QML reload path. Keep the
    // same delegate and URL throughout; rebuilding the view would hide a missing
    // spriteImagesChanged connection. Exercise case-insensitive ERB names too.
    function test_spriteSourceDisposeRecreate(data) {
        const sprite = data.html ? "pointer_blue" : "POINTER_BLUE";
        const dirtyName = sprite.toUpperCase();
        const changed = Qt.createQmlObject('import QtTest; SignalSpy {}', tc);
        changed.target = backend;
        changed.signalName = "spriteImagesChanged";
        verify(changed.valid);
        try {
            consoleFixture.redraw(backend, 0);
            consoleFixture.makePointerImage();
            if (data.html)
                consoleFixture.printHtml(backend,
                    "<img src='" + sprite + "' width='32px' height='16px'>");
            else
                backend.printImage(sprite, 200, 100);
            backend.newline();
            backend.flush();
            consoleFixture.redraw(backend, 2);
            view.syncView();
            tryVerify(function() { return view.blockAt(0, 0) !== null; });
            const block = view.blockAt(0, 0);
            const image = findChild(block, "blockImage");
            verify(image !== null);
            tryCompare(image, "status", Image.Ready);
            compare(consoleFixture.imagePixelColor(sprite), "#ff0000ff");
            const source = String(image.source);
            changed.clear();

            verify(consoleFixture.disposePointerImageSource());
            verify(!consoleFixture.hasImage(sprite), "disposed G cannot fall back to pinned blue pixels");
            backend.flush();
            compare(changed.count, 0, "REDRAW 0 defers sprite publication");
            compare(image.status, Image.Ready, "current frame survives until explicit publication");
            consoleFixture.redraw(backend, 2);
            tryCompare(changed, "count", 1);
            verify(changed.signalArguments[0][0].indexOf(dirtyName) >= 0);
            tryCompare(image, "status", Image.Null);
            compare(String(image.source), "", "disposed source is not requested");
            changed.clear();

            // Publish GCREATE alone before painting, so GCLEAR cannot mask a
            // missing creation notification. The original SpriteG revives.
            verify(consoleFixture.createPointerImageSource());
            backend.flush();
            compare(changed.count, 0);
            consoleFixture.redraw(backend, 2);
            tryCompare(changed, "count", 1);
            verify(changed.signalArguments[0][0].indexOf(dirtyName) >= 0);
            tryCompare(image, "status", Image.Ready);
            compare(consoleFixture.imagePixelColor(sprite), "#00000000");
            changed.clear();

            verify(consoleFixture.fillPointerImageSource("#ff0000"));
            backend.flush();
            compare(changed.count, 0);
            consoleFixture.redraw(backend, 2);
            tryCompare(changed, "count", 1);
            verify(changed.signalArguments[0][0].indexOf(dirtyName) >= 0);
            tryCompare(image, "status", Image.Ready);
            compare(consoleFixture.imagePixelColor(sprite), "#ffff0000", "recreated source supplies fresh pixels");
            compare(view.blockAt(0, 0), block, "publication keeps the original delegate");
            compare(findChild(block, "blockImage"), image);
            compare(String(image.source), source);
        } finally {
            changed.destroy();
            backend.clearAll();
            consoleFixture.disposePointerImageSource(true);
        }
    }

    // ---------------------------------------------------------------------
    // 运行期精灵「像素变了就重取」的接线（FL3.8 合成像 FACE_*）。
    //
    // provider 侧每次现读源 G 的最新像素，但 QQuickImageProvider 文档写明
    // 「同一个 image:// URL 命中缓存后不再回调 provider」——URL 不变，Image
    // 就不会再问。Image 没有 invalidate API，唯一手段是让 source 变一次。
    //
    // 曾经的写法是 `imageItem.source = ""` 再在 Qt.callLater 里用 Qt.binding
    // 还原：卸载后 delegate 被模型刷新销毁 → 还原永不发生，合成像整块空白。
    // 这里锁住新语义：source 的绑定**始终有效**，卸载只是一个布尔量的中间态，
    // 翻回去时不需要任何人重新赋值。
    function test_spriteImageReloadKeepsSourceBound() {
        const blockComp = Qt.createComponent(
            "file://" + consoleQmlPath.replace("Console.qml", "ConsoleBlock.qml"));
        verify(blockComp.status === Component.Ready, blockComp.errorString());
        const blk = blockComp.createObject(host, {
            "blockData": ({ spanKind: ConsoleBackend.ImageSpan, text: "offset_atlas", col: 0, row: 0,
                            cols: 1, rows: 1, pxLeft: 0, pxTop: 0,
                            pxWidth: 200, pxHeight: 200 }),
            "cellWidth": 7, "columnWidthPx": 7, "cellHeight": 20, "fontSize": 14
        });
        verify(blk !== null, "ConsoleBlock.qml 创建失败");

        let img = null;
        for (let i = 0; i < blk.children.length; ++i) {
            if (blk.children[i].objectName === "blockImage")
                img = blk.children[i];
        }
        verify(img !== null, "找到 blockImage");
        compare(String(img.source), "image://emuera/offset_atlas", "初次绑定到资源名");
        verify(img.cache === false, "cache:false —— 重取才会真的回调 provider");

        blk.imagesUnloaded = true;
        compare(String(img.source), "", "卸载态：source 为空（一次真正的免缓存重取）");
        blk.imagesUnloaded = false;
        compare(String(img.source), "image://emuera/offset_atlas",
                "翻回来即恢复：绑定没被打断，不依赖任何回调再赋值");

        // 资源名换了也要跟着变（绑定没被 source="" 打断的反证）
        blk.blockData = { spanKind: ConsoleBackend.ImageSpan, text: "transparent", col: 0, row: 0,
                          cols: 1, rows: 1, pxLeft: 0, pxTop: 0,
                          pxWidth: 200, pxHeight: 200 };
        compare(String(img.source), "image://emuera/transparent", "换名跟随");
        blk.destroy();
    }

}
