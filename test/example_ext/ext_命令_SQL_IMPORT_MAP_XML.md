# SQL_IMPORT_MAP_XML

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口与真实调用点。这些名字在四棵 C# 参考树里都没有实现，语义只能取自 `test/data/扩展/` 的登记、作者 changelog 与调用点；没有依据的地方明确标「推定」。

- **类别**：命令
- **形态**：命令
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `SQL_IMPORT_MAP_XML <连接名>, <MAP 名>, <XML 路径>`
- **文档来源**：`test/data/commands/`、`functions/` 未收录本篇名字（`emuera.em` 参考树亦无对应实现）；依据 `test/data/扩展/空位.md`、`变化的命令与表达式.md`、`test_cli筛查.md` 与 `/tmp/logs/eratw-sub-modding` 的真实调用点。
- **登记**：kind=cmd hits=2 first_site=ERB/魔改内容/qol/qol_db.ERB:62 in_scene=1 status=xfail
- **测试**：`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里调用一次；装载期诊断由 `check_ext_commands.py` 按本行结算（`[XFAIL]` / `[XPASS]`）。

## 语义
- 把 XML 导入到指定 MAP（三参数：连接名、MAP 名、文件路径）。
- 真实用途是汉化词表：`tw_csv_chs.xml` → `CSV_MAP`，`tw_taste_chs.xml` → `TASTE_MAP`。

## 用法

真实调用点摘录（本移植还不能执行这些名字，**不能直接跑**；实现后按同样的形态写断言）：

### 最小调用

调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。

```erb
SQL_IMPORT_MAP_XML "TR_DB", "CSV_MAP", "plugins/tw_csv_chs.xml"
SQL_IMPORT_MAP_XML "TR_DB", "TASTE_MAP", "plugins/tw_taste_chs.xml"
```

- 出处：ERB/魔改内容/qol/qol_db.ERB:62-63

### 建连后导入两张词表

两条导入共用一个连接；MAP 名（`CSV_MAP`/`TASTE_MAP`）是后续 `MAP_*` 读的键。

```erb
SQL_CONNECT "TR_DB"
SQL_IMPORT_MAP_XML "TR_DB", "CSV_MAP", "plugins/tw_csv_chs.xml"
SQL_IMPORT_MAP_XML "TR_DB", "TASTE_MAP", "plugins/tw_taste_chs.xml"
```

- 出处：ERB/魔改内容/qol/qol_db.ERB:61-63

## 源码实现

- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w SQL_IMPORT_MAP_XML` 为空；装载期报「未识别的指令」。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中），无注册处与实现可引。

```text
状态：未实现（xfail）
实现顺序：先定语义（补 test/data/扩展 或 language/ 篇）→ 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- XML 结构（行/列的键名约定）本地无依据；同族还有 `SQL_IMPORT_DT_XML` / `SQL_EXPORT_*`，ERB 零调用。
