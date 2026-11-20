# ROUND

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口与真实调用点。这些名字在四棵 C# 参考树里都没有实现，语义只能取自 `test/data/扩展/` 的登记、作者 changelog 与调用点；没有依据的地方明确标「推定」。

- **类别**：式中函数
- **形态**：式中函数
- **归属**：基线外·来源未定（类 B；`test/data/扩展/test_cli筛查.md` §9 另归为「EM 基线但本移植缺」）
- **签名**：
  - `ROUND(<值>)` → 数值
- **文档来源**：`test/data/commands/`、`functions/` 未收录本篇名字（`emuera.em` 参考树亦无对应实现）；依据 `test/data/扩展/空位.md`、`变化的命令与表达式.md`、`test_cli筛查.md` 与 `/tmp/logs/eratw-sub-modding` 的真实调用点。
- **登记**：kind=func hits=1 first_site=ERB/DLC/小游戏/锻税.ERB:3137 in_scene=1 status=xfail
- **测试**：`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里调用一次；装载期诊断由 `check_ext_commands.py` 按本行结算（`[XFAIL]` / `[XPASS]`）。

## 语义
- 四舍五入。调用点一律在外面再套 `TOINT`（`TOINT(ROUND(值))`），说明返回值不是整数型；
  也有一处直接 `值 = ROUND(…)`（`值` 是浮点）。
- 半值（x.5）与负数的舍入方向本地无依据。

## 用法

真实调用点（本移植装载期报未识别，**不能直接跑**）：

```erb
锻税_值_整数 = TOINT(ROUND(值))
值 = ROUND(锻税_贡品基额 * POWER(1.4, ARG - 1))
```

- 出处：ERB/DLC/小游戏/锻税.ERB:3137、:3322（非注释行）

## 源码实现

- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w ROUND` 为空；装载期报「未定义的函数」。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中），无注册处与实现可引。

```text
状态：未实现（xfail）
实现顺序：先定语义（补 test/data/扩展 或 language/ 篇）→ 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- `test_cli筛查.md` 把它和 `UNCHECKED_*`/`GETPLATFORM` 一起归为「EM 基线但本移植缺」；但四棵 C# 参考树里都 `rg -w` 不到这个名字 —— 两种口径不一致，实现时按 Emuera 文档补。
