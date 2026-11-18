# PRINTCPERLINE

> 来源范围：本文的“本仓库”“当前实现”在描述语义、注册或源码行为时，指 C# 参考树 `emuera.em/Emuera/`；其他 C# 版本另按文中路径标注。资料收录范围仍指仓库内的参考材料。

- **类别**：式中函数
- **签名**：int PRINTCPERLINE()
- **文档来源**：`ecd/Expression.md`（表达式内函数签名列表）；`ecd/Command.md`「### PRINTCPERLINE」

## 语义

无参数式中函数，返回「PRINTC 并列数量」设置（默认 3），不直接写入 `RESULT:0`。这是系统菜单的分组配置，不是普通 `PRINTC` 的自动换行上限，详见[同名命令](../commands/PRINTCPERLINE.md)。

同名命令形态：`PRINTCPERLINE` 既是式中函数也在 ecd/Command.md 中按指令小节记载，两者语义相同（读取同一配置值）。本仓库中它同时通过 `Runtime/Script/Statements/FunctionIdentifier.cs` 的 SP_GETINT 通道注册为命令形态（Process.ScriptProc.cs:554），本文档以式中函数形态为主。

## 用法

### int PRINTCPERLINE()
- 无参数（`()` 必须写，以区分变量）。
- 返回值：配置项「PRINTC 并列数量」（PRINTCを並べる数，默认 3）。
```erb
IF PRINTCPERLINE() <= 2
	PRINTL 一行放不下几个按钮。
ENDIF
```

## 源码实现（emuera.em/Emuera）

- 注册：`Runtime/Script/Statements/Function/Creator.cs:65`（`["PRINTCPERLINE"] = new GetPrintCPerLineMethod()`）
- 实现：`Runtime/Script/Statements/Function/Creator.Method.cs:2841`（`GetPrintCPerLineMethod`）

```text
构造：返回类型 = long；参数列表 = []；CanRestructure = true（允许常量折叠）。

GetIntValue(exm, args):
    返回 Config.PrintCPerLine
```

`Config.PrintCPerLine` 来自配置项 `PrintCPerLine`（`Runtime/Config/ConfigData.cs:64`，名称「PRINTCを並べる数」，默认 3）。

## 备注

- ecd/Command.md 小节描述为「返回到 RESULT:0 中」，这是命令形态的叙述；式中函数形态直接返回该值，语义一致。
- ecd 文档说默认值为 3，源码 `Runtime/Config/ConfigData.cs` 中默认值同为 3，一致。
- zh 套件未收录本函数。

## 返回值

<!-- AUTO:BEGIN ret -->
- 返回 C# 类型：`long`（按注册实参推导）。
- 求值实现：GetIntValue（`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:2849-2852`）。
- 正常返回：`Config.PrintCPerLine`（`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:2851`）。
- 边界/异常：GetIntValue 中未找到显式 CodeEE；依赖的被调函数异常未解析。
- 权威源码定位：`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.cs:65`。
- 权威源码定位：`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:2841`。
- 文档源码引用：`Runtime/Script/Statements/Function/Creator.cs:65`、`Runtime/Script/Statements/Function/Creator.Method.cs:2841`、`Runtime/Config/ConfigData.cs:64`。
<!-- AUTO:END ret -->

## 可执行示例

<!-- AUTO:BEGIN ex -->
- 已抽取 0 个可执行示例，其中 0 个带期望断言。
<!-- AUTO:END ex -->
