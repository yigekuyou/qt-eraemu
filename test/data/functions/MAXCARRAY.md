# MAXCARRAY

- **类别**：式中函数
- **签名**：
  - `int MAXCARRAY(var carray, int start = 0, int end = CHARANUM)`
  - `int MINCARRAY(var carray, int start = 0, int end = CHARANUM)`（同类的最小值版，一并记载）
- **文档来源**：`ecd/Expression.md`「内置表达式内函数一览」（仅签名目录）；`ecd/Command.md` 未收录；zh 套件未收录

## 语义

在角色编号范围 `[start, end)` 内扫描整数一维角色数组的同一列，返回最大值。`start` 默认 0，`end` 默认为 `CHARANUM`。要求 `0 <= start < CHARANUM` 且 `0 <= end <= CHARANUM`，按 64 位整数检查边界。`end <= start` 时仍返回角色 `start` 的该列值。没有登场角色时无法读取初值，调用报错。

## 用法

### MAXCARRAY(var carray, int start = 0, int end = CHARANUM)

- `carray`：整数一维角色数组。`CFLAG` 表示第 0 列，也可用 `CFLAG:列` 或 `CFLAG:角色号:列`。显式角色号由扫描范围替换，列下标须有效。
- `start`：起始角色编号（含），默认 0。
- `end`：结束角色编号（不含），默认 `CHARANUM`。

```erb
A = MAXCARRAY(CFLAG:2)              ; 全部角色 CFLAG 第 2 列的最大值
B = MAXCARRAY(CFLAG:0:2, 1, 3)      ; 角色 1、2 的同一列
```

### MINCARRAY(var carray, int start = 0, int end = CHARANUM)

参数同 `MAXCARRAY`，返回最小值。

```erb
C = MINCARRAY(CFLAG)
```

## 源码实现（emuera.em/Emuera）

- 注册：`Runtime/Script/Statements/Function/Creator.cs:96`（`["MAXCARRAY"] = new MaxArrayMethod(true)`）、`:98`（`["MINCARRAY"] = new MaxArrayMethod(true, false)`）
- 实现：`Runtime/Script/Statements/Function/Creator.Method.cs:3598`（`MaxArrayMethod`，`isCharaRange = true`；辅助 `Runtime/Script/Statements/Variable/VariableEvaluator.cs:478` `GetMaxArrayChara`）

```text
function MAXCARRAY/MINCARRAY(args, exm):
    vTerm = (VariableTerm)args[0]
    start = args[1] 存在 ? args[1].GetIntValue() : 0
    end   = args[2] 存在 ? args[2].GetIntValue() : CHARANUM
    p = vTerm.GetFixedVariableTerm(exm)
    if start >= CHARANUM or start < 0 or end > CHARANUM or end < 0:
        throw CodeEE(函数名 + 角色范围越界)
    ret = 变量[角色 start, 列 p.Index2]
    for i = start+1 to end-1:
        v = 变量[角色 i, 列 p.Index2]
        if (isMax and v > ret) or (not isMax and v < ret): ret = v
    return ret
```

## 备注

- ecd/Command.md 未收录本函数；语义依据 `ecd/Expression.md` 签名目录与源码推得。
- 只支持一维整数角色数组，包括 `#DIM CHARADATA` 声明的一维整数数组。

## 返回值

<!-- AUTO:BEGIN ret -->
- 返回 C# 类型：`long`（按注册实参推导）。
- 求值实现：GetIntValue（`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:3671-3689`）。
- 正常返回：`VariableEvaluator.GetMaxArrayChara(p, start, end, isMax)`（`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:3687`）。
- 边界/异常：条件 `(start >= charaNum || start < 0 || end > charaNum || end < 0)` 时抛 CodeEE（`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:3686`）。
- 权威源码定位：`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.cs:96`。
- 权威源码定位：`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:3598`。
- 文档源码引用：`Runtime/Script/Statements/Function/Creator.cs:96`、`Runtime/Script/Statements/Function/Creator.Method.cs:3598`、`Runtime/Script/Statements/Variable/VariableEvaluator.cs:478`。
<!-- AUTO:END ret -->

## 可执行示例

<!-- AUTO:BEGIN ex -->
- 已抽取 0 个可执行示例，其中 0 个带期望断言。
<!-- AUTO:END ex -->
