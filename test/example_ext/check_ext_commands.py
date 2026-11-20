#!/usr/bin/env python3
"""跑 test/example_ext 一局，按 ext_commands.tsv 结算 xfail。

口径：
  · tsv 里 status=`ok` 的名字 —— 引擎必须认得（装载期不许再报）；
  · status=`xfail: …` 且 in_scene=1 —— 本局装载期必须报出这个名字（[XFAIL]）；
    报不出来说明已经实现了（[XPASS]）→ 请把 tsv 的 status 改成 ok；
  · status=`xfail: …` 且 in_scene=0 —— 脚本里调不到，只打 [SKIP]；
  · 装载期冒出来的名字不在表里 → 失败（跑 collect_commands.py 重新收集）。

除 xfail 结算外，还要要求这一局自身成立：退出码 0、渲染自检无嫌疑、
打到「★ 全部断言通过」、终态是脚本结束（Halt）。

用法：
    python3 test/example_ext/check_ext_commands.py \
        --cli build/src/eraengine/test_cli [--game test/example_ext]
"""
import argparse
import io
import os
import re
import subprocess
import sys

# 装载期三类诊断都指向「这个名字引擎不认」
RE_REPORTED = re.compile(
    r"\[parse (?:warn|error)\] \S+?:(\d+):\d+: "
    r"(?:未识别的指令: |未定义的函数 |无法解析的行: )([A-Za-z0-9_]+)")
RE_SITE = re.compile(r"\[parse (?:warn|error)\] (\S+?):(\d+):\d+: ")


def read_table(path):
    rows = []
    with io.open(path, encoding="utf-8") as fh:
        for line in fh:
            if line.startswith("#") or not line.strip():
                continue
            cols = line.rstrip("\n").split("\t")
            if len(cols) < 6:
                continue
            rows.append({
                "name": cols[0],
                "kind": cols[1],
                "hits": cols[2],
                "first_site": cols[3],
                "in_scene": cols[4].strip() != "0",
                "status": cols[5],
                "note": cols[6] if len(cols) > 6 else "",
            })
    return rows


def run(cli, game):
    env = dict(os.environ, QT_QPA_PLATFORM="offscreen")
    proc = subprocess.run([cli, os.path.abspath(game), "--script", "0", "--frames", "0",
                           "--no-stderr-debug", "--check"],
                          capture_output=True, text=True, env=env)
    return proc.returncode, proc.stdout + proc.stderr


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    ap = argparse.ArgumentParser()
    ap.add_argument("--cli", default=os.environ.get("ERA_TEST_CLI", ""))
    ap.add_argument("--game", default=here)
    ap.add_argument("--table", default=os.path.join(here, "ext_commands.tsv"))
    args = ap.parse_args()
    if not args.cli:
        sys.exit("缺少 --cli（或用 ERA_TEST_CLI 指定 test_cli）")
    if not os.path.exists(args.cli):
        sys.exit("test_cli 不存在：%s" % args.cli)

    rows = read_table(args.table)
    if not rows:
        sys.exit("表是空的：%s" % args.table)

    code, out = run(args.cli, args.game)
    problems = []
    if code != 0:
        problems.append("test_cli 退出码 %d（--check 渲染自检或装载失败）" % code)
    if "★ 全部断言通过" not in out:
        problems.append("没打到「★ 全部断言通过」")
    for line in out.splitlines():
        if line.startswith("[FAIL]"):
            problems.append("具名失败：%s" % line)

    reported = {}   # name -> 首次出现的 "文件:行"
    for line in out.splitlines():
        m = RE_REPORTED.search(line)
        if not m:
            continue
        name = m.group(2)
        if name in reported:
            continue
        site = RE_SITE.search(line)
        reported[name] = ("%s:%s" % (site.group(1), site.group(2))) if site else "?"

    known = set()
    xfails = 0
    for row in rows:
        known.add(row["name"])
        if not row["status"].startswith("xfail"):
            if row["name"] in reported:
                problems.append("%s 已登记为 ok，但装载期仍报不认识（%s）"
                                % (row["name"], reported[row["name"]]))
            continue
        if not row["in_scene"]:
            print("[SKIP] %s —— %s（首见 %s）"
                  % (row["name"], row["note"] or "脚本里调不到", row["first_site"]))
            continue
        if row["name"] in reported:
            xfails += 1
            print("[XFAIL] %s —— %s（首见 %s）"
                  % (row["name"], row["note"] or "未实现", row["first_site"]))
        else:
            print("[XPASS] %s —— 引擎已经不报了：把 ext_commands.tsv 的 status 改成 ok"
                  % row["name"])
            problems.append("%s：xfail 已过期（已实现）" % row["name"])

    for name, site in sorted(reported.items()):
        if name not in known:
            problems.append("未登记的扩展名 %s（%s）：跑一遍 collect_commands.py" % (name, site))

    print("[PASS] ext_commands %d 个名字：xfail %d、只登记 %d、实现（ok）%d"
          % (len(rows), xfails,
             sum(1 for r in rows if not r["in_scene"]),
             sum(1 for r in rows if not r["status"].startswith("xfail"))))
    if problems:
        print("\n失败：")
        for p in problems:
            print("  - " + p)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())