# PRINTFORMLCK

- **类别**：命令
- **签名**：PRINTFORMLCK <FORM格式文本>
- **文档来源**：`ecd/docs/translation/Command.md`（无独立小节，属于「### PRINT(|FORM)(C|LC)(|K|D)」系列说明）；`Era-Chinese-Documentation/docs/Command.md` 之 `### # Print(|Form)(C|LC)(|K|D)`（组合小节，涵盖本命令，无独立条目）

## 语义

PRINTC 系列的 FORM + LC + K 组合变体：先把参数当作 FORM 格式文本求值（`{...}`、`%...%` 等展开），再按 PRINTC 单元格宽度（默认 25）**左对齐**输出（右侧补半角空格）。`K` 后缀表示展开后的文本按 `FORCEKANA` 设定做假名转换。输出时应用 `SETCOLOR` 颜色。输出后不换行、不等待输入。受 `SKIPDISP` 影响。

## 用法

### PRINTFORMLCK <FORM格式文本>

- `<FORM格式文本>`：FORM 系参数（FORM_STR_NULLABLE），展开后输出。
- 对齐方式：左对齐（与 PRINTLC 相同）。
- 假名转换：应用 `FORCEKANA` 设定。

```erb
FORCEKANA 1
PRINTFORMLCK ありがとう{100}回
PRINTL
```

## 源码实现（emuera.em/Emuera）

- 注册：`Runtime/Script/Statements/FunctionIdentifier.cs:157`（`addPrintFunction(FunctionCode.PRINTFORMLCK)` → `PRINT_Instruction`，参数构造器 `FORM_STR_NULLABLE`）；枚举定义 `Runtime/Script/Statements/BuiltInFunctionCode.cs:300`
- 实现：`Runtime/Script/Statements/Instraction.Child.cs:84`（`PRINT_Instruction`，所有 PRINT 系变体共用）

```text
构造期（解析命令名 "PRINTFORMLCK"）：
    跳过 "PRINT"
    读到 "FORM" → 参数构造器 = FORM_STR_NULLABLE
    读到 "LC" → isLC = true；flag |= EXTENDED
    读到 "K" → flag |= ISPRINTKFUNC | EXTENDED
    不含 "D"、不含 N/L/W → flag |= METHOD_SAFE
    若名称未消耗完 → 抛 ExeEE

执行期 DoInstruction(exm, func, state)：
    若 Process.SkipPrint → 直接返回
    Console.UseUserStyle = true
    Console.UseSetColorStyle = true   ← 非 D 系：应用 SETCOLOR 颜色
    str = 参数 Term.GetStrValue(exm)  ← FORM 展开
    IsPrintKFunction() = true → str = exm.ConvertStringType(str)
        依 FORCEKANA：1=片假名、2=平假名、3=平假名+半角转全角、0=原样
    isLC = true → Console.PrintC(str, alignmentRight = false)
        左对齐：右侧补半角空格至 PrintCLength + 1 个字节宽
    Console.UseSetColorStyle = true（恢复）
```

## 备注

- 两套文档均无 PRINTFORMLCK 独立条目，语义依据 ecd 文档「PRINT(|FORM)(C|LC)(|K|D)」系列说明与源码推导。
- 注册顺序上 PRINTFORMLCK 排在 PRINTFORMCK 之后、PRINTCD 之前（FunctionIdentifier.cs:157）。

## 结果输出

<!-- AUTO:BEGIN ret -->
- RESULT:0：源码未显式写 RESULT；间接调用的行为未解析。
- RESULTS:0：源码未显式写 RESULTS；间接调用的行为未解析。
- RESULT:1：未定位到明确写入；间接调用未知。
- RESULTS:1：未定位到明确写入；间接调用未知。
- 角色/全局状态：未发现 SetValue 调用；其他赋值及间接调用的影响未解析。
- 权威源码：未找到任务指定 Creator/Method 文件内的注册/实现；行为未知。
- 文档源码引用：`Runtime/Script/Statements/FunctionIdentifier.cs:157`、`Runtime/Script/Statements/BuiltInFunctionCode.cs:300`、`Runtime/Script/Statements/Instraction.Child.cs:84`。
<!-- AUTO:END ret -->

## 可执行示例

<!-- AUTO:BEGIN ex -->
- 已抽取 0 个可执行示例，其中 0 个带期望断言。
<!-- AUTO:END ex -->
