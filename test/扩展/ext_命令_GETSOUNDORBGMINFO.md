# GETSOUNDORBGMINFO

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口。语义分两层写：
> **文档记载**（`emuera.sk.doc` 的 Reference 页，权威）与**调用点观察**（`/tmp/logs/eratw-sub-modding` 的真实 ERB，说的是这个游戏怎么用）。
> 两层冲突时以文档为准，冲突本身写进「备注」—— 四棵 C# 参考树里都没有实现，所以没有源码可对，只能这样摆事实。

- **类别**：命令
- **形态**：命令
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `GETSOUNDORBGMINFO <通道>, <信息类>`（语句，结果写 `RESULT:0`）
  - `GETSOUNDORBGMINFO <通道>`（语句，`RESULT:0..4` 一次写全）
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/SOUNDCONTROL.md`（蛇版私有（IconSK））—— 签名/参数/返回/形态以它为准。
  `test/data/{commands,functions}/` 未收录（`emuera.em` 等四棵 C# 树无实现，无源码可引）。
- **登记**：kind=cmd+func hits=31 first_site=ERB/DLC/音乐补丁/音乐播放.ERB:469 in_scene=1 status=xfail
- **测试**：`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里调用一次（该文件由 `gen_ext_scene.py` 从 `ext_calls.tsv` 生成）；装载期诊断由 `check_ext_commands.py` 按本行结算（`[XFAIL]` / `[XPASS]`）。

## 语义

### 文档记载（emuera.sk.doc）

- **出处**：`emuera.sk.doc` → `docs/Reference/SOUNDCONTROL.md`（蛇版私有（IconSK））
- **文档签名**：`int GETSOUNDORBGMINFO channelId {, infoType}`
- **文档参数**：`int{, int}` → 返回 `int`
- **文档形态**：仅式中函数（hint 原话：「すべて式中関数として使用します。 変速機能は SoundTouch ライブラリを使用しています。」）

- 签名 `int GETSOUNDORBGMINFO channelId {, infoType}`：`channelId` 0–9 是音效通道，`-1` 指 BGM。
  〔SOUNDCONTROL.md〕
- `infoType` 取值：`1` 总时长(ms) / `2` 当前位置(ms) / `3` 播放状态(`0` 暂停、`1` 在放) /
  `4` 通道音量(0–100) / `5` 播放速度(百分比，100=原速)。〔SOUNDCONTROL.md §infoType〕
- **省略 `infoType`**：`RESULT:0`–`RESULT:4` 依次写全上面 5 项，返回值 = `RESULT:0`（总时长）。
  〔SOUNDCONTROL.md〕
- 文档把这族归成「すべて式中関数として使用します」，但 eratw 的真实写法是语句
  `GETSOUNDORBGMINFO -1, 5` —— 两种形态都得认（本移植两种诊断都报过）。

### 调用点观察（eratw 真实 ERB）

- 读取 SOUND 通道或 BGM 通道的播放状态；命令 / 行内函数两种写法均有效
  （`画蛇又添足版自改emuera相关说明.txt`「GETSOUNDORBGMINFO(新增)」）。
- 第二参数 1..5：1 音频总长度、2 当前播放进度、3 是否在放、4 音量、5 速度。
  省略第二参数时 `RESULT:0..4` 依次写这五项。
- 第一参数是 SOUND 通道号 0..9；**`-1` = BGM 通道**（文档明写；changelog 只写了 SOUND，
  `-1` 这件事是文档补上的，调用点里也确实紧跟 `BGM_PLAY`）。

## 用法

文档给的写法（照 `emuera.sk.doc` 的示例/签名，**本移植还不能跑**：这些名字装载期就报「未识别」，照抄只会得到诊断；实现后按同样形态写断言）：

### 最小调用（场景里的那一行）

`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里就是这一行，形态取自文档签名。

```erb
GETSOUNDORBGMINFO -1, 5
```

- 出处：`test/扩展/ext_calls.tsv`（GETSOUNDORBGMINFO）

### 最小调用

调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。

```erb
GETSOUNDORBGMINFO -1,(ARG+1)

L_总时长 = GETSOUNDORBGMINFO(-1,1)
L_播放中 = GETSOUNDORBGMINFO(-1,3)
```

- 出处：ERB/DLC/音乐补丁/音乐播放.ERB:469（语句）、ERB/SHOP関連/TEST.ERB:71-73（函数）

### 文档示例（emuera.sk.doc）

文档页 `!!! example` 块原样搬过来：完整的初始化 + 使用 + 收尾，比最短调用更能说明这个 API 的用法。

```erb
@SYSTEM_TITLE
GETSOUNDORBGMINFO -1
PRINTFORML 総時間: {RESULT:0}ms  現在位置: {RESULT:1}ms

IF ISPLAYINGBGM
PRINTFORML BGM 再生中
BGMCONTROL 0
ENDIF

SOUNDCONTROL 0, 3, 200, 1

GETSOUNDORBGMINFO 0, 5
PRINTFORML 速度: {RESULT}%

LOCALS = ISPLAYINGSOUND()
PRINTFORML 再生中チャンネル: {LOCAL}
WAIT
```

- 出处：`emuera.sk.doc` → `docs/Reference/SOUNDCONTROL.md` 的 example 块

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

- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w GETSOUNDORBGMINFO` 为空；装载期报「未识别的指令 + 未定义的函数（两种形态都报过）」。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中）。
- 文档（`emuera.sk.doc`）：有专页，**规格是齐的** —— 缺的不是语义而是实现。

```text
状态：未实现（xfail）
实现顺序：照文档定语义 → 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- 单位与值域文档给了：时长/位置是毫秒，音量 0–100，速度是百分比（100=原速），状态 0=暂停/1=在放。没在放的通道、越界通道返回什么，文档没写。
- ⚠ **文档与调用点冲突**：文档说音效族「すべて式中関数として使用します」，而 eratw 的写法是语句（`GETSOUNDORBGMINFO -1, 5`，`音乐播放.ERB:469`），本移植对这两种写法**都**报过不认识（tsv 的 `kind=cmd+func` 就是这么来的）。实现时两种形态都得支持，不能只按文档做函数。
- 文档没写的部分（错误码、越界、重复调用）在本篇里明确标「文档没写」，不是漏抄 —— 实现前若要定这些，得自己立规矩并写进 `test/data/`。
