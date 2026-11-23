# GETSOUNDORBGMINFO

> 来源范围：本文说的是**本移植**（`src/eraengine`）的状态。语义只有一个事实源：
> **`emuera.sk.doc` 的 Reference 页**（权威）—— 签名/参数/返回/形态取自它；文档给了 `!!! example` 块的，示例原样落在 `sk_examples/`，用法里照抄。
> 四棵 C# 参考树里都没有实现，没有源码可对；文档与 eratw 写法真冲突的地方写在「备注」里。

- **类别**：式中函数
- **形态**：式中函数
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `GETSOUNDORBGMINFO(<通道>, <信息类>)` → 整数
  - `GETSOUNDORBGMINFO(<通道>)` → 整数，同时写 `RESULT:0..4`
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/SOUNDCONTROL.md`（蛇版私有（IconSK））—— 签名/参数/返回/形态以它为准。
  `test/data/{commands,functions}/` 未收录（`emuera.em` 等四棵 C# 树无实现，无源码可引）。
- **登记**：kind=cmd+func hits=31 first_site=ERB/DLC/音乐补丁/音乐播放.ERB:469 in_scene=1 status=ok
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

### 文档示例（sk_examples）

- `test/扩展/sk_examples/GETSOUNDORBGMINFO.erb`：**有**（17 行，`emuera.sk.doc` 该页 `!!! example` 块的原样落盘）—— 全文见下面「用法 → 文档示例」。

## 用法

本移植**已实现**这个名字（核心名表 / 扩展注册表里有它），但**没写过运行期断言**；下面的写法取自 `emuera.sk.doc` 的签名与示例。要钉住行为得先写进 `test/扩展/ext_calls.tsv`、重跑 `gen_ext_scene.py`，再在场景里断言返回值。

### 最小调用（场景里的那一行）

`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里就是这一行，形态取自文档签名。

```erb
GETSOUNDORBGMINFO -1, 5
```

- 出处：`test/扩展/ext_calls.tsv`（GETSOUNDORBGMINFO）

### 最小调用

调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。

```erb
L_速率百分比 = GETSOUNDORBGMINFO(-1,5)
```

- 出处：ERB/SHOP関連/TEST.ERB:196（`BGMCONTROL` 前后各读一次速度，用于验证变速生效）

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

### 变速前后各读一次速度（验证生效）

`(-1,5)` 读 BGM 速度；`BGMCONTROL` 之后同一个读数变了，说明变速真的落到通道上。

```erb
L_总时长 = GETSOUNDORBGMINFO(-1,1)
L_当前进度 = GETSOUNDORBGMINFO(-1,2)
L_播放中 = GETSOUNDORBGMINFO(-1,3)
L_速率百分比 = GETSOUNDORBGMINFO(-1,5)
PRINTFORML AUDIO5:SPEED:PLAY dur={L_总时长} cur={L_当前进度} playing={L_播放中} speedpct={L_速率百分比}
BGMCONTROL 3, 200, 0
L_速率百分比 = GETSOUNDORBGMINFO(-1,5)
```

- 出处：ERB/SHOP関連/TEST.ERB:193-201

## 源码实现

- 本移植（`src/eraengine`）：**已注册**（`rg -w GETSOUNDORBGMINFO src/eraengine` 有登记点）；本篇不抄指令地址，语义以「文档记载」为准。
- 运行期断言：**没有**（`in_scene=0`，场景 6 里没有它的调用行）——这一篇是**语义记录**，不是行为证据。

```text
状态：已实现（ok）—— 缺的是运行期证据
补证据顺序：写进 ext_calls.tsv → 重跑 gen_ext_scene.py → 场景里断言返回值 → 出错再回来改本篇
```

## 备注
- 函数形态与语句形态都在同一行文件名下登记（tsv 的 `kind=cmd+func` 就是两侧都报过）。
- ⚠ **文档与调用点冲突**：文档说音效族「すべて式中関数として使用します」，而 eratw 的写法是语句（`GETSOUNDORBGMINFO -1, 5`，`音乐播放.ERB:469`），本移植对这两种写法**都**报过不认识（tsv 的 `kind=cmd+func` 就是这么来的）。实现时两种形态都得支持，不能只按文档做函数。
- 文档没写的部分（错误码、越界、重复调用）在本篇里明确标「文档没写」，不是漏抄 —— 实现前若要定这些，得自己立规矩并写进 `test/data/`。
