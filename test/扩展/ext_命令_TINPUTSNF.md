# TINPUTSNF

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口。语义只有一个事实源：
> **`emuera.sk.doc` 的 Reference 页**（权威）—— 签名/参数/返回/形态取自它；文档给了 `!!! example` 块的，示例原样落在 `sk_examples/`，用法里照抄。
> 四棵 C# 参考树里都没有实现，没有源码可对；文档与 eratw 写法真冲突的地方写在「备注」里。

- **类别**：命令
- **形态**：命令
- **归属**：基线外·来源未定（类 B；`test/data/扩展/test_cli筛查.md` §9 另归为「EM 基线但本移植缺」）
- **签名**：
  - `TINPUTSNF <限制时间ms>, <默认串>, <显示剩余时间>, <超时串>[, <鼠标标志>]`
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/TINPUTNF.md`（Emuera 基线（IconEmuera））—— 签名/参数/返回/形态以它为准。
  `test/data/{commands,functions}/` 未收录（`emuera.em` 等四棵 C# 树无实现，无源码可引）。
- **登记**：kind=cmd hits=10 first_site=ERB/魔改内容/qol/qol_MAP.ERB:54 in_scene=1 status=xfail
- **测试**：`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里调用一次（该文件由 `gen_ext_scene.py` 从 `ext_calls.tsv` 生成）；装载期诊断由 `check_ext_commands.py` 按本行结算（`[XFAIL]` / `[XPASS]`）。

## 语义

### 文档记载（emuera.sk.doc）

- **出处**：`emuera.sk.doc` → `docs/Reference/TINPUTNF.md`（Emuera 基线（IconEmuera））
- **文档签名**：`TINPUTSNF timeLimit, defaultValue(, displayTimeRemain, timeOverMessage, allowClick)`
- **文档参数**：`int, int(, int, string, int)` → 返回 `string`
- **文档形态**：仅命令（hint 原话：「命令のみ対応しています。」）

- 签名 `TINPUTSNF timeLimit, defaultValue(, displayTimeRemain, timeOverMessage, allowClick)`，
  与 `TINPUTS` 同参同返回（结果是 `RESULTS` 字符串），差别同样是 **NF = NoFocus**：不强推滚动。
  〔TINPUTNF.md〕
- 文档把它与 `TINPUTNF` 放在同一页同一条目里，形态标注也是「命令のみ対応」。〔TINPUTNF.md〕
- 图标 **IconEmuera** → Emuera 基线命令。〔TINPUTNF.md 表〕
- 文档示例的帧循环里就是 `TINPUTSNF ANIM_INTERVAL, "UPDATE", 0, ""` 配 `SELECTCASE RESULTS`。
  〔TINPUTNF.md §典型的な用途〕

### 文档示例（sk_examples）

- `test/扩展/sk_examples/TINPUTSNF.erb`：**没有** —— 文档页 `docs/Reference/TINPUTNF.md` 没有 `!!! example` 块（`extract_sk_docs.py` 提取不到示例），这一篇只剩签名与参数表，示例不编造。

## 用法

文档给的写法（照 `emuera.sk.doc` 的示例/签名，**本移植还不能跑**：这些名字装载期就报「未识别」，照抄只会得到诊断；实现后按同样形态写断言）：

### 最小调用（场景里的那一行）

`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里就是这一行，形态取自文档签名。

```erb
TINPUTSNF 0, ""
```

- 出处：`test/扩展/ext_calls.tsv`（TINPUTSNF）

### 最小调用

调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。

```erb
TINPUTSNF 2000, "UPDATE", 0, ""
IF RESULTS == "UPDATE"
	; 超时分支：查 MOUSEB() 决定下一帧
ENDIF
```

- 出处：ERB/魔改内容/qol/qol_MAP.ERB:54,56；带第 5 参见同文件 :711

### 帧循环：超时 → RESULTS=UPDATE → 查 MOUSEB 决定暂停/推进

超时不是错误，是动画时钟：`RESULTS` 等于默认串就说明这一帧到点了。

```erb
IF ANIMATERECOLOREDMAPS > 0 && !QOL_TIMESTOP_IS_ACTIVE()
	IF HOVER_PAUSE
		TINPUTSNF 2000, "UPDATE", 0, ""
	ELSE
		TINPUTSNF ANIMATERECOLOREDMAPS, "UPDATE", 0, ""
	ENDIF
ELSE
	INPUTS
ENDIF

; 悬停状态检测（仅超时时更新标志，不跳过输入处理）
IF RESULTS == "UPDATE"
	IF MOUSEB() != ""
		; 鼠标在按钮上 → 暂停动画
		HOVER_PAUSE = 1
	ELSE
		HOVER_PAUSE = 0
	ENDIF
ENDIF
```

- 出处：ERB/魔改内容/qol/qol_MAP.ERB:50-66

### 5 参数：带鼠标标志

第 5 参传 1，表示这段等待接受鼠标输入（与 `TINPUTS` 的第 5 参同位置）。

```erb
TINPUTSNF 2000, "UPDATE", 0, "", 1
```

- 出处：ERB/魔改内容/qol/qol_MAP.ERB:711

## 源码实现

- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w TINPUTSNF` 为空；装载期报「未识别的指令（语句形态）」。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中）。
- 文档（`emuera.sk.doc`）：有专页，**规格是齐的** —— 缺的不是语义而是实现。

```text
状态：未实现（xfail）
实现顺序：照文档定语义 → 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- `ANIMATERECOLOREDMAPS` 直接当时间用（帧间隔由 ERB 侧算），说明实参是普通整数表达式。
- 超时精度受 genericTimer 限制，`地图重构开发/*.md` 记了「帧同步漂移」。
- 文档图标 `IconEmuera`：**不是蛇版私有**，别按「作者自己加的」处理。
- 文档没写的部分（错误码、越界、重复调用）在本篇里明确标「文档没写」，不是漏抄 —— 实现前若要定这些，得自己立规矩并写进 `test/data/`。
