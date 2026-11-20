# DT_NOCASE

> 来源范围：本文说的是**本移植**（`src/eraengine`）的状态。语义分两层写：
> **文档记载**（`emuera.sk.doc` 的 Reference 页，权威）与**调用点观察**（`/tmp/logs/eratw-sub-modding` 的真实 ERB，说的是这个游戏怎么用）。
> 两层冲突时以文档为准，冲突本身写进「备注」—— 四棵 C# 参考树里都没有实现，所以没有源码可对，只能这样摆事实。

- **类别**：命令
- **形态**：式中函数
- **归属**：基线外·来源未定（类 B；`test/data/扩展/test_cli筛查.md` §9 另归为「EM 基线但本移植缺」）
- **签名**：
  - `int DT_NOCASE dataTableName, ignoreCase`（文档签名，返回 `int`）
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/DT_MANAGE.md`（EM 版（IconEM））—— 签名/参数/返回/形态以它为准。
  `test/data/{commands,functions}/` 未收录（`emuera.em` 等四棵 C# 树无实现，无源码可引）。
- **登记**：kind=cmd+func hits=0 first_site=doc:Reference/DT_MANAGE.md in_scene=0 status=ok
- **测试**：**不在场景里调用** —— 文档记载（DT_MANAGE.md）；eratw 零调用。只在本表登记，结算时打 `[SKIP]`。

## 语义

### 文档记载（emuera.sk.doc）

- **出处**：`emuera.sk.doc` → `docs/Reference/DT_MANAGE.md`（EM 版（IconEM））
- **文档签名**：`int DT_NOCASE dataTableName, ignoreCase`
- **文档参数**：`string, int` → 返回 `int`
- **文档形态**：命令 + 式中函数（hint 原话：「命令、式中関数両方対応しています。」）

### 调用点观察（eratw 真实 ERB）

- 真实目录里**一次都没调用过** —— 这一篇的存在理由是「同一族里缺的那几个」：只看 eratw 的命中数会漏，实现时必须一起补。

## 用法

本移植**已实现**这个名字（核心名表 / 扩展注册表里有它），但**没写过运行期断言**；下面的写法取自 `emuera.sk.doc` 的签名与示例。要钉住行为得先写进 `test/扩展/ext_calls.tsv`、重跑 `gen_ext_scene.py`，再在场景里断言返回值。

### 文档示例（emuera.sk.doc）

文档页 `!!! example` 块原样搬过来：完整的初始化 + 使用 + 收尾，比最短调用更能说明这个 API 的用法。

```erb
@SYSTEM_TITLE 
    PRINTFORML DataTable「db」の存否：{DT_EXIST("db")}
    DT_CREATE "db"
    PRINTSL RESULT ? "成功した" # "すでに存在している"
    DT_CREATE "db"
    PRINTSL RESULT ? "成功した" # "すでに存在している"

    CALL GEN_DB_DATA
    
    PRINTFORML DataTable「db」のデータ数：{DT_ROW_LENGTH("db")}行ｘ{DT_COLUMN_LENGTH("db")}列
    PRINTFORML 「name」の頭文字が「n」の列の数：{DT_SELECT("db", "name LIKE 'n%'")}
    DT_NOCASE "db", 1
    PRINTFORML 「name」の頭文字が「n」の列の数：{DT_SELECT("db", "name LIKE 'n%'")}
    DT_CLEAR "db"
    PRINTFORML DataTable「db」のデータ数：{DT_ROW_LENGTH("db")}行ｘ{DT_COLUMN_LENGTH("db")}列

    RESETDATA ; すべてのDataTableが自動的に削除される

    DT_CREATE "db"
    PRINTSL RESULT ? "成功した" # "すでに存在している"
    PRINTFORML DataTable「db」の存否：{DT_EXIST("db")}
    DT_RELEASE "db"
    PRINTFORML DataTable「db」の存否：{DT_EXIST("db")}

    ONEINPUT

@GEN_DB_DATA
    DT_COLUMN_ADD "db", "name"
    DT_COLUMN_ADD "db", "height", "int16"
    DT_COLUMN_ADD "db", "age", "int16"

    DT_ROW_ADD "db", "name", "Name1", "age", 11, "height", 132
    DT_ROW_ADD "db", "name", "Name2", "age", 21, "height", 164
    DT_ROW_ADD "db", "name", "Name3", "age", 18, "height", 159
    DT_ROW_ADD "db", "name", "Name4", "age", 33, "height", 180
    DT_ROW_ADD "db", "name", "Name5", "age", 18, "height", 172
```

- 出处：`emuera.sk.doc` → `docs/Reference/DT_MANAGE.md` 的 example 块

## 源码实现

- 本移植（`src/eraengine`）：**已注册**（`rg -w DT_NOCASE src/eraengine` 有登记点）；本篇不抄指令地址，语义以「文档记载」为准。
- 运行期断言：**没有**（`in_scene=0`，场景 6 里没有它的调用行）——这一篇是**语义记录**，不是行为证据。

```text
状态：已实现（ok）—— 缺的是运行期证据
补证据顺序：写进 ext_calls.tsv → 重跑 gen_ext_scene.py → 场景里断言返回值 → 出错再回来改本篇
```

## 备注
- eratw 真实目录**零调用** —— 它是 `emuera.sk.doc` 里与 eratw 在用名字同页、同族的成员，登记进表是为了让「SQL 族要么整族补、要么整族不补」这条判断可执行。
- 文档图标 `IconEM`：**不是蛇版私有**，别按「作者自己加的」处理。
- 文档没写的部分（错误码、越界、重复调用）在本篇里明确标「文档没写」，不是漏抄 —— 实现前若要定这些，得自己立规矩并写进 `test/data/`。
