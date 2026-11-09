# 测试资产盘点（组35 自动化之后）

数据取自 HEAD 工作区实测；重算命令在文末。

## 1 清单 `test/data/doc_smoke.tsv`

| 维度 | 数量 |
|---|---|
| 条目总数 | **725** |
| 按 kind | 函数 319（call 267 / skip 52）、命令 288（call 183 / skip 105）、变量矩阵 80（44 条读写 + 36 条还原）、语言特性 24、负向 error 13、warning 2 |
| 按 mode | call 528 / skip 157 |
| 带期望 | **193**（`int:` 125、`str:` 53、`err:` 13、`warn:` 2、`same:` 26） |
| 预期失败（xfail） | **5** |

- kind 语义：`func`/`cmd` = 文档示例；`var` = 变量赋值与获取矩阵；`error`/`warning` = 负向用例（断言"必须报错 + 消息要点"）；`language` = 语言特性。
- 期望值全部由生成器写成 `ASSERT_EQ`/`ASSERT_SEQ`，失败计入 `NONG`；负向用例进隔离夹具（独立目录 + 自带 ERH）。

## 2 执行侧

| 项目 | 数量 |
|---|---|
| 组35 生成断言 | 219 条（含 15 条负向/告警、26 条还原断言） |
| 示例 ERB 手写断言（`CALL ASSERT_*`） | 1411 条 |
| CTest 用例 | 76（`build-debug`，全绿） |
| `run_example.sh` 可跑组 | 0–64（0 = 全量 + 渲染自检） |

## 3 文档生成链

| 项目 | 数量 |
|---|---|
| 含 `AUTO:BEGIN ret` 自动块的文档 | 526 篇 |
| 其中函数文档（返回值/结果段） | 250 篇 |
| 豁免表 `doc_examples.exceptions.tsv` | 669 条（带内容摘要，改动必须重新审核） |
| 已知缺陷登记 `known-defects.tsv` | 5 条（与 xfail 双向一致） |

## 4 覆盖率（`gen_coverage.py` 重算）

| 层 | 已断言 / 仅调用 / 跳过 | 合计 |
|---|---|---|
| Emuera 原版命令 | 4 / 139 / 58 | 201（另有 62 条未覆盖） |
| Emuera 原版式中函数 | 47 / 158 / 64 | 269（全覆盖） |
| EmueraEE 扩展命令 | 0 / 25 / 29 | 54（另 5 条未覆盖） |
| 语言特性 | 24 / 0 / 0 | 24 |

口径提醒：「仅调用」只证明不报错，不代表语义正确；真正钉住语义的是 193 条带期望断言 + 76 个 CTest。

## 5 测试钉住的引擎行为（本轮新增）

| 面 | 钉住的内容 |
|---|---|
| 变量存储 | 全局/私有 × 普通/CONST/DYNAMIC × 标量/1D/2D/3D × 字面量/变量/格式化名字，共 39 条；含负值、复合赋值、行列不互换、维度不错位、未写入读 0、大小写不敏感 |
| 角色变量 | BASE/MAXBASE/ABL/TALENT/EXP/MARK/PALAM/CFLAG/CSTR/NAME/CALLNAME + `CDFLAG:角色:第二维` |
| 名字解析 | CONST 数组按名访问、`@"…%i%…"` 格式化名字、`VARSIZE(名字)` |
| 诊断 | 未声明标识符、顶层 `#DIM`、CONST 赋值、下标越界、Str→Int 实参、ARRAYCOPY 类型/维数/只读目标/未定义名字（13 条 error + 2 条 warning） |
| 已修（本轮） | REFBYNAME 按名绑定与写回；ARRAYCOPY 类型/维数诊断拆分；CONST 赋值只报一条 error |

## 6 仍存在的 5 条 xfail

| 用例 | 现状 | 结论 |
|---|---|---|
| `UNDECLARED_STRFORM_X` / `UNDECLARED_EXPR_X` | 引擎报 `变量 X 未声明（加载期发现）`，C# 是求值时 `未定義の識別符` | 语义等价（都中止），仅时机+文案差异 |
| `STR_TO_INT_ARG_X` | `ABS 第 1 个参数需要整型表达式，实得 Str`，C# 是 `引数の型が違います` | 仅文案差异 |
| `ARRAYCOPY_CONST_TARGET_X` | `不支持角色数组或只读目标：X`，C# 是 `…是一个只读变量` | 仅文案差异 |
| `ARRAYCOPY_UNDEFINED_X` | 引擎自带诊断，C# 静态参数检查消息不同 | 仅文案差异 |

即：**没有遗留的语义缺口**，剩下的都是消息文本。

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
| 引擎内置 `DT_*` | 22 | 与 C# 注册 21 条一一对应，另多出 `DT_COLUMN_OPTIONS`（引擎侧扩展） |
| 引擎内置 `XML_*` | 18 | 与 C# 注册完全一致，**无缺失** |
| 清单里 `DT_*` 的执行状态 | **22 条全是 skip** | 文档写了语义，但清单里一条都不执行 |
| 清单里 `XML_*` 的执行状态 | 18 条全是「仅调用」 | 只证明不报错，不断言结果 |
| 组35 存储矩阵实际驱动 | DT 11 条 / XML 5 条 | 见 `gen_doc_smoke.py` 的 `STORE_CASES`，每条都带还原段 |

### 矩阵已驱动且通过（可作为模板）

`DT_CREATE` `DT_EXIST` `DT_RELEASE` `DT_ROW_ADD` `DT_ROW_LENGTH`
`DT_COLUMN_ADD` `DT_COLUMN_REMOVE` `XML_DOCUMENT` `XML_EXIST` `XML_RELEASE`

### 矩阵已驱动但引擎不达标（xfail，见 engine-defects.md E6–E9）

| 函数 | 引擎实际 | C# 应然 |
|---|---|---|
| `DT_CELL_SET` / `DT_CELL_GET` | **已通过**（需 `DT_COLUMN_ADD(name, col, "int32")` 带列类型） | 写返回 1、读回 4242 |
| `XML_SET` / `XML_GET` | **已通过**（文档用下标 `0`，文本走出参 `XML_GET(idx, xpath, refstr, 1)`） | 写返回 1、读回 `v0` |
| `DT_COLUMN_EXIST` | 返回列序号 → **已修为布尔 1/0**（`311d947`） | 布尔 1/0 |

### 完全没进矩阵的（下一批候选）

`DT_CELL_GETS` `DT_CELL_ISNULL` `DT_CLEAR` `DT_COLUMN_LENGTH` `DT_COLUMN_NAMES`
`DT_COLUMN_OPTIONS` `DT_FROMXML` `DT_TOXML` `DT_NOCASE` `DT_ROW_REMOVE` `DT_ROW_SET` `DT_SELECT`
`XML_ADDATTRIBUTE(_BYNAME)` `XML_ADDNODE(_BYNAME)` `XML_GET_BYNAME` `XML_REMOVEATTRIBUTE(_BYNAME)`
`XML_REMOVENODE(_BYNAME)` `XML_REPLACE(_BYNAME)` `XML_SET_BYNAME` `XML_TOSTR`

> 这些的语义都能用同一套三段式覆盖：先建一个已知表/文档，写、读、还原，再读。
> 但它们多数**依赖更深的 API 才能验证**（如 `DT_SELECT` 需要先有行与列、`XML_TOSTR` 需要读回整棵树），
> 建议在 E6/E7 修好后按依赖顺序批量补，避免用 xfail 掩盖「其实没测到」。
