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

真实调用点（本移植装载期报未识别，**不能直接跑**）：

```erb
; 真实写法（FORM 展开）
SQL_P_EXECUTE_NONQUERY "QOL_DISH_DB", @"INSERT INTO _meta (key, value) VALUES ('pharma_schema_version', '{NOW_VERSION}')"
; 按参数化语义的等价写法（推定）
SQL_P_EXECUTE_NONQUERY "QOL_DISH_DB", "INSERT INTO _meta (key, value) VALUES ('pharma_schema_version', @0)", NOW_VERSION
```

- 出处：ERB/魔改内容/qol/qol_PHARMACY.ERB:212（真实）、同族 `SQL_P_EXECUTE_SCALAR_LONG` 的 `@0` 写法见 `隙间渔获.ERB:308`（非注释行）

## 源码实现

- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w SQL_P_EXECUTE_NONQUERY` 为空；装载期报「未识别的指令」。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中），无注册处与实现可引。

```text
状态：未实现（xfail）
实现顺序：先定语义（补 test/data/扩展 或 language/ 篇）→ 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- 绑定值的类型规则（整型/串是否自动转换）本地无依据；`SQL_ESCAPE` 是配套的转义命令，ERB 零调用。
