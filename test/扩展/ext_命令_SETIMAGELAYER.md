# SETIMAGELAYER

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口。语义分两层写：
> **文档记载**（`emuera.sk.doc` 的 Reference 页，权威）与**调用点观察**（`/tmp/logs/eratw-sub-modding` 的真实 ERB，说的是这个游戏怎么用）。
> 两层冲突时以文档为准，冲突本身写进「备注」—— 四棵 C# 参考树里都没有实现，所以没有源码可对，只能这样摆事实。

- **类别**：命令
- **形态**：命令
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `SETIMAGELAYER spriteName, depth(, x, y, width, height, opacity, colorMatrix, followScroll)`（文档签名，返回 `なし`）
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/SETIMAGELAYER.md`（蛇版私有（IconSK））—— 签名/参数/返回/形态以它为准。
  `test/data/{commands,functions}/` 未收录（`emuera.em` 等四棵 C# 树无实现，无源码可引）。
- **登记**：kind=cmd hits=0 first_site=doc:Reference/SETIMAGELAYER.md in_scene=0 status=xfail
- **测试**：**不在场景里调用** —— 文档记载（SETIMAGELAYER.md）；eratw 零调用。只在本表登记，结算时打 `[SKIP]`。

## 语义

### 文档记载（emuera.sk.doc）

- **出处**：`emuera.sk.doc` → `docs/Reference/SETIMAGELAYER.md`（蛇版私有（IconSK））
- **文档签名**：`SETIMAGELAYER spriteName, depth(, x, y, width, height, opacity, colorMatrix, followScroll)`
- **文档参数**：`str, int, int, int, int, int, int, var, int` → 返回 `なし`
- **文档形态**：仅命令（hint 原话：「命令構文のみ対応しています。」）

### 调用点观察（eratw 真实 ERB）

- 真实目录里**一次都没调用过** —— 这一篇的存在理由是「同一族里缺的那几个」：只看 eratw 的命中数会漏，实现时必须一起补。

## 用法

文档给的写法（照 `emuera.sk.doc` 的示例/签名，**本移植还不能跑**：这些名字装载期就报「未识别」，照抄只会得到诊断；实现后按同样形态写断言）：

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

- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w SETIMAGELAYER` 为空；装载期报「未识别的指令（语句形态）」。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中）。
- 文档（`emuera.sk.doc`）：有专页，**规格是齐的** —— 缺的不是语义而是实现。

```text
状态：未实现（xfail）
实现顺序：照文档定语义 → 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- eratw 真实目录**零调用** —— 它是 `emuera.sk.doc` 里与 eratw 在用名字同页、同族的成员，登记进表是为了让「SQL 族要么整族补、要么整族不补」这条判断可执行。
- 文档没写的部分（错误码、越界、重复调用）在本篇里明确标「文档没写」，不是漏抄 —— 实现前若要定这些，得自己立规矩并写进 `test/data/`。
