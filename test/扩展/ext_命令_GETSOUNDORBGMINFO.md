# GETSOUNDORBGMINFO

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口与真实调用点。这些名字在四棵 C# 参考树里都没有实现，语义只能取自 `test/data/扩展/` 的登记、作者 changelog 与调用点；没有依据的地方明确标「推定」。

- **类别**：命令
- **形态**：命令
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `GETSOUNDORBGMINFO <通道>, <信息类>`（语句，结果写 `RESULT:0`）
  - `GETSOUNDORBGMINFO <通道>`（语句，`RESULT:0..4` 一次写全）
- **文档来源**：`test/data/commands/`、`functions/` 未收录本篇名字（`emuera.em` 参考树亦无对应实现）；依据 `test/data/扩展/空位.md`、`变化的命令与表达式.md`、`test_cli筛查.md` 与 `/tmp/logs/eratw-sub-modding` 的真实调用点。
- **登记**：kind=cmd+func hits=31 first_site=ERB/DLC/音乐补丁/音乐播放.ERB:469 in_scene=1 status=xfail
- **测试**：`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里调用一次；装载期诊断由 `check_ext_commands.py` 按本行结算（`[XFAIL]` / `[XPASS]`）。

## 语义
- 读取 SOUND 通道或 BGM 通道的播放状态；命令 / 行内函数两种写法均有效
  （`画蛇又添足版自改emuera相关说明.txt`「GETSOUNDORBGMINFO(新增)」）。
- 第二参数 1..5：1 音频总长度、2 当前播放进度、3 是否在放、4 音量、5 速度。
  省略第二参数时 `RESULT:0..4` 依次写这五项。
- 第一参数是 SOUND 通道号；BGM 用 `-1`（推定 —— changelog 只说「第一参数读取 SOUND
  通道」，`-1` 的用法来自 `TEST.ERB` 里紧跟 `BGM_PLAY` 的调用点）。

## 用法

真实调用点摘录（本移植还不能执行这些名字，**不能直接跑**；实现后按同样的形态写断言）：

### 最小调用

调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。

```erb
GETSOUNDORBGMINFO -1,(ARG+1)

L_总时长 = GETSOUNDORBGMINFO(-1,1)
L_播放中 = GETSOUNDORBGMINFO(-1,3)
```

- 出处：ERB/DLC/音乐补丁/音乐播放.ERB:469（语句）、ERB/SHOP関連/TEST.ERB:71-73（函数）

### 语句形态 + RESULT：包成查询函数

语句形态把值写进 `RESULT`，调用点再 `RETURNF RESULT` 把它变成函数；`ARG+1` 就是信息类 1..5。BGM 用通道 `-1`，SOUND 用通道 `0`。

```erb
@BGM_PLAYING_INFO(ARG)
#FUNCTION
IF 循环模式
	GETSOUNDORBGMINFO -1,(ARG+1)
ELSE
	GETSOUNDORBGMINFO 0,(ARG+1)
ENDIF
RETURNF RESULT
```

- 出处：ERB/DLC/音乐补丁/音乐播放.ERB:464-472

## 源码实现

- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w GETSOUNDORBGMINFO` 为空；装载期报「未识别的指令」。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中），无注册处与实现可引。

```text
状态：未实现（xfail）
实现顺序：先定语义（补 test/data/扩展 或 language/ 篇）→ 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- 没在放的通道、越界通道返回什么（0 / -1）无依据；返回值的单位（毫秒?）changelog 未写。
