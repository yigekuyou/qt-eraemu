# GETSOUNDORBGMINFO

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口与真实调用点。这些名字在四棵 C# 参考树里都没有实现，语义只能取自 `test/data/扩展/` 的登记、作者 changelog 与调用点；没有依据的地方明确标「推定」。

- **类别**：式中函数
- **形态**：式中函数
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `GETSOUNDORBGMINFO(<通道>, <信息类>)` → 整数
  - `GETSOUNDORBGMINFO(<通道>)` → 整数，同时写 `RESULT:0..4`
- **文档来源**：`test/data/commands/`、`functions/` 未收录本篇名字（`emuera.em` 参考树亦无对应实现）；依据 `test/data/扩展/空位.md`、`变化的命令与表达式.md`、`test_cli筛查.md` 与 `/tmp/logs/eratw-sub-modding` 的真实调用点。
- **登记**：kind=cmd+func hits=31 first_site=ERB/DLC/音乐补丁/音乐播放.ERB:469 in_scene=1 status=xfail
- **测试**：`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里调用一次；装载期诊断由 `check_ext_commands.py` 按本行结算（`[XFAIL]` / `[XPASS]`）。

## 语义
- 函数形态返回所请求的那一项；第二参数省略时返回什么、`RESULT` 是否仍写全，
  本地无依据（`TEST.ERB` 只用了两参数形态）。
- 信息类含义与语句形态相同：1 总长度、2 进度、3 是否在放、4 音量、5 速度。

## 用法

真实调用点（本移植装载期报未识别，**不能直接跑**）：

```erb
L_速率百分比 = GETSOUNDORBGMINFO(-1,5)
```

- 出处：ERB/SHOP関連/TEST.ERB:196（`BGMCONTROL` 前后各读一次速度，用于验证变速生效）（非注释行）

## 源码实现

- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w GETSOUNDORBGMINFO` 为空；装载期报「未定义的函数」。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中），无注册处与实现可引。

```text
状态：未实现（xfail）
实现顺序：先定语义（补 test/data/扩展 或 language/ 篇）→ 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- 函数形态与语句形态都在同一行文件名下登记（tsv 的 `kind=cmd+func` 就是两侧都报过）。
