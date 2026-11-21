#!/usr/bin/env python3
"""运行 example_ext 的可执行扩展场景。

这个脚本只验证场景自身的运行结果。场景 6 由
`test/扩展/ext_calls.tsv` 生成，失败收集表 `ext_commands.tsv` 只用于资料和
人工审查，不参与运行期测试。

用法：
    python3 test/example_ext/check_ext_commands.py \
        --cli build/src/eraengine/test_cli [--game test/example_ext]
"""
import argparse
import os
import subprocess
import sys


def run(cli, game):
    env = dict(os.environ, QT_QPA_PLATFORM="offscreen")
    return subprocess.run(
        [cli, os.path.abspath(game), "--script", "0", "--frames", "0",
         "--no-stderr-debug", "--check"],
        capture_output=True,
        text=True,
        env=env,
    )


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    parser = argparse.ArgumentParser()
    parser.add_argument("--cli", default=os.environ.get("ERA_TEST_CLI", ""))
    parser.add_argument("--game", default=here)
    args = parser.parse_args()

    if not args.cli:
        parser.error("缺少 --cli（或用 ERA_TEST_CLI 指定 test_cli）")
    if not os.path.exists(args.cli):
        parser.error("test_cli 不存在：%s" % args.cli)

    process = run(args.cli, args.game)
    output = process.stdout + process.stderr
    if output:
        print(output, end="")

    problems = []
    if process.returncode != 0:
        problems.append("test_cli 退出码 %d" % process.returncode)
    if "★ 全部断言通过" not in output:
        problems.append("没打到「★ 全部断言通过」")
    problems.extend(line for line in output.splitlines() if line.startswith("[FAIL]"))

    if problems:
        print("\n扩展场景失败：")
        for problem in problems:
            print("  - " + problem)
        return 1

    print("[PASS] example_ext 场景通过（运行期测试不读取 ext_commands.tsv）")
    return 0


if __name__ == "__main__":
    sys.exit(main())
