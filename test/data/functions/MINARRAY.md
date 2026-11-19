# MINARRAY

- **类别**：式中函数
- **签名**：
  - `int MINARRAY(var array, int start = 0, int end = ※)`
- **文档来源**：`ecd/Expression.md`「内置表达式内函数一览」（仅签名目录）；`ecd/Command.md` 未收录；zh 套件未收录

## 语义

返回一维整数数组在 `[start, end)` 范围内的最小值。`start` 默认 0，`end` 默认为数组长度。要求 `0 <= start < 数组长度` 且 `0 <= end <= 数组长度`，按 64 位整数检查边界。以 `start` 处的元素为初值，`end <= start` 时返回该元素。

## 用法

### MINARRAY(var array, int start = 0, int end = 数组长度)

- `array`：整数一维数组变量，可以是常数数组或角色数组。对角色数组固定角色号（省略时用 `TARGET`），沿元素维扫描。传入的原变量下标也须有效。
- `start`：起始下标（含），默认 0。
- `end`：结束下标（不含），默认数组长度。

```erb
A = MINARRAY(DAYS)              ; DAYS 全体元素的最小值
B = MINARRAY(PALAM, 2, 8)       ; PALAM[2]～PALAM[7] 的最小值
```

## 源码实现（emuera.em/Emuera）

- 注册：`Runtime/Script/Statements/Function/Creator.cs:97`（`["MINARRAY"] = new MaxArrayMethod(false, false)`）
- 实现：`Runtime/Script/Statements/Function/Creator.Method.cs:3598`（`MaxArrayMethod`，`isCharaRange = false, isMax = false`；辅助 `Runtime/Script/Statements/Variable/VariableEvaluator.cs:457` `GetMaxArray`）

```text
function MINARRAY(args, exm):
    vTerm = (VariableTerm)args[0]
    start = args[1] 存在 ? args[1].GetIntValue() : 0
    end   = args[2] 存在 ? args[2].GetIntValue() : vTerm.GetLength()
    p = vTerm.GetFixedVariableTerm(exm)
    p.IsArrayRangeValid(start, end, "MINARRAY", 2, 3)
    ; start == 数组长度时，读取初值越界
    ret = 元素[start]
    for i = start+1 to end-1:
        if 元素[i] < ret: ret = 元素[i]
    return ret
```

## 备注

- ecd/Command.md 未收录本函数；语义依据 `ecd/Expression.md` 签名目录与源码推得。
- 只支持整数一维数组；不支持字符串数组和二重/三重数组。

## 返回值

<!-- AUTO:BEGIN ret -->
- 返回 C# 类型：`long`（按注册实参推导）。
- 求值实现：GetIntValue（`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:3671-3689`）。
- 正常返回：`VariableEvaluator.GetMaxArray(p, start, end, isMax)`（`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:3680`）。
- 边界/异常：`IsArrayRangeValid` 检查原变量下标和范围边界（`Function/Creator.Method.cs:3679`）；`start` 等于数组长度时，`VariableEvaluator.GetMaxArray` 的初值读取越界。
- 权威源码定位：`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.cs:97`。
- 权威源码定位：`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:3598`。
- 文档源码引用：`Runtime/Script/Statements/Function/Creator.cs:97`、`Runtime/Script/Statements/Function/Creator.Method.cs:3598`、`Runtime/Script/Statements/Variable/VariableEvaluator.cs:457`。
<!-- AUTO:END ret -->

## 可执行示例

<!-- AUTO:BEGIN ex -->
- 已抽取 0 个可执行示例，其中 0 个带期望断言。
<!-- AUTO:END ex -->
