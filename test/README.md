# test/ —— era 全函数覆盖示例与回归

本目录是 **emuera（Qt/C++ 移植）** 的端到端回归测试：一个可运行的 era 游戏
（`test/example/`），逐项覆盖 Emuera 的命令与式中函数，并对关键语义做断言。

设计原则：**用例清单来自 C# 权威源码**（Emuera 原版 + EmueraEE），
不依赖本移植的 C++ 表 —— 这样才能反过来发现移植缺了什么。

编号约定：当前只有 **32个编号场景（1～32）**，编号与文件映射以 `example_groups.tsv` 为准。
`MAIN.ERB` 将 1～32 直接分派到同号 `EXAMPLE_SCENE_01`～`EXAMPLE_SCENE_32`；
旧场景入口、`--case`、`-2` 选择通道及旧编号别名均已移除。历史日志中的
`TRAIN68`、`IMAGE32`、`LOAD40`、`group=67` 等是稳定断言标签，不是可运行编号；
历史材料提到的“组35”即现有场景21的文档冒烟来源，也不构成兼容入口。

## 目录

| 路径 | 作用 |
| --- | --- |
| `example/` | 可运行的 era 游戏（CSV + ERB），测试载体 |
| `example/ERB/01_*.ERB`～`32_*.ERB` | 32个实际场景（同号入口与语义断言） |
| `example/CSV/CSTR.csv` | CSTR 的列名表（`自我介绍`）。缺它则 CSV 里的 `CSTR,自我介绍,…` 无处落名，按名字读 `CSTR:i:自我介绍` 取不到值 |
| `example/CSV/Chara/Chara{0,1,2}.csv` | 三个角色模板。场景24 要求「三名角色来自三个不同模板」，否则会把「路径」问题和「逐角色变量按模板共享」的存储问题混在一起 |
| `example/ERB/21_DOC_SMOKE.ERB` | **自动生成**的文档语义冒烟组（由 `data/doc_smoke.tsv` 渲染，勿手改） |
| `data/emuera_standard_cmds.txt` | Emuera 原版命令清单（导出自 C#） |
| `data/emuera_standard_funcs.txt` | Emuera 原版式中函数清单（导出自 C#） |
| `data/emuera_ee_cmds.txt` | EmueraEE 扩展命令清单（**命令/桩与式中函数都在扩展侧** `src/eraengine/GameProc/ee_extension.cpp` 经 `ExtensionRegistry`（`reg`/`regExpr`）逐一登记，AST 声明经 `ExtensionAstAdapter` 注入；式中函数如 `EXISTFUNCTION`/`GETDOINGFUNCTION`/`GETDISPLAYLINE` 亦在此实现，声明由 `ExtensionAstAdapter` 注入运行期扩展函数表。**扩展系统变量**（`DAYNAME`/`TIMENAME`/`MONEYNAME` 及 `DAY`/`TIME`/`MONEY` 名表）亦在此经 `ast.declareVariable`/`ast.declareNameTable` 登记进运行期扩展变量表 `system_variables.h`。本文件仍为覆盖组名单来源） |
| `data/coverage_report.txt` | 覆盖率报告（生成） |
| `data/doc_smoke.tsv` | 文档语义清单：前 6 列兼容旧格式，第 7 列 `expected` 可填 `int:<值>`/`str:<值>` 生成语义断言 |
| `../src/eraengine/test/test_unified.cpp` | 统一入口：**同一进程**持有 `local::test_cli` 驱动引擎，默认跑完整32场景 + 全部脚本闸门；`--scene N` 单跑、`--list` 列子任务、`--check-groups` 静态一致性检查 |
| `example_groups.tsv` | 场景编号/名称/文件注册表（当前 32 项），清单的唯一事实来源 |
| `example/ERB/MIGRATED_CONTRACTS.ERB` / `MUTABILITY.ERB/.ERH` | C++ 可观察行为迁移契约与变量可变性 helpers |
| `run_example_contracts.py` | 按具名函数隔离执行会终止、报错或重启的契约 |
| `export_command_tables.py` | 从 C# 源码导出上述命令清单 |
| `gen_coverage.py` | 依据清单出**覆盖率报告**（不生成 ERB） |
| `gen_doc_smoke.py` | 从 `data/**/*.md` 的签名与用法合成调用 → 草稿 + 渲染 `21_DOC_SMOKE.ERB` |
| `merge_doc_smoke.py` | 合并语义复核查出的修正行，回写 `data/doc_smoke.tsv` |
| `check_doc_smoke.py` | 场景21 的静态校验（块配平/未知语句头/未声明变量/清单一致，**不执行 ERB**） |
| `run_doc_negative.py` | 把 doc_smoke 的 `err:`/`warn:` 负向夹具逐条放进一次性游戏**真跑**，核对诊断级别、文案及显式声明的装载或运行阶段 |
| `gen_doc_sections.py` | 从 C# Creator/注册/指令实现与文档语义维护 `AUTO:BEGIN/END ret` 章节，报告返回类型、RESULT 槽和源码证据 |
| `gen_doc_examples.py` | 所有非空文档 `erb` 块进入场景21；` ; ==> int:`/`str:` 赋值标注生成断言，无标注块只执行；`--check` 同步校验并运行场景21 |

文档示例是事实源：先运行 `gen_doc_sections.py` 与 `gen_doc_examples.py`，再运行 `gen_doc_smoke.py` 和 `check_doc_smoke.py`。完整约定见 [`../docs/uml/23-test-pipeline.puml`](../docs/uml/23-test-pipeline.puml)。


### 诊断的产量与出口（`suite_parse`（原 `test_diagnostic_limits`））

C++ 侧的门（`ctest`）：`src/eraengine/test/suite_parse.cpp`

- **产量**：`test/example` 自己装载后不许出现「函数声明之外使用了 # 行」与「变量未声明」
  两类诊断 —— 出现就说明夹具里有非法 ERB（C# `ErbLoader` 同样不认），症状是断言悄悄不跑。
  附正向对照：构造的坏脚本仍必须被报出来，防止靠关掉检查把门变绿。
- **出口**：加载期已失效的行在运行期不许冒成「二元运算类型错误」「赋值左值必须为有效变量项」
  这类看不出病因的报错，提示必须带 `文件:行号`。
- **报错探针**：`05_CONTROL.ERB` 里故意留了一条 `CLEAR`（C# 只有 `CLEARLINE`，没有 `CLEAR`），
  用来验证「未知指令会被报出来」。`suite_parse` 断言这里**恰好** 1 条
  `unknown-instruction` 且指向该行 —— 探针被误删、或检测坏掉都会红。**别改成 `CLEARLINE`**。
- **限流**：`TRYC`/`TRYCALLFORM` 缺目标时，同一 `(脚本, 目标)` 只报首次，总量封顶，
  另有一行汇总（外部成品游戏实测曾刷出 79,026 行）。

## 文件路径与预扫描目录树

C++ 游戏文件访问统一经 `src/eraengine/GameData/file_system_io.h` 解析。
每次加载或重载建立一份根目录树；异步加载在后台扫描，CSV、ERB、配置、编码探测、
图片、音频、脚本文件服务和存档复用它。查询逐段优先精确拼写，再忽略大小写；
返回树中保存的真实路径或原始 SAF URI。`*.csv` 是通配符，`.csv` 是后缀，
`Item.csv` 是完整文件名，不会命中 `OldItem.csv`。

树保存目录清单，`CsvTextTable` 只缓存按真实路径解码的文本，同次加载共用，收尾释放。
引擎成功创建文件后登记到树，删除后移除；外部新增文件在重载时进入新快照。
SAF 使用游戏目录外的本地存档目录时，外部目录走独立适配入口。

`suite_encoding`（原 `test_file_case`） 覆盖混合大小写配置、VarExt、GameBase 精确文件名、LOADTEXT、SAVETEXT、
EXISTFILE、ENUMFILES 和重载刷新；`suite_loader`（原 `test_dir_tree`） 覆盖路径分隔符、同名大小写冲突、
快照增删、原始 provider URI 以及 CSV 消费者共享文本。`suite_loader`（原 `test_loader_config_order`）
继续检查文件加载顺序。资源 CSV 按文件/目录名称合并排序递归加载，精灵名转大写后
按 C# 语义保留首次定义；每个重复项通过 `qWarning` 报告 CSV 路径、物理行号和精灵名。
`suite_console`（原 `test_resource_image`） 覆盖同文件/跨目录/仅大小写不同的重名、首项像素/矩形/偏移保留、
警告位置及重载重建；同名源图片仍按完整路径缓存，各目录的像素独立。

`test_game_library`（QtTest，`ctest -R test_game_library`）覆盖 Android SAF 的交接面：
不透明 tree/document URI 上的 CSV 与资源图片解析（必须取 provider 给回的 URI，不能由根目录拼串）、
库选定游戏根后的 `Resources/*.csv` 图集（源图相对 CSV 所在目录解析、重复名保首项、第 7/8 列偏移、
未写扩展名时逐个探测）、`CSV/*.csv` 经树解析后只解码一次，以及 QUIT 卸载游戏根后钉住的最后一屏图片仍可取图。

CSV 加载与配置开关的修复、覆盖范围和仍存差异见
[CSV加载与开关检查](change/CSV加载与开关检查.md)。`suite_csv`（原 `test_csv_switches`） 验证 Rename、
CALLNAME 和 CSV 子目录开关的同步/异步重载；`suite_csv`（原 `test_csv_loading`） 验证值/名称表及商品价格
实际进入存储；`suite_csv`（原 `test_variable_csv_config`） 验证尺寸解析与主变量/名称数组联动。

## fork_qt ARGB 文字颜色扩展

Qt 专有扩展提供 `SETCOLORARGB` / `SETBGCOLORARGB`（单个 `0xAARRGGBB` 或四个 A,R,G,B 分量）
和 `GETCOLORARGB()` / `GETBGCOLORARGB()`；保留原 RGB 指令行为。场景12检查脚本值与 HTML 往返，
QML 测试检查实际 Alpha 合成像素。接口、范围与 HTML `bgcolor` 约定见
[fork_qt颜色扩展](change/language/fork_qt颜色扩展.md)。

## 图片合成、清除和源 G 生命周期回归

运行 `./build/src/eraengine/test_unified --scene 19`（`ERA_TEST_CLI` 指向同构建目录的 `test_cli`），或 `ctest --test-dir build -R '^test_unified$'`。
场景19在临时游戏副本中执行 GSAVE/GLOAD，不改共享夹具的存档；必须完成303条语义断言、
执行数量校验并输出 `[IMAGE32] completed assertions=303 expected=303 failures=0`。
其中54条覆盖画笔和字体状态、实线和虚线像素、文字落像素和测量结果、相对字号及单像素旋转落点。
场景还校验 `SETANIMETIMER` 的成功返回值 `1`。`SPRITEANIMECREATE` 的零宽异常由
`run_example_contracts.py` 在独立进程验证。`test_qml_console` 的
`ConsoleView::test_workerAnimatesRuntimeSpriteInHtml` 在 Qt Quick 中验证等待期间的帧像素切换和关停。
`test_cli` 使用离屏 `QGuiApplication` 初始化字体库，无需显示窗口；可通过
`QT_QPA_PLATFORM` 显式选择其他平台。

新增回归使用 `IMG32_CLEAR_*`、`IMG32_SET_*`、`IMG32_CM_*` 和 `IMG32_LIFE_*` 标签，覆盖：

- 透明及半透明矩形 GCLEAR 的精确替换、矩形外保留；GSETCOLOR 只替换一个像素。
- GDRAWG、GDRAWSPRITE 两条入口的非对称 RGB 通道循环和第5行 RGBA 平移。
- SPRITECREATE 引用源 G：修改/清除立即可见，GDISPOSE 后失效，同ID重建后恢复；
  已绘入另一 G 的像素不受源 G 或源精灵销毁影响。展示精灵的源 G 保留至游戏结束。

`test_g_drawing` 补充裁剪、透明RGB字节、越界像素和刷新通知的底层检查；
`suite_console` 检查源G销毁后不能回退到已钉住的旧像素。
`test_qml_console` 的 `ConsoleView::test_spriteSourceDisposeRecreate` 分别从 PRINT_IMG 和
HTML 图片入口检查同一delegate/URL在销毁后加载失败、重建后恢复，以及REDRAW发布时机；
同时覆盖大小写资源名。销毁阶段的 `Failed to get image from provider` 是该测试预期的失效状态。
C#依据及移植实现说明见 [QML绘制移植差异](change/language/QML绘制移植差异.md)。

## 参考树：两份 C# 实现，别引错

仓库里有**两份** C# 源码，口径不同：

| 路径 | 是什么 | 是否入库 |
|---|---|---|
| `Emuera/` | 原版 Emuera（ERB 引擎基线） | 已入库，`git ls-files` 可见 |
| `emuera.em/` | 私家版 fork（`EM_私家版_INPUT系機能拡張` 等），**外部成品游戏 FL3.8 的目标实现** | `.gitignore:60`，只读、不入库 |

两者对同一行为的定义可以不同。典型的例子是「鼠标点击交付哪些 `RESULT` 槽」：

- 私家版 fork `emuera.em/Emuera/UI/Framework/Forms/MainWindow.cs:633-663`（点了按钮）
  写 `RESULT:3 = GetMappedColor(...)`、`RESULT:2` 只在等待期间**按过修饰键**时写、
  `RESULT:1 = 1/2/3`（左/右/中）、`RESULTS:1 = 按钮串`；
- 同文件 `:664-694`（点在空白处）无条件写 `RESULT:1/2`、`RESULTS:1` 只在有按钮串时写，
  并 `inputReq.Timelimit = 0`（本移植由 `SystemStateMachine::cancelTimedWait()` 使当前计时器失效）；
- 原版 `Emuera/` 里**没有**这些分支：`RESULT:1..4` 只由 `EmueraConsole.InputMouseKey`
  （`:792`）写入，即只属于 `INPUTMOUSEKEY`。按原版抄会把 FL3.8 的鼠标交互抄没
  （FL3.8 里 `RESULT:1` 出现 304 次、`INPUTMOUSEKEY` 出现 **0** 次）。

规则：**引用 C# 时必须写清是哪个树**。原版写 `Emuera/...`，私家版写 `emuera.em/...`；
私家版不在版本库里，所以只写路径+行号，不复制代码。

已实现的输入偏差修正（`INPUT` 系鼠标交付）：

- **H1** 空白点击按私家版 fork `emuera.em/.../MainWindow.cs:691` 清掉当前限时等待。
  `SystemStateMachine` 递增等待世代并清空 pending timer；整数等待仍因空串解析失败而继续等待，
  不会擅自自动提交。取消发生在空白点击信号之前，避免字符串提交同步开启的新等待被误取消。
- **H3** 修饰位按私家版 fork `emuera.em/.../MainWindow.cs:1154-1167` 取等待期间的
  KeyDown/KeyUp 状态，按钮点击不再读取鼠标事件自带 modifiers；等待前按住 Ctrl 不会污染本次等待。
  详细规格见 `docs/uml/20-wait-result-contract.puml`。

## CSV 文件名与 TRAINNAME

`CSV 文件名 == 变量名` 仅是用户变量名表的兜底规则，不能用于推导内建变量。
C# `ConstantData.cs:638,934-938` 明确规定 `TRAIN.CSV → TRAINNAME`：正向填充
`TRAINNAME:n`，名称下标和 `GETNUM`/`GETNUMB` 反向查询同一张表。

- `suite_csv`（原 `test_csv_name_tables`） 使用混合大小写 `tRaIn.CsV`、稀疏编号 2/17 和冲突的
  `TRAINNAME.csv`，验证核心映射优先、未知名称返回 -1、清空后无残留。
- `test/example/CSV/Train.csv` 使用编号 0..165、440、999，保留 2=`TrainAlpha`、
  17=`TrainBeta`。场景10检查名称值、稀疏空洞、容量、名称下标、`GETNUM`/`GETNUMB`
  及遍历；440=`等待`、999=`ダミー`，反查必须返回原始编号，不能压缩为显示号166/167。
  稀疏训练夹具与按钮断言集中在此示例游戏中。
  `_default.config` 显式设置 `COM_ABLE初期値:0`，场景20同时检查该配置覆盖值。
- 场景27 `27_TRAIN_STATE.ERB` 在 USERCOM helper 后执行真实系统流程：`BEGIN TRAIN → EVENTTRAIN →
  SHOW_STATUS → COM_ABLE2/17 → SHOW_USERCOM → 系统输入 → EVENTCOM → COM17 →
  SOURCE_CHECK → EVENTCOMEND → BEGIN SHOP → SAVEDATA → LOADDATA → SYSTEM_LOADEND → EVENTLOAD`。
  命名但不可用的指令仍占显示号，输入显示号17必须执行实际编号17。74条具名断言检查顺序、
  SELECTCOM/PREVCOM/NEXTCOM、各阶段复位时机、双角色数值与字符串，以及存档后污染内存再读回。
  C# 在 SOURCE_CHECK 返回后清空全角色 SOURCE，不能提前清，也不能把它保存成上一轮残值。
  普通存档恢复变量数据；LOADDATA 清除原调用栈并转入加载钩子，不恢复训练菜单的执行位置。
- 运行 `./build/src/eraengine/test_unified --scene 10` 或 `--scene 27`；
  CTest 侧统一走 `test_unified`。场景27的 TRAIN68 契约必须到达零失败完成记录并完成74条具名断言，
  存档写入临时复制的游戏目录并在测试后删除，不触碰已有存档。场景11同样隔离执行。
- 场景27先执行 USERCOM 变量检查，再进入真实训练与存读档流程；场景10检查 Train.csv 查表。
  场景16以具名隔离函数检验标题流程中非法调用 DOTRAIN，与有无 Train.csv 无关。

场景28 `28_TRAIN_LAYOUT.ERB` 检查服装预览的 HTML 回读与行重排，运行
`./build/src/eraengine/test_unified --scene 28`（CTest：`test_unified`）。使用自包含的原创服装正反图后，
按 `HTML_GETPRINTEDSTR(0) → CLEARLINE → 拼入 nonbutton 文字 → HTML_PRINT`
重排，检查图片保留、背面直接输出对照和资源像素。
`example/resources/clothes71_atlas.png` 是 448×280 PNG；同名 CSV 将其裁为
`clothes71_front` / `clothes71_back` 两张 224×280 卡片（藏蓝连衣裙、白领、金色裙边，
正面领结、背面腰结），不需要游戏素材或联网。可用 Pillow 运行
`python3 test/example/resources/clothes71_generate.py` 重生成。
ERB 检查两张资源的实际宽高、白领/腰带/背面蝴蝶结的精确 ARGB 像素，
保留 G 合成精灵和原有双图/清占位链；组末再用真实 `CONVERTSTR` 和行重排链
检查正反图各一张、共两张及菜单文字仍在，并再次验像素。最后保留这一行的回放与
14 行高度占位供 GUI 查看，宽高按原图 4:5；HTML 断言仍不等于 GUI 绘制证明。
C++ 回归覆盖倒序逻辑行、折行、
清行/清屏/历史裁剪、图片尺寸单位及按钮样式回放；QML 用例
`ConsoleView::test_clothes71HtmlReplayImage` 检查回放图片 `Image.Ready`、
实际显示尺寸及资源像素。此夹具是绘图管线缩微，不代表完整游戏服装系统验证。
另外保留游戏 `CONVERTSTR / MULTILINE / START_PRINT_LINEUP / PRINT_LINEUP` 函数体，
检查头像与腹部双图片、逗号字段、图片总数、非零位置、清占位空行及整条重排链。
`VARSET LOCALS` 必须按当前函数帧长度清空：遗漏结束下标时不能取全局声明形状，
否则逗号拆分残留的 `928`、`0`、标题会被后续 `+` 拆分误当成图片名称。
`suite_language`（原 `test_statements`） 同时覆盖省略范围的 LOCAL/LOCALS/ARG/ARGS 及扩展帧尾部。
同组还覆盖 eraAkumaMaid 的 `CHECK_HIGHLIGHT` 左右分支、`EXTSTR`、半目移除、
异色瞳和连续 `%函数(...)%_%函数(...)%` 插值。左右选项不生效的游戏脚本复现：
`TEXTS("左瞳色の種類")` 与左右眼形分支沿用 `EXTSTR(ARGS, "", "目の")`，
汉化后的标签不含 `目の`，前缀会成为完整标签，匹配不到按钮值 `左赤`。
测试同时记录原行为与 `SUBSTRINGU(ARGS, 0, 1)` 提取左右前缀后的分派/赋值结果；
不把游戏脚本缺陷改成引擎的特殊兼容规则。
场景28另记录当前角色服装下“头像存在、下方特写缺失”的脚本门控：
`開放型開洞胖次` 在 `PENIS(ARG)>0` 时 `PANTIES(...,"CIP正面")` 返回空串；
该服装不命中背面支持的 Micro/Ｔ字褲分支，背面也返回空串。
夹具用参数替代身体/服装依赖，检查空再现串不提交 HTML、`MAX_height=0`、
资源存在但不显示，以及支持组合仍能生成图像 HTML；不要求游戏为不支持组合强制绘图。

场景28 `28_TRAIN_LAYOUT.ERB` 复用真实系统训练流程，运行
`./build/src/eraengine/test_unified --scene 28`（CTest：`test_unified`；输入表内置 `28,b,b,b,166,440`）：

- 第一轮只显示系统按钮 `等待[166]`；真实点击后直接执行 `COM440`，不经过 USERCOM。
- 第二轮另显示脚本按钮 `等待[440]`；真实点击后由 USERCOM 备档 `TFLAG:3`，
  再 `DOTRAIN 999 → COM999 → SOURCE_CHECK → COM440`。
- 原复现脚本在 SOURCE_CHECK 无条件恢复备档并再次分派，第一轮会在 COM440 后误执行
  COM0，最终 SELECTCOM 也变成0。修复为仅在 `SELECTCOM == 999` 的占位命令路径
  恢复并分派；两轮均要求 COM440 恰好一次、COM0 零次、最终 SELECTCOM=440。
- 第三轮从运行中的 eraTW 提取 `SHOW_USERCOM → CALL LOOK_AT → PRINTL → PRINTFORMC`
  顺序：不先换行；启用0/2/17/440四条系统指令，检查每行3列、25字符右对齐、
  剩余 `等待[166]` 独立成行，以及 LOOK 的三个按钮独立成行，再真实点击脚本 `[440]`。
  前三轮合计40条断言。
- 第四、五轮使用eraTW SOURCE相关语句摘取，无条件 `SELECTCOM = TFLAG:3`。
  输入166先执行COM440，但未经过USERCOM备份，SOURCE恢复为0、打印愛撫并执行COM0；
  输入440经过USERCOM备份，SOURCE恢复440、打印等待并执行COM440。
  第四轮输出 `[KNOWN BUG]`，是对已知错误的特征化断言，不能把ALL PASS理解为游戏问题已修复。
- runner检查末帧70条唯一PASS、按钮值、五轮完成记录及已知问题/对照记录。
  `test_qml_console` 的 `ConsoleView::test_train70FullPath` 还将同一五轮脚本分别全程
  通过真实鼠标点击、逐字键入后回车运行，覆盖QML、后端、引擎到ERB的接线；
  键盘用例另检查空回车、非整数和整数溢出不执行命令且继续等待。
- CLI数字直接调用provideInput，绕过文本解析；CLI的b只走后端clickAt。
  总菜单本身使用ONEINPUT，键入70会在第一个7时提交；真实界面须点击[70]进入。
  TRAIN菜单使用普通INPUT，可以键入完整166/440后回车。
- 共享系统钩子以 `FLAG:700` 隔离其他测试组。完整路径、覆盖边界和复跑方式见
  [`data/train70-live-dbus.md`](data/train70-live-dbus.md)；本文没有重新操作运行中的eraTW。

显示号映射及 USERCOM 回退遵循私家版
`emuera.em/Emuera/Runtime/Script/Process.SystemProc.cs:434-523`；前两轮的恢复/分派修复位于示例脚本。
第三轮修复引擎 `SystemHost::printC/printFlush` 接线：复用脚本 PRINTC 的定宽补齐，
并在 `PrintFlush(false)` 时仅提交非空打印缓冲。训练编号分派语义保持一致；外部 eraTW
游戏未修改。

## RESULT/RESULTS 与 eraTW USERCOM 按钮

`RESULT`、`RESULTS` 是全局数组：普通 CALL、式中 RETURNF、离开函数后以
`kGlobalScope` 读取都应看到相同槽值；全新存储中分别为 0 和空串。
函数私有 `#DIM/#DIMS` 在全局作用域读取则为 0/空串，不泄露当前帧的值。
`suite_scope`（原 `test_private_scope_table`） 同时覆盖这两类边界。

场景27 `27_TRAIN_STATE.ERB` 自建 eraTW 菜单缩微，运行
`./build/src/eraengine/test_unified --scene 27`（CTest：`test_unified`）：

- 稀疏 CSV 编号 `CFLAG:現在位置=300`、`TEQUIP:体位=110`、`TALENT:幼稚=151`，
  比较数字/名称下标、省略 TARGET、非零且不同的 MASTER/TARGET 及切换角色。
- 保留 `RESULT=0 → TRYCALLFORM COM_ABLE → IF RESULT → 式中过滤 → PRINTFORMC`
  结构，检查缺失能力函数不继承上次结果、Train.csv 的名称与按钮原始编号一致。
- 私有二维对象及字符串表经嵌套函数返回按钮标签；`LOCALS` 跨清理调用保留，
  `RESULT/RESULTS` 哨兵值跨 RETURNF 保留，缺失对象返回空串。
- 三次真实按钮点击检查输入值及 USERCOM 的 SELECTCOM/TFLAG 备档；四轮屏幕输出
  严格检查文字、按钮值、数量和标签，完成时必须恰好23条断言且零失败。

同次排查发现固定数组元素形参的绑定缺陷：式中整数调用只写第一个坐标，普通 CALL
最多写两个坐标，字符串尾部省略也会丢失坐标。绑定现统一携带完整下标及被调段作用域；
`suite_scope`（原 `test_bind_defaults`） 覆盖二维/三维、整数/字符串、CALL/式中、实参/默认值/显式空位/
尾部省略，并检查污染目标后的恢复、邻居和调用者隔离。修复前新增矩阵失败47条，
场景27无法显示预期按钮；修复后两者通过。这是独立缩微回归，并不代替完整 eraTW
存档状态下的现场复现；未改动外部游戏脚本。

## C++ 脚本可观察行为迁移

以下行为由真实目录装载、ERB 命令和具名断言执行；原 C++ 的 AST、缓存、
存储身份、信号、二进制格式及失败原子性断言继续保留。

| 场景 | 补充覆盖 | C++ 来源 |
| --- | --- | --- |
| 7、5 | TRY*LIST 动态目标与单次副作用、跨函数标签隔离、64位条件、COUNT、FOR 极值与调用后循环恢复 | `suite_flow`（原 `test_control_flow`） |
| 9 | RANDDATA 快照不被推进改写、INITRAND 精确重放、合法数学边界 | `suite_language`（原 `test_builtin_functions`） |
| 19 | 画线/虚线、画笔/字体、文字像素与宽高返回、旋转 | `test_g_drawing` |
| 22 | MAP 删除重插、空槽复用及枚举顺序；隔离的扩展对象生命周期 | `suite_extension`（原 `test_extension_roundtrip`） |
| 11 | SAVEDATA 多维数值/Unicode字符串及私有变量恢复、临时变量与初值复位、GLOBAL 保留当前值、LASTLOAD 元数据 | `suite_loader`（原 `test_load_snapshots`）、`test_save_variable_map` |
| 2 | ARRAYMSORT 多维载荷和短数组、ARRAYMSORTEX 范围、VARSETEX 多维/系统数组 | `suite_scope`（原 `test_runtime_ref_cache`） |
| 1 | 多维字符串复合赋值及邻居、CVARSET 多角色范围、HTML_TAGSPLIT 截断/错误保持 | `suite_language` |
| 3 | NOR/XOR 单次副作用、下标绑定；补齐全角空格断言的失败累计 | `suite_language`（原 `test_expression_types`） |
| 6 | 16种固定元素参数绑定组合、REF 字符串/系统变量、私有多维与动态引用隔离 | `suite_scope`、`suite_language`（原 `test_user_functions`）、`suite_scope` |
| 23 | 24个排序场景：稳定性、字符串空键、MASTER 任意位置、TARGET/ASSI 跟随、完整多维载荷 | `test_sort_chara` |

场景11运行存读档流程，runner 在临时副本中开启二进制存档；`LOADDATA` 后只在
`SYSTEM_LOADEND` 断言，必须输出
`[LOAD40] completed assertions=22 expected=22 failures=0`。
前置失败与执行数量使用 GLOBAL 保存，避免加载擦除证据。

场景22另调用 `run_extension_lifetimes.py`。它复制示例 CSV、覆盖
`fixtures/extension_lifetimes/CSV/VarExt.csv`，只装载自包含 ERB；8个模式、
1092条断言覆盖 SAVE/GLOBAL/STATIC/未列入对象的 RESETDATA、RESETGLOBAL、
LOADDATA、LOADGLOBAL。普通/全局存档均由独立 CLI 进程写入和读取，检查真实
二进制文件，验证 MAP 内容/顺序、XML 删除/恢复、DT 行内容/ID与列类型。
所有存档及 ID 对照文本都在临时目录，完成后删除。

### C++ 用例的组织：一个子系统一个可执行

引擎侧 CTest 的注册表在 `src/eraengine/tests.cmake`（唯一事实来源），不再把
`add_test` 散落在库/QML/安装规则之间。用例按子系统合并成 12 个组，每组一个
可执行、一个 CTest 条目、一个标签：

| 组 | 标签 | 组成（原用例） |
| --- | --- | --- |
| `suite_storage` | 存储 | 数组形状、存储形态、角色 arena、变量表、名字/字符串定位、`VARSIZE` 视图 |
| `suite_scope` | 作用域 | 作用域管线、默认值绑定、私有表、段作用域、条件作用域、缓存 |
| `suite_flow` | 控制流 | 执行链、控制流、位置状态、GOTO 标签、跳转标记、结构配对、静态目标、表情流 |
| `suite_language` | 语言语义 | 语句、表达式类型、内置/用户函数、参数类型、PRINT 模板与标签链 |
| `suite_parse` | 解析诊断 | 解析表、AST、检查、下标越界、预处理、诊断限流 |
| `suite_loader` | 装载 | 快照/契约装载、目录模式、加载顺序、目录树、新游戏、二进制数据、异步 |
| `suite_encoding` | 编码 | 文本编码、SJIS、编码探测、文件大小写 |
| `suite_csv` | CSV | CSV 装载、名表、开关、变量尺寸 |
| `suite_console` | 控制台视图 | 控制台后端/按钮/平面、GUI 管理、资源图、图像布局、键位、无头测宽 |
| `suite_system` | 系统流程 | 系统流程、输入、DBus、GETCONFIG、Replace 三件套 |
| `suite_audio` | 音频 | 音频管线 + 播放契约 |
| `suite_extension` | 扩展 | 扩展注册表、往返、ECD 命令覆盖 |

合并只做三件事：把每个用例的函数体包进自己的 namespace（同名 `check`/夹具不再
冲突）、把 `main` 改名 `run_<用例>`、在生成的 `main` 里顺序调用并在每组之间复位
进程级状态（日志过滤器、消息处理器、工作目录）——这些是进程全局的，逐个进程跑
时无所谓，合并后必须显式还原。断言文本、夹具与失败信息逐字未改，所以每组输出
与合并前逐个跑完全一致。

必须在独立进程里跑的用例仍是单文件：`test_cli`（需要游戏目录参数，由场景驱动）、
`test_qml_console`（Quick Test）、`test_ast_span`/`test_parse_diagnostic`（`QTEST_MAIN`）、
`test_g_drawing`（要 `QGuiApplication`）、`test_save_variable_map`（含第二个 hash 种子跑法）。

脚本级检查只有**一个** CTest 条目 `test_unified`（标签 `示例脚本`）。它由
`src/eraengine/test/test_unified.cpp` 驱动，一次跑完原先散在 ctest 之外的 python 闸门
与 32 个场景：

| 子任务 | 内容 |
|---|---|
| `doc_smoke` / `doc_sections` / `doc_coverage` / `doc_audit` / `doc_examples` | 文档清单、章节一致性、覆盖率、审计、示例注解 |
| `erb_fixture_roles` / `known_defects` | 夹具角色登记、已知缺陷 XFAIL 双向校验 |
| `example_ext` | 扩展场景一局（`test/example_ext`，场景 0；清单事实源 `test/example_ext/example_ext_groups.tsv`，先做与 `--check-groups` 同口径的静态一致性检查；场景 6 由 `gen_ext_scene.py` 根据 `ext_calls.tsv` 生成）；失败收集表 `ext_commands.tsv` 与逐名文档单独作为资料检查，见 `test/example_ext/README.md` |
| `scenes` | 场景 1..32，**同进程**持有 `local::test_cli` 逐场景跑（`--scene N` 单跑），清单事实源仍是 `test/example_groups.tsv` |
| `runner_contract` | 场景号合法性（拒绝 `--case`/前导零/越界/多参数）与终态闸门 |
| `input_channel` | 同进程直接调 `input()`/`sendCommand()`/`screen()`/`debugInfo()` 验证统一输入通道 |

```sh
cmake --build build --target test_unified
ctest --test-dir build -R '^test_unified$' --output-on-failure
./build/src/eraengine/test_unified --list          # 子任务清单
./build/src/eraengine/test_unified --only doc -j 4 # 只跑文档闸门
```

C++ 中等价的脚本结果断言迁入 ERB，保留 AST/PC/步数限制、错误信号、缓存容量及共享
AST 身份、显式作用域存储、角色 CSV 身份、存档格式/字节一致性、损坏载荷与失败原子性。
`test_train_reset` 和 `test_variable_mutability` 已撤除独立目标：训练复位由场景27的
生命周期具名断言覆盖；可变性由场景1的 `MUTABILITY.ERB/.ERH` 覆盖，存储接口交叉检查
并入 `suite_storage`（原 `test_variable_storage_matrix`）。`test_print_whitespace` 的 AST 检查并入
`suite_language`（原 `test_print_template`），无有效断言的 `test_execution_engine` 演示目标删除。
`MIGRATED_CONTRACTS.ERB` 集中承接排序、配置、训练复位和画像等迁移契约，
与 `MUTABILITY` 一样作为场景调用的 helper，失败数须累计到所属场景。

原 `test_expression_system` 只打印词法/解析/求值结果，失败也返回0，已删除独立目标；
实际语义与类型断言由场景3及 `suite_language` 承担。
`suite_language` 保留尚需底层交叉检查的断言；`test_save_variable_map_hashseed`
继续检查不同哈希种子下的存档稳定性。

## 加载期诊断

ERB 加载阶段会报告并定位两类容易导致后续误报的源码问题：

- 函数标签之前或函数体之间的 `.ERB` `#DIM/#DIMS`：按 C# `ErbLoader.cs:345-351` 的口径告警并忽略，不会归给下一个函数；诊断包含文件名、行号和变量名。函数标签之后的 `#DIM/#DIMS/#DIM CONST`、`.ERH` 文件级声明、系统变量和内建作用域名仍按原规则处理。
- 表达式或赋值中无法在当前作用域、系统变量表、宏/内建运行时名称中解析的标识符：加载期报告文件名、行号和变量名，并使所在行失效；只有解析期确实标记为动态的变量名仍留给执行期解析，并按执行期路径限流。
- `INPUTS` 的默认值是 **FORM 字符串**（C# `Instraction.Child.cs` 的 `SP_INPUTS_ArgumentBuilder` 走 `AnalyseFormattedString`），所以字面量要加引号：`INPUTS "默认名"`。裸词在 FORM 里是变量引用，C# 与本引擎都在加载期判为未声明 —— 这是**真阳性**，夹具按引号写法修正。
- 反向的一条：引擎对「资源名」类实参**有意**接受裸词并按字面量取（`PRINT_IMG`、`SETBGIMAGE` 族，见 `execution_engine.cpp` 的 argText/raw 回退），所以这两族命令的裸词**不参与**未声明诊断 —— 诊断与引擎口径必须一致，否则引擎能跑的行会被加载期杀掉。C# 树里没有 `SETBGIMAGE` 族（移植侧扩展），`PRINT_IMG` 在 C# 会报未定义，这里是我们的有意偏差。
  两类位置**不报**（宁可少报，不能把能跑的行判成失效）：①`@"…{…}…"` 的格式化串内部——C# 在词法阶段就展开 `#DEFINE` 宏（`LexicalAnalyzer.Analyse` 的 `GetMacro`），我们的宏展开发生在预处理阶段，够不到这里；②变量的下标项——C# 在 `ConstantData.isDefined(varCode, idStr)` 成立时按名字归约（`ITEM:避孕套` 之类），名字是否合法取决于装载完成后的 CSV/常量表。
- 全角空格 `U+3000` 是标识符分隔符（C# `LexicalAnalyzer.IsWhiteSpace` 认 `' '`/`'\t'`/`'　'`）：`IF 子音　== 1` 里的 `子音` 后接分隔符而不是变量名的一部分。外部游戏实测有这种写法，吞进标识符会变成「未声明变量」。

C# 参考依据：`Emuera/GameProc/ErbLoader.cs:345-352`（函数标签后才接受 `#` 行）、`Emuera/GameProc/LogicalLineParser.cs:254-263`（函数内声明归属当前函数）、`Emuera/GameData/Expression/ExpressionParser.cs:255-270` 与 `Emuera/GameData/IdentifierDictionary.cs:609-645`（未知标识符抛错）。C++ 对应实现位于 `src/eraengine/GameProc/declaration_scan.cpp:118-190`（`#` 行归属）、`src/eraengine/GameProc/declaration_scan.cpp:377-412`（`declarationName`）、`src/eraengine/GameProc/era_parse_table.cpp:709-716`（函数外 `#` 行告警）和 `src/eraengine/GameProc/load_passes.cpp:1207-1281`（未声明标识符）；全角空格在 `src/eraengine/GameData/ast/expression_lexer.cpp:20-42`（`isIdentifierSpace`）。

## 快速开始

```bash
cmake --build build --target test_unified
./build/src/eraengine/test_unified                 # 默认：32场景 + 全部脚本闸门
./build/src/eraengine/test_unified --list          # 列出全部子任务
./build/src/eraengine/test_unified --scene 7       # 只跑一个场景：TRY列表与FUNC
./build/src/eraengine/test_unified --scene 13      # 输入、等待与鼠标
./build/src/eraengine/test_unified --scene 29      # PRINTC定宽与按钮布局
./build/src/eraengine/test_unified --scene 30      # CSV多维变量下标
./build/src/eraengine/test_unified --scene 32      # FINDCHARA 命名元素下标
./build/src/eraengine/test_unified --check-groups  # 不跑引擎，检查文件/菜单/直接分派
./build/src/eraengine/test_unified --emit-scene 21 # 单跑并打印原始输出（文档实测通路）
```

退出码：`0` 表示请求的每个场景都通过自己的断言与完成判据；任一场景失败则总结果非0，
其余场景继续执行以收集完整结果。`test_unified` 需要 `ERA_TEST_CLI` 指向同构建目录的
`test_cli` 可执行文件（`ctest` 会自动传入；组35的隔离/负向驱动也用它）。

## 真实游戏用法的语义边界回归

场景 **26**（`example/ERB/26_LOAD_SEMANTICS.ERB`）集中运行 **226 条具名语义断言**：
FL 容器 64 条、eraTW 控制流与字符串 56 条、eraMegaten 名单与聚合 68 条、共享数组切片 38 条。
来源与参考契约见 [数据说明](data/README.md#真实游戏用法的边界断言)。夹具自包含，无外部游戏运行依赖。

```bash
QT_QPA_PLATFORM=offscreen ERA_TEST_CLI=/tmp/build/Local_PC-Release/src/eraengine/test_cli \
  /tmp/build/Local_PC-Release/src/eraengine/test_unified --scene 26
ctest --test-dir /tmp/build/Local_PC-Release -R '^test_unified$' --output-on-failure
```

本场景进入默认完整32场景，沿用现有 `test_unified` 与 `check_erb_fixtures.py`。
ERB 入口累计四部分失败数，并核对 ASSERT helpers 实际执行的数量；runner 要求恰好一次
`[SEMANTICS] group=67 assertions=226 expected=226 failures=0` 完成记录，防止少跑、重复或提前退出。
静态夹具检查核对唯一断言名、数量及失败数累加，覆盖报告直接从 ERB 统计，无独立清单或校验脚本。
226 条为语义断言数，入口的数量断言另计，不表示 C++ 行覆盖率或分支覆盖率。

这些测试固定了共享数组读取器的边界：多维 SUMARRAY/STRJOIN 保留固定前缀、按末维长度读取，
REF、LOCALS/ARGS 调用帧和 CSTR 角色列经统一槽解析；索引表达式只求值一次。

## 32个编号场景与执行约定

`example_groups.tsv` 是编号、名称和文件映射的唯一来源。32个编号 ERB 文件各有一个
同号 `@EXAMPLE_SCENE_NN` 入口，`MAIN.ERB` 直接调用该入口；普通 helper 在所属场景的
同一 CLI 进程中依次执行并累计失败数，不再按历史片段另起进程。

| 场景 | 内容 | 文件（`example/ERB/`） |
| --- | --- | --- |
| 1 | 变量、赋值与语句 | `01_VARIABLE.ERB` |
| 2 | 系统数组与数组形状 | `02_ARRAYS.ERB` |
| 3 | 表达式、类型与字面量 | `03_EXPRESSION.ERB` |
| 4 | 声明、宏与名字诊断 | `04_DECLARATION.ERB` |
| 5 | 控制流、循环与标签 | `05_CONTROL.ERB` |
| 6 | 调用、返回值与用户函数 | `06_FUNCTION.ERB` |
| 7 | TRY列表与FUNC | `07_TRYLIST.ERB` |
| 8 | 字符串函数 | `08_STRING.ERB` |
| 9 | 数值、随机数与内置函数 | `09_NUMERIC.ERB` |
| 10 | CSV、角色与字符串名表 | `10_CSV_CHARACTER.ERB` |
| 11 | 存档、加载与真值表 | `11_SAVE_LOAD.ERB` |
| 12 | PRINT、PRINTDATA与显示行 | `12_PRINT.ERB` |
| 13 | 输入、等待与鼠标 | `13_INPUT.ERB` |
| 14 | 输入分派与交付契约 | `14_INPUT_DISPATCH.ERB` |
| 15 | BEGIN与事件流程 | `15_EVENT.ERB` |
| 16 | 错误终止与非法训练 | `16_ERROR.ERB` |
| 17 | RESTART与退出重启 | `17_RESTART.ERB` |
| 18 | 环境与剩余命令 | `18_ENVIRONMENT.ERB` |
| 19 | 音频、图片与图像生命周期 | `19_IMAGE.ERB` |
| 20 | 配置读取与Replace覆盖 | `20_CONFIG.ERB` |
| 21 | 文档语义冒烟 | `21_DOC_SMOKE.ERB` |
| 22 | COLUMN与NET扩展库 | `22_EXTENSION.ERB` |
| 23 | 角色作用域、实例与备份 | `23_CHARACTER.ERB` |
| 24 | 地图、路径与结算 | `24_MAP_PATH.ERB` |
| 25 | 入室整链与表情切换 | `25_ENTER_FACE.ERB` |
| 26 | 加载顺序与游戏语义边界 | `26_LOAD_SEMANTICS.ERB` |
| 27 | 训练状态、存读档与USERCOM | `27_TRAIN_STATE.ERB` |
| 28 | 稀疏训练按钮与服装HTML | `28_TRAIN_LAYOUT.ERB` |
| 29 | PRINTC定宽与按钮布局 | `29_PRINTC_LAYOUT.ERB` |
| 30 | CSV多维变量下标 | `30_CSV_INDEX.ERB` |
| 31 | 角色排序（SORTCHARA） | `31_SORTCHARA.ERB` |
| 32 | FINDCHARA命名元素下标 | `32_FINDCHARA_NAMED_INDEX.ERB` |

`test_unified --scene N` 为每个场景建立完整临时游戏副本，存档、图片和配置都在副本内读写；
完成后清理。默认、`0` 与 `--all` 都按编号运行完整32场景，并继续收集其它场景的失败。
原生菜单的0只提示使用 shell 全量入口；1～32直接分派，完整验收使用 runner，
由它提供专用输入、配置、负向加载及隔离契约。

场景11在副本中开启二进制存档，LOADDATA 清栈后的断言在加载钩子继续；
场景27、28分别先执行 USERCOM/服装 helper，再进入真实训练流程，保留前置失败累计。
场景29追加 `PRINTCの文字数:28`、`PRINTCを並べる数:4`、`ウィンドウ幅:1100`，
注入 `b,b,c,b`；场景29、30均要求严格通过，失败不分类为 XFAIL。

### 打印与排版验收

| 层次 | 入口 | 判据 |
| --- | --- | --- |
| ERB/CLI | 场景 12、19、28、29 | 文本展开、显示行回读、HTML 图层、系统菜单分组；场景 29 检查 122 列填充串、定宽文本与两行按钮值 |
| C++ | `suite_language`、`suite_console`（原 `test_console_backend`）、`suite_console`（原 `test_image_layout`） | 逻辑行与物理行、超宽折行与 `PRINTSINGLE`、网格及命中坐标 |
| QML | `test_qml_console` | 场景 29 在缩小后的真实舞台上验证两行四列、填充区命中、非按钮空白输入与续行点击；另用实际像素验证 HTML 图形定位不受渲染字号影响 |

命令、函数与参考实现的排版规则见 [PRINT](data/commands/PRINT.md)、
[PRINTCPERLINE](data/commands/PRINTCPERLINE.md)、[GETDISPLAYLINE](data/commands/GETDISPLAYLINE.md)
和 [HTML 显示](data/language/HTML显示.md)。CLI 屏幕文本不能代替 QML 像素和鼠标测试。

会结束或重启进程的契约由 `run_example_contracts.py` 按具名函数隔离：场景15的
`TEST_BEGIN` 检查返回标题；场景16的 `TEST_THROW`、`TEST_DOTRAIN` 检查精确错误、
Error 标记及终止后不可达行；场景17的 `TEST_RESTART_QUIT`、`TEST_FORCE_RESTART_QUIT`
检查宿主重启与标题重画。它们不使用旧编号分派，也不伪造 `ALL PASS` 汇总。
交互契约由 `run_interaction_contracts.py` 随所属场景执行；场景22另运行独立的扩展
对象生命周期夹具，场景21执行文档隔离与负向诊断夹具。

场景19保留303条图像契约，场景26保留226条游戏语义契约；`IMAGE32`、`group=67`
等完成标记保持稳定，数量检查仍防止漏调、重复或提前退出。

**测试不得依赖外部游戏目录**（`FL3.8/` 等已被 `.gitignore` 排除）。
需要的资源在 `test/example` 自建；额外外部冒烟用环境变量显式指路，未设置时跳过，
不写死外部游戏相对路径。


## EE 扩展「引擎桩」第一批真实现（2026-10）

背景：覆盖率报告（`data/coverage_report.txt`）把 EE 扩展里「只登记了名字、运行期留痕跳过」
的项标为**引擎桩**。本轮按「C# 权威语义可考 + 不需要新 GUI/网络后端」两条标准，
把其中 12 项做成真实现，桩数从 26 降到 **3**（不含 `COLUMN*`——它们是 ERB 库，
引擎无需实现，报告单列一行；其余是 C# 插件互操作、GUI 后端专属、无据可考的伪名 ——
见 `ee_extension.cpp` 的 `kStubs` 注释与 `gen_coverage.py` 的 `EE_STUB`/`EE_ERB_LIBRARY`）。

| 命令/函数 | 语义（C# 依据） | 实现位置 | 回归 |
| --- | --- | --- | --- |
| `TRYCALLF` / `TRYCALLFORMF` | `CALLF` 的 TRY 版：目标是式中関数时调用并**丢弃返回值**；不存在（`GetFunctionMethod(..., try=true) == null`）则静默跳过（`Instraction.Child.cs:1284`） | `script_runner.cpp`（CALLF 族分支 + `functionExistsKind >= 2` 预判） | 场景5（存在→副作用生效 / 不存在→静默） |
| `FORCE_QUIT` | 立即结束，不等输入（`Console.ForceQuit`） | `script_runner.cpp` QUIT 族 | 场景17 末尾（`★不应出现★` 未打印即通过） |
| `QUIT_AND_RESTART` / `FORCE_QUIT_AND_RESTART` | `QUIT` + 重启标志（`Program.rebootFlag` → `Reboot()`）；本移植经 `ProcessState::requestRestart()` → `SystemStateMachine::restartRequestedByScript` → `EraEngine::restartRequested` → 宿主 `reload()`（GUI：`Main.qml` 的 `reloadAsync()`；CLI：`reload()+runSystem()`） | `process_state.h` / `system_state_machine.cpp` / `eraengine.cpp` / `Main.qml` / `test_cli.cpp` | 场景17（结构性判据：重启标记 + 标题重画） |
| `FORCE_BEGIN` | `BEGIN` + `force`：跳过 `__CAN_BEGIN__` 状态检查，**关键字合法性仍先校验**（`Process.State.cs:181/207`） | `process_state.cpp` / `system_state_machine.*` / `script_runner.cpp` | 单测 `suite_flow`（原 `test_execution_chain`）（`Shop_CallShowShop` 下 `BEGIN` 被拒 / `FORCE_BEGIN` 成功 / 非法关键字照错） |
| `SKIPLOG` | 置「消息跳过中」（`console.MesSkip = n != 0`）。跳过中：`WAIT`/`WAITANYKEY`/`PRINT*W`/可跳过 `TWAIT` **自动放行**；`FORCEWAIT`（StopMesskip）与 `INPUT` 族（NeedValue）**不放行并清掉跳过状态**（`EmueraConsole.cs:1279` 的 `while (MesSkip && state == WaitInput)` 循环语义） | `execution_engine.h`（`m_mesSkip`）+ `script_runner.cpp` 各等待分支 + `eraengine.cpp` 的 `skipProvider(kind==1)` | 场景18（`MESSKIP()` 往返）、场景15的非终止 helper |
| `INPUTANY` | 整数/字符串**双通道**：整数 → `RESULT`、字符串 → `RESULTS`，**另一者保持原值**；画面上两种按钮都可点 | `script_runner.cpp` + `console_backend.cpp`（`inputAcceptsAny`）+ `system_state_machine.cpp`（`resumeString` 不再清 `RESULT` —— 原实现复用 `resume(0)`，违反 C#「另一者保持原值」） | 场景13（哨兵值验证字符串分支不动 `RESULT`） |
| `ONEBINPUT` / `ONEBINPUTS` | `BINPUT` 系的单字符版（C# `OneInput`）：等待/缺省/按钮白名单同 `BINPUT`，「只取首字符」属输入控件约束 | `script_runner.cpp`（BINPUT 族分支） | 场景21 冒烟（清单原为「未注册名」告警，现为真实现） |
| `GETMEMORYUSAGE()` | 进程内存用量（C# `Process.WorkingSet64`）：Linux 取 `/proc/self/statm` 的 RSS | `ee_extension.cpp` | 场景15、21 |
| `CLEARMEMORY()` | 强制回收并返回释放字节数（C# `GC.Collect()` 前后差值）。Qt 里**没有**内存用量 API（`qt_documentation_search` 核实：QCoreApplication 只有 `applicationPid()`、QSysInfo 无内存项），但**有回收原语**：`QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete)`（冲刷排队中的 `deleteLater()` 对象，文档明说这类事件只由事件循环/sendPostedEvents 分派）+ glibc `malloc_trim(0)` | `ee_extension.cpp` | 场景15、21 |
| `GETTEXTBOX()` / `SETTEXTBOX(s)` | 读/写输入框内容；`SETTEXTBOX` 恒返回 1（C# `ChangeTextBoxMethod`） | `console_backend.cpp`（`textboxText`/`setTextboxText` + `textboxTextChanged`）+ `ee_extension.cpp` | 场景18（写入后读回） |
| `FLOWINPUT` / `FLOWINPUTS` | 系统流程输入的选项（缺省值 / 字符串模式 / MesSkip 可跳过 / 强制跳过）：写在 `ProcessState.flowinput*`、**不自动复位**；由 `setWaitInput()` 消费 —— `forceSkip` 或 `canSkip && MesSkip` 时**不等待直接交付缺省值**（`Process.SystemProc.cs:108`） | `process_state.h` / `system_state_machine.cpp`（`setWaitInput` + `m_inputDeliveredImmediately` 重跑处理器）/ `ee_extension.cpp` | 场景13、21 + 单测 |
| `UPDATECHECK` | 结果写 `RESULT`：配置「UPDATECHECKを許可しない」→ 4；GameBase.csv 的「バージョン情報URL」未配置 → 3；有 URL 时 C# 走 `WebClient` 比对版本（本移植未接入网络栈，按失败路径记 3 并留痕）（`Instraction.Child.cs:2833`） | `main.qml` 无关；`eraengine.cpp` 注入 GameBase/配置服务 + `ee_extension.cpp` | 场景18（`RESULT == 3`）、21 |
| `ASSERT` | 运行期断言：条件为 0 → 报错终止（原实现只在解析期兜住名字、运行期被忽略） | `script_runner.cpp` | 场景18（`ASSERT 1 == 1` 现在真的通过） |

其余**保持桩**（并在 `ee_extension.cpp` / `fork_extension.cpp` 注明原因）：
`SETBGIMAGE` 族 / `TOOLTIP_*` / `HTML_PRINT_ISLAND*` / `BREAKBUTTON`（GUI 后端专属）、
`VARI`/`VARS`（C# 默认关闭的作用域变量声明）、
`GETTEXTSIZE`/`LCSVISASSI`/`OCLEARLINE`/`TINPUTAWAIT` 等幻影名已连同文档从清单与
桩表删除，写成这些名字现在按「未识别的指令」报警告（判据见 `test/data/README.md`
「已删除的伪名」）。
`CALLSHARP` 是**明确标记为「不可能实现」**的一条（qtcpp 跨平台 + 目标是 C# 托管 DLL），
见下文「.NET 系 fork 扩展」与 `test/change/commands.md` 的 CALLSHARP 节；
`DT_COLUMN_OPTIONS` 已随 .NET 族**真实现**（不再是桩）。

`COLUMN*` 单独说明（见下文「COLUMN 库」与 `gen_coverage.py` 的 `EE_ERB_LIBRARY`）：
它们是 **ERB 库**而非引擎命令，引擎侧没有东西要「实现」，故**不计入**「引擎桩/完成度」；
报告里单列「其中 ERB 库（引擎无需实现）」一行。覆盖率不再靠裸命令名（那是名字容忍桩、
零执行），而是靠手写场景22 的 `CALL`（`gen_coverage` 的 `EE_STUB` 因此从 14 收到 **3**）。

历史验证（2026-10）曾记录 CTest 34/34、COLUMN 调用及文档冒烟断言通过；
该数字是当时快照，不是当前测试总数或本次执行结果。对应现有场景21、22。
文档冒烟刻意打印的超长行曾产生两条“区块越出 root 宽度”渲染自检告警。

## COLUMN 库（`COLUMN*` = EmueraEE 的 COLUMN_LIB，不是引擎命令）

### 它是什么

`COLUMNCREATE` / `COLUMNRESIZE` / `COLUMNMOVE` / `COLUMNCOLOR` / `COLUMNBGCOLOR` /
`COLUMNDIRECTION` / `COLUMNPRINT` / `COLUMNPRINTL` / `COLUMNPRINTW` / `COLUMNWAIT`
（再加一条 `COLUMNCLEAR`：readme 未列它，签名与语义是按同族命名**推断**的，见
`test/data/commands/COLUMNCLEAR.md`）是 **EmueraEE 发行版附带的一份 ERB 库**：

* 名称为「カラム機能試作ライブラリ COLUMN_LIB」，作者 **Enter**，源码不随 EmueraEE
  发行（`read me(COLUMN_LIB).txt` 原文只说「拙作 EmueraEE の GDRAWTEXT を使用した
  カラム生成ライブラリです」）；本仓库两份 C# 源码（`Emuera/`、`emuera.em/`）里
  `grep COLUMN` **无任何命中**——即**引擎里没有对应枚举/方法**。
* 它做的事：用 EE 的 `GDRAWTEXT` 在画面上开一块**独立的可滚动文本区（列）**，
  再往里面打印。所以「列」不是引擎窗口控件，而是「库函数 + 图像命令」的组合。
* 本仓库只保留其说明文档（`eraTW/README集/EmueraEE Readme/read me(COLUMN_LIB).txt`），
  **没有库本体**。

### 它怎么加载 / 怎么调

* **加载**：与普通 ERB 一样 —— 把 `COLUMN_LIB.ERB` 放进游戏的 `ERB/` 目录，
  启动时被 ERB 加载器连同其它脚本一起扫描进来（`.ERH` 头文件同理自动加载）；
  引擎不参与、也不需要登记。`test/export_command_tables.py` 之所以把 `COLUMN*`
  放进「EE 扩展命令」清单，是因为它们**只在 EE 文档清单里出现**（`EE_DOC_ONLY`），
  并不代表引擎内建。
* **调用**：全部是**普通用户函数**，一律 `CALL`：
  ```erb
  CALL COLUMNCREATE, 0
  SIF RESULT == 0
      PRINTL 列 0 已存在。
  CALL COLUMNRESIZE, 0, 2000, 3000
  CALL COLUMNPRINTL, 0, "你好，列世界。"
  CALL COLUMNWAIT
  ```
* **本移植的登记只是「名字容忍」**：`ee_extension.cpp` 的 `kStubs` 登记了这些名字，
  让**裸写**形态（`COLUMNCREATE 0`）在**装载/运行期不报「未知命令」**（静默桩）。
  它**不改变** `CALL` 的解析：`CALL COLUMNCREATE, …` 仍只会找到游戏自带的
  `@COLUMNCREATE`，**找不到就报 `CALL label not found`**（与 C# 一致）。
  场景22 专门钉住这个差别：库在时 `CALL` 生效、裸写不进入库。

### 测试为什么「手写」而不是生成

场景21 由 `gen_doc_smoke.py` 从文档签名合成，命令类只会写**裸命令名**
（`COLUMNCREATE 0`）——对 `COLUMN*` 而言那就是命中名字容忍桩、**零执行**，
测不出任何东西（这正是「无法自动测试的内容」）。所以：

* `doc_smoke.tsv` 里这 11 条改回 `mode=skip`，注明「ERB 库函数…由手写场景22 覆盖」；
* 手写场景 **22** 随 `test/example` 提供一份**夹具库**（`COLUMN_LIB.ERB`/`COLUMN_LIB.ERH`，
  复现文档写明的状态机与返回值；原版绘制依赖 `GDRAWTEXT`，本移植仍是桩，故夹具只存状态），
  用 `CALL` 逐条断言，并额外断言「裸写 ≠ 调用」。

### 顺带修掉的引擎缺陷（场景22 暴露）

手写夹具用 `#DIMS BUFFER, 32, 64`（每列一行缓冲）时发现：**2 维字符串数组的元素赋值
从不生效**。根因 `execution_engine.cpp::writeStringValue`：它算出 `ref.indices` 后
**只取第一个下标**写进 1 维表（`setGlobalStr1D`），而读侧按 2 维取值
（`getGlobalStr2D`）——写读不同表，`X:i:j = …` 读回恒为空串（`COLUMNCREATE` 这类
「每列一条字符串缓冲」的 ERB 库整个失效）。修：按声明维数 + 左值下标个数分派到
`setGlobalStr2D`。回归：单测 `suite_language` §7（写入 2 维表 / 不落 1 维表 /
写读两路径一致）、场景22 的缓冲断言。

## .NET 系 fork 扩展（`MAP_*` / `ENUM*` / `XML_*` / `DT_*` / `CALLSHARP`）

这一族（61 个式中函数 + 2 条命令）在 Emuera 原版是**对 .NET 运行期能力的封装**：
`Dictionary<string,string>`（MAP）、名字内省＋`Directory.EnumerateFiles`（ENUM）、
`System.Xml.XmlDocument` + **XPath `SelectNodes`**（XML）、`System.Data.DataTable`
（DT，类型化列 + `id` 主键 + `DBNull` + `DataView` 过滤语言 + XSD/XML 序列化）、
以及 `Assembly.LoadFrom` + `IPluginMethod`（CALLSHARP）。

设计文档：`thoughts/design/2026-10-07-dotnet-fork-extension-commands.md`。结论是
**「仿照语义」自研，不引入数据库/第三方 XML 库**（依据：① 语义本来就窄；
② 静态核查 `eraTW`/`eraMegaten` 的 ERB/ERH 未发现 XML/DT 直接调用，FL 则大量使用；
③ 唯一没有现成替代品的只有 XPath —— Qt 6 已移除 XML Patterns，反正要自己写）。

| 族 | 实现（`GameProc/fork_*.cpp`） | 依赖 |
| --- | --- | --- |
| `MAP_*`（12） | `QHash` + 插入有序键表；`MAP_TOXML` 按文档**逐字**拼 `<map><p><k>/<v></p></map>`（不转义） | 无 |
| `ENUM*`（10） | 引擎名字表（`userFunctions()` / 变量表 / 宏表，经 `ExtensionContext` 的 `enumFunctionNames`/`enumVariableNames`/`enumMacroNames` 注入）；文件枚举复用预扫描目录树，其余名字表保持原顺序；匹配**不区分大小写**、输出保持原样 | `Qt6::Core` |
| `XML_*`（18） | 自建小 DOM（元素/文本/属性/注释/PI + 父指针）+ **自研 XPath 子集**（`/a/b`、`./k`、`//t`、`.`、`..`、`@attr`、`*`、`[n]`、属性等值谓词 `[@k='v']`）；解析/序列化用 `QXmlStreamReader/Writer` | `Qt6::Core`（**不链 `Qt6::Xml`**） |
| `DT_*`（21） | 内存类型化表（`id` long 主键、`int8/16/32/64/string`、`DBNull`、列默认值）+ **自研过滤/排序子集**（`= <> < > <= >= AND OR NOT LIKE IN IS [NOT] NULL`、`col [ASC\|DESC]`）；`DT_TOXML/FROMXML` 的 XML **形状自定**（只要求「命令调用成功 + 返回值/往返正确」，不与 .NET 的 `WriteXmlSchema/WriteXml` 逐位互换） | 无 |
| `CALLSHARP`（1） | **保持桩（本移植不实现 —— 标记为「不可能实现」，非「待补全」）**：目标是 C# 托管 DLL（`Assembly.LoadFrom` + `IPluginMethod`），① 本移植是 qtcpp **跨平台**项目，装载本机共享库要平台相关代码（`LoadLibrary`/`dlopen`/APK 内 `.so`）；② 托管程序集任何 C/C++ 宿主都执行不了，照原样兼容不可达；③ .NET 侧自标「危险功能」、样例游戏零使用 | 无 |

**新增依赖 = 0**（只用已链接的 `Qt6::Core`）。返回值/边界语义逐条对齐
`test/data/functions/{MAP_*,ENUM*,XML_*,DT_*}.md`，由**手写场景22**按明确的语义断言验证，
场景21负责签名冒烟；不能据名字出现就宣称所有函数的全部语义已覆盖。
`CALLSHARP` 不含在语义断言内，见上表与 `test/change/commands.md`。

场景22 的 XML 部分还覆盖 FL3.8 用语集空白的回归：字符串数组元素作为
`XML_SET`、`XML_ADDATTRIBUTE`、`XML_ADDNODE` 的第一个实参时，回写必须保留
非零下标（含变量和表达式下标），同时验证返回值、修改内容、第零项与相邻元素未变。
运行：`./<构建目录>/src/eraengine/test_unified --scene 22`；该回归按正确行为断言，
未登记为 XFAIL，存在下标丢失问题的引擎会直接报 FAIL。

### XML/DT 变量关系回归

C# 逐项说明与游戏来源见 [`data/language/xml_dt_variables.md`](data/language/xml_dt_variables.md)，
对应函数文档链接回这部分回归。场景22新增 **108 条语义断言 + 1 条执行数量检查**，复用现有入口，
不依赖 FL/eraTW/eraMegaten 文件。覆盖：

- XML 文本输入、文档字典与 BYNAME 键的区别，源字符串拷贝与 DOM 的独立性；
  字符串元素回写、两层 REF 透传、输出数组忽略下标从零写、容量截断和旧尾项保留。
- FL 的 RESULTS 同槽读入/输出、长度1 IDX 保存 DT 行 ID、DT_SELECT 中间空参数；
  显式数组与默认 RESULT 的两种布局，表达式与裸写调用对 RESULT:0 的不同影响。
- DT_ROW_SET 按主键修改，ROW_ADD/SET 的数值与字符串数组输入；删除后序号移动而 ID 保持。
- DT_TOXML 的 schema 副输出与数据返回值、显式输出下标和 RESULTS 重叠时的覆盖顺序；
  FROMXML 创建独立表并保留 ID，不断言 .NET 序列化字节完全一致。

新增数组输入用例检出了移植缺陷：ROW_ADD/ROW_SET 把整数值数组当字符串读取，
导致数值列赋值失败；`fork_datatable.cpp` 已改为按值数组类型读取，保留 C# 的预期。

本地 ERB/ERH 静态核查中，FL 直接使用 XML/DT；eraTW、eraMegaten 未发现这两族函数的直接调用，
它们的 REF、数组与结果槽用法由现有场景26作对照，不计作 XML/DT 游戏兼容测试。
FL 的连续 XPath 谓词、`text()`、并集以及外部 XSD 不属于这次变量回归的通过结论。
`XML_GET` 的属性等值谓词已有回归，但仍不代表完整 XPath 支持。

运行 `./<构建目录>/src/eraengine/test_unified --scene 22`，或
`ctest --test-dir <构建目录> -R '^test_(example_22|extension_registry|extension_roundtrip)$' --output-on-failure`。
场景22包含在默认完整32场景中；数量断言位于调用者，检查 helper 返回后实际执行的断言数，避免整体漏调或提前返回后假绿。

### 为此改动的引擎行为（两处，都会影响所有扩展）

1. **式中函数的「裸写」形态现在真的执行**（`ExtensionRegistry::runStatement`）：
   C# 里方法与函数同表，`DT_ROW_ADD "t", "lv", 1` 这类**语句位置**调用就是
   「先调用该函数，再把整数返回值写入 `RESULT:0`、字符串返回值写入 `RESULTS:0`」
   （`emuera.em/.../Instraction.Child.cs:579-598`），函数内部副输出先发生。此前本移植把这种形态当「式中函数裸写」静默跳过，
   于是 `.NET` 族全部命令（`DT_CREATE`/`MAP_SET`/`XML_DOCUMENT`…）在游戏里等于空操作。
   现在按实参 AST 求值后调用（并跳过逗号族切分产生的 `,`/`:` 标记操作数）。
2. **注册过的扩展语句参与「是不是指令」的判定**（`AstBuilder::isExactInstructionName`）：
   否则含 `=` 的行 —— 典型是 `DT_COLUMN_OPTIONS "t", "c", DEFAULT = 1` ——
   会被先判成赋值语句，永远到不了扩展语句分派。

历史验证（2026-10）记录扩展契约与文档冒烟通过；现有入口为场景21、22。
eraTW 冒烟（`1,0,410,99`、`1,0,400,97,0`）当时无执行错误、装载告警无“未识别”。
这类外部游戏记录仅保留作修复背景，不是当前自包含套件的运行依赖。

> `CALLSHARP` **保持桩**：本移植把它标记为「**不可能实现**」（而不是「待补全」）。
> 理由见 `test/change/commands.md` 的「CALLSHARP」节与 `fork_extension.cpp` 的说明 ——
> ① qtcpp **跨平台**项目，装载本机共享库需平台相关代码（Windows `LoadLibrary` /
> Linux `dlopen` / Android 还要处理 APK 内 `.so` 的路径与权限）；
> ② C# 插件是**托管程序集**，任何 C/C++ 宿主都无法执行，照原样兼容不可达；
> ③ .NET 侧自标「危险功能」，样例游戏零使用。覆盖清单里它标 `mode=skip` 并注明原因。

## 文档语义测试（场景4、5、15）

场景4、5、15 的用例**全部推导自 ecd/docs 规范文档与 C# 权威源码 / eraTW 自带
EmueraEE·私家改造版 readme**，不参考本移植实现：

* 场景4：`ecd/docs/reference`（表达式/语句/结构/变量/版本索引）、`spec/EraBasic`、
  Emuera C#（`OperatorCode`/`CreateBar`/`EraStreamReader`/`ErbLoader` 等）。
  覆盖：进制字面量、`^^`/`!&`/`!|`、字符串重复 `\@…\@` 三元、FORM 对齐、
  `__INT_MAX__` 系常量、`;!;` 行、行连接 `{}`、ERH 宏与广域/全局变量、
  `#LOCALSIZE`、LOCAL 静态保留、参数初始值、REF 引用传参、`'=`、
  BARSTR/GETTIME/GETEXPLV/POWER/RESET_STAIN/SAVEDATA_TEXT、
  STRJOIN/ARRAYREMOVE（v18 语义）、UNICODE 控制码（v18 语义）。
* 场景5：eraTW ERB 惯用法（CASE 多值+区间、SIF…RETURNF 链、TRYCCALLFORM、
  CSV 名下标、`#DIMS` 初始化列表、全角名变量）+ EE readme（EXISTFUNCTION、
  TRYCALLFORMF、EXISTSOUND、GETDISPLAYLINE、GETDOINGFUNCTION、BINPUT 缺省值）。
  新增 `example/CSV/DAY.csv` 验证 DAYNAME。
* 场景15：`ecd/docs「ERB 的内置流程」`——BEGIN FIRST 触发 @EVENTFIRST、
  PRI→普通→LATER 顺序、#SINGLE 返回 1 跳过本组、#ONLY 终止事件。

这些断言编码规范行为，历史记录在2026-10通过；现在分别由场景4、5、15执行，
均包含在默认完整32场景中。事件入口的终止流程由具名隔离契约检查。

本轮（2026-10）为让相关文档契约转绿而对移植做的修复：

* **ERH 对象宏**：`#DEFINE NAME body` 的替换体未剥离宏名，`body` 错成
  `"NAME body"` 并自引用膨胀（`DOC_HELLO "你好宏" "你好宏"…`、`DOC_MAC_27`→0）。
* **SAVEDATA 字符串实参**：`SAVEDATA 40, "标题"` 的第二实参是整段引号字面量
  （已去引号、无 AST），此前被当表达式求值成 0 → `SAVEDATA_TEXT` 落空。
* **`DAY.csv` 名表（已移入扩展）**：`DAYNAME`（含 fork 一并实现的 `TIMENAME`/
  `MONEYNAME`）与 `DAY/TIME/MONEY → *.CSV` 名表映射由 **EmueraEE 扩展**登记
  （`ee_extension.cpp` 经 `ExtensionAstAdapter::declareVariable`/`declareNameTable` →
  运行期扩展变量表），不再写死进核心：`system_variables.h`（类型表）、
  `variable_config.cpp`（默认尺寸）、`constant_table.cpp`（名表映射）现只保留
  **原生**条目。另修 `RESETGLOBAL` 不再清空 `<VAR>NAME` 名表（场景11 的
  `RESETGLOBAL` 曾把 `DAYNAME` 清掉）。
* **EE 式中函数**：`EXISTFUNCTION`（1/2/3/0 + 第二参大小写选项）、
  `GETDOINGFUNCTION`、`GETDISPLAYLINE`（按逻辑行、0 起算、越界空串）——
  **实现全在扩展侧**（`ee_extension.cpp` 经 `ExtensionRegistry::regExpr` 登记，
  声明注入运行期扩展函数表；原生函数表不变），引擎只提供 services 与
  `BuiltinOp::Extension` 求值回调；同时支持伪变量 0 参写法 `LINECOUNT()` 与
  字符串赋值右值的**单个函数调用**（`RESULTS:0 = GETDOINGFUNCTION()`）。
* **`BINPUT`/`BINPUTS`**：无按钮时直接把缺省值写入 `RESULT(S)`（不等待）；
  裸执行（无按钮、无缺省值）按输入族桩容错跳过、不报错（场景13）。
* **`BEGIN`**：此前会 `returnFromCall()` 回到调用方（菜单继续跑到 `ONEINPUT`），
  导致 `BEGIN FIRST` 不触发 `@EVENTFIRST`；改为对齐 C#：清空调用栈、`Halt`
  交还系统层。事件分组同步改为 `#PRI → 普通 → #LATER`，`#ONLY` 为「该函数
  返回后终止整个事件」的标记（场景15）。

## eraTW「採集場所一覧」回归（2026-10）

用 `test_cli` 复现 eraTW `1,0,410`（`--script 1,0,410,99`）时发现「选项是数字、
输入 99 无法返回」。定位到**两个独立缺陷**，均按 C# 权威语义修复：

* **标签名大小写不敏感**（`era_parse_table.cpp`）：`labelPositions` 原以标签
  原样大小写为键，而式中调用用户函数的求值回调会把名字 `toUpper()` 后再查
  （`ExpressionEvaluator` → `ScriptRunner::invokeUserFunction` → `callLabelWithReturn(info->name)`），
  于是**混大小写**的 `@ForagePlaceName` 恒查不到 → `%ForagePlaceName(x)%`
  恒返回 0：`@SHOW_GATHERING_LIST` 里 `IF ForagePlaceName(PLACE) != ""` 对
  99 也成立 → 不进 `RETURN -1` 分支 → 无法返回。改为存储/查找统一折叠大写
  （对齐 C# `ErbLoader.LabelDic` 以 `ToUpper` 为键）。
* **字符串 `=` 赋值右值 = 格式化串**（`execution_engine.cpp::handleStringAssignment`）：
  裸文本一律字面量（对齐 C# `AnalyseFormattedString`），只有裸**字符串**变量名
  才按变量引用求值。旧实现把「任意已知变量/系统变量/角色变量」都当引用，
  于是 eraTW `DIM.ERH:91 #DIM CONST 斜角的竹林 = 430`（地图地点编号）与
  `@ForagePlaceName` 的 `LOCALS = 斜角的竹林`（地点名字符串）**同名碰撞**时，
  取到整数常量 430 → 「採集場所一覧」整列显示 430/460/470… 数字。

回归：`suite_language`（§7 混大小写式子调用）、`suite_language`（§9
整数名当字面量、字符串名当引用）。

## eraTW「画像表示設定」示例立絵回归（2026-10）

用 `test_cli` 复现 eraTW `1,0,400,97`（`--script 1,0,400,97,0` 打开画像显示）
时发现「示例立絵的图片没有」（`▼示例▼` 之后一行空白，无 `part image`）。

根因：**`#DIM REF` 形参绑定到系统变量时读不到值**。`@PRINT_TARGET_IMAGE(ターゲット)`
用 `#DIM REF ターゲット` 接收系统变量 `TARGET`（`CALL PRINT_TARGET_IMAGE(TARGET)`）。
REF 别名机制（`VariableStorage::setReference`）只对**用户全局槽**生效，而系统变量
按**名字**分派到各自数组（`m_target` / `m_flag` …）。于是函数体内 `SIF !ターゲット`
经 `getGlobalInt1D("ターゲット")` 落到同名用户全局槽（恒 0）→ 提前 `RETURN` →
示例立絵整块不显示。

修复（`variable_storage.{h,cpp}` + `expression_evaluator.cpp::readIntArray`）：
新增 `VariableStorage::systemVariableName(name)`，把名字先经 REF 引用表解析，
`hasSystemVariable` / `getSystemVariable` / `setSystemVariable` 与整数组读取
（长度 + 元素）都改用解析后的名字 —— REF 到系统变量的读写回到系统变量通道。
`test_cli eraTW --script 1,0,400,97,0 --model` 现可见
`part image src=立絵_裸_笑顔_1`。

回归：`suite_language`（§8 REF 形参 ← 系统变量 TARGET）。

## eraTW「画像表示設定」的选项 4/5/6（2026-10 修正）

打开 `1,0,400,97`（`--script 1,0,400,97,4,5,6`）后，画面上的「画像尺寸」档位
（选项 4：`[180]→[270]→…`）与「拡大/縮小」（选项 5/6：`100％→110％→…`）
**状态确实在变、显示文字也在变，但 `▼示例▼` 立絵一点都不跟着缩放** ——
看起来就是「4 5 6 无效」。

抓法：`QT_LOGGING_RULES="era.trace.debug=true"` 看 `DEBUGPRINTFORML` 打出的
实际 HTML，得到

```
<img src='立絵_裸_笑顔_1' srcb='立絵_裸_通常_1' height='0' width='0' ypos='0'>
```

即 `{画像縦幅}` / `{画像横幅}` 全是 **0**（于是渲染回落到精灵原始尺寸）。

根因：**`GETCONFIG` / `GETCONFIGS` 完全没接线**（`setConfigProvider` 只在
单测里被调用过，引擎装配里没有）。eraTW 的像素换算全建立在它上面：

```erb
角色画像表示尺寸比 = 100 + isModifier
SIF MIN(FLAG:画像表示,ターゲット人数) * (默认角色画像横幅 * 角色画像表示尺寸比/100) > GETCONFIG("ウィンドウ幅")
	角色画像表示尺寸比 = 100 * GETCONFIG("ウィンドウ幅") / …
画像縦幅 = (默认角色画像横幅 * 拡大比率) / GETCONFIG("フォントサイズ") * …
```

`GETCONFIG(…)` 一律 0 → `角色画像表示尺寸比` 被上面的「窗口宽限幅」算成 0
（`… > 0` 恒真）→ 除以 `フォントサイズ`=0 又走引擎的「除零得 0」保护 →
`height='0' width='0'`。于是选项 4/5/6 改的 `默认角色画像横幅` / `isModifier`
根本进不到 `<img>`。

修复（`Config/config_loader.{h,cpp}` + `eraengine.cpp`）：
新增 `ConfigLoader::configValueInErb(key, out)`，对齐 C# `ConfigData.GetConfigValueInERB`
的**白名单**（只有列出的配置项可被 ERB 读出），并按项类型决定返回值形态 ——
`<bool>` → `"1"/"0"`、`<Color>` → `((R*256)+G)*256+B`、`<int>/<Int64>` → 数值、
`<string>/<char>/<TextDrawingMode>` → 原样文本；缺项回落 C# 内建默认
（フォントサイズ 18 / 一行の高さ 19 / ウィンドウ幅 760 / 描画インターフェース
TEXTRENDERER …）。引擎装配里把它接到 `ExpressionEvaluator::setConfigProvider`。
eraTW 的 `emuera.config`（フォントサイズ 16 / 一行の高さ 16 / ウィンドウ幅 1400 /
描画インターフェース TEXTRENDERER）现在能真正读到。

验证（`--model`，`▼示例▼` 的 `part image src=立絵_裸_笑顔_1`）：

| 操作 | 显示 | 图片 cols |
| --- | --- | --- |
| 初始 | `[180]：100％` | 23 |
| 选项 4 | `[270]：100％` | 34 |
| 选项 5 | `[270]：110％` | 37 |
| 选项 5 | `[270]：120％` | 41 |
| 选项 6 | `[270]：110％` | 37 |
| 选项 6 | `[270]：100％` | 34 |

（`height/width` 属性单位是「1/100 字号」，故 `180*100/16 = 1125` 恰好等于
180px 立絵在字号 16 下的原始宽度 —— 100％ 时与修复前外观一致，只有 4/5/6
才看得出变化。）

**同一页其它选项**（逐个用 `--script` 喂入 + `:e` 读状态核对，均正常）：

| 选项 | 效果 | 实测 |
| --- | --- | --- |
| 0 | `FLAG:画像表示` 开关 | 画像显示 ↔ 画像不显示 |
| 1 / 2 | 显示人数 ±（clamp 1..10） | 1→2→3 / 3→2→1（到 1 停） |
| 3 | `FLAG:立絵種類` | `[立絵]` ↔ `[顔]` |
| 4 | 尺寸档位 180→270→360→540→720（多尺寸开关） | `[180]`→`[270]`（默认角色画像横幅） |
| 5 / 6 | `isModifier` ±10（clamp ±50） | 100％→110％→120％ / 回落 |
| 7 | `FLAG:画像表示位置` | `FLAG:画像表示位置` 0→1 |
| 8 | `FLAG:画像枠表示` | 图像边框 OFF→ON |
| 9 | `FLAG:巨乳差分表示` | 0→1 |
| 10 | `FLAG:追加エフェクト` | 不显示→显示 |
| 11 | `FLAG:自慰画像非表示` | 不显示→显示 |
| 12 | `INVERTBIT 顔絵付きメッセージ,0` | 无→有→无 |
| 13 | `FLAG:挿絵表示` | OFF→ON |
| 14 | `FLAG:射精画像種類` ++（≥3→0，仅挿絵 ON 时） | 断面＋効果音→只有断面→只有効果音→回环 |
| 15 | `FLAG:アニメーション` ++（≥6→0） | 重複 1回→2回→3回 |
| 16 | `INVERTBIT FLAG:挿入アニメ过滤器,0` | `[〇]`↔`[×]` |
| 999 | `VARSET TARGET` + `RETURN 0` | 返回上一级 |

回归：`suite_system`（原 `test_getconfig`）（白名单 / 类型 / 默认值 / eraTW 除零回归）。

`CSV/_Replace.csv` 在普通配置之后加载，`_Replace.csvを利用する` 默认启用，
也接受汉化键 `启用_Replace.csv`。替换项覆盖 `_default.config` / `emuera.config`，
`_fixed.config` 中显式锁定的值仍优先。文件只接受原版 `replaceArray` 的键及逗号/冒号
分隔格式；值中后续的逗号、冒号与引号按原文保留。替换层不参加普通设置的写回。
`suite_system`（原 `test_replace_config`） 覆盖解析、编码、大小写路径、白名单、保存不改写 CSV、同步/异步
重新加载与真实 SHOP 输入分派；`./build/src/eraengine/test_unified --scene 20` 覆盖脚本侧 `GETCONFIG`
及 `販売アイテム数,0` 的确认框输入门槛。

> 备注：`--check` 对 eraTW 的**开头几帧**会报「屏幕空行过多（36/45）」，
> 这是标题/载入画面的启发式误报（与本次改动无关，已用 `git stash` 对照确认）。

## 跨行图片的「可见窗口」与 `<img ypos>`（2026-10 修正）

选项 4/5/6 改成按资源尺寸排版之后，立絵不再是一行高的方块，于是暴露出两个
**既有**缺陷（都发生在 `ConsoleBackend::visibleBlocks()`）：

### ① 「不完整显示立绘，立绘就消失」

可见窗口只遍历 `[windowFirstLine, 行数)` 这些**行**。跨行图片的锚点行一旦滚出窗口
顶部，整张图就不再产出区块 —— 即使它还有大半张露在可见区里。

修：窗口上方再多扫 `m_maxSpanReach` 行（缓冲里最长区块的「向上探出量」，含 ypos
负偏移），再按**绘制矩形与窗口相交**过滤（`topRow + rows > 0 && topRow < 窗口行数`）。
`row` 允许为负，交给 QML 视口的 `clip` 裁掉多余部分。

### ② 「边框没有在立绘边缘」

eraTW 的画像枠・時間停止・特效都是**另一张图叠在立絵上**：它们各自被打印在自己的
行里，靠 `<img ypos=N>`（N = 字号百分比，负值向上）被拉回去盖住立絵。

修：`ConsoleSpan::yposRaw` → `ConsoleLayout::measurePart` 折算成像素
（`top = raw_ypos * FontSize / 100`，对齐 C# `ConsoleImagePart`）→
`visibleBlocks()` 输出 `offsetRows`（= `top / 行高`）→ QML
`y = (row + offsetRows) * cellHeight`。

### 回归（都不需要跑 eraTW，毫秒级）

| 位置 | 断言 |
| --- | --- |
| `suite_console`「跨行图片：窗口裁剪 / ypos 图层叠加」 | `rows == 4` / `height == rows × 行高`；锚点行滚出窗口顶但仍有可见部分 → **必须产出区块**（`row == -1`）；整块在窗口外 → 不产出；`ypos=-800 → offsetRows == -8`；**框与立絵同一纵坐标**（叠加对齐） |
| `test_qml_console::test_imageBlockSpansRowsAndYpos` | QML 侧 `height == rows × cellHeight`（跨行）、`y == (row + offsetRows) × cellHeight` |

用 `:geometry` 复核（`dy` = `offsetRows`）：

```
[image] grid=(76,7) rel=(0,0) size=23x11 (px 184x176) dy=0    "立絵_裸_笑顔_1"
[image] grid=(76,8) rel=(0,0) size=23x11 (px 184x176) dy=-1   "フレーム_ターゲット_通常"
```

框锚点行 8 + dy(-1) = 7 = 立絵的 7 → 正好重合。`test_cli` 也补了
`:scroll <N>`（正 = 向上翻）用来复核历史视图的区块。

## CSV 精灵偏移与「尺寸头回退」（立绘合成 · 2026-10 修正）

eraTW 的立绘**不是一张图**：`ERB\リソース作成.ERB`（白蓮 55）与
`ERB\ステータス表示関連\モブ子表示.ERB`（路人）都是
「把 `/resources/` 图集里的部件叠进一张 G」再 `SPRITECREATE`：

```
CALL 画像合成(GID, "55_A1")   ->  GDRAWSPRITE GID, "55_A1", 0, 0, SPRITEWIDTH(...), SPRITEHEIGHT(...)
```

部件的落点全部来自 **CSV 第 7/8 列**（C# `AppContents.CreateFromCsv` 的
`tokens[6],tokens[7]` → `SpriteF.DestBasePosition`），例如
`差し替え画像/差し替え.csv` 的 `55_A1,55_別立ち.png,0,0,122,152,24,28`。

| 缺陷 | 现象 | 修正 |
| --- | --- | --- |
| 第 7/8 列被丢弃 | 所有部件都落在 (0,0)：**立绘不完整**、**差分图像盖不到该盖的地方** | 解析为 `Sprite.offsetX/Y` → `GraphicsStore::spriteBasePos` → `GDRAWSPRITE` 按 C# `ASpriteSingle.GraphicsDraw(g,destRect)` 缩放偏移（`+ off*目标尺寸/源尺寸`） |
| `ダミー.webp` 解不出来 | `resources/ダミー.webp` 是 34 字节、VP8L、180×180 的**全透明**图；Qt 的 webp 解码器读不了（C# 走 libwebp 直连能读）→ `SPRITEWIDTH("ダミー")=0` → 合成第一步 `GCREATE(GID,0,0)` 失败 → **整张立绘都建不出来** | `ResourceImageProvider::loadImageFile` 改为三级：Qt 解码 → **libwebp 直连**（对齐 C# `WebPWrapper`）→ 仍失败才按文件头（WebP VP8/VP8L/VP8X、PNG、JPEG、BMP、GIF）补齐尺寸、返回同尺寸全透明图兜底排版 |
| Qt 解不了但**有内容**的 webp 被静默替换成全透明 | 4×4 纯色等小图 Qt 读不了；若直接「按文件头回退全透明」，精灵图拼接就**缺块**，差分/特效画不出来（= 「图像覆盖」失败的根因） | 同上：先直连 libwebp 把真像素解出来，解不出才回退全透明 |
| `SPRITEPOSX/Y` 对静态资源返回 -1 | C# 返回 `DestBasePosition`（CSV 偏移），精灵不存在时返回 **0** | 同上；`SPRITEMOVE`/`SPRITESETPOS` 对静态资源也生效（C# 里静态精灵同样是可变对象） |

### CBG 家族（ClientBackground）对齐 C#

`Command.html`「图像处理相关」里的 `CBG*` 在 C# 侧是 `Creator.Method.cs` 的
`CBGSet*Method` / `CBGRemoveRangeMethod`（绘制在 `EmueraConsole.CBG_*`）。本轮把
返回值/条件对齐：

| 命令 | C# 语义（已对齐） |
| --- | --- |
| `CBGSETSPRITE` | 用 `AppContents.GetSprite`（**含 `resources/` CSV 静态资源**），不存在返回 0 |
| `CBGSETBUTTONSPRITE` | **只校验按钮值 `0..0xFFFFFF`**；精灵名允许空串/不存在（绘制时跳过空图）；第 7 参 tooltip 可省（`OmitStart=6`，6/7 参均可）—— 此前 C++ 表写成 7..7 参、且要求精灵已存在，均与 C# 不符 |
| `CBGSETG` / `CBGSETBMAPG` | G 未创建返回 0 |
| `CBGREMOVERANGE` / `CBGCLEAR` / `CBGCLEARBUTTON` / `CBGREMOVEBMAP` | **恒返回 1**（纯动作）；`CBGREMOVERANGE` 跳过 `zdepth==0` 的占位层 |

> 注意：CBG 的**渲染**（把层按 zdepth 与文字合并画在客户端区域）目前尚未被核心
> 渲染路径消费 —— `GraphicsStore::cbgLayers()` 只有数据层验证，QML 里还没有画它。

验证方式（**不跑 eraTW**，全部毫秒级）：

| 位置 | 断言 |
| --- | --- |
| `suite_console` §3/§4 | 第 7/8 列解析成 (3,2)／6 列旧写法 = (0,0)／非图集条目 = false；34 字节 webp `loadImageFile` 得 180×180 全透明、`intrinsicSize` 同值；**36 字节 4×4 纯品红 webp 解出真像素（= 图像内容没被回退丢掉）**；正常图不受影响 |
| `test/example/ERB/19_IMAGE.ERB`（场景19「通用图像处理」） | `SPRITEPOSX/Y` = CSV 列；`GDRAWSPRITE` 的落点 = 偏移（2 参与 6 参形态，放大时同比例）；**差分压在底图上的位置正确**；`SPRITEWIDTH("off_dummy")=180` 并能当合成画布；`SPRITESETPOS/SPRITEMOVE` 对静态资源生效；真实 webp（lossless 比色 / 有损只验尺寸）；颜色矩阵特效；`GDRAWG`/`GDRAWGWITHMASK`/`GSAVE`-`GLOAD`；精灵序列；`CBG*` 返回值 |
| 反证 | 关掉偏移应用 → 场景19 多条 FAIL（`偏移原点没有东西`、`差分没覆盖到的 (0,0) 仍是底图红` …）；关掉尺寸头回退 → `解码失败也得从文件头拿到宽 180` FAIL；关掉 libwebp 直连 → `纯色4x4 VP8L 真解码` FAIL |

## 音频播放（扩展能力 · 2026-10）

C# 原版没有音频；整块能力住在扩展（`GameProc/ee_extension.cpp`），经
`ExtensionRegistry` 登记，核心引擎不含任何音频后端。**语义以 EE 源码为准**
（`emuera.em` = 已克隆的 EmueraEE，`Runtime/Script/Statements/Instraction.Child.cs`）：

```csharp
public static Sound[] sound = new Sound[10];   // 10 条音效(SE)管线
public static Sound bgm = new();               // 1 条独立 BGM 管线
```

* **数量不硬编码**：`ExtensionContext::Audio::soundPipelines`（`quint32`）由扩展声明 **SE 管线数**
  （对齐 EE `Sound[10]` = 10，**4 字节无符号**；没有程序同时播 2^32-1 条 BGM）。
  核心只搬运这个 `quint32`，不含「10」这个常量。管线布局：**0 = BGM**，
  **1..N = SE**。
* **C++ 控制 + QML 维护播放**：`GameView/audio_pipeline_pool.*`（`AudioPipelinePool`，
  经 `EraEngine::audio` 暴露给 QML）只**决定**第几条管线播什么、音量、循环次数，
  并以信号广播；`src/qml/AudioPlayers.qml` 按 `audio.soundPipelines` 维护对应数量的
  SE 播放器（`SoundEffect`）+ 1 条 BGM 播放器（`MediaPlayer`），播完回调
  `reportFinished` 归还管线。
* 命令（对齐 EE）：`PLAYBGM`（`STR_EXPRESSION`，无限循环）/ `PLAYSOUND`
  （`SP_HTML_PRINT`：字符串式 + 可选重复次数）/ `STOPBGM` / `STOPSOUND` /
  `SETBGMVOLUME` / `SETSOUNDVOLUME`（`INT_EXPRESSION`）—— 语句；
  `EXISTSOUND`（`long(string)`）—— 式中函数。实参经新注入的
  `Services::evaluate`（解析表 `expressionAst` 带类型上下文）求值，
  文件按 EE `Program.SoundDir`（`<游戏目录>/sound/`）解析；音量 `Math.Clamp(0,100)`；
  `PLAYSOUND` 全忙时用 0 号（对齐 EE `if (i >= sound.Length) i = 0`）。

回归：`suite_audio`（原 `test_audio_pipeline`）（管线布局 / BGM 不重启 / SE 全忙用 0 号 / 重复次数 /
音量夹取 / 扩展登记数量与命令）。

## 底部「红绿灯」状态条（QML · 2026-10）

`src/qml/Main.qml` 的底部状态条改为**最小高度、悬浮在内容之上**的一排小圆点
（原 `footer: ToolBar` 占布局、挤压控制台）。每个灯一个含义，悬浮（Hover）弹出
ToolTip 说明：

| 灯 | 含义 | 亮起条件 |
|----|------|----------|
| 红 | 错误 | `eraEngine.hasError`（最近一次执行出错） |
| 黄 | 载入 | 脚本装载中 |
| 绿 | 等待输入 | `console.waitingInput` |
| 蓝 | 音频 | `audio.activeChannels > 0` |
| 橙 | 装载告警 | `parseWarnings()` 非空 |

## 音频·图片随机生成测试（场景19 · 2026-10）

`test/example/ERB/19_IMAGE.ERB`：**用命令随机生成素材**来测音频与图片。

* **图片**（`@TEST_IMAGE_GEN`）：循环 8 次，每次随机尺寸（宽 12..71 / 高 8..47）、
  随机不透明色、随机像素点；依次跑
  `GCREATE → GCLEAR → GGETCOLOR → GSETCOLOR → GGETCOLOR → GSETBRUSH →
  GFILLRECTANGLE → GGETCOLOR → SPRITECREATE → SPRITECREATED →
  SPRITEWIDTH/HEIGHT → SPRITEGETCOLOR → HTML_PRINT <img> → GDISPOSE`。
  期望值就用同一批随机变量，所以**任何随机结果下断言都必须成立**
  （不依赖固定种子）。
* **音频**（`@TEST_AUDIO_GEN`）：随机名字/音量/重复次数驱动 EE 命令
  `PLAYBGM / PLAYSOUND "se", N / SETBGMVOLUME / SETSOUNDVOLUME / STOPBGM /
  STOPSOUND`，并用 `EXISTSOUND` 校验资源解析（存在 1 / 不存在 0）。
  素材 `test/example/sound/*.wav` 由脚本随机合成（8kHz 单声道 8bit，
  几百字节的极小文件）。

写这个测试时对照 EE（`emuera.em`）发现并修好了 3 个图片命令缺陷
（eraTW 未用到，但语义确为错）：

| 命令 | 原实现 | 修正（对齐 C#） |
| --- | --- | --- |
| `GGETCOLOR` | `(c<<24)\|r<<16\|g<<8\|b`（高位重复左移 → 垃圾值） | `c.ToArgb() & 0xFFFFFFFF`（ARGB 无符号 32 位） |
| `GSETBRUSH` | `QColor(int)`（当 RGB，丢 alpha） | ARGB（`Color.FromArgb` 同义） |
| `GFILLRECTANGLE` | 把第 2 实参当颜色、矩形整体后移一位 | `GFILLRECTANGLE id, x, y, w, h`（**无颜色实参**），用 `GSETBRUSH` 的画刷填充 |

运行：`./build/src/eraengine/test_unified --scene 19`；默认完整运行也包含它。

## 字符串 `=` 赋值的「带引号字面量」（2026-10 修正）

写场景19 时踩到一个坑：`NAME = @"rand_sprite_%I%"` 得到的是 **`@"rand_sprite_0"`**
（`@"` 与引号都留在了值里），于是精灵名/图片 `src` 都带引号。

**语义**（对齐 eraTW / eraMegaten 的实际写法 + 文档）：

| 写法 | 结果 | 说明 |
| --- | --- | --- |
| `X = abc` | `abc` | 裸文本（格式串字面量） |
| `X = %V%` | V 的值 | 格式串展开 |
| `X = "abc"` | `abc` | **`"…"` 是字符串字面量，引号是定界符** |
| `X = @"abc%V%"` | `abc<V>` | **`@"…"` 是格式化字符串字面量：剥定界符 + 展开** |
| `X = "a" + TOSTR(N)` | 拼接结果 | 字符串表达式 |

即：**右值是带引号的字面量（`"…"` / `@"…"`）时，引号必须剥掉** —— 这一点上
`"…"` 与 `@"…"` 必须一致（否则同一变量用两种写法会得到不同结果）。
eraTW 同一个 `SELECTCASE` 里 `LOCALS = 倒錯的`（裸）、`LOCALS = "Ｃ感度"`（引号）、
`LOCALS = @"[目瞳:…]"`（`@"`）三种写法混用，同走一条显示路径；
eraMegaten 的 `BTL_KOJO_RESULTS:0` 同样混用 —— 只有都剥引号才自洽。

原实现只认 `"` 开头，`= @"…"` 落到**格式化串**路径 → `@"` + 引号原样落进变量
（eraTW `LOCALS = @"[目瞳:…]"` 的精灵名会带 `@"`）。

修复：`execution_engine.cpp::handleStringAssignment` 与
`era_parse_table.cpp::applyStringAssignments` 把 `@"` 开头与 `"` 开头同等对待
（都按**表达式**建节点，`@"…"` 由表达式词法解析成格式化字符串字面量）。

回归：`suite_language`（§10 `"…"` / `@"…"` / 裸格式串三者）、场景19（精灵名改用
`NAME = @"rand_sprite_%I%"`，图片 `src` 现在无引号）。

## GCLEAR 6 参（EM 私家版拡張 · 2026-10）

对齐 EE（`emuera.em` `Creator.Method.cs`）`GraphicsClearMethod` 的
`argumentTypeArrayEx` 2/6 参：GCLEAR 有两个形态（**同一个方法**）。

```erb
GCLEAR id, cARGB                 ; 全图清除（核心 2 参形态，行为不变）
GCLEAR id, cARGB, x, y, w, h     ; 只清除该矩形（SetClip + Clear + ResetClip）
```

实现：`ExtensionAstAdapter::widenCoreArgs(name, min, max)` 只**放宽核心命令的
实参个数区间**（核心命令不能被扩展覆盖 —— 注册类 fail-fast 拒绝；first-wins 同名
拒绝），对齐 C# 给同一个方法补第二个实参形态；校验在
`validateBuiltinCall` / `builtinFunctionArgRange` 与原生声明合并（只放大不缩小）；
6 参求值在核心 `BuiltinOp::GClear` 分派处（`GraphicsStore::gFillRectangle` 的
`QPainter::fillRect` 自带裁剪，等价 SetClip+Clear+ResetClip）。
登记住 `ee_extension.cpp`（`registerEeGraphics`）。

回归：`suite_extension`（原 `test_extension_registry`）（§9 2..6 参 / 2 参不变 / 7 参报错 /
非核心拒绝 / first-wins）、场景19（GCLEAR 6 参矩形还原底色、矩形外不变）。

## eraTW「角色移動処理」无法退出：`END` 被当成指令（2026-10 修正）

现象（eraTW 运行日志）：

```
[未完成] 指令 "END" 在运行期被忽略。行: "…/MOVEMENT_キャラ移動処理.ERB:25:1" 原文: "END = 0"
[exec] 循环迭代异常偏多: "MOVEMENT_キャラ移動処理" 行 113 种类 2 … 已迭代 100000
```

根因：`ast_builder.cpp` 的「已知指令名」清单里列了 `"END"`，而**C# Emuera 的函数表
里没有名为 END 的指令**（`BuiltInFunctionCode.cs` 只有 `ENDIF/ENDSELECT/ENDDATA/
ENDLIST/ENDCATCH/ENDFUNC/ENDNOSKIP`）。eraTW 在 `@角色移動処理` 里用

```erb
#DIM END            ; ← 私有变量
VARSET LOCAL
END = 0             ; ← 被当指令吞掉（"= 0" 丢弃）
SIF !AT_HOME(ARG) / 行動不能 / 仕事中 …
	END = 1
IF END … RETURN     ; ← 恒假 → 早退失效
```

于是本该跳过的角色也进入移动逻辑，`WHILE` 里 `G_POINT`/引力点 的路由找不到出口
→ 单循环跑到十万次。

修复：从清单里删掉 `"END"`（保留 `QUIT` 等真指令）。`END = 0` 恢复为**赋值**；
`ENDIF/ENDSELECT/…` 不受影响（另有断言）。

回归：`suite_language`（原 `test_argument_types`）（`static_assert(findInstructionSpec("END") == nullptr)`
+ `END = 0` 解析为 `=`）、场景4（`END` 作早退标志 / 循环退出标志 / WHILE 计数器；
反证：把 `"END"` 加回清单，场景4 立刻 4 条 FAIL，含
「`END` 作为循环退出标志（赋值被吞则跑满 1000 次）: got=1000 want=3」）。

## `<img>` 只给 height 的尺寸（对齐 C# ConsoleImagePart · 2026-10 修正）

C# `GameView/ConsoleImagePart.cs` 的度量：

```
height = raw_height==0 ? FontSize : FontSize*raw_height/100
Width  = raw_width==0  ? DestBaseSize.Width*height/DestBaseSize.Height
                       : FontSize*raw_width/100
top    = raw_ypos * FontSize / 100
```

引擎此前把「width<=0 **或** height<=0」都当成「按资源固有像素排版」，于是 eraTW
主立絵那条只给 height 的写法

```erb
HTML_PRINT @"<nobr><img src='%sRes_Name%' height='{iFont_Hei_mag}'>"   ; IMAGE.ERB:311
```

的 `height` 被整体丢弃 → 立絵永远画成资源原始像素，
`GETCONFIG` 里的「画像サイズ 拡大/縮小」（`iSize`）**完全不起作用**；
立絵高度也不再跨 10 行（`iSize=1000` → 200px），后续 `画像枠`/`時間停止`
的负 `ypos` 叠层与 `<br>` 行数全部错位。

修复：
* `console_backend.cpp`：只有 **两个宽高都没写** 时才按固有像素排版（eraTW 标题
  = 35 张 1041×16 的条图，保持原行为）；只写 height 的一律保留。
* `console_types.h`：`ConsoleSpan` 新增 `imageIntrinsic`（生成 span 时查一次固有
  尺寸，避免排版期反复解码）。
* `console_layout.cpp::measurePart`：`raw_width==0` 且给了 height 时，宽度按
  `固有宽*heightPx/固有高` 补（纵横比），与 C# 完全一致。
* `resource_image_provider.cpp`：`loadResourceImage` 的直接文件分支改走
  `loadImageFile`（与图集分支一致），Qt 解不了的 ダミー.webp 也按文件头回退。

```erb
<img src='wide' height='1000'><br>    ; 60×20 的资源，FontSize=16 / 行高 20
;   height = 16*1000/100 = 160px（8 行）
;   width  = 60*160/20 = 480px（60 列）  ← 旧实现得到 60×20（固有像素）
```

回归：`suite_console`（新，6 组断言：都不写 / 只 height / 只 width / 都写 /
ypos）、`suite_language`（`<img width='200'>` 不变）、QML 侧
`tst_console.qml::test_imageLayer`（`source == image://emuera/<名>`、
`fillMode`、非 ASCII 名 `encodeURIComponent`）。

QML/C++ 图像绘制对照 Qt 文档（6.12）复查结果：
* `requestImage` 的 `size` 必须回**原图**尺寸 —— 引擎已在缩放**之前**写 `*size`（✔）。
* provider 名的 `image:` URL 大小写：provider 标识不敏感、id 其余保留 —— 引擎用
  `encodeURIComponent` + `normalizeId`（`QUrl::fromPercentEncoding`）双向对齐（✔）。
* provider 返回的图**自动进 QML 图缓存**；eraTW 的精灵名是「内容寻址」
  （服装/表情/差分都在名字里，`@リソース登録` 同名拒绝重建），所以不需要
  `cache:false`/nonce（已核查）。
* `fillMode` 用 `PreserveAspectFit`（非 QML 默认 `Stretch`）：区块尺寸是网格量化
  值，与 C# 的像素精确 destRect 有半格误差，`Stretch` 会把它放大成拉伸
  （eraTW 标题条图会从 16px 被拉到行高）；`PreserveAspectFit` 视觉等价。
* 加 `retainWhileLoading: true`：`asynchronous` 下 source 变化默认先清空旧图，
  立絵/表情切换会闪。

## GUI 端到端 + Qt 日志体检（D-Bus 驱动 · 2026-10）

GUI（`appemuera`）现在可以完全用 D-Bus 控制跑同一套测试组，不用手点。
运行期表达式、函数、单行命令与 CSV 的十个 JSON 检查接口，见
[调试与错误 · D-Bus 运行期语义检查](change/language/调试与错误.md#d-bus-运行期语义检查2026-11-17)，
包含输入签名、响应合同、副作用和 `busctl` 示例。

基础控制示例：

```bash
qdbus6 io.yigekuyou.emuera /debug io.yigekuyou.emuera.Debug.ping
qdbus6 io.yigekuyou.emuera /debug io.yigekuyou.emuera.Debug.openDirectory $PWD/test/example
qdbus6 io.yigekuyou.emuera /debug io.yigekuyou.emuera.Debug.resetPerf
qdbus6 io.yigekuyou.emuera /debug io.yigekuyou.emuera.Debug.sendInput 0
qdbus6 io.yigekuyou.emuera /debug io.yigekuyou.emuera.Debug.perf          # 区块构建计数/耗时
qdbus6 io.yigekuyou.emuera /debug io.yigekuyou.emuera.Debug.dumpScreen 20 # 屏幕尾部
```

`openDirectory` 是本次新增（对齐「文件 > 打开目录…」）：无参启动的 GUI 也能被
指到任意游戏目录；**同一个目录会 `reload()`**（脚本跑完 `QUIT` 后重跑）。
配合 `state`（`waitingInput/inputKind`）能在等待输入时自动喂 `sendInput 0` /
`sendAnyKey`，一次全组跑完 ≈ **0.4 s**（Debug 构建，`blockBuildMs` 合计 0）。

Qt 日志体检（`qt-creator` 的 Application Output）修了两处：

| 现象 | 根因 | 处理 |
| --- | --- | --- |
| `QML QQuickImage: Failed to get image from provider: image://emuera/0` ×51 | `PRINT_IMG` 一律走**整数上下文** `evaluate()`：字符串变量/裸名 → `0`。C# 的 PRINT_IMG 是 `FunctionArgType.STR_EXPRESSION`，取值 `func.Argument.IsConst ? ConstStr : Term.GetStrValue(exm)` | `execution_engine.cpp` 改走 `evaluateStr()`（字符串求值）；回归 `suite_language`「PRINT_IMG \<字符串变量\> 取变量内容」。测试夹具 `18_ENVIRONMENT.ERB` 的资源名加引号 |
| `[exec] CALL …` 占日志 **70%**（718/1030 行） | `script_runner.cpp` / `system_state_machine.cpp` 用**无条件** `qDebug()`；每 CALL 一次，Debug 下还要经 Qt Creator 调试连接 | 改 `qCDebug(eraTrace)`（默认关，`QT_LOGGING_RULES="era.trace.debug=true"` 或 D-Bus `setLoggingRules` 打开）。全组日志 1030 → **454** 行 |

日志里仍有（已知、非缺陷）：

* `[未完成] "指令" … 在运行期被忽略` ×21 —— 解析得到、运行期未实现：
  `ASSERT BAR BARL CALLEVENT CLEARTEXTBOX DATA ENDDATA HTML_TAGSPLIT LOADVAR
   PRINT_ABL/EXP/ITEM/MARK/PALAM/SHOPITEM/TALENT SAVEVAR SETCOLORBYNAME
   SORTCHARA STRDATA UPCHECK`（`PRINTDATA/STRDATA` 族只有 `printDataFormLine`
   helper，没有接进语句分派 —— eraTW `TW_TIPS` 会显示空）。
* `image://emuera/no_such_image_resource` —— 场景18的 `18_ENVIRONMENT.ERB` **故意**用一个不存在的
  资源验证 AltText 回退，属预期噪声。
* `qt.multimedia.ffmpeg … nonfree/unredistributable`、`Could not open media`、
  `QSoundEffect: Error decoding source file://0` —— 场景19 故意播不存在的音频。
* `kf.iconthemes: Icon theme "…" not found` —— KDE 主题缺失，无害。

## QUIT 后最后一屏的 `<img>`：区块取图钉住（对齐 C# ConsoleImagePart · 2026-10 修正）

```bash
# 复现（D-Bus 驱动 GUI，offscreen）：
#   openDirectory test/example → sendInput 19（场景19 的 HTML_PRINT <img> 展示）→ QUIT
# 修正前 5 条：qrc:/…/ConsoleBlock.qml:235 QML Image: Failed to get image from provider:
#   webp_stack2 / webp_atlas.webp / webp_atlas / anim_alpha_animated_lossy.webp / webp_base
```

**根因**：`QUIT` → `EraEngine::closeGame()` 会 `ResourceImageProvider::setRoot("")`
（清图集、解码/裁切缓存）+ `GraphicsStore::clearAll()`（清运行期精灵），而
「控制台不清屏」策略要求最后一屏**留在窗口上**。QML 的 `<img>` 是
`Image { source: "image://emuera/<名>"; asynchronous: true }` —— **异步按名取图**，
于是 QUIT 之后才被请求的那一屏图片全部落空。`RESETDATA`（本移植会
`GraphicsStore::clearAll()`）同样会打掉屏上已有的运行期精灵。

C# 不是这样：`ConsoleImagePart` 的构造里就 `cImage = AppContents.GetSprite(ResourceName)`，
**解析期**把图像拿到手，`Console.Quit()` 只是 `state = ConsoleState.Quit`（什么都不销毁），
已显示的区块因而永远画得出来。

**修正**：区块生成时先把像素钉住，`requestImage` 优先取钉住的副本。

| 位置 | 改动 |
| --- | --- |
| `resource_image_provider.{h,cpp}` | `pinImage()`（`GraphicsStore::spriteImage` → 图集/文件，取到即存入有界 `QCache`；`cacheKey` 相同不重复搬运）/ `clearPinnedImages()`；`requestImage` 先查钉住的副本。pin/clear 在游戏线程、request 在图像加载线程 → `QMutex` 保护 |
| `console_backend.cpp` | `<img>`（含 `srcb`）与 `PRINT_IMG` 两条区块生成路径各调一次 `pinImage`；`clearAll()`（清屏/CLEAR/下一次装载）释放钉住的副本 |

**回归**：`suite_console` 第 7 组（钉住 → `setRoot("")` → 仍取到原像素；
运行期精灵 → `GraphicsStore::clearAll()` → 仍取到；清屏后释放）、
`tst_console.qml::test_imageSurvivesResourceTeardown`（QML 层：卸载资源根后
`blockImage.status == Image.Ready` 且 `paintedWidth > 0`）。
端到端：app + `test/example` 场景19「Failed to get image」5 → **0**；
eraTW 标题画面（立絵合成 + `<img>`）0 未命中、0 失败。

## 滚动性能与「[未完成] 指令」（2026-10 · 第二批）

### 滚动卡顿：C++ 重排 → QML 整屏重建

`Console.qml` 的三个 `Instantiator` 以 `backend.textBlocks / imageBlocks / shapeBlocks`
（`NOTIFY windowChanged`）为模型。**任何一次滚动**都会让 C++ 重算窗口并重发这三个
列表，于是整屏区块对象被销毁重建；每个文本区块内部还按**字符**建 `Repeater`
（一屏 80×38 ≈ 数千个 `QQuickText`）。触摸板一秒上百个 wheel 事件 = 每秒上百次
全屏重建 —— 这就是「滑动很卡」。（`perf` 显示 C++ 侧 `blockBuildMs` 恒为 0：
慢的完全不是布局计算，而是 QML 对象创建。）

两处修正（都不改视觉语义）：

| 改动 | 效果 |
| --- | --- |
| `ConsoleBlock.qml`：文本按**等宽段**渲染（`glyphRuns`：相邻同格宽的字符合成一个 `Text`） | 半角行 1 个 Text、全角行 1 个 Text、混排 1~3 个；对象数降 1~2 个数量级。缩放仍按「段宽 = 字数 × 格宽」，等价于逐字缩放且不会字间漂移 |
| `Console.qml`：`scrollByLines()` + `Timer` 合并滚动 | 一个渲染帧最多提交一次（Qt 文档的「合并更新到渲染帧」）；此前每事件一次全量重排 |

回归：`tst_console.qml` 新增 `test_glyphRunsAreBatched`（10 半角 = 1 段 / 5 全角 = 1 段 /
`AあB` = 3 段，且段宽之和 == 区块宽）；`test_gridGlyphBounds` / `test_buttonSpanIsGridText`
的不变式从「每字一个对象」改为「每字占一格、总宽 == 区块宽」（锁布局而非实现）。

### `[未完成] … 在运行期被忽略`：21 → 14

解析得到、运行期没有分支的指令会在第一次执行时留痕（`reportUnfinished`）。本批补齐 7 个：

| 指令 | 语义（对齐 C#） | 验证 |
| --- | --- | --- |
| `SETCOLORBYNAME <色名>` | `Color.FromName`；无效/透明 -> 报错（不静默） | `suite_language`（`consoleColor` 收到 "RED"） |
| `BAR` / `BARL <值>,<最大>,<长度>` | `ExpressionMediator.CreateBar`：`[` + 实心×n + 空心×(len-n) + `]`，`BARL` 再换行；与 `BARSTR()` 共用 `ExpressionEvaluator::createBar()` | `suite_language`（`[*****.....]`、换行标志、max=0 空串） |
| `STRDATA <字符串变量>` | PRINTDATA 的**不显示**版：随机选段后把文本写进变量 | `12_PRINT.ERB`（`S == 随机串1/2`） |
| `DATA` / `ENDDATA` / `DATALIST` / `ENDLIST` / `DATAFORM` | 段的成员行，宿主已整段跳过；单独落到分发时**静默忽略**（此前误报 [未完成]） | 日志（`02_PRINT` 不再报 DATA/ENDDATA） |
| `CLEARTEXTBOX` | 清空输入栏：`ExecutionEngine::clearTextBox` → `ConsoleBackend::clearTextBoxRequested` → QML 清 `inputField` | `suite_language`（信号计数） |

剩余 14 个（eraTW 只用到其中 2 个，见下）：`ASSERT CALLEVENT HTML_TAGSPLIT LOADVAR SAVEVAR
SORTCHARA UPCHECK PRINT_ABL PRINT_EXP PRINT_ITEM PRINT_MARK PRINT_PALAM PRINT_SHOPITEM
PRINT_TALENT`。
`grep` 统计 eraTW 的使用：**`HTML_TAGSPLIT`（2 文件）、`PRINT_MARK`（1 文件）**，
其余只出现在本仓库测试夹具里 —— 按「eraTW 真的会跑」排序，这两个优先。

## 渲染回归修复（f64a919「修复渲染过慢」）与每帧抓取

`f64a919` 把三个 `textBlocks/imageBlocks/shapeBlocks` 列表改成一个增量
`ConsoleBlockModel`（`QAbstractListModel` + 按行区块缓存）。它引入两处回归：

| 回归 | 根因 | 修复 | 回归测试 |
| --- | --- | --- | --- |
| eraTW `CLEARLINE→重打印` 复用同一批**绝对行号**（如 `OPTION.ERB` 的 `CLEARLINE 10+LOCAL:1` 后 `RESTART`），点按钮后画面不刷新、按钮世代过期失效 | 模型只按「行号是否还在窗口里」判断复用，行号复用时不发任何信号 | 按**行内容版本**判定：`ConsoleBackend::lineBlocks(abs,&ver)` 回填版本；版本变了 → **行程不变则原地改写 + 一条有界 `dataChanged(起始行, 终止行)`**（Qt 文档：现有条目数据变化用 dataChanged，视图只重绑区间内委托，**不销毁/重建、行数不变、滚动不受扰动**——绝不用 remove+insert 表达内容变化，否则历史委托被拆）；行程变了才摘除重插。`clearLines`/容量裁剪/字号行高变化都会使版本失效 | `suite_console`「CLEARLINE 重印复用行号 / 容量裁剪 / 未提交行 / 整表重摊平也不拆历史（纯 dataChanged）」 |
| `RESETDATA` 后 `ADDCHARA`/`LOADCHARA` 的角色 NAME/ABL 全空（场景11 `LOADCHARA 后 NAME`、场景5 `ABL:技巧`） | `resetForNewGame()` 把存放 CSV 模板默认值的角色容器 `clear()` 了 | 改为从 CSV 模板快照恢复（`m_charaIntVars = m_csvIntVars` …） | 场景10（`10_CSV_CHARACTER.ERB`）、11（`11_SAVE_LOAD.ERB`）、5（`05_CONTROL.ERB`）回归 |

实测（eraTW `1,0,400` 后点 [19]）：`modelSyncs=1 modelUpdates=42 modelInserts=3
modelRemoves=1 modelResets=0` —— 42 行选项全部原地 `dataChanged` 刷新，历史行零拆除；
像素级 diff 确认 [19] 行（是→否）与世代切换的按钮带重绘。

### 每帧抓取渲染（GUI）

桌面截屏抓不到 QML 合成内容；渲染自检必须走 `Item.grabToImage`（Qt 文档：
异步把 Item 子树渲染进离屏，回调里 `ItemGrabResult.saveToFile` 落盘）。
D-Bus 提供：

```bash
# 引擎每产生一次新画面（ConsoleBackend::windowChanged）抓一张 PNG
qdbus6 io.yigekuyou.emuera /debug io.yigekuyou.emuera.Debug.startFrameCapture /tmp/f_ 0
qdbus6 io.yigekuyou.emuera /debug io.yigekuyou.emuera.Debug.stopFrameCapture
```

`startFrameCapture(prefix, limit)`：`limit<=0` 不限（靠 stop 停），存成
`<prefix>00000.png …`。一键脚本（打开目录 + 自动喂输入 + 逐帧落盘）：

```bash
./test/run_gui_frames.sh test/example /tmp/frames "0,x,x"
```

「点按钮后画面是否刷新」用帧序列直接对比：点击前后各一帧，按钮所在行像素应变化。

## ITEMPRICE 回归：常量数组必须走系统变量通道（9388aec · 2026-10 修正）

`9388aec`（「ITEMPRICE 未装载导致商店价格全为 $0」）把 Item.csv 第 3 列写进了
**`m_globalInt1D`**，而 ERB 的 `ITEMPRICE:i` 读取路径是
`VariableStorage::hasSystemVariable()` → `getSystemVariable()`；后来
`getSystemVariable` 加了「有存储通道的系统变量」分发，ITEMPRICE 不在名单里，
于是又退回用户全局槽读取 —— **写与读落在两个容器上，价格重新变成 $0**
（eraTW 隙間商店回归）。

C# 语义（`ConstantData.cs:597-604`、`VariableData.cs:252`、`VariableCode.cs:96`）：

* `ITEMPRICE` 是常量 1D（`__UNCHANGEABLE__`），`Int1DConstantToken(constant.ItemPrice)`；
* `LoadData` 先 `loadVariableSizeData`，**再** `loadDataTo("ITEM.CSV", itemIndex, ItemPrice)`：
  第 1 列下标、第 2 列名字、**第 3 列价格**（不可解析/缺列 -> 该下标保持 0）。

修正：

| 位置 | 改动 |
| --- | --- |
| `variable_storage.{h,cpp}` | 新增常量容器 `m_itemprice`（`get/setItemprice`、`resetItemprice`）；`get/setSystemVariable` 增加 `ITEMPRICE` 分支；`hasSystemVariable` 名单补 `ITEMPRICE`（**新增系统变量必须两处同步**，否则运行期当作用户全局）；`loadVariableSizes` 按 VariableSize.csv 定长；`arraySize` 报该容器长度（VARSIZE/FINDELEMENT） |
| `eraengine.cpp` | Item.csv 填充块移到 VariableSize.csv **之后**（对齐 C# 顺序：尺寸先定），`resetItemprice()` 重建清零后按行写 `setSystemVariable("ITEMPRICE", …)` |
| `execution_engine.cpp` | `PRINT_SHOPITEM` 的价格改读 `getSystemVariable("ITEMPRICE", i)` |

**回归**：`example/CSV/Item.csv`（新增夹具：有价格/缺价格列/跳号行）+ 场景10 断言
`ITEMPRICE:0=100 / :1=250 / :2=0 / :4=999 / :3=0 / VARSIZE=1000`；eraTW 装载
`ITEMPRICE 填充: 221 项` 且读路径不再是用户全局槽。

## 关于「自动输入」

`INPUT` / `INPUTS` / `ONEINPUT` / `TINPUT` / `WAITANYKEY` / `AWAIT` 在 GUI 下会
挂起等玩家点击，**只有 `test_cli` 能用 `--script` 序列自动喂入**。这正是
`test_unified` 只能配 `test_cli` 跑完整流程的原因：

```bash
./build/src/eraengine/test_unified --scene 13  # runner 在临时游戏副本中按等待顺序注入全部输入
```

`--script` 的每条命令（逗号分隔，按等待顺序消费）：

| 命令 | 语义 |
| --- | --- |
| `<数字>` | 当作整数输入提交（`INPUT`/`ONEINPUT`…） |
| `s <文本>` | 当作字符串输入提交（`INPUTS`/`TINPUTS`…） |
| `b [按键] [shift\|ctrl\|alt…]` | 点**最后一个**按钮；按键用脚本编号 1=左 2=右 3=中（也接受 Qt 的中键 4） |
| `c [按键] [shift\|ctrl\|alt…]` | 点**空白处**（`segmentIndex = -1`）；只对「开了鼠标输入」的等待有意义，见 C# `MainWindow.cs:666-693` 分支 |
| `k <type> <r1> <r2> <r3> <r4>` | `INPUTMOUSEKEY` / 原始键码通路 |
| `x` | 提交一次原始鼠标键（`type=1`） |
| `:名称` | 读一个变量（调试用） |
| `q` | 结束脚本 |

场景14 的「无修饰键点击不写 `RESULT:2`」只能用 `b`/`c` 造出来，所以这两条命令
是那组断言的前提，别为了「简化」把它们合并。

## 覆盖率（依据 C# 表）

```bash
python3 test/export_command_tables.py   # C# 源码 -> data/*.txt
python3 test/gen_coverage.py            # 只出覆盖率报告（不写 ERB）
python3 test/gen_coverage.py --check    # 同 --check：只打印，不写文件
```

文档冒烟由 `gen_doc_smoke.py` 生成（场景21），其余场景与 helpers 按语义手写；
覆盖率报告只**测量**：某名字是否
出现在 `example/ERB/*.ERB` 的代码行里。

## 文档语义冒烟（场景21，依据 `data/` 的 md）

```bash
python3 test/gen_doc_smoke.py       # 合成草稿 + 渲染 example/ERB/21_DOC_SMOKE.ERB
python3 test/merge_doc_smoke.py     # 合并复核结果回 data/doc_smoke.tsv（--write 生效）
python3 test/check_doc_smoke.py     # 静态校验（不执行）
./build/src/eraengine/test_unified --scene 21   # 单跑，所需输入由 runner 注入
```

* 语义来源是 `data/commands/*.md` 与 `data/functions/*.md`（每条命令/函数的签名、用法示例、
  副作用与实现现状），**不需要读 C# 源码**；
* `data/doc_smoke.tsv` 是唯一事实来源，第 6 列写明该条需要 runner 注入的输入；
* `mode=skip` 的条目在 ERB 里留成 `; SKIP <名字> —— <原因>`，覆盖率仍可见。

命令清单来自：

* **Emuera 原版**：`Emuera/GameProc/Function/BuiltInFunctionCode.cs`（`enum FunctionCode`）
  与 `Emuera/GameData/Function/Creator.cs`（`methodList`）；
* **EmueraEE 扩展**：EE 发行版自带文档（`eraTW/README集/EmueraEE Readme/`）里的
  新增命令（EE 未附带 C# 源码，清单见 `export_command_tables.py` 的 `EE_EXTENSIONS`）。

历史覆盖快照（详见 `data/coverage_report.txt`，不是本次执行结果）：原版命令 263 条、式中函数 269 条、
EE 扩展 59 条，**全部 0 未覆盖**；仅 `SAVEGAME` / `LOADGAME` 两条跳过——它们会
呼出存/读档界面并**切换系统状态机**（`SaveGame_*` 流程）且需 GUI 交互，属「破坏流程」
不能与其它用例同组跑。用例只有一处来源：`example/ERB/*.ERB`（30个编号场景及其具名 helpers）；
覆盖判定只看**代码行**（`; SKIP …` 注释行不算；断言文案里的字符串字面量也不算——
在 `@"…SAVEGAME…"` 里提到某命令名 ≠ 调用过它）。

原则：**实现形式（原生 / ERB 库 / DLL 插件 / Emuera.NET）不决定能否测试**——清单里
每个条目都进测试。引擎尚未实现的，先以 `call` 占位（`data/doc_smoke.tsv` 里给可执行
snippet），能解析就跑解析路径，补全实现后即自动成为真测试；运行期对「已识别但未实现」
的条目会打 `[未完成] "指令" "NAME" 在运行期被忽略`，这就是**完成度**的权威信号
（历史文档冒烟曾记录15条此类痕迹，当前数量以实际执行为准）。报告里的「引擎桩」计数（`ee_extension.cpp` 的
`kEeCommands`）是另一个完成度刻度。

可能破坏按钮世代、显示缓冲、角色列表、全局变量、存档或流程的契约，
须在所属场景恢复状态，或由 runner 创建独立临时夹具执行。会终止、报错或重启的
具名函数另进程检查，存读档流程通过加载钩子继续累计失败；隔离不是省略测试的理由。
除破坏性外的任何情形（需要 GUI / 音频 / 网络 / 桩未实现 /
只有 ERB 库或 DLL 形态）都照常进测试。

**存档类**尤其如此：只要**槽位/文件名不与别的组重名**，就照常 `call`，用
**生成 → 检查 → 销毁**的写法自我清理，例如场景21 用槽位 41：

```erb
SAVEDATA 41, "smoke"
CVTMP = CHKDATA(41)
DELDATA 41
```

（存档场景11用槽位5，声明示例场景4用槽位40，文档冒烟场景21用41；临时副本还提供场景间隔离。）要改某条的状态，就改复核
清单（`data/doc_smoke.tsv` 及其 `_smoke_fix/` 批处理源）后
`merge_doc_smoke.py --write`。

## 相关

* 编译器/引擎回归：`ctest --test-dir build --output-on-failure`；历史通过数不代表当前注册总数。
* 本目录的改动同时记录了若干引擎修复：`CHKDATA` 返回值（EraDataState）、
  `RESETDATA` 清空角色、`RESETGLOBAL` 保留函数私有变量、`QUIT` 结束程序、
  `SAVETEXT/LOADTEXT` 的 `txt{nn}.txt` 语义、`CHKFONT` 无 GUI 时的崩溃等。

场景23 `23_CHARACTER.ERB` 是角色确认菜单的原创缩微回归：
`BK72_CEVENT → ADDCOPYCHARA MASTER → BK72_SET_CEVENT → 改名子程序 → RESTART`。
事件标记使用现有 `CSTR:角色:0`，通过 `STRCOUNT` 查找带分隔符的完整事件名。
初次进入加40次真实 `RESTART` 均检查只有一个备份、标记只出现一次、备份保留原名；
删除备份后重新复制并追加模板1，确认同伴位于下标2。
`BK72_PORTRAIT_BATCH` 复现游戏 `FUNCTION_MAIDFACE:984`：先清空角色，
两次 `ADDCHARA 0`，设置 `MASTER=1` 并分别赋予假角色和主人公名字、`CSTR:0`；
两轮各执行24次 `ADDCOPYCHARA MASTER`，每六次按原样执行
`DELCHARA CHARANUM-6,CHARANUM-5,CHARANUM-4,CHARANUM-3,CHARANUM-2,CHARANUM-1`。
每批检查角色数回到2，两个保留角色的名字和字符串字段不变；最后追加模板1，
检查角色数为3且模板1位于下标2。随后批量用例检查
`ADDCHARA 0,1,0,1,0` 的顺序、`DELCHARA 1,3` 和 `3,1` 的原始下标语义，
以及 `DELCHARA 0,CHARANUM-1` 的参数在删除前求值。名字直接赋值，
不依赖外部游戏 CSV。组末清空角色并恢复模板0/1/2和 MASTER=TARGET=0、ASSI=-1。
运行 `./build/src/eraengine/test_unified --scene 23`，也纳入默认完整32场景；无需游戏程序或DBus。
