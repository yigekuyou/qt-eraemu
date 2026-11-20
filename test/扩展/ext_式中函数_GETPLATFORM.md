# GETPLATFORM

> 来源范围：本文说的是**本移植**（`src/eraengine`）的状态。语义只有一个事实源：
> **`emuera.sk.doc` 的 Reference 页**（权威）—— 签名/参数/返回/形态取自它；文档给了 `!!! example` 块的，示例原样落在 `sk_examples/`，用法里照抄。
> 四棵 C# 参考树里都没有实现，没有源码可对；文档与 eratw 写法真冲突的地方写在「备注」里。

- **类别**：式中函数
- **形态**：式中函数
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `GETPLATFORM()` → 整数
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/GETPLATFORM.md`（蛇版私有（IconSK））—— 签名/参数/返回/形态以它为准。
  `test/data/{commands,functions}/` 未收录（`emuera.em` 等四棵 C# 树无实现，无源码可引）。
- **登记**：kind=func hits=1 first_site=ERB/TITLE.ERB:86 in_scene=1 status=ok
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

### 文档示例（sk_examples）

- `test/扩展/sk_examples/GETPLATFORM.erb`：**有**（8 行，`emuera.sk.doc` 该页 `!!! example` 块的原样落盘）—— 全文见下面「用法 → 文档示例」。

## 用法

本移植**已实现**这个名字（核心名表 / 扩展注册表里有它），但**没写过运行期断言**；下面的写法取自 `emuera.sk.doc` 的签名与示例。要钉住行为得先写进 `test/扩展/ext_calls.tsv`、重跑 `gen_ext_scene.py`，再在场景里断言返回值。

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

- 本移植（`src/eraengine`）：**已注册**（`rg -w GETPLATFORM src/eraengine` 有登记点）；本篇不抄指令地址，语义以「文档记载」为准。
- 运行期断言：**没有**（`in_scene=0`，场景 6 里没有它的调用行）——这一篇是**语义记录**，不是行为证据。

```text
状态：已实现（ok）—— 缺的是运行期证据
补证据顺序：写进 ext_calls.tsv → 重跑 gen_ext_scene.py → 场景里断言返回值 → 出错再回来改本篇
```

## 备注
- 编号不是位标志，是枚举（0..5），文档与调用点互不矛盾。
- 文档没写的部分（错误码、越界、重复调用）在本篇里明确标「文档没写」，不是漏抄 —— 实现前若要定这些，得自己立规矩并写进 `test/data/`。
