# PRINTCPERLINE

- **类别**：命令（EXTENDED；另有同名式中函数形式）
- **签名**：`PRINTCPERLINE <数值变量>`
- **文档来源**：`ecd/docs/translation/Command.md` 之 `### PRINTCPERLINE`；`Era-Chinese-Documentation/docs/` 未收录（grep 全套 zh 文档无 PERLINE 字样）

## 语义

把 Emuera 设置中「PRINTC 并列数量」写入指定的数值变量；只有把 `RESULT:0` 写成目标参数时才会赋值给它。默认值为 3（`Runtime/Config/ConfigData.cs:64`）。该值用于系统输出分组，不限制普通 `PRINTC` 指令一行能放几格。

本命令是 EE 扩展：它同时存在同名式中函数形式 `PRINTCPERLINE()`，在表达式中直接返回该设置值。

## 用法

### PRINTCPERLINE <数值变量>
将当前「PRINTC 并列数量」设置值写入 `<数值变量>`。

```erb
PRINTCPERLINE RESULT:0
PRINTFORML 一行可并列 {RESULT:0} 个 PRINTC
```

### （式中函数形式）PRINTCPERLINE()
无参数，返回「PRINTC 并列数量」设置值。（注册为式中函数，供表达式使用。）

```erb
PRINTFORML 一行可并列 {PRINTCPERLINE()} 个 PRINTC
```

## 源码实现（emuera.em/Emuera）

- 注册（命令形式）：`Runtime/Script/Statements/FunctionIdentifier.cs:402`（`addFunction(FunctionCode.PRINTCPERLINE, argb[FunctionArgType.SP_GETINT], METHOD_SAFE | EXTENDED)`，源码注释「よく考えたら引数の仕様違うや」——即与普通式中函数参数规格不同，故未 METHOD 化）；switch 分发 `Runtime/Script/Process.ScriptProc.cs:554`
- 注册（式中函数形式）：`Runtime/Script/Statements/Function/Creator.cs:65`（`["PRINTCPERLINE"] = new GetPrintCPerLineMethod()`）
- 实现（命令形式）：`Runtime/Script/Process.ScriptProc.cs:554-559`；实现（式中函数形式）：`Runtime/Script/Statements/Function/Creator.Method.cs:2841`（类 `GetPrintCPerLineMethod`）

```text
# 命令形式（Process.ScriptProc 的 switch-case）
case PRINTCPERLINE:
    参数由 SP_GETINT 解析为 SpGetIntArgument（一个可赋值的变量引用）
    VarToken.SetValue(Config.PrintCPerLine)   # 把静态配置项 PrintCPerLine 的值写入目标变量

# 式中函数形式（GetPrintCPerLineMethod）
GetIntValue(...):
    return Config.PrintCPerLine               # 直接返回配置值；CanRestructure = true（可常量折叠）
```

## 备注

- zh 文档（Era-Chinese-Documentation）未收录该命令，语义仅以 ecd 为准。
- ecd 文档说默认值为 3，与源码 `Runtime/Config/ConfigData.cs:64` 的默认值 3 一致。
- 正值用于 `PRINT_PALAM`、`PRINT_SHOPITEM`（`Runtime/Script/Process.ScriptProc.cs:204/240`）以及系统训练菜单（`Runtime/Script/Process.SystemProc.cs:371/393`）：计满一组就刷新打印缓冲。格子太宽时仍可能提前折行。
- `Runtime/Script/Loader/ErbLoader.cs:424` 的计数仅作用于分析模式；普通脚本的 `PRINTC` 只负责补齐，运行时折行由 `UI/Game/PrintStringBuffer.cs` 按可绘制宽度决定。
- 命令形式与式中函数形式并存，二者读取同一配置项；命令形式只能写变量，式中函数形式用于表达式。

## 结果输出

<!-- AUTO:BEGIN ret -->
- RESULT:0：源码未显式写 RESULT；间接调用的行为未解析。
- RESULTS:0：源码未显式写 RESULTS；间接调用的行为未解析。
- RESULT:1：未定位到明确写入；间接调用未知。
- RESULTS:1：未定位到明确写入；间接调用未知。
- 角色/全局状态：未发现 SetValue 调用；其他赋值及间接调用的影响未解析。
- 权威源码：未找到任务指定 Creator/Method 文件内的注册/实现；行为未知。
- 文档源码引用：`Runtime/Config/ConfigData.cs:64`、`Runtime/Script/Statements/FunctionIdentifier.cs:402`、`Runtime/Script/Process.ScriptProc.cs:554`、`Runtime/Script/Statements/Function/Creator.cs:65`、`Runtime/Script/Process.ScriptProc.cs:554-559`、`Runtime/Script/Statements/Function/Creator.Method.cs:2841`、`Runtime/Script/Loader/ErbLoader.cs:424`。
<!-- AUTO:END ret -->

## 可执行示例

<!-- AUTO:BEGIN ex -->
- 已抽取 0 个可执行示例，其中 0 个带期望断言。
<!-- AUTO:END ex -->
