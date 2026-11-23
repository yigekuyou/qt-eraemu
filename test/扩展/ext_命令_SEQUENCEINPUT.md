# SEQUENCEINPUT

> 来源范围：本文说的是**本移植**（`src/eraengine`）的状态。语义只有一个事实源：
> **`emuera.sk.doc` 的 Reference 页**（权威）—— 签名/参数/返回/形态取自它；文档给了 `!!! example` 块的，示例原样落在 `sk_examples/`，用法里照抄。
> 四棵 C# 参考树里都没有实现，没有源码可对；文档与 eratw 写法真冲突的地方写在「备注」里。

- **类别**：命令
- **形态**：命令
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `SEQUENCEINPUT <字符串表达式>`
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/SEQUENCEINPUT.md`（蛇版私有（IconSK））—— 签名/参数/返回/形态以它为准。
  `test/data/{commands,functions}/` 未收录（`emuera.em` 等四棵 C# 树无实现，无源码可引）。
- **登记**：kind=cmd hits=2 first_site=ERB/コマンド関連/USERCOM.ERB:177 in_scene=1 status=ok
- **测试**：`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里调用一次（该文件由 `gen_ext_scene.py` 从 `ext_calls.tsv` 生成）；装载期诊断由 `check_ext_commands.py` 按本行结算（`[XFAIL]` / `[XPASS]`）。

## 语义

### 文档记载（emuera.sk.doc）

- **出处**：`emuera.sk.doc` → `docs/Reference/SEQUENCEINPUT.md`（蛇版私有（IconSK））
- **文档签名**：`int SEQUENCEINPUT inputString`
- **文档参数**：`string` → 返回 `integer`
- **文档形态**：命令 + 式中函数（hint 原话：「命令、式中関数両方対応しています。」）

- 签名 `int SEQUENCEINPUT inputString`，**返回恒为 0**：把字符串排进下一次输入等待，
  引擎到 `WaitInput` 时自己按「填框 + 回车」处理。〔SEQUENCEINPUT.md〕
- `\n` 分段：每段各对应**一次**独立的 ERB 输入等待；`\e` 被识别成 MesSkip（跳过等待）；
  FORM 解析时 `\e` 保持 `\`+`e` 两字符，专供这条路径识别。〔SEQUENCEINPUT.md〕
- `WaitInput` 与 `WaitInputNoFocus`（NF 后缀命令）**都生效**。〔SEQUENCEINPUT.md〕
- `CanRestructure=false`：不参与常量折叠（所以别指望编译期求值）。〔SEQUENCEINPUT.md §注意〕

### 文档示例（sk_examples）

- `test/扩展/sk_examples/SEQUENCEINPUT.erb`：**没有** —— 文档页 `docs/Reference/SEQUENCEINPUT.md` 没有 `!!! example` 块（`extract_sk_docs.py` 提取不到示例），这一篇只剩签名与参数表，示例不编造。

## 用法

本移植**已实现**这个名字（核心名表 / 扩展注册表里有它），但**没写过运行期断言**；下面的写法取自 `emuera.sk.doc` 的签名与示例。要钉住行为得先写进 `test/扩展/ext_calls.tsv`、重跑 `gen_ext_scene.py`，再在场景里断言返回值。

### 最小调用

调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。

```erb
SEQUENCEINPUT @"-1\n%MACRO_PRESET:MACRO_INDEX%"
```

- 出处：ERB/コマンド関連/USERCOM.ERB:177

### 一次送两条输入：先 -1 再宏预设

调用后回到主循环，下一次 `INPUT` 先拿到 `-1`（退出/返回），再拿到宏文本 —— 正好是两次输入（推定：`\n` 分隔、按序入队）。

```erb
ELSEIF 实用设置开关 && RESULT == -811 && Setting_FLAG:快速施法 && INRANGE(MACRO_INDEX, 1, 5)
	SEQUENCEINPUT @"-1\n%MACRO_PRESET:MACRO_INDEX%"
```

- 出处：ERB/コマンド関連/USERCOM.ERB:176-177

## 源码实现

- 本移植（`src/eraengine`）：**已注册**（`rg -w SEQUENCEINPUT src/eraengine` 有登记点）；本篇不抄指令地址，语义以「文档记载」为准。
- 运行期断言：**没有**（`in_scene=0`，场景 6 里没有它的调用行）——这一篇是**语义记录**，不是行为证据。

```text
状态：已实现（ok）—— 缺的是运行期证据
补证据顺序：写进 ext_calls.tsv → 重跑 gen_ext_scene.py → 场景里断言返回值 → 出错再回来改本篇
```

## 备注
- 推定：队列为空时行为、单条无 `\n` 时是否等价于一次 `INPUT`，都要实现时定。
- 文档形态是「命令 + 式中函数」，本篇按 tsv 的 `kind=cmd` 登记（场景里只调这一种形态；另一种等实现时补断言）。
- 文档没写的部分（错误码、越界、重复调用）在本篇里明确标「文档没写」，不是漏抄 —— 实现前若要定这些，得自己立规矩并写进 `test/data/`。
