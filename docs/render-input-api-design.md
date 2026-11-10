# 舞台、输入框与输入原语移植记录

已实现五个函数的注册/求值、共享指针命中、输入框逻辑矩形与视口覆盖；本轮将舞台和历史合并为一个可滚动文档，验收结果见工作摘要。

## C# 证据

- `emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.cs:166` 将 `MOUSEB` 注册为字符串函数；`Creator.Method.cs:6830` 的实现只在指针位于画布客户区时刷新所指对象，离开客户区保留上次所指，非按钮返回空串。
- `Creator.cs:308-309` 将 `MOVETEXTBOX`、`RESUMETEXTBOX` 注册为函数；`Creator.Method.cs:1973-1986` 要求三个整数参数，恢复函数忽略其值，两者均返回 1。
- `Creator.cs:350-351` 注册 `HOTKEY_STATE`、`HOTKEY_STATE_INIT`。`emuera.em/Emuera/UI/Game/HotkeyState.cs:46-61` 分配状态数组、检查初始化并写入。未初始化写入的错误原文是 `use HOTKEY_STATE_INIT before using HOTKEY_STATE`。

## 渲染结构

舞台图片与正文同处滚动内容坐标，保留背景图片 z=-0.5、前景图片 z=5 两层及原有像素换算；输入框位于视口覆盖层，不随 contentY 移动。正文 ListView 提供 AsNeeded 竖向滚动条，宽度 max(10, fontSize × 0.6)，拖动及 value 均由 attached ScrollBar 驱动同一 contentY。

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

当前结构：

```text
Stage（配置逻辑像素，统一缩放）
└─ EraRender / Console / viewport
   ├─ consoleListView（一个发布文档：历史 + 当前舞台）
   │  └─ contentItem（Qt 自然滚动；originY 处理头部裁剪）
   │     ├─ stageBackImageLayer (z=-0.5，内容坐标)
   │     ├─ 行委托 (z=0)
   │     └─ stageImageLayer (z=5，内容坐标)
   ├─ ScrollBar.vertical (AsNeeded，z=20)
   ├─ HoverHandler → updateViewportPointer → updatePointer(row,col)
   └─ consoleInputOverlay (z=30，textboxRect，不属于 contentItem)
```

`Main.qml` 原来的外置 ConsoleInput 已移除。输入框默认落在舞台底部预留行，
随舞台整体缩放；滚动只改变正文 contentY，不改变输入框的逻辑位置。
ConsoleBackend.documentModel 在与 stageModel 相同的帧边界发布完整文档，保留
REDRAW 0 的前帧。stageStart 与原 stageModel 仍保留当前舞台边界语义；独立
文档图片列表包含历史图片，不随 stageStart 推进消失。两层图片 parent 均为
ListView.contentItem，y = sourceRow × unitRow + pxTop，没有 contentY 补偿。
unitRow/imageScale/unitCol/fixedWidth/fixedHeight 换算保持原样；图层 clip 到文档
高度，ListView 只做一次窗口裁剪。短文档仍按原 stageTopInset 贴画布底，满屏
按末行贴底保留不足一行的像素余量。

删除 reviewingHistory、互斥页和 stageView。底部判据统一为 ListView.atYEnd，
同步 backend.atDisplayEnd，供输入框 pending 状态及 ISSKIP/MESSKIP 使用。
ISSKIP 仍读取 SKIPDISP、MESSKIP 仍读取 SKIPLOG，但回看期间均不跳过；本批
没有修改 MOUSESKIP 或 WAIT 家族的 RESULT 链路。舞台模式回看时追加输出保持
当前位置，底部时跟随；普通日志模式保留新增输出即回底的既有行为。

真实 hover 由 viewport.HoverHandler 送入像素入口；CLI 注入通过
EraEngine.provideMouseKey、QML/D-Bus 注入通过 ConsoleBackend.submitMouseKey，
均以事件 slot2/slot3（x、相对客户区底部的 y）调用同一 updateViewportPointer。
像素入口只处理客户区内事件，区外保持上次字符串。updatePointer 从 lineBlocks
读取和 clickAt 相同的行/段几何，处理图片跨行、div 裁剪与 depth 顺序；每次区内
移动先清除旧按钮值，再保存命中按钮值。尚未实现 C# 的独立 HOTKEY VM。

## HOTKEY.ERB 独立解释器缺口

`HotkeyState.cs:29-35` 明确 HOTKEY.ERB 并非普通 ERB，只有 IF、ENDIF、SIF、RETURN 等有限指令，属于独立字节码解释器。本任务只移植状态数组和两个函数，不实现该 VM。本批使用 rg 检索 HOTKEY_STATE 与 HOTKEY.ERB，实测 FL3.8 全库引用 0 次（无匹配）。设置游戏基准目录时检查根目录 HOTKEY.ERB，存在时每个求值器实例只发一次 qWarning。状态数组归求值器实例所有，INIT 重新分配并清零；未 INIT、负长度或越界写入通过既有 evaluationError 通道报告运行期错误。

## 清屏短页布局

长文档清屏先发布空模型，此时 stageTopInset 占满画布，ListView 高度为0。
scrollToTail 在无行或无可用高度时保留 followPending，待插入/高度恢复后显式
positionViewAtIndex(count - 1, ListView.End)，避免在空布局上消耗跟随请求。
回归以有界等待实际首行创建替代 wait(1)，不手动同步或定位；保留首行可见、
atYEnd、mapToItem 后 y == stageTopInset，并增加行底 == stageCanvasHeight 的
精确断言，验证清屏打印短页后的自动跟随与贴底行为。

第4轮唯一重验仍未通过，不能标记完成。结果：`{"build": 0, "ctest": 8, "group11": 0, "group15": 0, "group16": 0, "group17": 0, "group63": 0, "group0": 0, "group35": 0, "gen_known_defects": 0, "test_flow_guards": 0, "gen_doc_sections": 0, "gen_doc_examples": 0, "gen_doc_exceptions": 0, "gen_doc_smoke": 0, "check_doc_smoke": 0, "gen_coverage": 0}`。日志：`/tmp/emuera-q-iteration4-retry/`；后续需检查日志中的精确失败断言。

第5轮评审修复尝试未通过：扩大高度恢复条件后，QML仍为66通过/1失败；
再尝试空文档保留一行视口并在count变化时唤醒跟随后，仍失败于
`tst_console.qml:1534` 的首行委托创建。日志 `/tmp/emuera-q-iteration5-final/qml.log`。
这两次结果不足以确认零高度是根因，已撤回本轮未奏效的生产代码改动。
失败断言新增等待前的count、视口尺寸、topInset、contentHeight、contentY、
originY、atYEnd、followPending及visible快照，保留原有等待时限、可见性及精确
位置期望。该诊断增强尚未重跑；本轮两次测试额度已用尽。完整构建、CTest、
示例组和静态门未启动，不能沿用上一轮通过记录宣称完成。
下一轮应先取得新增诊断，核对ListView模型通知、布局范围与跟随请求的时序。
