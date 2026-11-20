# SQL_CONNECT

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口与真实调用点。这些名字在四棵 C# 参考树里都没有实现，语义只能取自 `test/data/扩展/` 的登记、作者 changelog 与调用点；没有依据的地方明确标「推定」。

- **类别**：命令
- **形态**：命令
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `SQL_CONNECT <连接名>, <连接字符串>`
  - `SQL_CONNECT <连接名>`（省略连接串）
- **文档来源**：`test/data/commands/`、`functions/` 未收录本篇名字（`emuera.em` 参考树亦无对应实现）；依据 `test/data/扩展/空位.md`、`变化的命令与表达式.md`、`test_cli筛查.md` 与 `/tmp/logs/eratw-sub-modding` 的真实调用点。
- **登记**：kind=cmd hits=12 first_site=ERB/魔改内容/qol/qol_PHARMACY.ERB:89 in_scene=1 status=xfail
- **测试**：`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里调用一次；装载期诊断由 `check_ext_commands.py` 按本行结算（`[XFAIL]` / `[XPASS]`）。

## 语义
- 给一个**命名连接**登记 SQLite 数据源；后续 `SQL_*` 的第一个参数就是这个名字。
  真实目录里连接串固定写成 `"Data Source=plugins/<库>.db"`（`qol_data` /
  `qol_card` / `portrait_map` / `img_index` 四个库）。
- `qol_db.ERB:61` 只给名字不给连接串，说明第二参数可省略（推定：省略时用已有配置，
  具体规则无依据）。
- 同名连接在 `qol_card.ERB:49` 与 `:159` 各调一次，推定重复调用等价于重开/复用。
- 所有调用点都是语句形态、都不看返回值，返回值语义无依据。

## 用法

真实调用点摘录（本移植还不能执行这些名字，**不能直接跑**；实现后按同样的形态写断言）：

### 最小调用

调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。

```erb
SQL_CONNECT "QOL_CARD", "Data Source=plugins/qol_card.db"
SQL_CONNECT "TR_DB"
```

- 出处：ERB/魔改内容/qol/qol_card.ERB:49、ERB/魔改内容/qol/qol_db.ERB:61

### 建连后建表、再读版本（初始化链）

一次建连，紧接着用**同一个连接名**建表与查询 —— 连接名就是后续所有 `SQL_*` 的句柄。

```erb
SQL_CONNECT "QOL_CARD", "Data Source=plugins/qol_card.db"
SQL_EXECUTE_NONQUERY "QOL_CARD", "CREATE TABLE IF NOT EXISTS _meta (key TEXT PRIMARY KEY, value TEXT)"
L_VER '= SQL_P_EXECUTE_SCALAR_STRING("QOL_CARD", "SELECT value FROM _meta WHERE key = 'card_schema_version'")
```

- 出处：ERB/魔改内容/qol/qol_card.ERB:49-51

### 同一连接名再次调用（重进设置界面）

重复调用不报错，后续查询继续用同名连接（推定：等价于重开/复用）。

```erb
SQL_CONNECT "QOL_CARD", "Data Source=plugins/qol_card.db"
```

- 出处：ERB/魔改内容/qol/qol_card.ERB:159

## 源码实现

- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w SQL_CONNECT` 为空；装载期报「未识别的指令」。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中），无注册处与实现可引。

```text
状态：未实现（xfail）
实现顺序：先定语义（补 test/data/扩展 或 language/ 篇）→ 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- SQL 族 15 个名字在真实目录约 422 处调用，是本目录最大的一块空位（`空位.md` P1）。
- 实现前先补 `test/data/language/SQL.md`：连接生命周期、值类型（整型/串）和错误返回都要先定。
