#!/usr/bin/env bash
# 30个公开主题：run_example.sh [0|1..30]；--all 运行全部主题。
# 精确复现旧场景：run_example.sh --case 74（旧编号>30的裸参数兼容，文档统一用--case）。
# --list 列出主题及合并关系；--check-groups 静态检查覆盖与菜单。
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
GAME="$ROOT/test/example"

case "${1:-0}" in
    --case)
        if [ "$#" -ne 2 ]; then echo "用法：$0 --case <旧场景编号>" >&2; exit 2; fi
        SELECTION="$2"
        python3 "$ROOT/test/example_groups.py" --validate-case "$SELECTION" || exit 2
        ;;
    *)
        exec python3 "$ROOT/test/example_groups.py" "$@"
        ;;
esac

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
    echo "或指定：ERA_BUILD_DIR=/tmp/build/Local_PC-Test $0 --case $SELECTION"
    exit 1
fi

ISOLATED_GAME=""
NEGATIVE_GAME=""
trap 'rm -rf "$ISOLATED_GAME" "$NEGATIVE_GAME"' EXIT
RUN_GAME="$GAME"
if [ "$SELECTION" = "35" ] || [ "$SELECTION" = "0" ] || [ "$SELECTION" = "9" ] || [ "$SELECTION" = "40" ] || [ "$SELECTION" = "58" ] || [ "$SELECTION" = "68" ] || [ "$SELECTION" = "32" ] || [ "$SELECTION" = "74" ]; then
    # Save/global/image round trips write inside sav/; execute against a
    # disposable full copy so existing saves and generated image files in the
    # shared fixture cannot be changed.
    ISOLATED_GAME="$(mktemp -d "${TMPDIR:-/tmp}/emuera-example-case.XXXXXX")"
    cp -a "$GAME/." "$ISOLATED_GAME/" || exit 1
    RUN_GAME="$ISOLATED_GAME"
fi
if [ "$SELECTION" = "40" ]; then
    # User-defined SAVEDATA (including private strings) requires binary saves.
    printf '\nSystemSaveInBinary:YES\nセーブデータをバイナリ形式で保存する:YES\n' >> "$RUN_GAME/emuera.config"
fi
if [ "$SELECTION" = "74" ]; then
    # 实机 eraAkumaMaid 的显示配置：PRINTC 每格 28 列、一行 4 格。
    # _default.config 是 25/3，必须由 emuera.config 覆盖（组74 断言配置与
    # PRINTCLENGTH()/PRINTCPERLINE() 一致，并要求每格真的按 28 排）。
    # 实机窗口 1100px / 字号 18 = 122 列；夹具默认 760px 只有 84 列，
    # 放不下 4×28，会把「配置本身放不下」和「PRINTC 排错宽度」混在一起。
    printf '\nPRINTCの文字数:28\nPRINTCを並べる数:4\nウィンドウ幅:1100\n' >> "$RUN_GAME/emuera.config"
fi
if [ "$SELECTION" = "0" ]; then
    # 全部自动：菜单选 0，随后 14 个填充值供「输入族」消费
    SCRIPT="0,0,0,0,0,0,0,0,0,0,0,0,0,0,0"
elif [ "$SELECTION" = "70" ]; then
    SCRIPT="70,b,b,b,166,440"
elif [ "$SELECTION" = "74" ]; then
    # 单格按钮b、纯文本b落空后c、最后折行按钮b
    SCRIPT="74,b,b,c,b"
elif [ "$SELECTION" = "69" ]; then
    SCRIPT="69,b,b,b"
elif [ "$SELECTION" = "68" ]; then
    # Named commands 0..165 consume slots; display slot 17 dispatches real ID 17.
    SCRIPT="68,17"
elif [ "$SELECTION" = "11" ]; then
    # 11_INPUT.ERB：注入1 INPUT=42，2 INPUTS，3 ONEINPUT=7，4 ONEINPUTS=A；
    # 5..8 四个限时输入的成功路径；9..11 WAIT/WAITANYKEY/FORCEWAIT。
    # TWAIT 0立即返回、不消费注入；之后只有计时器。
    # 最后 AWAIT 和四个超时用例没有任何排队输入。
    SCRIPT="11,42,s INPUT_TEXT,7,s A,43,s TIMED_TEXT,8,s B,0,0,0"
elif [ "$SELECTION" = "14" ]; then
    # PRINTDATAW 显示后等待一次按键。
    SCRIPT="14,0"
elif [ "$SELECTION" = "15" ]; then
    # 鼠标组先用 b 点击文本按钮，再由 INPUTMOUSEKEY(0) 吃注入（type=1 左键）；
    # 之后 EE 输入族依次消费整数 1 和字符串；最后 INPUTMOUSEKEY(50) 走超时。
    # 15_MOUSE.ERB 注入1..4为原有路径，5/6点击 ONEBINPUT/9 与 ONEBINPUTS/Z。
    SCRIPT="15,b,k 1 10 10 1 0,1,s 任意文本,b,b"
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
    # 文档语义冒烟组：交互公共行已显式 skip；仅 PRINTDATADW、
    # PRINTDATAKW、PRINTDATAW 的显示片段各消费一次回车（按 TSV 顺序）。
    SCRIPT="35,0,0,0"
elif [ "$SELECTION" = "23" ]; then
    # 23_PRINTDATA.ERB：注入1 PRINTDATADW，2 PRINTDATAKW，3 PRINTDATAW。
    SCRIPT="23,0,0,0"
elif [ "$SELECTION" = "16" ]; then
    SCRIPT="16"
    FRAMES=0
elif [ "$SELECTION" = "59" ]; then
    # 输入分派组：9 条注入依次对应 ROOT.ERB 的 B1..B9
    #   B1 左键 4000 / B2 右键 4000 / B3 中键+Ctrl / B4 中键
    #   B5 中键+Shift / B6 左键+Shift / B7 键盘 151000 / B8 键盘 4000 / B9 背景 _
    SCRIPT="59,b,b 2,b 3 ctrl,b 3,b 3 shift,b 1 shift,s 151000,s 4000,s _"
elif [ "$SELECTION" = "60" ]; then
    # 只观察 C# 的输入交付探针：七条注入对应 PROBE.ERB 的六个探针
    #   探针1 b 3 ctrl 中键+Ctrl 点按钮 / 探针2 b 1 左键点按钮（无修饰）
    #   探针3 c 1      左键点空白（C# 分支B）/ 探针4 b 1 INPUT 整数等待
    #   探针5 b 1      PRINTPLAINFORM 的方括号不成按钮（应点到 [ 4]）
    #   探针6 b 1,c 1  整行纯文本没有按钮（b 点空，c 点空白交空串）
    SCRIPT="60,b 3 ctrl,b 1,c 1,b 1,b 1,b 1,c 1"
elif [ "$SELECTION" = "66" ]; then
    SCRIPT="66"
elif [ "$SELECTION" = "65" ]; then
    SCRIPT="65"
elif [ "$SELECTION" = "64" ]; then
    # 正向声明断言；负向 loader 夹具由 C++ 合同测试锁定并在验收日志中实测。
    SCRIPT="64"
elif [ "$SELECTION" = "22" ]; then
    # MAP 绘制复现组（eraTW DRAW_MAP 逐字符热路径）：无输入;
    # 帧预算放宽到 0（不限）保证 21 张图画完并出汇总。
    # 计时：time ./test/run_example.sh --case 22（单张耗时突增即性能回归）
    SCRIPT="22"
    FRAMES=0
else
    SCRIPT="$SELECTION"
fi
SCRIPT="-2,$SCRIPT"
FRAMES="${FRAMES:-400}"

# --check：渲染自检（未展开的 %..%/{..}、漏按钮等）发现可疑即退出码 2
ISOLATED_CONTRACT_RESULTS=""
if [ "$SELECTION" = "35" ]; then
    ISOLATED_CONTRACT_RESULTS="$(python3 "$ROOT/test/run_doc_isolated.py" "$CLI" "$RUN_GAME")" || exit 1
fi
OUT="$("$CLI" "$RUN_GAME" --script "$SCRIPT" --check --frames "$FRAMES" 2>&1)"
STATUS=$?
if [ -n "$ISOLATED_CONTRACT_RESULTS" ]; then
    OUT="${OUT}
${ISOLATED_CONTRACT_RESULTS}"
fi
OUT="$(printf '%s\n' "$OUT" | sed 's/^[[:space:]]*//')"
# Group 65 retains the task's byte/character-length mismatch as a registered
# expected failure. Require both its FAIL and XFAIL markers; XPASS still fails.
if [ "$SELECTION" = "65" ] || [ "$SELECTION" = "0" ]; then
    if printf '%s\n' "$OUT" | grep -q '^\[XFAIL\] LITERAL_WIDE_LEN$' \
       && printf '%s\n' "$OUT" | grep -q '^\[FAIL\] LITERAL_WIDE_LEN[[:space:]]*:'; then
        OUT="$(printf '%s\n' "$OUT" | sed '/^\[FAIL\] LITERAL_WIDE_LEN[[:space:]]*:/d')"
    fi
fi
printf '%s\n' "$OUT"

# 组64的负向夹具真实走目录加载器，验证顶层声明提示和 StrForm 未声明错误。
NEGATIVE_OK=1
if [ "$SELECTION" = "64" ]; then
    NEGATIVE_GAME="$(mktemp -d "${TMPDIR:-/tmp}/emuera-decl.XXXXXX")"
    mkdir -p "$NEGATIVE_GAME/CSV" "$NEGATIVE_GAME/ERB"
    printf '; minimal CSV directory for declaration diagnostics\n' > "$NEGATIVE_GAME/CSV/_default.config"
    printf '%s\n' '#DIMS ROOTSTR, 5' '@SYSTEM_TITLE' 'PRINTFORMW [%ROOTSTR + "x"%]' 'QUIT' > "$NEGATIVE_GAME/ERB/T.ERB"
    NEGATIVE_OUT="$("$CLI" "$NEGATIVE_GAME" --script "0" --frames 1 2>&1)"
    printf '%s\n' "$NEGATIVE_OUT"
    if ! printf '%s' "$NEGATIVE_OUT" | grep -q 'T.ERB:1:1.*ROOTSTR.*\.ERH.*@函数'; then NEGATIVE_OK=0; fi
    if ! printf '%s' "$NEGATIVE_OUT" | grep -q '\[parse error\].*T.ERB:3:1.*变量 ROOTSTR 未声明'; then NEGATIVE_OK=0; fi
fi

# 组66：真正的未声明名；X/S 是 C# 系统变量，PRINTL 是原文。
if [ "$SELECTION" = "66" ] || [ "$SELECTION" = "0" ]; then
    NEGATIVE_GAME="$(mktemp -d "${TMPDIR:-/tmp}/emuera-undeclared.XXXXXX")"
    mkdir -p "$NEGATIVE_GAME/CSV" "$NEGATIVE_GAME/ERB"
    printf '; minimal CSV directory for undeclared diagnostics\n' > "$NEGATIVE_GAME/CSV/_default.config"
    for UNDECL_KIND in INT STR INDEX TOPLEVEL SYSTEM_STR VARSIZE_LITERAL VARSIZE_DYNAMIC VARSIZE_FOR VARSIZE_PRIVATE_OTHER GETVAR GETVARS LITERAL; do
        EXPECT_LINE=5
        EXPECT_TEXT='未定义标识符'
        EXPECT_PHASE='\[parse error\]'
        case "$UNDECL_KIND" in
            INT) UNDECL_LINE='UDECL66 = 1' ;;
            STR) UNDECL_LINE='UDECL66 = "ab"' ;;
            INDEX) UNDECL_LINE='PRINTV UDECL66:0' ;;
            TOPLEVEL) UNDECL_LINE='UDECL66 = 1'; EXPECT_LINE=6 ;;
            SYSTEM_STR) UNDECL_LINE='S = "ab"'; EXPECT_TEXT='类型为 Int' ;;
            VARSIZE_LITERAL) UNDECL_LINE='PRINTV VARSIZE("UDECL66")'; EXPECT_TEXT='VARSIZE：第1个参数("UDECL66")不是变量名'; EXPECT_PHASE='\[era.error\] 表达式 '; EXPECT_LINE=6 ;;
            VARSIZE_DYNAMIC) UNDECL_LINE='PRINTV VARSIZE(UNDECL_NAME66)'; EXPECT_TEXT='VARSIZE：第1个参数("UDECL66")不是变量名'; EXPECT_PHASE='\[era.error\] 表达式 '; EXPECT_LINE=8 ;;
            VARSIZE_FOR) UNDECL_LINE='FOR LOCAL, 0, VARSIZE("UDECL66")'; EXPECT_TEXT='VARSIZE：第1个参数("UDECL66")不是变量名'; EXPECT_PHASE='\[era.error\] 表达式 '; EXPECT_LINE=6 ;;
            VARSIZE_PRIVATE_OTHER) UNDECL_LINE='FOR LOCAL, 0, VARSIZE("UDECL66")'; EXPECT_TEXT='VARSIZE：第1个参数("UDECL66")不是变量名'; EXPECT_PHASE='\[era.error\] 表达式 '; EXPECT_LINE=6 ;;
            GETVAR) UNDECL_LINE='PRINTV GETVAR("UDECL66:0")'; EXPECT_TEXT='未声明的变量名"UDECL66"'; EXPECT_PHASE='\[era.error\] 表达式 ' ;;
            GETVARS) UNDECL_LINE='PRINTS GETVARS("UDECL66:0")'; EXPECT_TEXT='未声明的变量名"UDECL66"'; EXPECT_PHASE='\[era.error\] 表达式 ' ;;
            LITERAL) UNDECL_LINE='PRINTL VARSIZE("UDECL66")' ;;
        esac
        {
            if [ "$UNDECL_KIND" = TOPLEVEL ]; then printf '%s\n' '#DIM UDECL66'; fi
            printf '%s\n' '@SYSTEM_TITLE' 'CALL F66' 'QUIT' '@F66'
            if [ "$UNDECL_KIND" = VARSIZE_DYNAMIC ]; then
                printf '%s\n' '#DIMS UNDECL_NAME66' "UNDECL_NAME66 '= \"UDECL66\""
            fi
            case "$UNDECL_KIND" in VARSIZE_*) printf '%s\n' 'PRINTL 66_VARSIZE_ENTERED' ;; esac
            printf '%s\n' "$UNDECL_LINE"
            case "$UNDECL_KIND" in VARSIZE_FOR|VARSIZE_PRIVATE_OTHER) printf '%s\n' 'NEXT' ;; esac
            case "$UNDECL_KIND" in VARSIZE_*) printf '%s\n' 'PRINTL 66_VARSIZE_RETURNED' ;; esac
            if [ "$UNDECL_KIND" = LITERAL ]; then
                printf '%s\n' 'PRINTL UDECL66:0' 'X = 1' 'PRINTL X' 'PRINTV X' 'PRINTL'
            fi
            printf '%s\n' 'RETURN'
            if [ "$UNDECL_KIND" = VARSIZE_PRIVATE_OTHER ]; then
                printf '%s\n' '@OTHER66' '#DIM UDECL66, 3' 'RETURN'
            fi
        } > "$NEGATIVE_GAME/ERB/T.ERB"
        NEGATIVE_OUT="$("$CLI" "$NEGATIVE_GAME" --script "0" --frames 1 2>&1)"
        printf '%s\n' "$NEGATIVE_OUT"
        UNDECL_OK=1
        if [ "$UNDECL_KIND" = LITERAL ]; then
            for LITERAL_TEXT in 'VARSIZE("UDECL66")' 'UDECL66:0' 'X' '1'; do
                if ! printf '%s\n' "$NEGATIVE_OUT" | grep -Fxq "$LITERAL_TEXT"; then UNDECL_OK=0; fi
            done
            if printf '%s' "$NEGATIVE_OUT" | grep -Eq '\[parse error\]|^表达式 '; then UNDECL_OK=0; fi
        else
            if ! printf '%s' "$NEGATIVE_OUT" | grep -q "$EXPECT_PHASE.*$EXPECT_TEXT"; then UNDECL_OK=0; fi
            if [ "$EXPECT_PHASE" = '\[parse error\]' ]; then
                if ! printf '%s' "$NEGATIVE_OUT" | grep -q "\[parse error\].*T.ERB:$EXPECT_LINE:1.*$EXPECT_TEXT"; then UNDECL_OK=0; fi
            else
                if printf '%s' "$NEGATIVE_OUT" | grep -q '\[parse error\]'; then UNDECL_OK=0; fi
                if ! printf '%s' "$NEGATIVE_OUT" | grep -q '执行出错（Error）'; then UNDECL_OK=0; fi
            fi
            case "$UNDECL_KIND" in
                VARSIZE_*) if ! printf '%s\n' "$NEGATIVE_OUT" | grep -Fxq '66_VARSIZE_ENTERED'; then UNDECL_OK=0; fi ;;
            esac
            case "$UNDECL_KIND" in
                VARSIZE_*) if printf '%s\n' "$NEGATIVE_OUT" | grep -Fxq '66_VARSIZE_RETURNED'; then UNDECL_OK=0; fi ;;
            esac
            if [ "$UNDECL_KIND" = INT ] || [ "$UNDECL_KIND" = STR ]; then
                if printf '%s' "$NEGATIVE_OUT" | grep -q '类型为 Int'; then UNDECL_OK=0; fi
            fi
            if [ "$UNDECL_KIND" = TOPLEVEL ]; then
                if ! printf '%s' "$NEGATIVE_OUT" | grep -q 'T.ERB:1:1.*UDECL66.*\.ERH.*@函数'; then UNDECL_OK=0; fi
                if ! printf '%s' "$NEGATIVE_OUT" | grep -q '曾在.*:1.*顶层 #DIM'; then UNDECL_OK=0; fi
            fi
        fi
        if [ "$UNDECL_OK" = 1 ]; then echo "[PASS] 66_${UNDECL_KIND}"; else echo "[FAIL] 66_${UNDECL_KIND}"; NEGATIVE_OK=0; fi
    done
    printf '%s\n' '@SYSTEM_TITLE' 'PRINTL 66_VARSIZE_UNCALLED_OK' 'QUIT' \
        '@UNUSED66' 'FOR LOCAL, 0, VARSIZE("UDECL66")' 'NEXT' 'RETURN' \
        '@OTHER66' '#DIM UDECL66, 3' 'RETURN' > "$NEGATIVE_GAME/ERB/T.ERB"
    NEGATIVE_OUT="$("$CLI" "$NEGATIVE_GAME" --script "0" --frames 1 2>&1)"
    if printf '%s\n' "$NEGATIVE_OUT" | grep -Fxq '66_VARSIZE_UNCALLED_OK' \
       && ! printf '%s\n' "$NEGATIVE_OUT" | grep -Eq '\[parse error\]|^表达式 |执行出错'; then
        echo '[PASS] 66_VARSIZE_UNCALLED'
    else
        printf '%s\n' "$NEGATIVE_OUT" '[FAIL] 66_VARSIZE_UNCALLED'
        NEGATIVE_OK=0
    fi
    rm -rf "$NEGATIVE_GAME"
fi

# C# ReadString / AnalyseFormattedString 均将孤立反斜杠视为 load 期 CodeEE。
if [ "$SELECTION" = "65" ] || [ "$SELECTION" = "0" ]; then
    NEGATIVE_GAME="$(mktemp -d "${TMPDIR:-/tmp}/emuera-escape.XXXXXX")"
    mkdir -p "$NEGATIVE_GAME/CSV" "$NEGATIVE_GAME/ERB"
    printf '; minimal CSV directory for literal escape diagnostics\n' > "$NEGATIVE_GAME/CSV/_default.config"
    for ESCAPE_KIND in LITERAL FORM_LITERAL PRINTFORM; do
        case "$ESCAPE_KIND" in
            LITERAL) ESCAPE_LINE='SPLIT "A", "\' ;;
            FORM_LITERAL) ESCAPE_LINE='PRINTS @"abc\' ;;
            PRINTFORM) ESCAPE_LINE='PRINTFORM abc\' ;;
        esac
        printf '%s\n' '@SYSTEM_TITLE' '#DIMS R, 4' "$ESCAPE_LINE" 'QUIT' > "$NEGATIVE_GAME/ERB/T.ERB"
        NEGATIVE_OUT="$("$CLI" "$NEGATIVE_GAME" --script "0" --frames 1 2>&1)"
        printf '%s\n' "$NEGATIVE_OUT"
        if printf '%s' "$NEGATIVE_OUT" | grep -q '\[parse error\].*T.ERB:3:1.*字符逃逸缺失'; then
            echo "[PASS] ${ESCAPE_KIND}_DANGLING_ESCAPE_LOAD_ERROR"
        else
            echo "[FAIL] ${ESCAPE_KIND}_DANGLING_ESCAPE_LOAD_ERROR"
            NEGATIVE_OK=0
        fi
    done
fi

# 组35负向条目各自在临时游戏目录加载，必须观察到预期诊断文本。
if [ "$SELECTION" = "35" ]; then
    NEGATIVE_RESULTS=""
    while IFS= read -r row; do
        name=$(printf '%s\n' "$row" | cut -f1)
        kind=$(printf '%s\n' "$row" | cut -f2)
        snippet=$(printf '%s\n' "$row" | cut -f4)
        expected=$(printf '%s\n' "$row" | cut -f7)
        xfail=$(printf '%s\n' "$row" | cut -f8)
        case "$name" in ""|\\#*) continue ;; esac
        case "$kind" in error|warning) ;; *) continue ;; esac
        case "$kind:$expected" in error:err:*|warning:warn:*) ;; *) printf '[FAIL] %s: invalid %s expectation %s\n' "$name" "$kind" "$expected"; ERROR_OK=0; continue ;; esac
        ERROR_OK=${ERROR_OK:-1}
        ERROR_GAME="$(mktemp -d "${TMPDIR:-/tmp}/emuera-error.XXXXXX")"
        mkdir -p "$ERROR_GAME/CSV" "$ERROR_GAME/ERB"
        printf '; minimal CSV directory\n' > "$ERROR_GAME/CSV/_default.config"
        : > "$ERROR_GAME/ERB/T.ERH"
        # Per-fixture declarations are written below.
        case "$name" in
            TOPLEVEL_DIM_WARN|TOPLEVEL_DIMS_WARN)
                { printf '%b\n' "$snippet"; printf '%s\n' '@SYSTEM_TITLE' 'QUIT'; } > "$ERROR_GAME/ERB/T.ERB" ;;
            REF|REFBYNAME)
                printf '%s\n' '#DIM REF DOC_REF, 0' '#DIM DOC_SRC, 4' > "$ERROR_GAME/ERB/T.ERH"
                { printf '%s\n' '@SYSTEM_TITLE'; printf '%b\n' "$snippet"; printf '%s\n' 'QUIT'; } > "$ERROR_GAME/ERB/T.ERB" ;;
            REF_CONST_TARGET_X)
                printf '%s\n' '#DIM CONST VMTX_CI = 77' > "$ERROR_GAME/ERB/T.ERH"
                { printf '%s\n' '@SYSTEM_TITLE' 'CALL REF_CONST_TARGET_SMOKE, VMTX_CI' 'QUIT' '@REF_CONST_TARGET_SMOKE(CONST_REF_VALUE)' '#DIM REF CONST_REF_VALUE' 'CONST_REF_VALUE += 1' 'RETURN'; } > "$ERROR_GAME/ERB/T.ERB" ;;
            CONST_ASSIGN_X)
                printf '%s\n' '#DIM CONST VMTX_CI = 77' > "$ERROR_GAME/ERB/T.ERH"
                { printf '%s\n' '@SYSTEM_TITLE'; printf '%b\n' "$snippet"; printf '%s\n' 'QUIT'; } > "$ERROR_GAME/ERB/T.ERB" ;;
            CONST_ELEMENT_ASSIGN_X)
                printf '%s\n' '#DIM CONST VMTX_CI1 = 11, 22, 33' > "$ERROR_GAME/ERB/T.ERH"
                { printf '%s\n' '@SYSTEM_TITLE'; printf '%b\n' "$snippet"; printf '%s\n' 'QUIT'; } > "$ERROR_GAME/ERB/T.ERB" ;;
            REFBYNAME_XFAIL)
                printf '%s\n' '#DIM VMTX_REF_ARRAY, 8' > "$ERROR_GAME/ERB/T.ERH"
                { printf '%s\n' '@SYSTEM_TITLE' 'CALL REFBYNAME_TEST' 'QUIT' '@REFBYNAME_TEST' '#DIM REFBYNAME R, 8'; printf '%b\n' "$snippet"; printf '%s\n' 'RETURN'; } > "$ERROR_GAME/ERB/T.ERB" ;;
            ARRAYCOPY_TYPE_X)
                printf '%s\n' '#DIM VMTX_I1, 8' '#DIMS VMTX_S1, 8' > "$ERROR_GAME/ERB/T.ERH"
                { printf '%s\n' '@SYSTEM_TITLE' 'CALL ARRAYCOPY_SMOKE' 'QUIT' '@ARRAYCOPY_SMOKE' 'ARRAYCOPY "VMTX_I1", "VMTX_S1"' 'RETURN'; } > "$ERROR_GAME/ERB/T.ERB" ;;
            ARRAYCOPY_DIM_X)
                printf '%s\n' '#DIM VMTX_I1, 8' '#DIM VMTX_I2, 4, 5' > "$ERROR_GAME/ERB/T.ERH"
                { printf '%s\n' '@SYSTEM_TITLE' 'CALL ARRAYCOPY_SMOKE' 'QUIT' '@ARRAYCOPY_SMOKE' 'ARRAYCOPY "VMTX_I1", "VMTX_I2"' 'RETURN'; } > "$ERROR_GAME/ERB/T.ERB" ;;
            ARRAYCOPY_CONST_TARGET_X)
                printf '%s\n' '#DIM VMTX_I1, 8' '#DIM CONST VMTX_CI1 = 11, 22, 33' > "$ERROR_GAME/ERB/T.ERH"
                { printf '%s\n' '@SYSTEM_TITLE' 'ARRAYCOPY "VMTX_I1", "VMTX_CI1"' 'QUIT'; } > "$ERROR_GAME/ERB/T.ERB" ;;
            ARRAYCOPY_UNDEFINED_X)
                printf '%s\n' '#DIM VMTX_I1, 8' > "$ERROR_GAME/ERB/T.ERH"
                { printf '%s\n' '@SYSTEM_TITLE' 'ARRAYCOPY "NO_ARRAY_SMOKE", "VMTX_I1"' 'QUIT'; } > "$ERROR_GAME/ERB/T.ERB" ;;
            ARRAY_INDEX_OOB_X|ARRAY_3D_INDEX_OOB_X|ARRAY_3D_DIM2_OOB_X|STR_TO_INT_ARG_X|UNDECLARED_EXPR_X)
                printf '%s\n' '#DIM CVTMP' '#DIMS CVTMP_S' '#DIM VMTX_I1, 8' '#DIM VMTX_I3, 3, 4, 5' > "$ERROR_GAME/ERB/T.ERH"
                { printf '%s\n' '@SYSTEM_TITLE'; printf '%b\n' "$snippet"; printf '%s\n' 'QUIT'; } > "$ERROR_GAME/ERB/T.ERB" ;;
            *)
                { printf '%s\n' '@SYSTEM_TITLE'; printf '%b\n' "$snippet"; printf '%s\n' 'QUIT'; } > "$ERROR_GAME/ERB/T.ERB" ;;
        esac
        ERROR_OUT="$("$CLI" "$ERROR_GAME" --script "0" --frames 1 </dev/null 2>&1)"
        ERROR_STATUS=$?
        # Keep isolated fixture output out of the main group transcript; only print diagnostic evidence.
        diagnostic=$(printf '%s\n' "$ERROR_OUT" | grep -Ei '\[parse (error|warn)\]|\[era.error\]|warning|warn|警告|执行出错' | head -n 1 || true)
        if [ "$kind" = warning ]; then
            message=${expected#warn:}
            if printf '%s\n' "$ERROR_OUT" | grep -Eiq '\[parse warn\]|warning|warn|警告' \
                && ! printf '%s\n' "$ERROR_OUT" | grep -Eq '\[parse error\]|执行出错'; then
                triggered=1
            else
                triggered=0
            fi
        else
            message=${expected#err:}
            # Isolated loader fixtures stop at the parser diagnostic; the CLI
            # may still return zero, so classify by this fixture's own output.
            if printf '%s\n' "$ERROR_OUT" | grep -Eq '\[parse warn\]|warning|warn|警告'; then
                triggered=0
            elif printf '%s\n' "$ERROR_OUT" | grep -Eq '\[parse error\]|执行出错'; then
                triggered=1
            else
                triggered=0
            fi
        fi
        if [ "$triggered" = 1 ] && printf '%s\n' "$ERROR_OUT" | grep -Fq "$message"; then
            [ -n "$diagnostic" ] && printf '%s: %s\n' "$name" "$diagnostic"
            NEGATIVE_RESULTS="${NEGATIVE_RESULTS}
[PASS] ${name}"
        elif [ "$triggered" = 1 ]; then
            # A triggered diagnostic without the C# message point is a failed
            # assertion and must be eligible for XFAIL classification.
            NEGATIVE_RESULTS="${NEGATIVE_RESULTS}
[FAIL] ${name}: message point missing (status=${ERROR_STATUS})"
        else
            NEGATIVE_RESULTS="${NEGATIVE_RESULTS}
[FAIL] ${name}: diagnostic missing (status=${ERROR_STATUS})"
        fi
        rm -rf "$ERROR_GAME"
    done < <(sed '/^#/d' "$ROOT/test/data/doc_smoke.tsv")
fi

# 组35逐项分类：登记的 xfail 必须命中同名失败，其他 FAIL 一律失败；XPASS 精确清理 TSV 第 8 列及 registry。
if [ "$SELECTION" = "35" ]; then
    XFAIL_OK=1
    while IFS= read -r row; do
        name=$(printf '%s\n' "$row" | cut -f1)
        kind=$(printf '%s\n' "$row" | cut -f2)
        expected=$(printf '%s\n' "$row" | cut -f7)
        xfail=$(printf '%s\n' "$row" | cut -f8)
        case "$name" in ""|\\#*) continue ;; esac
        # Only rows with generated value assertions have per-item PASS/FAIL output.
        # Untested calls still contribute to the group-level completion assertion.
        case "$expected" in int:*|str:*|err:*|warn:*) ;; *) continue ;; esac
        if [ "$kind" = error ] || [ "$kind" = warning ]; then
            if printf '%s\n' "${NEGATIVE_RESULTS:-}" | awk -v n="$name" 'index($0, "[PASS] " n) {p=index($0, "[PASS] " n); tail=substr($0, p+length("[PASS] " n)); if (tail == "" || tail ~ /^[^[:alnum:]_]/) found=1} END {exit !found}'; then
                outcome=PASS
            elif printf '%s\n' "${NEGATIVE_RESULTS:-}" | awk -v n="$name" '$0 ~ "^\\[(FAIL|DIFF)\\] " n "[[:space:]]*(:|$)" {found=1} END {exit !found}'; then
                outcome=FAIL
            else
                outcome=MISSING
            fi
        elif printf '%s\n' "$OUT" | awk -v n="$name" 'index($0, "[PASS] " n) {p=index($0, "[PASS] " n); tail=substr($0, p+length("[PASS] " n)); if (tail == "" || tail ~ /^[^[:alnum:]_]/) found=1} END {exit !found}'; then
            outcome=PASS
        elif printf '%s\n' "$OUT" | awk -v n="$name" '$0 ~ "^\\[FAIL\\] " n "[[:space:]]*(:|$)" {found=1} END {exit !found}'; then
            outcome=FAIL
        else
            outcome=MISSING
        fi
        case "$xfail" in
            xfail:*)
                if [ "$outcome" = FAIL ]; then
                    printf '[XFAIL] %s: %s\n' "$name" "${xfail#xfail: }"
                    OUT="$(printf '%s\n' "$OUT" | sed "/^\[FAIL\] $name[[:space:]]*:/d")"
                elif [ "$outcome" = PASS ]; then
                    printf '[XPASS] %s: removing stale xfail\n' "$name"
                    if ! python3 "$ROOT/test/gen_known_defects.py" --remove "$name"; then
                        printf '[FAIL] %s: could not remove stale xfail registration\n' "$name"
                        XFAIL_OK=0
                    fi
                    XFAIL_OK=0
                else
                    printf '[FAIL] %s: expected a named assertion failure, got %s\n' "$name" "$outcome"
                    XFAIL_OK=0
                fi
                ;;
            *)
                if [ "$outcome" != PASS ]; then
                    printf '[FAIL] %s: %s\n' "$name" "$outcome"
                    XFAIL_OK=0
                    if [ "$kind" = error ] || [ "$kind" = warning ]; then ERROR_OK=0; fi
                fi
                ;;
        esac
    done < "$ROOT/test/data/doc_smoke.tsv"
    if printf '%s\n' "$OUT" | grep -Eq '^\[FAIL\]'; then
        while IFS= read -r fail_line; do
            fail_name=$(printf '%s\n' "$fail_line" | sed -n 's/^\[FAIL\] \([^ :]*\).*/\1/p')
            [ -n "$fail_name" ] || { XFAIL_OK=0; continue; }
            if ! awk -F '\t' -v n="$fail_name" '$1 == n && $8 ~ /^xfail: / {found=1} END {exit !found}' "$ROOT/test/data/doc_smoke.tsv"; then
                XFAIL_OK=0
            fi
        done < <(printf '%s\n' "$OUT" | grep -E '^\[FAIL\]')
    fi
    ASSERT_OK=$XFAIL_OK
    # Require the explicit end-of-group assertion, not the zero-failure
    # summary (which is intentionally absent when an expected failure occurs).
    if ! printf '%s\n' "$OUT" | grep -Fq '[PASS] 组35 文档语义冒烟执行完毕（无异常中断）'; then ASSERT_OK=0; fi
    if printf '%s\n' "$OUT" | grep -Eq '^\[XPASS\]'; then ASSERT_OK=0; fi
    if [ "$STATUS" -ne 0 ]; then ASSERT_OK=0; fi
    if [ "${ERROR_OK:-1}" != "1" ]; then ASSERT_OK=0; fi
else
    if printf '%s' "$OUT" | grep -q "全部断言通过" && ! printf '%s' "$OUT" | grep -Eq '^\[(FAIL|XPASS)\]'; then ASSERT_OK=1; else ASSERT_OK=0; fi
fi

if [ "$SELECTION" = "32" ] || [ "$SELECTION" = "0" ]; then
    if ! printf '%s\n' "$OUT" | awk '
        /^\[IMAGE32\] completed/ {
            completed++
            if ($0 != "[IMAGE32] completed assertions=303 expected=303 failures=0") bad=1
        }
        END { exit (bad || completed != 1) }
    '; then
        echo '[FAIL] IMAGE32: missing complete pixel/lifecycle assertion run'
        ASSERT_OK=0
    fi
fi

if [ "$SELECTION" = "40" ]; then
    if ! printf '%s\n' "$OUT" | awk '
        /^──── / { completed=0; bad=0 }
        /^\[LOAD40\] completed/ {
            completed++
            if ($0 != "[LOAD40] completed assertions=22 expected=22 failures=0") bad=1
        }
        END { exit (bad || completed != 1) }
    '; then
        echo '[FAIL] LOAD40: missing complete save/lifetime assertion run'
        ASSERT_OK=0
    fi
fi

if [ "$SELECTION" = "68" ]; then
    if ! printf '%s\n' "$OUT" | awk '
        /^──── / { count=0; completed=0; bad=0; delete seen }
        /^\[PASS\] TRAIN68_/ { count++; if (seen[$0]++) bad=1 }
        /^\[TRAIN68\] completed/ {
            completed++
            if ($0 != "[TRAIN68] completed stage=12 failures=0") bad=1
        }
        END { exit (bad || completed != 1 || count != 74) }
    '; then
        echo "[FAIL] TRAIN68: incomplete training/save/load contract"
        ASSERT_OK=0
    fi
fi

# 组70每帧是整屏重印；末帧须包含五轮完整断言、独立菜单行和唯一完成记录。
if [ "$SELECTION" = "70" ]; then
    if ! printf '%s\n' "$OUT" | awk '
        /^──── / { count=0; completed=0; native=0; user=0; look=0; columns=0; known=0; control=0; bad=0; delete seen }
        /^\[PASS\] TRAIN70_/ { count++; if (seen[$0]++) bad=1 }
        /^等待\[166\] +\[btn:166\]$/ { native++ }
        /愛撫\[  0\] +TrainAlpha\[  2\] +TrainBeta\[ 17\] +\[btn:0,2,17\]$/ { columns++ }
        /^▼\[－\]\[Look\]----------\[画像表示\]\[表示設定\] +\[btn:3003,816,3100\]$/ { look++ }
        /^等待\[440\] +\[btn:440\]$/ { user++ }
        /^\[KNOWN BUG\] TRAIN70 input=166 native=440 backup=0 printed=愛撫 final=0$/ { known++ }
        /^\[TRAIN70\] control input=440 dummy=999 backup=440 printed=等待 final=440$/ { control++ }
        /^\[TRAIN70\] completed/ {
            completed++
            if ($0 != "[TRAIN70] completed rounds=5 assertions=70 failures=0") bad=1
        }
        END { exit (bad || completed != 1 || count != 70 || native != 5 || user != 4 || look != 1 || columns != 1 || known != 1 || control != 1) }
    '; then
        echo '[FAIL] TRAIN70: 稀疏编号按钮或命令单次执行断言不完整'
        ASSERT_OK=0
    fi
fi

# 组60必须跑完纯文本点击探针；重绘可重复输出，但每条完成记录都必须正确。
if [ "$SELECTION" = "60" ]; then
    if ! printf '%s\n' "$OUT" | awk '
        /^\[INPUT60\] completed/ {
            completed++
            if ($0 != "[INPUT60] completed plain-mixed=4 plain-only-empty=1 failures=0") bad=1
        }
        /^\[(KNOWN BUG|XPASS)\]/ { bad=1 }
        END { exit (bad || !completed) }
    '; then
        echo '[FAIL] INPUT60: 输入交付或 PRINTPLAIN 纯文本按钮契约未完成'
        ASSERT_OK=0
    fi
fi

# 组69核对实际渲染按钮文字与值；清屏前的断言由具名计数+完成记录兜底。
# 每轮只接受预期按钮，防止 RESULT 残值让缺失 COM_ABLE 的编号也显示出来。
if [ "$SELECTION" = "69" ]; then
    if ! printf '%s\n' "$OUT" | awk '
        /^U69_MENU_.*_BEGIN$/ {
            menu++; buttons=0
            if (menu == 1 && $0 != "U69_MENU_TARGET2_BEGIN") bad=1
            if (menu == 2 && $0 != "U69_MENU_TARGET1_BEGIN") bad=1
            if (menu == 3 && $0 != "U69_MENU_POSE_BEGIN") bad=1
            if (menu == 4 && $0 != "U69_MENU_CHANGED_BEGIN") bad=1
        }
        /\[btn:/ && menu > 0 {
            buttons++
            if (menu == 1 && $0 !~ /^TrainAlpha\[  2\] +\[btn:2\]$/) bad=1
            if (menu == 2 && $0 !~ /^TrainBeta\[ 17\] +\[btn:17\]$/) bad=1
            if (menu == 3 && buttons == 1 && $0 !~ /^深度授精位\[ 73\] +\[btn:73\]$/) bad=1
            if (menu == 3 && buttons == 2 && $0 !~ /^打屁股\[100\] +\[btn:100\]$/) bad=1
            if (menu == 4 && buttons == 1 && $0 !~ /^授種交尾\[ 73\] +\[btn:73\]$/) bad=1
            if (menu == 4 && buttons == 2 && $0 !~ /^通常指令\[100\] +\[btn:100\]$/) bad=1
        }
        /^U69_LABEL=/ {
            labels++
            if (buttons != (menu <= 2 ? 1 : 2)) bad=1
            if ($0 != (menu == 2 ? "U69_LABEL=固有乙" : "U69_LABEL=固有甲")) bad=1
        }
        /^\[USERCOM69\] completed/ {
            completed++
            if ($0 != "[USERCOM69] completed assertions=23 failures=0") bad=1
        }
        END { exit (bad || menu != 4 || labels != 4 || completed != 1) }
    '; then
        echo '[FAIL] USERCOM69: CSV/多维变量按钮显示或完成记录不匹配'
        ASSERT_OK=0
    fi
fi

# 组67必须恰好完成一次；ERB入口检查实际ASSERT数量，这里检查完成记录。
case "$SELECTION" in
    0|67)
        if ! printf '%s\n' "$OUT" | awk '
            /^\[SEMANTICS\]/ {
                records++
                if ($0 != "[SEMANTICS] group=67 assertions=226 expected=226 failures=0") bad=1
            }
            END { exit (records != 1 || bad) }
        '; then
            echo "[FAIL] GAME_SEMANTICS: 预期恰好一次完成226条断言且无失败"
            ASSERT_OK=0
        fi
        ;;
esac

# VarExt lifetime lists need a dedicated CSV and independent save/load processes.
if [ "$SELECTION" = "39" ] || [ "$SELECTION" = "0" ]; then
    if ! python3 "$ROOT/test/run_extension_lifetimes.py" "$CLI" "$GAME"; then
        ASSERT_OK=0
    fi
fi

# BEGIN TITLE / THROW / DOTRAIN terminate before TEST_SUMMARY.
# Require the expected transition/error and reject assertion failures or fall-through.
case "$SELECTION" in
    12)
        ASSERT_OK=0
        if printf '%s\n' "$OUT" | awk '
            /即将执行 BEGIN TITLE/ { entered=1; next }
            entered && /请输入编号/ { returned=1 }
            /不应执行到这里|^\[(FAIL|XPASS)\]|执行出错（Error）/ { bad=1 }
            END { exit !(entered && returned && !bad) }
        '; then ASSERT_OK=1; fi
        ;;
    13|19)
        ASSERT_OK=0
        EXPECTED_ERROR='THROW: THROW 的测试消息'
        if [ "$SELECTION" = 19 ]; then EXPECTED_ERROR='DOTRAIN 命令不能在此位置执行'; fi
        if printf '%s\n' "$OUT" | grep -Fq "$EXPECTED_ERROR" \
           && printf '%s\n' "$OUT" | grep -q '执行出错（Error）' \
           && ! printf '%s\n' "$OUT" | grep -Eq '不应执行到这里|^\[(FAIL|XPASS)\]'; then
            ASSERT_OK=1
        fi
        ;;
esac
if [ "$SELECTION" = 18 ] && printf '%s\n' "$OUT" | grep -q '★不应出现在这里★'; then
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


# C# 宿主/缺失 API 的组内隔离契约：严格区分 XFAIL、XPASS 和设置失败。
if ! python3 "$ROOT/test/run_interaction_contracts.py" "$CLI" "$RUN_GAME" "$SELECTION"; then
    ASSERT_OK=0
fi

# The shared fixture intentionally contains these three load diagnostics. Any
# other loader error or unexpected runtime error must fail even after a summary.
if printf '%s\n' "$OUT" | grep '\[parse error\]' | grep -Ev '(/04_CALL_JUMP\.ERB:[0-9]+:1: TRYCJUMP に対応する CATCH が見つかりません|/14_MISC\.ERB:[0-9]+:1: TRYCJUMPFORM に対応する CATCH が見つかりません|/28_DOC_FLOW\.ERB:[0-9]+:1: 无法解析的行: CLEAR)$' | grep -q .; then
    echo '[FAIL] unexpected fixture load error'
    ASSERT_OK=0
fi
case "$SELECTION" in
    13|19) ;; # Exact expected errors were checked above.
    *)
        if printf '%s\n' "$OUT" | grep -Eq '\[era.error\]|^== 执行出错（Error）'; then
            echo '[FAIL] unexpected runtime error after scenario start'
            ASSERT_OK=0
        fi
        ;;
esac
case "$SELECTION" in
    12|13|19|36|37) ;; # These terminate through their explicit structural contracts.
    *)
        if ! printf '%s\n' "$OUT" | grep -q '^== 脚本结束（Halt）'; then
            echo '[FAIL] scenario did not reach its terminal state'
            ASSERT_OK=0
        fi
        ;;
esac

# LINECOUNT/GETDISPLAYLINE count logical lines, so check both physical rows here.
if [ "$SELECTION" = "74" ]; then
    if ! printf '%s\n' "$OUT" | awk '
        /^──── / { first=0; second=0; done=0; bad=0 }
        /^甲\[300\]/ { first++; if ($0 !~ /\[btn:300,301,302,303\]$/) bad=1 }
        /^戊\[304\]/ { second++; if ($0 !~ /\[btn:304,305,306,307\]$/) bad=1 }
        /^\[PRINTC74\] completed failures=0$/ { done++ }
        END { exit (bad || first != 1 || second != 1 || done != 1) }
    '; then
        echo '[FAIL] PRINTC74: missing wrapped button rows or completion record'
        ASSERT_OK=0
    fi
fi
if [ "$SELECTION" = "75" ] && ! printf '%s\n' "$OUT" | grep -q '^\[CSV75\] completed failures=0$'; then
    echo '[FAIL] CSV75: missing completion record'
    ASSERT_OK=0
fi

echo
if [ $STATUS -eq 0 ] && [ "$ASSERT_OK" = "1" ] && [ "$NEGATIVE_OK" = "1" ]; then
    echo "== run_example：通过（渲染自检 + 全部断言）=="
    exit 0
fi
echo "== run_example：失败（渲染退出码 $STATUS，断言通过=$ASSERT_OK）=="
exit 1
