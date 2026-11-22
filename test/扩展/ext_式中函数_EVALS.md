# EVALS

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口。语义只有一个事实源：
> **`emuera.sk.doc` 的 Reference 页**（权威）—— 签名/参数/返回/形态取自它；文档给了 `!!! example` 块的，示例原样落在 `sk_examples/`，用法里照抄。
> 四棵 C# 参考树里都没有实现，没有源码可对；文档与 eratw 写法真冲突的地方写在「备注」里。

- **类别**：命令
- **形态**：式中函数
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `string EVALS expressionString{, defaultValue}`（文档签名，返回 `string`）
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/EVAL.md`（蛇版私有（IconSK））—— 签名/参数/返回/形态以它为准。
  `test/data/{commands,functions}/` 未收录（`emuera.em` 等四棵 C# 树无实现，无源码可引）。
- **登记**：kind=cmd+func hits=0 first_site=doc:Reference/EVAL.md in_scene=0 status=ok
- **测试**：**不在场景里调用** —— 文档记载（EVAL.md）；eratw 零调用。只在本表登记，结算时打 `[SKIP]`。

## 语义

### 文档记载（emuera.sk.doc）

- **出处**：`emuera.sk.doc` → `docs/Reference/EVAL.md`（蛇版私有（IconSK））
- **文档签名**：`string EVALS expressionString{, defaultValue}`
- **文档参数**：`string(, string)` → 返回 `string`
- **文档形态**：命令 + 式中函数（hint 原话：「命令、式中関数両方対応しています。 命令構文： ``` EVAL "LOCAL + 10" EVALS "\"文字列結果\"" ``` 式中関数構文： ``` LOCAL = EVAL("LOCAL + 10") RESULTS:0 '= EVALS("\"文字列結果\"") ``` 式内の変数は**現在この関数を実行」）

### 文档示例（sk_examples）

- `test/扩展/sk_examples/EVALS.erb`：**有**（18 行，`emuera.sk.doc` 该页 `!!! example` 块的原样落盘）—— 全文见下面「用法 → 文档示例」。

## 用法

文档给的写法（照 `emuera.sk.doc` 的示例/签名，**本移植还不能跑**：这些名字装载期就报「未识别」，照抄只会得到诊断；实现后按同样形态写断言）：

### 文档示例（emuera.sk.doc）

文档页 `!!! example` 块原样搬过来：完整的初始化 + 使用 + 收尾，比最短调用更能说明这个 API 的用法。

```erb
@SYSTEM_TITLE
    LOCAL:0 = 10
    LOCAL:1 = 20

    ; 1. 通常の数学演算
    PRINTFORML EVAL("LOCAL:0 + LOCAL:1 * 2") = {EVAL("LOCAL:0 + LOCAL:1 * 2")}

    ; 2. 三項演算子を含む複雑なロジック
    PRINTFORML EVAL("LOCAL:0 > 5 ? 100 # 50") = {EVAL("LOCAL:0 > 5 ? 100 # 50")}

    ; 3. セーフフェイル機構（スペルミスの変数名、デフォルト値 -1 を返す）
    PRINTFORML EVAL("LOOOOCAL:0 + 1", -1) = {EVAL("LOOOOCAL:0 + 1", -1)}

    ; 4. 文字列の動的評価
    LOCALS:0 = 剣士
    PRINTFORML EVALS("\"職業は: \" + LOCALS:0") = %EVALS("\"職業は: \" + LOCALS:0", "不明")%

    ONEINPUT
```

- 出处：`emuera.sk.doc` → `docs/Reference/EVAL.md` 的 example 块

## 源码实现

- 本移植（`src/eraengine`）：已实现于 `fork_sk.cpp`。通过 `ExtensionContext::evaluateExpression` 复用运行时表达式解析和求值，解析失败返回文档规定的默认字符串值。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中）。
- 文档（`emuera.sk.doc`）：有专页，**规格是齐的** —— 缺的不是语义而是实现。

```text
状态：已实现（ok）
实现位置：`src/eraengine/GameProc/fork_sk.cpp` 和 `ExtensionContext`。原样 `sk_examples` 已验证主体执行通过
```

## 备注
- eratw 真实目录**零调用** —— 它是 `emuera.sk.doc` 里与 eratw 在用名字同页、同族的成员，登记进表是为了让「SQL 族要么整族补、要么整族不补」这条判断可执行。
- 文档没写的部分（错误码、越界、重复调用）在本篇里明确标「文档没写」，不是漏抄 —— 实现前若要定这些，得自己立规矩并写进 `test/data/`。
