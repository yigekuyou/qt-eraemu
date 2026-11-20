# SETIMAGELAYERL

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口与真实调用点。这些名字在四棵 C# 参考树里都没有实现，语义只能取自 `test/data/扩展/` 的登记、作者 changelog 与调用点；没有依据的地方明确标「推定」。

- **类别**：命令
- **形态**：命令
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `SETIMAGELAYERL <sprite 名>, <depth>, <xpos>, <ypos>[, <width>, <height>, <opacity>]`
- **文档来源**：`test/data/commands/`、`functions/` 未收录本篇名字（`emuera.em` 参考树亦无对应实现）；依据 `test/data/扩展/空位.md`、`变化的命令与表达式.md`、`test_cli筛查.md` 与 `/tmp/logs/eratw-sub-modding` 的真实调用点。
- **登记**：kind=cmd hits=4 first_site=ERB/魔改内容/PRINT系/Flan_UI.ERB:167 in_scene=1 status=xfail
- **测试**：`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里调用一次；装载期诊断由 `check_ext_commands.py` 按本行结算（`[XFAIL]` / `[XPASS]`）。

## 语义
- `SETIMAGELAYER` 的后缀指令（v7.3.1+）：**始终锚定当前显示行**（`GetLineNo`，
  v7.3.1 从 `LineCount` 改过来以修 Y 轴偏移），自动跟随滚动；`xpos`/`ypos` 是
  相对行位置的偏移（`Flan_UI.ERB:164` 的行内注释）。
- 其余参数与 `SETIMAGELAYER` 同：depth 参与统一 depth 排序，opacity 0..255，
  width/height 为 0 时用 sprite 原尺寸（推定，来自调用点`0,0`的用法）。
- sprite 必须先 `SPRITECREATE`；深度可用负值（`Flan_UI.ERB:343` 用 `-11`）。

## 用法

真实调用点摘录（本移植还不能执行这些名字，**不能直接跑**；实现后按同样的形态写断言）：

### 最小调用

调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。

```erb
SETIMAGELAYERL @"flan_frame_{L_FRAME_GID}", 1, (0 - L_FRAME_PAD_X - L_SHAPE_SHIFT), (0 - L_FRAME_PAD_Y), L_FRAME_W, L_FRAME_H, 255
```

- 出处：ERB/魔改内容/PRINT系/Flan_UI.ERB:167；行锚定用法见同文件 :325/:343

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

- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w SETIMAGELAYERL` 为空；装载期报「未识别的指令」。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中），无注册处与实现可引。

```text
状态：未实现（xfail）
实现顺序：先定语义（补 test/data/扩展 或 language/ 篇）→ 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- 负 depth、width/height 为 0 的精确含义以 `图层渲染应用TODO手册.md` 与 changelog 为准；本移植连 `SETIMAGELAYER` 都没有（`rg -w` 在 `src/eraengine` 为空）。
