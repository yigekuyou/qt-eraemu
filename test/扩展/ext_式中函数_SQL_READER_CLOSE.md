# SQL_READER_CLOSE

> 来源范围：本文说的是**本移植**（`src/eraengine`）的状态。语义只有一个事实源：
> **`emuera.sk.doc` 的 Reference 页**（权威）—— 签名/参数/返回/形态取自它；文档给了 `!!! example` 块的，示例原样落在 `sk_examples/`，用法里照抄。

- **类别**：命令 + 式中函数
- **形态**：式中函数
- **归属**：dotnet 版新增（类 A'：`emuera.sk.doc` 标 Icondotnet，蛇版之外的另一条来源）
- **签名**：
  - `SQL_READER_CLOSE(游标句柄)` → 整数
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/SQL_READER.md`（dotnet 版（Icondotnet））—— 签名/参数/返回/形态以它为准。
- **登记**：kind=cmd+func hits=0 first_site=doc:Reference/SQL_READER.md in_scene=0 status=ok
- **测试**：场景 6 的 `ext_calls.tsv` 记录使用命令形态。

## 语义

### 文档记载（emuera.sk.doc）

- **出处**：`emuera.sk.doc` → `docs/Reference/SQL_READER.md`（dotnet 版（Icondotnet））
- **文档签名**：`int SQL_READER_CLOSE readerId`
- **文档参数**：`int` → 返回 `int`
- **文档形态**：命令 + 式中函数（hint 原话：「命令、式中関数両方対応しています。」）

- 签名 `int SQL_READER_CLOSE readerId`：关闭游标、释放资源，返回 `1`。〔SQL_READER.md〕
- 文档反复强调「使用后**必ず** CLOSE，否则资源泄漏」。〔SQL_READER.md §注意〕
- 文档没写：重复 CLOSE、CLOSE 一个已失效 ID 的行为。

### 文档示例（sk_examples）

- `test/扩展/sk_examples/SQL_READER_CLOSE.erb`：**有**（26 行，`emuera.sk.doc` 该页 `!!! example` 块的原样落盘）—— 全文见下面「用法 → 文档示例」。

## 用法

`fork_sql.cpp` 的两种形态共用同一实现。式中函数直接产生整数值，调用本身不改写 `RESULT`。

### 最小调用

在表达式中取值。除连接本身外，示例要求已有连接，部分还需要表、文件或游标。

```erb
LOCAL = SQL_READER_CLOSE(READER_ID)
```

- 出处：按 `fork_sql.cpp` 的式中函数注册构造的语法示例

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

- 本移植（`src/eraengine`）：`fork_sql.cpp` 的两种形态共用同一实现。式中函数直接产生整数值，调用本身不改写 `RESULT`。

```text
状态：已实现（ok）
```

## 备注
- 重复关闭、关闭已越界游标的行为无依据。
- 文档图标 `Icondotnet`：**不是蛇版私有**，别按「作者自己加的」处理。
