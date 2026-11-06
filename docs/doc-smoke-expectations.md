# 文档冒烟期望审计

## 第 2 批：不可固定期望

| 名称 | 理由分类 | 理由 |
|---|---|---|
| ENCODETOUNI（命令） | 写入外部结果数组 | 结果写入 `RESULT` 数组而不是函数返回槽；本批未添加针对 RESULT 的期望能力。 |
| MONEYSTR | 环境配置依赖 | `functions/MONEYSTR.md#语义`：金钱单位及其位置取自运行时 Config，未固定跨配置期望值。 |

本批（纯函数期望第 1 批）中环境相关、不可固定断言的条目：

| STRJOIN | skip | 前置状态依赖 | 组 35 运行证据：该条断言 `got=`、`want=a-b-c`。当前局部字符串数组未能为函数提供期望值，暂不固定返回值，待建立受控数组场景后恢复断言。依据：`functions/STRJOIN.md#语义` 规定该函数依赖数组变量及其元素。 |

| 名称 | 结论 | 理由类别 | 依据 |
|---|---|---|---|
| TOFULL | skip | 环境依赖 | `functions/TOFULL.md#语义`：转换由 .NET `StrConv` 按 `Config.Language` 区域设置执行；不同区域字符映射不可作跨环境固定期望。 |
| TOHALF | skip | 环境依赖 | `functions/TOHALF.md#语义`：转换由 .NET `StrConv` 按 `Config.Language` 区域设置执行；不同区域字符映射不可作跨环境固定期望。 |
