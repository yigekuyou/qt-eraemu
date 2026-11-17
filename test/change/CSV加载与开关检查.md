# CSV 加载与开关检查（2026-11-17）

范围：对照本地 `Emuera/` 与 `emuera.em/Emuera/` 参考实现，检查游戏配置、CSV 文本共享、运行时数组填充及同步/异步重载。参考树的遍历顺序不同，本文明确区分，不把一种顺序称为两者共同语义。

## 已修复并有回归覆盖

| 问题 | 修复 | 回归 |
| --- | --- | --- |
| `_Rename.csv` 自动发现绕过 `_Rename.csvを利用する:NO`，默认关闭也被读取 | 引擎显式关闭 loader 自动发现，每轮配置读取先清旧映射；独立 loader 保留自动发现，并在异步预处理之前执行 | `test_csv_switches`：默认/日文 NO/中文 YES、再次关闭、删除文件后重载，含真实 RETURN 替换 |
| `CALLNAMEが空文字列の時にNAMEを代入する` 仅出现在设置表，没有消费端 | 在角色名称别名构建与模板快照之前补空 CALLNAME，默认 false，保留显式值 | `test_csv_switches`：默认/YES/NO 重载及模板值 |
| 根目录同名 Chara CSV 被按 basename 跳过，内容为不同 NO 时丢模板 | 按完整路径全部读取，缺省采用 EM 的本目录文件先、子目录后遍历；同 NO 保留首个独立模板并诊断 | `test_dir_tree`：根/子/孙三层同 basename 不同 NO、递归关闭、缓存读取计数 |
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
- GameBase 与 VariableSize 从 CSV 顶层获取；Item 名称与价格按同一目录模式选择同一个文件，防止深层优先时名字和价格错配。路径查找复用目录快照及真实 provider 路径。
- CsvTextTable 在一次装载内按完整路径缓存成功或失败结果，GameBase、名称表、尺寸表、价格和角色消费者共享文本；角色加载收尾释放缓存。`test_dir_tree` 保留读取次数验证。
- 前一轮 `_Replace.csv` 文件读取修复与开关继续由 `test_replace_config`、示例组 73 覆盖。

## 后续修复：原第 2、3、4 项

| 原编号 | 完成的行为 | 回归 |
| --- | --- | --- |
| 2：Replace 运行时消费 | EXPLV/PALAMLV 按尺寸截断、短表补零；PBAND 仅第 0 项应用初值；RESETDATA 恢复配置默认值。RELATION 新实例先填配置初值，再覆盖 CSV 显式项，保留显式 0；CSVRELATION 仍读稀疏模板。STAIN 新建时保持 C# 的零值，RESET_STAIN / BEGIN TRAIN 应用配置初值。 | `test_replace_defaults`；`test_replace_config` 同步/异步加载、RESETDATA、重新启用、关闭和删除后重载 |
| 2：Replace 显示消费 | BAR/BARL/BARSTR、MONEYLABEL/MONEYSTR、PRINT_SHOPITEM、四种限时输入使用配置；超时文案按请求捕获，脚本可覆盖为空，过期回调不重复输出。DRAWLINE 每次配置加载后刷新，也支持运行时修改。现有销售数量和 COM_ABLE 配置消费保留。 | `test_replace_display`、`test_replace_config` |
| 2：系统界面 | 标准标题菜单、分隔文字、加载提示由 QML 渲染，读取带通知的引擎属性；移除标题菜单固定中文。分隔文字按当前字体与可用宽度重复；所有配置文本按纯文本显示。 | `tst_replace_ui.qml`，由 `test_qml_console` 发现 |
| 3：复杂尺寸联动 | PALAM/JUEL 保持独立，PALAMNAME 按 C# 的较大数值数组规则协调；ITEM 保持独立，ITEMNAME/ITEMPRICE 解析时共享尺寸、最后一条有效声明生效；CDFLAG 主尺寸与两个名称轴按显式声明协调。混合声明冲突或名称驱动乘积超限时回滚尺寸并中止本次公开加载，同步/异步均报告失败；修正后可重载。 | `test_variable_csv_config`、`test_replace_config` |
| 4：重复角色 NO | 每文件先建立独立稀疏模板。同文件第二个 NO 警告并忽略；跨文件重复 NO 每次警告（带首次与重复定义物理位置），按加载顺序保留首个完整模板，禁止逐字段合并。名称别名从所有独立模板构建，CALLNAME 补齐逐模板执行。 | `test_dir_tree`、`test_csv_loading`、`test_replace_config`，含快照、ADDCHARA、同步/异步删除首文件后重载 |

## 原第 1 项：保留两种模式，新增遵循开关模式

本引擎新增配置 `DirectoryLoadMode`，在 QML「配置 / 设置」中选择，保存后重载游戏生效。独立 `ErbLoader` 原有默认 DeepFirst 保留，完整引擎原有默认 ShallowFirst 保留；缺省或未知配置值回落 ShallowFirst，界面写入拒绝未知值。

| 值 | ERB/ERH 顺序与递归 | CSV 名称表、角色模板与 Item 名称/价格 |
| --- | --- | --- |
| `DeepFirst` | 保留原有始终递归，子目录先于本目录，不启用 `#` 优先 | 子目录先于本目录 |
| `ShallowFirst`（完整引擎缺省） | 保留原有始终递归，本目录先于子目录，并保留 `#` 目录优先 | 本目录先于子目录 |
| `Configured`（新增） | 浅层优先；仅此模式的 ERB/ERH 递归遵循 `サブディレクトリを検索する`，关闭时也不预加载 `#` 目录 | 本目录先于子目录 |

CSV 三种模式均保留原有的子目录开关语义，关闭时只读取顶层。同名表与重复 NO 取当前模式下首个文件；普通名称表与角色模板共享遍历规则。GameBase/VariableSize 仍只取顶层，VarExt 仍独立递归，ERD 沿用独立规则。CSV 不应用 ERB 专有的 `#` 优先规则。

回归：`test_directory_load_modes` 覆盖独立路径/共享树、三种模式、递归开关、同步串行/并行与异步，另由 `test_replace_config` 验证同步/异步公开入口的配置传递、真实 CALL、CSV 同名表/角色选择和 Item 名称价格一致性。QML 回归验证三个选项的初始值与写回。

## 仍有的兼容边界

- **原第 4 项的 SP 分组边界**：本次按普通 GetCharacterTemplate 的首项查找确定重复 NO 的获胜模板。当前存储仍按 NO 单键；没有新增 `CompatiSPChara` 普通/SP 分组模板选择。EM 的 UseSp 二分查找对重复 NO 没有稳定首项保证，不能宣称完全复刻其重复项选择。
- **原第 5 项：VariableSize 通用校验**：尚未引入 C# 的全部最小尺寸、禁用资格及范围诊断；除新增 CDFLAG 协调错误外，保留既有小容量、零值、负值和未知扩展名兼容，尺寸解析失败仍忽略该行。
- **原第 6 项：GameBase 最低引擎版本**：作为额外元数据保存，没有对移植引擎实施 C# 版本拒绝逻辑；移植版本与原版不可直接比较。

## 本次验证

- 完整桌面 Debug 构建通过；`QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -j4`：97/97 通过，包含 QML 回归。
- 新增默认值测试以独立进程连续运行 30 次通过，消除了测试夹具对同 NO 多实例哈希遍历顺序的依赖。
- PBAND 默认值修正导致 NORMAL 存档与多维存档基准变化。更新前逐字段解码比对确认唯一值差异为 `PBAND:0` 从 0 到 4，头、条目形状/顺序、角色和其余值一致；只更新 NORMAL fixture，保留 GLOBAL fixture，测试同时断言 PBAND 首项为 4、余项为零。
- `git diff --check` 通过；最终只读审查结论 SHIP。以上是本次桌面构建验证，不代表未实现边界已被覆盖。

## 参考依据

- `Emuera/Config/ConfigData.cs`：UseRenameFile=false、CompatiCALLNAME=false、SearchSubdirectory=false。
- `Emuera/GameData/ConstantData.cs`：changeVariableSizeData、_decideActualArraySize_sub、decideActualArraySize、STR 值/名分表及逐行 ItemPrice。
- `emuera.em/Emuera/Runtime/Config/Config.cs:384-420`：本目录文件先、子目录后；旧 `Emuera/Config/Config.cs` 使用相反顺序。
- `emuera.em/Emuera/Runtime/Script/Data/ConstantData.cs:1243` 附近：逐完整路径读取角色，无 basename 去重。
