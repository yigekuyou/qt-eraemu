# SQL_CONNECT

> 来源范围：本文说的是**本移植**（`src/eraengine`）的状态。语义只有一个事实源：
> **`emuera.sk.doc` 的 Reference 页**（权威）—— 签名/参数/返回/形态取自它；文档给了 `!!! example` 块的，示例原样落在 `sk_examples/`，用法里照抄。

- **类别**：命令 + 式中函数
- **形态**：式中函数
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `SQL_CONNECT(连接名[, 连接串])` → 整数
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

`fork_sql.cpp` 的两种形态共用同一实现。式中函数直接产生整数值，调用本身不改写 `RESULT`。

### 最小调用

在表达式中取值。除连接本身外，示例要求已有连接，部分还需要表、文件或游标。

```erb
LOCAL = SQL_CONNECT("demo")
```

- 出处：按 `fork_sql.cpp` 的式中函数注册构造的语法示例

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

## 源码实现

- 本移植（`src/eraengine`）：`fork_sql.cpp` 的两种形态共用同一实现。式中函数直接产生整数值，调用本身不改写 `RESULT`。

```text
状态：已实现（ok）
```

## 备注
- 省略连接串时打开内存数据库。
