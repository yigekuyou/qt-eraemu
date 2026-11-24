# SQL_CONNECT

> 来源范围：本文说的是**本移植**（`src/eraengine`）的状态。语义只有一个事实源：
> **`emuera.sk.doc` 的 Reference 页**（权威）—— 签名/参数/返回/形态取自它；文档给了 `!!! example` 块的，示例原样落在 `sk_examples/`，用法里照抄。

- **类别**：命令 + 式中函数
- **形态**：命令
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `SQL_CONNECT <连接名>, <连接字符串>`
  - `SQL_CONNECT <连接名>`（省略连接串）
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/SQL_CONNECT.md`（蛇版私有（IconSK））—— 签名/参数/返回/形态以它为准。
- **登记**：kind=cmd+func hits=0 first_site=doc:Reference/SQL_CONNECT.md in_scene=0 status=ok
- **测试**：场景 6 的 `ext_calls.tsv` 记录使用命令形态。

## 语义

### 文档记载（emuera.sk.doc）

- **出处**：`emuera.sk.doc` → `docs/Reference/SQL_CONNECT.md`（蛇版私有（IconSK））
- **文档签名**：`int SQL_CONNECT dbName(, connectionString)`
- **文档参数**：`string(, string)` → 返回 `int`
- **文档形态**：命令 + 式中函数（hint 原话：「命令、式中関数両方対応しています。」）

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

### 文档示例（sk_examples）

- `test/扩展/sk_examples/SQL_CONNECT.erb`：**有**（22 行，`emuera.sk.doc` 该页 `!!! example` 块的原样落盘）—— 全文见下面「用法 → 文档示例」。

## 用法

`fork_sql.cpp` 的两种形态共用同一实现。命令成功时将整数结果写入 `RESULT`。

### 最小调用（场景里的那一行）

`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里就是这一行，形态取自文档签名。

```erb
SQL_CONNECT "EXT_DB", "Data Source=:memory:"
```

- 出处：`test/扩展/ext_calls.tsv`（SQL_CONNECT）

### 最小调用

调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。

```erb
SQL_CONNECT "QOL_CARD", "Data Source=plugins/qol_card.db"
SQL_CONNECT "TR_DB"
```

- 出处：ERB/魔改内容/qol/qol_card.ERB:49、ERB/魔改内容/qol/qol_db.ERB:61

### 文档示例（emuera.sk.doc）

文档页 `!!! example` 块原样搬过来：完整的初始化 + 使用 + 收尾，比最短调用更能说明这个 API 的用法。

```erb
@SYSTEM_TITLE
    ; SQL_CONNECTION_OPEN で簡単接続（DBファイルは sav/sql/mydb.db に配置）
    SQL_CONNECTION_OPEN "mydb"
    PRINTFORML 接続成功：{RESULT}

    ; テーブル作成
    SQL_EXECUTE_NONQUERY "mydb", "CREATE TABLE IF NOT EXISTS items (id INTEGER PRIMARY KEY, name TEXT, price INTEGER)"

    ; SQL_CONNECT でメモリデータベースに接続（一時データ処理用）
    SQL_CONNECT "memdb"
    PRINTFORML メモリDB接続成功：{RESULT}

    ; SQL_CONNECT でカスタムパスのデータベースに接続（プラグインデータディレクトリなど）
    SQL_CONNECT "QOL_DATA", "Data Source=plugins/qol_data.db"
    PRINTFORML プラグインDB接続成功：{RESULT}

    ; 接続切断
    SQL_DISCONNECT "mydb"
    SQL_DISCONNECT "memdb"
    SQL_DISCONNECT "QOL_DATA"

    WAIT
```

- 出处：`emuera.sk.doc` → `docs/Reference/SQL_CONNECT.md` 的 example 块

### 建连后建表、再读版本（初始化链）

一次建连，紧接着用**同一个连接名**建表与查询 —— 连接名就是后续所有 `SQL_*` 的句柄。

```erb
SQL_CONNECT "QOL_CARD", "Data Source=plugins/qol_card.db"
SQL_EXECUTE_NONQUERY "QOL_CARD", "CREATE TABLE IF NOT EXISTS _meta (key TEXT PRIMARY KEY, value TEXT)"
L_VER '= SQL_P_EXECUTE_SCALAR_STRING("QOL_CARD", "SELECT value FROM _meta WHERE key = 'card_schema_version'")
```

- 出处：ERB/魔改内容/qol/qol_card.ERB:49-51

### 同一连接名再次调用（重进设置界面）

重复调用不报错，后续查询继续用同名连接（推定：等价于重开/复用）。

```erb
SQL_CONNECT "QOL_CARD", "Data Source=plugins/qol_card.db"
```

- 出处：ERB/魔改内容/qol/qol_card.ERB:159

## 源码实现

- 本移植（`src/eraengine`）：`fork_sql.cpp` 的两种形态共用同一实现。命令成功时将整数结果写入 `RESULT`。

```text
状态：已实现（ok）
```

## 备注
- 省略连接串时打开内存数据库。
