# test_cli 筛查：哪些名字这个引擎根本不认

用 `build/src/eraengine/test_cli` 把 [`变化的命令与表达式.md`](变化的命令与表达式.md) 里的 45 个名字
逐个喂进引擎，看它到底认不认。**这一步只回答“认不认识”，不回答“对不对”**——
eraTW 蛇版的语义在本仓没有任何实现可对照。

> **2026-11-21 复测**：`src/eraengine/GameProc/fork_sql.cpp`、`fork_sk.cpp` 等新注册路径落地后，
> 状态发生了大规模翻转——原 42 个未识别名字只剩 12 个，真实目录告警从 706 降到 465，
> `ext_commands.tsv` 从 43 个名字缩到 11 个。本文按**当前实测**重写，旧数字以
> 「（旧：…）」括注对照；方法（§4）、局限（§5）与蛇版自改清单（§8，历史依据）保持不变。
>
> **2026-11-23 复测（HEAD 2ff0bbc1）**：`SETIMAGELAYER`/`SETIMAGELAYERL`/`GETSOUNDORBGMINFO`/
> `BGMCONTROL`/`EVAL` 族已实现；剩余未识别的是 4 个蛇版在用名字
> （`TINPUTNF`/`TINPUTSNF`/`GETANIMETIMER`/`SEQUENCEINPUT`）+ 7 条设计稿命令 + `SPRITEANIMEFRAME`。
> 下表 §1 的计数是 2026-11-21 的合成探针快照，逐名现状以 §2/§9 与
> [`ext_commands.tsv`](../../%E6%89%A9%E5%B1%95/ext_commands.tsv) 为准。
>
> **2026-11-21 晚间修复**：报错收集时发现 SQL 参数化绑定整体**错位一位**（SQL 文本被绑成
> `@0`），真实目录因此报 1241 条 `datatype mismatch 无法获取行`。根因在
> `fork_sql.cpp` 的 `parameterArguments()`：它按**物理下标**从 2 遍历参数向量，而逗号在
> `Call.arguments` 里是独立条目，必须像 `argumentAt()` 那样按**逻辑下标**跳过。
> 历史验证中的最小探针与真实目录曾显示运行期执行错误 1241 → **0**，`qol_data.db` 7 张表
> 全部正常入库（原 6 张 0 行）。当前构建仍需单独修复 Reader 夹具后才能复现整目录结论。

**完成度速览**（本轮 `collect_commands.py` 实测）：

| 口径 | 总数 | 已实现 | 剩余 | 完成度 |
|---|---:|---:|---:|---:|
| eraTW 真在用（装载诊断命中过） | 32 | 21 | 11 | **65.6%** |
| 蛇版自改 42 名字（§8 清单） | 42 | 31 | 11 | **73.8%** |
| 登记 235 行（含 doc-only 零调用） | 235 | ok 179 | xfail 56 | 76.2% |

剩余 11 个是失败收集表中仍标为 `xfail` 的名字（8 个有真实调用、3 个 `in_scene=0`），
逐条见 §9。`ext_commands.tsv` 只记录筛查结果，不驱动可执行场景。

## 一、结论

| 结论 | 条数 | 含义 |
|---|---:|---|
| **未识别的指令**（解析期 `[parse warn]`） | 12 | 名字不在标识符表里，含 7 条尚未实装的设计稿命令 |
| **已登记·运行期忽略** | 3 | 被**前缀启发式**放行（`HTML_PRINT*`→`HTML_PRINT`、`TRYCALL*`→`CALL` 族），执行时报 `[未完成] 指令 … 在运行期被忽略` |
| 对照（应通过） | 3 | `PRINTL` 通过；`MAP_GET`/`DT_CELL_GET` 报参数/类型错误——证明探针本身有效 |
| **已识别**（执行通过或具体参数/类型报错） | 30 | 合成探针里其余名字全部被引擎接受：SQL 族、`MAP_*` 增强、渲染开关、`ROUND`、`UNCHECKED_*`、`GETPLATFORM` 等 |

（旧：未识别 42、误放行 3。48 个探针名字 = 12 未识别 + 3 误放行 + 30 已识别 + 3 对照，对照含在“被引擎接受”的意义上但单列成行。）**剩下的 12 个未识别里，5 个是蛇版在用命令
（`SETIMAGELAYER`、`SETIMAGELAYERL`、`TINPUTSNF`、`GETSOUNDORBGMINFO`、`GETANIMETIMER`），
7 个是设计稿未实装**（`TYPING_PRINT` 等）。

## 二、未识别的指令（12）

### 蛇版在用（4，2026-11-23 复测）

| 名字 | 形态 | 报错 |
|---|---|---|
| `TINPUTSNF` | 命令 | `未识别的指令: TINPUTSNF` |
| `TINPUTNF` | 命令 | `未识别的指令: TINPUTNF` |
| `GETANIMETIMER` | 表达式 | `未定义的函数 GETANIMETIMER` |
| `SEQUENCEINPUT` | 命令 | `未识别的指令: SEQUENCEINPUT` |

`SETIMAGELAYER` / `SETIMAGELAYERL`（QML 图层）、`GETSOUNDORBGMINFO`、`BGMCONTROL` 已在
HEAD 2ff0bbc1 转为**已识别**（语句/函数两形态均可），从本表移出；`SEQUENCEINPUT` 是
同一批复测里补充命中的。

### 设计稿·未实装（7）

`TYPING_PRINT`、`FADE_PRINT`、`LAYER_FADE`、`LAYER_BLINDS`、`SCREEN_FLASH`、`SCREEN_QUAKE`、`BGCOLOR_FADE`
——都是 `[parse warn] 未识别的指令`。按设计稿补文档之前，先补引擎。

### 已转为“已识别”的（旧 42 → 现 0，逐名核对）

`SQL_ESCAPE`、`SQL_P_EXECUTE_*`（3）、`SQL_CONNECT`、`SQL_DISCONNECT`、`SQL_EXECUTE_*`、`SQL_READER_*`、
`MAP_VALUES`、`MAP_MERGE`、`MAP_REMOVEIF`、`MAP_FINDKEY`、`MAP_TOSTRING`、`MAP_FROMSTRING`、
`SET_/GET_TEXT_DRAWING_MODE`、`SET_/GET_SKIA_QUALITY`、`STRICT_FONT_FALLBACK`、
`ROUND`、`UNCHECKED_ADD`、`UNCHECKED_MUL`、`GETPLATFORM` ——
现在探针结果不是 `执行通过` 就是具体的运行期报错（如 `SQL connection is not open: 0`、
`MAP_REMOVEIF 参数过少（需要至少 3 个，实得 2)`），即名字已登记进引擎。

## 三、唯一的三个“通过”是误放行

`AstBuilder::hasInstructionPrefix()`（`src/eraengine/GameData/ast/ast_builder.cpp:409`，由 `isKnownInstructionName()` 在 420 行调用）用前缀兜变体：

```cpp
static const char* kPrefixes[] = {"PRINT", "DEBUGPRINT", "HTML_PRINT",
                                  "CALL", "JUMP", "TRYCALL", "TRYJUMP", ...};
```

于是：

| 名字 | 放行原因 | 运行期实际 |
|---|---|---|
| `HTML_PRINTC` | 以 `HTML_PRINT` 开头 | `[未完成] 指令 HTML_PRINTC 在运行期被忽略` |
| `HTML_PRINTLC` | 同上 | 同上 |
| `TRYCALLSTR` | 以 `TRYCALL` 开头 | `[未完成] 指令 TRYCALLSTR 在运行期被忽略` |

三个名字在 `src/eraengine` 里**没有任何引用**（`rg -w` 为空），既非实现也非登记，
只是前缀匹配的副产品。筛查时若只看“有没有报未识别”，这三个会被当成“认得”——所以本表把它们单列。

## 四、方法

每个名字单独一次进程（避免一个运行期错误掩盖后面的名字）：

```erb
@SYSTEM_TITLE
#DIM L_PROBE
PRINTL "PROBE:BEGIN"
<命令形态>      SETIMAGELAYER 0, 0
<或表达式形态>  L_PROBE = MAP_MERGE(0, 0)
PRINTL "PROBE:OK"
QUIT
```

判定顺序（`screen_names.py` 里就是这五条正则）：

1. `未识别的指令: NAME` → 未识别
2. `未定义的函数 NAME` → 未识别（表达式形态走这条）
3. `[未完成] 指令 NAME 在运行期被忽略` → 已登记·运行期忽略
4. 打印了 `PROBE:OK` → 执行通过
5. 其余落到运行期报错（参数/类型），对未实现的名字不会出现

复现：

```bash
python3 test/data/扩展/screen_names.py \
    --cli ./build/src/eraengine/test_cli --example test/example
```

脚本会自己搭一个最小游戏目录（`CSV/` 取自 `test/example`，`ERB/MAIN.ERB` 每次重写），
`QT_QPA_PLATFORM=offscreen`，不依赖 GUI。整轮 48 次进程，约 3 秒（本机）。

## 五、这条筛法查不到什么

- **语义对不对**：`ROUND`/`UNCHECKED_ADD` 就算哪天实现了，本表也只能告诉你“不报未定义”。
- **参数形态**：探针统一用 `0, 0`，参数个数/类型错误会被当成“有实现”。对照组的
  `DT_CELL_GET`（`参数过少`）、`MAP_GET`（`赋值左值类型为 Int，右值为字符串`）就是这种噪音，
  它们恰好证明了探针在起作用——真实现对错误参数会**具体地**报错，未实现只会报“未定义”。
- **ERB 里根本没用到的名字**（如 `SQL_ESCAPE`、`MAP_VALUES`）：旧表算它们“在用”，
  实际只在注释里出现；引擎不认不影响运行，但补文档时优先级要按 [`空位.md`](空位.md) 的实际调用次数排。

## 六、在真实目录上跑一遍

合成探针只覆盖我挑出来的名字；真跑一遍 `ERB/` 全量才知道**它自己**会撞上什么。

```bash
QT_QPA_PLATFORM=offscreen ./build/src/eraengine/test_cli /tmp/logs/eratw-sub-modding \
    --frames 0 --no-stderr-debug > /tmp/eratw_screen.log 2>&1
```

历史运行约 70 秒，`exit=0`（装载成功，运行期中断）。当前构建在运行期遇到 Reader 夹具断言，退出 134：

| 项 | 值 | （旧） |
|---|---|---|
| 装载 | 4396 个 ERB 文件、**39247** 个变量、**告警 465 条** | 39286 变量、706 条 |
| 结局 | 历史验证曾到达标题菜单，运行期执行错误 0 条 | 当前构建因 Reader 夹具问题退出 134 |

这 465 条里跟扩展有关的是**三类、共 60 条**（其余约 405 条是赋值右值、`TOINT` 实参类型、
`IF/SIF` 操作数、`#DIM` 初始化、口上文本被解析成标识符等与本主题无关的旧账；
另有 27 条 `CONTINUE` 误用、8 条 `POWER` 浮点参数等游戏侧写法问题）：

**未识别/未定义/裸写：10 个名字 / 56 条**（去重口径；下表 hits 按
`collect_commands.py` 的匹配口径，含装载块与汇总清单的重复打印）

| 名字 | 形态 | hits | 首见 |
|---|---|---:|---|
| `GETSOUNDORBGMINFO` | cmd+func | 31 | `DLC/音乐补丁/音乐播放.ERB:469` |
| `TINPUTSNF` | cmd | 10 | `魔改内容/qol/qol_MAP.ERB:54` |
| `SETIMAGELAYERL` | cmd | 4 | `魔改内容/PRINT系/Flan_UI.ERB:167` |
| `GETANIMETIMER` | func | 3 | `キャラデータ/Chara_data_25_藍.ERB:268` |
| `BGMCONTROL` | cmd | 2 | `SHOP関連/TEST.ERB:200` |
| `TINPUTNF` | cmd | 2 | `TITLE.ERB:88` |
| `SEQUENCEINPUT` | cmd | 2 | `コマンド関連/USERCOM.ERB:177` |
| `ModelSet` / `Chat` | func | 各 1 | `DLC/AI对话补丁/对话调用.erb:35,36` |
| `ENABLE_INPUT_MACRO` / `DISABLE_INPUT_MACRO` | bare | 各 1 | `DLC/实用设置补丁/实用设置.ERB:823,825` |

（旧版装载探针。现在 `CALLSHARP` 可解析这些命令，执行仍需宿主提供方法，见 §9。）

**已登记但参数形态不一致：6 条**

| 名字 | 条 | 现象 |
|---|---:|---|
| `EXISTVAR` | 4 | `EXISTVAR 参数过多（最多 1 个，实得 2）`，首见 `ステータス表示関連/QOL_能力表示.ERB:300`；蛇版调用形疑似多带一个参数 |
| `INPUTS` | 2 | `INPUTS 参数过多（最多 1 个，实得 2） (INPUTS "UPDATE", 1)`，`魔改内容/qol/qol_MAP.ERB:716,942` |

**扩展注册冲突（新增类别，11 条）**：`[ext] 拒绝注册： "NAME" 已被其他扩展注册（first-wins）`
——`DT_CREATE`、`DT_CLEAR`、`DT_EXIST`、`DT_NOCASE`、`DT_RELEASE`、`DT_ROW_LENGTH`、
`DT_COLUMN_LENGTH`、`XML_DOCUMENT`、`XML_EXIST`、`XML_RELEASE`、`XML_TOSTR`。
这 11 个都是 EE 标准扩展名：新扩展注册路径把已有名字又注册了一遍，被 first-wins 规则拒绝。
功能不受影响（首次注册仍生效），但日志多 11 条噪音，且说明两处注册源需要去重。

**装载期的游戏侧噪音（非扩展问题）**：`[load] 重复的图片资源名` 共 854 条
（`resources/As06MARK-IV` 740、`resources/isaac` 100、`剧本自定义附件` 8、`MISC` 6），
全部是游戏自己的资源 CSV 里同一名字重复定义，引擎按“保留首次定义”处理。

### 运行期：SQL 链曾经断裂，现已修复

装载期不再有阻断（旧的 `无法解析的行: TEXT_BGC_OFF` 已经消失，`TEXT_BGC_*`/`BITMAP_CACHE_ENABLE`
均已实现）。这一节记录参数绑定修复的历史验证结果，并保留当前构建中的独立 Reader 夹具问题。

**故障复现（修复前）**：从仓库根目录以 `--frames 0` 全量跑真实目录，装载成功但运行期报
**1241 条** `datatype mismatch 无法获取行`，分布在 5 个 qol 文件：

| 文件:行 | 条数 | 语句 |
|---|---:|---|
| `魔改内容/qol/qol_graph_init.ERB:320` | 642 | `SQL_P_EXECUTE_NONQUERY … INSERT OR REPLACE INTO GRAPH_NODE_ATTR …` |
| `魔改内容/qol/qol_dish.ERB:139` | 350 | 同上，`QOL_DISH_DB` |
| `魔改内容/qol/qol_mushi.ERB:114` | 197 | 同上，`QOL_MUSHI_DB` |
| `魔改内容/qol/qol_fish.ERB:140` | 39 | 同上，`QOL_FISH_DB` |
| `魔改内容/qol/qol_wood.ERB:106` | 13 | 同上，`QOL_WOOD_DB` |

**根因（两处，均已修复）**：

1. **相对数据库路径**（旧 state=5 的原因，本次复测时已修复）：`Data Source=plugins/qol_data.db`
   现在按**游戏目录**解析并按需建库——从仓库根目录启动也能建出
   `/tmp/logs/eratw-sub-modding/plugins/qol_data.db`。旧文中「从仓库根目录启动则解析失败」
   不再成立。
2. **参数化绑定错位**（本次新发现）：`fork_sql.cpp` 的 `parameterArguments()` 按物理下标 `i=2`
   遍历 `Call.arguments`，但逗号在其中是**独立条目**（`argumentAt()` 的逻辑跳过才是正确口径），
   导致 SQL 文本本身被绑成 `@0`、参数整体左移一位。铁证是 `_meta` 表落库的一行：
   `key = "INSERT OR REPLACE INTO _meta (key, value) VALUES (@0, @1)"`、
   `value = "graph_schema_version"`（本应是 `key = "graph_schema_version"`）。
   而 `dish_id INTEGER PRIMARY KEY` 收到整段 SQL 文本即报 sqlite `datatype mismatch`
   （SQLITE_MISMATCH）——正是那 1241 条。

**修复**：`parameterArguments()` 改为先按逻辑下标跳过 `name(0)` 与 `sql(1)`，再收集参数。

**验证**：

```
# 最小探针（/tmp/sqlprobe2）：修复前 key=SQL文本、value="keyA"；修复后 key="keyA"、value="valA"
SQL_CONNECT "T1", "Data Source=probe.db"
SQL_P_EXECUTE_NONQUERY "T1", "INSERT OR REPLACE INTO t (k, v) VALUES (@0, @1)", "keyA", "valA"
→ sqlite3 probe.db "SELECT * FROM t;"  =>  keyA|valA

# 真实目录全量重跑：
qol_data.db 各表行数：QOL_DISH_DB 350、QOL_MUSHI_DB 197、QOL_WOOD_DB 13、
  QOL_FISH_DB 39、GRAPH_NODE_ATTR 642、GRAPH_EDGE 1555、QOL_ITEM_DB 339（修复前 6 张 0 行）
执行错误：1241 → 0；游戏停在标题菜单 `等待输入 [INPUT] 状态=Normal`
```

**修复后浮出的新噪音（非扩展问题，登记备查）**：

- `TRYCALLSTR`×4（`魔改内容/PRINT系/UI_Container_Framework.ERB:387,403,676,744`）、
  `TRYCCALLSTR`×2（`SHOP関連/TEST.ERB:13`）：SQL 修好后标题 UI 走的代码路径多了，
  懒加载解析到 CALLSTR 族站点——与 §8 蛇版自改清单一致（CALLSTR 族 6 名字仍是空位），
  `collect_commands.py` 下轮重跑时会把它们收进 `ext_commands.tsv`。
- `COMF483 ムシバトル.ERB` 的 `MUSHI_MAXBATTLE`/`MUSHI_MAXSELECT` 未声明：源头是
  `MUSHI_ERH.ERH:3-4` 的 `#DIM CONST MUSHI_MAXSELECT = 3,` **行尾逗号**本移植不认，
  整条声明失效——与扩展无关，属 §5「游戏侧写法问题」一类。

### 与合成探针的差

| 差 | 内容 |
|---|---|
| 真实目录**多**出来的 | `BGMCONTROL`、`SEQUENCEINPUT`、`TINPUTNF`、`ModelSet`/`Chat`、`ENABLE/DISABLE_INPUT_MACRO`——蛇版命令；合成探针已含其余 |
| 真实目录**少**掉的 | `MAP_MERGE`/`MAP_TOSTRING`/`MAP_REMOVEIF`/`MAP_FINDKEY`/`MAP_VALUES`/`MAP_FROMSTRING`：它们只出现在 `CN_GRAPHIC/_List.ERB` 的 **注释**里，引擎不解析注释——现在它们也都已实现 |
| 变体规则已覆盖 | `HTML_PRINTC`、`HTML_PRINTLC` 按 HTML_PRINT 族解析；`TRYCALLSTR` 不属于合法 TRYCALL 变体 |

一句话：**合成探针适合做“已知名字的确认”，真实目录才是“未知未知”的来源**。两者都要跑。

## 七、这个目录**使用**的扩展（实测）

“使用”＝ `ERB/` 里真的写了（非注释、非字符串）；“命中”列是**装载期诊断命中的行数**
（0 = 这个名字装载期一条都没报，也就是引擎认了它）；括号里的“调用”取自
[`空位.md`](空位.md) 的非注释计数口径（`rg -c "^[^;]*\bNAME\b"`，4396 文件）。

| 族 | 名字 | 命中 | 本移植状态 | 结论 |
|---|---|---:|---|---|
| EE 标准扩展 | `CHKVARDATA` `CHKGLOBALDATA` `FIND_VARDATA` `EXISTVAR` `SETVAR` `GETVAR` `GETVARS` `EXISTFILE` `GETMEMORYUSAGE` `CLEARMEMORY` `GETTEXTBOX` `SETTEXTBOX` `EXISTFUNCTION` `GETDOINGFUNCTION` `GETDISPLAYLINE` `SKIPLOG` `BINPUT` 族 | 0（`EXISTVAR` 另有 4 条参数形态告警） | **真实现** | 由 [`test/example_ext`](../../example_ext) 场景 1–2 覆盖 |
| EM/FORK 标准 | `MAP_*`（12 条）`XML_*`（12 条）`DT_*`（19 条）`ENUM*`（10 条）`ENUMFILES` | 0——另有 11 条 `[ext] 拒绝注册` 噪音 | **真实现**（`XML_GET` 的取值面除外，见 §9 注） | 场景 3–5 覆盖 |
| 蛇版 SQL 族 | `SQL_CONNECT` `SQL_DISCONNECT` `SQL_EXECUTE_NONQUERY` `SQL_EXECUTE_READER` `SQL_EXECUTE_SCALAR_*` `SQL_READER_*` `SQL_P_EXECUTE_*` `SQL_IMPORT_*` `SQL_EXPORT_*` `SQL_ESCAPE` | **0——全部登记成功** | **已实现**（`fork_sql.cpp` + `sql_provider.cpp`，含参数化绑定） | 历史验证中 7 张 qol 表正常入库，当前整目录验证受 Reader 夹具阻塞，见 §6 |
| 蛇版 HTML 制表 | `HTML_PRINTC` `HTML_PRINTLC` | 0——合法变体规则已识别 | **已进入 HTML_PRINT 解析路径**（调用 5 处） | §9 |
| 蛇版图像 | `SETIMAGELAYERL`（`SETIMAGELAYER` 零实调用） | 0 | **已实现**（QML 图层：视口定位/行锚定/滚动跟随/透明度/色矩阵） | 场景 11 |
| 蛇版渲染开关 | `BITMAP_CACHE_ENABLE` `TEXT_BGC_ON` `TEXT_BGC_OFF` | 0 | **已实现**（`fork_sk.cpp`） | 旧首屏杀手 `TEXT_BGC_OFF` 已消除 |
| 蛇版渲染开关 | `BGMCONTROL` | 0 | **已实现**（语句/`{BGMCONTROL(...)}` 两形态，返回 1 / -2） | — |
| 蛇版渲染开关 | `SEQUENCEINPUT` | 2 | **空位** | §9 |
| 蛇版输入 | `TINPUTNF` `TINPUTSNF` | 12 | **空位** | §9 |
| 蛇版音频/动画查询 | `GETSOUNDORBGMINFO` | 0 | **已实现**（语句/函数两形态，`GETSOUNDORBGMINFO(0,5)=100`） | — |
| 蛇版音频/动画查询 | `GETANIMETIMER` | 3 | **空位** | §9 |
| EM 基线但本移植原缺 | `UNCHECKED_MUL` `UNCHECKED_ADD` `ROUND` `GETPLATFORM` | 0 | **已实现** | — |
| `CALLSHARP` 方法名 | `ModelSet` `Chat` | 旧装载命中 2 | **缺少宿主方法** | §9 |

> `MAP_*` 增强（`MAP_VALUES`/`MAP_MERGE`/…）在本目录**零实调用**（只在注释里出现），
> 别把它算进“使用”。

## 八、这个目录**加入**的扩展（蛇版自改）

依据目录内的 `魔改版更新记录文档/画蛇又添足版自改emuera相关说明.txt`（逐条带日期），
“加入”＝ 蛇版 fork 自己在 EmueraEE 之上**新增**的东西。共 42 个名字 + 3 组 HTML 属性扩展。
**2026-11-23 复测进度（HEAD 2ff0bbc1）**：42 个名字里已实现 **35 个**（SQL 族 21 = 2026-04-18 的 16 +
参数化绑定/转义 5、MAP 增强 6、渲染开关 4、`EVAL` 族 2、`GETSOUNDORBGMINFO`/`BGMCONTROL`），
剩 **7 个未实现**（`CALLSTR` 族 6、`SPRITEANIMEFRAME`）；`HTML_PRINTC`/`HTML_PRINTLC` 已走
HTML_PRINT 解析路径，像素对齐仍未齐。
零实调用的 `MAP_*` 增强虽已实现，在本目录没有调用点，只能靠合成探针确认。

| 日期 | 加入内容 | 名字 | 本移植 |
|---|---|---|---|
| 2026-04-13 | 动态执行命令式函数语句 | `CALLSTR` `JUMPSTR` `TRYCALLSTR` `TRYJUMPSTR` `TRYCCALLSTR` `TRYCJUMPSTR` | 空位（字符串动态调用族未实现，按合法 TRYCALL 变体规则拒绝） |
| 2026-04-16 | 动态求值 | `EVAL` `EVALS`（+`EVALF`） | **已实现**（`{EVAL("1+1")}` 无诊断） |
| 2026-04-18 | SQL 数据库操作（15 条） | `SQL_CONNECT` … `SQL_IMPORT_XML_CUSTOM` | **已实现**（参数化绑定错位于 2026-11-21 修复） |
| 2026-04-21 | 动画帧查询 | `SPRITEANIMEFRAME` | 空位 |
| 2026-04-23 | 文本绘制模式 / Skia 质量 | `SET_TEXT_DRAWING_MODE` `GET_TEXT_DRAWING_MODE` `SET_SKIA_QUALITY` `GET_SKIA_QUALITY` | **已实现** |
| 2026-04-25 | `<font>` 新增 `size` 属性（px 后缀、嵌套继承） | —（标签属性） | 空位：本移植 `print_template.cpp` 不认 `size` |
| 2026-04-23 | `<font>` 新增 `render` / `edging` / `hinting` | —（标签属性） | 空位 |
| 2026-04-26 | 像素制表 | `HTML_PRINTC` `HTML_PRINTLC` | 已进入 HTML_PRINT 解析路径，像素对齐渲染仍待补齐 |
| 2026-04-26 | SQL 参数化绑定 + 转义 | `SQL_ESCAPE` `SQL_P_EXECUTE_*`（4） | **已实现** |
| 2026-04-26 | MAP 增强（`KEY_*`/`VAL_*` 条件删除、查找、序列化） | `MAP_VALUES` `MAP_MERGE` `MAP_REMOVEIF` `MAP_FINDKEY` `MAP_TOSTRING` `MAP_FROMSTRING` | **已实现**（本目录零实调用） |

三组**只改语义、不加名字**的改动（本移植无从对照，记在
[`变化的命令与表达式.md`](变化的命令与表达式.md) C 类）：彩色文字渲染偏细修复、
`div` 换行丢字体回退、`div` 按钮高亮延迟重构。

## 九、未实现清单（test_cli 实测，按命中排序）

“首见”是装载告警里第一次命中的位置（相对 `ERB/`）；“现状”来自失败收集表中的登记状态。
`xfail` 表示当前筛查仍未实现，`in_scene=0` 表示脚本里没有可执行调用。失败收集表由
`collect_commands.py` 跑 `test_cli` 生成，不参与 `example_ext` 的运行期判定：

**2026-11-23 复测（HEAD 2ff0bbc1）**：4 个名字在场景 6 的装载期仍报「未识别」并在运行期
打印 `[未完成] … 在运行期被忽略`；4 个 `in_scene=0` 的名字只能单独探针验证。

| 条 | 形态 | 名字 | 首见 | 现状 / 实测 |
|---:|---|---|---|---|
| 10 | 指令 | `TINPUTSNF` | `魔改内容/qol/qol_MAP.ERB:54` | xfail：`[parse warn] 未识别的指令: TINPUTSNF`，场景 6 运行期忽略 |
| 3 | 函数 | `GETANIMETIMER` | `キャラデータ/Chara_data_25_藍.ERB:268` | xfail：`[parse error] 未定义的函数 GETANIMETIMER` |
| 2 | 指令 | `TINPUTNF` | `TITLE.ERB:88` | xfail：同上，运行期忽略 |
| 2 | 指令 | `SEQUENCEINPUT` | `コマンド関連/USERCOM.ERB:177` | xfail：同上，运行期忽略 |
| 各 1（旧装载命中） | `CALLSHARP` 方法名 | `ModelSet` / `Chat` | `DLC/AI对话补丁/对话调用.erb:35,36` | xfail（`in_scene=0`）：探针 `CALLSHARP ModelSet("a")` → 运行期 `No native method ModelSet found`，脚本继续；缺宿主注册 |
| 1 | 指令 | `DISABLE_INPUT_MACRO` | `DLC/实用设置补丁/实用设置.ERB:823` | xfail（`in_scene=0`）：裸写 → `[parse error] 无法解析的行: DISABLE_INPUT_MACRO` |
| 1 | 指令 | `ENABLE_INPUT_MACRO` | `DLC/实用设置补丁/实用设置.ERB:825` | xfail（`in_scene=0`）：同上 |

合计 **8 个名字 → 全部 xfail**，其中 4 个 `in_scene=1`、4 个 `in_scene=0`。
（已实现的 `SETIMAGELAYER`/`SETIMAGELAYERL`/`GETSOUNDORBGMINFO`/`BGMCONTROL`/
`SQL_*` 等名字随 `collect_commands.py` 重跑自然掉出表格——认得的名字不进表，
由 `test/example_ext` 的 ERB 场景直接断言语义。）

另有 **12 个 `in_scene=0` 的文档名字**同样 `xfail`，只在逐名文档与场景缺口表里出现
（eratw 零调用，场景 6 不调用 ⇒ 结算 `[SKIP]`）：

| 族 | 名字 | 实测（HEAD 2ff0bbc1） |
|---|---|---|
| 字符串动态调用 | `CALLSTR` `JUMPSTR` `TRYCALLSTR` `TRYJUMPSTR` `TRYCCALLSTR` `TRYCJUMPSTR` | `[parse warn] 未识别的指令` + 运行期 `[未完成] … 被忽略`（不跳转/不调用） |
| `G_POLYGON` | `G_POLYGON_POINT_ADD` `G_POLYGON_POINT_CLEAR` `G_POLYGON_DRAW` `G_POLYGON_FILL` | 命令形 `未识别的指令`、函数形 `未定义的函数`，整段作废 |
| 精灵 | `SPRITECREATEFROMFILE` | 同上（命令/函数两形态都丢行） |
| 反射 | `GETMETHF` | 仅 `GETMETH`/`GETMETHS` 已登记，`GETMETHF` 仍缺 |

不在这两张表里、但同样未实装的是**设计稿命令 7 条**
（`TYPING_PRINT`、`FADE_PRINT`、`LAYER_FADE`、`LAYER_BLINDS`、`SCREEN_FLASH`、`SCREEN_QUAKE`、
`BGCOLOR_FADE`）与 `SPRITEANIMEFRAME`——探针均是 `[parse warn] 未识别的指令` + 运行期忽略；
它们没有文档页，所以也不进 `ext_commands.tsv`。以上合计 **28 个名字未实现**
（8 登记 + 12 文档登记 + 8 设计稿/无文档）。

`2026-11-21` 旧表是 11 个名字；其中 `SETIMAGELAYER`/`SETIMAGELAYERL`/`GETSOUNDORBGMINFO`/
`BGMCONTROL` 已在之后实现，`TINPUTNF`/`SEQUENCEINPUT` 保留，`ModelSet`/`Chat` 的两条
原因从「方法调用语法未实现」更正为「缺少宿主方法」。
清单落在 [`ext_commands.tsv`](../../%E6%89%A9%E5%B1%95/ext_commands.tsv)，由
[`collect_commands.py`](../../%E6%89%A9%E5%B1%95/collect_commands.py) 生成。可执行扩展调用单独登记在
[`ext_calls.tsv`](../../%E6%89%A9%E5%B1%95/ext_calls.tsv)，由 `gen_ext_scene.py` 生成场景 6。
`check_ext_commands.py` 只运行场景并检查退出码、ALL PASS 标记和 `[FAIL]` 行，不读取
`ext_commands.tsv`。

`CALLSHARP` 支持命令语法。可信 C++ 宿主可用 `registerCallSharpMethod` 向当前引擎实例注册回调。
本移植不加载托管 DLL，未注册的方法在运行期报错并附脚本位置。

场景 10 通过实际返回的 Reader ID 验证 SQL 查询，并覆盖整数与浮点变量的绑定、显式空串和省略参数。

### §9 注：两处「名字有了、行为没齐」的扩展

场景 4 落地时逐条试出来的，**不是**未识别，但也**不能**算真实现：

| 名字 | 现象 | 影响 |
|---|---|---|
| `XML_GET` | 返回命中**个数**正确（`XML_GET(1,"/r/a")` → 1），但命中值不写 `RESULTS`、也不写输出数组（`RESULT:0` / 数组元素始终是空串占位 `----`） | 取值只能绕 `XML_TOSTR` + 自己解析；`test/example_ext` 场景 4 只断言个数与 `XML_TOSTR` |
| `XML_SET`（多命中） | 返回 2，但两个节点都没改（单命中正常） | 多节点批量写入未实现，文档里 `setall` 参数暂无意义 |

## 十、登记去处与复跑命令

| 去处 | 内容 |
|---|---|
| [`空位.md`](空位.md) | 每个族的**优先级**与文档补写计划（P1 SQL 已落地，剩余按命中重排） |
| [`变化的命令与表达式.md`](变化的命令与表达式.md) | A/B/C/D 四类差异（蛇版自增 / 基线外来源未定 / 语义变化 / 设计稿未实装） |
| `test/example_ext/`（[README](../../example_ext/README.md)） | **可执行的**扩展场景：EE + FORK 真实现逐条断言；场景 6 的调用来自 `ext_calls.tsv`，失败收集结果保存在 `ext_commands.tsv` |
| 本文件 | 筛查方法、未实现清单、实测数字 |

复跑（改了 `src/eraengine` 的扩展表或 `ERB/` 目录之后）：

```bash
# 0. 先构建（test_cli 是被测对象）
cmake --build build --target test_cli

# 1. 合成探针：已知名字的“认不认识”（3 秒，逐名给依据）
python3 test/data/扩展/screen_names.py --cli ./build/src/eraengine/test_cli --example test/example

# 2. 真实目录：未知未知（约 70 秒；从游戏目录启动可验证相对 DB 路径）
QT_QPA_PLATFORM=offscreen ./build/src/eraengine/test_cli /tmp/logs/eratw-sub-modding \
    --frames 0 --no-stderr-debug > /tmp/eratw_screen.log 2>&1

# 3. 重新收集失败资料（改过 src/eraengine 的扩展表之后）：
python3 test/扩展/collect_commands.py --cli ./build/src/eraengine/test_cli \
    --game /tmp/logs/eratw-sub-modding --out test/扩展/ext_commands.tsv

# 4. 修改可执行调用后，重新生成场景 6：
python3 test/扩展/gen_ext_scene.py

# 5. 扩展场景：运行期语义验证
./build/src/eraengine/test_unified --only example_ext
#    checker 只检查 test_cli 退出码、ALL PASS 标记和 [FAIL] 行
```
