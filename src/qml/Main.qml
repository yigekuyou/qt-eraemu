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
// Qt 文档（qmllint / ComponentBehavior: Bound）：Loader 的 sourceComponent（桌面
// 菜单栏）就是一个嵌套组件，里面引用本文件的 Action id（actOpen…）在 Bound 下
// 改为编译期绑定；不再依赖动态作用域。
pragma ComponentBehavior: Bound

// 自导入：本文件属于 io.yigekuoyou.appemuera，而 QML 文件放在 src/qml/（与模块
// URI 的目录结构不一致）——隐式导入对 qmllint/qmlls 不可见，显式写出来后
// WindowController / TrayController 这类「同模块 C++ 注册类型」才可被静态解析。
// Qt 文档《Best Practices》：QML 文件应与 qt_add_qml_module 的 CMakeLists 同目录，
// 否则隐式导入与模块归属对不上；这里用显式导入消除该差异（运行期是同一模块，无副作用）。
import io.yigekuoyou.appemuera

import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import io.yigekuoyou.eraengine

// ---------------------------------------------------------------------------
// 主窗口（界面 GUI 的装配点）
//
//   * EraEngine 单例 + GuiManager（设置）+ ConsoleBackend（控制台数据）；
//   * 菜单：文件 / 编辑 / 视图 / 帮助（对齐 C# MainWindow 的 ToolStrip）；
//     平台差异：桌面用 QtQuick.Controls MenuBar（Linux=KDE/Kirigami 风格、
//     Windows=系统默认、macOS=系统风格），macOS 另建 Qt.labs.platform 原生
//     菜单栏挂系统菜单栏 / Linux 全局菜单（NativeMenuBar.qml），Android 用工具栏 + 弹出菜单；
//   * 窗口几何/模式（窗口化/全屏/无边框全屏）由 C++ WindowController 直控，
//     QML 不再绑定 width/height/visibility；
//   * 后台托盘由 C++ TrayController 提供（关闭可隐藏到托盘常驻）；
//   * 对话框：目录选择 / 保存日志 / 设置 / 关于；
//   * 窗口标题、字体、颜色全部来自 GuiManager（可在设置里改、可持久化）。
// ---------------------------------------------------------------------------
ApplicationWindow {
    id: mainWindow

    visible: true
    title: eraEngine.gui.windowTitle || qsTr("Emuera 引擎")
    color: eraEngine.gui.backColor

    // 平台差异总开关：移动端没有菜单栏/托盘/F11，走触屏适配
    readonly property bool isMobile: Qt.platform.os === "android" || Qt.platform.os === "ios"
    readonly property bool isAndroid: Qt.platform.os === "android"
    // 原生菜单栏：macOS 总是走系统菜单栏；Linux 由 C++ 的**能力判定**决定
    // （平台提供 QPlatformMenuBar 且 D-Bus 有全局菜单宿主，见
    // WindowController::hasGlobalMenuBar），否则窗口内 MenuBar。
    // 注意：这里只回答「可以用原生菜单栏吗」，创建时机还要等窗口 visible
    // （见 maybeCreateNativeMenuBar）——offscreen/minimal/vnc 平台没有原生
    // 菜单接口，旧实现直接 createObject 会在 setInitialProperty 里段错误。
    readonly property bool useNativeMenuBar: Qt.platform.os === "macos"
                                             || (Qt.platform.os === "linux"
                                                 && windowController.hasGlobalMenuBar())
    property bool nativeMenuCreated: false
    function maybeCreateNativeMenuBar(): void {
        if (nativeMenuCreated || !useNativeMenuBar || isMobile)
            return;
        // Qt.labs.platform 的菜单栏要挂到已存在的原生窗口上；窗口还没显示时
        // 创建会拿到空的 platform menu bar（这正是无头平台崩溃的触发点）。
        if (!mainWindow.visible)
            return;
        nativeMenuCreated = true;
        const comp = Qt.createComponent(Qt.resolvedUrl("NativeMenuBar.qml"));
        if (comp.status === Component.Error) {
            console.error("加载 NativeMenuBar 失败:", comp.errorString());
            return;
        }
        const obj = comp.createObject(mainWindow, { window: mainWindow, actions: mainWindow.menuActions });
        if (!obj)
            console.error("创建 NativeMenuBar 失败:", comp.errorString());
    }
    onVisibleChanged: maybeCreateNativeMenuBar()

    // 引擎单例（QML 中实例化；也可作为 qmlRegisterSingletonInstance 注入）
    ThreadedEraEngine {
        id: eraEngine
        // 脚本 QUIT（C# 侧等价关闭游戏窗口）—— 卸载当前游戏并释放内存，
        // 回到「未装载」状态（应用常驻，可重新打开目录）
        onQuitRequested: eraEngine.closeGame()
    }

    // ---- 窗口几何/模式：C++ 直控 ----
    // 尺寸来源（GuiManager 的 config/设置）变化时由 WindowController 直接
    // 改变窗口大小（含屏幕钳制、sizableWindow=false 锁死尺寸、启动最大化）；
    // 全屏(F11)/无边框全屏/窗口化也在那边管理。这里只负责把窗口交给它。
    WindowController {
        id: windowController
        window: mainWindow
        gui: eraEngine.gui
    }

    // ---- 后台托盘 ----
    // available=false（Android/iOS 或无托盘的桌面环境）时 enabled 自动无效，
    // C++ 侧不会创建图标。信号全部由窗口侧处理：窗口归 QML 所有。
    TrayController {
        id: tray
        tooltip: mainWindow.title
        onShowWindowRequested: {
            mainWindow.show();
            mainWindow.raise();
            mainWindow.requestActivate();
        }
        onHideWindowRequested: mainWindow.hide()
        onQuitRequested: Qt.quit()
    }
    // 托盘菜单勾选「关闭时隐藏到托盘」后：关闭 = 退到后台常驻（吞掉 close）
    onClosing: function(close) {
        if (tray.enabled && tray.closeToTray) {
            close.accepted = false;
            mainWindow.hide();   // 退到托盘常驻（hide 不触发 quitOnLastWindowClosed）
        }
    }

    // D-Bus /debug saveScreenshot(path)：QML 自己抓取渲染结果存盘。
    // 桌面截屏工具抓不到 QML 场景（合成窗口可能拿到空帧），渲染自检必须
    // 走 Item.grabToImage —— Qt 文档：grabToImage(cb) 异步渲染该 Item 子树，
    // 回调里的 ItemGrabResult.saveToFile(path) 落盘。
    Connections {
        target: eraEngine
        function onScreenshotRequested(path) {
            mainWindow.contentItem.grabToImage(function(result) {
                if (!result.saveToFile(path))
                    console.warn("saveScreenshot: 保存失败 " + path);
            });
        }
    }

    // ------------------------------------------------------------------
    // 每帧抓取渲染（D-Bus /debug startFrameCapture|stopFrameCapture）
    //
    // Qt 文档（Item::grabToImage / ItemGrabResult）：grabToImage(cb) **异步**把该
    // Item 子树渲染进离屏并回调，回调里 ItemGrabResult.saveToFile(path) 落盘 ——
    // 桌面截屏工具抓不到 QML 合成内容，这是「渲染结果」的唯一可靠来源
    // （QQuickWindow::grabWindow 走的是另一条同步路径，见 EraDBusDebug）。
    //
    // 「每帧」= 引擎每产生一次新画面（ConsoleBackend::generationChanged）抓一张：
    // 画面刷新与渲染抓取一一对应，才能定位「点按钮后画面没刷新」这类回归。
    // 上一张尚未落盘时只记一个「待抓」标记（合并到最新一帧），避免逐帧堆积。
    // ------------------------------------------------------------------
    property bool frameCaptureOn: false
    property string frameCapturePrefix: ""
    property int frameCaptureLimit: 0        // <=0 = 不限，靠 stopFrameCapture 停
    property int frameCaptureSaved: 0
    property bool frameCaptureBusy: false
    property bool frameCaptureQueued: false

    function frameCaptureStart(prefix: string, limit: int): void {
        frameCapturePrefix = prefix;
        frameCaptureLimit = limit;
        frameCaptureSaved = 0;
        frameCaptureBusy = false;
        frameCaptureQueued = false;
        frameCaptureOn = true;
        // 先把「当前这一帧」抓下来，再随 generationChanged 逐帧抓
        Qt.callLater(mainWindow.frameCaptureGrab);
    }
    function frameCaptureStop(): void {
        if (!frameCaptureOn)
            return;
        frameCaptureOn = false;
        frameCaptureBusy = false;
        frameCaptureQueued = false;
        console.log("frameCapture: 共保存 " + frameCaptureSaved + " 帧 -> "
                    + frameCapturePrefix + "NNNNN.png");
    }
    function frameCaptureGrab(): void {
        if (!frameCaptureOn)
            return;
        if (frameCaptureBusy) {      // 上一帧还没落盘 -> 合并到最新一帧
            frameCaptureQueued = true;
            return;
        }
        frameCaptureBusy = true;
        const path = frameCapturePrefix
                   + String(frameCaptureSaved).padStart(5, "0") + ".png";
        // 抓渲染层（eraRender），与 saveScreenshot 的整窗抓取区分开
        eraRender.grabToImage(function(result) {
            if (!result.saveToFile(path))
                console.warn("frameCapture: 保存失败 " + path);
            ++frameCaptureSaved;
            frameCaptureBusy = false;
            if (frameCaptureLimit > 0 && frameCaptureSaved >= frameCaptureLimit) {
                mainWindow.frameCaptureStop();
                return;
            }
            if (frameCaptureQueued) {
                frameCaptureQueued = false;
                mainWindow.frameCaptureGrab();
            }
        });
    }

    Connections {
        target: eraEngine
        function onFrameCaptureRequested(prefix, limit) {
            mainWindow.frameCaptureStart(prefix, limit);
        }
        function onFrameCaptureStopRequested() {
            mainWindow.frameCaptureStop();
        }
    }
    // 引擎每推进一次画面状态（ConsoleBackend::generation 自增 -> generationChanged）
    // = 一次新画面 -> 抓一张。
    // 说明：这里以前接的是 `windowChanged`，但 ConsoleBackend 从来没有这个信号
    // （Qt 运行期会报 “no signal of the target matches the name”），于是「每帧抓取」
    // 实际只在起始抓了一张。generation 是引擎自己的画面/状态版本号（QML 侧同样用它
    // 判定区块可点击性是否失效），拿它当「画面变了」的触发点与语义一致。
    Connections {
        target: eraEngine.console
        function onGenerationChanged() {
            if (mainWindow.frameCaptureOn)
                mainWindow.frameCaptureGrab();
        }
    }

    // ---- 对话框 ----
    // 原生文件对话框（平台对话框，常驻即可）
    GameLibrary {
        id: gameLibrary
        onErrorChanged: {
            if (mainWindow.isAndroid && error !== "" && !gamePicker.visible)
                gamePicker.open();
        }
        onGameReady: function(path) {
            mainWindow.startGameLoad(path);
        }
    }
    FolderDialog {
        id: folderDialog
        title: mainWindow.isAndroid ? qsTr("设置游戏扫描目录（eraemu）") : qsTr("选择游戏目录")
        currentFolder: mainWindow.isAndroid ? gameLibrary.scanRoot
                                        : "file://" + eraEngine.gui.startDirectory
        onAccepted: {
            if (mainWindow.isAndroid)
                gameLibrary.scanRoot = selectedFolder;
            else
                mainWindow.startGameLoad(selectedFolder);
        }
    }
    Dialog {
        id: gamePicker
        parent: Overlay.overlay
        modal: true
        title: qsTr("选择游戏")
        anchors.centerIn: parent
        width: Math.min(parent.width - 32, 560)
        height: Math.min(parent.height - 32, 400)
        onOpened: {
            gameLibrary.refresh();
            if (gameLibrary.scanRoot === "")
                folderDialog.open();
        }
        contentItem: ColumnLayout {
            Label {
                Layout.fillWidth: true
                text: gameLibrary.error || (gameLibrary.busy ? qsTr("正在准备游戏…")
                      : qsTr("从已授权的扫描目录选择游戏"))
                wrapMode: Text.WordWrap
            }
            Label {
                Layout.fillWidth: true
                text: qsTr("游戏中，从靠近右上角的位置向左滑可打开菜单。")
                wrapMode: Text.WordWrap
            }
            ListView {
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                model: gameLibrary.games
                delegate: ItemDelegate {
                    required property var modelData
                    width: ListView.view.width
                    text: modelData.name
                    enabled: !gameLibrary.busy
                    onClicked: {
                        gameLibrary.selectGame(modelData.path);
                        gamePicker.close();
                    }
                }
            }
            Button {
                text: qsTr("设置游戏扫描目录…")
                enabled: !gameLibrary.busy
                onClicked: folderDialog.open()
            }
        }
    }

    FileDialog {
        id: logDialog
        title: qsTr("保存日志")
        fileMode: FileDialog.SaveFile
        defaultSuffix: "log"
        currentFolder: "file://" + eraEngine.gui.startDirectory
        nameFilters: [qsTr("日志文件 (*.log *.txt)"), qsTr("所有文件 (*)")]
        onAccepted: eraEngine.gui.saveLog(selectedFile)
    }

    // ---- 自建窗口/对话框（Qt6 QML 惯用法：Qt.createComponent + createObject）----
    // QML 自己按需创建对象并持有引用；重开时先销毁旧的，关闭即释放。
    // 懒创建的对话框（Qt.createComponent -> createObject）：类型只有运行期才知道
    //（SettingsDialog / AboutDialog 都派生自 Dialog），所以这里保持 var；
    // 调用点只用到 .open()/.closed/.destroy()。
    property var activeDialog: null
    property bool hasPresentedGame: false
    property bool scriptsLoading: false
    readonly property bool preparingGame: scriptsLoading || gameLibrary.busy
    property int loadDiagnosticCount: 0
    property bool traceStartupTiming: false
    property bool gameLoadTimingActive: false
    property bool awaitingGameFrame: false
    property bool awaitingUncoveredGameFrame: false
    property double gameLoadStartedAt: 0
    property int gameLoadElapsedMs: 0

    function startGameLoad(path: string): void {
        gameLoadStartedAt = Date.now();
        gameLoadElapsedMs = 0;
        gameLoadTimingActive = true;
        awaitingGameFrame = false;
        awaitingUncoveredGameFrame = false;
        eraEngine.loadAsync(path, true);
    }

    function startGameReload(): void {
        gameLoadStartedAt = Date.now();
        gameLoadElapsedMs = 0;
        gameLoadTimingActive = true;
        awaitingGameFrame = false;
        awaitingUncoveredGameFrame = false;
        eraEngine.reloadAsync(true);
    }

    function finishGameLoadTiming(): void {
        if (!gameLoadTimingActive)
            return;
        if (awaitingGameFrame) {
            awaitingGameFrame = false;
            awaitingUncoveredGameFrame = true;
            return;
        }
        if (!awaitingUncoveredGameFrame)
            return;
        gameLoadElapsedMs = Date.now() - gameLoadStartedAt;
        if (traceStartupTiming)
            console.info("[game-load] first-game-frame " + gameLoadElapsedMs + " ms");
        gameLoadTimingActive = false;
        awaitingUncoveredGameFrame = false;
    }

    Timer {
        interval: 100
        repeat: true
        running: mainWindow.gameLoadTimingActive
        onTriggered: mainWindow.gameLoadElapsedMs = Date.now() - mainWindow.gameLoadStartedAt
    }

    // frameSwapped is emitted after Qt Quick queues a frame for presentation.
    // Ignore loading-overlay frames until scriptsLoaded succeeds.
    onFrameSwapped: finishGameLoadTiming()

    function openLazyDialog(url, props) {
        if (activeDialog) {
            activeDialog.destroy();
            activeDialog = null;
        }
        const comp = Qt.createComponent(Qt.resolvedUrl(url));
        if (comp.status === Component.Error) {
            console.error("加载组件失败:", url, comp.errorString());
            return null;
        }
        const obj = comp.createObject(mainWindow, props || {});
        if (obj === null) {
            console.error("实例化对象失败:", url);
            return null;
        }
        activeDialog = obj;
        if (obj.closed)
            obj.closed.connect(function () {
                if (mainWindow.activeDialog === obj)
                    mainWindow.activeDialog = null;
            });
        if (obj.open)
            obj.open();
        return obj;
    }
    function openSettings(): void {
        openLazyDialog("SettingsDialog.qml", {
            "gui": eraEngine.gui,
            "engine": eraEngine
        });
    }
    function openAbout(): void {
        openLazyDialog("AboutDialog.qml", {
            "gameBase": eraEngine.gameBaseData
        });
    }
    function openConfig(): void {
        openLazyDialog("ConfigDialog.qml", { "engine": eraEngine, "gui": eraEngine.gui });
    }
    function openDebug(): void {
        if (eraEngine.debugMode())
            openLazyDialog("DebugDialog.qml", { "engine": eraEngine });
    }
    function openDiagnostics(): void {
        openLazyDialog("DebugDialog.qml", { "engine": eraEngine, "diagnosticsOnly": true });
    }
    Connections {
        target: eraEngine
        function onConfigDialogRequested() { mainWindow.openConfig(); }
        function onDebugDialogRequested() { mainWindow.openDebug(); }
    }

    // ---- 菜单动作（QtQuick.Controls 的 MenuItem 用 action 承载快捷键）----
    Action {
        id: actOpen
        text: mainWindow.isAndroid ? qsTr("选择游戏…") : qsTr("打开目录…")
        shortcut: StandardKey.Open
        onTriggered: mainWindow.isAndroid ? gamePicker.open() : folderDialog.open()
    }
    Action {
        id: actReload
        text: qsTr("重新加载（全部代码）")
        shortcut: StandardKey.Refresh
        onTriggered: mainWindow.startGameReload()
    }
    Action { id: actReloadFolder; text: qsTr("重新读取（文件夹）"); onTriggered: mainWindow.startGameReload() }
    Action { id: actReloadFile; text: qsTr("重新读取（文件）"); onTriggered: mainWindow.startGameReload() }
    Action { id: actMacro01; text: qsTr("宏 01"); onTriggered: eraEngine.console.submitStringText("\\MACRO 01") }
    Action { id: actMacro02; text: qsTr("宏 02"); onTriggered: eraEngine.console.submitStringText("\\MACRO 02") }
    Action { id: actMacro03; text: qsTr("宏 03"); onTriggered: eraEngine.console.submitStringText("\\MACRO 03") }
    Action { id: actMacro04; text: qsTr("宏 04"); onTriggered: eraEngine.console.submitStringText("\\MACRO 04") }
    Action { id: actMacro05; text: qsTr("宏 05"); onTriggered: eraEngine.console.submitStringText("\\MACRO 05") }
    Action { id: actMacro06; text: qsTr("宏 06"); onTriggered: eraEngine.console.submitStringText("\\MACRO 06") }
    Action { id: actMacro07; text: qsTr("宏 07"); onTriggered: eraEngine.console.submitStringText("\\MACRO 07") }
    Action {
        id: actSaveLog
        text: qsTr("保存日志…")
        shortcut: StandardKey.Save
        onTriggered: logDialog.open()
    }
    Action {
        id: actCopyLog
        text: qsTr("复制日志到剪贴板")
        onTriggered: mainWindow.copyLogToClipboard()
    }
    function copyLogToClipboard(): void {
        let lines = [];
        const count = eraEngine.console.lineCount;
        for (let i = 0; i < count; ++i)
            lines.push(eraEngine.console.lineText(i));
        eraEngine.copyTextToClipboard(lines.join("\n"));
    }
    Action { id: actConfig; text: qsTr("配置…"); onTriggered: mainWindow.openConfig() }
    Action { id: actDebug; text: qsTr("打开调试窗口"); enabled: eraEngine.debugMode(); onTriggered: mainWindow.openDebug() }
    Action {
        id: actDiagnostics
        text: mainWindow.loadDiagnosticCount > 0
              ? qsTr("装载诊断（%1 条）").arg(mainWindow.loadDiagnosticCount)
              : qsTr("装载诊断")
        enabled: !mainWindow.preparingGame
                 && (eraEngine.gameDirectory !== "" || eraEngine.loadFailure !== "")
        onTriggered: mainWindow.openDiagnostics()
    }
    Action {
        id: actTitle
        text: qsTr("返回标题")
        onTriggered: eraEngine.gotoTitle()
    }
    Action {
        id: actSettings
        text: qsTr("设置…")
        onTriggered: mainWindow.openSettings()
    }
    Action {
        id: actQuit
        text: qsTr("退出")
        shortcut: StandardKey.Quit
        onTriggered: Qt.quit()
    }

    Action {
        id: actClear
        text: qsTr("清屏")
        onTriggered: eraEngine.console.clearAll()
    }
    Action {
        id: actBottom
        text: qsTr("回到当前舞台")
        shortcut: "End"
        // 滚动状态归 QML 视图所有：C++ 只发请求，Console.qml 消费
        onTriggered: eraEngine.console.requestScrollToBottom()
    }
    Action {
        id: actHistory
        text: qsTr("查看历史")
        shortcut: "Ctrl+Up"
        // 从当前舞台切到历史模型，并向上移动一行；后续滚动仍由 Console.qml 管理。
        onTriggered: eraEngine.console.requestScrollBy(1)
    }

    Action {
        id: actZoomIn
        text: qsTr("放大字号")
        shortcut: "Ctrl+="
        onTriggered: eraEngine.gui.adjustFontSize(1)
    }
    Action {
        id: actZoomOut
        text: qsTr("缩小字号")
        shortcut: "Ctrl+-"
        onTriggered: eraEngine.gui.adjustFontSize(-1)
    }
    // ---- 窗口模式（C++ WindowController 执行）----
    Action {
        id: actWindowed
        text: qsTr("窗口化")
        checkable: true
        checked: windowController.windowMode === WindowController.Windowed
        onTriggered: windowController.windowMode = WindowController.Windowed
    }
    Action {
        id: actFullscreen
        text: qsTr("全屏")
        // 不在这里绑快捷键，两个原因（Qt 文档《Action QML Type》+ 实测）：
        //   * Action 只有 `shortcut`（没有 `Shortcut` 那样的 `sequences` 列表），
        //     标准键在某个平台对应多个序列时只能绑其中一个；
        //   * 窗口里已有一条全局 `Shortcut{ sequence: "F11" }` 在**切换**窗口模式，
        //     这里再绑同一个键会「一次按键跑两个动作」（toggle + 强制 fullscreen），
        //     反而切不回窗口化。
        checkable: true
        checked: windowController.windowMode === WindowController.Fullscreen
        onTriggered: windowController.windowMode = WindowController.Fullscreen
    }
    Action {
        id: actBorderless
        text: qsTr("无边框全屏")
        checkable: true
        checked: windowController.windowMode === WindowController.Borderless
        onTriggered: windowController.windowMode = WindowController.Borderless
    }
    Action {
        id: actAbout
        text: qsTr("关于…")
        onTriggered: mainWindow.openAbout()
    }

    // 菜单结构共享给两套菜单实现：
    //   * 桌面 MenuBar / 移动端弹出菜单：直接用 id（action: mainWindow.menuActions.open）；
    //   * 原生菜单栏 NativeMenuBar.qml：labs MenuItem 没有 action 属性，
    //     靠这个映射逐项绑定状态、转发 trigger()。
    readonly property var menuActions: ({
        open: actOpen, reload: actReload, reloadFolder: actReloadFolder, reloadFile: actReloadFile,
        saveLog: actSaveLog, copyLog: actCopyLog,
        config: actConfig, debug: actDebug, diagnostics: actDiagnostics,
        macro01: actMacro01, macro02: actMacro02, macro03: actMacro03,
        macro04: actMacro04, macro05: actMacro05, macro06: actMacro06, macro07: actMacro07,
        title: actTitle,
        settings: actSettings, quit: actQuit, clear: actClear, bottom: actBottom, history: actHistory,
        zoomIn: actZoomIn, zoomOut: actZoomOut, about: actAbout,
        windowed: actWindowed, fullscreen: actFullscreen, borderless: actBorderless,
        fpsUp: function() { eraEngine.gui.fps = eraEngine.gui.fps + 1; },
        fpsDown: function() { eraEngine.gui.fps = eraEngine.gui.fps - 1; },
    })

    // ---- 菜单栏（平台差异）----
    // * Windows/Linux 桌面：QtQuick.Controls MenuBar（Linux 由 main.cpp 选的
    //   org.kde.desktop/Kirigami 风格着色，Windows 走系统默认风格）；
    // * macOS：窗口内不放，Component.onCompleted 里创建 Qt.labs.platform 的
    //   NativeMenuBar 挂到系统菜单栏 / Linux 全局菜单；
    // * Android/iOS：不创建，改用下方工具栏 + 弹出菜单。
    // labs MenuBar 是 QObject，Loader 装不了，这里只装 Controls MenuBar。
    // Loader.item 的静态类型是 Item（QObject），而 ApplicationWindow.menuBar 要 Item：
    // 用 QML 的 as 转型给出确定类型（qmllint 的 incompatible-type 也就消失）。
    menuBar: menuBarLoader.item as MenuBar

    Loader {
        id: menuBarLoader
        active: !mainWindow.isMobile && !mainWindow.useNativeMenuBar
        sourceComponent: MenuBar {
            Menu {
                title: qsTr("文件(&F)")
                MenuItem { action: mainWindow.menuActions.open }
                MenuItem { action: mainWindow.menuActions.reload }
                MenuItem { action: mainWindow.menuActions.saveLog }
                MenuItem { action: mainWindow.menuActions.copyLog }
                MenuItem { action: mainWindow.menuActions.title }
                MenuSeparator {}
                MenuItem { action: mainWindow.menuActions.settings }
                MenuItem { action: mainWindow.menuActions.config }
                MenuItem { action: mainWindow.menuActions.debug }
                MenuSeparator {}
                MenuItem { action: mainWindow.menuActions.quit }
            }

            Menu {
                title: qsTr("编辑(&E)")
                MenuItem { action: mainWindow.menuActions.clear }
            }

            Menu {
                title: qsTr("视图(&V)")
                MenuItem { action: mainWindow.menuActions.history }
                MenuItem { action: mainWindow.menuActions.bottom }
                MenuSeparator {}
                MenuItem { action: mainWindow.menuActions.zoomIn }
                MenuItem { action: mainWindow.menuActions.zoomOut }
                MenuSeparator {}
                MenuItem { action: mainWindow.menuActions.windowed }
                MenuItem { action: mainWindow.menuActions.fullscreen }
                MenuItem { action: mainWindow.menuActions.borderless }
                MenuSeparator {}
                MenuItem {
                    text: qsTr("刷新帧率 +")
                    onTriggered: eraEngine.gui.fps = eraEngine.gui.fps + 1
                }
                MenuItem {
                    text: qsTr("刷新帧率 −")
                    onTriggered: eraEngine.gui.fps = eraEngine.gui.fps - 1
                }
            }

            Menu {
                title: qsTr("帮助(&H)")
                MenuItem { action: mainWindow.menuActions.diagnostics }
                MenuItem { action: mainWindow.menuActions.about }
            }
        }
    }

    // 工具栏占据 header 空间，舞台只缩放到剩余的 contentItem。
    // 移动端顶栏：左侧标题 + 右侧 ☰ 按钮（打开侧滑栏 appDrawer）。
    // 游戏呈现后隐藏顶栏，改由右缘的 DrawerHandle 握把开抽屉（见下）。
    header: ToolBar {
        id: mobileToolbar
        visible: mainWindow.isMobile && !mainWindow.hasPresentedGame
        height: visible ? 56 : 0

        Label {
            anchors.left: parent.left
            anchors.leftMargin: 16
            anchors.right: mobileMenuButton.left
            anchors.rightMargin: 8
            anchors.verticalCenter: parent.verticalCenter
            text: mainWindow.title
            elide: Text.ElideRight
        }
        ToolButton {
            id: mobileMenuButton
            anchors.right: parent.right
            anchors.rightMargin: 4
            anchors.verticalCenter: parent.verticalCenter
            width: 48
            height: 48
            text: qsTr("☰")
            font.pixelSize: 24
            Accessible.name: qsTr("菜单")
            enabled: appDrawer.enabled
            onClicked: appDrawer.open()
        }
    }
    // ---- 移动端侧滑栏（导航抽屉）----
    Drawer {
        id: appDrawer
        width: Math.max(0, Math.min(mainWindow.width * 0.84, 360))
        height: mainWindow.height
        edge: Qt.RightEdge
        modal: true
        interactive: enabled
        dragMargin: mainWindow.isAndroid ? 0 : Application.styleHints.startDragDistance
        padding: 0

        contentItem: Flickable {
            // 横屏（抽屉高度 < 内容高度）时必须能滚动，否则底部条目被裁掉：
            // uiautomator dump 里最后三项 bounds=[0,0] 就是裁切未布局的迹象。
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            contentWidth: width
            contentHeight: drawerColumn.implicitHeight

            ColumnLayout {
                id: drawerColumn
                width: parent.width
                spacing: 0

                // 抽屉头：窗口标题（与顶栏同源，装载中显示阶段文案）
                Label {
                    Layout.fillWidth: true
                    Layout.leftMargin: 16
                    Layout.rightMargin: 16
                    Layout.topMargin: 14
                    Layout.bottomMargin: 14
                    text: eraEngine.gui.windowTitle || qsTr("Emuera 引擎")
                    color: eraEngine.gui.foreColor
                    font.bold: true
                    elide: Text.ElideRight
                    wrapMode: Text.WordWrap
                }
                MenuSeparator { Layout.fillWidth: true }
                component TouchMenuItem: MenuItem {
                    Layout.fillWidth: true
                    implicitHeight: Math.max(48, implicitContentHeight + topPadding + bottomPadding)
                    onTriggered: appDrawer.close()
                }

                TouchMenuItem { action: mainWindow.menuActions.open }
                TouchMenuItem { action: mainWindow.menuActions.reload; enabled: eraEngine.gameDirectory !== "" }
                TouchMenuItem { action: mainWindow.menuActions.title; enabled: eraEngine.gameDirectory !== "" }
                MenuSeparator { Layout.fillWidth: true }
                // 设置入口：SettingsDialog（字体/颜色/帧率…），与桌面菜单同源
                TouchMenuItem { action: mainWindow.menuActions.settings }
                TouchMenuItem { action: mainWindow.menuActions.config }
                TouchMenuItem { action: mainWindow.menuActions.debug; visible: !mainWindow.isAndroid }
                TouchMenuItem { action: mainWindow.menuActions.diagnostics }
                TouchMenuItem { action: mainWindow.menuActions.about }
                MenuSeparator { Layout.fillWidth: true }
                TouchMenuItem { action: mainWindow.menuActions.history }
                TouchMenuItem { action: mainWindow.menuActions.bottom }
                TouchMenuItem { action: mainWindow.menuActions.saveLog; visible: !mainWindow.isAndroid }
                TouchMenuItem { action: mainWindow.menuActions.quit }
            }
        }

        // 侧滑栏在装载期间禁止拉开（与原弹出菜单一致：避免装载途中重载/换游戏）
        enabled: mainWindow.isMobile && !mainWindow.preparingGame
    }

    // ---- 控制台（渲染层）：逻辑舞台 + 等比缩放呈现 ----
    // 舞台尺寸 = C++ 的配置画布（WindowController.stageWidth/Height，与
    // 网格/maxLineUnits/GETCLIENTSIZE 同一来源），**与窗口尺寸无关**；
    // Stage.qml 把整块舞台用**一个** Item.scale 等比缩放（contain）到游戏视口
    // 并居中，多出来的边留背景色（信箱）。
    //   * 舞台 > 窗口（Android 竖屏、小窗）：整体缩小显示，内容不重排、不丢行；
    //   * 舞台 < 窗口（桌面放大/平板）：整体放大（不设上限）。
    // 窗口尺寸本身只由 C++ WindowController 设置（QML 不绑 width/height）。
    Item {
        id: gameViewport
        anchors.fill: parent
        // Android 键盘弹出时，舞台缩放到剩余视口。
        clip: true

        Stage {
            id: gameStage
            objectName: "gameStage"
            stageWidth: windowController.stageWidth
            stageHeight: windowController.stageHeight

            EraRender {
                id: eraRender
                anchors.fill: parent
                engine: eraEngine
            }

            // 游戏中（顶栏已隐藏）开侧滑栏的唯一入口：贴**舞台**右缘、垂直居中的
            // 可见握把。
            //
            // 为什么画在舞台里而不是窗口里：Stage 是「逻辑画布 + 一次等比缩放
            // （contain）」，窗口和画布之间会留出信箱黑边（横屏左右、竖屏上下）。
            // 挂在窗口坐标上的把手在缩放后既会跑到黑边上（不在游戏画布边缘），
            // 又**不跟随缩放**，和画布脱节；放进 Stage 当子项，坐标是画布逻辑
            // 像素、随 Stage 一起缩放，和游戏内容始终在同一个坐标系里。
            //
            // 旧的安卓实现是一块隐形热区（窗口右上角 56×72，只认左滑 ≥36px）：
            // 看不见，又在游戏右上角把按下事件吞掉（脚本按钮/WAIT/INPUTMOUSEKEY
            // 都收不到），成为静默死区。现在判定区落到看得见的握把上，点按或
            // 左拖都能开。只占垂直居中一小段：舞台右缘其余高度仍然归控制台滚动
            // 条（见 DrawerHandle.qml 头部注释：整条右缘判定会和 scrollBarSlot
            // 抢手势）。
            DrawerHandle {
                id: drawerHandle
                objectName: "drawerHandle"
                drawer: appDrawer
                z: 100
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                visible: mainWindow.isMobile && mainWindow.hasPresentedGame && appDrawer.enabled
                         && !appDrawer.visible && !loadingOverlay.visible && !gamePicker.visible
                // 不可见时一并停掉热区，避免藏在浮层/装载遮罩下面继续吃按下事件。
                enabled: visible
            }
        }

        // 未装载时在屏幕空间显示操作，不随游戏舞台缩小。
        Column {
            anchors.centerIn: parent
            width: Math.max(0, Math.min(gameViewport.width - 32, 360))
            spacing: 16
            visible: eraEngine.gameDirectory === "" && !mainWindow.preparingGame
                     && !mainWindow.hasPresentedGame
            Label {
                width: parent.width
                text: mainWindow.isAndroid ? qsTr("选择扫描目录中的游戏以开始") : qsTr("打开游戏目录以开始")
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                color: eraEngine.gui.foreColor
            }
            Button {
                anchors.horizontalCenter: parent.horizontalCenter
                text: actOpen.text
                height: Math.max(48, implicitHeight)
                onClicked: actOpen.trigger()
            }
        }
    }

    // ---- 音频播放维护层（QML 按 C++ 登记的管线数量维护播放器）----
    AudioPlayers {
        audio: eraEngine.audio
    }

    // ---- 快捷键：全屏/窗口化切换（执行在 C++ WindowController）----
    Shortcut {
        sequence: "F11"
        enabled: !mainWindow.isMobile
        onActivated: windowController.toggleFullscreen()
    }
    // Esc 退出全屏（移动端/无边框全屏下没有菜单可点，留这条退路）。
    // 用 sequences 而不是 sequence：Qt 文档（Shortcut QML Type）对标准键的建议是
    // 「Given that standard keys can resolve to one shortcut on some platforms, but
    // multiple shortcuts on other platforms, we recommend always using sequences for
    // standard keys」——StandardKey.Cancel 在本机就映射多个序列（只绑一个会报
    // “Only binding to one of multiple key bindings associated with 70”）。
    Shortcut {
        sequences: [StandardKey.Cancel]
        enabled: !mainWindow.isMobile && !mainWindow.activeDialog
                 && windowController.windowMode !== WindowController.Windowed
        onActivated: windowController.windowMode = WindowController.Windowed
    }

    // ---- 启动收尾 ----
    Component.onCompleted: {
        // macOS / Linux 全局菜单：挂 Qt.labs.platform 原生菜单栏
        // （创建时机由 maybeCreateNativeMenuBar 统一判定：能力 + visible）
        mainWindow.maybeCreateNativeMenuBar();
        // 移动端默认全屏（窗口模式在 C++，Wayland 之外的桌面不受影响）
        if (isMobile)
            windowController.windowMode = WindowController.Fullscreen;

        if (isAndroid) {
            gamePicker.open();
            return;
        }

        // 支持命令行直接带游戏目录启动：appemuera <dir>
        const args = Qt.application.arguments;
        for (let i = 1; i < args.length; ++i) {
            if (args[i].startsWith("-"))
                continue;
            // 异步装载：命令行的第一次装载同样不能在 GUI 线程里做全量解析
            startGameLoad(args[i]);
            break;
        }
    }

    // 装载完成后自动进入系统状态机（标题画面 → 等待输入）
    Connections {
        target: eraEngine
        // 装载「阶段 / 进度 / 已耗时 / 停滞」全部由 C++ 心跳快照驱动
        function onGameDirectoryChanged() {
            mainWindow.loadDiagnosticCount = 0;
        }
        function onScriptsLoadStarted() {
            mainWindow.scriptsLoading = true;
            mainWindow.loadDiagnosticCount = 0;
        }
        function onScriptsLoaded(ok) {
            mainWindow.loadDiagnosticCount = eraEngine.parseWarnings().length;
            mainWindow.scriptsLoading = false;
            if (ok) {
                mainWindow.hasPresentedGame = true;
                mainWindow.awaitingGameFrame = true;
                mainWindow.awaitingUncoveredGameFrame = false;
            } else {
                mainWindow.gameLoadTimingActive = false;
                mainWindow.awaitingGameFrame = false;
                mainWindow.awaitingUncoveredGameFrame = false;
            }
        }
    }

    // ---- 装载进度遮罩 ----
    // 异步装载期间 GUI 线程是活的（可以在后台解析的同时重绘），但仍然需要
    // 明确告知「正在装载 + 进度」，否则用户面对黑屏会以为卡死。
    // 装载失败时原位展示原因和恢复入口。
    Rectangle {
        id: loadingOverlay
        anchors.fill: parent
        z: 5000
        readonly property bool failed: !mainWindow.preparingGame && eraEngine.loadFailure !== ""
        visible: mainWindow.preparingGame || mainWindow.awaitingGameFrame || failed
        color: Qt.rgba(0, 0, 0, 0.55)

        MouseArea { anchors.fill: parent }

        Column {
            anchors.centerIn: parent
            width: Math.max(0, Math.min(parent.width - 32, 320))
            spacing: 12
            visible: mainWindow.preparingGame || mainWindow.awaitingGameFrame

            Text {
                objectName: "loadingMessage"
                width: parent.width
                visible: mainWindow.scriptsLoading && text !== ""
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                textFormat: Text.PlainText
                text: eraEngine.loadingMessage
                color: "white"
                font.pixelSize: 20
            }
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                textFormat: Text.PlainText
                text: mainWindow.awaitingGameFrame ? qsTr("正在渲染画面…")
                      : gameLibrary.busy ? qsTr("正在准备游戏…")
                      : (eraEngine.loadStage !== ""
                         ? qsTr("装载中：%1").arg(eraEngine.loadStage)
                         : qsTr("正在装载脚本…"))
                color: "white"
                font.pixelSize: 20
            }
            ProgressBar {
                id: loadBar
                width: parent.width
                visible: mainWindow.preparingGame
                indeterminate: gameLibrary.busy || eraEngine.loadTotal <= 0
                from: 0
                to: Math.max(1, eraEngine.loadTotal)
                value: eraEngine.loadProcessed
            }
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                visible: mainWindow.preparingGame
                text: eraEngine.loadTotal > 0
                      ? eraEngine.loadProcessed + " / " + eraEngine.loadTotal
                      : qsTr("准备中…")
                color: "#cccccc"
                font.pixelSize: 14
            }
            // 总耗时覆盖目录加载、脚本解析和首个游戏画面提交。
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                visible: mainWindow.gameLoadTimingActive || mainWindow.gameLoadElapsedMs > 0
                horizontalAlignment: Text.AlignHCenter
                width: parent.width
                wrapMode: Text.WordWrap
                text: {
                    let s = qsTr("总耗时 %1 秒").arg((mainWindow.gameLoadElapsedMs / 1000).toFixed(1))
                    if (eraEngine.loadStalled)
                        s += "\n" + qsTr("进度长时间无变化：可能卡在文件访问，或被系统冻结（请保持屏幕点亮）")
                    return s
                }
                color: eraEngine.loadStalled ? "#e0c040" : "#999999"
                font.pixelSize: 13
            }
        }

        Column {
            anchors.centerIn: parent
            width: Math.max(0, Math.min(parent.width - 32, 480))
            spacing: 12
            visible: loadingOverlay.failed

            Text {
                width: parent.width
                text: qsTr("装载失败")
                horizontalAlignment: Text.AlignHCenter
                color: "white"
                font.pixelSize: 20
            }
            Text {
                width: parent.width
                text: eraEngine.loadFailure
                textFormat: Text.PlainText
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.Wrap
                elide: Text.ElideRight
                maximumLineCount: 3
                color: "white"
            }
            Row {
                anchors.horizontalCenter: parent.horizontalCenter
                spacing: 8

                Button {
                    text: actOpen.text
                    height: mainWindow.isMobile ? Math.max(48, implicitHeight) : implicitHeight
                    onClicked: actOpen.trigger()
                }
                Button {
                    text: qsTr("查看诊断")
                    height: mainWindow.isMobile ? Math.max(48, implicitHeight) : implicitHeight
                    onClicked: actDiagnostics.trigger()
                }
            }
        }
    }
}
