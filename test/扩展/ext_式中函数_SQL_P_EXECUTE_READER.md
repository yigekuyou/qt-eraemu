# SQL_P_EXECUTE_READER

> 来源范围：本文说的是**本移植**（`src/eraengine`）的状态。语义只有一个事实源：
> **`emuera.sk.doc` 的 Reference 页**（权威）—— 签名/参数/返回/形态取自它；文档给了 `!!! example` 块的，示例原样落在 `sk_examples/`，用法里照抄。
> 四棵 C# 参考树里都没有实现，没有源码可对；文档与 eratw 写法真冲突的地方写在「备注」里。

- **类别**：式中函数
- **形态**：式中函数
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `SQL_P_EXECUTE_READER(<连接名>, <SQL>, <绑定值>…)` → 游标句柄
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/SQL_PARAM.md`（蛇版私有（IconSK））—— 签名/参数/返回/形态以它为准。
  `test/data/{commands,functions}/` 未收录（`emuera.em` 等四棵 C# 树无实现，无源码可引）。
- **登记**：kind=func hits=14 first_site=ERB/DLC/实用设置补丁/CharaImg_GroupIndex.ERB:298 in_scene=1 status=ok
- **测试**：`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里调用一次（该文件由 `gen_ext_scene.py` 从 `ext_calls.tsv` 生成）；装载期诊断由 `check_ext_commands.py` 按本行结算（`[XFAIL]` / `[XPASS]`）。

## 语义

### 文档记载（emuera.sk.doc）

- **出处**：`emuera.sk.doc` → `docs/Reference/SQL_PARAM.md`（蛇版私有（IconSK））
- **文档签名**：`int SQL_P_EXECUTE_READER dbName, sql(, param0, param1, ...)`
- **文档参数**：`string, string(, string...)` → 返回 `int`
- **文档形态**：命令 + 式中函数（hint 原话：「命令、式中関数両方対応しています。」）

- 签名 `int SQL_P_EXECUTE_READER dbName, sql(, param0, …)`：参数化查询，返回 Reader ID。
  〔SQL_PARAM.md〕
- 绑定规则与 `SQL_P_EXECUTE_NONQUERY` 相同：`@0,@1…` 按位置、值全按字符串。〔SQL_PARAM.md〕
- 例：`SELECT * FROM users WHERE age > @0` + `"26"`。〔SQL_PARAM.md 例〕

### 文档示例（sk_examples）

- `test/扩展/sk_examples/SQL_P_EXECUTE_READER.erb`：**有**（22 行，`emuera.sk.doc` 该页 `!!! example` 块的原样落盘）—— 全文见下面「用法 → 文档示例」。

## 用法

本移植**已实现**这个名字（核心名表 / 扩展注册表里有它），但**没写过运行期断言**；下面的写法取自 `emuera.sk.doc` 的签名与示例。要钉住行为得先写进 `test/扩展/ext_calls.tsv`、重跑 `gen_ext_scene.py`，再在场景里断言返回值。

### 最小调用（场景里的那一行）

`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里就是这一行，形态取自文档签名。

```erb
SQL_P_EXECUTE_READER("EXT_DB", "SELECT k FROM ext_t WHERE v = @0", 1)
```

- 出处：`test/扩展/ext_calls.tsv`（SQL_P_EXECUTE_READER）

### 最小调用

调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。

```erb
L_READER = SQL_P_EXECUTE_READER(GRAPH_DB_NAME, "SELECT from_node, to_node FROM GRAPH_EDGE WHERE map_id = @0 AND can_move = 1", TOSTR(MAPID))
```

- 出处：ERB/魔改内容/qol/qol_graph_init.ERB:181；同形见 ERB/DLC/实用设置补丁/CharaImg_GroupIndex.ERB:298

### 文档示例（emuera.sk.doc）

文档页 `!!! example` 块原样搬过来：完整的初始化 + 使用 + 收尾，比最短调用更能说明这个 API 的用法。

```erb
@SYSTEM_TITLE
    SQL_CONNECTION_OPEN "test"
    SQL_EXECUTE_NONQUERY "test", "CREATE TABLE IF NOT EXISTS users (name TEXT, age INTEGER)"

    ; パラメータ化挿入（安全）
    SQL_P_EXECUTE_NONQUERY "test", "INSERT INTO users VALUES (@0, @1)", "Alice", "25"
    SQL_P_EXECUTE_NONQUERY "test", "INSERT INTO users VALUES (@0, @1)", "Bob", "30"

    ; パラメータ化クエリ
    LOCAL = SQL_P_EXECUTE_READER("test", "SELECT * FROM users WHERE age > @0", "26")
    REPEAT 100
        SIF !SQL_READER_READ(LOCAL)
            BREAK
        PRINTFORML %SQL_READER_GET_STRING(LOCAL, 0)%: {SQL_READER_GET_LONG(LOCAL, 1)}歳
    REND
    SQL_READER_CLOSE LOCAL

    ; パラメータ化スカラークエリ
    PRINTFORML 25歳以上の人数：{SQL_P_EXECUTE_SCALAR_LONG("test", "SELECT COUNT(*) FROM users WHERE age > @0", "25")}

    SQL_DISCONNECT "test"
    WAIT
```

- 出处：`emuera.sk.doc` → `docs/Reference/SQL_PARAM.md` 的 example 块

### 带两个绑定参数的游标（寻路批量加载）

`@0/@1/@2` 依次对应后三个实参；实参先 `TOSTR`。

```erb
L_READER = SQL_P_EXECUTE_READER(GRAPH_DB_NAME, "SELECT target, distance, previous FROM GRAPH_DISTANCE WHERE map_id = @0 AND source = @1 AND distance != @2", TOSTR(L_MAPID), TOSTR(L_SOURCE_IDX), TOSTR(GRAPH_UNREACHABLE))
WHILE SQL_READER_READ(L_READER)
	L_CURRENT_IDX = SQL_READER_GET_LONG(L_READER, 0)
	L_DIST_ARR:L_CURRENT_IDX = SQL_READER_GET_LONG(L_READER, 1)
	L_PREV_ARR:L_CURRENT_IDX = SQL_READER_GET_LONG(L_READER, 2)
WEND
SQL_READER_CLOSE L_READER
```

- 出处：ERB/魔改内容/qol/qol_graph_query.ERB:93-99

## 源码实现

- 本移植（`src/eraengine`）：**已注册**（`rg -w SQL_P_EXECUTE_READER src/eraengine` 有登记点）；本篇不抄指令地址，语义以「文档记载」为准。
- 运行期断言：**没有**（`in_scene=0`，场景 6 里没有它的调用行）——这一篇是**语义记录**，不是行为证据。

```text
状态：已实现（ok）—— 缺的是运行期证据
补证据顺序：写进 ext_calls.tsv → 重跑 gen_ext_scene.py → 场景里断言返回值 → 出错再回来改本篇
```

## 备注
- 绑定值个数与 SQL 里 `@N` 个数不一致时的行为无依据（推定：报错或全 NULL，实现前需定）。
- 文档形态是「命令 + 式中函数」，本篇按 tsv 的 `kind=func` 登记（场景里只调这一种形态；另一种等实现时补断言）。
- 文档没写的部分（错误码、越界、重复调用）在本篇里明确标「文档没写」，不是漏抄 —— 实现前若要定这些，得自己立规矩并写进 `test/data/`。
