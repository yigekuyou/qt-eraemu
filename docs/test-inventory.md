# 测试资产盘点（组35 自动化之后）

历史验收数据取自2026-11-09第11轮（build-debug，-Werror）；ERDNAME 修复 b72d956，GETNUMB / GETNUM 正向 ERD 查询修复 2ff9a67，合法标量与按 NO 排序的角色别名修复 fdb6636。真实 ERB 回归覆盖同步/异步装载、文件名与 NO 逆序重名、未知变量拒绝及 CSV/ERD 别名；组35无 FAIL/XPASS/XFAIL，当时known-defects/xfail 均为0（当前交互缺陷见文末），CTest 76/76（含三个哨兵）、组0及渲染自检、七道静态门全部通过；历史清单925条、带期望635条；任务B当前清单940条、带期望650条，重算命令在文末。

## 1 清单 `test/data/doc_smoke.tsv`

| 维度 | 数量 |
|---|---|
| 条目总数 | **940** |
| 按 kind | 函数 428（call 351 / skip 77）、命令 290（call 77 / skip 213）、变量及容器矩阵 178、语言特性 24、负向 error 18、warning 2 |
| 按 mode | call 650 / skip 290 |
| 带期望 | **650**（`int:` 464、`str:` 130、`same:` 36、`err:` 18、`warn:` 2；其中非诊断期望 630） |
| 预期失败（xfail） | **0**（组35实测无 FAIL / XPASS / XFAIL） |

- kind 语义：`func`/`cmd` = 文档示例；`var` = 变量赋值与获取矩阵；`error`/`warning` = 负向用例（断言"必须报错 + 消息要点"）；`language` = 语言特性。
- 期望值全部由生成器写成 `ASSERT_EQ`/`ASSERT_SEQ`，失败计入 `NONG`；负向用例进隔离夹具（独立目录 + 自带 ERH）。

## 2 执行侧

| 项目 | 数量 |
|---|---|
| 组35 ERB 中 `CALL ASSERT_*` 行 | 683 条（不含隔离负向夹具） |
| 示例 ERB 中 `CALL ASSERT_*` 行 | 1990 条（含组35） |
| CTest 用例 | 76（`build-debug`，全绿） |
| `run_example.sh` 可跑组 | 0–64（0 = 全量 + 渲染自检） |

## 3 文档生成链

| 项目 | 数量 |
|---|---|
| 含 `AUTO:BEGIN ret` 自动块的文档 | 526 篇 |
| 其中函数文档（返回值/结果段） | 250 篇 |
| 豁免表 `doc_examples.exceptions.tsv` | 669 条（带内容摘要，改动必须重新审核） |
| 已知缺陷登记 `known-defects.tsv` | 14 条交互契约；组35 xfail 仍为0（双向校验覆盖两个清单） |

## 4 覆盖率（`gen_coverage.py` 重算）

| 层 | 已断言 / 仅调用 / 跳过 | 合计 |
|---|---|---|
| Emuera 原版命令 | 4 / 139 / 58 | 201（另有 62 条未覆盖） |
| Emuera 原版式中函数 | 49 / 158 / 62 | 269（全覆盖） |
| EmueraEE 扩展命令 | 0 / 25 / 29 | 54（另 5 条未覆盖） |
| 语言特性 | 24 / 0 / 0 | 24 |

口径提醒：「仅调用」只证明不报错，不代表语义正确；清单中另有 635 条带期望的用例及 76 个 CTest。

## 5 测试钉住的引擎行为（本轮新增）

| 面 | 钉住的内容 |
|---|---|
| 变量存储 | 全局/私有 × 普通/CONST/DYNAMIC × 标量/1D/2D/3D × 字面量/变量/格式化名字，共 39 条；含负值、复合赋值、行列不互换、维度不错位、未写入读 0、大小写不敏感 |
| 角色变量 | BASE/MAXBASE/ABL/TALENT/EXP/MARK/PALAM/CFLAG/CSTR/NAME/CALLNAME + `CDFLAG:角色:第二维` |
| 名字解析 | CONST 数组按名访问、`@"…%i%…"` 格式化名字、`VARSIZE(名字)` |
| 诊断 | 未声明标识符、顶层 `#DIM`、CONST 赋值、下标越界、Str→Int 实参、ARRAYCOPY 类型/维数/只读目标/未定义名字（13 条 error + 2 条 warning） |
| 已修（本轮） | REF/REFBYNAME 命令解析期拒绝（#DIM 引用声明仍保留）；ARRAYCOPY 类型/维数诊断拆分；CONST 赋值只报一条 error |

## 6 缺陷修复验收

历史组35剩余 xfail 为0；当前任务B交互契约新增14条登记，见文末。VARSETEX、ARRAYMSORT、ARRAYMSORTEX 已按 C# 实现并转绿；
原37条登记全部移除，未替换为 skip。解析诊断严重度与重复错误也已修复。

完整 -Werror 构建、组35、组0、CTest 76/76及七道静态门全部通过。
三个回归哨兵均通过。当前结果覆盖此前各轮的未验证状态与历史基线。
日志：`.goose/ralph/logs/work9-*`。

## 7 重算命令

```bash
python3 test/gen_doc_smoke.py && python3 test/check_doc_smoke.py
python3 test/gen_known_defects.py --check
python3 test/gen_coverage.py
QT_QPA_PLATFORM=offscreen ctest --test-dir build-debug -j4
./test/run_example.sh 0
```

## 8 变量的「读 → 写 → 读 → 还原 → 再读」三段式

每个可写变量用例都自动带一个还原段（`<名字>_RESTORED`，期望 `same:<快照变量>`）：

```
VMTX_SNAP_I = VMTX_I1:3      ; ① 快照（读）
VMTX_I1:3 = 4242             ; ② 写
CVTMP = VMTX_I1:3            ; ③ 读回 → ASSERT 等于字面量
VMTX_I1:3 = VMTX_SNAP_I      ; ④ 还原
CVTMP = VMTX_I1:3            ; ⑤ 再读 → ASSERT 等于快照变量
```

- 断言 ③ 证明「写入生效」，断言 ⑤ 证明「可还原且读回等于原值」，两者合起来证明读写对称、
  不会把值写到别处（例如二维行列错位、三维维度错位都会让 ⑤ 失败）。
- 期望值 `same:<var>` 由静态门校验为 `ASSERT_EQ/SEQ(读回, <var>)`，不写死绝对值，
  所以用例对初始值不敏感；因为归还了原值，组35 连跑两次结果完全一致（已实测两次全绿）。
- 字符串变量走 `'=` 形式（裸 `=` 是原样文本赋值），快照变量按声明判定整/串类型，
  不靠赋值语句猜类型。

## 容器存储（DT / XML）的 API 表面与覆盖

按 HEAD 实测统计（`src/eraengine` 内置注册 vs `test/data/doc_smoke.tsv` vs 组35 存储矩阵）：

| 项 | 数量 | 说明 |
|---|---|---|
| 引擎内置 `DT_*` | 22 | 与 C# 注册 21 条一一对应，另有 `DT_COLUMN_OPTIONS`：非 C# 标准函数，语义以引擎为准；它是语句，设置列默认值供后续新增行使用，矩阵断言读回 23 |
| 引擎内置 `XML_*` | 18 | 与 C# 注册完全一致，**无缺失** |
| 公共文档条目 `DT_*` 的执行状态 | 20 条 skip（19 函数、1 命令），2 条 call | `DT_FROMXML`、`DT_TOXML` 均断言 `int:37`；不包括下方 `VST_` 矩阵 |
| 公共文档条目 `XML_*` 的执行状态 | 18 条全是「仅调用」 | 只证明不报错，不断言结果；不包括下方 `VST_` 矩阵 |
| 组35 存储矩阵实际驱动 | DT 22 条 / XML 18 条 | 见 `gen_doc_smoke.py` 的 `STORE_CASES`，用例带释放清理 |

### 矩阵已驱动且通过（可作为模板）

`DT_CREATE` `DT_EXIST` `DT_RELEASE` `DT_ROW_ADD` `DT_ROW_LENGTH`
`DT_COLUMN_ADD` `DT_COLUMN_REMOVE` `XML_DOCUMENT` `XML_EXIST` `XML_RELEASE`

### 已更正的用例与已修行为（见 engine-defects.md E6–E9）

| 函数 | 引擎实际 | C# 应然 |
|---|---|---|
| `DT_CELL_SET` / `DT_CELL_GET` | **已通过**（需 `DT_COLUMN_ADD(name, col, "int32")` 带列类型） | 写返回 1、读回 4242 |
| `XML_SET` / `XML_GET` | **已通过**（文档用下标 `0`，文本走出参 `XML_GET(idx, xpath, refstr, 1)`） | 写返回 1、读回 `v0` |
| `DT_COLUMN_EXIST` | 返回列序号 → **已修为布尔 1/0**（`311d947`） | 布尔 1/0 |

### 完全没进矩阵的

无。本轮将清单中剩余 DT/XML 容器函数加入组35断言矩阵；覆盖项以 `VST_` 前缀隔离文档用例名称，避免与旧清单行冲突。

## 交互 skip 的 43 条去向（任务B）

清单仍为 call 650 / skip 290：本次把交互场景放在所属手写组，未把 skip 改成组35内联调用，组35断言基线不得减少。原来没有覆盖依据的「需要玩家交互；无法在无交互环境判定」由43条降为0；其中41条改成具名组覆盖，2条明确为伪名。41条仍保留「需要玩家交互」分类，表示组35不内联执行，并不表示缺少自动化输入。14条契约暂登记 XFAIL（7条隔离契约、7条组内值断言）；缺失实现不冒充已通过。

| 条目 | 去向类别 | 组 | 断言名 | 位置 |
|---|---|---|---|---|
| FLOWINPUTS | 已有强断言 | 15 | FLOWINPUTS(…) 恒返回 0 | test/example/ERB/15_MOUSE.ERB:83 |
| GETKEY | 已有强断言 | 11 | GETKEY_IDLE_0 | test/example/ERB/11_INPUT.ERB:111 |
| GETKEYTRIGGERED | 已有强断言 | 11 | GETKEYTRIGGERED_IDLE_0 | test/example/ERB/11_INPUT.ERB:113 |
| HOTKEY_STATE | 新增（登记 XFAIL） | 11 | HOTKEY_SET_REINIT_RETURNS_0 | test/interaction/11/HOTKEY_SET_REINIT_RETURNS_0.ERB:9 |
| HOTKEY_STATE_INIT | 新增（登记 XFAIL） | 11 | HOTKEY_INIT_RETURNS_0 | test/interaction/11/HOTKEY_INIT_RETURNS_0.ERB:7 |
| MESSKIP | 已有强断言 | 17 | SKIPLOG 1 -> MESSKIP() = 1 | test/example/ERB/17_ENV.ERB:63 |
| MOUSEB | 新增（登记 XFAIL） | 15 | MOUSEB_PRIMITIVE_NO_HOVER_EMPTY | test/interaction/15/MOUSEB_PRIMITIVE_NO_HOVER_EMPTY.ERB:46 |
| MOUSESKIP | 新增（登记 XFAIL） | 17 | MOUSESKIP_SET_1 | test/interaction/17/MOUSESKIP_SET_1.ERB:9 |
| MOUSEX | 已有强断言 | 11 | MOUSEX_IDLE_0 | test/example/ERB/11_INPUT.ERB:115 |
| MOUSEY | 已有强断言 | 11 | MOUSEY_IDLE_0 | test/example/ERB/11_INPUT.ERB:117 |
| MOVETEXTBOX | 新增（登记 XFAIL） | 16 | MOVETEXTBOX_RETURNS_1_PRESERVES_2468 | test/interaction/16/MOVETEXTBOX_RETURNS_1_PRESERVES_2468.ERB:9 |
| RESUMETEXTBOX | 新增（登记 XFAIL） | 16 | RESUMETEXTBOX_RETURNS_1_PRESERVES_2468 | test/interaction/16/RESUMETEXTBOX_RETURNS_1_PRESERVES_2468.ERB:9 |
| AWAIT | 升级后值断言（含登记 XFAIL） | 11 | AWAIT_PRESERVES_2468 | test/example/ERB/11_INPUT.ERB:91 |
| BINPUT | 已有强断言 | 15 | BINPUT 7：无按钮 -> RESULT = 缺省 7 | test/example/ERB/15_MOUSE.ERB:60 |
| BINPUTS | 已有强断言 | 15 | BINPUTS：无按钮 -> RESULTS = 缺省串 | test/example/ERB/15_MOUSE.ERB:63 |
| BREAKBUTTON | 升级后值断言 | 12 | BREAKBUTTON_PRESERVES_8642 | test/example/ERB/12_DESTRUCTIVE.ERB:73 |
| CLEARLINE | 已有强断言 | 16 | CLEARLINE 2 删掉 2 行 | test/example/ERB/16_DISPLAY.ERB:23 |
| CLEARTEXTBOX | 升级后值断言 | 16 | CLEARTEXTBOX_PRESERVES_1357 | test/example/ERB/16_DISPLAY.ERB:32 |
| FLOWINPUT | 已有强断言 | 15 | FLOWINPUT(…) 恒返回 0 | test/example/ERB/15_MOUSE.ERB:81 |
| FORCEWAIT | 升级后值断言（含登记 XFAIL） | 11 | FORCEWAIT_PRESERVES_2468 | test/example/ERB/11_INPUT.ERB:71 |
| INPUT | 升级后值断言 | 11 | INPUT_INJECTED_42 | test/example/ERB/11_INPUT.ERB:11 |
| INPUTANY | 已有强断言 | 15 | INPUTANY 整数分支 -> RESULT = 1 | test/example/ERB/15_MOUSE.ERB:69 |
| INPUTMOUSEKEY | 已有强断言 | 15 | INPUTMOUSEKEY 收到注入 RESULT:0=1 | test/example/ERB/15_MOUSE.ERB:46 |
| INPUTS | 升级后值断言 | 11 | INPUTS_INJECTED_INPUT_TEXT | test/example/ERB/11_INPUT.ERB:16 |
| LOADGAME | 升级后值断言（含登记 XFAIL） | 9 | LOADGAME_CANCEL_100_RESUMES | test/interaction/9/SAVEGAME_LOADGAME_CANCEL_100.ERB:9 |
| OCLEARLINE | 伪名（哨兵留痕） | 16 | OCLEARLINE_PSEUDONAME_PRESERVES_1357 | test/example/ERB/16_DISPLAY.ERB:42 |
| ONEBINPUT | 新增 | 15 | ONEBINPUT_CLICKED_9 | test/example/ERB/15_MOUSE.ERB:97 |
| ONEBINPUTS | 新增 | 15 | ONEBINPUTS_CLICKED_Z | test/example/ERB/15_MOUSE.ERB:101 |
| ONEINPUT | 升级后值断言 | 11 | ONEINPUT_INJECTED_7 | test/example/ERB/11_INPUT.ERB:20 |
| ONEINPUTS | 升级后值断言 | 11 | ONEINPUTS_INJECTED_A | test/example/ERB/11_INPUT.ERB:25 |
| PRINTDATADW | 新增（含登记 XFAIL） | 23 | PRINTDATADW_SINGLE_INDEX_0 | test/example/ERB/23_PRINTDATA.ERB:65 |
| PRINTDATAKW | 新增（含登记 XFAIL） | 23 | PRINTDATAKW_SINGLE_INDEX_0 | test/example/ERB/23_PRINTDATA.ERB:79 |
| PRINTDATAW | 升级后值断言（含登记 XFAIL） | 23 | PRINTDATAW_SINGLE_INDEX_0 | test/example/ERB/23_PRINTDATA.ERB:93 |
| REUSELASTLINE | 升级后值断言 | 2 | REUSELASTLINE_PRESERVES_LINECOUNT | test/example/ERB/02_PRINT.ERB:122 |
| SAVEGAME | 升级后值断言（含登记 XFAIL） | 9 | SAVEGAME_CANCEL_100_RESUMES | test/interaction/9/SAVEGAME_LOADGAME_CANCEL_100.ERB:7 |
| TINPUT | 升级后值断言 | 11 | TINPUT_TIMEOUT_NEG1 | test/example/ERB/11_INPUT.ERB:96 |
| TINPUTAWAIT | 伪名（哨兵留痕） | 15 | TINPUTAWAIT_PSEUDONAME_PRESERVES_1357 | test/example/ERB/15_MOUSE.ERB:121 |
| TINPUTS | 升级后值断言 | 11 | TINPUTS_TIMEOUT_DEFVAL | test/example/ERB/11_INPUT.ERB:100 |
| TONEINPUT | 升级后值断言 | 11 | TONEINPUT_TIMEOUT_NEG1 | test/example/ERB/11_INPUT.ERB:103 |
| TONEINPUTS | 升级后值断言 | 11 | TONEINPUTS_TIMEOUT_D | test/example/ERB/11_INPUT.ERB:107 |
| TWAIT | 升级后值断言 | 11 | TWAIT_ZERO_PRESERVES_2468 | test/example/ERB/11_INPUT.ERB:81 |
| WAIT | 升级后值断言（含登记 XFAIL） | 11 | WAIT_PRESERVES_2468 | test/example/ERB/11_INPUT.ERB:51, test/example/ERB/11_INPUT.ERB:71, test/example/ERB/11_INPUT.ERB:91 |
| WAITANYKEY | 升级后值断言（含登记 XFAIL） | 11 | WAITANYKEY_PRESERVES_2468 | test/example/ERB/11_INPUT.ERB:61 |

### C# 依据和可观察边界

- `emuera.em/Emuera/Runtime/Script/Statements/Instraction.Child.cs:1046` 的新版 `TINPUT_Instruction` 已注释旧版单字符缺省归一化；本轮 `TONEINPUT 50, -1` 期望 -1。`ONEINPUT` 的 `IntValue` 期望数字7，不把字符“7”解释成字符码。
- `HOTKEY_STATE_INIT` 分配零初始化的私有数组，`HOTKEY_STATE` 是写接口，二者返回0；C# 没有 ERB getter。组11隔离契约测初始化、写入、再次初始化和再次写入的返回值；私有数组清零本身仍属于宿主不可观察状态，不声称已读回验证。
- `MOUSEB` 返回悬停按钮的文本，不是原始鼠标键号。`k` 注入只交付五槽、不设置悬停；组15据 C# `MouseButtonMethod:6838` 断言空串，鼠标键仍由 `INPUTMOUSEKEY` 的槽断言验证。
- `MOVETEXTBOX` / `RESUMETEXTBOX` 是式中函数，返回1、修改宿主控件位置；C# 没有位置 getter。组16隔离契约同时断言返回1及 RESULT/RESULTS 不变，不声称已验证像素位置。`RESUMETEXTBOX` 的三个参数仍按 C# 注册签名传入。
- `MOUSESKIP` 与 `MESSKIP` 按 C# `MesSkipMethod:2544` 读取同一状态，置位后应为1；C++目前恒0，保留正确期望并登记 XFAIL。
- `PRINTDATADW` 的 D 表示使用默认文字色，K 表示 `ConvertStringType` 字符转换，W 表示换行并等待。组23使用唯一候选断言索引0和两个返回通道不变；无头测试不验证颜色及宿主字体转换效果。

隔离夹具保存在 `test/interaction/<组>/`，由 `run_example.sh <组>` 一起执行；`interaction-contracts.tsv` 与 `known-defects.tsv` 双向登记。未知API只接受精确的同名缺失函数诊断，设置错误、崩溃和超时不能算 XFAIL；XPASS 阻止通过，要求人工移除两边登记。存读档菜单在组9的 SHOP 环境分别注入100取消并断言恢复执行，不再把未执行的恒真语句当作覆盖。

本轮首次实测新增发现：WAIT / WAITANYKEY / FORCEWAIT / AWAIT 恢复把 RESULT 清零；PRINTDATADW / PRINTDATAKW / PRINTDATAW 同样清零。组内 `ASSERT_INTERACTION_XEQ` 保留 C# 期望，只对实测错误值0发出 XFAIL，其他错误值发 FAIL，符合期望发 XPASS 并失败。7条与隔离夹具共用双向缺陷登记。CLEARTEXTBOX 是发送宿主输入控件清空请求；无头测试没有连接该控件，故改用 RESULT/RESULTS 哨兵契约，不把 GETTEXTBOX 缓存误当成 GUI 输入控件。

### 评审修正与验收记录

本轮修正 MOUSEB 隔离夹具的输入消费顺序：直接从 SYSTEM_TITLE 进入 INPUTMOUSEKEY，只注入 `k 1 10 10 1 0`。读 MOUSEB 前快照并断言五槽为 1、10、10、1、0；runner 要求五条 PASS 齐全，注入失败不能归入已知缺陷。

inline XFAIL 门禁独立扫描实际调用，与 @inline 登记严格核对名称和组号，拒绝重复及缺少原因。负向回归包含同时删除 WAIT_PRESERVES_2468 的两张 TSV 登记、错组、重复调用、重复登记，以及鼠标设置失败被已知缺陷掩盖的情形。

2026-11-10 修正后统一验收全部通过：组11、15、16、17、23、59、60、0、35、9退出码均为0（含已登记XFAIL）；CTest：`100% tests passed out of 76`；组35保留683条 `CALL ASSERT_*`。七道门 `gen_doc_smoke --check`、`check_doc_smoke --check`、`gen_doc_sections --check`、`gen_doc_examples --check`、`gen_doc_exceptions --check`、`gen_coverage --check`、`gen_known_defects --check` 全通过；`git diff --check` 通过。日志位于 `.goose/ralph/logs/b3-*`。

`python3 test/test_interaction_registry.py -v` 的9项负向回归通过：同时删除 WAIT 两张登记后，门禁因实际调用未登记返回1；错组、重复调用、重复契约、空xfail原因也均被拒绝。鼠标注入缺失、错误及其他设置失败均返回FAIL，只有五槽验证成功后的已知缺陷才允许XFAIL。组15的真实引擎运行通过该五槽前置门禁，随后 MOUSEB 缺失实现按登记分类为XFAIL。
