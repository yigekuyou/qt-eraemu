# 组 63 语言场景迁移映射

组 63 `test/example/ERB/FLOW/FACE/FACE.ERB` 保留表情业务断言 F1-F12；语言场景由 `test/data/doc_smoke.tsv` 提供，以 `test/gen_doc_smoke.py` 生成到组 35。下表按当前清单中的条目名、实际 snippet 与期望值登记；每个 language 条目均为 `call` 并带有可执行期望，生成断言的标识使用条目名。

| 原场景 | 当前清单条目 | 当前 snippet / 期望 | 语义来源 |
|---|---|---|---|
| A1 | `A1_DIMS_DEFAULT` | `CVTMP_S '= SMOKE_S:1:1` / 空串 | `test/data/language/变量.md#用户自定义变量/初始值：未写元素初始为空串` |
| A2 | `A2_MULTIDIM_WRITE_READ` | 写 `SMOKE_S:1:2 = "A2"` 后读该元素 / `A2` | `test/data/language/变量.md#用户自定义变量/私有变量：多维数组` |
| A3 | `A3_INDEX_INDEPENDENCE` | 写 `SMOKE_S:1:1 = "A3"`，读仍保持为 `A2`（由 A2 场景写入的另一位置）/ `A2` | `test/data/language/变量.md#用户自定义变量/私有变量：多维数组下标独立` |
| A4 | `A4_CONST_INDEX` | 以 `SMOKE_IDX`（值 1）写入并读回 `SMOKE_S:1:SMOKE_IDX` / `A4` | `test/data/language/变量.md#用户自定义变量/CONST（常量）与下标` |
| A5 | `A5_INDEX_EXPRESSION` | 先算 `SMOKE_I = SMOKE_IDX + 1`，以变量作下标写读 / `A5` | `test/data/language/变量.md#表达式中的变量引用补充：变量表达式下标` |
| C1 | `C1_STRING_CONCAT` | `"CC1" + "_通常"` / `CC1_通常` | `test/data/language/运算符.md#字符串运算：字符串 + 连接` |
| C2 | `C2_STRING_REPEAT` | `"ab" * 3` / `ababab` | `test/data/language/运算符.md#字符串运算：字符串 * 整数` |
| C3 | `C3_OPERATOR_PRECEDENCE` | `1 + 2 * 3` / `7` | `test/data/language/运算符.md#运算符优先级（真实值）：乘法高于加法` |
| C4 | `C4_TERNARY_OPERATOR` | `1 ? 8 # 9` / `8` | `test/data/language/运算符.md#三元运算符：条件为真分支` |
| C5 | `C5_FORM_PERCENT_EXPRESSION` | 两个二维字符串元素嵌入 `@"%...%_%...%"` / `左_右` | `test/data/language/表达式.md#FORM 语法：%字符串表达式% 嵌入` |
| D1 | `D1_FUNCTION_RETURN` | `SMOKE_DEFAULTS(5, 2)` / `7` | `test/data/language/预处理与定义.md## #FUNCTION / #FUNCTIONS（表达式内函数）：RETURNF 整数值` |
| D2 | `D2_FUNCTION_DEFAULT_ARGUMENT` | `SMOKE_DEFAULTS(5)`，默认第二参数为 7 / `12` | `test/data/language/运算符.md#自定义表达式内函数：参数默认值` |
| D3 | `D3_FUNCTION_STRING_NESTING` | `SMOKE_PICK("通常/笑い")` / `通常` | `test/data/language/运算符.md#自定义表达式内函数：#FUNCTIONS 字符串返回与字符串参数` |
| E1 | `E1_FORM_CONDITIONAL` | `@"\\@1 ? 通常 # 笑い\\@"` / `通常` | `test/data/language/表达式.md#FORM 语法：\\@ 字符串三元嵌入` |
| E2 | `E2_FORM_NESTED_CALL` | `%` 内嵌字符串变量与 `SMOKE_PICK("通常/笑い")` / `CC1_通常` | `test/data/language/表达式.md#FORM 语法：%表达式% 内嵌 #FUNCTIONS，实参含斜杠` |
| E3 | `E3_FORM_CURLY_FUNCTION` | `@"值：{SMOKE_DEFAULTS(1)}"` / `值：8` | `test/data/language/表达式.md#FORM 语法：{数值表达式} 内嵌式中函数` |
| E4 | `E4_FORM_VARIABLE` | `%SMOKE_S:1:1%_目` / `CC1_目` | `test/data/language/表达式.md#FORM 语法：变量字符串插值` |
| E5 | `E5_FORM_CURLY_LITERAL` | `@"括弧：{1 + 2}"` / `括弧：3` | `test/data/language/表达式.md#FORM 语法：{数值表达式} 与括号解析` |

**S_R 业务场景**：旧映射中的 C2-C5 曾描述 FL 的 `S_R` 随机拆串及拆出的部件组合。这不是语言层语义，已从 A-E 语言覆盖映射中移除。其拆串选择由当前 `SMOKE_PICK` helper 场景直接覆盖（D3、E2：以 `/` 分段并取指定位置）；依赖 `S_R` 的表情业务行为仍由 `FACE.ERB` 的 F 段业务断言覆盖，不把随机业务结果等同于语言断言。

A1-A5 已改为可实际执行的变量/数组场景：二维 `#DIMS` 默认值、写读、下标独立、`#DIM CONST` 下标、以及先算后用变量下标。特别是 A5 不在 snippet 中使用已知有问题的内联 `X:1:A+1` 形式。组 35 助手函数 `SMOKE_DEFAULTS` / `SMOKE_PICK` 由生成器输出；language 测试函数内的 `SMOKE_S` 等局部二维变量声明与使用场景同在生成 ERB 中。`35_DOC_SMOKE.ERH` 也由生成器维护，不能手改。
