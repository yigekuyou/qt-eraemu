# TOOLTIP_CUSTOM

> 来源范围：本文的“本仓库”“当前实现”在描述语义、注册或源码行为时，指 C# 参考树 `emuera.em/Emuera/`；其他 C# 版本另按文中路径标注。资料收录范围仍指仓库内的参考材料。

- **类别**：EE 扩展命令（Emuera 枚举成员；EE 扩展；两套中文文档未收录，语义据 EM 文档站「ツールチップ機能拡張」参考页转述与源码）
- **签名**：`TOOLTIP_CUSTOM <数值表达式>`
- **文档来源**：无中文文档收录；`eraTW/README集/EmueraEE Readme/EmueraEE_readme.txt:227-228`（「・ツールチップ機能拡張 詳しくは→https://evilmask.gitlab.io/emuera.em.doc/Reference/TOOLTIP_EXTENSION/」）；`EmueraEE_changelog.txt:94`（v26「ツールチップ機能拡張命令追加」）；语义要点（非 0 开启、0 关闭）转引自 EM 文档站「ツールチップ機能拡張」参考页，实现依据本仓库源码。

## 语义

工具提示扩展的**总开关**：把 WinForms ToolTip 切换到自绘（OwnerDraw）模式。

- 参数非 0：开启扩展。挂接 `Draw`/`Popup` 两个事件回调，并置 `OwnerDraw = true`；此后 tooltip 的颜色（`TOOLTIP_SETCOLOR`）、延迟（`TOOLTIP_SETDELAY`）、持续（`TOOLTIP_SETDURATION`）、字体（`TOOLTIP_SETFONT`/`TOOLTIP_SETFONTSIZE`）、排版（`TOOLTIP_FORMAT`）、图像（`TOOLTIP_IMG`）才真正生效。
- 参数为 0：关闭扩展。退订两个事件并把 `OwnerDraw` 置回 false，恢复系统默认绘制（上述字段仍留在内存中，但不被使用；重新开启后原值继续有效）。
- 重复开启安全：仅当 `OwnerDraw` 还是 false 时才挂事件，不会重复订阅（源码 `else if (!window.ToolTip.OwnerDraw)`）。
- 本命令不改动工具提示的附加内容（`title`），只改绘制方式；如何让按钮带 tooltip 见 `HTML_PRINT.md`（`<button title='...'>`）。
- 参数必填（`INT_EXPRESSION`）：必须给一个数值表达式；源码按「是否等于 0」严格布尔化，非 0 一律视为开启。

## 用法

### `TOOLTIP_CUSTOM <数值表达式>`
- `<数值表达式>`：非 0 开启自绘扩展，0 关闭。

```erb
TOOLTIP_CUSTOM 1
TOOLTIP_SETCOLOR 0xFFFFFF, 0x404040
TOOLTIP_SETFONT "ＭＳ ゴシック"
TOOLTIP_SETFONTSIZE 12
HTML_PRINT "<p><button title='说明文字'>按钮</button></p>"
;...
TOOLTIP_CUSTOM 0
```

## 源码实现（emuera.em/Emuera）

- 注册：`Runtime/Script/Statements/BuiltInFunctionCode.cs:377`（枚举 `TOOLTIP_CUSTOM`，`#region EE`）；`Runtime/Script/Statements/FunctionIdentifier.cs:424`（`addFunction(FunctionCode.TOOLTIP_CUSTOM, new TOOLTIP_CUSTOM_Instruction())`）
- 实现：`Runtime/Script/Statements/Instraction.Child.cs:2965`（`TOOLTIP_CUSTOM_Instruction`，`#region EE_TOOLTIP拡張` 自 `:2932`）；参数构建 `FunctionArgType.INT_EXPRESSION`（`Runtime/Script/Statements/ArgumentBuilder.cs:1328`，`argb` 登记于 `:182`）
- 控制台：`UI/Game/EmueraConsole.cs:1935`（`CustomToolTip(bool)`）

```text
构造 TOOLTIP_CUSTOM_Instruction:
    ArgBuilder = INT_EXPRESSION（必填 1 个数值表达式）
    # 源码注释：//スキップ不可
    # 原 flag = IS_PRINT | IS_INPUT | EXTENDED 已注释，现行 flag = EXTENDED

DoInstruction(exm, func, state):
    b = (ExpressionArgument)func.Argument
    if b.Term.GetIntValue(exm) == 0:
        exm.Console.CustomToolTip(false)
    else:
        exm.Console.CustomToolTip(true)

EmueraConsole.CustomToolTip(b)（EmueraConsole.cs:1935）:
    if !b:
        window.ToolTip.Draw  -= ToolTip_Draw
        window.ToolTip.Popup -= ToolTip_Popup
    else if !window.ToolTip.OwnerDraw:      # 重复开启时不重复订阅
        window.ToolTip.Draw  += ToolTip_Draw
        window.ToolTip.Popup += ToolTip_Popup
    window.ToolTip.OwnerDraw = b            # 注意：这一行无条件执行
```

## 工具提示扩展命令组

「工具提示功能扩展」是 EE v26 加入的一组命令，本命令是总开关，其余成员只写字段、必须 `TOOLTIP_CUSTOM 1` 后才生效：

| 命令 | 作用 |
|---|---|
| `TOOLTIP_CUSTOM <数值表达式>` | 总开关：非 0 开启自绘（OwnerDraw），0 关闭 |
| `TOOLTIP_SETCOLOR <前景色>, <背景色>` | `0xRRGGBB` 设置前景/背景色 |
| `TOOLTIP_SETDELAY <毫秒>` | 显示前等待，默认 500，最大 32767 |
| `TOOLTIP_SETDURATION <毫秒>` | 最大显示时间，0 为默认行为 |
| `TOOLTIP_SETFONT <字体名>` / `TOOLTIP_SETFONTSIZE <字号>` | 字体与字号 |
| `TOOLTIP_FORMAT <TextFormatFlags 数值>` | 排版标志（C# `System.Windows.Forms.TextFormatFlags`） |
| `TOOLTIP_IMG <数值表达式>` | 用图像代替文字（见 `TOOLTIP_IMG.md`） |

- 实现集中在 `Runtime/Script/Statements/Instraction.Child.cs:2932` 的 `#region EE_TOOLTIP拡張`，注册于 `Runtime/Script/Statements/FunctionIdentifier.cs:424-426`；绘制端在 `UI/Game/EmueraConsole.cs:1875-1987`（`ToolTip_Draw`/`ToolTip_Popup`/`CustomToolTip`）。
- 两套中文文档只收录 `TOOLTIP_SETCOLOR`/`TOOLTIP_SETDELAY`/`TOOLTIP_SETDURATION`（ecd「工具提示系」）；其余成员的语义出自 EM 文档站 Reference 的「ツールチップ機能拡張」页。
- 该页的页面路径是 `.../Reference/TOOLTIP_EXTENSION/`，`TOOLTIP_EXTENSION` 本身**不是命令**，EE readme 引用的是链接；不要据此写成 ERB 语句。

## 备注

- 两套中文文档均未收录本命令；其语义（开启自绘扩展）散见于 EM 文档站「ツールチップ機能拡張」参考页的转述与 `TOOLTIP_IMG.md` 的说明，本文件补全实现细节。
- 本命令是工具提示扩展组的**前置条件**：`TOOLTIP_IMG.md` 已确认「Draw/Popup 只在 `TOOLTIP_CUSTOM 1` 时挂接，不先开扩展则 TOOLTIP_IMG 完全无效」；字体/颜色/格式同理。
- 注意 `OwnerDraw = b` 在函数末尾无条件执行：关闭时先退订再置 false，因此关闭后即使字段仍保留旧值，也不会再走自绘路径。
- 与 `TOOLTIP_SETCOLOR.md`、`TOOLTIP_SETDELAY`/`TOOLTIP_SETDURATION`（有独立文档）配合：它们只写字段，都属于「开了扩展才有意义」的一组。
- 命名中的 CUSTOM 指「自定义绘制」，不是「自定义提示内容」——提示文本来自按钮的 `title` 属性（`UI/Game/HtmlManager.cs:1310` 解析）。

## 结果输出

<!-- AUTO:BEGIN ret -->
- RESULT:0：源码未显式写 RESULT；间接调用的行为未解析。
- RESULTS:0：源码未显式写 RESULTS；间接调用的行为未解析。
- RESULT:1：未定位到明确写入；间接调用未知。
- RESULTS:1：未定位到明确写入；间接调用未知。
- 角色/全局状态：未发现 SetValue 调用；其他赋值及间接调用的影响未解析。
- 权威源码定位：`emuera.em/Emuera/Runtime/Script/Statements/FunctionIdentifier.cs:424`。
- 权威源码定位：`emuera.em/Emuera/Runtime/Script/Statements/Instraction.Child.cs:2965`。
- 文档源码引用：`Runtime/Script/Statements/BuiltInFunctionCode.cs:377`、`Runtime/Script/Statements/FunctionIdentifier.cs:424`、`Runtime/Script/Statements/Instraction.Child.cs:2965`、`Runtime/Script/Statements/ArgumentBuilder.cs:1328`、`UI/Game/EmueraConsole.cs:1935`、`Runtime/Script/Statements/Instraction.Child.cs:2932`、`Runtime/Script/Statements/FunctionIdentifier.cs:424-426`、`UI/Game/EmueraConsole.cs:1875-1987`、`UI/Game/HtmlManager.cs:1310`。
<!-- AUTO:END ret -->

## 可执行示例

<!-- AUTO:BEGIN ex -->
- 已抽取 0 个可执行示例，其中 0 个带期望断言。
<!-- AUTO:END ex -->
