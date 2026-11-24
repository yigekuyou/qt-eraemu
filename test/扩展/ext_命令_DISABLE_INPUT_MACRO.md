# DISABLE_INPUT_MACRO

> 来源范围：本文说的是**本移植**（`src/eraengine`）的状态。语义只有一个事实源：
> **`emuera.sk.doc` 的 Reference 页**（权威）—— 签名/参数/返回/形态取自它；文档给了 `!!! example` 块的，示例原样落在 `sk_examples/`，用法里照抄。
> 四棵 C# 参考树里都没有实现，没有源码可对；文档与 eratw 写法真冲突的地方写在「备注」里。

- **类别**：命令
- **形态**：命令
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `DISABLE_INPUT_MACRO`（裸写，无实参）
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/DISABLE_INPUT_MACRO.md`（蛇版私有（IconSK））—— 签名/参数/返回/形态以它为准。
  `test/data/{commands,functions}/` 未收录（`emuera.em` 等四棵 C# 树无实现，无源码可引）。
- **登记**：kind=cmd hits=1 first_site=ERB/DLC/实用设置补丁/实用设置.ERB:823 in_scene=0 status=ok
- **测试**：**不在场景里调用** —— 零参命令支持裸写，写入 RESULT=0；输入宏开关由 suite_extension 验证。只在本表登记，结算时打 `[SKIP]`。

## 语义

### 文档记载（emuera.sk.doc）

- **出处**：`emuera.sk.doc` → `docs/Reference/DISABLE_INPUT_MACRO.md`（蛇版私有（IconSK））
- **文档签名**：`int DISABLE_INPUT_MACRO`
- **文档参数**：`なし` → 返回 `integer`

- 签名 `int DISABLE_INPUT_MACRO`（无参，**返回恒 0**）：关掉**所有输入**（文本框 + `SEQUENCEINPUT`）
  的宏解析 —— 输入原样当一段文本收下，`(...)` 重复、`\n` 分段、`\e` 跳过统统不做。
  〔DISABLE_INPUT_MACRO.md〕
- 默认状态是**开**（与 `PressEnterKey` 原行为一致），用 `ENABLE_INPUT_MACRO` 回到默认。
  〔DISABLE_INPUT_MACRO.md〕
- 典型用途：让玩家输入原始文本（密钥、正则、带括号的句子）而不被当宏展开。

### 文档示例（sk_examples）

- `test/扩展/sk_examples/DISABLE_INPUT_MACRO.erb`：**没有** —— 文档页 `docs/Reference/DISABLE_INPUT_MACRO.md` 没有 `!!! example` 块（`extract_sk_docs.py` 提取不到示例），这一篇只剩签名与参数表，示例不编造。

## 用法

本移植**已实现**这个名字（核心名表 / 扩展注册表里有它），但**没写过运行期断言**；下面的写法取自 `emuera.sk.doc` 的签名与示例。要钉住行为得先写进 `test/扩展/ext_calls.tsv`、重跑 `gen_ext_scene.py`，再在场景里断言返回值。

### 最小调用

调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。

```erb
DISABLE_INPUT_MACRO
```

- 出处：ERB/DLC/实用设置补丁/实用设置.ERB:823

### 把一次输入关进「不展开宏」的窗口

与 `ENABLE_INPUT_MACRO` 成对；窗口内只有 `INPUTS`，所以作用范围只有这一次输入。

```erb
PRINTL 请输入预设宏：
DISABLE_INPUT_MACRO
INPUTS
ENABLE_INPUT_MACRO
SIF RESULTS != ""
	MACRO_PRESET:预设序号 '= RESULTS
```

- 出处：ERB/DLC/实用设置补丁/实用设置.ERB:821-827

## 源码实现

- 本移植（`src/eraengine`）：**已注册**（`rg -w DISABLE_INPUT_MACRO src/eraengine` 有登记点）；本篇不抄指令地址，语义以「文档记载」为准。
- 运行期断言：**没有**（`in_scene=0`，场景 6 里没有它的调用行）——这一篇是**语义记录**，不是行为证据。

```text
状态：已实现（ok）—— 缺的是运行期证据
补证据顺序：写进 ext_calls.tsv → 重跑 gen_ext_scene.py → 场景里断言返回值 → 出错再回来改本篇
```

## 备注
- 裸写无实参，写入 `RESULT=0`。`suite_extension` 覆盖关闭宏展开后的输入。
- 文档没写的部分（错误码、越界、重复调用）在本篇里明确标「文档没写」，不是漏抄 —— 实现前若要定这些，得自己立规矩并写进 `test/data/`。
