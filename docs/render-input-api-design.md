# 舞台、输入框与输入原语移植记录

本任务分批实现。当前先核对并实现 HOTKEY_STATE 状态数组；舞台内容坐标、滚动条、输入框覆盖及其他原语尚待完成，不能据此视作任务 Q 已验收。

## C# 证据

- `emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.cs:166` 将 `MOUSEB` 注册为字符串函数；`Creator.Method.cs:6830` 的实现只在指针位于画布客户区时刷新所指对象，离开客户区保留上次所指，非按钮返回空串。
- `Creator.cs:308-309` 将 `MOVETEXTBOX`、`RESUMETEXTBOX` 注册为函数；`Creator.Method.cs:1973-1986` 要求三个整数参数，恢复函数忽略其值，两者均返回 1。
- `Creator.cs:350-351` 注册 `HOTKEY_STATE`、`HOTKEY_STATE_INIT`。`emuera.em/Emuera/UI/Game/HotkeyState.cs:46-61` 分配状态数组、检查初始化并写入。未初始化写入的错误原文是 `use HOTKEY_STATE_INIT before using HOTKEY_STATE`。

## 待接入的渲染结构

舞台图片应与正文同处滚动内容坐标，保留背景图片 z=-0.5、前景图片 z=5 两层及原有像素换算；输入框应位于视口覆盖层，不随 contentY 移动。正文 ListView 应提供可拖动的竖向滚动条。

`MOUSEB` 不应读取 `QCursor::pos()`：注入鼠标事件不保证改变系统光标位置。真实 hover 与注入必须更新同一后端命中状态，空白移动也必须清除按钮命中，离开客户区则保留上次状态。

输入框坐标使用逻辑客户区像素。C# 的钳制为：

```
Left  = clamp(xOffset, 0, ClientWidth - 50)
Top   = clamp(ClientHeight - yOffset - textBoxHeight, 0, ClientHeight - textBoxHeight)
Width = max(50, min(width, ClientWidth - Left))
```

客户端尺寸来源及输入框回看时的待应用/已应用/恢复状态仍需接线与测试。

## HOTKEY.ERB 独立解释器缺口

`HotkeyState.cs:29-35` 明确 HOTKEY.ERB 并非普通 ERB，只有 IF、ENDIF、SIF、RETURN 等有限指令，属于独立字节码解释器。本任务只移植状态数组和两个函数，不实现该 VM。本批使用 rg 检索 HOTKEY_STATE 与 HOTKEY.ERB，实测 FL3.8 全库引用 0 次（无匹配）。设置游戏基准目录时检查根目录 HOTKEY.ERB，存在时每个求值器实例只发一次 qWarning。状态数组归求值器实例所有，INIT 重新分配并清零；未 INIT、负长度或越界写入通过既有 evaluationError 通道报告运行期错误。
