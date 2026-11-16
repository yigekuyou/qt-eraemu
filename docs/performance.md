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

新增 `test_sort_chara` 用真实命令链验证稳定顺序、前后排序、MASTER 位于首/中/尾、角色载荷和引用重映射，覆盖空/单角色及无效宽整数引用。`test_name_locus` 补充 ResolvedSlot 的 1D/2D/3D、角色数组、默认/多余/负数/越界坐标和写回断言。

完整 Release 首轮 88 项 CTest 中存在两个基线失败，已在未优化的 `46a8add` 重现：

- `test_load_contracts` 期待串行装载的 `qDebug` 计数日志，但 Release 定义 `QT_NO_DEBUG_OUTPUT`，实际捕获 0 条。
- `test_xml_dt_variables` 中 `ENUMFILES` 对不存在目录返回 0，夹具期待 -1；宿主枚举回调不能区分不存在与空目录。

这两个行为没有在性能改动中调整。后续已单独修复 `ENUMFILES`：宿主回调使用 `std::optional<QStringList>` 区分失败与空结果，目录存在性由共享文件系统的预加载树判断；不存在目录或传入文件路径返回 -1，存在的空目录或模式无匹配返回 0。`test_xml_dt_variables`、`test_file_case` 和 `test_dir_tree` 已通过 Release 验证。

相关存储、角色、表达式测试以及图片/QML回归须继续运行，不能用基准代替正确性检查。
