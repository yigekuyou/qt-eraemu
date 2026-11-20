# TEXT_BGC_OFF

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口。语义分两层写：
> **文档记载**（`emuera.sk.doc` 的 Reference 页，权威）与**调用点观察**（`/tmp/logs/eratw-sub-modding` 的真实 ERB，说的是这个游戏怎么用）。
> 两层冲突时以文档为准，冲突本身写进「备注」—— 四棵 C# 参考树里都没有实现，所以没有源码可对，只能这样摆事实。

- **类别**：命令
- **形态**：命令
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `TEXT_BGC_OFF`（裸写，无实参）
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/TEXT_BGC.md`（蛇版私有（IconSK））—— 签名/参数/返回/形态以它为准。
  `test/data/{commands,functions}/` 未收录（`emuera.em` 等四棵 C# 树无实现，无源码可引）。
- **登记**：kind=bare hits=1 first_site=ERB/魔改内容/QOL_IMAGE.ERB:2539 in_scene=0 status=xfail
- **测试**：**不在场景里调用** —— 裸写无实参 -> 装载期「无法解析的行」，写进场景会中断脚本。只在本表登记，结算时打 `[SKIP]`。

## 语义

### 文档记载（emuera.sk.doc）

- **出处**：`emuera.sk.doc` → `docs/Reference/TEXT_BGC.md`（蛇版私有（IconSK））
- **文档签名**：`TEXT_BGC_OFF`
- **文档参数**：`なし` → 返回 `void`
- **文档形态**：仅命令

- 签名 `TEXT_BGC_OFF`（无参，返回 void）：清掉 `TEXT_BGC_ON` 设的背景色，恢复透明。
  〔TEXT_BGC.md〕
- 返回 `void`：不影响 `RESULT`（文档的「戻り値」列写 `void`，不是 `なし`）。〔TEXT_BGC.md 表〕
- 没设过就 OFF 的行为文档没写（推定无副作用）。

### 调用点观察（eratw 真实 ERB）

- 关闭文本背景色（`TEXT_BGC_ON` 的反操作）；**无参数**。
- 真实目录里就是裸写一行；本移植装载期报「无法解析的行: TEXT_BGC_OFF」，
  而且这行在首屏路径上（`QOL_IMAGE.ERB:2539`）——`test_cli筛查.md` 称它「首屏杀手」。

## 用法

文档给的写法（照 `emuera.sk.doc` 的示例/签名，**本移植还不能跑**：这些名字装载期就报「未识别」，照抄只会得到诊断；实现后按同样形态写断言）：

### 最小调用

调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。

```erb
TEXT_BGC_OFF
```

- 出处：ERB/魔改内容/QOL_IMAGE.ERB:2539

### 文档示例（emuera.sk.doc）

文档页 `!!! example` 块原样搬过来：完整的初始化 + 使用 + 收尾，比最短调用更能说明这个 API 的用法。

```erb
TEXT_BGC_ON 255, 0, 0, 30
PRINTL 警告：HPが低下しています！
TEXT_BGC_OFF

TEXT_BGC_ON 0, 0, 128, 50
PRINTL この行は青い背景色がつきます
PRINTL この行も同じ背景色
TEXT_BGC_OFF
```

- 出处：`emuera.sk.doc` → `docs/Reference/TEXT_BGC.md` 的 example 块

### 每次重绘前先关掉（首屏这一行就是断点）

背景图函数开头先 `TEXT_BGC_OFF` 清掉上一次的颜色，需要时再按开关重新 `ON`。

```erb
CBGCLEAR
GDISPOSE LAST_BGI_GID
TEXT_BGC_OFF
; …重建背景图…
SIF 高亮背景图开关
	TEXT_BGC_ON GET_MAP_WEATHER_BGCOLOR(), LIMIT(衬底透明度 * 10 + 1, 1, 100)
```

- 出处：ERB/魔改内容/QOL_IMAGE.ERB:2537-2539,2566-2568

## 源码实现

- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w TEXT_BGC_OFF` 为空；装载期报「无法解析的行」。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中）。
- 文档（`emuera.sk.doc`）：有专页，**规格是齐的** —— 缺的不是语义而是实现。

```text
状态：未实现（xfail）
实现顺序：照文档定语义 → 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- 裸写被报「无法解析的行」而不是「未识别的指令」，说明解析器连语句头都没认出来；实现时要同时处理指令表与无参语句形态。
- 文档没写的部分（错误码、越界、重复调用）在本篇里明确标「文档没写」，不是漏抄 —— 实现前若要定这些，得自己立规矩并写进 `test/data/`。
