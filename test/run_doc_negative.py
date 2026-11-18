#!/usr/bin/env python3
"""执行 doc_smoke 的负向夹具（kind=error / warning），断言诊断文案真的出现。

生成器（gen_doc_smoke.py）会把每条负向条目写成：

    ; ISOLATED_FIXTURE <NAME> err:<消息要点>
    ;   <夹具语句>

此前这些夹具只被 check_doc_smoke.py **静态**核对（标记在不在、语句非空），
没有任何一步真正执行它们 —— 也就是说 `err:` / `warn:` 期望全部是"声明"而非
"验证"。本脚本把它们逐条放进独立的一次性游戏执行：

    * 语句型夹具放进 @SYSTEM_TITLE 函数体；
    * `#` 开头的声明型夹具放在顶层；
    * 核对诊断行的级别与消息。err:load:、err:runtime: 还限制诊断阶段。

用法：run_doc_negative.py <test_cli> <game_dir>
退出码：0 全部符合；1 有条目不符合或夹具缺失。
"""
from __future__ import annotations

import pathlib
import re
import shutil
import subprocess
import sys
import tempfile


def load_expectations(tsv: pathlib.Path):
    rows = []
    for line in tsv.read_text(encoding="utf-8").splitlines():
        if not line.strip() or line.startswith("#"):
            continue
        cells = line.split("\t")
        if len(cells) < 7:
            continue
        name, kind, _mode, _snippet, _note, _inp, expected = cells[:7]
        xfail = cells[7][7:].strip() if len(cells) > 7 and cells[7].startswith("xfail: ") else ""
        if kind not in ("error", "warning"):
            continue
        prefix = "err:" if kind == "error" else "warn:"
        if not expected.startswith(prefix):
            raise ValueError(f"{name}: 负向期望必须是 {prefix}<消息要点>")
        want = expected[len(prefix):]
        phase = "warning" if kind == "warning" else "error"
        if kind == "error" and want.startswith(("load:", "runtime:")):
            phase, want = want.split(":", 1)
        if not want.strip():
            raise ValueError(f"{name}: 诊断消息不能为空")
        rows.append((name, expected, want, phase, xfail))
    return rows


def extract_fixture(erb_text: str, name: str, expected: str) -> str | None:
    marker = f"; ISOLATED_FIXTURE {name} {expected}"
    lines = erb_text.splitlines()
    for index, line in enumerate(lines):
        if line.strip() != marker:
            continue
        body = []
        for follow in lines[index + 1:]:
            if not follow.startswith(";   "):
                break
            body.append(follow[4:])
        return "\n".join(body) if body else None
    return None


# 夹具语句里用到的全局名字：组35 的 .ERH 只覆盖了 VMTX_*，CVTMP/DOC_* 写在
# 生成函数的函数体内，单独执行夹具时需要补声明；REF 系夹具还需要一个
# 带 REF 形参的接收函数（只有它的存在性影响参数检查路径）。
EXTRA_DECLS = """#DIM CVTMP
#DIMS CVTMP_S
#DIM DOC_REF
#DIM DOC_SRC
"""

EXTRA_HELPERS = """
@REF_CONST_TARGET_SMOKE(REF_TARGET_SMOKE)
#DIM REF REF_TARGET_SMOKE, 0
RETURN 1
"""


CONTINUED = "DOC_NEGATIVE_REACHED_END"
LOAD_ERROR = re.compile(r"^\[parse error\] .*[/\\]T\.ERB:\d+:\d+:")
LOAD_WARNING = re.compile(r"^\[parse warn\] .*[/\\]T\.ERB:\d+:\d+:")
RUNTIME_ERROR = re.compile(r"^(?:\[era\.error\]|\[EraEngine\] 执行错误:)")


def run_fixture(cli: str, game: pathlib.Path, erb: pathlib.Path, body: str) -> tuple[int, str]:
    with tempfile.TemporaryDirectory(prefix="emuera-negative-") as directory:
        fixture = pathlib.Path(directory)
        shutil.copytree(game / "CSV", fixture / "CSV")
        (fixture / "ERB").mkdir()
        erh = erb.with_suffix(".ERH").read_text(encoding="utf-8")
        (fixture / "ERB/T.ERH").write_text(erh + "\n" + EXTRA_DECLS, encoding="utf-8")
        text = body if body.lstrip().startswith("#") else f"@SYSTEM_TITLE\n{body}\nPRINTL {CONTINUED}\nQUIT\n{EXTRA_HELPERS}"
        (fixture / "ERB/T.ERB").write_text(text + "\n", encoding="utf-8")
        result = subprocess.run([cli, str(fixture), "--script", "0", "--frames", "1"],
                                capture_output=True, text=True, timeout=20)
        return result.returncode, result.stdout + result.stderr


def main() -> int:
    if len(sys.argv) != 3:
        print("用法：run_doc_negative.py <test_cli> <game_dir>", file=sys.stderr)
        return 2
    cli = sys.argv[1]
    game = pathlib.Path(sys.argv[2])
    root = pathlib.Path(__file__).resolve().parent
    erb = game / "ERB/21_DOC_SMOKE.ERB"
    erb_text = erb.read_text(encoding="utf-8")
    failures = 0
    checked = 0
    xfailed = 0
    for name, expected, want, phase, xfail in load_expectations(root / "data/doc_smoke.tsv"):
        body = extract_fixture(erb_text, name, expected)
        if body is None:
            print(f"[FAIL] {name}: 生成物里找不到可执行的隔离夹具")
            failures += 1
            continue
        checked += 1
        try:
            status, output = run_fixture(cli, game, erb, body)
        except (OSError, subprocess.TimeoutExpired) as exc:
            print(f"[FAIL] {name}: 夹具无法执行: {exc}")
            failures += 1
            continue
        lines = [line.strip() for line in output.splitlines()]
        load_errors = [line for line in lines if LOAD_ERROR.match(line)]
        runtime_errors = [line for line in lines if RUNTIME_ERROR.match(line)]
        warnings = [line for line in lines if LOAD_WARNING.match(line)]
        diagnostics = {
            "warning": warnings,
            "error": load_errors + runtime_errors,
            "load": load_errors,
            "runtime": runtime_errors if not load_errors and CONTINUED not in lines else [],
        }[phase]
        if status == 0 and any(want in line for line in diagnostics):
            if xfail:
                print(f"[XPASS] {name}: 已出现预期诊断")
                failures += 1
            else:
                print(f"[PASS] {name}")
        elif status == 0 and xfail and CONTINUED in lines and not (load_errors or runtime_errors):
            print(f"[XFAIL] {name}: {xfail}")
            xfailed += 1
        else:
            print(f"[FAIL] {name}: 期望诊断 ({phase}) 包含 «{want}» 未出现（CLI 退出码 {status}）")
            tail = [line for line in output.strip().splitlines() if line.strip()][-3:]
            print("       实际输出末尾：" + " | ".join(tail))
            failures += 1
    print(f"\n负向夹具 {checked} 条，失败 {failures} 条，XFAIL {xfailed} 条")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
