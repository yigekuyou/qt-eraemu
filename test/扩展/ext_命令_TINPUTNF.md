# TINPUTNF

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口。语义分两层写：
> **文档记载**（`emuera.sk.doc` 的 Reference 页，权威）与**调用点观察**（`/tmp/logs/eratw-sub-modding` 的真实 ERB，说的是这个游戏怎么用）。
> 两层冲突时以文档为准，冲突本身写进「备注」—— 四棵 C# 参考树里都没有实现，所以没有源码可对，只能这样摆事实。

- **类别**：命令
- **形态**：命令
- **归属**：基线外·来源未定（类 B；`test/data/扩展/test_cli筛查.md` §9 另归为「EM 基线但本移植缺」）
- **签名**：
  - `TINPUTNF <限制时间ms>, <默认值>, <显示剩余时间>, <超时串>`
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/TINPUTNF.md`（Emuera 基线（IconEmuera））—— 签名/参数/返回/形态以它为准。
  `test/data/{commands,functions}/` 未收录（`emuera.em` 等四棵 C# 树无实现，无源码可引）。
- **登记**：kind=cmd hits=1 first_site=ERB/TITLE.ERB:88 in_scene=1 status=xfail
- **测试**：`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里调用一次（该文件由 `gen_ext_scene.py` 从 `ext_calls.tsv` 生成）；装载期诊断由 `check_ext_commands.py` 按本行结算（`[XFAIL]` / `[XPASS]`）。

## 语义

### 文档记载（emuera.sk.doc）

- **出处**：`emuera.sk.doc` → `docs/Reference/TINPUTNF.md`（Emuera 基线（IconEmuera））
- **文档签名**：`TINPUTNF timeLimit, defaultValue(, displayTimeRemain, timeOverMessage, allowClick)`
- **文档参数**：`int, int(, int, string, int)` → 返回 `int`
- **文档形态**：仅命令（hint 原话：「命令のみ対応しています。」）

- 签名 `TINPUTNF timeLimit, defaultValue(, displayTimeRemain, timeOverMessage, allowClick)`，
  与 `TINPUT` **同参同返回**；唯一差别是 **NF = NoFocus**：进 `WaitInputNoFocus`，不做文本框
  位置对齐，所以**不强推滚动**，玩家可以自由回看历史输出。〔TINPUTNF.md〕
- 保留 `TINPUT` 的超时机制、按钮高亮与 tooltip、原生输入管线。〔TINPUTNF.md〕
- 文档明确「命令のみ対応」—— 不能当式中函数用。〔TINPUTNF.md §ヒント〕
- 文档图标是 **IconEmuera**：这是 **Emuera 基线命令**，不是蛇版私有；本移植缺它是基线缺口。
  〔TINPUTNF.md 表〕
- 典型用途：动态地图动画、实时标题画面 —— 每帧刷新但不要抢滚动位置。〔TINPUTNF.md §典型的な用途〕

### 调用点观察（eratw 真实 ERB）

- `TINPUT` 的 NF 后缀版（默认值是整数）。参数形状与 `TINPUT` 一致：时间、超时默认值、
  是否显示剩余时间、超时串。
- **NF = NoFocus**（文档）：与 `TINPUT` 同参同返回，只是不强推滚动；文档明确「命令のみ対応」。
- 调用点只有一个：标题画面按平台二选一（`GETPLATFORM()==0` 走它，否则 `INPUT`）。

## 用法

文档给的写法（照 `emuera.sk.doc` 的示例/签名，**本移植还不能跑**：这些名字装载期就报「未识别」，照抄只会得到诊断；实现后按同样形态写断言）：

### 最小调用（场景里的那一行）

`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里就是这一行，形态取自文档签名。

```erb
TINPUTNF 0, 0
```

- 出处：`test/扩展/ext_calls.tsv`（TINPUTNF）

### 最小调用

调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。

```erb
IF GETPLATFORM() == 0
	TINPUTNF 20000,2,0,"开始播放DEMO"
ELSE
	INPUT
ENDIF
```

- 出处：ERB/TITLE.ERB:86-90

### 标题画面按平台二选一

`GETPLATFORM()==0` 走 20 秒超时的数值输入（默认值 2 = 菜单「DEMO」），否则普通 `INPUT`。

```erb
check_platform = GETPLATFORM()
IF check_platform == 0
	TINPUTNF 20000,2,0,"开始播放DEMO"
ELSE
	INPUT
ENDIF
SELECTCASE RESULT
	CASE 0
		; 继续游戏
	CASE 2
		CALL BADAPPLE
ENDSELECT
```

- 出处：ERB/TITLE.ERB:86-92

## 源码实现

- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w TINPUTNF` 为空；装载期报「未识别的指令（语句形态）」。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中）。
- 文档（`emuera.sk.doc`）：有专页，**规格是齐的** —— 缺的不是语义而是实现。

```text
状态：未实现（xfail）
实现顺序：照文档定语义 → 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- 20 秒超时、默认值 2 —— 对应标题菜单「DEMO」项（`SELECTCASE RESULT` 的 `CASE 2`）。
- 调用点与 `GETPLATFORM` 相邻：这两个名字是同一段平台适配代码引入的。
- 文档图标 `IconEmuera`：**不是蛇版私有**，别按「作者自己加的」处理。
- 文档没写的部分（错误码、越界、重复调用）在本篇里明确标「文档没写」，不是漏抄 —— 实现前若要定这些，得自己立规矩并写进 `test/data/`。
