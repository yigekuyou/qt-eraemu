# UNCHECKED_ADD

> 来源范围：本文说的是**本移植**（`src/eraengine`）的状态。语义只有一个事实源：
> **`emuera.sk.doc` 的 Reference 页**（权威）—— 签名/参数/返回/形态取自它；文档给了 `!!! example` 块的，示例原样落在 `sk_examples/`，用法里照抄。
> 四棵 C# 参考树里都没有实现，没有源码可对；文档与 eratw 写法真冲突的地方写在「备注」里。

- **类别**：式中函数
- **形态**：式中函数
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `UNCHECKED_ADD(<a>, <b>)` → 整数（32 位回绕）
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/UNCHECKED.md`（蛇版私有（IconSK））—— 签名/参数/返回/形态以它为准。
  `test/data/{commands,functions}/` 未收录（`emuera.em` 等四棵 C# 树无实现，无源码可引）。
- **登记**：kind=func hits=1 first_site=ERB/COMMON.ERB:3116 in_scene=1 status=ok
- **测试**：`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里调用一次（该文件由 `gen_ext_scene.py` 从 `ext_calls.tsv` 生成）；装载期诊断由 `check_ext_commands.py` 按本行结算（`[XFAIL]` / `[XPASS]`）。

## 语义

### 文档记载（emuera.sk.doc）

- **出处**：`emuera.sk.doc` → `docs/Reference/UNCHECKED.md`（蛇版私有（IconSK））
- **文档签名**：`int UNCHECKED_ADD a, b`
- **文档参数**：`int, int` → 返回 `int`

- 签名 `int UNCHECKED_ADD a, b`：C# `unchecked` 语义的加法 —— 溢出**回绕**，不抛异常、不告警。
  〔UNCHECKED.md〕
- 背景：Skia 版把普通 `+ - *` 和一元 `-` 换成了 SafeArithmetic（溢出时告警并 clamp 到
  `Long.MaxValue` / `Long.MinValue`），所以要回绕（哈希、乱序数）就得显式走 UNCHECKED 族。
  〔UNCHECKED.md〕
- 同族 `UNCHECKED_SUB` / `UNCHECKED_MUL` / `UNCHECKED_NEG`。〔UNCHECKED.md 表〕
- 文档警告：它们**不报**溢出，别拿它当普通加法。〔UNCHECKED.md §注意〕

### 文档示例（sk_examples）

- `test/扩展/sk_examples/UNCHECKED_ADD.erb`：**有**（10 行，`emuera.sk.doc` 该页 `!!! example` 块的原样落盘）—— 全文见下面「用法 → 文档示例」。

## 用法

本移植**已实现**这个名字（核心名表 / 扩展注册表里有它），但**没写过运行期断言**；下面的写法取自 `emuera.sk.doc` 的签名与示例。要钉住行为得先写进 `test/扩展/ext_calls.tsv`、重跑 `gen_ext_scene.py`，再在场景里断言返回值。

### 最小调用（场景里的那一行）

`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里就是这一行，形态取自文档签名。

```erb
UNCHECKED_ADD(1, 2)
```

- 出处：`test/扩展/ext_calls.tsv`（UNCHECKED_ADD）

### 最小调用

调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。

```erb
L_VAL = UNCHECKED_ADD(UNCHECKED_MUL(L_VAL, UNCHECKED_ADD(UNCHECKED_MUL(UNCHECKED_MUL(L_VAL, L_VAL), 60493), 19990303)), 1376312589) & 0x7fffffff
```

- 出处：ERB/COMMON.ERB:3116

### 文档示例（emuera.sk.doc）

文档页 `!!! example` 块原样搬过来：完整的初始化 + 使用 + 收尾，比最短调用更能说明这个 API 的用法。

```erb
@SYSTEM_TITLE
    ; 通常の加算（SafeArithmetic）：オーバーフロー時はクランプ
    ; 9223372036854775807 + 1 → Long.MaxValue（クランプ、警告あり）

    ; UNCHECKED_ADD：オーバーフロー時はラップアラウンド
    ; 9223372036854775807 + 1 → -9223372036854775808（折り返し、警告なし）

    ; ハッシュ計算での使用例
    #DIM hash = 0
    hash = UNCHECKED_ADD(hash, UNCHECKED_MUL(31, someValue))
```

- 出处：`emuera.sk.doc` → `docs/Reference/UNCHECKED.md` 的 example 块

### 哈希：回绕乘加后取非负

`UNCHECKED_*` 只在这段哈希里出现；最后 `& 0x7fffffff` 把 32 位结果压成非负。

```erb
L_VAL = UNCHECKED_ADD(UNCHECKED_MUL(L_VAL, UNCHECKED_ADD(UNCHECKED_MUL(UNCHECKED_MUL(L_VAL, L_VAL), 60493), 19990303)), 1376312589) & 0x7fffffff
```

- 出处：ERB/COMMON.ERB:3116

## 源码实现

- 本移植（`src/eraengine`）：**已注册**（`rg -w UNCHECKED_ADD src/eraengine` 有登记点）；本篇不抄指令地址，语义以「文档记载」为准。
- 运行期断言：**没有**（`in_scene=0`，场景 6 里没有它的调用行）——这一篇是**语义记录**，不是行为证据。

```text
状态：已实现（ok）—— 缺的是运行期证据
补证据顺序：写进 ext_calls.tsv → 重跑 gen_ext_scene.py → 场景里断言返回值 → 出错再回来改本篇
```

## 备注
- 嵌套表达式的中间值按几位回绕，直接决定哈希结果 —— 32 位与 64 位算出来是两个不同的数，这是本族唯一必须实测的点（文档只说了「unchecked」，没说位宽）。
- ⚠ **文档与调用点冲突**：文档只说「unchecked」（并提到普通运算的边界是 `Long.Max/Min`，即 64 位），eratw 那段哈希却用 `& 0x7fffffff`、`/ 0x80000000`，只有 32 位有符号回绕才成立。位宽不定，哈希结果就不同。
- 文档没写的部分（错误码、越界、重复调用）在本篇里明确标「文档没写」，不是漏抄 —— 实现前若要定这些，得自己立规矩并写进 `test/data/`。
