# BGMCONTROL

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口。语义分两层写：
> **文档记载**（`emuera.sk.doc` 的 Reference 页，权威）与**调用点观察**（`/tmp/logs/eratw-sub-modding` 的真实 ERB，说的是这个游戏怎么用）。
> 两层冲突时以文档为准，冲突本身写进「备注」—— 四棵 C# 参考树里都没有实现，所以没有源码可对，只能这样摆事实。

- **类别**：命令
- **形态**：命令
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `BGMCONTROL <控制类型>`（0 暂停 / 1 继续 / 2 停止）
  - `BGMCONTROL 3, <变速倍率>[, <变速类型>]`（1 只支持 3 = 变速）
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/SOUNDCONTROL.md`（蛇版私有（IconSK））—— 签名/参数/返回/形态以它为准。
  `test/data/{commands,functions}/` 未收录（`emuera.em` 等四棵 C# 树无实现，无源码可引）。
- **登记**：kind=cmd hits=1 first_site=ERB/SHOP関連/TEST.ERB:200 in_scene=1 status=xfail
- **测试**：`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里调用一次（该文件由 `gen_ext_scene.py` 从 `ext_calls.tsv` 生成）；装载期诊断由 `check_ext_commands.py` 按本行结算（`[XFAIL]` / `[XPASS]`）。

## 语义

### 文档记载（emuera.sk.doc）

- **出处**：`emuera.sk.doc` → `docs/Reference/SOUNDCONTROL.md`（蛇版私有（IconSK））
- **文档签名**：`int BGMCONTROL action {, speed, preservePitch}`
- **文档参数**：`int{, int, int}` → 返回 `int`
- **文档形态**：仅式中函数（hint 原话：「すべて式中関数として使用します。 変速機能は SoundTouch ライブラリを使用しています。」）

- 签名 `int BGMCONTROL action {, speed, preservePitch}`：`SOUNDCONTROL` 的 BGM 版
  （不带通道号，固定作用于 BGM）。〔SOUNDCONTROL.md〕
- `action`：`0` 暂停 / `1` 继续 / `2` 停止 / `3` 变速；`3` 时 `speed` 是百分比（100=原速），
  `preservePitch` 0=变调、1=保持音调，**省略时为 1**。〔SOUNDCONTROL.md §action〕
- 返回：成功 `1`，非法 `action` 时 `-2`（`SOUNDCONTROL` 才多一个非法通道的 `-1`）。〔SOUNDCONTROL.md〕
- 变速用 SoundTouch 库；`action=3` 之外多给的参数文档没说是忽略还是报错。

### 调用点观察（eratw 真实 ERB）

- 控制 BGM 通道（BGM 只有一个通道，无需通道号）。据 changelog：
  ① 参数为控制类型：0 暂停、1 继续、2 停止；
  ② 第一参数为变速操控编号（仅支持 3），第二参数倍率，第三参数变速类型；
  第三参数**存在**时音调随速度改变，不存在时音调不变。
- 返回：成功 `1`、非法 `action` 时 `-2`（文档；`SOUNDCONTROL` 才多一个非法通道的 `-1`）。
- 命令 / 行内函数两种写法均有效。

## 用法

文档给的写法（照 `emuera.sk.doc` 的示例/签名，**本移植还不能跑**：这些名字装载期就报「未识别」，照抄只会得到诊断；实现后按同样形态写断言）：

### 最小调用（场景里的那一行）

`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里就是这一行，形态取自文档签名。

```erb
BGMCONTROL 3, 200, 0
```

- 出处：`test/扩展/ext_calls.tsv`（BGMCONTROL）

### 最小调用

调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。

```erb
BGMCONTROL 3, 200, 0
; 3 = 变速，200 = 200%，第三参数给出 => 按 changelog 字面「音调随速度改变」
```

- 出处：ERB/SHOP関連/TEST.ERB:200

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

### 变速 200%，再用 GETSOUNDORBGMINFO 验证

第 4 行读到的 `speedpct` 应与设置值对应（200）；第三参数给出，按 changelog 字面「音调随速度改变」。

```erb
L_速率百分比 = GETSOUNDORBGMINFO(-1,5)
PRINTFORML AUDIO5:SPEED:APPLY speedpct={L_速率百分比}
WAIT
BGMCONTROL 3, 200, 0
L_速率百分比 = GETSOUNDORBGMINFO(-1,5)
PRINTFORML AUDIO5:SPEED:AFTER speedpct={L_速率百分比}
```

- 出处：ERB/SHOP関連/TEST.ERB:199-203

## 源码实现

- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w BGMCONTROL` 为空；装载期报「未识别的指令（语句形态）」。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中）。
- 文档（`emuera.sk.doc`）：有专页，**规格是齐的** —— 缺的不是语义而是实现。

```text
状态：未实现（xfail）
实现顺序：照文档定语义 → 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- `200` 是百分比（文档：`speed` パーセント、100=原速），不是千分比。
- 第三参数是 `preservePitch`：0=变调、1=保持音调，**省略时为 1**。
- 文档没写的部分（错误码、越界、重复调用）在本篇里明确标「文档没写」，不是漏抄 —— 实现前若要定这些，得自己立规矩并写进 `test/data/`。
