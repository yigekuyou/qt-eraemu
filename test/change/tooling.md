# 移植差异 · 测试工具与覆盖记录

- [冒烟清单校正指南](tooling/GUIDE.md)
- [输入注入指南](tooling/INPUT_GUIDE.md)
- [历史覆盖快照](coverage_report.txt)（静态用例收录，不等于执行通过）
- [C# 语义手册](../data/README.md)

清单与夹具保持 `test/data/doc_smoke.tsv`、`test/data/_smoke_fix/` 路径；工具指南中的输入输出均相对仓库根。
C# 的缺失实现与 C++ 的当前实现状态必须分别判断；历史覆盖数字不是本轮测试结果。
CALLSHARP 的跳过背景见 [移植取舍](commands.md#callsharp)。

## 未确证名字的测试推测

从 [OCLEARLINE](../data/commands/OCLEARLINE.md) 迁入：旧文按
旧显示夹具（现并入 `test/example/ERB/12_PRINT.ERB`）和 `doc_smoke.tsv` 推测签名为
`OCLEARLINE <行数>`，示例 `OCLEARLINE 1`，把效果猜作“删除已显示行”，
进一步猜测作用于 EM 分栏/覆盖显示。即使测试仅验证执行不报错，也不能推出这些原版语义。
这些都是待证的本地测试假设，不能作为兼容标准。

从 [LCSVISASSI](../data/commands/LCSVISASSI.md) 迁入：原记录称“组35”（现为场景21，
`test/example/ERB/21_DOC_SMOKE.ERB`）只以裸名字造桩，未提供参数与语义。
名字出现在覆盖清单不等于 C# 实现或真实游戏用例存在。

## 当前执行入口

编号和文件映射只读 `test/example_groups.tsv`：当前为30个实际编号 ERB 场景，
`MAIN.ERB` 将1～30直接分派到同号 `EXAMPLE_SCENE_NN`。运行
`bash test/run_example.sh N` 选择场景；默认、`0` 或 `--all` 都执行完整30场景。
旧场景入口、`--case`、`-2` 通道与旧编号别名已经移除。
历史“组35”、`TRAIN68`、`IMAGE32`、`LOAD40`、`group=67` 等说明或输出保留为
来源记录与稳定断言标签，不代表可运行入口。

每个场景先复制完整临时游戏，普通 helper 在同一 CLI 进程执行并累计失败。
`MIGRATED_CONTRACTS.ERB`、`MUTABILITY.ERB/.ERH` 承接迁移后的脚本行为断言。
BEGIN/THROW/DOTRAIN/退出重启等终止契约按具名函数另建临时夹具，
由 `run_example_contracts.py` 检查预期标题、错误或重启；文档隔离与交互契约随所属场景运行。
存档、图片与配置修改都留在临时副本。

CTest 保留 `test_example_1`～`test_example_30`、`test_example_runner` 和
`test_erb_fixture_roles`；注册表检查合入 runner，不再单列 `test_example_groups`，
也不注册重复全量的 `test_example_0`。全套场景运行命令为
`ctest --test-dir build -L '^example$' --output-on-failure`。

C++ 独立目标 `test_train_reset`、`test_variable_mutability` 撤除；训练复位与可变性
分别进入场景27、1，可变性的存储接口交叉检查并入 `test_variable_storage_matrix`。
`test_print_whitespace` 的 AST 检查并入 `test_print_template`，无有效断言的
`test_execution_engine` 演示目标删除。AST、存储身份、二进制格式和失败原子性等
只能由底层直接检查的断言继续留在 C++。
