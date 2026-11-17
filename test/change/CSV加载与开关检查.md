# CSV 加载与开关检查（2026-11-17）

范围：对照本地 `Emuera/` 与 `emuera.em/Emuera/` 参考实现，检查游戏配置、CSV 文本共享、运行时数组填充及同步/异步重载。参考树的遍历顺序不同，本文明确区分，不把一种顺序称为两者共同语义。

## 已修复并有回归覆盖

| 问题 | 修复 | 回归 |
| --- | --- | --- |
| `_Rename.csv` 自动发现绕过 `_Rename.csvを利用する:NO`，默认关闭也被读取 | 引擎显式关闭 loader 自动发现，每轮配置读取先清旧映射；独立 loader 保留自动发现，并在异步预处理之前执行 | `test_csv_switches`：默认/日文 NO/中文 YES、再次关闭、删除文件后重载，含真实 RETURN 替换 |
| `CALLNAMEが空文字列の時にNAMEを代入する` 仅出现在设置表，没有消费端 | 在角色名称别名构建与模板快照之前补空 CALLNAME，默认 false，保留显式值 | `test_csv_switches`：默认/YES/NO 重载及模板值 |
| 根目录同名 Chara CSV 被按 basename 跳过，内容为不同 NO 时丢模板 | 按完整路径全部读取，采用 EM 的本目录文件先、子目录后遍历 | `test_dir_tree`：根/子/孙三层同 basename 不同 NO、递归关闭、缓存读取计数 |
| STR 在 VariableSize 之前填充，扩容后的高下标值丢失 | 先应用尺寸，再复制 STR 值 | `test_csv_loading`：STR=21000，读取 20500 槽 |
| StrName/CDFLAG1/CDFLAG2 的目标变量通过简单后缀拼错 | 分别写入 STRNAME/CDFLAGNAME1/CDFLAGNAME2，Str.csv 只提供 STR 值 | `test_csv_loading`：实际运行时数组与稀疏槽 |
| Item.csv 只遍历 min(行数,容量)，重复行挤掉后续合法记录 | 遍历全部行，每行按声明下标检查容量 | `test_csv_loading`：超过 1000 条重复行后的价格、64 位数、非法值 |
| VariableSize 根据字段数改变原生变量维数，非法整数覆盖已有尺寸 | 原生维数以系统元数据为准；只解析需要的列，错误行不生效 | `test_variable_csv_config`：1/2/3 维、多余列、缺维数、整数溢出 |
| 主变量/名称数组仅 CSTR 实现尺寸同步 | 补齐 20 个简单对子，单边显式指定同步两边，双边指定取较大值；补齐缺少的默认名称数组 | `test_variable_csv_config` 全对子；`test_csv_loading` 实际复制 |

上面三个新测试都自建临时目录。`test_csv_loading` 与 `test_csv_switches` 同时覆盖同步与异步公开加载入口。

## 已检查的边界

- CSV 子目录检索默认 false，支持日文配置及已有中文别名。普通名称表与角色模板随开关重建，关闭后无旧值残留，见 `test_csv_switches`。
- VarExt 始终递归，与 SearchSubdirectory 独立；对照 EM `Runtime/Script/Data/ConstantData.cs` 的 `Directory.GetFiles(..., SearchOption.AllDirectories)`。已有 `test_file_case` 验证关闭子目录检索时仍加载。
- ERD 默认 true，有日文、`Use ERD`、`使用ERD功能` 别名。声明就绪回调在 AST 构建前加载 ERD；禁用、删除、重载会清空正反向表。已有 `test_builtin_functions` 验证串行、并行、异步和重复关键词失败。
- GameBase 与 VariableSize 从 CSV 顶层获取，Item 优先顶层；路径查找复用目录快照及真实 provider 路径。
- CsvTextTable 在一次装载内按完整路径缓存成功或失败结果，GameBase、名称表、尺寸表、价格和角色消费者共享文本；角色加载收尾释放缓存。`test_dir_tree` 保留读取次数验证。
- 前一轮 `_Replace.csv` 文件读取修复与开关继续由 `test_replace_config`、示例组 73 覆盖。

## 仍有的兼容差异

这些差异已从源码确认，但本轮未扩大到对应子系统实现；不能据上述测试通过宣称所有配置项已完全生效。

1. **ERB 子目录扫描未接 SearchSubdirectory**：`ErbLoader::collectFiles` 当前始终递归。CSV 已遵循开关，ERB 尚未一致；现有项目和测试可能依赖默认递归，需要独立迁移扫描契约及相应夹具。
2. **部分 Replace 项缺运行时消费端**：文件能读取，GETCONFIG 白名单项可读取，但 STAIN/EXPLV/PALAMLV/PBAND/RELATION 的初始化仍有硬编码；货币、BAR、标题菜单及超时文本等显示项也未全部接配置。例如 `EraEngine` 的 titleMenuString 回调仍返回固定中文，DRAWLINE 字符只在构造时设置。需逐项补运行时与重置/新游戏回归。
3. **复杂尺寸联动**：PALAM/JUEL/PALAMNAME、ITEM/ITEMNAME/ITEMPRICE 和 CDFLAG 各维名称数组的尺寸协调尚未完整移植。已补 CDFLAG 名称目标映射与默认槽，未声称处理全部协调规则。
4. **重复角色 NO**：当前保留逐字段覆盖，后文件未提供的字段沿用前文件；C# 使用独立 CharacterTemplate，并有重复 NO 诊断。取消 basename 去重解决不同 NO 丢失，不等于重复 NO 的行为已完全对齐。
5. **VariableSize 校验边界**：本轮保留既有小容量、零值、负值和未知扩展名兼容，没有引入 C# 的全部最小尺寸、禁用资格及范围诊断。尺寸解析失败目前忽略该行。
6. **GameBase 最低引擎版本**：作为额外元数据保存，没有对移植引擎实施 C# 版本拒绝逻辑；移植版本与原版不可直接比较。

## 参考依据

- `Emuera/Config/ConfigData.cs`：UseRenameFile=false、CompatiCALLNAME=false、SearchSubdirectory=false。
- `Emuera/GameData/ConstantData.cs`：changeVariableSizeData、_decideActualArraySize_sub、decideActualArraySize、STR 值/名分表及逐行 ItemPrice。
- `emuera.em/Emuera/Runtime/Config/Config.cs:384-420`：本目录文件先、子目录后；旧 `Emuera/Config/Config.cs` 使用相反顺序。
- `emuera.em/Emuera/Runtime/Script/Data/ConstantData.cs:1243` 附近：逐完整路径读取角色，无 basename 去重。
