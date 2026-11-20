# GETANIMETIMER

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口。语义分两层写：
> **文档记载**（`emuera.sk.doc` 的 Reference 页，权威）与**调用点观察**（`/tmp/logs/eratw-sub-modding` 的真实 ERB，说的是这个游戏怎么用）。
> 两层冲突时以文档为准，冲突本身写进「备注」—— 四棵 C# 参考树里都没有实现，所以没有源码可对，只能这样摆事实。

- **类别**：式中函数
- **形态**：式中函数
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `GETANIMETIMER()` → 整数
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/SETANIMETIMER.md`（蛇版私有（IconSK））—— 签名/参数/返回/形态以它为准。
  `test/data/{commands,functions}/` 未收录（`emuera.em` 等四棵 C# 树无实现，无源码可引）。
- **登记**：kind=func hits=3 first_site=ERB/キャラデータ/Chara_data_25_藍.ERB:268 in_scene=1 status=xfail
- **测试**：`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里调用一次（该文件由 `gen_ext_scene.py` 从 `ext_calls.tsv` 生成）；装载期诊断由 `check_ext_commands.py` 按本行结算（`[XFAIL]` / `[XPASS]`）。

## 语义

### 文档记载（emuera.sk.doc）

- **出处**：`emuera.sk.doc` → `docs/Reference/SETANIMETIMER.md`（蛇版私有（IconSK））
- **文档签名**：`int GETANIMETIMER`
- **文档参数**：`なし` → 返回 `int`
- **文档形态**：命令 + 式中函数（hint 原话：「`SETANIMETIMER`は命令のみ対応。`GETANIMETIMER`は命令・式中関数の両方に対応しています。」）
- **Skia 变更（类 C）**：| 項目 | EM+EE | Skia版 | |:---|:---|:---| | `SETANIMETIMER` | 式中関数（戻り値: 常に`1`） | 命令（戻り値なし） | | `GETANIMETIMER` | ❌ 存在しない | ✅ 式中関数（現在のタイマー値を返す） | EM+EEでは`SETANIMETIMER`は式中関数として実装されており、`RESULT = SETANIMETIMER(100)`のように呼び出すことができました。Skia版では命令に再実装されたため、このような使い方はコンパイルエラーになります。

- 签名 `int GETANIMETIMER`（无参）：返回**当前动画重绘间隔**，单位毫秒。〔SETANIMETIMER.md〕
- 配套的 `SETANIMETIMER time` 指定间隔：Emuera 平时在 `INPUT` 等输入等待里不重绘，设了间隔才会
  在等待期间按间隔动画；`TINPUT` 这类**带超时**的命令期间不重绘。〔SETANIMETIMER.md〕
- 不受配置「フレーム毎秒」影响，也不受 `REDRAW` 抑止影响；实际间隔会比设定略慢，所以设定值要
  比动画 `delay` 小得多。〔SETANIMETIMER.md〕
- **Skia 变更（类 C）**：`SETANIMETIMER` 在 EM+EE 里是式中関数（恒返回 1），Skia 改成命令；
  `GETANIMETIMER` 是 Skia 新加的（EM+EE 没有），命令/式中函数都能用。
  〔SETANIMETIMER.md §Skia版の変更点〕

### 调用点观察（eratw 真实 ERB）

- 读取当前的**动画重绘间隔**（毫秒），与 `SETANIMETIMER` 成对：调用点先存旧值，
  改成 `30` 让动画在 `WAIT` 期间继续跑，结束后再 `SETANIMETIMER L_TIMER` 还原。
- 单位是**毫秒**（文档），返回的就是 `SETANIMETIMER` 设的那个间隔；`SETANIMETIMER` 侧有
  完整文档（[`../../data/functions/SETANIMETIMER.md`](../../data/functions/SETANIMETIMER.md)），
  两边现在对得上。
- 文档还写了三件调用点看不出来的事：`TINPUT` 这类**带超时**的命令期间不重绘；不受配置
  「フレーム毎秒」影响；不受 `REDRAW` 抑止影响；实际间隔比设定略慢，所以设定值要比动画
  `delay` 小得多。

## 用法

文档给的写法（照 `emuera.sk.doc` 的示例/签名，**本移植还不能跑**：这些名字装载期就报「未识别」，照抄只会得到诊断；实现后按同样形态写断言）：

### 最小调用（场景里的那一行）

`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里就是这一行，形态取自文档签名。

```erb
GETANIMETIMER()
```

- 出处：`test/扩展/ext_calls.tsv`（GETANIMETIMER）

### 最小调用

调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。

```erb
L_TIMER = GETANIMETIMER()
REDRAW 0
SETANIMETIMER 30
; …动图…
SETANIMETIMER L_TIMER
```

- 出处：ERB/魔改内容/PRINT系/Toolkits.ERB:316-326、ERB/キャラデータ/Chara_data_25_藍.ERB:268

### 存旧值 → 临时改帧间隔 → 还原

动图播放期间把重绘间隔压到 30ms，播放完 `SETANIMETIMER` 回旧值；`GETANIMETIMER()` 读的就是这个间隔。

```erb
LOCAL = CURRENTREDRAW()
L_TIMER = GETANIMETIMER()
REDRAW 0
SETANIMETIMER 30
CALL PRINT_IMAGE,ARGS,1000*默认角色画像横幅/180
WAIT
CLEARLINE 10*默认角色画像横幅/180
REDRAW LOCAL
SETANIMETIMER L_TIMER
```

- 出处：ERB/魔改内容/PRINT系/Toolkits.ERB:315-326

## 源码实现

- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w GETANIMETIMER` 为空；装载期报「未识别的指令（场景里裸写）/ 未定义的函数（写进表达式时）」。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中）。
- 文档（`emuera.sk.doc`）：有专页，**规格是齐的** —— 缺的不是语义而是实现。

```text
状态：未实现（xfail）
实现顺序：照文档定语义 → 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- 未设置过时返回什么（0 / 配置默认帧间隔）无依据；返回 0 时 `SETANIMETIMER 0` 是否等于关闭也无依据。
- 文档形态是「命令 + 式中函数」，本篇按 tsv 的 `kind=func` 登记（场景里只调这一种形态；另一种等实现时补断言）。
- 文档没写的部分（错误码、越界、重复调用）在本篇里明确标「文档没写」，不是漏抄 —— 实现前若要定这些，得自己立规矩并写进 `test/data/`。
