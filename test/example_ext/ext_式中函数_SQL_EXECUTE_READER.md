# SQL_EXECUTE_READER

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口与真实调用点。这些名字在四棵 C# 参考树里都没有实现，语义只能取自 `test/data/扩展/` 的登记、作者 changelog 与调用点；没有依据的地方明确标「推定」。

- **类别**：式中函数
- **形态**：式中函数
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `SQL_EXECUTE_READER(<连接名>, <SQL>)` → 游标句柄（整数）
- **文档来源**：`test/data/commands/`、`functions/` 未收录本篇名字（`emuera.em` 参考树亦无对应实现）；依据 `test/data/扩展/空位.md`、`变化的命令与表达式.md`、`test_cli筛查.md` 与 `/tmp/logs/eratw-sub-modding` 的真实调用点。
- **登记**：kind=func hits=13 first_site=ERB/fromEN/QOL/Qol_DishTaste.ERB:31 in_scene=1 status=xfail
- **测试**：`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里调用一次；装载期诊断由 `check_ext_commands.py` 按本行结算（`[XFAIL]` / `[XPASS]`）。

## 语义
- 执行查询，返回一个**游标句柄**（整数，存普通变量），交给 `SQL_READER_*` 消费。
- 标准用法是 `WHILE SQL_READER_READ(reader)` 逐行读，读完 `SQL_READER_CLOSE`。
- 句柄本身没有类型，能当整数存进普通变量（`reader = …`）。

## 用法

真实调用点摘录（本移植还不能执行这些名字，**不能直接跑**；实现后按同样的形态写断言）：

### 最小调用

调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。

```erb
reader = SQL_EXECUTE_READER("QOL_DISH_DB", "SELECT item_id, types FROM QOL_ITEM_DB ORDER BY item_id")
WHILE SQL_READER_READ(reader)
	; SQL_READER_GET_LONG / _GET_STRING / _ISNULL 取列
WEND
SQL_READER_CLOSE reader
```

- 出处：ERB/魔改内容/qol/qol_item.ERB:524；循环形态见 ERB/fromEN/QOL/Qol_DishTaste.ERB:31-34

### 遍历整表：READ → GET_* → CLOSE

游标句柄存普通变量；`WHILE` 里按列号取，结束后关闭。这段是 SQL 族最常见的一屏代码。

```erb
L_READER = SQL_EXECUTE_READER("QOL_CARD", "SELECT effect_id, func_name, trigger_mask, priority FROM QOL_CARD_EFFECT_DB ORDER BY effect_id")
WHILE SQL_READER_READ(L_READER)
	L_ID = SQL_READER_GET_LONG(L_READER, 0)
	IF L_ID >= 0 && L_ID < CARD_EFFECT_ID_MAX
		CARD_EFFECT_FUNCS:L_ID '= SQL_READER_GET_STRING(L_READER, 1)
		CARD_EFFECT_MASK:L_ID = SQL_READER_GET_LONG(L_READER, 2)
		CARD_EFFECT_PRIORITY:L_ID = SQL_READER_GET_LONG(L_READER, 3)
	ENDIF
WEND
SQL_READER_CLOSE L_READER
```

- 出处：ERB/魔改内容/qol/qol_card.ERB:84-92

## 源码实现

- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w SQL_EXECUTE_READER` 为空；装载期报「未定义的函数」。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中），无注册处与实现可引。

```text
状态：未实现（xfail）
实现顺序：先定语义（补 test/data/扩展 或 language/ 篇）→ 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- 句柄是不是「按连接分配的槽位」还是「结果集指针」，本地无依据；跨连接复用同一句柄的行为未定义。
