# SQL_READER_GET_STRING

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口与真实调用点。这些名字在四棵 C# 参考树里都没有实现，语义只能取自 `test/data/扩展/` 的登记、作者 changelog 与调用点；没有依据的地方明确标「推定」。

- **类别**：式中函数
- **形态**：式中函数
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `SQL_READER_GET_STRING(<游标句柄>, <列号>)` → 字符串
- **文档来源**：`test/data/commands/`、`functions/` 未收录本篇名字（`emuera.em` 参考树亦无对应实现）；依据 `test/data/扩展/空位.md`、`变化的命令与表达式.md`、`test_cli筛查.md` 与 `/tmp/logs/eratw-sub-modding` 的真实调用点。
- **登记**：kind=func hits=40 first_site=ERB/fromEN/QOL/Qol_DishTaste.ERB:34 in_scene=1 status=xfail
- **测试**：`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里调用一次；装载期诊断由 `check_ext_commands.py` 按本行结算（`[XFAIL]` / `[XPASS]`）。

## 语义
- 取当前行第 N 列（0 起）的字符串。
- 可嵌在 `PRINTFORM` 的 `%…%` 里直接输出，也可 `'=` 赋值。

## 用法

真实调用点摘录（本移植还不能执行这些名字，**不能直接跑**；实现后按同样的形态写断言）：

### 最小调用

调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。

```erb
PRINTFORM Cond:%SQL_READER_GET_STRING(reader, COL_META_COND_TYPE)%
CARD_EFFECT_FUNCS:L_ID '= SQL_READER_GET_STRING(L_READER, 1)
```

- 出处：ERB/魔改内容/qol/qol_PHARMACY.ERB:1086、ERB/魔改内容/qol/qol_card.ERB:84

### 嵌在 PRINTFORM 里按列输出

字符串列可以直接 `%…%` 输出，也可以 `'=` 赋值。

```erb
PRINTFORM  %SQL_READER_GET_STRING(reader, COL_RECIPE_INGREDIENTS), 30%
PRINTFORM  Cond:%SQL_READER_GET_STRING(reader, COL_META_COND_TYPE)%
```

- 出处：ERB/魔改内容/qol/qol_PHARMACY.ERB:1063、:1086

## 源码实现

- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w SQL_READER_GET_STRING` 为空；装载期报「未定义的函数」。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中），无注册处与实现可引。

```text
状态：未实现（xfail）
实现顺序：先定语义（补 test/data/扩展 或 language/ 篇）→ 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- 整数列按字符串读时的格式（是否补零/带符号）无依据。
