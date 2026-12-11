# SSA IR 基准

```sh
cmake -S . -B build/ssa-bench -DCMAKE_BUILD_TYPE=Release -DEMUERA_BUILD_BENCHMARKS=ON
cmake --build build/ssa-bench --target bench_ssa_ir bench_gui_thread
./build/ssa-bench/src/eraengine/bench_ssa_ir
```

`bench_ssa_ir` 单独报告装载时间。四个运行期项目各预热一次，再取七次运行的中位数。每轮核对 `RESULT`、打印行数和文本。整数用例覆盖密集表的空槽和动态 `CASE` 的副作用。字符串用例覆盖哈希未命中后进入动态 `CASE`。`PRINT` 项计入解释器生成并发出文本信号的时间。

要测量 QML 发布与呈现，运行现有的 [`bench_gui_thread`](../../src/eraengine/test/bench_gui_thread.cpp)。它使用真实的 `ThreadedEraEngine` 和 Qt Quick。可搭配 [`run_thread_bench.py`](../../src/eraengine/test/run_thread_bench.py) 重复采样。比较变更前后时使用相同的构建选项、Qt 版本和图形后端。

优化参考 [LLVM SSA 与 φ](https://llvm.org/docs/LangRef.html)、[LLVM 变换 Pass](https://llvm.org/docs/Passes.html) 和 [Qt 对象的线程亲和性](https://doc.qt.io/qt-6/threads-qobject.html)。
