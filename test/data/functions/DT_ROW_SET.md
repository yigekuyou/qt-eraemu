# DT_ROW_SET

- **类别**：式中函数（EM 私家版扩展，DataTable 函数族）
- **签名**：int DT_ROW_SET(str 数据表名, int id, str 列名, 值{, str 列名, 值 ...})
- **签名**：int DT_ROW_SET(str 数据表名, int id, ref str 列名数组, ref 值数组, int 个数)
- **文档来源**：两套中文文档与 EM/EE readme 均未收录，语义由源码得出

## 语义

按主键 `id` 定位已存在的行，改写其若干列的值，返回**被赋值的列数**。

- 表不存在 → `-1`；表存在但没有该 `id` 的行 → `-2`。
- 与 `DT_ROW_ADD` 共用实现类与同一套 `SetValue` 校验：列名为 `id` 或缺列报 `CodeEE`（`DTCanNotEditIdColumn` / `DTLackOfNamedColumn`）；值类型与列类型不符报 `CodeEE`（`DTInvalidDataType`）。
- 值留空（void 实参）→ 写 `DBNull`。
- 实参个数规则（源码 `argumentTypeArrayEx`，**两种形态都不许省略列/值对**）：
  1. 成对形态至少一组「列名, 值」，即 `DT_ROW_SET(表, id)` **不合法**（参数检查报 `NotEnoughArgs`），最少 4 个实参；
  2. 数组形态恰好 5 个实参：`(表名, id, 列名数组, 值数组, 个数)`。
- 只能按 `id` 定位，不能按行序号改写（序号定位请用 `DT_CELL_SET`，省略第 5 参数或给 0；第 4 参数是要写入的值）。
- 数值列写入时会按列类型裁剪（`Utils.DataTable.ConvertInt`：int8/int16/int32 夹到边界值，int64 原样）。

## 变量与调用方式

表名参数是字符串表达式的**值**，用于查 `VariableData.DataDataTables`，不是 ERB 变量名或变量别名；传 `TABLEKEY` 等价于传它当时保存的字符串，随后改写 TABLEKEY 不会重命名表。

参数签名中的 `ref` 表示必须传符合类型/维度的变量，不要求 `#DIM REF` / `#DIMS REF` 声明；普通 `#DIM IDS, 100`、`#DIMS COLS, 10` 即可。数组接口通过 `Identifier.GetArray()` 取底层整数组，从下标 0 开始，实参中的元素下标不充当起点。

表达式返回值交给外层表达式；裸写整数函数语句则在求值之后把返回值写入 `RESULT:0`，裸写字符串函数语句则写入 `RESULTS:0`（`Instraction.Child.cs:579-598`）。详见 [XML/DT 与变量](../language/xml_dt_variables.md)。

数组形态中的列名数组与值数组都只读，不写回；两个数组均从下标 0 配对读取，数量受二者长度及“个数”共同限制。值数组必须统一为字符串或整数类型，不能靠 `#DIM REF` 混合列类型。成对形态的列名和值则是逐个按值求值的表达式（`Creator.Method.cs:1393-1509`）。

## 用法

### int DT_ROW_SET(str 数据表名, int id, str 列名, 值{, str 列名, 值 ...})
- 数据表名：已存在的表。
- id：由 `DT_ROW_ADD` 返回、或行 0 列（`id` 列）读到的整数值。
- 列名 / 值：至少一组；列不能是 `id`。
- 返回值：成功赋值的列数；表不存在 `-1`；无此行 `-2`。
```erb
#DIM rid
DT_CREATE "t"
DT_COLUMN_ADD "t", "name", "string"
DT_COLUMN_ADD "t", "lv", "int32"
rid = DT_ROW_ADD("t", "name", "甲", "lv", 10)
PRINTFORML {DT_ROW_SET("t", rid, "name", "乙", "lv", 99)}   ;→ 2
PRINTFORML {DT_CELL_GETS("t", 0, "name")}                   ;→ 乙
PRINTFORML {DT_ROW_SET("t", rid + 1, "lv", 1)}              ;→ -2（无此行）
PRINTFORML {DT_ROW_SET("no_such", rid, "lv", 1)}            ;→ -1
```

### int DT_ROW_SET(str 数据表名, int id, ref str 列名数组, ref 值数组, int 个数)
```erb
; 批量写数值列：列名数组里全是数值列，值数组是整数数组
#DIMS CN, 2 = "lv", "lv2"
#DIM VN, 2
#DIMS CN2, 1 = "name"
#DIMS VC, 1 = "丙"
DT_COLUMN_ADD "t", "lv2", "int32"
VN:0 = 77
VN:1 = 88
PRINTFORML {DT_ROW_SET("t", rid, CN, VN, 2)}   ;→ 2（lv 与 lv2 同时改写）

; 批量写字符串列：值数组换成字符串数组
PRINTFORML {DT_ROW_SET("t", rid, CN2, VC, 1)}  ;→ 1（name ← 丙）
; 若把 VC 换成整数数组去写 "name"（字符串列），会在运行期抛 CodeEE（DTInvalidDataType）
```

## 源码实现（emuera.em/Emuera）

- 注册：`Runtime/Script/Statements/Function/Creator.cs:294`（`["DT_ROW_SET"] = new DataTableRowSetMethod(DataTableRowSetMethod.Operation.Set)`）
- 实现：`Runtime/Script/Statements/Function/Creator.Method.cs:1393`（`DataTableRowSetMethod`）

```text
构造（Creator.Method.cs:1404-1408）:
    op == Set → argumentTypeArrayEx = [
        { String, Int, VariadicString, VariadicAny }, MatchVariadicGroup = true
        { String, Int, RefString1D, RefAny1D, Int }
    ]
    返回类型 = long；CanRestructure = false
    ; 规则1 无 OmitStart → 至少 4 参（含 1 组列名/值）；规则2 恰好 5 参

GetIntValue(exm, args)（Creator.Method.cs:1451-1510）:
    b = 1（Set）
    key = args[0]；dict = ...DataDataTables
    if !dict.ContainsKey(key): return -1
    dt = dict[key]
    idx = args[1].GetIntValue(exm)
    row = dt.Rows.Find(idx)        ; 按主键查找
    if row == null: return -2
    if args.Count == 5:            ; 数组形态
        names = args[2] 的字符串数组
        count = min(names.Length, args[4])
        if args[3].GetOperandType() == typeof(string): 按字符串逐项 SetValue
        else:                                          按整数逐项 SetValue
        return 赋值成功的列数（赋值失败的项会抛 CodeEE，不会计数）
    pos = 2
    while pos < args.Count:        ; 成对形态
        name = args[pos] 的字符串值
        SetValue(row, dt, name, key, exm, args[pos+1])
        pos += 2
        cCount++
    return cCount

SetValue（Creator.Method.cs:1413-1450）:
    校验列名（拒绝 id、缺列），值类型须与列类型一致；v == null → 写 DBNull
    数值列按 ConvertInt（Utils.cs:323）裁剪后写入
```

## 备注

- 无既有文档可对照。
- 返回值是**列数**而非 1/0，且只在全部列赋值成功时返回；中途遇到非法列或类型不符会直接抛 CodeEE（不是返回错误码），此时已完成的赋值不会回滚。
- `DT_ROW_ADD` 与 `DT_ROW_SET` 的差异：Add 返回新行 id 且最多 3 参以下的写法合法（无列对也可），Set 返回列数且必须带至少一组列/值。
- 数组形态的值数组与列类型必须整体匹配，故不能在一次调用里混写字符串列与数值列。

## 返回值

<!-- AUTO:BEGIN ret -->
- 返回 C# 类型：`long`（按注册实参推导）。
- 求值实现：GetIntValue（`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:1451-1510`）。
- 正常返回：当 `!dict.ContainsKey(key)` 时 `-1`（`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:1456`）；当 `!(dt.Rows.Find(idx) is DataRow r)` 时 `-2`（`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:1465`）；`cCount`（`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:1509`）。
- 边界/异常：GetIntValue 中未找到显式 CodeEE；依赖的被调函数异常未解析。
- 权威源码定位：`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.cs:294`。
- 权威源码定位：`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:1393`。
- 文档源码引用：`Instraction.Child.cs:579-598`、`Creator.Method.cs:1393-1509`、`Runtime/Script/Statements/Function/Creator.cs:294`、`Runtime/Script/Statements/Function/Creator.Method.cs:1393`。
<!-- AUTO:END ret -->

## 可执行示例

<!-- AUTO:BEGIN ex -->
- 已抽取 0 个可执行示例，其中 0 个带期望断言。
<!-- AUTO:END ex -->
