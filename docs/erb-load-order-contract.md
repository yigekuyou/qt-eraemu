# ERB 加载顺序契约（两棵 C# 树、三处对齐）

本文件记录 C++ 引擎在「目录遍历顺序 / 同名函数赢家」上的口径决定。

## 参考树（引用必须写清是哪棵）

| 树 | 遍历顺序 | 排序比较器 |
|---|---|---|
| 原版 Emuera `Emuera/Config/Config.cs:349-379` | 子目录先、本目录文件后 | `Array.Sort(..., ignoreCaseComparer)` = OrdinalIgnoreCase |
| ee 版（**FL3.8 的目标实现**）`emuera.em/Emuera/Runtime/Config/Config.cs:378-424` | 本目录文件先、子目录后 | `Array.Sort(filepaths)` / `Array.Sort(dirList)`，无自定义比较器 |

同名裁决两棵树一致：`LabelDictionary.AddLabel` append、`GetSameNameLabel` 返回 `[0]`
= **first-wins**（`emuera.em/Emuera/Runtime/Script/Data/LabelDictionary.cs:41-52`）。

`FL3.8/emuera.config` 里 `サブディレクトリを検索する:YES`、`読み込み順をファイル名順にソートする:YES`
—— 即 `SearchSubdirectory=true`（递归）、`SortWithFilename=true`（排序），走默认路径。

## P1：`eeExtensionsInstalled` 是假开关，已删

`ExtensionCatalog::install` 无条件调用 `registerEeExtensions`，所以那个标志恒为 true，
`ExecutionEngine` 里的三元永远走 `ShallowFirst`，`DeepFirst` 是死分支。

决定：引擎内置 EE 扩展、无法按游戏目录判定「是不是 EE 系」，所以**删掉标志与三元**，
`ExecutionEngine` 显式 `setDirectoryLoadOrder(ShallowFirst)`，`DeepFirst` 只留给单元测试做对照。
不留「看起来能切、实际切不动」的开关。

## P2：排序比较器按树分流

- `DeepFirst` → `OrdinalIgnoreCase`（对齐原版）
- `ShallowFirst` → 区分大小写的码点序（近似 ee 的 `Array.Sort`）

**已知偏差**：.NET 的 `Comparer<string>.Default` = `String.CompareTo` =
`CultureInfo.CurrentCulture.CompareInfo`，是**文化相关的排序**，不是码点序。
两者在**大小写混合**时会给出不同甚至相反的结果（例如 `"B.erb"` 与 `"a.erb"`：
文化序 `a < B`，码点序 `B < a`）。

对目标语料无影响：实测 `FL3.8/ERB` 下「同一目录里有仅大小写不同的文件名」的冲突组数 = **0**，
全库文件名以日文与全大写 ASCII 为主。若将来出现大小写混合语料，需要按 ICU/collation 而不是码点序处理。

`SortWithFilename=NO` 时 ee 版**不排序**；本引擎未接线该配置，当前恒按对应兼容序排序。

## P3：`#` 目录优先（ee 独有 `EE_ファイル読み込み順拡張`）

依据 `emuera.em/Emuera/Runtime/Script/Loader/ErbLoader.cs:50-89`：

```
var firstDir = Directory.GetDirectories(erbDir, "*#*", SearchSubdirectory ? AllDirectories : TopDirectoryOnly);
foreach (var dir in firstDir)        // 先：所有路径含 '#' 的目录，各自递归 GetFiles(dir, "*.ERB")
    ...
foreach (var erb in erbFiles)        // 后：常规 GetFiles(erbDir, "*.ERB")，跳过 loadedFiles 已有的
    if (loadedFiles.Contains(file)) continue;
```

C++ 侧在 `collectFiles()` 的 `ShallowFirst` 分支实现：根调用先递归找出「目录名含 `#`」的目录，
每个整棵 `collectFiles` 前置，再走常规顺序，最后去重（保留首次出现位置，等价 `loadedFiles.Contains`）。
`DeepFirst` 不应用该扩展（原版没有这个概念）。

`FL3.8/ERB` 下 `*#*` 目录数 = **0**，因此该扩展不改变 FL3.8 的现有行为
（复量：`dump_warnings FL3.8` 仍是 0 告警）。

## 回归覆盖

`src/eraengine/test/test_load_contracts.cpp` 第 10 节：

1. 深层/浅层 × 串行/并行四种组合的赢家一致（`Z_SHALLOW.ERB` vs `A_DEEP/A_DEEP.ERB`）
2. `#` 目录优先：`ERB/#MOD/X.ERB`、`ERB/X.ERB`、`ERB/!NORMAL/X.ERB` 三份同名，
   断言 `ShallowFirst` 下 `#MOD` 赢、`DeepFirst` 下 `!NORMAL` 赢（证明扩展只作用于浅层策略）

`test/example/ERB/62_LOAD_ORDER.ERB`（组 62）在完整引擎路径上复验跨层同名与同文件重复定义。
