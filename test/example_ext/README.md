# test/example_ext/ —— 扩展命令的可执行回归

`test/example/` 覆盖 ERB 语言与内置命令；本目录只覆盖**引擎扩展**：EmueraEE 的扩展、
emuera.net fork（`MAP_*` / `XML_*` / `DT_*` / `ENUM*` / `SQL_*`）、以及蛇版
（eraTW 画蛇又添足）的私有命令。目录形态、编号约定、断言辅助与 `test/example/` 完全同形，
这样两边的场景都能用同一套阅读习惯和同一套闸门。

```sh
python3 test/example_ext/check_ext_commands.py --cli build/src/eraengine/test_cli
python3 test/example_ext/check_ext_commands.py --check-groups          # 只查清单（静态）
build/src/eraengine/test_cli "$PWD/test/example_ext" --script 7 --frames 0 --no-stderr-debug
ctest --test-dir build -R '^test_unified$' --output-on-failure         # 子任务 example_ext
```

## 目录

| 路径 | 作用 |
| --- | --- |
| `example_ext_groups.tsv` | 场景编号/名称/文件注册表（15 项），清单的唯一事实来源 |
| `ERB/MAIN.ERB` | 菜单与直接分派：`[0]` 顺序跑完 1..15（`EXAMPLE_EXT_ALL`），`[n]` 进 `EXAMPLE_EXT_SCENE_nn` |
| `ERB/NN_*.ERB` | 每个文件一个场景，入口函数 `EXAMPLE_EXT_SCENE_NN`，末尾 `CALL TEST_SUMMARY` 打「★ 全部断言通过」 |
| `ERB/13_SK_UPDATES.ERB` / `14_EMEE_UPDATES.ERB` | 更新记录里点名的新方法 + **反向失败语义**（文档给每个失败路径规定了 0 / -1 / -2 / RESULT:0 的 1..4，逐条断言） |
| `ERB/15_LOAD_DIAGNOSTICS.ERB` | 场景 15：**装载诊断**的夹具 —— 按 emuera.sk.doc 逐条复刻 `[parse error]` / `[parse warn]`（会中止的坏语句都放在永不调用的夹具函数里），断言只钉运行期可观察的后果（warn 行被忽略但后续行继续、坏 `#DIM` 只废自己一行）。D 段是 2026-11-23 用真实目录重收集出的根因链：**初值只认裸字面量**，连 `CONST A = B` / `1 + 2` / `1p63` 都被拒（并让 .ERH 侧中止整个装载） |
| `load_diagnostics.tsv` | 上一行的**诊断基线**：每条诊断一行，`kind` = `doc-required`（该报）/ `severity`（级别比文档低）/ `false-positive`（文档与蛇版源码规定不该报） |
| `ERB/06_ERATW_COMMANDS.ERB` | **自动生成**（`test/扩展/gen_ext_scene.py`，源 `ext_calls.tsv`），勿手改 |
| `ERB/EXT_HEADER.ERH` | 全局声明与场景共用的前置环境（`GETVAR` 示例假定的全局变量等） |
| `check_ext_commands.py` | 四道闸门：清单一致性 → 场景 → 装载诊断复现 → sk_examples 诊断复现 |
| `CSV/` | `GameBase.csv` 与 `_default.config`：只留跑场景必需的最小配置 |
| `plugins/` | XML/SQL 场景的夹具（导入/导出/自定义 schema） |
| `sav/sql/` | SQL 场景的落盘目录（运行产物，已 gitignore） |

## 闸门

`check_ext_commands.py` 依次做四件事，任一件失败即退出码非 0：

1. **清单一致性**（静态，`--check-groups` 只跑这一道）：编号 ERB 文件集合
   == 注册表；`MAIN.ERB` 菜单行 == 注册表（编号与名字逐项相同）；`CASE n` 直接
   `CALL EXAMPLE_EXT_SCENE_nn` 且顺序同注册表；每个场景文件恰好一个同号入口。
   口径与 `test_unified --check-groups` 对 `test/example` 的检查相同 —— 新增/删除
   场景却没改注册表或 `MAIN.ERB` 会在这里红，不会等到「少打一次 ALL PASS」才发现。
2. **场景**：`test_cli --script 0 --frames 0 --check` 顺序跑注册表里的 15 个场景，
   「★ 全部断言通过」必须出现 16 次（15 个场景 + `EXAMPLE_EXT_ALL` 汇总），
   且不许有 `[FAIL]` 行。
3. **装载诊断一对一复现**：本目录装载期报出的每一条 `[parse error]` / `[parse warn]`
   都要与 `load_diagnostics.tsv` 逐条对上（少=修复、多=回归、字句变=漂移）。
   夹具全在场景 15，所以这一道闸门的真正用处是**反向提醒**：`false-positive` 那 10 行
   一旦消失，说明按蛇版源码修好了，必须删行并同步
   `test/data/扩展/场景缺口_15_LOAD_DIAGNOSTICS.tsv`。
   `--check-load-diagnostics` 只跑这一道，`--bless-load-diagnostics` 按实跑重写基线。
4. **文档示例一对一复现**：`test/扩展/run_sk_examples.py --check`，195 段原样装载，
   每条诊断与基线逐条对上（少=修复、多=回归、字句变=漂移）。`--no-doc-gate` 跳过。

## 与 test/扩展/ 的分工

`test/扩展/` 是**资料**：`ext_commands.tsv`（256 个名字的登记表，`ok` / `xfail: 原因`）、
`ext_calls.tsv`（场景 6 的源）、`emuera.sk.doc/` 逐名文档、`sk_examples/` 原样示例、
`场景缺口_NN_*.tsv`（做不到的部分 + 实测诊断原文）。本目录是**可执行**的那一半：
每个场景用 `ASSERT_*` 逐条断言文档写明的行为，不假装能跑做不到的部分。

因此两边必须同步：改 `ext_calls.tsv` 要重跑 `gen_ext_scene.py`（`--check` 会比对）；
文档改动要过 `gen_ext_docs.py --check` 与 `sync_doc_rows.py --check`。