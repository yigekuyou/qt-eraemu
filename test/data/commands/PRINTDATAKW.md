# PRINTDATAKW

- **类别**：命令（EXTENDED，块结构指令）
- **签名**：`PRINTDATAKW <数值变量>`（数值变量可省略）……块体……`ENDDATA`
- **文档来源**：`ecd/docs/translation/Command.md` 之 `### PRINTDATA(|K|D)(|L|W)`；`Era-Chinese-Documentation/docs/Command.md` 之 `### # PrintData(|K|D)(|L|W)`（zh 文档该节内容残缺，仅格式骨架）

## 语义

PRINTDATA 的 `K`+`W` 组合变体：在 `PRINTDATAKW` 与 `ENDDATA` 之间的候选中随机选一个显示，绘制时应用 `FORCEKANA` 假名转换设置，**显示后换行并等待用户输入**。其余语义与 PRINTDATA 完全相同：带数值变量参数时把随机选中的编号（0 起）回写该变量；无候选时直接继续；块内只允许 DATA 系语法，不能嵌套 PRINTDATA 系或 STRDATA，块内不能定义标签。

## 用法

### PRINTDATAKW（省略数值变量）
随机显示一个候选（应用 FORCEKANA）后换行并等待输入。

```erb
FORCEKANA 1
PRINTDATAKW
	DATA ようこそ。
ENDDATA
```

### PRINTDATAKW <数值变量>
同上，并把随机选中的编号（0 起）写入 `<数值变量>`。

```erb
PRINTDATAKW RESULT:0
	DATA あ
	DATA い
ENDDATA
```

## 源码实现（emuera.em/Emuera）

- 注册：`Runtime/Script/Statements/FunctionIdentifier.cs:167`（`addPrintDataFunction(FunctionCode.PRINTDATAKW)`）；块配对表 `Runtime/Script/Statements/FunctionIdentifier.cs:479`（`funcMatch[PRINTDATAKW] = "ENDDATA"`）；枚举 `Runtime/Script/Statements/BuiltInFunctionCode.cs:310`
- 实现类：`Runtime/Script/Statements/Instraction.Child.cs:225-310`（`PRINT_DATA_Instruction`，与 PRINTDATA 共用）
- 参数解析：`Runtime/Script/Statements/ArgumentBuilder.cs:1733-1752`（`VAR_INT_ArgumentBuilder` → `PrintDataArgument`）；候选收集与加载期检查：`Runtime/Script/Loader/ErbLoader.cs:1269-1296`、`1345-1378`

```text
构造 PRINT_DATA_Instruction("PRINTDATAKW"):
    flag = EXTENDED | IS_PRINT | IS_PRINTDATA | PARTIAL
    参数构造器 = VAR_INT（可选单个可赋值数值变量）
    跳过 "PRINTDATA" 后剩余 "KW":
        匹配 "K" → flag |= ISPRINTKFUNC | EXTENDED，跳过 'K'
        不匹配 D、不匹配 "L"
        匹配 "W" → flag |= PRINT_NEWLINE | PRINT_WAITINPUT，跳过 'W'
    名字解析完，正常

执行期 DoInstruction（与 PRINTDATA 相同，K、W 标志生效）:
    若全局 SkipPrint → 返回
    Console.UseUserStyle = true; UseSetColorStyle = true   # 无 D，应用 SETCOLOR
    若 dataList 为空 → JumpTo(ENDDATA) 返回
    choice = GetNextRand(dataList.Count)
    若带数值变量参数: 写入 choice
    对候选内每行:
        str = 求值结果
        若 IsPrintKFunction: str = ConvertStringType(str)   # K：假名转换
        Console.Print(str)
        候选内部行间 NewLine()
    IsNewLine() 或 IsWaitInput() 成立 → Console.NewLine()    # W：换行
    IsWaitInput() 成立 → Console.ReadAnyKey()               # W：等待输入
    JumpTo(ENDDATA)
```

## 备注

- zh 文档该节正文残缺，语义以 ecd 与源码为准。
- `K` 的实现见 PRINTDATAK.md（`ConvertStringType`，`Runtime/Script/Statements/ExpressionMediator.cs:64`）；`W` = 换行 + `ReadAnyKey()` 等待。
- ecd 引用的旧 Readme 称数值变量「根据变量值进入指定编号的 DATA」，与源码（随机后回写编号）不符，见 PRINTDATA.md 备注。

## 结果输出

<!-- AUTO:BEGIN ret -->
- RESULT:0：源码未显式写 RESULT；间接调用的行为未解析。
- RESULTS:0：源码未显式写 RESULTS；间接调用的行为未解析。
- RESULT:1：未定位到明确写入；间接调用未知。
- RESULTS:1：未定位到明确写入；间接调用未知。
- 角色/全局状态：未发现 SetValue 调用；其他赋值及间接调用的影响未解析。
- 权威源码：未找到任务指定 Creator/Method 文件内的注册/实现；行为未知。
- 文档源码引用：`Runtime/Script/Statements/FunctionIdentifier.cs:167`、`Runtime/Script/Statements/FunctionIdentifier.cs:479`、`Runtime/Script/Statements/BuiltInFunctionCode.cs:310`、`Runtime/Script/Statements/Instraction.Child.cs:225-310`、`Runtime/Script/Statements/ArgumentBuilder.cs:1733-1752`、`Runtime/Script/Loader/ErbLoader.cs:1269-1296`、`Runtime/Script/Statements/ExpressionMediator.cs:64`。
<!-- AUTO:END ret -->

## 可执行示例

<!-- AUTO:BEGIN ex -->
- 已抽取 0 个可执行示例，其中 0 个带期望断言。
<!-- AUTO:END ex -->
