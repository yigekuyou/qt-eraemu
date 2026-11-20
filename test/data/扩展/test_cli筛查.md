# test_cli 筛查：哪些名字这个引擎根本不认

用 `build/src/eraengine/test_cli` 把 [`变化的命令与表达式.md`](变化的命令与表达式.md) 里的 45 个名字
逐个喂进引擎，看它到底认不认。**这一步只回答“认不认识”，不回答“对不对”**——
eraTW 蛇版的语义在本仓没有任何实现可对照。

## 一、结论

| 结论 | 条数 | 含义 |
|---|---:|---|
| **未识别的指令**（解析期 `[parse warn]`） | 42 | 名字压根不在标识符表里，含 7 条尚未实装的设计稿命令 |
| **已登记·运行期忽略** | 3 | 被**前缀启发式**放行（`HTML_PRINT*`→`HTML_PRINT`、`TRYCALL*`→`CALL` 族），执行时报 `[未完成] 指令 … 在运行期被忽略` |
| 对照（应通过） | 3 | `PRINTL` 通过；`MAP_GET`/`DT_CELL_GET` 报参数/类型错误——证明探针本身有效 |

42/45 不认，这就是当前移植侧的真实状态：`SQL_*`、`MAP_*` 增强、`SETIMAGELAYER*`、渲染开关、
`TINPUTSNF`、`GETSOUNDORBGMINFO` 一类全都不存在。**唯一“过了一关”的三个是误放行，不是实现。**

## 二、未识别的指令（42）

### 蛇版自述新增（18）

| 名字 | 形态 | 报错 |
|---|---|---|
| `SQL_ESCAPE` | 命令 | `未识别的指令: SQL_ESCAPE` |
| `SQL_P_EXECUTE_NONQUERY` | 命令 | `未识别的指令: SQL_P_EXECUTE_NONQUERY` |
| `SQL_P_EXECUTE_SCALAR_LONG` | 表达式 | `未定义的函数 SQL_P_EXECUTE_SCALAR_LONG` |
| `SQL_P_EXECUTE_SCALAR_STRING` | 表达式 | `未定义的函数 SQL_P_EXECUTE_SCALAR_STRING` |
| `SQL_P_EXECUTE_READER` | 表达式 | `未定义的函数 SQL_P_EXECUTE_READER` |
| `MAP_VALUES` | 表达式 | `未定义的函数 MAP_VALUES` |
| `MAP_MERGE` | 表达式 | `未定义的函数 MAP_MERGE` |
| `MAP_REMOVEIF` | 表达式 | `未定义的函数 MAP_REMOVEIF` |
| `MAP_FINDKEY` | 表达式 | `未定义的函数 MAP_FINDKEY` |
| `MAP_TOSTRING` | 表达式 | `未定义的函数 MAP_TOSTRING` |
| `MAP_FROMSTRING` | 表达式 | `未定义的函数 MAP_FROMSTRING` |
| `SET_TEXT_DRAWING_MODE` | 命令 | `未识别的指令: SET_TEXT_DRAWING_MODE` |
| `GET_TEXT_DRAWING_MODE` | 表达式 | `未定义的函数 GET_TEXT_DRAWING_MODE` |
| `SET_SKIA_QUALITY` | 命令 | `未识别的指令: SET_SKIA_QUALITY` |
| `GET_SKIA_QUALITY` | 表达式 | `未定义的函数 GET_SKIA_QUALITY` |
| `STRICT_FONT_FALLBACK` | 命令 | `未识别的指令: STRICT_FONT_FALLBACK` |
| `SETIMAGELAYER` | 命令 | `未识别的指令: SETIMAGELAYER` |
| `SETIMAGELAYERL` | 命令 | `未识别的指令: SETIMAGELAYERL` |

### 基线外·来源未定（17）

| 名字 | 形态 | 报错 |
|---|---|---|
| `SQL_CONNECT` | 命令 | `未识别的指令: SQL_CONNECT` |
| `SQL_EXECUTE_NONQUERY` | 命令 | `未识别的指令: SQL_EXECUTE_NONQUERY` |
| `SQL_READER_CLOSE` | 命令 | `未识别的指令: SQL_READER_CLOSE` |
| `SQL_EXECUTE_SCALAR_LONG` | 表达式 | `未定义的函数 SQL_EXECUTE_SCALAR_LONG` |
| `SQL_EXECUTE_SCALAR_STRING` | 表达式 | `未定义的函数 SQL_EXECUTE_SCALAR_STRING` |
| `SQL_EXECUTE_READER` | 表达式 | `未定义的函数 SQL_EXECUTE_READER` |
| `SQL_READER_GET_LONG` | 表达式 | `未定义的函数 SQL_READER_GET_LONG` |
| `SQL_READER_GET_STRING` | 表达式 | `未定义的函数 SQL_READER_GET_STRING` |
| `SQL_READER_READ` | 表达式 | `未定义的函数 SQL_READER_READ` |
| `SQL_READER_ISNULL` | 表达式 | `未定义的函数 SQL_READER_ISNULL` |
| `TINPUTSNF` | 命令 | `未识别的指令: TINPUTSNF` |
| `GETSOUNDORBGMINFO` | 表达式 | `未定义的函数 GETSOUNDORBGMINFO` |
| `GETANIMETIMER` | 表达式 | `未定义的函数 GETANIMETIMER` |
| `ROUND` | 表达式 | `未定义的函数 ROUND` |
| `UNCHECKED_ADD` | 表达式 | `未定义的函数 UNCHECKED_ADD` |
| `UNCHECKED_MUL` | 表达式 | `未定义的函数 UNCHECKED_MUL` |
| `GETPLATFORM` | 表达式 | `未定义的函数 GETPLATFORM` |

### 设计稿·未实装（7，全部未识别）

`TYPING_PRINT`、`FADE_PRINT`、`LAYER_FADE`、`LAYER_BLINDS`、`SCREEN_FLASH`、`SCREEN_QUAKE`、`BGCOLOR_FADE`
——都是 `[parse warn] 未识别的指令`。按设计稿补文档之前，先补引擎。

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
- **ERB 里根本没用到的名字**（如 `SQL_ESCAPE`、`MAP_VALUES`）：42 条里有 2 条属于这种，
  引擎不认不影响运行，但补文档时优先级要按 [`空位.md`](空位.md) 的实际调用次数排。
## 六、在真实目录上跑一遍

合成探针只覆盖我挑出来的名字；真跑一遍 `ERB/` 全量才知道**它自己**会撞上什么。

```bash
QT_QPA_PLATFORM=offscreen ./build/src/eraengine/test_cli /tmp/logs/eratw-sub-modding \
    --frames 0 --no-stderr-debug > /tmp/eratw_screen.log 2>&1
```

70 秒，`exit=0`（装载成功，运行期中断）：

| 项 | 值 |
|---|---|
| 装载 | 4396 个 ERB 文件、39286 个变量、**告警 706 条** |
| 诊断级别 | 554 条 `[parse error]` / 176 条 `[parse warn]`（同一行会在装载块与汇总清单各打一次） |
| 首屏 | 直接出错：`ERB/魔改内容/QOL_IMAGE.ERB:2539:1：无法解析的行: TEXT_BGC_OFF` |
| 结局 | `execution finished, state=5`，到不了标题菜单 |

这 706 条里跟扩展有关的是**两类、共 496 条**（其余 210 条是赋值右值、`TOINT` 实参类型、
`IF/SIF` 操作数、`DT_COLUMN_OPTIONS` 选项等与本主题无关的旧账）：

**未识别的指令：13 个名字 / 155 条**（条数 = 命中的行数，不等于调用次数）

| 名字 | 条 | | 名字 | 条 |
|---|---:|---|---|---:|
| `SQL_EXECUTE_NONQUERY` | 59 | | `SETIMAGELAYERL` | 4 |
| `SQL_READER_CLOSE` | 29 | | `TINPUTSNF` | 10 |
| `SQL_P_EXECUTE_NONQUERY` | 21 | | `BITMAP_CACHE_ENABLE` | 8 |
| `SQL_CONNECT` | 12 | | `GETSOUNDORBGMINFO` | 4 |
| `TEXT_BGC_ON` | 3 | | `SQL_IMPORT_MAP_XML` | 2 |
| `TEXT_BGC_OFF` / `TINPUTNF` / `SEQUENCEINPUT` / `BGMCONTROL` | 各 1 | | | |

（`TEXT_BGC_OFF` 在表里只有 1 条，是因为它同时是**装不进去**的那一条：裸写无参数 →
`无法解析的行` 是 `[parse error]`，见 §8.2。）

**未定义的函数：17 个名字 / 341 条**

`SQL_READER_GET_LONG` 74、`SQL_P_EXECUTE_SCALAR_LONG` 54、`SQL_P_EXECUTE_SCALAR_STRING` 52、
`SQL_READER_GET_STRING` 40、`SQL_READER_READ` 27、`GETSOUNDORBGMINFO` 27、
`SQL_EXECUTE_SCALAR_STRING` 21、`SQL_P_EXECUTE_READER` 14、`SQL_EXECUTE_READER` 13、
`GETANIMETIMER` 6、`SQL_READER_ISNULL` 5、`UNCHECKED_MUL` 3、`UNCHECKED_ADD` 1、
`ROUND` 1、`GETPLATFORM` 1，外加 `ModelSet`、`Chat` 各 1。

### 与合成探针的差

| 差 | 内容 |
|---|---|
| 真实目录**多**出来的 7 个 | `BITMAP_CACHE_ENABLE`、`TEXT_BGC_ON`、`TEXT_BGC_OFF`、`TINPUTNF`、`SEQUENCEINPUT`、`BGMCONTROL`、`SQL_IMPORT_MAP_XML`——探针没猜到的蛇版命令 |
| 真实目录**少**掉的 6 个 | `MAP_MERGE`/`MAP_TOSTRING`/`MAP_REMOVEIF`/`MAP_FINDKEY`/`MAP_VALUES`/`MAP_FROMSTRING`：它们只出现在 `CN_GRAPHIC/_List.ERB` 的 **注释**里，引擎不解析注释。合成探针把它们算作“在用”是错的，`变化的命令与表达式.md` 的计数已按此修正 |
| 两边都漏 / 都放过 | `HTML_PRINTC`、`HTML_PRINTLC`、`TRYCALLSTR` 靠前缀放行，两处都不报；`SQL_ESCAPE` 等零引用名字只在合成探针里出现 |
| 只有真实目录暴露的一类 | `未定义的函数 ModelSet` / `Chat`——`DLC/AI对话补丁/对话调用.erb:35,36,53` 写的是 `CALLSHARP ModelSet(…)`，本移植没有 `CALLSHARP` 实现，于是把方法名当式中函数解析。这是「命令有、语法不支持」，比单纯缺命令更难从名字表看出来 |

一句话：**合成探针适合做“已知名字的确认”，真实目录才是“未知未知”的来源**。两者都要跑。

## 七、这个目录**使用**的扩展（实测）

“使用”＝ `ERB/` 里真的写了（非注释、非字符串）；“命中”列是**装载期诊断命中的行数**
（0 = 这个名字装载期一条都没报，也就是引擎认了它）；括号里的“调用”取自
[`空位.md`](空位.md) 的非注释计数口径（`rg -c "^[^;]*\bNAME\b"`，4396 文件）。

| 族 | 名字 | 命中 | 本移植状态 | 结论 |
|---|---|---:|---|---|
| EE 标准扩展 | `CHKVARDATA` `CHKGLOBALDATA` `FIND_VARDATA` `EXISTVAR` `SETVAR` `GETVAR` `GETVARS` `EXISTFILE` `GETMEMORYUSAGE` `CLEARMEMORY` `GETTEXTBOX` `SETTEXTBOX` `EXISTFUNCTION` `GETDOINGFUNCTION` `GETDISPLAYLINE` `SKIPLOG` `BINPUT` 族 | 0 | **真实现** | 由 [`test/example_ext`](../../example_ext) 场景 1–2 覆盖 |
| EM/FORK 标准 | `MAP_*`（12 条）`XML_*`（12 条）`DT_*`（19 条）`ENUM*`（10 条）`ENUMFILES` | 0 | **真实现**（`XML_GET` 的取值面除外，见 §9 注） | 场景 3–5 覆盖 |
| 蛇版 SQL 族 | `SQL_CONNECT` `SQL_EXECUTE_NONQUERY` `SQL_EXECUTE_READER` `SQL_EXECUTE_SCALAR_*` `SQL_READER_*` `SQL_P_EXECUTE_*` `SQL_IMPORT_MAP_XML` | **423**（调用约 422） | **空位** | §9 P1 |
| 蛇版 HTML 制表 | `HTML_PRINTC` `HTML_PRINTLC` | 0——**前缀误放行** | **空位**（调用 5 处，运行期忽略） | §9 P2 |
| 蛇版图像 | `SETIMAGELAYERL`（`SETIMAGELAYER` 零实调用） | 4（调用 12） | **空位** | §9 P2 |
| 蛇版渲染开关 | `BITMAP_CACHE_ENABLE` 8 `TEXT_BGC_ON` 3 `TEXT_BGC_OFF` 1 `BGMCONTROL` 1 `SEQUENCEINPUT` 1 | 14 | **空位** | §9 P3；`TEXT_BGC_OFF` 是首屏杀手 |
| 蛇版输入 | `TINPUTNF` 1 `TINPUTSNF` 10 | 11 | **空位** | §9 P3 |
| 蛇版音频/动画查询 | `GETSOUNDORBGMINFO` 27+4 `GETANIMETIMER` 6 | 37 | **空位** | §9 P3 |
| EM 基线但本移植缺 | `UNCHECKED_MUL` 3 `UNCHECKED_ADD` 1 `ROUND` 1 `GETPLATFORM` 1 | 6 | **空位（自家缺口，不是蛇版）** | §9 末尾 |
| `CALLSHARP` 方法名 | `ModelSet` `Chat` | 2 | **语法不支持**（命令名有、式中函数语法没有） | §9 末尾 |

> `MAP_*` 增强（`MAP_VALUES`/`MAP_MERGE`/…）在本目录**零实调用**（只在注释里出现），
> 别把它算进“使用”——这正是 `空位.md` 把它从 P1 降到 P3 的原因。

## 八、这个目录**加入**的扩展（蛇版自改）

依据目录内的 `魔改版更新记录文档/画蛇又添足版自改emuera相关说明.txt`（逐条带日期），
“加入”＝ 蛇版 fork 自己在 EmueraEE 之上**新增**的东西。共 42 个名字 + 3 组 HTML 属性扩展，
本移植**一个都没有**（`rg -w` 在 `src/eraengine` 全空）：

| 日期 | 加入内容 | 名字 | 本移植 |
|---|---|---|---|
| 2026-04-13 | 动态执行命令式函数语句 | `CALLSTR` `JUMPSTR` `TRYCALLSTR` `TRYJUMPSTR` `TRYCCALLSTR` `TRYCJUMPSTR` | 空位（`TRYCALLSTR` 被 `TRYCALL` 前缀误放行） |
| 2026-04-16 | 动态求值 | `EVAL` `EVALS` | 空位 |
| 2026-04-18 | SQL 数据库操作（15 条） | `SQL_CONNECT` `SQL_DISCONNECT` `SQL_EXECUTE_NONQUERY` `SQL_EXECUTE_READER` `SQL_READER_READ` `SQL_READER_GET_LONG` `SQL_READER_GET_STRING` `SQL_READER_ISNULL` `SQL_READER_CLOSE` `SQL_EXECUTE_SCALAR_LONG` `SQL_EXECUTE_SCALAR_STRING` `SQL_IMPORT_MAP_XML` `SQL_IMPORT_DT_XML` `SQL_EXPORT_MAP_XML` `SQL_EXPORT_DT_XML` `SQL_IMPORT_XML_CUSTOM` | 空位（1 条笔记：本移植 `emuera.em` 树无 `SqlManager`，C# 侧也没有，**基线无来源可对照**） |
| 2026-04-21 | 动画帧查询 | `SPRITEANIMEFRAME` | 空位 |
| 2026-04-23 | 文本绘制模式 / Skia 质量 | `SET_TEXT_DRAWING_MODE` `GET_TEXT_DRAWING_MODE` `SET_SKIA_QUALITY` `GET_SKIA_QUALITY` | 空位 |
| 2026-04-25 | `<font>` 新增 `size` 属性（px 后缀、嵌套继承） | —（标签属性） | 空位：本移植 `print_template.cpp` 不认 `size` |
| 2026-04-23 | `<font>` 新增 `render` / `edging` / `hinting` | —（标签属性） | 空位 |
| 2026-04-26 | 像素制表 | `HTML_PRINTC` `HTML_PRINTLC` | 空位（前缀误放行） |
| 2026-04-26 | SQL 参数化绑定 + 转义 | `SQL_ESCAPE` `SQL_P_EXECUTE_NONQUERY` `SQL_P_EXECUTE_READER` `SQL_P_EXECUTE_SCALAR_LONG` `SQL_P_EXECUTE_SCALAR_STRING` | 空位 |
| 2026-04-26 | MAP 增强（`KEY_*`/`VAL_*` 条件删除、查找、序列化） | `MAP_VALUES` `MAP_MERGE` `MAP_REMOVEIF` `MAP_FINDKEY` `MAP_TOSTRING` `MAP_FROMSTRING` | 空位（本目录零实调用） |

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
| 74 | 函数 | `SQL_READER_GET_LONG` | `DLC/实用设置补丁/CharaImg_GroupIndex.ERB:300` | xfail |
| 59 | 指令 | `SQL_EXECUTE_NONQUERY` | `魔改内容/qol/qol_PHARMACY.ERB:90` | xfail |
| 54 | 函数 | `SQL_P_EXECUTE_SCALAR_LONG` | `DLC/生活系统大修/生活系统_隙间渔获.ERB:308` | xfail |
| 52 | 函数 | `SQL_P_EXECUTE_SCALAR_STRING` | `コマンド関連/COMF/日常系/DISHDATA.ERB:70` | xfail |
| 40 | 函数 | `SQL_READER_GET_STRING` | `fromEN/QOL/Qol_DishTaste.ERB:34` | xfail |
| 29 | 指令 | `SQL_READER_CLOSE` | `DLC/实用设置补丁/CharaImg_GroupIndex.ERB:309` | xfail |
| 27 | 函数 | `SQL_READER_READ` | `DLC/实用设置补丁/CharaImg_GroupIndex.ERB:299` | xfail |
| 27 | 函数 | `GETSOUNDORBGMINFO` | `SHOP関連/TEST.ERB:71` | xfail |
| 21 | 函数 | `SQL_EXECUTE_SCALAR_STRING` | `魔改内容/TRANSLATION/CSV.ERB:9` | xfail |
| 21 | 指令 | `SQL_P_EXECUTE_NONQUERY` | `魔改内容/qol/qol_PHARMACY.ERB:113` | xfail |
| 14 | 函数 | `SQL_P_EXECUTE_READER` | `DLC/实用设置补丁/CharaImg_GroupIndex.ERB:298` | xfail |
| 13 | 函数 | `SQL_EXECUTE_READER` | `fromEN/QOL/Qol_DishTaste.ERB:31` | xfail |
| 12 | 指令 | `SQL_CONNECT` | `魔改内容/qol/qol_PHARMACY.ERB:89` | xfail |
| 10 | 指令 | `TINPUTSNF` | `魔改内容/qol/qol_MAP.ERB:54` | xfail |
| 8 | 指令 | `BITMAP_CACHE_ENABLE` | `COLOREDMAPS/DRAW_COLOREDMAP.ERB:36` | xfail |
| 5 | 函数 | `SQL_READER_ISNULL` | `魔改内容/qol/qol_PHARMACY.ERB:1081` | xfail |
| 4 | 指令/函数 | `GETSOUNDORBGMINFO` | `DLC/音乐补丁/音乐播放.ERB:469` | xfail |
| 4 | 指令 | `SETIMAGELAYERL` | `魔改内容/PRINT系/Flan_UI.ERB:167` | xfail |
| 3 | 函数 | `UNCHECKED_MUL` | `COMMON.ERB:3116` | xfail |
| 3 | 指令 | `TEXT_BGC_ON` | `DLC/背景图补丁/地点转换.ERB:55` | xfail |
| 3 | 函数 | `GETANIMETIMER` | `キャラデータ/Chara_data_25_藍.ERB:268` | xfail |
| 2 | 指令 | `SQL_IMPORT_MAP_XML` | `魔改内容/qol/qol_db.ERB:62` | xfail |
| 1 | 函数 | `UNCHECKED_ADD` | `COMMON.ERB:3116` | xfail |
| 1 | 函数 | `ROUND` | `DLC/小游戏/锻税.ERB:3137` | xfail |
| 1 | 函数 | `GETPLATFORM` | `TITLE.ERB:86` | xfail |
| 1 | 函数 | `ModelSet` / `Chat` | `DLC/AI对话补丁/对话调用.erb:35` | xfail（in_scene=0：缺 `CALLSHARP` 语法） |
| 1 | 指令 | `BGMCONTROL` | `SHOP関連/TEST.ERB:200` | xfail |
| 1 | 指令 | `TINPUTNF` | `TITLE.ERB:88` | xfail |
| 1 | 指令 | `SEQUENCEINPUT` | `コマンド関連/USERCOM.ERB:177` | xfail |

另补 3 个**裸写**的名字（真实目录里就这么写，所以只出现在 `无法解析的行` 里）：
`TEXT_BGC_OFF`（`魔改内容/QOL_IMAGE.ERB:2539`，首屏就断在这一行）、
`ENABLE_INPUT_MACRO` / `DISABLE_INPUT_MACRO`（`DLC/实用设置补丁/实用设置.ERB:823,825`）。
它们进表时 `in_scene=0`：写进场景会中断脚本，只能登记。

合计 **43 个名字 → xfail 38、in_scene=0 的 5 个**（其中 32 个是 eratw 真在用的，
11 个是文档提取登记的「同族但零调用」，见 `sk_docs.tsv`）（含 `ModelSet`/`Chat`：缺的是
`CALLSHARP` 的方法调用语法，不是名字）。清单落在
[`ext_commands.tsv`](../../%E6%89%A9%E5%B1%95/ext_commands.tsv)，由
[`collect_commands.py`](../../%E6%89%A9%E5%B1%95/collect_commands.py) 生成；
`test_unified --only example_ext` 每跑一次就把这 27 个名字调一遍，未实现的打 `[XFAIL]`，
哪天实现了则打 `[XPASS]` **并判失败**，逼着把 `status` 改成 `ok`。

### §9 注：两处「名字有了、行为没齐」的扩展

场景 4 落地时逐条试出来的，**不是**未识别，但也**不能**算真实现：

| 名字 | 现象 | 影响 |
|---|---|---|
| `XML_GET` | 返回命中**个数**正确（`XML_GET(1,"/r/a")` → 1），但命中值不写 `RESULTS`、也不写输出数组（`RESULT:0` / 数组元素始终是空串占位 `----`） | 取值只能绕 `XML_TOSTR` + 自己解析；`test/example_ext` 场景 4 只断言个数与 `XML_TOSTR` |
| `XML_SET`（多命中） | 返回 2，但两个节点都没改（单命中正常） | 多节点批量写入未实现，文档里 `setall` 参数暂无意义 |

## 十、登记去处与复跑命令

| 去处 | 内容 |
|---|---|
| [`空位.md`](空位.md) | 每个族的**优先级**（P1 SQL / P2 制表·图层 / P3 其余）与文档补写计划 |
| [`变化的命令与表达式.md`](变化的命令与表达式.md) | A/B/C/D 四类差异（蛇版自增 / 基线外来源未定 / 语义变化 / 设计稿未实装） |
| `test/example_ext/`（[README](../../example_ext/README.md)） | **可执行的**扩展场景：EE + FORK 真实现逐条断言（场景 1–5）；蛇版 32 个命令名收在 `ext_commands.tsv`，未实现标 `xfail`（场景 6 + `example_ext` 子任务结算），每个名字另有逐篇 `ext_*` 文档 |
| 本文件 | 筛查方法、未实现清单、实测数字 |

复跑（改了 `src/eraengine` 的扩展表或 `ERB/` 目录之后）：

```bash
# 1. 合成探针：已知名字的“认不认识”（3 秒，逐名给依据）
python3 test/data/扩展/screen_names.py --cli ./build/src/eraengine/test_cli --example test/example

# 2. 真实目录：未知未知（70 秒）
QT_QPA_PLATFORM=offscreen ./build/src/eraengine/test_cli /tmp/logs/eratw-sub-modding \
    --frames 0 --no-stderr-debug > /tmp/eratw_screen.log 2>&1

# 3. 扩展场景：真实现语义 + 命令清单 xfail 结算（1 秒内，进 ctest）
./build/src/eraengine/test_unified --only example_ext
#    重新收集清单（改过 src/eraengine 的扩展表之后）：
python3 test/扩展/collect_commands.py --cli ./build/src/eraengine/test_cli \
    --game /tmp/logs/eratw-sub-modding --out test/扩展/ext_commands.tsv
```
