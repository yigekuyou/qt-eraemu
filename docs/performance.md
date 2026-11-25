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

## 可重现基准

`EMUERA_BUILD_BENCHMARKS` 默认关闭，以上两个 GCC 预设开启它。基准不注册为 CTest，不以耗时作为正确性闸门：

```sh
build/gcc-release/src/eraengine/bench_variable_storage 1000000
build/gcc-release/src/eraengine/bench_sort_chara 20
```

存储基准排除解析和初始化，含预热、已知读数和 checksum 校验。排序基准通过真实 ScriptRunner 执行交替 BACK / FORWARD，逐轮核对排序、CSV 身份、整数/字符串载荷和 TARGET/ASSI；解析、角色创建与校验在计时外。

对比应使用相同 GCC、Release 选项和同一份基准源码。先以 `git archive <baseline>` 导出源码，复制两个基准源码并注册相同目标，再分别构建基线与候选版本。避免用 Debug 对比 Release，或把开启 LTO 的效果归到源码优化。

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
