# SQL_READER_READ

> 来源范围：本文说的是**本移植**（`src/eraengine`）的状态。语义只有一个事实源：
> **`emuera.sk.doc` 的 Reference 页**（权威）—— 签名/参数/返回/形态取自它；文档给了 `!!! example` 块的，示例原样落在 `sk_examples/`，用法里照抄。
> 四棵 C# 参考树里都没有实现，没有源码可对；文档与 eratw 写法真冲突的地方写在「备注」里。

- **类别**：式中函数
- **形态**：式中函数
- **归属**：dotnet 版新增（类 A'：`emuera.sk.doc` 标 Icondotnet，蛇版之外的另一条来源）
- **签名**：
  - `SQL_READER_READ(<游标句柄>)` → 0/1
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/SQL_READER.md`（dotnet 版（Icondotnet））—— 签名/参数/返回/形态以它为准。
  `test/data/{commands,functions}/` 未收录（`emuera.em` 等四棵 C# 树无实现，无源码可引）。
- **登记**：kind=func hits=27 first_site=ERB/DLC/实用设置补丁/CharaImg_GroupIndex.ERB:299 in_scene=1 status=ok
- **测试**：`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里调用一次（该文件由 `gen_ext_scene.py` 从 `ext_calls.tsv` 生成）；装载期诊断由 `check_ext_commands.py` 按本行结算（`[XFAIL]` / `[XPASS]`）。

## 语义

### 文档记载（emuera.sk.doc）

- **出处**：`emuera.sk.doc` → `docs/Reference/SQL_READER.md`（dotnet 版（Icondotnet））
- **文档签名**：`int SQL_READER_READ readerId`
- **文档参数**：`int` → 返回 `int`
- **文档形态**：命令 + 式中函数（hint 原话：「命令、式中関数両方対応しています。」）

- 签名 `int SQL_READER_READ readerId`：游标前进一行；有数据 `1`，没有更多行 `0`。
  〔SQL_READER.md〕
- 读列之前必须至少 `READ` 一次（文档明写「列値の読み取り前に…必要」）。〔SQL_READER.md §注意〕
- 标准写法是 `REPEAT` / `WHILE` + `SIF !SQL_READER_READ(ID) BREAK`，读完 `CLOSE`。〔SQL_READER.md 例〕

### 文档示例（sk_examples）

- `test/扩展/sk_examples/SQL_READER_READ.erb`：**有**（26 行，`emuera.sk.doc` 该页 `!!! example` 块的原样落盘）—— 全文见下面「用法 → 文档示例」。

## 用法

本移植**已实现**这个名字（核心名表 / 扩展注册表里有它），但**没写过运行期断言**；下面的写法取自 `emuera.sk.doc` 的签名与示例。要钉住行为得先写进 `test/扩展/ext_calls.tsv`、重跑 `gen_ext_scene.py`，再在场景里断言返回值。

### 最小调用（场景里的那一行）

`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里就是这一行，形态取自文档签名。

```erb
SQL_READER_READ(0)
```

- 出处：`test/扩展/ext_calls.tsv`（SQL_READER_READ）

### 最小调用

调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。

```erb
WHILE SQL_READER_READ(reader)
	L_ID = SQL_READER_GET_LONG(reader, 0)
WEND
```

- 出处：ERB/魔改内容/qol/qol_PHARMACY.ERB:1059；同形见 ERB/DLC/实用设置补丁/CharaImg_GroupIndex.ERB:299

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

### 行循环 + 计数 + 按列打印

`WHILE SQL_READER_READ(reader)` 一行一次；循环体里混用 GET_LONG/GET_STRING。

```erb
row_count = 0
WHILE SQL_READER_READ(reader)
	row_count ++
	PRINTFORM #{SQL_READER_GET_LONG(reader, COL_RECIPE_PRODUCT_ID), 5}
	PRINTFORM  %SQL_READER_GET_STRING(reader, COL_RECIPE_INGREDIENTS), 30%
	PRINTFORM  x{SQL_READER_GET_LONG(reader, COL_RECIPE_AMOUNT)}
	PRINTL 
WEND
SQL_READER_CLOSE reader
```

- 出处：ERB/魔改内容/qol/qol_PHARMACY.ERB:1059-1070

## 源码实现

- 本移植（`src/eraengine`）：**已注册**（`rg -w SQL_READER_READ src/eraengine` 有登记点）；本篇不抄指令地址，语义以「文档记载」为准。
- 运行期断言：**没有**（`in_scene=0`，场景 6 里没有它的调用行）——这一篇是**语义记录**，不是行为证据。

```text
状态：已实现（ok）—— 缺的是运行期证据
补证据顺序：写进 ext_calls.tsv → 重跑 gen_ext_scene.py → 场景里断言返回值 → 出错再回来改本篇
```

## 备注
- 返回 0/1 还是 ±1 无依据（只作条件用）。
- 文档图标 `Icondotnet`：**不是蛇版私有**，别按「作者自己加的」处理。
- 文档形态是「命令 + 式中函数」，本篇按 tsv 的 `kind=func` 登记（场景里只调这一种形态；另一种等实现时补断言）。
- 文档没写的部分（错误码、越界、重复调用）在本篇里明确标「文档没写」，不是漏抄 —— 实现前若要定这些，得自己立规矩并写进 `test/data/`。
