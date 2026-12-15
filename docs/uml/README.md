# UML 源码图索引

下表是模块导航与唯一责任；[00 总览](00-overview.puml) 给出模块间的依赖方向。图只画程序结构；机制解释写入 [PRD](../../prd.md) 与 [性能记录](../performance.md)。

## 绘制约定

`.puml` 只显示程序结构：类型与成员、依赖与调用方向、时序消息、分支与循环。

1. 不写 `note`。机制解释、性能数字与取舍理由写入 [PRD](../../prd.md) 或 [性能记录](../performance.md)，图里不复述。
2. 一条结构边需要说明时写进边标签（`A --> B : label`），不加旁注。
3. 不写 `legend`。跨图导航走本页表格与结构行上的 `[[文件.puml]]`。
4. 只在一处成立的结论先落到对应 `.md`，图中用 `[[...]]` 指向它，不把结论抄进图。
5. 一图一责。一张图只回答一个问题；出现两个可以独立阅读的主题时，按 `NNx-` 拆开（已有 02b、09b、10b、12b、17b、20b、20c、26b、28b、31b）。
6. 成员表只写一次，写在类型的归属图里。其他图只画节点，用边标签或 `..（定义见 NN-xxx）..` 指向归属图，不复制成员名、枚举值和方法签名。
7. 结构图以约 15 个类型、20 条关系为界（同一继承树的子类按一个主题计）；时序/流程图按主题计，一张图一条主流程，分支嵌套不超过 3 层，失败与取消用 `break` 在发生点退出，不写成 `alt/else` 把主流程埋进分支。超限说明主题还没切开：先拆图，再补细节，不靠缩小字号解决。超过结构上限而刻意不拆的只有 `00`（总览：节点即模块，拆开就失去依赖方向）与 `23`（测试流水线：跨 4 组组件的端到端链，拆开后无法回答“哪份契约由谁执行”）。

| 源码图 | 责任 |
| --- | --- |
| [00-overview](00-overview.puml) | 模块依赖总览与依赖方向 |
| [01-load-classes](01-load-classes.puml) | 装载类型与模块结构 |
| [02-runtime-step](02-runtime-step.puml) | 按 Address 取可执行 IR、步进、调用栈与求值入口 |
| [02b-executable-ir](02b-executable-ir.puml) | 可执行 IR 的程序形态（`SsaIr`/`Instruction`/`Exit`/`Segment`）与 `ScriptData` 持有关系 |
| [02c-runtime-compile](02c-runtime-compile.puml) | `compileLine` / `compileLineAsync` 的临时 AST、绑定观察与 `UnifiedIr` 发布条件 |
| [03-runtime-system](03-runtime-system.puml) | 状态机、宿主；`ExecState` 与 `ProcessState` 的唯一 owner |
| [04-runtime-console-qml](04-runtime-console-qml.puml) | 运行时输出输入桥接与QML组合（只画装配接线，成员表见 02、03） |
| [05-runtime-save-load](05-runtime-save-load.puml) | 存档菜单与存储服务集成 |
| [06-expression-ast](06-expression-ast.puml) | 表达式AST结构与共享编译契约（含函数绑定、单行校验） |
| [07-variable-resolution](07-variable-resolution.puml) | 装载期访问分类（accessKind/accessKey）、按键与按名分派、整数/字符串 locus 与 CSV 关键词下标 |
| [08-variable-storage](08-variable-storage.puml) | 变量槽、数组几何、角色CSV模板快照与映射 |
| [09-diagnostics](09-diagnostics.puml) | 装载/编译期诊断的单一 sink、能级与来源（含 LSP 派生） |
| [09b-runtime-diagnostics](09b-runtime-diagnostics.puml) | 运行期诊断现场：D-Bus 协议适配、调用栈快照与宿主限制 |
| [10-static-checks](10-static-checks.puml) | 装载期检查 Pass 目录与诊断汇聚 |
| [10b-program-analysis](10b-program-analysis.puml) | 循环候选、段 CFG、效果摘要与跨迭代访问依赖 |
| [11-save-format](11-save-format.puml) | 存档字节布局与版本身份 |
| [12-load-pipeline](12-load-pipeline.puml) | 文件读取、声明就绪/ERD装载与 AST 安装 |
| [12-load-finalization](12-load-finalization.puml) | 装载定型、IR 发布与分段取用（Pass 目录见 10，降级见 10b） |
| [12b-restart](12b-restart.puml) | FORCE_QUIT_AND_RESTART 的世代校验、清理顺序与同目录重载 |
| [13-runtime-control-loop](13-runtime-control-loop.puml) | pump防重入、帧底交接与执行 owner 转移 |
| [14-system-host-capabilities](14-system-host-capabilities.puml) | SystemHost能力边界 |
| [15-console-qml-handshake](15-console-qml-handshake.puml) | 呈现确认、pending计时、fallback与detach |
| [16-variable-persistence-boundaries](16-variable-persistence-boundaries.puml) | 解析、存储与持久化边界 |
| [17-extension-boundaries](17-extension-boundaries.puml) | 扩展声明目录、注册表与实例装配 |
| [17b-extension-runtime](17b-extension-runtime.puml) | 运行期分派、SQL/CSV 查询与存档采集恢复 |
| [18-literal-decoding](18-literal-decoding.puml) | 字面量解码 |
| [19-undeclared-names](19-undeclared-names.puml) | 未声明名字诊断 |
| [20-wait-result-contract](20-wait-result-contract.puml) | 取值输入与无取值等待的RESULT/RESULTS责任 |
| [20b-saveload-return](20b-saveload-return.puml) | 存读档独立菜单栈、现场恢复与成功载入丢弃 |
| [20c-mouse-input](20c-mouse-input.puml) | INPUTMOUSEKEY五槽、鼠标附加槽与修饰键记录 |
| [21-render-input-api](21-render-input-api.puml) | 指针查询、输入框定位与HOTKEY_STATE |
| [22-stage-history-scroll](22-stage-history-scroll.puml) | 滚动文档、图片层与视口覆盖层 |
| [23-test-pipeline](23-test-pipeline.puml) | 文档示例到测试门禁的流水线 |
| [25-android-saf](25-android-saf.puml) | Android SAF路径边界 |
| [26-ast-save-migration](26-ast-save-migration.puml) | 当前变量/扩展采集及文本、二进制、gzip写出 |
| [26b-save-read-migration](26b-save-read-migration.puml) | 版本读取、扩展全批校验与实际应用顺序 |
| [27-erb-load-order](27-erb-load-order.puml) | 目录枚举、排序配置与同名裁决 |
| [28-room-click-fl-trace](28-room-click-fl-trace.puml) | 仓库ENTER夹具的地图移动主链 |
| [28b-enter-event-dispatch](28b-enter-event-dispatch.puml) | 仓库ENTER夹具的逐行事件筛选、早退与调用 |
| [29-battle-empty-button](29-battle-empty-button.puml) | 空按钮span身份、几何与有效性/提交边界 |
| [30-post-processing](30-post-processing.puml) | 全局舞台设置、局部目标解析、裁剪与效果合成顺序 |
| [31-print-path](31-print-path.puml) | PRINT/HTML 模板编译、指令执行与 ConsoleBackend 行提交 |
| [31b-print-publication](31b-print-publication.puml) | 帧发布、模型投影、QML 委托与图片请求 |
| [32-audio-pipeline](32-audio-pipeline.puml) | SK/EE 音频扩展、AudioPipelinePool、QML MediaPlayer 与生命周期 |

## 共享契约入口与唯一责任

AST、普通运行时与 D-Bus 共享同一编译、求值和执行契约。D-Bus 只做协议适配与诊断宿主保护。下表是符号导航；图只画结构，机制细节写在 [PRD](../../prd.md) 与 [性能记录](../performance.md)，不为命令或函数在图中另建语义表。

| 具体符号 / 入口 | 唯一责任图 |
| --- | --- |
| `loadpass::parseExpressionSource` / `parseScopedExpression`、`bindExpressionFunctions(const LoadContext&, ExpressionNode&)`、`resolveFunctionNodes`；`EraParseTable::runtimeExpression` / `runtimeForm` / `runtimeVariableReference` / `runtimeCommand`；与 `finalizeValidation` 共用的 `loadpass::validateLines` | [06-expression-ast](06-expression-ast.puml)：共享编译、定型、函数绑定与校验契约 |
| `ExpressionEvaluator::evaluate`、`ScriptRunner::executeDiagnosticCommand` / `stepOnce` / `executeLine`、`ExecutionEngine::executeLogicalLine` / `executeInstruction`（`LogicalLine` 与 `execution::Instruction` 两个重载）；`ScriptRunner::callStack` / `m_callContexts` | [02-runtime-step](02-runtime-step.puml)：共享取值、指令执行与调用上下文 |
| `SsaIr::instructionAt` / `exit` / `buildSegment`、`IrData::ssaIr` / `irFragments`、`Exit` 的 `LoopPolicy` / `IfConversion` | [02b-executable-ir](02b-executable-ir.puml)：IR 程序形态与段构造 |
| [02c-runtime-compile](02c-runtime-compile.puml) | `compileLine` / `compileLineAsync` 的临时 AST、绑定观察与 `UnifiedIr` 发布条件 |
| `computeVariableAccess`、`VariableStorage::resolveVariableAccess`（accessKind/accessKey 定型）；`resolveSlot` / `resolveCell`；`ConstantTable::indexForVariable`、`ExpressionParser::parseVariable`；`ExecutionEngine::LhsRef` / `readLhs` / `writeLhs`；`resolveIntLocus` / `resolveStrLocus`；D-Bus `csvIndex` / `csvName` / `csvResolve` 的查询语义 | [07-variable-resolution](07-variable-resolution.puml)：装载期分类、运行期按键/按名分派与名字解析规则 |
| `VariableStorage::snapshotCharaTemplates`、`existCsv`、`csvCharaInt` / `csvCharaStr`、`m_csvIntSlots` / `m_csvStrSlots`；D-Bus `csvChara` / `csvItemPrice` 的存储来源 | [08-variable-storage](08-variable-storage.puml)：角色模板快照与实例存储 |
| `EraDBusDebug::evaluate` / `command` / `inspectionError`；`evalVar` / `evalExpression` / `evalFunction` / `inspectCommand` / `executeCommand`；`ScriptRunner::runDiagnostic` / `diagnosticExecutionRestriction` / `diagnosticCommandRestriction` | [09b-runtime-diagnostics](09b-runtime-diagnostics.puml)：协议、诊断现场与宿主能力限制；签名源为 [`dbus_debug.h`](../../src/eraengine/GameView/dbus_debug.h) |
| `ParseDiagnostics::add` / `replaceOrigin` / `removeOriginFiles`、`DiagnosticPass::run`、`ErbAnalyzer::analyzeWorkspace` | [09-diagnostics](09-diagnostics.puml)：装载期诊断汇聚与 LSP 派生 |
| `ErbLoader::loadDirectory` / `loadDirectoryAsync`、`buildScriptAst`、`loadScript` | [12-load-pipeline](12-load-pipeline.puml) 文件读入、声明就绪与 AST 安装 |
| `markLoadComplete(mode, astRetention)`、`loadpass::finalizeBindings` / `finalizeValidation`、`IrData::fragmentAt` | [12-load-finalization](12-load-finalization.puml) 定型、IR 发布与 AST 生命周期 |
| `ExtensionRegistry` / `ExtensionContext` / `ExtensionAstAdapter` | [17-extension-boundaries](17-extension-boundaries.puml)：扩展声明目录与实例装配 |
| `ExtensionDispatcher` / `ExtensionSaveAdapter` / `SqlProvider` | [17b-extension-runtime](17b-extension-runtime.puml)：运行期分派、查询与扩展存档 |
| `PrintTemplateCompiler`、`handlePrintInstruction`、`flushPendingToSegments` | [31-print-path](31-print-path.puml)：排版串编译、指令执行与行提交 |
| `flattenLine` / `lineBlocks`、帧发布与图片请求 | [31b-print-publication](31b-print-publication.puml)：模型投影与 QML 发布 |

## 回归验证入口

图描述当前实现；图的语法检查与实现行为验证分别执行。相关回归保存在
[src/eraengine/test](../../src/eraengine/test)，包括：

- `test_async_empty_dir`：声明就绪回调、空集、失败与取消。
- `test_builtin_functions`：同步/异步 ERD 装载、关键词读写、维度与角色号省略。
- `test_csv_name_tables`：CSV 稀疏下标、分配边界与越界行诊断。
- `test_dbus_debug`：共享语义探测、inspect不执行、eval副作用、错误/预算与现场恢复、CSV快照查询。
- `test_runtime_ref_cache`、`test_parse_table_ast`：运行期表达式编译、缓存与装载AST契约。
- `test_ast_analysis` 验证循环范围、跨迭代访问对、判定原因、保守回退和 HTML 排版操作。
  `releasesCompiledAst` 还验证同步和后台装载会释放已编译 AST，包括后台 IR 就绪但尚未取走的情况。
- `test_load_contracts`：装载阶段与脚本替换时的声明/AST/诊断一致性。
- `test_input`、`test_array_shape`、`test_extension_roundtrip`：输入握手、数组身份与扩展生命周期。
- `suite_console` 的 `gui_manager` 和 `test_qml_console` 的 `EffectLayerInterface` 覆盖后处理设置、层描述符和目标生命周期。`EffectPixels` 在可编程图形后端验证实际合成，软件后端跳过像素用例。

- `suite_console` 覆盖跨 PRINT 的按钮核、裁剪后的行地址与稳定点击身份。ERB 性能负载统一位于 [`test/bench/ERB/bench.ERB`](../../test/bench/ERB/bench.ERB)。

## 渲染与检查

在仓库根目录执行；图片为本地浏览产物，不提交。跨图导航以本页表格为准；图中只在时序图的 `ref over` 上保留 `[[文件.puml]]` 借用标注。

```sh
plantuml -tpng docs/uml/*.puml
plantuml -tsvg docs/uml/*.puml
```

逐文件检查语法并保留每个子进程的退出状态：

```sh
failed=0
for f in docs/uml/*.puml; do
  if plantuml -checkonly "$f"; then
    :
  else
    failed=1
  fi
done
exit "$failed"
```

图使用 `!pragma layout smetana`；无需为检查生成图片。`10-static-checks` 与 `10b-program-analysis` 分成两张，是因为合成一张时 PlantUML 1.2025.2 的 smetana 会在 mincross 阶段抛 `IllegalStateException`；拆开后两张都远小于该阈值。`02`/`02b`、`09`/`09b`、`17`/`17b` 按主题拆开（步进 vs IR 形态、编译期 sink vs 运行期现场、声明装配 vs 运行期分派），理由是一图一责：合成一张时读者要同时读两套无关的成员表。

### 指令词头与构建选项

`AstBuilder` 在装载期用整词匹配生成 `InstructionToken`。各家族在同一张规则表里声明前缀、基词、后缀顺序和变体。`PRINT` 的组合禁配规则只在本族内生效。控制流只接受表中列出的组合，`jump_markings` 消费控制类 token 生成跳转标记。`PRINT_` 下的状态打印和显示命令分别使用 `PrintStatus` 和 `PrintGraphic`。扩展提供的 `COLUMN` 和字符串目标调用仍由注册表启用。

裸命令也走整词查表。`IF`、`TIMES` 和普通扩展语句使用 `InstructionKeyword::Bare`，由 `LogicalLine::functionName` 保留具体命令名。`PRINT` 和 `CALL` 等基词保留各自的家族类别。没有前缀时使用 `InstructionPrefix::None`，没有后缀时 `has(InstructionSuffix::None)` 为真。`NONE` 不参与命令拼写。带有家族 token 的函数语句沿用原有的命令保留名规则。

存读档词头用 `SAVE` 和 `LOAD` 搭配 `DATA`、`GAME`、`GLOBAL`、`VAR` 或 `CHARA`。`SAVENOS` 独立登记。参数形态按完整 token 查表，比如 `SAVE` + `DATA` 与 `LOAD` + `DATA` 各有自己的规则。`LOADGLOBAL` 和 `RESETGLOBAL` 分别登记，当前均为无参。`ARRAY` 只接受列出的基词与后缀，`ARRAYMSORTEX` 在扩展安装后启用，继续走函数调用。

`EMUERA_INSTRUCTION_TOKEN_BITS` 默认是 `64`，也支持 `-DEMUERA_INSTRUCTION_TOKEN_BITS=32`。同一选项决定 AST 中词头、前缀、后缀和变体的打包布局。32 位布局把互斥的修饰项存放在同一个选择字段中，仍能同时保存 `TONEINPUTSNF` 的 `ONE`、`S` 和 `NF`。两种构建识别相同的词头。此选项会改变 C++ `LogicalLine` 的布局，链接 `eraengine` 的目标应使用相同配置。

| 词缀 | 共享规则 |
| --- | --- |
| `INPUT` 的 `ONE`、`S`、`NF` | 分别表示单字符输入、字符串结果、不强制聚焦。普通、按钮、限时输入各共用一个执行入口。`NF` 用于已登记的限时输入拼写。 |
| `WAIT`、`WAITANYKEY`、`FORCEWAIT` | 共用按键等待入口，`FORCE` 清除跳过状态后继续等待。`AWAIT` 和 `TWAIT` 共用计时入口，是否接受提前结束由 `TWAIT` 的第二参决定。 |
| `PRINT`、`PRINTBUTTON`、`HTML_PRINT` 的 `C` / `LC` | 共用对齐规则，`C` 表示右对齐，`LC` 表示左对齐。普通打印和按钮按列宽补齐，HTML 在自身布局中对齐。 |
| `L`、`W`、`N` | 在 `PRINT` 族分别为换行、换行后等待、保留当前行并等待。`SETIMAGELAYERL` 的 `L` 表示锚定当前行。 |

扩展通过 `CompoundHead{base, prefix, suffix}` 登记明确的拼写。`registerCompoundExpression` 让命令式和式中调用共用签名与实现，回调可从 `Call.head` 读出登记的词段。动态扩展的词段保存在扩展目录，AST 仍使用同一 CMake 选项选定的词头布局。`MAP_`、`XML_`、`DT_`、`ENUM`、`AUDIO_`、`HTML_`、`SPRITE`、`BIT` 等词族按各自的对象和实参签名登记。`GET`、`EXIST`、`CLEAR`、`SET`、`TO` 和 `FROM` 的含义取决于登记的词族。`EVAL`、`EVALF`、`EVALS` 共用求值流程，`MATCHALL`、`MATCHALLEX` 共用搜索流程。

扩展 `Registrar` 的 C++ API 版本为 6。使用旧版头文件构建的扩展需要重新编译。
