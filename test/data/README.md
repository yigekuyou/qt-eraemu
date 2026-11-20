# EraBasic 语义文档集

本目录下的 `commands/`、`functions/`、`language/` 三个子目录，收录了 Emuera（`emuera.em/Emuera`）中
**每条命令、每个式中函数、每个语言层主题**的语义文档，每条一篇 md，含基于 C# 源码的伪代码。

命令与函数文档的 `## 结果输出` / `## 返回值` 可包含 `AUTO:BEGIN/END ret` 区域，由 `python3 test/gen_doc_sections.py` 依据 C# Creator/注册/指令实现和文档语义维护；`--check` 检查生成内容是否同步。源码找不到同名注册时明确标为未找到，不为伪名伪造实现。

文档 `erb` 示例是事实源：`gen_doc_examples.py` 把可独立运行的示例纳入 `doc_smoke.tsv` 并放入组35执行；带 `; ==> int:`/`str:` 的赋值示例生成断言，无标注示例只执行不校验。依赖游戏状态或上下文的片段进入 `doc_examples.exceptions.tsv`（doc + 块序号 + 原因），不执行；当前 775 个示例中 109 个执行、666 个登记豁免，因此**同名条目的语义仍以 `doc_smoke.tsv` 的手写断言为准**。`--check` 同步核对文档、清单、生成 ERB 并运行组35。详见 [`../../docs/uml/23-test-pipeline.puml`](../../docs/uml/23-test-pipeline.puml)。

## 文档构成

| 目录 | 文件数 | 内容 | 命名 |
|---|---|---|---|
| `commands/` | 257 | 引擎命令（语句）；另含 20 个与语句同名的式中函数（`SETTEXTBOX`、`GETTEXTBOX`、`GDRAWLINE`、`GDRAWTEXT`、`OUTPUTLOG`、`CLEARMEMORY`、`EXISTFUNCTION`、`FLOWINPUT`、`GETMEMORYUSAGE` 等） | `<命令名>.md`，如 `PRINT.md`、`ADDCHARA.md` |
| `functions/` | 251 | 式中函数（表达式内调用的函数）；249 个函数名 + `GROTATE` + 聚合示例 `文档冒烟示例.md` | `<函数名>.md`，如 `MAX.md`、`STRFIND.md` |
| `language/` | 17 | 语言层主题（跨命令的语法与机制） | 中文主题名，如 `变量.md`、`预处理与定义.md` |

合计 525 篇、约 4.5 万行、约 3.7 MB。命令列表覆盖 `BuiltInFunctionCode.cs` 枚举的**全部 304 个成员**
（PRINT / PRINTSINGLE 族的 69 个后缀变体由 `PRINT.md`、`PRINTSINGLE.md` 两个基名文档统一覆盖，
其余每个成员一篇）。

### 每篇命令/函数文档的结构

```markdown
# <名字>
- **类别**：命令 / EE 扩展命令 / 式中函数
- **签名**：<全部用法，一种一行>
- **文档来源**：<ecd / Era-Chinese-Documentation 中收录该条目的页面小节；未收录则注明>
## 语义          ← 作用、参数、返回值、副作用、限制、错误行为
## 用法          ← 每种签名一个小节 + 可运行 erb 示例
## 源码实现      ← 注册处与实现类的真实 文件:行号 + 伪代码
## 备注          ← 参考文档与 C# 参考树的差异、C# 侧未实现等
```

> **本目录只放 C# 原版语义/实现**；本移植（`src/eraengine`）的差异、未实现清单与设计取舍见 [`../change/`](../change/README.md)。

“原版”在这里指 C# 参考实现（含 EM/EE 分支），不表示全部行为均属于经典 Emuera。
`Runtime/`、`UI/` 默认相对 `emuera.em/Emuera/`；仓库根 `Emuera/` 是另一棵 C# 树。
`_extracted/` 保留来源材料；夹具 TSV/TXT 保持原路径，其调用方式与覆盖说明见 [工具说明](../change/tooling.md)。

### 语言层主题清单

| 文件 | 覆盖内容 |
|---|---|
| `变量.md` | 内置变量全集、角色变量、多维数组、局部变量、伪变量、CSV 变量、保存范围、自定义变量 |
| `表达式.md` | 值类型、FORM 语法、类型转换、表达式内可用的东西 |
| `运算符.md` | 运算符全集与真实优先级、短路求值、自定义表达式内函数 |
| `预处理与定义.md` | `#DEFINE`/`#DIM`/`#FUNCTION` 等预处理指令、ERH 头文件、宏、装载流程 |
| `语句与复合语句.md` | 语句分类、IF/SELECTCASE/循环/DATA 块等复合语法与嵌套规则 |
| `ERB结构与函数.md` | 文件结构、事件函数、BEGIN 流程、调用模型 |
| `内置流程.md` | 系统函数调用约定、标题/商店/调教各阶段内置处理顺序 |
| `CSV文件.md` | 角色 CSV 全部列、VariableSize.csv、`_Replace.csv` 全部条目 |
| `配置文件.md` | emuera.config 全部配置项与默认值 |
| `HTML显示.md` | HTML_PRINT 标签子集、属性、事件绑定 |
| `调试与错误.md` | 调试模式、调试命令、错误分类与消息索引 |
| `兼容性与版本.md` | 与 Eramaker/旧版的差异、版本特性时间线、术语表 |
| `CSharp排版机制.md` | 打印文字的测宽（GDI / GDI+ / WINAPI 三模式与量化公式）、折行判定、对齐、`PRINTC` 定宽；两棵 C# 树的排版差异与 Windows 侧依据 |
| `表达式解析边界.md` | 普通表达式、FORM、语句赋值三个解析入口的分界、错误阶段与边界输入；含参考实现缺陷 |
| `CSharp绘制机制.md` | C# 绘制对象与数据流（G 绘制、图片、精灵、缓冲）的语义，供移植对照 |
| `CSharp默认配置.md` | `Runtime/Config/ConfigData.cs` 的默认配置键、类型与默认值（移植语义基线） |
| `xml_dt_variables.md` | XML / DT 对象、键、文本元素、整数组与 ERB 变量的读写关系，`ref` 与隐式 `RESULT` 顺序 |

## 相关文档

- [`源码树对照.md`](源码树对照.md) —— 本仓库内四套 Emuera 实现/构建产物（文档依据树、eraTW 随附 exe、
  私家改造版 v11 基线、仓库根经典树）的身份、版本谱系与**命令集差异**。
  写 ERB 前建议先看它的第三、四节：文档树（EMv18/EEv56）与 eraTW 运行时（EMv17/EEv41）之间
  有 15 个命令不通用。
- [`扩展/空位.md`](扩展/空位.md) —— `test/data` 的**空位登记处**：eraTW 画蛇添足版（`Emuera_skiaV18.0`）
  实际依赖的蛇版私有命令（`SQL_*` 参数化、`HTML_PRINTC`、`MAP_*` 增强、`SETIMAGELAYER` 等）、
  插件 DLL 与非命令机制，以及它加入的 106 个魔改内容文件 / 110 个 DLC 文件。上面三处 525 篇覆盖不到的
  扩展都记在那里，未覆盖处即空位。
- [`扩展/变化的命令与表达式.md`](扩展/变化的命令与表达式.md) —— 同一批东西的**名字级差异**：
  从 `ERB/` 里机器提取、再人工筛出的 20 个蛇版新增 + 25 个基线外命令/式中函数，带实调用数与首见位置
  （计数只算非注释行；`MAP_*` 六条只在注释里出现，实调用为 0）；
  另有 6 处“名字不变但语义被改”的条目。复现脚本 `扩展/extract_delta.py`。
- [`扩展/test_cli筛查.md`](扩展/test_cli筛查.md) —— 上述名字逐个喂 `test_cli` 的结果：
  42 个解析期未识别、3 个被前缀启发式放行后在运行期忽略、没有一个真正实现；真跑一遍
  `/tmp/logs/eratw-sub-modding`（4396 文件、706 条告警）还要多出 7 个名字，且首屏就断在
  `TEXT_BGC_OFF`。第七至九节把该目录**使用的**扩展（10 族、按实测命中数）与**加入的**
  扩展（蛇版自改 42 个名字 + `<font>` 的 size/render/edging/hinting）逐条对到本移植状态，
  并给出未实现清单（32 个名字，带命中数与首见位置）。复现脚本 `扩展/screen_names.py`。
- [`../example_ext/`](../example_ext/README.md) —— 上面这些扩展的**可执行**那一半：
  EE/FORK 真实现逐条断言（6 个场景、109 条），蛇版命令清单由 `collect_commands.py`
  用 `test_cli` 收集进 `ext_commands.tsv`，未实现的名字由 ctest 条目 `example_ext`
  逐条打 `[XFAIL]`（实现了就变 `[XPASS]`，逼着摘掉）。
- [`language/CSharp排版机制.md`](language/CSharp排版机制.md) —— 一行文字能放多少字、在哪折行、
  `PRINTC` 的定宽字段到底多宽。写对齐表格（`%STR:70,25,RIGHT%`、`PRINTC` 多列并排）或核对
  `HTML_STRINGLEN` 返回值前先看它。

## 语义来源与权威性

每条文档的语义按以下优先级确定，冲突时在「备注」中双向记录：

1. **C# 源码**（权威实现）：`emuera.em/Emuera/`
   - 命令：注册在 `Runtime/Script/Statements/FunctionIdentifier.cs`，实现在
     `Runtime/Script/Statements/Instraction.Child.cs`（`*_Instruction` 类）或
     `Runtime/Script/Process.ScriptProc.cs`（switch 分发与流程控制）
   - 函数：注册在 `Runtime/Script/Statements/Function/Creator.cs`（`methodList`），实现在
     `Runtime/Script/Statements/Function/Creator.Method.cs`（`*Method` 类）
2. **ecd 文档**（`ecd/docs/`，内容较全，含每条命令的详解与签名）
3. **Era-Chinese-Documentation**（`Era-Chinese-Documentation/docs/`，较旧较小，用于交叉核对）

两套站点文档已提取为纯文本，放在 `_extracted/ecd/`、`_extracted/zh/`，便于检索比对。

## 覆盖率

| 类别 | 权威来源 | 文档数 | 覆盖 |
|---|---|---|---|
| `BuiltInFunctionCode.cs` 枚举成员 | 枚举 + `FunctionIdentifier.cs` 注册 | 304 | 100% |
| 式中函数 | `Creator.cs` methodList（`emuera_standard_funcs.txt` 并集 269 名） | 269 | 100%（249 篇在 `functions/`，20 个同名语句在 `commands/`） |
| 语言层主题 | 两套站点文档全部参考页 + C# 机制专题 | 17 | — |

权威命令表由 `test/export_command_tables.py` 导出（`emuera_standard_cmds.txt`、
`emuera_ee_cmds.txt`、`emuera_standard_funcs.txt`）。当前导出结果：

| 清单 | 条数 | 含义 |
|---|---|---|
| `emuera_standard_cmds.txt` | 263 | 原版（经典布局基线树）枚举 − 内部值；**含 PRINT 族全部后缀变体** |
| `emuera_standard_funcs.txt` | 269 | 各棵树的 `Creator.cs` methodList 并集 |
| `emuera_ee_cmds.txt` | 59 | (超集树 `emuera.em/Emuera` 枚举 − 原版枚举) ∪ EE 文档独有名字 |

导出脚本自带自检：两清单的并集必须覆盖全部树的枚举成员且彼此不相交，运行时打印
`[OK] 枚举成员 302 条全部收录，两清单无重复`。

### 导出脚本的两处历史缺陷（已修）

写入本套文档的核对过程发现 `test/export_command_tables.py` 有两个缺陷，**均已修正**：

1. **漏收 88 个枚举成员**——原因是它只读经典布局的 `Emuera/` 树，而重构版
   `emuera.em/Emuera` 是超集，多出 69 个 PRINT / PRINTSINGLE 族后缀变体与 19 个独立命令
   （`SET`、`CALLSHARP`、`SETBGIMAGE`、`CLEARBGIMAGE`、`REMOVEBGIMAGE`、`REF`、`REFBYNAME`、
   `TOOLTIP_SETFONT`、`TOOLTIP_SETFONTSIZE`、`TOOLTIP_CUSTOM`、`TOOLTIP_FORMAT`、`ONEBINPUT`、
   `ONEBINPUTS`、`BREAKBUTTON`、`DT_COLUMN_OPTIONS`、`VARI`、`VARS`、`HTML_PRINT_ISLAND`、
   `HTML_PRINT_ISLAND_CLEAR`）。现改为**读取全部 C# 树取并集**。
   本套文档为这 88 个名字补了 21 篇（两个 PRINT 基名文档 + 19 个独立命令）。
2. **PRINT 族过滤连基名一起跳过**——原先的过滤器把 `PRINT`、`PRINTSINGLE` 也排除了，
   导致基名不在清单里。现已取消该过滤，清单忠实反映枚举；是否逐个冒烟由
   `gen_coverage.py` 的 `PRINT_BASE` 规则决定。

相应地，`gen_coverage.py` 的 `PRINT_BASE` 补上了 `N` 后缀（超集树新增的 5 个 `*N` 变体）。
「某条目为何不自动执行」不再在 `gen_coverage.py` 里另抄一份，而是**直接读本目录
`doc_smoke.tsv` 的 mode/note**：`mode=call` 的条目 = 组35 已真实调用（无需理由），
`mode=skip` 的条目 = 仍跳过、note 即原因。要「消除」某条理由，就在复核清单/`_smoke_fix`
批处理里把它改成 `call` 并给出可执行 snippet。

### 已删除的伪名（连同说明文档）

下列名字在 C# 参考树（`emuera.em/Emuera`，含注释与字符串）全树 **0 次出现**，
不属于任何 Emuera 版本；早期清单/文档把它们当命令收录过。现已从 `emuera_ee_cmds.txt`、
`doc_smoke.tsv`、`doc_examples.exceptions.tsv`、`_smoke_fix/*.out.tsv`、
引擎的容忍桩（`ee_extension.cpp` 的 `kStubs`）和 `commands/` 里一并删除，
判定依据留在此表，不再单独立文档：

| 伪名 | 来源与真实指向 |
|---|---|
| `FSTRJOIN` | Shift-JIS 全角冒号被切成 `F` + `STRJOIN`；真实答案是式中函数 `STRJOIN` |
| `STRJOIN1` | 「`STRJOIN` の第1引数」被误粘连；真实功能同 `STRJOIN` |
| `FTOOLTIP_SETDURATION` | 同上一种切分；真实命令是 `TOOLTIP_SETDURATION` |
| `TINPUTAWAIT` | readme「TINPUTとAWAITの挙動変更」一句被粘连；真实命令是 `TINPUT` 与 `AWAIT` |
| `TOOLTIP_EXTENSION` | EM 文档站的**参考页名**（链接路径），不是命令；组内真实命令见 `TOOLTIP_CUSTOM.md` |
| `GETTEXTSIZE` | EE readme 对 `GETTEXTBOX` 的笔误；文本测量是式中函数 `GGETTEXTSIZE` |
| `LCSVISASSI` | 只在旧清单里，无权威签名与语义 |
| `OCLEARLINE` | 同上；清行是 `CLEARLINE` |

`emuera_std_*.txt` / `emuera_ee_cmds.txt` 由 `export_command_tables.py` 生成，
`EE_DOC_ONLY` 现只保留 C# 确有同名注册的条目；这些幻影名不再计入覆盖名单。

### doc_smoke.tsv 语义期望列

清单列为 `name/kind/mode/snippet/note/input/expected`；旧六列行按空 `expected` 兼容，仍表示仅调用。`kind=language` 从 `language/*.md` 引用语言文档。生成器为每个 language 条目写稳定标记、来源注释及期望对应的 `ASSERT_EQ`/`ASSERT_SEQ`；checker 核对语言条目集合、状态、skip 注释与断言；`coverage_report.txt` 由 `gen_coverage.py` 生成，列出 asserted/called/skip 三档与语言特性覆盖。

### 未实现 / 受限的条目

以下命令在文档/清单中存在，但本仓库（`emuera.em/Emuera`）中不可用或受配置限制，
各文档的伪代码一节均已注明实际状态：

| 条目 | 状态 |
|---|---|
| `COLUMN*` 系列（`COLUMNCREATE`/`COLUMNPRINT` 等 11 条） | **已从本目录移除**：C# 未注册，EE 发行版以 ERB 库（`test/example/ERB/COLUMN_LIB.ERB`）提供；本目录只收 C# 侧注册的条目 |
| `SAVEVAR`、`LOADVAR` | 已注册，但 `DoInstruction` 直接抛 `NotImplCodeEE` |
| `REF`、`REFBYNAME` | 双重失效：实现抛 `NotImplCodeEE`，且解析侧同样不可用（1.815 起移除） |
| `CHKVARDATA`、`CHKGLOBALDATA`、`FIND_VARDATA` | 注册行被注释，未注册 |
| `VARI`、`VARS` | 已实现，但仅在 `setting.json` 的 `UseScopedVariableInstruction` 开启时注册 |
| `OUTPUTLOG` | 命令形式在文档树中停用，改为式中函数 `OUTPUTLOG(文件名{, hideInfo})` |
| `BITMAP_CACHE_ENABLE` | 本移植有意不注册：Qt 行缓存（`console_backend` 的 `m_lineCache`）恒开且无开关，调用只得 `未定义的函数` 解析警告；差异仅限「关闭缓存」请求被忽略 |

### 暂存语义用例复核

以本地 `emuera.em/Emuera` 为参考。`doc_smoke.tsv` 的负向夹具在独立游戏中执行。`err:load:` 核对装载诊断，`err:runtime:` 核对执行诊断并验证脚本中断，`warn:` 只匹配装载警告。修复后的 `REF_CONST_TARGET_X` 和 `ENCODETOUNI_NEG_POSITION_X` 已转为普通断言。

| 范围 | 核对结果与回归 |
|---|---|
| HTML 与文本框 | `HTML_STRINGLEN` 省略第 2 参数时将首行的像素宽度换算为半角单位，再向上取整。`SETTEXTBOX` / `GETTEXTBOX` 支持独立语句，并分别写入 `RESULT:0` / `RESULTS:0`。组 6C、组 17 及负向夹具覆盖。 |
| 调试与预处理 | 非调试模式下保留 `DEBUGPRINT` 系指令的行位置，跳过实参解析与执行。行首 `;^;` 按 EEv57 语义引入代码，表达式内的 `;^;` 仍是注释。组 14B 覆盖。 |
| 数组极值 | 起点有效时，空范围或逆序范围返回起点元素。越界报错。角色形式要求一维整型角色数组。显式角色下标写法仍按指定列聚合。组 54B 及组 35 的正负夹具覆盖。 |
| `REGEXPMATCH` | 四参数形式在装载期校验输出变量的可写性、类型及数组维数。分组数写入指定元素，捕获结果从数组首项写入。组 6B 及负向夹具覆盖。 |
| `ENCODETOUNI` 与赋值 | 函数按 UTF-16 位置检查越界。命令以 `VARSIZE(RESULT) - 1` 为输出上限。字符串专用赋值 `'=` 拒绝数值右值。 |
| `SAVEDATA` 与 `GETSPCHARA` | 存档注释含 LF 时中断，写盘前完成拒绝。`GETSPCHARA` 默认关闭，启用后使用当前 `NO` 和 `CFLAG:0` 查找。 |

C# 的 `RESULT` 默认长度为 1000。Qt 保留现有 1500 长度及存档契约，超长夹具按实际容量生成。`TIMES` 非法倍率的警告与回退差异记在命令文档。两套正则引擎的语法差异记在 `REGEXPMATCH` 文档。

### C# 兼容性回归

组76 检查 `GCREATE` / `SPRITECREATE` 重复创建返回 `0`、跳过后续实参求值并保留已有状态，
以及父 G 废弃后同名精灵登记的恢复和替换（`Creator.Method.cs:5950–5954,6107–6131`）。

`HTML_GETPRINTEDSTR(0)` 从已提交行的最新一行读取，与 C# `GetDisplayLines` 一致。
`PRINTSINGLE` 保留整行文本供脚本读取，视图负责裁剪超出窗口的部分。

示例场景 3、12、22 分别覆盖 DT 列类型码、XML 整篇替换、PRINT 的二次展开、
假名转换和等待后续行。C++ 扩展套件覆盖 `XML_REPLACE` 多匹配时移动同一替换节点的行为，
以及格式错误时的诊断。QML 套件验证 `PRINTSINGLE` 在窗口边界的实际绘制。

## XML/DT 与变量

[`language/xml_dt_variables.md`](language/xml_dt_variables.md) 按 C# 参考树区分：
文档/表的键值、XML 字符串元素左值、整数组输入输出、`ref` 参数与 `#DIM REF` 声明，
以及表达式返回和裸写方法对 `RESULT` / `RESULTS` 的隐式赋值顺序。
函数文档补充对应参数细节；FL 来源、eraTW/Megaten 的共享机制对照也在该主题中。
自包含回归使用组39，新增108条语义断言及1条数量检查；运行入口及移植侧限制见
[测试说明](../README.md#xmldt-变量关系回归)。

## 真实游戏用法的边界断言

手写组67统一位于 `test/example/ERB/67_GAME_SEMANTICS.ERB`，广域数组声明并入
`TEST_HEADER.ERH`。四部分保留原断言名（FL67/TW68/MG69/SL70 前缀），共226条；
入口另有一条实际执行数量断言。运行方法及统计口径见 [测试说明](../README.md#真实游戏用法的语义边界回归)。
夹具均自包含，不读取外部游戏目录，不修改由文档生成的组35。

| 部分 | 条数 | 游戏用法来源与覆盖边界 |
| --- | --- | --- |
| FL 容器 | 64 | `FL3.8/ERB/SYSTEM/LIBRARY/LIST/_List.ERB:115–159,273–324` 与 `_Dictionary.ERB:41–148`。覆盖尾逗号编码、真实空项、精确查找、全项删除、缺失/空值、首个重复键及合法交叉存储；复用 `FLOW/ENTER/LIB.ERB`，仅摘录 CC0 原库缺少的 LIST_REMOVEALL/DIC_REMOVE 并加前缀。实际调用见 `DEBUGMENU/MAPEDITER/MAPEDIT.ERB:125–141`、`QUEST/QUEST_INIT.ERB:138`。 |
| eraTW 控制流/字符串 | 56 | `eraTW/ERB/NEWGAME/強くてニューゲーム_特典.ERB:188–201`、`ステータス計算関連/SOURCE/SOURCE.ERB:716–722` 的混合 CASE；`ステータス表示関連/Look.ERB:37–45` 的降序循环跳转；`ステータス表示関連/COLOR.ERB:220–261` 的 HPH 字节扫描；`ステータス表示関連/顔絵表示.ERB:185–196` 与 `COMMON.ERB:2207–2221` 的完整 `/L/` 分隔与筛空。覆盖区间端点/间隙、嵌套循环跳转、字节对齐、负起点与首尾空字段。 |
| Megaten 名单/聚合 | 68 | `eraMegaten/data/ERB/SET_MASTER_DATA.ERB:26–65,586–596` 的双 REF 同槽写入及透传；`SET_MASTER.ERB:1968–1983`、`INFO.ERB:149–150` 的字符串名单；`調教関連/WORK.ERH:6` 与 `ＳＨＯＰ関連/労役/SHOW_TENT.ERB:549–553` 的固定店铺行 SUMARRAY。覆盖空表/满表/空洞复用、半开范围、正反向正则/全词检索、多维固定前缀；反向搜索和三维数组属于参考实现规则的扩展夹具。 |
| 共享数组读取 | 38 | 数值/字符串、私有/广域、二维/三维 STRJOIN；多层 REF 再绑定、前缀自增只求值一次、LOCALS/ARGS 调用帧、CSTR 显式/省略角色号沿列检索。末维长度5、前维长度2且邻行放不同哨兵，区分错误首维长度及丢失前缀。CSTR 仅操作本组新增角色，结束倒序删除并恢复 TARGET；不测试参考实现未支持的角色字符串 STRJOIN。 |

期望依据本目录命令/函数文档及 `emuera.em/Emuera/` C# 参考树预先确定，未以 C++ 输出反推：

- `Runtime/Script/Statements/CaseExpression.cs:48–57`、`Instraction.Child.cs:3113–3125,3278–3318,3447–3494,3528–3545`：CASE 的 TO 含两端，FOR 终点不含，BREAK/CONTINUE 推进本层步长一次。
- `Runtime/Utils/LangManager.cs:52–112`、`Statements/Function/Creator.Method.cs:4289–4450`、`Runtime/Script/Process.ScriptProc.cs:537–551`：字节起点向后对齐完整字符，负起点钳0；SUBSTRING 负长度取至末尾；SPLIT 按完整字面分隔符切分并保留空字段。STRFINDU 的负起点返回-1，不能与字节版混淆。
- `Runtime/Script/Statements/Function/Creator.Method.cs:3310–3320,3872–3953,4944–4997`、`Statements/Variable/VariableEvaluator.cs:225–321,367–453`：SUMARRAY/STRJOIN 固定前维并沿末维读取；STRJOIN 的 start/count 独立于变量末下标；查找使用半开范围，无命中为-1，字符串非零 flag 仍按正则首次匹配长度判全词。
- `Runtime/Script/Statements/Variable/VariableTerm.cs:199–222`、`VariableToken.cs:422–510,2480–2500,2530,2723`、`VariableParser.cs:92–120`：末维长度来自绑定数组，固定下标只求值一次；REF 引用透传；CSTR 省略角色号时补 TARGET，检索固定角色的列。

SUMARRAY/STRJOIN 的多维固定前缀、帧字符串和角色列读取由
`src/eraengine/GameData/ast/expression_evaluator.cpp` 的 `readArraySlice` 统一实现。
这些是语义回归用例，不包含非法正则、越界抛错等会中断整组的输入，无新增 xfail。

## 复核

因为大量命令**共用同一个 C# 实现类**（一个误读会同时污染多篇），复核没有逐篇重写，而是三层交叉检验：

1. **机器校验**（脚本）：
   - 文件覆盖 544/544；模板七节齐全；代码围栏配对；无占位符遗留。
   - **全部 `文件:行号` 引用**逐条验证：路径可达、行号不越界，并做「引用行内容是否真是被引用的东西」的
     内容级回读（2026-10 审计时为 2198 处，并据此修正了索引来源的 off-by-one）；此后新增文档按同一方法核对。
     所有引用已全量规范化为唯一相对路径。
   - 签名令牌覆盖：命令签名对照 ecd 的 243 个 `### 名字 <签名>` 小节；函数签名对照 `Expression.md` 的
     91 条目录签名，不一致 0 处。
   - `doc_smoke.tsv` 的 `err:`/`warn:` 负向条目不再只做静态核对：`test/run_doc_negative.py`
     把每条的隔离夹具放进一次性游戏真跑并核对诊断文案；移植未实现的检查登记为 xfail，
     与 `known-defects.tsv` 一一对应。
2. **枚举 vs 清单核对**：查出 `BuiltInFunctionCode.cs` 有 88 个枚举成员未被权威清单收录（详见上节），补写 21 篇。
3. **语义簇互检**：按「共用同一实现类」把文档分成 17 个共享簇（覆盖约 100 篇），
   每组先把共享实现读准一次，再检查每篇文档是否与实现一致、组内文档之间是否互相矛盾。

复核修正的主要问题（部分）：

| 类别 | 发现 |
|---|---|
| 批量误读 | 10 篇 TRY 系文档把「失败跳转」写成「跳到 ENDCATCH 之后」，实为跳到配对 CATCH 行（落点 = CATCH 下一行） |
| 批量误读 | `PRINTDATA` 系文档沿袭 ecd 转述的「按变量值进入指定编号」，实为随机选中后**回写**变量 |
| 批量误读 | 4 篇 LC 系文档的填充量少算 1（实为 `PrintCLength + 1`） |
| 路径错误 | 24 篇注册路径写成不存在的 `Runtime/Script/Functions/`；12 篇缺 `Statements/` 层 |
| 行号错误 | 索引 off-by-one 导致的多处枚举/注册行差 1；已重建索引并全量校正 |
| 语义错误 | `CALL` 的「字符串参数写入 `RESULTS`」无源码依据（已删）；`ADDDEFCHARA` 实际最多添加 2 个角色；`SAVEGAME` 并非「执行后不返回」 |
| 源码缺陷（如实记录） | `SETBIT` 越界抛的是 `FormatException` 而非可读提示；`GSETCOLOR`/`GGETCOLOR` 缺 `Y < 0` 检查；`ARRAYREMOVE` 字符串分支缺越界检查；`DT_COLUMN_OPTIONS` 的错误分支不可达 |

各文档「备注」节记录了文档与源码的全部已知差异，含上述缺陷与「两套中文文档均未收录」的说明。
