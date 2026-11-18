#!/usr/bin/env bash
# 1..32 直接运行同号场景；0/--all 逐场景运行完整套件。
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
GAME="$ROOT/test/example"
SELECTION="${1:-0}"
if [ "$#" -gt 1 ]; then echo "用法：$0 [0|1..32|--all|--list|--check-groups]" >&2; exit 2; fi
case "$SELECTION" in
    0|--all) exec python3 "$ROOT/test/example_groups.py" --all ;;
    --list|--check-groups) exec python3 "$ROOT/test/example_groups.py" "$SELECTION" ;;
    [1-9]|[12][0-9]|3[0-2]) ;;
    *) echo "场景编号必须为 0 或 1..32" >&2; exit 2 ;;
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
    echo "或指定：ERA_BUILD_DIR=/tmp/build/Local_PC-Test $0 $SELECTION"
    exit 1
fi

# Every scene gets disposable saves, images and config, including isolated contracts.
ISOLATED_GAME="$(mktemp -d "${TMPDIR:-/tmp}/emuera-example.XXXXXX")"
NEGATIVE_GAME=""
trap 'rm -rf "$ISOLATED_GAME" "$NEGATIVE_GAME"' EXIT
cp -a "$GAME/." "$ISOLATED_GAME/" || exit 1
RUN_GAME="$ISOLATED_GAME"
if [ "$SELECTION" = 11 ]; then
    printf '\nSystemSaveInBinary:YES\nセーブデータをバイナリ形式で保存する:YES\n' >> "$RUN_GAME/emuera.config"
fi
if [ "$SELECTION" = 29 ]; then
    printf '\nPRINTCの文字数:28\nPRINTCを並べる数:4\nウィンドウ幅:1100\n' >> "$RUN_GAME/emuera.config"
fi
case "$SELECTION" in
    5) INPUTS="3,i 1" ;;
    11) INPUTS="" ;;
    12) INPUTS="0,0,0,0,0,0,0,0" ;;
    13) INPUTS="42,s INPUT_TEXT,7,s A,43,s TIMED_TEXT,8,s B,0,0,0,b,k 1 10 10 1 0,i 1,s 任意文本,b,b" ;;
    14) INPUTS="b,b 2,b 3 ctrl,b 3,b 3 shift,b 1 shift,s 151000,s 4000,s _,b 3 ctrl,b 1,c 1,b 1,b 1,b 1,c 1" ;;
    17) INPUTS="0,s TW名字,2000,9999,9999" ;;
    18) INPUTS="0" ;;
    21) INPUTS="0,0,0" ;;
    27) INPUTS="b,b,b,9999" ;;
    28) INPUTS="b,b,b,166,440" ;;
    29) INPUTS="b,b,c,b" ;;
    *) INPUTS="" ;;
esac
SCRIPT="i $SELECTION${INPUTS:+,$INPUTS}"
FRAMES="${FRAMES:-0}"

# --check：渲染自检（未展开的 %..%/{..}、漏按钮等）发现可疑即退出码 2
ISOLATED_CONTRACT_RESULTS=""
if [ "$SELECTION" = "21" ]; then
    ISOLATED_CONTRACT_RESULTS="$(python3 "$ROOT/test/run_doc_isolated.py" "$CLI" "$RUN_GAME")" || exit 1
fi
OUT="$("$CLI" "$RUN_GAME" --script "$SCRIPT" --check --frames "$FRAMES" 2>&1)"
STATUS=$?
if [ -n "$ISOLATED_CONTRACT_RESULTS" ]; then
    OUT="${OUT}
${ISOLATED_CONTRACT_RESULTS}"
fi
OUT="$(printf '%s\n' "$OUT" | sed 's/^[[:space:]]*//')"
printf '%s\n' "$OUT"

# 组64的负向夹具真实走目录加载器，验证顶层声明提示和 StrForm 未声明错误。
NEGATIVE_OK=1
if [ "$SELECTION" = "4" ]; then
    NEGATIVE_GAME="$(mktemp -d "${TMPDIR:-/tmp}/emuera-decl.XXXXXX")"
    mkdir -p "$NEGATIVE_GAME/CSV" "$NEGATIVE_GAME/ERB"
    printf '; minimal CSV directory for declaration diagnostics\n' > "$NEGATIVE_GAME/CSV/_default.config"
    printf '%s\n' '#DIMS ROOTSTR, 5' '@SYSTEM_TITLE' 'PRINTFORMW [%ROOTSTR + "x"%]' 'QUIT' > "$NEGATIVE_GAME/ERB/T.ERB"
    NEGATIVE_OUT="$("$CLI" "$NEGATIVE_GAME" --script "0" --frames 1 2>&1)"
    printf '%s\n' "$NEGATIVE_OUT"
    if ! printf '%s' "$NEGATIVE_OUT" | grep -q 'T.ERB:1:1.*ROOTSTR.*\.ERH.*@函数'; then NEGATIVE_OK=0; fi
    if ! printf '%s' "$NEGATIVE_OUT" | grep -q '\[parse error\].*T.ERB:3:1.*变量 ROOTSTR 未声明'; then NEGATIVE_OK=0; fi
    rm -rf "$NEGATIVE_GAME"
fi

# 组66：真正的未声明名；X/S 是 C# 系统变量，PRINTL 是原文。
if [ "$SELECTION" = "4" ]; then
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
if [ "$SELECTION" = "3" ]; then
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
if [ "$SELECTION" = "21" ]; then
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
if [ "$SELECTION" = "21" ]; then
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
                    printf '[XPASS] %s: stale xfail registration\n' "$name"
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

if [ "$SELECTION" = "19" ]; then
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

if [ "$SELECTION" = "11" ]; then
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

if [ "$SELECTION" = "27" ]; then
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
if [ "$SELECTION" = "28" ]; then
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
if [ "$SELECTION" = "14" ]; then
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
if [ "$SELECTION" = "27" ]; then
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
            exit (bad || menu != 4 || labels != 4)
        }
        END { exit (bad || menu != 4 || labels != 4 || completed != 1) }
    '; then
        echo '[FAIL] USERCOM69: CSV/多维变量按钮显示或完成记录不匹配'
        ASSERT_OK=0
    fi
fi

# 组67必须恰好完成一次；ERB入口检查实际ASSERT数量，这里检查完成记录。
case "$SELECTION" in
    26)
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
if [ "$SELECTION" = "22" ]; then
    if ! python3 "$ROOT/test/run_extension_lifetimes.py" "$CLI" "$GAME"; then
        ASSERT_OK=0
    fi
fi

# Terminating/restart commands execute by semantic function in an isolated copy.
if ! python3 "$ROOT/test/run_example_contracts.py" "$CLI" "$RUN_GAME" "$SELECTION"; then
    ASSERT_OK=0
fi

# C# 宿主/缺失 API 的组内隔离契约：严格区分 XFAIL、XPASS 和设置失败。
if ! python3 "$ROOT/test/run_interaction_contracts.py" "$CLI" "$RUN_GAME" "$SELECTION"; then
    ASSERT_OK=0
fi

# The shared fixture intentionally contains these three load diagnostics. Any
# other loader error or unexpected runtime error must fail even after a summary.
if printf '%s\n' "$OUT" | grep '\[parse error\]' | grep -Ev '(/06_FUNCTION\.ERB:[0-9]+:1: TRYCJUMP に対応する CATCH が見つかりません|/18_ENVIRONMENT\.ERB:[0-9]+:1: TRYCJUMPFORM に対応する CATCH が見つかりません|/05_CONTROL\.ERB:[0-9]+:1: 无法解析的行: CLEAR)$' | grep -q .; then
    echo '[FAIL] unexpected fixture load error'
    ASSERT_OK=0
fi
if printf '%s\n' "$OUT" | grep -Eq '\[era.error\]|^== 执行出错（Error）'; then
    echo '[FAIL] unexpected runtime error after scenario start'
    ASSERT_OK=0
fi
if ! printf '%s\n' "$OUT" | grep -q '^== 脚本结束（Halt）'; then
    echo '[FAIL] scenario did not reach its terminal state'
    ASSERT_OK=0
fi

# LINECOUNT/GETDISPLAYLINE count logical lines, so check both physical rows here.
if [ "$SELECTION" = "29" ]; then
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
if [ "$SELECTION" = "30" ] && ! printf '%s\n' "$OUT" | grep -q '^\[CSV75\] completed failures=0$'; then
    echo '[FAIL] CSV75: missing completion record'
    ASSERT_OK=0
fi
if [ "$SELECTION" = "32" ] && ! printf '%s\n' "$OUT" | grep -Fxq '[FINDCHARA32] completed assertions=24 failures=0'; then
    echo '[FAIL] FINDCHARA32: missing completion with all 24 assertions'
    ASSERT_OK=0
fi

echo
if [ $STATUS -eq 0 ] && [ "$ASSERT_OK" = "1" ] && [ "$NEGATIVE_OK" = "1" ]; then
    echo "== run_example：通过（渲染自检 + 全部断言）=="
    exit 0
fi
echo "== run_example：失败（渲染退出码 $STATUS，断言通过=$ASSERT_OK）=="
exit 1
