# SQL_EXECUTE_NONQUERY

> 来源范围：本文说的是**本移植**（`src/eraengine`）的状态。语义只有一个事实源：
> **`emuera.sk.doc` 的 Reference 页**（权威）—— 签名/参数/返回/形态取自它；文档给了 `!!! example` 块的，示例原样落在 `sk_examples/`，用法里照抄。

- **类别**：命令 + 式中函数
- **形态**：命令
- **归属**：dotnet 版新增（类 A'：`emuera.sk.doc` 标 Icondotnet，蛇版之外的另一条来源）
- **签名**：
  - `SQL_EXECUTE_NONQUERY <连接名>, <SQL>`
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/SQL_EXECUTE.md`（dotnet 版（Icondotnet））—— 签名/参数/返回/形态以它为准。
- **登记**：kind=cmd+func hits=0 first_site=doc:Reference/SQL_EXECUTE.md in_scene=0 status=ok
- **测试**：场景 6 的 `ext_calls.tsv` 记录使用命令形态。

## 语义

### 文档记载（emuera.sk.doc）

- **出处**：`emuera.sk.doc` → `docs/Reference/SQL_EXECUTE.md`（dotnet 版（Icondotnet））
- **文档签名**：`int SQL_EXECUTE_NONQUERY dbName, sql`
- **文档参数**：`string, string` → 返回 `int`
- **文档形态**：命令 + 式中函数（hint 原话：「命令、式中関数両方対応しています。」）

- 签名 `int SQL_EXECUTE_NONQUERY dbName, sql`：跑**不返回结果集**的 SQL
  （`INSERT` / `UPDATE` / `DELETE` / `CREATE TABLE` …），返回**受影响行数**。〔SQL_EXECUTE.md〕
- 前提：先用 `SQL_CONNECT` / `SQL_CONNECTION_OPEN` 连上，否则报错。〔SQL_EXECUTE.md §注意〕
- `sql` 是**原样交给 SQLite 的文本** —— 引擎不解析、不改写；要绑参数必须换
  `SQL_P_EXECUTE_*` 系（`@0,@1…`），否则就是自己拼串。〔SQL_EXECUTE.md §注意〕
- 文档明确支持命令和式中函数两种形态。〔SQL_EXECUTE.md §ヒント〕

### 文档示例（sk_examples）

- `test/扩展/sk_examples/SQL_EXECUTE_NONQUERY.erb`：**有**（25 行，`emuera.sk.doc` 该页 `!!! example` 块的原样落盘）—— 全文见下面「用法 → 文档示例」。

## 用法

`fork_sql.cpp` 的两种形态共用同一实现。命令成功时将整数结果写入 `RESULT`。

### 最小调用（场景里的那一行）

`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里就是这一行，形态取自文档签名。

```erb
SQL_EXECUTE_NONQUERY "EXT_DB", "CREATE TABLE IF NOT EXISTS ext_t (k TEXT, v INTEGER, f REAL)"
```

- 出处：`test/扩展/ext_calls.tsv`（SQL_EXECUTE_NONQUERY）

### 最小调用

调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。

```erb
SQL_EXECUTE_NONQUERY "QOL_DISH_DB", "BEGIN TRANSACTION"
SQL_EXECUTE_NONQUERY "QOL_DISH_DB", @"CREATE TABLE IF NOT EXISTS _meta (key TEXT PRIMARY KEY, value TEXT)"
```

- 出处：ERB/魔改内容/qol/qol_PHARMACY.ERB:208、:92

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

### 用事务包住批量注册，最后 VACUUM

非查询语句的典型组合：`BEGIN TRANSACTION` → 多次注册 → `COMMIT` → `VACUUM`。

```erb
SQL_EXECUTE_NONQUERY "QOL_DISH_DB", "BEGIN TRANSACTION"
CALL QOL_PHARMA_RANK_REGISTER
CALL QOL_CRAFT_COND_REGISTER
CALL QOL_RECIPE_DATA_REGISTER
SQL_P_EXECUTE_NONQUERY "QOL_DISH_DB", @"INSERT OR REPLACE INTO _meta (key, value) VALUES ('pharma_schema_version', '{NOW_VERSION}')"
SQL_EXECUTE_NONQUERY "QOL_DISH_DB", "COMMIT"
SQL_EXECUTE_NONQUERY "QOL_DISH_DB", "VACUUM"
```

- 出处：ERB/魔改内容/qol/qol_PHARMACY.ERB:208-213

## 源码实现

- 本移植（`src/eraengine`）：`fork_sql.cpp` 的两种形态共用同一实现。命令成功时将整数结果写入 `RESULT`。

```text
状态：已实现（ok）
```

## 备注
- 与 `SQL_P_EXECUTE_NONQUERY` 的区别只在绑定方式：前者 SQL 里直接写值，后者用 `@0,@1…`。
- 文档图标 `Icondotnet`：**不是蛇版私有**，别按「作者自己加的」处理。
