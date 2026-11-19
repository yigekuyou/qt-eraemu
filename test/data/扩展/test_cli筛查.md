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

70 秒，`exit=0`：

| 项 | 值 |
|---|---|
| 装载 | 4396 个 ERB 文件、39286 个变量、**告警 2688 条** |
| 首屏 | 直接出错：`ERB/魔改内容/QOL_IMAGE.ERB:2539:1：无法解析的行: TEXT_BGC_OFF` |
| 结局 | `execution finished, state=5`，到不了标题菜单 |

告警里与扩展有关的两类（其余约 2000 条是未定义变量、赋值右值、`UnexpectedCloseTag` 之类）：

**未识别的指令，13 个名字**（数字是警告条数，即命中的行数，不等于调用次数）

| 名字 | 条 | | 名字 | 条 |
|---|---:|---|---|---:|
| `SQL_EXECUTE_NONQUERY` | 59 | | `SETIMAGELAYERL` | 4 |
| `SQL_READER_CLOSE` | 29 | | `GETSOUNDORBGMINFO` | 4 |
| `SQL_P_EXECUTE_NONQUERY` | 21 | | `TEXT_BGC_ON` | 3 |
| `SQL_CONNECT` | 12 | | `SQL_IMPORT_MAP_XML` | 2 |
| `TINPUTSNF` | 10 | | `TEXT_BGC_OFF` / `TINPUTNF` / `SEQUENCEINPUT` / `BGMCONTROL` | 各 1 |
| `BITMAP_CACHE_ENABLE` | 8 | | | |

**未定义的函数，17 个名字**：`SQL_READER_GET_LONG` 74、`SQL_P_EXECUTE_SCALAR_LONG` 54、
`SQL_P_EXECUTE_SCALAR_STRING` 52、`SQL_READER_GET_STRING` 40、`SQL_READER_READ` 27、
`GETSOUNDORBGMINFO` 27、`SQL_EXECUTE_SCALAR_STRING` 21、`SQL_P_EXECUTE_READER` 14、
`SQL_EXECUTE_READER` 13、`GETANIMETIMER` 6、`SQL_READER_ISNULL` 5、`UNCHECKED_MUL` 3、
`UNCHECKED_ADD` 1、`ROUND` 1、`GETPLATFORM` 1，外加 `ModelSet` 和 `Chat` 各 1。

### 与合成探针的差

| 差 | 内容 |
|---|---|
| 真实目录**多**出来的 7 个 | `BITMAP_CACHE_ENABLE`、`TEXT_BGC_ON`、`TEXT_BGC_OFF`、`TINPUTNF`、`SEQUENCEINPUT`、`BGMCONTROL`、`SQL_IMPORT_MAP_XML`——探针没猜到的蛇版命令 |
| 真实目录**少**掉的 6 个 | `MAP_MERGE`/`MAP_TOSTRING`/`MAP_REMOVEIF`/`MAP_FINDKEY`/`MAP_VALUES`/`MAP_FROMSTRING`：它们只出现在 `CN_GRAPHIC/_List.ERB` 的 **注释**里，引擎不解析注释。合成探针把它们算作“在用”是错的，`变化的命令与表达式.md` 的计数已按此修正 |
| 两边都漏 / 都放过 | `HTML_PRINTC`、`HTML_PRINTLC`、`TRYCALLSTR` 靠前缀放行，两处都不报；`SQL_ESCAPE` 等零引用名字只在合成探针里出现 |
| 只有真实目录暴露的一类 | `未定义的函数 ModelSet` / `Chat`——`DLC/AI对话补丁/对话调用.erb:35,36,53` 写的是 `CALLSHARP ModelSet(…)`，本移植没有 `CALLSHARP` 实现，于是把方法名当式中函数解析。这是「命令有、语法不支持」，比单纯缺命令更难从名字表看出来 |

一句话：**合成探针适合做“已知名字的确认”，真实目录才是“未知未知”的来源**。两者都要跑。
