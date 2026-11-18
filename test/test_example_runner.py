#!/usr/bin/env python3
"""Exercise the runner's terminal/error gate with real interpreter output."""
import os

from example_groups import check_groups, load_groups
import pathlib
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent


def main():
    groups = load_groups()
    check_groups(groups)
    # 场景号来自注册表：超出范围的下一个号才是「不该存在的编号」。
    out_of_range = str(max(groups) + 1)
    cli = pathlib.Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory(prefix="emuera-runner-contract-") as directory:
        fixture = pathlib.Path(directory)
        (fixture / "CSV").mkdir()
        (fixture / "ERB").mkdir()
        (fixture / "CSV/_default.config").write_text("; minimal runner contract\n")
        # Forward runner arguments to the real CLI, replacing only its game path.
        wrapper = fixture / "cli"
        wrapper.write_text(
            f"#!{sys.executable}\nimport os, sys\n"
            f"os.execv({str(cli)!r}, [{str(cli)!r}, {str(fixture)!r}] + sys.argv[2:])\n"
        )
        wrapper.chmod(0o755)
        env = dict(os.environ, ERA_TEST_CLI=str(wrapper), QT_QPA_PLATFORM="offscreen")
        cases = [
            ("completed", "QUIT", True),
            ("error_after_summary", "THROW runner_after_summary", False),
            ("unfinished_after_summary", "INPUT\nINPUT\nINPUT\nINPUT", False),
            ("invalid_after_summary", "NO_SUCH_RUNNER_COMMAND", False),
        ]
        failed = False
        # Old IDs and alternate dispatch protocols must fail before starting CLI.
        for arguments in [["--case", "1"], [out_of_range], ["-2"], ["01"], ["1", "2"]]:
            result = subprocess.run(
                ["bash", str(ROOT / "test/run_example.sh"), *arguments],
                env=env, cwd=ROOT, stdin=subprocess.DEVNULL,
                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=20,
            )
            if result.returncode != 2:
                print(f"[FAIL] rejected protocol {arguments}: status={result.returncode}")
                failed = True
        print("[PASS] removed numeric aliases and old dispatch protocol")
        for name, ending, expected in cases:
            (fixture / "ERB/T.ERB").write_text(
                "@SYSTEM_TITLE\nPRINTL ★ 全部断言通过（ALL PASS）★\n" + ending + "\n"
            )
            result = subprocess.run(
                ["bash", str(ROOT / "test/run_example.sh"), "1"],
                env=env, cwd=ROOT, stdin=subprocess.DEVNULL,
                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=20,
            )
            if (result.returncode == 0) != expected:
                print(f"[FAIL] {name}: status={result.returncode}\n{result.stdout}")
                failed = True
            else:
                print(f"[PASS] {name}")
        return int(failed)


if __name__ == "__main__":
    sys.exit(main())
