# GCC / C++23 性能构建

项目使用 C++23、Qt >= 6.11 和 CMake >= 3.24。配置阶段会编译检查 `std::span` 和 `std::unreachable`；编译器及标准库必须同时提供支持。本机验证环境是 GCC 16.2.1、CMake 4.4.4、Qt 6.11.2。

## 构建

需要 Ninja 和可用的 Qt CMake 包。使用系统 GCC 的发布构建：

```sh
cmake --preset gcc-release
cmake --build --preset gcc-release --parallel 3
ctest --preset gcc-release
```

构建目录是 `build/gcc-release`，与 Debug 产物隔离。需要 Qt SDK 时可在配置命令追加 `-DCMAKE_PREFIX_PATH=/path/to/Qt`；需要指定 GCC 版本时追加 `-DCMAKE_CXX_COMPILER=g++-16`。更换编译器请使用新的构建目录。

可选 LTO 先检查工具链支持，仅用于 Release / RelWithDebInfo：

```sh
cmake --preset gcc-release-lto
cmake --build --preset gcc-release-lto --parallel 3
ctest --preset gcc-release-lto
```

普通配置的 `EMUERA_ENABLE_LTO` 默认关闭。MSVC 的 `/GL` 与引擎当前的自动 DLL 导出不兼容，显式开启时会在配置阶段报错。默认构建继续保留 Windows / macOS / Android 工具链；GCC 预设面向桌面 GCC。没有启用 `-march=native` 或 `-ffast-math`，发布产物不依赖本机 CPU，整数/浮点语义保持原有配置。

## 已实施优化

- 整数变量的 `resolveSlot` 用栈上坐标数组和 `std::span<const int>` 调用统一取址公式，消除原先只为取址而构造的 `QList<int>`。原有下标规约、扁平访问和越界处理保持一致。
- `SORTCHARA` 应用置换时同步维护“原角色槽位 → 当前槽位”的反向索引，替换反复线性查找。该阶段的位置查找从二次扫描变为线性处理；排序比较和角色实际载荷交换仍保留。MASTER、稳定顺序和 TARGET/ASSI 跟随角色的语义不变。

## 全局临时变量局部化

装载期可以把仅用于临时计算的全局整型标量改绑到各函数的私有调用帧。分析要求每一条到达读取点的路径都已覆盖写入，并把函数调用视为可能使旧值失效的边界。存档变量、数组和需要跨调用传值的变量保留全局绑定。遇到按名访问、引用或未建模的指令时，分析会保守跳过。

该优化默认关闭。启动进程前设置 `EMUERA_LOCALIZE_GLOBALS=1`，或嵌入引擎时在装载前调用 `EraParseTable::setGlobalLocalizationEnabled(true)`。开启时，宿主须从函数标签进入脚本，且不通过调试器或宿主接口按全局名读写临时变量。

## 可重现基准

当前基准统一使用 [`test/bench/ERB/bench.ERB`](../test/bench/ERB/bench.ERB)，不再生成或构建 C++ benchmark 可执行文件。`test/bench/README.md` 记录完整入口和负载清单。

```sh
cmake --preset gcc-release
cmake --build --preset gcc-release --target test_cli
QT_QPA_PLATFORM=offscreen build/gcc-release/src/eraengine/test_cli \
  "$PWD/test/bench" --no-stderr-debug </dev/null
```

脚本负载覆盖原先的脚本流、变量、打印、角色排序、GUI 打印洪泛和生成图形命令。Qt Quick 帧交换、线程队列、图片 provider 请求和 QImage 快照生命周期不再由独立 benchmark 测量。

以下表格和命令保留历史 C++ benchmark 的对比记录，不能作为当前构建入口。当前对比应使用相同 GCC、Release 选项和同一份 ERB 基准脚本。

2026-11-16 本机第一次有效对比，基线为 `46a8add`，两侧均 GCC 16.2.1、Release `-O3 -DNDEBUG`、LTO 关闭。存储每项 1,000,000 次，排序每项 5 次，数值越低越好：

| 路径 | 基线 | 优化后 |
|---|---:|---:|
| 全局 1D 读取 (ns/read) | 757.58 | 736.52 |
| 全局 2D 读取 (ns/read) | 791.37 | 665.78 |
| 全局 3D 读取 (ns/read) | 748.43 | 585.00 |
| 角色 1D 读取 (ns/read) | 492.42 | 455.87 |
| 角色 2D 读取 (ns/read) | 663.96 | 532.04 |
| SORTCHARA 100 角色 (ms/次) | 0.054079 | 0.052995 |
| SORTCHARA 1000 角色 (ms/次) | 0.805817 | 0.726516 |
| SORTCHARA 4000 角色 (ms/次) | 4.662177 | 3.635032 |

这是局部微基准，不能解释为整款游戏的相同比例加速。应在空闲机器重复采样，并针对具体游戏另外测量端到端时间。

### 单元素变量读写（2026-11-27）

`resolveCell` 给普通读写提供类型、存储和偏移。需要数组形状的调用继续使用 `resolveSlot`。单次解析复用已查到的变量身份，已分配的全局字符串槽复用计算出的偏移进行覆盖写入。

在 Ryzen 5 9600X、GCC 16.2.1、Qt 6.12.0 的 Release 构建下，使用同一个基准可执行文件交替加载 `c8f0744f` 和优化后的 `liberaengine.so.0`。进程固定在 CPU 5，LTO 和全局临时变量局部化均关闭。`bench_variable_storage 1000000` 每侧运行五轮，表中为中位数，单位为 ns/次。基准校验读取校验和和写后读回值。

| 路径 | 读取（优化前 → 后） | 写入（优化前 → 后） |
|---|---:|---:|
| 全局整数 1D | 899.78 → 539.01 | 906.39 → 582.08 |
| 全局整数 2D | 892.84 → 498.70 | 913.42 → 526.23 |
| 全局整数 3D | 784.09 → 404.70 | 774.41 → 426.98 |
| 角色整数 1D | 517.67 → 316.81 | 617.24 → 418.97 |
| 角色整数 2D | 636.87 → 379.52 | 760.32 → 485.93 |
| 全局浮点 1D | 874.90 → 581.93 | 916.57 → 606.22 |
| 全局字符串 1D | 894.50 → 551.72 | 1185.22 → 752.82 |

`bench_script_flow` 每侧运行三轮。分支、动态选择和连续复合赋值的中位数分别从 574.47、652.50、1268.06 ms 降至 470.36、539.10、967.91 ms。优化前后均通过全部 28 项 Release CTest。

### IR 执行（2026-11-27）

装载完成后，IR 为只含整数字面量等值分支的 `SELECTCASE` 保存连续的 `(值, 目标行)` 表。运行时按原顺序比较，重复值命中首个分支。字符串选择值和包含动态条件的分支继续按原规则求值。`REND` 复用循环帧中的计数器 AST，整数复合赋值复用整数运算实现，减少临时节点分配。

```sh
cmake --build --preset gcc-release --target bench_script_flow
QT_LOGGING_RULES='*.debug=false;*.info=false' build/gcc-release/src/eraengine/bench_script_flow
```

以 `49a9bea4` 为基线，在 Ryzen 5 9600X、GCC 16.2.1、Qt 6.12.0 下用 Release 构建，关闭 LTO。两个版本固定在同一逻辑核交替运行，每侧三轮。每轮每项预热一次后执行七次，校验脚本返回值。表中取各轮中位数的中位数，只计 200,000 次迭代的脚本执行时间，装载在计时外。

| 场景 | 优化前 (ms) | 优化后 (ms) | 耗时下降 |
| --- | ---: | ---: | ---: |
| `IF` / `SIF` 分支 | 462.460 | 412.478 | 10.8% |
| 动态选择值和整数 `CASE` | 533.400 | 468.175 | 12.2% |
| 连续整数复合赋值 | 929.253 | 788.501 | 15.1% |

Release CTest 通过 27/28 项，含 `suite_flow` 和 `test_unified`。`suite_language` 的两条 `PRINT_PALAM` 47 列折行与布局断言在基线和优化后均失败。

### 装载期定型结论直接进执行（2026-12-09）

这一轮不动指令语义，只把「装载期已经算过、执行期却每次重算」的四件事改成一次定型、运行期直取。四处都在 [docs/uml](../uml) 的结构边界上：前三处在 `06-expression-ast` 的共享编译/校验契约与 `12-load-finalization` 的定型顺序，第四处在 `02-runtime-step` 的位置区与求值入口。

- **段身份直取**（`ExecutionEngine::writeAssignmentValues`）。整数赋值在声明给不出长度时（`LOCAL:n`、未定维的数组）要问运行期形状，原实现每次按 `line.scopeKey` 文本 `eravar::internName(scopeKey)`：`QString::toUpper()` 分配 + 名字池互斥量 + 哈希。段身份本来就是装载期写进行里的 `Instruction::scopeId`，现在直接用它；只有调用方没带 id 的旧路径才回退到按文本 intern。
- **校验结论随节点走**（`ExpressionNode::validatedAtLoad` / `Expr::validatedAtLoad`）。运行期 `ExpressionEvaluator::evaluate(IR)` 每次都先跑一遍 `validateExpression`（整树递归，每个变量节点还要 `name().toUpper()`）再求值。装载收尾 3/6（`loadpass` 的 `validateExpressionIssue`）本来就对同一棵树做过同一套判定，通过时把结论标在 AST 上，`ExpressionLowering` 再把它带到 IR 根节点；运行期只读这一个位，直接进求值。校验只看节点的静态形态（下标个数/维数、常量下标越界、常量除零），与执行值无关，所以结论可以复用；未标记的节点（运行期新解析的表达式）仍按原路径校验一次。
- **位置信号无接收者时整组跳过**（`EraParseTable::emitEffects`）。位置区每步至少发一次 `positionChanged`，而位置信号在本仓库里没有接收者（调试器/测试会连）。`connectNotify`/`disconnectNotify` 只把标志标脏，下一次 `emitEffects` 才用 `isSignalConnected` 重算一次组内是否有人听；没人听就不 emit（`memorySpaceChanged` 对 `m_currentScriptData` 的失效仍照做）。信号载荷、顺序与 `position_state.h` 的契约不变。
- **求值器存储绑定幂等跳过**（`ExecutionEngine::getEvaluator`）。它原先每次 `setVariableStorage(m_storage)`，每次重建存储上的 `std::function`（一次分配）。改成指针不同才重设。

复现与测量（Release `-O3 -DNDEBUG`、LTO 关闭、同一构建目录、`taskset -c 5` 固定单核；优化前后各留一份 `bench_script_flow` + `liberaengine.so.0.1`，`LD_LIBRARY_PATH` 分目录交替加载；每轮每项预热一次后执行七次，校验脚本返回值，表中为三轮中位数的中位数）：

```sh
for round in 1 2 3; do
  for dir in /tmp/benchbase /tmp/benchnew; do
    QT_LOGGING_RULES='*.debug=false;*.info=false' LD_LIBRARY_PATH=$dir \
      taskset -c 5 $dir/bench_script_flow
  done
done
```

| 场景（200,000 次迭代） | 优化前 (ms) | 优化后 (ms) | 耗时下降 |
| --- | ---: | ---: | ---: |
| `IF` / `ELSEIF` 分支 | 55.471 | 50.137 | 9.6% |
| 动态选择值和整数 `CASE` | 56.263 | 47.918 | 14.8% |
| `IF` + 局部标量赋值（复合赋值） | 144.893 | 91.577 | 36.8% |
| 三目选择 + 局部标量赋值 | 142.956 | 90.201 | 36.9% |
| 连续整数复合赋值 | 58.860 | 53.837 | 8.5% |
| 字符串拼接链 | 193.667 | 175.557 | 9.4% |

下降幅度与前三处一一对应，不是整体比例：赋值密集的两项只多付了「每次赋值一次 intern」，去掉后是 36.8%；纯复合赋值项（右值是字面量、不走 `writeAssignmentValues`）只吃到位置信号与求值器两处，所以是 8.5%。同一台机器上重复一轮 A/B（同样分目录交替）得到的方向一致，逐项差异在 1～5 个百分点内，属于该机器上其他进程的噪声。字符串拼接项的收益来自拼接过程中的变量读不再逐次重校验（`validateExpression` 的 `toUpper` 就在这条路径上）。

同一轮的 `callgrind` 采样（优化前，2,187,570,892 Ir）：`writeAssignmentValues` 下 `eravar::internName` 占 11.7%（80,010 次，全部来自每行一次赋值）、`QString::toUpper` 合计 13.0%、`validateExpression`/`validateOperands` 5.5%（160,042 次）、`positionChanged` 触发的 `QMetaObject::activate` 3.8%（920,062 次）。这四项正是本轮改动的目标，不是按函数名猜出来的。

验证：Release 全量构建通过；`ctest` 9/9 通过（`test_unified` 跑完整示例脚本，`test_qml_console` 覆盖控制台与后处理接线）。位置信号的顺序、载荷与 `position_state.h` 的契约由 `position_state.cpp` 原样保留；`clear()` 里手工发出的两条信号不受影响。

未做的方向（保持原状，记录原因）：字符串拼接仍为两侧 `PrintTemplatePart` 数组各复制一次，`+` 的 `detachAndGrow` 是这条负载的主要成本。把「双方都只有纯文本」时合并成单个 Text 分片能省掉这两次复制，但 Text 分片边界会改变 `ConsoleSpan` 的段数与 QML 委托的文本对象数（`console_layout` 按 span 分别测量），属于渲染可见变化，需要连同 span 计数断言一起改，本轮不动。

### `IF` 条件预计算

设置 `EMUERA_IF_LOOKAHEAD=1` 可启用运行时预计算。装载期 IR 标记较重、只读固定整数槽的 `IF` 条件，并在同一段内向前寻找最多 64 行的派发位置。派发位置在已知的最近依赖写入之后。线程池有空闲线程时，解释器复制槽值并提交求值。解释器抵达 `IF` 后，只有任务已完成且槽值仍一致时才采用结果。线程池忙、槽值变化或求值需要发出诊断时，按原执行路径求值。分支内的指令由解释器按脚本顺序执行。

```sh
cmake --build --preset gcc-release --target bench_script_flow
for mode in 0 1; do
  EMUERA_IF_LOOKAHEAD=$mode QT_LOGGING_RULES='*.debug=false;*.info=false' \
    build/gcc-release/src/eraengine/bench_script_flow --if-lookahead
done
```

`--if-lookahead` 和 `--if-lookahead-short` 分别测量条件前有 64 条和 16 条独立指令的场景。每次运行计时 10,000 次分支迭代并校验脚本返回值。派发成本和可重叠的工作量会影响收益，所以默认为关闭。

Release 构建在本机按关闭、开启、开启、关闭的顺序各测两轮。每轮预热一次后执行七次，表中取两轮中位数的均值。

| 条件前的独立指令 | 关闭 (ms) | 开启 (ms) |
| ---: | ---: | ---: |
| 64 | 183.4 | 66.6 |
| 16 | 147.6 | 154.4 |

### GUI 打印操作数的异步预计算

SSA 将每个可预计算的 GUI 操作数表示为独立 `GuiToken`。token 只保存目标节点和不可变的纯整数程序，
不保存解释器对象、变量存储指针或 QML 对象。装载期检查递归验证经审核的核心函数（`SIGN`、`MIN`、
`MAX`、`LIMIT`、`INRANGE`）及其实参。快照按依赖解析纯整数动态下标，再读取已绑定的槽值。下标操作数
和实际槽值都参与复核。越界或绑定失效时回退到原求值路径。

同一基本块内满足 SSA 独立性的 token 全部进入同一个发起批次，不设两条或四条的语义上限。每个 token
拥有自己的输入快照，线程池可以乱序完成。解释器到达对应目标节点时按 token 取值，完成顺序不改变
脚本状态或输出语义。普通打印由自身确定的 GUI 副作用定义新的 GUI 位置版本，分支读取时由 `phi` 选取实际路径的版本。
这个位置表示 GUI 效果的先后关系。GUI 读取只消费当前位置，不推进位置。线程池饱和、结果未就绪或快照失效时，当前指令沿原路径求值后提交。
`era_inspect_ir` 的 `guiLookaheadTargets` 显示发起节点下的
全部 token 目标。

QML 发布邮箱只限制完整快照的交接数量。准备工作完成顺序可以乱序，GUI 线程选择最新的 ready 快照，
保留尚未完成的更新。这个邮箱容量与 SSA token 数量、worker 数量相互独立。

### 字符串操作（2026-12-07）

`test/example/ERB/PERFORMANCE.ERB` 增加四组字符串负载：`PERF_STRING_STORAGE`（局部/全局/
数组读写）、`PERF_STRING_CONCAT`（拼接与追加建串）、`PERF_STRING_COMPARE`（`==`、`<`）、
`PERF_STRING_BUILTIN`（长度、截取、查找、计数、转换与 `STRFORM`）。它们随脚本 `99` 一起
运行，每项用 `QTGETTIMEUS` 计墙钟；字符串构造、校验和取长度都在计时外。字符串赋值按
Emuera 语义：`=` 右侧是 FORM 文本（外层引号会保留），所以负载统一用 `'=` 和 `+=`。

```sh
QT_QPA_PLATFORM=offscreen build/gcc-release/src/eraengine/test_cli \
  "$PWD/test/example" --script 99 --seed 1 --no-stderr-debug --frames 4
```

在 Ryzen 5 9600X、GCC 16.2.1、Qt 6.12.1 的 Release 构建（LTO 关闭）下固定在 CPU 5，
预热一次后交替采样 5 次取中位数，再由迭代次数换算为每次操作的纳秒。ASCII 16B 为
`0123456789abcdef`，1KB 为该串重复 64 次；CJK 负载是 1024 个汉字（“汉字”重复 512 次）。
字节长度按配置的语言编码算：`test/example` 是 SHIFT-JIS，其中“汉”不在 CP932 里（宽度
按编码失败的 1 计）、“字”两字节，所以这 1024 字在该编码下共 1 536 字节。每行的校验值
（命中次数或最终长度）与脚本内的 `IF` 校验一起确认工作负载确实执行。

表中的“前/后”是同一台机器、同一构建配置下这一轮优化前后的对比（前一轮数据未改动实现，
只加了负载；“后”即当前实现）。

| 负载 | 规模 | 迭代 | 前 ns/次 | 后 ns/次 |
| --- | --- | ---: | ---: | ---: |
| 参考：`arithmetic/local-slot` | — | 100,000 | 559.9 | 571.1 |
| 局部字符串拷贝 | 16B | 100,000 | 402.7 | 356.7 |
| 局部字符串字面量写入 | 16B | 100,000 | 290.9 | 270.8 |
| 全局字符串写入 `GLOBALS:0` | 16B | 100,000 | 977.8 | 271.4 |
| 全局字符串读取 `GLOBALS:0` | 16B | 100,000 | 1 404.8 | 351.4 |
| 局部数组动态下标写入 | 16B | 100,000 | 705.7 | 691.8 |
| 局部数组动态下标读取（含 `STRLENS`） | 16B | 100,000 | 828.9 | 811.2 |
| 拼接 | 16B + 16B | 100,000 | 781.7 | 695.6 |
| 拼接 | 1KB + 16B | 20,000 | 1 790.5 | 1 742.7 |
| 追加建串（每 32 次清空） | 16B × 32 | 64,000 | 972.0 | 949.6 |
| 比较 `==` | 16B | 100,000 | 637.7 | 589.6 |
| 比较 `==` | 1KB | 20,000 | 667.1 | 619.6 |
| 比较 `==`（仅末字节不同） | 1KB | 20,000 | 665.9 | 622.2 |
| 比较 `<` | 16B | 100,000 | 630.8 | 591.9 |
| `STRLENS` | 16B | 100,000 | 512.3 | 461.3 |
| `STRLENS` | 1KB | 20,000 | 1 772.5 | 548.1 |
| `STRLENS` | 1024 汉字 | 20,000 | 5 153.2 | 2 900.9 |
| `STRLENSU` | 1024 汉字 | 20,000 | 489.1 | 468.0 |
| `SUBSTRING` 取 16B | 1KB 源 | 100,000 | 1 949.5 | 641.9 |
| `STRFIND` 未命中 | 1KB | 20,000 | 804.2 | 779.5 |
| `STRCOUNT` | 1KB（64 个 `a`） | 20,000 | 5 606.2 | 770.3 |
| `TOINT` | 9 位数字 | 100,000 | 351.0 | 319.9 |
| `TOSTR` | 0..99 999 | 100,000 | 637.9 | 598.0 |
| `STRFORM` 动态插值 | 12B 结果 | 100,000 | 669.5 | 647.4 |

本轮改了四处实现，每处都对应表中的一行或一组行：

- **`langByteCount` 的 ASCII 批量快路**（`STRLENS`/`SUBSTRING`/`TOINT` 共同的字节长度）：
  先按 4 个 UTF-16 码元一组（一次 64 位读 + 每 16 位车道屏蔽高 9 位）整段跳过 ASCII，
  只剩非 ASCII 尾段逐码元。任何目标编码下 ASCII 都是 1 字节，所以这条快路与编码无关。
- **传统双字节编码的宽度缓存换成直接映射表**（`langByteCountOfChar`）：原来是
  `QHash<编码|码元, 宽度>`，现在是 4096 槽的 `{键, 宽度}` 数组（thread_local，无分配、
  无重哈希，冲突即重算）。1KB 的 ASCII `STRLENS` 因此从 1.77 µs 降到 0.55 µs，
  1024 汉字从 5.15 µs 降到 2.90 µs。曾试过「整串交给编码器算 `GetByteCount`」的一次
  转换写法：ASCII 更快，但 CJK 反而慢 3 倍（编码器要建转换状态），故未采用。
- **`langSubstring` 不再先扫全串**（`SUBSTRING`）：旧的钳位/早退需要整串总字节数，
  现在由「扫到串尾即停」自然得到，1KB 取 16B 从 1.95 µs 降到 0.64 µs。
- **`STRCOUNT` 的纯字面模式快路**：装载期判定第 2 引数没有正则元字符
  （`isPlainTextPattern`）时，`Regex.Matches` 的左起不重叠匹配等价于字面串查找，
  于是按匹配长度前进 `indexOf` 计数，不再每次调用进正则引擎。1KB 从 5.61 µs 降到
  0.77 µs，与同规模的 `STRFIND` 未命中（0.78 µs）持平。

全局字符串的 3.3~4 倍差距来自**分类**而不是存储：`GLOBALS`/`STR`/`TSTR`/`SAVESTR`
这类系统字符串数组在装载期被归成 `Dynamic`（"已知系统元数据但没有存储 token"），
于是每次读写都要走「按名解析 → 存储键 → 槽位」整条 Dynamic 链，而整型系统变量和
`#DIM` 声明的变量早就在装载期定键、运行期按绑定直取。现在这三个名字归为
`GlobalStr1` 并参与绑定（`resolveVariableAccess` 的 `isPlainSystemStringArray`），
读走 `tryReadFixedString`、写走 `tryWriteFixedString`，与 int/float 的同名快路对称；
多维写法（`GLOBALS:0:5`）仍由维数守卫退回 Dynamic。写入后全局 271 ns、读取 351 ns，
与局部写入 271 ns、局部拷贝 357 ns 同一水平。

解读（每条的超线性成本都能在实现里找到对应路径，不是仅凭数值推断）：

- **比较不贵。** 16B 与 1KB 的 `==` 只差约 30 ns（≈34 GB/s），而且“相等”和“仅末字节
  不同”同为 620 ns 左右：两侧长度相同，`QString` 比较要先扫完整段 memcmp 才能发现末字节
  不等。两项都与 571 ns 的解释执行下限同一量级。
- **`STRLENS` 现在是「按编码宽度累计」，不再是「逐字符走编码器」。** 1KB ASCII 548 ns
  只比同量级的 `STRLENSU`（1024 汉字 468 ns，O(1) 取码元数）多约 80 ns，
  即一次 4 码元一组的扫描；ASCII 侧已接近纯解释开销；
  1024 汉字的 2.90 µs 相当于 2.83 ns/字（1.9 ns/字节），仍高于 ASCII 是因为每个非
  ASCII 码元都要一次宽度查表（编码器一次转换反而更慢，见上）。
- **`SUBSTRING` 只付它需要的那一段。** 从 1KB 取 16B 为 642 ns，几乎等于一次
  `STRLENS`（548 ns）+ 一次 `mid`：前缀扫描只走到起始字节位置。
- **`STRCOUNT` 与 `STRFIND` 同量级**：0.77 µs vs 0.78 µs（都含一次全串扫描）。
  仅有正则元字符的模式（`"(^ +| +$)"` 之类）仍走 `globalMatch`。
- **全局字符串不再有额外开销**：写 271 ns / 读 351 ns，对照局部写 271 ns / 拷贝 357 ns。
  `bench_variable_storage` 的“全局字符串 1D 551/753 ns”只计存储 API（含懒扩容与
  形状查询），本表含解释执行，两者不能直接相减。
- **拼接与追加未改动。** 16B+16B 696 ns，1KB+16B 1 743 ns，长度差的斜率约 1.0 ns/字节
  （≈1 GB/s）：`concatenateStrings` 复制 text 与 markups 分片；追加建串 950 ns/次，
  其中含每 32 次一次清空和一次 `STRLENS(512B)`。
- **转换与格式化**：`TOINT` 320 ns、`TOSTR` 598 ns、`STRFORM` 647 ns，都在
  一次内置调用 + 一次字符串写入的量级；`TOINT` 里也有一次 `langByteCount`
  （判「含全角字符 → 0」），同样吃到 ASCII 快路。

这是微基准，用于定位字符串路径的相对成本和后续优化基线，不代表整局游戏的等比例开销。
仍未实施的方向：拼接的 markups 分片可以按「无标签」跳过复制；`STRLENS` 若要对
**同一个**字符串反复求长度，需要在值上缓存字节宽度（现在每次调用都重算，只是变便宜了）。

## 回归边界

新增 ERB 场景 31（`31_SORTCHARA.ERB`，迁自 `test_sort_chara`）用真实命令链验证稳定顺序、前后排序、MASTER 位于首/中/尾、角色载荷和引用重映射，覆盖空/单角色及无效宽整数引用。`suite_storage`（原 `test_name_locus`）补充 ResolvedSlot 的 1D/2D/3D、角色数组、默认/多余/负数/越界坐标和写回断言。

完整 Release 首轮 88 项 CTest 中存在两个基线失败，已在未优化的 `46a8add` 重现：

- `suite_loader`（原 `test_load_contracts`）期待串行装载的 `qDebug` 计数日志，但 Release 定义 `QT_NO_DEBUG_OUTPUT`，实际捕获 0 条。
- `test_xml_dt_variables` 中 `ENUMFILES` 对不存在目录返回 0，夹具期待 -1；宿主枚举回调不能区分不存在与空目录。

这两个行为没有在性能改动中调整。后续已单独修复 `ENUMFILES`：宿主回调使用 `std::optional<QStringList>` 区分失败与空结果，目录存在性由共享文件系统的预加载树判断；不存在目录或传入文件路径返回 -1，存在的空目录或模式无匹配返回 0。`test_xml_dt_variables`、`suite_encoding`（原 `test_file_case`）和 `suite_loader`（原 `test_dir_tree`）已通过 Release 验证。

相关存储、角色、表达式测试以及图片/QML回归须继续运行，不能用基准代替正确性检查。

## Qt 应用启动（2026-11-16）

主窗口原先在构造阶段扫描保存的游戏库目录，并为每个音频通道直接创建
`MediaPlayer` / `AudioOutput`。即使没有打开游戏，也会初始化 FFmpeg 后端。
现在保留轻量通道及信号接收器，收到该通道第一次播放请求时同步创建播放器并
立即转发请求，之后复用；音量绑定、停止、无效媒体回收保持原语义。
首次播放会承担后端初始化耗时，这部分成本没有消失。

`GameLibrary` 构造只读取已保存的根目录；打开游戏选择器或更改根目录时才扫描。
扫描使用后台任务，完成后在对象所属线程发布结果；重复刷新请求在 busy 期间合并，
扫描与游戏选择验证互斥。桌面空白启动不再访问保存的库目录，Android 启动选择器仍会
请求扫描。Android SAF 真机行为本轮未验证。

启动诊断默认关闭，可通过环境变量开启（Qt 在 systemd 日志环境可能把输出送到
journal；需要 stderr 时同时设置 `QT_FORCE_STDERR_LOGGING=1`）：

```sh
EMUERA_STARTUP_TIMING=1 QT_FORCE_STDERR_LOGGING=1 build/gcc-release/appemuera
python3 test/bench_startup.py build/gcc-release/appemuera --runs 9
python3 test/bench_startup.py build/gcc-release/appemuera --runs 9 --game test/example
```

日志依次记录样式选择、QApplication 构造、平台/翻译/单实例设置、QML 装载和首帧。
所有时间从 `main()` 开始累计；首帧是 `QQuickWindow::frameSwapped` 的一次性 GUI
线程回调，表示首帧已经排队呈现（含回调调度延迟），不是显示器实际点亮时刻。
不包括进入 `main()` 前的动态库加载，也不代表游戏装载/标题执行完成。

基准脚本支持多个二进制交替采样，各预热一次，使用临时配置目录及独立 D-Bus
会话，采到首帧后只结束自己的进程组。默认 offscreen，适合可重现地比较 GUI
构造成本；可传 `--platform wayland` 等测量目标桌面环境。脚本在 Linux 验证。

本机 GCC 16.2.1 / Qt 6.11.2 / Release、LTO 关闭、同一编译配置，优化前二进制
保留同一套计时后与优化后交替启动各 9 次。使用空配置、offscreen、热文件缓存，
未清理磁盘/驱动缓存。中位数如下（ms，越低越好）：

| 启动方式 / 阶段 | 优化前 | 优化后 |
| --- | ---: | ---: |
| 空白启动 / QML 装载完成 | 290.524 | 174.990 |
| 空白启动 / 首帧提交回调 | 294.065 | 178.319 |
| 携带 test/example 参数 / QML 装载完成 | 274.204 | 158.923 |
| 携带 test/example 参数 / 首帧提交回调 | 281.585 | 167.481 |

这组空配置采样没有游戏库目录，主要体现音频延迟初始化的收益；后台扫描的收益
取决于已保存目录的规模与存储延迟，不能用这张表推断大型库或 SAF 的扫描加速。

验证：Release 应用构建成功；游戏库、音频管线、音频契约、完整 QML 控制台测试
通过。完整 89 项 CTest 中，88 项通过，`suite_loader`（原 `test_load_contracts`）仍是上文记录的
Release 日志计数失败（首次全量运行缺失的 test_erbblocks 可执行程序补建后通过）。
`appemuera_qmllint` 对修改后的 AudioPlayers 无告警，但整体目标仍因已有的
`Console.qml` 中 `id: layer` 遮蔽 Item.layer 告警而失败。

## PRINT：AST、C++ 控制台与 UI 模型（2026-11-20）

打印链路为 `ScriptRunner → ExecutionEngine → consolePrint → ConsoleBackend →
文档/舞台模型 → Console.qml / ConsoleBlock.qml`。这轮保留输出信号、模型通知、
按钮世代、等待输入和 Unicode 字素语义，缩短前半段：

- PRINT 提前分派，后缀只解析一次；解析用 QStringView 切片，避免创建子字符串。
  单片段打印模板直接取得结果，字面量打印不再设置表达式求值器。
- 普通单 span、无左方括号的文本直接形成非按钮段；多 span 仍整体分析，
  允许按钮的 `[7]` 分散在多条 PRINT 中。
- 可打印 ASCII 使用一字符一列的测量路径；中文、组合字符、代理对、控制字符
  继续走原有字素边界计算，tab 继续按当前位置展开。
- 区块生成时直接填好模型行地址，缓存仅保存一份投影，避免先构造内容 map、
  再为添加地址触发整份 map 的写时复制。历史裁剪时仍重新绑定地址，旧快照不变。
  普通非按钮行不再生成点击身份字符串。

新增可复现基准：

```sh
cmake --build --preset gcc-release --target bench_print
build/gcc-release/src/eraengine/bench_print 15
```

每项打印 10,000 行，预热一次、取 15 次中位数；开启生产使用的自动折行。
AST 案例先完成装载、解析和绑定，计时包含真实 REPEAT/REND、PRINT 和 RETURN；
纯 C++ 案例直接调用控制台。所有案例检查每次输出文本和输出次数，控制台案例
还核对首末行与总行数。UI 模型案例每 128 行发布一次，最后补一次 flush，
历史容量大于输出量。**这不是实际 QML 绘制或首帧延迟基准，也没有覆盖历史满容量滚动。**

基线 `18c7533`，本机 GCC 16.2.1、Qt 6.12.0、Release `-O3 -DNDEBUG`，LTO 关闭。
基线库在修改前构建保存；同一份基准分别用各自版本的头文件编译并链接对应库。
两者绑定同一 CPU 核，按基线/候选/候选/基线顺序运行。以下为第一对中位数，
第二对结果方向一致；本机仍运行其他桌面程序，数值只代表这个工作负载。

| 路径（10,000 行） | 基线 ms | 优化后 ms |
| --- | ---: | ---: |
| AST PRINTL → 信号接收 | 12.793 | 10.033 |
| AST PRINTFORML → 信号接收 | 38.600 | 35.188 |
| C++ 控制台，ASCII | 11.057 | 6.816 |
| C++ 控制台，中文混排 | 10.049 | 9.538 |
| C++ 控制台 + UI 模型 | 81.638 | 58.954 |
| AST PRINTL + UI 模型 | 95.318 | 70.550 |
| AST PRINTFORML + UI 模型 | 121.386 | 96.227 |

PRINTFORML 使用 `Status {123 + COUNT - COUNT}: ready`，保留运行时变量求值；
普通文本为 `Status 123: ready`，中文文本为 `状态 123：准备就绪`。
动态 PRINTFORMS 的二次 FORM 解析没有在这轮缓存，避免改变动态值和求值语义。

验证：Release 构建通过；suite_console、suite_language、suite_flow、test_qml_console
通过；test_unified 的全部 32 个脚本场景通过。新增 C++ 回归检查跨 PRINT 的按钮核、
裁头后的行地址、稳定点击身份及旧投影快照不被改写。现有测试覆盖 tab、Unicode、
折行、HTML、图片、PRINTN、PRINTW、SKIPDISP 与 DEBUGPRINT。

后续值得单独测量：满容量日志裁剪仍会从首行重建模型地址，QML 每个可见文本
span 仍有 Text / TextMetrics 对象。当前 QML 已有 ListView 委托复用和延迟跟随滚动，
不能把 C++ 模型加速直接换算成帧率提升。重复排版测量也仍存在，但需要连同 tab、
绝对定位 span、字号变化及续行失效规则一起设计，未在本轮引入几何缓存。


## GUI 线程分离候选实现（2026-11-25）

**验收状态：未完全通过，不能作为无回归完成交付。** 默认 GUI 已运行线程分离路径；
所有实现步骤均可构建，全量 CTest 与起始提交同为五个失败项（非零退出码仍记录为失败）。
P8 发现 offscreen 中位 input→echo 及 Wayland p99 input→echo 回归，Android / 实机遮挡矩阵
未完成。下列证据按实际结果列出，不把“与失败基线一致”写成“全量测试通过”。

### 线程及时间边界

- `Main.qml` 实例化 `ThreadedEraEngine`。它仅包含 GUI 的 `ConsoleBackend`、GuiManager、
  GameBaseData、EffectController 和 AudioPipelinePool 值镜像，以及投递接口；没有 GUI 端
  `VariableStorage` / ParseTable / Runner。原 `EraEngine` 作为整个 actor 移入
  `Emuera interpreter` QThread，其所有 QObject 值成员、ErbLoader、内部 ProcessState、
  watcher 和 timer 随父对象移动。
- 原 EraEngine 保留供 C++/CLI 的同步宿主使用；它仍然可构建。GUI 默认使用新接口，没有
  隐式按“有没有视图”选择解释器线程。同步 CLI 的 `setPacingEnabled(false)` 对外返回契约保留。
- P1：AWAIT、TWAIT、限时输入在挂起时启动解释器上下文的 PreciseTimer；不再连接
  `framePresented` 与状态机计时。取消/覆盖用原世代检查。UI 50ms fallback 仅完成 UI ack。
- P2：GUI 脏状态调用 `QQuickWindow::update()`，GUI 线程 `afterAnimating` drain，模型每周期
  合并通知。`frameMs` 是最大发布频率；节流 QTimer 仅唤醒 update，不直接 flush。
  QML 的输入呈现 ack 改由 frameSwapped，业务计时不依赖这个 ack。
  null/hidden 立即 drain；exposed但没有渲染回报时50ms drain fallback保证sink有限进展。
- P3：producer 的有界历史缓冲保持完整已完成行和一个可变尾行，发布不可变值快照；
  原子 queue depth 是脏标志。mailbox 最多两个快照，actor 最多另留一个合并快照，实测上限三。
  GUI `try_lock` drain，不等待 producer；输出满时仅暂停脚本 pump，actor 事件循环继续运行，
  限时回调不被 condition_variable 阻塞。只有本地信号连接处理每条 PRINT；没有 per-PRINT
  跨线程信号。所有批次中的 sprite dirty names 合并，避免吞掉像素失效。
- P5：paced resume 写状态与结果后只 schedulePump；GUI 输入/鼠标/文本宏均投递至 actor，
  原 ConsoleBackend 的输入校验、世代、回显和宏队列在同一 actor 内运行。SETTEXTBOX 与真实
  用户编辑通过单调时间戳排序，旧帧不能恢复旧文本。
- P4：4ms / 16384 指令短片，单调 clock 按 45% 工作占空比平滑补偿；不再看 printed 或帧剩余。
  `guard >64` 去除；原无限系统处理器安全阀保留。长耗时单条指令仍无法抢占。
- P7：文本 ink/advance/height 在 producer 摊平时计算，QML 删除 TextMetrics；ListView 的
  cacheBuffer 有视口上限。actor 历史裁头仅 removeFront，并按需重绑地址，不重建全部几何。
  默认 GUI clear 使用行区间删除，consumer 不再通过 reset 重新建历史表。
- name pool：每个 threaded engine 独立 NamePool，QtConcurrent 装载/校验任务显式借用其作用域；
  同步宿主保留 legacy pool。GUI 不持有解释器 VariableStorage 指针，也不读取其 QHash。
- D-Bus：解释器检查在 actor 运行，非本线程检查投递并延迟回复；diagBlocks/resize/screenshot
  通过 GUI host 投递，不在 actor 访问 QQuickItem。已实测 evalExpression、diagBlocks、
  screenshot 和 perf 的 D-Bus 返回成功。

### 与最初规范的差异

1. 实际共享点多于 name_interner/text_encoding：GraphicsStore 有全局 QHash，图像 provider 有
   atlas、解码缓存和 pinned 缓存，QML 还持有音频/后处理/配置对象。默认图像线程现在仅读取
   mutex 保护的 pinned QImage 副本，不碰 actor 的 live sprites/atlas；动态图更新先 pin 再发布。
   live SpriteG 被 dispose 时移除旧 pin，名字统一大写匹配。资源/GraphicsStore 全局单例仍限制
   同一进程同时运行多个游戏，不能声称只剩两个全局共享点。
2. 跨线程传的是完整值快照（带 flattened row QVariant 数据），不是最终的紧凑 span block 环。
   几何及行缓存属于 producer，Qt 值在写入时 detach；GUI 模型只读取自身值。快照队列深度
   有界，但字节上界取决于配置历史容量，未设置独立 byte quota。
3. 为避免业务 timeout 被背压阻塞，使用“暂停脚本 pump + 合并一个 pending 快照”，而不是
   阻塞 actor 的 Qt 事件循环。GUI 不使用 BlockingQueuedConnection。Actor 单条大任务仍可延后事件。
4. ConfigDialog 保存改异步 completion 信号；SettingsDialog 同样异步确认写盘。GUI 普通设置
   值是独立镜像。AudioPipelinePool/EffectController 通过值快照和命令投递连接。
5. benchmark 用 QQuickWindow C++ 实例时，QML `property Window` 会隐式收窄为 QML Window
   类型；已将 pacingWindow 改 var，保证 QQuickWindow 与 QML Window 都接入真实帧路径。
6. 中间构建因从暂存目录保留旧 mtime，曾误用旧 ABI 的测试对象并中断一次 CTest；已 touch
   重建所有依赖，正式步骤证据使用后续完整输出。没有把该次中断（rc143）计作通过。

### 分支与提交

`feature/gui-thread-separation` 从 master `9d401cf9` 切出，无历史改写。

```text
339bd16d P7: prepare glyph geometry and isolate producer state through bounded frame delivery
f51b933d Thread: isolate the interpreter behind bounded publication and GUI submission
eb0daaa3 P4: pace interpreter work with a monotonic duty quota
04d93d6a P5: defer paced script continuation after input delivery
9651421f P3: batch GUI model updates over the bounded console buffer
46b7ec78 P1/P2: start waits at suspension and publish on Quick frames
9d401cf9 异步刷新gui。
```

P8 最后提交包含 TimingSamples、可重放 benchmark、压力回归和本报告。

### 逐步构建与 CTest 证据

每步执行：

```sh
cmake --build --preset gcc-release --parallel 3
ctest --preset gcc-release
```

原始完整日志存于 `/tmp/emuera-gui-thread-task_8b75d50fb576/`。下方是实际输出尾部摘录，
日志名包含本步骤；CTest rc8 是失败，没有按“例外”忽略。

**起始 9d401cf9（独立归档重测）** (`true-baseline-all-build.log`, `true-baseline-ctest.log`)

```text
[183/184] Linking CXX executable src/tools/test_mcp
[184/184] Linking CXX executable src/tools/test_transport
build exit: 0
81% tests passed, 5 tests failed out of 27

The following tests FAILED:
	  7 - suite_loader (Failed)                             装载
	 14 - test_qml_console (Failed)                         QML
	 19 - test_save_variable_map (Failed)                   存储
	 20 - test_save_variable_map_hashseed (Failed)          存储
	 21 - test_unified (Failed)                             示例脚本
Errors while running CTest
ctest exit: 8
```

**P1/P2** (`p1-p2-final-build.log`, `p1-p2-final-ctest.log`)

```text
[8/9] Building CXX object CMakeFiles/appemuera.dir/build/gcc-release/.rcc/qmlcache/appemuera_src_qml_Console_qml.cpp.o
[9/9] Linking CXX executable appemuera
build exit: 0
81% tests passed, 5 tests failed out of 27

The following tests FAILED:
	  7 - suite_loader (Failed)                             装载
	 14 - test_qml_console (Failed)                         QML
	 19 - test_save_variable_map (Failed)                   存储
	 20 - test_save_variable_map_hashseed (Failed)          存储
	 21 - test_unified (Failed)                             示例脚本
Errors while running CTest
ctest exit: 8
```

**P3** (`p3-final-build.log`, `p3-final-ctest.log`)

```text
[78/79] Linking CXX executable src/tools/test_mcp
[79/79] Linking CXX executable src/tools/test_transport
build exit: 0
81% tests passed, 5 tests failed out of 27

The following tests FAILED:
	  7 - suite_loader (Failed)                             装载
	 14 - test_qml_console (Failed)                         QML
	 19 - test_save_variable_map (Failed)                   存储
	 20 - test_save_variable_map_hashseed (Failed)          存储
	 21 - test_unified (Failed)                             示例脚本
Errors while running CTest
ctest exit: 8
```

**P5** (`p5-build.log`, `p5-ctest.log`)

```text
[79/80] Linking CXX executable src/tools/test_transport
[80/80] Linking CXX executable src/tools/test_mcp
build exit: 0
81% tests passed, 5 tests failed out of 27

The following tests FAILED:
	  7 - suite_loader (Failed)                             装载
	 14 - test_qml_console (Failed)                         QML
	 19 - test_save_variable_map (Failed)                   存储
	 20 - test_save_variable_map_hashseed (Failed)          存储
	 21 - test_unified (Failed)                             示例脚本
Errors while running CTest
ctest exit: 8
```

**P4** (`p4-build.log`, `p4-ctest.log`)

```text
[115/116] Linking CXX executable src/tools/test_mcp
[116/116] Linking CXX executable src/tools/test_transport
build exit: 0
81% tests passed, 5 tests failed out of 27

The following tests FAILED:
	  7 - suite_loader (Failed)                             装载
	 14 - test_qml_console (Failed)                         QML
	 19 - test_save_variable_map (Failed)                   存储
	 20 - test_save_variable_map_hashseed (Failed)          存储
	 21 - test_unified (Failed)                             示例脚本
Errors while running CTest
ctest exit: 8
```

**搬线程** (`thread-step5-build.log`, `thread-step5-ctest.log`)

```text
[51/52] Building CXX object src/eraengine/CMakeFiles/suite_system.dir/test/suite_system.cpp.o
[52/52] Linking CXX executable src/eraengine/suite_system
build exit: 0
81% tests passed, 5 tests failed out of 27

The following tests FAILED:
	  7 - suite_loader (Failed)                             装载
	 14 - test_qml_console (Failed)                         QML
	 19 - test_save_variable_map (Failed)                   存储
	 20 - test_save_variable_map_hashseed (Failed)          存储
	 21 - test_unified (Failed)                             示例脚本
Errors while running CTest
ctest exit: 8
```

**P7** (`p7-delivery-build.log`, `p7-delivery-ctest.log`)

```text
[79/80] Linking CXX executable src/tools/test_mcp
[80/80] Linking CXX executable src/tools/test_transport
build exit: 0
81% tests passed, 5 tests failed out of 27

The following tests FAILED:
	  7 - suite_loader (Failed)                             装载
	 14 - test_qml_console (Failed)                         QML
	 19 - test_save_variable_map (Failed)                   存储
	 20 - test_save_variable_map_hashseed (Failed)          存储
	 21 - test_unified (Failed)                             示例脚本
Errors while running CTest
ctest exit: 8
```

**P8 最终** (`delivery-final-build.log`, `delivery-final-ctest.log`)

```text
[56/57] Linking CXX executable src/tools/test_mcp
[57/57] Linking CXX executable src/tools/test_transport
build exit: 0
81% tests passed, 5 tests failed out of 27

The following tests FAILED:
	  7 - suite_loader (Failed)                             装载
	 14 - test_qml_console (Failed)                         QML
	 19 - test_save_variable_map (Failed)                   存储
	 20 - test_save_variable_map_hashseed (Failed)          存储
	 21 - test_unified (Failed)                             示例脚本
Errors while running CTest
ctest exit: 8
```

五个已知失败为 suite_loader、test_qml_console、test_save_variable_map、
test_save_variable_map_hashseed、test_unified。原有 CJK 宽度断言（33 vs28，136 vs112）和
内置变量 day 声明碰撞断言仍失败；这次没有修改断言来掩盖。QML 最终新增线程回归全部通过，
原 QML 一项失败/六项 skip 保留；最终 QML 为231 passed、1 failed、6 skipped。完整归档原提交的重测日志为
`true-baseline-all-build.log` / `true-baseline-ctest.log`，排除基线 benchmark 路径错误的影响。

新增回归包括：没有 presenter 的限时输入、隐藏窗口的 deadline、真实文本框编辑/多段宏、
1000 按钮、运行期精灵 pin 及 dispose、原始输入 spelling、队列满/唤醒/关闭，以及独立 name pool。

### P8：可重复命令与实测

环境：Linux 7.3.5-1-default x86_64，AMD Ryzen 5 9600X，GCC 16.2.1，Qt 6.12.0 Release。
测试机不是隔离性能实验机；Wayland 窗口可能被桌面其它窗口遮挡。单次对照无法推出普遍的帧率结论。

原基线通过 `git archive 9d401cf9` 放到临时目录，独立配置/构建，未切换工作分支或覆写源文件。
最早 baseline-bench.rc127 来自错误的 test/bench_print 路径，不是性能数据；本报告采用以下
正确路径的原库及当前库实测，二者 benchmark 输出校验退出均为0：

```sh
# 用 task-specific 路径，不重用 HOME 等系统变量。
base_dir=/tmp/emuera-gui-thread-task_8b75d50fb576/baseline-src
mkdir -p "$base_dir"
git archive 9d401cf9 | tar -x -C "$base_dir"
(cd "$base_dir" && cmake --preset gcc-release &&
 cmake --build --preset gcc-release --parallel 3 --target bench_print)
python3 src/eraengine/test/run_thread_bench.py \
  --baseline-build "$base_dir/build/gcc-release" \
  --current-build build/gcc-release \
  --platform offscreen --samples 100 --windows 150 \
  --output /tmp/emuera-thread-bench-offscreen
# 同样参数另跑 --platform wayland；需要一个可用的 Wayland session。
```

`bench_gui_thread` 不注册为耗时断言型 CTest；可单独运行：

```sh
QT_QPA_PLATFORM=offscreen QSG_RENDER_TIMING=1 \
QT_LOGGING_RULES='qt.scenegraph.time.renderloop=true' \
build/gcc-release/src/eraengine/bench_gui_thread 100
build/gcc-release/src/eraengine/bench_print 15
```

同一个 harness 分别编译/链接原库和当前库；15,000 条 PRINTFORML，默认约5000行历史（批裁剪
允许31行余量），800×600，18px 字体，每100行 AWAIT1，随后100次输入直到实际 frameSwapped。
input→model 是“脚本 echo 所在模型通知”，input→frame 是“该 echo 之后的实际 frameSwapped”；
submit 是 GUI API 调用的耗时，三者没有混用。分位数使用 nearest-rank。
QSG render 是日志中每次合成的耗时，不等同于两帧之间的 wall interval。

**bench_print 中位时间（ms / 10000 行，15次计样，另有一次预热）**

| case | 9d401cf9 | 当前 |
|---|---:|---:|
| AST PRINTL, signal | 9.321 | 9.339 |
| AST PRINTFORML, signal | 29.253 | 29.348 |
| C++ console, ASCII | 6.977 | 7.171 |
| C++ console, CJK | 10.054 | 10.003 |
| C++ console + UI model | 60.038 | 59.044 |
| AST PRINTL + UI model | 70.760 | 70.971 |
| AST PRINTFORML + UI model | 90.794 | 91.272 |

这是同步 C++ 模型基准，不包含 QML/vsync，也不经过 actor mailbox；不能用它证明 GUI 帧率改善。

**实际 GUI / QSG 对照**（括号为 p50 / p95 / p99；µs 与 ms 分开标注）

offscreen，summary：`/tmp/emuera-gui-thread-task_8b75d50fb576/repro-offscreen/summary.json`，选用的成功对照两侧运行退出码均为0。 最终代码完整重放成功。

| 指标 | 9d401cf9 | 当前 |
|---|---:|---:|
| QSG render (ms) | 1.0 / 2.0 / 6.0 | 1.0 / 8.0 / 10.0 |
| frameSwapped 间隔 (µs) | 6843.912 / 184177.311 / 192296.253 | 15762.227 / 64866.521 / 70277.833 |
| 输入→echo frame (µs) | 6674.338 / 171417.195 / 179198.133 | 44639.306 / 46823.889 / 47488.646 |
| 输入→echo model (µs) | 244.606 / 114180.484 / 121290.093 | 37956.691 / 39271.195 / 39886.919 |
| 输入提交调用 (µs) | 157.931 / 307.326 / 369.033 | 1.513 / 2.475 / 3.707 |
| 呈现 ack 延迟 (µs) | 4143.416 / 41782.412 / 49126.667 | 6708.825 / 8722.492 / 9529.911 |
| 模型插入 begin/end (µs) | 17.323 / 92.547 / 232.733 | 112.514 / 167.369 / 207.926 |
| >33.333ms 间隔次数 | 29 | 75 |
| 发布队列峰值 | 无跨线程队列 | 3（2 queued + 1 pending） |

wayland，summary：`/tmp/emuera-gui-thread-task_8b75d50fb576/repro-wayland/summary.json`，选用的成功对照两侧运行退出码均为0。 Wayland仅较早参考数据，见下方证据限制。

| 指标 | 9d401cf9 | 当前 |
|---|---:|---:|
| QSG render (ms) | 0.0 / 2.0 / 26.0 | 0.0 / 9.0 / 51.0 |
| frameSwapped 间隔 (µs) | 13369.677 / 219562.542 / 325653.61 | 23232.432 / 83700.28 / 207127.716 |
| 输入→echo frame (µs) | 13342.676 / 213571.555 / 223828.541 | 51952.08 / 182435.031 / 310130.249 |
| 输入→echo model (µs) | 447.463 / 135026.208 / 142448.722 | 45605.787 / 174571.987 / 203042.261 |
| 输入提交调用 (µs) | 299.07 / 569.084 / 662.823 | 1.392 / 1.993 / 2.615 |
| 呈现 ack 延迟 (µs) | 6061.35 / 51610.971 / 64152.5 | 6765.833 / 9601.897 / 47771.264 |
| 模型插入 begin/end (µs) | 33.965 / 107.615 / 152.561 | 115.71 / 193.439 / 260.496 |
| >33.333ms 间隔次数 | 36 | 125 |
| 发布队列峰值 | 无跨线程队列 | 3（2 queued + 1 pending） |

33.333ms 是以60Hz为参考的固定统计阈值，**不是测得的显示器刷新周期**；窗口没有连续动画，
按需刷新且基线/当前实际帧数不同，故这个计数也不能直接等同游戏 jank 概率。

当前 offscreen 的 actor slice 为251次，p50/p95/p99 = 668.734/1255.513/1610.339µs；
producer publication 为707次，629.67/2056.058/2366.35µs；GUI drain 为278次，
305.943/2078.722/2699.354µs。consumer lineFlattenBuilds=0，documentRowBuilds=0；
producer documentRowBuilds=15200，即15,000洪水行及200条输入/脚本echo，不因满历史裁头重建全表。
队列峰值3、脏行峰值100、结束深度可为1（下一轮 INPUT 状态仍待发布）。

**未达到的性能验收：** offscreen 提交调用 p99/最大值分别为
3.707/4.399µs，小于100µs，且 input→echo 的长尾改善；
但中位输入→呈现从6674.338µs升至44639.306µs。
较早 Wayland 样本中输入→呈现 p99 从223828.541µs升至310130.249µs，
QSG render p99从26.0ms升至51.0ms。
不能宣称“所有延迟改善”或“所有帧时间改善”。完整值快照仍会在 GUI 比较历史，
按需输入快照与节流帧之间仍有等待，需要继续优化。

**Wayland证据限制：** 上表为较早成功对照，summary已保存为
`/tmp/emuera-gui-thread-task_8b75d50fb576/wayland-reference-summary.json`。
加入exposed-but-stalled presenter fallback后的最终重跑，原基线在外层55秒命令期限内未完成，
该重跑没有得到一组新的有效对照，不能当作最终Wayland性能通过证据。
最终代码的可重复完整性能对照是offscreen；原测试代码含真实窗口frameSwapped路径，
但软件offscreen没有物理vsync，不能用其数据代替Wayland实机完成验收。

### 反模式逐项自查

| 项目 | 当前结论 / 位置 |
|---|---|
| ack 起算业务超时 | 已去除；system_state_machine.cpp armTimedWait 立即注入计时器，framePresented 无状态机连接 |
| 帧数/0ms次数当时间 | 未使用；deadline 使用 Qt monotonic timer，配额为 QElapsedTimer；0ms仅用于普通事件投递 |
| per PRINT 跨线程信号/flush | 默认 actor 没有；输出到本地 backend 后快照入 mailbox，GUI每帧 drain |
| 视图/最小化决定业务时间 | 限时回归已覆盖 null/hidden；timer和pump不读视图，隐藏仅改变 drain/presentation；实机遮挡仍未覆盖 |
| 帧剩余预算 | 已去除；45%单调工作配额，与 printed/FPS 无关 |
| GUI折行/字素测量/整表reset | 默认 actor 在 producer做wrap/ink，QML无TextMetrics；GUI稳定行按需改地址，clear为行删除；保留legacy模型仍有reset代码但不是默认actor路径 |
| 裸16ms QTimer直接flush | 默认GUI已去除；publicationWake仅请求Quick update，afterAnimating执行drain；producer queued flush和audio mixer是各自独立逻辑 |
| GUI/解释器共享VariableStorage QHash | 已消除；GUI facade只含presentation类型，storage/runner/parse table都属于actor；对象指针不暴露给QML |

D-Bus 额外实测日志 `dbus-owner-check.log` 返回 rc0，包含 state、evalExpression、diagBlocks、
saveScreenshot、perf；截图 `thread-dbus-screenshot.png` 已打开检查。

### 剩余风险与未完成项

- 五个基线失败仍导致 CTest rc8；按原任务“任何非零都失败”的口径，验收未通过。
- 上述中位输入延迟和 Wayland 长尾回归未修复，不能用 offscreen p99 的改善掩盖。
- 仍发布/比较完整 Qt 值快照，虽几何和 producer 裁头增量化，GUI compare/copy成本仍随历史增长；
  需后续改为显式 serial 区间快照并减少状态重复发布。没有宣称这是最终紧凑 span block 队列。
- NamePool 每actor独立，但 GraphicsStore、ResourceImageProvider 和 text_encoding 仍含进程全局状态；
  当前默认单活动游戏安全路径不代表支持同进程多个 actor 同时运行不同游戏。
- 图片 provider 会用 mutex读取 pinned缓存；在异步图像加载线程，未把renderer变成等待live解释器的
  BlockingQueuedConnection。巨大图片/缓存淘汰与多游戏并发仍需专门压测。
- 45%配额不能抢占单条耗时原生函数、I/O、解析或存档；这些任务仍可拖延actor timer，需逐类分片。
- 已覆盖1000按钮、满历史、hidden/null、动态sprite创建/失效；未完成 Android低端实机、真实窗口
  minimized/occluded长期循环、动画sprite持续洪水、QML profiler/batches全矩阵，也未跑TSan。
- Wayland结果受桌面合成器和窗口遮挡影响；报告同时提供稳定offscreen结果，并保留所有原始日志。
- GUI 关闭等待actor完成当前命令；在长I/O中仍可能延后关闭。未引入不安全的QThread::terminate。


## 线程分离复修验收（2026-11-25）

**结果：仍为 failed，未达到本轮“所有 median/p95/p99 均不劣化”口径。** 固定约38ms等待已消除，
输入→model 已是亚毫秒；offscreen 输入→frame 中位数仍比指定6674µs上限高约231.230µs，
model 中位数比同轮基线高185.864µs，QSG render p99仍高1ms。没有把这些差距算作通过。

原分支及七个提交保留，没有重开或重写：
`feature/gui-thread-separation`，本次追加 `7e45c2c5 P0`、`56e31e99 P1` 和最后的 P2 证据提交。
完整日志在 `/tmp/emuera-thread-followup/`，原9d401cf9独立基线库仍在
`/tmp/emuera-gui-thread-task_8b75d50fb576/baseline-src/build/gcc-release`。

### 已定位和修复

**P0 输入优先片。** 临时单调时间戳跟踪（`trace.log`，本地跟踪代码已移除）显示：
已接受输入在 `schedulePump()` 中反复因未消费显示快照而推迟，`remaining=0`，故本样本不是
45%工作配额欠账；GUI tick释放背压后脚本输出echo，echo又等下一次节流帧。
输入恢复得到一片有界优先执行，旧 pump ticket 作废；不在GUI或输入事件中同步执行脚本。
片末flush并通过mailbox替换完整响应，向GUI仅投递一次“drain后update”，避免多等一次polish。
P0独立构建rc0，CTest仍为原五项失败；该步model中位数约1.4ms，随后P1将其降到亚毫秒。

**P1 serial区间。** `ConsoleBackend` 不再捕获整个 `m_buffer` 或整个 document rows；
publication携带最低未确认dirty serial开始的suffix、结构元数据、epoch和版本号。
GUI仅对这个区间调用 `applyPublishedTail()` / `setTail()`；头部裁剪、尾删、serial洞、清屏
重置和过期快照都保留确定行为。一个原子ack版本号驱动producer回收dirty journal；最多64条
描述符，超出时合并最旧区间。未确认的范围会重传，因此允许mailbox合并/丢弃中间版本，且不会
丢掉较早dirty范围。低频布局设置改变仍可使整个文档成为dirty，这是显式失效而非逐帧比较。
图片索引仅按受影响锚点重绑sourceRow，补了裁头后保留图片的回归。

配置对话框数据改为装载/配置变更时构造，音频和effect镜像通过版本号跳过未变化通知；
TimingSamples分位数快照以100ms间隔准备，不在每次交互响应中排序所有样本。
GUI `lineFlattenBuilds=0`、`documentRowBuilds=0`；普通洪水结束actor约15200行摊平。
累计重传行数可以大于实际新行数，仍然是dirty serial范围，没有宣称每行只传一次。

**P2 全局资源域。** 新 `RuntimeDomainLease` 是 EraEngine 的首个成员，在变量、图像、编码
成员初始化前获取资源域；threaded actor 必须独占，拒绝第二actor或任意legacy EraEngine，
legacy同步宿主也不能跨线程并存。拒绝通过明确logic_error实现，测试断言正反方向拒绝及
释放后可重新构造。GraphicsStore/ResourceImageProvider/text_encoding 仍是进程级，产品明确
不支持同进程多actor；该限制现在由构造入口强制执行，而非“当前只开一个”的口头假设。

### 构建与功能验证

命令始终为：

```sh
cmake --build --preset gcc-release --parallel 3
ctest --preset gcc-release
```

**P0** — `p0-build.log`, `p0-ctest.log`

```text
[107/108] Linking CXX executable src/tools/test_transport
[108/108] Linking CXX executable src/tools/test_mcp
build rc=0
81% tests passed, 5 tests failed out of 27

The following tests FAILED:
	  7 - suite_loader (Failed)                             装载
	 14 - test_qml_console (Failed)                         QML
	 19 - test_save_variable_map (Failed)                   存储
	 20 - test_save_variable_map_hashseed (Failed)          存储
	 21 - test_unified (Failed)                             示例脚本
Errors while running CTest
ctest rc=8
```

**P1** — `p1-final-build.log`, `p1-final-ctest.log`

```text
[40/41] Building CXX object src/eraengine/CMakeFiles/suite_loader.dir/test/suite_loader.cpp.o
[41/41] Linking CXX executable src/eraengine/suite_loader
build rc=0
81% tests passed, 5 tests failed out of 27

The following tests FAILED:
	  7 - suite_loader (Failed)                             装载
	 14 - test_qml_console (Failed)                         QML
	 19 - test_save_variable_map (Failed)                   存储
	 20 - test_save_variable_map_hashseed (Failed)          存储
	 21 - test_unified (Failed)                             示例脚本
Errors while running CTest
ctest rc=8
```

**P2 最终** — `accepted-build.log`, `accepted-ctest.log`

```text
[51/52] Linking CXX executable src/tools/test_mcp
[52/52] Linking CXX executable src/tools/test_transport
build rc=0
81% tests passed, 5 tests failed out of 27

The following tests FAILED:
	  7 - suite_loader (Failed)                             装载
	 14 - test_qml_console (Failed)                         QML
	 19 - test_save_variable_map (Failed)                   存储
	 20 - test_save_variable_map_hashseed (Failed)          存储
	 21 - test_unified (Failed)                             示例脚本
Errors while running CTest
ctest rc=8
```


最终benchmark的QML profiler条件编译保护另经 `accepted-harness-build.log` 全量构建rc0；
独立发布/输入通道 `accepted-channel.log` rc0、250轮通过。该条件编译只影响显式启用的benchmark
调试服务，不改变上面CTest覆盖的引擎代码。

原独立归档9d401cf9同为 build rc0、CTest rc8、22/27通过，五个失败项完全相同：
suite_loader、test_qml_console、test_save_variable_map、test_save_variable_map_hashseed、test_unified。
未修改这些既有失败断言。新增dirty-range裁头/尾删/epoch/旧版本、图片锚点、资源域排斥检查通过。
QML线程输入宏、隐藏窗口、1000按钮、像素失效回归仍通过。

### 相同原库/新库重放

环境和原报告相同：GCC16.2.1、Qt6.12 Release、Ryzen5 9600X、Linux7.3.5。
正常矩阵为15000 PRINTFORML、约5000行历史、800×600根Item、18px字体、100次输入，直到
真实frameSwapped采样。Wayland合成器可能把顶层测试窗口铺大，报告parentSize记录其实际大小；
根Item仍固定800×600，两侧条件一致。offscreen是软件渲染，没有物理vsync。

```sh
base_build=/tmp/emuera-gui-thread-task_8b75d50fb576/baseline-src/build/gcc-release
python3 src/eraengine/test/run_thread_bench.py --baseline-build "$base_build" \
  --platform offscreen --output /tmp/emuera-thread-offscreen
python3 src/eraengine/test/run_thread_bench.py --baseline-build "$base_build" \
  --platform wayland --output /tmp/emuera-thread-wayland
```

以下每格是p50 / p95 / p99，原始精度保留。正常对照文件为
`final-offscreen/summary.json` 和 `final-wayland/summary.json`，对应运行退出均为0。

**offscreen 正常洪水**

| 指标 | 9d401cf9 | 当前 |
|---|---:|---:|
| input→model (us) | 239.246 / 115270.797 / 121041.504 | 425.11 / 786.269 / 950.501 |
| input→frame (us) | 6602.492 / 168679.866 / 178037.419 | 6905.23 / 7543.655 / 8615.889 |
| GUI提交调用 (us) | 150.065 / 271.037 / 354.515 | 1.403 / 1.944 / 3.216 |
| frame间隔 (us) | 6853.801 / 188185.828 / 200661.242 | 7280.934 / 61560.083 / 66024.901 |
| QSG render (ms) | 1.0 / 4.0 / 4.0 | 0.0 / 3.0 / 5.0 |
| ack (us) | 4176.208 / 39514.361 / 43850.244 | 2919.504 / 3194.598 / 3431.649 |
| queue peak | 无跨线程队列 | 3 |

**wayland 正常洪水**

| 指标 | 9d401cf9 | 当前 |
|---|---:|---:|
| input→model (us) | 307.757 / 120512.225 / 125124.896 | 550.419 / 1028.921 / 1190.989 |
| input→frame (us) | 13272.232 / 185318.704 / 191805.215 | 13318.501 / 13710.367 / 13769.37 |
| GUI提交调用 (us) | 197.086 / 398.259 / 568.764 | 1.452 / 2.595 / 2.825 |
| frame间隔 (us) | 13342.456 / 196485.364 / 342005.256 | 13358.998 / 60968.275 / 67665.357 |
| QSG render (ms) | 0.0 / 1.0 / 13.0 | 4.0 / 13.0 / 13.0 |
| ack (us) | 4408.612 / 47207.982 / 50489.256 | 8868.079 / 9341.462 / 9482.671 |
| queue peak | 无跨线程队列 | 3 |

offscreen本次model中位数425.110µs，对照239.246µs，差185.864µs；frame6905.230µs，
比同轮6602.492µs高302.738µs，比指定6674µs上限高231.230µs。QSG render p99 5ms对4ms。
这些差距虽远小于原固定38ms，但仍不符合严格口径。
Wayland echo长尾显著改善且QSG p99保持13ms，但model和frame中位数仍稍高，QSG中位数也未改善。
所有模型/呈现长尾统计使用实际值，没有用提交调用的微秒数替代可见echo延迟。
`bench_print 15` 同一runner同时运行并验证两侧结果，`*-print.log`保留真实输出；它不代表GUI帧率。

### QML profiler证据与撤回实验

为定位QSG p99残差，benchmark支持只在显式设置 `EMUERA_BENCH_PROFILE_PORT` 时启用QML profiler；
常规运行不启用调试服务，profile只绑定127.0.0.1。采集命令：

```sh
EMUERA_BENCH_PROFILE_PORT=3772 QT_QPA_PLATFORM=offscreen \
build/gcc-release/src/eraengine/bench_gui_thread 100
/usr/lib64/qt6/bin/qmlprofiler -a 127.0.0.1 -p 3772 -o /tmp/threaded-profile.qtd \
  --include creating,binding,handlingsignal,javascript,scenegraph
```

`threaded-before-coalesce.qtd`、`profile-before-coalesce-summary.json` 定位到
Console.qml的LineDelegate.blocks（约253行）、行内Repeater（约265行）、scrollToTail→forceLayout
（约695行），以及每次等待的onPresentationRequested→showCurrent（约71行）。
这组trace中QtQuick/Item区块创建计数基线2540、候选6272，followOutput调用118对175。
inclusive时间含嵌套，不能直接相加当wall time；不把带profiler的延迟当作正式benchmark分位数。

尝试在有pending快照时再合并最多512行才背压，profile里同类blocks绑定计数降至1087，
基线该次为1608（`profile-summary.json`、`threaded-profile.qtd`）。但正式单独对照
`coalesced-offscreen/summary.json` 的QSG p99为11ms、基线6ms，虽然frame/model长尾更好，
仍主动撤回这个实验。最终代码继续采用较小块的已有背压规则，队列最多3个快照。
Profiler已经把剩余问题定位到ListView布局、Repeater区块重建与showCurrent同步布局；
本轮未完成将这些委托重建彻底消除的实现，故没有宣称QSG项已通过。

### 遮挡长期循环与动画sprite洪水

增加了两个可重放场景。`--sprites` 创建两帧动画sprite，每100条文本插入一个sprite、变更G源，
并启用10ms动画timer。`--occluded-ms 30000` 让脚本独立按时间持续输出30秒，另一个不取输入
的黑色QQuickWindow每500ms覆盖/撤下；覆盖窗口按实际parent geometry调整尺寸，保持parent
本身visible/exposed，从而覆盖“有视图但被挡住”的路径。结束后完成100次真实输入/呈现。
不是用隐藏窗口代替这组真实Wayland遮挡；offscreen中覆盖只是软件对应场景，不能当物理遮挡。

```sh
python3 src/eraengine/test/run_thread_bench.py --baseline-build "$base_build" \
  --platform offscreen --sprites --output /tmp/emuera-sprite-offscreen
# 另跑 --platform wayland
python3 src/eraengine/test/run_thread_bench.py --baseline-build "$base_build" \
  --platform wayland --occluded-ms 30000 --output /tmp/emuera-cover-wayland
# 另跑 --platform offscreen
```

普通sprite洪水使用 `p2-sprite-offscreen` / `p2-sprite-wayland`；
30秒遮挡使用 `p2-cover-offscreen` / `p2-cover-full-wayland`。四组原库/新库均rc0，队列峰值均3。

**sprite / offscreen**

| 指标 | 9d401cf9 | 当前 |
|---|---:|---:|
| input→model (us) | 238.114 / 112574.023 / 124899.432 | 454.125 / 1116.878 / 1293.274 |
| input→frame (us) | 6663.669 / 169091.89 / 181406.96 | 6896.092 / 7251.58 / 8597.394 |
| GUI提交调用 (us) | 144.756 / 268 / 353.954 | 1.523 / 2.034 / 2.465 |
| frame间隔 (us) | 6743.872 / 185590.231 / 196097.044 | 7257.691 / 62475.891 / 69049.669 |
| QSG render (ms) | 1.0 / 2.0 / 4.0 | 0.0 / 4.0 / 4.0 |
| ack (us) | 3965.016 / 42448.354 / 45226.068 | 2189.042 / 3166.745 / 3333.232 |
| queue peak | 无跨线程队列 | 3 |

**sprite / Wayland**

| 指标 | 9d401cf9 | 当前 |
|---|---:|---:|
| input→model (us) | 413.578 / 124892.9 / 133830.332 | 691.778 / 1641.678 / 1990.653 |
| input→frame (us) | 13310.326 / 188370.659 / 202926.77 | 13314.243 / 13887.095 / 14635.1 |
| GUI提交调用 (us) | 266.969 / 428.777 / 894.845 | 1.703 / 2.886 / 5.2 |
| frame间隔 (us) | 13253.958 / 202932.15 / 357135.166 | 13365.39 / 65102.536 / 69980.834 |
| QSG render (ms) | 0.0 / 13.0 / 14.0 | 2.0 / 13.0 / 13.0 |
| ack (us) | 5030.016 / 46684.778 / 51406.786 | 8143.199 / 9165.717 / 9564.367 |
| queue peak | 无跨线程队列 | 3 |

**30秒覆盖 / offscreen**

| 指标 | 9d401cf9 | 当前 |
|---|---:|---:|
| input→model (us) | 226.682 / 123471.621 / 129342.86 | 435.921 / 925.324 / 1166.713 |
| input→frame (us) | 6726.78 / 181935.947 / 187060.914 | 6845.996 / 7486.357 / 10631.26 |
| GUI提交调用 (us) | 138.283 / 312.115 / 462.551 | 1.373 / 1.924 / 2.775 |
| frame间隔 (us) | 147121.953 / 345058.221 / 367249.351 | 59890.293 / 64292.693 / 67975.262 |
| QSG render (ms) | 1.0 / 2.0 / 3.0 | 3.0 / 4.0 / 5.0 |
| ack (us) | 4092.228 / 42519.871 / 47211.501 | 2562.664 / 3086.031 / 3235.296 |
| queue peak | 无跨线程队列 | 3 |

baseline: 覆盖周期30，覆盖期间模型通知285425，实际31946ms，窗口旧日志未记录/覆盖旧日志未记录。

threaded: 覆盖周期30，覆盖期间模型通知255，实际30827ms，窗口旧日志未记录/覆盖旧日志未记录。

**30秒全尺寸覆盖 / Wayland**

| 指标 | 9d401cf9 | 当前 |
|---|---:|---:|
| input→model (us) | 340.639 / 121212.266 / 129908.788 | 690.817 / 1140.323 / 1380.181 |
| input→frame (us) | 13264.509 / 180500.702 / 194099.597 | 13323.05 / 13773.138 / 13939.896 |
| GUI提交调用 (us) | 222.043 / 419.299 / 576.198 | 1.663 / 3.226 / 4.218 |
| frame间隔 (us) | 13392.503 / 354435.011 / 399340.337 | 13778.217 / 64650.485 / 69264.949 |
| QSG render (ms) | 0.0 / 13.0 / 13.0 | 1.0 / 13.0 / 13.0 |
| ack (us) | 4462.595 / 42634.459 / 48640.284 | 8061.523 / 8938.624 / 10874.524 |
| queue peak | 无跨线程队列 | 3 |

baseline: 覆盖周期30，覆盖期间模型通知304821，实际32499ms，窗口1896x1033/覆盖1896x1033。

threaded: 覆盖周期30，覆盖期间模型通知239，实际31525ms，窗口1896x1033/覆盖1896x1033。

覆盖期间模型通知次数在两种实现中含义不同：基线还有逐行源模型通知，新路径是批量区间通知，
不能把通知数当成执行行数。最终Wayland逻辑行数在summary的finalLogicalLines中，显示脚本
持续独立推进；两侧parent/cover均1896×1033，根Item仍800×600。Android低端实机本轮没有可用设备，
未补这组数据；不把桌面软件结果外推为Android性能结论。

### ThreadSanitizer

使用单独的临时build，不修改正式preset：

```sh
cmake -S . -B /tmp/emuera-thread-followup/tsan-build -G Ninja \
 -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_CXX_COMPILER=g++ \
 -DCMAKE_CXX_FLAGS='-fsanitize=thread -g -O1' \
 -DCMAKE_SHARED_LINKER_FLAGS=-fsanitize=thread -DCMAKE_EXE_LINKER_FLAGS=-fsanitize=thread \
 -DEMUERA_BUILD_BENCHMARKS=ON
cmake --build /tmp/emuera-thread-followup/tsan-build --parallel 3 --target test_publication_thread
TSAN_OPTIONS='halt_on_error=1:ignore_noninstrumented_modules=1:log_path=/tmp/emuera-thread-followup/tsan-final-report' \
 /tmp/emuera-thread-followup/tsan-build/src/eraengine/test_publication_thread
```

实际Tsan build rc0、运行rc0，输出：

```text
publication/input rounds=250 final=1 errors=0 queuePeak=1 result=PASS
```

该用例使用真实ConsoleBackend、dirty-range publication、mailbox、输入解析/回显及历史裁剪；
actor和GUI侧分别只触碰自己的backend，std同步明确交接250轮输入。未过滤的初次运行rc66，
报告落在未插桩QtCore的隐式共享/类型注册内部；完整QML用例还先报告QtDBus内部跨线程分配释放，
`ignore_noninstrumented_modules=1`重试QML时触发Tsan自身thread registry CHECK。
原始`tsan-report.*`、`tsan-channel-report.*`、`tsan-filtered.*`及日志全部保留。

因此只能报告：**工程自身已插桩的console发布/输入通道用例通过，系统Qt库没有被Tsan证明无竞态**。
没有添加应用源码抑制项，也没有删去失败报告。若要完成全QML/D-Bus无过滤Tsan验收，需要同样
插桩构建Qt6及插件；本轮未完成该环境构建。

### 明确未完成项

- 严格分位数验收仍失败：offscreen model median +185.864µs，frame比指定上限+231.230µs；
  QSG render p99 +1ms；Wayland的中位数也并非全部不劣化。需要继续减少GUI同步布局和区块重建，
  不能把这些小差距称为统计意义上的通过。
- 进程级全局状态采用明确排他，不提供多actor并行能力；若产品需要多游戏并行，要继续拆分
  GraphicsStore、atlas/provider和encoding域，而不是去掉排他检查。
- 全QML/D-Bus的无过滤TSan未通过；仅独立instrumented console协议通过。
- Android低端设备矩阵未跑；真实桌面覆盖和sprite洪水已补，不宣称完成Android验证。


## 第三轮：交错测量与稳定区块委托（2026-11-25）

**结果：A 的一帧包络判定通过，B 的原有 QSG 总帧耗时口径仍未全部通过；总体验收 failed。**
不再用0.19–0.30ms的单次中位数差距判失败，也不把稳定的actor开销归为噪声。
剩余失败仅涉及B：offscreen第2/3组QSG p95为3ms对2ms，高1ms；Wayland的QSG总帧
p50三组均11ms对0ms，高11ms（阶段日志显示主要为swap等待）。实际render字段均为
亚毫秒取整后的0ms，但本次没有把原总帧指标换名后宣称通过。

沿用 `feature/gui-thread-separation`，此前十个提交没有改写。A提交为 `e3898e70`；
B为本节对应后续提交。日志目录 `/tmp/emuera-thread-round3/`。

### A：3组 A/B 交错与原始数据

更新 `run_thread_bench.py` 默认每侧3次、执行顺序严格A1 B1 A2 B2 A3 B3，编译器、头文件、
QML及共享库分别来自原9d401cf9和候选。每次结束立即写`.rc`及独立JSON，后续中断不会吞掉
已完成样本。不把不同帧数的run混合计算分位数；报告每次分位数及run间最小、最大、极差。

正常场景仍为15000 PRINTFORML、5000行历史、800×600根Item、18px、100次输入、实际frameSwapped。
改前交错位于before-offscreen / before-wayland，改后位于after-offscreen / after-wayland；
每个平台每个阶段共6次成功rc0，benchmark未与本轮CTest/构建并行执行。
Profiler另行采集，不把开启profiler的运行混入6次正式对照。

```sh
base_build=/tmp/emuera-gui-thread-task_8b75d50fb576/baseline-src/build/gcc-release
python3 src/eraengine/test/run_thread_bench.py --baseline-build "$base_build" \
 --platform offscreen --runs 3 --samples 100 --windows 150 --output /tmp/round3-offscreen
python3 src/eraengine/test/run_thread_bench.py --baseline-build "$base_build" \
 --platform wayland --runs 3 --samples 100 --windows 150 --frame-us 13333.333 --output /tmp/round3-wayland
```

显示器实际为1920×1080、75Hz（`monitors.json`）。runner的默认显式预算为60Hz的16666.667µs，
它没有把软件offscreen刷新频率当成物理vsync。另附 `round3-frame-envelope.json` 将Wayland预算
收窄为75Hz的13333.333µs，所有原始样本不变、候选仍全部在包络内。可用上面参数直接重算。
“极差∪±一帧”在工具中明确表示 `[max(0,baseline最小值−frame),baseline最大值+frame]`。

原始6次summary已一并提交；每个文件同时保存执行顺序、逐run完整summary、所有分位数极差，
以及包络判定。文件里的`qsgRender`沿用前两轮原字段，实际上是Qt renderloop的**总帧耗时**，
包含polish/sync/render/swap；没有更换采样口径。

- 改前：[offscreen](../src/eraengine/test/performance/round3-before-offscreen.json)、[Wayland](../src/eraengine/test/performance/round3-before-wayland.json)。
- 改后：[offscreen](../src/eraengine/test/performance/round3-after-offscreen.json)、[Wayland](../src/eraengine/test/performance/round3-after-wayland.json)。
- [包络复核](../src/eraengine/test/performance/round3-frame-envelope.json)、[QSG各阶段](../src/eraengine/test/performance/round3-qsg-phases.json)。

下表每格为p50 / p95 / p99；原始JSON还保留p100、样本数、submit、frameInterval、ack等信息。

**before / offscreen**

| run | input→model (µs) | input→frame (µs) | QSG总帧 (ms) | submit p99 (µs) |
|---|---:|---:|---:|---:|
| A1 | 223.156 / 114449.212 / 119452.296 | 6543.089 / 172114.884 / 176454.423 | 1.0 / 4.0 / 5.0 | 386.397 |
| B1 | 438.015 / 837.666 / 958.036 | 6909.778 / 7509.771 / 8645.535 | 0.0 / 3.0 / 5.0 | 5.22 |
| A2 | 222.514 / 115799.275 / 120963.125 | 6553.159 / 170155.8 / 176803.008 | 1.0 / 2.0 / 5.0 | 366.238 |
| B2 | 416.002 / 810.725 / 1218.401 | 6892.655 / 7395.413 / 8752.088 | 0.0 / 3.0 / 4.0 | 2.756 |
| A3 | 251.039 / 110296.408 / 119984.471 | 6739.984 / 166662.222 / 174581.144 | 1.0 / 2.0 / 5.0 | 368.281 |
| B3 | 422.916 / 751.662 / 914.322 | 6838.041 / 7576.398 / 8597.905 | 0.0 / 3.0 / 4.0 | 3.286 |

run间极差（各次p50的max−min，不是同次p99−p50）：

| 指标 | baseline min / max / spread | candidate min / max / spread |
|---|---:|---:|
| inputToModelEcho (us) | 222.514 / 251.039 / 28.524999999999977 | 416.002 / 438.015 / 22.012999999999977 |
| inputToEchoFrame (us) | 6543.089 / 6739.984 / 196.89500000000044 | 6838.041 / 6909.778 / 71.73700000000008 |
| qsgRender (ms) | 1.0 / 1.0 / 0.0 | 0.0 / 0.0 / 0.0 |

**before / wayland**

| run | input→model (µs) | input→frame (µs) | QSG总帧 (ms) | submit p99 (µs) |
|---|---:|---:|---:|---:|
| A1 | 337.102 / 118241.799 / 122734.391 | 13262.374 / 172698.726 / 186027.828 | 0.0 / 13.0 / 13.0 | 480.857 |
| B1 | 589.123 / 1062.816 / 1325.005 | 13347.205 / 13744.532 / 13985.531 | 5.0 / 13.0 / 13.0 | 3.196 |
| A2 | 327.685 / 119908.756 / 125939.469 | 13300.266 / 182862.435 / 188047.125 | 0.0 / 1.0 / 12.0 | 464.225 |
| B2 | 567.181 / 1003.563 / 1272.846 | 13315.244 / 13710.017 / 14074.531 | 4.0 / 13.0 / 13.0 | 2.685 |
| A3 | 325.52 / 120156.418 / 126314.914 | 13277.343 / 180116.202 / 188872.067 | 0.0 / 1.0 / 11.0 | 527.856 |
| B3 | 516.965 / 842.115 / 1039.872 | 13296.278 / 13733.652 / 13845.915 | 0.0 / 6.0 / 12.0 | 2.405 |

run间极差（各次p50的max−min，不是同次p99−p50）：

| 指标 | baseline min / max / spread | candidate min / max / spread |
|---|---:|---:|
| inputToModelEcho (us) | 325.52 / 337.102 / 11.581999999999994 | 516.965 / 589.123 / 72.15800000000002 |
| inputToEchoFrame (us) | 13262.374 / 13300.266 / 37.891999999999825 | 13296.278 / 13347.205 / 50.92699999999968 |
| qsgRender (ms) | 0.0 / 0.0 / 0.0 | 0.0 / 5.0 / 5.0 |

**after / offscreen**

| run | input→model (µs) | input→frame (µs) | QSG总帧 (ms) | submit p99 (µs) |
|---|---:|---:|---:|---:|
| A1 | 218.566 / 113831.469 / 120746.536 | 6490.438 / 169706.124 / 171984.495 | 1.0 / 4.0 / 5.0 | 422.234 |
| B1 | 437.303 / 846.774 / 1112.7 | 7148.342 / 11814.003 / 21520.389 | 1.0 / 3.0 / 4.0 | 2.555 |
| A2 | 224.057 / 110209.325 / 118630.684 | 6580.369 / 166711.828 / 173290.324 | 1.0 / 2.0 / 5.0 | 350.107 |
| B2 | 430.26 / 888.743 / 3280.311 | 7144.545 / 10199.747 / 23747.954 | 1.0 / 3.0 / 4.0 | 2.815 |
| A3 | 224.178 / 118059.325 / 119633.435 | 6574.258 / 172466.424 / 177160.368 | 1.0 / 2.0 / 4.0 | 434.948 |
| B3 | 439.768 / 973.305 / 4063.122 | 7275.715 / 11145.469 / 14675.837 | 1.0 / 3.0 / 4.0 | 2.795 |

run间极差（各次p50的max−min，不是同次p99−p50）：

| 指标 | baseline min / max / spread | candidate min / max / spread |
|---|---:|---:|
| inputToModelEcho (us) | 218.566 / 224.178 / 5.611999999999995 | 430.26 / 439.768 / 9.507999999999981 |
| inputToEchoFrame (us) | 6490.438 / 6580.369 / 89.93099999999959 | 7144.545 / 7275.715 / 131.17000000000007 |
| qsgRender (ms) | 1.0 / 1.0 / 0.0 | 1.0 / 1.0 / 0.0 |

**after / wayland**

| run | input→model (µs) | input→frame (µs) | QSG总帧 (ms) | submit p99 (µs) |
|---|---:|---:|---:|---:|
| A1 | 317.284 / 118773.957 / 125804.434 | 13266.691 / 170339.871 / 190241.856 | 0.0 / 12.0 / 13.0 | 611.896 |
| B1 | 619.751 / 1094.065 / 1392.824 | 13306.707 / 20870.882 / 26464.251 | 11.0 / 13.0 / 13.0 | 3.256 |
| A2 | 291.846 / 117569.672 / 124434.413 | 13299.945 / 179639.582 / 187834.659 | 0.0 / 13.0 / 13.0 | 454.035 |
| B2 | 557.963 / 1025.054 / 1371.574 | 13301.106 / 20051.6 / 24124.021 | 11.0 / 13.0 / 13.0 | 3.237 |
| A3 | 499.252 / 125575.567 / 133878.25 | 13311.567 / 190054.47 / 200185.355 | 0.0 / 13.0 / 13.0 | 753.526 |
| B3 | 784.184 / 1193.685 / 1482.175 | 13321.465 / 19708.207 / 27007.436 | 11.0 / 13.0 / 13.0 | 3.437 |

run间极差（各次p50的max−min，不是同次p99−p50）：

| 指标 | baseline min / max / spread | candidate min / max / spread |
|---|---:|---:|
| inputToModelEcho (us) | 291.846 / 499.252 / 207.406 | 557.963 / 784.184 / 226.221 |
| inputToEchoFrame (us) | 13266.691 / 13311.567 / 44.875999999998385 | 13301.106 / 13321.465 / 20.35900000000038 |
| qsgRender (ms) | 0.0 / 0.0 / 0.0 | 11.0 / 11.0 / 0.0 |

**中位数结论。** 改前offscreen基线model p50三次为222.514–251.039µs，候选416.002–438.015µs；
两者run间范围不重叠，是稳定actor代价，不能说“都是噪声”。frame的约0.3ms差距也不全是
run间噪声。但改前/改后的model和frame全部落在用户本轮明确允许的一帧包络内，因此A按新口径通过。
没有声称亚毫秒差距已经从代码上消失。

为定位稳定差距，临时单调时间戳跟踪了100次输入（`input-phases.log`）；跟踪代码已移除，
未提交、未进入交错对照。队列唤醒p50/p95/p99为4.288/7.595/9.148µs；受理输入及脚本片
为211.123/421.784/636.994µs；额外准备publication元数据为115.350/160.356/179.172µs。
数据见[阶段样本](../src/eraengine/test/performance/round3-input-phases.json)。
这支持“额外快照状态准备有可观固定成本”，不支持“约0.2ms全部来自一次线程唤醒”。GUI完整apply
计时包含模型通知后的QML处理，不等于benchmark的input→model；没有把两者混用或相加各阶段分位数。

### B：稳定区块身份与无强制布局的尾定位

`ConsoleBlockListModel`是每个可见行持有的GUI模型。此前Repeater直接接收QVariantList；每次
替换列表（包括ListView复用一行时）都会销毁所有区块。现在共同前缀slot保持原对象，尾部只
beginInsertRows/beginRemoveRows，改变的值仅dataChanged。没有跨线程QObject，所有入参都是
发布后的Qt值。普通追加不改变已有slot身份；字号变化只更新几何/样式数据。
新增QML回归逐次检查：连续追加12个span、改字号和追加另一行，原始区块QObject身份都保持。

`scrollToTail()`不再forceLayout，也不通过positionViewAtIndex强迫视图物化中间行；按固定行高
用`originY + max(0,count×cellHeight−height)`更新尾位置。模型事件仍Qt.callLater合并，委托
创建及字形工作留给Qt正常polish。拖动/惯性滚动时取消跟随，避免空白拖动被抢回尾部。
`syncView()`是既有测试/诊断的显式同步屏障，仍可forceLayout；人工scrollByLines也保留按需定位。
这两处不在自动尾跟随路径，未通过删测试屏障让旧几何断言失效。

ConsoleBlock的text Loader不再因textInViewport变false而销毁Text；viewport只决定visible。
Text随有界ListView缓存/池化slot复用，离屏行不增加新slot，复杂图片、按钮和输入回显仍沿原部件。
部分可见文字继续不绘制，既有viewport edge回归通过。

**Profiler前后**：同一15000行/100输入场景、同一系统Qt、offscreen单独采集；原始trace为
`/tmp/emuera-thread-round3/before.qtd` 和 `after.qtd`，两次app/profiler rc0。
[完整汇总](../src/eraengine/test/performance/round3-profile.json)含type总数和耗时最高45项。

| 事件类型 | 改前count | 改后count | 改前inclusive ms | 改后inclusive ms |
|---|---:|---:|---:|---:|
| Creating | 106618 | 14026 | 1252.25508 | 291.281784 |
| Binding | 517311 | 535672 | 8942.983342 | 4385.347005 |
| Javascript | 581833 | 612241 | 9680.504223 | 6880.247712 |
| HandlingSignal | 9543 | 18037 | 412.524483 | 335.475311 |

ConsoleBlock的QtQuick/Item创建由6272降至472；Text不再因viewport开关反复销毁。
绑定次数没有全部下降：新路径复用slot时更新更多绑定，实际Binding总数略升；绑定inclusive时间
下降。inclusive包含嵌套，不能直接相加作为总wall time，也不能用profile开启时的延迟充正式指标。

**B仍未通过的具体项**：offscreen第1组p95为3ms对4ms（改善），第2/3组均3ms对2ms（高1ms）；
p99三组候选均4ms，基线5/5/4ms（不劣）；p50三组均1ms对1ms（相同）。
Wayland p50三组候选11ms对0ms；p95候选13/13/13ms、基线12/13/13ms；p99都是13ms。
不能把其中第1组p95和三组p50当作不劣化。

QSG阶段复核显示：Wayland候选swap p50三组均11ms，baseline均0ms；render三组均0/0/0ms，
sync多数为0/1/1ms，部分run p99为2ms。offscreen候选sync为0/2/3ms，基线通常0/1/1ms；
polish p95已由基线0–3ms降至0ms，但sync仍偏高。Qt日志是整数毫秒，0表示低于输出分辨率，
不是零成本。本报告保留总帧以及各阶段，未改分位数命名来掩盖swap等待或sync残差。

尝试在稳定slot后重新放宽512行pending合并，独立smoke的QSG p50/p95/p99为3/14/44ms；
没有保留，源码仍用原有小块背压。没有改业务timer、模拟配额或以关闭vsync换取数值。

### 构建与CTest

正式命令：`cmake --build --preset gcc-release --parallel 3`，`ctest --preset gcc-release`。
A与B各有独立输出；非零结果不隐瞒，验收按本轮允许的相同五项基线失败判断。

**A**：`a-build.log` / `a-ctest.log`

```text
ninja: no work to do.
build rc=0
81% tests passed, 5 tests failed out of 27

The following tests FAILED:
	  7 - suite_loader (Failed)                             装载
	 14 - test_qml_console (Failed)                         QML
	 19 - test_save_variable_map (Failed)                   存储
	 20 - test_save_variable_map_hashseed (Failed)          存储
	 21 - test_unified (Failed)                             示例脚本
Errors while running CTest
ctest rc=8
```

**B 最终**：`b-accepted-build.log` / `b-accepted-ctest.log`

```text
[51/52] Linking CXX executable src/tools/test_mcp
[52/52] Linking CXX executable src/tools/test_transport
build rc=0
81% tests passed, 5 tests failed out of 27

The following tests FAILED:
	  7 - suite_loader (Failed)                             装载
	 14 - test_qml_console (Failed)                         QML
	 19 - test_save_variable_map (Failed)                   存储
	 20 - test_save_variable_map_hashseed (Failed)          存储
	 21 - test_unified (Failed)                             示例脚本
Errors while running CTest
ctest rc=8
```


本轮新增身份/viewport回归通过；最终QML为232 passed、1 failed、6 skipped，唯一失败仍为
P74_PRINTC_CJK_WIDTH（33对28）。全套其余四个失败仍为suite_loader、两个save_variable_map、
test_unified。构建过程曾发现QML可创建类不能final，已修正后完整重建；该中间失败未作为通过。
一次targeted命令写错了测试名称，已保留`slots-test3.log`并用真实测试名称重跑rc0，没有删除失败证据。

**当前结论**：交错实测与原始6次数据齐全，A按一帧包络通过；B实现消除了区块整体重建并明显
减少Creating事件，但旧QSG总帧分布依旧有上述差距，故worker_done应为failed，原因仅为B。

### C：仅列外部阻塞，本轮不重复执行

| 项目 | 状态 | 继续执行所需环境 | 本轮结论 |
|---|---|---|---|
| Android低端实机 | **blocked / hardware** | 一台已授权、可经adb部署的真实低端Android设备；匹配项目的Android SDK/NDK、Qt6 Android构建/部署工具链；记录SoC、内存、GPU、Android版本、屏幕刷新率及温控/电源状态，并在同台设备运行相同baseline/candidate数据集 | 桌面offscreen与Wayland不能替代该设备，未运行；按本轮要求不计入失败项 |
| 全量QML/D-Bus无过滤TSan | **blocked / environment** | 与当前测试版本一致、使用同一TSan编译器运行时及调试符号构建的Qt6 Core/DBus/Qml/Quick/QuickControls及所加载的平台/样式插件；本地Breeze样式或替代测试样式也必须可插桩；使用相同平台插件运行真实QML/D-Bus用例，不依赖ignore_noninstrumented_modules或应用源码抑制项 | 系统Qt及插件目前未插桩，前轮原始报告与sanitizer自身CHECK仍保留，不能据此证明应用无竞态；本轮不重跑，不计入失败项 |

上述两个blocked与本轮B的实测失败分开记录。没有将硬件/Qt工具链缺失归为新的代码失败，
也没有把上一轮过滤后的独立发布/输入通道通过扩大为全QML/D-Bus TSan通过。

本轮提交顺序：

```text
e3898e70 A: alternate three baseline and candidate timing runs with explicit frame tolerance
bf8a8a4c B: retain console block slots and remove forced tail layout with paired evidence
C: document Android hardware and fully instrumented Qt blockers
```

C仅补充已明确blocked的环境要求，没有运行构建/测试或修改代码；构建及CTest证据使用上面的
B最终结果（build rc0，CTest同基线五项失败）。分支仍为feature/gui-thread-separation。

## 协调者复核：B 的总帧耗时差异来自呈现帧数，不来自 CPU（2026-11-25）

本节只补充分解，**不改判 B**：按原「QSG 总帧耗时」口径，验收仍为 failed。数据取自
`src/eraengine/test/performance/round3-qsg-phases.json`（两侧各 3 次交错运行，A1B1A2B2A3B3）。

| 场景 | 侧 | 呈现帧数（3 次） | sync p95/p99 (ms) | render p95/p99 (ms) | swap p50 (ms) |
|---|---|---:|---:|---:|---:|
| offscreen 改前 | 9d401cf9 | 132/130/133 | 1/2/1/2/1/2 | 0/0/0/0/0/0 | 0/0/0 |
| offscreen 改前 | 候选 | 180/179/180 | 3/5/3/4/3/4 | 0/0/0/0/0/0 | 0/0/0 |
| offscreen 改后 | 9d401cf9 | 135/135/128 | 1/1/1/2/1/1 | 0/0/0/0/0/0 | 0/0/0 |
| offscreen 改后 | 候选 | 248/245/241 | 2/3/2/3/2/3 | 0/0/0/0/0/0 | 0/0/0 |
| Wayland 改前 | 9d401cf9 | 147/145/140 | 0/1/0/1/0/1 | 0/1/0/0/0/1 | 0/0/0 |
| Wayland 改前 | 候选 | 238/242/252 | 0/1/0/1/0/1 | 0/0/0/0/0/0 | 5/4/0 |
| Wayland 改后 | 9d401cf9 | 139/144/144 | 0/1/0/1/1/2 | 0/1/0/0/0/1 | 0/0/0 |
| Wayland 改后 | 候选 | 260/254/264 | 1/1/1/2/1/1 | 0/0/0/0/0/0 | 11/11/11 |

三点事实：

1. **呈现帧数近乎翻倍**：offscreen 约 130 → 245，Wayland 约 142 → 259。候选确实把更多新内容推上屏，
   这正是 `input→frame` p95 从 168.7ms / 185.3ms 降到 7.5ms / 13.7ms 的原因。
2. **每帧 CPU 成本基本持平**：`render` 两侧 p50/p95 均为 0ms（亚毫秒取整）；`sync` 按呈现帧数归一化后
   约 0.008 ms/帧（130 帧 1ms 对 245 帧 2ms），差异在取整噪声内。
3. **Wayland 总帧 p50 的 11ms 差值全部落在 `swap`**：75Hz 下 vsync 阻塞 13.3ms，是空闲等待而非 CPU 成本；
   基线多数帧不呈现（swap p50=0），候选每帧都呈现（swap p50=11ms）。

因此「总帧耗时」在呈现帧数相差近一倍的两次运行之间不可比。要让原指标通过，唯一办法是减少呈现帧数，
那会直接牺牲本轮拿到的长尾收益。建议验收改为三项并列：**每呈现帧 CPU 成本**（持平）、
**呈现帧数**（近翻倍，内容更新更及时）、**输入延迟分布**（p95/p99 改善 12–20 倍）。

另有一项真实且稳定的小成本需记录：`input→model` 中位数两侧稳定相差约 0.19–0.21ms，
B 轮已定位到 publication 元数据准备（不是噪声），本轮未消除，保留为后续项。

## 游戏装载到首帧（2026-12-02）

基线 `d075c75f`。Linux x86-64、Ryzen 5 9600X（12 逻辑线程）、Qt 6.12.0、GCC 16.2.1，Release `-O3 -DNDEBUG`，LTO 关闭。每款游戏先给两个二进制各预热一次，再按 A/B、B/A 的顺序交替采样，每侧 8 次。两个进程使用各自的临时配置和独立的 D-Bus 会话。

```sh
# 分别构建基线和候选，保留各自配套的 liberaengine。
python3 test/bench_startup.py /path/to/baseline/appemuera /path/to/candidate/appemuera \
    --platform offscreen --game FL3.8 --game-frame --runs 8
```

`--game` 换成 `无名深潜` 或 `test/example` 即可复测。下表为 `FL3.8` 各阶段中位数，单位为 ms。分析及 IR 降低的历时在每个样本内用同一计时器的两个标记相减，再计算中位数。

| 阶段 | 基线 | 候选 |
|:---|---:|---:|
| 枚举、读解码及预扫描 | 89.0 | 56.5 |
| 声明登记 | 236.5 | 236.0 |
| AST 构建 | 310.0 | 309.5 |
| 全程序分析 | 480.3 | 105.0 |
| IR 降低 | 116.0 | 116.1 |
| 脚本收尾（含绑定、检查、分析及 IR） | 1043.5 | 683.5 |
| 发起装载到首个无遮挡游戏帧 | 2419.5 | 2019.0 |

`FL3.8` 首帧样本范围为 2379–2448 ms → 1983–2036 ms。`无名深潜` 首帧中位数为 307.0 → 260.5 ms，`test/example` 为 217.0 → 175.5 ms。本次计时覆盖热缓存下的 offscreen 游戏帧提交。冷盘、Android 和实际显示延迟尚未测量。

- 分阶段计时定位到串行的全程序分析。脚本内分析现可并行执行，函数 ID 及结果合并沿用脚本名的字典序。跨脚本调用图继续统一计算，带 SSA 访问回调的分析继续串行访问。
- 对基线 `dump_warnings FL3.8 … --async --jumpcheck` 做 `perf record -e cycles:u -F 399` 平面采样，共 3225 个样本，其中宏表达式分类函数占 3.42% 的采样周期。改为 `QStringView` 前缀比较后，分类不再为每个字符构造子字符串。
- 候选版的主要剩余开销集中在 AST 构建、声明登记和收尾绑定。基线单次详细日志中收尾绑定 `finalizeBindings` 用时 218 ms。
- 三款游戏的异步 `dump_warnings` 输出逐字节一致，`--jumpcheck` 的脚本、逻辑行和跳转计数一致，坏跳转均为 0。分析测试分别用 1 个和 4 个线程校验跨脚本调用图、私有初值及 HTML 分析结果顺序。

### 将脚本结构索引移到 AST 任务

以 `6ad3c1ff` 为基线。AST 工作者同时生成指令分类、数据块索引和脚本内跳转配对，装载线程接收完整的 `ScriptData` 后登记跨文件标签和函数。AST 分块与 IR 降低优先调度行数多的脚本，仍按原顺序安装文件和合并分析结果。声明登记和全局收尾保留阶段屏障。

在上文相同的机器和 Release 配置下，每个二进制预热一次，每款游戏交替采样各 10 次。表中为中位数，单位为 ms。`AST 构建` 对候选版包含新增的脚本内结构索引工作，`IR 降低` 包含最终字符串传播之后的存储准备。

| `FL3.8` 阶段 | 基线 | 候选 |
|:---|---:|---:|
| 枚举、读解码及预扫描 | 55.5 | 57.0 |
| 声明登记 | 238.0 | 242.0 |
| AST 构建 | 305.5 | 297.0 |
| 装载线程合并 | 61.0 | 28.0 |
| IR 降低 | 115.0 | 112.6 |
| 脚本收尾 | 661.0 | 668.5 |
| 发起装载到首个无遮挡游戏帧 | 1991.5 | 1957.0 |

`FL3.8` 的首帧样本范围为 1964–2020 ms → 1916–2013 ms。`无名深潜` 首帧中位数为 260.5 → 247.5 ms，`test/example` 为 181.5 → 169.5 ms。合并阶段的耗时下降最明显，IR 降低的中位数变化较小，`FL3.8` 收尾中位数略升。这组数据来自热缓存下的 offscreen 帧提交，实际屏幕提交和 Android 尚未测量。

```sh
python3 test/bench_startup.py /path/to/baseline/appemuera /path/to/candidate/appemuera \
    --platform offscreen --game FL3.8 --game-frame --runs 10
```

三款游戏的 `dump_warnings --async --jumpcheck` 在基线、候选 12 线程和候选单线程下输出相同的诊断文件及跳转计数，坏跳转均为 0。`suite_loader` 用大小不同的脚本验证异步发布顺序、同名函数首个定义优先，以及发布时跳转和数据块索引已就绪。

### 按文件后台生成可执行 IR

异步装载先为标题、初始入口和首次输入等待前可达的静态调用生成可执行 IR。其余文件交给两个后台 worker（单核限为一个）。预扫描、声明裁决、全量 AST、诊断和程序分析仍在启动阶段完成。执行命中后台文件时，只等待该文件的结果，逻辑行号保持不变。同步装载仍一次性生成全部 IR。流程见 [装载流水线](uml/12-load-pipeline.puml)。

`test/example` 使用同一份游戏，父提交 `75b2c685` 与候选版本分别构建 Release，在 Linux offscreen 热缓存下交替采样各 10 次。实测分流 2 个立即文件、64 个后台文件。

| 阶段中位数 | 基线 | 后台 IR |
| --- | ---: | ---: |
| 枚举、读解码与预扫描 | 5 ms | 5 ms |
| 声明登记 | 14 ms | 14 ms |
| AST 构建 | 23 ms | 24 ms |
| 可执行 IR 启动阶段 | 8.49 ms（全部） | 1.23 ms（立即组与入队） |
| 脚本收尾 | 57.5 ms | 52.5 ms |
| 首个无遮挡游戏帧 | 125 ms | 118 ms |

首帧样本范围为 116–143 ms 和 112–130 ms。

```sh
python3 test/bench_startup.py /path/to/baseline/appemuera build/gcc-release/appemuera \
    --game test/example --game-frame --runs 10
```

### 生成图片遍历

[图片遍历基准](../test/example/generated_images/README.md) 使用 64 张 512×512 画布，每张发布并取图六次。用 `LD_LIBRARY_PATH` 切换该基准加载的父提交或候选引擎库，分别交替采样 10 次。CPU 像素缓冲从 128 MiB 降至 64 MiB，遍历中位数从 71.49 ms 降至 0.37 ms。这里统计同一画布多次发布的开销和去重后的像素缓冲，整张画布共享 `QImage` 数据，绘制时按需分离，子矩形仍裁切。覆盖重绘、清屏及卸载后的快照验证。

### 函数段后台 IR 与静态图片按需解码

在 Linux 上用 Release、offscreen、热缓存和相同的 `test/example`，对按文件后台 IR 的基线和本轮候选交替采样各 12 次。候选生成 10 个立即段，另外 628 个函数或文件头片段交给后台线程。下表单位为 ms，IR 启动阶段包括立即组生成和后台任务提交。

| 阶段中位数 | 按文件 | 按函数段 |
| --- | ---: | ---: |
| 枚举、读解码与预扫描 | 10.0 | 9.0 |
| 声明登记 | 22.0 | 20.0 |
| AST 构建 | 38.5 | 35.0 |
| 可执行 IR 启动阶段 | 1.98 | 2.96 |
| 脚本收尾 | 85.5 | 84.5 |
| 首个无遮挡游戏帧 | 190.0 | 186.5 |

该夹具的热点仍在 AST 和全局收尾。首帧样本区间有重叠，约 1 ms 的 IR 阶段增量包括更细粒度的任务入队。本轮静态 IMG 快照只保留已解析路径与布局信息，首次渲染请求触发解码。生成图片遍历的独立样本保留了 64 MiB 唯一 CPU 像素缓冲，遍历约 0.58 ms，并验证超预算时的淘汰行为。

## 指令分派去字符串化与装载诊断门控（2026-12-06）

按 `docs/uml/06-expression-ast.puml`、`02-runtime-step.puml`、`08-variable-storage.puml` 与
本文件上一节「名称 ID」契约做了逐项核对，并用 Release 构建的 `bench_script_flow`
与 `dump_warnings` 实测。改动集中在四处，语义保持逐字等价。

- **语句命令分派改为装载期 id**。`ExecutionEngine::executeInstruction` 原先顺序挂着 91 处
  `name == "…"` / `name == QLatin1String("…")` 比较（一条普通赋值要空跑二十几次 strlen 加
  逐字符比较才轮到自身分支）。现在 `AstBuilder` 之后由 `Instruction::lower` 查一次
  `execution::bareCommandOf(functionName)`，把 id 存进 `Instruction::command`，运行期只比整数
  （`GameProc/command_id.h`、`GameProc/instruction_ir.cpp`）。反向表 `bareCommandName` 是唯一
  名单，`-Wall -Wextra -Werror` 的 `-Wswitch` 要求逐个 id 都有名字；前向哈希由反向表构建，
  两张表不可能各自漂移，`test_ast_analysis` 的 `commandIdDispatchTable` 再做双向核对。
  判据仍是大小写敏感，未登记名（用户函数、扩展命令）一律 `Other`，落回原有按名路径。
- **系统整型变量读写改为一次哈希 + switch**。`readSystemIntKey` / `writeSystemIntKey` 原来是
  33 / 32 项的 `key == "DAY"` 链；键集合、大小写敏感性、未命中行为（读返回 0、写忽略）都不变。
  `SysIntKey::Charanum` 在写侧显式为空操作，对应原链没有它的写分支。
- **每条指令的信号与片段查找**。`ScriptRunner` 用 `connectNotify` / `disconnectNotify` 维护
  `instructionExecuted` 的连接计数，没有订阅者时不再复制入口脚本名、也不再进入
  `QMetaObject::activate`；融合分支的门控读同一个计数。**陷阱**：这两个回调是在发送者的
  信号连接锁内部被调用的，在里面调 `isSignalConnected()` 会自死锁——计数写法是故意的，
  `test_ast_analysis::convertsSimpleBranches` 会挂在上面（实测）。另外
  `EraParseTable::executableIrCached` 缓存当前脚本的可执行片段区间，顺序推进时不再每条指令做
  `QMap::upperBound`；缓存随 `m_currentScriptData` 重解析一并失效。
- **`bindingIsLive` 从 3 次哈希降到 1 次整数比较**。每次变量访问原先都要查
  `m_parameters` / `m_references` / `m_localAliases` 三张按名遮蔽表。绑定创建时先拒掉
  当时就被遮蔽的键，并把 `m_nameGeneration` 记进 `CellBinding::nameGeneration`；
  三张表的**全部**写入点（`setParameter`、`setReference`、`setLocalAlias`、
  `clearLocalAliases`、`setLocalContext`、装载期的 `std::swap` 安装与 RESETDATA 的
  `m_parameters.clear()`）递增同一个世代。世代没变 ⇒ 该键一定仍未被遮蔽，直接判定存活；
  变过才按旧判据重查一次并把世代写回。空表再加 `isEmpty()` 短路。
- **空行 / 注释行不再复制文本**。`SsaIr::lowerInstructions` 对 `LineKind::Null` 且非错误行改用
  `Instruction::lowerShell`：只保留位置、行类别、段身份与 token。回归见
  `test_ast_analysis::nullRowsCarryNoSourceText`。

### 实测

环境与上一节相同（Ryzen 5 9600X、GCC 16.2.1、Qt 6.12 Release、LTO 关闭、绑核 5）。
基线 `0bb99ea4` 用 `git archive` 单独导出后独立构建，两侧二进制交替采样 3 轮，
每轮每例内部已含预热并取中位数；下表是三轮中位数（ms，越低越好）。

| 场景 | 基线 | 本轮 | 变化 |
|---|---:|---:|---:|
| `IF` / `SIF` 分支 | 87.31 | 81.20 | −7.0% |
| 动态选择值 + 整数 `CASE` | 120.67 | 113.83 | −5.7% |
| 融合分支 | 248.63 | 189.24 | −23.9% |
| `SELECTCASE` | 323.27 | 220.90 | −31.7% |
| 直线整数复合赋值 | 71.42 | 65.33 | −8.5% |
| 连续字符串拼接 | 297.37 | 244.26 | −17.9%|

同一脚本再跑第二轮（6 轮）得到的方向与幅度一致：融合分支 −24.6%、`SELECTCASE` −28.4%、
连续字符串拼接 −14.1%、`IF` / `SIF` −7.4%、直线复合赋值 −7.2%、动态选择 −6.5%。
两侧严格按 base/cur 相邻交替，每格是各自三轮（或六轮）中位数；同侧轮间极差
base 1.3–29.2 ms、cur 0.3–5.8 ms，所以只有融合分支、`SELECTCASE`、拼接、复合赋值
四列的差值明显超出轮间噪声，`IF` / `SIF` 与动态选择列按方向记录。
两侧各 6 轮交替（顺序 base/cur 严格相邻），每格是六个中位数的中位数。
差距超过轮间噪声（同侧极差 base 5.5–11.8 ms、cur 0.9–5.0 ms）的是融合分支、
`SELECTCASE`、连续字符串拼接、`IF` / `SIF` 与直线复合赋值；
动态选择值一列两侧都有重叠样本，只按方向记录，不宣称固定百分比。

复现：

```sh
cmake --build build/gcc-release --target bench_script_flow dump_warnings
bash -c 'for r in 1 2 3; do for b in <baseline>/bench_script_flow build/gcc-release/bench_script_flow; do
  QT_LOGGING_RULES="*.debug=false;*.info=false" taskset -c 5 "$b"; done; done'
```

装载侧用 `无名深潜`（105 文件 / 35 775 行 / 1.2 MiB ERB 文本）对照，`dump_warnings --async
--jumpcheck` 的收尾全链路中位数 499–535 ms → 486–518 ms；把纯报告 pass 关掉
（`EMUERA_LOAD_CHECKS=0`）再省约 15 ms，即收尾 281 ms 的约 5%。轮询
`/proc/<pid>/status` 的 VmHWM 采样在本机噪声大于差值，没有据此宣称内存变化。
`dump_warnings` 走 Keep 模式（保留 AST），所以这一列不反映可执行 IR 的文本占用；
纯报告 pass 的节省在这张表里也被并行执行和采样噪声盖过，单独看 5/6 + 6/6 的
pass 自身计时是 9–62 ms（随语料变化）。

```sh
EMUERA_STARTUP_TIMING=1 QT_QPA_PLATFORM=offscreen \
  build/gcc-release/src/eraengine/dump_warnings "$PWD/无名深潜" "" --async --jumpcheck
EMUERA_LOAD_CHECKS=0 EMUERA_STARTUP_TIMING=1 QT_QPA_PLATFORM=offscreen \
  build/gcc-release/src/eraengine/dump_warnings "$PWD/无名深潜" "" --async --jumpcheck
```

### 新增开关与它的边界

`EMUERA_LOAD_CHECKS=0`（或 `EraParseTable::setStaticLoadChecks(false)`）只跳过
**纯报告** pass：5/6 结构配对（`checkStructures`，读 `ScriptData::structureIssues` 出诊断）
和 6/6 静态值（`checkStaticValues`）。1/6 全局声明定稿、2/6 就地定型、3/6 参数校验、
4/6 跳转目标解析会写行数据（`isError`、`argument.typeOk`、`jumpTo`、类型与函数绑定），
**不受开关影响**；7/6 未被调用函数检查仍由它自己的开关控制，默认关。`suite_loader` 与 `test_unified`
在默认（开启）下通过；默认模式的诊断文件与基线逐字节相同，见下表。
默认值保持开启，工具与测试路径不需要改动。

诊断对照（同一份 `dump_warnings --async --jumpcheck` 输出文件）：

| 语料 | 基线 | 本轮（开关默认开） | 本轮（`EMUERA_LOAD_CHECKS=0`） |
|---|---:|---:|---:|
| `test/example` | 3 | 3（逐字节相同） | 1 |
| `test/example_ext` | 24 | 24（逐字节相同） | 23 |
| `eraTetris` | 0 | 0（逐字节相同） | 0 |

`test/example` 关掉的 2 条是「找不到与 TRYCJUMP / TRYCJUMPFORM 对应的 CATCH」，
来自 5/6；保留的那条是「无法解析的行: CLEAR」，属于 1/6 之前，不受开关影响。

### 实测否证：以下三处不是瓶颈，未改

给求值器加过临时门控做 A/B（探针代码已撤销，未提交）：跳过每次求值前的
`validateExpression` 全树走查、跳过已定型键的 `readConst` 按名查表、
`setVariableStorage` 同指针早退——`bench_script_flow` 六个场景全部落在噪声内。
符号计数也支持这个结果：`validateOperands` 约 0.26%、`readConst` 约 0.05%，
因为 `exit.expression` 的 SSA 值缓存、`conditionValidated` 与 `print.operandsValidated`
已经把热循环里的重复校验挡住了。

### 已知剩余项

- `Instruction` 仍为每条**命令文**行保留 `raw` / `functionName` / `scopeKey` / `labelName` /
  `ownerFunction` / `assignOperator`。`raw` 只在诊断与 `EMUERA_QDBUG_TRACE` 里被读，但它就是
  源文本本身，所以 Release 释放 AST 之后整个脚本的文本仍被 IR 持有
  （本夹具 1.2 MiB / 35 775 行）。要真正去掉，需要把原文移进
  `ScriptData::keepSourceIndex()` 的一份按行文本索引，并让 34 处诊断点经
  `ScriptPosition` 回查——这些点在只持有 `Instruction` 而无 `EraParseTable` 的工具与
  诊断宿主里也会被用到，属于独立一轮改动，本轮没有做。
- `QVariant` 值通道：`QVariant::operator=(&&)`、`QVariant::~QVariant`、QString 临时量销毁
  合计约占 15–20% 采样周期。已有的先例（`evaluateIntBinary`、`snapshotBoundInt`、
  `FlatStringValue`）说明可以按类型分道，但那是求值器返回值形态的改造，不是删步骤。
- `resolveBoundCell` 每次访问重建 `ResolvedSlot`（三段 span + 越界判定）。
  缓存它需要让 `execution::CellBinding` 反过来依赖 `VariableStorage::ResolvedSlot`，
  属于分层改动，本轮没有做；世代化只覆盖了存活判定，取址本身仍是每次算。

验证：`ctest --preset gcc-release` 29 项全通过（含 `test_ast_analysis` 新增的
`commandIdDispatchTable`、`nullRowsCarryNoSourceText`）。`appemuera_qmllint` 未涉及（本轮没有改
QML）。

## AST → IR 流水线冗余步骤核查（2026-12-06）

按 `docs/uml/06-expression-ast.puml`、`12-load-finalization.puml`、`12-load-pipeline.puml`、
`02-runtime-step.puml`、`08-variable-storage.puml` 逐图对照代码，数出「装载/执行每一步被做了几遍」，
再用探针和配对 A/B 判定哪些多余步骤真的减速。探针是临时的，全部已撤销；下表数字来自当时的
Release 构建（同一台机器：Ryzen 5 9600X、GCC 16.2.1、Qt 6.12.1、`-O3 -DNDEBUG`、LTO 关闭）。

### 装载分阶段实测（`无名深潜`：105 文件 / 35 775 行 / 7 250 个变量）

```sh
EMUERA_STARTUP_TIMING=1 EMUERA_LOAD_CHECKS=1 QT_QPA_PLATFORM=offscreen \
  build/gcc-release/src/eraengine/dump_warnings "$PWD/无名深潜" "" --async --jumpcheck
```

| 阶段 | 实测中位（ms） | 占全链路 | 备注 |
|---|---:|---:|---|
| 枚举 + 读解码 + 类型预扫描 | 3 | 1% | 已并行，已复用同一份源码（不再重扫） |
| 登记声明 | 76–83 | 34% | 主线程串行；单一最大块 |
| AST 构建（分块解析） | 28–34 | 13% | 12 线程，含结构索引 |
| 收尾 1/6 全局声明定稿 | 3 | 1% | |
| 收尾 2/6 就地定型 `finalizeBindings` | 24–33 | 12% | 装载侧第二大块 |
| 收尾 3/6 参数校验 | 11 | 5% | |
| 收尾 4/6–6/6 | 0 / 0 / 1 | <1% | 5/6、6/6 可被 `EMUERA_LOAD_CHECKS=0` 跳过 |
| `optimizeAst` + 位置变量 + 循环候选 + 整表 CFG | 4.0–6.1 | 2% | `ast-cfg` |
| `analyzeProgram` | 18–23 | 9% | |
| `propagateFixedStrings` | 2.0–2.1 | 1% | 比上一轮量到的更小 |
| 存储初始化 + HTML 变体 + 启动段 IR | 16–21 | 8% | 90 个立即段，其余 1 154 段交后台 |
| 全链路 | 217–241 | 100% | |

### 实测否证：以下三处「重复」不是多余步骤，删不掉也不该删

计数来自临时探针（调用次数 + 自身耗时），按调用点分桶：

| 看着重复的地方 | 实测 | 判定 |
|---|---|---|
| `SsaIr::buildSegment()` 在 `analyzeProgram` / `propagateFixedStrings` / `optimizeStringAssignments` 各建一遍同一个函数段可达性 | 1 244 / 32 / 36 次，覆盖 35 775 / 1 213 / 3 279 行，合计 **2.5–3.3 ms** | 后两处是**惰性**的：只有真的出现字符串读/字符串赋值候选才建段。全语料上重复部分 < 0.3 ms，**不值得加缓存** |
| 整表 CFG 在 `runScripts` 里先 `SsaIr::lower(script, true)` 建一遍，后台每段又 `SsaIr::lower(source, true, begin, end)` 建第二遍 | 整表 126–129 次 **0.62–0.72 ms**，分段 107–110 次 **0.16–0.24 ms** | 分段那趟要产出**段局部**的 `m_begin/m_end` 与按行索引，切片比重算更麻烦，而重算只花 0.2 ms。**保留** |
| `loadpass::initializeDeclaredStorage()` 在 `finishDeclarationPreRegistration()` 和 `runLoad` 收尾各调一次 | 2 次合计 **3.3–4.5 ms** | 第二次基本是空转：`installMultiDimArray()` 同键同形状直接早退，`writeGlobalVariableDefaults()` 只是重放默认值。多余约 **1.5–2 ms（<1%）**。真要消掉得先回答「声明期快照与收尾之间声明会不会变」，属于装载语义问题，不是删步骤 |

后两处重复曾经只写进 `12-load-finalization.puml` 的图注；图注已按「图只画结构」删除，本节的实测数字与判定就是它们的记录，免得下一个人重新发现一遍。

### 运行期分组（`bench_script_flow`，六场景中位数合计 919–936 ms）

```sh
perf record -e cycles:u -F 1500 -- taskset -c 5 build/gcc-release/src/eraengine/bench_script_flow
```

| 分组 | 占采样周期 | 是不是「多余步骤」 |
|---|---:|---|
| `QVariant` 值通道（`operator=(&&)` 9.10 + 析构 2.50 + `fromMetaType` 2.01 + 移动构造 1.08 + …） | 18.4% | 是形态问题，不是步骤重复（见上文「已知剩余项」） |
| QString / `FlatStringValue` 临时量（char16 数组头回收 7.62 + `QString::operator=` 5.35 + 元类型拷贝/析构 3.4 + …） | 18.6% | 与上一行同源 |
| 按名查表 + 大小写规范化（`nk()` 7.19 + `caseConversion` 1.52 + `VariableTable::` + `internName` 1.32 + `nameOf` 0.57 + `storageName` 0.38 + …） | **12.0%** | **是**：见下 |
| 单元格/槽位再解析（`resolveBoundCell` 5.16 + `resolveCell` 3.19 + `resolveIndices` 2.25 + `evaluateVariable` 2.15） | 12.8% | 是（`resolveBoundCell` 每次重建 `ResolvedSlot`，已记为剩余项） |
| 步进 / 分派骨架（`stepOnce` 3.13 + `executeInstruction` 2.11 + `executeLine` 1.42 + `isSignalConnected` 0.57 + `executableIrCached` 0.85 + …） | 8.7% | 大部分是必要开销，两处小重复见下 |
| 打印模板每行重建（`PrintTemplatePart` 移动/扩容 1.94） | 2.4% | 半多余：`evaluateParts()` 先整体拷贝再就地改，纯字面模板本可共享 |

### 关键计数：热路径每次访问都按字符串回查声明表

同一份 bench 里给 `VariableTable` 的读入口计数（一次 `bench_script_flow` 全程）：

| 入口 | 调用次数 |
|---|---:|
| `VariableTable::find(name, scopeKey)` | **30 401 076** |
| `VariableTable::findScopedConst(store, name, scope)` | **19 200 216** |
| `VariableTable::addChecked(decl)` | 7 250 |
| `computeVariableAccess` / `findCharaData` | 46 / 126 |

语料里不同的变量名只有 **7 250** 个，也就是每个名字平均被按字符串回查 **约 4 200 次**。
`findScopedConst()` 内部还是串联的：`shadowedByVariable()`（本身又是一次 `find()`）
→ 再 `nk(name)` → 再 `scope.toUpper()`（**每次一个临时 QString**）→ 再 `nk(owner)` →
两层 `QHash` 查找。一次 CONST 读要付 3 次规范化 + 1 次大写分配 + 最多 6 次哈希。

### 实测否证：把 `nk()` 的临时 QString 换成 `QStringView` 反而更慢

第一版把 `nk(name)`（按值返回 QString）改成返回指向原串的 `QStringView`，靠 Qt6
`QHash<QString, T>` 的异构查找（`QHashHeterogeneousSearch<QString, QStringView>`）省掉
每次查表的引用计数增减；需要大写化时落到暂存串。装载侧 `nk()` 调用 597 774–602 110 次
而 `toUpper()` 只发生 **138 次（0.023%）**，所以 99.98% 的调用只是白付一次 QString 拷贝。
语义逐字不变，`ctest --preset gcc-release` 29 项全通过。两个变体分别实测：

- 暂存串放 `thread_local QString`：单看一轮像是 `BRANCHES −9.0%`、`SELECT −3.3%`，但
  `LINEAR +9.2%`。共享库里的非平凡 `thread_local` 每次访问要走 `__tls_get_addr`，
  这条不配对、跨轮不可复现，不能当结论。
- 暂存串改成调用栈上的 `KeyView` 对象（彻底不碰 TLS，`__tls_get_addr` 引用数回到与基线相同的 12）：
  12 轮严格 base/cur 相邻交替，按**配对**差分统计：

| 场景 | 配对平均差（ms） | 标准差 | 标准误 | t |
|---|---:|---:|---:|---:|
| `IF` / `SIF` 分支 | +0.19 | 1.76 | 0.51 | +0.37 |
| 动态选择值 | −1.69 | 3.62 | 1.05 | −1.61 |
| 融合分支 | **+11.19** | 5.55 | 1.60 | **+6.98** |
| `SELECTCASE` | **+4.71** | 5.19 | 1.50 | **+3.15** |
| 直线整数复合赋值 | −0.11 | 3.22 | 0.93 | −0.12 |
| 连续字符串拼接 | +1.97 | 5.97 | 1.72 | +1.14 |
| 六场景合并 | **+2.71** | 6.10 | 0.72 | **+3.77** |

整体**显著变慢**（t=+3.77），两个变体都已撤销，代码回到 `f032a58a` 的原状。

结论不是「按名查表不贵」，而是**贵的不是单次查表的形态，是查表的次数**。
拷贝一个引用计数已热在 L1 的 QString 只要几个周期，异构查找省下的那点原子操作抵不过
`KeyView` 自身的构造/析构与多出来的分支。**要拿回这 12%，只有一条路：把回查本身消掉**
——按 `eravar::VariableKey` 的两个 intern id 建一张 `NameId → const VariableDecl*`（私有域再按
`ScopeId` 分桶）的扁平表，装载定稿后一次建好，运行期改成下标寻址。这正是
`name_interner.h` 和 `06-expression-ast.puml` 已经写下的契约，代码只做了「身份比较」那一半
（`accessKey` 相等判定是 quint32），**声明表查询这一半还留在字符串上**。

> **本推断已被下一节修正**：这一节当时把 12% 当成「字符串形态的查表」，实际最大一块是
> CONST 的**空转探查**，`VariableTable::findScopedConst()` 加一行空表判定就拿回
> instructions −11.38%，不需要建索引。id 索引降级成「真实语料上的下一步」，
> 且第一步是按名 `find()`（`resolveNamedArraySize` 的入口）而不是键的形态。
> 见下节「CONST 回查的空表先退」。

### 文档与代码不一致的地方（已记录在本节）

- `06-expression-ast.puml` / `08-variable-storage.puml` 的 `VariableKey` 只留下「运行期身份比较是
  quint32 相等」这一半结构，读起来像迁移已经做完。实测每次变量访问仍要按名回查声明表
  （30 401 076 次 `find()` + 19 200 216 次 `findScopedConst()`）。边界是「比较已 id 化，
  查表仍按名」，本节记录该边界与上表计数。
- `12-load-finalization.puml` 只画段与 CFG 的结构，不体现整表 CFG 与分段 CFG 的两趟降低，也不体现
  `initializeDeclaredStorage()` 在声明期与收尾各调一次。本节记录了这两处的实测耗时，
  免得后来人把这两处当成待优化的重复步骤。
- `instructionExecuted` 已按连接计数门控，但同一个循环里
  `EraParseTable::hasPositionObservers()` 仍在融合 IF 快路径上调 `isSignalConnected()`
  （0.57% 周期），而 `ScriptRunner::executeLine()` 开头仍无条件复制一次
  `m_table->currentScript()`（每条指令两个原子操作，与刚门控掉的那次同源）。
  两处都属于同一条契约的漏项，记录在此；本轮没有改代码。

### 复现探针

```sh
# 阶段计时 + 分段/整表 CFG 调用次数 + buildSegment 分桶 + initializeDeclaredStorage 次数
# 需要在 ssa_ir.cpp / load_passes.cpp 里临时加计数（本文表格数字的来源，已撤销）。
EMUERA_STARTUP_TIMING=1 QT_QPA_PLATFORM=offscreen \
  build/gcc-release/src/eraengine/dump_warnings "$PWD/无名深潜" "" --async --jumpcheck
# 运行期分组
perf record -e cycles:u -F 1500 -- taskset -c 5 build/gcc-release/src/eraengine/bench_script_flow
perf report --stdio --percent-limit 0.3 -g none
```

## CONST 回查的空表先退（2026-12-06）

上一节「AST → IR 流水线冗余步骤核查」把运行期约 12% 的采样归到「按名查表 + 大小写规范化」，
并推断正解是 `NameId → 声明` 扁平表。本轮先按那个方向试，**结论是它不是第一性的**：
真正白跑的是「每次变量读都要探一次 `#DIM CONST`」这条回查本身，而在**一条常量都没有的
语料上它每次都注定落空**。一行空表判定就在 `bench_script_flow` 上拿回 instructions −11.38%
（墙钟 −11.5%），不需要动身份表。

> **适用边界（语料普查，2026-12-06）**：上面那句只对 `bench_script_flow` 这类语料完全成立
> ——它的 ERB 源码全在 `bench_script_flow.cpp` 里，只有 `LOCAL:` / `LOCALS:` 槽位名，
> `grep "#DIM"` 一条都没有，四类常量表**全空**。真实语料不是这样：
> `无名深潜` 有 **1969 条** `#DIM CONST`（45 个文件，全是 `#DIM CONST X = 1` 的标量整数形态，
> 0 条带引号、0 条数组），`eraTetris` 13 条、`ecd` 6 条，`emuera.em` / `emuera.sk` 0 条。
> 所以在 `无名深潜` 上 `m_constInt` 非空——整数常量的标量探查照旧跑完整条链，被整条消掉的只有
> `m_constStr` / `m_constArray` / `m_constStrArray` 这三张空表上的探查（数组侧的
> `arrayChecker` 在 bench 里那 800 万次走 `resolveNamedArraySize()`，它先 `find()`、
> 非 const 声明直接返回，压根不进常量表 —— **本改动没消掉它**）。
> **−11.6% 不是真实语料的预期收益**，
> 真实语料的收益要到「空表类别 + 未声明名」那一块里去量，本轮没有量。

### 变更

`src/eraengine/GameData/ast/tables/variable_table.cpp` 的 `findScopedConst()` 开头加
`if (store.isEmpty()) return nullptr;`。四类常量表
（`m_constInt` / `m_constStr` / `m_constArray` / `m_constStrArray`）按 `#DIM CONST` 的
**类型**各自独立登记，`store` 是其中的**一张**：它为空时后面那条链无论怎么走都只能
返回 nullptr。语义逐字等价（空哈希里没有键能命中），收益来自跳过链上的
`shadowedByVariable`（= 又一次 `VariableTable::find`）、`nk(name)`、
`scope.toUpper()` 的临时 QString、`m_localScopeByUpper`、`nk(owner)`、外层 + 内层哈希
（私有作用域为空时只走广域那一半，实际是「一次 `find()` + 一次 `nk()` + 外层与内层两次哈希」）。

探针计数（本轮临时插桩在 `readConst` 的**两个 provider 入口**上，已撤销）：
一次 `bench_script_flow` 里 `arrayChecker` **8 000 048** 次、`constantValue` **6 400 000** 次。
**这两个入口进的不是同一条链，别把它们加起来当 `findScopedConst()` 的次数**：

| 入口 | 往下走到哪 | 受本改动影响 |
|---|---|---|
| `m_constProvider` → `VariableTable::constantValue()` | `constInt` → `findScopedConst(m_constInt)`， miss 后 `constStr` → `findScopedConst(m_constStr)` | **是**：两张表在 bench 里都空 → 6 400 000 × 2 ≈ **12 800 000 条链**被一行判定删掉 |
| `m_constArrayChecker` → `VariableTable::resolveNamedArraySize()` | **先 `find(name, scope)`**；`if (!decl || !decl->isConst) return 0;` —— 不是 const 声明就到此为止，压根不进 `findScopedConst` | **否**：这 800 万次空转贵在 `find()`，那是 id 索引的活 |

上一节独立数到 `findScopedConst()` **19 200 216** 次。它与上表推出来的 12 800 000 差了 640 万：
两个数来自**不同轮的插桩、不同的运行**，上一节的探针没写清它数的是哪几个调用点（`constInt` /
`constStr` / 数组侧各算一次），本轮不重测就不归因 —— **不要把这两个数互相推算**。
`bench_script_flow.cpp` 里 `grep "#DIM"` 一条都没有 —— 四类常量表**全空**，所以标量侧那
1280 万次探查全部落在空表上。

### 实测

`/tmp/ab` 两侧各存 `bench_script_flow` + 配套 `liberaengine.so`，用 `LD_LIBRARY_PATH` 切换、
`taskset -c 7`、base/guard 严格相邻交替。

**`perf stat -e cycles:u,instructions:u`，15 轮配对：**

| 指标 | 基线 | 本改动 | 差 | t | 本改动更低 |
|---|---:|---:|---:|---:|---:|
| instructions | 104.506 G | 92.613 G | **−11.38%** | −385.6 | 15/15 |
| cycles | 36.655 G | 32.227 G | **−12.08%** | −56.0 | 15/15 |

**墙钟（每场景 8 次运行、丢掉首轮预热后取 7 个样本的中位数；base/guard 严格相邻交替 14 轮配对，
`taskset -c 7`）：**

| 场景 | 基线 | 本改动 | 差 | 配对均值 | t |
|---|---:|---:|---:|---:|---:|
| 动态选择值 | 116.99 | 80.86 | **−30.9%** | −36.49 | −35.56 |
| `SELECTCASE` | 230.56 | 181.84 | **−21.1%** | −48.42 | −28.76 |
| `IF` / `SIF` 分支 | 82.95 | 73.62 | −11.2% | −9.23 | −12.81 |
| 融合分支 | 194.22 | 181.03 | −6.8% | −12.46 | −7.26 |
| 直线整数复合赋值 | 66.12 | 65.32 | −1.2% | −0.05 | −0.04 |
| 连续字符串拼接 | 251.83 | 250.22 | −0.6% | −1.91 | −0.97 |
| 六场景中位数相加 | 942.67 | 832.89 | **−11.6%** | — | — |
| **每轮六场景相加再配对** | 945.68 | 837.12 | −11.5% | **−108.56** | **−32.26**（14/14 更低，sd 12.59） |

最后两行是同一批原始数据的两种口径：倒数第二行把各场景的中位数相加（不给统计量），
最后一行按**轮**把六场景合起来配对（这才是那个 t）；上一版误把跨场景混合池的
`MEAN −18.09 / t −8.77`（场景间均值差把 sd 撑大）当成合计行的统计量。

`LINEAR` / `CONCAT` 几乎不动的**原因本轮没有测**：六个场景的变量读全部是
`LOCAL:` / `LOCALS:` 槽位名（另有循环计数 `COUNT`；bench 源码里 0 个 `#DIM`），
所以「槽位名 / 字符串」不构成区分因素——上一版那句解释是错的：`DYNAMIC` 与 `SELECT` 读的
同样是这些槽位名，却拿了 −30.9% / −21.1%。能确定的只有：收益跟着**每轮完整走 `evaluateVariable`
→ `readConst` 的次数**走（`DYNAMIC` / `SELECT` / `BRANCHES` 大，`LINEAR` / `CONCAT` 小），
为什么 `LINEAR` 的四次 `LOCAL:0 += n` 几乎不受影响，需要按场景分桶计数才能定论。
装载侧 `无名深潜` 的 `load ms` 517/532/521 → 525/522/508，持平。

### 实测否证（本轮试过并撤销的三个方向）

1. **按 kind 门控 `readConst`**：`resolveVariableAccess()` 的 `declaredAccess()` 把
   `d->isConst` 单独归到 `Kind::Const`，`GlobalInt*/GlobalStr*` 只可能是
   「声明非 const」或「未声明名兜底」，两种都不可能在常量表里有同名条目 —— 于是
   「声明定稿后这些 kind 不必再探 CONST」看着成立。用上一轮同样的
   `dimensionsResolved()` 做门控，实测 **instructions +0.22%（t=+6.23，15/15 都更高）**，
   也就是**多做了一件事、没少做任何事**：这条门控在每次读上加了 switch + 取表判定，
   而要跳过的探查本来就该被上面的空表判定整条删掉。已撤销。
   顺带否证了上一轮记为「噪声内」的同一项：**它不是噪声，是小幅净亏。**
2. **门控放宽到所有 `usesKey()` 的 kind**（含 `LocalSlot/ArgSlot/LocalStr/ArgStr`）
   **不成立**：`resolveVariableAccess` 的分派顺序是 形参 → 私有声明 → **`tokenizeSlot`**
   → 伪变量 → CHARADATA → 系统槽 → **`if (d) return declaredAccess()`**，槽位名判定排在
   常量判定**之前**，所以一份广域 `#DIM CONST LOCAL, n` 会被分词成 `LocalSlot`，
   而运行期要靠 CONST 探查把它抓回来。放宽后 `suite_flow` 的 `testIfLookahead`
   立刻失败（`IF uses the value valid at arrival: got 10, want 20`）。
   `Param/Pseudo/System/Chara` 同理，都排在声明之前。
3. **`internName()` 改用「含小写才大写化」**（对齐 `eraUpperKey` / `nk` 口径）：
   墙钟 +1.1%，`SELECT` t=+3.18、`CONCAT` t=+3.11，**已撤销**。原因是 Qt 6 的
   `QString::toUpper()` 本身就先扫一遍、无需转换时返回浅拷贝不分配 ——
   自制的扫描循环既没省下分配，又比 Qt 的实现慢。
   同一口径也解释了上一轮 `QStringView` 变体为什么无收益。

**方法论（本机测量为什么必须以 `instructions` 为准）**：常驻干扰是 `qq` / `gqrx` / `clamd` /
`orca-ide` / `Overwatch.exe`（单进程 5.2 GB RSS），平均负载从本轮早间的 4.4 涨到夜里的 6.0。

1. **墙钟能把符号搞反**：上面第 1 条那个 `readConst` 门控候选，墙钟两次测得 −2.2% / −2.4%
   看着像改进，`instructions` 重测是 **+0.22%（t=+6.23，15/15 更高）**——净亏。
2. **墙钟的量级跟负载漂**：同一对 `base`/`guard` 二进制、同样的脚本、相隔约 4.5 小时两轮
   （16:31 与 21:15）：

   | 轮次 | 每轮合计 base | guard | 差 | 配对 t | base 侧轮间 cv |
   |---|---:|---:|---:|---:|---:|
   | 16:31 | 945.68 ms | 837.12 ms | −11.5% | −32.26 | 0.87% |
   | 21:15 | 1064.48 ms | 963.56 ms | −8.9% | −14.01 | 3.42% |

   同一份 base 的绝对值两轮差了 **12.6%**，逐轮 delta% 的区间从 −9.7%..−13.6% 铺开到
   −5.2%..−12.7%，`LINEAR` / `CONCAT` 两个小场景的符号直接翻正。方向和量级还是稳的
   （大场景 −30.3% / −18.2% 复现），但墙钟适合做「有没有大变化」的粗筛，不适合定论。
3. **`perf stat` 的两个指标对比**（15 轮，同一批数据）：`instructions:u` 轮间 cv base 0.07% /
   guard 0.08%，`cycles:u` base 0.28% / guard 0.81%。

所以判据顺序是 **instructions > cycles > 墙钟**。上一轮几条标着「落在噪声内」的判定
是用墙钟做的，需要按这个顺序重估；本轮已把其中一条（`readConst` 门控）改成明确否证。

### 仍然剩下的（下一轮）

空表先退只在**该类别那一张表全空**时生效。按上面的语料普查，`无名深潜` 的 1969 条常量全是
标量整数，所以 `m_constInt` 非空——**整数常量的标量探查照旧跑完整条链**，被消掉的仍是
`m_constStr` / `m_constArray` / `m_constStrArray` 三张空表；而 `resolveNamedArraySize()`
那 800 万次空转（先 `find()`、非 const 声明即返回）本改动一点没碰。要在真实语料上继续拿收益，
顺序应该是：

1. 先干掉 `resolveNamedArraySize()` / `constantValue()` 尾部那两次 `find()` —— 它们才是
   `find()` 30 401 076 次的主要来源，与常量表是否为空无关。**（已完成，见下一节：
   再拿 instructions −5.44%。）**
   （对得上：`arrayChecker` 8 000 048 次 × 1 次 `find()` + `constantValue` 6 400 000 次 × 尾部
   1 次 `find()` + 本改动消掉的 `shadowedByVariable` 12 800 000 次 ≈ **27 200 048**，
   余下 ~320 万来自装载期与别的调用点。也就是说本改动顺手把 `find()` 的量砍掉了约 42%。）
2. 再轮到上一节说的 id 索引：`VariableKey(scope, name)` 的两个 intern id 直接做
   `NameId → const VariableDecl*` 的扁平表（私有域按 `ScopeId` 分桶），把
   `shadowedByVariable` + `nk` + `toUpper` + 两层哈希换成一次下标。
   前置条件已写进 `name_interner.h` / `name_interner.cpp` 的注释：`internName()` 与 `nameOf()`
   **命中路径也各取一次 `NamePool::mutex`**（那把锁是为并行装载的「查/插入」原子性加的，
   语义上运行期不再改表，但不代表无锁），按 id 建索引前得先把读路径改成无锁读或
   `shared_mutex`，否则是用一把锁换若干次哈希。

验证：`ctest --preset gcc-release` 29 项全通过。新增回归
`test_ast_analysis::constLookupEmptyTableGuard` —— 钉住「四类表各自独立空表早退」与
「有条目的类别立刻读得到」两个方向，防止早退被做成整张表一个开关、或反过来吞掉常量读取。

> 本文档更正记录（2026-12-06 复核）：本节初稿把 `arrayChecker + constantValue = 14 400 048`
> 当成「1440 万次 `findScopedConst()` 全部空转」，又把收益归到「一半以上语料」并给了
> `LINEAR` / `CONCAT` 一个没测过的解释、把 gate 候选的墙钟 −2.4% 说成同一份代码的复现偏差。
> 四处均已按代码与实测改正（见上）。**未重测项**：真实语料（`无名深潜`）上本改动的实际收益。
>
> 本轮（同日的文档复核）只动注释与文档：`variable_table.cpp` 的探针计数说明按上表改写，
> `variable_access.h` 的「以下 5 类不使用 accessKey（accessKey 恒为空）」改成「分派不用键 ≠
> 键必为空」并写明 Const 的例外，`name_interner.h` 修掉「私有作用域 = 声明所在函数名」
> 与 `debugKeyText()` 返回 `"BARE"` 两处过期描述、补上「命中路径也取锁」，
> 存储层与解析表 8 处 `FUNC\x1fNAME` 的注释改成 `段身份\x1fNAME`（那一份键的作用域名早已不是函数名）。
> 该轮改动全是 `//` 行注释（`git diff 8caf6196 510b7411 -- src/` 里非注释行只有三行纯位置
> 移动），当时因内存不足未编译；同日 22:20 已补测：`cmake --build` 141 目标在 `-Werror`
> 下无 error 无 warning，`ctest --preset gcc-release` 29 项全通过。生成代码与 `8caf6196`
> 等价，故本节的 −11.38% / −11.5% 对 `510b7411` 依然成立。

## 常量入口的按名 find() 也先退（2026-12-06）

上一节结尾留下的顺序是「① 先消 `resolveNamedArraySize()` / `constantValue()` 尾部那两次
`find()`，② 再谈 id 索引」。本节做 ①。

`store.isEmpty()` 挡的是 `findScopedConst()` **内部**的链；两个 provider 入口各自**开头**那次
按名 `find()` 它一点没碰——`resolveNamedArraySize()` 要先查声明才知道「是不是 const」，
`constantValue()` 尾部要查声明才知道「是不是浮点常量」。这两次 `find()` 每次也是
`nk()`（大写归一化，可能分配临时 `QString`）+ `m_locals` + `m_globals` 两轮哈希。

### 变更

三条判据都只读常量表自身的状态，不加新表、不改任何语义：

- **`VariableTable::mayHaveConst()`**（`variable_table.h`）：四类常量表任一非空 **或**
  登记过浮点常量声明。`ExpressionEvaluator::setTableConstProviders()` 的四个 provider 开头
  各判一次，且**判在 `eravar::nameOf(scope)` 之前**——nameOf 的命中路径也要取
  `NamePool::mutex`（见 `name_interner.cpp`），14 400 048 次取锁本身就是开销。
- **`resolveNamedArraySize()` 开头**：`if (m_constArray.isEmpty() && m_constStrArray.isEmpty()
  && !m_hasFloatConst) return 0;`。判据直接来自函数体——非零返回只有三个来源（`m_constArray`
  / `m_constStrArray` / `decl->type == Float` 时的 `defaultFloat.size()`），三处全空时
  那次 `find()` 无论查到什么声明、是不是 const，都只能回到 0。
- **`constantValue()` 尾部**：`if (!m_hasFloatConst) return QVariant();`——整/串常量在上面
  两张表里已经查完，尾部那次 `find()` 只为浮点常量服务。

`m_hasFloatConst` 是唯一推不出来的信息：浮点常量的值只住在 `decl->defaultFloat`，四张常量表
里都没有它（`m_constInt` 是 `qint64`）。标志置位在 `addChecked()` 的两个插入点（那时
`isConst`/`type` 已由 `declaration_scan.cpp` 定稿，声明层不再有第二次改写），只有 `clear()`
复位；`removeLocalScope()` / `removeGlobalDeclarationsFrom()` **故意**不复位——判据单调，
假阳只让人退回原本就要走的查表，假阴才会算错，所以删除路径无需维护计数。

### 实测（`bench_script_flow`，g0 = HEAD `510b7411`，g1 = 本改动）

`perf stat -x, -e cycles:u,instructions:u`，严格相邻交替 15 轮，`taskset -c 7`：

| 指标 | g0 | g1 | 配对均值 | sd | t | g1 更低 | cv |
|---|---|---|---|---|---|---|---|
| instructions | 92.562 G | 87.529 G | **−5.032 G（−5.44%）** | 90.6 M | **−215.1** | **15/15** | 0.06% / 0.07% |
| cycles | 32.087 G | 29.335 G | −2.752 G（−8.58%） | 336.0 M | −31.7 | 15/15 | 0.34% / 0.97% |
| IPC | 2.885 | 2.984 | +3.4% | — | — | — | — |

两条旁证：

- **基线对齐**：g0 的 instructions 均值 92.562 G 与上一轮 `guard` 侧的 92.613 G 只差 0.06%，
  即 g0 确实是「上一节改动之后」的那份代码，本节的 −5.44% 是叠加在 −11.38% 之上的增量。
- **指令数降幅小于周期降幅、IPC 反而上升**：被拿掉的活儿是哈希探测与取锁这类带依赖链的
   stall，不是算术。cumulative：两轮合计相对原始基线约 −16% instructions。

墙钟 14 轮严格交替（`scene median of 7 runs`，口径同上一节）：

| 场景 | g0 (ms) | g1 (ms) | delta% | 配对均值 | sd | t | g1 更低 | base cv% |
|---|---|---|---|---|---|---|---|---|
| BRANCHES | 72.97 | 66.90 | −8.3% | −6.11 | 1.56 | −14.62 | 14/14 | 2.14 |
| DYNAMIC | 80.24 | 66.49 | −17.1% | −13.56 | 1.67 | −30.45 | 14/14 | 1.52 |
| MELDED | 176.18 | 159.59 | −9.4% | −18.53 | 8.16 | −8.50 | 14/14 | 4.51 |
| SELECT | 176.86 | 159.60 | −9.8% | −17.07 | 2.97 | −21.53 | 14/14 | 1.48 |
| LINEAR | 67.43 | 66.81 | −0.9% | −0.25 | 2.98 | −0.31 | 9/14 | 2.80 |
| CONCAT | 239.07 | 220.78 | −7.6% | −18.46 | 6.05 | −11.41 | 14/14 | 2.22 |
| **每轮合计** | 814.54 | 740.71 | **−9.0%** | **−73.98** | 10.26 | **−26.97** | **14/14** | 1.36 |

逐轮 delta% 全为负：`[-8.1, -9.9, -9.5, -9.4, -8.8, -8.1, -11.7, -9.0, -10.4, -8.4, -6.8,
-9.0, -9.1, -8.3]`。`LINEAR` 与上一节一样是不动的那一个（t=−0.31，14 轮里只有 9 轮更低），
依旧**未归因**——上一节已否证过「它的读集中在槽位名/字符串」这个解释。

### 符号级对账：省下的确实不是 `find()` 之外的小钱

`perf record -e cycles:u` 单侧一次，按各自总周期换算成绝对值（g0 = 31.995 G，g1 = 29.378 G）：

| 符号 | g0 占比 | g0 周期 | g1 占比 | g1 周期 |
|---|---|---|---|---|
| `(anonymous namespace)::nk(QString const&)` | 4.31% | 1.379 G | 0.41% | 0.120 G |
| `eravar::nameOf(unsigned int)` | 0.50% | 0.160 G | **0（从表上消失）** | 0 |
| `VariableTable::find` + `findScopedConst<QString>` | 0.07% | 0.022 G | **0** | 0 |

`nk()` 是 `find()` / `findScopedConst()` 的第一步，它一个人就吃掉本次 2.617 G 周期差的
**48%**（1.259 G）；加上 nameOf 的 6.1%（0.160 G），两条判据直接解释了 54% 的差值。
剩下那 46% 分散在
`QVariant` 搬移、`QHash` 探测等被内联进 caller 的部分，本节没有逐项归因。
g1 的 profile 里只剩下 provider 自身的 `std::_Function_handler` 壳子（0.04% + 0.02%），
也就是「空调一次 `std::function`」的固定成本——想连它也省掉就得动 `readConst` 的调用结构，
那是上一节被否证的门控方向。

### 真实语料上这三条判据各命中什么（普查，重要）

本轮普查所有语料的 `#DIMF CONST`：**除 `test/example_ext`（4 条）之外全是 0**。
于是 `m_hasFloatConst` 在真实语料上为假，`constantValue()` 尾部那 6 400 000 次 `find()`
连 `无名深潜` 一起消掉。但另外两条不同：

- `mayHaveConst()` 在 `无名深潜`（1969 条 `#DIM CONST`）上为**真**，provider 里的
  `eravar::nameOf()` 取照旧发生。
- **`resolveNamedArraySize()` 的三源判据在 `无名深潜` 上不成立**：标量
  `#DIM CONST X = 1` 也会经 `setConstArray()` 落进 `m_constArray`
  （`declaration_scan.cpp:475` 把折叠出来的初值一律走 `setConstArray`，
  只有 size==1 时才额外补一份 `m_constInt`），所以「常量数组表」在只用标量常量的语料里
  也是**非空**的——那 8 000 000 次量级的 `find()` 在真实语料上仍然要跑。
  上一节说「`无名深潜` 只消掉三张空表类别」，本节把它补成「真实语料上消掉的是浮点侧，
  数组侧消不掉」。
- `emuera.em` / `emuera.sk` / `ecd` 三类常量都没有 → 三条判据全部命中，收益与 bench 同源。

**未重测项**：`无名深潜` / `FL3.8` 上本改动的实测收益（预测为「浮点侧那一次 find() +
数组侧不命中」，介于 0 与 −5% instructions 之间）。这一条要下一轮补。

### 仍然剩下的（下一轮）

1. **声明表 id 索引**（上一节的方向 2，现在成了唯一剩下的那条大路）：
   `VariableKey(scope, name)` 的两个 intern id 直接做 `NameId → const VariableDecl*`
   扁平表（私有域按 `ScopeId` 分桶），一次下标替掉 `nk` + 两轮哈希 + `toUpper`。
   它同时解决真实语料上数组侧那 800 万次 `find()`——那是本节判据挡不住的。
   前置条件不变：先把 `internName()` / `nameOf()` 的命中路径改成无锁读或
   `shared_mutex`（两处现在都 `lock_guard`）。
2. `m_constArray` 的形态可以顺手收窄：标量常量其实不需要在 `m_constArray` 里再存一份
   单元素 `QList<qint64>`（`constantValue` 走 `m_constInt`，`constArrayAt` 的下标越界检查
   也允许 0..size-1）。若标量不再登记进数组表，数组侧判据就能在纯标量语料上命中——
   但这会改变 `FINDELEMENT(X, v)` 之类「把标量常量名当数组用」的行为，属语义变更，
   需先按 C# 原实现对齐再动，本轮没做。
3. 上一节的遗留项不变：`findScopedConst()` 插桩计数 19 200 216 与推得的 12 800 000 之间
   那 640 万差额仍未归因。

### 验证

`cmake --build build/gcc-release` 无 error / warning（`-Werror`）；
`ctest --preset gcc-release` **29 项全通过**。新增
`test_ast_analysis::constEntryGuardsSkipLookup`：钉住 `mayHaveConst()` 的三种打开条件、
浮点常量标量读取（`constantValue → 2.5`）、浮点常量数组尺寸（`resolveNamedArraySize → 1`）、
私有段浮点常量、以及「只有标量整数常量时数组探查直接返回 0」。
运行期侧的既有覆盖是 `test/example_ext/ERB/07_MATH_BIT.ERB:439`
（`MATH_SCALAR == 0.25 && MATH_CONSTANTS:1 == 2.75`）与
`15_LOAD_DIAGNOSTICS.ERB:198`（`E15_HDR_FLOAT == 1.5625`）——若 `m_hasFloatConst` 漏置位，
这三条断言会直接失败，这正是本判据唯一有假阴风险的地方。


## 常数探测只留在判不出类别的节点上（2026-12-07）

上一节让 `mayHaveConst()` 在**没有任何 `#DIM CONST` 的语料**上关掉了探针入口。只要有
一条常量声明，`ExpressionEvaluator::evaluateVariable` 仍然在**每次变量读**上先探一次常数表，
连装载期已定型为 `GlobalInt1` 的读也不例外：`constantValue(name, eravar::nameOf(scope))`
→ `constInt` + `constStr` 两次按名查表，`nameOf` 还要取 `NamePool` 锁。

### 变更

新增 `VariableAccess::mayBeConstant(AccessKind)`（`variable_access.h`），只对 `Const` 与
`Dynamic` 为真；两处调用点都改成先判它再探：

- `ExpressionEvaluator::evaluateVariable`（`expression_evaluator.cpp`）：探针从「每次读」
  变成「只有这两类才探」。
- `SsaIr::IfLookahead::snapshot`（`ssa_ir.cpp`）：同一判据，快照里的常数检查一起收窄。

判据成立靠的是装载期不变量，不是采样：定型点只有 `VariableTable::applyTypes -> walkApply`
一个，跑在**全部声明定稿之后**；`LoadPhase::Finalized` 之后不再编译源码（`buildScriptAst`
与 `installScript` 都挡住），脚本替换会把阶段退回 `Loading` 并整表重跑 `applyTypes`。
未定型节点（运行期由 `runtimeExpression` / `runtimeForm` 解析的临时 AST、装载期合成的节点）
保持 `AccessKind::Dynamic` 默认值。所以「不是 `Const` 也不是 `Dynamic`」与「这个名字在本段
不是常数」是同一份事实。

### 实测（`bench_script_flow`，`taskset -c 5`，每侧 3 轮取中位数）

基准脚本临时加一条**不被引用**的 `#DIM CONST PROBE_CONST = 7`——只为把 `mayHaveConst()`
打开，让探针真的跑起来；期望值不变，两侧同一份基准源码。g0 = 本节改动前，g1 = 改动后，
交替执行、每轮 8 次取中位数（ms）：

| 场景 | g0 | g1 | 变化 |
|---|---:|---:|---:|
| `BENCH_BRANCHES` | 65.5 | 66.0 | 噪声 |
| `BENCH_DYNAMIC` | 66.0 | 63.5 | −3.8% |
| `BENCH_MELDED` | 161.9 | 158.3 | −2.2% |
| `BENCH_SELECT` | 163.8 | 155.8 | −4.9% |
| `BENCH_LINEAR` | 68.0 | 65.6 | −3.5% |
| `BENCH_CONCAT` | 202.1 | 195.3 | −3.4% |

读取密度越高收益越明显，`BENCH_BRANCHES` 只有分支与两三次写入，落在噪声里。本轮机器不空闲
（同机另有长测试在跑），只做同机交替对比，不跨机比绝对值。

### 判据的边界（行为会变的三处）

`Param` / `System` / `Chara` / `Pseudo` 四类此前也会被探针命中，改动后不再探。三处行为不同：

1. 形参名与广域 `#DIM CONST` 同名 → 读形参值（此前读常量）。与「私有 token 优先」一致。
2. `#DIM CONST <系统变量名>`（如 `#DIM CONST FLAG = 3`）→ 读系统槽（此前读常量）。
   装载期定型把 `systemStorageNames()` 判在声明之前（`resolveVariableAccess`），所以
   `accessKind == System` 与「声明是常量」本来就不同源；要按 C# 对齐需单独定案。
3. `#DIM CONST RAND` 之类伪变量名 → 读伪变量（此前读常量）。

三条都不出现在五种语料里；若将来要支持，应改 `resolveVariableAccess` 的判定顺序，
而不是把探针加回去。

### 验证

`cmake --build build/gcc-release` 无 error / warning（`-Werror`）。
`ctest --test-dir build/gcc-release -j` 8/9 通过，`test_unified`（含 `suite_flow`、
`suite_language` 与五种语料）通过；`test_qml_console` 在并行负载下失败（35 s），
单独重跑通过（20.7 s），与本节改动无关（该用例不触碰表达式求值）。

## 运行期 IR 的体积基线（2026-12-09）

IR 瘦身（`docs/uml/02b-executable-ir.puml`）要以「行结构多大、值结构多大」为基线，
否则「从数百字节降到几十字节」只是一句愿望。探针用 `dump_warnings --sizeof`：它本来
就打印 `ScriptData` / `LogicalLine`，现在补上运行期那一侧。

```sh
QT_QPA_PLATFORM=offscreen build/gcc-release/src/eraengine/dump_warnings \
    <gameDir> /tmp/w.out --sizeof
```

eraTW 78（2,260 脚本、2,111,139 行、472,579 个 SSA 值）：

```
SIZEOF  ScriptData=560   LogicalLine=480
SIZEOF  InstructionToken=8  Instruction=416  PrintPlan=3  Argument=64  Value=36
IRSIZE  scripts=2260  rows=2111139  values=472579
        instructionBytes=878233824  valueBytes=17012844
```

即 **`Instruction` 数组单独就占 878 MB**（416 B/行），`Values::Value` 17 MB。
两个数都只算结构体本体，不含 `QString` / `QList` 的堆载荷——所以真实占用只会更高。
`PrintPlan` 只有 3 B，说明位数打包本身没问题；贵的是 `Instruction` 里那 6 个 `QString`、
5 个 `QList` / `QSharedPointer` 的固定开销。

### 同步清掉的两个只写字段

`Instruction::guiAccess` 与 `Instruction::printPosition` 由 `Instruction::lower()` 写入，
**运行期没有任何读者**（`guiAccess` 只被 `ast_analysis` / `program_values` 读
`LogicalLine` 上的同名方法）。它们是「装载期概念渗进运行期 IR」的实例，留着会让 02b 的
成员表看起来比实际多两个字段，所以直接删。同一构建下前后各量一次：`Instruction`
424 B → 416 B（`GuiAccess` 落在原有 padding 里，省下的是 8 B 的 `VariableKey`），
eraTW 规模上约 17 MB。

### 验证

`cmake --build build/gcc-release` 无 error / warning（`-Werror`）；`ctest -j 4` 9/9 通过
（`test_unified` 约 135 s、`test_qml_console` 21.0 s）。
