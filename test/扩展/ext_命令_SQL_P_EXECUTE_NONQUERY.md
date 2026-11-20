# SQL_P_EXECUTE_NONQUERY

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口。语义分两层写：
> **文档记载**（`emuera.sk.doc` 的 Reference 页，权威）与**调用点观察**（`/tmp/logs/eratw-sub-modding` 的真实 ERB，说的是这个游戏怎么用）。
> 两层冲突时以文档为准，冲突本身写进「备注」—— 四棵 C# 参考树里都没有实现，所以没有源码可对，只能这样摆事实。

- **类别**：命令
- **形态**：命令
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `SQL_P_EXECUTE_NONQUERY <连接名>, <SQL>, <绑定值>…`（`@0,@1…`）
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/SQL_PARAM.md`（蛇版私有（IconSK））—— 签名/参数/返回/形态以它为准。
  `test/data/{commands,functions}/` 未收录（`emuera.em` 等四棵 C# 树无实现，无源码可引）。
- **登记**：kind=cmd hits=21 first_site=ERB/魔改内容/qol/qol_PHARMACY.ERB:113 in_scene=1 status=xfail
- **测试**：`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里调用一次（该文件由 `gen_ext_scene.py` 从 `ext_calls.tsv` 生成）；装载期诊断由 `check_ext_commands.py` 按本行结算（`[XFAIL]` / `[XPASS]`）。

## 语义

### 文档记载（emuera.sk.doc）

- **出处**：`emuera.sk.doc` → `docs/Reference/SQL_PARAM.md`（蛇版私有（IconSK））
- **文档签名**：`int SQL_P_EXECUTE_NONQUERY dbName, sql(, param0, param1, ...)`
- **文档参数**：`string, string(, string...)` → 返回 `int`
- **文档形态**：命令 + 式中函数（hint 原话：「命令、式中関数両方対応しています。」）

- 签名 `int SQL_P_EXECUTE_NONQUERY dbName, sql(, param0, param1, …)`：参数化的非查询，
  返回受影响行数。〔SQL_PARAM.md〕
- 占位符是 `@0`、`@1`…（**0 起**，按位置），不是 `?`、也不是命名参数；文档只说「按顺序替换」。
  〔SQL_PARAM.md §注意〕
- **所有参数值都当字符串传**，由 SQLite 按列型自行转换 —— 这就是真实目录里到处
  `TOSTR(...)` 的原因。〔SQL_PARAM.md §注意〕
- 文档没写：`@N` 个数与实参个数不一致时的行为。

### 调用点观察（eratw 真实 ERB）

- 参数化的 `SQL_EXECUTE_NONQUERY`：SQL 里的 `@0,@1…` 由后续实参绑定
  （蛇版 2026-04-26「SQL 参数化绑定 + 转义」）。
- 真实调用点全部写 `@"…{VAR}…"`，那是 ERB 侧 FORM 展开后再把整条 SQL 传进去；
  与 `@0` 绑定并存（同一批文件里两种写法都有），不能因为看到 `{}` 就判定它不是 P 版。
- 语句形态，返回值未使用。

## 用法

文档给的写法（照 `emuera.sk.doc` 的示例/签名，**本移植还不能跑**：这些名字装载期就报「未识别」，照抄只会得到诊断；实现后按同样形态写断言）：

### 最小调用（场景里的那一行）

`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里就是这一行，形态取自文档签名。

```erb
SQL_P_EXECUTE_NONQUERY "EXT_DB", "INSERT INTO ext_t VALUES (@0, @1)", "k", 1
```

- 出处：`test/扩展/ext_calls.tsv`（SQL_P_EXECUTE_NONQUERY）

### 最小调用

调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。

```erb
; 真实写法（FORM 展开）
SQL_P_EXECUTE_NONQUERY "QOL_DISH_DB", @"INSERT INTO _meta (key, value) VALUES ('pharma_schema_version', '{NOW_VERSION}')"
; 按参数化语义的等价写法（推定）
SQL_P_EXECUTE_NONQUERY "QOL_DISH_DB", "INSERT INTO _meta (key, value) VALUES ('pharma_schema_version', @0)", NOW_VERSION
```

- 出处：ERB/魔改内容/qol/qol_PHARMACY.ERB:212（真实）、同族 `SQL_P_EXECUTE_SCALAR_LONG` 的 `@0` 写法见 `隙间渔获.ERB:308`

### 文档示例（emuera.sk.doc）

文档页 `!!! example` 块原样搬过来：完整的初始化 + 使用 + 收尾，比最短调用更能说明这个 API 的用法。

```erb
@SYSTEM_TITLE
    SQL_CONNECTION_OPEN "test"
    SQL_EXECUTE_NONQUERY "test", "CREATE TABLE IF NOT EXISTS users (name TEXT, age INTEGER)"

    ; パラメータ化挿入（安全）
    SQL_P_EXECUTE_NONQUERY "test", "INSERT INTO users VALUES (@0, @1)", "Alice", "25"
    SQL_P_EXECUTE_NONQUERY "test", "INSERT INTO users VALUES (@0, @1)", "Bob", "30"

    ; パラメータ化クエリ
    LOCAL = SQL_P_EXECUTE_READER("test", "SELECT * FROM users WHERE age > @0", "26")
    REPEAT 100
        SIF !SQL_READER_READ(LOCAL)
            BREAK
        PRINTFORML %SQL_READER_GET_STRING(LOCAL, 0)%: {SQL_READER_GET_LONG(LOCAL, 1)}歳
    REND
    SQL_READER_CLOSE LOCAL

    ; パラメータ化スカラークエリ
    PRINTFORML 25歳以上の人数：{SQL_P_EXECUTE_SCALAR_LONG("test", "SELECT COUNT(*) FROM users WHERE age > @0", "25")}

    SQL_DISCONNECT "test"
    WAIT
```

- 出处：`emuera.sk.doc` → `docs/Reference/SQL_PARAM.md` 的 example 块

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

- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w SQL_P_EXECUTE_NONQUERY` 为空；装载期报「未识别的指令（语句形态）」。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中）。
- 文档（`emuera.sk.doc`）：有专页，**规格是齐的** —— 缺的不是语义而是实现。

```text
状态：未实现（xfail）
实现顺序：照文档定语义 → 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- 绑定值的类型规则文档给了：**所有参数按字符串传**，SQLite 按列型自己转 —— 这就是调用点到处 `TOSTR(...)` 的原因；`SQL_ESCAPE`（单引号加倍）是同页的兜底函数。
- 文档形态是「命令 + 式中函数」，本篇按 tsv 的 `kind=cmd` 登记（场景里只调这一种形态；另一种等实现时补断言）。
- 文档没写的部分（错误码、越界、重复调用）在本篇里明确标「文档没写」，不是漏抄 —— 实现前若要定这些，得自己立规矩并写进 `test/data/`。
