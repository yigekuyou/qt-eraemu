# `test/example` 性能场景

`ERB/PERFORMANCE.ERB` 是可选工作负载，不属于 `example_groups.tsv` 的 32 个语义回归场景。主菜单提示处输入 `99` 执行完整运行时工作集，输入 `98` 只执行动态变量引用缓存工作集。

## 运行时成本

```sh
QT_QPA_PLATFORM=offscreen build/gcc-release/src/eraengine/test_cli \
  "$PWD/test/example" --script 99 --seed 1 --no-stderr-debug --frames 12
```

每项输出微秒数和 checksum。负载包括：

- 算术与局部变量槽读写、纯内置函数 `ABS`、分支和槽写入。
- 分别执行 100,000 轮不带下标的 `#DIM` 和 `#DIMF` 标量读写。
- 100,000 轮固定下标浮点运算，每轮读取 `ARGF`，并读写 `LOCALF` 和二维 `#DIMF`。
- 直接用户函数调用、跨三级目录 ERB 文件的调用链、深度为 8 的递归函数调用。
- `CALL` + `RETURN` 写入 `RESULT`，以及 `RETURNF` 的表达式返回值，分别计时。
- `RAND` 有状态副作用的内置调用。
- 真实 448×280 PNG 的 24 次 `GCREATEFROMFILE` / `GDISPOSE`，计入文件读取、图像解码与画布创建/释放。
- 100,000 次 `GETVAR("PERF_CACHE_SLOT")`，重复使用同一动态变量引用。
- 字符串存储：16B 局部拷贝/字面量写入、`GLOBALS:0` 全局读写、256 元素局部数组的动态下标读写。
- 字符串拼接与追加：16B+16B、1KB+16B，以及每 32 次清空的 16B 追加建串。
- 字符串比较：16B / 1KB 的 `==`、1KB 仅末字节不同、16B 的 `<`。
- 字符串内建：`STRLENS`（ASCII 16B/1KB、1024 汉字）、`STRLENSU`、`SUBSTRING`、`STRFIND`、
  `STRCOUNT`、`TOINT`、`TOSTR`、`STRFORM`。

固定浮点槽优化的对照使用同一份 `test/example` 副本，入口 `@EXAMPLE_PERFORMANCE` 只调用 `PERF_FLOAT_SLOTS`。Linux Release 构建固定在 CPU 7，两版各预热一次，随后交替采样 10 对。`arithmetic/float-slots` 中位数从 140.90 ms 降到 103.53 ms（−26.5%），10 对均更快，校验值均为 100000。`perf stat -e instructions:u` 统计包含装载在内的整个进程，中位数从 52.37 亿降到 48.14 亿（−8.1%）。

标量优化的对照以 `ccfc2879` 为基线。两版使用同一份游戏副本，性能入口只运行 `PERF_INT_SCALARS`、`PERF_FLOAT_SCALARS` 和 `PERF_FLOAT_SLOTS`。Linux Release 构建固定在 CPU 7，预热后交替采样 10 对。整型标量中位耗时从 103.86 ms 降到 78.93 ms（−24.0%），浮点标量从 94.15 ms 降到 86.09 ms（−8.6%）。两组都是 10 对均更快，校验值分别为 200000 和 100000。

`fork_qt` 提供四个零参数性能探针。语句形态把读数写入 `RESULT:0`，式中函数形态直接返回数值；两次读数相减得到区段耗时或增长量。读数可以相等，底层探针的实际分辨率取决于平台。checksum 用于确认工作负载确实执行。

| 探针 | 单位 | 含义 |
| --- | --- | --- |
| `QTGETTIMEUS` | 微秒 | 单调墙钟，起点是本进程首次调用 |
| `QTGETCPUTIMEUS` | 微秒 | 进程用户态 + 内核态 CPU 时间，起点是进程创建 |
| `QTGETMEMORYKB` | KiB | 调用瞬间的常驻内存（RSS / 工作集） |
| `QTGETPEAKMEMORYKB` | KiB | 进程生命周期内的常驻内存峰值 |

墙钟与 CPU 时间的零点不同，两个绝对值不能相减；CPU 时间包含所有线程，多线程阶段可能大于墙钟时间。当前内存会随分配器归还空闲页而下降，峰值只增不减（取系统高水位与当前读数的较大值并记忆进程内最大值）。除墙钟外，探针不可用时返回 `-1`。接口细节与平台来源见 [fork_qt 性能测试命令](../change/language/fork_qt性能测试命令.md)。

```erb
QTGETTIMEUS
START_US = RESULT
QTGETCPUTIMEUS
START_CPU_US = RESULT
QTGETMEMORYKB
START_KB = RESULT
; 执行工作负载
QTGETTIMEUS
ELAPSED_US = RESULT - START_US
QTGETCPUTIMEUS
CPU_US = RESULT - START_CPU_US
QTGETMEMORYKB
GROWTH_KB = RESULT - START_KB
PEAK_KB = QTGETPEAKMEMORYKB()
```

动态变量引用缓存通过两个新进程对照，缓存开启是默认状态；关闭时设置 `EMUERA_NO_RUNTIME_REF_CACHE=1`。两次都用种子 1 保持随机负载一致（仅运行 cache-only 路径时随机数不会参与）：

```sh
QT_QPA_PLATFORM=offscreen build/gcc-release/src/eraengine/test_cli \
  "$PWD/test/example" --script 98 --seed 1 --no-stderr-debug --frames 4
EMUERA_NO_RUNTIME_REF_CACHE=1 QT_QPA_PLATFORM=offscreen \
  build/gcc-release/src/eraengine/test_cli "$PWD/test/example" \
  --script 98 --seed 1 --no-stderr-debug --frames 4
```

对照输出中的 `runtime-variable-reference-cache/GETVAR`。每个进程都会重新加载游戏，因此比较目标是同一次进程内重复 GETVAR 的运行段；它不把两次启动时间相减。当前引擎的 `BITMAP_CACHE_ENABLE` 不提供可测的显示位图缓存开关，不用于此项对照。

## 字符串成本

脚本 `99` 的 `PERF_STRING_STORAGE` / `PERF_STRING_CONCAT` / `PERF_STRING_COMPARE` /
`PERF_STRING_BUILTIN` 四组负载逐项输出 us 与 checksum。字符串赋值的 Emuera 语义是
`=` 右侧为 FORM 文本（外层引号保留），负载统一用 `'=` 和 `+=`。

```sh
QT_QPA_PLATFORM=offscreen build/gcc-release/src/eraengine/test_cli \
  "$PWD/test/example" --script 99 --seed 1 --no-stderr-debug --frames 4
```

Ryzen 5 9600X、GCC 16.2.1、Qt 6.12.1 Release（LTO 关闭）、固定 CPU 5，预热一次后
采样 5 次取中位数：

| 负载 | ns/次 | 负载 | ns/次 |
| --- | ---: | --- | ---: |
| 局部字面量写入 16B | 271 | 局部拷贝 16B | 357 |
| 全局写入 `GLOBALS:0` | 271 | 全局读取 `GLOBALS:0` | 351 |
| 比较 `==` 16B / 1KB | 590 / 620 | 拼接 16B+16B / 1KB+16B | 696 / 1 743 |
| `STRLENS` 16B / 1KB / 3KB CJK | 461 / 548 / 2 901 | `STRLENSU` 1024 汉字 | 468 |
| `SUBSTRING` 1KB→16B | 642 | `STRFIND` 未命中 1KB | 780 |
| `STRCOUNT` 1KB | 770 | `TOINT` / `TOSTR` / `STRFORM` | 320 / 598 / 647 |

参考下限：同一脚本的 `arithmetic/local-slot` 为 571 ns/次。比较基本不随长度增长；
`STRLENS` 的 ASCII 快路按 4 个码元一组跳过、`SUBSTRING` 只扫到起始字节位置、
`STRCOUNT` 对纯字面模式按 `indexOf` 计数（不再进正则引擎），全局字符串数组
（`GLOBALS`/`STR`/`TSTR`/`SAVESTR`）在装载期定键、运行期按绑定直取，因此与局部字符串
同一水平。完整表格、采样方式与实现路径对照见
[docs/performance.md](../../docs/performance.md) 的“字符串操作”。

## 加载成本

ERB 负载位于 `ERB/PERF_LOAD/L1/L2/L3/`。启动加载会递归枚举这三级目录中的脚本，函数调用从顶层文件跨越到最深层文件。用以下命令采集脚本读取、声明、AST、CFG/程序分析、字符串传播、IR lowering、收尾和到首个游戏帧的阶段时间：

```sh
python3 test/bench_startup.py build/gcc-release/appemuera \
  --runs 7 --game "$PWD/test/example" --game-frame
```

输出包含中位数、每轮阶段耗时及立即/后台 IR fragment 数。该结果反映整个 `test/example`，并非单个 ERB 文件的成本；要测新加负载的影响，可在相同机器和相同构建配置下比较修改前后的仓库版本。
