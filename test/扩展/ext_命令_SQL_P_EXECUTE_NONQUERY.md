# SQL_P_EXECUTE_NONQUERY

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口与真实调用点。这些名字在四棵 C# 参考树里都没有实现，语义只能取自 `test/data/扩展/` 的登记、作者 changelog 与调用点；没有依据的地方明确标「推定」。

- **类别**：命令
- **形态**：命令
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `SQL_P_EXECUTE_NONQUERY <连接名>, <SQL>, <绑定值>…`（`@0,@1…`）
- **文档来源**：`test/data/commands/`、`functions/` 未收录本篇名字（`emuera.em` 参考树亦无对应实现）；依据 `test/data/扩展/空位.md`、`变化的命令与表达式.md`、`test_cli筛查.md` 与 `/tmp/logs/eratw-sub-modding` 的真实调用点。
- **登记**：kind=cmd hits=21 first_site=ERB/魔改内容/qol/qol_PHARMACY.ERB:113 in_scene=1 status=xfail
- **测试**：`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里调用一次；装载期诊断由 `check_ext_commands.py` 按本行结算（`[XFAIL]` / `[XPASS]`）。

## 语义
- 参数化的 `SQL_EXECUTE_NONQUERY`：SQL 里的 `@0,@1…` 由后续实参绑定
  （蛇版 2026-04-26「SQL 参数化绑定 + 转义」）。
- 真实调用点全部写 `@"…{VAR}…"`，那是 ERB 侧 FORM 展开后再把整条 SQL 传进去；
  与 `@0` 绑定并存（同一批文件里两种写法都有），不能因为看到 `{}` 就判定它不是 P 版。
- 语句形态，返回值未使用。

## 用法

真实调用点摘录（本移植还不能执行这些名字，**不能直接跑**；实现后按同样的形态写断言）：

### 最小调用

调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。

```erb
; 真实写法（FORM 展开）
SQL_P_EXECUTE_NONQUERY "QOL_DISH_DB", @"INSERT INTO _meta (key, value) VALUES ('pharma_schema_version', '{NOW_VERSION}')"
; 按参数化语义的等价写法（推定）
SQL_P_EXECUTE_NONQUERY "QOL_DISH_DB", "INSERT INTO _meta (key, value) VALUES ('pharma_schema_version', @0)", NOW_VERSION
```

- 出处：ERB/魔改内容/qol/qol_PHARMACY.ERB:212（真实）、同族 `SQL_P_EXECUTE_SCALAR_LONG` 的 `@0` 写法见 `隙间渔获.ERB:308`

### 真实写法：ERB 侧先展开 FORM，再整条交给 P 版

调用点全部是 `@"…{VAR}…"`：`{}` 在进 SQL 之前就被 ERB 展开了，所以这一段等价于拼接式。

```erb
SQL_P_EXECUTE_NONQUERY "QOL_DISH_DB", @"INSERT OR REPLACE INTO _meta (key, value) VALUES ('pharma_schema_version', '{NOW_VERSION}')"
```

- 出处：ERB/魔改内容/qol/qol_PHARMACY.ERB:212；同文件 :113/:169/:196 同形

### 参数化写法（按 2026-04-26 的绑定语义，推定）

`@0` 由第二个实参绑定；真实目录没有这种写法，但同族的 `SQL_P_EXECUTE_SCALAR_LONG` 有（见该篇）。

```erb
SQL_P_EXECUTE_NONQUERY "QOL_DISH_DB", "INSERT INTO _meta (key, value) VALUES (@0, @1)", "pharma_schema_version", NOW_VERSION
```

- 出处：推定；绑定形态的真实依据见 ERB/DLC/生活系统大修/生活系统_隙间渔获.ERB:308

## 源码实现

- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w SQL_P_EXECUTE_NONQUERY` 为空；装载期报「未识别的指令」。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中），无注册处与实现可引。

```text
状态：未实现（xfail）
实现顺序：先定语义（补 test/data/扩展 或 language/ 篇）→ 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- 绑定值的类型规则（整型/串是否自动转换）本地无依据；`SQL_ESCAPE` 是配套的转义命令，ERB 零调用。
