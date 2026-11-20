# test/扩展 —— 扩展命令的**资料**；test/example_ext —— 它们的**可跑场景**

两个目录分工：

| 目录 | 放什么 | 谁用 |
|---|---|---|
| `test/扩展/`（本目录） | 名字表、逐名文档、文档提取物、三个生成器 | 人读；`check_ext_commands.py` 当夹具核对 |
| `test/example_ext/` | `MAIN.ERB` 菜单、场景 1–6、`check_ext_commands.py` | `test_unified --only example_ext` |

`test/example` 覆盖「ERB 语言 + 内置命令」；这两个目录只覆盖**引擎扩展**（蛇版 / EM+EE /
dotnet 版新增，以及本移植缺的基线命令）。

```bash
# 全部场景（无人值守；菜单 [0] = 顺序跑完 1..6）
build/src/eraengine/test_cli "$PWD/test/example_ext" --script 0 --frames 0 --no-stderr-debug

# 闸门（场景 + tsv 结算 + 逐名文档 + 两个生成物）：test_unified 的子任务 example_ext
./build/src/eraengine/test_unified --only example_ext
ctest --test-dir build -R '^test_unified$' --output-on-failure

# 手工等价命令
python3 test/example_ext/check_ext_commands.py --cli build/src/eraengine/test_cli
```

> `test_cli` 要求**绝对路径**（相对路径按 exe 所在目录解析），所以上面用 `$PWD`。

## 一条流水线：文档 → 资料 → 场景

```
/tmp/logs/emuera.sk.doc/docs/Reference/*.md      ← 蛇版官方文档（仓库外，可换源）
        │  extract_sk_docs.py                      结构化：签名/返回/形态/出处/示例
        ▼
sk_docs.tsv + sk_examples/*.erb                  ← 43 个名字的机读事实 + 34 段文档示例
        │  doc_facts.py                            散文：手写转录（每条带出处）
        ▼
ext_commands.tsv  ──┐
ext_calls.tsv     ──┼→ gen_ext_docs.py  → 44 篇 ext_{命令|式中函数}_<NAME>.md
                    └→ gen_ext_scene.py → ../example_ext/ERB/06_ERATW_COMMANDS.ERB
                                              │
                    check_ext_commands.py ←───┘  四道闸门（见下）
```

三个生成器都带 `--check`（只核对不写盘），四道闸门都在 `test_unified --only example_ext` 里：

| 闸门 | 钉住什么 | 漂了会怎样 |
|---|---|---|
| `check_docs` | 每行 tsv 有对应形态的文档、无孤儿、`# name`、四个章节、登记行逐字段等于 tsv、`in_scene` 与场景调用是否一致 | 「文档漂了/场景少调一条」直接红 |
| `gen_ext_docs.py` | 文档正文 = 生成器渲染结果 | 「改了正文没重跑」红 |
| `gen_ext_scene.py` | 场景 6 = `ext_calls.tsv` 的渲染结果 | 「改了调用形态没重跑」红 |
| `extract_sk_docs.py` | `sk_docs.tsv` / `sk_examples/` = 文档源的提取结果 | 「文档更新了没重跑提取」红（源目录不在则 `[SKIP]`） |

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

结算：

- `status=xfail` 且 `in_scene=1` → 本局装载期**必须**报出这个名字，打 `[XFAIL] NAME`；
  报不出来 = 已经实现 → 打 `[XPASS]` 并**判失败**，提示把 `status` 改成 `ok`；
- `status=xfail` 且 `in_scene=0` → 打 `[SKIP]`（脚本里调不到，见表里的 `note`）；
- `status=ok` → 装载期不许再报；
- 装载期冒出的名字不在表里 → 判失败（场景多写了一条，或收集脚本没跑过）。

**当前结算：43 个名字 → xfail 38、只登记 5、已实现 0；逐名文档 44 篇。**
其中 32 个来自 eratw 的真实调用，11 个来自文档提取。

## 文档覆盖面：还有哪里没记录（`文档缺口.md`）

上面那条采集口径有个盲区：`collect_commands.py` 只收**装载诊断**，`extract_sk_docs.py`
的 `DOC_ONLY` 又是手写白名单（原先只有 11 个 SQL 名字）。于是「文档里有、eratw 不用、
移植也没有」的整族名字谁都不会想起 —— **MAP_ 族就是这么漏掉的**：文档 5 页 18 个名字，
一个都没进过 `sk_docs.tsv` / `ext_commands.tsv`，而端口其实已经实现了其中 12 个
（缺 `MAP_VALUES` `MAP_TOSTRING` `MAP_FROMSTRING` `MAP_MERGE` `MAP_REMOVEIF` `MAP_FINDKEY`）。

`scan_doc_coverage.py` 把这条口径摊开：拿 `docs/Reference/README.md` 的名单表（按图标分
`SK`/`EM`/`EE`/`dotnet`/`etc` = 扩展）减去本目录的记录，再减去 `src/` 里已有的
`"NAME"` 字面量，剩下的就是缺口。产出 `文档缺口.md`，三类：

| 类 | 含义 | 处置 |
|---|---|---|
| **A** 真缺口 | 文档有 / 端口无 / 记录无 | 按族决定：整族进 `DOC_ONLY`，或明确写「不做」 |
| **B** 记录缺 | 文档有 / 端口有 / 记录无 | 等该族有实现动作时一起补语义，别单开一轮 |
| **C** 反向核对 | 记录的 43 名 → 文档查不到 4 个、SQL 25/25 整族齐 | 只需留意 4 个非引擎名 |

```bash
python3 test/扩展/scan_doc_coverage.py          # 写 文档缺口.md
python3 test/扩展/scan_doc_coverage.py --check  # 源变了没重跑 → 返回 1（源目录不在则 SKIP）
```

**本次核对（2026-11-20，文档 645 个名字 / 扩展 252 个）：** 记录覆盖 39 个，
**A 67 个 / B 146 个**。A 里 eraTW 一个都没在用（说明采集口径对「eratw 在用」这一半是完整的），
B 里 eraTW 在用 4 个：`LOADTEXT` `SAVETEXT` `SAVEDATA` `PRINT_IMG`。

## 场景 6 是生成的

`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 不手写：`ext_calls.tsv` 一行一次调用
（`name / form / group / call / note`），`gen_ext_scene.py` 渲染。三件事因此变成编译期错误而不是
运行期意外：

- `in_scene=1` 的名字在 `ext_calls.tsv` 里没有调用行 → 拒绝生成；
- `in_scene=0` 的名字却登记了调用 → 拒绝生成（写进去会中断脚本）；
- `kind=cmd+func` 的名字只登记了一种形态 → 拒绝生成。

```bash
python3 test/扩展/gen_ext_scene.py          # 写 ../example_ext/ERB/06_ERATW_COMMANDS.ERB
python3 test/扩展/gen_ext_scene.py --check  # 只核对
```

## 逐名文档：`ext_{命令|式中函数}_{名称}.md`

每个 tsv 名字一篇（`kind=cmd+func` 的 `GETSOUNDORBGMINFO` 两篇），共 44 篇。结构照
`test/data/{commands,functions}` 的篇目，但**语义分两层**：

```markdown
## 语义
### 文档记载（emuera.sk.doc）        ← 签名/参数/返回/形态/出处，机读字段从 sk_docs.tsv 渲染
                                   ← 规格散文来自 doc_facts.py（手写转录，每条带〔页名〕）
### 调用点观察（eratw 真实 ERB）    ← 这个游戏怎么用；冲突在「备注」里标 ⚠
```

- 早先这一层只有「调用点 + 推定」：四棵 C# 参考树里都没有实现，作者 changelog 也只写了名字。
  现在文档给了权威签名与参数表，`## 语义` 的第一段就是它，第二段才是本地观察 —— 两层冲突时
  以文档为准，冲突本身单独列出（下面「文档 vs 调用点」）。
- 「用法」不是一句话：**场景里的那一行 + 最短调用 + 文档示例 + 真实上下文**（初始化链、游标循环、
  开关配对、帧循环），真实片段一律注明 `文件:行`。生成器强制每篇至少有一段上下文示例。

```bash
python3 test/扩展/gen_ext_docs.py          # 写出 44 篇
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

## `in_scene=0` 的 5 个为什么调不动（不是降级，是这一行发不出诊断）

| 名字 | 原因 |
|---|---|
| `TEXT_BGC_OFF`、`ENABLE_INPUT_MACRO`、`DISABLE_INPUT_MACRO` | 真实目录里是**裸写无实参**，装载期报的是 `无法解析的行`，写进场景会让脚本停在那一行 |
| `ModelSet`、`Chat` | 缺的是 `CALLSHARP` 的**方法调用语法**（名字本身有桩），写 `CALLSHARP ModelSet("x")` 会在运行期抛「未定义的函数」 |

这五个在 `emuera.sk.doc` 里也查不到（`ModelSet`/`Chat` 是 `plugins/ChatCallSharp.dll` 的方法，
不是引擎名），所以 `sk_docs.tsv` 里它们的 `page` 是 `-`。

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
| 6 | `06_ERATW_COMMANDS.ERB` | **清单**（生成物）：43 个未实现名字各按文档/真实用法调一次 | 未实现 → `[XFAIL]` |

场景 1–5 共 109 条断言，场景 0 跑完打印 `断言条数 TEST_ASSERT_COUNT` 与
`★ 全部断言通过（ALL PASS）★`；场景 6 没有断言（它只负责把名字调到引擎面前）。

## 与 test/example 的关系

| | `test/example` | `test/扩展` + `test/example_ext` |
|---|---|---|
| 场景数 | 32（`test/example_groups.tsv` 登记） | 6（菜单顺序即编号，场景 6 生成） |
| 驱动 | `test_unified` 的 `scenes` 子任务，逐场景输入 `i N` | `test_unified` 的 `example_ext` 子任务 → `check_ext_commands.py`，输入一次 `0` |
| CSV | 完整角色/常量夹具 | 只有 `GameBase.csv` + `_default.config` |
| 装载期诊断 | 3 条登记在案（`CLEAR` / `TRYCCJUMP` 相关） | 38 条 `[XFAIL]`，逐条对照 tsv |
| 逐名文档 | 无（语义在 `test/data/{commands,functions}/`） | 44 篇，由 tsv + `sk_docs.tsv` 渲染并当夹具核对 |
| 断言口径 | `ASSERT_EQ`/`ASSERT_SEQ`/`ASSERT_TRUE` + `TEST_SUMMARY` | 同 |

扩展**语义**的出处是 [`test/data/扩展/`](../data/扩展/)（`空位.md` 排优先级、
`变化的命令与表达式.md` 分差异类、`test_cli筛查.md` 记实测）；**权威规格**的出处是
`emuera.sk.doc`（提取成 `sk_docs.tsv` + `sk_examples/`）；本目录提供**能跑的断言**、
**会过期的 xfail 清单**，以及每个名字的**逐篇登记**。