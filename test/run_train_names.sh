#!/usr/bin/env bash
# Real directory loader -> TRAINNAME values, keyword indices and GETNUM/B.
set -eu
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
CLI="${EMIERA_TEST_CLI:-${ERA_TEST_CLI:-${ERA_BUILD_DIR:-$ROOT/build}/src/eraengine/test_cli}}"
LOG="$(mktemp "${TMPDIR:-/tmp}/emuera-train-names.XXXXXX")"
trap 'rm -f "$LOG"' EXIT
STATUS=0
QT_QPA_PLATFORM="${QT_QPA_PLATFORM:-offscreen}" "$CLI" "$ROOT/test/train_names" \
    --script 0 --frames 1 </dev/null >"$LOG" 2>&1 || STATUS=$?
if [ "$STATUS" -ne 0 ] \
   || grep -Eq '\[parse (error|warn)\]|\[FAIL\]|执行出错' "$LOG" \
   || ! awk '
        /^\[PASS\] TRAINNAME_/ { count++; if (seen[$0]++) bad=1 }
        /^\[TRAIN_NAMES\]/ {
            records++
            if ($0 != "[TRAIN_NAMES] assertions=14 failures=0") bad=1
        }
        END { exit (bad || records != 1 || count != 14) }
    ' "$LOG"; then
    cat "$LOG"
    echo '[FAIL] TRAINNAME_CSV_CONTRACT'
    exit 1
fi
sed -n '/^\[PASS\] TRAINNAME_/p; /^\[TRAIN_NAMES\]/p' "$LOG"
