# TOFULL

- **类别**：式中函数
- **签名**：str TOFULL(str value)
- **文档来源**：`ecd/Expression.md`（签名表）、`ecd/Command.md`「### TOFULL」

## 语义

把参数字符串中的**半角字符转换为全角**后返回。没有对应全角字符的字符保持原样。转换由 .NET 的 `StrConv(str, VbStrConv.Wide, 语言)` 完成，按 `Config.Language` 指定的区域设置进行。

也可以写成独立命令形式 `TOFULL <字符串表达式>`，结果存入 `RESULTS:0`。

## 用法

### str TOFULL(str value)

- `value`：要转换的字符串表达式。

```erb
STR '= TOFULL("ABC123")     ; STR = "ＡＢＣ１２３"
STR '= TOFULL("ｱｲｳ")         ; STR = "アイウ"
STR '= TOFULL("漢字!")      ; "漢字"无变化，"!" → "！"
```

## 源码实现（emuera.em/Emuera）

- 注册：`Runtime/Script/Statements/Function/Creator.cs:125`（`["TOFULL"] = new StrChangeStyleMethod(StrFormType.Full)`）
- 实现：`Runtime/Script/Statements/Function/Creator.Method.cs:4547`（`private sealed class StrChangeStyleMethod`，`strType = StrFormType.Full`）

```text
函数 TOFULL(value):                       ; StrFormType.Full 分支
    若 value 为 null 或空串:
        返回 ""
    返回 Microsoft.VisualBasic.Strings.StrConv(value, VbStrConv.Wide, Config.Language)
        ; Wide = 半角 → 全角；无全角对应的字符由 StrConv 保持原样
```

## 备注

- 与 `TOUPPER`/`TOLOWER`/`TOHALF` 共用 `StrChangeStyleMethod` 类，仅 `StrFormType` 枚举不同（Upper=0, Lower=1, Half=2, Full=3）。
- 文档说「没有对应全角字符的全角字符保持原样」——按文档上下文应为"没有对应全角字符的字符保持原样"，是文档措辞的小瑕疵；`StrConv` 的实际行为与之相符（无法宽字符化的字符原样保留）。
- 转换结果依赖 `Config.Language` 区域设置，不同语言环境下个别字符的转换可能不同（文档未提及此点）。

## 返回值

<!-- AUTO:BEGIN ret -->
- 返回 C# 类型：`string`（实现类 ReturnType）。
- 求值实现：GetStrValue（`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:4564-4581`）。
- 共享实现：共享实现按 `switch(strType)` 分派，本注册名不在 case 列表中。
- 正常返回：当 `str == null || string.IsNullOrEmpty(str)` 时 `""`（`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:4568`）；当 `switch(strType) == "StrFormType.Upper"` 时 `str.ToUpper()`（`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:4572`）；当 `switch(strType) == "StrFormType.Lower"` 时 `str.ToLower()`（`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:4574`）；当 `switch(strType) == "StrFormType.Half"` 时 `Microsoft.VisualBasic.Strings.StrConv(str, Microsoft.VisualBasic.VbStrConv.Narrow, Config.Language)`（`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:4576`）；当 `switch(strType) == "StrFormType.Full"` 时 `Microsoft.VisualBasic.Strings.StrConv(str, Microsoft.VisualBasic.VbStrConv.Wide, Config.Language)`（`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:4578`）；`""`（`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:4580`）。
- 边界/异常：GetIntValue/GetStrValue 中未找到显式 CodeEE；依赖的被调函数异常未解析。
- 权威源码定位：`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.cs:125`。
- 权威源码定位：`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:4547`。
- 文档源码引用：`Runtime/Script/Statements/Function/Creator.cs:125`、`Runtime/Script/Statements/Function/Creator.Method.cs:4547`。
<!-- AUTO:END ret -->

## 可执行示例

<!-- AUTO:BEGIN ex -->
- 已抽取 1 个可执行示例，其中 0 个带期望断言。
- test/data/functions/TOFULL.md 示例 1：`DOC_EXAMPLE_TOFULL_1`，仅执行，不校验结果。
<!-- AUTO:END ex -->
