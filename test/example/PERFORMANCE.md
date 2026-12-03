# `test/example` 性能场景

`ERB/PERFORMANCE.ERB` 是独立的可选工作负载，不属于 `example_groups.tsv` 的 32 个语义回归场景。它提供固定 100,000 次迭代的运行负载，并逐项输出耗时（毫秒）和 checksum：

- `arithmetic/local-slot`：循环计数、整数运算和局部槽更新。
- `pure-builtin/ABS`：纯内置函数调用。
- `direct-user-call`：循环内直接调用用户式中函数。
- `transitive-user-call`：经一层包装调用用户式中函数。
- `branch/private-slot-write`：动态分支及分支内局部槽写入。
- `random/host-state-effect`：有随机状态副作用的内置函数。

在游戏主菜单提示处输入 `99`，或用 CLI 自动执行：

```sh
QT_QPA_PLATFORM=offscreen build/gcc-release/src/eraengine/test_cli \
  "$PWD/test/example" --script 99 --seed 1 --no-stderr-debug --frames 8
```

`--seed 1` 固定随机负载的随机种子。不同机器上的毫秒数不宜直接横向比较；该界面用于显示每类负载的当前成本，不设置性能通过阈值。

要查看游戏加载成本（ERB 读取、声明、AST、CFG/程序分析、字符串传播、IR 收尾等阶段），使用应用启动计时器：

```sh
python3 test/bench_startup.py build/gcc-release/appemuera \
  --runs 7 --game "$PWD/test/example" --game-frame
```

脚本报告热启动样本的中位数和各阶段样本。它加载整个 `test/example`，所以其阶段时间反映整套覆盖示例的成本；新增性能函数也会纳入装载分析，但启动耗时不会分摊到各个 ERB 文件或函数。
