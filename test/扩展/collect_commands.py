#!/usr/bin/env python3
"""用 test_cli 收集一个真实游戏目录用到的**引擎扩展**命令，写成 ext_commands.tsv。

口径：不看 ERB 源码文本，只看引擎自己报的两类装载诊断 ——
    [parse warn|error] <文件>:<行>:<列>: 未识别的指令: NAME
    [parse error]      <文件>:<行>:<列>: 未定义的函数 NAME
这两类命中的名字必然是「这个目录在用、而本移植不认」的扩展；它们进 tsv 并标 xfail。
不命中的名字（引擎认得）不进表 —— 认得的那些由 ERB 场景直接断言语义。

用法：
    python3 test/扩展/collect_commands.py \
        --cli build/src/eraengine/test_cli \
        --game /tmp/logs/eratw-sub-modding \
        --out test/扩展/ext_commands.tsv

重跑时**保留手写列**（in_scene / status / note）：只更新 hits 与 first_site。

表里还有一批 `first_site` 以 `doc:` 开头的行 —— 那些不是收集物，是
`extract_sk_docs.py` 从 emuera.sk.doc 提取出来的「同族但 eratw 零调用」的名字
（SQL 族的连接管理、浮点变体、转义、XML 进出）。本脚本**原样保留**这些行，
否则重跑一次就把它们抹掉了。
"""
import argparse
import collections
import io
import os
import re
import subprocess
import sys

HEADER = ["#name", "kind", "hits", "first_site", "in_scene", "status", "note"]
# 脚本里调不动的名字：in_scene=0，只在表里登记（原因写进 note）。
NOT_CALLABLE = {
    # 裸写无实参 -> 装载期「无法解析的行」，跑到就中断
    "ENABLE_INPUT_MACRO": "裸写无实参 -> 装载期「无法解析的行」，写进场景会中断脚本",
    "DISABLE_INPUT_MACRO": "裸写无实参 -> 装载期「无法解析的行」，写进场景会中断脚本",
    # CALLSHARP 已解析这两个方法名。缺少提供者时只发出运行期诊断。
    "ModelSet": "缺少通过 registerCallSharpMethod 注册的可信宿主方法",
    "Chat": "缺少通过 registerCallSharpMethod 注册的可信宿主方法",
}

RE_CMD = re.compile(r"^\s*\[parse (?:warn|error)\] (\S+?):(\d+):(\d+): 未识别的指令: ([A-Za-z0-9_]+)")
RE_FUNC = re.compile(r"^\s*\[parse (?:warn|error)\] (\S+?):(\d+):(\d+): 未定义的函数 ([A-Za-z0-9_]+)")
# 裸写的未知指令（无实参）：报「无法解析的行」，名字是全大写标识符才收
RE_BARE = re.compile(r"^\s*\[parse error\] (\S+?):(\d+):(\d+): 无法解析的行: ([A-Z][A-Z0-9_]{2,})\s*$")


def run_cli(cli, game):
    env = dict(os.environ, QT_QPA_PLATFORM="offscreen")
    proc = subprocess.run([cli, game, "--frames", "0", "--no-stderr-debug"],
                          capture_output=True, text=True, env=env)
    return proc.stdout + proc.stderr


def read_existing(path):
    """已有 tsv 的手写列（in_scene/status/note）按名字保留。"""
    kept = {}
    if not os.path.exists(path):
        return kept
    with io.open(path, encoding="utf-8") as fh:
        for line in fh:
            if line.startswith("#") or not line.strip():
                continue
            cols = line.rstrip("\n").split("\t")
            if len(cols) < 7:
                continue
            kept[cols[0]] = {"in_scene": cols[4], "status": cols[5], "note": "\t".join(cols[6:])}
    return kept


def read_rows(path):
    """原样读出已有 tsv 的数据行（用于保留 doc: 行）。"""
    rows = []
    if not os.path.exists(path):
        return rows
    with io.open(path, encoding="utf-8") as fh:
        for line in fh:
            if line.startswith("#") or not line.strip():
                continue
            cols = line.rstrip("\n").split("\t")
            if len(cols) >= 7:
                rows.append(cols)
    return rows


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cli", required=True)
    ap.add_argument("--game", required=True)
    ap.add_argument("--out", default="test/扩展/ext_commands.tsv")
    args = ap.parse_args()

    out = run_cli(args.cli, args.game)
    game_root = os.path.join(os.path.abspath(args.game), "")
    hits = collections.defaultdict(lambda: {"cmd": 0, "func": 0, "bare": 0, "site": None})
    for line in out.splitlines():
        for pattern, form in ((RE_CMD, "cmd"), (RE_FUNC, "func"), (RE_BARE, "bare")):
            m = pattern.match(line)
            if not m:
                continue
            path, lineno, _col, name = m.groups()
            rel = path[len(game_root):] if path.startswith(game_root) else path
            row = hits[name]
            row[form] += 1
            if row["site"] is None:
                row["site"] = "%s:%s" % (rel, lineno)
    if not hits:
        sys.exit("没有收集到任何未识别的扩展命令（先确认目录与 cli 参数）")

    kept = read_existing(args.out)
    existing_rows = read_rows(args.out)
    # 文档提取登记的行（first_site 以 doc: 开头）：既不来自装载诊断，也不该被重跑抹掉
    doc_rows = [r for r in existing_rows if r[3].startswith("doc:")]
    rows = []
    for name in sorted(hits, key=lambda n: -(hits[n]["cmd"] + hits[n]["func"] + hits[n]["bare"])):
        row = hits[name]
        kinds = [k for k in ("cmd", "func", "bare") if row[k]]
        kind = "+".join(kinds)
        prev = kept.get(name, {})
        # 可调用性由收集脚本判定（in_scene=0 只登记不调用）；其余列人工维护
        in_scene = "0" if name in NOT_CALLABLE else (prev.get("in_scene") or "1")
        default_status = "xfail: 缺少宿主方法" if name in ("ModelSet", "Chat") else "xfail: 未实现"
        status = prev.get("status") or default_status
        note = prev.get("note") or NOT_CALLABLE.get(name, "")
        total = row["cmd"] + row["func"] + row["bare"]
        rows.append([name, kind, str(total), row["site"],
                     in_scene, status, note])

    # 旧版的装载命中保留为插件调用出处，当前缺口发生在运行期。
    rows.extend(r for r in existing_rows if r[0] in ("ModelSet", "Chat") and r[0] not in hits)

    with io.open(args.out, "w", encoding="utf-8", newline="\n") as fh:
        fh.write("# 由 collect_commands.py 从 test_cli 的装载诊断生成：\n")
        fh.write("#   %s %s --frames 0 --no-stderr-debug\n" % (args.cli, args.game))
        fh.write("# 列：name / kind(cmd|func|bare) / hits(命中行数) / first_site / "
                 "in_scene(1=ERB 场景里调得动) / status(xfail: 原因 或 ok) / note\n")
        fh.write("# 重跑保留 in_scene/status/note；实现了就把它改成 ok 并删掉 XFAIL 断言。\n")
        fh.write("\t".join(HEADER) + "\n")
        for row in rows:
            fh.write("\t".join(row) + "\n")
        if doc_rows:
            fh.write("#\n")
            fh.write("# 以下 %d 行不是收集物：文档（emuera.sk.doc/docs/Reference）有记载、"
                     "eratw 零调用、\n" % len(doc_rows))
            fh.write("# 本移植也没有。first_site 以 `doc:` 开头即表示出处是文档不是 ERB。\n")
            for row in doc_rows:
                fh.write("\t".join(row) + "\n")
    print("写入 %s：%d 个名字" % (args.out, len(rows)))
    for row in rows:
        print("  %-28s %-4s %4s  %s" % (row[0], row[1], row[2], row[3]))


if __name__ == "__main__":
    main()