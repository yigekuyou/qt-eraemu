# TEXT_BGC_OFF

> 来源范围：本文说的是**本移植**（`src/eraengine`）的状态。语义只有一个事实源：
> **`emuera.sk.doc` 的 Reference 页**（权威）—— 签名/参数/返回/形态取自它；文档给了 `!!! example` 块的，示例原样落在 `sk_examples/`，用法里照抄。
> 四棵 C# 参考树里都没有实现，没有源码可对；文档与 eratw 写法真冲突的地方写在「备注」里。

- **类别**：命令
- **形态**：命令
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `TEXT_BGC_OFF`（裸写，无实参）
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/TEXT_BGC.md`（蛇版私有（IconSK））—— 签名/参数/返回/形态以它为准。
  `test/data/{commands,functions}/` 未收录（`emuera.em` 等四棵 C# 树无实现，无源码可引）。
- **登记**：kind=bare hits=1 first_site=ERB/魔改内容/QOL_IMAGE.ERB:2539 in_scene=0 status=ok
- **测试**：**不在场景里调用** —— 脚本里调不到。只在本表登记，结算时打 `[SKIP]`。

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

### 文档示例（sk_examples）

- `test/扩展/sk_examples/TEXT_BGC_OFF.erb`：**有**（8 行，`emuera.sk.doc` 该页 `!!! example` 块的原样落盘）—— 全文见下面「用法 → 文档示例」。

## 用法

本移植**已实现**这个名字（核心名表 / 扩展注册表里有它），但**没写过运行期断言**；下面的写法取自 `emuera.sk.doc` 的签名与示例。要钉住行为得先写进 `test/扩展/ext_calls.tsv`、重跑 `gen_ext_scene.py`，再在场景里断言返回值。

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

- 本移植（`src/eraengine`）：**已注册**（`rg -w TEXT_BGC_OFF src/eraengine` 有登记点）；本篇不抄指令地址，语义以「文档记载」为准。
- 运行期断言：**没有**（`in_scene=0`，场景 6 里没有它的调用行）——这一篇是**语义记录**，不是行为证据。

```text
状态：已实现（ok）—— 缺的是运行期证据
补证据顺序：写进 ext_calls.tsv → 重跑 gen_ext_scene.py → 场景里断言返回值 → 出错再回来改本篇
```

## 备注
- 裸写被报「无法解析的行」而不是「未识别的指令」，说明解析器连语句头都没认出来；实现时要同时处理指令表与无参语句形态。
- 文档没写的部分（错误码、越界、重复调用）在本篇里明确标「文档没写」，不是漏抄 —— 实现前若要定这些，得自己立规矩并写进 `test/data/`。
