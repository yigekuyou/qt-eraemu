# SQL_CONNECT

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口。语义分两层写：
> **文档记载**（`emuera.sk.doc` 的 Reference 页，权威）与**调用点观察**（`/tmp/logs/eratw-sub-modding` 的真实 ERB，说的是这个游戏怎么用）。
> 两层冲突时以文档为准，冲突本身写进「备注」—— 四棵 C# 参考树里都没有实现，所以没有源码可对，只能这样摆事实。

- **类别**：命令
- **形态**：命令
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `SQL_CONNECT <连接名>, <连接字符串>`
  - `SQL_CONNECT <连接名>`（省略连接串）
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/SQL_CONNECT.md`（蛇版私有（IconSK））—— 签名/参数/返回/形态以它为准。
  `test/data/{commands,functions}/` 未收录（`emuera.em` 等四棵 C# 树无实现，无源码可引）。
- **登记**：kind=cmd hits=12 first_site=ERB/魔改内容/qol/qol_PHARMACY.ERB:89 in_scene=1 status=xfail
- **测试**：`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里调用一次（该文件由 `gen_ext_scene.py` 从 `ext_calls.tsv` 生成）；装载期诊断由 `check_ext_commands.py` 按本行结算（`[XFAIL]` / `[XPASS]`）。

## 语义

### 文档记载（emuera.sk.doc）

- **出处**：`emuera.sk.doc` → `docs/Reference/SQL_CONNECT.md`（蛇版私有（IconSK））
- **文档签名**：`int SQL_CONNECT dbName(, connectionString)`
- **文档参数**：`string(, string)` → 返回 `int`
- **文档形态**：命令 + 式中函数（hint 原话：「命令、式中関数両方対応しています。」）

- 签名 `int SQL_CONNECT dbName(, connectionString)`：用 `dbName` 当**识别名**连一个 SQLite 库；
  省略 `connectionString` 时用内存库（`Data Source=:memory:`）。同名连接已存在时也返回 `1`，
  真失败则抛错（不是返回 0）。〔SQL_CONNECT.md〕
- 连接串可以指任意路径（例 `Data Source=plugins/my_data.db`），不限 `sav/sql/`；WAL、缓存、
  只读等行为都靠连接串自己给，引擎不设 PRAGMA。〔SQL_CONNECT.md §注意〕
- 与 `SQL_CONNECTION_OPEN` 共用一个连接池 —— 同一个名字不能用两种方式同时连。
  回标题画面 / `RESETDATA` 时全部连接自动关闭。〔SQL_CONNECT.md §注意〕
- 文档没写：连不上时的错误形态、同名重复 `SQL_CONNECT` 的连接串会不会被换掉。

### 调用点观察（eratw 真实 ERB）

- 给一个**命名连接**登记 SQLite 数据源；后续 `SQL_*` 的第一个参数就是这个名字。
  真实目录里连接串固定写成 `"Data Source=plugins/<库>.db"`（`qol_data` /
  `qol_card` / `portrait_map` / `img_index` 四个库）。
- `qol_db.ERB:61` 只给名字不给连接串 —— 文档说省略 `connectionString` 就是**内存库**
  （`Data Source=:memory:`），所以那一处连的是临时库（同名连接已存在时也返回 1）。
- 同名连接在 `qol_card.ERB:49` 与 `:159` 各调一次：返回 1 不代表「新开」，文档说同名已存在也返 1。
- 所有调用点都是语句形态、都不看返回值；文档给了返回值（成功 1、失败抛错）。

## 用法

文档给的写法（照 `emuera.sk.doc` 的示例/签名，**本移植还不能跑**：这些名字装载期就报「未识别」，照抄只会得到诊断；实现后按同样形态写断言）：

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

- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w SQL_CONNECT` 为空；装载期报「未识别的指令（语句形态）」。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中）。
- 文档（`emuera.sk.doc`）：有专页，**规格是齐的** —— 缺的不是语义而是实现。

```text
状态：未实现（xfail）
实现顺序：照文档定语义 → 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- SQL 族 15 个名字在真实目录约 422 处调用，是本目录最大的一块空位（`空位.md` P1）。
- 实现前先补 `test/data/language/SQL.md`：连接生命周期、值类型（整型/串）和错误返回都要先定。
- 文档形态是「命令 + 式中函数」，本篇按 tsv 的 `kind=cmd` 登记（场景里只调这一种形态；另一种等实现时补断言）。
- 文档没写的部分（错误码、越界、重复调用）在本篇里明确标「文档没写」，不是漏抄 —— 实现前若要定这些，得自己立规矩并写进 `test/data/`。
