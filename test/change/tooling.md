# 移植差异 · 测试工具与覆盖记录

- [冒烟清单校正指南](tooling/GUIDE.md)
- [输入注入指南](tooling/INPUT_GUIDE.md)
- [历史覆盖快照](coverage_report.txt)（静态用例收录，不等于执行通过）
- [C# 语义手册](../data/README.md)

清单与夹具保持 `test/data/doc_smoke.tsv`、`test/data/_smoke_fix/` 路径；工具指南中的输入输出均相对仓库根。
C# 的缺失实现与 C++ 的当前实现状态必须分别判断；历史覆盖数字不是本轮测试结果。
CALLSHARP 的跳过背景见 [移植取舍](commands.md#callsharp)。

## 当前执行入口

编号和文件映射只读 `test/example_groups.tsv`：当前为32个实际编号 ERB 场景，
`MAIN.ERB` 将1～32直接分派到同号 `EXAMPLE_SCENE_NN`。场景驱动与全部断言逻辑在
`src/eraengine/test/test_unified.cpp`：它**同进程**持有 `local::test_cli` 逐场景跑引擎，
`--scene N` 单跑、默认跑完整场景加脚本闸门、`--check-groups` 查清单/菜单/直接分派。
旧的 `test/run_example.sh`、`test/example_groups.py`、`test/test_example_runner.py`
已删除；`--case`、`-2` 通道与旧编号别名仍然拒绝（并入 `runner_contract` 子任务）。
历史“组35”、`TRAIN68`、`IMAGE32`、`LOAD40`、`group=67` 等说明或输出保留为
来源记录与稳定断言标签，不代表可运行入口。

每个场景先复制完整临时游戏，普通 helper 在同一 CLI 进程执行并累计失败。
`MIGRATED_CONTRACTS.ERB`、`MUTABILITY.ERB/.ERH` 承接迁移后的脚本行为断言。
BEGIN/THROW/DOTRAIN/退出重启等终止契约按具名函数另建临时夹具，
由 `run_example_contracts.py` 检查预期标题、错误或重启；文档隔离与交互契约随所属场景运行。
存档、图片与配置修改都留在临时副本。

CTest 只保留一个条目 `test_unified`（LABEL `示例脚本`）：32个场景、注册表检查、
运行器协议与文档/夹具闸门都在里面，细分见 `test_unified --list`。全套运行命令为
`ctest --test-dir build -R '^test_unified$' --output-on-failure`。

C++ 独立目标 `test_train_reset`、`test_variable_mutability` 撤除；训练复位与可变性
分别进入场景27、1，可变性的存储接口交叉检查并入 `test_variable_storage_matrix`。
`test_print_whitespace` 的 AST 检查并入 `test_print_template`，无有效断言的
`test_execution_engine` 演示目标删除。AST、存储身份、二进制格式和失败原子性等
只能由底层直接检查的断言继续留在 C++。
