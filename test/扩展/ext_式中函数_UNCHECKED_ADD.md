# UNCHECKED_ADD

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口。语义分两层写：
> **文档记载**（`emuera.sk.doc` 的 Reference 页，权威）与**调用点观察**（`/tmp/logs/eratw-sub-modding` 的真实 ERB，说的是这个游戏怎么用）。
> 两层冲突时以文档为准，冲突本身写进「备注」—— 四棵 C# 参考树里都没有实现，所以没有源码可对，只能这样摆事实。

- **类别**：式中函数
- **形态**：式中函数
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `UNCHECKED_ADD(<a>, <b>)` → 整数（32 位回绕）
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/UNCHECKED.md`（蛇版私有（IconSK））—— 签名/参数/返回/形态以它为准。
  `test/data/{commands,functions}/` 未收录（`emuera.em` 等四棵 C# 树无实现，无源码可引）。
- **登记**：kind=func hits=1 first_site=ERB/COMMON.ERB:3116 in_scene=1 status=xfail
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

### 调用点观察（eratw 真实 ERB）

- C# `unchecked` 语义的加法：溢出**回绕**、不抛不告警（文档）。普通 `+`/`*` 在蛇版里被
  SafeArithmetic 保护（溢出告警并 clamp 到 `Long.Max/Min`），所以要回绕才用这一族。
- ⚠ **位宽有冲突**：文档说普通运算的边界是 `Long.MaxValue`/`Long.MinValue`（即 64 位），
  而调用点那段哈希用 `& 0x7fffffff` / `/ 0x80000000`，只有 **32 位有符号回绕**才成立。
  实现前必须实测（或按 64 位实现并接受哈希结果与 eratw 不同）。
- 调用点只出现在一段哈希里：与 `UNCHECKED_MUL` 嵌套后 `& 0x7fffffff` 取非负。

## 用法

文档给的写法（照 `emuera.sk.doc` 的示例/签名，**本移植还不能跑**：这些名字装载期就报「未识别」，照抄只会得到诊断；实现后按同样形态写断言）：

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

- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w UNCHECKED_ADD` 为空；装载期报「未识别的指令（场景里裸写）/ 未定义的函数（写进表达式时）」。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中）。
- 文档（`emuera.sk.doc`）：有专页，**规格是齐的** —— 缺的不是语义而是实现。

```text
状态：未实现（xfail）
实现顺序：照文档定语义 → 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- 嵌套表达式的中间值按几位回绕，直接决定哈希结果 —— 32 位与 64 位算出来是两个不同的数，这是本族唯一必须实测的点（文档只说了「unchecked」，没说位宽）。
- ⚠ **文档与调用点冲突**：文档只说「unchecked」（并提到普通运算的边界是 `Long.Max/Min`，即 64 位），eratw 那段哈希却用 `& 0x7fffffff`、`/ 0x80000000`，只有 32 位有符号回绕才成立。位宽不定，哈希结果就不同。
- 文档没写的部分（错误码、越界、重复调用）在本篇里明确标「文档没写」，不是漏抄 —— 实现前若要定这些，得自己立规矩并写进 `test/data/`。
