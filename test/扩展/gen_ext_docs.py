#!/usr/bin/env python3
"""按 ext_commands.tsv（+ sk_docs.tsv + doc_facts.py）生成逐名文档。

每行 tsv 一篇（`cmd+func` 两篇）：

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

语义只用文档：`## 语义` 下先「### 文档记载」（签名/参数/返回/形态，权威），再
「### 文档示例（sk_examples）」—— 这里只回答「文档给没给 example」，有就指向「用法」，没有就
直说没有。eratw 的调用点不再当语义来源（它只说明那个游戏怎么用，不构成规格）；文档与 eratw
写法真冲突的地方在「## 备注」里用 ⚠ 标出。四棵 C# 参考树里都没有这些名字，所以没有源码可引。

「用法」至少三段：场景里那一行 + 最短调用（eratw 摘录）+ 文档示例 + 真实上下文
（有的话），真实片段一律注明 `文件:行`。本移植**装载期就报未识别**，所以都标「不能直接跑」，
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
    "PLUGIN": "`CALLSHARP` 的宿主方法名（待宿主提供实现）",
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
# 元数据：签名与用法摘录。计数/首见不写在这里 —— 由 tsv 渲染。
# ---------------------------------------------------------------------------
ENTRIES = [
    dict(
        name="SQL_CONNECT", form="cmd+func", klass="A",
        sig=["`SQL_CONNECT <连接名>, <连接字符串>`",
             "`SQL_CONNECT <连接名>`（省略连接串）"],
        usage=("""SQL_CONNECT "QOL_CARD", "Data Source=plugins/qol_card.db"
SQL_CONNECT "TR_DB\"""", "ERB/魔改内容/qol/qol_card.ERB:49、ERB/魔改内容/qol/qol_db.ERB:61"),
        notes=["省略连接串时打开内存数据库。"],
    ),
    dict(
        name="SQL_EXECUTE_NONQUERY", form="cmd+func", klass="A",
        sig=["`SQL_EXECUTE_NONQUERY <连接名>, <SQL>`"],
        usage=("""SQL_EXECUTE_NONQUERY "QOL_DISH_DB", "BEGIN TRANSACTION"
SQL_EXECUTE_NONQUERY "QOL_DISH_DB", @"CREATE TABLE IF NOT EXISTS _meta (key TEXT PRIMARY KEY, value TEXT)\"""",
               "ERB/魔改内容/qol/qol_PHARMACY.ERB:208、:92"),
        notes=["与 `SQL_P_EXECUTE_NONQUERY` 的区别只在绑定方式：前者 SQL 里直接写值，后者用 `@0,@1…`。"],
    ),
    dict(
        name="SQL_P_EXECUTE_NONQUERY", form="cmd+func", klass="A",
        sig=["`SQL_P_EXECUTE_NONQUERY <连接名>, <SQL>[, <绑定值>…]`（`@0,@1…`）"],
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
        usage=("""L_READER = SQL_P_EXECUTE_READER(GRAPH_DB_NAME, "SELECT from_node, to_node FROM GRAPH_EDGE WHERE map_id = @0 AND can_move = 1", TOSTR(MAPID))""",
               "ERB/魔改内容/qol/qol_graph_init.ERB:181；同形见 ERB/DLC/实用设置补丁/CharaImg_GroupIndex.ERB:298"),
        notes=["绑定值个数与 SQL 里 `@N` 个数不一致时的行为无依据（推定：报错或全 NULL，实现前需定）。"],
    ),
    dict(
        name="SQL_EXECUTE_SCALAR_STRING", form="func", klass="A",
        sig=["`SQL_EXECUTE_SCALAR_STRING(<连接名>, <SQL>)` → 字符串"],
        usage=("""TR_RESULT '= SQL_EXECUTE_SCALAR_STRING("TR_DB", @"SELECT v FROM CSV_MAP WHERE k = '%SAFE_NAME%';")""",
               "ERB/魔改内容/TRANSLATION/CSV.ERB:9；同形 4 处"),
        notes=["无结果行时返回空串还是报错无依据。"],
    ),
    dict(
        name="SQL_READER_READ", form="func", klass="A",
        sig=["`SQL_READER_READ(<游标句柄>)` → 0/1"],
        usage=("""WHILE SQL_READER_READ(reader)
	L_ID = SQL_READER_GET_LONG(reader, 0)
WEND""",
               "ERB/魔改内容/qol/qol_PHARMACY.ERB:1059；同形见 ERB/DLC/实用设置补丁/CharaImg_GroupIndex.ERB:299"),
        notes=["返回 0/1 还是 ±1 无依据（只作条件用）。"],
    ),
    dict(
        name="SQL_READER_GET_LONG", form="func", klass="A",
        sig=["`SQL_READER_GET_LONG(<游标句柄>, <列号>)` → 整数"],
        usage=("""L_CHARA = SQL_READER_GET_LONG(L_READER, 0)
L_POS   = SQL_READER_GET_LONG(L_READER, 1)""",
               "ERB/DLC/实用设置补丁/CharaImg_GroupIndex.ERB:300-301"),
        notes=["列号越界、列不是整数时的行为无依据。"],
    ),
    dict(
        name="SQL_READER_GET_STRING", form="func", klass="A",
        sig=["`SQL_READER_GET_STRING(<游标句柄>, <列号>)` → 字符串"],
        usage=("""PRINTFORM Cond:%SQL_READER_GET_STRING(reader, COL_META_COND_TYPE)%
CARD_EFFECT_FUNCS:L_ID '= SQL_READER_GET_STRING(L_READER, 1)""",
               "ERB/魔改内容/qol/qol_PHARMACY.ERB:1086、ERB/魔改内容/qol/qol_card.ERB:84"),
        notes=["整数列按字符串读时的格式（是否补零/带符号）无依据。"],
    ),
    dict(
        name="SQL_READER_ISNULL", form="func", klass="A",
        sig=["`SQL_READER_ISNULL(<游标句柄>, <列号>)` → 0/1"],
        usage=("""SIF SQL_READER_ISNULL(reader, COL_ITEM_ID)
	SIF SQL_READER_ISNULL(reader, COL_ITEM_NAME)""",
               "ERB/魔改内容/qol/qol_item.ERB:530-531"),
        notes=["与「空字符串/0」的区别是本函数存在的理由；`SQL_READER_GET_*` 读 NULL 的行为不在调用点体现。"],
    ),
    dict(
        name="SQL_READER_CLOSE", form="cmd+func", klass="A",
        sig=["`SQL_READER_CLOSE <游标句柄>`"],
        usage=("""SQL_READER_CLOSE L_READER""",
               "ERB/DLC/实用设置补丁/CharaImg_GroupIndex.ERB:309；同形见 ERB/魔改内容/qol/qol_PHARMACY.ERB:1071"),
        notes=["重复关闭、关闭已越界游标的行为无依据。"],
    ),
    dict(
        name="SQL_IMPORT_MAP_XML", form="cmd+func", klass="A",
        sig=["`SQL_IMPORT_MAP_XML <连接名>, <表名>, <XML 路径>`"],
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
        usage=("""LOCAL = SQL_P_EXECUTE_SCALAR_LONG("QOL_DISH_DB", "SELECT size_a FROM QOL_FISH_DB WHERE fish_id = @0", TOSTR(评鱼种))""",
               "ERB/DLC/生活系统大修/生活系统_隙间渔获.ERB:308"),
        notes=["实参既然都 `TOSTR`，绑定层显然是按字符串传的；整型列怎么转回整数（截断/四舍五入）无依据。"],
    ),
    dict(
        name="SQL_P_EXECUTE_SCALAR_STRING", form="func", klass="A",
        sig=["`SQL_P_EXECUTE_SCALAR_STRING(<连接名>, <SQL>, <绑定值>…)` → 字符串"],
        usage=("""LOCALS '= SQL_P_EXECUTE_SCALAR_STRING("QOL_DISH_DB", "SELECT value FROM _meta WHERE key = 'pharma_schema_version'")""",
               "ERB/魔改内容/qol/qol_PHARMACY.ERB:93；带绑定值见同文件 :385"),
        notes=["无绑定值也合法（真实调用点就是两参数）。"],
    ),
    dict(
        name="GETSOUNDORBGMINFO", form="cmd", klass="A",
        sig=["`GETSOUNDORBGMINFO <通道>, <信息类>`（语句，结果写 `RESULT:0`）",
             "`GETSOUNDORBGMINFO <通道>`（语句，`RESULT:0..4` 一次写全）"],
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
        usage=("""L_速率百分比 = GETSOUNDORBGMINFO(-1,5)""",
               "ERB/SHOP関連/TEST.ERB:196（`BGMCONTROL` 前后各读一次速度，用于验证变速生效）"),
        notes=["函数形态与语句形态都在同一行文件名下登记（tsv 的 `kind=cmd+func` 就是两侧都报过）。"],
    ),
    dict(
        name="BGMCONTROL", form="cmd", klass="A",
        sig=["`BGMCONTROL <控制类型>`（0 暂停 / 1 继续 / 2 停止）",
             "`BGMCONTROL 3, <变速倍率>[, <变速类型>]`（1 只支持 3 = 变速）"],
        usage=("""BGMCONTROL 3, 200, 0
; 3 = 变速，200 = 200%，第三参数给出 => 按 changelog 字面「音调随速度改变」""",
               "ERB/SHOP関連/TEST.ERB:200"),
        notes=["`200` 是百分比（文档：`speed` パーセント、100=原速），不是千分比。",
               "第三参数是 `preservePitch`：0=变调、1=保持音调，**省略时为 1**。"],
    ),
    dict(
        name="SETIMAGELAYERL", form="cmd", klass="A",
        sig=["`SETIMAGELAYERL <sprite 名>, <depth>, <xpos>, <ypos>[, <width>, <height>, <opacity>]`"],
        usage=("""SETIMAGELAYERL @"flan_frame_{L_FRAME_GID}", 1, (0 - L_FRAME_PAD_X - L_SHAPE_SHIFT), (0 - L_FRAME_PAD_Y), L_FRAME_W, L_FRAME_H, 255""",
               "ERB/魔改内容/PRINT系/Flan_UI.ERB:167；行锚定用法见同文件 :325/:343"),
        notes=["负 depth、width/height 为 0 的精确含义以 `图层渲染应用TODO手册.md` 与 changelog 为准；"
               "本移植连 `SETIMAGELAYER` 都没有（`rg -w` 在 `src/eraengine` 为空）。"],
    ),
    dict(
        name="BITMAP_CACHE_ENABLE", form="cmd", klass="etc",
        sig=["`BITMAP_CACHE_ENABLE n`（SK 命令，无返回值）",
             "`BITMAP_CACHE_ENABLE(n)`（EM 表达式，返回 `0`）"],
        usage=("""BITMAP_CACHE_ENABLE 1
; …一段地图绘制…
BITMAP_CACHE_ENABLE 0""",
               "ERB/COLOREDMAPS/DRAW_COLOREDMAP.ERB:36,156；同形见 ERB/fromEN/NEW_UPDATE/MISC/●KOJO_COLOR.ERB:148,157"),
        notes=["上游 Skia 变更说明记载为仅命令。本移植同时兼容 EM 表达式。"],
        port="`fork_sk.cpp` 注册命令 `BITMAP_CACHE_ENABLE n`，保留 `RESULT`。`fork_em.cpp` 注册表达式 `BITMAP_CACHE_ENABLE(n)`，返回 `0`。两者都用非零值为后续 `PRINT_IMG`、`<img>` 和 `srcb` 开启优先留存，缓存仍受字节上限约束。",
    ),
    dict(
        name="TEXT_BGC_ON", form="cmd", klass="A",
        sig=["`TEXT_BGC_ON <颜色>, <不透明度>`（eratw 的 2 参写法）",
             "`TEXT_BGC_ON R, G, B, Alpha%`（文档的 4 参写法）"],
        usage=("""TEXT_BGC_ON GET_MAP_WEATHER_BGCOLOR(), LIMIT(衬底透明度 * 10 + 1, 1, 100)""",
               "ERB/DLC/背景图补丁/地点转换.ERB:55、ERB/魔改内容/QOL_IMAGE.ERB:2567"),
        notes=["颜色是 ARGB 还是 0xRRGGBB 无依据；`GET_MAP_WEATHER_BGCOLOR()` 的返回值范围也没文档。"],
    ),
    dict(
        name="TEXT_BGC_OFF", form="cmd", klass="B",
        sig=["`TEXT_BGC_OFF`（裸写，无实参）"],
        usage=("""TEXT_BGC_OFF""",
               "ERB/魔改内容/QOL_IMAGE.ERB:2539"),
        notes=["本移植支持裸写的零参命令。"],
    ),
    dict(
        name="TINPUTSNF", form="cmd", klass="B",
        sig=["`TINPUTSNF <限制时间ms>, <默认串>, <显示剩余时间>, <超时串>[, <鼠标标志>]`"],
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
        usage=("""SEQUENCEINPUT @"-1\\n%MACRO_PRESET:MACRO_INDEX%\"""",
               "ERB/コマンド関連/USERCOM.ERB:177"),
        notes=["推定：队列为空时行为、单条无 `\\n` 时是否等价于一次 `INPUT`，都要实现时定。"],
    ),
    dict(
        name="GETANIMETIMER", form="func", klass="B",
        sig=["`GETANIMETIMER()` → 整数"],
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
        usage=("""锻税_值_整数 = TOINT(ROUND(值))
值 = ROUND(锻税_贡品基额 * POWER(1.4, ARG - 1))""",
               "ERB/DLC/小游戏/锻税.ERB:3137、:3322"),
        notes=["`test_cli筛查.md` 把它和 `UNCHECKED_*`/`GETPLATFORM` 一起归为「EM 基线但本移植缺」；"
               "但四棵 C# 参考树里都 `rg -w` 不到这个名字 —— 两种口径不一致，实现时按 Emuera 文档补。"],
    ),
    dict(
        name="UNCHECKED_ADD", form="func", klass="A",
        sig=["`UNCHECKED_ADD(<a>, <b>)` → 整数（32 位回绕）"],
        usage=("""L_VAL = UNCHECKED_ADD(UNCHECKED_MUL(L_VAL, UNCHECKED_ADD(UNCHECKED_MUL(UNCHECKED_MUL(L_VAL, L_VAL), 60493), 19990303)), 1376312589) & 0x7fffffff""",
               "ERB/COMMON.ERB:3116"),
        notes=["嵌套表达式的中间值按几位回绕，直接决定哈希结果 —— 32 位与 64 位算出来是两个不同的数，"
               "这是本族唯一必须实测的点（文档只说了「unchecked」，没说位宽）。"],
    ),
    dict(
        name="UNCHECKED_MUL", form="func", klass="A",
        sig=["`UNCHECKED_MUL(<a>, <b>)` → 整数（32 位回绕）"],
        usage=("""RETURNF UNCHECKED_MUL(L_VAL, L_SCALE) / 0x80000000""",
               "ERB/COMMON.ERB:3117；嵌套形态见 :3116"),
        notes=["返回值是 32 位有符号还是无符号，调用点的 `& 0x7fffffff` 与 `/ 0x80000000` 组合推定前者。"],
    ),
    dict(
        name="GETPLATFORM", form="func", klass="A",
        sig=["`GETPLATFORM()` → 整数"],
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
        name="CALLSHARP", form="cmd", klass="etc",
        sig=["`CALLSHARP 方法名`", "`CALLSHARP 方法名([实参, …])`",
             "`CALLSHARP 方法名, 实参[, …]`"],
        usage=('CALLSHARP MyCoolMethod1()', "`emuera.sk.doc` → `docs/Reference/CALLSHARP.md` 的插件说明"),
        port="可信 C++ 宿主在脚本执行前可通过 `registerCallSharpMethod` 向当前引擎实例注册回调。"
             "方法名查找不区分大小写。查找不到方法时，执行到该行会报告含源码位置的运行期错误。"
             "本移植不会发现或加载托管 DLL。",
        notes=["Reference 页的 C# 插件安装和 `PluginManager` API 适用于上游。"
               "`ModelSet`、`Chat` 需要宿主另行提供方法。"],
    ),
    dict(
        name="ModelSet", form="func", klass="PLUGIN",
        sig=["`CALLSHARP ModelSet(<模型API>, <模型Key>, <模型名称>)`"],
        usage=("""CALLSHARP ModelSet(模型API, 模型Key, 模型名称)
CALLSHARP Chat(AI对话返回信息,返回对话)""",
               "ERB/DLC/AI对话补丁/对话调用.erb:35-36"),
        port="`CALLSHARP` 已解析此语句。运行需有可信宿主通过 `registerCallSharpMethod` 提供此方法。",
        notes=["原始调用来自 eratw 的 `ChatCallSharp.dll`。该托管 DLL 不会由本移植加载。"],
    ),
    dict(
        name="Chat", form="func", klass="PLUGIN",
        sig=["`CALLSHARP Chat(<返回信息>, <返回对话>)`",
             "`CALLSHARP Chat(<返回信息>, <对话次数>, <返回对话>, <选择支1..3>, <评分1..3>)`"],
        usage=("""CALLSHARP Chat(AI对话返回信息,返回对话)
CALLSHARP Chat(AI对话返回信息,对话次数,返回对话,选择支:0,选择支:1,选择支:2,评分管理:0,评分管理:1,评分管理:2)""",
               "ERB/DLC/AI对话补丁/对话调用.erb:36,53"),
        port="`CALLSHARP` 已解析此语句。运行需有可信宿主通过 `registerCallSharpMethod` 提供此方法。",
        notes=["原始 DLL 的联网与对话行为由插件提供。该方法在本移植中缺少宿主实现。"],
    ),
    dict(
        name="ENABLE_INPUT_MACRO", form="cmd", klass="B",
        sig=["`ENABLE_INPUT_MACRO`（裸写，无实参）"],
        usage=("""DISABLE_INPUT_MACRO
; …一次不希望展开宏的输入…
ENABLE_INPUT_MACRO""",
               "ERB/DLC/实用设置补丁/实用设置.ERB:823,825"),
        notes=["裸写无实参，写入 `RESULT=0`。`suite_extension` 覆盖恢复宏展开后的输入。"],
    ),
    dict(
        name="DISABLE_INPUT_MACRO", form="cmd", klass="B",
        sig=["`DISABLE_INPUT_MACRO`（裸写，无实参）"],
        usage=("""DISABLE_INPUT_MACRO""",
               "ERB/DLC/实用设置补丁/实用设置.ERB:823"),
        notes=["裸写无实参，写入 `RESULT=0`。`suite_extension` 覆盖关闭宏展开后的输入。"],
    ),
]

# SQL 的命令页保留调用点摘录，式中函数页展示把返回值赋给变量。
SQL_EXPRESSIONS = {
    "SQL_CONNECT": ('SQL_CONNECT(连接名[, 连接串])', 'LOCAL = SQL_CONNECT("demo")'),
    "SQL_EXECUTE_NONQUERY": ('SQL_EXECUTE_NONQUERY(连接名, SQL)',
                             'LOCAL = SQL_EXECUTE_NONQUERY("demo", "CREATE TABLE IF NOT EXISTS items (id INT)")'),
    "SQL_P_EXECUTE_NONQUERY": ('SQL_P_EXECUTE_NONQUERY(连接名, SQL[, 绑定值…])',
                               'LOCAL = SQL_P_EXECUTE_NONQUERY("demo", "INSERT INTO items VALUES (@0)", 7)'),
    "SQL_IMPORT_MAP_XML": ('SQL_IMPORT_MAP_XML(连接名, 表名, XML 路径)',
                           'LOCAL = SQL_IMPORT_MAP_XML("demo", "items", "plugins/items.xml")'),
    "SQL_READER_CLOSE": ('SQL_READER_CLOSE(游标句柄)', 'LOCAL = SQL_READER_CLOSE(READER_ID)'),
}

PORT_NOTES = {
    "BINPUT": "仅命令，可省略参数。整数输入写入 `RESULT`。",
    "BINPUTS": "仅命令，可省略参数。字符串输入写入 `RESULTS`。",
    "BREAKBUTTON": "裸写的零参命令，使现有按钮失效。",
    "DT_COLUMN_OPTIONS": "`DEFAULT, 值` 和 `DEFAULT = 值` 都可用。默认值对新增行生效。",
    "ISPLAYINGBGM": "零参函数，FORM 和其他表达式都可裸写 `ISPLAYINGBGM`。",
    "INPUTANY": "裸写的零参命令。整数输入写入 `RESULT`，字符串输入写入 `RESULTS`。",
    "QUIT_AND_RESTART": "裸写的零参命令。按退出流程等待后请求重启。",
    "UPDATECHECK": "裸写的零参命令，将状态写入 `RESULT`。配置禁止时返回 `4`。"
                   "缺少更新 URL 或没有可用的版本检查时返回 `3`。",
}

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
        out.append("**emuera.sk.doc 没有这一页。** 下面的语义没有文档可引，只剩 "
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
        hint = doc["hint"]
        # 简单的「仅命令」已有形态标签。Skia 变更说明优先于与之矛盾的 hint。
        hint_form = extract_sk_docs.forms_from(hint)
        if (hint_form and not hint.startswith("命令としてのみ")
                and not (doc["page"] == "BITMAP_CACHE_ENABLE" and hint_form != doc["forms"])):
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
    port = entry.get("port") or PORT_NOTES.get(row["name"])
    plugin_method = entry["klass"] == "PLUGIN"
    dual_sql = row["name"] in SQL_EXPRESSIONS
    if dual_sql:
        port = "`fork_sql.cpp` 的两种形态共用同一实现。"
        port += ("命令成功时将整数结果写入 `RESULT`。" if form == "命令"
                 else "式中函数直接产生整数值，调用本身不改写 `RESULT`。")

    L = []
    L.append("# %s" % row["name"])
    L.append("")
    L.append("> 来源范围：本文说的是**本移植**（`src/eraengine`）的%s。语义只有一个事实源："
             % ("状态" if implemented else "缺口"))
    L.append("> **`emuera.sk.doc` 的 Reference 页**（权威）—— 签名/参数/返回/形态取自它；"
             "文档给了 `!!! example` 块的，示例原样落在 `sk_examples/`，用法里照抄。")
    if not port:
        L.append("> 四棵 C# 参考树里都没有实现，没有源码可对；文档与 eratw 写法真冲突的地方写在「备注」里。")
    L.append("")
    L.append("- **类别**：%s" % ("宿主方法" if plugin_method else FORM[entry["form"]]))
    L.append("- **形态**：%s" % ("`CALLSHARP` 命令内的方法名" if plugin_method else form))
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
        if not port:
            L.append("  `test/data/{commands,functions}/` 未收录（`emuera.em` 等四棵 C# 树无实现，"
                     "无源码可引）。")
    else:
        L.append("- **文档来源**：`test/data/{commands,functions}/` 与 `emuera.sk.doc` **都没有**"
                 "这篇名字（`emuera.em` 等四棵 C# 树亦无实现）；依据只剩 "
                 "`test/data/扩展/` 的登记与 `sk_examples/`。")
    L.append("- **登记**：kind=%s hits=%s first_site=%s in_scene=%d status=%s"
             % (row["kind"], row["hits"], row["first_site"],
                1 if row["in_scene"] else 0, status))
    if dual_sql:
        L.append("- **测试**：场景 6 的 `ext_calls.tsv` 记录使用命令形态。")
    elif row["name"] in ("DT_COLUMN_OPTIONS", "ISPLAYINGBGM"):
        L.append("- **测试**：%s。" % row["note"])
    elif row["name"] == "UPDATECHECK":
        L.append("- **测试**：场景 12 覆盖缺少更新 URL 时 `RESULT = 3`。")
    elif row["in_scene"]:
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

    # 第二层证据：文档示例。不再写「eratw 调用点观察」—— 文档没给示例的就直说没有。
    L.append("### 文档示例（sk_examples）")
    L.append("")
    if doc_example:
        L.append("- `test/扩展/sk_examples/%s.erb`：**有**（%d 行，`emuera.sk.doc` 该页 "
                 "`!!! example` 块的原样落盘）—— 全文见下面「用法 → 文档示例」。"
                 % (row["name"], len(doc_example.strip("\n").splitlines())))
    elif has_doc:
        L.append("- `test/扩展/sk_examples/%s.erb`：**没有** —— 文档页 `docs/Reference/%s.md` "
                 "没有 `!!! example` 块（`extract_sk_docs.py` 提取不到示例），这一篇只剩签名与"
                 "参数表，示例不编造。" % (row["name"], doc["page"]))
    else:
        L.append("- `test/扩展/sk_examples/%s.erb`：**没有** —— `emuera.sk.doc` 没有这一页"
                 "（名单表有名字、没有专页），自然也没有示例。" % row["name"])
    L.append("")

    # ---------------- 用法 ----------------
    L.append("## 用法")
    L.append("")
    if port and implemented:
        L.append(port)
    elif implemented:
        L.append("本移植**已实现**这个名字（核心名表 / 扩展注册表里有它），但**没写过运行期断言**；"
                 "下面的写法取自 `emuera.sk.doc` 的签名与示例。要钉住行为得先写进 "
                 "`test/扩展/ext_calls.tsv`、重跑 `gen_ext_scene.py`，再在场景里断言返回值。")
    elif plugin_method:
        L.append("以下是 eratw 的调用点。若宿主未提供方法，执行到该行时会报告含源码位置的运行期错误。")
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
                       ("在表达式中取值。除连接本身外，示例要求已有连接，部分还需要表、文件或游标。"
                        if dual_sql and form == "式中函数" else
                        "调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。"),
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
    if port:
        L.append("- 本移植（`src/eraengine`）：%s" % port)
    elif implemented:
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
    if port:
        L.append("状态：已实现（ok）" if implemented else "状态：缺少宿主方法（xfail）")
    else:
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
    if has_doc and not port:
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
        forms = DOC_FORMS[entry["form"]]
        if not set(forms).issubset(DOC_FORMS[row["kind"]]):
            raise SystemExit("%s：文档形态 %s 与 tsv kind=%s 不符"
                             % (entry["name"], entry["form"], row["kind"]))
        ex_files = calls_examples(entry["name"], docs)
        for kind in forms:
            form = "命令" if kind in ("cmd", "bare") else "式中函数"
            path = "%s_%s.md" % (FORM_DIR[form], entry["name"])
            call = (calls.get(entry["name"]) or [None])[0]
            form_entry = entry
            if kind == "func" and entry["name"] in SQL_EXPRESSIONS:
                signature, usage = SQL_EXPRESSIONS[entry["name"]]
                form_entry = dict(entry, sig=["`%s` → 整数" % signature],
                                  usage=(usage, "按 `fork_sql.cpp` 的式中函数注册构造的语法示例"))
                call = None  # 场景 6 用的是这五个名字的命令形态。
            if not (EXAMPLES.get((entry["name"], form)) or ex_files or form_entry["usage"][0]):
                raise SystemExit("缺用例：%s（%s）—— 每篇文档至少要有一段上下文示例"
                                 % (entry["name"], form))
            if path in out:
                raise SystemExit("重复文档：%s" % path)
            out[path] = render(row, form_entry, form, docs.get(entry["name"]),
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
    for filename in sorted(os.listdir(args.out)):
        if (filename.endswith(".md") and filename not in docs
                and filename.startswith(tuple(prefix + "_" for prefix in FORM_DIR.values()))):
            if args.check:
                drift.append("多余：%s" % filename)
            else:
                os.remove(os.path.join(args.out, filename))
                print("删除 %s" % filename)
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