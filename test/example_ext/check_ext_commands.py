#!/usr/bin/env python3
"""运行 example_ext 的可执行扩展场景。

两道闸门：

1. 场景：`--script 0` 顺序跑 12 个场景，要求每个场景都打出「★ 全部断言通过」；
   场景 6 由 `test/扩展/ext_calls.tsv` 生成，`ext_commands.tsv` 只作资料。
2. 文档示例一对一复现：`test/扩展/run_sk_examples.py --check` —— sk_examples 的
   195 段原样装载，每条 parse error / parse warn / era.error 都要与基线逐条对上
   （少一条是修复、多一条是回归、改了字句是漂移）。加 `--no-doc-gate` 可只跑 1。

用法：
    python3 test/example_ext/check_ext_commands.py \
        --cli build/src/eraengine/test_cli [--game test/example_ext] [--no-doc-gate]
"""
import argparse
import os
import subprocess
import sys


SCENES = 12


def doc_gate(here, cli):
    """sk_examples 的诊断一对一复现闸门（含 parse warn）。"""
    script = os.path.join(here, os.pardir, "扩展", "run_sk_examples.py")
    if not os.path.exists(script):
        return None
    root = os.path.dirname(os.path.dirname(here))
    return subprocess.run(
        [sys.executable, script, "--check", "--repeat", "1", "--cli", os.path.abspath(cli)],
        capture_output=True, text=True, cwd=root,
    )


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
    parser.add_argument("--no-doc-gate", action="store_true",
                        help="跳过 sk_examples 一对一复现（只跑场景）")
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
    # 场景数守卫：少跑一个场景，「全部断言通过」也会照样打出来
    scenes = output.count("★ 全部断言通过")
    if scenes < SCENES + 1:
        problems.append("只打出 %d 次「★ 全部断言通过」，应有 %d 次（%d 个场景 + 汇总）"
                        % (scenes, SCENES + 1, SCENES))

    if problems:
        print("\n扩展场景失败：")
        for problem in problems:
            print("  - " + problem)
        return 1

    if not args.no_doc_gate:
        gate = doc_gate(here, args.cli)
        if gate is not None and gate.returncode != 0:
            print(gate.stdout[-4000:], end="")
            print("\n文档示例没有一对一复现（见上）。")
            return 1

    detail = "；sk_examples 诊断逐条复现" if not args.no_doc_gate else ""
    print("[PASS] example_ext 场景通过" + detail)
    return 0


if __name__ == "__main__":
    sys.exit(main())
