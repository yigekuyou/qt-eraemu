# STRLENSU

> 来源范围：本文的“本仓库”“当前实现”在描述语义、注册或源码行为时，指 C# 参考树 `emuera.em/Emuera/`；其他 C# 版本另按文中路径标注。资料收录范围仍指仓库内的参考材料。

- **类别**：式中函数
- **签名**：int STRLENSU(str s)
- **文档来源**：`ecd/Expression.md`（签名表）、`ecd/Command.md`「### STRLENSU」

## 语义

`STRLENS` 的 Unicode 版：返回字符串 `s` 的字符数（.NET 字符串长度），全角字符也按 1 个字符计算，不做任何编码字节换算。

也可以写成独立命令形式 `STRLENSU <表达式>`，此时返回值存入 `RESULT:0`。与命令 `STRLENU`（`STRLEN` 的 Unicode 版命令）语义相同，只是参数可以是任意字符串表达式。

## 用法

### int STRLENSU(str s)

- `s`：要测量长度的字符串表达式。

```erb
A = STRLENSU("abc") ; ==> int:3
```

```erb
B = STRLENSU("あいう") ; ==> int:3
```

## 源码实现（emuera.em/Emuera）

- 注册：`Runtime/Script/Statements/Function/Creator.cs:114`（`["STRLENSU"] = new StrlenuMethod()`）
- 实现：`Runtime/Script/Statements/Function/Creator.Method.cs:4243`（`private sealed class StrlenuMethod`）

```text
函数 STRLENSU(s):
    返回 s.Length        ; 直接取 .NET 字符串（UTF-16）长度，无任何换算
```

## 备注

- 文档（`ecd/Command.md`）称其为 `STRLENS` 的 Unicode 版、区别是全角字符算 1 个字符，与源码完全一致。
- 本仓库中 `STRLENSU` 仅注册为式中函数；注册为命令的是 `STRLENU`（`Runtime/Script/Statements/FunctionIdentifier.cs:263`）。没有同名的独立命令实现。

## 返回值

<!-- AUTO:BEGIN ret -->
- 返回 C# 类型：`long`（按注册实参推导）。
- 求值实现：GetIntValue（`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:4251-4255`）。
- 正常返回：`str.Length`（`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:4254`）。
- 边界/异常：GetIntValue 中未找到显式 CodeEE；依赖的被调函数异常未解析。
- 权威源码定位：`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.cs:114`。
- 权威源码定位：`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:4243`。
- 文档源码引用：`Runtime/Script/Statements/Function/Creator.cs:114`、`Runtime/Script/Statements/Function/Creator.Method.cs:4243`、`Runtime/Script/Statements/FunctionIdentifier.cs:263`。
<!-- AUTO:END ret -->

## 可执行示例

## 可执行示例

<!-- AUTO:BEGIN ex -->
- 已抽取 2 个可执行示例，其中 2 个带期望断言。
- test/data/functions/STRLENSU.md 示例 1；期望来源：文档示例：`DOC_EXAMPLE_STRLENSU_1`，文档期望 `int:3`。
- test/data/functions/STRLENSU.md 示例 2；期望来源：文档示例：`DOC_EXAMPLE_STRLENSU_2`，文档期望 `int:3`。
<!-- AUTO:END ex -->
