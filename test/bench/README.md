# ERB 性能基准

`test/bench` 是统一的脚本性能入口。测速负载全部位于 [`ERB/bench.ERB`](ERB/bench.ERB)，全局和角色数据声明位于 [`ERB/bench.ERH`](ERB/bench.ERH)。`CSV/.gitkeep` 只用于满足游戏目录结构要求。

在仓库根目录运行：

```sh
cmake --preset gcc-release
cmake --build --preset gcc-release --target test_cli
QT_QPA_PLATFORM=offscreen build/gcc-release/src/eraengine/test_cli \
  "$PWD/test/bench" --no-stderr-debug </dev/null
```

脚本依次覆盖原先的 C++ benchmark 负载：

- `script flow` 测量分支、`SELECTCASE`、三元表达式、线性赋值和字符串拼接。
- `variable storage` 测量一维、二维、三维整数变量，角色变量，浮点变量和字符串变量的 ERB 读写。
- `print` 测量 `PRINTL`、`PRINTFORML` 和 `PRINTFORMSL`。
- `SORTCHARA` 对 100、1000、4000 个角色交替执行 `FORWARD` 和 `BACK`。
- `GUI script workload` 测量原 GUI harness 使用的打印洪泛脚本。
- `generated image commands` 测量 `GCREATE`、`GCLEAR`、`SPRITECREATE` 和 `GDISPOSE`。

每个可重复采样的项目预热一次，再取七次样本的中位数。脚本会检查返回值、字符数或显示行，并在完成后输出 `ERB benchmark complete`。运行时可加 `EMUERA_STARTUP_TIMING=1` 观察装载阶段。

这些项目现在统一测量 ERB 执行路径。Qt Quick 的帧交换、线程队列、图片 provider 请求和 QImage 快照生命周期属于宿主内部观测，已经随原生 benchmark 一起移除，脚本只保留它们使用的 ERB 工作负载。
