# test_cli 筛查：哪些名字这个引擎根本不认

用 `build/src/eraengine/test_cli` 把 [`变化的命令与表达式.md`](变化的命令与表达式.md) 里的 45 个名字
逐个喂进引擎，看它到底认不认。**这一步只回答“认不认识”，不回答“对不对”**——
eraTW 蛇版的语义在本仓没有任何实现可对照。

> **2026-11-21 复测**：`src/eraengine/GameProc/fork_sql.cpp`、`fork_sk.cpp` 等新注册路径落地后，
> 状态发生了大规模翻转——原 42 个未识别名字只剩 12 个，真实目录告警从 706 降到 465，
> `ext_commands.tsv` 从 43 个名字缩到 11 个。本文按**当前实测**重写，旧数字以
> 「（旧：…）」括注对照；方法（§4）、局限（§5）与蛇版自改清单（§8，历史依据）保持不变。

**完成度速览**（本轮 `collect_commands.py` 实测）：

| 口径 | 总数 | 已实现 | 剩余 | 完成度 |
|---|---:|---:|---:|---:|
| eraTW 真在用（装载诊断命中过） | 32 | 21 | 11 | **65.6%** |
| 蛇版自改 42 名字（§8 清单） | 42 | 31 | 11 | **73.8%** |
| 登记 235 行（含 doc-only 零调用） | 235 | ok 179 | xfail 56 | 76.2% |

剩余 11 个全是 `ext_commands.tsv` 里仍 `xfail` 的名字（8 个在场景里可调、3 个 `in_scene=0`），
逐条见 §9。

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

### 蛇版在用（5）

| 名字 | 形态 | 报错 |
|---|---|---|
| `SETIMAGELAYER` | 命令 | `未识别的指令: SETIMAGELAYER` |
| `SETIMAGELAYERL` | 命令 | `未识别的指令: SETIMAGELAYERL` |
| `TINPUTSNF` | 命令 | `未识别的指令: TINPUTSNF` |
| `GETSOUNDORBGMINFO` | 表达式 | `未定义的函数 GETSOUNDORBGMINFO` |
| `GETANIMETIMER` | 表达式 | `未定义的函数 GETANIMETIMER` |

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

约 70 秒，`exit=0`（装载成功，运行期中断）：

| 项 | 值 | （旧） |
|---|---|---|
| 装载 | 4396 个 ERB 文件、**39247** 个变量、**告警 465 条** | 39286 变量、706 条 |
| 结局 | 运行期中断 `state=5`，**到不了标题菜单** | 同（旧断在装载首屏 `TEXT_BGC_OFF`） |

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

（`ModelSet`/`Chat` 是 `CALLSHARP ModelSet(…)` 的方法名，缺的是**语法**不是名字，见 §9 末尾。）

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

### 运行期：SQL 链失败导致 `state=5`

装载期不再有阻断（旧的 `无法解析的行: TEXT_BGC_OFF` 已经消失，`TEXT_BGC_*`/`BITMAP_CACHE_ENABLE`
均已实现）。运行期现在断在 SQL 链上：

```
[EraEngine] 执行错误: ERB/魔改内容/qol/qol_item.ERB:64:1: unable to open database file 打开数据库时出错
    SQL_CONNECT "QOL_DISH_DB", "Data Source=plugins/qol_data.db"
[EraEngine] 执行错误: ERB/魔改内容/qol/qol_item.ERB:65:1: SQL connection is not open: QOL_DISH_DB
    ... (65/66 行 SQL_EXECUTE_NONQUERY，67 行 SQL_P_EXECUTE_SCALAR_STRING，共 5 条)
[era.error] ... qol_item.ERB:67:1: ... SQL connection is not open: QOL_DISH_DB
[EraEngine] execution finished, state= 5
```

`plugins/qol_data.db` 在游戏目录里**不存在**（`plugins/` 只有 `img_index.db`、`portrait_map.db`、
`qol_card.db`）。游戏 ERB 的意图是让 `SQL_CONNECT` 按需建库；实测以**游戏目录为进程 CWD**
启动时建库成功（`/tmp/sqlprobe` 最小探针：相对/绝对路径都能建库、建表、读写，
`SELECT` 取回插入值），从仓库根目录启动则相对路径 `plugins/…` 解析失败。
即：SQL 族本身能用，但相对数据库路径按进程 CWD 解析，宿主/启动目录不对就会整条链失败。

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
| 蛇版 SQL 族 | `SQL_CONNECT` `SQL_DISCONNECT` `SQL_EXECUTE_NONQUERY` `SQL_EXECUTE_READER` `SQL_EXECUTE_SCALAR_*` `SQL_READER_*` `SQL_P_EXECUTE_*` `SQL_IMPORT_*` `SQL_EXPORT_*` `SQL_ESCAPE` | **0——全部登记成功** | **已实现**（`fork_sql.cpp` + `sql_provider.cpp`） | 剩下的只是运行期 `plugins/qol_data.db` 建库路径问题，见 §6 |
| 蛇版 HTML 制表 | `HTML_PRINTC` `HTML_PRINTLC` | 0——合法变体规则已识别 | **已进入 HTML_PRINT 解析路径**（调用 5 处） | §9 |
| 蛇版图像 | `SETIMAGELAYERL`（`SETIMAGELAYER` 零实调用） | 4（调用 12） | **空位** | §9 |
| 蛇版渲染开关 | `BITMAP_CACHE_ENABLE` `TEXT_BGC_ON` `TEXT_BGC_OFF` | 0 | **已实现**（`fork_sk.cpp`） | 旧首屏杀手 `TEXT_BGC_OFF` 已消除 |
| 蛇版渲染开关 | `BGMCONTROL` `SEQUENCEINPUT` | 3 | **空位** | §9 |
| 蛇版输入 | `TINPUTNF` `TINPUTSNF` | 12 | **空位** | §9 |
| 蛇版音频/动画查询 | `GETSOUNDORBGMINFO` `GETANIMETIMER` | 34 | **空位** | §9 |
| EM 基线但本移植原缺 | `UNCHECKED_MUL` `UNCHECKED_ADD` `ROUND` `GETPLATFORM` | 0 | **已实现** | — |
| `CALLSHARP` 方法名 | `ModelSet` `Chat` | 2 | **语法不支持**（命令名有、式中函数语法没有） | §9 末尾 |

> `MAP_*` 增强（`MAP_VALUES`/`MAP_MERGE`/…）在本目录**零实调用**（只在注释里出现），
> 别把它算进“使用”。

## 八、这个目录**加入**的扩展（蛇版自改）

依据目录内的 `魔改版更新记录文档/画蛇又添足版自改emuera相关说明.txt`（逐条带日期），
“加入”＝ 蛇版 fork 自己在 EmueraEE 之上**新增**的东西。共 42 个名字 + 3 组 HTML 属性扩展。
**2026-11-21 复测进度**：42 个名字里已实现 **31 个**（SQL 族 21 = 2026-04-18 的 16 +
参数化绑定/转义 5、MAP 增强 6、渲染开关 4），剩 11 个未实现
（`CALLSTR` 族 6、`EVAL` 族 2、`SPRITEANIMEFRAME`、`HTML_PRINTC`/`HTML_PRINTLC`）。
零实调用的 `MAP_*` 增强虽已实现，在本目录没有调用点，只能靠合成探针确认。

| 日期 | 加入内容 | 名字 | 本移植 |
|---|---|---|---|
| 2026-04-13 | 动态执行命令式函数语句 | `CALLSTR` `JUMPSTR` `TRYCALLSTR` `TRYJUMPSTR` `TRYCCALLSTR` `TRYCJUMPSTR` | 空位（字符串动态调用族未实现，按合法 TRYCALL 变体规则拒绝） |
| 2026-04-16 | 动态求值 | `EVAL` `EVALS` | 空位 |
| 2026-04-18 | SQL 数据库操作（15 条） | `SQL_CONNECT` … `SQL_IMPORT_XML_CUSTOM` | **已实现**（运行期仅剩建库路径问题） |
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

“首见”是装载告警里第一次命中的位置（相对 `ERB/`）；“现状”是它在
[`test/扩展/ext_commands.tsv`](../../%E6%89%A9%E5%B1%95/ext_commands.tsv) 里的登记状态
（`xfail` = 未实现，`test_unified --only example_ext` 会给它打 `[XFAIL]`；`in_scene=0` = 脚本里调不到、
只登记）。这张表就是由 `collect_commands.py` 跑 `test_cli` 生成的：

| 条 | 形态 | 名字 | 首见 | 现状 |
|---:|---|---|---|---|
| 31 | 指令+函数 | `GETSOUNDORBGMINFO` | `DLC/音乐补丁/音乐播放.ERB:469` | xfail |
| 10 | 指令 | `TINPUTSNF` | `魔改内容/qol/qol_MAP.ERB:54` | xfail |
| 4 | 指令 | `SETIMAGELAYERL` | `魔改内容/PRINT系/Flan_UI.ERB:167` | xfail |
| 3 | 函数 | `GETANIMETIMER` | `キャラデータ/Chara_data_25_藍.ERB:268` | xfail |
| 2 | 指令 | `BGMCONTROL` | `SHOP関連/TEST.ERB:200` | xfail |
| 2 | 指令 | `TINPUTNF` | `TITLE.ERB:88` | xfail |
| 2 | 指令 | `SEQUENCEINPUT` | `コマンド関連/USERCOM.ERB:177` | xfail |
| 1 | 函数 | `ModelSet` / `Chat` | `DLC/AI对话补丁/对话调用.erb:35,36` | xfail（in_scene=0：缺 `CALLSHARP` 语法） |
| 1 | 指令 | `DISABLE_INPUT_MACRO` | `DLC/实用设置补丁/实用设置.ERB:823` | xfail（in_scene=0：裸写无法解析） |
| 1 | 指令 | `ENABLE_INPUT_MACRO` | `DLC/实用设置补丁/实用设置.ERB:825` | xfail（in_scene=0：裸写无法解析） |

合计 **11 个名字 → 全部 xfail**，其中 8 个 `in_scene=1`、3 个 `in_scene=0`。
（旧：43 个名字 → xfail 38、in_scene=0 的 5 个；已实现的 32-11=21 个名字随 `collect_commands.py`
重跑自然掉出表格——认得的名字不进表，由 `test/example_ext` 的 ERB 场景直接断言语义。）
清单落在 [`ext_commands.tsv`](../../%E6%89%A9%E5%B1%95/ext_commands.tsv)，由
[`collect_commands.py`](../../%E6%89%A9%E5%B1%95/collect_commands.py) 生成；
`test_unified --only example_ext` 每跑一次就把在场景里的 8 个名字调一遍，未实现的打 `[XFAIL]`，
哪天实现了则打 `[XPASS]` **并判失败**，逼着把 `status` 改成 `ok`。

> **记账漂移警告（本次复测发现）**：因为 21 个名字一夜之间从“未实现”变成“已实现”，
> `test_unified --only example_ext` 目前 **FAIL**，原因是**资料漂移**而非引擎问题：
> 13 篇 `ext_式中函数_*.md` 变成孤儿文档（SQL/ROUND/GETPLATFORM/UNCHECKED_* 等）；
> 3 篇 `ext_命令_{BGMCONTROL,SEQUENCEINPUT,TINPUTNF}.md` 的 hits 字段过期（1 → 2）；
> `gen_ext_docs.py` / `gen_ext_scene.py` 拒绝生成（`SQL_CONNECT` 已不在 tsv）；
> `sk_docs.tsv` 与文档源不再一致。修法见 §10 第 3、4 条。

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
| `test/example_ext/`（[README](../../example_ext/README.md)） | **可执行的**扩展场景：EE + FORK 真实现逐条断言；蛇版命令清单收在 `ext_commands.tsv`，未实现标 `xfail`，每个名字另有逐篇 `ext_*` 文档 |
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

# 3. 重新收集清单（改过 src/eraengine 的扩展表之后）：
python3 test/扩展/collect_commands.py --cli ./build/src/eraengine/test_cli \
    --game /tmp/logs/eratw-sub-modding --out test/扩展/ext_commands.tsv
#    收掉已实现名字后，还要把孤儿文档/场景同步掉（不然 example_ext 结算 FAIL）：
python3 test/扩展/gen_ext_docs.py        # 重渲染逐篇 ext_*.md（删掉已不在 tsv 的）
python3 test/扩展/gen_ext_scene.py       # 重渲染场景 6（ERB/06_ERATW_COMMANDS.ERB）

# 4. 扩展场景：真实现语义 + 命令清单 xfail 结算（进 ctest）
./build/src/eraengine/test_unified --only example_ext
#    未实现的名字打 [XFAIL]；实现了打 [XPASS] 并判失败，逼着摘掉 xfail
```
