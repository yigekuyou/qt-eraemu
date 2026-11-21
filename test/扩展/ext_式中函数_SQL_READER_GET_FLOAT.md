# SQL_READER_GET_FLOAT

> 来源范围：本文说的是**本移植**（`src/eraengine`）的状态。语义只有一个事实源：
> **`emuera.sk.doc` 的 Reference 页**（权威）—— 签名/参数/返回/形态取自它；文档给了 `!!! example` 块的，示例原样落在 `sk_examples/`，用法里照抄。
> 四棵 C# 参考树里都没有实现，没有源码可对；文档与 eratw 写法真冲突的地方写在「备注」里。

- **类别**：式中函数
- **形态**：式中函数
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `float SQL_READER_GET_FLOAT readerId, columnIndex`（文档签名，返回 `float`）
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/SQL_READER.md`（蛇版私有（IconSK））—— 签名/参数/返回/形态以它为准。
  `test/data/{commands,functions}/` 未收录（`emuera.em` 等四棵 C# 树无实现，无源码可引）。
- **登记**：kind=func hits=0 first_site=doc:Reference/SQL_READER.md in_scene=1 status=ok
- **测试**：`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里调用一次（该文件由 `gen_ext_scene.py` 从 `ext_calls.tsv` 生成）；装载期诊断由 `check_ext_commands.py` 按本行结算（`[XFAIL]` / `[XPASS]`）。

## 语义

### 文档记载（emuera.sk.doc）

- **出处**：`emuera.sk.doc` → `docs/Reference/SQL_READER.md`（蛇版私有（IconSK））
- **文档签名**：`float SQL_READER_GET_FLOAT readerId, columnIndex`
- **文档参数**：`int, int` → 返回 `float`
- **文档形态**：命令 + 式中函数（hint 原话：「命令、式中関数両方対応しています。」）

- 这一页是**游标**六行：`READ`（前进一行）、`GET_LONG` / `GET_STRING` / `ISNULL`（dotnet 起）、
  Skia 私有的 `GET_FLOAT`、`CLOSE`。〔SQL_READER.md〕
- 规矩两条，文档都用「必ず / 必要」写明：取列前至少 `READ` 一次；用完**必须** `CLOSE`。
  〔SQL_READER.md §注意〕
- `columnIndex` 0 起；`ISNULL` 返回 `1`/`0`，判 NULL 要先于取值。〔SQL_READER.md〕

- 本名字一句话定位：按列号取浮点值（Skia 私有）。

### 文档示例（sk_examples）

- `test/扩展/sk_examples/SQL_READER_GET_FLOAT.erb`：**有**（26 行，`emuera.sk.doc` 该页 `!!! example` 块的原样落盘）—— 全文见下面「用法 → 文档示例」。

## 用法

本移植**已实现**这个名字（核心名表 / 扩展注册表里有它），但**没写过运行期断言**；下面的写法取自 `emuera.sk.doc` 的签名与示例。要钉住行为得先写进 `test/扩展/ext_calls.tsv`、重跑 `gen_ext_scene.py`，再在场景里断言返回值。

### 最小调用（场景里的那一行）

`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里就是这一行，形态取自文档签名。

```erb
SQL_READER_GET_FLOAT(0, 2)
```

- 出处：`test/扩展/ext_calls.tsv`（SQL_READER_GET_FLOAT）

### 文档示例（emuera.sk.doc）

文档页 `!!! example` 块原样搬过来：完整的初始化 + 使用 + 收尾，比最短调用更能说明这个 API 的用法。

```erb
@SYSTEM_TITLE
    SQL_CONNECTION_OPEN "test"
    SQL_EXECUTE_NONQUERY "test", "CREATE TABLE IF NOT EXISTS data (k TEXT, v INTEGER, f REAL)"
    SQL_EXECUTE_NONQUERY "test", "INSERT INTO data VALUES ('a', 10, 3.14)"
    SQL_EXECUTE_NONQUERY "test", "INSERT INTO data VALUES ('b', NULL, NULL)"

    LOCAL = SQL_EXECUTE_READER("test", "SELECT * FROM data")
    REPEAT 100
        SIF !SQL_READER_READ(LOCAL)
            BREAK
        PRINTFORM %SQL_READER_GET_STRING(LOCAL, 0)%: 
        SIF SQL_READER_ISNULL(LOCAL, 1)
            PRINT NULL
        SIF !SQL_READER_ISNULL(LOCAL, 1)
            PRINTFORM {SQL_READER_GET_LONG(LOCAL, 1)}
        PRINTFORM  / 
        SIF SQL_READER_ISNULL(LOCAL, 2)
            PRINT NULL
        SIF !SQL_READER_ISNULL(LOCAL, 2)
            PRINTFORM {SQL_READER_GET_FLOAT(LOCAL, 2)}
        PRINTL
    REND
    SQL_READER_CLOSE LOCAL

    SQL_DISCONNECT "test"
    WAIT
```

- 出处：`emuera.sk.doc` → `docs/Reference/SQL_READER.md` 的 example 块

## 源码实现

- 本移植（`src/eraengine`）：**已注册**（`rg -w SQL_READER_GET_FLOAT src/eraengine` 有登记点）；本篇不抄指令地址，语义以「文档记载」为准。
- 运行期断言：**没有**（`in_scene=0`，场景 6 里没有它的调用行）——这一篇是**语义记录**，不是行为证据。

```text
状态：已实现（ok）—— 缺的是运行期证据
补证据顺序：写进 ext_calls.tsv → 重跑 gen_ext_scene.py → 场景里断言返回值 → 出错再回来改本篇
```

## 备注
- eratw 真实目录**零调用** —— 它是 `emuera.sk.doc` 里与 eratw 在用名字同页、同族的成员，登记进表是为了让「SQL 族要么整族补、要么整族不补」这条判断可执行。
- 文档形态是「命令 + 式中函数」，本篇按 tsv 的 `kind=func` 登记（场景里只调这一种形态；另一种等实现时补断言）。
- 文档没写的部分（错误码、越界、重复调用）在本篇里明确标「文档没写」，不是漏抄 —— 实现前若要定这些，得自己立规矩并写进 `test/data/`。
