# SQL_P_EXECUTE_SCALAR_STRING

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口与真实调用点。这些名字在四棵 C# 参考树里都没有实现，语义只能取自 `test/data/扩展/` 的登记、作者 changelog 与调用点；没有依据的地方明确标「推定」。

- **类别**：式中函数
- **形态**：式中函数
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `SQL_P_EXECUTE_SCALAR_STRING(<连接名>, <SQL>, <绑定值>…)` → 字符串
- **文档来源**：`test/data/commands/`、`functions/` 未收录本篇名字（`emuera.em` 参考树亦无对应实现）；依据 `test/data/扩展/空位.md`、`变化的命令与表达式.md`、`test_cli筛查.md` 与 `/tmp/logs/eratw-sub-modding` 的真实调用点。
- **登记**：kind=func hits=52 first_site=ERB/コマンド関連/COMF/日常系/DISHDATA.ERB:70 in_scene=1 status=xfail
- **测试**：`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里调用一次；装载期诊断由 `check_ext_commands.py` 按本行结算（`[XFAIL]` / `[XPASS]`）。

## 语义
- 参数化的 `SQL_EXECUTE_SCALAR_STRING`：单值、按字符串返回。
- 调用点全部 `'=` 赋给字符串变量/局部字符串。

## 用法

真实调用点摘录（本移植还不能执行这些名字，**不能直接跑**；实现后按同样的形态写断言）：

### 最小调用

调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。

```erb
LOCALS '= SQL_P_EXECUTE_SCALAR_STRING("QOL_DISH_DB", "SELECT value FROM _meta WHERE key = 'pharma_schema_version'")
```

- 出处：ERB/魔改内容/qol/qol_PHARMACY.ERB:93；带绑定值见同文件 :385

### 不带绑定参数也合法（读 schema 版本）

P 版的绑定参数是可选尾巴；两参数形态在初始化里当下标量查询用。

```erb
L_VER '= SQL_P_EXECUTE_SCALAR_STRING("QOL_CARD", "SELECT value FROM _meta WHERE key = 'card_schema_version'")
```

- 出处：ERB/魔改内容/qol/qol_card.ERB:51

### 带绑定参数（取配方材料串）

`@0` 由 `PRODUCT_ID` 绑定，`@1` 由 `RECIPE_NUM` 绑定。

```erb
INGS '= SQL_P_EXECUTE_SCALAR_STRING("QOL_DISH_DB", "SELECT ingredients FROM QOL_CRAFT_RECIPE WHERE product_id = @0 AND recipe_num = @1", PRODUCT_ID, RECIPE_NUM)
```

- 出处：推定形态；真实调用点用 FORM 展开：ERB/魔改内容/qol/qol_PHARMACY.ERB:385

## 源码实现

- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w SQL_P_EXECUTE_SCALAR_STRING` 为空；装载期报「未定义的函数」。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中），无注册处与实现可引。

```text
状态：未实现（xfail）
实现顺序：先定语义（补 test/data/扩展 或 language/ 篇）→ 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- 无绑定值也合法（真实调用点就是两参数）。
