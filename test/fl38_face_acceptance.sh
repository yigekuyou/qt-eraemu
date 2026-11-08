#!/usr/bin/env bash
set -euo pipefail

# FL3.8 is an immutable fixture. This script only drives the already running
# debug D-Bus service and writes evidence outside the game directory.
GAME=${GAME:-"$PWD/FL3.8"}
OUT=${OUT:-/tmp/emuera-fl38-face-acceptance}
QDBUS=${QDBUS:-qdbus6}
SERVICE=${SERVICE:-io.yigekuyou.emuera}
PATH_OBJ=${PATH_OBJ:-/debug}
mkdir -p "$OUT"

if ! "$QDBUS" "$SERVICE" >/dev/null 2>&1; then
    printf 'D-Bus service %s is not running; open FL3.8 in appemuera first\n' "$SERVICE" >&2
    printf 'service=unavailable\n' > "$OUT/status.txt"
    exit 3
fi
q() { "$QDBUS" "$SERVICE" "$PATH_OBJ" "io.yigekuyou.emuera.Debug" "$@"; }

# The operator must open FL3.8 and enter the face-expression editor first.
# The service has no reliable portable command for selecting that UI page.
q evalVar 'IMG_目_パターン:8' > "$OUT/source-before.txt"
q evalVar 'DIC_FACE_EXPRESSION' > "$OUT/dic-before.txt"
if ! grep -q '閉じ(緩_涙)' "$OUT/source-before.txt"; then
    echo 'source-before did not contain the expected non-empty fixture value' >&2
    exit 2
fi
q saveScreenshot "$OUT/before.png"

q listButtons > "$OUT/buttons-before.txt"
button_line=$(grep 'PREV_PARTS:0' "$OUT/buttons-before.txt" | head -n 1 || true)
if [[ -z "$button_line" ]]; then
    echo 'PREV_PARTS:0 was not found; open FL3.8 face editor first' >&2
    exit 2
fi
# The first two bracketed numbers are the button coordinates in the debug API.
read -r x y < <(printf '%s\n' "$button_line" | sed -n 's/.*\[\([0-9][0-9]*\),[[:space:]]*\([0-9][0-9]*\)\].*/\1 \2/p')
for _ in 1 2 3; do q clickButton "$x" "$y" >/dev/null; done

q evalVar 'IMG_目_パターン:8' > "$OUT/source-after.txt"
q evalVar 'DIC_FACE_EXPRESSION' > "$OUT/dic-after.txt"
q saveScreenshot "$OUT/after.png"

python3 - "$OUT/source-before.txt" "$OUT/source-after.txt" "$OUT/dic-before.txt" "$OUT/dic-after.txt" <<'PY'
import re
import sys
from pathlib import Path
source_before, source_after, dic_before, dic_after = (
    Path(path).read_text().strip() for path in sys.argv[1:]
)
if not source_before or source_before != source_after:
    raise SystemExit('the source constant must remain unchanged across selection clicks')

def eye_expression(text):
    match = re.search(r'目:([^,\]]*)', text)
    if not match or not match.group(1).strip():
        raise SystemExit(f'DIC_FACE_EXPRESSION has an empty 目 value: {text!r}')
    return match.group(1).strip()

before, after = eye_expression(dic_before), eye_expression(dic_after)
if before == after:
    raise SystemExit(f'eye expression did not change after selection: {before!r}')
print(f'eye_expression={before!r} -> {after!r}')
PY

python3 - "$OUT/before.png" "$OUT/after.png" <<'PY'
import sys
from pathlib import Path
from PIL import Image, ImageChops
before, after = Image.open(sys.argv[1]).convert('RGBA'), Image.open(sys.argv[2]).convert('RGBA')
if before.size != after.size:
    raise SystemExit(f'screenshot size changed: {before.size} -> {after.size}')
diff = ImageChops.difference(before, after)
changed = sum(1 for pixel in diff.getdata() if pixel != (0, 0, 0, 0))
Path(Path(sys.argv[1]).parent / 'pixel-diff.txt').write_text(f'changed_pixels={changed}\n')
if changed <= 0:
    raise SystemExit('screenshots have no changed pixels')
print(f'changed_pixels={changed}')
PY

echo "acceptance evidence: $OUT"
