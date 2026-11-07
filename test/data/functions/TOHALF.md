# TOHALF

- **类别**：式中函数
- **签名**：str TOHALF(str value)
- **文档来源**：`ecd/Expression.md`（签名表）、`ecd/Command.md`「### TOHALF」

## 语义

把参数字符串中的**全角字符转换为半角**后返回。没有对应半角字符的全角字符保持原样。转换由 .NET 的 `StrConv(str, VbStrConv.Narrow, 语言)` 完成，按 `Config.Language` 指定的区域设置进行。

也可以写成独立命令形式 `TOHALF <字符串表达式>`，结果存入 `RESULTS:0`。

## 用法

### str TOHALF(str value)

- `value`：要转换的字符串表达式。

```erb
STR '= TOHALF("ＡＢＣ１２３")   ; STR = "ABC123"
STR '= TOHALF("アイウ")          ; STR = "ｱｲｳ"
STR '= TOHALF("漢字！")          ; "漢字"无对应半角，保持原样；"！" → "!"
```

## 源码实现（emuera.em/Emuera）

- 注册：`Runtime/Script/Statements/Function/Creator.cs:124`（`["TOHALF"] = new StrChangeStyleMethod(StrFormType.Half)`）
- 实现：`Runtime/Script/Statements/Function/Creator.Method.cs:4547`（`private sealed class StrChangeStyleMethod`，`strType = StrFormType.Half`）

```text
函数 TOHALF(value):                       ; StrFormType.Half 分支
    若 value 为 null 或空串:
        返回 ""
    返回 Microsoft.VisualBasic.Strings.StrConv(value, VbStrConv.Narrow, Config.Language)
        ; Narrow = 全角 → 半角；无半角对应的字符由 StrConv 保持原样
```

## 备注

- 与 `TOUPPER`/`TOLOWER`/`TOFULL` 共用 `StrChangeStyleMethod` 类，仅 `StrFormType` 枚举不同（Upper=0, Lower=1, Half=2, Full=3）。
- 文档描述与源码行为一致，无冲突；转换依赖 `Config.Language` 区域设置（文档未提及）。

## 返回值

<!-- AUTO:BEGIN ret -->
- 返回 C# 类型：`string`（实现类 ReturnType）。
- 求值实现：GetStrValue（`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:4564-4581`）。
- 共享实现：共享实现按 `switch(strType)` 分派，本注册名不在 case 列表中。
- 正常返回：当 `str == null || string.IsNullOrEmpty(str)` 时 `""`（`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:4568`）；当 `switch(strType) == "StrFormType.Upper"` 时 `str.ToUpper()`（`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:4572`）；当 `switch(strType) == "StrFormType.Lower"` 时 `str.ToLower()`（`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:4574`）；当 `switch(strType) == "StrFormType.Half"` 时 `Microsoft.VisualBasic.Strings.StrConv(str, Microsoft.VisualBasic.VbStrConv.Narrow, Config.Language)`（`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:4576`）；当 `switch(strType) == "StrFormType.Full"` 时 `Microsoft.VisualBasic.Strings.StrConv(str, Microsoft.VisualBasic.VbStrConv.Wide, Config.Language)`（`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:4578`）；`""`（`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:4580`）。
- 边界/异常：GetIntValue/GetStrValue 中未找到显式 CodeEE；依赖的被调函数异常未解析。
- 权威源码定位：`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.cs:124`。
- 权威源码定位：`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:4547`。
- 文档源码引用：`Runtime/Script/Statements/Function/Creator.cs:124`、`Runtime/Script/Statements/Function/Creator.Method.cs:4547`。
<!-- AUTO:END ret -->

## 可执行示例

<!-- AUTO:BEGIN ex -->
- 已抽取 1 个可执行示例，其中 0 个带期望断言。
- test/data/functions/TOHALF.md 示例 1：`DOC_EXAMPLE_TOHALF_1`，仅执行，不校验结果。
<!-- AUTO:END ex -->
