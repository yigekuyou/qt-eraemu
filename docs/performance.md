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
