# GETPLATFORM

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口。语义分两层写：
> **文档记载**（`emuera.sk.doc` 的 Reference 页，权威）与**调用点观察**（`/tmp/logs/eratw-sub-modding` 的真实 ERB，说的是这个游戏怎么用）。
> 两层冲突时以文档为准，冲突本身写进「备注」—— 四棵 C# 参考树里都没有实现，所以没有源码可对，只能这样摆事实。

- **类别**：式中函数
- **形态**：式中函数
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `GETPLATFORM()` → 整数
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/GETPLATFORM.md`（蛇版私有（IconSK））—— 签名/参数/返回/形态以它为准。
  `test/data/{commands,functions}/` 未收录（`emuera.em` 等四棵 C# 树无实现，无源码可引）。
- **登记**：kind=func hits=1 first_site=ERB/TITLE.ERB:86 in_scene=1 status=xfail
- **测试**：`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里调用一次（该文件由 `gen_ext_scene.py` 从 `ext_calls.tsv` 生成）；装载期诊断由 `check_ext_commands.py` 按本行结算（`[XFAIL]` / `[XPASS]`）。

## 语义

### 文档记载（emuera.sk.doc）

- **出处**：`emuera.sk.doc` → `docs/Reference/GETPLATFORM.md`（蛇版私有（IconSK））
- **文档签名**：`int GETPLATFORM`
- **文档参数**：`なし` → 返回 `int`
- **文档形态**：仅式中函数

- 签名 `int GETPLATFORM`（无参）：返回平台号 —— `0` Windows / `1` Android / `2` iOS /
  `3` macOS / `4` Linux / `5` Unknown。〔GETPLATFORM.md〕
- `CanRestructure=true`：可以参与常量折叠（编译期就能定值）。〔GETPLATFORM.md〕
- 文档的用例是跨平台分支：移动端跳过某段处理。〔GETPLATFORM.md §ヒント〕

### 调用点观察（eratw 真实 ERB）

- 返回运行平台编号，文档给了完整表：`0` Windows / `1` Android / `2` iOS / `3` macOS /
  `4` Linux / `5` Unknown；`CanRestructure=true`（可常量折叠）。
- 唯一调用点用它二选一：`==0` 走 `TINPUTNF`，否则走 `INPUT` —— 也就是**只在 Windows
  用 TINPUTNF**（其它平台退回不带超时的 `INPUT`）。

## 用法

文档给的写法（照 `emuera.sk.doc` 的示例/签名，**本移植还不能跑**：这些名字装载期就报「未识别」，照抄只会得到诊断；实现后按同样形态写断言）：

### 最小调用（场景里的那一行）

`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里就是这一行，形态取自文档签名。

```erb
GETPLATFORM()
```

- 出处：`test/扩展/ext_calls.tsv`（GETPLATFORM）

### 最小调用

调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。

```erb
check_platform = GETPLATFORM()
IF check_platform == 0
	TINPUTNF 20000,2,0,"开始播放DEMO"
ELSE
	INPUT
ENDIF
```

- 出处：ERB/TITLE.ERB:86

### 文档示例（emuera.sk.doc）

文档页 `!!! example` 块原样搬过来：完整的初始化 + 使用 + 收尾，比最短调用更能说明这个 API 的用法。

```erb
@SYSTEM_TITLE
IF GETPLATFORM() == 0
PRINTL Windows環境です
ELSEIF GETPLATFORM() == 1
PRINTL Android環境です
ELSE
PRINTL その他の環境です
ENDIF
```

- 出处：`emuera.sk.doc` → `docs/Reference/GETPLATFORM.md` 的 example 块

### 按平台选择输入指令

唯一的调用点：平台 0 才用 `TINPUTNF`，其他平台退回普通 `INPUT`（推定：0 = 该分支针对的平台）。

```erb
check_platform = GETPLATFORM()
IF check_platform == 0
	TINPUTNF 20000,2,0,"开始播放DEMO"
ELSE
	INPUT
ENDIF
```

- 出处：ERB/TITLE.ERB:86-90

## 源码实现

- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w GETPLATFORM` 为空；装载期报「未识别的指令（场景里裸写）/ 未定义的函数（写进表达式时）」。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中）。
- 文档（`emuera.sk.doc`）：有专页，**规格是齐的** —— 缺的不是语义而是实现。

```text
状态：未实现（xfail）
实现顺序：照文档定语义 → 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- 编号不是位标志，是枚举（0..5），文档与调用点互不矛盾。
- 文档没写的部分（错误码、越界、重复调用）在本篇里明确标「文档没写」，不是漏抄 —— 实现前若要定这些，得自己立规矩并写进 `test/data/`。
