# 文档生成闭环

文档是测试事实源：`test/data/commands/`、`functions/` 和 `language/` 中的语义、源码出处与 `erb` 示例由脚本同步到自动测试。生成物仍然禁止手改。

## 三个脚本

`gen_doc_sections.py` 只按实际存在的权威文件定位函数 Creator 的精确注册行及其实现类声明，不使用同名文本附近的固定行窗口。只有精确定位到的实现才作为源码证据；没有可定位的 C# 命令 Creator 时明确降级，文档签名也不会冒充源码返回类型。它仅替换命令 `## 结果输出`、函数 `## 返回值` 的 AUTO 块，不改人工 `## 语义`、`## 备注` 或源码伪代码。

`gen_doc_examples.py` 扫描文档中的每个 ````erb```` 块。带 `; ==> int:<value>` 或 `; ==> str:<value>` 的示例须在赋值行末标注，原块其余语句按原顺序执行，断言值写入 scratch 变量；不支持的标注形式会直接报错。没有标注的非空示例同样进入组35执行，但不作结果断言。所有块都有 `DOC_EXAMPLE` marker；空块或多条期望等无法执行结构不会静默降为候选。`--verify` 检查文档/清单/生成 ERB 同步后运行组35，并把实测信息写入 AUTO ex 区块及候选 TSV。`--check` 同样运行组35，以引擎输出的 `[FAIL] DOC_EXAMPLE_... : got=... want=...` 阻止错误期望；只做静态一致性检查不算通过。

`gen_doc_smoke.py` 以 `doc_smoke.tsv` 为唯一执行清单，生成 `test/example/ERB/35_DOC_SMOKE.ERB` 与 `.ERH`。每条文档示例使用 `DOC_EXAMPLE` marker，原有条目使用 `DOC_SMOKE` marker；`check_doc_smoke.py` 对两者使用同一套模式、变量、断言和失败计数校验。

## 工作流

```bash
python3 test/gen_doc_sections.py
python3 test/gen_doc_examples.py
python3 test/gen_doc_smoke.py
python3 test/gen_doc_sections.py --check
python3 test/gen_doc_examples.py --check
python3 test/check_doc_smoke.py
./test/run_example.sh 35
```

重复运行生成脚本应无 diff。新增一条断言时，在真实文档的 `## 用法` 中添加独立代码块和期望注释，例如：

```erb
A = ABS(-5) ; ==> int:5
```

然后运行上述流程，审阅候选与清单，最后让组 35 实际执行。命令、函数和语言特性必须使用真实名称；文档明确标注的不存在伪名不能为了提高计数而加入调用。

## 命令覆盖口径

命令类至少断言两条纯计算型命令（例如 ENCODETOUNI）；涉及存档、画面、输入等副作用的命令不为提高断言数而执行断言。

## 门禁

`gen_doc_sections.py --check` 防止返回值/结果输出 AUTO 块漂移；`gen_doc_examples.py --check` 防止已标注示例遗漏出现在清单；`check_doc_smoke.py` 防止 marker、snippet、断言类型/值和 `NONG += RESULT` 不一致。对期望值的任何修改都必须由组 35 的真实运行结果支持，不能把候选或静态生成输出报告为运行通过。
