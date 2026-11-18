# XML / DT 与变量

本文只描述 **`emuera.em/Emuera/` C# 参考树**的 EM 扩展语义；另一棵 `Emuera/` 源码不能代替本树的签名及实现。XML 使用 `System.Xml.XmlDocument`，DT 使用 `System.Data.DataTable`。它们通过 ERB 的整数、字符串及变量引用接口交互，不是新的 `#DIM` / `#DIMS` 变量类型。移植侧覆盖和差异见 [测试说明](../../README.md#xmldt-变量关系回归)。

## 对象、键、文本、元素和整数组

| 调用位置 | C# 实际读取/操作的对象 | 变量关系 |
| --- | --- | --- |
| `XML_DOCUMENT(KEY, TEXT)` | `KEY` 求值后转字符串作为字典键；解析 `TEXT` 建立新文档 | 键变量、源文本与保存的 DOM 相互独立；改写变量不会重命名或更新文档 |
| `XML_GET(39, PATH, …)` / `XML_SET(39, …)` | 文档字典中的键 `"39"` | 整数表达式是 ID，不是待修改的整数变量 |
| `XML_GET(TEXT:2, PATH, …)` | 将 `TEXT:2` 的字符串值解析为临时 DOM | 查询只读输入值，也接受字符串字面量或字符串表达式 |
| `XML_SET(TEXT:2, PATH, VALUE, …)` 及其他 XPath 修改函数 | 解析字符串左值，修改 DOM，再序列化回该左值 | 保留输入元素下标；`TEXT:0` 及相邻项不是回写目标 |
| `XML_*_BYNAME(KEY, …)` | 按 `KEY` 的字符串值查文档字典 | 即使 KEY 是字符串变量，也不作为 XML 文本解析或回写 |
| `XML_TOSTR(KEY)` | 查字典并返回 `OuterXml` | 字符串参数也是键，不是 XML 输入文本 |
| `DT_*(TABLE_KEY, …)` | 按字符串值查数据表字典 | 表名是键；同值的两个字符串变量访问同一张表，改其中一个不重命名表 |
| `XML_GET(…, OUT:2, …)` / `DT_SELECT(…, IDS:2)` | `VariableTerm.Identifier.GetArray()` | 取整数组，从第零项写；写出的下标不作为输出起点 |
| `DT_TOXML(TABLE_KEY, SCHEMA:2)` | 显式目标的底层字符串数组第零项 | schema 写到 `SCHEMA:0`，不是 `SCHEMA:2`；与 XML 修改的元素回写不同 |

两个字典分别是 `VariableData.DataXmlDocument` 和 `DataDataTables`（`Runtime/Script/Statements/Variable/VariableData.cs:19-21`）。`XML_DOCUMENT` 将整数 ID 用 `ToString()` 规范化，所以整数 `39` 与字符串 `"39"` 指向同一文档键；已有键不会被创建操作覆盖。DT 表按名字查找，`DT_FROMXML` 成功后创建或替换该键对应的表。

`XML_REPLACE(KEY, NEW_XML)` 的两参数整篇替换还有一个专门分支：字符串第1参也按文档键处理；不能套用 XPath 形式“字符串输入是 XML 文本”的规则，详见 [XML_REPLACE](../functions/XML_REPLACE.md)。

普通字符串赋值只传字符串值。例如 `COPY '= TEXT:2` 后修改 `COPY` 的 XML，不会修改 `TEXT:2`。同样，`XML_DOCUMENT(KEY, TEXT)` 是解析当时的文本，后续改写 TEXT 不会更新保存的 DOM。`DT_FROMXML` 解析 schema 和数据 XML 建立数据表，后续改变输入字符串也不会修改表。

依据：`Creator.Method.cs:54-135,739-891,1270-1323,1745-1778`。以下 `Creator.Method.cs` 均相对 `Runtime/Script/Statements/Function/`。

## 参数表中的 Ref 不等于声明中的 REF

C# 的 `FunctionMethod.ArgType.RefString` 要求传可赋值字符串变量；`RefString1D` / `RefInt1D` 还要求一维数组；`RefAny1D` 允许字符串或整数一维数组。参数检查在 `FunctionMethod.cs:17-43,200-215`，不是要求调用者先用 `#DIM REF` 或 `#DIMS REF` 声明。

```erb
@XML_DT_VARIABLE_EXAMPLE
#DIMS TEXTS, 3
#DIMS NODES, 8
#DIM IDS, 8
#DIM COUNT
TEXTS:2 '= "<r><v>old</v></r>"
XML_SET TEXTS:2, "/r/v", "new", 0, 1
; 修改 TEXTS:2；普通 #DIMS 就满足 RefString。
COUNT = XML_GET(TEXTS:2, "/r/v", NODES:3, 1)
; COUNT = 1，NODES:0 = "new"；NODES:3 不是起点。
RETURN
```

`#DIM REF` / `#DIMS REF` 则是用户函数形参的引用绑定机制。调用者可以把普通数组传给这种形参，再透传给下一层函数或 XML/DT 接口；底层数组保持绑定关系。不要把 DT 的行 ID、游戏角色号、REF 形参名当作同一类标识。

不同函数对数组的解释必须逐项看实现：

- **XML 修改输入**：`XmlSetMethod`、`XmlAddNodeMethod`、`XmlRemoveNodeMethod`、`XmlReplaceMethod` 使用 `VariableTerm.SetValue(doc.OuterXml, exm)`，保留元素位置。整数 ID 或 BYNAME 路径直接修改字典里的 DOM，不回写键变量。没有匹配或未进入回写分支时，不应假定字符串会被重新序列化；细节见各函数伪代码。
- **XML_GET 输出**：`Identifier.GetArray()` 返回整数组，忽略输出实参的元素下标。写入量为命中数与容量的较小值；返回完整命中数。未写到的尾项不清零，零命中时整个目标保持旧值。第3参为非零整数时改写 RESULTS 数组；只计数应省略第3参，C# 第3参整数零存在非法强转分支，不能当作合法“关闭输出”开关。
- **DT_SELECT 输出**：同样从整数组第零项开始；显式目标只存行 ID。省略目标则 RESULT 第零项留给计数，ID 从 `:1` 开始。详见下一节。
- **DT_COLUMN_NAMES 输出**：从目标 `:0` 起写列名，未写尾项保留。C# 循环没有容量裁剪，调用者必须保证数组足够长，不能把 XML_GET 的截断规则套过来。
- **DT_ROW_ADD / DT_ROW_SET 数组输入**：列名数组、值数组均从 `:0` 配对读取，忽略实参元素下标；数量受指定个数及两数组长度限制。按值数组的字符串/整数类型选择读取分支，不修改输入数组。一个值数组不能混合字符串列和数值列；成对参数形式可逐项使用不同类型。
- **DT_ROW_REMOVE 批量输入**：从 ID 数组 `:0` 起读取指定数量的 ID。默认 DT_SELECT 产生的 RESULT 含有计数头，直接整数组传入会把头项也当作 ID；推荐用独立 ID 数组。
- **DT_TOXML 显式 schema 输出**：即使签名是 `RefString`，实现仍调用 `Identifier.GetArray()` 并写第零项，不使用 `VariableTerm.SetValue`。不能根据 RefString 这个名称推定它和 XML_SET 的回写行为相同。

依据：`Creator.Method.cs:85-135,825-872,974-1045,1092-1143,1182-1253,1348-1362,1451-1509,1544-1567,1689-1742`。

## 表达式与裸写调用：返回值和副输出是两条通道

C# `METHOD_Instruction.DoInstruction`（`Runtime/Script/Statements/Instraction.Child.cs:579-598`）先执行函数，再把整数返回值写 `RESULT:0`、字符串返回值写 `RESULTS:0`。这是额外的一次赋值；函数内部对数组的输出先发生。

| 写法 | 函数内部副输出 | 外层赋值 |
| --- | --- | --- |
| `N = XML_GET(TEXT, PATH, OUTS, 1)` | 改 OUTS，不改输入 TEXT | 返回数写 N；不自动写 RESULT |
| `XML_GET TEXT, PATH, OUTS, 1` | 改 OUTS | 返回数写 RESULT:0 |
| `N = DT_SELECT(KEY)` | RESULT:0 = 命中数，RESULT:1… = ID | 返回数再写 N |
| `N = DT_SELECT(KEY, , , IDS)` | IDS:0… = ID | 返回数写 N；不自动改 RESULT |
| `DT_SELECT KEY, , , IDS` | IDS:0… = ID | 返回数写 RESULT:0 |
| `DATA '= DT_TOXML(KEY)` | schema 写 RESULTS:1 | 数据 XML 写 DATA；RESULTS:0 不自动改写 |
| `DT_TOXML KEY` | schema 写 RESULTS:1 | 数据 XML 写 RESULTS:0 |
| `DATA '= DT_TOXML(KEY, SCHEMAS:2)` | schema 写 SCHEMAS:0 | 数据 XML 写 DATA |
| `DT_TOXML KEY, SCHEMAS:2` | schema 写 SCHEMAS:0 | 数据 XML 写 RESULTS:0 |

输出重叠时，最后一次赋值决定最终槽值：

- `N = DT_SELECT(KEY, , , RESULT)` 把 RESULT 当普通显式目标，`RESULT:0` 是首个 ID；`DT_SELECT KEY, , , RESULT` 则先写 ID，再以返回计数覆盖 `RESULT:0`，首个 ID 丢失，`RESULT:1` 仍是第二个 ID。
- `DATA '= DT_TOXML(KEY, RESULTS:2)` 先把 schema 写 `RESULTS:0`，数据写 DATA；`DT_TOXML KEY, RESULTS:2` 再以返回的数据覆盖 `RESULTS:0`，不能从这个槽取 schema。
- `RESULTS '= DT_TOXML(KEY, RESULTS)` 的外层显式赋值同样会以数据覆盖 schema。函数的副输出并不能阻止后续赋值。
- XML_GET 可以先从 RESULTS:0 读取整段 XML、解析，再把查询结果写回 RESULTS 数组；输入与输出同名不代表边解析边覆盖源串。

测试 helper 自身 `RETURN` 也会改 RESULT:0。需要观察调用产生的计数、状态或 ID 时，先保存至私有变量，再调用断言。不要在循环中用会被后续方法覆盖的 RESULT:0 充当稳定循环上界。

## DT 行 ID、行序号、计数与容量

`DT_CREATE` 建立 `id: long` 主键列。`DT_ROW_ADD` 返回新行 ID，`DT_ROW_SET` 按 ID 查行并返回赋值列数，`DT_ROW_REMOVE` 按 ID 删除；这些都不是行序号。`DT_CELL_GET/GETS/SET/ISNULL` 的行参数默认按序号解释，第4参（SET 为第5参）非零才按 ID 查找。

删除前面的行会改变后续行序号；仍存活行的 ID 不变。ID 的实际时间戳数值不适合硬编码测试，应保存 ROW_ADD 返回值，并用它验证 SELECT 的结果和按 ID 访问。

DT_SELECT 的返回值始终是完整命中数，不是实际写入量。显式目标容量为1时，只写首个 ID，但可能返回大于1的命中数；零命中保留旧尾项，调用者须依返回计数判断哪些元素有效。表不存在时函数返回 -1、目标数组不动；裸写语句仍会随后把 -1 写 RESULT:0。

过滤与排序是 `DataTable.Select` 的字符串语法，不是 ERB 表达式。`DT_SELECT KEY, FILTER, , IDS` 中的空排序必须占第3参位置，第4参才是目标数组。过滤/排序文本里的逗号是字符串内容，不是 ERB 顶层参数分隔符。

依据：`Creator.Method.cs:1309-1322,1451-1509,1531-1713`。各函数完整返回值和异常规则见 [DT_SELECT](../functions/DT_SELECT.md)、[DT_ROW_ADD](../functions/DT_ROW_ADD.md)、[DT_ROW_SET](../functions/DT_ROW_SET.md)、[DT_TOXML](../functions/DT_TOXML.md)。C# 使用完整 `XmlDocument.SelectNodes` 和 `DataTable` XML/XSD。变量与结果槽回归不等同于验证整个游戏：FL 还有复杂 XPath（连续谓词、`text()`、并集）和外部 XSD 输入，须单独检查语法与格式兼容性。此处不从某个移植实现的输出反推 C# 期望。

## 对象生命周期与变量保存

XML/DT 字典在 C# 的 VariableData 中持有，但不会因为某个键变量带 `SAVEDATA` 或 `GLOBAL` 就自动跟着保存。`VarExt*.csv` 按对象键独立登记：`SAVE_XMLS` / `SAVE_DTS` 对应普通存档，`GLOBAL_XMLS` / `GLOBAL_DTS` 对应全局存档，另有 `STATIC_XMLS` / `STATIC_DTS`。登记解析见 `Runtime/Script/Data/ConstantData.cs:1329-1368`，实际存档枚举见 `VariableData.cs:998-1046`。

清理有类型差异：`RemoveEMSaveData` / `RemoveEMGlobalData` / `RemoveEMStaticData` 对登记的 XML 键执行字典删除，对 DT 执行 `DataTable.Clear()`，保留表及列定义（`VariableData.cs:1089-1160`）。`XML_RELEASE` 删除文档对象，`DT_RELEASE` 删除表对象，`DT_CLEAR` 仅清空表的行。变量作用域、对象键、序列化登记与清理行为需分别判断；局部键变量结束生命期不意味着表被释放。本次组39未新增存档生命周期回归。

## FL、eraTW、eraMegaten 用法核查

以下为本地 ERB/ERH 静态核查，游戏文件不作为自动测试的运行时依赖。检索按已注册函数名识别，`XML_UI_CONTAINER`、`XML_PATH_COM`、`DT_FILTER` 等变量名不计作函数调用。

| 游戏/位置 | 变量流与核查结论 |
| --- | --- |
| FL `SYSTEM/FL_INIT_LOADER.ERB:30-38` | ENUMFILES 输出 RESULTS 后先复制文件名；LOADTEXT 写 RESULTS，XML_GET 再从 RESULTS 读 XML 并向 RESULTS 输出；最后按整数 ID 注册文档。组39固定同槽读入/输出和解析顺序。 |
| FL `SYSTEM/UI/CONTAINER/UI_CONTAINER_MAIN.ERB:91-115,189-202,230-235` | XML_UI_CONTAINER:CONTAINER_ID 是修改左值；局部 DIVS/ATTRIBUTE_VALUE 是 GET 输出数组。前者保留元素下标，后者从零写入；裸写方法返回值经 RESULT 返回上层。 |
| FL `口上/_KOJO_FLAG_MANAGE.ERB:31-46,70-71` | CSTR 元素复制 XML 至局部串，修改局部串，再显式写回 CSTR；GET 属性输出 RESULTS。这不是直接传 CSTR 给 XML 修改函数，不能把复制解释为引用绑定。 |
| FL `TRAIN/CLOSE_COMBAT/CLOSE_COMBAT_FUNCTION.ERB:467-478,495,525-530` | DT_SELECT 输出至长度1的 IDX 或局部 ID 数组；按 asId 读取属性，再写入 REF 角色名单。命中数、DT 行 ID 与角色号是不同的值。 |
| FL `SYSTEM/HELP/FLPEDIA/FLPEDIA_MAIN.ERB:155,182-188` | CONTENTS_DID 数组保存 ID，另存 RESULT 命中数；遍历依有效数量读取数组。 |
| FL `HOUSING/ITEM/CRAFT/HOUSING_ITEM_CRAFT.ERB:1057-1064` | DT_ROW_SET 按 DATAIDX 主键改多列并 RETURN RESULT，返回值为赋值列数。 |
| FL `DEBUGMENU/MAPEDITER/MAPEDIT.ERB:407-409,513` | 裸写 DT_TOXML 后分别保存 RESULTS 数据及 RESULTS:1 schema，再按 schema、data 顺序导入。组39验证两份产物和输出覆盖顺序。 |
| eraTW `ステータス表示関連/IMAGE.ERB:5-25`、`SHOP関連/OPTION.ERB:660` | REF 绑定 TARGET，并保存 RESULT；属于共享引用和结果槽机制对照，没有直接 XML/DT 调用。 |
| eraMegaten `SET_MASTER_DATA.ERB:32-34,60-61,586-596` | 双数组 REF 同槽写入并透传；属于共享数组绑定对照，没有直接 XML/DT 调用。 |

FL 路径相对 `FL3.8/ERB/`，eraTW 相对 `eraTW/ERB/`，Megaten 相对 `eraMegaten/data/ERB/`。静态扫描三个游戏目录的 ERB/ERH 后，eraTW、eraMegaten 未发现已注册 XML/DT 函数调用；这不表示它们没有字符串、数组或 REF 用例。现有组67继续覆盖这些共享机制，不能把组67通过称作这两款游戏的 XML/DT 兼容性验证。

## 可执行示例

<!-- AUTO:BEGIN ex -->
- 已抽取 0 个可执行示例，其中 0 个带期望断言。
<!-- AUTO:END ex -->
