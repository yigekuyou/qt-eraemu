# SEQUENCEINPUT

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口与真实调用点。这些名字在四棵 C# 参考树里都没有实现，语义只能取自 `test/data/扩展/` 的登记、作者 changelog 与调用点；没有依据的地方明确标「推定」。

- **类别**：命令
- **形态**：命令
- **归属**：基线外·来源未定（类 B：四棵 C# 参考树都没有，作者未声称新增）
- **签名**：
  - `SEQUENCEINPUT <字符串表达式>`
- **文档来源**：`test/data/commands/`、`functions/` 未收录本篇名字（`emuera.em` 参考树亦无对应实现）；依据 `test/data/扩展/空位.md`、`变化的命令与表达式.md`、`test_cli筛查.md` 与 `/tmp/logs/eratw-sub-modding` 的真实调用点。
- **登记**：kind=cmd hits=1 first_site=ERB/コマンド関連/USERCOM.ERB:177 in_scene=1 status=xfail
- **测试**：`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里调用一次；装载期诊断由 `check_ext_commands.py` 按本行结算（`[XFAIL]` / `[XPASS]`）。

## 语义
- 一次送入**多条输入**：字符串里以 `\n` 分隔，推定按顺序进入输入队列，供后续
  `INPUT` 依次消费（唯一调用点送 `"−1"` + 一段宏预设文本，正好是两次输入）。
- 本地无文档、无 C# 源码（类 B）；`\n` 的转义与 `@"…"` 的 FORM 展开都在调用点里出现。

## 用法

真实调用点摘录（本移植还不能执行这些名字，**不能直接跑**；实现后按同样的形态写断言）：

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

- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w SEQUENCEINPUT` 为空；装载期报「未识别的指令」。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中），无注册处与实现可引。

```text
状态：未实现（xfail）
实现顺序：先定语义（补 test/data/扩展 或 language/ 篇）→ 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- 推定：队列为空时行为、单条无 `\n` 时是否等价于一次 `INPUT`，都要实现时定。
