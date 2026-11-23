# test/扩展 —— 扩展命令的**资料**；test/example_ext —— 它们的**可跑场景**

`ext_commands.tsv` 是 test_cli 收集的失败资料。可执行回归场景由 `ext_calls.tsv` 生成，运行期测试不依赖 `ext_commands.tsv`。

两个目录分工：

| 目录 | 放什么 | 谁用 |
|---|---|---|
| `test/扩展/`（本目录） | 名字表、逐名文档、文档提取物、三个生成器 | 人读；`check_ext_commands.py` 当夹具核对 |
| `test/example_ext/` | `example_ext_groups.tsv` 注册表、`MAIN.ERB` 菜单、场景 1–12、`check_ext_commands.py` | `test_unified --only example_ext` |

`test/example` 覆盖「ERB 语言 + 内置命令」；这两个目录只覆盖**引擎扩展**（蛇版 / EM+EE /
dotnet 版新增，以及本移植缺的基线命令）。

```bash
# 全部场景（无人值守；菜单 [0] = 顺序跑完 1..12）
build/src/eraengine/test_cli "$PWD/test/example_ext" --script 0 --frames 0 --no-stderr-debug

# 可执行扩展场景：test_unified 的子任务 example_ext
./build/src/eraengine/test_unified --only example_ext
ctest --test-dir build -R '^test_unified$' --output-on-failure

# 手工等价命令
python3 test/example_ext/check_ext_commands.py --cli build/src/eraengine/test_cli

# 资料检查单独运行
python3 test/扩展/sync_doc_rows.py --check
python3 test/扩展/gen_ext_docs.py --check
```

> `test_cli` 要求**绝对路径**（相对路径按 exe 所在目录解析），所以上面用 `$PWD`。

## 一条流水线：文档 → 资料 → 场景

```
/tmp/logs/emuera.sk.doc/docs/Reference/*.md      ← 蛇版官方文档（仓库外，可换源）
        │  extract_sk_docs.py                      结构化：签名/返回/形态/出处/示例
        ▼
sk_docs.tsv + sk_examples/*.erb                  ← 256 个名字的机读事实 + 195 段文档示例
        │  doc_facts.py                            散文：手写转录（每条带出处）
        │  sync_doc_rows.py                        文档有、eratw 零调用的名字补成登记行
        ▼
ext_commands.tsv  ──┬→ gen_ext_docs.py  → 389 篇 ext_{命令|式中函数}_<NAME>.md
ext_calls.tsv     ──┘   gen_ext_scene.py → ../example_ext/ERB/06_ERATW_COMMANDS.ERB
                                              │
sk_examples/*.erb ──→ run_sk_examples.py ──┬→ test/data/扩展/sk_examples_status.tsv
   （原样装载，一字不改）                   ├→ test/data/扩展/sk_examples_diagnostics.tsv
                                            └→ sk_examples_unstable.tsv（引擎自己不确定的段）
                                              │
                    场景 7–12 的语义断言 ←── 人工按文档补全上下文（见「场景 7–12」）
                    check_ext_commands.py ←──┘  场景 + 一对一复现两道闸门
```

生成器与提取器都带 `--check`（只核对不写盘）。场景与文档资料分别有以下检查：

| 闸门 | 钉住什么 | 漂了会怎样 |
|---|---|---|
| `check_docs` | 每行 tsv 有对应形态的文档、无孤儿、`# name`、四个章节、登记行逐字段等于 tsv、`in_scene` 与场景调用是否一致 | 「文档漂了/场景少调一条」直接红 |
| `gen_ext_docs.py` | 文档正文 = 生成器渲染结果 | 「改了正文没重跑」红 |
| `gen_ext_scene.py` | 场景 6 = `ext_calls.tsv` 的渲染结果 | 「改了调用形态没重跑」红 |
| `extract_sk_docs.py` | `sk_docs.tsv` / `sk_examples/` = 文档源的提取结果 | 「文档更新了没重跑提取」红（源目录不在则 `[SKIP]`） |
| `sync_doc_rows.py` | `ext_commands.tsv` 的 doc: 行 = `sk_docs.tsv` 推导的结果 | 「文档补登记没重跑」红 |
| 清单一致性（`check_ext_commands.py`，`--check-groups`） | 编号 ERB 文件、`MAIN.ERB` 菜单、`CASE n → CALL EXAMPLE_EXT_SCENE_nn`、每个文件一个同号入口 全部等于 `test/example_ext/example_ext_groups.tsv` | 新增/删除场景却没改注册表或菜单红（口径同 `test_unified --check-groups`） |
| 场景数守卫（`check_ext_commands.py`） | 注册表里的每个场景各打一次「★ 全部断言通过」，加汇总共 N+1 次（当前 16） | 少跑一个场景（比如新场景忘了接线）红 |
| `check_ext_commands.py`（装载诊断） | 本目录装载期每一条 `[parse error]` / `[parse warn]` == `test/example_ext/load_diagnostics.tsv`，逐条带 kind（`doc-required` / `severity` / `false-positive`） | 「按蛇版源码修掉了假告警」或「多报了一条」都要重登基线并同步缺口表 |
| `run_sk_examples.py --check` | sk_examples 195 段原样装载的诊断 = `sk_examples_diagnostics.tsv`（逐条：级别 / 行 / 列 / 原文） | 少一条=修复、多一条=回归、改字句=漂移，都要重登基线 |

## 名字表：先收集，再从文档补族

`ext_commands.tsv` 两批行，靠 `first_site` 区分：

- **收集物**（`first_site` 是 `ERB/...:行`）：`collect_commands.py` 跑 `test_cli` 打出来的装载诊断，
  也就是「eratw 真在用、本移植不认」的名字，共 32 个。

```bash
python3 test/扩展/collect_commands.py \
    --cli build/src/eraengine/test_cli \
    --game /tmp/logs/eratw-sub-modding \
    --out test/扩展/ext_commands.tsv
```

收集口径就是装载诊断三类（都意味着「这个名字引擎不认」）：

| 诊断 | 含义 | 进表方式 |
|---|---|---|
| `未识别的指令: NAME` | 指令形态，名字不在指令表 | `kind=cmd` |
| `未定义的函数 NAME` | 式中函数形态，名字不在函数表 | `kind=func` |
| `无法解析的行: NAME` | 裸写、连表达式都拼不出来 | `kind=bare`，`in_scene=0` |

- **文档提取物**（`first_site` 以 `doc:` 开头）：11 个名字，eratw **零调用**、本移植也没有，
  但文档里与在用名字**同页同族** —— SQL 族的连接管理、浮点变体、转义、XML 进出四件套。
  它们由 `extract_sk_docs.py` 的 `DOC_ONLY` 列表登记，`collect_commands.py` 重跑时原样保留。

为什么单独收这一批：SQL 族是「要么整族补、要么整族不补」的一块，只看 eratw 的命中数会漏掉
`SQL_CONNECTION_OPEN` / `SQL_ESCAPE` / `SQL_READER_GET_FLOAT` / 四个 XML 导出导入 —— 实现到一半
才发现缺，等于把返工写进计划。

- **文档补登记**（`first_site` 以 `doc:` 开头，`sync_doc_rows.py` 追加）：**234 个名字**。
  `extract_sk_docs.py` 现在把 `docs/Reference/README.md` 里**所有**带扩展图标的名字都提取进来
  （`SK`/`EM`/`EE`/`dotnet`/`etc` = 252 个），`sync_doc_rows.py` 再把「有文档、表里还没有」的
  名字补成登记行：`hits=0`、`in_scene=0`、`status` 按端口有没有这个名字写成 `ok` 或
  `xfail: 未实现`。逐名文档因此从 44 篇长到 **389 篇** —— `MAP_` / `XML_` / `DT_` / `AUDIO_`
  这些「文档有、eratw 不用」的族，全部有自己的一篇了，不再是「缺口报告里的一个名字」。

结算：

- `status=xfail` 且 `in_scene=1` → 本局装载期**必须**报出这个名字，打 `[XFAIL] NAME`；
  报不出来 = 已经实现 → 打 `[XPASS]` 并**判失败**，提示把 `status` 改成 `ok`；
- `status=xfail` 且 `in_scene=0` → 打 `[SKIP]`（脚本里调不到，见表里的 `note`）；
- `status=ok` → 装载期不许再报；
- 装载期冒出的名字不在表里 → 判失败（场景多写了一条，或收集脚本没跑过）。

**登记表共 256 个名字，252 个 `ok`，4 个 `xfail`（`Chat` / `ModelSet` 缺宿主方法，`DISABLE_INPUT_MACRO` / `ENABLE_INPUT_MACRO` 裸写无法解析）。** `TONEINPUTNF` / `TONEINPUTSNF` 的超时、单字符提交及 NoFocus 行为由 `suite_extension` 验证。
2026-11-23 复测（HEAD 0b700580）把 16 个 `xfail: 未实现` 翻成 `ok`：`TINPUTNF`、`TINPUTSNF`、`SEQUENCEINPUT`、`CALLSTR`、`JUMPSTR`、`TRYCALLSTR`、`TRYCCALLSTR`、`TRYCJUMPSTR`、`TRYJUMPSTR`、`GETMETHF`、`GETANIMETIMER`、`G_POLYGON_*` 四个、`SPRITECREATEFROMFILE`。
本次校正了 13 个名字的形态：

- 仅命令：`BINPUT`、`BINPUTS`、`BITMAP_CACHE_ENABLE`、`BREAKBUTTON`、`CALLSHARP`、
  `INPUTANY`、`QUIT_AND_RESTART`、`UPDATECHECK`。其中 `BINPUT` / `BINPUTS` 可不带参数，
  `BREAKBUTTON` / `INPUTANY` / `QUIT_AND_RESTART` / `UPDATECHECK` 是零参命令。
- 命令和式中函数均可：`SQL_CONNECT`、`SQL_EXECUTE_NONQUERY`、`SQL_IMPORT_MAP_XML`、
  `SQL_P_EXECUTE_NONQUERY`、`SQL_READER_CLOSE`。命令把结果写入 `RESULT`，式中函数直接产生整数值。

其他实测限制见 `场景缺口_*.tsv`。零参式中函数的有括号调用和无括号变量引用仍需区别处理。

## 文档缺口：已经没有单独的缺口报告

旧的那份 `文档缺口.md` 报的是「文档点了名、`ext_commands.tsv` 里却没有」的名字 ——
A 类 67 个（文档有 / 端口无 / 记录无）、B 类 146 个（文档有 / 端口有 / 记录无）。
这两类现在都**落成了登记行 + 逐名文档**（见上面「文档补登记」）：名字在表里、
语义在 `ext_<形态>_<NAME>.md` 里、状态在 `status` 列里 —— 缺口不再需要一份单独的清单，
所以那份报告连同它的生成器一起删掉了。

补登记之后，**每个文档名字都有归属**：

| 问题 | 去哪儿看 |
|---|---|
| 这个名字在蛇版注册了吗？ | `sk_source.tsv`（`extract_sk_source.py` 从 C# 注册表提取，668 名字） |
| 端口的定位是什么（没实现 / 已实现没断言）？ | `ext_commands.tsv` 的 `status` 列 + 逐名文档的「源码实现」节 |
| 文档怎么说（签名 / 参数 / 返回 / 形态 / 示例）？ | 逐名文档的「语义 → 文档记载」节，机读字段在 `sk_docs.tsv` |
| 文档给示例吗？ | 逐名文档的「语义 → 文档示例（sk_examples）」节（有/没有，有则指向「用法」） |
| 下一步该补什么？ | `status=xfail` 的行按族补实现；`status=ok` 且 `in_scene=0` 的行补断言 |

```bash
python3 test/扩展/extract_sk_docs.py     # 文档 → sk_docs.tsv + sk_examples/（252 个扩展名字全量）
python3 test/扩展/sync_doc_rows.py       # sk_docs.tsv → ext_commands.tsv 的 doc: 行
python3 test/扩展/gen_ext_docs.py        # tsv → 389 篇逐名文档
```

三条命令都支持 `--check`。`check_ext_commands.py` 执行场景与文档示例基线核对。

## 场景 6 是生成的

`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 不手写：`ext_calls.tsv` 一行一次调用
（`name / form / group / call / note`），`gen_ext_scene.py` 按记录的调用形态渲染。
`ext_commands.tsv` 是独立的资料表。同一个名字有两种形态时，场景可以只覆盖其一。

```bash
python3 test/扩展/gen_ext_scene.py          # 写 ../example_ext/ERB/06_ERATW_COMMANDS.ERB
python3 test/扩展/gen_ext_scene.py --check  # 只核对
```

## 逐名文档：`ext_{命令|式中函数}_{名称}.md`

每个 tsv 名字一篇（`kind=cmd+func` 的两篇），共 389 篇。结构照
`test/data/{commands,functions}` 的篇目，**语义只来自文档，不来自 eratw 调用点**：

```markdown
## 语义
### 文档记载（emuera.sk.doc）        ← 签名/参数/返回/形态/出处，机读字段从 sk_docs.tsv 渲染
                                   ← 规格散文来自 doc_facts.py（手写转录，每条带〔页名〕）
### 文档示例（sk_examples）         ← 只回答「文档给没给 example」：有（N 行）→ 指向「用法 → 文档示例」
                                   ← 没有 → 直说没有（页面无 example 块 / 连页都没有），示例不编造
```

- 语义层的规则：eratw 怎么用**不是规格**（那是这个游戏的写法），所以「调用点观察」这一段被
  移除了；eratw 的真实片段只作为「用法」里的抄写示例出现，注明 `文件:行`，仍不当语义依据。
  文档与 eratw 写法真冲突的地方单独列在「备注」里（下面「文档 vs 调用点」）。
- 「用法」不是一句话：**场景里的那一行 + 最短调用 + 文档示例 + 真实上下文**（初始化链、游标循环、
  开关配对、帧循环），真实片段一律注明 `文件:行`。生成器强制每篇至少有一段上下文示例。

```bash
python3 test/扩展/gen_ext_docs.py          # 写出 389 篇
python3 test/扩展/gen_ext_docs.py --check  # 只核对是否与 tsv/sk_docs 同步
```

## 文档 vs 调用点：四处真冲突

文档（`emuera.sk.doc`）与 eratw 的写法对不上的地方，逐名文档里用 ⚠ 标出来，实现前必须定：

| 名字 | 文档 | eratw 实际 | 影响 |
|---|---|---|---|
| `TEXT_BGC_ON` | `R, G, B, Alpha%`（4 参） | `颜色, 不透明度`（2 参，`地点转换.ERB:55`） | 参数个数不符：实现 2 参还是 4 参，或两者都认 |
| `GETSOUNDORBGMINFO` | 「すべて式中関数」（函数） | `GETSOUNDORBGMINFO -1, 5`（语句，`音乐播放.ERB:469`） | 两种形态都得支持（本移植两种诊断都报过） |
| `UNCHECKED_ADD/MUL` | `unchecked`，普通运算边界是 `Long`（64 位） | 哈希里 `& 0x7fffffff` / `/ 0x80000000`（只有 32 位成立） | 位宽不定 → 哈希结果不同，必须实测 |
| `BITMAP_CACHE_ENABLE` | 蛇版把它从式中関数改成**命令** | 语句形态（与文档一致） | EM+EE 老写法 `RESULT = BITMAP_CACHE_ENABLE(1)` 在蛇版下编译不过 |

## SQL 族到底要多少 SQL

结论先说：**要真 SQLite，不是子集，也不是不做**。依据全在文档里，不在推测里：

1. **SQL 文本是原样交给 SQLite 的**（`SQL_EXECUTE.md`：`sql` 直接执行，引擎不解析、不改写）。
   所以语法面由玩家的 ERB 决定，而不是由我们挑。eratw 一个目录里就能数出：
   `CREATE TABLE` 38、`INSERT OR REPLACE` 36、`ON CONFLICT` 5、`VACUUM` 25、
   `BEGIN TRANSACTION` 12、`COMMIT` 21、`ORDER BY` 27、`GROUP BY` 1、`JOIN` 61、
   `COUNT(*)` 61、`MAX(` 110；外加 `@0,@1…` 位置绑定与游标（`READ`/`GET_*`/`ISNULL`/`CLOSE`）。
2. **这些语句互相依赖**：`INSERT OR REPLACE` + `ON CONFLICT` 要 upsert 语义，`VACUUM` 要真库，
   `BEGIN/COMMIT` 要事务，`GROUP BY`/`ORDER BY`/`JOIN` 要查询计划 —— 自己写「够用的子集」
   最后会写成一个慢且难对的 SQLite。
3. **强制约束来自 XML 进出口**（`SQL_XML.md`）：`SQL_IMPORT_MAP_XML` 会**自动建表**
   `k TEXT PRIMARY KEY, v TEXT` 并 `INSERT OR REPLACE`，`SQL_IMPORT_DT_XML` 从 Schema 推列型
   （INTEGER/TEXT）。也就是说连「表结构」都由文档规定，不能拿一个键值存储凑。
4. **族要整族补**：文档里共 25 个 `SQL_*` 名字（eratw 用 14 个，文档另有 11 个），
   `SQL_ESCAPE`/`@N` 绑定/浮点变体/连接管理全都挂在同一套语义上。
5. 历史原因也解释了为什么本地没有基线可抄：`Skia_Summary.md` 明写「Skia の SQL システムは
   完全に独立して開発された」，作者当时**拿不到 dotnet 版源码**，只查了匿名板的公开信息；
   所以四棵 C# 参考树里都没有 `SqlManager` —— 这不是我们漏看，是上游本来就没有。

落地建议（按顺序，别跳）：

1. 依赖：接 **sqlite3**（Qt 侧 `QtSql`/`QSQLITE` 也行），不要另写引擎；
2. 语义篇：补 `test/data/language/SQL.md` —— 连接生命周期（含「回标题/RESETDATA 全关」）、
   `@N` 全按字符串绑定、标量 NULL 返回 `0`/`""`/`0.0`、游标必须 `CLOSE`、XML 自动建表规则；
3. 先做 eratw 用到的 14 个 + `SQL_CONNECTION_OPEN`/`SQL_DISCONNECT`（否则 eratw 的
   `qol_*` 一条都跑不起来），浮点三件随 Float 类型一起做；
4. 每实现一个就把 `ext_commands.tsv` 的 `status` 改 `ok`，场景 6 那行换成真断言。

## `in_scene=0` 的登记与 `CALLSHARP` 宿主方法

`TEXT_BGC_OFF` 支持裸写的零参命令。`ENABLE_INPUT_MACRO`、`DISABLE_INPUT_MACRO` 的裸写仍有装载缺口。

`CALLSHARP 方法名(实参…)` 使用命令语法。可信 C++ 宿主可在脚本执行前用 `registerCallSharpMethod`
向当前引擎实例注册回调。本移植不加载托管 DLL。执行时找不到对应方法会报告带源码位置的运行期错误。
`ModelSet`、`Chat` 仍因缺少宿主提供者而标记 `xfail`。它们是原 `ChatCallSharp.dll` 的方法，
`sk_docs.tsv` 的 `page` 是 `-`。`ext_commands.tsv` 的 `kind=func` 与命中数保留历史诊断口径。

## 三条写法约束（踩过的坑）

1. **字符串变量的 `=` 是字面量赋值**，求值必须用 `'=`：
   `EXT_S2 = MAP_TOXML(X)` 会把 `MAP_TOXML(X)` 这行**原文**写进变量；
   `EXT_S2 '= MAP_TOXML(X)` 才是调用。
2. **`RESULT` 会被下一次 `CALL` 的返回值覆盖**。要断言函数写进 `RESULT:0` 的东西
   （`MAP_GETKEYS` 形式 2、`DT_SELECT` 的命中数），先抓进普通变量再 `CALL ASSERT_EQ`。
3. **未定义的式中函数只能裸写**。`NAME(0)` 这种语句形态在装载期整行作废、直接跳过，
   还能留下「未识别的指令」诊断；写进 `X = NAME(0)` 或 `%NAME(0)%` 则会在运行期抛错、
   把脚本打断（所以场景 6 的函数一律裸写）。

另外别在 `.ERB` 里起引擎已有的变量名（`N`、`R`、`PS` 之类会报「变量名已被用作」）。

## 场景清单（`test/example_ext/ERB/`）

| 场景 | 文件 | 覆盖 | 状态 |
|---:|---|---|---|
| 1 | `01_EXT_SAVE.ERB` | EE 存档系 `CHKVARDATA` `CHKGLOBALDATA` `FIND_VARDATA`；变量名读写 `EXISTVAR` `SETVAR` `GETVAR` `GETVARS`；`EXISTFILE` | 真实现 |
| 2 | `02_EXT_RUNTIME.ERB` | EE 运行能力 `EXISTFUNCTION` `GETDOINGFUNCTION` `GETDISPLAYLINE` `GETMEMORYUSAGE` `CLEARMEMORY` `GETTEXTBOX` `SETTEXTBOX` `SKIPLOG` | 真实现 |
| 3 | `03_EXT_MAP.ERB` | FORK `MAP_*`：生命周期、读写、`MAP_GETKEYS` 三形态、`MAP_TOXML`/`MAP_FROMXML` 往返 | 真实现 |
| 4 | `04_EXT_XML_DT.ERB` | FORK `XML_*`（文档/命中计数/写入/追加/释放）与 `DT_*`（建表、行列、`DT_SELECT`、`DT_TOXML`） | 真实现（`XML_GET` 取值面缺） |
| 5 | `05_EXT_ENUM.ERB` | FORK `ENUMFUNC*/ENUMVAR*/ENUMMACRO*` 三动作 + `ENUMFILES` | 真实现 |
| 6 | `06_ERATW_COMMANDS.ERB` | **清单**（生成物）：in_scene=1 的名字各按文档/真实用法调一次（eratw 零调用的 218 个只列注释） | 4 个未实现名字运行期忽略（`TINPUTNF`/`TINPUTSNF`/`GETANIMETIMER`/`SEQUENCEINPUT`） |
| 7 | `07_MATH_BIT.ERB` | 数学/位/匹配：`SIN COS TAN ASIN ACOS ATAN FLOOR CEIL ROUND TOFLOAT TOSTRF UNCHECKED_* BIT* ARRAYMSORTEX ARGLEN MATCHALL MATCHALLEX REGEXPMATCH SETVAR` | 127 条断言 |
| 8 | `08_MAP.ERB` | `MAP_*` 全族：缺失/释放时的返回值全表、键序（含空槽复用）、三形态取值、TOSTRING 无转义、FROMXML 只覆写不清空、MERGE 冲突、FINDKEY/REMOVEIF 谓词 | 148 条 |
| 9 | `09_XML_DT.ERB` | `XML_*` 18 + `DT_*` 23：属性/节点增删改查、TOSTR 形状、NOCASE、行/列/单元、SELECT、TOXML/FROMXML 往返 | 249 条 |
| 10 | `10_SQL.ERB` | `SQL_*` 25：连接、执行、参数绑定、reader 逐行、NULL、转义、XML 导入导出 | 127 条 |
| 11 | `11_DRAW_AUDIO.ERB` | 绘制/图像/HTML/提示框/音频：可查询的返回值与文本运算（像素级差异登记缺口） | 88 条 |
| 12 | `12_META.ERB` | 元信息/反射/控制流：`EXIST* ISDEFINED GETVAR SETVAR GETVARS ENUMFILES GETCSVNOBY*` 等 | 71 条 |
| 13 | `13_SK_UPDATES.ERB` | **sk 更新记录**点名的新方法 + 反向失败码：`GETNUM GETTIME/GETTIMES CHKDATA GCREATEFROMFILE SPRITEDISPOSE AUDIO_PLAY/QUERY/BUS/BUS_QUERY/CTL/DUCK LINECOUNT GETKEYTRIGGERED HTML_PRINT_ISLAND BREAKBUTTON CVARSET` | 36 条（失败码逐条对文档：0 / -1 / RESULT:0 的 1..4） |
| 15 | `15_LOAD_DIAGNOSTICS.ERB` | **装载诊断**：按 emuera.sk.doc 复刻真实目录（eratw 409 条告警）里每一类 `[parse error]` / `[parse warn]` 夹具 + 可观察后果的断言 | 13 条断言 + 基线 `load_diagnostics.tsv` 20 条（10 `doc-required` / 3 `severity` / 7 `false-positive`） |
| 14 | `14_EMEE_UPDATES.ERB` | **EM/EMEE 更新记录**（v9–v18）新增方法 + 失败码：`HTML_STRINGLINES`、`DT_COLUMN_ADD/EXIST/REMOVE/LENGTH/NAMES/OPTIONS`、`ARRAYMSORTEX`、`MOVETEXTBOX` | 25 条（ADD 重複 0 / LENGTH 表なし -1 / id 不可删 0） |

场景 1–15 共 1061 条断言（场景 0 汇总；2026-11-23 HEAD 88377d71 实测），跑完打印 `断言条数 TEST_ASSERT_COUNT` 与
`★ 全部断言通过（ALL PASS）★`；场景 6 没有断言（它只负责把名字调到引擎面前）。

## 场景 7–12：文档示例的语义补全

`sk_examples/*.erb` 是文档作者写的**片段**：上下文可能不全（缺声明、缺前置对象、
末尾没有 QUIT），所以「原样照抄」得到的诊断里混着两类东西——引擎真缺的能力，和
片段自己缺的上下文。这一层的做法是把两类分开：

1. **补全上下文后能跑的** → 场景 7–12 里逐条断言文档写明的行为（值、返回码、顺序）。
   声明放在函数首行，前置对象由场景自己建，末尾自己收尾。这些断言的值必须来自
   文档正文 / `eratw_*.log` 的真实屏幕输出 / 实跑，不许写恒真断言。
2. **引擎确实做不到的** → `test/data/扩展/场景缺口_NN_*.tsv`，一行一条：
   `name · kind(error|warn|semantic) · snippet（可复现的一行 ERB） · expect（依据） · actual（test_cli 实跑原文）`。
3. **原样装载的行为本身** → `run_sk_examples.py` 的基线（状态表 + 诊断清单）。
   这是「报错与警告一对一复现」：每条 `parse error` / `parse warn` / `era.error`
   都在清单里占一行，少一条说明修好了，多一条说明回归了。

引擎自己**不确定**的段（同一段多次运行给出不同诊断）不进清单，单独登记在
`sk_examples_unstable.tsv`——那本身也是缺口（诊断不该依赖未初始化的内存或遍历顺序）。

## 与 test/example 的关系

| | `test/example` | `test/扩展` + `test/example_ext` |
|---|---|---|
| 场景数 | 32（`test/example_groups.tsv` 登记） | 15（`test/example_ext/example_ext_groups.tsv` 登记，场景 6 生成，7–12 是文档语义，13–14 是更新记录新增方法与失败码，15 是装载诊断夹具） |
| 驱动 | `test_unified` 的 `scenes` 子任务，逐场景输入 `i N` | `test_unified` 的 `example_ext` 子任务 → `check_ext_commands.py`，输入一次 `0` |
| CSV | 完整角色/常量夹具 | 只有 `GameBase.csv` + `_default.config` |
| 装载期诊断 | 3 条登记在案（`CLEAR` / `TRYCCJUMP` 相关） | 20 条，全部来自场景 15 的夹具，逐条钉在 `test/example_ext/load_diagnostics.tsv`（10 该报 + 3 级别低于文档 + 7 假告警；扩展名字本身 0 条） |
| 逐名文档 | 无（语义在 `test/data/{commands,functions}/`） | 389 篇，由 tsv + `sk_docs.tsv` 渲染并当夹具核对 |
| 断言口径 | `ASSERT_EQ`/`ASSERT_SEQ`/`ASSERT_TRUE` + `TEST_SUMMARY` | 同 |

扩展**语义**的出处是 [`test/data/扩展/`](../data/扩展/)（`空位.md` 排优先级、
`变化的命令与表达式.md` 分差异类、`test_cli筛查.md` 记实测）；**权威规格**的出处是
`emuera.sk.doc`（提取成 `sk_docs.tsv` + `sk_examples/`）；本目录提供**能跑的断言**、
**会过期的 xfail 清单**，以及每个名字的**逐篇登记**。
## 2026-11-23 扩展回归

场景 22 和扩展场景 05 都按 `emuera.sk` 的 `EnumNameMethod` 验证空模式返回 `0`。扩展场景 05 还检查结果数组保持原值。`ENUMFILES` 在本地文件系统上使用平台分隔符输出相对路径，Windows 用反斜杠，Linux 用正斜杠。

原样执行的 195 段文档示例现有 349 条基线诊断。6 段 `DT_COLUMN` 示例已跑通，结束状态为 `NO_TERMINATOR`。尚有 52 段 `RUNTIME_ERROR` 和 1 段 `TIMEOUT`。其中 19 段发生保留字冲突，18 段使用了未识别标识符。超时示例在标题函数中无条件执行 `FORCE_QUIT_AND_RESTART`，每次重启后再次进入同一条指令。
