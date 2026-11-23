# BGMCONTROL

> 来源范围：本文说的是**本移植**（`src/eraengine`）的状态。语义只有一个事实源：
> **`emuera.sk.doc` 的 Reference 页**（权威）—— 签名/参数/返回/形态取自它；文档给了 `!!! example` 块的，示例原样落在 `sk_examples/`，用法里照抄。
> 四棵 C# 参考树里都没有实现，没有源码可对；文档与 eratw 写法真冲突的地方写在「备注」里。

- **类别**：命令
- **形态**：命令
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `BGMCONTROL <控制类型>`（0 暂停 / 1 继续 / 2 停止）
  - `BGMCONTROL 3, <变速倍率>[, <变速类型>]`（1 只支持 3 = 变速）
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/SOUNDCONTROL.md`（蛇版私有（IconSK））—— 签名/参数/返回/形态以它为准。
  `test/data/{commands,functions}/` 未收录（`emuera.em` 等四棵 C# 树无实现，无源码可引）。
- **登记**：kind=cmd hits=2 first_site=ERB/SHOP関連/TEST.ERB:200 in_scene=1 status=ok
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

### 文档示例（sk_examples）

- `test/扩展/sk_examples/BGMCONTROL.erb`：**有**（17 行，`emuera.sk.doc` 该页 `!!! example` 块的原样落盘）—— 全文见下面「用法 → 文档示例」。

## 用法

本移植**已实现**这个名字（核心名表 / 扩展注册表里有它），但**没写过运行期断言**；下面的写法取自 `emuera.sk.doc` 的签名与示例。要钉住行为得先写进 `test/扩展/ext_calls.tsv`、重跑 `gen_ext_scene.py`，再在场景里断言返回值。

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

- 本移植（`src/eraengine`）：**已注册**（`rg -w BGMCONTROL src/eraengine` 有登记点）；本篇不抄指令地址，语义以「文档记载」为准。
- 运行期断言：**没有**（`in_scene=0`，场景 6 里没有它的调用行）——这一篇是**语义记录**，不是行为证据。

```text
状态：已实现（ok）—— 缺的是运行期证据
补证据顺序：写进 ext_calls.tsv → 重跑 gen_ext_scene.py → 场景里断言返回值 → 出错再回来改本篇
```

## 备注
- `200` 是百分比（文档：`speed` パーセント、100=原速），不是千分比。
- 第三参数是 `preservePitch`：0=变调、1=保持音调，**省略时为 1**。
- 文档没写的部分（错误码、越界、重复调用）在本篇里明确标「文档没写」，不是漏抄 —— 实现前若要定这些，得自己立规矩并写进 `test/data/`。
