# 已知缺陷：`[SKIPSTART]`…`[SKIPEND]` 里的花括号被当成行连接（未修）

对应夹具：[`ERB/SKIP_BRACES.ERB`](ERB/SKIP_BRACES.ERB)。本文只记录缺陷现状，不写期望行为。

外部真实语料（一份作品脚本，`[SKIPSTART]` 在第 7 行、`[SKIPEND]` 在第 101 行）装载时报

```
[parse warn] …:90: 意外的行连接终止符 '}'
```

这个 `}` 落在跳过区**里面**，并不需要“闭合”。C# 的 `EraStreamReader.ReadEnabledLine(bool disabled)`
只在 `!disabled` 时解析 `{`/`}`（`emuera.sk/Emuera/Runtime/Utils/EraStreamReader.cs:130-136`）：
跳过区的行原样返回，`ErbLoader` 再整行丢弃，既不抛 `UnexpectedContinuationEnd`，也不做续行。

本移植 `Content/erb_preprocessor.cpp:567-604` 先按行连接处理 `{`/`}`、后判 `pp.disabled`，于是：

- 跳过区里孤立的 `}` 报假告警 —— 就是上面那行；
- `{` 会把后面的 `[SKIPEND]` 一起吞进续行，`pp.disabled` 再也回不来：跳过区直到文件尾都不结束，
  `fileEnd` 再报一条「缺少 [SKIPEND]」，**整份文件剩余部分被静默丢弃**（实测
  `[SKIPSTART]` / `{` / `[SKIPEND]` / `}` 之后连 `@SYSTEM_TITLE` 都不会执行）。

## 测试口径：直接报错，不钉基线

`ERB/SKIP_BRACES.ERB` 的两个最小复现**不写进 `load_diagnostics.tsv`**。闸门按“多一条=回归”
直接列出：

```
多 1 条装载诊断 SKIP_BRACES.ERB:28:0 [warn] 意外的行连接终止符 '}'
多 1 条装载诊断 SKIP_BRACES.ERB:37:0 [warn] 缺少 [SKIPEND]
```

`check_ext_commands.py --check-load-diagnostics` 因此判红 —— 这是缺陷现状，**不打算用
`kind=false-positive` 的基线行抵消**，也不要求 python 闸门在这条夹具上通过。

修好（把花括号解析放进 `if (!pp.disabled)`，与 C# 同序）之后：上面两条消失，
`SKIP_BRACES.ERB:37` 的 `CLEAR` 会多出一条「未识别的指令: CLEAR」，届时再按闸门提示补/删基线。

活动代码（不在跳过区）里的孤立 `}` 仍按本移植的容错口径报 `preprocess` 级 warn 并置空该行
（C# 对活动代码抛 `CodeEE`，`ErbLoader.loadErb` 不捕获，冒到 `Load` 的总 catch 后整份装载失败）；
`load_diagnostics.tsv` 的 `15_LOAD_DIAGNOSTICS.ERB:330/336` 两行钉的是这类活动代码行。