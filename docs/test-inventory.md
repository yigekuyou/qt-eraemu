# 测试资产盘点（组35 自动化之后）

数据取自2026-11-09第11轮完整验收（build-debug，-Werror）；ERDNAME 修复 b72d956，GETNUMB / GETNUM 正向 ERD 查询修复 2ff9a67，合法标量与按 NO 排序的角色别名修复 fdb6636。真实 ERB 回归覆盖同步/异步装载、文件名与 NO 逆序重名、未知变量拒绝及 CSV/ERD 别名；组35无 FAIL/XPASS/XFAIL，known-defects/xfail 均为0，CTest 76/76（含三个哨兵）、组0及渲染自检、七道静态门全部通过；清单925条、带期望635条不变，重算命令在文末。

## 1 清单 `test/data/doc_smoke.tsv`

| 维度 | 数量 |
|---|---|
| 条目总数 | **925** |
| 按 kind | 函数 419（call 342 / skip 77）、命令 290（call 77 / skip 213）、变量及容器矩阵 172、语言特性 24、负向 error 18、warning 2 |
| 按 mode | call 635 / skip 290 |
| 带期望 | **635**（`int:` 453、`str:` 126、`same:` 36、`err:` 18、`warn:` 2；其中非诊断期望 615） |
| 预期失败（xfail） | **0**（组35实测无 FAIL / XPASS / XFAIL） |

- kind 语义：`func`/`cmd` = 文档示例；`var` = 变量赋值与获取矩阵；`error`/`warning` = 负向用例（断言"必须报错 + 消息要点"）；`language` = 语言特性。
- 期望值全部由生成器写成 `ASSERT_EQ`/`ASSERT_SEQ`，失败计入 `NONG`；负向用例进隔离夹具（独立目录 + 自带 ERH）。

## 2 执行侧

| 项目 | 数量 |
|---|---|
| 组35 ERB 中 `CALL ASSERT_*` 行 | 668 条（不含隔离负向夹具） |
| 示例 ERB 中 `CALL ASSERT_*` 行 | 1990 条（含组35） |
| CTest 用例 | 76（`build-debug`，全绿） |
| `run_example.sh` 可跑组 | 0–64（0 = 全量 + 渲染自检） |

## 3 文档生成链

| 项目 | 数量 |
|---|---|
| 含 `AUTO:BEGIN ret` 自动块的文档 | 526 篇 |
| 其中函数文档（返回值/结果段） | 250 篇 |
| 豁免表 `doc_examples.exceptions.tsv` | 669 条（带内容摘要，改动必须重新审核） |
| 已知缺陷登记 `known-defects.tsv` | 0 条（--check 实测与清单 xfail 一一对应） |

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

剩余 xfail 为0。VARSETEX、ARRAYMSORT、ARRAYMSORTEX 已按 C# 实现并转绿；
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
