# SETIMAGELAYER

> 来源范围：本文说的是**本移植**（`src/eraengine`）的状态。语义只有一个事实源：
> **`emuera.sk.doc` 的 Reference 页**（权威）—— 签名/参数/返回/形态取自它；文档给了 `!!! example` 块的，示例原样落在 `sk_examples/`，用法里照抄。
> 四棵 C# 参考树里都没有实现，没有源码可对；文档与 eratw 写法真冲突的地方写在「备注」里。

- **类别**：命令
- **形态**：命令
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `SETIMAGELAYER spriteName, depth(, x, y, width, height, opacity, colorMatrix, followScroll)`（文档签名，返回 `なし`）
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/SETIMAGELAYER.md`（蛇版私有（IconSK））—— 签名/参数/返回/形态以它为准。
  `test/data/{commands,functions}/` 未收录（`emuera.em` 等四棵 C# 树无实现，无源码可引）。
- **登记**：kind=cmd hits=0 first_site=doc:Reference/SETIMAGELAYER.md in_scene=0 status=ok
- **测试**：**不在场景里调用** —— 文档记载（SETIMAGELAYER.md）；eratw 零调用。只在本表登记，结算时打 `[SKIP]`。

## 语义

### 文档记载（emuera.sk.doc）

- **出处**：`emuera.sk.doc` → `docs/Reference/SETIMAGELAYER.md`（蛇版私有（IconSK））
- **文档签名**：`SETIMAGELAYER spriteName, depth(, x, y, width, height, opacity, colorMatrix, followScroll)`
- **文档参数**：`str, int, int, int, int, int, int, var, int` → 返回 `なし`
- **文档形态**：仅命令（hint 原话：「命令構文のみ対応しています。」）

### 文档示例（sk_examples）

- `test/扩展/sk_examples/SETIMAGELAYER.erb`：**有**（29 行，`emuera.sk.doc` 该页 `!!! example` 块的原样落盘）—— 全文见下面「用法 → 文档示例」。

## 用法

本移植**已实现**这个名字（核心名表 / 扩展注册表里有它），但**没写过运行期断言**；下面的写法取自 `emuera.sk.doc` 的签名与示例。要钉住行为得先写进 `test/扩展/ext_calls.tsv`、重跑 `gen_ext_scene.py`，再在场景里断言返回值。

### 文档示例（emuera.sk.doc）

文档页 `!!! example` 块原样搬过来：完整的初始化 + 使用 + 收尾，比最短调用更能说明这个 API 的用法。

```erb
@SYSTEM_TITLE
    ; 基本レンダリング：depth=1にスプライトを表示
    SETIMAGELAYER "pet_1", 1

    ; 位置と深度を指定
    SETIMAGELAYER "pet_2", 2, 100, 50

    ; 拡大・縮小 + 透明度
    SETIMAGELAYER "pet_3", 3, 200, 100, 150, 150, 200

    ; カラーマトリクス + スクロール追従
    #DIM CM_GRAY, 5, 5
    CM_GRAY:0:0 =  77, 150,  29,   0,   0
    CM_GRAY:1:0 =  77, 150,  29,   0,   0
    CM_GRAY:2:0 =  77, 150,  29,   0,   0
    CM_GRAY:3:0 =   0,   0,   0, 256,   0
    CM_GRAY:4:0 =   0,   0,   0,   0, 256
    SETIMAGELAYER "pet_4", 4, 300, 50, 150, 150, 255, CM_GRAY:0:0, 1

    ; レイヤーの存在確認
    IF EXISTSIMAGELAYER(1)
        PRINTL depth=1のレイヤーが存在します
    ENDIF

    ; 指定レイヤーをクリア
    CLEARIMAGELAYER 1

    ; 全レイヤーをクリア
    CLEARIMAGELAYER_ALL
```

- 出处：`emuera.sk.doc` → `docs/Reference/SETIMAGELAYER.md` 的 example 块

## 源码实现

- 本移植（`src/eraengine`）：**已注册**（`rg -w SETIMAGELAYER src/eraengine` 有登记点）；本篇不抄指令地址，语义以「文档记载」为准。
- 运行期断言：**没有**（`in_scene=0`，场景 6 里没有它的调用行）——这一篇是**语义记录**，不是行为证据。

```text
状态：已实现（ok）—— 缺的是运行期证据
补证据顺序：写进 ext_calls.tsv → 重跑 gen_ext_scene.py → 场景里断言返回值 → 出错再回来改本篇
```

## 备注
- eratw 真实目录**零调用** —— 它是 `emuera.sk.doc` 里与 eratw 在用名字同页、同族的成员，登记进表是为了让「SQL 族要么整族补、要么整族不补」这条判断可执行。
- 文档没写的部分（错误码、越界、重复调用）在本篇里明确标「文档没写」，不是漏抄 —— 实现前若要定这些，得自己立规矩并写进 `test/data/`。
