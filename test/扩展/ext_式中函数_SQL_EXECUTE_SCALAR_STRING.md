# SQL_EXECUTE_SCALAR_STRING

> 来源范围：本文说的是**本移植**（`src/eraengine`）的状态。语义只有一个事实源：
> **`emuera.sk.doc` 的 Reference 页**（权威）—— 签名/参数/返回/形态取自它；文档给了 `!!! example` 块的，示例原样落在 `sk_examples/`，用法里照抄。
> 四棵 C# 参考树里都没有实现，没有源码可对；文档与 eratw 写法真冲突的地方写在「备注」里。

- **类别**：式中函数
- **形态**：式中函数
- **归属**：dotnet 版新增（类 A'：`emuera.sk.doc` 标 Icondotnet，蛇版之外的另一条来源）
- **签名**：
  - `SQL_EXECUTE_SCALAR_STRING(<连接名>, <SQL>)` → 字符串
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/SQL_EXECUTE.md`（dotnet 版（Icondotnet））—— 签名/参数/返回/形态以它为准。
  `test/data/{commands,functions}/` 未收录（`emuera.em` 等四棵 C# 树无实现，无源码可引）。
- **登记**：kind=func hits=21 first_site=ERB/魔改内容/TRANSLATION/CSV.ERB:9 in_scene=1 status=ok
- **测试**：`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里调用一次（该文件由 `gen_ext_scene.py` 从 `ext_calls.tsv` 生成）；装载期诊断由 `check_ext_commands.py` 按本行结算（`[XFAIL]` / `[XPASS]`）。

## 语义

### 文档记载（emuera.sk.doc）

- **出处**：`emuera.sk.doc` → `docs/Reference/SQL_EXECUTE.md`（dotnet 版（Icondotnet））
- **文档签名**：`str SQL_EXECUTE_SCALAR_STRING dbName, sql`
- **文档参数**：`string, string` → 返回 `string`
- **文档形态**：命令 + 式中函数（hint 原话：「命令、式中関数両方対応しています。」）

- 签名 `str SQL_EXECUTE_SCALAR_STRING dbName, sql`：跑标量查询，取**首行首列**当字符串；
  结果 NULL 或没有行时返回**空串**。〔SQL_EXECUTE.md〕
- 同族还有 `_SCALAR_LONG`（整数，NULL/无行 → `0`）与 Skia 私有的 `_SCALAR_FLOAT`
  （浮点，NULL/无行 → `0.0`）。〔SQL_EXECUTE.md〕

### 文档示例（sk_examples）

- `test/扩展/sk_examples/SQL_EXECUTE_SCALAR_STRING.erb`：**有**（25 行，`emuera.sk.doc` 该页 `!!! example` 块的原样落盘）—— 全文见下面「用法 → 文档示例」。

## 用法

本移植**已实现**这个名字（核心名表 / 扩展注册表里有它），但**没写过运行期断言**；下面的写法取自 `emuera.sk.doc` 的签名与示例。要钉住行为得先写进 `test/扩展/ext_calls.tsv`、重跑 `gen_ext_scene.py`，再在场景里断言返回值。

### 最小调用（场景里的那一行）

`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里就是这一行，形态取自文档签名。

```erb
SQL_EXECUTE_SCALAR_STRING("EXT_DB", "SELECT k FROM ext_t LIMIT 1")
```

- 出处：`test/扩展/ext_calls.tsv`（SQL_EXECUTE_SCALAR_STRING）

### 最小调用

调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。

```erb
TR_RESULT '= SQL_EXECUTE_SCALAR_STRING("TR_DB", @"SELECT v FROM CSV_MAP WHERE k = '%SAFE_NAME%';")
```

- 出处：ERB/魔改内容/TRANSLATION/CSV.ERB:9；同形 4 处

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

### 按主键取一个字符串（汉化词表）

单值查询直接进字符串变量；取不到时按调用点看是空串（这里用 `%SAFE_NAME%` 拼键）。

```erb
TR_RESULT '= SQL_EXECUTE_SCALAR_STRING("TR_DB", @"SELECT v FROM CSV_MAP WHERE k = '%SAFE_NAME%';")
IF TR_RESULT == ""
	; 词表没命中
ENDIF
```

- 出处：ERB/魔改内容/TRANSLATION/CSV.ERB:9-11

## 源码实现

- 本移植（`src/eraengine`）：**已注册**（`rg -w SQL_EXECUTE_SCALAR_STRING src/eraengine` 有登记点）；本篇不抄指令地址，语义以「文档记载」为准。
- 运行期断言：**没有**（`in_scene=0`，场景 6 里没有它的调用行）——这一篇是**语义记录**，不是行为证据。

```text
状态：已实现（ok）—— 缺的是运行期证据
补证据顺序：写进 ext_calls.tsv → 重跑 gen_ext_scene.py → 场景里断言返回值 → 出错再回来改本篇
```

## 备注
- 无结果行时返回空串还是报错无依据。
- 文档图标 `Icondotnet`：**不是蛇版私有**，别按「作者自己加的」处理。
- 文档形态是「命令 + 式中函数」，本篇按 tsv 的 `kind=func` 登记（场景里只调这一种形态；另一种等实现时补断言）。
- 文档没写的部分（错误码、越界、重复调用）在本篇里明确标「文档没写」，不是漏抄 —— 实现前若要定这些，得自己立规矩并写进 `test/data/`。
