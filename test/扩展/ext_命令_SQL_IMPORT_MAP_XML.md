# SQL_IMPORT_MAP_XML

> 来源范围：本文说的是**本移植**（`src/eraengine`）的状态。语义只有一个事实源：
> **`emuera.sk.doc` 的 Reference 页**（权威）—— 签名/参数/返回/形态取自它；文档给了 `!!! example` 块的，示例原样落在 `sk_examples/`，用法里照抄。
> 四棵 C# 参考树里都没有实现，没有源码可对；文档与 eratw 写法真冲突的地方写在「备注」里。

- **类别**：命令
- **形态**：命令
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `SQL_IMPORT_MAP_XML <连接名>, <MAP 名>, <XML 路径>`
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/SQL_XML.md`（蛇版私有（IconSK））—— 签名/参数/返回/形态以它为准。
  `test/data/{commands,functions}/` 未收录（`emuera.em` 等四棵 C# 树无实现，无源码可引）。
- **登记**：kind=cmd hits=2 first_site=ERB/魔改内容/qol/qol_db.ERB:62 in_scene=1 status=ok
- **测试**：`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里调用一次（该文件由 `gen_ext_scene.py` 从 `ext_calls.tsv` 生成）；装载期诊断由 `check_ext_commands.py` 按本行结算（`[XFAIL]` / `[XPASS]`）。

## 语义

### 文档记载（emuera.sk.doc）

- **出处**：`emuera.sk.doc` → `docs/Reference/SQL_XML.md`（蛇版私有（IconSK））
- **文档签名**：`int SQL_IMPORT_MAP_XML dbName, tableName, filePath`
- **文档参数**：`string, string, string` → 返回 `int`
- **文档形态**：命令 + 式中函数（hint 原话：「命令、式中関数両方対応しています。」）

- 签名 `int SQL_IMPORT_MAP_XML dbName, tableName, filePath`：把 MAP 形式 XML
  （`<map><p><k>键</k><v>值</v></p></map>`）导进表，成功 `1`。〔SQL_XML.md〕
- **自动建表**：`k TEXT PRIMARY KEY, v TEXT`；写入用 `INSERT OR REPLACE`（所以重复导入是覆盖）。
  〔SQL_XML.md〕
- 用 `XmlReader` 流式解析，大文件也能吃；导出/导入路径相对程序目录。〔SQL_XML.md §注意〕
- 同族：`SQL_IMPORT_DT_XML` / `SQL_EXPORT_MAP_XML` / `SQL_EXPORT_DT_XML` /
  `SQL_IMPORT_XML_CUSTOM`（见 `doc_facts.FAMILY['SQL_XML']`）。

### 文档示例（sk_examples）

- `test/扩展/sk_examples/SQL_IMPORT_MAP_XML.erb`：**有**（17 行，`emuera.sk.doc` 该页 `!!! example` 块的原样落盘）—— 全文见下面「用法 → 文档示例」。

## 用法

本移植**已实现**这个名字（核心名表 / 扩展注册表里有它），但**没写过运行期断言**；下面的写法取自 `emuera.sk.doc` 的签名与示例。要钉住行为得先写进 `test/扩展/ext_calls.tsv`、重跑 `gen_ext_scene.py`，再在场景里断言返回值。

### 最小调用（场景里的那一行）

`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里就是这一行，形态取自文档签名。

```erb
SQL_IMPORT_MAP_XML "EXT_DB", "EXT_MAP", "plugins/ext_map.xml"
```

- 出处：`test/扩展/ext_calls.tsv`（SQL_IMPORT_MAP_XML）

### 最小调用

调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。

```erb
SQL_IMPORT_MAP_XML "TR_DB", "CSV_MAP", "plugins/tw_csv_chs.xml"
SQL_IMPORT_MAP_XML "TR_DB", "TASTE_MAP", "plugins/tw_taste_chs.xml"
```

- 出处：ERB/魔改内容/qol/qol_db.ERB:62-63

### 文档示例（emuera.sk.doc）

文档页 `!!! example` 块原样搬过来：完整的初始化 + 使用 + 收尾，比最短调用更能说明这个 API 的用法。

```erb
@SYSTEM_TITLE
    SQL_CONNECTION_OPEN "mydb"

    ; MAP XML からインポート
    SQL_IMPORT_MAP_XML "mydb", "config", "data/config_map.xml"

    ; DT XML からインポート
    SQL_IMPORT_DT_XML "mydb", "items", "data/items_schema.xml", "data/items_data.xml"

    ; MAP XML へエクスポート
    SQL_EXPORT_MAP_XML "mydb", "config", "output/config_export.xml"

    ; DT XML へエクスポート
    SQL_EXPORT_DT_XML "mydb", "items", "output/items_schema.xml", "output/items_data.xml"

    SQL_DISCONNECT "mydb"
    WAIT
```

- 出处：`emuera.sk.doc` → `docs/Reference/SQL_XML.md` 的 example 块

### 建连后导入两张词表

两条导入共用一个连接；MAP 名（`CSV_MAP`/`TASTE_MAP`）是后续 `MAP_*` 读的键。

```erb
SQL_CONNECT "TR_DB"
SQL_IMPORT_MAP_XML "TR_DB", "CSV_MAP", "plugins/tw_csv_chs.xml"
SQL_IMPORT_MAP_XML "TR_DB", "TASTE_MAP", "plugins/tw_taste_chs.xml"
```

- 出处：ERB/魔改内容/qol/qol_db.ERB:61-63

## 源码实现

- 本移植（`src/eraengine`）：**已注册**（`rg -w SQL_IMPORT_MAP_XML src/eraengine` 有登记点）；本篇不抄指令地址，语义以「文档记载」为准。
- 运行期断言：**没有**（`in_scene=0`，场景 6 里没有它的调用行）——这一篇是**语义记录**，不是行为证据。

```text
状态：已实现（ok）—— 缺的是运行期证据
补证据顺序：写进 ext_calls.tsv → 重跑 gen_ext_scene.py → 场景里断言返回值 → 出错再回来改本篇
```

## 备注
- XML 结构文档给了：`<map><p><k>键</k><v>值</v></p></map>`，导入时**自动建表** `k TEXT PRIMARY KEY, v TEXT` 并 `INSERT OR REPLACE`（所以重复导入是覆盖）；同页还有 `SQL_IMPORT_DT_XML` / `SQL_EXPORT_*` / `SQL_IMPORT_XML_CUSTOM`，eratw 零调用。
- 文档形态是「命令 + 式中函数」，本篇按 tsv 的 `kind=cmd` 登记（场景里只调这一种形态；另一种等实现时补断言）。
- 文档没写的部分（错误码、越界、重复调用）在本篇里明确标「文档没写」，不是漏抄 —— 实现前若要定这些，得自己立规矩并写进 `test/data/`。
