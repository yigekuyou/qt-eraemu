# 移植差异 · 命令（指令）

> 由 `test/data/commands/*.md` 的「备注」迁出（2026-10）。规则见 [`README.md`](README.md)。

## 当前注册状态（2026-11-19 源码核对）

表中“已实现”表示已找到指令入口和运行处理。“登记桩”表示已识别名字，执行时跳过。

| 命令 | 当前状态 | 注册与实现依据 |
| --- | --- | --- |
| `DT_COLUMN_OPTIONS` | 已实现 | `AstBuilder` 构建有序 `DEFAULT` 表达式，`GameProc/fork_datatable.cpp` 求值并设置列默认值。 |
| `HTML_PRINT_ISLAND` | 已实现 | `ExecutionEngine` 求值并解析 HTML，在 `ConsoleBackend` 的独立层显示，不进入正文缓冲或随正文滚动。 |
| `HTML_PRINT_ISLAND_CLEAR` | 已实现 | 清空独立 HTML 层。 |
| `BREAKBUTTON` | 已实现 | `ExecutionEngine` 通知 `ConsoleBackend` 推进按钮世代，使现有按钮失效。 |
| `CALLSHARP` | 登记桩 | `GameProc/fork_extension.cpp` 的 `registerForkExtensions` 仅 `ext.reg(name)`；取舍见下文 |
| `COLUMN*` 系列 11 条（逐名见下） | 登记桩（裸命令形态） | `GameProc/ee_extension.cpp` 的 `kStubs`；`CALL` 形态调用游戏附带的 ERB 库，不能用裸命令桩判定库的支持状态 |

`COLUMN*` 已逐名核对：`COLUMNBGCOLOR`、`COLUMNCLEAR`、`COLUMNCOLOR`、`COLUMNCREATE`、
`COLUMNDIRECTION`、`COLUMNMOVE`、`COLUMNPRINT`、`COLUMNPRINTL`、`COLUMNPRINTW`、
`COLUMNRESIZE`、`COLUMNWAIT`。原位置为 `test/data/commands/<NAME>.md`。

`GameProc/extension_registry.h` 中 `reg(name)` 将名字写入桩表并调用
`AstBuilder::registerExtensionStatement`，运行期留痕并跳过。
构造函数调用 `registerEeExtensions` 和 `registerForkExtensions`，后者转交 DataTable 注册。

## PRINT 解析入口与行为差异

### PRINT 族后缀（`PRINT.md`）

`AstBuilder::printInfo` 接受 `PRINTN`、`PRINTVN`、`PRINTSN`、`PRINTFORMN`、`PRINTFORMSN`。
`ExecutionEngine::handlePrintInstruction` 先发布可继续书写的显示行，再等待任意键。后续打印可接在同一行。

### PRINTSINGLE 族（`PRINTSINGLE.md`）

`PRINTSINGLE` 及其参数类型变体走 `ConsoleBackend::printSingleLine`。非空内容独占一行，
打印时关闭自动折行并在末尾换行。单行分支不触发按键等待。

## CALLSHARP

C# 语义见 [CALLSHARP](../data/commands/CALLSHARP.md)。2026-10-08 回读
`src/eraengine/GameProc/fork_extension.cpp` 的 `registerForkExtensions`：
`ext.reg(QStringLiteral("CALLSHARP"))` 只登记名字；`ExtensionRegistry::reg(name)`
将名字加入桩表并通知 `AstBuilder`，属于已识别、运行期留痕跳过的桩，不能归为未知指令。
`ee_extension.cpp` 中“已真实现原生插件 ABI”的旧注释与此登记不符，应以实际登记为准。

迁入的设计取舍：Qt/QML/C++ 宿主选择不提供插件装载；C# 的 `Plugins/*.dll` 是托管程序集，
C++ 宿主若要执行它们需额外承载 .NET/CLR，直接改为原生共享库 ABI 不能兼容存量插件。
跨平台装载、Android 打包及运行时整合会引入额外维护成本。
这是当前项目的取舍，不能表述为“跨平台或 C++ 在技术上绝不可能实现”。
C# 的 `PluginManager.LoadPlugins` 使用 `Assembly.LoadFrom` 并查找 `PluginManifest`，
原语义中的变量实参回写也不是只登记名字就能实现的。

原说明还以 C# 的 `EE_CALLSHARP注意` 标记及样例游戏无调用作为取舍背景；
“eraTW/eraMegaten 零使用”属于原记录，本轮未重新扫描全部游戏，不作为语义依据。
原覆盖记录为 `doc_smoke.tsv` 中 `mode=skip`、组 39 覆盖其余 61 条且不含 CALLSHARP；
此记录是测试范围说明，不代表插件功能已验证，参见 [工具说明](tooling.md)。

## DT_COLUMN_OPTIONS 返回状态

`fork_datatable.cpp` 按顺序求值 `DEFAULT` 选项并写入列默认值。表不存在时写入 `RESULT:0 = -1`，列不存在时写入 `RESULT:0 = 0`，这两种情况都直接返回。成功时保留 `RESULT:0`。C# 参考行为另见 [DT_COLUMN_OPTIONS](../data/commands/DT_COLUMN_OPTIONS.md)。

## INPUTS 与 ONEINPUTS 的可选参数

Qt 接受 `INPUTS [default[, mouse[, canSkip]]]` 和同参数的 `ONEINPUTS`。`mouse` 非零时启用鼠标输入。跳过状态下，提供了默认值和第三参时直接写默认值，鼠标关闭时写 `RESULTS:0`，开启时写 `RESULTS:1`。显式传入第三参 `0` 同样启用跳过。省略默认值时会继续等待输入。

蛇版的参数构建器对三参形式发出「参数过多」警告，仍保留第三参供执行使用。Qt 接受文档中的三参形式，无此警告。默认值保留 Qt 的引号字符串和显式 FORM 表达式写法，蛇版则把第一字段作为裸 FORM 文字读取。
