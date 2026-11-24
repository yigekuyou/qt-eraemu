# SQL_CONNECTION_OPEN

> 来源范围：本文说的是**本移植**（`src/eraengine`）的状态。语义只有一个事实源：
> **`emuera.sk.doc` 的 Reference 页**（权威）—— 签名/参数/返回/形态取自它；文档给了 `!!! example` 块的，示例原样落在 `sk_examples/`，用法里照抄。
> 四棵 C# 参考树里都没有实现，没有源码可对；文档与 eratw 写法真冲突的地方写在「备注」里。

- **类别**：命令
- **形态**：命令
- **归属**：dotnet 版新增（类 A'：`emuera.sk.doc` 标 Icondotnet，蛇版之外的另一条来源）
- **签名**：
  - `int SQL_CONNECTION_OPEN name`（文档签名，返回 `int`）
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/SQL_CONNECT.md`（dotnet 版（Icondotnet））—— 签名/参数/返回/形态以它为准。
  `test/data/{commands,functions}/` 未收录（`emuera.em` 等四棵 C# 树无实现，无源码可引）。
- **登记**：kind=cmd hits=0 first_site=doc:Reference/SQL_CONNECT.md in_scene=1 status=ok
- **测试**：`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里调用一次（该文件由 `gen_ext_scene.py` 从 `ext_calls.tsv` 生成）；装载期诊断由 `check_ext_commands.py` 按本行结算（`[XFAIL]` / `[XPASS]`）。

## 语义

### 文档记载（emuera.sk.doc）

- **出处**：`emuera.sk.doc` → `docs/Reference/SQL_CONNECT.md`（dotnet 版（Icondotnet））
- **文档签名**：`int SQL_CONNECTION_OPEN name`
- **文档参数**：`string` → 返回 `int`
- **文档形态**：命令 + 式中函数（hint 原话：「命令、式中関数両方対応しています。」）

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

### 文档示例（sk_examples）

- `test/扩展/sk_examples/SQL_CONNECTION_OPEN.erb`：**有**（22 行，`emuera.sk.doc` 该页 `!!! example` 块的原样落盘）—— 全文见下面「用法 → 文档示例」。

## 用法

本移植**已实现**这个名字（核心名表 / 扩展注册表里有它），但**没写过运行期断言**；下面的写法取自 `emuera.sk.doc` 的签名与示例。要钉住行为得先写进 `test/扩展/ext_calls.tsv`、重跑 `gen_ext_scene.py`，再在场景里断言返回值。

### 最小调用（场景里的那一行）

`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里就是这一行，形态取自文档签名。

```erb
SQL_CONNECTION_OPEN "EXT_DOC_DB"
```

- 出处：`test/扩展/ext_calls.tsv`（SQL_CONNECTION_OPEN）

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

- 本移植（`src/eraengine`）：**已注册**（`rg -w SQL_CONNECTION_OPEN src/eraengine` 有登记点）；本篇不抄指令地址，语义以「文档记载」为准。
- 运行期断言：**没有**（`in_scene=0`，场景 6 里没有它的调用行）——这一篇是**语义记录**，不是行为证据。

```text
状态：已实现（ok）—— 缺的是运行期证据
补证据顺序：写进 ext_calls.tsv → 重跑 gen_ext_scene.py → 场景里断言返回值 → 出错再回来改本篇
```

## 备注
- eratw 真实目录**零调用** —— 它是 `emuera.sk.doc` 里与 eratw 在用名字同页、同族的成员，登记进表是为了让「SQL 族要么整族补、要么整族不补」这条判断可执行。
- 文档图标 `Icondotnet`：**不是蛇版私有**，别按「作者自己加的」处理。
- 文档形态是「命令 + 式中函数」，本篇按 tsv 的 `kind=cmd` 登记（场景里只调这一种形态；另一种等实现时补断言）。
- 文档没写的部分（错误码、越界、重复调用）在本篇里明确标「文档没写」，不是漏抄 —— 实现前若要定这些，得自己立规矩并写进 `test/data/`。
