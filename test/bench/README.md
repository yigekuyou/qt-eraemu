# SSA IR 基准

在仓库根目录运行。`CSV/` 是游戏加载器要求的空目录，基准逻辑全部在 `ERB/bench_ssa_ir.ERB`。

```sh
cmake --preset gcc-release
cmake --build --preset gcc-release --target test_cli
QT_QPA_PLATFORM=offscreen build/gcc-release/src/eraengine/test_cli \
  "$PWD/test/bench" --no-stderr-debug </dev/null
```

脚本从 `@SYSTEM_TITLE` 自动开始。五组负载各预热一次，再取七次采样的中位数，以微秒输出。每轮执行 200,000 次迭代，校验返回值与新增显示行数，打印项还检查尾行文本。整数用例覆盖密集表的空槽及动态 `CASE` 的副作用，字符串用例覆盖哈希未命中后进入动态 `CASE`。`BENCH_STRING_FIND` 测量重复使用固定长模式的 UTF-16 查找。`BENCH_CONST` 检查嵌套常量折叠后短路及三元分支的副作用未被执行。`BENCH_PRINT` 计入控制台生成和存储显示行的成本，校验和清理在计时区间外执行。全部完成后会输出 `SSA IR benchmark complete`。

可在运行命令前加 `EMUERA_STARTUP_TIMING=1` 查看引擎装载阶段日志。QML 发布和呈现可通过现有的 `bench_gui_thread` 测量，并用 `run_thread_bench.py` 重复采样。比较变更前后时使用相同的构建选项、Qt 版本和图形后端。 [bench_gui_thread](../../src/eraengine/test/bench_gui_thread.cpp) · [run_thread_bench.py](../../src/eraengine/test/run_thread_bench.py)

优化参考 [LLVM SSA 与 φ](https://llvm.org/docs/LangRef.html)、[LLVM 变换 Pass](https://llvm.org/docs/Passes.html) 和 [Qt 对象的线程亲和性](https://doc.qt.io/qt-6/threads-qobject.html)。
