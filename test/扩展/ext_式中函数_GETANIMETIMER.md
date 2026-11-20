# GETANIMETIMER

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口与真实调用点。这些名字在四棵 C# 参考树里都没有实现，语义只能取自 `test/data/扩展/` 的登记、作者 changelog 与调用点；没有依据的地方明确标「推定」。

- **类别**：式中函数
- **形态**：式中函数
- **归属**：基线外·来源未定（类 B：四棵 C# 参考树都没有，作者未声称新增）
- **签名**：
  - `GETANIMETIMER()` → 整数
- **文档来源**：`test/data/commands/`、`functions/` 未收录本篇名字（`emuera.em` 参考树亦无对应实现）；依据 `test/data/扩展/空位.md`、`变化的命令与表达式.md`、`test_cli筛查.md` 与 `/tmp/logs/eratw-sub-modding` 的真实调用点。
- **登记**：kind=func hits=3 first_site=ERB/キャラデータ/Chara_data_25_藍.ERB:268 in_scene=1 status=xfail
- **测试**：`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里调用一次；装载期诊断由 `check_ext_commands.py` 按本行结算（`[XFAIL]` / `[XPASS]`）。

## 语义
- 读取当前的**动画重绘间隔**（毫秒），与 `SETANIMETIMER` 成对：调用点先存旧值，
  改成 `30` 让动画在 `WAIT` 期间继续跑，结束后再 `SETANIMETIMER L_TIMER` 还原。
- 返回单位推定毫秒（`SETANIMETIMER 30` 是 30ms）。
- 本地无文档、无 C# 源码；`SETANIMETIMER` 侧有完整文档
  （[`../../data/functions/SETANIMETIMER.md`](../../data/functions/SETANIMETIMER.md)）。

## 用法

真实调用点摘录（本移植还不能执行这些名字，**不能直接跑**；实现后按同样的形态写断言）：

### 最小调用

调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。

```erb
L_TIMER = GETANIMETIMER()
REDRAW 0
SETANIMETIMER 30
; …动图…
SETANIMETIMER L_TIMER
```

- 出处：ERB/魔改内容/PRINT系/Toolkits.ERB:316-326、ERB/キャラデータ/Chara_data_25_藍.ERB:268

### 存旧值 → 临时改帧间隔 → 还原

动图播放期间把重绘间隔压到 30ms，播放完 `SETANIMETIMER` 回旧值；`GETANIMETIMER()` 读的就是这个间隔。

```erb
LOCAL = CURRENTREDRAW()
L_TIMER = GETANIMETIMER()
REDRAW 0
SETANIMETIMER 30
CALL PRINT_IMAGE,ARGS,1000*默认角色画像横幅/180
WAIT
CLEARLINE 10*默认角色画像横幅/180
REDRAW LOCAL
SETANIMETIMER L_TIMER
```

- 出处：ERB/魔改内容/PRINT系/Toolkits.ERB:315-326

## 源码实现

- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w GETANIMETIMER` 为空；装载期报「未定义的函数」。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中），无注册处与实现可引。

```text
状态：未实现（xfail）
实现顺序：先定语义（补 test/data/扩展 或 language/ 篇）→ 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- 未设置过时返回什么（0 / 配置默认帧间隔）无依据；返回 0 时 `SETANIMETIMER 0` 是否等于关闭也无依据。
