# VARSETEX

> 来源范围：本文说的是**本移植**（`src/eraengine`）的状态。语义只有一个事实源：
> **`emuera.sk.doc` 的 Reference 页**（权威）—— 签名/参数/返回/形态取自它；文档给了 `!!! example` 块的，示例原样落在 `sk_examples/`，用法里照抄。
> 四棵 C# 参考树里都没有实现，没有源码可对；文档与 eratw 写法真冲突的地方写在「备注」里。

- **类别**：命令
- **形态**：式中函数
- **归属**：基线外·来源未定（类 B；`test/data/扩展/test_cli筛查.md` §9 另归为「EM 基线但本移植缺」）
- **签名**：
  - （文档无签名记录）
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/VARSETEX.md`（EM 版（IconEM））—— 签名/参数/返回/形态以它为准。
  `test/data/{commands,functions}/` 未收录（`emuera.em` 等四棵 C# 树无实现，无源码可引）。
- **登记**：kind=cmd+func hits=0 first_site=doc:Reference/VARSETEX.md in_scene=0 status=ok
- **测试**：**不在场景里调用** —— 文档记载（VARSETEX.md）；eratw 零调用。只在本表登记，结算时打 `[SKIP]`。

## 语义

### 文档记载（emuera.sk.doc）

- **出处**：`emuera.sk.doc` → `docs/Reference/VARSETEX.md`（EM 版（IconEM））
- **文档参数**：`string, any(, int, int, int)` → 返回 `1`
- **文档形态**：命令 + 式中函数（hint 原话：「命令、式中関数両方対応しています。」）

### 文档示例（sk_examples）

- `test/扩展/sk_examples/VARSETEX.erb`：**有**（42 行，`emuera.sk.doc` 该页 `!!! example` 块的原样落盘）—— 全文见下面「用法 → 文档示例」。

## 用法

本移植**已实现**这个名字（核心名表 / 扩展注册表里有它），但**没写过运行期断言**；下面的写法取自 `emuera.sk.doc` 的签名与示例。要钉住行为得先写进 `test/扩展/ext_calls.tsv`、重跑 `gen_ext_scene.py`，再在场景里断言返回值。

### 文档示例（emuera.sk.doc）

文档页 `!!! example` 块原样搬过来：完整的初始化 + 使用 + 收尾，比最短调用更能说明这个 API 的用法。

```erb
@SYSTEM_TITLE
    #DIMS ローカル文字列 = "Cat1", "Cat2", "Cat3"
    #DIM i
    #DIM j

    ; 第二引数の省略：v8に実装予定
    ; VARSETEX "ローカル文字列"
    VARSETEX "ローカル文字列", "dog"
    FOR i, 0, 3
        PRINTS ローカル文字列:i+" "
    NEXT
    PRINTL
    ; 一元配列に対して，第三引数はいくつでもいい
    VARSETEX "整数配列", -1, 0, 3, 5
    FOR i, 0, 6
        PRINTFORM {整数配列:i} 
    NEXT
    PRINTL
    ; 開始位置は1行の位置2だから、第四引数が1ですが2から始まる
    ; 第三引は0だから配列1だけ有効
    VARSETEX "整数配列2D:1:2", -1, 0, 1
    FOR j, 0, 3
        PRINTFORM 配列{j} -> 
        FOR i, 0, 4
            PRINTFORM {整数配列2D:j:i, 2, RIGHT} 
        NEXT
        PRINTL
    NEXT
    PRINTL
    VARSET 整数配列2D

    ; 第三引は省略した場合
    VARSETEX "整数配列2D:1:2", -1
    FOR j, 0, 3
        PRINTFORM 配列{j} -> 
        FOR i, 0, 4
            PRINTFORM {整数配列2D:j:i, 2, RIGHT} 
        NEXT
        PRINTL
    NEXT

    ONEINPUT
```

- 出处：`emuera.sk.doc` → `docs/Reference/VARSETEX.md` 的 example 块

## 源码实现

- 本移植（`src/eraengine`）：**已注册**（`rg -w VARSETEX src/eraengine` 有登记点）；本篇不抄指令地址，语义以「文档记载」为准。
- 运行期断言：**没有**（`in_scene=0`，场景 6 里没有它的调用行）——这一篇是**语义记录**，不是行为证据。

```text
状态：已实现（ok）—— 缺的是运行期证据
补证据顺序：写进 ext_calls.tsv → 重跑 gen_ext_scene.py → 场景里断言返回值 → 出错再回来改本篇
```

## 备注
- eratw 真实目录**零调用** —— 它是 `emuera.sk.doc` 里与 eratw 在用名字同页、同族的成员，登记进表是为了让「SQL 族要么整族补、要么整族不补」这条判断可执行。
- 文档图标 `IconEM`：**不是蛇版私有**，别按「作者自己加的」处理。
- 文档没写的部分（错误码、越界、重复调用）在本篇里明确标「文档没写」，不是漏抄 —— 实现前若要定这些，得自己立规矩并写进 `test/data/`。
