# DT_TOXML

- **类别**：式中函数（EM 私家版扩展，DataTable 函数族）
- **签名**：str DT_TOXML(str 数据表名{, ref str 模式输出变量})
- **文档来源**：两套中文文档与 EM/EE readme 均未收录，语义据源码

## 语义

把指定数据表序列化成 XML 字符串并返回**数据 XML**；同时把**架构（schema）XML** 写入第 2 个参数（省略时写入 `RESULTS:1`）。表不存在返回 `""`（且不写输出参数）。

- 两步都由 .NET `System.Data.DataTable` 完成（`Runtime/Script/Statements/Function/Creator.Method.cs:1737-1741`）：
  1. `dt.WriteXmlSchema(sw)` → 架构 XML（含列定义、类型、主键约束）→ 写入输出参数；
  2. `dt.WriteXml(sw)` → 数据 XML → 作为返回值。
- 输出参数的落点由实参个数决定：
  - 省略第 2 参数 → 函数本体写 `RESULTS:1`（表达式求值不自动写 `RESULTS:0`；这是与其它 DT 函数「写 RESULTS:0 起」不同的地方，源码用 `idx = 1`）；
  - 给出第 2 参数 → 必须是一个**字符串变量**（`#DIMS` 声明的一维数组即可，长度 1 足够：源码取该变量底层数组并写下标 0，故「标量」与「长度 1 的一维数组」在实现上等价）。
- 与 `DT_FROMXML` 配对使用：`DT_FROMXML` 需要「架构 XML + 数据 XML」两个字符串，正好是本函数的两份产物（返回值给数据、输出参数给架构）。
- 只读操作，不修改表。

## 变量与调用方式

表名参数是字符串表达式的**值**，用于查 `VariableData.DataDataTables`，不是 ERB 变量名或变量别名；传 `TABLEKEY` 等价于传它当时保存的字符串，随后改写 TABLEKEY 不会重命名表。

参数签名中的 `ref` 表示必须传符合类型/维度的变量，不要求 `#DIM REF` / `#DIMS REF` 声明；普通 `#DIM IDS, 100`、`#DIMS COLS, 10` 即可。数组接口通过 `Identifier.GetArray()` 取底层整数组，从下标 0 开始，实参中的元素下标不充当起点。

表达式返回值交给外层表达式；裸写整数函数语句则在求值之后把返回值写入 `RESULT:0`，裸写字符串函数语句则写入 `RESULTS:0`（`Instraction.Child.cs:579-598`）。详见 [XML/DT 与变量](../language/xml_dt_variables.md)。

这里第 2 参数虽然只标 `RefString`，实现仍取底层 `string[]` 并写下标 0，而非 `VariableTerm.SetValue`：`DT_TOXML("t", SCHEMA:5)` 实际写 `SCHEMA:0`，不会写 SCHEMA:5。参数规则并未限制一维，但实现强转为 `string[]`，应传普通一维字符串变量（`Creator.Method.cs:1717-1741`）。

写入顺序是先写 schema，再返回数据 XML，最后由调用语境接收返回值：

- `DATA '= DT_TOXML("t")`：schema → `RESULTS:1`，数据 → DATA，函数本体不改 `RESULTS:0`。
- 裸写 `DT_TOXML "t"`：schema → `RESULTS:1`，数据 → `RESULTS:0`。
- 裸写 `DT_TOXML "t", RESULTS:5`：schema 先写 `RESULTS:0`，随后数据返回值覆盖 `RESULTS:0`，schema 不会留下。
- `SCHEMA '= DT_TOXML("t", SCHEMA)` 同样先写 schema，再由外层赋值以数据覆盖同一个元素；需要保留两份文本时应使用独立变量。

表不存在时函数本体不写 schema，但裸写语句仍把空串返回值写入 `RESULTS:0`。

## 用法

### str DT_TOXML(str 数据表名)
```erb
DT_CREATE "t"
DT_COLUMN_ADD "t", "name", "string"
DT_ROW_ADD "t", "name", "甲"
PRINTSL DT_TOXML("t")            ; 打印数据 XML
PRINTSL RESULTS:1                ; 打印架构 XML（省略第 2 参时写这里）
PRINTFORML [{DT_TOXML("no_such")}]   ;→ []（表不存在）
```

### str DT_TOXML(str 数据表名, ref str 模式输出变量)
```erb
#DIMS SCHEMA              ; 字符串变量（长度 1 的一维数组即可）
#DIMS DATA
DATA '= DT_TOXML("t", SCHEMA)  ; DATA = 数据 XML，SCHEMA = 架构 XML
DT_RELEASE "t"
DT_FROMXML "t", SCHEMA, DATA  ;→ 1（往返复原）
PRINTFORML {DT_CELL_GETS("t", 0, "name")}   ;→ 甲
```

## 源码实现（emuera.em/Emuera）

- 注册：`Runtime/Script/Statements/Function/Creator.cs:305`（`["DT_TOXML"] = new DataTableToXmlMethod()`）
- 实现：`Runtime/Script/Statements/Function/Creator.Method.cs:1715`（`DataTableToXmlMethod`）

```text
构造（Creator.Method.cs:1717-1724）:
    返回类型 = typeof(string)
    argumentTypeArrayEx = [{ String, RefString }, OmitStart = 1]
    ; 第 2 参必须是字符串变量（RefString，维度 0），可省略
    CanRestructure = false

GetStrValue(exm, args)（Creator.Method.cs:1725-1743）:
    key = args[0]；dict = ...DataDataTables
    if !dict.ContainsKey(key): return ""                  ; 表不存在
    dt = dict[key]
    output = (args.Count > 1)
             ? (args[1] as VariableTerm).Identifier.GetArray() as string[]
             : GlobalStatic.VEvaluator.RESULTS_ARRAY       ; RESULTS 系统数组
    idx = (args.Count > 1) ? 0 : 1                         ; 省略时写 RESULTS:1
    sb = new StringBuilder()
    using sw = new StringWriter(sb):
        dt.WriteXmlSchema(sw)                              ; 架构 XML
        output[idx] = sb.ToString()
        sb.Clear()
        dt.WriteXml(sw)                                    ; 数据 XML
        return sb.ToString()                               ; 返回数据 XML
```

## 备注

- 无既有文档可对照。
- 命名容易误解：函数名只提 XML，但实际有「两个产物」——返回值是数据、输出参数才是架构；`DT_FROMXML` 需要两个都要，故单靠 `DT_TOXML` 的返回值**不足以**还原表（列类型与主键信息在架构里）。
- 省略第 2 参数时写 `RESULTS:1`（不是 `RESULTS:0`），若调用方之前用 `RESULTS` 存过别的内容要注意被覆盖。
- 对应 MAP 系的 `MAP_TOXML`（`Emuera.EM_readme.txt:266`，返回 `<map><p><k>..</k><v>..</v></p>...</map>`），但 MAP 版没有架构、没有输出参数。

## 返回值

<!-- AUTO:BEGIN ret -->
- 返回 C# 类型：`string`（按注册实参推导）。
- 求值实现：GetStrValue（`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:1725-1743`）。
- 正常返回：当 `!dict.ContainsKey(key)` 时 `string.Empty`（`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:1729`）；`sb.ToString()`（`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:1741`）。
- 边界/异常：GetStrValue 中未找到显式 CodeEE；依赖的被调函数异常未解析。
- 权威源码定位：`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.cs:305`。
- 权威源码定位：`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:1715`。
- 文档源码引用：`Runtime/Script/Statements/Function/Creator.Method.cs:1737-1741`、`Instraction.Child.cs:579-598`、`Creator.Method.cs:1717-1741`、`Runtime/Script/Statements/Function/Creator.cs:305`、`Runtime/Script/Statements/Function/Creator.Method.cs:1715`。
<!-- AUTO:END ret -->

## 可执行示例

<!-- AUTO:BEGIN ex -->
- 已抽取 0 个可执行示例，其中 0 个带期望断言。
<!-- AUTO:END ex -->
