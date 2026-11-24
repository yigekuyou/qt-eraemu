#!/usr/bin/env python3
"""从 emuera.sk.doc 提取的**语义摘要**（手写转录，供 gen_ext_docs.py 渲染逐名文档）。

为什么要有这个文件：`sk_docs.tsv` 只能机读到「签名 / 返回值 / 形态 / 出处」这些
结构，真正的规格（参数表、返回码、边界、Skia 改了什么）在正文散文里。散文不能靠
正则搬，但也不该让 44 篇文档各自去猜 —— 于是在这里按名字转录成 bullet，每条都写明
出自哪一页，渲染时原样落进 `## 语义 → ### 文档记载`。

规矩（别破坏）：
  · 只写文档写了的东西；文档没写的（多数错误码、重复调用、越界行为）就写「文档未写」；
  · 每条末尾带上出处（页名或小节），方便回查；
  · **不写** eratw 的调用点观察 —— 真实目录怎么用不是规格；文档与 eratw 写法真冲突的，
    在 `## 备注` 里点名（例：`GETSOUNDORBGMINFO` 文档说式中関数、eratw 写成语句）。

`FAMILY` 是同页多名的公共规格（SQL 族一页 5 个名字，逐篇重复没意义）。
"""
import io
import os

HERE = os.path.dirname(os.path.abspath(__file__))

# ---------------------------------------------------------------------------
# 逐名：文档正文的转录（键 = 名字）
# ---------------------------------------------------------------------------
DOC_SEM = {
    # ---------------- SQL：连接 ----------------
    "SQL_CONNECT": """
- 签名 `int SQL_CONNECT dbName(, connectionString)`：用 `dbName` 当**识别名**连一个 SQLite 库；
  省略 `connectionString` 时用内存库（`Data Source=:memory:`）。同名连接已存在时也返回 `1`，
  真失败则抛错（不是返回 0）。〔SQL_CONNECT.md〕
- 连接串可以指任意路径（例 `Data Source=plugins/my_data.db`），不限 `sav/sql/`；相对路径以游戏内容根目录为基准，
  绝对路径按原样使用。WAL、缓存、只读等行为都靠连接串自己给，引擎不设 PRAGMA。〔SQL_CONNECT.md §注意〕
- 与 `SQL_CONNECTION_OPEN` 共用一个连接池 —— 同一个名字不能用两种方式同时连。
  文档写「回标题画面 / `RESETDATA` 时全部连接自动关闭」，但**蛇版源码不是这样**：
  `SqlManager.CloseAll()` 只由 `GlobalStatic.Reset()`（`Program.cs:359`，重启 / 换游戏目录）
  调用；`RESETDATA` 指令（`Instraction.Child.cs:1955`）与「最初から」开局
  （`Process.SystemProc.cs:253`）都只调 `vEvaluator.ResetData()`（变量 + 角色，
  `VariableEvaluator.cs:1721`），回标题同理（`Process.BeginTitle`）。〔SQL_CONNECT.md §注意 + 源码〕
- 文档没写：连不上时的错误形态、同名重复 `SQL_CONNECT` 的连接串会不会被换掉。
""",
    "SQL_CONNECTION_OPEN": """
- 签名 `int SQL_CONNECTION_OPEN name`：dotnet 版便利连接，自动在 `sav/sql/<name>.db` 建/开库；
  同名连接已存在时先关再连，成功返回 `1`。〔SQL_CONNECT.md〕
- 文档形态：命令 + 式中函数。**本移植只实现命令形态**——`L = SQL_CONNECTION_OPEN("x")`
  报 `未定义的函数 SQL_CONNECTION_OPEN`（2026-11-21 test_cli 探针实测）。
- **本移植实测对照**（最小游戏目录、CWD=游戏目录）：
  建库位置 ✓ `SQL_CONNECTION_OPEN "EXTDOC"` → `sav/sql/EXTDOC.db` 自动创建、`RESULT:0 = 1`；
  同名先关再连 ✓（建表插数据后再次 open 同名，`RESULT=1`、旧数据查得回）；
  与 `SQL_CONNECT` 共用连接池 ✓（顶替式：open 后 `SQL_CONNECT "S", "Data Source=:memory:"`
  同名不报错，后续操作走新连接）；
  `RESETDATA` **不**关闭 ✓（open 后 `RESETDATA`，再执行仍查得到 —— 与蛇版一致：
  `GlobalStatic.Reset()` 才 CloseAll，RESETDATA 只重置变量）；
  PRAGMA ✗ 实测 `journal_mode=delete`、`synchronous=2(FULL)`（Qt QSQLITE 默认），
  既不是 dotnet 版的 `OFF/OFF` 也不是 Skia 版的 `WAL/NORMAL`——文档记载的两套自动 PRAGMA 都没实现；
  路径校验 ✗ 文档说 Skia 版禁止路径分隔符与 `..`，实测 `SQL_CONNECTION_OPEN "../x"`
  silently 建到 `sav/x.db`、`"../../x"` 建到**游戏目录根** `x.db`——`..` 逃逸未被拒绝
  （可写出游戏目录，WAL/OFF 差异也影响性能与崩溃恢复）。
""",
    "SQL_EXECUTE_NONQUERY": """
- 签名 `int SQL_EXECUTE_NONQUERY dbName, sql`：跑**不返回结果集**的 SQL
  （`INSERT` / `UPDATE` / `DELETE` / `CREATE TABLE` …），返回**受影响行数**。〔SQL_EXECUTE.md〕
- 前提：先用 `SQL_CONNECT` / `SQL_CONNECTION_OPEN` 连上，否则报错。〔SQL_EXECUTE.md §注意〕
- `sql` 是**原样交给 SQLite 的文本** —— 引擎不解析、不改写；要绑参数必须换
  `SQL_P_EXECUTE_*` 系（`@0,@1…`），否则就是自己拼串。〔SQL_EXECUTE.md §注意〕
- 文档明确支持命令和式中函数两种形态。〔SQL_EXECUTE.md §ヒント〕
""",
    "SQL_P_EXECUTE_NONQUERY": """
- 签名 `int SQL_P_EXECUTE_NONQUERY dbName, sql(, param0, param1, …)`：参数化的非查询，
  返回受影响行数。〔SQL_PARAM.md〕
- 占位符是 `@0`、`@1`…（**0 起**，按位置），不是 `?`、也不是命名参数；文档只说「按顺序替换」。
  〔SQL_PARAM.md §注意〕
- **所有参数值都当字符串传**，由 SQLite 按列型自行转换 —— 这就是真实目录里到处
  `TOSTR(...)` 的原因。〔SQL_PARAM.md §注意〕
- 文档没写：`@N` 个数与实参个数不一致时的行为。
""",
    "SQL_EXECUTE_READER": """
- 签名 `int SQL_EXECUTE_READER dbName, sql`：跑查询，返回一个 **Reader ID**（整数），交给
  `SQL_READER_*` 消费。〔SQL_EXECUTE.md〕
- Reader 用后**必须** `SQL_READER_CLOSE`，不然泄漏（文档明写）。〔SQL_EXECUTE.md §注意〕
- 示例里 ID 直接存普通整数变量（`LOCAL = SQL_EXECUTE_READER(...)`），可见它就是槽位号，
  不是对象引用。〔SQL_EXECUTE.md 例〕
""",
    "SQL_P_EXECUTE_READER": """
- 签名 `int SQL_P_EXECUTE_READER dbName, sql(, param0, …)`：参数化查询，返回 Reader ID。
  〔SQL_PARAM.md〕
- 绑定规则与 `SQL_P_EXECUTE_NONQUERY` 相同：`@0,@1…` 按位置、值全按字符串。〔SQL_PARAM.md〕
- 例：`SELECT * FROM users WHERE age > @0` + `"26"`。〔SQL_PARAM.md 例〕
""",
    "SQL_EXECUTE_SCALAR_STRING": """
- 签名 `str SQL_EXECUTE_SCALAR_STRING dbName, sql`：跑标量查询，取**首行首列**当字符串；
  结果 NULL 或没有行时返回**空串**。〔SQL_EXECUTE.md〕
- 同族还有 `_SCALAR_LONG`（整数，NULL/无行 → `0`）与 Skia 私有的 `_SCALAR_FLOAT`
  （浮点，NULL/无行 → `0.0`）。〔SQL_EXECUTE.md〕
""",
    "SQL_P_EXECUTE_SCALAR_LONG": """
- 签名 `int SQL_P_EXECUTE_SCALAR_LONG dbName, sql(, param0, …)`：参数化标量查询，返回整数；
  NULL 或无行 → `0`。〔SQL_PARAM.md〕
- 绑定规则同前：`@0,@1…`、按位置、值全按字符串。〔SQL_PARAM.md〕
""",
    "SQL_P_EXECUTE_SCALAR_STRING": """
- 签名 `str SQL_P_EXECUTE_SCALAR_STRING dbName, sql(, param0, …)`：参数化标量查询，返回字符串；
  NULL 或无行 → 空串。〔SQL_PARAM.md〕
- 绑定规则同前：`@0,@1…`、按位置、值全按字符串。〔SQL_PARAM.md〕
""",
    # ---------------- SQL：游标 ----------------
    "SQL_READER_READ": """
- 签名 `int SQL_READER_READ readerId`：游标前进一行；有数据 `1`，没有更多行 `0`。
  〔SQL_READER.md〕
- 读列之前必须至少 `READ` 一次（文档明写「列値の読み取り前に…必要」）。〔SQL_READER.md §注意〕
- 标准写法是 `REPEAT` / `WHILE` + `SIF !SQL_READER_READ(ID) BREAK`，读完 `CLOSE`。〔SQL_READER.md 例〕
""",
    "SQL_READER_GET_LONG": """
- 签名 `int SQL_READER_GET_LONG readerId, columnIndex`：取**当前行**第 `columnIndex` 列
  （**0 起**）的整数值。〔SQL_READER.md〕
- 同族：`_GET_STRING`（字符串）、Skia 私有 `_GET_FLOAT`（浮点）、`_ISNULL`（判 NULL）。〔SQL_READER.md〕
- 文档没写：列号越界、列不是数字时会怎样；要判 NULL 得先用 `SQL_READER_ISNULL`。
""",
    "SQL_READER_GET_STRING": """
- 签名 `str SQL_READER_GET_STRING readerId, columnIndex`：取当前行第 N 列（0 起）的字符串值。
  〔SQL_READER.md〕
- 示例里 `%SQL_READER_GET_STRING(LOCAL, 0)%` 直接进 FORM 串，说明它返回的就是普通字符串值。
  〔SQL_READER.md 例〕
""",
    "SQL_READER_ISNULL": """
- 签名 `int SQL_READER_ISNULL readerId, columnIndex`：当前行第 N 列是 NULL → `1`，否则 `0`。
  〔SQL_READER.md〕
- 文档示例的固定套路：`SIF SQL_READER_ISNULL(ID, N)` 打 `NULL`，`SIF !…` 才去 `GET_LONG`。
  〔SQL_READER.md 例〕
""",
    "SQL_READER_CLOSE": """
- 签名 `int SQL_READER_CLOSE readerId`：关闭游标、释放资源，返回 `1`。〔SQL_READER.md〕
- 文档反复强调「使用后**必ず** CLOSE，否则资源泄漏」。〔SQL_READER.md §注意〕
- 文档没写：重复 CLOSE、CLOSE 一个已失效 ID 的行为。
""",
    # ---------------- SQL：XML ----------------
    "SQL_IMPORT_MAP_XML": """
- 签名 `int SQL_IMPORT_MAP_XML dbName, tableName, filePath`：把 MAP 形式 XML
  （`<map><p><k>键</k><v>值</v></p></map>`）导进表，成功 `1`。〔SQL_XML.md〕
- **自动建表**：`k TEXT PRIMARY KEY, v TEXT`；写入用 `INSERT OR REPLACE`（所以重复导入是覆盖）。
  〔SQL_XML.md〕
- 用 `XmlReader` 流式解析，大文件也能吃；导出/导入路径相对程序目录。〔SQL_XML.md §注意〕
- 同族：`SQL_IMPORT_DT_XML` / `SQL_EXPORT_MAP_XML` / `SQL_EXPORT_DT_XML` /
  `SQL_IMPORT_XML_CUSTOM`（见 `doc_facts.FAMILY['SQL_XML']`）。
""",
    # ---------------- 音频 ----------------
    "GETSOUNDORBGMINFO": """
- 签名 `int GETSOUNDORBGMINFO channelId {, infoType}`：`channelId` 0–9 是音效通道，`-1` 指 BGM。
  〔SOUNDCONTROL.md〕
- `infoType` 取值：`1` 总时长(ms) / `2` 当前位置(ms) / `3` 播放状态(`0` 暂停、`1` 在放) /
  `4` 通道音量(0–100) / `5` 播放速度(百分比，100=原速)。〔SOUNDCONTROL.md §infoType〕
- **省略 `infoType`**：`RESULT:0`–`RESULT:4` 依次写全上面 5 项，返回值 = `RESULT:0`（总时长）。
  〔SOUNDCONTROL.md〕
- 文档把这族归成「すべて式中関数として使用します」，但 eratw 的真实写法是语句
  `GETSOUNDORBGMINFO -1, 5` —— 两种形态都得认（本移植两种诊断都报过）。
""",
    "BGMCONTROL": """
- 签名 `int BGMCONTROL action {, speed, preservePitch}`：`SOUNDCONTROL` 的 BGM 版
  （不带通道号，固定作用于 BGM）。〔SOUNDCONTROL.md〕
- `action`：`0` 暂停 / `1` 继续 / `2` 停止 / `3` 变速；`3` 时 `speed` 是百分比（100=原速），
  `preservePitch` 0=变调、1=保持音调，**省略时为 1**。〔SOUNDCONTROL.md §action〕
- 返回：成功 `1`，非法 `action` 时 `-2`（`SOUNDCONTROL` 才多一个非法通道的 `-1`）。〔SOUNDCONTROL.md〕
- 变速用 SoundTouch 库；`action=3` 之外多给的参数文档没说是忽略还是报错。
""",
    # ---------------- 绘制 ----------------
    "SETIMAGELAYERL": """
- `SETIMAGELAYER` 的**行相对**版：自动 `followScroll=1`，永远锚在当前显示行，不能指定别的行。
  〔SETIMAGELAYERL.md〕
- 参数：`spriteName`, `depth`（必填；正值在文字**后面**，负值在文字前面）, `xpos`, `ypos`
  （相对行位置的偏移，与 HTML `<img>` 的 `xpos`/`ypos` 同义，含 `ShapePositionShift`）,
  `width`（0=用原宽）, `height`（0=用原高）, `opacity`（**0–255**，默认 `255`）,
  `colorMatrix`（5×5 数组的引用）。〔SETIMAGELAYERL.md §パラメータ〕
- `xpos=0, ypos=0` 时与同行 `<img>` **完全重合** —— 这就是它的卖点，不用再自己算 `GETLINEY`。
  〔SETIMAGELAYERL.md §ヒント〕
- **只支持命令语法**（式中函数调不到）；第 3–8 参数可以用空参 `,,` 吃默认值；WINAPI 模式不可用。
  〔SETIMAGELAYERL.md §注意〕
""",
    "TEXT_BGC_ON": """
- 签名 `TEXT_BGC_ON R, G, B, Alpha%`：给**其后所有行**设整行背景色；`R`/`G`/`B` 0–255，
  `Alpha%` 0–100（0 全透明、100 不透明）。〔TEXT_BGC.md〕
- 背景矩形 = 行全宽（`ClientWidth`）× 行高（`LineHeight`）；**只有该行真有文字才画**，空行不画。
  〔TEXT_BGC.md〕
- 一直生效到 `TEXT_BGC_OFF`；只能整行，span/单字背景要走 HTML 内联样式。〔TEXT_BGC.md §注意〕
- 没有 save/restore 嵌套：设新色就是覆盖旧色。〔TEXT_BGC.md §注意〕
""",
    "TEXT_BGC_OFF": """
- 签名 `TEXT_BGC_OFF`（无参，返回 void）：清掉 `TEXT_BGC_ON` 设的背景色，恢复透明。
  〔TEXT_BGC.md〕
- 返回 `void`：不影响 `RESULT`（文档的「戻り値」列写 `void`，不是 `なし`）。〔TEXT_BGC.md 表〕
- 没设过就 OFF 的行为文档没写（推定无副作用）。
""",
    "BITMAP_CACHE_ENABLE": """
- 签名 `BITMAP_CACHE_ENABLE bool`（返回 void，作者 JukesBouver99，图标 `etc` —— 不是蛇版原创）：
  把频繁变色文本按位图绘制来提速；开启后对其后**所有行**生效。〔BITMAP_CACHE_ENABLE.md〕
- 用法就是一对开关：`BITMAP_CACHE_ENABLE 1` … 重的部分 … `BITMAP_CACHE_ENABLE 0`。
  〔BITMAP_CACHE_ENABLE.md〕
- 代价：文档明说「文本显示位置可能偏移」。〔BITMAP_CACHE_ENABLE.md〕
- **Skia 变更（类 C）**：EM+EE 里它是式中関数（有返回值），Skia 改成**命令**（返回なし）；
  功能没变，但 `RESULT = BITMAP_CACHE_ENABLE(1)` 这种老写法在 Skia 下编译不过。
  〔BITMAP_CACHE_ENABLE.md §Skia版の変更点〕
""",
    # ---------------- 输入 ----------------
    "TINPUTNF": """
- 签名 `TINPUTNF timeLimit, defaultValue(, displayTimeRemain, timeOverMessage, allowClick)`，
  与 `TINPUT` **同参同返回**；唯一差别是 **NF = NoFocus**：进 `WaitInputNoFocus`，不做文本框
  位置对齐，所以**不强推滚动**，玩家可以自由回看历史输出。〔TINPUTNF.md〕
- 保留 `TINPUT` 的超时机制、按钮高亮与 tooltip、原生输入管线。〔TINPUTNF.md〕
- 文档明确「命令のみ対応」—— 不能当式中函数用。〔TINPUTNF.md §ヒント〕
- 文档图标是 **IconEmuera**：这是 **Emuera 基线命令**，不是蛇版私有；本移植缺它是基线缺口。
  〔TINPUTNF.md 表〕
- 典型用途：动态地图动画、实时标题画面 —— 每帧刷新但不要抢滚动位置。〔TINPUTNF.md §典型的な用途〕
""",
    "TINPUTSNF": """
- 签名 `TINPUTSNF timeLimit, defaultValue(, displayTimeRemain, timeOverMessage, allowClick)`，
  与 `TINPUTS` 同参同返回（结果是 `RESULTS` 字符串），差别同样是 **NF = NoFocus**：不强推滚动。
  〔TINPUTNF.md〕
- 文档把它与 `TINPUTNF` 放在同一页同一条目里，形态标注也是「命令のみ対応」。〔TINPUTNF.md〕
- 图标 **IconEmuera** → Emuera 基线命令。〔TINPUTNF.md 表〕
- 文档示例的帧循环里就是 `TINPUTSNF ANIM_INTERVAL, "UPDATE", 0, ""` 配 `SELECTCASE RESULTS`。
  〔TINPUTNF.md §典型的な用途〕
""",
    "SEQUENCEINPUT": """
- 签名 `int SEQUENCEINPUT inputString`，**返回恒为 0**：把字符串排进下一次输入等待，
  引擎到 `WaitInput` 时自己按「填框 + 回车」处理。〔SEQUENCEINPUT.md〕
- `\\n` 分段：每段各对应**一次**独立的 ERB 输入等待；`\\e` 被识别成 MesSkip（跳过等待）；
  FORM 解析时 `\\e` 保持 `\\`+`e` 两字符，专供这条路径识别。〔SEQUENCEINPUT.md〕
- `WaitInput` 与 `WaitInputNoFocus`（NF 后缀命令）**都生效**。〔SEQUENCEINPUT.md〕
- `CanRestructure=false`：不参与常量折叠（所以别指望编译期求值）。〔SEQUENCEINPUT.md §注意〕
""",
    "ENABLE_INPUT_MACRO": """
- 签名 `int ENABLE_INPUT_MACRO`（无参，**返回恒 0**）：恢复输入宏解析 —— 也就是默认行为。
  〔ENABLE_INPUT_MACRO.md〕
- 恢复的是 `PressEnterKey` 原本那套：`(...)` 重复宏、`\\n` 分段、`\\e` MesSkip。〔ENABLE_INPUT_MACRO.md〕
- `CanRestructure=false`，不参与常量折叠。〔ENABLE_INPUT_MACRO.md §注意〕
""",
    "DISABLE_INPUT_MACRO": """
- 签名 `int DISABLE_INPUT_MACRO`（无参，**返回恒 0**）：关掉**所有输入**（文本框 + `SEQUENCEINPUT`）
  的宏解析 —— 输入原样当一段文本收下，`(...)` 重复、`\\n` 分段、`\\e` 跳过统统不做。
  〔DISABLE_INPUT_MACRO.md〕
- 默认状态是**开**（与 `PressEnterKey` 原行为一致），用 `ENABLE_INPUT_MACRO` 回到默认。
  〔DISABLE_INPUT_MACRO.md〕
- 典型用途：让玩家输入原始文本（密钥、正则、带括号的句子）而不被当宏展开。
""",
    # ---------------- 数值 ----------------
    "ROUND": """
- 签名 `int/float ROUND value`：**同名重载**，Int 进 Int 出、Float 进 Float 出（没有 F 后缀）。
  〔MATH_EXTENSION.md §端数処理〕
- 舍入规则明写 `MidpointRounding.AwayFromZero`：0.5 向**远离 0**的方向进位
  （`2.5→3`、`-2.5→-3`）。〔MATH_EXTENSION.md §端数処理〕
- 同组 `FLOOR` / `CEIL` 同型；这一组是 Skia 私有（图标 IconSK）。〔MATH_EXTENSION.md〕
""",
    "UNCHECKED_ADD": """
- 签名 `int UNCHECKED_ADD a, b`：C# `unchecked` 语义的加法 —— 溢出**回绕**，不抛异常、不告警。
  〔UNCHECKED.md〕
- 背景：Skia 版把普通 `+ - *` 和一元 `-` 换成了 SafeArithmetic（溢出时告警并 clamp 到
  `Long.MaxValue` / `Long.MinValue`），所以要回绕（哈希、乱序数）就得显式走 UNCHECKED 族。
  〔UNCHECKED.md〕
- 同族 `UNCHECKED_SUB` / `UNCHECKED_MUL` / `UNCHECKED_NEG`。〔UNCHECKED.md 表〕
- 文档警告：它们**不报**溢出，别拿它当普通加法。〔UNCHECKED.md §注意〕
""",
    "UNCHECKED_MUL": """
- 签名 `int UNCHECKED_MUL a, b`：`unchecked` 乘法，溢出回绕、无告警。〔UNCHECKED.md〕
- 文档给的典型写法是哈希累加：`hash = UNCHECKED_ADD(hash, UNCHECKED_MUL(31, someValue))`。
  〔UNCHECKED.md 例〕
- 与 `UNCHECKED_ADD` 同一族，依据同样来自「普通运算符已被 SafeArithmetic 保护」这件事。
  〔UNCHECKED.md〕
""",
    "GETANIMETIMER": """
- 签名 `int GETANIMETIMER`（无参）：返回**当前动画重绘间隔**，单位毫秒。〔SETANIMETIMER.md〕
- 配套的 `SETANIMETIMER time` 指定间隔：Emuera 平时在 `INPUT` 等输入等待里不重绘，设了间隔才会
  在等待期间按间隔动画；`TINPUT` 这类**带超时**的命令期间不重绘。〔SETANIMETIMER.md〕
- 不受配置「フレーム毎秒」影响，也不受 `REDRAW` 抑止影响；实际间隔会比设定略慢，所以设定值要
  比动画 `delay` 小得多。〔SETANIMETIMER.md〕
- **Skia 变更（类 C）**：`SETANIMETIMER` 在 EM+EE 里是式中関数（恒返回 1），Skia 改成命令；
  `GETANIMETIMER` 是 Skia 新加的（EM+EE 没有），命令/式中函数都能用。
  〔SETANIMETIMER.md §Skia版の変更点〕
""",
    "GETPLATFORM": """
- 签名 `int GETPLATFORM`（无参）：返回平台号 —— `0` Windows / `1` Android / `2` iOS /
  `3` macOS / `4` Linux / `5` Unknown。〔GETPLATFORM.md〕
- `CanRestructure=true`：可以参与常量折叠（编译期就能定值）。〔GETPLATFORM.md〕
- 文档的用例是跨平台分支：移动端跳过某段处理。〔GETPLATFORM.md §ヒント〕
""",
}

# ---------------------------------------------------------------------------
# 同页多名：公共规格（键 = sk_docs.tsv 的 page）
# ---------------------------------------------------------------------------
FAMILY = {
    "SQL_CONNECT": """
- 这一页是**连接管理**三件：`SQL_CONNECTION_OPEN`（dotnet 版便利函数）、`SQL_CONNECT`（Skia 低层）、
  `SQL_DISCONNECT`。〔SQL_CONNECT.md〕
- 三者**共用一个连接池**，同一个名字不能两种方式同时连。文档说回标题 / `RESETDATA` 时全部自动关闭，
  但蛇版源码只在 `GlobalStatic.Reset()`（重启 / 换目录）关，`RESETDATA` 与回标题都只重置变量。
  〔SQL_CONNECT.md §注意 + GlobalStatic.cs:105 / Program.cs:359〕
- `SQL_CONNECTION_OPEN name`：在 `sav/sql/` 下自动建/开 `name.db`，同名先关再连，成功 `1`；
  DotNet 原版为性能把 `PRAGMA journal_mode=OFF; synchronous=OFF;` 且**不校验 name 路径**
  （可被 `../../` 穿越）；Skia 改为 `WAL` + `NORMAL`，并禁止路径分隔符与 `..`。
  〔SQL_CONNECT.md §注意〕
- `SQL_DISCONNECT dbName`：断开并释放，返回 `1`。〔SQL_CONNECT.md〕
""",
    "SQL_EXECUTE": """
- 这一页是**执行**五行：`SQL_EXECUTE_NONQUERY`（受影响行数）、`SQL_EXECUTE_READER`（Reader ID）、
  `SQL_EXECUTE_SCALAR_LONG` / `_SCALAR_STRING`（dotnet 起）与 Skia 私有的 `_SCALAR_FLOAT`。
  〔SQL_EXECUTE.md〕
- 标量族取**首行首列**，NULL 或无行时分别返回 `0` / 空串 / `0.0`。〔SQL_EXECUTE.md〕
- 全部要求先连库；Reader 必须 `SQL_READER_CLOSE`。〔SQL_EXECUTE.md §注意〕
- hint 写「命令、式中関数両方対応」→ 语句形态和 `%…%` 里都能用。〔SQL_EXECUTE.md §ヒント〕
""",
    "SQL_PARAM": """
- 这一页是**参数化**六行：`SQL_ESCAPE`（字符串转义）＋ `SQL_P_EXECUTE_NONQUERY` / `_READER` /
  `_SCALAR_LONG` / `_SCALAR_STRING`（dotnet 起）与 Skia 私有的 `_SCALAR_FLOAT`。〔SQL_PARAM.md〕
- 占位符是 `@0`、`@1`…（0 起，按位置），**不是** `?`、也不是命名参数。〔SQL_PARAM.md §注意〕
- 所有绑定值都**按字符串**传，SQLite 再按列型转 —— 所以 ERB 侧普遍写 `TOSTR(...)`。
  〔SQL_PARAM.md §注意〕
- 文档把 `SQL_ESCAPE` 定为**兜底**：能参数化就别拼串（防注入）。它只做单引号加倍（`'` → `''`）。
  〔SQL_PARAM.md〕
""",
    "SQL_READER": """
- 这一页是**游标**六行：`READ`（前进一行）、`GET_LONG` / `GET_STRING` / `ISNULL`（dotnet 起）、
  Skia 私有的 `GET_FLOAT`、`CLOSE`。〔SQL_READER.md〕
- 规矩两条，文档都用「必ず / 必要」写明：取列前至少 `READ` 一次；用完**必须** `CLOSE`。
  〔SQL_READER.md §注意〕
- `columnIndex` 0 起；`ISNULL` 返回 `1`/`0`，判 NULL 要先于取值。〔SQL_READER.md〕
""",
    "SQL_XML": """
- 这一页是**XML 进出**五行：`SQL_IMPORT_MAP_XML` / `SQL_IMPORT_DT_XML` /
  `SQL_EXPORT_MAP_XML` / `SQL_EXPORT_DT_XML` / `SQL_IMPORT_XML_CUSTOM`。〔SQL_XML.md〕
- MAP 形式：`<map><p><k>键</k><v>值</v></p></map>`；导入时**自动建表** `k TEXT PRIMARY KEY, v TEXT`
  并 `INSERT OR REPLACE`。〔SQL_XML.md〕
- DT 形式：Schema + Data **两个文件**，列型（INTEGER/TEXT）从 Schema 推。〔SQL_XML.md〕
- CUSTOM：`rowXPath` 指行节点，`columnMappings` 写 `"列1=子节点,列2=@属性"`，**全列 TEXT**。
  〔SQL_XML.md〕
- 导入用 `XmlReader` 流式（大文件 OK）；导出路径相对**程序目录**。〔SQL_XML.md §注意〕
""",
}

# ---------------------------------------------------------------------------
# 只有文档、eratw 零调用的名字：一句话定位（键 = 名字）
# ---------------------------------------------------------------------------
DOC_ONLY_ONE_LINE = {
    "SQL_CONNECTION_OPEN": "dotnet 版的便利连接：`sav/sql/<name>.db`，自动建库、自动 PRAGMA。",
    "SQL_DISCONNECT": "按名字断开连接并释放资源；引擎自己只在重启 / 换目录时全关（RESETDATA 不关）。",
    "SQL_ESCAPE": "把 `'` 变成 `''` 的转义函数，参数化查询用不上时的兜底。",
    "SQL_EXECUTE_SCALAR_LONG": "整数标量：首行首列，NULL/无行 → `0`。",
    "SQL_EXECUTE_SCALAR_FLOAT": "浮点标量（Skia 私有）：NULL/无行 → `0.0`。",
    "SQL_P_EXECUTE_SCALAR_FLOAT": "参数化浮点标量（Skia 私有）。",
    "SQL_READER_GET_FLOAT": "按列号取浮点值（Skia 私有）。",
    "SQL_IMPORT_DT_XML": "DataTable 形式（Schema + Data 两文件）导入，列型从 Schema 推。",
    "SQL_EXPORT_MAP_XML": "把表导成 MAP 形式 XML（k/v 两列）。",
    "SQL_EXPORT_DT_XML": "把表导成 DataTable 形式（Schema + Data 两文件）。",
    "SQL_IMPORT_XML_CUSTOM": "自定义 XML 导入：行 XPath + `\"列=@属性/子节点\"` 映射，全列 TEXT。",
}
# ---------------------------------------------------------------------------
# 文档与真实调用点冲突的地方（会渲染成 `## 备注` 里的 ⚠ 条目）
# ---------------------------------------------------------------------------
# 只登记**真冲突**：文档说的形状/形态与 eratw 的写法对不上，实现时二选一或都认。
# 只是文档更详细、或调用点看不出来的，不算冲突（那些写在 DOC_SEM 里）。
CONFLICTS = {
    "TEXT_BGC_ON": [
        "文档的签名是 `TEXT_BGC_ON R, G, B, Alpha%`（四个参数），eratw 的全部调用点只传两个"
        "（`颜色整数, 不透明度`，如 `地点转换.ERB:55`）。要么蛇版实现的是 2 参版而文档写的是"
        "另一分支的 4 参版，要么 eratw 那几处会因参数个数不符报错 —— 实现前必须先定。",
    ],
    "GETSOUNDORBGMINFO": [
        "文档说音效族「すべて式中関数として使用します」，而 eratw 的写法是语句"
        "（`GETSOUNDORBGMINFO -1, 5`，`音乐播放.ERB:469`），本移植对这两种写法**都**报过不认识"
        "（tsv 的 `kind=cmd+func` 就是这么来的）。实现时两种形态都得支持，不能只按文档做函数。",
    ],
    "UNCHECKED_ADD": [
        "文档只说「unchecked」（并提到普通运算的边界是 `Long.Max/Min`，即 64 位），eratw 那段哈希"
        "却用 `& 0x7fffffff`、`/ 0x80000000`，只有 32 位有符号回绕才成立。位宽不定，哈希结果就不同。",
    ],
    "UNCHECKED_MUL": [
        "同 `UNCHECKED_ADD`：位宽（32 vs 64）没有文档结论，调用点的取模/除法组合指向 32 位。",
    ],
}
