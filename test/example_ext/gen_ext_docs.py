#!/usr/bin/env python3
"""按 ext_commands.tsv 生成 test/example_ext 的逐名文档。

每行 tsv 一篇（`cmd+func` 两篇）：

    ext_命令_<NAME>.md          kind=cmd / bare / cmd+func
    ext_式中函数_<NAME>.md      kind=func / cmd+func

口径：
  · 文档的「登记」行由 tsv 直接渲染（kind/hits/first_site/in_scene/status），
    `--check` 用它和表对齐 —— 本脚本不手抄计数；
  · 语义没有 C# 源码可引（这些名字在四棵参考树里都不存在），能写的只有
    `test/data/扩展/*.md` 的登记、作者 changelog 和真实调用点；每篇都标出
    依据与「推定」，不替未实现的名字编行为；
  · 「用法」引真实调用点（`/tmp/logs/eratw-sub-modding`，非注释行）。这些
    片段在本移植里**装载期就会报未识别**，所以标注「不能直接跑」，不冒充可执行示例
    （`test/data/**` 的 erb 块会被 gen_doc_examples.py 收进场景21，本目录不在其扫描范围）。

用法：
    python3 test/example_ext/gen_ext_docs.py            # 写盘
    python3 test/example_ext/gen_ext_docs.py --check    # 只核对，不写
"""
import argparse
import io
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
TSV = os.path.join(HERE, "ext_commands.tsv")

KLASS = {
    "A": "蛇版新增（类 A：作者 changelog 明写新增，基线无此名）",
    "B": "基线外·来源未定（类 B：四棵 C# 参考树都没有，作者未声称新增）",
    "EM": "基线外·来源未定（类 B；`test/data/扩展/test_cli筛查.md` §9 另归为「EM 基线但本移植缺」）",
    "PLUGIN": "插件方法名（不是引擎命令；缺的是 `CALLSHARP` 的方法调用语法）",
}

FORM = {"cmd": "命令", "func": "式中函数", "bare": "命令", "cmd+func": "命令 + 式中函数"}

# ---------------------------------------------------------------------------
# 元数据：语义与调用点。计数/首见不写在这里 —— 由 tsv 渲染。
# ---------------------------------------------------------------------------
ENTRIES = [
    dict(
        name="SQL_CONNECT", form="cmd", klass="A",
        sig=["`SQL_CONNECT <连接名>, <连接字符串>`",
             "`SQL_CONNECT <连接名>`（省略连接串）"],
        semantics="""
- 给一个**命名连接**登记 SQLite 数据源；后续 `SQL_*` 的第一个参数就是这个名字。
  真实目录里连接串固定写成 `"Data Source=plugins/<库>.db"`（`qol_data` /
  `qol_card` / `portrait_map` / `img_index` 四个库）。
- `qol_db.ERB:61` 只给名字不给连接串，说明第二参数可省略（推定：省略时用已有配置，
  具体规则无依据）。
- 同名连接在 `qol_card.ERB:49` 与 `:159` 各调一次，推定重复调用等价于重开/复用。
- 所有调用点都是语句形态、都不看返回值，返回值语义无依据。
""",
        usage=("""SQL_CONNECT "QOL_CARD", "Data Source=plugins/qol_card.db"
SQL_CONNECT "TR_DB\"""", "ERB/魔改内容/qol/qol_card.ERB:49、ERB/魔改内容/qol/qol_db.ERB:61"),
        notes=["SQL 族 15 个名字在真实目录约 422 处调用，是本目录最大的一块空位（`空位.md` P1）。",
               "实现前先补 `test/data/language/SQL.md`：连接生命周期、值类型（整型/串）和错误返回都要先定。"],
    ),
    dict(
        name="SQL_EXECUTE_NONQUERY", form="cmd", klass="A",
        sig=["`SQL_EXECUTE_NONQUERY <连接名>, <SQL>`"],
        semantics="""
- 执行**不返回结果集**的 SQL：`CREATE TABLE` / `INSERT` / `BEGIN TRANSACTION` /
  `COMMIT` 等。连接名第一参数，SQL 第二参数。
- 调用点的 SQL 多用 `@"…"` FORM 串拼表名/数值（ERB 侧展开，不是参数绑定），
  也见纯字面量。
- 语句形态，返回值未使用。
""",
        usage=("""SQL_EXECUTE_NONQUERY "QOL_DISH_DB", "BEGIN TRANSACTION"
SQL_EXECUTE_NONQUERY "QOL_DISH_DB", @"CREATE TABLE IF NOT EXISTS _meta (key TEXT PRIMARY KEY, value TEXT)\"""",
               "ERB/魔改内容/qol/qol_PHARMACY.ERB:208、:92"),
        notes=["与 `SQL_P_EXECUTE_NONQUERY` 的区别只在绑定方式：前者 SQL 里直接写值，后者用 `@0,@1…`。"],
    ),
    dict(
        name="SQL_P_EXECUTE_NONQUERY", form="cmd", klass="A",
        sig=["`SQL_P_EXECUTE_NONQUERY <连接名>, <SQL>, <绑定值>…`（`@0,@1…`）"],
        semantics="""
- 参数化的 `SQL_EXECUTE_NONQUERY`：SQL 里的 `@0,@1…` 由后续实参绑定
  （蛇版 2026-04-26「SQL 参数化绑定 + 转义」）。
- 真实调用点全部写 `@"…{VAR}…"`，那是 ERB 侧 FORM 展开后再把整条 SQL 传进去；
  与 `@0` 绑定并存（同一批文件里两种写法都有），不能因为看到 `{}` 就判定它不是 P 版。
- 语句形态，返回值未使用。
""",
        usage=("""; 真实写法（FORM 展开）
SQL_P_EXECUTE_NONQUERY "QOL_DISH_DB", @"INSERT INTO _meta (key, value) VALUES ('pharma_schema_version', '{NOW_VERSION}')"
; 按参数化语义的等价写法（推定）
SQL_P_EXECUTE_NONQUERY "QOL_DISH_DB", "INSERT INTO _meta (key, value) VALUES ('pharma_schema_version', @0)", NOW_VERSION""",
               "ERB/魔改内容/qol/qol_PHARMACY.ERB:212（真实）、同族 `SQL_P_EXECUTE_SCALAR_LONG` 的 `@0` 写法见 `隙间渔获.ERB:308`"),
        notes=["绑定值的类型规则（整型/串是否自动转换）本地无依据；`SQL_ESCAPE` 是配套的转义命令，ERB 零调用。"],
    ),
    dict(
        name="SQL_EXECUTE_READER", form="func", klass="A",
        sig=["`SQL_EXECUTE_READER(<连接名>, <SQL>)` → 游标句柄（整数）"],
        semantics="""
- 执行查询，返回一个**游标句柄**（整数，存普通变量），交给 `SQL_READER_*` 消费。
- 标准用法是 `WHILE SQL_READER_READ(reader)` 逐行读，读完 `SQL_READER_CLOSE`。
- 句柄本身没有类型，能当整数存进普通变量（`reader = …`）。
""",
        usage=("""reader = SQL_EXECUTE_READER("QOL_DISH_DB", "SELECT item_id, types FROM QOL_ITEM_DB ORDER BY item_id")
WHILE SQL_READER_READ(reader)
	; SQL_READER_GET_LONG / _GET_STRING / _ISNULL 取列
WEND
SQL_READER_CLOSE reader""",
               "ERB/魔改内容/qol/qol_item.ERB:524；循环形态见 ERB/fromEN/QOL/Qol_DishTaste.ERB:31-34"),
        notes=["句柄是不是「按连接分配的槽位」还是「结果集指针」，本地无依据；跨连接复用同一句柄的行为未定义。"],
    ),
    dict(
        name="SQL_P_EXECUTE_READER", form="func", klass="A",
        sig=["`SQL_P_EXECUTE_READER(<连接名>, <SQL>, <绑定值>…)` → 游标句柄"],
        semantics="""
- 参数化游标：`@0,@1…` 按位置绑定；实参在调用点统一用 `TOSTR(...)` 转成串。
- 返回游标句柄，后续同样走 `SQL_READER_*`。
""",
        usage=("""L_READER = SQL_P_EXECUTE_READER(GRAPH_DB_NAME, "SELECT from_node, to_node FROM GRAPH_EDGE WHERE map_id = @0 AND can_move = 1", TOSTR(MAPID))""",
               "ERB/魔改内容/qol/qol_graph_init.ERB:181；同形见 ERB/DLC/实用设置补丁/CharaImg_GroupIndex.ERB:298"),
        notes=["绑定值个数与 SQL 里 `@N` 个数不一致时的行为无依据（推定：报错或全 NULL，实现前需定）。"],
    ),
    dict(
        name="SQL_EXECUTE_SCALAR_STRING", form="func", klass="A",
        sig=["`SQL_EXECUTE_SCALAR_STRING(<连接名>, <SQL>)` → 字符串"],
        semantics="""
- 单值查询：取第一行第一列，按**字符串**返回。
- 调用点全部是 `'=`（字符串赋值）或 `RETURNF`。
""",
        usage=("""TR_RESULT '= SQL_EXECUTE_SCALAR_STRING("TR_DB", @"SELECT v FROM CSV_MAP WHERE k = '%SAFE_NAME%';")""",
               "ERB/魔改内容/TRANSLATION/CSV.ERB:9；同形 4 处"),
        notes=["无结果行时返回空串还是报错无依据。"],
    ),
    dict(
        name="SQL_READER_READ", form="func", klass="A",
        sig=["`SQL_READER_READ(<游标句柄>)` → 0/1"],
        semantics="""
- 游标前进一行；成功返回非 0，越过末行返回 0 —— 所以直接写在 `WHILE` 条件里。
- 首次调用即可读到第一行（调用点没有「先 READ 再取列」的额外动作）。
""",
        usage=("""WHILE SQL_READER_READ(reader)
	L_ID = SQL_READER_GET_LONG(reader, 0)
WEND""",
               "ERB/魔改内容/qol/qol_PHARMACY.ERB:1059；同形见 ERB/DLC/实用设置补丁/CharaImg_GroupIndex.ERB:299"),
        notes=["返回 0/1 还是 ±1 无依据（只作条件用）。"],
    ),
    dict(
        name="SQL_READER_GET_LONG", form="func", klass="A",
        sig=["`SQL_READER_GET_LONG(<游标句柄>, <列号>)` → 整数"],
        semantics="""
- 取**当前行**第 N 列（列号 0 起）的整数；NULL 的读法无依据（另有 `SQL_READER_ISNULL` 先判）。
- 真实目录里 74 处调用，是 SQL 族里最频繁的一条。
""",
        usage=("""L_CHARA = SQL_READER_GET_LONG(L_READER, 0)
L_POS   = SQL_READER_GET_LONG(L_READER, 1)""",
               "ERB/DLC/实用设置补丁/CharaImg_GroupIndex.ERB:300-301"),
        notes=["列号越界、列不是整数时的行为无依据。"],
    ),
    dict(
        name="SQL_READER_GET_STRING", form="func", klass="A",
        sig=["`SQL_READER_GET_STRING(<游标句柄>, <列号>)` → 字符串"],
        semantics="""
- 取当前行第 N 列（0 起）的字符串。
- 可嵌在 `PRINTFORM` 的 `%…%` 里直接输出，也可 `'=` 赋值。
""",
        usage=("""PRINTFORM Cond:%SQL_READER_GET_STRING(reader, COL_META_COND_TYPE)%
CARD_EFFECT_FUNCS:L_ID '= SQL_READER_GET_STRING(L_READER, 1)""",
               "ERB/魔改内容/qol/qol_PHARMACY.ERB:1086、ERB/魔改内容/qol/qol_card.ERB:84"),
        notes=["整数列按字符串读时的格式（是否补零/带符号）无依据。"],
    ),
    dict(
        name="SQL_READER_ISNULL", form="func", klass="A",
        sig=["`SQL_READER_ISNULL(<游标句柄>, <列号>)` → 0/1"],
        semantics="""
- 判断当前行第 N 列是否 NULL；调用点都配 `SIF` 用：真则跳过后面的取值。
""",
        usage=("""SIF SQL_READER_ISNULL(reader, COL_ITEM_ID)
	SIF SQL_READER_ISNULL(reader, COL_ITEM_NAME)""",
               "ERB/魔改内容/qol/qol_item.ERB:530-531"),
        notes=["与「空字符串/0」的区别是本函数存在的理由；`SQL_READER_GET_*` 读 NULL 的行为不在调用点体现。"],
    ),
    dict(
        name="SQL_READER_CLOSE", form="cmd", klass="A",
        sig=["`SQL_READER_CLOSE <游标句柄>`"],
        semantics="""
- 关闭游标、释放句柄。语句形态，无返回值使用。
- 调用点都在 `WEND` 之后，与 `SQL_EXECUTE_READER`/`SQL_P_EXECUTE_READER` 成对。
""",
        usage=("""SQL_READER_CLOSE L_READER""",
               "ERB/DLC/实用设置补丁/CharaImg_GroupIndex.ERB:309；同形见 ERB/魔改内容/qol/qol_PHARMACY.ERB:1071"),
        notes=["重复关闭、关闭已越界游标的行为无依据。"],
    ),
    dict(
        name="SQL_IMPORT_MAP_XML", form="cmd", klass="A",
        sig=["`SQL_IMPORT_MAP_XML <连接名>, <MAP 名>, <XML 路径>`"],
        semantics="""
- 把 XML 导入到指定 MAP（三参数：连接名、MAP 名、文件路径）。
- 真实用途是汉化词表：`tw_csv_chs.xml` → `CSV_MAP`，`tw_taste_chs.xml` → `TASTE_MAP`。
""",
        usage=("""SQL_IMPORT_MAP_XML "TR_DB", "CSV_MAP", "plugins/tw_csv_chs.xml"
SQL_IMPORT_MAP_XML "TR_DB", "TASTE_MAP", "plugins/tw_taste_chs.xml\"""",
               "ERB/魔改内容/qol/qol_db.ERB:62-63"),
        notes=["XML 结构（行/列的键名约定）本地无依据；同族还有 `SQL_IMPORT_DT_XML` / `SQL_EXPORT_*`，ERB 零调用。"],
    ),
    dict(
        name="SQL_P_EXECUTE_SCALAR_LONG", form="func", klass="A",
        sig=["`SQL_P_EXECUTE_SCALAR_LONG(<连接名>, <SQL>, <绑定值>…)` → 整数"],
        semantics="""
- 参数化单值查询，按整数返回；`@0,@1…` 按位置绑定，实参多用 `TOSTR(...)`。
- 调用点用于取尺寸/数量一类小整数（`size_a`、`amount`、`water`）。
""",
        usage=("""LOCAL = SQL_P_EXECUTE_SCALAR_LONG("QOL_DISH_DB", "SELECT size_a FROM QOL_FISH_DB WHERE fish_id = @0", TOSTR(评鱼种))""",
               "ERB/DLC/生活系统大修/生活系统_隙间渔获.ERB:308"),
        notes=["实参既然都 `TOSTR`，绑定层显然是按字符串传的；整型列怎么转回整数（截断/四舍五入）无依据。"],
    ),
    dict(
        name="SQL_P_EXECUTE_SCALAR_STRING", form="func", klass="A",
        sig=["`SQL_P_EXECUTE_SCALAR_STRING(<连接名>, <SQL>, <绑定值>…)` → 字符串"],
        semantics="""
- 参数化的 `SQL_EXECUTE_SCALAR_STRING`：单值、按字符串返回。
- 调用点全部 `'=` 赋给字符串变量/局部字符串。
""",
        usage=("""LOCALS '= SQL_P_EXECUTE_SCALAR_STRING("QOL_DISH_DB", "SELECT value FROM _meta WHERE key = 'pharma_schema_version'")""",
               "ERB/魔改内容/qol/qol_PHARMACY.ERB:93；带绑定值见同文件 :385"),
        notes=["无绑定值也合法（真实调用点就是两参数）。"],
    ),
    dict(
        name="GETSOUNDORBGMINFO", form="cmd", klass="A",
        sig=["`GETSOUNDORBGMINFO <通道>, <信息类>`（语句，结果写 `RESULT:0`）",
             "`GETSOUNDORBGMINFO <通道>`（语句，`RESULT:0..4` 一次写全）"],
        semantics="""
- 读取 SOUND 通道或 BGM 通道的播放状态；命令 / 行内函数两种写法均有效
  （`画蛇又添足版自改emuera相关说明.txt`「GETSOUNDORBGMINFO(新增)」）。
- 第二参数 1..5：1 音频总长度、2 当前播放进度、3 是否在放、4 音量、5 速度。
  省略第二参数时 `RESULT:0..4` 依次写这五项。
- 第一参数是 SOUND 通道号；BGM 用 `-1`（推定 —— changelog 只说「第一参数读取 SOUND
  通道」，`-1` 的用法来自 `TEST.ERB` 里紧跟 `BGM_PLAY` 的调用点）。
""",
        usage=("""GETSOUNDORBGMINFO -1,(ARG+1)

L_总时长 = GETSOUNDORBGMINFO(-1,1)
L_播放中 = GETSOUNDORBGMINFO(-1,3)""",
               "ERB/DLC/音乐补丁/音乐播放.ERB:469（语句）、ERB/SHOP関連/TEST.ERB:71-73（函数）"),
        notes=["没在放的通道、越界通道返回什么（0 / -1）无依据；返回值的单位（毫秒?）changelog 未写。"],
    ),
    dict(
        name="GETSOUNDORBGMINFO", form="func", klass="A",
        sig=["`GETSOUNDORBGMINFO(<通道>, <信息类>)` → 整数",
             "`GETSOUNDORBGMINFO(<通道>)` → 整数，同时写 `RESULT:0..4`"],
        semantics="""
- 函数形态返回所请求的那一项；第二参数省略时返回什么、`RESULT` 是否仍写全，
  本地无依据（`TEST.ERB` 只用了两参数形态）。
- 信息类含义与语句形态相同：1 总长度、2 进度、3 是否在放、4 音量、5 速度。
""",
        usage=("""L_速率百分比 = GETSOUNDORBGMINFO(-1,5)""",
               "ERB/SHOP関連/TEST.ERB:196（`BGMCONTROL` 前后各读一次速度，用于验证变速生效）"),
        notes=["函数形态与语句形态都在同一行文件名下登记（tsv 的 `kind=cmd+func` 就是两侧都报过）。"],
    ),
    dict(
        name="BGMCONTROL", form="cmd", klass="A",
        sig=["`BGMCONTROL <控制类型>`（0 暂停 / 1 继续 / 2 停止）",
             "`BGMCONTROL 3, <变速倍率>[, <变速类型>]`（1 只支持 3 = 变速）"],
        semantics="""
- 控制 BGM 通道（BGM 只有一个通道，无需通道号）。据 changelog：
  ① 参数为控制类型：0 暂停、1 继续、2 停止；
  ② 第一参数为变速操控编号（仅支持 3），第二参数倍率，第三参数变速类型；
  第三参数**存在**时音调随速度改变，不存在时音调不变。
- 返回：通道不存在 -1、控制类型不存在 -2、成功 1（changelog 原文；BGM 无通道号，
  前两条对 BGM 是否适用无依据）。
- 命令 / 行内函数两种写法均有效。
""",
        usage=("""BGMCONTROL 3, 200, 0
; 3 = 变速，200 = 200%，第三参数给出 => 按 changelog 字面「音调随速度改变」""",
               "ERB/SHOP関連/TEST.ERB:200"),
        notes=["`200` 是百分比还是千分比，changelog 未写；`GETSOUNDORBGMINFO(-1,5)` 前后对照暗示它是百分比。"],
    ),
    dict(
        name="SETIMAGELAYERL", form="cmd", klass="A",
        sig=["`SETIMAGELAYERL <sprite 名>, <depth>, <xpos>, <ypos>[, <width>, <height>, <opacity>]`"],
        semantics="""
- `SETIMAGELAYER` 的后缀指令（v7.3.1+）：**始终锚定当前显示行**（`GetLineNo`，
  v7.3.1 从 `LineCount` 改过来以修 Y 轴偏移），自动跟随滚动；`xpos`/`ypos` 是
  相对行位置的偏移（`Flan_UI.ERB:164` 的行内注释）。
- 其余参数与 `SETIMAGELAYER` 同：depth 参与统一 depth 排序，opacity 0..255，
  width/height 为 0 时用 sprite 原尺寸（推定，来自调用点`0,0`的用法）。
- sprite 必须先 `SPRITECREATE`；深度可用负值（`Flan_UI.ERB:343` 用 `-11`）。
""",
        usage=("""SETIMAGELAYERL @"flan_frame_{L_FRAME_GID}", 1, (0 - L_FRAME_PAD_X - L_SHAPE_SHIFT), (0 - L_FRAME_PAD_Y), L_FRAME_W, L_FRAME_H, 255""",
               "ERB/魔改内容/PRINT系/Flan_UI.ERB:167；行锚定用法见同文件 :325/:343"),
        notes=["负 depth、width/height 为 0 的精确含义以 `图层渲染应用TODO手册.md` 与 changelog 为准；"
               "本移植连 `SETIMAGELAYER` 都没有（`rg -w` 在 `src/eraengine` 为空）。"],
    ),
    dict(
        name="BITMAP_CACHE_ENABLE", form="cmd", klass="B",
        sig=["`BITMAP_CACHE_ENABLE <0|1>`（语句形态，返回值忽略）",
             "`BITMAP_CACHE_ENABLE(<0|1>)` → 整数（式中函数形态，恒返 0）"],
        semantics="""
- 位图缓存开关：非 0 打开、0 关闭。**语义与源码在 `test/data` 已有完整一篇** ——
  见 [`../../data/functions/BITMAP_CACHE_ENABLE.md`](../../data/functions/BITMAP_CACHE_ENABLE.md)
  （`emuera.em` 独有；设置写在 `bitmapCacheEnabledForNextLine`，而该字段从不清零，
  所以实际是「此后所有行」）。
- 真实目录只作**语句**用（前后配对 `1` / `0` 包住一段绘制）。
""",
        usage=("""BITMAP_CACHE_ENABLE 1
; …一段地图绘制…
BITMAP_CACHE_ENABLE 0""",
               "ERB/COLOREDMAPS/DRAW_COLOREDMAP.ERB:36,156；同形见 ERB/fromEN/NEW_UPDATE/MISC/●KOJO_COLOR.ERB:148,157"),
        notes=["本移植缺的是**注册**：C# 侧 `Creator.cs:347` 有 `[\"BITMAP_CACHE_ENABLE\"]`，"
               "`src/eraengine/GameData/ast/function_types.h` 没有这一行 —— 补一行注册即可，不需要新语义。"],
        impl=[
            "本移植（`src/eraengine`）：名字只出现在 `GameData/ast/csharp_identifier_names.h`"
            "（标识符白名单），**函数表没有注册**（`GameData/ast/function_types.h` 无此行），"
            "装载期报「未识别的指令」；渲染层也没有位图缓存的消费点。",
            "C# 参考树：注册 `emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.cs:347`，"
            "实现 `Runtime/Script/Statements/Function/Creator.Method.cs:7568`；"
            "语义、返回值与消费点见 [`../../data/functions/BITMAP_CACHE_ENABLE.md`](../../data/functions/BITMAP_CACHE_ENABLE.md)。",
        ],
        order="照 C# 实现补 `GetIntValue`（设置 `bitmapCacheEnabledForNextLine`，恒返 0）"
              "→ 在 `function_types.h` 注册 → status 改 ok → 场景 6 换成返回值断言",
    ),
    dict(
        name="TEXT_BGC_ON", form="cmd", klass="B",
        sig=["`TEXT_BGC_ON <颜色>, <不透明度>`"],
        semantics="""
- 打开**文本背景色**：第一参数颜色（ARGB 整数，调用点用 `GET_MAP_WEATHER_BGCOLOR()`），
  第二参数不透明度。
- 不透明度范围从调用点 `LIMIT(衬底透明度 * 10 + 1, 1, 100)` 推定为 **1..100**；
  0 是否等价于关闭无依据。
- 与 `TEXT_BGC_OFF` 成对；本地没有任何文档或 C# 源码可对照（类 B）。
""",
        usage=("""TEXT_BGC_ON GET_MAP_WEATHER_BGCOLOR(), LIMIT(衬底透明度 * 10 + 1, 1, 100)""",
               "ERB/DLC/背景图补丁/地点转换.ERB:55、ERB/魔改内容/QOL_IMAGE.ERB:2567"),
        notes=["颜色是 ARGB 还是 0xRRGGBB 无依据；`GET_MAP_WEATHER_BGCOLOR()` 的返回值范围也没文档。"],
    ),
    dict(
        name="TEXT_BGC_OFF", form="bare", klass="B",
        sig=["`TEXT_BGC_OFF`（裸写，无实参）"],
        semantics="""
- 关闭文本背景色（`TEXT_BGC_ON` 的反操作）；**无参数**。
- 真实目录里就是裸写一行；本移植装载期报「无法解析的行: TEXT_BGC_OFF」，
  而且这行在首屏路径上（`QOL_IMAGE.ERB:2539`）——`test_cli筛查.md` 称它「首屏杀手」。
""",
        usage=("""TEXT_BGC_OFF""",
               "ERB/魔改内容/QOL_IMAGE.ERB:2539"),
        notes=["裸写被报「无法解析的行」而不是「未识别的指令」，说明解析器连语句头都没认出来；"
               "实现时要同时处理指令表与无参语句形态。"],
    ),
    dict(
        name="TINPUTSNF", form="cmd", klass="B",
        sig=["`TINPUTSNF <限制时间ms>, <默认串>, <显示剩余时间>, <超时串>[, <鼠标标志>]`"],
        semantics="""
- 带超时的**字符串**输入，参数形状与 `TINPUTS` 一致（时间, 默认串, 是否显示剩余, 超时串,
  第 5 参鼠标标志）。
- 本地只有一行依据：`更新内容 4.956~汉化.erb:265`「新增INPUT系NF后缀指令族：
  TINPUTNF / TINPUTSNF / TONEINPUTNF / TONEINPUTSNF」。**NF 的确切含义没有任何说明**
  （候选：默认值/超时串按字面量、不做 FORM 展开）——实现前必须先定语义。
- 调用点的用途是「帧间隔超时」：超时后 `RESULTS` 得到 `"UPDATE"`，再查 `MOUSEB()`
  决定推进动画还是暂停（HOVER_PAUSE）。
""",
        usage=("""TINPUTSNF 2000, "UPDATE", 0, ""
IF RESULTS == "UPDATE"
	; 超时分支：查 MOUSEB() 决定下一帧
ENDIF""",
               "ERB/魔改内容/qol/qol_MAP.ERB:54,56；带第 5 参见同文件 :711"),
        notes=["`ANIMATERECOLOREDMAPS` 直接当时间用（帧间隔由 ERB 侧算），说明实参是普通整数表达式。",
               "超时精度受 genericTimer 限制，`地图重构开发/*.md` 记了「帧同步漂移」。"],
    ),
    dict(
        name="TINPUTNF", form="cmd", klass="B",
        sig=["`TINPUTNF <限制时间ms>, <默认值>, <显示剩余时间>, <超时串>`"],
        semantics="""
- `TINPUT` 的 NF 后缀版（默认值是整数）。参数形状与 `TINPUT` 一致：时间、超时默认值、
  是否显示剩余时间、超时串。
- 与 `TINPUTSNF` 同一个更新记录条目，NF 含义同样**无依据**。
- 调用点只有一个：标题画面按平台二选一（`GETPLATFORM()==0` 走它，否则 `INPUT`）。
""",
        usage=("""IF GETPLATFORM() == 0
	TINPUTNF 20000,2,0,"开始播放DEMO"
ELSE
	INPUT
ENDIF""",
               "ERB/TITLE.ERB:86-90"),
        notes=["20 秒超时、默认值 2 —— 对应标题菜单「DEMO」项（`SELECTCASE RESULT` 的 `CASE 2`）。",
               "调用点与 `GETPLATFORM` 相邻：这两个名字是同一段平台适配代码引入的。"],
    ),
    dict(
        name="SEQUENCEINPUT", form="cmd", klass="B",
        sig=["`SEQUENCEINPUT <字符串表达式>`"],
        semantics="""
- 一次送入**多条输入**：字符串里以 `\\n` 分隔，推定按顺序进入输入队列，供后续
  `INPUT` 依次消费（唯一调用点送 `"−1"` + 一段宏预设文本，正好是两次输入）。
- 本地无文档、无 C# 源码（类 B）；`\\n` 的转义与 `@"…"` 的 FORM 展开都在调用点里出现。
""",
        usage=("""SEQUENCEINPUT @"-1\\n%MACRO_PRESET:MACRO_INDEX%\"""",
               "ERB/コマンド関連/USERCOM.ERB:177"),
        notes=["推定：队列为空时行为、单条无 `\\n` 时是否等价于一次 `INPUT`，都要实现时定。"],
    ),
    dict(
        name="GETANIMETIMER", form="func", klass="B",
        sig=["`GETANIMETIMER()` → 整数"],
        semantics="""
- 读取当前的**动画重绘间隔**（毫秒），与 `SETANIMETIMER` 成对：调用点先存旧值，
  改成 `30` 让动画在 `WAIT` 期间继续跑，结束后再 `SETANIMETIMER L_TIMER` 还原。
- 返回单位推定毫秒（`SETANIMETIMER 30` 是 30ms）。
- 本地无文档、无 C# 源码；`SETANIMETIMER` 侧有完整文档
  （[`../../data/functions/SETANIMETIMER.md`](../../data/functions/SETANIMETIMER.md)）。
""",
        usage=("""L_TIMER = GETANIMETIMER()
REDRAW 0
SETANIMETIMER 30
; …动图…
SETANIMETIMER L_TIMER""",
               "ERB/魔改内容/PRINT系/Toolkits.ERB:316-326、ERB/キャラデータ/Chara_data_25_藍.ERB:268"),
        notes=["未设置过时返回什么（0 / 配置默认帧间隔）无依据；返回 0 时 `SETANIMETIMER 0` 是否等于关闭也无依据。"],
    ),
    dict(
        name="ROUND", form="func", klass="EM",
        sig=["`ROUND(<值>)` → 数值"],
        semantics="""
- 四舍五入。调用点一律在外面再套 `TOINT`（`TOINT(ROUND(值))`），说明返回值不是整数型；
  也有一处直接 `值 = ROUND(…)`（`值` 是浮点）。
- 半值（x.5）与负数的舍入方向本地无依据。
""",
        usage=("""锻税_值_整数 = TOINT(ROUND(值))
值 = ROUND(锻税_贡品基额 * POWER(1.4, ARG - 1))""",
               "ERB/DLC/小游戏/锻税.ERB:3137、:3322"),
        notes=["`test_cli筛查.md` 把它和 `UNCHECKED_*`/`GETPLATFORM` 一起归为「EM 基线但本移植缺」；"
               "但四棵 C# 参考树里都 `rg -w` 不到这个名字 —— 两种口径不一致，实现时按 Emuera 文档补。"],
    ),
    dict(
        name="UNCHECKED_ADD", form="func", klass="EM",
        sig=["`UNCHECKED_ADD(<a>, <b>)` → 整数（32 位回绕）"],
        semantics="""
- 32 位**有符号回绕**加法（C# `unchecked` 语义）：溢出按 2³² 取模，再按 int 解释。
- 调用点只出现在一段哈希里：与 `UNCHECKED_MUL` 嵌套后 `& 0x7fffffff` 取非负。
""",
        usage=("""L_VAL = UNCHECKED_ADD(UNCHECKED_MUL(L_VAL, UNCHECKED_ADD(UNCHECKED_MUL(UNCHECKED_MUL(L_VAL, L_VAL), 60493), 19990303)), 1376312589) & 0x7fffffff""",
               "ERB/COMMON.ERB:3116"),
        notes=["参数先按 64 位求值再截到 32 位，还是逐次回绕，对嵌套表达式有影响 —— 调用点要求前者"
               "（否则中间值溢出行为不同，哈希结果会变），但无源码可证。"],
    ),
    dict(
        name="UNCHECKED_MUL", form="func", klass="EM",
        sig=["`UNCHECKED_MUL(<a>, <b>)` → 整数（32 位回绕）"],
        semantics="""
- 32 位有符号回绕乘法，与 `UNCHECKED_ADD` 同族。
- 调用点 `RETURNF UNCHECKED_MUL(L_VAL, L_SCALE) / 0x80000000`：结果按**有符号** 32 位
  解释后参与除法（否则 `/ 0x80000000` 恒为 0）。
""",
        usage=("""RETURNF UNCHECKED_MUL(L_VAL, L_SCALE) / 0x80000000""",
               "ERB/COMMON.ERB:3117；嵌套形态见 :3116"),
        notes=["返回值是 32 位有符号还是无符号，调用点的 `& 0x7fffffff` 与 `/ 0x80000000` 组合推定前者。"],
    ),
    dict(
        name="GETPLATFORM", form="func", klass="EM",
        sig=["`GETPLATFORM()` → 整数"],
        semantics="""
- 返回运行平台编号。唯一调用点用它二选一：`==0` 走 `TINPUTNF`，否则走 `INPUT`
  （推定：0 = 该分支针对的平台，具体映射表本地无依据）。
- 名字在四棵 C# 参考树里都 `rg -w` 不到，语义只能从调用点推定。
""",
        usage=("""check_platform = GETPLATFORM()
IF check_platform == 0
	TINPUTNF 20000,2,0,"开始播放DEMO"
ELSE
	INPUT
ENDIF""",
               "ERB/TITLE.ERB:86"),
        notes=["平台编号是「0=Windows / 1=Android」这类约定还是位标志，无依据；实现前按 Emuera 文档补。"],
    ),
    dict(
        name="ModelSet", form="func", klass="PLUGIN",
        sig=["`CALLSHARP ModelSet(<模型API>, <模型Key>, <模型名称>)`"],
        semantics="""
- **不是引擎命令**，是 `plugins/ChatCallSharp.dll` 的插件方法名（`空位.md` 2.3 的导出表：
  类 `ChatCallSharp` 的 `Chat` / `ModelSet` / `JsonGet` / `RegexGet` / `SplitGet` / `Between`）。
- 作用（推定）：设置 AI 对话要用的模型 API 地址、Key 与模型名；需要联网。
- 本移植报的是「未定义的函数 ModelSet」：`CALLSHARP` 语句本身有桩，缺的是
  **方法调用语法**（`CALLSHARP 名字(...)`）。
""",
        usage=("""CALLSHARP ModelSet(模型API, 模型Key, 模型名称)
CALLSHARP Chat(AI对话返回信息,返回对话)""",
               "ERB/DLC/AI对话补丁/对话调用.erb:35-36"),
        notes=["修法不是补 `ModelSet` 这个名字，而是补 `CALLSHARP` 的方法调用解析/查表"
               "（`test/data/commands/CALLSHARP.md` 有语句语义与源码位置）。",
               "插件还能被 `PluginManager.ExecuteLine` 反向执行 ERB —— 那部分语义也不在引擎里。"],
    ),
    dict(
        name="Chat", form="func", klass="PLUGIN",
        sig=["`CALLSHARP Chat(<返回信息>, <返回对话>)`",
             "`CALLSHARP Chat(<返回信息>, <对话次数>, <返回对话>, <选择支1..3>, <评分1..3>)`"],
        semantics="""
- 同样是 `ChatCallSharp.dll` 的插件方法，不是引擎名。
- 两参形态：拿一段对话返回信息，写回对话串；9 参形态（`:53`）额外带对话次数、
  三个选择支与三个评分，用于多轮/带选项的对话（参数含义推定自实参名）。
- 本移植的报错与 `ModelSet` 相同：缺 `CALLSHARP` 方法调用语法，不是缺名字。
""",
        usage=("""CALLSHARP Chat(AI对话返回信息,返回对话)
CALLSHARP Chat(AI对话返回信息,对话次数,返回对话,选择支:0,选择支:1,选择支:2,评分管理:0,评分管理:1,评分管理:2)""",
               "ERB/DLC/AI对话补丁/对话调用.erb:36,53"),
        notes=["调用需要联网，首次运行可能弹安全警告；把它写进自动化场景会带来外部依赖 —— "
               "所以 `in_scene=0`，只登记。"],
    ),
    dict(
        name="ENABLE_INPUT_MACRO", form="bare", klass="B",
        sig=["`ENABLE_INPUT_MACRO`（裸写，无实参）"],
        semantics="""
- 打开**输入框的宏展开**：推定打开后玩家输入里的宏（`%…%` 一类）会被展开再交给脚本。
  本地无文档、无 C# 源码，语义只能从名字与调用上下文推定。
- 真实目录里与 `DISABLE_INPUT_MACRO` 成对包住一段输入（`:823` 关、`:825` 开）。
""",
        usage=("""DISABLE_INPUT_MACRO
; …一次不希望展开宏的输入…
ENABLE_INPUT_MACRO""",
               "ERB/DLC/实用设置补丁/实用设置.ERB:823,825"),
        notes=["裸写无实参 → 装载期「无法解析的行」，所以 `in_scene=0`：写进场景会停在那一行。",
               "和 `TEXT_BGC_OFF` 一样，实现时要同时处理指令表与无参语句形态。"],
    ),
    dict(
        name="DISABLE_INPUT_MACRO", form="bare", klass="B",
        sig=["`DISABLE_INPUT_MACRO`（裸写，无实参）"],
        semantics="""
- 关闭输入框的宏展开（`ENABLE_INPUT_MACRO` 的反操作）；无参数。
- 用途推定：设置里让玩家输入原始文本（如密钥/正则），不希望被当成宏。
- 本地无文档、无 C# 源码。
""",
        usage=("""DISABLE_INPUT_MACRO""",
               "ERB/DLC/实用设置补丁/实用设置.ERB:823"),
        notes=["`in_scene=0`（裸写会中断脚本）；与 `ENABLE_INPUT_MACRO` 同篇互补。"],
    ),
]

# 每个名字在场景文件里的调用形态（用于文档「测试」段与 README 对照）
SCENE = "ERB/06_ERATW_COMMANDS.ERB"
DOC_FORMS = {"cmd": ["cmd"], "func": ["func"], "bare": ["bare"], "cmd+func": ["cmd", "func"]}
FORM_DIR = {"命令": "ext_命令", "式中函数": "ext_式中函数"}


def read_tsv(path):
    rows = {}
    with io.open(path, encoding="utf-8") as fh:
        for line in fh:
            if line.startswith("#") or not line.strip():
                continue
            cols = line.rstrip("\n").split("\t")
            if len(cols) < 6:
                continue
            rows[cols[0]] = {
                "name": cols[0], "kind": cols[1], "hits": cols[2], "first_site": cols[3],
                "in_scene": cols[4].strip() != "0", "status": cols[5],
                "note": cols[6] if len(cols) > 6 else "",
            }
    return rows


def render(row, entry, form):
    status = "ok" if not row["status"].startswith("xfail") else "xfail"
    lines = []
    lines.append("# %s" % row["name"])
    lines.append("")
    lines.append("> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口与真实调用点。"
                 "这些名字在四棵 C# 参考树里都没有实现，语义只能取自 "
                 "`test/data/扩展/` 的登记、作者 changelog 与调用点；没有依据的地方明确标「推定」。")
    lines.append("")
    lines.append("- **类别**：%s" % FORM[entry["form"]])
    lines.append("- **形态**：%s" % form)
    lines.append("- **归属**：%s" % KLASS[entry["klass"]])
    lines.append("- **签名**：")
    for sig in entry["sig"]:
        lines.append("  - %s" % sig)
    lines.append("- **文档来源**：`test/data/commands/`、`functions/` 未收录本篇名字"
                 "（`emuera.em` 参考树亦无对应实现）；依据 `test/data/扩展/空位.md`、"
                 "`变化的命令与表达式.md`、`test_cli筛查.md` 与 `/tmp/logs/eratw-sub-modding` 的真实调用点。")
    lines.append("- **登记**：kind=%s hits=%s first_site=%s in_scene=%d status=%s"
                 % (row["kind"], row["hits"], row["first_site"],
                    1 if row["in_scene"] else 0, status))
    if row["in_scene"]:
        lines.append("- **测试**：`test/example_ext/%s` 里调用一次；装载期诊断由 "
                     "`check_ext_commands.py` 按本行结算（`[XFAIL]` / `[XPASS]`）。" % SCENE)
    else:
        lines.append("- **测试**：**不在场景里调用** —— %s。只在本表登记，结算时打 `[SKIP]`。"
                     % (row["note"] or "脚本里调不到"))
    lines.append("")
    lines.append("## 语义")
    lines.append(entry["semantics"].strip("\n"))
    lines.append("")
    lines.append("## 用法")
    lines.append("")
    if row["in_scene"]:
        lines.append("真实调用点（本移植装载期报未识别，**不能直接跑**）：")
    else:
        lines.append("真实调用点（写进场景会中断脚本，**不能直接跑**）：")
    lines.append("")
    lines.append("```erb")
    lines.append(entry["usage"][0])
    lines.append("```")
    lines.append("")
    lines.append("- 出处：%s（非注释行）" % entry["usage"][1])
    lines.append("")
    lines.append("## 源码实现")
    lines.append("")
    if entry.get("impl"):
        for line in entry["impl"]:
            lines.append("- %s" % line)
    else:
        lines.append("- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w %s` 为空；"
                     "装载期报「%s」。"
                     % (row["name"],
                        {"命令": "未识别的指令", "式中函数": "未定义的函数"}.get(form, "未识别的指令")
                        if row["kind"] != "bare" else "无法解析的行"))
        lines.append("- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中），"
                     "无注册处与实现可引。")
    lines.append("")
    lines.append("```text")
    lines.append("状态：未实现（xfail）")
    lines.append("实现顺序：" + (entry.get("order") or
                                "先定语义（补 test/data/扩展 或 language/ 篇）→ 注册 → "
                                "把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言"))
    lines.append("```")
    lines.append("")
    lines.append("## 备注")
    for note in entry["notes"]:
        lines.append("- %s" % note)
    lines.append("")
    return "\n".join(lines)


def build(tsv_path=TSV):
    rows = read_tsv(tsv_path)
    docs = {}
    for entry in ENTRIES:
        row = rows.get(entry["name"])
        if row is None:
            raise SystemExit("tsv 里没有 %s" % entry["name"])
        if entry["form"] not in DOC_FORMS[row["kind"]]:
            raise SystemExit("%s：文档形态 %s 与 tsv kind=%s 不符"
                             % (entry["name"], entry["form"], row["kind"]))
        form = "命令" if entry["form"] in ("cmd", "bare") else "式中函数"
        path = "%s_%s.md" % (FORM_DIR[form], entry["name"])
        if path in docs:
            raise SystemExit("重复文档：%s" % path)
        docs[path] = render(row, entry, form)
    # 反向：tsv 每行都要有文档
    covered = set(e["name"] for e in ENTRIES)
    missing = sorted(set(rows) - covered)
    if missing:
        raise SystemExit("tsv 这些名字还没有文档元数据：%s" % ", ".join(missing))
    return docs


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--tsv", default=TSV)
    ap.add_argument("--out", default=HERE)
    ap.add_argument("--check", action="store_true", help="只核对，不写盘")
    args = ap.parse_args()

    docs = build(args.tsv)
    drift = []
    for name, text in sorted(docs.items()):
        path = os.path.join(args.out, name)
        old = None
        if os.path.exists(path):
            with io.open(path, encoding="utf-8") as fh:
                old = fh.read()
        if args.check:
            if old is None:
                drift.append("缺：%s" % name)
            elif old != text:
                drift.append("过期：%s" % name)
            continue
        if old != text:
            with io.open(path, "w", encoding="utf-8", newline="\n") as fh:
                fh.write(text)
            print("写入 %s" % name)
    if args.check:
        if drift:
            print("文档与 tsv/生成器不一致：")
            for d in drift:
                print("  - " + d)
            return 1
        print("[PASS] ext 文档 %d 篇与 tsv 同步" % len(docs))
    return 0


if __name__ == "__main__":
    sys.exit(main())