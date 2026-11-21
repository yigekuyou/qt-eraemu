# TEXT_BGC_ON

> 来源范围：本文说的是**本移植**（`src/eraengine`）的状态。语义只有一个事实源：
> **`emuera.sk.doc` 的 Reference 页**（权威）—— 签名/参数/返回/形态取自它；文档给了 `!!! example` 块的，示例原样落在 `sk_examples/`，用法里照抄。
> 四棵 C# 参考树里都没有实现，没有源码可对；文档与 eratw 写法真冲突的地方写在「备注」里。

- **类别**：命令
- **形态**：命令
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `TEXT_BGC_ON <颜色>, <不透明度>`（eratw 的 2 参写法）
  - `TEXT_BGC_ON R, G, B, Alpha%`（文档的 4 参写法）
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/TEXT_BGC.md`（蛇版私有（IconSK））—— 签名/参数/返回/形态以它为准。
  `test/data/{commands,functions}/` 未收录（`emuera.em` 等四棵 C# 树无实现，无源码可引）。
- **登记**：kind=cmd hits=3 first_site=ERB/DLC/背景图补丁/地点转换.ERB:55 in_scene=1 status=ok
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

### 文档示例（sk_examples）

- `test/扩展/sk_examples/TEXT_BGC_ON.erb`：**有**（8 行，`emuera.sk.doc` 该页 `!!! example` 块的原样落盘）—— 全文见下面「用法 → 文档示例」。

## 用法

本移植**已实现**这个名字（核心名表 / 扩展注册表里有它），但**没写过运行期断言**；下面的写法取自 `emuera.sk.doc` 的签名与示例。要钉住行为得先写进 `test/扩展/ext_calls.tsv`、重跑 `gen_ext_scene.py`，再在场景里断言返回值。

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

- 本移植（`src/eraengine`）：**已注册**（`rg -w TEXT_BGC_ON src/eraengine` 有登记点）；本篇不抄指令地址，语义以「文档记载」为准。
- 运行期断言：**没有**（`in_scene=0`，场景 6 里没有它的调用行）——这一篇是**语义记录**，不是行为证据。

```text
状态：已实现（ok）—— 缺的是运行期证据
补证据顺序：写进 ext_calls.tsv → 重跑 gen_ext_scene.py → 场景里断言返回值 → 出错再回来改本篇
```

## 备注
- 颜色是 ARGB 还是 0xRRGGBB 无依据；`GET_MAP_WEATHER_BGCOLOR()` 的返回值范围也没文档。
- ⚠ **文档与调用点冲突**：文档的签名是 `TEXT_BGC_ON R, G, B, Alpha%`（四个参数），eratw 的全部调用点只传两个（`颜色整数, 不透明度`，如 `地点转换.ERB:55`）。要么蛇版实现的是 2 参版而文档写的是另一分支的 4 参版，要么 eratw 那几处会因参数个数不符报错 —— 实现前必须先定。
- 文档没写的部分（错误码、越界、重复调用）在本篇里明确标「文档没写」，不是漏抄 —— 实现前若要定这些，得自己立规矩并写进 `test/data/`。
