# SQL_READER_GET_LONG

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口与真实调用点。这些名字在四棵 C# 参考树里都没有实现，语义只能取自 `test/data/扩展/` 的登记、作者 changelog 与调用点；没有依据的地方明确标「推定」。

- **类别**：式中函数
- **形态**：式中函数
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `SQL_READER_GET_LONG(<游标句柄>, <列号>)` → 整数
- **文档来源**：`test/data/commands/`、`functions/` 未收录本篇名字（`emuera.em` 参考树亦无对应实现）；依据 `test/data/扩展/空位.md`、`变化的命令与表达式.md`、`test_cli筛查.md` 与 `/tmp/logs/eratw-sub-modding` 的真实调用点。
- **登记**：kind=func hits=74 first_site=ERB/DLC/实用设置补丁/CharaImg_GroupIndex.ERB:300 in_scene=1 status=xfail
- **测试**：`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里调用一次；装载期诊断由 `check_ext_commands.py` 按本行结算（`[XFAIL]` / `[XPASS]`）。

## 语义
- 取**当前行**第 N 列（列号 0 起）的整数；NULL 的读法无依据（另有 `SQL_READER_ISNULL` 先判）。
- 真实目录里 74 处调用，是 SQL 族里最频繁的一条。

## 用法

真实调用点摘录（本移植还不能执行这些名字，**不能直接跑**；实现后按同样的形态写断言）：

### 最小调用

调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。

```erb
L_CHARA = SQL_READER_GET_LONG(L_READER, 0)
L_POS   = SQL_READER_GET_LONG(L_READER, 1)
```

- 出处：ERB/DLC/实用设置补丁/CharaImg_GroupIndex.ERB:300-301

### 按列号取整数并写进数组

列号从 0 起；同一行可以先取 ID，再用 ID 当数组下标。

```erb
L_ID = SQL_READER_GET_LONG(L_READER, 0)
IF L_ID >= 0 && L_ID < CARD_EFFECT_ID_MAX
	CARD_EFFECT_MASK:L_ID = SQL_READER_GET_LONG(L_READER, 2)
	CARD_EFFECT_PRIORITY:L_ID = SQL_READER_GET_LONG(L_READER, 3)
ENDIF
```

- 出处：ERB/魔改内容/qol/qol_card.ERB:85-90（节选，略去第 87 行的 GET_STRING）

## 源码实现

- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w SQL_READER_GET_LONG` 为空；装载期报「未定义的函数」。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中），无注册处与实现可引。

```text
状态：未实现（xfail）
实现顺序：先定语义（补 test/data/扩展 或 language/ 篇）→ 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- 列号越界、列不是整数时的行为无依据。
