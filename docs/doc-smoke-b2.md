# 公共 DT/XML 冒烟断言（B2）

本批迁移 `test/data/doc_smoke.tsv` 中 21 条 DT 函数、18 条 XML 函数和 `DT_COLUMN_OPTIONS` 命令；各公共行直接携带第七列期望及第五列来源，不以新增矩阵行替代公共行。

- 参数形状沿用 `test/gen_doc_smoke.py` 的 `STORE_CASES`，数值列显式指定 `int32`；`DT_COLUMN_OPTIONS` 设置 `DEFAULT = 23` 后新增行并读回。
- 返回值契约核对 `emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs`；默认值语句核对 `Instraction.Child.cs:2653`。具体位置记在每行 note。
- XML 写操作以读取节点、属性或查询删除后的空结果验证；DT 导出和导入均做完整往返，保留已有 `int:37` 期望。
- 公共夹具独占 `DOC_B2_DT`、`DOC_B2_XML` 和 XML 下标 9001。每条公共行紧随一个 `B2_*_RELEASED` 断言，释放后查询不存在，避免后续行依赖前一行留下的资源。
- REF 输出使用局部 `B2_NAMES` / `B2_IDS`，行 ID 使用临时变量，避免改写已有夹具的 `STR`、`FLAG`、`LOCAL` 和系统结果数组。

本批不改变引擎、现有绿色期望或缺陷登记。验证退出状态记录在 `.goose/ralph/b2-validation-retry.status`，完整日志在 `.goose/ralph/b2-validation-retry.log`。B1 剩余项及 B3–B5 尚待后续迭代，全任务未完成。

首次验证发现命令类生成器断言读取 `RESULT`，夹具读回值放在 `CVTMP`；已在两条命令行末显式转存 `RESULT = CVTMP`，不更改期望或引擎。
