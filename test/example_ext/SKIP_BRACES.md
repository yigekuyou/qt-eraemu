# `[SKIPSTART]`…`[SKIPEND]` 内的花括号

预处理器逐行识别 `[SKIPEND]` 等控制指令。禁用区正文只保留物理行号，跳过宏展开和续行扫描。区内的 `}` 不会触发续行告警，未配对的 `{` 也不会吞掉 `[SKIPEND]`。C# 的 `EraStreamReader.ReadEnabledLine(bool disabled)` 同样只在活动区处理续行。

[`ERB/SKIP_BRACES.ERB`](ERB/SKIP_BRACES.ERB) 覆盖两种原始故障。修复前，装载诊断多报「意外的行连接终止符 '}'」和「缺少 [SKIPEND]」，而且第二个跳过区之后的整个文件尾部都被丢弃。

- 装载诊断闸门要求该夹具零诊断。`load_diagnostics.tsv` 无需登记此文件。
- 场景 15 调用 `[SKIPEND]` 之后的 `E15_AFTER_SKIP_BRACES()`，断言它经局部常量和活动区续行计算后返回 `42`。这也验证了声明扫描和 AST 构建都能看到恢复后的代码。
- `suite_parse` 覆盖外层禁用状态恢复、宏名识别及物理行号。活动区的孤立 `}` 仍会在对应物理行给出预处理告警。
