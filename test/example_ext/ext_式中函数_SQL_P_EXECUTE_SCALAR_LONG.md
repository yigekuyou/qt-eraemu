# SQL_P_EXECUTE_SCALAR_LONG

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口与真实调用点。这些名字在四棵 C# 参考树里都没有实现，语义只能取自 `test/data/扩展/` 的登记、作者 changelog 与调用点；没有依据的地方明确标「推定」。

- **类别**：式中函数
- **形态**：式中函数
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `SQL_P_EXECUTE_SCALAR_LONG(<连接名>, <SQL>, <绑定值>…)` → 整数
- **文档来源**：`test/data/commands/`、`functions/` 未收录本篇名字（`emuera.em` 参考树亦无对应实现）；依据 `test/data/扩展/空位.md`、`变化的命令与表达式.md`、`test_cli筛查.md` 与 `/tmp/logs/eratw-sub-modding` 的真实调用点。
- **登记**：kind=func hits=54 first_site=ERB/DLC/生活系统大修/生活系统_隙间渔获.ERB:308 in_scene=1 status=xfail
- **测试**：`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里调用一次；装载期诊断由 `check_ext_commands.py` 按本行结算（`[XFAIL]` / `[XPASS]`）。

## 语义
- 参数化单值查询，按整数返回；`@0,@1…` 按位置绑定，实参多用 `TOSTR(...)`。
- 调用点用于取尺寸/数量一类小整数（`size_a`、`amount`、`water`）。

## 用法

真实调用点摘录（本移植还不能执行这些名字，**不能直接跑**；实现后按同样的形态写断言）：

### 最小调用

调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。

```erb
LOCAL = SQL_P_EXECUTE_SCALAR_LONG("QOL_DISH_DB", "SELECT size_a FROM QOL_FISH_DB WHERE fish_id = @0", TOSTR(评鱼种))
```

- 出处：ERB/DLC/生活系统大修/生活系统_隙间渔获.ERB:308

### 两次读取，再用结果算尺寸区间

同一连接、同一张表各取一列；返回值直接进 `LOCAL`/`LOCAL:1`，随后参与算术。

```erb
LOCAL = SQL_P_EXECUTE_SCALAR_LONG("QOL_DISH_DB", "SELECT size_a FROM QOL_FISH_DB WHERE fish_id = @0", TOSTR(评鱼种))
LOCAL:1 = SQL_P_EXECUTE_SCALAR_LONG("QOL_DISH_DB", "SELECT size_b FROM QOL_FISH_DB WHERE fish_id = @0", TOSTR(评鱼种))
;可能尺寸区间：[size_b, size_a-1]；比例=相对位置
LOCAL:2 = LOCAL - 1 - LOCAL:1
SIF LOCAL:2 <= 0
	LOCAL:2 = 1
LOCAL = (评尺寸 - LOCAL:1) * 100 / LOCAL:2
```

- 出处：ERB/DLC/生活系统大修/生活系统_隙间渔获.ERB:308-314

## 源码实现

- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w SQL_P_EXECUTE_SCALAR_LONG` 为空；装载期报「未定义的函数」。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中），无注册处与实现可引。

```text
状态：未实现（xfail）
实现顺序：先定语义（补 test/data/扩展 或 language/ 篇）→ 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- 实参既然都 `TOSTR`，绑定层显然是按字符串传的；整型列怎么转回整数（截断/四舍五入）无依据。
