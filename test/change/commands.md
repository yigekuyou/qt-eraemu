# 移植差异 · 命令（指令）

> 由 `test/data/commands/*.md` 的「备注」迁出（2026-10）。规则见 [`README.md`](README.md)。

## 当前注册状态（2026-11-27 源码核对）

表中“已实现”表示有指令入口和运行处理；“有条件实现”表示必须由宿主注册相应回调。

| 命令 | 当前状态 | 注册与实现依据 |
| --- | --- | --- |
| `DT_COLUMN_OPTIONS` | 已实现 | `AstBuilder` 构建有序 `DEFAULT` 表达式，`GameProc/fork_datatable.cpp` 求值并设置列默认值。 |
| `HTML_PRINT_ISLAND` | 已实现 | `ExecutionEngine` 求值并解析 HTML，在 `ConsoleBackend` 的独立层显示，不进入正文缓冲或随正文滚动。 |
| `HTML_PRINT_ISLAND_CLEAR` | 已实现 | 清空独立 HTML 层。 |
| `BREAKBUTTON` | 已实现 | `ExecutionEngine` 通知 `ConsoleBackend` 推进按钮世代，使现有按钮失效。 |
| `CALLSHARP` | 有条件实现 | `GameProc/fork_extension.cpp` 注册命令分派；宿主通过 `registerCallSharpMethod` 注入回调。未注册的方法运行期报错。 |

`COLUMN*` 不列入引擎命令实现状态：它们不是 Emuera 引擎功能，`ee_extension.cpp` 中的
复合桩只用于兼容识别，不实现库行为，也不应作为引擎命令覆盖率用例。

`GameProc/extension_registry.h` 中 `reg(name)` 将名字写入桩表并调用
`AstBuilder::registerExtensionStatement`，运行期留痕并跳过。构造函数调用
`registerEeExtensions` 和 `registerForkExtensions`，后者转交 DataTable 注册。

## PRINT 解析入口与行为差异

### PRINT 族后缀（`PRINT.md`）

`AstBuilder::printInfo` 接受 `PRINTN`、`PRINTVN`、`PRINTSN`、`PRINTFORMN`、`PRINTFORMSN`。
`ExecutionEngine::handlePrintInstruction` 先发布可继续书写的显示行，再等待任意键。后续打印可接在同一行。

### PRINTSINGLE 族（`PRINTSINGLE.md`）

`PRINTSINGLE` 及其参数类型变体走 `ConsoleBackend::printSingleLine`。非空内容独占一行，
打印时关闭自动折行并在末尾换行。单行分支不触发按键等待。

## CALLSHARP

C# 语义见 [CALLSHARP](../data/commands/CALLSHARP.md)。当前实现由
`registerCallSharpExtension` 注册指令分派；宿主通过 `registerCallSharpMethod` 提供可调用方法。
未注册的方法产生运行期错误。`suite_extension` 覆盖回调注册、大小写不敏感查找、参数位置和变量回写，
以及未注册方法在求值实参前失败的行为。此接口不等同于自动加载 C# `Plugins/*.dll`。

## DT_COLUMN_OPTIONS 返回状态

`fork_datatable.cpp` 按顺序求值 `DEFAULT` 选项并写入列默认值。表不存在时写入 `RESULT:0 = -1`，列不存在时写入 `RESULT:0 = 0`，这两种情况都直接返回。成功时保留 `RESULT:0`。C# 参考行为另见 [DT_COLUMN_OPTIONS](../data/commands/DT_COLUMN_OPTIONS.md)。

## INPUTS 与 ONEINPUTS 的可选参数

Qt 接受 `INPUTS [default[, mouse[, canSkip]]]` 和同参数的 `ONEINPUTS`。`mouse` 非零时启用鼠标输入。跳过状态下，提供了默认值和第三参时直接写默认值，鼠标关闭时写 `RESULTS:0`，开启时写 `RESULTS:1`。显式传入第三参 `0` 同样启用跳过。省略默认值时会继续等待输入。

蛇版的参数构建器对三参形式发出「参数过多」警告，仍保留第三参供执行使用。Qt 接受文档中的三参形式，无此警告。默认值保留 Qt 的引号字符串和显式 FORM 表达式写法，蛇版则把第一字段作为裸 FORM 文字读取。
