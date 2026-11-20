# test/example_ext —— 扩展场景目录

[`test/example`](../example/README.md) 覆盖「ERB 语言 + 内置命令」；本目录只覆盖**引擎扩展**，
结构照 `test/example` 抄：`MAIN.ERB` 是菜单 + 断言辅助，`NN_*.ERB` 一个场景一个文件，
场景入口固定 `EXAMPLE_EXT_SCENE_NN`。

```bash
# 全部场景（无人值守；菜单 [0] = 顺序跑完 1..6）
build/src/eraengine/test_cli "$PWD/test/example_ext" --script 0 --frames 0 --no-stderr-debug

# 单场景
build/src/eraengine/test_cli "$PWD/test/example_ext" --script 3 --frames 0 --no-stderr-debug

# 闸门（场景 + tsv xfail 结算 + 逐名文档）：test_unified 的子任务 example_ext
./build/src/eraengine/test_unified --only example_ext
# 或者跑整个统一入口
ctest --test-dir build -R '^test_unified$' --output-on-failure

# 手工等价命令
python3 test/example_ext/check_ext_commands.py --cli build/src/eraengine/test_cli
```

> `test_cli` 要求**绝对路径**（相对路径按 exe 所在目录解析），所以上面用 `$PWD`。

## 场景与覆盖

| 场景 | 文件 | 覆盖 | 状态 |
|---:|---|---|---|
| 1 | `01_EXT_SAVE.ERB` | EE 存档系 `CHKVARDATA` `CHKGLOBALDATA` `FIND_VARDATA`；变量名读写 `EXISTVAR` `SETVAR` `GETVAR` `GETVARS`；`EXISTFILE` | 真实现 |
| 2 | `02_EXT_RUNTIME.ERB` | EE 运行能力 `EXISTFUNCTION` `GETDOINGFUNCTION` `GETDISPLAYLINE` `GETMEMORYUSAGE` `CLEARMEMORY` `GETTEXTBOX` `SETTEXTBOX` `SKIPLOG` | 真实现 |
| 3 | `03_EXT_MAP.ERB` | FORK `MAP_*`：生命周期、读写、`MAP_GETKEYS` 三形态、`MAP_TOXML`/`MAP_FROMXML` 往返 | 真实现 |
| 4 | `04_EXT_XML_DT.ERB` | FORK `XML_*`（文档/命中计数/写入/追加/释放）与 `DT_*`（建表、行列、`DT_SELECT`、`DT_TOXML`） | 真实现（`XML_GET` 取值面缺，见下） |
| 5 | `05_EXT_ENUM.ERB` | FORK `ENUMFUNC*/ENUMVAR*/ENUMMACRO*` 三动作 + `ENUMFILES` | 真实现 |
| 6 | `06_ERATW_COMMANDS.ERB` | **清单**：`/tmp/logs/eratw-sub-modding` 里用到的、本移植不认的 32 个扩展名，按真实写法各调一次 | 未实现 → `[XFAIL]` |

场景 1–5 共 109 条断言，场景 0 跑完打印 `断言条数 TEST_ASSERT_COUNT` 与
`★ 全部断言通过（ALL PASS）★`；场景 6 没有断言（它只负责把名字调到引擎面前）。

## 命令清单：先收集，再 xfail

清单不是手抄的，是 `test_cli` 自己报出来的：

```bash
python3 test/example_ext/collect_commands.py \
    --cli build/src/eraengine/test_cli \
    --game /tmp/logs/eratw-sub-modding \
    --out test/example_ext/ext_commands.tsv
```

收集口径是装载诊断的三类（都意味着「这个名字引擎不认」）：

| 诊断 | 含义 | 进表方式 |
|---|---|---|
| `未识别的指令: NAME` | 指令形态，名字不在指令表 | `kind=cmd` |
| `未定义的函数 NAME` | 式中函数形态，名字不在函数表 | `kind=func` |
| `无法解析的行: NAME` | 裸写、连表达式都拼不出来 | `kind=bare`，`in_scene=0` |

`ext_commands.tsv` 列：`name / kind / hits(命中行数) / first_site(首次出现) /
in_scene(1=场景里调得动) / status(xfail: 原因 | ok) / note`。
重跑只刷新 `hits` 与 `first_site`，`status` 与 `note` 保留手写内容。

结算在 `check_ext_commands.py`（也就是 `test_unified --only example_ext` 干的事）：

- `status=xfail` 且 `in_scene=1` → 本局装载期**必须**报出这个名字，打 `[XFAIL] NAME`；
  报不出来 = 已经实现 → 打 `[XPASS]` 并**判失败**，提示把 `status` 改成 `ok`；
- `status=xfail` 且 `in_scene=0` → 打 `[SKIP]`（脚本里调不到，见表里的 `note`）；
- `status=ok` → 装载期不许再报；
- 装载期冒出的名字不在表里 → 判失败（说明场景里多写了一条，或收集脚本没跑过）。

当前结算：**32 个名字 → xfail 27、只登记 5、已实现 0；逐名文档 33 篇**。

## 逐名文档：`ext_{命令|式中函数}_{名称}.md`

每个 tsv 名字一篇（`kind=cmd+func` 的 `GETSOUNDORBGMINFO` 两篇），文件名按
`ext_命令_<NAME>.md` / `ext_式中函数_<NAME>.md`；`kind=bare` 归「命令」。
结构照 `test/data/commands|functions` 的篇目（类别 / 签名 / 文档来源 / 语义 / 用法 /
源码实现 / 备注），另加两行机器可读字段：

```markdown
- **形态**：命令 | 式中函数
- **登记**：kind=cmd hits=12 first_site=ERB/...:89 in_scene=1 status=xfail
```

- 语义**不编**：这些名字在四棵 C# 参考树里都没有实现（`BITMAP_CACHE_ENABLE` 例外，
  它指向 `test/data/functions/BITMAP_CACHE_ENABLE.md`），能写的只有
  `test/data/扩展/` 的登记、作者 changelog 与真实调用点；没有依据的地方标「推定」。
- 「用法」不是一句话：**最短调用 + 至少一段实际上下文**（初始化链、游标行循环、
  开关配对、帧循环等），全部摘自真实目录并注明 `文件:行`；生成器强制每篇都有上下文示例
  （缺了直接拒绝生成）。
- 文档由 `gen_ext_docs.py` 从 tsv 渲染（计数/首见不手抄）：

```bash
python3 test/example_ext/gen_ext_docs.py          # 写出 33 篇
python3 test/example_ext/gen_ext_docs.py --check  # 只核对是否与 tsv 同步
```

- `check_ext_commands.py` 把文档当**夹具**核对：每行 tsv 都要有对应形态的文档、
  不许有孤儿文档、`# name` 与「登记」行逐字段等于 tsv、四个必需章节都在；
  另外 `in_scene=1` 的名字必须在场景 6 的非注释行里出现，`in_scene=0` 的不许出现。
  文档漂了、场景少调一条、或 tsv 改了没重渲染，`--only example_ext` 都会红。

`in_scene=0` 的 5 个为什么调不动（不是「降级」，是这一行发不出诊断）：

| 名字 | 原因 |
|---|---|
| `TEXT_BGC_OFF`、`ENABLE_INPUT_MACRO`、`DISABLE_INPUT_MACRO` | 真实目录里是**裸写无实参**，装载期报的是 `无法解析的行`，写进场景会让脚本停在那一行 |
| `ModelSet`、`Chat` | 缺的是 `CALLSHARP` 的**方法调用语法**（名字本身有桩），写 `CALLSHARP ModelSet("x")` 会在运行期抛「未定义的函数」 |

## 三条写法约束（踩过的坑）

1. **字符串变量的 `=` 是字面量赋值**，求值必须用 `'=`：
   `EXT_S2 = MAP_TOXML(X)` 会把 `MAP_TOXML(X)` 这行**原文**写进变量；
   `EXT_S2 '= MAP_TOXML(X)` 才是调用。
2. **`RESULT` 会被下一次 `CALL` 的返回值覆盖**。要断言函数写进 `RESULT:0` 的东西
   （`MAP_GETKEYS` 形式 2、`DT_SELECT` 的命中数），先抓进普通变量再 `CALL ASSERT_EQ`。
3. **未定义的式中函数只能裸写**。`NAME(0)` 这种语句形态在装载期整行作废、直接跳过，
   还能留下「未识别的指令」诊断；写进 `X = NAME(0)` 或 `%NAME(0)%` 则会在运行期抛错、
   把脚本打断（所以场景 6 的函数一律裸写）。

另外别在 `.ERB` 里起引擎已有的变量名（`N`、`R`、`PS` 之类会报「变量名已被用作」）。

## 与 test/example 的关系

| | `test/example` | `test/example_ext` |
|---|---|---|
| 场景数 | 32（`test/example_groups.tsv` 登记） | 6（菜单顺序即编号，无 tsv） |
| 驱动 | `test_unified` 的 `scenes` 子任务，逐场景输入 `i N` | `test_unified` 的 `example_ext` 子任务 → `check_ext_commands.py`，输入一次 `0` |
| CSV | 完整角色/常量夹具 | 只有 `GameBase.csv` + `_default.config` |
| 装载期诊断 | 3 条登记在案（`CLEAR` / `TRYCCJUMP` 相关） | 27 条 `[XFAIL]`（场景 6 的清单，逐条对照 tsv） |
| 逐名文档 | 无（语义在 `test/data/{commands,functions}/`） | 33 篇 `ext_{命令|式中函数}_{名称}.md`，由 tsv 渲染并当夹具核对 |
| 断言口径 | `ASSERT_EQ`/`ASSERT_SEQ`/`ASSERT_TRUE` + `TEST_SUMMARY` | 同 |

扩展**语义**的出处是 [`test/data/扩展/`](../data/扩展/)（`空位.md` 排优先级、
`变化的命令与表达式.md` 分差异类、`test_cli筛查.md` 记实测）；本目录提供**能跑的断言**、
**会过期的 xfail 清单**，以及每个未实现名字的**逐篇登记**（`ext_*` 文档）。