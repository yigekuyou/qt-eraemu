# BITINDEXOFFIRST

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口。语义只有一个事实源：
> **`emuera.sk.doc` 的 Reference 页**（权威）—— 签名/参数/返回/形态取自它；文档给了 `!!! example` 块的，示例原样落在 `sk_examples/`，用法里照抄。
> 四棵 C# 参考树里都没有实现，没有源码可对；文档与 eratw 写法真冲突的地方写在「备注」里。

- **类别**：命令
- **形态**：式中函数
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `int BITINDEXOFFIRST arrayRef{, val}`（文档签名，返回 `int`）
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/BITARRAY.md`（蛇版私有（IconSK））—— 签名/参数/返回/形态以它为准。
  `test/data/{commands,functions}/` 未收录（`emuera.em` 等四棵 C# 树无实现，无源码可引）。
- **登记**：kind=cmd+func hits=0 first_site=doc:Reference/BITARRAY.md in_scene=0 status=xfail
- **测试**：**不在场景里调用** —— 文档记载（BITARRAY.md）；eratw 零调用。只在本表登记，结算时打 `[SKIP]`。

## 语义

### 文档记载（emuera.sk.doc）

- **出处**：`emuera.sk.doc` → `docs/Reference/BITARRAY.md`（蛇版私有（IconSK））
- **文档签名**：`int BITINDEXOFFIRST arrayRef{, val}`
- **文档参数**：`ref int[](, int)` → 返回 `int`
- **文档形态**：命令 + 式中函数（hint 原话：「命令、式中関数両方対応しています。」）

### 文档示例（sk_examples）

- `test/扩展/sk_examples/BITINDEXOFFIRST.erb`：**有**（28 行，`emuera.sk.doc` 该页 `!!! example` 块的原样落盘）—— 全文见下面「用法 → 文档示例」。

## 用法

文档给的写法（照 `emuera.sk.doc` 的示例/签名，**本移植还不能跑**：这些名字装载期就报「未识别」，照抄只会得到诊断；实现后按同样形态写断言）：

### 文档示例（emuera.sk.doc）

文档页 `!!! example` 块原样搬过来：完整的初始化 + 使用 + 收尾，比最短调用更能说明这个 API 的用法。

```erb
@SYSTEM_TITLE
    ; ビットマップ配列を作成（4要素 = 256ビット）
    #DIM DYNAMIC BIT_ARRAY, 4

    ; BITSET - ビットを設定
    BITSET BIT_ARRAY, 5, 1, 1
    PRINTFORML BITGET(BIT_ARRAY, 5) = {BITGET(BIT_ARRAY, 5)}

    ; BITGET - ビットを読み取り
    PRINTFORML BITGET(BIT_ARRAY, 4) = {BITGET(BIT_ARRAY, 4)}
    PRINTFORML BITGET(BIT_ARRAY, 6) = {BITGET(BIT_ARRAY, 6)}

    ; BITTOGGLE - ビットを反転
    BITTOGGLE BIT_ARRAY, 5
    PRINTFORML BITGET(BIT_ARRAY, 5) = {BITGET(BIT_ARRAY, 5)} (0になるはず)

    ; 一括設定
    BITSET BIT_ARRAY, 10, 1, 6
    PRINTFORML BITINDEXOFFIRST(BIT_ARRAY, 1) = {BITINDEXOFFIRST(BIT_ARRAY, 1)}

    ; ビットをクリア
    BITSET BIT_ARRAY, 5, 0, 1
    PRINTFORML BITINDEXOFFIRST(BIT_ARRAY, 1) = {BITINDEXOFFIRST(BIT_ARRAY, 1)}

    ; 範囲外アクセス
    PRINTFORML BITGET(BIT_ARRAY, 300) = {BITGET(BIT_ARRAY, 300)} (-1を返す)

    ONEINPUT
```

- 出处：`emuera.sk.doc` → `docs/Reference/BITARRAY.md` 的 example 块

## 源码实现

- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w BITINDEXOFFIRST` 为空；装载期报「未识别的指令 + 未定义的函数（两种形态都报过）」。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中）。
- 文档（`emuera.sk.doc`）：有专页，**规格是齐的** —— 缺的不是语义而是实现。

```text
状态：未实现（xfail）
实现顺序：照文档定语义 → 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- eratw 真实目录**零调用** —— 它是 `emuera.sk.doc` 里与 eratw 在用名字同页、同族的成员，登记进表是为了让「SQL 族要么整族补、要么整族不补」这条判断可执行。
- 文档没写的部分（错误码、越界、重复调用）在本篇里明确标「文档没写」，不是漏抄 —— 实现前若要定这些，得自己立规矩并写进 `test/data/`。
