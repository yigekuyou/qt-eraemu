# ENABLE_INPUT_MACRO

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口与真实调用点。这些名字在四棵 C# 参考树里都没有实现，语义只能取自 `test/data/扩展/` 的登记、作者 changelog 与调用点；没有依据的地方明确标「推定」。

- **类别**：命令
- **形态**：命令
- **归属**：基线外·来源未定（类 B：四棵 C# 参考树都没有，作者未声称新增）
- **签名**：
  - `ENABLE_INPUT_MACRO`（裸写，无实参）
- **文档来源**：`test/data/commands/`、`functions/` 未收录本篇名字（`emuera.em` 参考树亦无对应实现）；依据 `test/data/扩展/空位.md`、`变化的命令与表达式.md`、`test_cli筛查.md` 与 `/tmp/logs/eratw-sub-modding` 的真实调用点。
- **登记**：kind=bare hits=1 first_site=ERB/DLC/实用设置补丁/实用设置.ERB:825 in_scene=0 status=xfail
- **测试**：**不在场景里调用** —— 裸写无实参 -> 装载期「无法解析的行」，写进场景会中断脚本。只在本表登记，结算时打 `[SKIP]`。

## 语义
- 打开**输入框的宏展开**：推定打开后玩家输入里的宏（`%…%` 一类）会被展开再交给脚本。
  本地无文档、无 C# 源码，语义只能从名字与调用上下文推定。
- 真实目录里与 `DISABLE_INPUT_MACRO` 成对包住一段输入（`:823` 关、`:825` 开）。

## 用法

真实调用点摘录（本移植还不能执行这些名字，**不能直接跑**；实现后按同样的形态写断言）：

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
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中），无注册处与实现可引。

```text
状态：未实现（xfail）
实现顺序：先定语义（补 test/data/扩展 或 language/ 篇）→ 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- 裸写无实参 → 装载期「无法解析的行」，所以 `in_scene=0`：写进场景会停在那一行。
- 和 `TEXT_BGC_OFF` 一样，实现时要同时处理指令表与无参语句形态。
