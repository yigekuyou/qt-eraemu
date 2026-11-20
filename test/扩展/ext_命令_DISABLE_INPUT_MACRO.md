# DISABLE_INPUT_MACRO

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口与真实调用点。这些名字在四棵 C# 参考树里都没有实现，语义只能取自 `test/data/扩展/` 的登记、作者 changelog 与调用点；没有依据的地方明确标「推定」。

- **类别**：命令
- **形态**：命令
- **归属**：基线外·来源未定（类 B：四棵 C# 参考树都没有，作者未声称新增）
- **签名**：
  - `DISABLE_INPUT_MACRO`（裸写，无实参）
- **文档来源**：`test/data/commands/`、`functions/` 未收录本篇名字（`emuera.em` 参考树亦无对应实现）；依据 `test/data/扩展/空位.md`、`变化的命令与表达式.md`、`test_cli筛查.md` 与 `/tmp/logs/eratw-sub-modding` 的真实调用点。
- **登记**：kind=bare hits=1 first_site=ERB/DLC/实用设置补丁/实用设置.ERB:823 in_scene=0 status=xfail
- **测试**：**不在场景里调用** —— 裸写无实参 -> 装载期「无法解析的行」，写进场景会中断脚本。只在本表登记，结算时打 `[SKIP]`。

## 语义
- 关闭输入框的宏展开（`ENABLE_INPUT_MACRO` 的反操作）；无参数。
- 用途推定：设置里让玩家输入原始文本（如密钥/正则），不希望被当成宏。
- 本地无文档、无 C# 源码。

## 用法

真实调用点摘录（本移植还不能执行这些名字，**不能直接跑**；实现后按同样的形态写断言）：

### 最小调用

调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。

```erb
DISABLE_INPUT_MACRO
```

- 出处：ERB/DLC/实用设置补丁/实用设置.ERB:823

### 把一次输入关进「不展开宏」的窗口

与 `ENABLE_INPUT_MACRO` 成对；窗口内只有 `INPUTS`，所以作用范围只有这一次输入。

```erb
PRINTL 请输入预设宏：
DISABLE_INPUT_MACRO
INPUTS
ENABLE_INPUT_MACRO
SIF RESULTS != ""
	MACRO_PRESET:预设序号 '= RESULTS
```

- 出处：ERB/DLC/实用设置补丁/实用设置.ERB:821-827

## 源码实现

- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w DISABLE_INPUT_MACRO` 为空；装载期报「无法解析的行」。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中），无注册处与实现可引。

```text
状态：未实现（xfail）
实现顺序：先定语义（补 test/data/扩展 或 language/ 篇）→ 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- `in_scene=0`（裸写会中断脚本）；与 `ENABLE_INPUT_MACRO` 同篇互补。
