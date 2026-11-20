#!/usr/bin/env python3
"""按 ext_commands.tsv（+ sk_docs.tsv + doc_facts.py）生成逐名文档。

每行 tsv 一篇（`cmd+func` 两篇），共 44 篇：

    ext_命令_<NAME>.md          kind=cmd / bare / cmd+func
    ext_式中函数_<NAME>.md      kind=func / cmd+func

三个事实源，各管一段：

  · `ext_commands.tsv`  → 「登记」行（kind/hits/first_site/in_scene/status），
    `--check` 拿它对表，本脚本不手抄计数；
  · `sk_docs.tsv`       → 文档的**结构化事实**：签名、参数、返回、形态、出处页、
    文档示例文件（`sk_examples/<NAME>.erb`）。由 extract_sk_docs.py 从
    `emuera.sk.doc/docs/Reference/*.md` 提取，不手抄；
  · `doc_facts.py`      → 文档正文的**散文转录**（规格、参数表含义、返回码、Skia 变更），
    每条带〔页名〕出处；另有 `CONFLICTS` 记「文档 vs eratw 写法」的真冲突。

语义因此分两层渲染：「### 文档记载」（权威）在前，「### 调用点观察」（这个游戏怎么用）
在后；冲突在「## 备注」里用 ⚠ 标出。四棵 C# 参考树里都没有这些名字，所以没有源码可引 ——
这也是为什么文档层必须单独存在，而不是把两者混成一段「推定」。

「用法」至少三段：场景里那一行 + 最短调用 + 文档示例 + 真实上下文（有的话），
真实片段一律注明 `文件:行`。本移植**装载期就报未识别**，所以都标「不能直接跑」，
不冒充可执行示例（`test/data/**` 的 erb 块会被 gen_doc_examples.py 收进场景 21，
本目录不在其扫描范围）。

用法：
    python3 test/扩展/gen_ext_docs.py            # 写盘
    python3 test/扩展/gen_ext_docs.py --check    # 只核对，不写
"""
import argparse
import io
import os
import sys

sys.dont_write_bytecode = True      # 导入 doc_facts 时别在仓库里留下 __pycache__

HERE = os.path.dirname(os.path.abspath(__file__))
TSV = os.path.join(HERE, "ext_commands.tsv")
# 文档提取物（extract_sk_docs.py 生成）与调用形态 (ext_calls.tsv)
SK_DOCS = os.path.join(HERE, "sk_docs.tsv")
CALLS = os.path.join(HERE, "ext_calls.tsv")
sys.path.insert(0, HERE)
import doc_facts                                        # noqa: E402  (同目录的手写转录)
import extract_sk_docs                                  # noqa: E402  (复用它的形态判定)

KLASS = {
    "DOTNET": "dotnet 版新增（类 A'：`emuera.sk.doc` 标 Icondotnet，蛇版之外的另一条来源）",
    "A": "蛇版新增（类 A：作者 changelog 明写新增，基线无此名）",
    "B": "基线外·来源未定（类 B：四棵 C# 参考树都没有，作者未声称新增）",
    "EM": "基线外·来源未定（类 B；`test/data/扩展/test_cli筛查.md` §9 另归为「EM 基线但本移植缺」）",
    "PLUGIN": "插件方法名（不是引擎命令；缺的是 `CALLSHARP` 的方法调用语法）",
    "etc": "第三方贡献（类 A'：文档图标 `Iconetc`，既不是蛇版也不是 dotnet）",
}

# 文档图标 → 归属。文档比本目录早先的「类 B：来源未定」权威：图标就是来源。
ICON_KLASS = {
    "SK": "A",
    "dotnet": "DOTNET",
    "Emuera": "EM",
    "EM": "EM",
    "EE": "EE",
    "etc": "etc",
}
KLASS_EXTRA = {
    "EE": "EE 版（`IconEE`：Enter's Edition）",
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
- `qol_db.ERB:61` 只给名字不给连接串 —— 文档说省略 `connectionString` 就是**内存库**
  （`Data Source=:memory:`），所以那一处连的是临时库（同名连接已存在时也返回 1）。
- 同名连接在 `qol_card.ERB:49` 与 `:159` 各调一次：返回 1 不代表「新开」，文档说同名已存在也返 1。
- 所有调用点都是语句形态、都不看返回值；文档给了返回值（成功 1、失败抛错）。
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
        notes=["绑定值的类型规则文档给了：**所有参数按字符串传**，SQLite 按列型自己转 —— "
               "这就是调用点到处 `TOSTR(...)` 的原因；`SQL_ESCAPE`（单引号加倍）是同页的兜底函数。"],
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
        notes=["文档示例把 ID 直接存进普通整数变量（`LOCAL = SQL_EXECUTE_READER(...)`），"
               "说明它就是个槽位号，不是对象；跨连接复用同一 ID 文档没写（推定不合法）。"],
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
- 取**当前行**第 N 列（列号 0 起）的整数；文档规定判 NULL 要用 `SQL_READER_ISNULL` 先问，
  `GET_LONG` 遇 NULL 返回什么它没写。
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
        notes=["XML 结构文档给了：`<map><p><k>键</k><v>值</v></p></map>`，导入时**自动建表** "
               "`k TEXT PRIMARY KEY, v TEXT` 并 `INSERT OR REPLACE`（所以重复导入是覆盖）；"
               "同页还有 `SQL_IMPORT_DT_XML` / `SQL_EXPORT_*` / `SQL_IMPORT_XML_CUSTOM`，eratw 零调用。"],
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
- 第一参数是 SOUND 通道号 0..9；**`-1` = BGM 通道**（文档明写；changelog 只写了 SOUND，
  `-1` 这件事是文档补上的，调用点里也确实紧跟 `BGM_PLAY`）。
""",
        usage=("""GETSOUNDORBGMINFO -1,(ARG+1)

L_总时长 = GETSOUNDORBGMINFO(-1,1)
L_播放中 = GETSOUNDORBGMINFO(-1,3)""",
               "ERB/DLC/音乐补丁/音乐播放.ERB:469（语句）、ERB/SHOP関連/TEST.ERB:71-73（函数）"),
        notes=["单位与值域文档给了：时长/位置是毫秒，音量 0–100，速度是百分比（100=原速），"
               "状态 0=暂停/1=在放。没在放的通道、越界通道返回什么，文档没写。"],
    ),
    dict(
        name="GETSOUNDORBGMINFO", form="func", klass="A",
        sig=["`GETSOUNDORBGMINFO(<通道>, <信息类>)` → 整数",
             "`GETSOUNDORBGMINFO(<通道>)` → 整数，同时写 `RESULT:0..4`"],
        semantics="""
- 函数形态返回所请求的那一项。第二参数**省略时**：文档说 `RESULT:0..4` 依次写全 5 项、
  返回值是 `RESULT:0`（总时长）—— 也就是说省略第二参数时它照样有副作用。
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
- 返回：成功 `1`、非法 `action` 时 `-2`（文档；`SOUNDCONTROL` 才多一个非法通道的 `-1`）。
- 命令 / 行内函数两种写法均有效。
""",
        usage=("""BGMCONTROL 3, 200, 0
; 3 = 变速，200 = 200%，第三参数给出 => 按 changelog 字面「音调随速度改变」""",
               "ERB/SHOP関連/TEST.ERB:200"),
        notes=["`200` 是百分比（文档：`speed` パーセント、100=原速），不是千分比。",
               "第三参数是 `preservePitch`：0=变调、1=保持音调，**省略时为 1**。"],
    ),
    dict(
        name="SETIMAGELAYERL", form="cmd", klass="A",
        sig=["`SETIMAGELAYERL <sprite 名>, <depth>, <xpos>, <ypos>[, <width>, <height>, <opacity>]`"],
        semantics="""
- `SETIMAGELAYER` 的后缀指令（v7.3.1+）：**始终锚定当前显示行**（`GetLineNo`，
  v7.3.1 从 `LineCount` 改过来以修 Y 轴偏移），自动跟随滚动；`xpos`/`ypos` 是
  相对行位置的偏移（`Flan_UI.ERB:164` 的行内注释）。
- 调用点都是 8 个实参全给（`L_FRAME_W, L_FRAME_H, 255`），没见过用空参吃默认值的写法；
  另有一处专门用负深度把图层压到文字前面（`Flan_UI.ERB:343` 用 `-11`）。
- sprite 必须先 `SPRITECREATE`（调用点都在同一段绘制流程里先建后设）。
""",
        usage=("""SETIMAGELAYERL @"flan_frame_{L_FRAME_GID}", 1, (0 - L_FRAME_PAD_X - L_SHAPE_SHIFT), (0 - L_FRAME_PAD_Y), L_FRAME_W, L_FRAME_H, 255""",
               "ERB/魔改内容/PRINT系/Flan_UI.ERB:167；行锚定用法见同文件 :325/:343"),
        notes=["负 depth、width/height 为 0 的精确含义以 `图层渲染应用TODO手册.md` 与 changelog 为准；"
               "本移植连 `SETIMAGELAYER` 都没有（`rg -w` 在 `src/eraengine` 为空）。"],
    ),
    dict(
        name="BITMAP_CACHE_ENABLE", form="cmd", klass="etc",
        sig=["`BITMAP_CACHE_ENABLE <0|1>`（语句形态，返回值忽略）",
             "`BITMAP_CACHE_ENABLE(<0|1>)` → 整数（式中函数形态，恒返 0）"],
        semantics="""
- 位图缓存开关：非 0 打开、0 关闭。**语义与源码在 `test/data` 已有完整一篇** ——
  见 [`../../data/functions/BITMAP_CACHE_ENABLE.md`](../../data/functions/BITMAP_CACHE_ENABLE.md)
  （`emuera.em` 独有；设置写在 `bitmapCacheEnabledForNextLine`，而该字段从不清零，
  所以实际是「此后所有行」）。
- 真实目录只作**语句**用（前后配对 `1` / `0` 包住一段绘制）。
- 文档（`BITMAP_CACHE_ENABLE.md`，作者 JukesBouver99，图标 `Iconetc`）补了两件本地没有的事：
  ① 副作用「文本显示位置可能偏移」；② **Skia 把它从式中関数改成了命令**（返回なし），
  所以 `RESULT = BITMAP_CACHE_ENABLE(1)` 这种 EM+EE 老写法在蛇版下编译不过。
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
        name="TEXT_BGC_ON", form="cmd", klass="A",
        sig=["`TEXT_BGC_ON <颜色>, <不透明度>`（eratw 的 2 参写法）",
             "`TEXT_BGC_ON R, G, B, Alpha%`（文档的 4 参写法）"],
        semantics="""
- 打开**文本背景色**，对其后所有行生效，直到 `TEXT_BGC_OFF`；只能整行（span 级背景得走
  HTML 内联样式），且没有 save/restore 嵌套 —— 设新色就是覆盖旧色。
- 不透明度文档写的是 **0..100**（0 全透明、100 不透明），与调用点的
  `LIMIT(衬底透明度 * 10 + 1, 1, 100)` 值域一致（那是脚本自己夹在 1..100）。
- **参数个数与文档冲突**：文档是 `R, G, B, Alpha%` 四个参数，eratw 只传两个
  （`颜色整数, 不透明度`）。实现前必须定：吃 2 参（eratw 的写法）还是 4 参（文档的写法），
  或者两者都认。⚠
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
- **NF = NoFocus**（文档定义）：进 `WaitInputNoFocus`，不做文本框位置对齐、**不强推滚动**，
  玩家可以自由回看历史；超时机制、按钮高亮、原生输入管线与 `TINPUTS` 完全一致。
- 本地更新记录 `更新内容 4.956~汉化.erb:265`（「新增 INPUT 系 NF 后缀指令族」）只给了名字，
  含义是文档补上的 —— 这条记录与文档**不冲突**，只是不完整。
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
- **NF = NoFocus**（文档）：与 `TINPUT` 同参同返回，只是不强推滚动；文档明确「命令のみ対応」。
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
- 一次送入**多条输入**：文档确认 `\\n` 会分段，每段各对应**一次**输入等待（唯一调用点送
  `"-1"` + 一段宏预设文本，正好是两次输入）；`\\e` 被识别成 MesSkip（跳过等待）。
- 返回恒 `0`；`WaitInput` 与 `WaitInputNoFocus`（NF 后缀）都生效；`CanRestructure=false`，
  不参与常量折叠。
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
- 单位是**毫秒**（文档），返回的就是 `SETANIMETIMER` 设的那个间隔；`SETANIMETIMER` 侧有
  完整文档（[`../../data/functions/SETANIMETIMER.md`](../../data/functions/SETANIMETIMER.md)），
  两边现在对得上。
- 文档还写了三件调用点看不出来的事：`TINPUT` 这类**带超时**的命令期间不重绘；不受配置
  「フレーム毎秒」影响；不受 `REDRAW` 抑止影响；实际间隔比设定略慢，所以设定值要比动画
  `delay` 小得多。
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
        name="ROUND", form="func", klass="A",
        sig=["`ROUND(<值>)` → 数值"],
        semantics="""
- 四舍五入。调用点一律在外面再套 `TOINT`（`TOINT(ROUND(值))`），说明返回值不是整数型；
  也有一处直接 `值 = ROUND(…)`（`值` 是浮点）。
- 舍入方向文档明写 `MidpointRounding.AwayFromZero`：0.5 向**远离 0** 的方向进位
  （`2.5→3`、`-2.5→-3`）；同组还有 `FLOOR`/`CEIL`。
""",
        usage=("""锻税_值_整数 = TOINT(ROUND(值))
值 = ROUND(锻税_贡品基额 * POWER(1.4, ARG - 1))""",
               "ERB/DLC/小游戏/锻税.ERB:3137、:3322"),
        notes=["`test_cli筛查.md` 把它和 `UNCHECKED_*`/`GETPLATFORM` 一起归为「EM 基线但本移植缺」；"
               "但四棵 C# 参考树里都 `rg -w` 不到这个名字 —— 两种口径不一致，实现时按 Emuera 文档补。"],
    ),
    dict(
        name="UNCHECKED_ADD", form="func", klass="A",
        sig=["`UNCHECKED_ADD(<a>, <b>)` → 整数（32 位回绕）"],
        semantics="""
- C# `unchecked` 语义的加法：溢出**回绕**、不抛不告警（文档）。普通 `+`/`*` 在蛇版里被
  SafeArithmetic 保护（溢出告警并 clamp 到 `Long.Max/Min`），所以要回绕才用这一族。
- ⚠ **位宽有冲突**：文档说普通运算的边界是 `Long.MaxValue`/`Long.MinValue`（即 64 位），
  而调用点那段哈希用 `& 0x7fffffff` / `/ 0x80000000`，只有 **32 位有符号回绕**才成立。
  实现前必须实测（或按 64 位实现并接受哈希结果与 eratw 不同）。
- 调用点只出现在一段哈希里：与 `UNCHECKED_MUL` 嵌套后 `& 0x7fffffff` 取非负。
""",
        usage=("""L_VAL = UNCHECKED_ADD(UNCHECKED_MUL(L_VAL, UNCHECKED_ADD(UNCHECKED_MUL(UNCHECKED_MUL(L_VAL, L_VAL), 60493), 19990303)), 1376312589) & 0x7fffffff""",
               "ERB/COMMON.ERB:3116"),
        notes=["嵌套表达式的中间值按几位回绕，直接决定哈希结果 —— 32 位与 64 位算出来是两个不同的数，"
               "这是本族唯一必须实测的点（文档只说了「unchecked」，没说位宽）。"],
    ),
    dict(
        name="UNCHECKED_MUL", form="func", klass="A",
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
        name="GETPLATFORM", form="func", klass="A",
        sig=["`GETPLATFORM()` → 整数"],
        semantics="""
- 返回运行平台编号，文档给了完整表：`0` Windows / `1` Android / `2` iOS / `3` macOS /
  `4` Linux / `5` Unknown；`CanRestructure=true`（可常量折叠）。
- 唯一调用点用它二选一：`==0` 走 `TINPUTNF`，否则走 `INPUT` —— 也就是**只在 Windows
  用 TINPUTNF**（其它平台退回不带超时的 `INPUT`）。
""",
        usage=("""check_platform = GETPLATFORM()
IF check_platform == 0
	TINPUTNF 20000,2,0,"开始播放DEMO"
ELSE
	INPUT
ENDIF""",
               "ERB/TITLE.ERB:86"),
        notes=["编号不是位标志，是枚举（0..5），文档与调用点互不矛盾。"],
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
- **恢复输入宏解析**（文档）：也就是默认状态。恢复的是 `PressEnterKey` 原本那套 ——
  `(...)` 重复宏、`\\n` 分段、`\\e` MesSkip；无参，返回恒 `0`，`CanRestructure=false`。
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
- 关掉**所有输入**（文本框 + `SEQUENCEINPUT`）的宏解析（文档）：输入原样当一段文本收下，
  `(...)` 重复、`\\n` 分段、`\\e` 跳过统统不做；无参，返回恒 `0`。
- 默认状态是**开**（与 `PressEnterKey` 原行为一致），用 `ENABLE_INPUT_MACRO` 回到默认。
""",
        usage=("""DISABLE_INPUT_MACRO""",
               "ERB/DLC/实用设置补丁/实用设置.ERB:823"),
        notes=["`in_scene=0`（裸写会中断脚本）；与 `ENABLE_INPUT_MACRO` 同篇互补。"],
    ),
]

# 逐篇「用法」里的补充示例：key = (名字, 形态)。每项
# (小标题, 说明, erb 代码, 出处)；第一段（最短调用）来自 ENTRIES[*]["usage"]。
# 代码一律从真实目录的非注释行摘录（缩进/注释保留），并注明文件:行。
EXAMPLES = {
    ("SQL_CONNECT", "命令"): [
        ("建连后建表、再读版本（初始化链）",
         "一次建连，紧接着用**同一个连接名**建表与查询 —— 连接名就是后续所有 `SQL_*` 的句柄。",
         r'''SQL_CONNECT "QOL_CARD", "Data Source=plugins/qol_card.db"
SQL_EXECUTE_NONQUERY "QOL_CARD", "CREATE TABLE IF NOT EXISTS _meta (key TEXT PRIMARY KEY, value TEXT)"
L_VER '= SQL_P_EXECUTE_SCALAR_STRING("QOL_CARD", "SELECT value FROM _meta WHERE key = 'card_schema_version'")''',
         "ERB/魔改内容/qol/qol_card.ERB:49-51"),
        ("同一连接名再次调用（重进设置界面）",
         "重复调用不报错，后续查询继续用同名连接（推定：等价于重开/复用）。",
         r'''SQL_CONNECT "QOL_CARD", "Data Source=plugins/qol_card.db"''',
         "ERB/魔改内容/qol/qol_card.ERB:159"),
    ],
    ("SQL_EXECUTE_NONQUERY", "命令"): [
        ("用事务包住批量注册，最后 VACUUM",
         "非查询语句的典型组合：`BEGIN TRANSACTION` → 多次注册 → `COMMIT` → `VACUUM`。",
         r'''SQL_EXECUTE_NONQUERY "QOL_DISH_DB", "BEGIN TRANSACTION"
CALL QOL_PHARMA_RANK_REGISTER
CALL QOL_CRAFT_COND_REGISTER
CALL QOL_RECIPE_DATA_REGISTER
SQL_P_EXECUTE_NONQUERY "QOL_DISH_DB", @"INSERT OR REPLACE INTO _meta (key, value) VALUES ('pharma_schema_version', '{NOW_VERSION}')"
SQL_EXECUTE_NONQUERY "QOL_DISH_DB", "COMMIT"
SQL_EXECUTE_NONQUERY "QOL_DISH_DB", "VACUUM"''',
         "ERB/魔改内容/qol/qol_PHARMACY.ERB:208-213"),
    ],
    ("SQL_P_EXECUTE_NONQUERY", "命令"): [
        ("真实写法：ERB 侧先展开 FORM，再整条交给 P 版",
         "调用点全部是 `@\"…{VAR}…\"`：`{}` 在进 SQL 之前就被 ERB 展开了，所以这一段等价于拼接式。",
         r'''SQL_P_EXECUTE_NONQUERY "QOL_DISH_DB", @"INSERT OR REPLACE INTO _meta (key, value) VALUES ('pharma_schema_version', '{NOW_VERSION}')"''',
         "ERB/魔改内容/qol/qol_PHARMACY.ERB:212；同文件 :113/:169/:196 同形"),
        ("参数化写法（按 2026-04-26 的绑定语义，推定）",
         "`@0` 由第二个实参绑定；真实目录没有这种写法，但同族的 "
         "`SQL_P_EXECUTE_SCALAR_LONG` 有（见该篇）。",
         r'''SQL_P_EXECUTE_NONQUERY "QOL_DISH_DB", "INSERT INTO _meta (key, value) VALUES (@0, @1)", "pharma_schema_version", NOW_VERSION''',
         "推定；绑定形态的真实依据见 ERB/DLC/生活系统大修/生活系统_隙间渔获.ERB:308"),
    ],
    ("SQL_EXECUTE_READER", "式中函数"): [
        ("遍历整表：READ → GET_* → CLOSE",
         "游标句柄存普通变量；`WHILE` 里按列号取，结束后关闭。这段是 SQL 族最常见的一屏代码。",
         r'''L_READER = SQL_EXECUTE_READER("QOL_CARD", "SELECT effect_id, func_name, trigger_mask, priority FROM QOL_CARD_EFFECT_DB ORDER BY effect_id")
WHILE SQL_READER_READ(L_READER)
	L_ID = SQL_READER_GET_LONG(L_READER, 0)
	IF L_ID >= 0 && L_ID < CARD_EFFECT_ID_MAX
		CARD_EFFECT_FUNCS:L_ID '= SQL_READER_GET_STRING(L_READER, 1)
		CARD_EFFECT_MASK:L_ID = SQL_READER_GET_LONG(L_READER, 2)
		CARD_EFFECT_PRIORITY:L_ID = SQL_READER_GET_LONG(L_READER, 3)
	ENDIF
WEND
SQL_READER_CLOSE L_READER''',
         "ERB/魔改内容/qol/qol_card.ERB:84-92"),
    ],
    ("SQL_P_EXECUTE_READER", "式中函数"): [
        ("带两个绑定参数的游标（寻路批量加载）",
         "`@0/@1/@2` 依次对应后三个实参；实参先 `TOSTR`。",
         r'''L_READER = SQL_P_EXECUTE_READER(GRAPH_DB_NAME, "SELECT target, distance, previous FROM GRAPH_DISTANCE WHERE map_id = @0 AND source = @1 AND distance != @2", TOSTR(L_MAPID), TOSTR(L_SOURCE_IDX), TOSTR(GRAPH_UNREACHABLE))
WHILE SQL_READER_READ(L_READER)
	L_CURRENT_IDX = SQL_READER_GET_LONG(L_READER, 0)
	L_DIST_ARR:L_CURRENT_IDX = SQL_READER_GET_LONG(L_READER, 1)
	L_PREV_ARR:L_CURRENT_IDX = SQL_READER_GET_LONG(L_READER, 2)
WEND
SQL_READER_CLOSE L_READER''',
         "ERB/魔改内容/qol/qol_graph_query.ERB:93-99"),
    ],
    ("SQL_EXECUTE_SCALAR_STRING", "式中函数"): [
        ("按主键取一个字符串（汉化词表）",
         "单值查询直接进字符串变量；取不到时按调用点看是空串（这里用 `%SAFE_NAME%` 拼键）。",
         r'''TR_RESULT '= SQL_EXECUTE_SCALAR_STRING("TR_DB", @"SELECT v FROM CSV_MAP WHERE k = '%SAFE_NAME%';")
IF TR_RESULT == ""
	; 词表没命中
ENDIF''',
         "ERB/魔改内容/TRANSLATION/CSV.ERB:9-11"),
    ],
    ("SQL_P_EXECUTE_SCALAR_STRING", "式中函数"): [
        ("不带绑定参数也合法（读 schema 版本）",
         "P 版的绑定参数是可选尾巴；两参数形态在初始化里当下标量查询用。",
         r'''L_VER '= SQL_P_EXECUTE_SCALAR_STRING("QOL_CARD", "SELECT value FROM _meta WHERE key = 'card_schema_version'")''',
         "ERB/魔改内容/qol/qol_card.ERB:51"),
        ("带绑定参数（取配方材料串）",
         "`@0` 由 `PRODUCT_ID` 绑定，`@1` 由 `RECIPE_NUM` 绑定。",
         r'''INGS '= SQL_P_EXECUTE_SCALAR_STRING("QOL_DISH_DB", "SELECT ingredients FROM QOL_CRAFT_RECIPE WHERE product_id = @0 AND recipe_num = @1", PRODUCT_ID, RECIPE_NUM)''',
         "推定形态；真实调用点用 FORM 展开：ERB/魔改内容/qol/qol_PHARMACY.ERB:385"),
    ],
    ("SQL_P_EXECUTE_SCALAR_LONG", "式中函数"): [
        ("两次读取，再用结果算尺寸区间",
         "同一连接、同一张表各取一列；返回值直接进 `LOCAL`/`LOCAL:1`，随后参与算术。",
         r'''LOCAL = SQL_P_EXECUTE_SCALAR_LONG("QOL_DISH_DB", "SELECT size_a FROM QOL_FISH_DB WHERE fish_id = @0", TOSTR(评鱼种))
LOCAL:1 = SQL_P_EXECUTE_SCALAR_LONG("QOL_DISH_DB", "SELECT size_b FROM QOL_FISH_DB WHERE fish_id = @0", TOSTR(评鱼种))
;可能尺寸区间：[size_b, size_a-1]；比例=相对位置
LOCAL:2 = LOCAL - 1 - LOCAL:1
SIF LOCAL:2 <= 0
	LOCAL:2 = 1
LOCAL = (评尺寸 - LOCAL:1) * 100 / LOCAL:2''',
         "ERB/DLC/生活系统大修/生活系统_隙间渔获.ERB:308-314"),
    ],
    ("SQL_READER_READ", "式中函数"): [
        ("行循环 + 计数 + 按列打印",
         "`WHILE SQL_READER_READ(reader)` 一行一次；循环体里混用 GET_LONG/GET_STRING。",
         r'''row_count = 0
WHILE SQL_READER_READ(reader)
	row_count ++
	PRINTFORM #{SQL_READER_GET_LONG(reader, COL_RECIPE_PRODUCT_ID), 5}
	PRINTFORM  %SQL_READER_GET_STRING(reader, COL_RECIPE_INGREDIENTS), 30%
	PRINTFORM  x{SQL_READER_GET_LONG(reader, COL_RECIPE_AMOUNT)}
	PRINTL 
WEND
SQL_READER_CLOSE reader''',
         "ERB/魔改内容/qol/qol_PHARMACY.ERB:1059-1070"),
    ],
    ("SQL_READER_GET_LONG", "式中函数"): [
        ("按列号取整数并写进数组",
         "列号从 0 起；同一行可以先取 ID，再用 ID 当数组下标。",
         r'''L_ID = SQL_READER_GET_LONG(L_READER, 0)
IF L_ID >= 0 && L_ID < CARD_EFFECT_ID_MAX
	CARD_EFFECT_MASK:L_ID = SQL_READER_GET_LONG(L_READER, 2)
	CARD_EFFECT_PRIORITY:L_ID = SQL_READER_GET_LONG(L_READER, 3)
ENDIF''',
         "ERB/魔改内容/qol/qol_card.ERB:85-90（节选，略去第 87 行的 GET_STRING）"),
    ],
    ("SQL_READER_GET_STRING", "式中函数"): [
        ("嵌在 PRINTFORM 里按列输出",
         "字符串列可以直接 `%…%` 输出，也可以 `'=` 赋值。",
         r'''PRINTFORM  %SQL_READER_GET_STRING(reader, COL_RECIPE_INGREDIENTS), 30%
PRINTFORM  Cond:%SQL_READER_GET_STRING(reader, COL_META_COND_TYPE)%''',
         "ERB/魔改内容/qol/qol_PHARMACY.ERB:1063、:1086"),
    ],
    ("SQL_READER_ISNULL", "式中函数"): [
        ("NULL 行直接跳过（SIF + CONTINUE）",
         "`SIF` 后面只跟一条语句；这里靠 `CONTINUE` 跳过整行。",
         r'''WHILE SQL_READER_READ(reader)
	SIF SQL_READER_ISNULL(reader, COL_META_ITEM_ID)
		CONTINUE
	row_count ++
	PRINTFORM #{SQL_READER_GET_LONG(reader, COL_META_ITEM_ID), 5}
WEND''',
         "ERB/魔改内容/qol/qol_PHARMACY.ERB:1080-1085"),
    ],
    ("SQL_READER_CLOSE", "命令"): [
        ("循环结束后关闭游标",
         "`WEND` 之后立刻关；句柄不再复用。",
         r'''WHILE SQL_READER_READ(L_READER)
	L_ID = SQL_READER_GET_LONG(L_READER, 0)
WEND
SQL_READER_CLOSE L_READER''',
         "ERB/魔改内容/qol/qol_card.ERB:85-92"),
    ],
    ("SQL_IMPORT_MAP_XML", "命令"): [
        ("建连后导入两张词表",
         "两条导入共用一个连接；MAP 名（`CSV_MAP`/`TASTE_MAP`）是后续 `MAP_*` 读的键。",
         r'''SQL_CONNECT "TR_DB"
SQL_IMPORT_MAP_XML "TR_DB", "CSV_MAP", "plugins/tw_csv_chs.xml"
SQL_IMPORT_MAP_XML "TR_DB", "TASTE_MAP", "plugins/tw_taste_chs.xml"''',
         "ERB/魔改内容/qol/qol_db.ERB:61-63"),
    ],
    ("GETSOUNDORBGMINFO", "命令"): [
        ("语句形态 + RESULT：包成查询函数",
         "语句形态把值写进 `RESULT`，调用点再 `RETURNF RESULT` 把它变成函数；"
         "`ARG+1` 就是信息类 1..5。BGM 用通道 `-1`，SOUND 用通道 `0`。",
         r'''@BGM_PLAYING_INFO(ARG)
#FUNCTION
IF 循环模式
	GETSOUNDORBGMINFO -1,(ARG+1)
ELSE
	GETSOUNDORBGMINFO 0,(ARG+1)
ENDIF
RETURNF RESULT''',
         "ERB/DLC/音乐补丁/音乐播放.ERB:464-472"),
    ],
    ("GETSOUNDORBGMINFO", "式中函数"): [
        ("变速前后各读一次速度（验证生效）",
         "`(-1,5)` 读 BGM 速度；`BGMCONTROL` 之后同一个读数变了，说明变速真的落到通道上。",
         r'''L_总时长 = GETSOUNDORBGMINFO(-1,1)
L_当前进度 = GETSOUNDORBGMINFO(-1,2)
L_播放中 = GETSOUNDORBGMINFO(-1,3)
L_速率百分比 = GETSOUNDORBGMINFO(-1,5)
PRINTFORML AUDIO5:SPEED:PLAY dur={L_总时长} cur={L_当前进度} playing={L_播放中} speedpct={L_速率百分比}
BGMCONTROL 3, 200, 0
L_速率百分比 = GETSOUNDORBGMINFO(-1,5)''',
         "ERB/SHOP関連/TEST.ERB:193-201"),
    ],
    ("BGMCONTROL", "命令"): [
        ("变速 200%，再用 GETSOUNDORBGMINFO 验证",
         "第 4 行读到的 `speedpct` 应与设置值对应（200）；第三参数给出，按 changelog "
         "字面「音调随速度改变」。",
         r'''L_速率百分比 = GETSOUNDORBGMINFO(-1,5)
PRINTFORML AUDIO5:SPEED:APPLY speedpct={L_速率百分比}
WAIT
BGMCONTROL 3, 200, 0
L_速率百分比 = GETSOUNDORBGMINFO(-1,5)
PRINTFORML AUDIO5:SPEED:AFTER speedpct={L_速率百分比}''',
         "ERB/SHOP関連/TEST.ERB:199-203"),
    ],
    ("SETIMAGELAYERL", "命令"): [
        ("图形帧贴到当前行（7 参数）",
         "xpos/ypos 是**相对当前行**的偏移；xpos 额外扣掉 `ShapePositionShift` 才能和 "
         "HTML `div` 的可见内容对齐（调用点自己的注释）。",
         r'''; SETIMAGELAYERL 始终锚定当前行（LINECOUNT），xpos/ypos 为相对行位置的偏移
SPRITECREATE @"flan_frame_{L_FRAME_GID}", L_FRAME_GID
SETIMAGELAYERL @"flan_frame_{L_FRAME_GID}", 1, (0 - L_FRAME_PAD_X - L_SHAPE_SHIFT), (0 - L_FRAME_PAD_Y), L_FRAME_W, L_FRAME_H, 255''',
         "ERB/魔改内容/PRINT系/Flan_UI.ERB:163-167"),
        ("6 参数（省略 opacity）+ 负 depth",
         "宽高传 0 表示用 sprite 原尺寸（推定，来自调用点）；负 depth 把图层压到基准层下面。",
         r'''SETIMAGELAYERL L_SPRITE_NAME, -11, 0, L_LINE_NO, 0, 0
SETIMAGELAYERL L_SPRITE_NAME, -12, 200, L_LINE_NO, 0, 0''',
         "ERB/魔改内容/PRINT系/Flan_UI.ERB:343-354"),
    ],
    ("BITMAP_CACHE_ENABLE", "命令"): [
        ("包住一段地图绘制（开 → 绘制 → 关）",
         "前后配对，作用范围就是中间那段绘制；位图缓存只影响重绘性能，不改游戏状态。",
         r'''VARSET MAP, "NULL"
VARSET COLOR, "0"
BITMAP_CACHE_ENABLE 1
; …地图绘制…
BITMAP_CACHE_ENABLE 0''',
         "ERB/COLOREDMAPS/DRAW_COLOREDMAP.ERB:34-37,156"),
    ],
    ("TEXT_BGC_ON", "命令"): [
        ("按天气色和衬底透明度打开",
         "颜色来自 `GET_MAP_WEATHER_BGCOLOR()`，不透明度由设置项换算后 `LIMIT` 到 1..100。",
         r'''IF 背景展示开关 && 高亮背景图开关
	CALL 背景展示
	TEXT_BGC_ON GET_MAP_WEATHER_BGCOLOR(), LIMIT(衬底透明度 * 10 + 1, 1, 100)
ELSE
	CALL 背景展示
ENDIF''',
         "ERB/DLC/背景图补丁/地点转换.ERB:53-58"),
    ],
    ("TEXT_BGC_OFF", "命令"): [
        ("每次重绘前先关掉（首屏这一行就是断点）",
         "背景图函数开头先 `TEXT_BGC_OFF` 清掉上一次的颜色，需要时再按开关重新 `ON`。",
         r'''CBGCLEAR
GDISPOSE LAST_BGI_GID
TEXT_BGC_OFF
; …重建背景图…
SIF 高亮背景图开关
	TEXT_BGC_ON GET_MAP_WEATHER_BGCOLOR(), LIMIT(衬底透明度 * 10 + 1, 1, 100)''',
         "ERB/魔改内容/QOL_IMAGE.ERB:2537-2539,2566-2568"),
    ],
    ("TINPUTSNF", "命令"): [
        ("帧循环：超时 → RESULTS=UPDATE → 查 MOUSEB 决定暂停/推进",
         "超时不是错误，是动画时钟：`RESULTS` 等于默认串就说明这一帧到点了。",
         r'''IF ANIMATERECOLOREDMAPS > 0 && !QOL_TIMESTOP_IS_ACTIVE()
	IF HOVER_PAUSE
		TINPUTSNF 2000, "UPDATE", 0, ""
	ELSE
		TINPUTSNF ANIMATERECOLOREDMAPS, "UPDATE", 0, ""
	ENDIF
ELSE
	INPUTS
ENDIF

; 悬停状态检测（仅超时时更新标志，不跳过输入处理）
IF RESULTS == "UPDATE"
	IF MOUSEB() != ""
		; 鼠标在按钮上 → 暂停动画
		HOVER_PAUSE = 1
	ELSE
		HOVER_PAUSE = 0
	ENDIF
ENDIF''',
         "ERB/魔改内容/qol/qol_MAP.ERB:50-66"),
        ("5 参数：带鼠标标志",
         "第 5 参传 1，表示这段等待接受鼠标输入（与 `TINPUTS` 的第 5 参同位置）。",
         r'''TINPUTSNF 2000, "UPDATE", 0, "", 1''',
         "ERB/魔改内容/qol/qol_MAP.ERB:711"),
    ],
    ("TINPUTNF", "命令"): [
        ("标题画面按平台二选一",
         "`GETPLATFORM()==0` 走 20 秒超时的数值输入（默认值 2 = 菜单「DEMO」），否则普通 `INPUT`。",
         r'''check_platform = GETPLATFORM()
IF check_platform == 0
	TINPUTNF 20000,2,0,"开始播放DEMO"
ELSE
	INPUT
ENDIF
SELECTCASE RESULT
	CASE 0
		; 继续游戏
	CASE 2
		CALL BADAPPLE
ENDSELECT''',
         "ERB/TITLE.ERB:86-92"),
    ],
    ("SEQUENCEINPUT", "命令"): [
        ("一次送两条输入：先 -1 再宏预设",
         "调用后回到主循环，下一次 `INPUT` 先拿到 `-1`（退出/返回），再拿到宏文本 —— "
         "正好是两次输入（推定：`\\n` 分隔、按序入队）。",
         r'''ELSEIF 实用设置开关 && RESULT == -811 && Setting_FLAG:快速施法 && INRANGE(MACRO_INDEX, 1, 5)
	SEQUENCEINPUT @"-1\n%MACRO_PRESET:MACRO_INDEX%"
''',
         "ERB/コマンド関連/USERCOM.ERB:176-177"),
    ],
    ("GETANIMETIMER", "式中函数"): [
        ("存旧值 → 临时改帧间隔 → 还原",
         "动图播放期间把重绘间隔压到 30ms，播放完 `SETANIMETIMER` 回旧值；"
         "`GETANIMETIMER()` 读的就是这个间隔。",
         r'''LOCAL = CURRENTREDRAW()
L_TIMER = GETANIMETIMER()
REDRAW 0
SETANIMETIMER 30
CALL PRINT_IMAGE,ARGS,1000*默认角色画像横幅/180
WAIT
CLEARLINE 10*默认角色画像横幅/180
REDRAW LOCAL
SETANIMETIMER L_TIMER''',
         "ERB/魔改内容/PRINT系/Toolkits.ERB:315-326"),
    ],
    ("ROUND", "式中函数"): [
        ("取整后再转 int",
         "`ROUND` 的结果不是整数型：调用点先 `ROUND` 再 `TOINT`。",
         r'''锻税_值_整数 = TOINT(ROUND(值))
值 = TOINT(ROUND(值 * 1.4))
锻税_当前_固定值 += TOINT(ROUND(值 * 1.0 * 锻税_累_损伤加值 / 100))''',
         "ERB/DLC/小游戏/锻税.ERB:3137、:3250-3251"),
        ("直接赋给浮点变量",
         "也有一处不 `TOINT`：结果参与后续浮点运算。",
         r'''值 = ROUND(锻税_贡品基额 * POWER(1.4, ARG - 1))''',
         "ERB/DLC/小游戏/锻税.ERB:3322"),
    ],
    ("UNCHECKED_ADD", "式中函数"): [
        ("哈希：回绕乘加后取非负",
         "`UNCHECKED_*` 只在这段哈希里出现；最后 `& 0x7fffffff` 把 32 位结果压成非负。",
         r'''L_VAL = UNCHECKED_ADD(UNCHECKED_MUL(L_VAL, UNCHECKED_ADD(UNCHECKED_MUL(UNCHECKED_MUL(L_VAL, L_VAL), 60493), 19990303)), 1376312589) & 0x7fffffff''',
         "ERB/COMMON.ERB:3116"),
    ],
    ("UNCHECKED_MUL", "式中函数"): [
        ("回绕乘后按有符号 32 位归一",
         "`/ 0x80000000` 要求乘法结果按有符号 32 位解释，否则归一化会恒为 0。",
         r'''RETURNF UNCHECKED_MUL(L_VAL, L_SCALE) / 0x80000000''',
         "ERB/COMMON.ERB:3117"),
    ],
    ("GETPLATFORM", "式中函数"): [
        ("按平台选择输入指令",
         "唯一的调用点：平台 0 才用 `TINPUTNF`，其他平台退回普通 `INPUT`（推定：0 = 该分支针对的平台）。",
         r'''check_platform = GETPLATFORM()
IF check_platform == 0
	TINPUTNF 20000,2,0,"开始播放DEMO"
ELSE
	INPUT
ENDIF''',
         "ERB/TITLE.ERB:86-90"),
    ],
    ("ModelSet", "式中函数"): [
        ("先检查三项配置，再设置模型",
         "模型 API/Key/名称任一为空只打提示，随后仍然调用；插件方法自己承担参数校验。",
         r'''SIF 模型API == "" || 模型Key == "" || 模型名称 == ""
	PRINTFORML 模型API, 模型Key, 模型名称不能为空, 你必须先行设置
CALLSHARP ModelSet(模型API, 模型Key, 模型名称)
CALLSHARP Chat(AI对话返回信息,返回对话)''',
         "ERB/DLC/AI对话补丁/对话调用.erb:32-36"),
    ],
    ("Chat", "式中函数"): [
        ("两参形态：拿一段对话",
         "第二个实参是**输出参数**（插件的引用回写），调用后 `返回对话` 才有值。",
         r'''CALLSHARP Chat(AI对话返回信息,返回对话)
PRINTFORML %返回对话%''',
         "ERB/DLC/AI对话补丁/对话调用.erb:36-38"),
        ("9 参形态：多轮 + 选项 + 评分",
         "在循环里反复调用；`返回对话`/`选择支`/`评分管理` 都是被回写的变量。",
         r'''WHILE 选择支:0 != ""
	PRINTFORML [%选择支:0%]
	INPUTS
	CALLSHARP Chat(AI对话返回信息,对话次数,返回对话,选择支:0,选择支:1,选择支:2,评分管理:0,评分管理:1,评分管理:2)
WEND''',
         "ERB/DLC/AI对话补丁/对话调用.erb:50-55"),
    ],
    ("ENABLE_INPUT_MACRO", "命令"): [
        ("关宏 → 读原始输入 → 开宏",
         "`DISABLE_INPUT_MACRO` 与 `ENABLE_INPUT_MACRO` 把一次 `INPUTS` 夹在中间，"
         "这样读进来的是原文（预设宏串），保存后才恢复宏展开。",
         r'''DISABLE_INPUT_MACRO
INPUTS
ENABLE_INPUT_MACRO
SIF RESULTS != ""
	MACRO_PRESET:预设序号 '= RESULTS''',
         "ERB/DLC/实用设置补丁/实用设置.ERB:822-827"),
    ],
    ("DISABLE_INPUT_MACRO", "命令"): [
        ("把一次输入关进「不展开宏」的窗口",
         "与 `ENABLE_INPUT_MACRO` 成对；窗口内只有 `INPUTS`，所以作用范围只有这一次输入。",
         r'''PRINTL 请输入预设宏：
DISABLE_INPUT_MACRO
INPUTS
ENABLE_INPUT_MACRO
SIF RESULTS != ""
	MACRO_PRESET:预设序号 '= RESULTS''',
         "ERB/DLC/实用设置补丁/实用设置.ERB:821-827"),
    ],
}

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



def load_sk_docs(path=SK_DOCS):
    """emuera.sk.doc 的提取物（extract_sk_docs.py 生成）。没有就当没有。"""
    rows = {}
    if not os.path.exists(path):
        return rows
    with io.open(path, encoding="utf-8") as fh:
        for line in fh:
            if line.startswith("#") or not line.strip():
                continue
            cols = line.rstrip("\n").split("\t")
            if len(cols) < 9:
                continue
            rows[cols[0]] = {
                "name": cols[0], "page": cols[1], "icon": cols[2], "forms": cols[3],
                "args": cols[4], "returns": cols[5], "sig": cols[6],
                "example": cols[7], "used": cols[8].strip() != "0",
                "skia": cols[9] if len(cols) > 9 else "",
                "hint": cols[10] if len(cols) > 10 else "",
            }
    return rows


def load_calls(path=CALLS):
    """ext_calls.tsv：每个名字在场景里的调用形态（场景 6 由 gen_ext_scene.py 生成）。"""
    rows = {}
    if not os.path.exists(path):
        return rows
    with io.open(path, encoding="utf-8") as fh:
        for line in fh:
            if line.startswith("#") or not line.strip():
                continue
            cols = line.rstrip("\n").split("\t")
            if len(cols) < 4:
                continue
            rows.setdefault(cols[0], []).append(cols[3])
    return rows


FORM_NAME = {"both": "命令 + 式中函数", "cmd": "仅命令", "func": "仅式中函数"}
ICON_NAME = {"SK": "蛇版私有（IconSK）", "dotnet": "dotnet 版（Icondotnet）",
             "Emuera": "Emuera 基线（IconEmuera）", "EM": "EM 版（IconEM）",
             "EE": "EE 版（IconEE）", "etc": "第三方贡献（Iconetc）",
             "eramaker": "eramaker 基线（Iconeramaker）", "-": "文档未收录"}


def doc_block(doc):
    """`### 文档记载` 的结构化部分：签名 / 返回值 / 形态 / 出处。"""
    out = []
    if not doc or doc["page"] == "-":
        out.append("**emuera.sk.doc 没有这一页。** 下面的语义没有文档可引，只能来自调用点与"
                   "`test/data/扩展/` 的登记（这就是早先标「推定」的原因）。")
        return out
    out.append("- **出处**：`emuera.sk.doc` → `docs/Reference/%s.md`（%s）"
               % (doc["page"], ICON_NAME.get(doc["icon"], doc["icon"])))
    if doc["sig"] and doc["sig"] != "-":
        for sig in doc["sig"].split(" ; "):
            out.append("- **文档签名**：`%s`" % sig)
    if doc["args"]:
        out.append("- **文档参数**：`%s` → 返回 `%s`" % (doc["args"], doc["returns"]))
    if doc["forms"] != "-":
        # 只有 hint 本身就是形态声明时才引原话 —— 有些页的 hint 是用法提示
        # （SETIMAGELAYERL 的「和 <img> 对齐」、GETPLATFORM 的「按平台分支」），
        # 把那种话当形态依据会误导。
        quote = ""
        if doc["hint"] and extract_sk_docs.forms_from(doc["hint"]):
            quote = "（hint 原话：「%s」）" % doc["hint"]
        out.append("- **文档形态**：%s%s" % (FORM_NAME.get(doc["forms"], doc["forms"]), quote))
    if doc["skia"]:
        out.append("- **Skia 变更（类 C）**：%s" % doc["skia"])
    return out


def render(row, entry, form, doc=None, doc_example=None, call=None):
    status = "ok" if not row["status"].startswith("xfail") else "xfail"
    implemented = status == "ok"
    facts = doc_facts.DOC_SEM.get(row["name"])
    family = doc_facts.FAMILY.get(doc["page"]) if doc and doc["page"] != "-" else None
    has_doc = bool(doc and doc["page"] != "-")

    L = []
    L.append("# %s" % row["name"])
    L.append("")
    L.append("> 来源范围：本文说的是**本移植**（`src/eraengine`）的%s。语义分两层写："
             % ("状态" if implemented else "缺口"))
    L.append("> **文档记载**（`emuera.sk.doc` 的 Reference 页，权威）与**调用点观察**"
             "（`/tmp/logs/eratw-sub-modding` 的真实 ERB，说的是这个游戏怎么用）。")
    L.append("> 两层冲突时以文档为准，冲突本身写进「备注」—— 四棵 C# 参考树里都没有实现，"
             "所以没有源码可对，只能这样摆事实。")
    L.append("")
    L.append("- **类别**：%s" % FORM[entry["form"]])
    L.append("- **形态**：%s" % form)
    icon = doc["icon"] if doc else "-"
    kkey = ICON_KLASS.get(icon) or entry["klass"]
    L.append("- **归属**：%s" % (KLASS_EXTRA.get(kkey) or KLASS.get(kkey, kkey)))
    L.append("- **签名**：")
    for sig in entry["sig"]:
        L.append("  - %s" % sig)
    if has_doc:
        L.append("- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/%s.md`"
                 "（%s）—— 签名/参数/返回/形态以它为准。" %
                 (doc["page"], ICON_NAME.get(doc["icon"], doc["icon"])))
        L.append("  `test/data/{commands,functions}/` 未收录（`emuera.em` 等四棵 C# 树无实现，"
                 "无源码可引）。")
    else:
        L.append("- **文档来源**：`test/data/{commands,functions}/` 与 `emuera.sk.doc` **都没有**"
                 "这篇名字（`emuera.em` 等四棵 C# 树亦无实现）；依据只剩 "
                 "`test/data/扩展/` 的登记与真实调用点。")
    L.append("- **登记**：kind=%s hits=%s first_site=%s in_scene=%d status=%s"
             % (row["kind"], row["hits"], row["first_site"],
                1 if row["in_scene"] else 0, status))
    if row["in_scene"]:
        L.append("- **测试**：`test/example_ext/%s` 里调用一次（该文件由 "
                 "`gen_ext_scene.py` 从 `ext_calls.tsv` 生成）；装载期诊断由 "
                 "`check_ext_commands.py` 按本行结算（`[XFAIL]` / `[XPASS]`）。" % SCENE)
    else:
        L.append("- **测试**：**不在场景里调用** —— %s。只在本表登记，结算时打 `[SKIP]`。"
                 % (row["note"] or "脚本里调不到"))
    L.append("")

    # ---------------- 语义 ----------------
    L.append("## 语义")
    L.append("")
    L.append("### 文档记载（emuera.sk.doc）")
    L.append("")
    facts_lines = doc_block(doc)
    for line in facts_lines:
        L.append(line)
    L.append("")
    if facts:
        L.append(facts.strip("\n"))
        L.append("")
    elif family:
        L.append(family.strip("\n"))
        L.append("")
        one = doc_facts.DOC_ONLY_ONE_LINE.get(row["name"])
        if one:
            L.append("- 本名字一句话定位：%s" % one)
            L.append("")
    elif not has_doc:
        L.append("- 无（文档未收录这个名字）。")
        L.append("")

    if entry.get("semantics"):
        L.append("### 调用点观察（eratw 真实 ERB）")
        L.append("")
        L.append(entry["semantics"].strip("\n"))
        L.append("")
    else:
        L.append("### 调用点观察（eratw 真实 ERB）")
        L.append("")
        L.append("- 真实目录里**一次都没调用过** —— 这一篇的存在理由是「同一族里缺的那几个」："
                 "只看 eratw 的命中数会漏，实现时必须一起补。")
        L.append("")

    # ---------------- 用法 ----------------
    L.append("## 用法")
    L.append("")
    if implemented:
        L.append("本移植**已实现**这个名字（核心名表 / 扩展注册表里有它），但**没写过运行期断言**；"
                 "下面的写法取自 `emuera.sk.doc` 的签名与示例。要钉住行为得先写进 "
                 "`test/扩展/ext_calls.tsv`、重跑 `gen_ext_scene.py`，再在场景里断言返回值。")
    else:
        L.append("文档给的写法（照 `emuera.sk.doc` 的示例/签名，**本移植还不能跑**：这些名字装载期就报"
                 "「未识别」，照抄只会得到诊断；实现后按同样形态写断言）：")
    L.append("")
    blocks = []
    if call:
        blocks.append(("最小调用（场景里的那一行）",
                       "`test/example_ext/%s` 里就是这一行，形态取自文档签名。" % SCENE,
                       call,
                       "`test/扩展/ext_calls.tsv`（%s）" % row["name"]))
    if (call or "").strip() != (entry["usage"][0] or "").strip() \
            and not (entry["usage"][0] or "").strip().startswith("（未登记"):
        blocks.append(("最小调用",
                       "调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。",
                       entry["usage"][0], entry["usage"][1]))
    if doc_example:
        blocks.append(("文档示例（emuera.sk.doc）",
                       "文档页 `!!! example` 块原样搬过来：完整的初始化 + 使用 + 收尾，"
                       "比最短调用更能说明这个 API 的用法。",
                       doc_example.strip("\n"),
                       "`emuera.sk.doc` → `docs/Reference/%s.md` 的 example 块"
                       % (doc["page"] if has_doc else "?")))
    blocks += EXAMPLES.get((row["name"], form), [])
    for title, note, code, src in blocks:
        L.append("### %s" % title)
        L.append("")
        L.append(note)
        L.append("")
        L.append("```erb")
        L.extend(code.splitlines())
        L.append("```")
        L.append("")
        L.append("- 出处：%s" % src)
        L.append("")

    if not blocks:
        where = ("该文档页没有 `!!! example` 块" if has_doc
                 else "文档里没有这一篇（名单表有名字、没有专页）")
        L.append("**没有可引的写法。** %s，eratw 真实目录也零调用 —— "
                 "硬编一段「示例」就是编造。要补证据时：先把一行调用写进 "
                 "`test/扩展/ext_calls.tsv`，重跑 `gen_ext_scene.py`，本篇的「用法」就会多出"
                 "「最小调用（场景里的那一行）」一节。" % where)
        L.append("")

    # ---------------- 源码实现 ----------------
    L.append("## 源码实现")
    L.append("")
    if implemented:
        L.append("- 本移植（`src/eraengine`）：**已注册**（`rg -w %s src/eraengine` 有登记点）；"
                 "本篇不抄指令地址，语义以「文档记载」为准。" % row["name"])
        L.append("- 运行期断言：**没有**（`in_scene=0`，场景 6 里没有它的调用行）——"
                 "这一篇是**语义记录**，不是行为证据。")
    elif entry.get("impl"):
        for line in entry["impl"]:
            L.append("- %s" % line)
    else:
        how = {"cmd": "未识别的指令（语句形态）",
               "func": "未识别的指令（场景里裸写）/ 未定义的函数（写进表达式时）",
               "bare": "无法解析的行", "cmd+func": "未识别的指令 + 未定义的函数（两种形态都报过）"}
        L.append("- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w %s` 为空；装载期报「%s」。"
                 % (row["name"], how.get(row["kind"], "未识别的指令")))
        L.append("- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中）。")
        if has_doc:
            L.append("- 文档（`emuera.sk.doc`）：有专页，**规格是齐的** —— 缺的不是语义而是实现。")
    L.append("")
    L.append("```text")
    L.append("状态：已实现（ok）—— 缺的是运行期证据" if implemented
             else "状态：未实现（xfail）")
    L.append(("补证据顺序：" if implemented else "实现顺序：") + (entry.get("order") or
              ("写进 ext_calls.tsv → 重跑 gen_ext_scene.py → 场景里断言返回值 → 出错再回来改本篇"
               if implemented else
               "照文档定语义 → 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言")))
    L.append("```")
    L.append("")

    # ---------------- 备注 ----------------
    L.append("## 备注")
    for note in entry.get("notes") or []:
        L.append("- %s" % note)
    if has_doc and doc["icon"] != "-" and doc["icon"] not in ("SK",):
        L.append("- 文档图标 `Icon%s`：**不是蛇版私有**，别按「作者自己加的」处理。"
                 % doc["icon"])
    for line in doc_facts.CONFLICTS.get(row["name"], []):
        L.append("- ⚠ **文档与调用点冲突**：%s" % line)
    doc_forms = doc["forms"] if has_doc else "-"
    if doc_forms == "both" and row["kind"] in ("cmd", "func"):
        L.append("- 文档形态是「命令 + 式中函数」，本篇按 tsv 的 `kind=%s` 登记"
                 "（场景里只调这一种形态；另一种等实现时补断言）。" % row["kind"])
    if has_doc:
        L.append("- 文档没写的部分（错误码、越界、重复调用）在本篇里明确标「文档没写」，"
                 "不是漏抄 —— 实现前若要定这些，得自己立规矩并写进 `test/data/`。")
    L.append("")
    return "\n".join(L)


def auto_entry(doc, call, row):
    """只有文档记载、eratw 零调用的名字：元数据全部来自文档，不手写。"""
    sig = []
    if doc and doc["sig"] and doc["sig"] != "-":
        sig = ["`%s`（文档签名，返回 `%s`）" % (s, doc["returns"])
               for s in doc["sig"].split(" ; ")]
    if not sig:
        sig = ["（文档无签名记录）"]
    klass = "DOTNET" if doc and doc["icon"] == "dotnet" else "A"
    return dict(
        name=row["name"],
        form="func" if row["kind"] == "func" else "cmd",
        klass=klass,
        sig=sig,
        semantics=None,
        usage=(call or "（未登记调用形态）",
               "`test/扩展/ext_calls.tsv`（本名字只有文档、没有真实调用点）"),
        notes=[
            "eratw 真实目录**零调用** —— 它是 `emuera.sk.doc` 里与 eratw 在用名字同页、同族的成员，"
            "登记进表是为了让「SQL 族要么整族补、要么整族不补」这条判断可执行。",
        ],
        doc_only=True,
    )


def build(tsv_path=TSV):
    rows = read_tsv(tsv_path)
    docs = load_sk_docs()
    calls = load_calls()
    out = {}
    for entry in ENTRIES:
        row = rows.get(entry["name"])
        if row is None:
            raise SystemExit("tsv 里没有 %s" % entry["name"])
        if entry["form"] not in DOC_FORMS[row["kind"]]:
            raise SystemExit("%s：文档形态 %s 与 tsv kind=%s 不符"
                             % (entry["name"], entry["form"], row["kind"]))
        form = "命令" if entry["form"] in ("cmd", "bare") else "式中函数"
        path = "%s_%s.md" % (FORM_DIR[form], entry["name"])
        call = (calls.get(entry["name"]) or [None])[0]
        ex_files = [p for p in (calls_examples(entry["name"], docs)) if p]
        if not EXAMPLES.get((entry["name"], form)) and not ex_files:
            raise SystemExit("缺用例：%s（%s）—— 每篇文档至少要有一段上下文示例"
                             % (entry["name"], form))
        if path in out:
            raise SystemExit("重复文档：%s" % path)
        out[path] = render(row, entry, form, docs.get(entry["name"]),
                           (ex_files[0] if ex_files else None), call)

    covered = set(e["name"] for e in ENTRIES)
    # 只有文档、eratw 零调用的名字：元数据由文档 + ext_calls.tsv 自动渲染
    for name, row in sorted(rows.items()):
        if name in covered:
            continue
        doc = docs.get(name)
        if not doc:
            raise SystemExit("tsv 这些名字还没有文档元数据：%s" % name)
        # page="-" = 名单表里有、但没有专页（`PRINTN` 族 / `GETMEMORYUSAGE`）：
        # 照旧出文档，正文按「文档未收录」渲染（render 的 has_doc 分支）。
        entry_doc = doc if doc["page"] != "-" else None
        call = (calls.get(name) or [None])[0]
        ex_files = calls_examples(name, docs) if entry_doc else []
        entry = auto_entry(entry_doc, call, row)
        for form in DOC_FORMS[row["kind"]]:
            form_name = "命令" if form in ("cmd", "bare") else "式中函数"
            path = "%s_%s.md" % (FORM_DIR[form_name], name)
            out[path] = render(row, entry, form_name, entry_doc,
                               (ex_files[0] if ex_files else None), call)
    return out


def calls_examples(name, docs):
    """该名字的文档示例（sk_examples/<NAME>.erb 的内容）。"""
    doc = docs.get(name)
    if not doc or not doc["example"]:
        return []
    path = os.path.join(HERE, doc["example"])
    if not os.path.exists(path):
        return []
    with io.open(path, encoding="utf-8") as fh:
        raw = fh.read()
    # 落盘文件头三行是出处注释，渲染时由出处行负责，不要重复
    lines = [l for l in raw.splitlines() if not l.startswith(";")]
    return ["\n".join(lines)]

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