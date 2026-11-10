# 组35 负向用例暴露的引擎缺陷清单

来源：`test/example/ERB/35_DOC_SMOKE.ERB` 的 14 条 `ISOLATED_FIXTURE` 负向用例
（`kind=error`，期望「必然报错 + 消息要点」），逐条用 `test_cli` 在独立目录复跑取证。
判定基准是 **C# 参考实现**（`emuera.em/Emuera/**`），不是当前 C++ 行为。

复跑方式（一条用例）：

```bash
d=/tmp/neg/<用例名>            # ERB/G.ERH = 35_DOC_SMOKE.ERH，ERB/T.ERB = @SYSTEM_TITLE + 用例语句
QT_QPA_PLATFORM=offscreen ./build-debug/src/eraengine/test_cli "$d" --script "" --frames 1
```

## 一、引擎缺陷（确认：行为或语义与 C# 不同）

| # | 用例 | 引擎实际 | C# 期望 | 性质 | 严重度 |
|---|---|---|---|---|---|
| E1 | `REFBYNAME_XFAIL` | `REF 参数过多（最多 1 个，实得 2）`，REFBYNAME 形态无法表达 | `#DIM REFBYNAME` 按名字绑定实参（`ArgumentBuilder.cs` REFBYNAME 分支） | 功能缺失 | 高 |
| E2 | `ARRAYCOPY_TYPE_X` | `ARRAYCOPY: 源和目标的类型或维数不同` | 类型不一致与维数不一致**分开**报（`ArgumentBuilder.cs:2355` `SP_COPY_ARRAY_Arguments`） | 诊断合并，丢失定位信息 | 中 |
| E3 | `ARRAYCOPY_DIM_X` | 同上，与类型错共用一句话 | 维数不一致单独报 | 同上 | 中 |
| E4 | `CONST_ASSIGN_X` | 同一行给**两条互相矛盾**的诊断：`[parse warn] 不能赋值const变量` + `[parse error] 赋值左值必须为有效变量项` | 单条「const 代入不可」错误（`VariableEvaluator.cs:23`） | 诊断重复且自相矛盾 | 中 |
| E5 | `UNDECLARED_STRFORM_X` / `UNDECLARED_EXPR_X` | `[parse error] 变量 X 未声明（加载期发现；该行已失效）` | `未定義の識別符`，且在**求值时**报（`ExpressionParser.cs:316` → `IdentifierDictionary.ThrowException`） | 时机差异（加载期 vs 运行期）+ 文案；都会中止执行 | 低 |

## 二、仅措辞差异（C# 有固定消息，引擎自定义了中文）

| 用例 | 引擎实际 | C# 消息要点 |
|---|---|---|
| `CONST_ELEMENT_ASSIGN_X` | `不能赋值const变量` (warn) | `不能赋值const变量`（要点一致，但级别是 warn 而非 error） |
| `STR_TO_INT_ARG_X` | `ABS 第 1 个参数需要整型表达式，实得 Str` | `引数の型が違います`（`FunctionMethod.CheckArgumentTypeEx`） |
| `ARRAYCOPY_CONST_TARGET_X` | `不支持角色数组或只读目标：VMTX_CI1` | `…是一个只读变量` |
| `ARRAYCOPY_UNDEFINED_X` | 未产出该诊断（见 F3） | `指定的变量名不存在` |

结论：这三条**不构成引擎缺陷**，只是消息文本不同。若要严格对齐 C#，改消息即可；不建议为此改动语义。

## 三、夹具问题（红的原因在测试自身，不是引擎）

| # | 用例 | 现象 | 后果 |
|---|---|---|---|
| F1 | `ARRAY_INDEX_OOB_X`、`ARRAY_3D_INDEX_OOB_X`、`ARRAY_3D_DIM2_OOB_X`、`STR_TO_INT_ARG_X`、`UNDECLARED_EXPR_X` | 独立复跑时报 `变量 CVTMP 未声明`——`CVTMP` 只声明在 `@TEST_DOC_SMOKE` 函数体内，隔离夹具里没有 | 夹具在测到目标行为前就先失败；`xfail` 掩盖了真实原因 |
| F2 | `REF_CONST_TARGET_X` | `指定的函数名"@REF_CONST_TARGET_SMOKE"不存在` | REF 指向 CONST 的用例根本没执行到 REF 语义 |
| F3 | `ARRAYCOPY_UNDEFINED_X` | 夹具把紧随其后的**注释行**当成了代码（`AWAIT …: 无需注入…`），`ARRAYCOPY` 语句本身没跑到 | 该条永远无法验证 |
| F4 | 全部负向用例 | 隔离夹具没有自己的 ERH 声明集，而是复用组35 的 ERH | 新增负向用例容易因缺声明而"假红/假绿" |

## 四、建议的修复顺序

1. **F1–F4**（改夹具，成本最低）：给隔离夹具生成专用 ERH（含 `CVTMP`/`CVTMP_S` 与用到的手变量），
   修 `@REF_CONST_TARGET_SMOKE` 缺失，修夹具注释被当代码的问题。修完再看哪些 xfail 真的变成红。
2. **E1**（REFBYNAME）：按 C# `ArgumentBuilder` 的 REFBYNAME 分支补实现。
3. **E4**（CONST 赋值双诊断）：同一行只保留一条 error，warn 不再叠加。
4. **E2/E3**（ARRAYCOPY 类型/维数分开报）：`SP_COPY_ARRAY` 校验里把两个判据拆开。
5. **E5**（未声明名字的时机与文案）：语义上等价（都中止），优先级最低。

> 注：`test/data/known-defects.tsv` 的登记与本文一一对应；修掉一条必须同时删 xfail 与登记，
> 否则 `gen_known_defects.py --check` 报「过期登记」。

## 五、容器存储（DT / XML）的缺陷（E6–E9）

三段式用例（建 → 写 → 读 → 还原 → 再读）一跑，容器层的缺口就现形了：

| # | 用例 | 引擎实际 | C# 期望 | 性质 |
|---|---|---|---|---|
| E6 | `VST_DT_CELL_SET` / `VST_DT_CELL_GET` | `DT_CELL_SET` 返回 `-2`，`DT_CELL_GET` 恒为 0 | 成功返回 1；读回写入值（`Creator.Method.cs:1637` `DataTableCellSetMethod`，第 3 参是**列名字符串**） | 单元格 API 未实现（高） |
| E7 | `VST_XML_SET` / `VST_XML_GET` | `XML_SET`/`XML_GET` 返回 `-1`，读不到文本 | 写成功返回 1；按 XPath 返回节点文本（`Creator.Method.cs:791` `XmlSetMethod`） | 节点读写未实现（高） |
| E8 | `VST_XML_RT` / `VST_XML_RESTORE` | 写后读回为空字符串 | 读到新文本；写回原值后读到原文本 | 同上（派生） |
| E9 | `VST_DT_COLUMN` | `DT_COLUMN_EXIST` 返回 `5`（列序号） | 返回布尔 1/0（`Creator.Method.cs:289`） | 返回值语义错（中） |

**已验证可用**（三段式全绿，可作为其余容器用例的模板）：
`DT_CREATE/DT_EXIST/DT_RELEASE`、`DT_CREATE` 幂等、`DT_ROW_ADD`+`DT_ROW_LENGTH`、
`DT_COLUMN_ADD/DT_COLUMN_REMOVE`、`XML_DOCUMENT/XML_EXIST/XML_RELEASE`。

> 更正：EM 的 `MAP_CREATE/SET/GET/...` 是引擎内置函数，C# 实现在
> `Creator.Method.cs:1780–1974`；本轮为12条公共 MAP 行增加契约和释放断言。
> 游戏目录中的同名前缀 ERB 库函数应与这些内置接口分别核对。

## 六、更正：E6–E8 实为「测试用法错误」，不是引擎缺陷

上一版把 DT 单元格与 XML 节点读写判成引擎未实现，**这是错的**。按 C# 的参数形状重写用例后全部通过：

| 项 | 当时的写法（错） | 正确写法 | 结果 |
|---|---|---|---|
| 列定义 | `DT_COLUMN_ADD("T","c0")`（漏列类型） | `DT_COLUMN_ADD("T","c0","int32")` | 建列成功 |
| 单元格 | `DT_CELL_SET("T",0,"c0",4242)` → -3 | 同上，但列必须已按类型建好 | 返回 1，`DT_CELL_GET` 读回 4242 |
| 文档 | `XML_DOCUMENT("PX", xml)` 按名字 | `XML_DOCUMENT(0, xml)` 按**文档下标** | 返回 1 |
| 读节点 | `XML_GET(0,"/root/a")` 无出参 → -1 | `XML_GET(0,"/root/a",S:0,1)`，文本走 **REF 出参** | 返回 1，`S:0` = `v0` |

属性增删用例也属于测试用法错误：`XML_ADDATTRIBUTE(0, "//a", "key", "value")` 返回 1；读取属性值应使用 `XML_GET(0, "/root/a/@key", S, 0)`。`XML_REMOVEATTRIBUTE(0, "//a/@key")` 的 XPath 直接选中属性，不接受额外的属性名参数。删除操作返回 1，随后 `XML_GET(0, xpath)` 返回 0；零匹配不会清空原出参。独立 `test_cli` 探针验证了序列化、返回值和这两种读取方式。C# 依据：`Creator.Method.cs:54`、`:75`、`:121`、`:134`、`:893`、`:1048`、`:1070`。

代价教训：**「引擎返回负数」不等于「引擎没实现」**，先对照 C# 的 `argumentTypeArrayEx`（参数个数、类型、是否 REF）
再判定。E6/E7/E8 的 xfail 已删除；只有 E9（`DT_COLUMN_EXIST` 返回列序号而非布尔）是真缺陷，已修复。

## 七、公共纯函数契约补测：未知颜色名

`COLOR_FROMNAME("NotAColor")` 的 C# 契约为 `-1`：
`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:2732`
在未知且非 transparent 的颜色名分支显式赋值 `i = -1`。组35 实测返回
`16777215`，与该契约不同。公共行保留 `int:-1` 并标记 xfail，已登记到
`test/data/known-defects.tsv`。复现：`QT_QPA_PLATFORM=offscreen ./test/run_example.sh 35`。
本批仅补测试和缺陷登记，未改引擎语义。

## 公共变量与方法契约（第4轮）

公共行仍为 `call` 并保留 C# 契约期望。未注册方法会中断执行，runner 在临时副本中将这些片段逐个隔离运行；只有登记的“未定义的函数 NAME”运行错误可以分类为 XFAIL，其余夹具错误必须失败。实现方法后值断言将产生 XPASS，要求删除过期登记。

| 公共行 | 差异 | C#证据 |
|---|---|---|
| `ARRAYMSORT` | 整数基准数组与字符串数组未按C#相同置换联动排序 | `Creator.Method.cs:4103` |
| `EXISTMETH` | C++未注册EXISTMETH，无法按C#查询用户方法返回类型 | `Creator.Method.cs:7540` |
| `GETMETH` | C++未注册GETMETH，无法按C#动态调用数值方法 | `Creator.Method.cs:7480` |
| `GETMETHS` | C++未注册GETMETHS，无法按C#动态调用字符串方法 | `Creator.Method.cs:7510` |
| `VARSETEX` | C++未注册VARSETEX，无法按C#字符串变量名批量赋值 | `Creator.Method.cs:552` |

## 公共名表反查契约（第5轮）

**更正：ERDNAME 实为用例错误**。原 `ERDNAME(ABL, 2)=技巧` 和
单元测试 `ERDNAME(FLAG, 2)=現在位置` 将内置 CSV 名表误当成 ERD 字典。
C# `Runtime/Script/Statements/Function/Creator.Method.cs:7359–7371` 调用
`Runtime/Script/Data/ConstantData.cs:858–874 TryIntegerToKeyword`，只查
`erdNameToIntDics`。字典由 `ConstantData.cs:721–756 UserDefineLoadData` 和
`Runtime/Script/Loader/ErhLoader.cs:295–330` 按用户声明及各维长度装载；
`ErhLoader.cs:364–389` 搜索 ERB 子目录的 `.ERD`，也允许同名用户变量使用
CSV 根目录文件，但不会给内置 ABL/FLAG 注册 ERD 字典。
`Runtime/Config/ConfigData.cs:125` 的 UseERD 默认 true。

第8轮修正为真实 `#DIM DOC_ERD,3` + `ERB/DOC_ERD.ERD` 夹具，保留
`str:技巧` 断言；原 FLAG 断言改为空串。新增同步/异步真实文件装载测试，
覆盖一维、二维 @1/@2、三维 @1/@2/@3、缺表、负数、缺索引、越界、
未指定维度、嵌套小写文件名、UseERD 开关和重载清除。

`GETNUMB("ABL", "技巧")` 按 C# `Creator.Method.cs:3803` 接受字符串变量名，
查找夹具名表应返回2。C++ `function_types.h:252` 将其绑定到 `GetNum` 的
变量引用签名，参数校验实际报“GETNUMB 第 1 个参数需要变量，实得表达式”
并中断执行，未产生返回值。保留 `int:2` 并登记 xfail；原片段由独立契约
runner 执行，仅接受上述诊断，公共主路径继续运行后续断言。

## 公共角色与时间契约（第7轮）

审查日志 `/tmp/emuera-ralph-review-group35.log` 中六个失败均保留原有
`int:1` 断言与恢复步骤。期望来自下面的 C# 实现，不采用运行结果生成期望。

| 用例 | C# 契约与引擎差异 | 证据 |
|---|---|---|
| `FINDCHARA`、`FINDLASTCHARA` | C# 遍历角色并读取可写 NO；C++ 空角色模板号 -1 使角色写入地址无效，查询无法找到夹具写入的编号 | `VariableEvaluator.cs:1291–1322`；C++ `variable_storage.cpp` 的 `resolveIntLocus` |
| `GETCHARA` | C# 比较角色 NO；C++ 比较 `charaCsvNo`，无法反映运行时 NO 修改 | `VariableEvaluator.cs:1325–1336`；C++ `expression_evaluator.cpp` 的 `BuiltinOp::GetChara` |
| `ADDVOIDCHARA` | C# `GetPseudoChara()` 构造编号 0 的模板；C++ `addVoidChara()` 追加 -1，NO 读出 -1 且角色数据写入被忽略 | `Data/ConstantData.cs:1227–1230`、`CharacterData.cs:99` |
| `GETTIME`、`GETTIME_CMD_FORMAT` | C# 命令同时写 RESULT 和格式为 `yyyy/MM/dd HH:mm:ss` 的 RESULTS；C++ 走通用函数命令路径，仅写 RESULT | `Process.ScriptProc.cs:383–393` |

两条原 GETTIME 命令片段全部保留：函数区误置的片段改名
`GETTIME_CMD_FORMAT`，公共命令仍名为 `GETTIME`，分别登记 xfail。
运行器按唯一名称分类，不会用同名失败或成功替代另一条结果。
另加 `GETTIME_FUNC` 覆盖函数数值契约（`Creator.Method.cs:2893–2903`），
不会将命令 RESULTS 缺失的差异扩展到函数形式。

## 公共排序与时间纪元契约（第8轮）

- `ARRAYMSORTEX` 已在当前 C# `Creator.cs:242` 注册；旧清单的“C#未启用”备注失效。
  `Creator.Method.cs:380` 按基准数组生成置换，并重排名字表中的数组。
  新用例在动态局部数组中写入键 `[30,10,20]` 和值 `[300,100,200]`，
  期望分别读回 `[10,20,30]` 和 `[100,200,300]`，返回值为1。
  C++ 未注册该函数，沿用隔离运行器，只接受“未定义的函数 ARRAYMSORTEX”诊断。
- `GETSECOND` 与 `GETMILLISECOND` 的 C# 返回值分别是 `DateTime.Now.Ticks`
  除以10000000与10000（`Creator.Method.cs:2947`、`:2929`），纪元为公元1年。
  C++ `expression_evaluator.cpp:2206–2207` 分别使用Unix毫秒和当天秒数。
  用例明确假定测试宿主日期在2000至2099年，按Python datetime计算的C#纪元范围
  断言，保留 `int:1`，两个差异分别登记，未将引擎观测值作为期望。

复现：`QT_QPA_PLATFORM=offscreen ./test/run_example.sh 35`。

## 公共角色与随机状态契约（第10轮）

评审日志 `/tmp/emuera-review9/group35.log` 的失败经源码核对后保留契约期望 `int:1`，登记以下四条差异。

| 公共行 | C# 契约 | C++ 差异 |
|---|---|---|
| COPYCHARA | `VariableEvaluator.cs:1179`：第一个角色复制到第二个角色 | `variable_storage.cpp:1500` 按 `(dst, src)` 接收参数，方向相反 |
| RESET_STAIN | `VariableEvaluator.cs:1661` 从配置复制默认值；`ConfigData.cs:196` 默认 `[0,0,2,1,8]` | `expression_evaluator.cpp` 的 `ResetStain` 分支将所有元素置零 |
| DUMPRAND | `VariableEvaluator.cs:51` 将发生器状态保存到 RANDDATA 数组 | `execution_engine.cpp:1901` 语句只写日志，`readRandData` 返回实时发生器状态，快照不可稳定重放 |
| INITRAND | `VariableEvaluator.cs:46` 从 RANDDATA 恢复发生器 | `execution_engine.cpp:1896` 语句重新随机播种 |

随机状态契约在独立临时游戏进程执行，退出后回收状态，避免恢复缺陷污染主组。DUMPRAND/INITRAND 的原始重放及625项恢复断言保留；任何非预期运行错误仍必须失败。

RANDOMIZE 原夹具将 INITRAND 的恢复检查混入结果，不能据此认定 RANDOMIZE 有缺陷。改为独立进程内对两个种子分别断言8项重放相等，不登记 xfail，期望仍为 `int:1`。旧随机模式依据 `JSONConfigData.cs:12` 的布尔默认值 false；临时目录不携带用户配置。

## 公共角色筛选契约（第11轮）

`PICKUPCHARA 2, 1, 2` 的 C# 契约先去重再按参数顺序保留角色，
并让 TARGET、ASSI、MASTER 追随原角色（`VariableEvaluator.cs:1113`）。
夹具写入三个不同的 CFLAG 标记，期望留下两名角色，标记依次为53和42，
TARGET从2变为0，ASSI仍为1，MASTER仍为-1；最后删除夹具并核对空列表。

C++ `variable_storage.cpp:1518` 的 `pickupChara` 逐项追加索引，未去重，
也未更新三种角色引用。组35独立夹具实际报告值断言失败
（`/tmp/emuera-work11/group35.log`），与源码差异一致。
保留 `int:1` 契约并登记 xfail；独立进程回收状态，不改变引擎或其他用例期望。

## 文档对数示例的非法输入契约

`LOG_NONPOSITIVE_X` 与 `LOG10_NONPOSITIVE_X` 分别隔离执行 `LOG(0)` 和 `LOG10(-1)`；C# `Creator.Method.cs:3170` 必须抛出 CodeEE，中文消息来源为 `emuera-zhs.xml:914`。C++ `expression_evaluator.cpp:2003-2004` 对非正参数直接返回 0，故保留错误契约并登记 xfail。正常输入已拆成独立文档断言，不能用返回 0 代替异常期望。

## 文档片假名宽窄转换契约

`DOC_EXAMPLE_TOFULL_2` 保留 `TOFULL("ｱｲｳ") = "アイウ"`，`DOC_EXAMPLE_TOHALF_2` 保留反向转换。期望来自原有文档示例，C# `Creator.Method.cs:4576-4578` 调用 StrConv Narrow/Wide；C++ `expression_evaluator.cpp:1589-1613` 只转换ASCII范围，本批组35确认片假名原样返回。两项均登记xfail，不改契约值。

## 公共清单剩余接口契约（第13轮）

三个存档查询按C#保留实现测试空目录契约，参考树注册本身已注释；这是明确记录的接口缺口。REF系列按当前有效的参数构造器拒绝行为测试，不把不可达的历史绑定代码当作当前契约。LCSVISASSI没有可证实功能，测试C#对未知裸命令的拒绝行为。

| 名字 | 差异 | C#证据 |
|---|---|---|
| `CHKGLOBALDATA` | C++仅注册CHKGLOBALDATA语句形式，缺少C#保留实现的式中函数接口 | `emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:2447` |
| `CHKVARDATA` | C++仅注册CHKVARDATA语句形式，缺少C#保留实现的式中函数接口 | `emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:2478` |
| `FIND_VARDATA` | C++仅注册FIND_VARDATA语句形式，缺少C#保留实现的式中函数接口 | `emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:2514` |
| `LCSVISASSI` | C++将无权威来源的LCSVISASSI注册为空操作，未按C#未知命令契约拒绝 | `emuera.em/Emuera/Runtime/Script/Parser/LogicalLineParser.cs:553` |
| `REF` | C++的REF未按C#已禁用命令契约在参数解析阶段报告格式错误 | `emuera.em/Emuera/Runtime/Script/Statements/ArgumentBuilder.cs:2212` |
| `REFBYNAME` | C++的REFBYNAME未按C#已禁用命令契约在参数解析阶段报告格式错误 | `emuera.em/Emuera/Runtime/Script/Statements/ArgumentBuilder.cs:2212` |

## 批次 A：时间契约修复

`GETSECOND`、`GETMILLISECOND` 改用本地日历从公元 1 年起累计的毫秒，
不再分别使用当天秒数和 Unix 纪元；命令与函数共享 `script_time.h` 的转换。
`GETTIME` 命令在一次时间采样中同时写入 17 位日期数值 RESULT 与
`yyyy/MM/dd HH:mm:ss` 格式 RESULTS:0。

任务说明勘误：C# `Process.ScriptProc.cs:383–394` 写的是日期数值及
单个日期字符串，不是秒数和 RESULTS:0..6 分项；现有用例期望正确，无需更改。
函数证据：`Creator.Method.cs:2893–2903`、`:2913–2915`、`:2926–2929`、`:2943–2947`。

| 用例 | 状态 |
|---|---|
| GETSECOND | 状态：已修复（5ea664b） |
| GETMILLISECOND | 状态：已修复（5ea664b） |
| GETTIME | 状态：已修复（5ea664b） |
| GETTIME_CMD_FORMAT | 状态：已修复（5ea664b） |

本批验证：`-Werror` 构建通过，组35通过（剩余33条 xfail），登记校验33/33，
CTest 76/76通过（包含三个回归哨兵）。日志位于 `.goose/ralph/logs/*-a.log`。

## 批次 B：数学边界修复

`LOG_NONPOSITIVE_X`、`LOG10_NONPOSITIVE_X`：非正参数通过求值错误通道报告错误，
不再返回有效的 0；保留原负向用例与消息期望，移除两条 xfail 和登记。
证据：C# `Creator.Method.cs` 的 `LogMethod.GetIntValue:3170–3194`；
中文资源 `Properties/lang/emuera-zhs.xml:914`。

同步修复 `SqrtMethod.GetIntValue:3121–3127` 对应的负参数拒绝，以及
`PowerMethod.GetIntValue:3094–3108` 对应的 NaN、无穷和 Int64 两端点拒绝，
防止越界浮点数转整数；中文消息沿用同资源的 913、922–924 行。
语句形式 POWER 已在 `execution_engine.cpp` 拒绝这些非法结果，本批无需改变其行为。
新增直接求值断言覆盖零/负参数、幂溢出、端点、正常截断及实参只求值一次。
首次组35验证暴露求值错误信号未接入执行链；补上 ScriptRunner 的诊断转发与错误状态，
并以实际脚本验证错误只报告一次、后续语句不执行。

`LOG_NONPOSITIVE_X`：状态：已修复（1c2fbdb）。

`LOG10_NONPOSITIVE_X`：状态：已修复（1c2fbdb）。

本批验证：含 `-Werror` 的构建零警告，显式 `ERA_BUILD_DIR=build-debug`
组35分类后无 FAIL/XPASS、31条 XFAIL，登记31/31，CTest 76/76通过，
包括三个回归哨兵，`git diff --check` 发现两行末尾制表符，已清理（未重跑）。日志：`.goose/ralph/logs/*-b.log`。
整体任务仍有 C–G 待完成，尚未执行最终组0及七道静态门。

## 批次 C：片假名宽窄转换修复

`DOC_EXAMPLE_TOFULL_2`、`DOC_EXAMPLE_TOHALF_2` 保留原有期望，移除 xfail 与登记。
C# 证据：`Creator.Method.cs:4547–4581` 的 `StrChangeStyleMethod.GetStrValue`，
其中 4576、4578 行调用 `StrConv(Narrow/Wide, Config.Language)`。
C++ 补齐 U+FF61–FF9F 日文标点和片假名映射，并处理浊音、半浊音的组合与拆分；
仅对对应片假名做规范化，避免改变汉字、平假名、兼容字符和补充平面字符。
新增完整基础字符表、浊音/半浊音、独立音标、组合音标、空串及无关 Unicode 回归。

`DOC_EXAMPLE_TOFULL_2`：状态：已修复（4905a49）。

`DOC_EXAMPLE_TOHALF_2`：状态：已修复（4905a49）。

本批验证：`-Werror` 构建零警告，显式 `ERA_BUILD_DIR=build-debug` 的组35退出0，
29条 XFAIL、0条 XPASS，分类后无未登记失败（原始日志仍含已登记缺陷的 FAIL）；
登记校验29/29，CTest 76/76通过（含三个回归哨兵），`git diff --check`通过。
日志位于 `.goose/ralph/logs/*-c.log`。整体仍待 D–G 及最终验收。

## 批次 D：角色契约修复

更正：`test_string_locus` 中“空角色不可写”实为用例错误。
C# `VariableEvaluator.AddPseudoCharacter`（1071–1075）构造正常 CharacterData，
`ConstantData.GetPseudoChara`（1227–1230）使用编号 0 的新模板；并无拒绝写入规则。
该单元测试改为检查初始空串、写入成功及读回，公共清单的原契约期望保持不变。

更正：UNDECLARED_STRFORM_X、UNDECLARED_EXPR_X 实为用例错误（消息期望）。
当前 C# `Data/IdentifierDictionary.cs:667` 抛出 CanNotInterpreted，
`emuera-zhs.xml:224` 的文案为“无法解析的标识符”，并非清单的日文“未定義”。
期望改为该资源片段；引擎诊断同时明确“未定义标识符”，继续拒绝错误行。

更正：STR_TO_INT_ARG_X 实为用例错误（消息期望）。
`Creator.Method.cs:3068–3074` 的 AbsMethod 使用旧 argumentTypeArray，
`FunctionMethod.cs:285–289` 返回 ArgIsNotInt，中文资源 `emuera-zhs.xml:891`
为“第{1}个参数不是整数”；不走 DifferentArgType。期望改为“不是整数”。

更正：`test_extension_registry` 中“CHKVARDATA 空文件返回成功”实为用例错误。
C# `VariableEvaluator.CheckDataByFilename:1873–1953` 读取文件头及元数据，
损坏文件返回 ETC_ERROR=4；不存在返回1且说明为“----”。单测改为覆盖这些状态。
存档查询从扩展语句迁入核心函数表，语句和表达式共享检查，避免重复注册。

## 本轮 D–G 修复提交索引

| 用例 | 状态 | C# 依据 |
|---|---|---|
| ADDVOIDCHARA | 状态：已修复（ef527d9；第5轮完整验收通过） | emuera.em/Emuera/Runtime/Script/Data/ConstantData.cs:1227 GetPseudoChara；Statements/Variable/VariableEvaluator.cs:1071 AddPseudoCharacter |
| FINDCHARA | 状态：已修复（ff16c95；第5轮完整验收通过） | emuera.em/Emuera/Runtime/Script/Statements/Variable/VariableEvaluator.cs:1291 FindChara（正向检索1316） |
| FINDLASTCHARA | 状态：已修复（b8c9624；第5轮完整验收通过） | emuera.em/Emuera/Runtime/Script/Statements/Variable/VariableEvaluator.cs:1291 FindChara（逆向检索1309） |
| GETCHARA | 状态：已修复（4e7e7b6；第5轮完整验收通过） | emuera.em/Emuera/Runtime/Script/Statements/Variable/VariableEvaluator.cs:1325 GetChara；1336 GetChara_UseSp |
| COPYCHARA | 状态：已修复（f5beab4；第5轮完整验收通过） | emuera.em/Emuera/Runtime/Script/Statements/Variable/VariableEvaluator.cs:1179 CopyChara |
| PICKUPCHARA | 状态：已修复（dd733e6；第5轮完整验收通过） | emuera.em/Emuera/Runtime/Script/Statements/Variable/VariableEvaluator.cs:1112 PickUpChara |
| RESET_STAIN | 状态：已修复（113424e；第5轮完整验收通过） | emuera.em/Emuera/Runtime/Script/Statements/Variable/VariableEvaluator.cs:1661 setDefaultStain；Runtime/Config/ConfigData.cs:196 |
| DUMPRAND | 状态：已修复（12a0541；第5轮完整验收通过） | emuera.em/Emuera/Runtime/Script/Statements/Variable/VariableEvaluator.cs:51 DumpRanddata；46 InitRanddata；1325 GetChara |
| INITRAND | 状态：已修复（f581d32；第5轮完整验收通过） | emuera.em/Emuera/Runtime/Script/Statements/Variable/VariableEvaluator.cs:46 InitRanddata |
| COLOR_FROMNAME | 状态：已修复（6756599；第5轮完整验收通过） | emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:2711 ColorFromNameMethod；Statements/ArgumentBuilder.cs:2362 SP_COPY_ARRAY_Arguments、2212 SP_REF_ArgumentBuilder；Parser/LogicalLineParser.cs:553 |
| ARRAYCOPY_CONST_TARGET_X | 状态：已修复（6d0c74d；第5轮完整验收通过） | emuera.em/Emuera/Runtime/Script/Statements/ArgumentBuilder.cs:2405 SP_COPY_ARRAY_Arguments |
| ARRAYCOPY_UNDEFINED_X | 状态：已修复（2034444；第5轮完整验收通过） | emuera.em/Emuera/Runtime/Script/Statements/ArgumentBuilder.cs:2373 SP_COPY_ARRAY_Arguments |
| REF | 状态：已修复（912d88f；第5轮完整验收通过） | emuera.em/Emuera/Runtime/Script/Statements/ArgumentBuilder.cs:2212 SP_REF_ArgumentBuilder |
| REFBYNAME | 状态：已修复（a9d7732；第5轮完整验收通过） | emuera.em/Emuera/Runtime/Script/Statements/ArgumentBuilder.cs:2212 SP_REF_ArgumentBuilder |
| LCSVISASSI | 状态：已修复（b320813；第5轮完整验收通过） | emuera.em/Emuera/Runtime/Script/Parser/LogicalLineParser.cs:553 ParseLine |
| UNDECLARED_STRFORM_X | 状态：已修复（ee6920a；第5轮完整验收通过） | emuera.em/Emuera/Runtime/Script/Data/IdentifierDictionary.cs:627 ThrowException；Properties/lang/emuera-zhs.xml:224 |
| UNDECLARED_EXPR_X | 状态：已修复（44bd435；第5轮完整验收通过） | emuera.em/Emuera/Runtime/Script/Data/IdentifierDictionary.cs:627 ThrowException |
| STR_TO_INT_ARG_X | 状态：已修复（566b124；第5轮完整验收通过） | emuera.em/Emuera/Runtime/Script/Statements/Function/FunctionMethod.cs:285 CheckArgumentType；Creator.Method.cs:3068 AbsMethod |
| GETNUMB | 状态：已修复（7053b54；2ff9a67 补全 ERD 正向查询与跨文件别名；第11轮 fdb6636 补全合法标量及按 NO 排序的角色别名，完整验收通过） | emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:3803 GetnumBMethod；7359 ErdNameMethod；7480 GetMethMethod；7510 GetMethsMethod；7540 ExistMethMethod；Statements/Variable/CharacterData.cs:99、673 NO字段 |
| ERDNAME | 状态：已修复（b72d956；第8轮真实 ERD 装载回归通过；原 0fcecd3 的 CSV 依据已更正） | emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:7359 ErdNameMethod |
| EXISTMETH | 状态：已修复（de4e87a；第5轮完整验收通过） | emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:7540 ExistMethMethod |
| GETMETH | 状态：已修复（945762e；第5轮完整验收通过） | emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:7480 GetMethMethod |
| GETMETHS | 状态：已修复（6a39440；第5轮完整验收通过） | emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:7510 GetMethsMethod |
| CHKGLOBALDATA | 状态：已修复（e5a4b6f；第5轮完整验收通过） | emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:2447 CheckdataMethod；2478 CheckdataStrMethod；2514 FindFilesMethod；Statements/Variable/VariableEvaluator.cs:1772、1800、1873 |
| CHKVARDATA | 状态：已修复（4da5c2a；第5轮完整验收通过） | emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:2478 CheckdataStrMethod |
| FIND_VARDATA | 状态：已修复（dcfb3d3；第5轮完整验收通过） | emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:2514 FindFilesMethod |

第4轮剩余 VARSETEX、ARRAYMSORT、ARRAYMSORTEX 已在第5轮修复，状态见文末。

未知裸命令现在按 C# 拒绝执行。组28保留 CLEAR 错误探针供加载诊断断言，
用 GOTO 绕过该探针的执行，避免正向功能用例因这个故意写入的非法命令中断；
没有删除探针或放宽 test_diagnostic_limits 的诊断数量断言。

第4轮历史验证记录（已由第5轮最终验收覆盖）：首次统一验证在构建过程中被工具60秒超时中断；
唯一续跑编译通过核心库后，在新增测试因遗漏显式 scope 参数而失败。
该调用已修正为 `eravar::kGlobalScope`，但按本轮两次构建上限未再执行。
组35、组0、CTest和七道静态门均未启动，当时未能验证；表中状态现已按第5轮验收更新。
日志：`.goose/ralph/logs/work4-build.log`、`work4-retry-build.log`。


## 第5轮评审修正与最终验收

修复存档夹具未检查 QFile::open 返回值导致的 -Werror 构建失败，
并检查临时目录及完整写入。修正 REF/REFBYNAME 的拒绝严重度，
同一函数参数错误在 AST 重复引用与告警收集阶段不再重复输出。
C# 依据：Statements/ArgumentBuilder.cs:2212 SP_REF_ArgumentBuilder；
Statements/Function/FunctionMethod.cs:285–289 CheckArgumentType。

实现 ARRAYMSORT（Creator.Method.cs:4103）、ARRAYMSORTEX（:380）及
VARSETEX（:552）。数组排序共享按首维置换的实现，涵盖整数/字符串和1–3维跟随数组；
EX 只重排名字表中的数组，保留方向、固定长度、短数组返回0及字符串空键失败契约。
VARSETEX 保留 C# 的字符串单切片、三维省略 end 无操作、单切片首两维互换行为。
新增真实解析/扩展分发的契约测试，清单与登记同步移除这三项；最终实测以下方验收记录为准。

更正：test_dump_warnings_args 中 CLEAR 的旧“未识别的指令”消息实为用例错误。
C# Runtime/Script/Parser/LogicalLineParser.cs:553–555 对裸未知命令返回
InvalidLine(CanNotInterpretedLine)；该消息已在上一轮对齐为“无法解析的行”。
本轮只修正固定消息断言，保留两处输出检查及全部 CLI 参数断言。

首次验收完整构建通过，组35/组0和七道门通过，登记0/xfail0；CTest74/76。
失败为上述旧消息与新增数组测试误用声明折叠前行号（导致私有作用域丢失）。
测试改用已有 lineOf 查找实际执行行，断言不变；补齐系统数组的声明形状读取。


第5轮最终验收（2026-11-09，统一 ERA_BUILD_DIR=build-debug）：

| 用例/修正 | 状态 | C#依据 |
|---|---|---|
| ARRAYMSORT | 状态：已修复（e4d5d11） | Creator.Method.cs:4103 |
| ARRAYMSORTEX | 状态：已修复（e4d5d11） | Creator.Method.cs:380 |
| VARSETEX | 状态：已修复（e4d5d11） | Creator.Method.cs:552 |
| REF / REFBYNAME / STR_TO_INT_ARG_X 诊断传播 | 状态：已修复（e17fd77） | ArgumentBuilder.cs:2212；FunctionMethod.cs:285–289 |

完整 -Werror 构建通过；组35无 FAIL/XPASS/XFAIL；known-defects 登记0、xfail0；
CTest 76/76（含 test_tag_print_chain、test_variable_storage_matrix、test_control_flow）；
组0与渲染自检通过；七道 --check 全通过。
最终日志为 `.goose/ralph/logs/work5-retry-*`，首次失败记录保留用于追溯。
此前各轮“待验证”与历史全绿描述均以此最终结果为准。


## 第6轮动态方法评审修正（待本轮验收）

EXISTMETH / GETMETH / GETMETHS 只解析用户方法；内置函数不算存在，
同名用户方法正常解析，普通标签被拒绝。动态调用在执行任何实参或函数体前
复用用户方法 ConvertArg 校验；EXISTMETH 以相同入口检查零参可调用性。
保留省略位置及默认值，REF 检查类型、维数、只读与角色数组，并按数组身份传递。
静态式中调用保留现有整数转字符串及任意形参省略兼容行为，动态调用采用 C# 默认的严格类型契约。

依据：Creator.Method.cs:7480–7560；IdentifierDictionary.cs:580–621；
UserDefinedMethodTerm.cs:50–56；Process.CalledFunction.cs:154–230；
Loader/ErbLoader.cs:634–659（私有/ARG/ARGS 隐式默认值）；
VariableToken.cs:514–545（REF 类型匹配）；ConfigData.cs:113–114（兼容选项默认关闭）。
新增 test_user_functions 的真实装载/执行回归，包含评审三个内置函数反例、
同名方法、普通标签、实参个数/类型、显式和隐式默认值、非法省略、REF 的
成功及拒绝分支；错误分支同时断言函数体未执行。

第6轮首次验收：构建/组35/七道静态门通过，CTest75/76、组0失败。共享校验误收紧旧静态调用省略兼容已修复；新增夹具整型输出由 RESULT 改存 FLAG:2，避免被主函数 RETURN 清零，期望不变。

第6轮最终重试失败：ctest；已达本轮测试上限，不标完成。详见 .goose/ralph/logs/work6-retry-*。


## 第7轮评审修正与最终验收（2026-11-09）

修正 test_user_functions 的系统变量观测：FLAG:0/2 改用 getFlag，
保留全部返回值期望；F/S/RI/RS 成功调用增加 FLAG:0=1 正向对照，
非法调用继续验证 FLAG:0=0，避免读取无关槽造成假通过。

REF 字符串空值定位为夹具初始化错误：buildLines 直接构造 AST，
没有生产加载入口的声明预扫描，TEXTS:0 = ref 被构造成普通表达式。
改用 TEXTS:0 '= "ref"，并在调用前通过 FLAG:3 记录字符串数组读回断言；
GETMETHS 的返回期望仍为 ref，未修改契约或放宽断言。
C# 依据：Runtime/Script/Statements/ArgumentBuilder.cs:1140–1165
（字符串 = 为 FORM，'= 为字符串表达式）；
Creator.Method.cs:7480–7560、IdentifierDictionary.cs:580–621
（动态用户方法查询及调用）。

本轮最终验收：完整 -Werror 构建退出0；组35退出0，无 FAIL/XPASS/XFAIL；
known-defects 登记0、xfail0；完整 CTest 76/76（包含 test_user_functions
及 test_tag_print_chain、test_variable_storage_matrix、test_control_flow 三个哨兵）；
组0与渲染自检退出0；七道静态门全部退出0。所有命令均取得完整退出状态，
未使用被超时中止的结果作为通过证据。本记录覆盖第6轮失败和第5轮历史验收状态。
日志：.goose/ralph/logs/work7-*，退出码汇总 work7-results.txt。

EXISTMETH / GETMETH / GETMETHS 动态调用契约与回归观测：状态：已修复（dea64c5）；第7轮完整验收通过。

第8轮评审修复 `b72d956`：ERDNAME 使用专用 ERD 字典；构建（-Werror）、组35、CTest 76/76、组0及七道静态门全部通过；xfail/登记仍为0。

## 第9轮：GETNUMB / GETNUM 的 ERD 正向查询

评审反例为真实 `#DIM FOO,3` + `ERB/FOO.ERD`（`1,One`）：
`ERDNAME(FOO,1)` 已返回 `One`，但 `GETNUMB("FOO","One")` 错误返回 -1。
C# `Runtime/Script/Statements/Function/Creator.Method.cs:3803–3818`
调用 `ConstantData.TryKeywordToInteger`；`Runtime/Script/Data/ConstantData.cs:830–854`
先查询内置表，再查询 ERD 字典。该文件 `721–756` 保留跨文件的全部关键字，
允许多个不同关键字指向相同索引，不能从仅保留首个名字的反向表重建。

修复保留独立的 ERD 关键字→索引字典，由 GETNUMB / GETNUM 共用
`indexForVariable` 查询；保留已有 CSV 优先次序及期望，装载失败、禁用 ERD、
重载及 clear 同步清理两个方向。真实目录装载回归覆盖同步/异步、One→1、
跨文件 Uno→1、未知/大小写不符/越界关键字→-1，以及 UseERD 和文件移除后
正反向均无残留。状态及完整验收提交见本节末。

状态：已修复（2ff9a67）。第9轮完整 -Werror 构建、组35、CTest 76/76（含三个回归哨兵）、组0及渲染自检、七道静态门全部通过；xfail/登记均为0。日志：`.goose/ralph/logs/work9-*`。

## 第10轮：GETNUMB 合法标量与角色名反查

评审复现 `PRINTVL GETNUMB("CHARANUM", "unknown")` 被错误拒绝。
C# `Creator.Method.cs:3803–3818` 只检查 `GetVariableToken` 是否存在；
`VariableData.cs:316` 注册 CHARANUM，不能以数组形状代替变量身份。
现改为查询当前作用域声明与内置 token 注册表，未知名字和其他函数私有名字仍拒绝。

C# `ConstantData.cs:702–713,1070–1080` 为 RELATION、NAME、CALLNAME 共享
角色模板的 Name/Callname/Nickname/Mastername 反查表，同名别名按 NO 升序、每模板四字段顺序先出现者优先；
`:830–854` 查不到关键字返回 false，GETNUMB 返回 -1。装载角色 CSV 时建立该表，
重载和 clear 同步清除，运行时角色改名不改模板名表。

真实 ERB 回归覆盖 PRINTVL 标量复现、CHARANUM/NO 无名表返回 -1、
NAME/CALLNAME 四种角色别名与重名优先、未知/大小写不符关键字、
当前私有声明、未知变量/越域私有变量报错，以及 CSV/ERD 正向与跨文件别名查询。
同步和异步装载均执行同一脚本；第10轮仅构建和 CTest 通过，未提交，完整收尾由第11轮记录。


## 第11轮：角色别名按 NO 排序与最终验收

C# `Runtime/Script/Data/ConstantData.cs` 的 `loadCharacterDataFile:1459`
先按模板 NO 排序，`LoadData:702–713` 再按每模板 NAME、CALLNAME、NICKNAME、
MASTERNAME 的顺序建立 first-wins 字典，`GetKeywordDictionary:1070–1080`
将 NAME/CALLNAME/RELATION 指向同一字典。此前逐文件登记使较早读取的大 NO
错误占用重名别名；现完成角色装载后按 NO 排序统一登记。

真实 ERB 夹具改为 Chara1.csv / NO 9 与 Chara2.csv / NO 7，文件名顺序与 NO
顺序相反；三个变量查询 Ally 均断言为 7，另验证跨字段 Boss、Ali 重名仍归 NO 7。
同一脚本在同步装载与异步重载执行，保留合法标量返回 -1、未知/越域变量拒绝、
CSV 名表及 ERD 跨文件别名、禁用和重载清理回归。验收结果与修复提交号见下方记录。

状态：已修复（fdb6636，包含第10轮未提交修改及第11轮排序修正）。
第11轮实际验收：build-debug 在 -Werror 下构建成功；组35无 FAIL/XPASS/XFAIL；
known-defects 登记与 xfail 均为 0；CTest 76/76（包含 test_builtin_functions
同步/异步真实 ERB 回归及 test_tag_print_chain、test_variable_storage_matrix、
test_control_flow 三个哨兵）；组0与渲染自检通过；七道静态门全部通过。
日志：`.goose/ralph/logs/work11-*.log`；逐项退出码：`work11-results.txt`。
本次结果替代第10轮未完成的验收记录，测试运行改写的已跟踪夹具已恢复。


## 战斗回归：数据表列名与空标签按钮

BATTLE-COLUMN-LOOKUP：`DTable::columnIndex` 先前用 `DT_NOCASE` 的单元格
比较选项决定列名是否区分大小写。默认表只有小写 `id`，实际
`CLOSE_COMBAT_SET_ORDER:384` 读取大写 `ID` 返回0，使行动字典中的主体编号
丢失；后续名字成为“の攻撃”。修复前组35失败摘录见
`battle-order-red-evidence.txt`，包含主键、技能筛选数量、标签及主体名失败。

C# 依据：`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs`
的 `DataTableCellGetMethod:1595–1598` 使用 `dt.Columns.Contains(name)` 和
`row[name]`。移植改为精确名优先，再查找唯一忽略大小写匹配，歧义拒绝。
`DT_COLUMN_ADD` 同样先调用 Contains；已有 id 时添加 ID 返回0，不能为了
允许游戏声明 ID 而另开例外。纠正 DT_COLUMN_ADD 文档原先的相反描述。
`BATTLE_COLUMN_LOOKUP` 覆盖两种 NOCASE 状态、添加别名列、字符串列；
从 XML 导入大小写不同的同名列后覆盖精确优先和歧义拒绝。

BATTLE-EMPTY-MODEL：空文本按钮段没有 span，旧 `flattenLine` 不导出它，
模型无法保留其显式值。现导出无布局宽度的按钮身份，保持值7和空文本，
不生成占位文字或伪布局 span。`test_console_backend` 直接断言恰好一个
按钮、值等于7、空文本、无布局 span、原有几何检查通过。
C# HtmlManager 的按钮值来源同样独立于文本，但旧版对空 cssList 不输出
显示段；保留空按钮模型是本任务明确要求的移植差异。

三项最小夹具在旧引擎上均已通过，未虚报它们转红。
`CONV_TAG2H` 是游戏 ERB 函数，会把 @B:7@ 转成 button value='7'，
HTML 阶段应断言值和文本而非原始标记。修复的列名缺陷解释行动主体名为空；
实际成员窗口直接使用 DT_SELECT 的行ID，另有下述独立 XML 缺陷；两条路径分别取证。

BATTLE-XML-ATTRIBUTE：真实 GET_SKILL_NAME / GET_WPN_SKILL_NAME 使用
`//defname[@parentname='…']/skillname`。旧 parseXPath 仅接受数字谓词，
拒绝该路径并使 XML_GET 返回0，技能名为空。成员窗口红测中三列按钮各3个
但名称计数全0，见 `battle-member-red-evidence.txt`。按 C# XmlGetMethod
的 XmlDocument.SelectNodes 语义补属性等值谓词，保留大小写和单双引号语义。
`BATTLE_MEMBER_WINDOW` 分别断言三列各三个按钮及三个完整名字；
`BATTLE_XML_PREDICATE` 覆盖非匹配项、缺失/空属性、大小写、单双引号和
引号内斜线/右方括号，包含 XML_GET_BYNAME 共用选择路径。
这定位了真实技能名丢失路径；未声称夹具重现真机每个旧 RESULTS 中间状态。

本轮 -Werror 构建、组35、组0、CTest 76/76及七项静态门全部通过；未登记为活动 xfail。


## LITERAL-ESCAPE-65：语句实参字面量未反转义

现象：FL3.8 地图显示原始 `<img src='交易都市弗尔曼'>` 标签，
ME_mapImage 错取地图名，ME_pathColor/ME_pathAlpha 为 0。地图编辑器的
`SPLIT mapdata, "\n", strings` 未按 LF 切行，后续各 key 分支读取了同一段文本。
根因在 AST 语句实参层：parseQuotedOperand 仅剥引号，raw 与 LiteralNode
保存的仍是反斜杠加 n；表达式词法器则已经解码。

修复提交：本节所在的中文提交「统一字面量解码原语并以组65钉住地图切行」。
共享 string_literal.h 唯一定义转义表，表达式、语句实参、PRINTV 与 StrForm
共同使用；raw 对字面量表示运行时值，FORM/普通 PRINT/不透明语句仍保留源码。
SPLIT、保存标题和按钮等 raw 值消费者直接使用解码值；LOADTEXT/SAVETEXT
通过表达式 AST，DT/XML 通过装载期 AST 求值的参数运输，不再解析这些值。
C# 证据：emuera.em/Emuera/Runtime/Script/Parser/LexicalAnalyzer.cs:505-512。

C# 字符码函数名为 UNICODEBYTE（Creator.cs:129），用它验证 U+3000；
未使用不存在的 ASC 别名。组65覆盖 LF/TAB/反斜杠分隔、完整地图多行 key 提取、转义表和只解码一次，
组0自动调用；孤立反斜杠负向 loader 夹具要求加载期「字符逃逸缺失」，
C++ 装载合同同时覆盖表达式/语句拒绝和反斜杠接真实 LF 的续行语义。
首轮构建与 CTest 76/76 通过。生成器原来直接把期望值当 ERB 源码输出，
使 ESCAPE 的反斜杠期望被解码丢失；现生成时转义字面量，保持期望值本身不变。

STRLEN("\S") 的期望值不是缺陷：C# Creator.Method.cs:4239 走
LangManager.GetStrlenLang（LangManager.cs:44）——ASCII 取字符数、非 ASCII 取
GetByteCountLang，全角空格在游戏编码下是 **2 字节**；引擎实测同为 2。
上一轮把「字符长度」当期望写成 1 并登记 xfail，等于把引擎的正确行为记成缺陷，
已在 1a6299f 更正：doc_smoke.tsv 期望改 int:2、删除 known-defects 登记、
组65 改为普通断言；真正的字符长度由 STRLENU("\S") == 1 与
UNICODEBYTE("\S") == 12288 单独钉住。其余用例不得豁免。

评审补充修复：FORM 字面量 `PRINTS @"abc\` 与 FORM 语句
`PRINTFORM abc\` 原先返回未知 token/空 AST，没有传播加载期错误。
现在 FORM 词法保留「字符逃逸缺失」，StrFormParser 用显式错误输出将原因
传给 AST 构建层；所有 FORM 语句入口（含条件分支与静态 FORMS）统一
设置行错误并登记 RejectLine。普通 PRINT 的原样文本不做 FORM 词法。
C# 依据：`emuera.em/Emuera/Runtime/Script/Parser/LexicalAnalyzer.cs:1229-1230`。
组65与组0均在独立游戏目录验证普通字面量、FORM 字面量、PRINTFORM
三类加载期拒绝；C++ 装载合同另验证合法的双反斜杠仍可构建 AST。
补充修复提交：本节所在中文提交「修复FORM层尾反斜杠诊断并以组65钉住加载拒绝」。

本轮完整验收（全部退出0）：`cmake --build build-debug -j8` 成功；
组65与组0均「通过（渲染自检 + 全部断言）」，普通字面量、FORM 字面量、
PRINTFORM 三类负向 loader 均输出「字符逃逸缺失」及 PASS；CTest 76/76。
七道门 gen_doc_smoke/check_doc_smoke/gen_known_defects/gen_doc_sections/
gen_doc_examples/gen_doc_exceptions/gen_coverage 全部通过。xfail 与 known-defects 登记已清零（0/0），无新增豁免。
实际逐项输出与退出码见 `.goose/ralph/acceptance65-review/`；本轮结果替代
此前“验收未完成/修正未复测”记录。测试生成的存档夹具恢复后完成中文提交，
最终工作区检查为空。


## UNDECLARED-SILENT-66：未声明名字与系统变量、原文 PRINT 的边界

修复提交：本节所在中文提交「修复未声明名字退化为尺寸零及类型错误的兜底路径」。

任务的四个原始复现必须先按 C# 分类：

1. `@F` 中 `X = 1 / PRINTL X`：X 是内置整数数组，赋值合法，PRINTL 输出原文 X。
2. `@G` 中 `S = "ab" / PRINTL S`：S 也是内置整数数组，赋值应报类型不符，不能改成未声明。
3. `PRINTL VARSIZE("UDECL")`：整行参数是原文，应输出 `VARSIZE("UDECL")`。
4. `PRINTL UDECL:0`：同样是原文，应输出 `UDECL:0`。冒号后是下标，UDECL 是静态名字。

C# 证据：`emuera.em/Emuera/Runtime/Script/Statements/Variable/VariableData.cs:175-200`
注册 A..Z（S 在 193 行、X 在 198 行）；
`Statements/Instraction.Child.cs:100-131` 按 PRINT 后缀选参数构建器，
`Statements/ArgumentBuilder.cs:614-654` 的 STR_ArgumentBuilder 直接保存整段原文。
这些行为不是引擎缺陷，不登记 xfail，也不修改 PRINTL 的合法文本语义。

真正未声明名改用 UDECL66：函数内 `UDECL66 = 1`、`UDECL66 = "ab"` 与
`PRINTV UDECL66:0` 应在装载期报未定义标识符并拒绝该行。
既有严格装载诊断已识别这些名字，但赋值校验继续把占位 Int 节点当成有效变量，
字符串右值再报类型不符，覆盖了根因。现在识别未定义标识符后停止该赋值行的后续类型校验，FORM 仍保留既有专用诊断。
C# 证据：`Runtime/Script/Data/IdentifierDictionary.cs:627` ThrowException；
`Runtime/Script/Statements/Variable/VariableEvaluator.cs:158/190` 是变量已解析后的类型检查。

`PRINTV VARSIZE("UDECL66")` 才是真正的尺寸查询：此前查不到形状、常量尺寸、
帧槽位后静默返回 0；现在查不到声明时抛运行期「VARSIZE：未声明的变量名」。
即使名字是常量字符串，也保留 C# 的运行期时机：
`Runtime/Script/Statements/Function/Creator.Method.cs:2370-2398`
的 GetIntValue 查不到 token 抛 CodeEE，而 UniqueRestructure 在 var == null 时返回 false。
字符串变量作为 VARSIZE 参数时按值求名，不能用字符串变量本身的数组尺寸；
组42原有字符串数组尺寸查询改用 C# 接受的 `VARSIZE("S1")`，期望尺寸保持 9。
GETVAR/GETVARS/SETVAR 的公共变量节点解析入口同样检查声明存在性，
防止把未知名报成整数/字符串类型错误，报「未声明的变量名」。
C# 证据：同文件 265-325（GETVAR/GETVARS 重新归约变量表达式）。

组66的正常断言覆盖 VMTX_I1/VMTX_S1 的字符串尺寸、私有数组、ARG、运行期拼名尺寸、
变量下标、GETVAR/GETVARS/SETVAR；组0也调用本组。
`run_example.sh 66` 与组0的临时目录逐条检查整数/字符串赋值的加载期行号、
静态冒号读取、顶层 #DIM 的告警及来源提示、系统 S 的正确类型错误、
VARSIZE 的常量/表达式名字和 GETVAR/GETVARS 未知名的运行期错误，
并钉住原始 PRINTL 三种文本及内置 X 的合法行为。

最终功能验收：独立审查在 `81acb71`（功能修复提交
`f8d19add472659b7cfe939538f3660043574b568`）上确认构建成功，
组66、组0、组64、组35全部退出0，CTest 76/76，`git diff --check` 通过。
组64已验证 FORM 诊断包含「变量 ROOTSTR 未声明」，并保留未定义标识符及顶层来源提示；
此前“组64失败、最后文案修正尚未验证”的记录由本次最终结果替代。
构建与测试日志：`/tmp/review66-current-build.log`、
`/tmp/review66-current-group{66,0,64,35}.log`、`/tmp/review66-current-ctest.log`。
七道门 gen_doc_smoke / check_doc_smoke / gen_known_defects / gen_doc_sections /
gen_doc_examples / gen_doc_exceptions / gen_coverage 的 `--check` 全部退出0；
日志为 `/tmp/review66-current-<门名>.log`，known-defects 与 xfail 均为0。

FL3.8 装载诊断验收完成：基线 `/tmp/fl38-before-66.log` 与最终代码的
`/tmp/fl38-final-66.log`、`/tmp/fl38-final-66-noninteractive.log` 均含 `loaded`，
parse error 计数均为1，诊断逐字相同：
`QUEST_57_ゴブリンと雪国の狩人.ERB:1275:1` 的 `QUEST_57_タイムリミット` 未定义标识符。
装载前后没有新增诊断，符合本任务的装载不劣化要求；比较记录见
`/tmp/fl38-final-66-result.txt`。两次最终代码的交互进程在装载后等待标题 INPUT，
分别于180秒、50秒超时终止；此处只确认装载完成和诊断不劣化，不声称交互进程自然退出0。
交互退出状态不作为装载诊断验收的前置条件，无待处理的退出收尾。

本任务改动文件：`src/eraengine/GameData/ast/expression_evaluator.cpp`、
`src/eraengine/GameProc/fork_em.cpp`、`src/eraengine/GameProc/load_passes.cpp`、
`test/example/ERB/42_ARRAY_SHAPE.ERB`、`test/example/ERB/66_UNDECLARED.ERB`、
`test/example/ERB/MAIN.ERB`、`test/run_example.sh`、`docs/engine-defects.md`。
本轮只按复审反馈完成交付文档，不重复运行已通过的功能验收；FL3.8、C# 参考树、
组35清单和 ERB 均未修改，也未做 GUI 或图形后端检查。
最终交付记录提交：本节所在中文提交「文档：完成未声明名字组66交付并明确装载验收边界」。


## WAIT-RESULT-67：等待完成只恢复执行，保留 RESULT

修复提交：本节所在的「修复等待恢复误清 RESULT 并同步 MOUSESKIP 语义」提交。

C# 证据：`emuera.em/Emuera/UI/Game/EmueraConsole.cs:661` 的 `ReadAnyKey`
只建立 `EnterKey` / `AnyKey` 请求，不写 `RESULT`；
`emuera.em/Emuera/Runtime/Script/Statements/Instraction.Child.cs:750` 的
`WAIT_Instruction`、`:768` 的 `WAITANYKEY_Instruction`、`:781` 的 `TWAIT_Instruction`
和 `:2662` 的 `AWAIT_Instruction` 同样没有结果赋值。该文件 `:225` 的
`PRINT_DATA_Instruction` 在 W 后缀处调用 `ReadAnyKey`，不会改写两个返回通道。

根因在修复前 `src/eraengine/GameView/console_backend.cpp:2130`：
`submitAnyKey()` 将恢复通知编码成 `inputSubmitted(0)`；
`src/eraengine/GameProc/system_state_machine.cpp:568–571` 的 `resume()`
无条件将这个占位值写入 `m_systemResult`、`setResult(0, value)` 和
`setSystemVariable("RESULT", 0, value)`。`awaitDelay()` 与 `waitTimedAnyKey()`
到点也调用 `resume(0)`，触发相同错误。

状态机现在记录本次等待是否为不产值的 `ReadAnyKey` / `Void`，恢复时只推进执行，
保留 `RESULT` 和 `systemResult`，并消费该标记，保证随后 `INPUT` 继续正常写结果。
`TINPUTS` / `TONEINPUTS` 超时原先先写 `RESULTS` 再调用 `resume(0)`，
现统一走 `resumeString(defaultValue)`，保留整数通道。既有 `PRINTDATA*W`
字符串哨兵继续要求 `RESULTS` 保持 `DATA_SENTINEL`，无需修改 PRINTDATA 的写值行为。

以下七条契约的期望值保持不变，从 `ASSERT_INTERACTION_XEQ` 转为严格的 `ASSERT_EQ`：

| 组 | 契约 | RESULT 期望 |
|---|---|---|
| 11 | `WAIT_PRESERVES_2468` | 2468 |
| 11 | `WAITANYKEY_PRESERVES_2468` | 2468 |
| 11 | `FORCEWAIT_PRESERVES_2468` | 2468 |
| 11 | `AWAIT_PRESERVES_2468` | 2468 |
| 23 | `PRINTDATADW_PRESERVES_9753` | 9753 |
| 23 | `PRINTDATAKW_PRESERVES_9753` | 9753 |
| 23 | `PRINTDATAW_PRESERVES_9753` | 9753 |

七条契约仍保留在 `interaction-contracts.tsv`，仅清空 xfail；登记门校验普通内联
具名断言的唯一性、组号和存在性，继续拒绝未登记的活动 XFAIL。
`test_input` 增加按键/超时两条恢复路径、RESULTS 通道、过期计时器以及下一次 INPUT 写值的回归断言。

同批修复 `MOUSESKIP_SET_1`：C# `Creator.Method.cs:2567` 的实现返回
`GlobalStatic.Console.MesSkip ? 1L : 0L`，C++ 的 skip provider 现让 MOUSESKIP
与 MESSKIP 共读 `mesSkip()`，删除“GUI 专属，恒 0”的错误假设。
上述八条活动缺陷登记删除；其余缺陷保持原有 C# 期望与 xfail。

验收：Debug 构建通过；组 11/23/17/9/0/35 均退出 0，CTest 76/76。
组35 的 ERB、ERH 与期望清单未改；683 条断言调用保持原样。
登记从 14 个 xfail 降为 6 个，未新增 xfail。七道门
`test_flow_guards --check`（17/17）、`gen_doc_sections --check`、
`gen_doc_examples --check`（组35运行通过）、`gen_doc_exceptions --check`、
`gen_doc_smoke --check`、`check_doc_smoke --check`、`gen_coverage --check`
均退出 0；`gen_known_defects --check` 双向校验 6/6，登记门回归测试 11/11。
完整日志在 `.goose/ralph/logs/`。首次 whitespace 检查发现普通隔离夹具的空尾列，
已用显式无缺失 API 标记修正，最终定向重验隔离输入、登记与 whitespace 门禁全部通过。MOUSESKIP 普通隔离夹具的 missing API 列以 `-`
表示无缺失 API，避免空列尾制表符触发 whitespace 门禁。


## RENDER-API-68：舞台历史与输入原语

原始五条交互契约为 HOTKEY_INIT_RETURNS_0、HOTKEY_SET_REINIT_RETURNS_0、
MOUSEB_PRIMITIVE_NO_HOVER_EMPTY、MOVETEXTBOX_RETURNS_1_PRESERVES_2468、
RESUMETEXTBOX_RETURNS_1_PRESERVES_2468。舞台还存在回看历史时整层被隐藏的结构缺陷。

前批实现 HOTKEY_STATE_INIT 和 HOTKEY_STATE 的状态数组、返回值与错误检查。
本批补齐 MOUSEB、MOVETEXTBOX、RESUMETEXTBOX 注册和求值，五条契约均改为普通
PASS 契约，删除三条剩余 known-defects.tsv 登记（不改期望）。
真实 hover 和原始鼠标注入共用命中状态；输入框已移入 Console 视口覆盖层，逻辑
矩形及回看暂存/回底应用/恢复状态由 ConsoleBackend 管理。
第3轮将舞台与历史合为 documentModel 发布快照，图片两层挂到 contentItem，
历史保留旧舞台图片；删除互斥页与 contentY 补偿。AsNeeded 滚动条拖动统一文档，
atYEnd 驱动输入框暂存/回底应用和 ISSKIP/MESSKIP 的回看闸门。
本批新增后端与 QML 覆盖/悬停回归断言，验收结果记录在 Ralph 工作摘要。
HOTKEY.ERB 独立解释器未移植，证据和实测引用情况见 render-input-api-design.md。


任务 Q 第2轮验收：Debug 构建通过；组11/15/16/17/63/0/35全部退出0，
组0渲染自检和组63表情保持绿，组35的683断言夹具未改。
五条原语契约均为PASS，双向登记余1/xfail1（独立的存读档取消缺陷）。
七道静态门、test_flow_guards 与登记回归全部通过。首轮CTest75/76，唯一
失败为新hover测试发现像素入口漏标Q_INVOKABLE，补标后构建及CTest76/76通过。
日志 `/tmp/emuera-q-iteration2/`。本批不代表舞台滚动文档重构完成。

任务Q第4轮：有界等待首行布局后仍复现失败，排除仅wait(1)不足的解释。
清屏空模型令ListView高度暂时为0，scrollToTail此时保留followPending，等待
插入/高度恢复后显式定位末行；短页回归保留首行存在/可见、atYEnd和精确
mapToItem位置，并增加行底等于画布底的断言。
唯一重验结果：`{"build": 0, "ctest": 8, "group11": 0, "group15": 0, "group16": 0, "group17": 0, "group63": 0, "group0": 0, "group35": 0, "gen_known_defects": 0, "test_flow_guards": 0, "gen_doc_sections": 0, "gen_doc_examples": 0, "gen_doc_exceptions": 0, "gen_doc_smoke": 0, "check_doc_smoke": 0, "gen_coverage": 0}`。仍未完成；日志：`/tmp/emuera-q-iteration4-retry/`。本轮不再测试，留待下一轮根据失败断言修复。

第5轮评审修复尝试未通过：扩大高度恢复条件后，QML仍为66通过/1失败；
再尝试空文档保留一行视口并在count变化时唤醒跟随后，仍失败于
`tst_console.qml:1534` 的首行委托创建。日志 `/tmp/emuera-q-iteration5-final/qml.log`。
这两次结果不足以确认零高度是根因，已撤回本轮未奏效的生产代码改动。
失败断言新增等待前的count、视口尺寸、topInset、contentHeight、contentY、
originY、atYEnd、followPending及visible快照，保留原有等待时限、可见性及精确
位置期望。该诊断增强尚未重跑；本轮两次测试额度已用尽。完整构建、CTest、
示例组和静态门未启动，不能沿用上一轮通过记录宣称完成。
下一轮应先取得新增诊断，核对ListView模型通知、布局范围与跟随请求的时序。

任务Q第6轮清屏修复：空快照改用 modelReset，同时释放前后缓冲；非空快照仍为
增量行/角色更新。清屏与短页重建同一布局周期内不再合并为 remove-all/insert，
避免继续使用旧长文档布局。未修改 QML 断言、时限或引入测试专用同步。
本轮构建通过，完整CTest中的 test_qml_console 已通过，原阻塞回归转绿；
完整验收结果如下。

第6轮最终验收（日志 `/tmp/emuera-q-iteration6/`）：

- `cmake --build build-debug -j8` 通过；`ctest --test-dir build-debug -j4 --output-on-failure` 为 76/76，QML 用例通过，清屏短页首行创建、可见、atYEnd 与精确贴底断言全部保留。
- 示例组 11/15/16/17/63/0/35 全部退出 0；组 0 渲染自检和组 63 表情自检均无可疑项。
- 组 35 生成夹具仍有 683 条 ASSERT 调用，未修改夹具；主进程输出 699 个 PASS 标记（含被调用辅助用例），另有隔离错误契约的 27 个 PASS。
- 五条契约 HOTKEY_INIT_RETURNS_0、HOTKEY_SET_REINIT_RETURNS_0、MOUSEB_PRIMITIVE_NO_HOVER_EMPTY、MOVETEXTBOX_RETURNS_1_PRESERVES_2468、RESUMETEXTBOX_RETURNS_1_PRESERVES_2468 均为 PASS；known-defects 双向校验通过（1 登记/1 xfail，为独立缺陷）。
- 七道静态门 test_flow_guards、gen_doc_sections、gen_doc_examples、gen_doc_exceptions、gen_doc_smoke、check_doc_smoke、gen_coverage 全部通过；均使用 --check。gen_doc_examples 内部独立组 35 验收也通过。

HOTKEY.ERB 独立解释器仍为明确记录的范围外缺口；本轮仅修改空快照通知与文档，未触及 WAIT 家族 RESULT 或 MOUSESKIP。
