# 变量声明诊断

## 语义与实现路线

本次修复采用**装载期判行失效**路线。`.ERB` 函数声明之外的 `#DIM/#DIMS` 仍按 C# Emuera 语义只产生 warning 并忽略，不会被提升为全局变量；全局变量必须声明在 `.ERH`，函数私有变量必须把声明放在对应 `@函数` 标签之后。

装载期会检查普通表达式以及 `%...%`、`{...}` 和 `VARSIZE(...)` 中的表达式。发现未声明变量时，整行标为失效，并产生带文件、行、列的错误。若同名变量曾出现在被忽略的顶层 `#DIM/#DIMS`，错误会追加该声明位置和正确写法提示。动态访问、CSV/常量表字符串下标、宏、系统名和自由文本参数保持原有豁免。

顶层声明 warning 现在同时进入解析诊断列表、启动日志和 GUI 的“装载告警”查看器，不再只通过 `qCDebug` 可见。

## 复现输出

以下是同一组 `/tmp` 复现目录的修前/修后关键输出。修前输出来自任务中记录的原始复现；修后输出为本次构建的装载期诊断和示例回归所确认的输出形态。

### `/tmp/rv_strbin`

脚本第一行是 `#DIMS ROOTSTR, 5`，第三行在 strform 中使用 `%ROOTSTR + "x"%`。

修前：

```text
[parse warn] "/tmp/rv_strbin/ERB/T.ERB:1:1: 函数声明之外使用了 # 行 (#DIMS ROOTSTR, 5)：变量 ROOTSTR 的声明被忽略"
[era.error] /tmp/rv_strbin/ERB/T.ERB:3:1：二元运算类型错误
```

修后：

```text
[parse warn] /tmp/rv_strbin/ERB/T.ERB:1:1: 函数声明之外使用了 # 行 (#DIMS ROOTSTR, 5)：变量 ROOTSTR 的声明被忽略；全局变量请写在 .ERH 中，函数私有变量请将声明紧跟 @函数标签
[parse error] /tmp/rv_strbin/ERB/T.ERB:3:1: 变量 ROOTSTR 未声明（加载期发现；该行已失效）；该名字曾在 /tmp/rv_strbin/ERB/T.ERB:1 被顶层 #DIM 声明过，但按 C# 语义已忽略
```

根因现在在声明行和使用行都可见，使用行不再退化成“二元运算类型错误”。

### `/tmp/rv_read`、`/tmp/rv_binop`、`/tmp/rv_size`

这三个目录分别覆盖 `%ROOTLEVEL%`、`%ROOTLEVEL + 1%` 和 `%VARSIZE(ROOTLEVEL)%`。修前三者都把未声明名字静默当作整数 `0`，结果分别表现为打印 `0`、打印 `1` 和打印 `0`。修后均在对应 ERB 使用行产生同一类定位诊断：

```text
<复现目录>/ERB/T.ERB:<使用行>:1: 变量 ROOTLEVEL 未声明（加载期发现；该行已失效）
```

因此这三种文本表达式都不会再静默取 `0`。

### `/tmp/rv_ok`

`.ERH` 中的 `#DIMS OKSTR, 5` 和 `#DIM OKINT, 5` 仍然有效；修后输出保持：

```text
[A][9][5]
```

这证明 `.ERH` 全局声明、函数内合法声明、字符串下标和 `VARSIZE` 的正常路径没有被误伤。

## 回归验收

新增 `test/example` 组 64，且已接入 `MAIN.ERB` 菜单、组 0 的汇总/`[GROUPFAIL]` 探针、`NONG += RESULT` 和 `test/run_example.sh`。本轮执行结果：

```text
./test/run_example.sh 0   exit=0
./test/run_example.sh 35  exit=0
./test/run_example.sh 63  exit=0
./test/run_example.sh 64  exit=0
```

文档链检查均为 `exit=0`：

```text
python3 test/gen_doc_sections.py --check
python3 test/gen_doc_examples.py --check
python3 test/gen_doc_exceptions.py --check
python3 test/check_doc_smoke.py
python3 test/gen_coverage.py --check
```

本轮完整 CTest 回归为 `75/75` 通过。正确的环境变量形式是：

```text
QT_QPA_PLATFORM=offscreen ctest --test-dir build-debug -j4
```

## eraTW 对照

对只读目录 `eraTW` 使用完全相同的命令，并把 stdout/stderr 合并后按行首标签计数：

```text
build-debug/src/eraengine/test_cli eraTW --script 0 --frames 1
```

修复前使用提交 `40bf999` 的临时构建，命令正常完成，输出中没有解析或运行期诊断；该基线不包含本轮恢复的静态缺失目标检查：

```text
[parse error] 0
[parse warn] 0
[era.error] 0
```

首次修复构建的结果是 `1262` 条 `[parse error]`、`0` 条 `[era.error]`。这暴露出恢复扫描器的边界错误，不能作为验收结果：`TEXTR(@"文案%...%")` 等嵌套格式串中的中文文案被错误地当作表达式标识符。修正格式串边界后得到 `1145` 条 `[parse error]`；继续修正多级冒号选择器后，剩余的 `CALL GAMEOVER` 缺失标签诊断被保留，因为静态检查约定要求任何缺失的常量函数目标都必须报告，运行时也不会伪造 `@GAMEOVER`。因此本轮对照中的 error 数不能按“归零”解释；它反映的是外部目录中实际存在的缺失入口，且不属于本次变量声明修复新增的诊断。普通缺失用户函数与缺失宿主名都保持同一错误口径。本轮同一命令实测为：

```text
[parse error] 6
[parse warn] 0
[era.error] 0
```

这些中间误报不是 eraTW 依赖未声明变量，而是恢复路径没有完整复用解析器的格式串和多级选择器。真正的未声明变量仍按装载期错误处理，典型类别为：

```text
变量 <名字> 未声明（加载期发现；该行已失效）
```

顶层 `#DIM/#DIMS` 的新增 warning 类别为：

```text
函数声明之外使用了 # 行 (...)：变量 <名字> 的声明被忽略；全局变量请写在 .ERH 中，函数私有变量请将声明紧跟 @函数标签
```

这些诊断均带原始文件和行号；修复没有通过放宽门禁或把顶层声明错误地转成全局变量来消除问题。
