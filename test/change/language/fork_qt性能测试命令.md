# fork_qt：性能测试命令

这是 Qt 移植专有的只读探针族，入口在 `src/eraengine/GameProc/fork_qt.cpp`，由
`ExtensionCatalog` 默认装入；不修改 C# 原版函数表，不要求游戏启用开关。

| 接口 | 返回单位 | 起点 / 含义 | 探针不可用 |
| --- | --- | --- | --- |
| `QTGETTIMEUS` / `QTGETTIMEUS()` | 微秒 | 单调墙钟；起点是本进程首次调用 | 固定可用 |
| `QTGETCPUTIMEUS` / `QTGETCPUTIMEUS()` | 微秒 | 进程用户态 + 内核态 CPU 时间；起点是进程创建 | `-1` |
| `QTGETMEMORYKB` / `QTGETMEMORYKB()` | KiB | 调用瞬间的常驻内存（RSS / 工作集） | `-1` |
| `QTGETPEAKMEMORYKB` / `QTGETPEAKMEMORYKB()` | KiB | 进程生命周期内的常驻内存峰值（高水位） | `-1` |

四条命令都为零参数、64 位整数。语句形态把读数写入 `RESULT:0`，式中函数形态直接
返回数值；两种形态读取同一个探针。取值 `-1` 表示“本平台没有探针或读取失败”，
不是真实读数。KiB 按 1024 字节计。

## 读数口径

- **绝对值不要跨进程比较。** 墙钟的起点是首次调用，CPU 时间的起点是进程创建，
  两者的零点不同，因此 `QTGETCPUTIMEUS - QTGETTIMEUS` 没有意义。基准应在同一进程内
  取两次读数再相减。
- **CPU 时间包含进程内所有线程。** 装载、后台 IR 或 QML 线程活跃时，CPU 时间可以大于
  墙钟时间；单线程工作段的 CPU 时间通常略小于墙钟时间，差额来自调度、页错误等非 CPU 等待。
- **当前内存可增可减。** 分配器把空闲页还给 OS 后 `QTGETMEMORYKB` 会下降；
  `QTGETPEAKMEMORYKB` 只记录高水位，不会下降，适合确认工作集的真实上限。
  系统高水位由内核按页统计推进，可能短暂落后于刚读到的当前 RSS；峰值探针会把本次
  当前读数并入，并记忆进程内见过的最大值，所以它总是不低于任何一次当前读数。
- **分辨率由平台决定。** 墙钟使用 `QElapsedTimer` 的单调时钟；CPU 时间与内存高水位使用
  `getrusage` / `GetProcessTimes` / `GetProcessMemoryInfo`。同一进程内连续两次读数可以相等。
- 探针不启动采样线程、不批量缓存读数，每次调用直接读系统接口（峰值额外记忆进程内
  最大值）。它只用于测试和诊断，不应放进游戏热循环；需要时先取一次起点，工作负载
  结束后再取一次终点。

## 各平台来源

| 平台 | CPU 时间 | 当前内存 | 峰值内存 |
| --- | --- | --- | --- |
| Linux / Android | `getrusage(RUSAGE_SELF)` 的 `utime + stime` | `/proc/self/statm` 驻留页数 × 页大小 | `getrusage` 的 `ru_maxrss`（KiB），并入当前读数 |
| macOS | 同上 | `task_info(MACH_TASK_BASIC_INFO).resident_size` | `ru_maxrss`（字节，换算为 KiB），并入当前读数 |
| Windows | `GetProcessTimes` 的 user + kernel | `GetProcessMemoryInfo` 的 `WorkingSetSize` | `PeakWorkingSetSize`，并入当前读数 |

其余平台返回 `-1`。探针失败不抛运行期错误，脚本可据此跳过该项统计。

## 示例

```erb
#DIM WALL_START
#DIM CPU_START
#DIM KB_START
#DIM WALL_US
#DIM CPU_US
#DIM KB_DELTA
#DIM PEAK_KB

QTGETTIMEUS
WALL_START = RESULT
QTGETCPUTIMEUS
CPU_START = RESULT
QTGETMEMORYKB
KB_START = RESULT

REPEAT 100000
	; 被测工作负载
	LOCAL += COUNT & 7
REND

QTGETTIMEUS
WALL_US = RESULT - WALL_START
QTGETCPUTIMEUS
CPU_US = RESULT - CPU_START
QTGETMEMORYKB
KB_DELTA = RESULT - KB_START
PEAK_KB = QTGETPEAKMEMORYKB()
PRINTFORML 墙钟 {WALL_US} us / CPU {CPU_US} us / 内存增量 {KB_DELTA} KiB / 峰值 {PEAK_KB} KiB
```

表达式形态（`QTGETTIMEUS()` 等）可直接放进 `PRINTFORML`、`IF` 和赋值右侧；
语句形态适合只需要 `RESULT` 的连续采样。两种形态都要求零实参，多写实参会报运行期错误，
错误信息包含指令名和脚本位置。

## 验证

```sh
./build/gcc-release/src/eraengine/test_unified --scene 12
```

场景 12 检查四条探针的语句形态、单调性、表达式形态，以及峰值不小于当前值；
`docs/command-boundaries.md` 记录它们与核心命令的边界。