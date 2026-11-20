# SQL_READER_READ

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口与真实调用点。这些名字在四棵 C# 参考树里都没有实现，语义只能取自 `test/data/扩展/` 的登记、作者 changelog 与调用点；没有依据的地方明确标「推定」。

- **类别**：式中函数
- **形态**：式中函数
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `SQL_READER_READ(<游标句柄>)` → 0/1
- **文档来源**：`test/data/commands/`、`functions/` 未收录本篇名字（`emuera.em` 参考树亦无对应实现）；依据 `test/data/扩展/空位.md`、`变化的命令与表达式.md`、`test_cli筛查.md` 与 `/tmp/logs/eratw-sub-modding` 的真实调用点。
- **登记**：kind=func hits=27 first_site=ERB/DLC/实用设置补丁/CharaImg_GroupIndex.ERB:299 in_scene=1 status=xfail
- **测试**：`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里调用一次；装载期诊断由 `check_ext_commands.py` 按本行结算（`[XFAIL]` / `[XPASS]`）。

## 语义
- 游标前进一行；成功返回非 0，越过末行返回 0 —— 所以直接写在 `WHILE` 条件里。
- 首次调用即可读到第一行（调用点没有「先 READ 再取列」的额外动作）。

## 用法

真实调用点摘录（本移植还不能执行这些名字，**不能直接跑**；实现后按同样的形态写断言）：

### 最小调用

调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。

```erb
WHILE SQL_READER_READ(reader)
	L_ID = SQL_READER_GET_LONG(reader, 0)
WEND
```

- 出处：ERB/魔改内容/qol/qol_PHARMACY.ERB:1059；同形见 ERB/DLC/实用设置补丁/CharaImg_GroupIndex.ERB:299

### 行循环 + 计数 + 按列打印

`WHILE SQL_READER_READ(reader)` 一行一次；循环体里混用 GET_LONG/GET_STRING。

```erb
row_count = 0
WHILE SQL_READER_READ(reader)
	row_count ++
	PRINTFORM #{SQL_READER_GET_LONG(reader, COL_RECIPE_PRODUCT_ID), 5}
	PRINTFORM  %SQL_READER_GET_STRING(reader, COL_RECIPE_INGREDIENTS), 30%
	PRINTFORM  x{SQL_READER_GET_LONG(reader, COL_RECIPE_AMOUNT)}
	PRINTL 
WEND
SQL_READER_CLOSE reader
```

- 出处：ERB/魔改内容/qol/qol_PHARMACY.ERB:1059-1070

## 源码实现

- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w SQL_READER_READ` 为空；装载期报「未定义的函数」。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中），无注册处与实现可引。

```text
状态：未实现（xfail）
实现顺序：先定语义（补 test/data/扩展 或 language/ 篇）→ 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- 返回 0/1 还是 ±1 无依据（只作条件用）。
