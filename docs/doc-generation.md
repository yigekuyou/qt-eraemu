# 文档生成闭环

文档是测试事实源：`test/data/commands/`、`functions/` 和 `language/` 中的语义、源码出处与 `erb` 示例由脚本同步到自动测试。生成物仍然禁止手改。

## 三个脚本

`gen_doc_sections.py` 只按实际存在的权威文件定位函数 Creator 的精确注册行及其实现类声明，不使用同名文本附近的固定行窗口。只有精确定位到的实现才作为源码证据；没有可定位的 C# 命令 Creator 时明确降级，文档签名也不会冒充源码返回类型。

函数分支只读取实现类的 `GetIntValue` / `GetStrValue` 两个求值方法，先剥离 `//` 与 `/* */` 注释（保留行号）再取证据，因此注释掉的 `return null;`、`throw new CodeEE(...)` 不会成为返回值或边界证据；`UniqueRestructure` 等辅助方法也不会被当成函数边界。输出保留实际返回表达式与守卫条件，例如 `ABS` 会写出“条件 `ret == long.MinValue` 时抛 CodeEE”。守卫由逐行扫描的 if / else if / else / catch / switch 作用域得出：else 分支取前序条件的否定，switch 按 `case` 标签分派，注册实参（如 `new MatchMethod(true)`）与构造函数的字面量赋值折叠进条件；折叠为假的分支不写，折叠为真的去掉条件，无法判定的保留表达式原样并标注为条件证据。共享实现（`switch(Name)` 或构造参数分派）只列本注册名可达的分支，其余 case 不混入本函数页。注册行或实现类整段被注释时写明“当前运行时不可调用”，不再假装有返回语义。确实无法从这两个方法定位返回语句的条目会显式写“语义未知”，不用无关匹配冒充完成。

`gen_doc_examples.py` 扫描文档中的每个 ````erb```` 块。带 `; ==> int:<value>` 或 `; ==> str:<value>` 的示例须在赋值行末标注，原块其余语句按原顺序执行，断言值写入 scratch 变量；不支持的标注形式会直接报错。没有标注且自包含的示例同样进入组35执行，但不作结果断言。空块或多条期望等无法执行结构不会静默降为候选。

`--verify` 检查文档/清单/生成 ERB 同步后运行组35，并把实测信息写入 AUTO ex 区块及候选 TSV。`--check` 同样运行组35，以引擎输出的 `[FAIL] DOC_EXAMPLE_... : got=... want=...` 阻止错误期望；只做静态一致性检查不算通过。`--check` 比对 AUTO ex 区块时忽略“实测：`...`”片段（实测值由运行器校验），默认生成与 `--verify` 的结果因此不会互相覆盖。

`test/test_flow_guards.py` 是守卫扫描器的回归测试：无花括号 if/else、分支内循环、单行 lambda、`||` 与 `&&` 组合、switch case、嵌套 else 各有断言，改动扫描器后先跑它。

`gen_doc_smoke.py` 以 `doc_smoke.tsv` 为唯一执行清单，生成 `test/example/ERB/35_DOC_SMOKE.ERB` 与 `.ERH`。每条文档示例使用 `DOC_EXAMPLE` marker，原有条目使用 `DOC_SMOKE` marker；`check_doc_smoke.py` 对两者使用同一套模式、变量、断言和失败计数校验。

## 真实覆盖口径

文档里的 `erb` 块分三种状态，不能混为一谈：

1. **可执行且带期望**：进入 `doc_smoke.tsv`，组35 逐条运行并断言值；当前 74 条。
2. **可执行但无期望**：进入清单并运行，只证明“不报错”，不断言结果。
3. **非自包含**：需要交互输入、画面、存档或前置状态的片段，登记在 `test/data/doc_examples.exceptions.tsv`，**不执行**。当前 669 条。

第 3 类不是执行覆盖，只是可审计的豁免。为避免“登记后内容被悄悄改坏也没有人发现”，每条登记带内容摘要（第 4 列）：块内容变化时 `gen_doc_examples.py --check` 与 `gen_doc_exceptions.py --check` 都会失败并点名文档与块序号，必须重新审核后运行 `python3 test/gen_doc_exceptions.py` 更新登记。摘要只证明“内容没变”，不证明片段正确；要提升覆盖只能把片段改造成可独立执行，或把它做成组35 的真实场景。

## 工作流

```bash
python3 test/test_flow_guards.py
python3 test/gen_doc_sections.py
python3 test/gen_doc_examples.py
python3 test/gen_doc_smoke.py
python3 test/gen_coverage.py
python3 test/gen_doc_sections.py --check
python3 test/gen_doc_examples.py --check
python3 test/gen_doc_exceptions.py --check
python3 test/check_doc_smoke.py
python3 test/gen_coverage.py --check
./test/run_example.sh 35
```

重复运行生成脚本应无 diff。新增一条断言时，在真实文档的 `## 用法` 中添加独立代码块和期望注释，例如：

```erb
A = ABS(-5) ; ==> int:5
```

然后运行上述流程，审阅候选与清单，最后让组 35 实际执行。命令、函数和语言特性必须使用真实名称；文档明确标注的不存在伪名不能为了提高计数而加入调用。

## 命令覆盖口径

命令类只断言不依赖画面/输入/存档的纯计算型命令（例如 `ENCODETOUNI`、`CLEARBIT`、`INVERTBIT`）；涉及副作用的命令不为提高断言数而执行断言。

`OCLEARLINE`、`STRJOIN1`、`TINPUTAWAIT`、`TOOLTIP_EXTENSION` 的可执行示例为 0，原因是这几个名字不是真实命令：`STRJOIN1` 是 `STRJOIN` 的误提取、`TINPUTAWAIT` 是 `TINPUT` 与 `AWAIT` 的误连写、`TOOLTIP_EXTENSION` 是文档页面名、`OCLEARLINE` 在本仓库无注册与实现。对应真实命令分别是 `CLEARLINE`、`STRJOIN`（函数）、`TINPUT` / `AWAIT`，工具提示扩展则是一组 `TOOLTIP_*` 命令；它们的文档页已指向这些替代条目，不伪造调用。

## 门禁

`gen_doc_sections.py --check` 防止返回值/结果输出 AUTO 块漂移；`gen_doc_examples.py --check` 防止已标注示例遗漏出现在清单、也防止豁免块内容被改而不报；`gen_doc_exceptions.py --check` 防止豁免登记过期或摘要不符；`check_doc_smoke.py` 防止 marker、snippet、断言类型/值和 `NONG += RESULT` 不一致；`gen_coverage.py --check` 逐字比对磁盘上的覆盖报告。对期望值的任何修改都必须由组 35 的真实运行结果支持，不能把候选或静态生成输出报告为运行通过。
