# DT_COLUMN_OPTIONS

> 来源范围：本文说的是**本移植**（`src/eraengine`）的状态。语义只有一个事实源：
> **`emuera.sk.doc` 的 Reference 页**（权威）—— 签名/参数/返回/形态取自它；文档给了 `!!! example` 块的，示例原样落在 `sk_examples/`，用法里照抄。

- **类别**：命令
- **形态**：命令
- **归属**：基线外·来源未定（类 B；`test/data/扩展/test_cli筛查.md` §9 另归为「EM 基线但本移植缺」）
- **签名**：
  - `int DT_COLUMN_OPTIONS dataTableName, columnName, option, optionValue([, option, optionValue] ...)`（文档签名，返回 `無し`）
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/DT_COLUMN.md`（EM 版（IconEM））—— 签名/参数/返回/形态以它为准。
- **登记**：kind=cmd hits=0 first_site=doc:Reference/DT_COLUMN.md in_scene=0 status=ok
- **测试**：场景 09 验证 DEFAULT, value 写法及其对新行的作用，另兼容 DEFAULT = value。

## 语义

### 文档记载（emuera.sk.doc）

- **出处**：`emuera.sk.doc` → `docs/Reference/DT_COLUMN.md`（EM 版（IconEM））
- **文档签名**：`int DT_COLUMN_OPTIONS dataTableName, columnName, option, optionValue([, option, optionValue] ...)`
- **文档参数**：`string, string, keyword, any([,keyword, any] ...)` → 返回 `無し`
- **文档形态**：仅命令（hint 原话：「命令、式中関数両方対応しています。`DT_COLUMN_OPTIONS`は命令のみです。」）

### 文档示例（sk_examples）

- `test/扩展/sk_examples/DT_COLUMN_OPTIONS.erb`：**有**（30 行，`emuera.sk.doc` 该页 `!!! example` 块的原样落盘）—— 全文见下面「用法 → 文档示例」。

## 用法

`DEFAULT, 值` 和 `DEFAULT = 值` 都可用。默认值对新增行生效。

### 文档示例（emuera.sk.doc）

文档页 `!!! example` 块原样搬过来：完整的初始化 + 使用 + 收尾，比最短调用更能说明这个 API 的用法。

```erb
@SYSTEM_TITLE 

    DT_CREATE "db"
    DT_COLUMN_ADD "db", "name"
    DT_COLUMN_ADD "db", "height", "int16"
    DT_COLUMN_ADD "db", "age", "int16"

    DT_COLUMN_OPTIONS "db", "age", DEFAULT, 5

    DT_ROW_ADD "db", "name", "Name1", "age", 11, "height", 132
    DT_ROW_ADD "db", "name", "Name2", "height", 164
    DT_ROW_ADD "db", "name", "Name3", "age", 18, "height", 159
    DT_ROW_ADD "db", "name", "Name4", "age", 33, "height", 180
    DT_ROW_ADD "db", "name", "Name5", "age", 18, "height", 172

    PRINT 列の名前：
    FOR LOCAL, 0, DT_COLUMN_NAMES("db")
        PRINTFORM %RESULTS:LOCAL% 
    NEXT
    PRINTL

    PRINTFORML 列の数：{DT_COLUMN_LENGTH("db")}，列「age」の存否：{DT_COLUMN_EXIST("db", "age")}

    PRINTFORML %DT_CELL_GETS("db", 1, "name")%の年齢は{DT_CELL_GET("db", 1, "age")}

    DT_COLUMN_REMOVE "db", "age"

    PRINTFORML 列の数：{DT_COLUMN_LENGTH("db")}，列「age」の存否：{DT_COLUMN_EXIST("db", "age")}

    ONEINPUT
```

- 出处：`emuera.sk.doc` → `docs/Reference/DT_COLUMN.md` 的 example 块

## 源码实现

- 本移植（`src/eraengine`）：`DEFAULT, 值` 和 `DEFAULT = 值` 都可用。默认值对新增行生效。

```text
状态：已实现（ok）
```

## 备注
- eratw 真实目录**零调用** —— 它是 `emuera.sk.doc` 里与 eratw 在用名字同页、同族的成员，登记进表是为了让「SQL 族要么整族补、要么整族不补」这条判断可执行。
- 文档图标 `IconEM`：**不是蛇版私有**，别按「作者自己加的」处理。
