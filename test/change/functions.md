# 移植差异 · 式中函数

> 由 `test/data/functions/*.md` 的「备注」迁出（2026-10）。规则见 [`README.md`](README.md)。

## 核对口径（2026-11-19）

按 `src/eraengine` 的核心函数表、扩展注册及求值入口核对实现状态。`regExpr` 登记式中函数，
`reg(name, callback)` 登记语句入口。源码核对之外的运行观察另行注明。

## 已实现的式中函数

### DT_*（21 条）

`DT_CREATE`、`DT_EXIST`、`DT_RELEASE`、`DT_CLEAR`、`DT_NOCASE`、`DT_FROMXML`、`DT_TOXML`、
`DT_SELECT`、`DT_CELL_GET`、`DT_CELL_GETS`、`DT_CELL_SET`、`DT_CELL_ISNULL`、`DT_COLUMN_ADD`、
`DT_COLUMN_EXIST`、`DT_COLUMN_LENGTH`、`DT_COLUMN_NAMES`、`DT_COLUMN_REMOVE`、`DT_ROW_ADD`、
`DT_ROW_SET`、`DT_ROW_REMOVE`、`DT_ROW_LENGTH`。

以上逐名存在于 `GameProc/fork_datatable.cpp` 的 `registerDataTableExtensions`，均以
`ext.regExpr` 登记并提供回调；`registerForkExtensions` 调用该注册入口。
该文件明确使用自有 XML 形状，因此不能据入口存在声称兼容 .NET DataTable XML。
另有语句形态 `DT_COLUMN_OPTIONS`，见 [`commands.md`](commands.md)。

### ENUM*（10 条）

`ENUMFILES`、`ENUMFUNCBEGINSWITH`、`ENUMFUNCENDSWITH`、`ENUMFUNCWITH`、
`ENUMMACROBEGINSWITH`、`ENUMMACROENDSWITH`、`ENUMMACROWITH`、`ENUMVARBEGINSWITH`、
`ENUMVARENDSWITH`、`ENUMVARWITH`。

`GameProc/fork_extension.cpp` 的 `registerForkExtensions` 直接以 `regExpr` 登记
`ENUMFILES`；其余 9 个由 `registerEnumFamily` 将 `ENUMFUNC`/`ENUMMACRO`/`ENUMVAR`
与 `BEGINSWITH`/`ENDSWITH`/`WITH` 组合后逐个登记回调。名字集合与目录服务由宿主注入，
不能仅凭注册推断所有环境下的结果均与 C# 相同。

### FLOWINPUTS（1 条）

`GameProc/ee_extension.cpp` 的 `registerEeExpressionFunctions` 以 `regExpr` 登记
`FLOWINPUTS`，回调调用 `setFlowInputString` 并返回 0。已存在服务调用入口，不能继续列为未实现。

### CSV 角色模板函数（7 条）

`CSVCFLAG`、`CSVEQUIP`、`CSVEXP`、`CSVJUEL`、`CSVMARK`、`CSVRELATION`、`CSVTALENT`
均在 `GameData/ast/function_types.h` 核心表中登记为 `BuiltinOp::CsvChara`，
由 `GameData/ast/expression_evaluator.cpp` 的对应分支读取角色 CSV 模板。

历史迁入记录称 example 的 `Chara0.csv` 未建对应模板数组、冒烟出现 `arg-check`/越界提示；
这是旧测试环境记录，本轮未重跑。`test/data/doc_smoke.tsv` 有这 7 个调用用例，
用例的存在不等于当前执行结果已验证。

### 旧待办中的单项（11 条）

| 函数 | 实现位置与行为 |
| --- | --- |
| `ERDNAME` | 核心函数，按变量、下标和轴查询 ERD 名称。 |
| `EXISTMETH`、`GETMETH`、`GETMETHS` | 核心函数，检查或动态调用用户定义的行内函数。 |
| `EXISTVAR`、`GETVAR`、`GETVARS` | `GameProc/fork_em.cpp` 注册，按字符串名称查询变量或读取其值。 |
| `EXISTFILE` | `GameProc/fork_em.cpp` 注册，解析脚本文件路径并检查是否为文件。 |
| `GGETBRUSH`、`GGETFONTSTYLE` | 核心函数，读取绘图对象的画刷颜色和字体样式。 |
| `ARRAYMSORTEX` | `GameProc/fork_em.cpp` 注册，对指定数组联动排序。 |

核心表位于 `GameData/ast/function_types.h`，求值分支位于 `GameData/ast/expression_evaluator.cpp`。

### 存档辅助函数（3 条）

`FIND_VARDATA`、`CHKVARDATA`、`CHKGLOBALDATA` 均已进入核心函数表，并由求值器处理。
应使用 `FIND_VARDATA()`、`CHKVARDATA("文件名")`、`CHKGLOBALDATA(0)` 等表达式形式。
三个名字均无同名裸指令注册。旧 `ee_extension.cpp` 文件头的语句形式属于历史说明。

## 有意不注册

`BITMAP_CACHE_ENABLE` 控制 C# 下一行是否缓存。Qt 的行缓存（`GameView/console_backend.*`
中的 `m_lineCache`）恒开，没有对应开关。该取舍影响缓存和重绘性能。
一次临时 `test_cli` 脚本中，`BITMAP_CACHE_ENABLE(0)` 返回 `0`，脚本继续执行，未观察到相关警告。

## 历史计数

旧名单共 44 个名字（单项 12、DT/ENUM 31、`ARRAYMSORTEX` 1）。其中 43 个现有式中函数实现，
其余为有意不注册的 `BITMAP_CACHE_ENABLE`。本页还记录 7 个 CSV 函数和 3 个存档辅助函数。

## TOINT、POWER 与 EXISTVAR 的数值和参数语义

- `TOINT` 的函数形和命令形共用转换逻辑。整数原样返回，浮点向零截断，字符串沿用现有解析规则，非有限或超出 `Int64` 范围的浮点数返回 `0`。因此 Qt 的 `TOINT 3` 写入 `RESULT:0 = 3`。蛇版的整数实参会走字符串取值，整数字面量得到 `0`，普通整型变量可能报类型错误。
- 式中 `POWER(base, exponent)` 的任一数值实参为浮点时返回浮点，两个整数实参时返回整数。整数结果继续检查 `Int64` 范围。命令形 `POWER 变量, base, exponent` 使用整数语义。
- `EXISTVAR(text[, mode])` 在省略 `mode` 或传入 `0` 时返回变量类型位掩码，其中浮点位为 `32`。非零 `mode` 使用 Qt 的表达式解析器在当前作用域检查 `text`，可解析且通过检查时返回 `1`，失败时返回 `0`。探测过程不执行表达式。
