# 舞台、输入框与输入原语移植记录

本任务分批实现。已实现五个函数的注册/求值、共享指针命中、输入框逻辑矩形与视口覆盖。舞台内容坐标与统一滚动条仍未完成，不能据此视作任务 Q 已验收。

## C# 证据

- `emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.cs:166` 将 `MOUSEB` 注册为字符串函数；`Creator.Method.cs:6830` 的实现只在指针位于画布客户区时刷新所指对象，离开客户区保留上次所指，非按钮返回空串。
- `Creator.cs:308-309` 将 `MOVETEXTBOX`、`RESUMETEXTBOX` 注册为函数；`Creator.Method.cs:1973-1986` 要求三个整数参数，恢复函数忽略其值，两者均返回 1。
- `Creator.cs:350-351` 注册 `HOTKEY_STATE`、`HOTKEY_STATE_INIT`。`emuera.em/Emuera/UI/Game/HotkeyState.cs:46-61` 分配状态数组、检查初始化并写入。未初始化写入的错误原文是 `use HOTKEY_STATE_INIT before using HOTKEY_STATE`。

## 渲染结构与剩余工作

舞台图片应与正文同处滚动内容坐标，保留背景图片 z=-0.5、前景图片 z=5 两层及原有像素换算；输入框应位于视口覆盖层，不随 contentY 移动。正文 ListView 应提供可拖动的竖向滚动条。

`MOUSEB` 不应读取 `QCursor::pos()`：注入鼠标事件不保证改变系统光标位置。真实 hover 与注入必须更新同一后端命中状态，空白移动也必须清除按钮命中，离开客户区则保留上次状态。

输入框坐标使用逻辑客户区像素。C# 的钳制为：

```
Left  = clamp(xOffset, 0, ClientWidth - 50)
Top   = clamp(ClientHeight - yOffset - textBoxHeight, 0, ClientHeight - textBoxHeight)
Width = max(50, min(width, ClientWidth - Left))
```

尺寸来源已核对：`EraEngine::syncConsoleGrid()` 使用 GuiManager.windowWidth 与
windowHeight - lineHeight 初始化 ConsoleBackend，和 CLIENTWIDTH/CLIENTHEIGHT provider
同源。Console 独立测试实例使用 stageWidth 与 stageCanvasHeight，两者在生产由
EraRender/Stage 的配置尺寸注入，与上述 CLIENT 尺寸相等。

后端 `textboxRect` 是当前生效矩形（QRect，含 x/y/width/height），默认 `(0,
ClientHeight, ClientWidth, lineHeight)`；`setTextboxViewport` 接收当前输入框高度。
MOVETEXTBOX 使用上面的目标公式，保存 pending 矩形；atDisplayEnd 为真时立即应用。
回看时保留当前矩形，回到底部后应用 pending。RESUMETEXTBOX 恢复默认矩形并清除
pending 覆盖；三个整数参数仍必须存在，但表达式不求值，与 C# 分支一致。
C# 几何与状态证据：`UI/Framework/Forms/MainWindow.cs:181-214`。

当前实际结构（舞台层仍待迁移）：

```text
Stage（配置逻辑像素，统一缩放）
└─ EraRender / Console / viewport
   ├─ stageBackImageLayer (z=-0.5，仍为视口补偿坐标)
   ├─ consoleListView / consoleStageView（仍互斥）
   ├─ stageImageLayer (z=5，仍为视口补偿坐标)
   ├─ HoverHandler → updateViewportPointer → updatePointer(row,col)
   └─ consoleInputOverlay (z=30，textboxRect，不属于 contentItem)
```

`Main.qml` 原来的外置 ConsoleInput 已移除。输入框默认落在舞台底部预留行，
随舞台整体缩放；滚动只改变正文 contentY，不改变输入框的逻辑位置。
后续必须让两层舞台图片进入统一滚动文档，并清除 reviewingHistory/stageView 的
互斥页逻辑。当前 atDisplayEnd 接线兼容既有双页：当前舞台视作底部，历史读 atYEnd；
完成单文档后需统一直接使用正文 atYEnd。

真实 hover 由 viewport.HoverHandler 送入像素入口；CLI 注入通过
EraEngine.provideMouseKey、QML/D-Bus 注入通过 ConsoleBackend.submitMouseKey，
均以事件 slot2/slot3（x、相对客户区底部的 y）调用同一 updateViewportPointer。
像素入口只处理客户区内事件，区外保持上次字符串。updatePointer 从 lineBlocks
读取和 clickAt 相同的行/段几何，处理图片跨行、div 裁剪与 depth 顺序；每次区内
移动先清除旧按钮值，再保存命中按钮值。尚未实现 C# 的独立 HOTKEY VM。

## HOTKEY.ERB 独立解释器缺口

`HotkeyState.cs:29-35` 明确 HOTKEY.ERB 并非普通 ERB，只有 IF、ENDIF、SIF、RETURN 等有限指令，属于独立字节码解释器。本任务只移植状态数组和两个函数，不实现该 VM。本批使用 rg 检索 HOTKEY_STATE 与 HOTKEY.ERB，实测 FL3.8 全库引用 0 次（无匹配）。设置游戏基准目录时检查根目录 HOTKEY.ERB，存在时每个求值器实例只发一次 qWarning。状态数组归求值器实例所有，INIT 重新分配并清零；未 INIT、负长度或越界写入通过既有 evaluationError 通道报告运行期错误。
