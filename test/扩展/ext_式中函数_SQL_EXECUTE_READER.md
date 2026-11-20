# SQL_EXECUTE_READER

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口。语义分两层写：
> **文档记载**（`emuera.sk.doc` 的 Reference 页，权威）与**调用点观察**（`/tmp/logs/eratw-sub-modding` 的真实 ERB，说的是这个游戏怎么用）。
> 两层冲突时以文档为准，冲突本身写进「备注」—— 四棵 C# 参考树里都没有实现，所以没有源码可对，只能这样摆事实。

- **类别**：式中函数
- **形态**：式中函数
- **归属**：dotnet 版新增（类 A'：`emuera.sk.doc` 标 Icondotnet，蛇版之外的另一条来源）
- **签名**：
  - `SQL_EXECUTE_READER(<连接名>, <SQL>)` → 游标句柄（整数）
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/SQL_EXECUTE.md`（dotnet 版（Icondotnet））—— 签名/参数/返回/形态以它为准。
  `test/data/{commands,functions}/` 未收录（`emuera.em` 等四棵 C# 树无实现，无源码可引）。
- **登记**：kind=func hits=13 first_site=ERB/fromEN/QOL/Qol_DishTaste.ERB:31 in_scene=1 status=xfail
- **测试**：`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里调用一次（该文件由 `gen_ext_scene.py` 从 `ext_calls.tsv` 生成）；装载期诊断由 `check_ext_commands.py` 按本行结算（`[XFAIL]` / `[XPASS]`）。

## 语义

### 文档记载（emuera.sk.doc）

- **出处**：`emuera.sk.doc` → `docs/Reference/SQL_EXECUTE.md`（dotnet 版（Icondotnet））
- **文档签名**：`int SQL_EXECUTE_READER dbName, sql`
- **文档参数**：`string, string` → 返回 `int`
- **文档形态**：命令 + 式中函数（hint 原话：「命令、式中関数両方対応しています。」）

- 签名 `int SQL_EXECUTE_READER dbName, sql`：跑查询，返回一个 **Reader ID**（整数），交给
  `SQL_READER_*` 消费。〔SQL_EXECUTE.md〕
- Reader 用后**必须** `SQL_READER_CLOSE`，不然泄漏（文档明写）。〔SQL_EXECUTE.md §注意〕
- 示例里 ID 直接存普通整数变量（`LOCAL = SQL_EXECUTE_READER(...)`），可见它就是槽位号，
  不是对象引用。〔SQL_EXECUTE.md 例〕

### 调用点观察（eratw 真实 ERB）

- 执行查询，返回一个**游标句柄**（整数，存普通变量），交给 `SQL_READER_*` 消费。
- 标准用法是 `WHILE SQL_READER_READ(reader)` 逐行读，读完 `SQL_READER_CLOSE`。
- 句柄本身没有类型，能当整数存进普通变量（`reader = …`）。

## 用法

文档给的写法（照 `emuera.sk.doc` 的示例/签名，**本移植还不能跑**：这些名字装载期就报「未识别」，照抄只会得到诊断；实现后按同样形态写断言）：

### 最小调用（场景里的那一行）

`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里就是这一行，形态取自文档签名。

```erb
SQL_EXECUTE_READER("EXT_DB", "SELECT k, v FROM ext_t")
```

- 出处：`test/扩展/ext_calls.tsv`（SQL_EXECUTE_READER）

### 最小调用

调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。

```erb
reader = SQL_EXECUTE_READER("QOL_DISH_DB", "SELECT item_id, types FROM QOL_ITEM_DB ORDER BY item_id")
WHILE SQL_READER_READ(reader)
	; SQL_READER_GET_LONG / _GET_STRING / _ISNULL 取列
WEND
SQL_READER_CLOSE reader
```

- 出处：ERB/魔改内容/qol/qol_item.ERB:524；循环形态见 ERB/fromEN/QOL/Qol_DishTaste.ERB:31-34

### 文档示例（emuera.sk.doc）

文档页 `!!! example` 块原样搬过来：完整的初始化 + 使用 + 收尾，比最短调用更能说明这个 API 的用法。

```erb
@SYSTEM_TITLE
    SQL_CONNECTION_OPEN "test"

    ; テーブル作成
    SQL_EXECUTE_NONQUERY "test", "CREATE TABLE IF NOT EXISTS scores (name TEXT, score INTEGER)"

    ; データ挿入
    SQL_EXECUTE_NONQUERY "test", "INSERT INTO scores VALUES ('Alice', 95)"
    SQL_EXECUTE_NONQUERY "test", "INSERT INTO scores VALUES ('Bob', 82)"

    ; スカラークエリ
    PRINTFORML 最高得点：{SQL_EXECUTE_SCALAR_LONG("test", "SELECT MAX(score) FROM scores")}
    PRINTFORML 1位の名前：{SQL_EXECUTE_SCALAR_STRING("test", "SELECT name FROM scores ORDER BY score DESC LIMIT 1")}

    ; Reader クエリ
    LOCAL = SQL_EXECUTE_READER("test", "SELECT * FROM scores")
    REPEAT 100
        SIF !SQL_READER_READ(LOCAL)
            BREAK
        PRINTFORML %SQL_READER_GET_STRING(LOCAL, 0)%: {SQL_READER_GET_LONG(LOCAL, 1)}点
    REND
    SQL_READER_CLOSE LOCAL

    SQL_DISCONNECT "test"
    WAIT
```

- 出处：`emuera.sk.doc` → `docs/Reference/SQL_EXECUTE.md` 的 example 块

### 遍历整表：READ → GET_* → CLOSE

游标句柄存普通变量；`WHILE` 里按列号取，结束后关闭。这段是 SQL 族最常见的一屏代码。

```erb
L_READER = SQL_EXECUTE_READER("QOL_CARD", "SELECT effect_id, func_name, trigger_mask, priority FROM QOL_CARD_EFFECT_DB ORDER BY effect_id")
WHILE SQL_READER_READ(L_READER)
	L_ID = SQL_READER_GET_LONG(L_READER, 0)
	IF L_ID >= 0 && L_ID < CARD_EFFECT_ID_MAX
		CARD_EFFECT_FUNCS:L_ID '= SQL_READER_GET_STRING(L_READER, 1)
		CARD_EFFECT_MASK:L_ID = SQL_READER_GET_LONG(L_READER, 2)
		CARD_EFFECT_PRIORITY:L_ID = SQL_READER_GET_LONG(L_READER, 3)
	ENDIF
WEND
SQL_READER_CLOSE L_READER
```

- 出处：ERB/魔改内容/qol/qol_card.ERB:84-92

## 源码实现

- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w SQL_EXECUTE_READER` 为空；装载期报「未识别的指令（场景里裸写）/ 未定义的函数（写进表达式时）」。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中）。
- 文档（`emuera.sk.doc`）：有专页，**规格是齐的** —— 缺的不是语义而是实现。

```text
状态：未实现（xfail）
实现顺序：照文档定语义 → 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- 文档示例把 ID 直接存进普通整数变量（`LOCAL = SQL_EXECUTE_READER(...)`），说明它就是个槽位号，不是对象；跨连接复用同一 ID 文档没写（推定不合法）。
- 文档图标 `Icondotnet`：**不是蛇版私有**，别按「作者自己加的」处理。
- 文档形态是「命令 + 式中函数」，本篇按 tsv 的 `kind=func` 登记（场景里只调这一种形态；另一种等实现时补断言）。
- 文档没写的部分（错误码、越界、重复调用）在本篇里明确标「文档没写」，不是漏抄 —— 实现前若要定这些，得自己立规矩并写进 `test/data/`。
