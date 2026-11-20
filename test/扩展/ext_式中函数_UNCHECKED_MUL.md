# UNCHECKED_MUL

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口。语义分两层写：
> **文档记载**（`emuera.sk.doc` 的 Reference 页，权威）与**调用点观察**（`/tmp/logs/eratw-sub-modding` 的真实 ERB，说的是这个游戏怎么用）。
> 两层冲突时以文档为准，冲突本身写进「备注」—— 四棵 C# 参考树里都没有实现，所以没有源码可对，只能这样摆事实。

- **类别**：式中函数
- **形态**：式中函数
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `UNCHECKED_MUL(<a>, <b>)` → 整数（32 位回绕）
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/UNCHECKED.md`（蛇版私有（IconSK））—— 签名/参数/返回/形态以它为准。
  `test/data/{commands,functions}/` 未收录（`emuera.em` 等四棵 C# 树无实现，无源码可引）。
- **登记**：kind=func hits=3 first_site=ERB/COMMON.ERB:3116 in_scene=1 status=xfail
- **测试**：`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里调用一次（该文件由 `gen_ext_scene.py` 从 `ext_calls.tsv` 生成）；装载期诊断由 `check_ext_commands.py` 按本行结算（`[XFAIL]` / `[XPASS]`）。

## 语义

### 文档记载（emuera.sk.doc）

- **出处**：`emuera.sk.doc` → `docs/Reference/UNCHECKED.md`（蛇版私有（IconSK））
- **文档签名**：`int UNCHECKED_MUL a, b`
- **文档参数**：`int, int` → 返回 `int`

- 签名 `int UNCHECKED_MUL a, b`：`unchecked` 乘法，溢出回绕、无告警。〔UNCHECKED.md〕
- 文档给的典型写法是哈希累加：`hash = UNCHECKED_ADD(hash, UNCHECKED_MUL(31, someValue))`。
  〔UNCHECKED.md 例〕
- 与 `UNCHECKED_ADD` 同一族，依据同样来自「普通运算符已被 SafeArithmetic 保护」这件事。
  〔UNCHECKED.md〕

### 调用点观察（eratw 真实 ERB）

- 32 位有符号回绕乘法，与 `UNCHECKED_ADD` 同族。
- 调用点 `RETURNF UNCHECKED_MUL(L_VAL, L_SCALE) / 0x80000000`：结果按**有符号** 32 位
  解释后参与除法（否则 `/ 0x80000000` 恒为 0）。

## 用法

文档给的写法（照 `emuera.sk.doc` 的示例/签名，**本移植还不能跑**：这些名字装载期就报「未识别」，照抄只会得到诊断；实现后按同样形态写断言）：

### 最小调用（场景里的那一行）

`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里就是这一行，形态取自文档签名。

```erb
UNCHECKED_MUL(1, 2)
```

- 出处：`test/扩展/ext_calls.tsv`（UNCHECKED_MUL）

### 最小调用

调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。

```erb
RETURNF UNCHECKED_MUL(L_VAL, L_SCALE) / 0x80000000
```

- 出处：ERB/COMMON.ERB:3117；嵌套形态见 :3116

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

### 回绕乘后按有符号 32 位归一

`/ 0x80000000` 要求乘法结果按有符号 32 位解释，否则归一化会恒为 0。

```erb
RETURNF UNCHECKED_MUL(L_VAL, L_SCALE) / 0x80000000
```

- 出处：ERB/COMMON.ERB:3117

## 源码实现

- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w UNCHECKED_MUL` 为空；装载期报「未识别的指令（场景里裸写）/ 未定义的函数（写进表达式时）」。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中）。
- 文档（`emuera.sk.doc`）：有专页，**规格是齐的** —— 缺的不是语义而是实现。

```text
状态：未实现（xfail）
实现顺序：照文档定语义 → 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- 返回值是 32 位有符号还是无符号，调用点的 `& 0x7fffffff` 与 `/ 0x80000000` 组合推定前者。
- ⚠ **文档与调用点冲突**：同 `UNCHECKED_ADD`：位宽（32 vs 64）没有文档结论，调用点的取模/除法组合指向 32 位。
- 文档没写的部分（错误码、越界、重复调用）在本篇里明确标「文档没写」，不是漏抄 —— 实现前若要定这些，得自己立规矩并写进 `test/data/`。
