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

清空已发布文档时，`ConsoleStageSnapshotModel::setRows({})` 使用
`beginResetModel/endResetModel`，同时清空前后缓冲。非空快照继续使用行增删和
`dataChanged`，不改变同页刷新保留委托、回看追加输出保持位置的行为。
清屏与下一页插入可以发生在同一次 ListView 布局前；清空必须使旧文档的
布局原点、委托及挂起删除整体失效，不能沿用旧长页布局。

QML 的 `scrollToTail` 仍在布局可用后定位末行；空页时保留跟随请求。
`test_historyPositionSurvivesStagePublication` 通过生产路径清屏并打印短页，
保持原 5000ms 时限，不在等待中调用强制同步或定位；断言首行创建、可见、
`atYEnd`、首行 y 等于 `stageTopInset`、行底等于 `stageCanvasHeight`。
前轮试验中单独修改零高度或 count/高度跟随触发仍失败，不能将零高度
单独认定为根因。本轮改为处理发布模型的清空通知，最终验收全部通过，详见下列记录。

第6轮最终验收（日志 `/tmp/emuera-q-iteration6/`）：

- `cmake --build build-debug -j8` 通过；`ctest --test-dir build-debug -j4 --output-on-failure` 为 76/76，QML 用例通过，清屏短页首行创建、可见、atYEnd 与精确贴底断言全部保留。
- 示例组 11/15/16/17/63/0/35 全部退出 0；组 0 渲染自检和组 63 表情自检均无可疑项。
- 组 35 生成夹具仍有 683 条 ASSERT 调用，未修改夹具；主进程输出 699 个 PASS 标记（含被调用辅助用例），另有隔离错误契约的 27 个 PASS。
- 五条契约 HOTKEY_INIT_RETURNS_0、HOTKEY_SET_REINIT_RETURNS_0、MOUSEB_PRIMITIVE_NO_HOVER_EMPTY、MOVETEXTBOX_RETURNS_1_PRESERVES_2468、RESUMETEXTBOX_RETURNS_1_PRESERVES_2468 均为 PASS；known-defects 双向校验通过（1 登记/1 xfail，为独立缺陷）。
- 七道静态门 test_flow_guards、gen_doc_sections、gen_doc_examples、gen_doc_exceptions、gen_doc_smoke、check_doc_smoke、gen_coverage 全部通过；均使用 --check。gen_doc_examples 内部独立组 35 验收也通过。

HOTKEY.ERB 独立解释器仍为明确记录的范围外缺口；本轮仅修改空快照通知与文档，未触及 WAIT 家族 RESULT 或 MOUSESKIP。
