# 组 63 语言场景迁移映射

组 63 `test/example/ERB/FLOW/FACE/FACE.ERB` 只保留 F1-F12 的表情业务断言。原来的 A-E 语言语义场景迁移到 `test/data/doc_smoke.tsv`，由 `test/gen_doc_smoke.py` 生成到组 35；每条均带 `expected`，生成物中的断言消息使用同名条目。

| 原组 63 场景 | 清单条目 | 断言内容 | 事实来源 |
|---|---|---|---|
| A1 | `A1_DIMS_DEFAULT` | 未初始化字符串变量为空串 | `test/data/language/变量.md` |
| A2 | `A2_MULTIDIM_WRITE_READ` | 多维数组写入后读回 7 | `test/data/language/变量.md` |
| A3 | `A3_INDEX_INDEPENDENCE` | 不同下标相互独立，未写位置为 0 | `test/data/language/变量.md` |
| A4 | `A4_CONST_INDEX` | 常量下标读回 2 | `test/data/language/变量.md` |
| A5 | `A5_INDEX_EXPRESSION` | 表达式下标求值后读回 1 | `test/data/language/变量.md` |
| C1 | `C1_STRING_CONCAT` | 字符串连接得到 `CC1_目_0_通常` | `test/data/language/运算符.md` |
| C2 | `C2_STRING_EQUALITY` | 相等比较真值为 1 | `test/data/language/运算符.md` |
| C3 | `C3_OPERATOR_PRECEDENCE` | 乘法优先于加法，结果为 7 | `test/data/language/运算符.md` |
| C4 | `C4_COMPARISON_PRECEDENCE` | 比较与相等组合结果为 1 | `test/data/language/运算符.md` |
| C5 | `C5_FORM_VARIABLE` | FORM 文本插入变量得到 `7` | `test/data/language/表达式.md` |
| D1 | `D1_FUNCTION_RETURN` | `ABS(-5)` 返回 5 | `test/data/language/表达式.md` |
| D2 | `D2_FUNCTION_ARGUMENT` | `MAX(1, 2)` 返回 2 | `test/data/language/表达式.md` |
| D3 | `D3_FUNCTION_NESTING` | 嵌套函数返回 2 | `test/data/language/表达式.md` |
| E1 | `E1_FORM_LITERAL` | FORM 字面量得到 `通常` | `test/data/language/表达式.md` |
| E2 | `E2_FORM_VARIABLE` | FORM 变量插值得到 `7` | `test/data/language/表达式.md` |
| E3 | `E3_FORM_FUNCTION` | FORM 函数插值得到 `2` | `test/data/language/表达式.md` |
| E4 | `E4_FORM_PRECOMPUTED` | FORM 预计算变量拼接得到 `CC1_目` | `test/data/language/表达式.md` |
| E5 | `E5_FORM_PARENS` | FORM 文本保留括号，得到 `閉じ(緩)` | `test/data/language/表达式.md` |

组 63 的 F1-F12 仍是业务断言，负责情绪到部件的映射、叠加层后处理、字典覆盖和业务画面分支；它们不再作为语言覆盖的事实来源。组 35 的 `; SOURCE` 标记和本表共同提供迁移审计入口。
