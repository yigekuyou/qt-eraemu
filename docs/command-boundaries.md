# EraEmu 的核心与扩展命令边界

本次核对基于 EraEmu `e20cf64a`，对照本地经典 `Emuera/`、`emuera.em` `9608cf62` 和 `emuera.sk` `48494165`。

## 查证入口

- 经典 C# 的语句看 `Emuera/GameProc/Function/FunctionIdentifier.cs` 中的 `addFunction` 和生成的 PRINT 族。式中函数看 `Emuera/GameData/Function/Creator.cs` 的 `methodList`。EM 和 SK 使用 `Emuera/Runtime/Script/Statements/FunctionIdentifier.cs` 和相邻的 `Function/Creator.cs`。三棵树都会把没有同名显式指令的 `methodList` 条目补为语句形式。两种形式应分别核对签名和行为。
- EraEmu 的核心语句以 `AstBuilder::isCoreInstructionName` 为准，核心式中函数以 `kBuiltinFunctions` 为准。扩展按 `ExtensionCatalog::install` 设定的 EE、EM、SK 或 Qt 组登记。语法词头、参数规格和执行位置可以由引擎提供，命令的可用性仍可由扩展注册控制。运行时对两种调用形式分别查询。 [核心语句](../src/eraengine/GameData/ast/build/ast_builder.cpp) · [核心式中函数](../src/eraengine/GameData/ast/tables/function_types.h) · [扩展装配](../src/eraengine/Extension/extension_catalog.cpp)
- `emuera_standard_cmds.txt`、`emuera_standard_funcs.txt` 和 `emuera_ee_cmds.txt` 服务于覆盖统计。函数清单合并了经典和 EM 等树的 `Creator.cs`。`sk_docs.tsv` 记录文档的来源与用法，`ext_commands.tsv` 记录兼容性和场景覆盖。 [覆盖表导出器](../test/export_command_tables.py) · [扩展参考表](../test/扩展/README.md)

## 调用归属

| 名字或调用形式 | C# 参照 | EraEmu 归属 |
| --- | --- | --- |
| `PRINTL`、`CALL` | 经典 Emuera 语句 | 核心语句 |
| `SKIPLOG`、`BINPUT`、`FORCE_BEGIN`、`TRYCALLF` | EM 和 SK 收录的 EE 语句 | 核心语句 |
| `TINPUTNF`、`TONEINPUTSNF`、`HTML_PRINTC`、`HTML_PRINTLC` | SK 语句 | 核心语句 |
| `CALLSTR`、`JUMPSTR` 及 TRY 变体 | SK 语句 | SK 注册启用，由 `ScriptRunner` 执行 |
| `FLOOR`、`CEIL`、`SIN`、`SQL_CONNECT` | SK 数学与 SQL 接口 | SK 式中函数，登记也提供语句入口 |
| `EXISTVAR`、`GETVAR`、`MAP_*`、`XML_*`、`DT_*`、`CALLSHARP` | EM/.NET 接口及 EraEmu 兼容补充 | EM。`DT_COLUMN_OPTIONS` 和 `CALLSHARP` 使用引擎提供的语法 |
| `UPDATECHECK`、`PLAYBGM`、`PLAYSOUND` | EM 和 SK 收录的 EE 接口 | EE。实参形态由引擎解析 |
| `BITMAP_CACHE_ENABLE 0` / `BITMAP_CACHE_ENABLE(0)` | SK 显式指令 / EM 式中函数 | SK 语句保留 `RESULT`，EM 式中函数直接返回 `0` |
| `GCLEAR` | 经典两参及 EE 矩形清除 | 核心函数。装配时将参数数量校验范围放宽为 `2..6` |
| `SETCOLORARGB`、`SETBGCOLORARGB` | EraEmu Qt 接口 | Qt 语句 |
| `QTGETTIMEUS`、`QTGETCPUTIMEUS`、`QTGETMEMORYKB`、`QTGETPEAKMEMORYKB` | EraEmu Qt 接口 | Qt 零参数性能探针。语句形态写入 `RESULT:0`，也可作式中函数；单位依次为单调墙钟微秒、进程 CPU 微秒、当前常驻内存 KiB、峰值常驻内存 KiB。除墙钟外，探针不可用时返回 `-1` |

`OUTPUTLOG` 在 EraEmu 是零参核心语句。EM 和 SK 的 `Creator.cs` 另有式中调用。`SQL_CONNECTION_OPEN` 和 `SQL_DISCONNECT` 在 SK 文档有两种形态，EraEmu 目前注册了语句入口。

## 变量冲突与装载

注册器在写入扩展语句、桩或式中函数前检查两张核心表。变量命名也保留核心命令名和核心函数名，内部赋值规格 `SET` 兼容经典 C#，仍可用作变量名。ERH/ERB 预扫描发现合法变量声明与可停用的扩展语句同名时，会为本次装载停用语句所属组。若同名式中函数独立登记在另一组，预扫描也会停用该组。停用贯穿装载解析、运行期解析和扩展回调查询，下一次装载重新选择。 [声明预扫描](../src/eraengine/GameProc/declaration_scan.cpp) · [变量命名检查](../src/eraengine/GameData/ast/tables/variable_table.cpp) · [扩展注册](../src/eraengine/Extension/extension_registry.h)

`#DIM FLOOR` 会停用 SK 的 `CEIL`、`SIN()`、SQL 和 `CALLSTR` 等入口。核心的 `TINPUTNF` 和 EM 的 `EXISTVAR` 仍可用。`#DIM EXISTVAR` 单独停用 EM，此时 `BITMAP_CACHE_ENABLE 0` 仍可用。`#DIM BITMAP_CACHE_ENABLE` 同时停用 SK 语句和 EM 式中函数所在的组。
