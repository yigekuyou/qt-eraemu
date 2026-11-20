# TINPUTNF

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口与真实调用点。这些名字在四棵 C# 参考树里都没有实现，语义只能取自 `test/data/扩展/` 的登记、作者 changelog 与调用点；没有依据的地方明确标「推定」。

- **类别**：命令
- **形态**：命令
- **归属**：基线外·来源未定（类 B：四棵 C# 参考树都没有，作者未声称新增）
- **签名**：
  - `TINPUTNF <限制时间ms>, <默认值>, <显示剩余时间>, <超时串>`
- **文档来源**：`test/data/commands/`、`functions/` 未收录本篇名字（`emuera.em` 参考树亦无对应实现）；依据 `test/data/扩展/空位.md`、`变化的命令与表达式.md`、`test_cli筛查.md` 与 `/tmp/logs/eratw-sub-modding` 的真实调用点。
- **登记**：kind=cmd hits=1 first_site=ERB/TITLE.ERB:88 in_scene=1 status=xfail
- **测试**：`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里调用一次；装载期诊断由 `check_ext_commands.py` 按本行结算（`[XFAIL]` / `[XPASS]`）。

## 语义
- `TINPUT` 的 NF 后缀版（默认值是整数）。参数形状与 `TINPUT` 一致：时间、超时默认值、
  是否显示剩余时间、超时串。
- 与 `TINPUTSNF` 同一个更新记录条目，NF 含义同样**无依据**。
- 调用点只有一个：标题画面按平台二选一（`GETPLATFORM()==0` 走它，否则 `INPUT`）。

## 用法

真实调用点摘录（本移植还不能执行这些名字，**不能直接跑**；实现后按同样的形态写断言）：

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

- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w TINPUTNF` 为空；装载期报「未识别的指令」。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中），无注册处与实现可引。

```text
状态：未实现（xfail）
实现顺序：先定语义（补 test/data/扩展 或 language/ 篇）→ 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- 20 秒超时、默认值 2 —— 对应标题菜单「DEMO」项（`SELECTCASE RESULT` 的 `CASE 2`）。
- 调用点与 `GETPLATFORM` 相邻：这两个名字是同一段平台适配代码引入的。
