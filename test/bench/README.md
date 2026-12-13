# ERB 性能基准

`test/bench` 是统一的脚本性能入口。测速入口与循环位于 [`ERB/bench.ERB`](ERB/bench.ERB)，函数摘要用例的跨文件被调函数位于 [`ERB/summary_callees.ERB`](ERB/summary_callees.ERB)，全局和角色数据声明位于 [`ERB/bench.ERH`](ERB/bench.ERH)。`CSV/.gitkeep` 只用于满足游戏目录结构要求。

在仓库根目录运行基准：

```sh
cmake --preset gcc-release
cmake --build --preset gcc-release --target test_cli
QT_QPA_PLATFORM=offscreen build/gcc-release/src/eraengine/test_cli \
  "$PWD/test/bench" --no-stderr-debug </dev/null
```

装载期 AST、SSA/CFG、程序分析、字符串传播、FORM 后处理和 IR lowering 使用同一份脚本负载单独采样。`--test-cli` 在 `ir-ready` 阶段退出，不进入运行期循环：

```sh
python3 test/bench_startup.py \
  build/gcc-release/src/eraengine/test_cli \
  --test-cli --game "$PWD/test/bench" --runs 7
```

输出中的 `ast-cfg` 包含 AST 后处理与 CFG 建立，`program-analysis` 对应全局/局部传播和控制流分析，`string-propagation` 与 `form-folding` 对应后续 AST/IR 重写，`ir-ready` 是可执行 IR 完成的累计时间。脚本另外报告 `program-analysis-phase`、`string-propagation-phase` 和 `ir-postprocessing-phase`，其中最后一项覆盖字符串传播结束到 IR 完成之间的 FORM 折叠与可执行 IR 后处理，结果取七次样本的中位数。

脚本覆盖原先的 C++ benchmark 负载及新增的函数摘要用例。

- `script flow` 测量分支、`SELECTCASE`、三元表达式、线性赋值和字符串拼接。
- `SSA specialization` 将最近 C++ CTest 中的执行路径嵌入 ERB 循环，测量稳定全局标量、稳定全局数组元素、动态数组别名、局部常量重写、字面量 `SELECTCASE` 和字符串内建调用。每项都校验返回值，避免优化路径被错误结果掩盖。
- `DT/XML` 测量五行数据表的 `DT_SELECT` 过滤排序、`DT_CELL_GET`、`DT_TOXML`，以及四节点 XML 的 `XML_GET_BYNAME` XPath 查询、`XML_SET_BYNAME` 多节点写回和 `XML_TOSTR` 序列化。表和文档只初始化一次，采样循环保持数据规模不变。
- `function summaries` 对应 `test_ssa_executor` 的 `checkFunctionSummaries`。两组整数调用使用相同的参数值和校验和，分别从字面量和运行时形参传值。其他用例覆盖省略实参、跨文件嵌套、字符串返回及 `REF` 写回。这组结果在打印洪泛结束后输出，可在 `test_cli` 的最终快照中看到。
- `variable storage` 测量一维、二维、三维整数变量，角色变量，浮点变量和字符串变量的 ERB 读写。
- `print` 测量 `PRINTL`、`PRINTFORML` 和 `PRINTFORMSL`。
- `SORTCHARA` 对 100、1000、4000 个角色交替执行 `FORWARD` 和 `BACK`。
- `GUI script workload` 测量原 GUI harness 使用的打印洪泛脚本。
- `generated image commands` 测量 `GCREATE`、`GCLEAR`、`SPRITECREATE` 和 `GDISPOSE`。

每个可重复采样的项目预热一次，再取七次样本的中位数。脚本会检查返回值、字符数或显示行，并在完成后输出 `ERB benchmark complete`。运行时可加 `EMUERA_STARTUP_TIMING=1` 观察装载阶段。

这些项目现在统一测量 ERB 执行路径。Qt Quick 的帧交换、线程队列、图片 provider 请求和 QImage 快照生命周期属于宿主内部观测，已经随原生 benchmark 一起移除，脚本只保留它们使用的 ERB 工作负载。
