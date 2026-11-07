#!/usr/bin/env bash
# ---------------------------------------------------------------------------
# run_example.sh —— 运行 test/example（era 全函数覆盖示例）
#
# 用法：
#   ./test/run_example.sh          # 运行 MAIN.ERB 的 CASE 0 自动测试路径
#   ./test/run_example.sh 5        # 只运行第 5 组
#   ./test/run_example.sh 12       # 破坏性组（BEGIN TITLE，会回到标题画面）
#   ./test/run_example.sh 13       # 破坏性组（THROW，预期「执行出错」）
#   ./test/run_example.sh 15       # 鼠标组（INPUTMOUSEKEY：k 注入 + 超时两条路径）
#   ./test/run_example.sh 18       # 破坏性组（RESTART + EE 破坏系：QUIT 族真实现）
#   ./test/run_example.sh 19       # 破坏性组（DOTRAIN，预期「执行出错」）
#   ./test/run_example.sh 36       # QUIT_AND_RESTART（重启请求·结构性判据）
#   ./test/run_example.sh 37       # FORCE_QUIT_AND_RESTART（立即重启·结构性判据）
#   ./test/run_example.sh 20       # RESTART 菜单复刻（eraTW NEWGAME_CUSTOM 回归）
#   ./test/run_example.sh 21       # GOTO $标签 函数作用域（eraTW COMMON @CHOICE 回归）
#   ./test/run_example.sh 23       # PRINTDATA/DATAFORM/ENDDATA（eraTW TW_TIPS 复现·特征化）
#   ./test/run_example.sh 24       # CSV 名表与 STR 变量（ecd/docs 规范：Str.csv 值 / StrName.csv 名）
#   ./test/run_example.sh 25       # RESULTS 下标/#FUNCTIONS 返回值/裸文本赋值（eraTW OPTION_SETTING 回归）
#   ./test/run_example.sh 26       # 自然结束不清 RESULT/裸 RETURNF 空串（eraTW 農家設定选地主回归）
#   ./test/run_example.sh 27       # 文档语义·表达式/字面量/声明（ecd/docs + ERH 宏/REF/参数初始值）
#   ./test/run_example.sh 28       # 文档语义·SELECTCASE/循环/EE 与 eraTW 惯用法
#   ./test/run_example.sh 29       # 破坏性组（BEGIN FIRST：@EVENTFIRST #PRI/#LATER/#SINGLE/#ONLY 流）
#   ./test/run_example.sh 30       # 音频·图片（用命令随机生成素材：G* 图像命令 + EE 音频命令）
#   ./test/run_example.sh 31       # GETCONFIG/GETCONFIGS（emuera.config 取值白名单/类型/默认）
#   ./test/run_example.sh 32       # 通用图像处理（G/SPRITE/CBG + 真实图像文件 webp：GDRAWSPRITE 落点/覆盖、libwebp）
#   ./test/run_example.sh 33       # END 是变量（#DIM END）不是指令（eraTW 角色移動 死循环回归）
#   ./test/run_example.sh 38       # EE 库 COLUMN_LIB（手写 CALL 用例；COLUMN* 是
#                                  #   EmueraEE 附带的 ERB 库而非引擎命令，无注入输入）
#   ./test/run_example.sh 39       # EM/Emuera.NET fork 族（MAP_/ENUM*/XML_/DT_ 手写断言）
#   ./test/run_example.sh 40       # LOADDATA 往返（清空调用栈，加载钩子中断言）
#   ./test/run_example.sh 16       # CLEARLINE 逻辑行计数与边界回归
#   ./test/run_example.sh 59       # 输入分派变量结构（深目录树；需注入 b 左右中键+修饰）
#   ./test/run_example.sh 60       # 输入交付契约（只观察 C#；需注入 b/c：按钮/空白）
#   ./test/run_example.sh 61       # 入室整链（点相邻房间 → 移动 → 入室事件；无注入输入）
#   ./test/run_example.sh 62       # ERB 加载顺序（同名函数的赢家按装载序，不是路径名字典序）
#   ./test/run_example.sh 63       # 表情切换（情绪分档 -> 部件选择 + 字典覆盖；无注入输入）
#   ./test/run_example.sh 64       # 声明作用域 / StrForm 未声明名（含负向 loader 夹具）
#
# 注意：组 59 的脚本序列与 FLOW/INPUT/TREE/ROOT.ERB 的 B1..B9 一一对应，
#       改顺序必须两边同时改（每个 CALL IN_FLOW_USERCOM 消耗一条注入）。
#       组 60 同理，4 条注入对应 FLOW/INPUT/ORACLE 的四个探针。
# 依赖：test_cli 可执行文件，按以下顺序解析
#       $EMIERA_TEST_CLI / $ERA_TEST_CLI（直接指定文件）
#       $ERA_BUILD_DIR/src/eraengine/test_cli（指定构建目录）
#       仓库内 build/src/eraengine/test_cli（默认）
#       例：ERA_BUILD_DIR=/tmp/build/Local_PC-Test ./test/run_example.sh 0
# 退出码：0 = 全部断言通过且渲染自检无异常；非 0 = 有 FAIL / 渲染可疑项
#
# 自动路径中的 PRINTDATAW 和组11等等待指令由 --script 注入输入。
# 单独运行组11或组14时也必须提供相应输入，不能只传菜单编号。
# ---------------------------------------------------------------------------
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
GAME="$ROOT/test/example"

# CLI 解析顺序（都可覆盖，方便对任意构建目录跑同一套示例）：
#   1. 环境变量 EMIERA_TEST_CLI / ERA_TEST_CLI —— 显式指定可执行文件
#   2. 环境变量 ERA_BUILD_DIR —— 指定构建目录，取其中的 src/eraengine/test_cli
#   3. 仓库内 build/src/eraengine/test_cli（默认，历史路径）
# 例：ERA_BUILD_DIR=/tmp/build/Local_PC-Test ./test/run_example.sh 0
if [ -n "${EMIERA_TEST_CLI:-}" ]; then
    CLI="$EMIERA_TEST_CLI"
elif [ -n "${ERA_TEST_CLI:-}" ]; then
    CLI="$ERA_TEST_CLI"
elif [ -n "${ERA_BUILD_DIR:-}" ]; then
    CLI="$ERA_BUILD_DIR/src/eraengine/test_cli"
else
    CLI="$ROOT/build/src/eraengine/test_cli"
fi

if [ ! -x "$CLI" ]; then
    echo "test_cli 不存在：$CLI"
    echo "先执行：cmake --build <build目录> --target test_cli"
    echo "或指定：ERA_BUILD_DIR=/tmp/build/Local_PC-Test $0 ${1:-0}"
    exit 1
fi

SELECTION="${1:-0}"
if [ "$SELECTION" = "0" ]; then
    # 全部自动：菜单选 0，随后 14 个填充值供「输入族」消费
    SCRIPT="0,0,0,0,0,0,0,0,0,0,0,0,0,0,0"
elif [ "$SELECTION" = "11" ]; then
    SCRIPT="11,7,s 输入文本,1,s A,7,s B,1,s C,0,0,0,0"
elif [ "$SELECTION" = "14" ]; then
    # PRINTDATAW 显示后等待一次按键。
    SCRIPT="14,0"
elif [ "$SELECTION" = "15" ]; then
    # 鼠标组先用 b 点击文本按钮，再由 INPUTMOUSEKEY(0) 吃注入（type=1 左键）；
    # 之后 EE 输入族依次消费整数 1 和字符串；最后 INPUTMOUSEKEY(50) 走超时。
    SCRIPT="15,b,k 1 10 10 1 0,1,s 任意文本"
elif [ "$SELECTION" = "20" ]; then
    # RESTART 菜单复刻组：菜单选 20，随后按 @CUSTOM_TERMINAL_REPLICA 的
    # INPUT/INPUTS 序列喂入（0 命中 CASE 0 TO 999 是本次回归的关键）：
    # 改名(0 + s 名字) -> RESTART -> 子菜单(2000 + 9999 返回) -> RESTART -> 完了(9999)
    SCRIPT="20,0,s TW名字,2000,9999,9999"
elif [ "$SELECTION" = "21" ]; then
    # GOTO 标签作用域组：菜单选 21，@CHOICE_REPLICA 先喂 3（越界 ->
    # CASEELSE 惩罚 -> GOTO 回本函数 $INPUT_LOOP），再喂 1（合法 -> 返回 1）
    SCRIPT="21,3,1"
elif [ "$SELECTION" = "35" ]; then
    # 文档语义冒烟组：按 data/doc_smoke.tsv 第 6 列的注入序列喂入
    # （数值 / `s 字符串` / `k` 鼠标；顺序=清单执行顺序，勿随意改动）
    SCRIPT="35,0,0,s A,0,7,7,k 1 10 10 1 0,s 冒烟名字,0,s A,7,s a,0,0,0,7,s abc,7,s q,0,0,0,0"
elif [ "$SELECTION" = "16" ]; then
    SCRIPT="16"
    FRAMES=0
elif [ "$SELECTION" = "59" ]; then
    # 输入分派组：9 条注入依次对应 ROOT.ERB 的 B1..B9
    #   B1 左键 4000 / B2 右键 4000 / B3 中键+Ctrl / B4 中键
    #   B5 中键+Shift / B6 左键+Shift / B7 键盘 151000 / B8 键盘 4000 / B9 背景 _
    SCRIPT="59,b,b 2,b 3 ctrl,b 3,b 3 shift,b 1 shift,s 151000,s 4000,s _"
elif [ "$SELECTION" = "60" ]; then
    # 只观察 C# 的输入交付探针：4 条注入依次对应 PROBE.ERB 的四个探针
    #   探针1 b 3 ctrl 中键+Ctrl 点按钮 / 探针2 b 1 左键点按钮（无修饰）
    #   探针3 c 1      左键点空白（C# 分支B）/ 探针4 b 1 INPUT 整数等待
    SCRIPT="60,b 3 ctrl,b 1,c 1,b 1"
elif [ "$SELECTION" = "64" ]; then
    # 正向声明断言；负向 loader 夹具由 C++ 合同测试锁定并在验收日志中实测。
    SCRIPT="64"
elif [ "$SELECTION" = "22" ]; then
    # MAP 绘制复现组（eraTW DRAW_MAP 逐字符热路径）：无输入;
    # 帧预算放宽到 0（不限）保证 21 张图画完并出汇总。
    # 计时：time ./test/run_example.sh 22（单张耗时突增即性能回归）
    SCRIPT="22"
    FRAMES=0
else
    SCRIPT="$SELECTION"
fi
FRAMES="${FRAMES:-400}"

# --check：渲染自检（未展开的 %..%/{..}、漏按钮等）发现可疑即退出码 2
OUT="$("$CLI" "$GAME" --script "$SCRIPT" --check --frames "$FRAMES" 2>&1)"
STATUS=$?
printf '%s\n' "$OUT"

# 组64的负向夹具真实走目录加载器，验证顶层声明提示和 StrForm 未声明错误。
NEGATIVE_OK=1
if [ "$SELECTION" = "64" ]; then
    NEGATIVE_GAME="$(mktemp -d "${TMPDIR:-/tmp}/emuera-decl.XXXXXX")"
    trap 'rm -rf "$NEGATIVE_GAME"' EXIT
    mkdir -p "$NEGATIVE_GAME/CSV" "$NEGATIVE_GAME/ERB"
    printf '; minimal CSV directory for declaration diagnostics\n' > "$NEGATIVE_GAME/CSV/_default.config"
    printf '%s\n' '#DIMS ROOTSTR, 5' '@SYSTEM_TITLE' 'PRINTFORMW [%ROOTSTR + "x"%]' 'QUIT' > "$NEGATIVE_GAME/ERB/T.ERB"
    NEGATIVE_OUT="$("$CLI" "$NEGATIVE_GAME" --script "0" --frames 1 2>&1)"
    printf '%s\n' "$NEGATIVE_OUT"
    if ! printf '%s' "$NEGATIVE_OUT" | grep -q 'T.ERB:1:1.*ROOTSTR.*\.ERH.*@函数'; then NEGATIVE_OK=0; fi
    if ! printf '%s' "$NEGATIVE_OUT" | grep -q '\[parse error\].*T.ERB:3:1.*变量 ROOTSTR 未声明'; then NEGATIVE_OK=0; fi
fi

# 断言失败不会体现在退出码里（--check 只管渲染），这里显式检查汇总行
if printf '%s' "$OUT" | grep -q "全部断言通过"; then
    ASSERT_OK=1
else
    ASSERT_OK=0
fi
if printf '%s' "$OUT" | grep -q "\[FAIL\]"; then
    ASSERT_OK=0
fi

# QUIT_AND_RESTART / FORCE_QUIT_AND_RESTART（组 36/37）：这两条是**终止类**命令，
# 不打印断言汇总 —— 判据是结构性的：
#   ① 出现宿主受理重启的标记（[restart] 脚本请求重启）；
#   ② 命令之后的行（★不应出现★）没有被打印；
#   ③ 重启后标题菜单重新出现（标记之后再次出现"请输入编号"）——
#      说明 reload() + runSystem() 真的把游戏重新驱动起来了。
if [ "$SELECTION" = "36" ] || [ "$SELECTION" = "37" ]; then
    ASSERT_OK=0
    if printf '%s' "$OUT" | grep -q "\[restart\] 脚本请求重启" \
       && ! printf '%s' "$OUT" | grep -q "★不应出现在这里★" \
       && printf '%s' "$OUT" | awk '/\[restart\] 脚本请求重启/{f=1} f&&/请输入编号/{ok=1} END{exit ok?0:1}'; then
        ASSERT_OK=1
    fi
fi

echo
if [ $STATUS -eq 0 ] && [ "$ASSERT_OK" = "1" ] && [ "$NEGATIVE_OK" = "1" ]; then
    echo "== run_example：通过（渲染自检 + 全部断言）=="
    exit 0
fi
echo "== run_example：失败（渲染退出码 $STATUS，断言通过=$ASSERT_OK）=="
exit 1
