# SQL_P_EXECUTE_NONQUERY

> 来源范围：本文说的是**本移植**（`src/eraengine`）的状态。语义只有一个事实源：
> **`emuera.sk.doc` 的 Reference 页**（权威）—— 签名/参数/返回/形态取自它；文档给了 `!!! example` 块的，示例原样落在 `sk_examples/`，用法里照抄。

- **类别**：命令 + 式中函数
- **形态**：命令
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `SQL_P_EXECUTE_NONQUERY <连接名>, <SQL>[, <绑定值>…]`（`@0,@1…`）
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/SQL_PARAM.md`（蛇版私有（IconSK））—— 签名/参数/返回/形态以它为准。
- **登记**：kind=cmd+func hits=0 first_site=doc:Reference/SQL_PARAM.md in_scene=0 status=ok
- **测试**：场景 6 的 `ext_calls.tsv` 记录使用命令形态。

## 语义

### 文档记载（emuera.sk.doc）

- **出处**：`emuera.sk.doc` → `docs/Reference/SQL_PARAM.md`（蛇版私有（IconSK））
- **文档签名**：`int SQL_P_EXECUTE_NONQUERY dbName, sql(, param0, param1, ...)`
- **文档参数**：`string, string(, string...)` → 返回 `int`
- **文档形态**：命令 + 式中函数（hint 原话：「命令、式中関数両方対応しています。」）

- 签名 `int SQL_P_EXECUTE_NONQUERY dbName, sql(, param0, param1, …)`：参数化的非查询，
  返回受影响行数。〔SQL_PARAM.md〕
- 占位符是 `@0`、`@1`…（**0 起**，按位置），不是 `?`、也不是命名参数；文档只说「按顺序替换」。
  〔SQL_PARAM.md §注意〕
- **所有参数值都当字符串传**，由 SQLite 按列型自行转换 —— 这就是真实目录里到处
  `TOSTR(...)` 的原因。〔SQL_PARAM.md §注意〕
- 文档没写：`@N` 个数与实参个数不一致时的行为。

### 文档示例（sk_examples）

- `test/扩展/sk_examples/SQL_P_EXECUTE_NONQUERY.erb`：**有**（22 行，`emuera.sk.doc` 该页 `!!! example` 块的原样落盘）—— 全文见下面「用法 → 文档示例」。

## 用法

`fork_sql.cpp` 的两种形态共用同一实现。命令成功时将整数结果写入 `RESULT`。

### 最小调用（场景里的那一行）

`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里就是这一行，形态取自文档签名。

```erb
SQL_P_EXECUTE_NONQUERY "EXT_DB", "INSERT INTO ext_t VALUES (@0, @1, @2)", "k", 1, "2.5"
```

- 出处：`test/扩展/ext_calls.tsv`（SQL_P_EXECUTE_NONQUERY）

### 最小调用

调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。

```erb
; 真实写法（FORM 展开）
SQL_P_EXECUTE_NONQUERY "QOL_DISH_DB", @"INSERT INTO _meta (key, value) VALUES ('pharma_schema_version', '{NOW_VERSION}')"
; 按参数化语义的等价写法（推定）
SQL_P_EXECUTE_NONQUERY "QOL_DISH_DB", "INSERT INTO _meta (key, value) VALUES ('pharma_schema_version', @0)", NOW_VERSION
```

- 出处：ERB/魔改内容/qol/qol_PHARMACY.ERB:212（真实）、同族 `SQL_P_EXECUTE_SCALAR_LONG` 的 `@0` 写法见 `隙间渔获.ERB:308`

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

### 真实写法：ERB 侧先展开 FORM，再整条交给 P 版

调用点全部是 `@"…{VAR}…"`：`{}` 在进 SQL 之前就被 ERB 展开了，所以这一段等价于拼接式。

```erb
SQL_P_EXECUTE_NONQUERY "QOL_DISH_DB", @"INSERT OR REPLACE INTO _meta (key, value) VALUES ('pharma_schema_version', '{NOW_VERSION}')"
```

- 出处：ERB/魔改内容/qol/qol_PHARMACY.ERB:212；同文件 :113/:169/:196 同形

### 参数化写法（按 2026-04-26 的绑定语义，推定）

`@0` 由第二个实参绑定；真实目录没有这种写法，但同族的 `SQL_P_EXECUTE_SCALAR_LONG` 有（见该篇）。

```erb
SQL_P_EXECUTE_NONQUERY "QOL_DISH_DB", "INSERT INTO _meta (key, value) VALUES (@0, @1)", "pharma_schema_version", NOW_VERSION
```

- 出处：推定；绑定形态的真实依据见 ERB/DLC/生活系统大修/生活系统_隙间渔获.ERB:308

## 源码实现

- 本移植（`src/eraengine`）：`fork_sql.cpp` 的两种形态共用同一实现。命令成功时将整数结果写入 `RESULT`。

```text
状态：已实现（ok）
```

## 备注
- 绑定值的类型规则文档给了：**所有参数按字符串传**，SQLite 按列型自己转 —— 这就是调用点到处 `TOSTR(...)` 的原因；`SQL_ESCAPE`（单引号加倍）是同页的兜底函数。
