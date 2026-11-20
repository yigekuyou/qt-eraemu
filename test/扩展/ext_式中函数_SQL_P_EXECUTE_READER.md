# SQL_P_EXECUTE_READER

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口与真实调用点。这些名字在四棵 C# 参考树里都没有实现，语义只能取自 `test/data/扩展/` 的登记、作者 changelog 与调用点；没有依据的地方明确标「推定」。

- **类别**：式中函数
- **形态**：式中函数
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `SQL_P_EXECUTE_READER(<连接名>, <SQL>, <绑定值>…)` → 游标句柄
- **文档来源**：`test/data/commands/`、`functions/` 未收录本篇名字（`emuera.em` 参考树亦无对应实现）；依据 `test/data/扩展/空位.md`、`变化的命令与表达式.md`、`test_cli筛查.md` 与 `/tmp/logs/eratw-sub-modding` 的真实调用点。
- **登记**：kind=func hits=14 first_site=ERB/DLC/实用设置补丁/CharaImg_GroupIndex.ERB:298 in_scene=1 status=xfail
- **测试**：`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里调用一次；装载期诊断由 `check_ext_commands.py` 按本行结算（`[XFAIL]` / `[XPASS]`）。

## 语义
- 参数化游标：`@0,@1…` 按位置绑定；实参在调用点统一用 `TOSTR(...)` 转成串。
- 返回游标句柄，后续同样走 `SQL_READER_*`。

## 用法

真实调用点摘录（本移植还不能执行这些名字，**不能直接跑**；实现后按同样的形态写断言）：

### 最小调用

调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。

```erb
L_READER = SQL_P_EXECUTE_READER(GRAPH_DB_NAME, "SELECT from_node, to_node FROM GRAPH_EDGE WHERE map_id = @0 AND can_move = 1", TOSTR(MAPID))
```

- 出处：ERB/魔改内容/qol/qol_graph_init.ERB:181；同形见 ERB/DLC/实用设置补丁/CharaImg_GroupIndex.ERB:298

### 带两个绑定参数的游标（寻路批量加载）

`@0/@1/@2` 依次对应后三个实参；实参先 `TOSTR`。

```erb
L_READER = SQL_P_EXECUTE_READER(GRAPH_DB_NAME, "SELECT target, distance, previous FROM GRAPH_DISTANCE WHERE map_id = @0 AND source = @1 AND distance != @2", TOSTR(L_MAPID), TOSTR(L_SOURCE_IDX), TOSTR(GRAPH_UNREACHABLE))
WHILE SQL_READER_READ(L_READER)
	L_CURRENT_IDX = SQL_READER_GET_LONG(L_READER, 0)
	L_DIST_ARR:L_CURRENT_IDX = SQL_READER_GET_LONG(L_READER, 1)
	L_PREV_ARR:L_CURRENT_IDX = SQL_READER_GET_LONG(L_READER, 2)
WEND
SQL_READER_CLOSE L_READER
```

- 出处：ERB/魔改内容/qol/qol_graph_query.ERB:93-99

## 源码实现

- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w SQL_P_EXECUTE_READER` 为空；装载期报「未定义的函数」。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中），无注册处与实现可引。

```text
状态：未实现（xfail）
实现顺序：先定语义（补 test/data/扩展 或 language/ 篇）→ 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- 绑定值个数与 SQL 里 `@N` 个数不一致时的行为无依据（推定：报错或全 NULL，实现前需定）。
