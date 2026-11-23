# SETIMAGELAYERL

> 来源范围：本文说的是**本移植**（`src/eraengine`）的状态。语义只有一个事实源：
> **`emuera.sk.doc` 的 Reference 页**（权威）—— 签名/参数/返回/形态取自它；文档给了 `!!! example` 块的，示例原样落在 `sk_examples/`，用法里照抄。
> 四棵 C# 参考树里都没有实现，没有源码可对；文档与 eratw 写法真冲突的地方写在「备注」里。

- **类别**：命令
- **形态**：命令
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `SETIMAGELAYERL <sprite 名>, <depth>, <xpos>, <ypos>[, <width>, <height>, <opacity>]`
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/SETIMAGELAYERL.md`（蛇版私有（IconSK））—— 签名/参数/返回/形态以它为准。
  `test/data/{commands,functions}/` 未收录（`emuera.em` 等四棵 C# 树无实现，无源码可引）。
- **登记**：kind=cmd hits=4 first_site=ERB/魔改内容/PRINT系/Flan_UI.ERB:167 in_scene=1 status=ok
- **测试**：`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里调用一次（该文件由 `gen_ext_scene.py` 从 `ext_calls.tsv` 生成）；装载期诊断由 `check_ext_commands.py` 按本行结算（`[XFAIL]` / `[XPASS]`）。

## 语义

### 文档记载（emuera.sk.doc）

- **出处**：`emuera.sk.doc` → `docs/Reference/SETIMAGELAYERL.md`（蛇版私有（IconSK））
- **文档签名**：`SETIMAGELAYERL spriteName, depth(, xpos, ypos, width, height, opacity, colorMatrix)`
- **文档参数**：`str, int, int, int, int, int, int, var` → 返回 `なし`
- **文档形态**：仅命令

- `SETIMAGELAYER` 的**行相对**版：自动 `followScroll=1`，永远锚在当前显示行，不能指定别的行。
  〔SETIMAGELAYERL.md〕
- 参数：`spriteName`, `depth`（必填；正值在文字**后面**，负值在文字前面）, `xpos`, `ypos`
  （相对行位置的偏移，与 HTML `<img>` 的 `xpos`/`ypos` 同义，含 `ShapePositionShift`）,
  `width`（0=用原宽）, `height`（0=用原高）, `opacity`（**0–255**，默认 `255`）,
  `colorMatrix`（5×5 数组的引用）。〔SETIMAGELAYERL.md §パラメータ〕
- `xpos=0, ypos=0` 时与同行 `<img>` **完全重合** —— 这就是它的卖点，不用再自己算 `GETLINEY`。
  〔SETIMAGELAYERL.md §ヒント〕
- **只支持命令语法**（式中函数调不到）；第 3–8 参数可以用空参 `,,` 吃默认值；WINAPI 模式不可用。
  〔SETIMAGELAYERL.md §注意〕

### 文档示例（sk_examples）

- `test/扩展/sk_examples/SETIMAGELAYERL.erb`：**有**（18 行，`emuera.sk.doc` 该页 `!!! example` 块的原样落盘）—— 全文见下面「用法 → 文档示例」。

## 用法

本移植**已实现**这个名字（核心名表 / 扩展注册表里有它），但**没写过运行期断言**；下面的写法取自 `emuera.sk.doc` 的签名与示例。要钉住行为得先写进 `test/扩展/ext_calls.tsv`、重跑 `gen_ext_scene.py`，再在场景里断言返回值。

### 最小调用（场景里的那一行）

`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里就是这一行，形态取自文档签名。

```erb
SETIMAGELAYERL "fixture_sprite", 0, 0
```

- 出处：`test/扩展/ext_calls.tsv`（SETIMAGELAYERL）

### 最小调用

调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。

```erb
SETIMAGELAYERL @"flan_frame_{L_FRAME_GID}", 1, (0 - L_FRAME_PAD_X - L_SHAPE_SHIFT), (0 - L_FRAME_PAD_Y), L_FRAME_W, L_FRAME_H, 255
```

- 出处：ERB/魔改内容/PRINT系/Flan_UI.ERB:167；行锚定用法见同文件 :325/:343

### 文档示例（emuera.sk.doc）

文档页 `!!! example` 块原样搬过来：完整的初始化 + 使用 + 收尾，比最短调用更能说明这个 API 的用法。

```erb
@SYSTEM_TITLE
    ; 基本レンダリング：現在の行にスプライトを表示（xpos=0, ypos=0、HTML imgと同じ位置）
    SETIMAGELAYERL "pet_1", 1

    ; Xオフセットを指定
    SETIMAGELAYERL "pet_2", 2, 100

    ; X/Yオフセットとサイズを指定
    SETIMAGELAYERL "pet_3", 3, 0, 0, 150, 150, 200

    ; カラーマトリクス付き
    #DIM CM_GRAY, 5, 5
    CM_GRAY:0:0 =  77, 150,  29,   0,   0
    CM_GRAY:1:0 =  77, 150,  29,   0,   0
    CM_GRAY:2:0 =  77, 150,  29,   0,   0
    CM_GRAY:3:0 =   0,   0,   0, 256,   0
    CM_GRAY:4:0 =   0,   0,   0,   0, 256
    SETIMAGELAYERL "pet_4", 4, , , 150, 150, 255, CM_GRAY:0:0
```

- 出处：`emuera.sk.doc` → `docs/Reference/SETIMAGELAYERL.md` 的 example 块

### 图形帧贴到当前行（7 参数）

xpos/ypos 是**相对当前行**的偏移；xpos 额外扣掉 `ShapePositionShift` 才能和 HTML `div` 的可见内容对齐（调用点自己的注释）。

```erb
; SETIMAGELAYERL 始终锚定当前行（LINECOUNT），xpos/ypos 为相对行位置的偏移
SPRITECREATE @"flan_frame_{L_FRAME_GID}", L_FRAME_GID
SETIMAGELAYERL @"flan_frame_{L_FRAME_GID}", 1, (0 - L_FRAME_PAD_X - L_SHAPE_SHIFT), (0 - L_FRAME_PAD_Y), L_FRAME_W, L_FRAME_H, 255
```

- 出处：ERB/魔改内容/PRINT系/Flan_UI.ERB:163-167

### 6 参数（省略 opacity）+ 负 depth

宽高传 0 表示用 sprite 原尺寸（推定，来自调用点）；负 depth 把图层压到基准层下面。

```erb
SETIMAGELAYERL L_SPRITE_NAME, -11, 0, L_LINE_NO, 0, 0
SETIMAGELAYERL L_SPRITE_NAME, -12, 200, L_LINE_NO, 0, 0
```

- 出处：ERB/魔改内容/PRINT系/Flan_UI.ERB:343-354

## 源码实现

- 本移植（`src/eraengine`）：**已注册**（`rg -w SETIMAGELAYERL src/eraengine` 有登记点）；本篇不抄指令地址，语义以「文档记载」为准。
- 运行期断言：**没有**（`in_scene=0`，场景 6 里没有它的调用行）——这一篇是**语义记录**，不是行为证据。

```text
状态：已实现（ok）—— 缺的是运行期证据
补证据顺序：写进 ext_calls.tsv → 重跑 gen_ext_scene.py → 场景里断言返回值 → 出错再回来改本篇
```

## 备注
- 负 depth、width/height 为 0 的精确含义以 `图层渲染应用TODO手册.md` 与 changelog 为准；本移植连 `SETIMAGELAYER` 都没有（`rg -w` 在 `src/eraengine` 为空）。
- 文档没写的部分（错误码、越界、重复调用）在本篇里明确标「文档没写」，不是漏抄 —— 实现前若要定这些，得自己立规矩并写进 `test/data/`。
