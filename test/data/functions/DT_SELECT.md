# DT_SELECT

- **类别**：式中函数（EM 私家版扩展，DataTable 函数族）
- **签名**：int DT_SELECT(str 数据表名{, str 过滤表达式{, str 排序表达式{, ref int 输出数组}}})
- **文档来源**：两套中文文档与 EM/EE readme 均未收录，语义据源码

## 语义

按条件筛选行并返回命中**行数**，同时把命中行的 `id` 写入整数数组（默认写入系统整数数组 `RESULT`）。

- 过滤/排序直接交给 .NET `System.Data.DataTable.Select(filter, sort)`（`Runtime/Script/Statements/Function/Creator.Method.cs:1698-1700`），所以**语法是 DataTable 的过滤语法**，不是 EraBasic 表达式：
  - 过滤示例：`"id > 3"`、`"lv >= 10 AND lv < 20"`、`"name = '甲'"`（字符串字面量用**单引号**）；
  - 排序示例：`"id"`、`"lv DESC"`、`"name ASC, lv DESC"`；
  - 语法不合法的过滤/排序会由 .NET 抛异常（非 CodeEE，属未捕获异常，推定）。
- 四种实参形态（`OmitStart = 1`，从第 2 参起可省）：

| 写法 | 过滤 | 排序 | 输出目标 | 写入布局 |
|---|---|---|---|---|
| `DT_SELECT(表)` | 无 | 无 | `RESULT` 系统数组 | `RESULT:0` = 行数，`RESULT:1..` = 各 id |
| `DT_SELECT(表, 过滤)` | 有 | 无 | `RESULT` | 同上 |
| `DT_SELECT(表, 过滤, 排序)` | 有 | 有 | `RESULT` | 同上 |
| `DT_SELECT(表, 过滤, 排序, 数组)` | 有 | 有 | 调用者数组 | `数组:0..` = 各 id（**不含**计数） |

- 返回值恒为**命中行数**（不是写入个数）：即使 `RESULT` 容量不足，多余 id 被丢弃，返回值仍为全量命中数。写入 `RESULT` 时实际写入上限是 `RESULT 数组长度 - 1`；写调用者数组时上限是数组长度。
- 表不存在 → `-1`，且不改写输出数组。
- 过滤/排序实参可以**留空**：源码用 `arguments[i] != null ? ... : null` 判空，空 → 跳过该参数。空位仍占据参数位置，例如 `DT_SELECT "t", , "id", IDS` 是 4 参数组形态；行尾多余逗号不增加参数。语句形态按顶层逗号切分，字符串中的逗号不参与切分。
- 与 `DT_ROW_REMOVE` 配合时应优先使用自定义 ID 数组：默认 `RESULT:0` 是计数，不是 ID，且批量删除忽略数组实参下标；不能用 `RESULT:1` 让它跳过计数。另须把待处理数量限制为实际输出容量。

## 变量与调用方式

表名参数是字符串表达式的**值**，用于查 `VariableData.DataDataTables`，不是 ERB 变量名或变量别名；传 `TABLEKEY` 等价于传它当时保存的字符串，随后改写 TABLEKEY 不会重命名表。

参数签名中的 `ref` 表示必须传符合类型/维度的变量，不要求 `#DIM REF` / `#DIMS REF` 声明；普通 `#DIM IDS, 100`、`#DIMS COLS, 10` 即可。数组接口通过 `Identifier.GetArray()` 取底层整数组，从下标 0 开始，实参中的元素下标不充当起点。

表达式返回值交给外层表达式；裸写整数函数语句则在求值之后把返回值写入 `RESULT:0`，裸写字符串函数语句则写入 `RESULTS:0`（`Instraction.Child.cs:579-598`）。详见 [XML/DT 与变量](../language/xml_dt_variables.md)。

本函数的数组实参是第 4 参数 `RefInt1D`（`Creator.Method.cs:1681-1712`），只覆盖实际写入的前缀，保留尾项；零命中时调用者数组不变，默认输出只把 `RESULT:0` 置 0。每个输出值是第 0 列转成 `long`，对 `DT_CREATE` 的表是行 ID，既不是行序号也不是后续 `DT_CELL_GET` 默认的行位置。

自定义数组不存计数：`N = DT_SELECT("t", , , IDS:5)` 会从 `IDS:0` 写 ID，N 保存总命中数，RESULT 不因这个表达式调用自动赋值；裸写 `DT_SELECT "t", , , IDS` 则另外把命中数写入 `RESULT:0`。若显式把 `RESULT` 当第 4 参数，函数先从 `RESULT:0` 写 ID，裸写语句随后又以计数覆盖第一个 ID。

## 用法

### int DT_SELECT(str 数据表名{, str 过滤{, str 排序}})（结果写入 RESULT）
```erb
#DIM i
DT_CREATE "t"
DT_COLUMN_ADD "t", "name", "string"
DT_COLUMN_ADD "t", "lv", "int32"
DT_ROW_ADD "t", "name", "甲", "lv", 10
DT_ROW_ADD "t", "name", "乙", "lv", 30
DT_ROW_ADD "t", "name", "丙", "lv", 20

PRINTFORML {DT_SELECT("t", "lv >= 20")}     ;→ 2
FOR i, 1, MIN(RESULT:0, VARSIZE("RESULT") - 1) + 1
	PRINTFORML 命中 id = {RESULT:i}
NEXT
; FOR 结束值不包含在循环中，上面的 +1 保证遍历到最后一个已写入的 ID。
PRINTFORML {DT_SELECT("t", "lv >= 20", "lv DESC")}   ;→ 2（按 lv 降序写入 RESULT:1..）
```

### int DT_SELECT(str 数据表名{, str 过滤{, str 排序}}, ref int 输出数组)
```erb
#DIM IDS, 100
PRINTFORML {DT_SELECT("t", "name = '甲'", "id", IDS)}   ;→ 1
PRINTFORML IDS:0                                        ;→ 命中行的 id
```

## 源码实现（emuera.em/Emuera）

- 注册：`Runtime/Script/Statements/Function/Creator.cs:303`（`["DT_SELECT"] = new DataTableSelectMethod()`）
- 实现：`Runtime/Script/Statements/Function/Creator.Method.cs:1679`（`DataTableSelectMethod`）
- 系统数组：`RESULT`（整数组）为 `Runtime/Script/Statements/Variable/VariableEvaluator.cs:2492`（`RESULT_ARRAY`）

```text
构造（Creator.Method.cs:1681-1688）:
    返回类型 = long
    argumentTypeArrayEx = [{ String, String, String, RefInt1D }, OmitStart = 1]
    ; 只有表名必填；第 2/3/4 参均可省（第 4 参必须是一维整数数组变量）
    CanRestructure = false

GetIntValue(exm, args)（Creator.Method.cs:1689-1713）:
    key = args[0]；dict = ...DataDataTables
    if !dict.ContainsKey(key): return -1
    dt = dict[key]
    filter = (args.Count > 1) ? (args[1] != null ? args[1] 的字符串值 : null) : null
    sort   = (args.Count > 2) ? (args[2] != null ? args[2] 的字符串值 : null) : null
    if sort != null:   res = dt.Select(filter, sort)
    elif filter != null: res = dt.Select(filter)
    else:              res = dt.Select()
    toResult = (args.Count != 4)                  ; 没给输出数组 → 写 RESULT
    output = toResult ? GlobalStatic.VEvaluator.RESULT_ARRAY
                      : (args[3] as VariableTerm).Identifier.GetArray() as long[]
    if res != null:
        count = min(res.Length, toResult ? output.Length - 1 : output.Length)
        for i = 0..count-1:
            output[toResult ? i + 1 : i] = (long)res[i][0]     ; 取命中行的第 0 列 = id
        if toResult: output[0] = res.Length                    ; RESULT:0 = 命中数
        return res.Length                                      ; 返回命中行数
    if toResult: output[0] = 0
    return 0
```

## 备注

- 无既有文档可对照。
- 取的是`res[i][0]`，即表中**第 0 列**的值；`DT_CREATE` 建的表中第 0 列就是 `id`。若用 `DT_FROMXML` 导入的表不含 `id` 或第 0 列不是 id，本函数写出的就是那一列的值（推定）。
- 返回值与写入量可能不一致（容量不足时），这是与 `ENUMFILES`/`ENUMFUNC*` 系列（返回写入量）不同的一点。
- 过滤表达式里字符串用单引号是 .NET 约定；用双引号会被解析为**列名**而非字面量（.NET 语义，推定），写错通常报解析异常。

## 返回值

<!-- AUTO:BEGIN ret -->
- 返回 C# 类型：`long`（按注册实参推导）。
- 求值实现：GetIntValue（`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:1689-1713`）。
- 正常返回：当 `!dict.ContainsKey(key)` 时 `-1`（`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:1693`）；当 `res != null` 时 `res.Length`（`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:1709`）；`0`（`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:1712`）。
- 边界/异常：GetIntValue 中未找到显式 CodeEE；依赖的被调函数异常未解析。
- 权威源码定位：`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.cs:303`。
- 权威源码定位：`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:1679`。
- 文档源码引用：`Runtime/Script/Statements/Function/Creator.Method.cs:1698-1700`、`Instraction.Child.cs:579-598`、`Creator.Method.cs:1681-1712`、`Runtime/Script/Statements/Function/Creator.cs:303`、`Runtime/Script/Statements/Function/Creator.Method.cs:1679`、`Runtime/Script/Statements/Variable/VariableEvaluator.cs:2492`。
<!-- AUTO:END ret -->

## 可执行示例

<!-- AUTO:BEGIN ex -->
- 已抽取 0 个可执行示例，其中 0 个带期望断言。
<!-- AUTO:END ex -->
