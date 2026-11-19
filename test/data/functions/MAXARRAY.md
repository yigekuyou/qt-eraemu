# MAXARRAY

- **类别**：式中函数
- **签名**：
  - `int MAXARRAY(var array, int start = 0, int end = ※)`
  - `int MINARRAY(var array, int start = 0, int end = ※)`
  - `int MAXCARRAY(var carray, int start = 0, int end = CHARANUM)`
  - `int MINCARRAY(var carray, int start = 0, int end = CHARANUM)`
- **文档来源**：`ecd/Expression.md`「内置表达式内函数一览」（仅签名目录，四个名字各自一行）；`ecd/Command.md` 未收录；zh 套件未收录

## 语义

`MAXARRAY` 和 `MINARRAY` 沿整数一维数组的元素维扫描，支持常数数组与指定角色的一维数组。`MAXCARRAY` 和 `MINCARRAY` 沿角色维扫描整数一维角色数组的同一列。四者的 `start` 默认 0，`end` 分别默认为数组长度和 `CHARANUM`，均为右开边界。

普通版要求 `0 <= start < 数组长度` 且 `0 <= end <= 数组长度`。角色版要求 `0 <= start < CHARANUM` 且 `0 <= end <= CHARANUM`。先按 64 位整数检查边界，越界报错。结果以 `start` 处的值为初值，所以 `end <= start` 时返回该值。

## 用法

### MAXARRAY(var array, int start = 0, int end = 数组长度)

- `array`：整数一维数组变量。角色数组可写为 `CFLAG:角色号:下标`，也可省略角色号使用 `TARGET`。范围参数替换元素下标，但原变量下标也须有效。
- `start`：起始下标（含），默认 0。
- `end`：结束下标（不含），默认数组长度。

```erb
A = MAXARRAY(DAYS)          ; DAYS 全体元素的最大值
B = MAXARRAY(PALAM, 0, 10)  ; PALAM 前 10 个元素的最大值
```

### MINARRAY(var array, int start = 0, int end = 数组长度)

参数同 `MAXARRAY`，返回最小值。

```erb
C = MINARRAY(DAYS)
```

### MAXCARRAY(var carray, int start = 0, int end = CHARANUM)

- `carray`：整数一维角色数组变量。`CFLAG` 表示第 0 列，`CFLAG:列` 和 `CFLAG:角色号:列` 均可选择列，扫描时角色号由范围决定。
- `start`：起始角色编号（含），默认 0。
- `end`：结束角色编号（不含），默认 `CHARANUM`。

```erb
D = MAXCARRAY(CFLAG:2)      ; 所有角色 CFLAG 第 2 列的最大值
```

### MINCARRAY(var carray, int start = 0, int end = CHARANUM)

参数同 `MAXCARRAY`，返回最小值。

```erb
E = MINCARRAY(CFLAG, 0, CHARANUM)
```

## 源码实现（emuera.em/Emuera）

- 注册：`Runtime/Script/Statements/Function/Creator.cs:95`（`MAXARRAY`）、`:96`（`MAXCARRAY = new MaxArrayMethod(true)`）、`:97`（`MINARRAY = new MaxArrayMethod(false, false)`）、`:98`（`MINCARRAY = new MaxArrayMethod(true, false)`）
- 实现：`Runtime/Script/Statements/Function/Creator.Method.cs:3598`（`MaxArrayMethod`；辅助 `Runtime/Script/Statements/Variable/VariableEvaluator.cs:457` `GetMaxArray`、`:478` `GetMaxArrayChara`）

```text
function MAXARRAY/MINARRAY/MAXCARRAY/MINCARRAY(args, exm):
    vTerm = (VariableTerm)args[0]     ; 必须是变量
    start = args[1] 存在 ? args[1].GetIntValue() : 0
    end   = args[2] 存在 ? args[2].GetIntValue()
            : isCharaRange ? CHARANUM : vTerm.GetLength()
    p = vTerm.GetFixedVariableTerm(exm)
    if not isCharaRange:              ; MAXARRAY / MINARRAY
        p.IsArrayRangeValid(start, end, funcName, 2, 3)
        ; start/end < 0 或 > 数组长度 → CodeEE（提示第 2/3 参数越界）
        ; start == 数组长度 → 初值读取越界
        return GetMaxArray(p, start, end, isMax)
    else:                             ; MAXCARRAY / MINCARRAY
        if start >= CHARANUM or start < 0 or end > CHARANUM or end < 0:
            throw CodeEE(角色范围越界)
        return GetMaxArrayChara(p, start, end, isMax)

function GetMaxArray(p, start, end, isMax):
    ret = 元素[start]
    for i = start+1 to end-1:
        v = 元素[i]
        if (isMax and v > ret) or (not isMax and v < ret): ret = v
    return ret
    ; GetMaxArrayChara 同理，把 i 当作角色编号取值
```

## 备注

- ecd/Command.md 未收录这四个函数的小节，语义依据 `ecd/Expression.md` 签名目录（`end = ※` 表示"数组长度"）与源码推得。
- `CanRestructure = false`。

## 返回值

<!-- AUTO:BEGIN ret -->
- 返回 C# 类型：`long`（按注册实参推导）。
- 求值实现：GetIntValue（`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:3671-3689`）。
- 正常返回：`VariableEvaluator.GetMaxArray(p, start, end, isMax)`（`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:3680`）。
- 边界/异常：`IsArrayRangeValid` 检查原变量下标和范围边界（`Function/Creator.Method.cs:3679`）；`start` 等于数组长度时，`VariableEvaluator.GetMaxArray` 的初值读取越界。
- 权威源码定位：`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.cs:95`。
- 权威源码定位：`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:3598`。
- 文档源码引用：`Runtime/Script/Statements/Function/Creator.cs:95`、`Runtime/Script/Statements/Function/Creator.Method.cs:3598`、`Runtime/Script/Statements/Variable/VariableEvaluator.cs:457`。
<!-- AUTO:END ret -->

## 可执行示例

<!-- AUTO:BEGIN ex -->
- 已抽取 0 个可执行示例，其中 0 个带期望断言。
<!-- AUTO:END ex -->
