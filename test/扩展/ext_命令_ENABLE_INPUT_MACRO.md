# ENABLE_INPUT_MACRO

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口。语义分两层写：
> **文档记载**（`emuera.sk.doc` 的 Reference 页，权威）与**调用点观察**（`/tmp/logs/eratw-sub-modding` 的真实 ERB，说的是这个游戏怎么用）。
> 两层冲突时以文档为准，冲突本身写进「备注」—— 四棵 C# 参考树里都没有实现，所以没有源码可对，只能这样摆事实。

- **类别**：命令
- **形态**：命令
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `ENABLE_INPUT_MACRO`（裸写，无实参）
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/ENABLE_INPUT_MACRO.md`（蛇版私有（IconSK））—— 签名/参数/返回/形态以它为准。
  `test/data/{commands,functions}/` 未收录（`emuera.em` 等四棵 C# 树无实现，无源码可引）。
- **登记**：kind=bare hits=1 first_site=ERB/DLC/实用设置补丁/实用设置.ERB:825 in_scene=0 status=xfail
- **测试**：**不在场景里调用** —— 裸写无实参 -> 装载期「无法解析的行」，写进场景会中断脚本。只在本表登记，结算时打 `[SKIP]`。

## 语义

### 文档记载（emuera.sk.doc）

- **出处**：`emuera.sk.doc` → `docs/Reference/ENABLE_INPUT_MACRO.md`（蛇版私有（IconSK））
- **文档签名**：`int ENABLE_INPUT_MACRO`
- **文档参数**：`なし` → 返回 `integer`

- 签名 `int ENABLE_INPUT_MACRO`（无参，**返回恒 0**）：恢复输入宏解析 —— 也就是默认行为。
  〔ENABLE_INPUT_MACRO.md〕
- 恢复的是 `PressEnterKey` 原本那套：`(...)` 重复宏、`\n` 分段、`\e` MesSkip。〔ENABLE_INPUT_MACRO.md〕
- `CanRestructure=false`，不参与常量折叠。〔ENABLE_INPUT_MACRO.md §注意〕

### 调用点观察（eratw 真实 ERB）

- **恢复输入宏解析**（文档）：也就是默认状态。恢复的是 `PressEnterKey` 原本那套 ——
  `(...)` 重复宏、`\n` 分段、`\e` MesSkip；无参，返回恒 `0`，`CanRestructure=false`。
- 真实目录里与 `DISABLE_INPUT_MACRO` 成对包住一段输入（`:823` 关、`:825` 开）。

## 用法

文档给的写法（照 `emuera.sk.doc` 的示例/签名，**本移植还不能跑**：这些名字装载期就报「未识别」，照抄只会得到诊断；实现后按同样形态写断言）：

### 最小调用

调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。

```erb
DISABLE_INPUT_MACRO
; …一次不希望展开宏的输入…
ENABLE_INPUT_MACRO
```

- 出处：ERB/DLC/实用设置补丁/实用设置.ERB:823,825

### 关宏 → 读原始输入 → 开宏

`DISABLE_INPUT_MACRO` 与 `ENABLE_INPUT_MACRO` 把一次 `INPUTS` 夹在中间，这样读进来的是原文（预设宏串），保存后才恢复宏展开。

```erb
DISABLE_INPUT_MACRO
INPUTS
ENABLE_INPUT_MACRO
SIF RESULTS != ""
	MACRO_PRESET:预设序号 '= RESULTS
```

- 出处：ERB/DLC/实用设置补丁/实用设置.ERB:822-827

## 源码实现

- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w ENABLE_INPUT_MACRO` 为空；装载期报「无法解析的行」。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中）。
- 文档（`emuera.sk.doc`）：有专页，**规格是齐的** —— 缺的不是语义而是实现。

```text
状态：未实现（xfail）
实现顺序：照文档定语义 → 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- 裸写无实参 → 装载期「无法解析的行」，所以 `in_scene=0`：写进场景会停在那一行。
- 和 `TEXT_BGC_OFF` 一样，实现时要同时处理指令表与无参语句形态。
- 文档没写的部分（错误码、越界、重复调用）在本篇里明确标「文档没写」，不是漏抄 —— 实现前若要定这些，得自己立规矩并写进 `test/data/`。
