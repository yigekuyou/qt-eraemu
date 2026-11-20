# BGMCONTROL

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口与真实调用点。这些名字在四棵 C# 参考树里都没有实现，语义只能取自 `test/data/扩展/` 的登记、作者 changelog 与调用点；没有依据的地方明确标「推定」。

- **类别**：命令
- **形态**：命令
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `BGMCONTROL <控制类型>`（0 暂停 / 1 继续 / 2 停止）
  - `BGMCONTROL 3, <变速倍率>[, <变速类型>]`（1 只支持 3 = 变速）
- **文档来源**：`test/data/commands/`、`functions/` 未收录本篇名字（`emuera.em` 参考树亦无对应实现）；依据 `test/data/扩展/空位.md`、`变化的命令与表达式.md`、`test_cli筛查.md` 与 `/tmp/logs/eratw-sub-modding` 的真实调用点。
- **登记**：kind=cmd hits=1 first_site=ERB/SHOP関連/TEST.ERB:200 in_scene=1 status=xfail
- **测试**：`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里调用一次；装载期诊断由 `check_ext_commands.py` 按本行结算（`[XFAIL]` / `[XPASS]`）。

## 语义
- 控制 BGM 通道（BGM 只有一个通道，无需通道号）。据 changelog：
  ① 参数为控制类型：0 暂停、1 继续、2 停止；
  ② 第一参数为变速操控编号（仅支持 3），第二参数倍率，第三参数变速类型；
  第三参数**存在**时音调随速度改变，不存在时音调不变。
- 返回：通道不存在 -1、控制类型不存在 -2、成功 1（changelog 原文；BGM 无通道号，
  前两条对 BGM 是否适用无依据）。
- 命令 / 行内函数两种写法均有效。

## 用法

真实调用点摘录（本移植还不能执行这些名字，**不能直接跑**；实现后按同样的形态写断言）：

### 最小调用

调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。

```erb
BGMCONTROL 3, 200, 0
; 3 = 变速，200 = 200%，第三参数给出 => 按 changelog 字面「音调随速度改变」
```

- 出处：ERB/SHOP関連/TEST.ERB:200

### 变速 200%，再用 GETSOUNDORBGMINFO 验证

第 4 行读到的 `speedpct` 应与设置值对应（200）；第三参数给出，按 changelog 字面「音调随速度改变」。

```erb
L_速率百分比 = GETSOUNDORBGMINFO(-1,5)
PRINTFORML AUDIO5:SPEED:APPLY speedpct={L_速率百分比}
WAIT
BGMCONTROL 3, 200, 0
L_速率百分比 = GETSOUNDORBGMINFO(-1,5)
PRINTFORML AUDIO5:SPEED:AFTER speedpct={L_速率百分比}
```

- 出处：ERB/SHOP関連/TEST.ERB:199-203

## 源码实现

- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w BGMCONTROL` 为空；装载期报「未识别的指令」。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中），无注册处与实现可引。

```text
状态：未实现（xfail）
实现顺序：先定语义（补 test/data/扩展 或 language/ 篇）→ 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- `200` 是百分比还是千分比，changelog 未写；`GETSOUNDORBGMINFO(-1,5)` 前后对照暗示它是百分比。
