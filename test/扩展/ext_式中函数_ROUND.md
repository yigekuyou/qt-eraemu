# ROUND

> 来源范围：本文说的是**本移植**（`src/eraengine`）的状态。语义只有一个事实源：
> **`emuera.sk.doc` 的 Reference 页**（权威）—— 签名/参数/返回/形态取自它；文档给了 `!!! example` 块的，示例原样落在 `sk_examples/`，用法里照抄。
> 四棵 C# 参考树里都没有实现，没有源码可对；文档与 eratw 写法真冲突的地方写在「备注」里。

- **类别**：式中函数
- **形态**：式中函数
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `ROUND(<值>)` → 数值
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/MATH_EXTENSION.md`（蛇版私有（IconSK））—— 签名/参数/返回/形态以它为准。
  `test/data/{commands,functions}/` 未收录（`emuera.em` 等四棵 C# 树无实现，无源码可引）。
- **登记**：kind=func hits=1 first_site=ERB/DLC/小游戏/锻税.ERB:3137 in_scene=1 status=ok
- **测试**：`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里调用一次（该文件由 `gen_ext_scene.py` 从 `ext_calls.tsv` 生成）；装载期诊断由 `check_ext_commands.py` 按本行结算（`[XFAIL]` / `[XPASS]`）。

## 语义

### 文档记载（emuera.sk.doc）

- **出处**：`emuera.sk.doc` → `docs/Reference/MATH_EXTENSION.md`（蛇版私有（IconSK））
- **文档签名**：`int/float ROUND value`
- **文档参数**：`int/float` → 返回 `int/float（同型）`
- **文档形态**：仅式中函数（hint 原话：「基本数学関数は命令・式中関数両方対応。三角関数・端数処理は式中関数のみ（式内で使用）。」）

- 签名 `int/float ROUND value`：**同名重载**，Int 进 Int 出、Float 进 Float 出（没有 F 后缀）。
  〔MATH_EXTENSION.md §端数処理〕
- 舍入规则明写 `MidpointRounding.AwayFromZero`：0.5 向**远离 0**的方向进位
  （`2.5→3`、`-2.5→-3`）。〔MATH_EXTENSION.md §端数処理〕
- 同组 `FLOOR` / `CEIL` 同型；这一组是 Skia 私有（图标 IconSK）。〔MATH_EXTENSION.md〕

### 文档示例（sk_examples）

- `test/扩展/sk_examples/ROUND.erb`：**有**（19 行，`emuera.sk.doc` 该页 `!!! example` 块的原样落盘）—— 全文见下面「用法 → 文档示例」。

## 用法

本移植**已实现**这个名字（核心名表 / 扩展注册表里有它），但**没写过运行期断言**；下面的写法取自 `emuera.sk.doc` 的签名与示例。要钉住行为得先写进 `test/扩展/ext_calls.tsv`、重跑 `gen_ext_scene.py`，再在场景里断言返回值。

### 最小调用（场景里的那一行）

`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里就是这一行，形态取自文档签名。

```erb
ROUND(1.5)
```

- 出处：`test/扩展/ext_calls.tsv`（ROUND）

### 最小调用

调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。

```erb
锻税_值_整数 = TOINT(ROUND(值))
值 = ROUND(锻税_贡品基额 * POWER(1.4, ARG - 1))
```

- 出处：ERB/DLC/小游戏/锻税.ERB:3137、:3322

### 文档示例（emuera.sk.doc）

文档页 `!!! example` 块原样搬过来：完整的初始化 + 使用 + 收尾，比最短调用更能说明这个 API 的用法。

```erb
@SYSTEM_TITLE
    ; 三角関数（ラジアン，Int引数→Int戻り値）
    PRINTFORML SIN(1) = {SIN(1)}
    PRINTFORML COS(1) = {COS(1)}

    ; Float版（Float引数→Float戻り値）
    #DIMF rad = 0.7853981633974483
    PRINTFORML SIN(rad) = {SIN(rad)}
    PRINTFORML COS(rad) = {COS(rad)}

    ; 反三角関数
    PRINTFORML ASIN(0) = {ASIN(0)}
    PRINTFORML ACOS(0) = {ACOS(0)}

    ; 端数処理
    #DIMF val = 3.7
    PRINTFORML FLOOR(val) = {FLOOR(val)}
    PRINTFORML CEIL(val) = {CEIL(val)}
    PRINTFORML ROUND(val) = {ROUND(val)}
```

- 出处：`emuera.sk.doc` → `docs/Reference/MATH_EXTENSION.md` 的 example 块

### 取整后再转 int

`ROUND` 的结果不是整数型：调用点先 `ROUND` 再 `TOINT`。

```erb
锻税_值_整数 = TOINT(ROUND(值))
值 = TOINT(ROUND(值 * 1.4))
锻税_当前_固定值 += TOINT(ROUND(值 * 1.0 * 锻税_累_损伤加值 / 100))
```

- 出处：ERB/DLC/小游戏/锻税.ERB:3137、:3250-3251

### 直接赋给浮点变量

也有一处不 `TOINT`：结果参与后续浮点运算。

```erb
值 = ROUND(锻税_贡品基额 * POWER(1.4, ARG - 1))
```

- 出处：ERB/DLC/小游戏/锻税.ERB:3322

## 源码实现

- 本移植（`src/eraengine`）：**已注册**（`rg -w ROUND src/eraengine` 有登记点）；本篇不抄指令地址，语义以「文档记载」为准。
- 运行期断言：**没有**（`in_scene=0`，场景 6 里没有它的调用行）——这一篇是**语义记录**，不是行为证据。

```text
状态：已实现（ok）—— 缺的是运行期证据
补证据顺序：写进 ext_calls.tsv → 重跑 gen_ext_scene.py → 场景里断言返回值 → 出错再回来改本篇
```

## 备注
- `test_cli筛查.md` 把它和 `UNCHECKED_*`/`GETPLATFORM` 一起归为「EM 基线但本移植缺」；但四棵 C# 参考树里都 `rg -w` 不到这个名字 —— 两种口径不一致，实现时按 Emuera 文档补。
- 文档没写的部分（错误码、越界、重复调用）在本篇里明确标「文档没写」，不是漏抄 —— 实现前若要定这些，得自己立规矩并写进 `test/data/`。
