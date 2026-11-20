# SQL_READER_ISNULL

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口与真实调用点。这些名字在四棵 C# 参考树里都没有实现，语义只能取自 `test/data/扩展/` 的登记、作者 changelog 与调用点；没有依据的地方明确标「推定」。

- **类别**：式中函数
- **形态**：式中函数
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `SQL_READER_ISNULL(<游标句柄>, <列号>)` → 0/1
- **文档来源**：`test/data/commands/`、`functions/` 未收录本篇名字（`emuera.em` 参考树亦无对应实现）；依据 `test/data/扩展/空位.md`、`变化的命令与表达式.md`、`test_cli筛查.md` 与 `/tmp/logs/eratw-sub-modding` 的真实调用点。
- **登记**：kind=func hits=5 first_site=ERB/魔改内容/qol/qol_PHARMACY.ERB:1081 in_scene=1 status=xfail
- **测试**：`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里调用一次；装载期诊断由 `check_ext_commands.py` 按本行结算（`[XFAIL]` / `[XPASS]`）。

## 语义
- 判断当前行第 N 列是否 NULL；调用点都配 `SIF` 用：真则跳过后面的取值。

## 用法

真实调用点摘录（本移植还不能执行这些名字，**不能直接跑**；实现后按同样的形态写断言）：

### 最小调用

调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。

```erb
SIF SQL_READER_ISNULL(reader, COL_ITEM_ID)
	SIF SQL_READER_ISNULL(reader, COL_ITEM_NAME)
```

- 出处：ERB/魔改内容/qol/qol_item.ERB:530-531

### NULL 行直接跳过（SIF + CONTINUE）

`SIF` 后面只跟一条语句；这里靠 `CONTINUE` 跳过整行。

```erb
WHILE SQL_READER_READ(reader)
	SIF SQL_READER_ISNULL(reader, COL_META_ITEM_ID)
		CONTINUE
	row_count ++
	PRINTFORM #{SQL_READER_GET_LONG(reader, COL_META_ITEM_ID), 5}
WEND
```

- 出处：ERB/魔改内容/qol/qol_PHARMACY.ERB:1080-1085

## 源码实现

- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w SQL_READER_ISNULL` 为空；装载期报「未定义的函数」。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中），无注册处与实现可引。

```text
状态：未实现（xfail）
实现顺序：先定语义（补 test/data/扩展 或 language/ 篇）→ 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- 与「空字符串/0」的区别是本函数存在的理由；`SQL_READER_GET_*` 读 NULL 的行为不在调用点体现。
