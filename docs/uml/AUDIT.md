# UML 语义、复杂度与单一信源审计

审计日期：2026-11-12。实现基线：`3720099`。范围：33 张 `.puml` 与对应 C++/QML 实现；包含运行输入、装载、变量和持久化的最小探针。

**HEAD 现状（实现提交截至 `04b4bb2`）：原审计七项问题及 C1–C9 的本轮判据已覆盖。** C7 的 VARI/VARS 登记修正沿用 `bf088a4`；C8 `e04ec4a` 修正 FORM 子表达式宏展开；C9 `04b4bb2` 统一变量容器解析，函数私有 token 优先，替代此前 C7-b 的系统名遮蔽差异。当前源码经独立评审：warnings-as-errors 构建成功、标准全量 CTest **79/79，175.23 秒**、FL3.8 **零诊断**、真实 app **告警 0 条，变量 18550 个**。证据为 `.goose/ralph/reviewer-c89-i6-{build,ctest,corpus,app,probe}.log`；本次交付只提交已验收源码和审计，不重复运行未改源码的全量测试。33 张 `.puml` 本轮无修改，沿用 C7 的图校验。独立的调试日志调用边界见「已知残差」；历史记录不代表当前行为。

P1 表示应优先处理的值丢失或事实不一致；P2 表示限定触发路径的恢复/契约问题。排序不是线上发生频率的统计。

## C# 对照（2026-11-12，含 C8/C9 收口）

### 裁决摘要

- C1：端口原 SAVEDATA 守卫比 C# 窄 → 已扩为六类致命声明冲突；`1b635c0`，全量指令/方法名补齐 `1501f92`，新版诊断生命周期 `cf515fc`。
- C2：端口存在 C# 没有的未知名容量回落 → 已删除，保留内部 lazy 分配；`d8f818d`、`dcbd483`，指令 REF 目标拒绝与错误传播 `1ab0d22`。
- C3：当前实例 owner、三名单重置与 Dictionary 槽序已与私家 C# 对齐 → 已核无需改；此前名单/读档/槽序修正见 `cbab321`。
- C4：当前单次等待登记、文本 setter 与计时责任已核无需改；此前清框/超时边界和成功输入正文回显已按 C# 修正，见 `9858860`。
- C5：当前按文件撤销贡献已核无需改，变量撤销是端口 I3 能力（C# 无等价 API）；空文件修正 `191da09`，新版诊断生命周期修正 `cf515fc`。
- C6：延后输入顺序与 C# 等价，同步宿主提前提交等待状态为端口保护 → 已核无需改运行行为；注释与生产回归见 `c14f3c1`。
- C7：VARI/VARS 直接登记动态私有变量，跳过 #DIM 族名字检查；I/J 函数内私有读写与不泄漏、字符串与静默 first-wins 均通过。`bf088a4`；语料误拒 62→0，其他诊断完全不变。系统存储名的私有遮蔽由 C9 `04b4bb2` 统一至容器解析。

- C8：FORM 的 `{…}` / `%…%` 子表达式在表达式解析前递归展开宏；普通字符串和 FORM 字面段保持原文，保留次数/体积保护。`e04ec4a`；FL3.8 唯一的 QUEST_57 宏诊断 1→0。
- C9：`VariableStorage::resolveVariableAccess` 是装载期/运行期共享分类入口，`resolveSlot` 返回类型、形状、数据跨度和偏移；AST 与按名指令一致使用私有 token，保留系统存档身份与 #DIM 致命冲突检查。`04b4bb2`。

### C11：背景按钮是脚本设计；dumpRow 展示口径是真实缺陷

按本轮最终裁决撤销“字符串非空才是按钮”的原判据。`FL3.8/ERB/SYSTEM/LIBRARY/WindowDrawer.ERH:30` 定义背景值 `_`，`WindowDrawer.ERB:1611-1615` 主动生成包住 shape 的 `<button value='_'>`；`:1618-1621` 的 MEMO 明确选择 button，避免点击穿透到下层窗口。`_` 并非端口合成，也不得按 shape 或值批量禁用。

| 编号 | C# 出处（两棵树只读核验） | C# 行为 | 端口原行为 | 本轮动作与验收 |
| --- | --- | --- | --- | --- |
| C11 | 私家 `UI/Game/HtmlManager.cs:1340-1349`、`ConsoleButtonString.cs:29-65`、`EmueraConsole.cs:397-412`；原版 `GameView/HtmlManager.cs:903-912`、`ConsoleButtonString.cs:14-49`、`EmueraConsole.cs:319-334`；普通文本核分割对应私家 `UI/Game/PrintStringBuffer.cs:304-314,354-374`、原版 `GameView/PrintStringBuffer.cs:275-285`（实际 fromCssToButton 所在文件） | HTML 按 `value != null` 判按钮，显式空字符串仍是字符串按钮；构造器保留原值，SelectedString 不过滤 `_` 或延迟串；普通文本按按钮核构造 | 背景 `_` 按钮、缺失 value 非按钮、显式空 value 按钮与 C# 一致，属非缺陷；真实缺陷是 dumpRow 对 btnValue 强制 toLongLong，使字符串显示 0，与 listButtons 原文矛盾 | 改 dumpRow 使用 QVariant::toString：整数保持十进制，字符串原样含空串；新增 test_console_buttons 注册到 CTest。不改段存储、screenBlocks、clickAt、buttonValueAccepted、遮挡和世代。验收数据见下段。 |

`@B:` 是脚本标签：`FL3.8/ERB/SYSTEM/LIBRARY/Function_TagSetText.ERB:672-689` 把空参数转换成缺失 value 的 `<button>`，有值时生成 `<button value='…'>`。回归直接从其生产 HTML 入口 `parseRuntimeMarkup → ConsoleBackend::printTemplate` 锁定两侧边框均非按钮，点击不提交；显式 `value=''` 仍可提交空字符串。另一行同时包含整数 410000、`_` shape、`\[TIMETABLE:3\]`、`[CHANGE_COM_OPTION:700]`、`\[MODULE_LIST_IDX:2\]`、显式空字符串：逐块校验 dumpRow 的值，且 listButtons 与 screenBlocks 完全一致。

红证据：`.goose/ralph/c11-red-build.log` 构建成功；运行 `build-debug/src/eraengine/test_console_buttons` 退出 1，`.goose/ralph/c11-red.log` / `c11-red-details.log` 保存诊断断言失败：整数通过，五类字符串显示失败。Qt 初始日志进入 user journal，已提取到文件。首版夹具额外错误地要求 standalone backend 提交后立即清 waitingInput；日志证实空串已交付，故仅改断言为检查 inputSubmitted 信号与提交状态，未改生产输入行为。缺失 value 的边框断言在红阶段已通过，按裁决不为凑红测改行为。

绿证据：`cmake --build build-debug -j12` 成功（warnings-as-errors 开启，本轮成功构建共两次）；`ctest --test-dir build-debug -R 'test_console_buttons|test_console_plane|test_console_backend|test_qml_console' --output-on-failure -V` **4/4 通过**（含 dumpRow 回归与空值/缺失值回归）；`build-debug/src/eraengine/dump_warnings FL3.8 /tmp/c11.txt` 成功，输出 **0 字节 / 0 行**。日志：`.goose/ralph/c11-green-build.log`、`c11-green-ctest.log`、`c11-corpus.log`。全量 CTest 留给看护者终局运行。

当前测试条数为 **79 项（79/79）**；历史区块中的分轮结果只对应当时状态。

| 编号 | C# 出处 | C# 行为 | 端口原行为 | 本轮动作（改/已核无需改） |
| --- | --- | --- | --- | --- |
| C1 | 私家 `Runtime/Script/Data/IdentifierDictionary.cs:134-184,295-323,393-420`；`Runtime/Script/Data/UserDefinedVariable.cs:178-188` | Reserved/SystemInstrument/SystemMethod/SystemVariable/UserMacro/UserGlobalVariable/UserRefMethod 全部 `warnLevel=2`，声明路径 `errLevel>=2` 抛 `CodeEE`；消息分别为 `VarConflictReservedWord`、`VarNameAlreadyUsedInternalInstruction`、`VarNameAlreadyUsedInternalVariable`、`VarNameAlreadyUsedMacro`、`VarNameAlreadyUsedGlobalVariable`、`VarNameAlreadyUsedRefFunction` | 仅 SAVEDATA 的 `BuiltinSavedataConflict`，全局重复 Warning，私有可遮蔽广域；系统名只取部分存储槽 | 改：共享声明入口在登记前按 C# 类别报 Error；删除 SAVEDATA 专用状态；私有/普通/全局/存档统一拒绝；补 `DAYNAME/GAMEBASE_URL/GAMEBASE_VERSIONNAME/MONEYNAME/TIMENAME`，排除端口独有 `NOTUSE_38`；宏名由真实预处理器传入。原 SAVEDATA/私有遮蔽断言按 `UserDefinedVariable.cs:178-188` 反转。 |
| C2 | 私家 `Function/Creator.Method.cs:2365-2382` `GetVariableToken(...) == null -> throw CodeEE(trerror.NotVariableName...)`；`Variable/VariableData.cs:17-24` | 未知 VARSIZE 报错；数据块声明时分配，无 lazy geometry/cells 差异 | 端口未知名曾回落 geometry 的 `allocatedSlots` | 改：保留未知名守卫、CHARADATA 身份及 allocatedSlots 内部化；补指令入口的 REF 目标身份检查，errorOccurred + false 报含目标名的错误，RESULT 不变；arrayLengths 同样检查解析后的目标。见 C2 既有出处。 |
| C3 | 私家 `Variable/VariableData.cs:19-21,1089,1114,1138` | MAP/DT Clear 内容保留条目；XML Remove 条目；三张名单分开 | 端口三族 reset 与名单已分别实现；MAP 槽序已对齐 Dictionary | 已核无需改。 |
| C4 | 私家 `GameView/EmueraConsole.cs:479-486,643-650`；`Instraction.Child.cs:847,902,858,913,1098,1148`；`Process.SystemProc.cs:146` | WaitInput 单 setter；INPUT 家族各一次 ApplyTextBoxChanges；WaitInput 内 presetTimer；OneInput 走 update_lastinput | 端口 runner 单次发布、machine 负责状态/计时；preset 消费一次；无 OneInput 等价状态 | 已核无需改；C# 的文本 setter 是 `MainWindow.ChangeTextBox`，不是 INPUT 隐式消费。 |
| C5 | 私家 `Loader/ErbLoader.cs:343` `IfFileLoadClearLabelWithPath(filename)`；`Data/LabelDictionary.cs:177`；`Script/Process.cs:254`；`UserDefinedVariable.cs:178-188` | label 按文件撤销；变量声明 Add 无撤销等价，重复会撞 | 端口按文件撤销 label/param/function，并做变量 first-wins withdrawal；这是 I3 必要的增量一致性能力 | 已核无需改：按文件贡献完整，C# 对变量不具备撤销能力，判据 I3。 |
| C6 | 私家 `Process.SystemProc.cs:103-109,379-382` | setWaitInput 只 WaitInput；调用方随后写 SystemState；无同步输入宿主，顺序不可观测 | 端口同步宿主先写等待状态再通知；延后路径保持 C# 的 request→state 业务顺序 | 已核无需改；代码注释标明提前状态仅用于同步宿主保护。 |
| C7 | 私家 `Runtime/Script/Parser/LogicalLineParser.cs:474-486,516-525`；`Runtime/Script/Statements/LogicalLine.cs:286-297`；`Runtime/Script/Data/IdentifierDictionary.cs:483-499`；对照 `LogicalLineParser.cs:252-258`、`Data/UserDefinedVariable.cs:178-188` | VARI/VARS 直接构造动态私有变量、不查名字冲突；同名静默保留首个；私有先于系统 token；#DIM(S) 仍检查并抛 CodeEE | VARI/VARS 换算 #DIM(S)，系统名/保留字/广域名误拒且行 isError，读档执行到 VARI I 致命中断 | 改：`bf088a4` 分离登记判据，不改 userNameConflict；生产装载/运行入口锁定 I/J 私有、隔离、VARS I、重复及崩溃形状，#DIM I 仍恰好一条 Error 且 isError；A1 精确减少 62 条，新增及额外减少均 0。系统名遮蔽的后续统一见 C9。 |

| C8 | 私家 `Runtime/Script/Parser/LexicalAnalyzer.cs:1198-1204,1028-1068`；`StrForm.cs:100-140` | FORM 子表达式递归 Analyse，返回前 expandMacro，再 ReduceExpressionTerm；普通字符串 token 不展开 | 预处理器把 @ 后引号段整体复制，FORM 子表达式宏漏展开，QUEST_57 行失效 | 改：`e04ec4a`，递归处理 FORM/条件 FORM 的表达式跨度，宏体引号/逗号/括号不破坏边界；保留 kMaxExpandedLineLength/kMaxExpandMacro；宏、带参/嵌套、普通串负对照与未定义名回归；语料 1→0、app 告警 0。 |
| C9 | 私家 `Runtime/Script/Data/IdentifierDictionary.cs:483-499`；`Statements/LogicalLine.cs:299`；`Variable/VariableData.cs:149-214`；#DIM 边界 `IdentifierDictionary.cs:367-420`、`Data/UserDefinedVariable.cs:178-188` | 私有 token → LOCAL/ARG → 共用系统/用户字典；一个 token 决定类型、形状与实际存储；#DIM 系统名冲突致命 | AST/按名数组/形状查询多套 system-first 判定，VARI A/B/DAY 可登记却访问系统槽 | 改：`04b4bb2`；共享 resolveVariableAccess + resolveSlot，缓存编译身份/形状，活数据按帧/REF 重新取跨度；AST、按名及形状查询同源。I1–I5 由 control_flow、variable_storage_matrix、C7 load_contracts 和 save_variable_map 回归覆盖；独立探针锁定 SET/ARRAYSHIFT/VARSIZE、非零外部 DAY 隔离、#DIM A 致命。系统存档名单、行序、格式不变。 |

C1 的 #DIM 族类别优先级与端口动作对照（不适用于 VARI/VARS）：Reserved → SystemMethod/Instrument → SystemVariable → UserMacro → UserGlobalVariable → UserRefMethod；每类均声明期 Error、含变量名、拒绝登记。`UserRefMethod` 只由显式注册接口覆盖；私家 `ErhLoader.cs:384-390` 的 `analyzeSharpFunction` 当前直接 `NotImplCodeEE`，普通 `#FUNCTION` 不归此类。

C1–C6 → commit → 测试 → C# 出处：C1 `1b635c0` / `1501f92` / `cf515fc`，`test_load_contracts::declarationNameCollisions` / `macroNameCollision` / `replacementDeclarationDiagnostics`；C2 `d8f818d` / `dcbd483` / `1ab0d22`，`test_array_shape` / `test_statements`；C3 `cbab321`，`test_extension_roundtrip`；C4 `9858860`，`test_input` / `test_console_backend` / `test_qml_console`；C5 `191da09` / `cf515fc`，`test_load_contracts`；C6 `c14f3c1`，`test_input`。精确 C# 出处见本表及历史各轮源码核验；各提交的先红证据与验证范围见过程记录。

### C9：同一变量目标与入口映射

不变量：给定 `(scopeKey, name, indices)`，装载期 `computeVariableAccess` 与运行期名字访问必须调用容器同一分类策略；AST 编译键仅缓存身份，不拥有数据。私有 token 优先于 LOCAL/ARG、角色/系统及用户全局；伪变量和常量由容器分类。`VARI/VARS` 可提供系统同名私有 token；`#DIM A` / `#DIM I` 继续在装载期致命。容器级夹具绕过文本合法性检查登记私有 token，逐项比较 AST kind/key、容器句柄、跨度/偏移、值与形状，覆盖 A/B/DAY/MONEY/I/J 等名字。

| 原入口组（13 组） | 当前容器路径 |
| --- | --- |
| 1. computeVariableAccess | resolveVariableAccess，AST 不再自定优先级 |
| 2. resolveIntLocus | accessForStorageKey → resolveVariableAccess |
| 3. getIntElement1D | readIntByName → resolveSlot/readInt |
| 4. setIntElement1D | writeIntByName → resolveSlot/writeInt |
| 5. getStrElement1D | 作用域字符串入口 → resolveSlot/readString |
| 6. setStrElement1D | 作用域字符串入口 → resolveSlot/writeString |
| 7. AST evaluateVariable/readIntNode/readCharaData | 类型化容器句柄 |
| 8. AST writeIntNode/assignVariable/++/-- | resolveSlot/writeInt，删除旧写分派链 |
| 9. AST 编译键/参数/字符串读取 | resolveSlot/readString |
| 10. AST assignStringVariable/结构化字符串写 | resolveSlot/writeString |
| 11. script_runner 系统名捷径 | 作用域容器名字入口 |
| 12. execution_engine 系统名捷径 | 作用域容器名字入口 |
| 13. shape/数组/GETVAR/SETVAR/EXISTVAR | 容器解析身份、形状与元素入口 |

`m_compiledSlots` 在装载名表安装边界构建，缓存存储键、kind、类型、形状；AST 保留 VariableKey。借用跨度只在本次操作有效，不能跨表达式、帧转换或 REF 重绑保存，运行时不靠清缓存切换语义。私有 CHARADATA 使用 owner/name 与隐式 TARGET。`hasSystemVariable` 只保留声明、定义及 resetGlobalVariables 的内建保留身份用途，无 AST/按名分派旁路。`systemStorageNames()` 仍是系统存档身份名单，save_variable_map 无改动，DAY 内建存档行唯一。

### 已知残差：调试日志环境下的 QML 测试退出

独立于 C8/C9 变量判据，`c9-final-ctest.log` 对应全量 `ctest --test-dir build-debug --output-on-failure -j2`，附加 `QT_QPA_PLATFORM=offscreen`、`QT_LOGGING_RULES='*.debug=true;era.trace.debug=false'`、`QT_FORCE_STDERR_LOGGING=1`、`QT_LOGGING_TO_CONSOLE=1`。该次 test_qml_console 的 **136 条断言全部通过，随后 teardown SIGSEGV**；栈反复进入 `src/eraengine/test/test_qml_console.cpp:78` 的 captureBindingLoopWarnings，经 g_previousHandler 递归转发。此特定调用下的日志 handler 递归没有在本轮修复，也不能归因为 CPU 争用。独立评审随后使用标准全量命令在相同源码上 79/79 通过（含 qml_console、tag_print_chain、audio_pipeline）；如保留上述广泛 debug 调用，应另作有作用域的 handler 修复。

## 复杂度

审计前源码图统计：

| 图 | 行数 | 时序控制块最大嵌套 | 主要负担 |
| --- | ---: | ---: | --- |
| 13 runtime-control-loop | 68 | 5 | pump owner、防重入、帧底、挂起和调度交织 |
| 15 console-qml-handshake | 76 | 3 | 输入、呈现确认、超时、过期回调和 fallback |
| 20b saveload-return | 61 | 2 | 多份现场快照及 restore/discard 的先后责任 |
| 20c mouse-input | 72 | 3 | 主结果、附加槽、空白点击和计时取消 |
| 28 / 28b ENTER 夹具 | 46 / 45 | 3 / 3 | 移动主链与逐行事件筛选，已分图 |

嵌套按 `alt/opt/loop/break/.../end` 等时序控制块计数，不是圈复杂度，也不是运行耗时。13 的五层结构反映真实控制流，不能通过隐藏分支宣称实现复杂度降低。05（136 行）、08（119 行）等类图的负担主要是类型/说明密度，不能与时序嵌套直接比较。

基线实际缺陷集中于两个边界：一次等待由多个入口初始化；一个脚本版本的声明、AST 和提交顺序没有一致替换生命周期。应以可复现的状态冲突为修复依据，而不是按变量数量删状态。

## 单一信源边界：哪些变量不应直接合并

| 事实 | 当前 owner / 派生关系 | 本次判断 |
| --- | --- | --- |
| 继续/挂起/终止 | ProcessState::ExecState | 是执行状态 |
| 脚本还是系统处理器执行 | SystemStateMachine::m_atFloor | 是执行 owner，语义不同于 ExecState；未复现二者本身的副本冲突 |
| 脚本 RESULT | VariableStorage 的 m_result 系统槽 | setResult 与 setSystemVariable("RESULT") 写同一槽；存在重复写，没有两份整数值分叉 |
| 系统菜单选择 | SystemStateMachine::systemResult | 与脚本 RESULT 有不同生命周期/用途，不能强制当镜像合并 |
| 声明数组形状 | shapeOf → 声明 → VariableConfig → 空 | geometry/capacity 不应反向成为声明形状；capacity 查询问题见第 7 项 |
| 变量身份 | VariableKey(scope,name)，NameInterner 规范转换 | 字符串存储键是身份的表示；未发现应删除这层表示的证据 |
| 文件持久化映射 | erasave::Map 的 Entry | 与 MAP 扩展对象不是同一种 Map；碰撞问题见第 5 项 |
| 输出版本/可点击批次/呈现请求 | generation / clickableGeneration / presentation token | 三种用途不同；重复初始化 owner 才是本次已证实的冲突 |
| 静态扩展声明目录 | 进程级 first-wins、幂等登记 | 与可变 MAP/XML/DT store 区别对待；后者基线生命周期问题已按 VariableStorage owner 修复（第 6 项） |

早期分轮记录见下方『过程记录』，结论以本表为准。

## 过程记录（历史，不代表 HEAD 现状）

**本节是逐轮工作记录，其中的『未完成』『禁止 SHIP』只描述当时状态，最终结论以文首『裁决摘要』与『C# 对照』表为准。**

**审计基线历史结论（3720099）：不能确认程序已满足单一信源。** 当时确认了输入初始化多入口、增量声明生命周期不一致、存档同名映射碰撞和扩展对象生命周期越界，另有 capacity API 契约冲突；原审计轮仅修正文档，未修实现。

以下保留基线七项修复及逐轮记录的原有顺序。`FIXED` 行描述对应提交当时的修复范围，后续 C# 对照可能继续收紧规则；例如第 5 项的 SAVEDATA 专用拒绝与第 7 项的生产容量回落均已由 C1/C2 后续裁决替代。文中的临时日志和 work-summary 引用是当轮证据位置。

### 已确认的实现问题（保留基线复现，逐项标记修复）

<a id="input-init"></a>
### 1. P1：同一次脚本等待重复初始化控制台

FIXED @0f032f3 — test_input::scriptWaitInitializesConsoleOnce。脚本等待仅由 runner 挂起后发布；machine helper 只管理等待、结果与计时，host.readAnyKey 不再初始化 backend。kind/default/mouse/lineKey 来自同一请求，覆盖 TINPUTS 空回车/超时与后续 WAIT 的恰好一次初始化。

以下为基线历史：

位置：

- [EraEngine 接收 runner 请求](../../src/eraengine/eraengine.cpp#L562) 与 [接收 machine 请求](../../src/eraengine/eraengine.cpp#L773)。
- [runner 在执行结果挂起后再次发通知](../../src/eraengine/GameProc/script_runner.cpp#L575)。
- [限时字符串等待先发 machine 通知](../../src/eraengine/GameProc/system_state_machine.cpp#L739)。
- [backend 每次重置 preset/default/submitted/generation](../../src/eraengine/GameView/console_backend.cpp#L1791)。
- [host.readAnyKey 又有直接通知入口](../../src/eraengine/eraengine.cpp#L2173)。

最小生产接线探针：`EraEngine` 内存装入 `@SYSTEM_TITLE; SETTEXTBOX "preset"; TINPUTS 60000,"fallback"; WAIT`，关闭 pacing，通过 `runSystem()` 运行，再调用 backend 的 `submitStringText("")`。

实际输出：

```text
request 1 "TINPUTS" textbox "preset"
request 2 "TINPUTS" textbox ""
timed wait request count 2
empty enter RESULTS ""
```

第二次请求覆盖默认值并再次消费 textbox preset。超时闭包仍保存 `fallback`，导致空回车与超时交付不一致。探针继续到 WAIT 时还记录了 machine、host、runner 三次通知，最后一种类型是 `WAIT`。

验收约束 I1：对每次逻辑等待 w，`count(backend.initialize(w)) = 1`，kind/default/mouse/lineKey 必须来自同一等待请求。现有 `test_input` 的系统标题“一次通知”断言没有覆盖生产脚本限时输入的双通知链。

<a id="sync-resume"></a>
### 2. P2：同步系统输入恢复被后置等待状态覆盖

FIXED @cd763f3 — test_input::synchronousSystemInputReachesLoadMenu。setWaitInput 在通知前提交 WaitSystemInput，保留 skipNow 无等待分支；同步 resume 可推进读档菜单，延后提交与取消路径保持通过。本修复的顺序保证限于取值输入 setWaitInput。

以下为基线历史：

位置：[setWaitInput / setWait](../../src/eraengine/GameProc/system_state_machine.cpp#L270)、[resume](../../src/eraengine/GameProc/system_state_machine.cpp#L571)、[schedulePump](../../src/eraengine/GameProc/system_state_machine.cpp#L756)。

`setWaitInput()` 先发输入通知，再写 `WaitSystemInput`。同步接收者在通知内 `resume(1)` 已将状态改为 Continue；重入 pump 排队后，外层又写回 WaitSystemInput。排队回调仅在 `isRunning()` 时推进。

探针在标准标题第一次 `inputKindRequested` 内同步调用 `resume(1)`，运行事件循环后：请求数仍为 1、systemResult 为 1、system state 仍是 Openning、exec state 仍为 WaitSystemInput，没有进入读档菜单。

此触发条件是同步输入宿主/自动输入接收者；没有证据说明普通 QML 延后点击会自然走到同样的时序。I2：已接受的同步输入不得被同一请求的后续写等待状态覆盖。现有测试在 `run()` 返回后才提交，未覆盖该重入窗口。

<a id="incremental"></a>
### 3. P1：正式脚本构建入口在增量替换时使用旧声明

FIXED @d573bf8 — test_load_contracts::incrementalReplacementUsesCurrentDeclarations。prepareScriptDeclarations 在 AST 构建前准备新版声明，loadScript 安装 ScriptData 并消费准备标记，不再撤销新 AST 使用的声明；覆盖普通与预登记入口、RHS kind/valueType、错误状态、声明类型/长度及标签移行。

以下为基线历史：

位置：[buildScriptAst 的前置登记](../../src/eraengine/GameProc/era_parse_table.cpp#L954)、[登记去重](../../src/eraengine/GameProc/era_parse_table.cpp#L1320)、[loadScript 才删除旧局部声明](../../src/eraengine/GameProc/era_parse_table.cpp#L580)、[赋值 RHS 类型分支](../../src/eraengine/GameData/ast/ast_builder.cpp#L914)。

复现：

1. `buildScriptAst → loadScript → markLoadComplete` 装入 `P.ERB`：`@F; #DIM VALUE, 3; VALUE = 123`。
2. `beginIncrementalLoad()`。
3. 经同样正式入口替换为 `@F; #DIMS VALUE, 2; VALUE = hello`，收尾。
4. 与新建 EraParseTable 一次装入第 3 步源码比较。

替换路径 RHS 保持 Variable（构建初始类型 Int），收尾不报错；全新构建得到 StrForm、Str 类型。`m_declarationScripts` 阻止构建前登记新版声明；后续删除/重登记已经晚于 RHS 分支选择。

I3：同一脚本版本 v 的 `declarations(v)`、`AST(v)`、`ScriptData(v)` 必须一致；替换后语义应与最终源码的一次性装载相符。现有局部声明替换测试使用直接 AstBuilder 辅助函数，绕过了这个前置登记协议。普通首次装载未在本次探针中复现同样问题。

### 4. P2：同名 ERH 替换没有撤销旧全局声明贡献

FIXED @e95f67d / ce0f2b6 — test_load_contracts::headerReplacementWithdrawsOwnedGlobals / headerReplacementWithdrawsRuntimeCharaData。按成功登记的脚本来源撤销全局变量/常量及 storage CHARADATA 分类，保留其他来源 first-wins + Conflict 和内建/宿主分类；普通与预登记入口都与最终源码一次装载比较，不清空整表。

以下为基线历史：

位置：[loadScript 替换分支](../../src/eraengine/GameProc/era_parse_table.cpp#L568)、[仅删除局部作用域](../../src/eraengine/GameProc/era_parse_table.cpp#L580)、[全局声明 first-wins](../../src/eraengine/GameData/ast/variable_table.cpp#L402)。

复现：以 header 模式装入 `H.ERH: #DIM FOO, 3`，收尾；开启增量装载，以同名 header 替换成 `#DIMS FOO, 2`，再次收尾。最终 `variableTable().find("FOO")` 仍为 Int、长度 `[3]`。

ScriptData 已替换，旧全局声明贡献仍保留；登记新版只得到 Conflict。缓存清空无法修复其背后的旧声明事实。此问题同样违反 I3。

<a id="save-collision"></a>
### 5. P1：内建名与用户 SAVEDATA 同名导致存档往返丢值

FIXED @8bfcbaa — test_load_contracts::savedataBuiltinCollisionIsRejected / test_save_variable_map::savedataBuiltinCollisionRoundTrip。选择方案 (b)：VariableTable::addChecked 拒绝没有私有段身份的内建同名 SAVEDATA，返回 BuiltinSavedataConflict，声明扫描给出含变量名的 Error。私有条目继续按段身份区分；公开 capture/apply 验证 DAY=123 往返保真。旧 SAVESTR「用户索引胜出」断言锁定的是缺陷而非契约，已在同一提交纠正。

以下为基线历史：

位置：[Map 按名索引覆盖规则](../../src/eraengine/GameData/Variable/save_variable_map.cpp#L67)、[内建条目](../../src/eraengine/GameData/Variable/save_variable_map.cpp#L198)、[追加用户条目](../../src/eraengine/GameData/Variable/save_variable_map.cpp#L222)、[按文件名字回查并应用](../../src/eraengine/GameData/Variable/variable_storage.cpp#L2843)、[运行 AST 优先系统槽](../../src/eraengine/GameData/ast/variable_table.cpp#L118)。

公开声明/存储 API 探针：加入全局作用域的普通 `DAY` 声明（`isSavedata=true, lengths={1}`，不是 GLOBAL 生命周期），系统 DAY 设为 123，capture Normal 再 apply。

```text
saved DAY dimensions=[1000] first=123   # 内建条目
saved DAY dimensions=[1] first=0       # 用户条目
loaded DAY=0
```

两个条目同时写出，但 `findByName` 只返回用户行；加载无法保持原有系统槽值。已有 `test_save_variable_map` 明确锁定“同名内建/用户行并存，用户索引胜出”，没有验证该情况下往返保真。

I4：存档身份到运行槽的映射必须无歧义；同名并存必须有明确拒绝规则或可还原身份。该复现使用公开 API，尚未把同名声明扩展为完整目录游戏夹具；不宣称每个游戏都会遇到。

<a id="extension-lifetime"></a>
### 6. P1：MAP/XML/DT 的可变 store 生命周期超出游戏实例

FIXED @1eea21d — test_extension_roundtrip::extensionObjectsBelongToGameInstance。owner 选择 VariableStorage（每个 EraEngine 一份），持有 MAP/XML/DT typed store；运行回调通过 context.storage、capture/restore 显式通过同一 owner。两个真实游戏实例互不读写，clearForReload 仅清本实例，restore(owner, {}) 保留同实例 overlay，既有 roundtrip 仍通过。

以下为基线历史：

位置：[MAP static store](../../src/eraengine/GameProc/fork_extension.cpp#L141)、[XML static store](../../src/eraengine/GameProc/fork_xml.cpp#L399)、[DT static store](../../src/eraengine/GameProc/fork_datatable.cpp#L136)、[clearForReload 只重置实例成员](../../src/eraengine/GameData/Variable/variable_storage.cpp#L650)。

MAP 探针 restore `AUDIT_M: K=previous-game`，新建另一份 VariableStorage，或对原实例执行 `clearForReload()`；使用相同 SAVE_MAPS 配置 capture 仍取到旧对象。XML/DT 的进程静态生命周期由源码确认，本次动态探针只使用 MAP。

运行注册回调按引擎实例装配，并不意味着其可变对象也按实例隔离。I5：要求独立的游戏实例 A/B，不应互相读写对方的可变对象；游戏重载后的可见对象必须遵守明确生命周期。

`restore({})` 保留对象是现有 overlay 语义，不能单凭这一点判错；问题是它同时作用于跨实例、跨游戏的静态对象。修复需要决定明确的游戏/引擎 owner，简单在某个实例重载时清空全局表仍可能伤到另一个实例。

<a id="capacity"></a>
### 7. P2 契约冲突：allocatedSlots 多维分支不是分配槽数

FIXED @7c8985f — test_storage_form::allocatedSlotsCountsMaterializedCells / test_array_shape。选择方案 (a)，删除 geometry 首维提前返回，统一计数实际扁平槽位；契约、旧错误断言与调用点回落同步，详见下节。

以下为基线历史：

位置：[allocatedSlots](../../src/eraengine/GameData/Variable/variable_storage.cpp#L884)、[现有测试锁定首维](../../src/eraengine/test/test_storage_form.cpp#L331)。

声明 MATRIX `[2,3]`：首读前返回 0；只读 `getGlobalInt2DRaw` 注册 geometry 后返回 2；写入 `[1,2]=99` 后仍返回 2。geometry 分支直接返回首维，未检查 cells 分配。

这与函数名、头部“容器当前已分配槽数”的注释、旧 UML capacity 描述冲突。但现有测试明确要求多维返回首维，所以不能仅凭名称宣布该行为是新运行回归，也未证实它已影响声明数组的 shapeOf。应先统一 API 契约，再决定改名/拆分查询还是修改实现与兼容测试。

### #7 契约决策：方案 (a)，只报告实际分配槽数

`allocatedSlots(storageKey)` 报告实际已分配的整数/字符串扁平槽数，不含容器预留 capacity，不从声明长度或 geometry 首维推算。仅首读登记 geometry 时返回 0；MATRIX `[2,3]` 写末格后返回 6。CHARADATA 保留 arena 中已分配角色块的 cells 总数语义，不按最大角色编号推算。

生产调用点为 `arraySize` / `arrayLengths` 的无声明形状回落：有形状仍优先取 `shapeOf`；无形状时回落为实际槽数（单个扁平计数）。此前 `test_storage_form` 的 G2 以及 `test_array_shape` 的无声明二维首维断言锁定的是缺陷，不是契约，已在同一实现提交纠正。此影响仅涉及分配计数及无形状回落，声明形状不随首读、写入或容量变化。

`shapeOf` 继续遵循 **VariableTable 声明 → VariableConfig → 空**。`allocatedSlotsCountsMaterializedCells` 经正式 buildScriptAst/loadScript/markLoadComplete 验证：声明二维整数/三维字符串首读不分配、写末格统计全部槽位且声明形状不变；无声明运行期多维即使分配了 cells，shapeOf 仍为空；VariableConfig 提供形状时仍可无分配。`test_array_shape` 保留独立的形状断言。UML 对应 08-variable-storage。

### 原审计轮修正的图错误（基线历史）

- 01：不存在的 `runLoadPasses()` 改为 `markLoadComplete()`，pass 容器改为真实的 `std::array<LoadPass,7>`。
- 02/03：移除假定生产存在的 `continueExecution → runner`、`execStateChanged → machine` 接线；明确由 machine pump 恢复。slice 可以跨 CALL/RETURN 帧。
- 04/15/13：画出输入多入口现状，标明重复初始化与同步恢复缺陷，不再把目标不变量描述成当前保证。
- 05/16/17：去掉 ExtensionSaveAdapter 到 erasave::Map 的错误连接；Storage 消费 Entry，codec 只产生 Document，调用方负责 extension restore。
- 06/08：VariableKey 字段使用源码的 `scope/name`，身份在装载绑定时已 intern；普通槽 resize 与角色 arena.ensureBlock 分开说明。
- 05/08：移除重复写死的格式版本数值，版本布局由 11 负责。
- 12：补齐调用方显式 `markLoadComplete` 边界；pass 不调用 parsecheck 链，诊断切片由 Table 统一提交；Finalized 下重复收尾为 no-op。
- 15：token=0 是当前 pending 的兼容确认，只有过期非零 token 被过滤。
- 19：严格未知标识符诊断标注 ErbLoader 启用 strict 的前提，直接 AST 夹具默认兼容。
- 20c：空白鼠标字符串提交原样交空串，只有 submitStringText 才替换默认值。
- 25：SAF 无显式 CSV 不猜父目录；Rename 使用 provider absoluteFilePath；枚举为 Unsorted。候选策略链接 27，避免再维护一份不同版本。
- 26b：说明 extension overlay、缺失对象保留和预验证的原子性范围，不宣称完整状态提交/回滚。

### 原审计轮验证与限制（基线历史）

- 修改后逐文件 PlantUML `-checkonly` 检查，覆盖全部 33 张图；导航目标和 Markdown/Puml 锚点另行检查。
- 现有 build-debug 二进制运行 13 项针对性 CTest 全通过：input、system_flow、console_backend、qml_console、load_contracts、array_shape、chara_arena、load_snapshots、save_variable_map、extension_roundtrip、name_locus、string_locus、storage_form。未重编译引擎，本轮不修改实现。
- 在现有共享库上运行三份额外探针：正式增量装载比较、变量/存档/扩展生命周期、生产 EraEngine 输入与同步恢复。探针确认的失败与现有测试通过同时存在，表明覆盖缺口。
- 临时证据位于 `/tmp/uml-load-probe-20261111.cpp`、`/tmp/variable-audit-mLXRuY/probe.cpp`、`/tmp/uml-input-audit.cpp`，输出 `/tmp/uml-input-audit.log`、`/tmp/uml-audit-ctest.log`。这些临时文件不是仓库测试，不作为长期回归保障；上文保留了触发步骤与观测。
- 本轮没有验证所有宿主、所有外部游戏与所有平台，也没有完成上述实现修复。后续关闭问题应以正式入口的回归测试和具体 owner/生命周期调整为依据，不能只改图或增加缓存失效点。

### 修复后的 UML 同步范围

- 04 / 13 / 15 / 20 / 20c：脚本等待唯一发布者、完整请求参数、setWaitInput 通知前提交状态，以及限时 helper 先准备等待再由 runner 通知。
- 12：脚本版本准备 → 按来源撤销旧贡献 → 登记声明 → AST → ScriptData 安装，预登记共用同一准备状态。
- 05 / 08 / 16：内建同名 SAVEDATA 拒绝策略、存档身份与实际分配计数契约。
- 05 / 16 / 17 / 26 / 26b：VariableStorage 实例持有可变扩展 store，运行/采集/恢复共享 owner，局部 reload 与空 overlay。

七项关闭依据是上述实现提交与生产入口回归；图只记录新事实。最终验证覆盖 warnings-as-errors 全量构建、79 项串行 CTest、全部 `.puml` 的 `plantuml -checkonly` 及 `git grep` 残留错误描述检查；执行结果和原红灯关键行集中保存在 `.goose/ralph/work-summary.txt`。不扩大为对所有宿主、游戏或平台的验证保证。

最终收尾验证（迭代15，2026-11-11）：`cmake --build build-debug -j12` 成功，`EMUERA_WARNINGS_AS_ERRORS=ON`，无告警；`ctest --test-dir build-debug --output-on-failure` 串行 **79/79** 全绿。全部 33 张图 `plantuml -checkonly docs/uml/*.puml` 退出 0；`git grep` 对当前图的旧多入口、旧静态可变 store、旧首维返回与旧通知后写等待描述无匹配（退出 1）；基线历史描述只保留于本文明确标记的历史段落。`git diff 2135ef2 --check` 通过。详细日志为 `.goose/ralph/audit-final-iteration15-{build,ctest,plantuml,description-grep,diff-check}.log`。


### 第二轮早期状态记录

C2 已完成修复，C6 已核对并补充延后路径回归；C4 已补文本提交边界及正文回显；C5 已完成文件粒度核对并修复空文件替换；C3 修正及红测已完成，最终验证见 work-summary；C1 尚未完成，禁止按全项 SHIP。

### C2 对上一轮 #7 裁决的修正

上节“生产调用点为 arraySize / arrayLengths 的无声明形状回落”现已撤销：C# 不存在这种回落。
`allocatedSlots` 仅供存储内部诊断与实现测试，生产代码没有任何调用点；统计 materialized cells 的
测试可保留为内部实现检查，不作为 C# 契约。`test_array_shape` 的 RUNTIME_ONLY / RUNTIME_2D
以及 `test_storage_form::allocatedSlotsCountsMaterializedCells` 的 “array queries without declared
shape fall back to allocated cells” 断言原来将未知名字的分配量提升成脚本长度，与上列 C#
2372-2375 的空 token 致命错误相反，已反转。未知名有 cells 或 VariableSize 配置均不能成为 token。
新增测试复用已有 test_array_shape 注册，未新增/删除测试目标，无需修改 CMake 注册。

验证状态见 `.goose/ralph/work-summary.txt`；首轮红测因夹具编译错误未到语义断言，不能声称先红后绿已完成。

### C2 / R1：合法 CHARADATA 与回归夹具

`IdentifierDictionary.cs:484-538` 的 `GetVariableToken` 返回私有或
`varTokenDic` token；不能用端口“全局/私有分表”遗漏另一张 CHARADATA 声明表。
`isDeclaredVariable` 现在同时查 `find` / `findCharaData` / 系统变量，未知名的
cells、geometry、VariableConfig 仍不能提供变量身份。生产入口
`unknownVarsizeRejectsAllocatedStorage` 增加合法 CHARADATA 的 VARSIZE 与
arrayLengths 检查，原有四种未知名拒绝和 lazy 默认值检查保留。

`test_statements` 的旧夹具 `#DIM SHARED ARR_V` 并未声明 ARR_V（SHARED
不是声明修饰符）；旧断言“两个结果相等且不等于元素值 7”会将两个 0 当成功。
现改有效 GLOBAL 声明并断言两种写法都得到声明长度 4；用独立的 SIZE_IDENT
存观测结果，避免 RETURN 改写 RESULT。失败日志改用 qCritical，使非 Debug
构建也保留失败消息。没有删除测试，CMake 注册不变。

本轮实际红测输出见 `.goose/ralph/c2-red-tests.log`：
`test_array_shape ... Subprocess aborted`，
`what(): 数组长度查询："C2"不是变量名`。构建通过后运行到语义阶段，
不再将上一轮的编译失败当成红测；全量首测被工具 60 秒限制中止。
尚未完成全部 C1–C6；不得据此标记整体完成。

R1 本轮复测结果：构建通过且无告警，PlantUML 全过，ctest 仍 77/79，
`test_array_shape` 与 `test_statements` 从已知异常/失败变为普通失败，
CTest 未记录任何断言消息（即便测试失败分支已改 qCritical）。
故本段改动尚未验证成功，不能认定 C2 完成；按 R9 留工作区不提交。
下一轮首先解决测试失败消息不可见并定位实际失败断言，禁止据“无 abort”判绿。

### C2 / R2：定位三个失败，保留严格断言

第二次评审提供 stderr 环境开关后，本轮将 lazy 复合断言拆成每个观测值。
`.goose/ralph/iteration2-first-ctest.log` 记录实际语义红测：四种 mode 的
`A:0/1/2/4` 均正确得到 `3/0/4/3`，仅 `C2 unwritten string cube reads empty`
失败；`HTML_TAGSPLIT truncates parts but reports the full count` 也失败。
VARSIZE 两种写法在修正读取接口后通过。根因与处置如下：

- 字符串默认值夹具曾用 `RESULTS:0 = C2_CUBE:0:0:0`，这会赋入文本而非变量值。
  改用 `'= `（实际运算符不含尾空格）求字符串表达式；空串期望不变。
  权威：`emuera.em/Emuera/Runtime/Script/Statements/ArgumentBuilder.cs:1161-1181`，
  `op == OperatorCode.AssignmentStr` → `srcTerms[0].Restructure(exm)`；
  `OperatorCode.cs:49` 的 `AssignmentStr` 对应 `"'="`。
- `test_statements` 的 SIZE_IDENT / RESULT2 为用户变量，不能用仅识别内建的
  `getSystemVariable` 观察；改用用户全局读取，两个值仍必须都是 4。
  旧“相等且非 7”可由两个 0 满足，不能验证 C# `Creator.Method.cs:2381`
  `return var.GetLength(dim)`。SHARED/GLOBAL 与 RETURN 槽覆盖处置沿用上节。
- HTML_PARTS 原来没有声明，只预写五个 cells；旧断言把写入数量当数组容量，
  与 `emuera.em/Emuera/Runtime/Script/Statements/Instraction.Child.cs:360-362`
  `spSplitArg.Var.GetArray()` / `Math.Min(output.Length, strs.Length)` /
  `Array.Copy(strs, output, outputlength)` 相反。新增位于可执行语句前的
  `#DIMS GLOBAL HTML_PARTS, 5`，保留完整计数 7、容量 5 的期望，另检查
  索引 5/6 仍为空，证明未写入被截断部分。原测试没有删除，CMake 注册不变。

存储读取前的 lazy 分配未显示长度或零/空默认值差异；不能由错误的字符串赋值夹具
推断生产分配缺陷。最终验证结果记在 work-summary；C1/C3–C6 仍未完成，禁止整体 SHIP。


### C2 / R3：补齐隔离未知名回落的生产语义红测

前两轮“CHARADATA 被误拒绝”和“字符串赋值/HTML 夹具错误”的失败，不能单独证明
未知名回落缺陷。此次使用 `.goose/ralph/c2-semantic-red.py`，只把
`arraySize`、`arrayLengths` 和 `BuiltinOp::VarSize` 恢复为 `b96b30a` 的逻辑，
保留正确的 CHARADATA 身份解析及全部修正后的夹具；脚本在 finally 中恢复生产文件。
未改动两棵 C# 树，也未改测试注册。

实际红测：`iteration3-c2-red-build.log` 构建成功；
`iteration3-c2-semantic-red.log` 中 test_array_shape 退出 8，输出：

```text
[FAIL] C2 mode 1: VARSIZE rejects unknown name regardless of cells/config
[FAIL] C2 mode 2: VARSIZE rejects unknown name regardless of cells/config
[FAIL] C2 mode 3: VARSIZE rejects unknown name regardless of cells/config
[FAIL] C2 mode 0: arrayLengths rejects unknown name
[FAIL] C2 mode 1: arrayLengths rejects unknown name
[FAIL] C2 mode 2: arrayLengths rejects unknown name
[FAIL] C2 mode 3: arrayLengths rejects unknown name
```

mode 1/2/3 分别预置一维 cells、二维 runtime geometry、VariableSize 配置；
这些均不能使 C# `GetVariableToken` 返回 token。权威仍为
`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:2372-2381`：
`var == null` → `CodeEE(trerror.NotVariableName)`，随后才 `return var.GetLength(dim)`。
原版 `Emuera/GameData/Function/Creator.Method.cs:369-375` 的
`が変数名ではありません` 同义，两树一致。此次证据直接否证旧回落，
不再把编译失败或夹具失败作为未知名缺陷红测。

合法 CHARADATA 的 `arrayLengths` 与生产脚本 `VARSIZE` 均继续验证；
声明后未写的整数/字符串数组继续严格验证长度及零/空默认值。
`allocatedSlots` 的现存调用除实现本身外均在 test 目录，保留为内部诊断，
头文件明确“非形状、非脚本可见”；C# 无该 API，不能赋予脚本契约。
本次提交收束 C2 回归与夹具修正，最终构建/全量 ctest/PlantUML 结果和提交映射见
work-summary；该段为历史进展，当前 C2/C6 已通过，C1/C3/C5 仍未完成，C4 见末节。

C2 / R3 最终验收：`cmake --build build-debug -j12` 成功、零告警；
`ctest --test-dir build-debug -j12 --output-on-failure` 79/79（29.44 秒）；
`plantuml -checkonly docs/uml/*.puml`、`git diff --check` 均通过。
相对 b96b30a，两棵 C# 树无差异。日志：iteration3-final-*.log。


### C6 延后输入与同步宿主保护（iteration 4）

私家版 `emuera.em/Emuera/Runtime/Script/Process.SystemProc.cs:116-146`
构建 `InputRequest` 并执行 `console.WaitInput(req)`；`:234-237` 的
`openingInput()` 随后赋 `state.SystemState = SystemStateCode.Openning`。
原版 `Emuera/GameProc/Process.SystemProc.cs:103-109,190-194` 同序，两树一致。
私家版 `emuera.em/Emuera/UI/Game/EmueraConsole.cs:643-644` 的
`state = ConsoleState.WaitInput; inputReq = req;` 只登记等待，不同步交付用户值；
原版 `Emuera/GameView/EmueraConsole.cs:479-480` 相同。

端口分开了 `ExecState`（是否运行）与 `SystemStateCode`（下次业务处理器）。
`setWaitInput()` 提前提交的是前者，目的是防止同步信号接收者 `resume()` 后被外层
重新写回等待；调用方设置后者的时点没有提前。延后输入仍在请求返回、调用方设置
业务状态之后交付，提前等待本身不写结果、不恢复处理器。此差异仅是同步宿主保护，
不是把 C# 的业务状态转换挪到通知之前。`setWait()` 任意键路径不属于本项。

新增 `test_input::deferredEngineInputPreservesBusinessOrder` 走生产 `EraEngine`
装载、`runSystem()` 与 `provideInput()`，记录请求和业务状态转换：标题是 request →
Openning；输入 7 重新请求且保留值；输入 1 是 LoadGameOpenning_Begin → request →
LoadGameOpenning_WaitInput；输入 100 返回标题并等待。另验证未答复时运行事件循环
不推进状态。读档状态设置与取消分别对应私家版
`Process.SystemProc.cs:895-901`、`:1048-1054` 的 `beginTitle(); return;`。
既有 `synchronousSystemInputReachesLoadMenu` 同时保留同步回复与延后回复保护。
本项为等价性核验，无 C# 语义缺陷修正，不伪造“先红后绿”；无既有断言删除或反转。
不增加测试可执行文件，沿用 CMake 已注册的 `test_input`。


### C1：修改前类别对照（iteration 5）

首选私家 `emuera.em/Emuera/Runtime/Script/Data/IdentifierDictionary.cs:268–323,367–430`，
`UserDefinedVariable.cs:178–188` 的 `if (errLevel >= 2) throw new CodeEE(errMes, sc)`
将下列所有类别定为声明错误。系统名字来自同文件 :167–179 的 `varTokenDic` / `localvarTokenDic`。
此表是修改前基线，不表示本项已经完成。

| C# 类别 | C# 关键语句/消息资源 | 端口现状 | 动作 |
| --- | --- | --- | --- |
| Reserved | :295–298 / :393–396 `VarConflictReservedWord`, `warnLevel = 2`；:134–148 注册 15 个保留名 | 声明扫描无统一保留名检查 | 统一声明期错误，保持 C# 名字分类优先级 |
| SystemInstrument | :299–304 / :397–402 `VarNameAlreadyUsedInternalInstruction`, `warnLevel = 2` | 声明扫描不检查命令注册表 | 命令名冲突报错 |
| SystemMethod | 同上；:162–165 `nameDic.Add(pair.Key, SystemMethod)` | 声明扫描不检查内建函数表 | 内建函数名冲突报错 |
| SystemVariable | :305–308 / :403–407 `VarNameAlreadyUsedInternalVariable`, `warnLevel = 2`；私有分支 `//システム変数の上書きは不可` | `addChecked` 仅拒绝非段私有 SAVEDATA | 扩展为任何全局/私有声明，删除 SAVEDATA 专用结果 |
| UserMacro | :309–312 / :408–412 `VarNameAlreadyUsedMacro`, `warnLevel = 2` | 声明扫描没有宏身份查询；需核实预处理后的声明名 | 接入宏名字身份，拒绝冲突 |
| UserGlobalVariable | :313–316 / :413–417 `VarNameAlreadyUsedGlobalVariable`, `warnLevel = 2` | 全局重复只 Warning；局部允许遮蔽全局 | 全局重复及私有撞用户全局均改 Error；区分同一站点重复登记 |
| UserRefMethod | :317–320 / :418–421 `VarNameAlreadyUsedRefFunction`, `warnLevel = 2` | 声明扫描无引用函数名字身份 | 核对端口引用函数注册入口并拒绝冲突 |

后续需逐名对齐系统集合，并记录被改变的旧断言及否证出处；C1 当前仍未完成。


### C4：文本 setter、计时器与 OneInput 的实际源码对照（iteration 5）

- **setter 无需改**：私家 `Runtime/Script/Statements/Instraction.Child.cs:858,913,1098,1148`
  INPUT/INPUTS/TINPUT/TINPUTS 都只在非跳过路径调用一次 `exm.Console.WaitInput(req)`；
  系统路径 `Runtime/Script/Process.SystemProc.cs:146` 同样一次 `console.WaitInput(req)`。
  端口分别由 ScriptRunner::step 单次发布和 SystemStateMachine::setWaitInput 发布。
  原版 `Emuera/GameView/EmueraConsole.cs:479-486` 与私家 :643-650 的登记/计时条件两树一致。
- **纠正“消费语句”的前提**：私家 `Creator.Method.cs:7340-7343`
  `exm.Console.Window.ChangeTextBox(arguments[0].GetStrValue(exm))` 直接调用
  `MainWindow.cs:215-217` 的 `richTextBox1.Text = str`。不是 INPUT 消费待处理文本。
  INPUT/INPUTS 在 `Instraction.Child.cs:847,902` 的 `ApplyTextBoxChanges()`
  实际执行 `MainWindow.cs:198-204` 的 `SetTextBoxPos(nextTextBoxInfo)`，是位置变更；
  TINPUT/TINPUTS :1059-1148 没有该调用。不能把这些语句当成 preset 文本消费依据。
- **本轮修正超时文本丢失**：私家 `EmueraConsole.cs:874-885` endTimer 调用
  `RunEmueraProgram("")`，不走 `MainWindow.cs:739-740` 的 `updateInputs(str)`；
  后者 :746-776 才清空 `richTextBox1.Text`。旧端口在每次 notifyInputRequested
  都把 m_textboxPreset 清零，第二次等待错误丢失未被用户改过的 SETTEXTBOX 文本。
  现在等待入口不消费文本，脚本文本及真实编辑都跨超时保留；真实提交清框。生产 EraEngine 测试
  `test_input::timedWaitRetainsScriptTextbox` 连续 TINPUTS → TONEINPUTS 超时 → INPUTS，
  两次缺省交付正确且每次请求都仍见 preset；最后用户编辑提交后转 WAIT。
  红测已编译成功并真正执行：`iteration5-c4-semantic-red.log` 有 3 条失败，
  `timeout preserves SETTEXTBOX at next wait` 两条、`each wait publishes persistent script text once` 一条。
  未删/反转旧断言；`scriptWaitInitializesConsoleOnce` 的“一次消费”措辞只表示避免重复初始化，
  不再作为“下一次等待必须消耗脚本文本”的契约。
- **计时器已核无需改行为**：私家 WaitInput :645-649 只在 Timelimit>0 时 presetTimer，
  :789-791 设 need_settimer，RefreshStrings 尾部 :1869-1872 才 setTimer。
  端口 waitTimedInput/waitTimedStringInput 在发布 UI 前登记 PendingTimedWait，
  onFramePresented 才调用 TimerFn；无视图时直接启动，见 15 号 UML。
  machine 的等待 helper 只处理状态/业务计时，不初始化 UI。
- **OneInput 对应已核**：私家 :645-649 的 update_lastinput 仅位于
  `Timelimit > 0 && OneInput` 分支，不能写成所有 OneInput 都调用。
  `MainWindow.cs:1109-1116` 暂停 WinForms TextChanged/KeyDown、DoEvents 后保存现有文本；
  :731-736 从单字符提交中移除旧基线前缀，:1136-1140 排除删除/无变化。
  端口 QML 的 applyBackendText 防止程序赋值当用户编辑，lastInputed 保存基线，
  textEdited 只提交增长后缀，ConsoleBackend::oneInput 决定单字符截断。
  Qt 无须实现 WinForms 的解除事件订阅/DoEvents，但必须保留对应的程序赋值保护和基线。
- **提交时点已修（iteration 6）**：私家 `UI/Framework/Forms/MainWindow.cs:739-740`
  的 `updateInputs(str); console.PressEnterKey(...)` 与 :746-776 的
  `richTextBox1.Text = ""` 明确先清框后恢复脚本；原版
  `Emuera/Forms/MainWindow.cs:412-443` 两树一致。删除等待入口清框和人为的
  m_textboxPreset 保留标记；实际整数/字符串/任意键提交在可重入信号之前清框，
  直接 EraEngine::provideInput/String 在 resume 前清框。INPUTMOUSEKEY 不走
  PressEnterKey，因此保持独立 primitive 路径。空白鼠标点击同步清理 backend 文本。
  不在信号返回后清框，避免抹掉下一次等待脚本刚设置的文本。
- **补齐非法整数尝试（iteration 7）**：私家 `MainWindow.cs:739-740`
  先 `updateInputs(str)` 后 `console.PressEnterKey(...)`，:746-776 清框；
  `UI/Game/EmueraConsole.cs:952-953` 才 `long.TryParse` 失败返回 false。
  端口原 submitIntegerText 在失败时直接返回，导致非法文本残留。现拒绝非法/溢出整数及
  无默认值空白输入时同样清框，不发 inputSubmitted，不恢复脚本；有效提交只清一次，
  保留同步下一等待 SETTEXTBOX。正式 QML 键盘用例
  `test_invalidIntegerClearsBeforeValidation` 红测实际输出 `Actual: abc / Expected: 空串`，
  日志 `iteration7-c4-invalid-red.log`，编译成功后执行，非编译错误。
  `submittedTextboxClearsBeforeResume` 已用正确的 `RESULTS:1 '= GETTEXTBOX()` 表达式赋值；
  iteration 6 错误语法的失败不算语义证据。超时回归 edited 分支现使用 `user edited`，
  逐次校验不同于 preset 的内容被保留。最终验证结果以 work-summary 为准。
- **本轮复验与追加修正（iteration 7）**：构建零告警、ctest 78/79（仅新增
  QML 非法整数回归失败），plantuml 与 diff-check 通过，两棵 C# 树无差异。
  失败根因还有 QML `RegularExpressionValidator`：非法/空白文本使 TextField
  不发 accepted，根本未到达后端解析/清框。已删除该 validator，保留输入法数字提示，
  所有文本交后端判定；对应 C# MainWindow :739-776 接受任意文本后交
  EmueraConsole :952-953 解析。此为 iteration 7 历史状态；评审在 iteration 8 开始前已复验 79/79 通过。正文回显仍待下面的 iteration 8 修正。
- **旧断言反转的依据**：QML 原 `test_submitKeepsValueInInputBarNotInBody` 的
  field.text=="123"、`test_oneInputSubmitsOnFirstCharacter` 的 field.text=="7"、
  `test_textboxEditingAndNextWait` 的 textboxText()=="xyz" 都锁定“提交后留框”，
  与上述 MainWindow :739-776（原版 :412-443）相反；现改为空串，并将首个用例改名为
  `test_submitClearsInputBarBeforeResume`。不删除测试，不更改 CMake 注册。
  QML cleanup 显式清理文本，避免测试间依赖错误的“等待自动清框”。
- C4 单次登记、SETTEXTBOX 立即赋值、计时器归属、OneInput 基线均已对照；
  本轮修正提交尝试边界和超时保留。提交须以本轮全量验证通过为前提；
  C1/C3/C5 仍阻塞，不能按整体完成验收。


### C4：成功输入正文回显（iteration 8）

- **C# 权威**：私家 `emuera.em/Emuera/UI/Game/EmueraConsole.cs:1087-1089`
  `Print(str); inputed = true; PrintFlush(false);`，并且 :912-919 的
  `doInputToEmueraProgram(input)` 在 `process.DoScript()` 之前执行。
  原版 `Emuera/GameView/EmueraConsole.cs:733-735` 同样打印并定型，两树一致。
  `MainWindow.cs:739-776` 清空输入栏是另一步，不能用清框替代正文回显。
- **修正**：ConsoleBackend 捕获成功提交文本，在唯一提交收尾入口先回显、再结束等待，
  EraEngine 随后 resume。整数键盘输入保留实际拼写（`+0042`），直接宿主/整数按钮使用
  十进制文本；OneInput 按私家 :1268-1269 `inputs = inputs.Remove(1)` 截断后回显。
  私家 :947-950 `str = inputValue.ToString()`、:1010-1011 `str = inputReq.DefStrValue`
  对应空提交缺省值的回显。非法整数仍只清框，不回显、不恢复。
- **超时**：私家 :874-885 `RunEmueraProgram("")` 同样进入缺省值回显，但不走
  `MainWindow.updateInputs`。machine 在有效限时回调中发 timedInputCommitted，
  engine 在恢复前回显缺省值并结束旧等待，明确不清框；INPUTMOUSEKEY/TWAIT 不发该信号。
  继续保留 script/user 文本跨超时、同步下一等待 SETTEXTBOX 不被清除的回归。
- **反转错误断言**：QML `test_submitClearsInputBarBeforeResume` 的
  `lineText(1)==""`、backend 提交收尾块的 `lineText(1).isEmpty()` /
  `displayLineText(1).isEmpty()` 锁定“提交值只在输入栏、正文空行”，
  与私家 :1087-1089 / 原版 :733-735 原文相反。改为正文含实际提交文本，输入栏为空。
  上文 iteration 7 已反转的“提交后留框”断言保留；未增删 CMake 测试注册。
- **有效先红**：生产 EraEngine 装载/运行 `submittedTextEchoesBeforeResume`，
  编译成功后 8 条回显断言失败，输出包括
  `INPUT expected echo [+0042] actual []`、`INPUT 17 expected echo [17] actual []`、
  `ONEINPUTS expected echo [x] actual []`、`INPUTS expected echo [direct] actual []`。
  日志 `.goose/ralph/iteration8-c4-semantic-red.log`，不是编译失败。
  覆盖整数/字符串、缺省值、单字符、直接宿主，且断言回显在恢复后 PRINTL 之前。
  超时生产回归补查默认值正文；QML 非法整数用例补查不回显。
- 本轮最终构建/ctest/plantuml 结果及提交对照见 work-summary；C1/C3/C5 仍待完成。


### C5 核对：文件贡献撤销与空文件替换（iteration 9）

权威先取私家树。`emuera.em/Emuera/Runtime/Script/Process.cs:254-261`
的 `ReloadPartialErb(paths)` 在同一个 Process 中把既有 `labelDic` 交给
`LoadErbList`；后者 `Loader/ErbLoader.cs:154-165` 仅遍历传入路径。
`loadErb` 的 `:343` 在读文件前调用 `IfFileLoadClearLabelWithPath(filename)`。
`Data/LabelDictionary.cs:147-170` 按 `Position.Value.Filename` 删除 `labelAtDic`
中的旧 FunctionLabelLine，并删除同文件 invalidList 条目；`:177-183` 仅对已装载文件触发。
原版 `Emuera/GameProc/Process.cs:207-213`、`ErbLoader.cs:296-302`
的 `labelDic.AddFilename(filename)` 与 `LabelDictionary.cs:144-190`
也按文件删除，两树此粒度一致。

| 贡献 | C# 事实 | 端口核对及动作 |
| --- | --- | --- |
| @标签/函数 | 旧 FunctionLabelLine 从 labelAtDic 按文件删除；其他文件条目保留 | `EraParseTable::loadScript` 按 `ref.script == scriptName` 清 labelIndex，`dropScriptFunctionContribution(scriptName)` 撤旧贡献，重算旧/新函数名的获胜者；非空路径已核无需改 |
| 形参/返回类型 | 新标签重新 `parseLabel`；私家 `ErbLoader.cs:512-522` `if (label.Arg != null) continue; ... parseLabel(label)`，`:595-598` 归约参数；`Statements/LogicalLine.cs:267` `VariableTerm[] Arg` 属标签实例 | 撤旧 @行对应的 `m_paramNamesBySegment`，从新行生成签名及 #FUNCTION/#FUNCTIONS 类型；其他文件签名与段形参不变，已核无需改 |
| $跳转标签 | C# labelDollarList 以 ParentLabelLine 为键（`LabelDictionary.cs:204-210`）；RemoveLabelWithPath 没有遍历清理这张字典，不能声称 C# 所有索引均彻底撤销 | 端口统一 labelIndex 按文件同时撤 @/$，旧段及其 AST 替换；按 I3 保留这项更完整清理，生产用例覆盖删除 $OLD_GOTO |
| 变量/常数/CHARADATA | 私家 `Data/IdentifierDictionary.cs:431-438` `varTokenDic.Add(var.Name, var); nameDic.Add(var.Name, DefinedNameType.UserGlobalVariable)`，无按文件撤销；原版 `Emuera/GameData/IdentifierDictionary.cs:424-431` 两树一致 | 端口 prepareScriptDeclarations 在建 AST 前按成功注册来源撤销；C# 此处不具备该能力，判据为 I3：当前声明/AST/ScriptData 等价最终源码一次性装载；保留上一轮 #3/#4，不模仿 Dictionary.Add 残留 |
| 空文件 | 清标签发生在打开/读取之前，读到零行不撤销这个动作 | 修复 `loadFile` 以 readOk 区分读失败与合法零字节；`mergeParsedFile` 不再跳过零行；`loadScript` 接受非空文件身份的零行版本，沿既有统一撤销路径安装空 ScriptData |

新增 `test_load_contracts` 的 `C5:` 磁盘生产入口段：真实临时 A/B.ERB 经
`ErbLoader::loadFile` → `buildScriptAst` → `loadScript`，定稿后 beginIncrementalLoad
仅重载 A。覆盖删除 @/$、改形参/返回类型、未重载 B 的完整签名及形参/标签保持，
随后把 A 截成零字节，验证 A 的旧形参消失、标签和函数回落至 B 的同名贡献、清单同源。
未删改旧语义断言，未增删 CMake 测试注册。失败输出通过 stderr 输出，避免 Qt debug 关闭时隐藏断言。

先红：构建成功，未修实现运行 `test_load_contracts` 得到 `***Failed 6.82 sec`、
`0% tests passed, 1 tests failed out of 1`（iteration9-c5-semantic-red.log）。
该次 Qt debug 被屏蔽，日志未含断言文本，不虚构逐条失败数；现已补 stderr 出口。
修复后全量验证结果记于 work-summary。C1/C3 仍阻塞，整体不申请 SHIP。


### C3：实例 owner、名单重置和 MAP 序列化（iteration 10–11，部分完成）

权威均为私家树 `emuera.em/Emuera/`；原版没有同等 EM 三族扩展，不能将私家名单行为
标为“两树一致”。iteration 10 的名单清理与重复键回归已由评审全量验证通过；
iteration 11 的失败清理回归和最终门槛记于 work-summary。Dictionary 删除槽顺序未关闭，不据此关闭 C3。

| 入口/事实 | C# 出处及关键语句 | 端口动作 |
| --- | --- | --- |
| owner | `Runtime/Script/Statements/Variable/VariableData.cs:19-21`，实例 `DataXmlDocument` / `DataStringMaps` / `DataDataTables` | 已核无需改：VariableStorage 实例 owner 与其对应；既有双游戏生产回归保留 |
| RESETDATA / 新开游戏 | `VariableEvaluator.cs:1150-1164`，`varData.RemoveEMSaveData()`，没有 Global/Static 清理 | resetForNewGame 仅清 Save；其内部复用的槽清理分出 resetGlobalVariables，避免误触 RESETGLOBAL 的对象清理 |
| RESETGLOBAL | `VariableEvaluator.cs:1168-1177`，`RemoveEMGlobalData(); RemoveEMStaticData();` | resetGlobals 清 Global+Static，再处理变量槽 |
| LOADDATA / LOADGAME | `Runtime/Script/Process.ScriptProc.cs:819-823` 先 `CheckData` 再 `LoadFrom`；系统菜单 `Process.SystemProc.cs:1078-1099,1116-1129` 先筛可用档；`VariableEvaluator.cs:2439-2458` 在读取 payload 前 `VariableData.RemoveEMSaveData()` | 保留 header 外层检查，错误类型/游戏/版本/缺文件不清 Save；header 通过后、扩展 payload 校验前清 Save，即使 XML/DT 失败亦清；成功 applyBinarySave 重置后再恢复扩展 |
| LOADGLOBAL | `VariableEvaluator.cs:2284-2311`，`if (!File.Exists(filepath)) return false` 之后 `varData.RemoveEMGlobalData()`，再读类型、UniqueCode 和版本 | 新增独立于 decode 成功的缓存存在标记：现存但错误类型/游戏/版本/损坏文件均清 Global；缺文件保留，Static 保留；不再把预验证失败不修改作为对象优先契约 |
| 三族区别 | `VariableData.cs:1089-1162`，`DataStringMaps[key].Clear()`、`DataXmlDocument.Remove(key)`、`DataDataTables[key].Clear()` | family-local clear：MAP 保留空对象，XML 删除，DT 只清 rows 保留 columns/options，不创建原先不存在对象 |
| 三张名单 | `Runtime/Script/Data/ConstantData.cs:1317-1371`，`SaveMaps.Add`、`GlobalSaveMaps.Add`、`StaticMaps.Add`（XML/DT 同理） | 补 STATIC_* 解析，与已有名单相同的精确 key 身份和去重顺序；Static 不参与存档采集 |
| clearForReload | `VariableData.cs:19-21` 新实例初值 `= []`；这是 owner 完整重建边界，非 ResetData | 已核无需改：全清本 owner 的三个容器（含未列名对象），配置亦重建；不影响其他 owner。部分脚本重载不使用这个边界 |
| MAP 二进制顺序 | `Runtime/Utils/EraBinaryDataWriter.cs:157-166`，`writer.Write(map.Count); foreach (var pair in map)` | 无需改采集格式：count 后成对 key/value，保持当前 Dictionary 枚举顺序；既有独立 wire 顺序及跨进程回归继续保留。删除再插入的枚举实现差异尚未关闭 |
| MAP 重复键 | `Runtime/Utils/EraBinaryDataReader.cs:233-241`，`dict.Add(reader.ReadString(), reader.ReadString())` | 二进制 decode 与运行 adapter validate 均拒绝重复 key，不能 last-wins；正常 MAP_SET 更新现存 key 仍保留位置 |

反转旧断言：`test_extension_roundtrip::extensionObjectsBelongToGameInstance` 的
“empty restore preserves same-instance overlay”原来通过真正的 `loadSaveSnapshot(1)`
要求 SAVE 项保留数据，与 `VariableEvaluator.cs:2448 RemoveEMSaveData()` 和
`VariableData.cs:1095/1102/1109 Clear/Remove/Clear` 相反。现改为 MAP/DT 空内容、XML 不存在，
随后重新载入非空档继续核对 owner 隔离。原始 adapter `restore(owner,{})` 的 overlay
契约继续保留，新增测试专门区分这两个入口。

新增 `extensionResetLists` 通过真实游戏目录、ERB 装载后的 executeLogicalLine，以及
普通 loadSaveSnapshot，检查各名单的三族内容和未列名对象；DT 清理检查列仍存在。
首次构建有测试 API/append 编译错误，不算红测；修正测试后成功编译，实际语义红测
`iteration10-c3-semantic-red.log` 输出 RESETDATA/RESETGLOBAL/LOADDATA/LOADGLOBAL 和重复 MAP
拒绝的具体失败。受 iteration R2 次数约束，本轮不再验证；实现、文档与 UML 留工作区，
下轮必须先构建、全量 ctest、plantuml，全部通过后才能按 R9 提交。


iteration 11 失败清理补证：`extensionResetLists` 新增 LOADGLOBAL 错误类型、游戏、版本、
损坏、缺文件的生产入口覆盖；普通 LOADDATA 检查错误类型/损坏/缺失保持 SAVE，
header 合法但 XML payload 无效时清 SAVE。首次实际语义红测成功编译后报 9 个失败：
LOADGLOBAL wrong type / wrong game / corrupt 的 GM/GX/GD 各一项，记录于
`.goose/ralph/iteration11-c3-semantic-red.log`。新增 version 与普通 payload 案例为补充回归，
不追称为首轮红测。旧 `test_load_snapshots` 的变量与 LASTLOAD 元数据失败时保留断言
仍适用；对象名单清理与这两个状态不同，不据此保留应被清掉的对象。

缓存存在标记随 `reloadSaveSnapshots` / 成功 SAVEGLOBAL 更新，保留端口既有缓存刷新边界。
net10 目标可核于 `emuera.em/Emuera/Emuera.csproj:5`；Dictionary 删除后重插的实现证据
本轮通过 GitHub/CDN 获取均因连接重置/握手超时失败，环境没有 dotnet CLI。
该问题保持未关闭，未猜测或修改 OrderedMap 以宣称等价；C3 不提交为完成项。


### C3 追加：普通档 header 与 payload 分离（iteration 12，仍部分完成）

| 编号 | C# 出处 | C# 行为 | 端口原行为 | 本轮动作（改/已核无需改） |
| --- | --- | --- | --- | --- |
| C3 | 私家 `Runtime/Script/Statements/Variable/VariableEvaluator.cs:1873-1940`，`result.DataMes = bReader.ReadString(); ... return result;`；`Runtime/Script/Process.ScriptProc.cs:819-823`，`CheckData` 后 `LoadFrom`；前述 VariableEvaluator.cs:2448 `VariableData.RemoveEMSaveData()` | 普通档仅检查 header 后进入 LoadFrom；先清 SAVE 名单，再读 payload；重复 MAP key / 截断载荷不豁免清理 | reloadSaveSnapshots 仅缓存完整 decode 成功的文件，把合法 header + 损坏 payload 当缺档；adapter XML 失败回归未覆盖 decoder 失败 | 改：decodeNormalHeader 共用二进制 header 解析并支持原生文本前 3 行；缓存保留 header 元数据，以独立标记记录 decode 失败；loadSaveSnapshot 清 SAVE 后才拒绝标记；成功覆盖/删除/刷新/关闭同步标记 |

`extensionResetLists` 经真实游戏装载与公开 loadSaveSnapshot 新增合法 header + 重复 MAP
key、截断扩展、截断变量、截断原生文本载荷四例。各例检查 CHKDATA 等价公开查询接受
header、载入失败、仅 SAVE 名单清理（MAP/DT 清内容、XML 删除），Global/Static/未列名
对象保留。已有非法 header/错误类型/缺文件不清理回归保留；decoder 重复 key 拒绝保留。
成功编译后的实际语义红测为 16 条失败，每例 header accepted 和 SM/SX/SD 各一条，
见 `.goose/ralph/iteration12-c3-semantic-red.log`。本次没有删除/反转旧断言，也无新增 CMake
测试注册。最终验证结果见 work-summary。C1 与 C3 Dictionary 删除槽顺序仍未关闭，
不提交未完成的 C3，不申请 SHIP；不能将本条追加视为 C3 全项完成。


### C3 追加：目标 .NET 10 Dictionary 槽顺序（iteration 13）

公开固定 tag 源码：[dotnet/runtime v10.0.0 Dictionary.cs](https://github.com/dotnet/runtime/blob/v10.0.0/src/libraries/System.Private.CoreLib/src/System/Collections/Generic/Dictionary.cs)，
Git blob `c103bd8fe4304c5224ab9d7f48611d3250150fba`，通过 GitHub contents API 取得。
私家 `Emuera.csproj:5` 目标 `net10.0-windows`。原版无 MAP 扩展，不标“两树一致”。

| 编号 | C# 出处 | C# 行为 | 端口原行为 | 本轮动作（改/已核无需改） |
| --- | --- | --- | --- | --- |
| C3 | 私家 `Creator.Method.cs:1839-1842` `sMap.Remove(key)` / `sMap[key] = ...`；运行时 `Dictionary.cs:600-605` `index = _freeList`、`:1344-1346` `_freeList = i` | 新键优先复用最近删除的槽，更新现存键不移动（`:573-576`） | 删除 key 列表元素，新键一律追加到末尾 | 改：保留 slot 索引，freeSlots 为 LIFO；已存在 key 只更新 value；Clear 清空所有槽历史（runtime `:280-294`） |
| C3 | 私家 `Creator.Method.cs:1897,1910,1923` `foreach`；`EraBinaryDataWriter.cs:157-166` `foreach (var pair in map)`；runtime `Dictionary.cs:1795-1803,2035-2043` `entry = ...[_index++]` / `entry.next >= -1` | 键枚举、XML、存档都按 live entry 索引顺序，跳过空槽 | 共用插入列表，故删除再插入后同样偏离 | 改：共用 keys() 槽枚举，保存/恢复保持 wire 顺序；无需存储内部空槽，C# reader `:233-241` 同样重新 Add |

新增既有 `test_extension_roundtrip` 内 `mapDictionarySlotOrder`：真实游戏装载、编译 ERB
赋值、MAP_GETKEYS/MAP_TOXML、SAVEDATA 磁盘 decode 及第二 owner 公开载入，覆盖删除后
插入不同 key、重插同 key、多个删除槽 LIFO、重复/不存在删除、更新、空槽跳过、空字符串
key 和 Clear。未改变 CMake 注册，也未删除旧断言。首次测试已成功编译，但 fixture 未创建
sav 目录且 query 错用无扩展回调的独立 evaluator，基础插入也失败，**不能作为有效语义红测**。
已修正 fixture；本轮 R2 仅余一次全量验证机会，先红后绿仍需后续 iteration 补证，不据此
提交或关闭 C3。前轮 reset/load/duplicate-key 的有效红测继续保留。

iteration 13 最后验证：构建因 Qt `slots` 宏与成员名冲突失败，ctest 未执行；已把成员名改为 entryKeys，但 R2 两次验证机会已耗尽，改名后未编译。plantuml/diff-check 本次均 exit=0。不得提交；下轮必须先验证，并补有效 slot 语义红绿。


### C3 评审反馈关闭证据（iteration 14）

前述 iteration 10–13 是历史进展，以下取代其中“删除槽顺序未关闭”的状态。
`mapDictionarySlotOrder` 夹具现在通过 `emuera.config` 的 `SystemSaveInBinary:YES`
启用生产二进制存档；保留完整 SAVEDATA 磁盘 decode、第二个 EraEngine 公开读回断言。
用原追加顺序 OrderedMap（仅适配 keys() 接口）成功编译后，新增用例实际失败：
`remove then different key live: MAP_GETKEYS`、`multiple free slots LIFO: serialized Dictionary order`
等 24 项；初始插入与 Clear 通过，无写档配置错误、无公开载入失败。
日志 `.goose/ralph/iteration14-c3-semantic-red.log` 是有效语义红测，先前编译/夹具失败均不计。
随后恢复槽复用实现；本轮最终构建、全量 ctest、plantuml、C# 只读核对结果统一记于
`.goose/ralph/work-summary.txt`。C3 提交包括三名单重置、坏 payload 清理及 MAP 顺序，
没有新增/删除 CMake 测试注册；反转的 overlay 断言及 C# 否证出处见前表。
C1 全类别声明冲突仍未实现，整体不能 SHIP。

### C1：生产入口语义红测与全量名字取证（iteration 15，未完成）

修改前类别表仍见上文「C1：修改前类别对照」。新增
`test_load_contracts::declarationNameCollisions`，分别走 `buildScriptAst/loadScript`
与 `beginDeclarationPreRegistration/preRegisterDeclaration`，覆盖全局/私有、普通/SAVEDATA、
Reserved、SystemInstrument、SystemMethod、SystemVariable 及用户广域同名。
断言要求声明行 `isError`、Error 诊断同时包含名字和类别、拒绝登记且无关脚本仍可装载。
原有 SAVEDATA 专用回归保留。未新增测试注册，继续使用现有 test_load_contracts。

本轮新增测试首轮遇重载歧义，已通过显式 `QStringList` 修正；该编译失败不是语义证据。
修正后成功编译，生产测试 exit=8：
`[FAIL] C1: declaration isError for DAY`、
`[FAIL] C1: declaration error names variable and category: DAY`、
`[FAIL] C1: invalid declaration not registered: DAY`；RESULT 等同样失败。
日志 `.goose/ralph/iteration15-fixed-red-build.log` 与
`.goose/ralph/iteration15-c1-semantic-red.log`。产品实现未修改，未取得绿测，不提交。

逐名取证以私家 `Statements/Variable/VariableData.cs:149–351` 实际
`varTokenDic.Add` / `localvarTokenDic.Add` 为准，完整对照（每名附行）保存在
`.goose/ralph/iteration15-c1-system-names.md`。
端口 constexpr 类型表缺 DAYNAME、TIMENAME、MONEYNAME、GAMEBASE_URL、GAMEBASE_VERSIONNAME；
额外有 NOTUSE_38（私家没有注册，不可仅因 VariableCode 存在就拒绝用户声明）。
`systemStorageNames()` 只含部分具有独立存储槽的名字，不是完整内建名字表。

补充 UserRefMethod 可达性取证：私家
`Loader/ErhLoader.cs:384–390` 的 `analyzeSharpFunction` 直接
`throw new NotImplCodeEE()`，`idDic.AddRefMethod(UserDefinedRefMethod.Create(data))`
被注释。`Data/IdentifierDictionary.cs:454–457` 仍定义 AddRefMethod 的名字登记，
:417–420 仍定义声明碰撞为 level 2。后续实现应保留该分类身份接口并说明当前声明入口
不可达，不应误把普通 ERB `#FUNCTION` 的标签归为 UserRefMethod。

下轮：实现全类别检查，删除 SAVEDATA 专用枚举，接通真实宏名字；修改与 C# 相反的
夹具并逐项注明出处；红证据已存在，修复后跑零告警构建、全量 ctest 和 plantuml，
全绿才提交。本项未完成，整体仍不得 SHIP。


### iteration 16 汇总表配套记录（历史）

C1–C6 → commit → 测试 → C# 出处：C1 已完成并独立提交 `1b635c0`（全量 79/79 绿后提交）；C2 后续独立提交；`test_load_contracts` 的 `declarationNameCollisions`/`macroNameCollision` 覆盖两条生产登记入口、声明行 `isError`、诊断、拒绝登记和无关脚本；C2 `test_array_shape`/`test_statements`，C3 `test_extension_roundtrip`，C4 `test_input`，C5 `test_load_contracts`，C6 输入回归沿前轮提交。出处分别见本表 C1–C6。

### iteration 16 状态更正（未完成，禁止 SHIP）

本轮新加的汇总表是待验证实现清单，不替代之前各轮已取得的证据。C1 产品已新增全类别名字检查与宏身份传播，删除 SAVEDATA 专用枚举；诊断和拒绝登记的回归已通过到相应断言，但声明行 `isError` 尚未接线，仍失败，不能称修复完成。实际测试还暴露许多旧夹具声明内建单字母和广域/私有遮蔽，需要成组修改源码及查询引用。机械替换尝试已撤回；不得以表中“改”字推定全量绿。C4 等 C2–C6 的精确出处继续以前文已核证据为准，新表的缩写路径/概述不可替代原始行号核验。

构建曾成功零告警；后续一次 unused-function 编译错误已修正并再构建成功；完整 ctest 前台 60 秒中断，无完整结果；定向 control_flow/save_variable_map/load_contracts 共 4 项全红。本轮不提交，不创建 work-complete。下一轮先修声明诊断到 isError 的映射，再迁移非法夹具，完整绿后才按 R9 提交。

### iteration 17：声明拒绝事实接线与非法夹具迁移（待本轮全量验证）

C1 `kDeclError` 名字冲突改用 `RejectLine`，按原文件和物理行把同一个诊断应用于
`buildScriptAst` 结果及 `loadScript` 安装结果，覆盖预登记和串行/并行宏路径；
`test_load_contracts` 同时检查收尾后 `isError`。依据私家
`IdentifierDictionary.cs:295-323,393-421` 的 `warnLevel = 2` 与
`UserDefinedVariable.cs:178-188` 的 `throw new CodeEE(errMes, sc)`。

原 `test_save_variable_map::savedataBuiltinCollisionRoundTrip` 的「私有 DAY 可接受」、
「非 SAVEDATA DAY 可接受」断言与上述 :403-407 相反，替换为生产声明入口的四组合
拒绝及系统 DAY 存读档。`test_variable_table` 全局重名只警告断言按 :313-316 反转。
其余正向夹具把内建单字母声明及所有引用改为 FIX_ 名；全局/私有测试使用不同合法名，
保留专门的 `globalConstShadowedByPrivate` 致命声明回归。

C2 `test_statements` 未声明 REF 目标原本直接执行 VARSIZE、期待 RESULT 不变；
现在捕获并断言「不是变量名」错误，同时验证 RESULT 未被写入。
否证出处：私家 `Creator.Method.cs:2365-2382` 的 null token `throw new CodeEE`。

尚未完成全量验证，无提交，不允许 SHIP。

iteration 17 最终验证：两次构建成功且日志无告警，完整 ctest 从 73/79 到 77/79；
仍失败 `test_static_targets`（计数器越界诊断缺失）与 `test_statements`
（未声明 REF 目标 VARSIZE 错误断言），不提交、不 SHIP。PlantUML 与 diff --check
通过，两棵 C# 树无 diff。详见 `.goose/ralph/iteration17-retry-ctest.log` 和 work-summary。


### iteration 18：评审 C1/C2 修正

- C1 恢复 `test_static_targets` 第 12/14 节内建 `A`，保持固定下标 1500 的唯一越界警告及第 9 行定位；第 8 节声明 `FIX_Y` 后赋值也使用 `FIX_Y`。
- 恢复五份测试 GPL 原文 `FITNESS FOR A PARTICULAR PURPOSE`，恢复独立内建 A/B 控制流和解析夹具；例程中 `UNICODE(65)` / `ENCODETOUNI("A")` 的文字常量、`RETURNF "N"`、C# 文档文字和 BOM 保持原事实。迁移只为合法声明名及引用，不改变这些期望。
- C2 指令之前直接读空 shape 后返回 true；现在先用共享 `isDeclaredVariable` 检查解析后的 REF 目标，再查询 arrayLengths。错误通过生产 `errorOccurred` + false 传播，包含目标名字，不写 RESULT；未求值下标。共享身份仍允许 CHARADATA、私有/全局、系统变量，cells/geometry/config 不构成身份。
- 原 `test_statements`「未知 REF 目标无错误但 RESULT 不变」断言与私家 `Runtime/Script/Statements/Function/Creator.Method.cs:2372-2375` 的 `if (var == null) ... throw new CodeEE(string.Format(trerror.NotVariableName.Text, ...))` 相反；保留 RESULT 断言，新增错误信号/false/名字断言及合法 CHARADATA、arrayLengths 的 REF 目标回归。
- 真实语义红测来自 iteration17-retry-ctest.log：`[FAIL] VARSIZE REF -> unknown target reports not a variable name`；评审复现相同生产缺口；不是编译错误。修复后的本轮全量验证结果见 work-summary。

本轮首次验证发现通用拒绝传播重复数学错误、普通私有名身份误走存储别名。修正为仅 REF 解析目标，普通名字仍按声明作用域解析；runner 仅对 VARSIZE 拒绝返回 Error。重试结果见 work-summary。

iteration 18 最终验收：cmake --build build-debug -j12 零告警；ctest --test-dir build-debug --output-on-failure -j12 全量 79/79 通过；plantuml -checkonly docs/uml/*.puml、git diff --check 通过；相对 b96b30a 两棵 C# 树无修改。C1–C6 均已收束，提交/测试/出处完整映射见 work-summary。

C1 最终提交 `1b635c0`；C2 本次独立提交包含 statement/runner 及 REF 身份回归。C3 `cbab321`、C4 `9858860`、C5 `191da09`、C6 `c14f3c1` 沿用已核出处与生产回归。历史各轮“未完成”仅记录当时状态，本轮最终验收替代该状态。


### iteration 19：评审 C1 全量名字身份修正

| C# 类别 | 端口原判据 | 本轮动作及精确出处 |
| --- | --- | --- |
| SystemInstrument | `findInstructionSpec` 仅覆盖部分参数规范，遗漏 PRINTVL/PRINTFORML/TRYCCALL，且误收赋值专用 SET | 独立精确身份集合，取私家 `Runtime/Script/Statements/FunctionIdentifier.cs:82-449` 的 303 个实际 `addFunction/addPrintFunction/addPrintDataFunction(FunctionCode.NAME)` 注册；:89 `addPrintFunction(FunctionCode.PRINTVL)`、:97 `addPrintFunction(FunctionCode.PRINTFORML)`、:348 `addFunction(FunctionCode.TRYCCALL, ...)`。:83 `setFunc = new FunctionIdentifier("SET", ...)` 未加入 funcDic，故允许声明 SET。不采用前缀匹配。VARI/VARS 对应端口已启用的 scoped instruction 功能（C# :437-440 条件注册）。 |
| SystemMethod | `findFunctionSpec` 的解析/返回类型规范不等同 C# 名字身份 | 精确取私家 `Runtime/Script/Statements/Function/Creator.cs:13-352` 的 266 个 `methodList["NAME"]` 注册（含 :351 `HOTKEY_STATE_INIT`）；`FunctionIdentifier.cs:451-460` 还将 method 名加入 instructionDic，检查时方法优先即可覆盖并集。 |
| 其余五类 | 已按声明期 Error 处理 | 已核无需改，继续沿 `IdentifierDictionary.cs:134-184,295-323,393-420` 的类别优先级，所有冲突 `warnLevel = 2`；`UserDefinedVariable.cs:178-188` 的 `throw new CodeEE(errMes, sc)`。 |

权威是私家树；原版无私家扩展，未声称两树名字集合一致。两棵 C# 树只读。
回归扩充 `test_load_contracts::declarationNameCollisions(false/true)`，缺失指令及末尾方法名
均覆盖全局/私有、预登记/普通装载，检查声明行 isError、含名字和类别的 Error 诊断、
拒绝登记、无关脚本仍可装载。`macroNameCollision` 补精确负对照
PRINTFORML_USER/TRYCCALL_USER/SET，防止无限前缀匹配及部分规范表误判。
无旧断言删除或反转；新增 SET 合法断言直接依据 FunctionIdentifier.cs:83。
真实语义红测（编译成功）记录于 `.goose/ralph/iteration19-red-test.log`：
`[FAIL] C1: declaration isError for PRINTFORML`、
`[FAIL] C1: declaration error names variable and category: PRINTVL`、
`[FAIL] C1: invalid declaration not registered: TRYCCALL`。
最终构建/全量测试/PlantUML 结果见本轮 work-summary；未通过不会提交。


### iteration 19：评审 C1/C5 新版声明诊断生命周期修正

| 编号 | C# 出处 | C# 行为 | 端口原行为 | 本轮动作（改/已核无需改） |
| --- | --- | --- | --- | --- |
| C1/C5 | 私家 `Runtime/Script/Loader/ErbLoader.cs:343` `labelDic.IfFileLoadClearLabelWithPath(filename)`；`Data/LabelDictionary.cs:177-184` `RemoveLabelWithPath(filename)`；`Script/Process.cs:254-261` `ReloadPartialErb`；`IdentifierDictionary.cs:431-438` `Dictionary.Add` | 同一 Process 的部分重载在读新版之前按文件撤销旧 label；变量声明/诊断无同等撤销 API | prepare 撤销声明却保留旧 Load 诊断，build 把旧错误贴到新版行；loadScript 安装时才删除该文件全部 Load 诊断，也误删刚产生的新错误 | 改：把旧版本 Load 切片撤销移入 once-per-version `prepareScriptDeclarations`，在任何预登记/新版声明登记/AST 构造之前完成；build/load 共用 prepared 标记，安装只消费标记、保留新版诊断。变量与诊断撤销是端口 I3 增量一致性能力，并非 C# 既有 API。其他文件切片保留。 |

`test_load_contracts::replacementDeclarationDiagnostics(false/true)` 经生产
preRegister/buildScriptAst/loadScript/markLoadComplete 路径，在同一表连续执行
invalid→valid、valid→invalid、invalid→different-invalid；逐版与干净加载比较
构建 AST、已安装行 isError/errMes、声明诊断消息列表，并检查 OTHER.ERH 的 RESULT
错误仍在。编译成功的语义红测输出：
`[FAIL] C5: built AST error belongs to incoming declaration: REVIEW_LEGAL`、
`[FAIL] C5: installed declaration error equals clean load: REVIEW_LEGAL`、
`[FAIL] C5: diagnostic slice equals clean load: DAY`、
`[FAIL] C5: diagnostic slice equals clean load: MONEY`。
红测辅助校验起初误把控制文件 RESULT 当合法，已改正测试预期；上述四个生命周期失败
及 C1 三个缺失指令失败均为实际产品语义失败。没有删除既有测试或改变旧断言。
受影响的 09/12 puml 明确撤销发生在登记前、安装时不得删除新版诊断。
C2/C3/C4/C6 延用上一轮已核结论与出处，本轮没有相关产品改动。


### C7：名字冲突误拒修复与续跑收口（2026-11-12，任务 iteration 1 续跑）

本轮沿用已完成的六文件实现与测试，没有重做先红实现，也没有反转/删除原断言。提交 `bf088a4` 的判据是 scoped statement 直接登记动态私有变量；仅 #DIM 族保留 C1 名字检查。依据私家 `LogicalLineParser.cs:474-486,516-525`、`LogicalLine.cs:286-297`；I/J 作用域依据 `IdentifierDictionary.cs:483-499`。D3 重复静默 first-wins 本来已满足，新增回归锁定首个类型/长度；函数外 Warning 保持原样。D2/P2 按上文 C7-b 明确保留，没有独立 D2 实现改动。

前一阶段的有效红证据：`cmake --build build-debug -j12 > .goose/ralph/c7-red-build.log 2>&1` 编译成功，`ctest --test-dir build-debug --output-on-failure > .goose/ralph/c7-red-ctest.log 2>&1` 为 77/79；`VARI I`/`VARI J`/`VARS I` 进入错误状态 5（预期 Halt 4），生产 `buildScriptAst` 的 I 未登记且声明行被拒。D3 first-wins 原已通过，并非新修复。语料红入口 `build-debug/src/eraengine/dump_warnings FL3.8 /tmp/c7-before.txt` 实际导出 62 条名字冲突。

该阶段同一构建/CTest 命令修复后变为零告警与 79/79（`c7-green-build.log`、`c7-green-ctest.log`）；本次最终复验仍使用 `cmake --build build-debug -j12`、`ctest --test-dir build-debug --output-on-failure`，分别输出 `c7-close-build.log`、`c7-close-ctest.log`。`EMUERA_WARNINGS_AS_ERRORS=ON`，全量 79/79。A2/A3 覆盖运行私有值、不泄漏、字符串、重复、真实 KOJO 崩溃片段及空诊断；A4 保留现有 #DIM/宏/增量声明/存档内建名回归，#DIM I 在预登记和串并行宏入口均恰好一个 Error 且 isError。

任务更正 A1 旧计数后，按完整诊断多重集与去位置后的消息多重集核对：`build-debug/src/eraengine/dump_warnings FL3.8 /tmp/c7-close-after.txt` 的名字冲突 **62→0**；仅减少 I/J 60、STR 保留字 1、SKILL_NUM 广域名 1，62 条来源均逐行确认是 VARI；新增 0、其他减少 0。其余唯一的 `QUEST_57_タイムリミット` 未定义诊断原样保留，其他声明诊断计数不变。旧 `c7-verification.txt` 和封存 blocker 记录的是已更正前的 60 口径，当前验收以 `c7-close-results.json` 为准。

`plantuml -checkonly docs/uml/*.puml` 等价展开全部 33 图通过（`c7-close-plantuml.log`）；图中没有 VARI/VARS 走名字检查的旧描述，无需修改图。`git diff --check` 通过，两棵 C# 树无修改。实现绿灯后独立提交，再用单独文档提交更新权威表、裁决和 C7-b；最终提交号与干净状态记录在 `.goose/ralph/work-summary.txt`。


### C8/C9：统一变量容器验收与交付（2026-11-12，iteration 7）

C8 实现/测试已由 `e04ec4a` 独立提交，本轮未重做。有效红入口为 `build-debug/src/eraengine/dump_warnings FL3.8 <out>`，`c8-baseline.log` 与 `c8-before.txt` 记录 1 条 QUEST_57_タイムリミット 未定义且行失效；同入口验收后为 0，真实 app 告警 1→0。宏递归、条件 FORM、带参/嵌套、普通串及字面段不展开、安全上限等生产回归在 test_erb_preprocessor/test_statements/test_load_contracts 中保留。

C9 独立源码/测试提交 `04b4bb2`。有效语义红证据 `c9-red-flow.log` 来自编译后的 test_control_flow：VARI B 外部槽 actual 5 expected 0，VARI DAY actual 198 expected 99。该日志中旧「#DIM A 私有遮蔽」期望本身与 `IdentifierDictionary.cs:367-420` / `UserDefinedVariable.cs:178-188` 相反，不能计为有效产品红证据；已改为 #DIM A 致命，并另设容器级私有 token 夹具。测试覆盖 SET、ARRAYSHIFT、ARRAYSORT、VARSET、++/--、字符串私有 A、VARSIZE 内外形状、EXISTVAR、GETVAR/SETVAR、REF 2D/3D、私有 CHARADATA、跨函数隔离。C7 I/J 和 #DIM I 致命回归及系统存档 DAY 单行断言保留。

两处旧夹具按 C# 纠正且新增负断言：tag_print_chain 的 #DIMS IV 向整型 #DIM REF 写回 77，与 `Process.CalledFunction.cs:192` / `Statements/Variable/VariableToken.cs:534` MatchType 相反，改为合法 #DIM IV，并独立通过 buildScriptAst/loadScript/markLoadComplete 锁定字符串实际参数拒绝、容器错误类型读 0/写忽略且字符串不变；audio_pipeline 把 F 当字符串，与 `VariableCode.cs:63` 整型 F / `:103` 字符串 STR 相反，改用 STR，并新增 F 拒绝字符串视图断言。合法 REF 写回、音频 AST/poisoned raw 和副作用一次求值覆盖均保留。

终局采用独立评审对当前源码的实测结果（`.goose/ralph/reviewer-c89-i6-*.log`）：

- `cmake --build build-debug -j12`：exit 0，ninja: no work to do，EMUERA_WARNINGS_AS_ERRORS=ON；build.log。
- `ctest --test-dir build-debug --output-on-failure`：exit 0，79/79，175.23 秒；ctest.log。同基线约 160 秒同量级。
- `build-debug/src/eraengine/dump_warnings FL3.8 /tmp/reviewer-c89-i6-warnings.txt`：exit 0，输出文件零诊断行；corpus.log。
- `timeout 45 ... build-debug/appemuera FL3.8`：offscreen 且强制 stderr/debug 日志，装载完成显示「告警 0 条，变量 18550 个」，parse error 匹配 0；app.log。交互 app 装载后 timeout 124 是预期停机，不是装载失败。
- 独立 `reviewer-c89-i5-probe.cpp` 重新动态链接当前 liberaengine.so 运行 exit 0；probe.log：私有 A 的 SET/ARRAYSHIFT/VARSIZE、DAY 非零外部哨兵隔离、#DIM A 致命均通过。
- 评审 git diff --check 通过；两棵 C# 树无修改。本轮不再重复构建/测试/语料验证；未改 .puml，不重跑 PlantUML。文档在实现之后独立提交，最终文档提交号和干净跟踪状态记于 work-summary.txt。

前一轮失败精确区分：首次 78/79 是 REF 负夹具未接声明表，已接 setSaveVariableTable；重试 tag_print_chain/audio_pipeline 均通过，但广泛 debug 环境使 QML teardown 日志 handler 递归崩溃，不能写作该问题已修复或 CPU 竞争所致。后续标准调用 79/79 是本轮交付依据，该调试调用的独立边界已在文首记录。
