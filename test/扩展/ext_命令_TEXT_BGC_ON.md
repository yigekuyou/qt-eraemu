# TEXT_BGC_ON

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口。语义分两层写：
> **文档记载**（`emuera.sk.doc` 的 Reference 页，权威）与**调用点观察**（`/tmp/logs/eratw-sub-modding` 的真实 ERB，说的是这个游戏怎么用）。
> 两层冲突时以文档为准，冲突本身写进「备注」—— 四棵 C# 参考树里都没有实现，所以没有源码可对，只能这样摆事实。

- **类别**：命令
- **形态**：命令
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `TEXT_BGC_ON <颜色>, <不透明度>`（eratw 的 2 参写法）
  - `TEXT_BGC_ON R, G, B, Alpha%`（文档的 4 参写法）
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/TEXT_BGC.md`（蛇版私有（IconSK））—— 签名/参数/返回/形态以它为准。
  `test/data/{commands,functions}/` 未收录（`emuera.em` 等四棵 C# 树无实现，无源码可引）。
- **登记**：kind=cmd hits=3 first_site=ERB/DLC/背景图补丁/地点转换.ERB:55 in_scene=1 status=xfail
- **测试**：`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里调用一次（该文件由 `gen_ext_scene.py` 从 `ext_calls.tsv` 生成）；装载期诊断由 `check_ext_commands.py` 按本行结算（`[XFAIL]` / `[XPASS]`）。

## 语义

### 文档记载（emuera.sk.doc）

- **出处**：`emuera.sk.doc` → `docs/Reference/TEXT_BGC.md`（蛇版私有（IconSK））
- **文档签名**：`TEXT_BGC_ON R, G, B, Alpha%`
- **文档参数**：`int, int, int, int` → 返回 `void`
- **文档形态**：仅命令

- 签名 `TEXT_BGC_ON R, G, B, Alpha%`：给**其后所有行**设整行背景色；`R`/`G`/`B` 0–255，
  `Alpha%` 0–100（0 全透明、100 不透明）。〔TEXT_BGC.md〕
- 背景矩形 = 行全宽（`ClientWidth`）× 行高（`LineHeight`）；**只有该行真有文字才画**，空行不画。
  〔TEXT_BGC.md〕
- 一直生效到 `TEXT_BGC_OFF`；只能整行，span/单字背景要走 HTML 内联样式。〔TEXT_BGC.md §注意〕
- 没有 save/restore 嵌套：设新色就是覆盖旧色。〔TEXT_BGC.md §注意〕

### 调用点观察（eratw 真实 ERB）

- 打开**文本背景色**，对其后所有行生效，直到 `TEXT_BGC_OFF`；只能整行（span 级背景得走
  HTML 内联样式），且没有 save/restore 嵌套 —— 设新色就是覆盖旧色。
- 不透明度文档写的是 **0..100**（0 全透明、100 不透明），与调用点的
  `LIMIT(衬底透明度 * 10 + 1, 1, 100)` 值域一致（那是脚本自己夹在 1..100）。
- **参数个数与文档冲突**：文档是 `R, G, B, Alpha%` 四个参数，eratw 只传两个
  （`颜色整数, 不透明度`）。实现前必须定：吃 2 参（eratw 的写法）还是 4 参（文档的写法），
  或者两者都认。⚠

## 用法

文档给的写法（照 `emuera.sk.doc` 的示例/签名，**本移植还不能跑**：这些名字装载期就报「未识别」，照抄只会得到诊断；实现后按同样形态写断言）：

### 最小调用（场景里的那一行）

`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里就是这一行，形态取自文档签名。

```erb
TEXT_BGC_ON 0, 50
```

- 出处：`test/扩展/ext_calls.tsv`（TEXT_BGC_ON）

### 最小调用

调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。

```erb
TEXT_BGC_ON GET_MAP_WEATHER_BGCOLOR(), LIMIT(衬底透明度 * 10 + 1, 1, 100)
```

- 出处：ERB/DLC/背景图补丁/地点转换.ERB:55、ERB/魔改内容/QOL_IMAGE.ERB:2567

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

### 按天气色和衬底透明度打开

颜色来自 `GET_MAP_WEATHER_BGCOLOR()`，不透明度由设置项换算后 `LIMIT` 到 1..100。

```erb
IF 背景展示开关 && 高亮背景图开关
	CALL 背景展示
	TEXT_BGC_ON GET_MAP_WEATHER_BGCOLOR(), LIMIT(衬底透明度 * 10 + 1, 1, 100)
ELSE
	CALL 背景展示
ENDIF
```

- 出处：ERB/DLC/背景图补丁/地点转换.ERB:53-58

## 源码实现

- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w TEXT_BGC_ON` 为空；装载期报「未识别的指令（语句形态）」。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中）。
- 文档（`emuera.sk.doc`）：有专页，**规格是齐的** —— 缺的不是语义而是实现。

```text
状态：未实现（xfail）
实现顺序：照文档定语义 → 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- 颜色是 ARGB 还是 0xRRGGBB 无依据；`GET_MAP_WEATHER_BGCOLOR()` 的返回值范围也没文档。
- ⚠ **文档与调用点冲突**：文档的签名是 `TEXT_BGC_ON R, G, B, Alpha%`（四个参数），eratw 的全部调用点只传两个（`颜色整数, 不透明度`，如 `地点转换.ERB:55`）。要么蛇版实现的是 2 参版而文档写的是另一分支的 4 参版，要么 eratw 那几处会因参数个数不符报错 —— 实现前必须先定。
- 文档没写的部分（错误码、越界、重复调用）在本篇里明确标「文档没写」，不是漏抄 —— 实现前若要定这些，得自己立规矩并写进 `test/data/`。
