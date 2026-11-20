# MAP_FINDKEY

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口。语义只有一个事实源：
> **`emuera.sk.doc` 的 Reference 页**（权威）—— 签名/参数/返回/形态取自它；文档给了 `!!! example` 块的，示例原样落在 `sk_examples/`，用法里照抄。
> 四棵 C# 参考树里都没有实现，没有源码可对；文档与 eratw 写法真冲突的地方写在「备注」里。

- **类别**：命令
- **形态**：式中函数
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `string MAP_FINDKEY mapName, matchValue, mode`（文档签名，返回 `string`）
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/MAP_ENHANCED.md`（蛇版私有（IconSK））—— 签名/参数/返回/形态以它为准。
  `test/data/{commands,functions}/` 未收录（`emuera.em` 等四棵 C# 树无实现，无源码可引）。
- **登记**：kind=cmd+func hits=0 first_site=doc:Reference/MAP_ENHANCED.md in_scene=0 status=xfail
- **测试**：**不在场景里调用** —— 文档记载（MAP_ENHANCED.md）；eratw 零调用。只在本表登记，结算时打 `[SKIP]`。

## 语义

### 文档记载（emuera.sk.doc）

- **出处**：`emuera.sk.doc` → `docs/Reference/MAP_ENHANCED.md`（蛇版私有（IconSK））
- **文档签名**：`string MAP_FINDKEY mapName, matchValue, mode`
- **文档参数**：`string, string, string` → 返回 `string`
- **文档形态**：命令 + 式中函数（hint 原话：「命令、式中関数両方対応しています。」）

### 文档示例（sk_examples）

- `test/扩展/sk_examples/MAP_FINDKEY.erb`：**有**（44 行，`emuera.sk.doc` 该页 `!!! example` 块的原样落盘）—— 全文见下面「用法 → 文档示例」。

## 用法

文档给的写法（照 `emuera.sk.doc` 的示例/签名，**本移植还不能跑**：这些名字装载期就报「未识别」，照抄只会得到诊断；实现后按同样形态写断言）：

### 文档示例（emuera.sk.doc）

文档页 `!!! example` 块原样搬过来：完整的初始化 + 使用 + 收尾，比最短调用更能说明这个 API 的用法。

```erb
@SYSTEM_TITLE
    ; === MAP_MERGE ===
    MAP_CREATE "baseDB"
    MAP_SET "baseDB", "name", "无名"
    MAP_SET "baseDB", "level", "1"

    MAP_CREATE "overrideDB"
    MAP_SET "overrideDB", "name", "勇者"
    MAP_SET "overrideDB", "class", "戦士"

    MAP_MERGE "baseDB", "overrideDB"
    PRINTFORML マージ後: %MAP_TOSTRING("baseDB")%

    ; === MAP_FINDKEY ===
    MAP_CREATE "itemDB"
    MAP_SET "itemDB", "sword", "鉄剣"
    MAP_SET "itemDB", "potion_hp", "薬水"
    MAP_SET "itemDB", "potion_mp", "薬水"
    MAP_SET "itemDB", "shield", "木盾"

    LOCALS = MAP_FINDKEY("itemDB", "potion_", "KEY_PREFIX")
    PRINTFORML potion_プレフィックスのキー: %LOCALS% (計{RESULT}個)

    LOCALS = MAP_FINDKEY("itemDB", "薬水", "VAL_CONTAINS")
    PRINTFORML 値に「薬水」を含むキー: %LOCALS% (計{RESULT}個)

    ; === MAP_REMOVEIF ===
    MAP_CREATE "tempDB"
    MAP_SET "tempDB", "a", "1"
    MAP_SET "tempDB", "b", "2"
    MAP_SET "tempDB", "c", "1"
    MAP_SET "tempDB", "d", "3"

    LOCAL = MAP_REMOVEIF("tempDB", "1", "VAL_EQ")
    PRINTFORML 値が1のエントリを{LOCAL}個削除
    PRINTFORML 残り: %MAP_TOSTRING("tempDB")%

    ; === クリーンアップ ===
    MAP_RELEASE "baseDB"
    MAP_RELEASE "overrideDB"
    MAP_RELEASE "itemDB"
    MAP_RELEASE "tempDB"

    ONEINPUT
```

- 出处：`emuera.sk.doc` → `docs/Reference/MAP_ENHANCED.md` 的 example 块

## 源码实现

- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w MAP_FINDKEY` 为空；装载期报「未识别的指令 + 未定义的函数（两种形态都报过）」。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中）。
- 文档（`emuera.sk.doc`）：有专页，**规格是齐的** —— 缺的不是语义而是实现。

```text
状态：未实现（xfail）
实现顺序：照文档定语义 → 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- eratw 真实目录**零调用** —— 它是 `emuera.sk.doc` 里与 eratw 在用名字同页、同族的成员，登记进表是为了让「SQL 族要么整族补、要么整族不补」这条判断可执行。
- 文档没写的部分（错误码、越界、重复调用）在本篇里明确标「文档没写」，不是漏抄 —— 实现前若要定这些，得自己立规矩并写进 `test/data/`。
