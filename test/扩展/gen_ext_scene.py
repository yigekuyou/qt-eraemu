#!/usr/bin/env python3
"""把 ext_commands.tsv + ext_calls.tsv 渲染成场景 6（`test/example_ext/ERB/06_*.ERB`）。

为什么场景也要生成：这张清单改一次就要跟着改三处（tsv、场景、文档），手写场景
迟早少一行 —— 而「少一行」的表现是 `[XPASS] 已过期` 和 `in_scene=1 的 X 没在场景里
调用`，看起来像引擎问题，其实是漏抄。生成之后，场景 6 只有一种合法形态：

    test/扩展/ext_commands.tsv   名字、命中数、首见、in_scene、status（收集物）
    test/扩展/ext_calls.tsv      每个名字的调用形态（装载期不会中断的一行）
    test/扩展/sk_docs.tsv        文档出处（写进文件头的注释）
                ↓ gen_ext_scene.py
    test/example_ext/ERB/06_ERATW_COMMANDS.ERB

口径：
  · `in_scene=1` 的每个名字都必须有调用行（缺了直接拒绝生成，不写半张清单）；
  · `in_scene=0` 的名字**一行都不许出现**（写进去会中断脚本，见 README 那张表）；
  · `kind=cmd+func` 的名字两种形态各调一次（`GETSOUNDORBGMINFO`）；
  · 调用行按 group 分段，段标题写清「eratw 在用」还是「只有文档记载」——
    后者是本轮从 emuera.sk.doc 提取出来的（`used=0`），实现 SQL 族时一起做。

用法：
    python3 test/扩展/gen_ext_scene.py            # 写场景
    python3 test/扩展/gen_ext_scene.py --check    # 只核对
"""
import argparse
import io
import os
import sys

sys.dont_write_bytecode = True

HERE = os.path.dirname(os.path.abspath(__file__))
TABLE = os.path.join(HERE, "ext_commands.tsv")
CALLS = os.path.join(HERE, "ext_calls.tsv")
DOCS = os.path.join(HERE, "sk_docs.tsv")
OUT = os.path.join(HERE, os.pardir, "example_ext", "ERB", "06_ERATW_COMMANDS.ERB")
SCENE_NAME = "06_ERATW_COMMANDS.ERB"

# group -> (段标题, 段注)。顺序即文件里的顺序。
GROUPS = [
    ("sql-eratw", "SQL 族（eratw 在用）",
     "真实目录里 400+ 处调用，本移植一条都没有；写法照 emuera.sk.doc 的签名。"),
    ("sql-doc-only", "SQL 族（只有文档记载，eratw 零调用）",
     "从 emuera.sk.doc 的 Reference 提取出来的同一族成员：连接管理、浮点变体、"
     "转义、XML 进出四件套。实现 SQL 族时这些要一起做，只做 eratw 用到的会漏。"),
    ("render", "绘制 / 文本背景 / 位图缓存",
     "全部是「设了就一直生效」的状态型命令，所以每行只是一次开关，不是语义验证。"),
    ("audio", "音频 / 动画计时",
     "BGMCONTROL 与 GETSOUNDORBGMINFO 的真实用法都在这里；文档说音效族「すべて式中関数」，"
     "而 eratw 把 GETSOUNDORBGMINFO 写成语句，两种形态都列一行。"),
    ("input", "输入 / 输入序列",
     "TINPUTNF/TINPUTSNF 是 Emuera 基线（NF = NoFocus，不强推滚动），"
     "SEQUENCEINPUT 是蛇版：下次输入等待时把这一串当用户输入送进去。"),
    ("math", "数值（EM 基线缺失 + Skia 扩展）",
     "UNCHECKED_* 是溢出回绕版；ROUND 是 MidpointRounding.AwayFromZero；"
     "GETPLATFORM 返回 0..5 的平台号。"),
]


def read_rows(path, min_cols):
    rows = []
    with io.open(path, encoding="utf-8") as fh:
        for line in fh:
            if line.startswith("#") or not line.strip():
                continue
            cols = line.rstrip("\n").split("\t")
            if len(cols) < min_cols:
                continue
            rows.append(cols)
    return rows


def load(table, calls, docs):
    names = {}
    for cols in read_rows(table, 6):
        names[cols[0]] = {
            "name": cols[0], "kind": cols[1], "hits": cols[2], "first_site": cols[3],
            "in_scene": cols[4].strip() != "0", "status": cols[5],
            "note": cols[6] if len(cols) > 6 else "",
        }
    call_rows = []
    for cols in read_rows(calls, 4):
        call_rows.append({"name": cols[0], "form": cols[1], "group": cols[2],
                          "call": cols[3], "note": cols[4] if len(cols) > 4 else ""})
    doc = {}
    for cols in read_rows(docs, 9):
        doc[cols[0]] = {"page": cols[1], "icon": cols[2], "used": cols[8]}
    return names, call_rows, doc


def build(table=TABLE, calls=CALLS, docs=DOCS):
    names, call_rows, doc = load(table, calls, docs)
    if not names:
        raise SystemExit("表是空的：%s" % table)

    # 覆盖检查：in_scene=1 必须有调用行；in_scene=0 不许有
    have = {}
    for row in call_rows:
        if row["name"] not in names:
            raise SystemExit("ext_calls.tsv 里的 %s 不在 ext_commands.tsv" % row["name"])
        have.setdefault(row["name"], []).append(row["form"])
    for name, row in sorted(names.items()):
        if row["in_scene"] and name not in have:
            raise SystemExit("%s 是 in_scene=1，但 ext_calls.tsv 没有它的调用行" % name)
        if not row["in_scene"] and name in have:
            raise SystemExit("%s 是 in_scene=0（%s），却在 ext_calls.tsv 里登记了调用"
                             % (name, row["note"] or "脚本里调不到"))
        if row["kind"] == "cmd+func" and name in have and sorted(have[name]) != ["cmd", "func"]:
            raise SystemExit("%s 的 kind=cmd+func，但只有 %s 一种调用形态"
                             % (name, ",".join(sorted(have[name]))))
    for row in call_rows:
        if row["group"] not in dict((g, 1) for g, _, _ in GROUPS):
            raise SystemExit("%s 的 group=%s 没有段标题" % (row["name"], row["group"]))

    sql_doc_only = [r for r in call_rows if r["group"] == "sql-doc-only"]
    sql_used = sorted(set(r["name"] for r in call_rows if r["group"] == "sql-eratw"))
    skipped = [n for n, r in sorted(names.items()) if not r["in_scene"]]

    L = []
    L.append("; 场景 6: eraTW 扩展命令清单")
    L.append(";")
    L.append("; ★ 本文件是生成物：python3 test/扩展/gen_ext_scene.py")
    L.append(";   名字与状态来自 test/扩展/ext_commands.tsv（test_cli 的装载诊断收集来的），")
    L.append(";   每个名字的调用形态来自 test/扩展/ext_calls.tsv，文档出处来自 sk_docs.tsv。")
    L.append(";   改这里没用 —— check_ext_commands.py 会拿生成结果对一遍。")
    L.append(";")
    L.append("; 这一局是**清单**，不是语义验证：表里每个「引擎不认」的扩展名字，按文档/真实")
    L.append("; 用法各调一次。装载期会为每一行报一条诊断，由 test_unified 的 example_ext")
    L.append("; 子任务认出来、对照 tsv 打 [XFAIL] NAME；哪天实现了，诊断消失，子任务改打")
    L.append("; [XPASS] 并要求把 tsv 的 status 改成 ok —— 所以场景不随实现进度改。")
    L.append(";")
    L.append("; 写法约束（实测）：")
    L.append(";   · 指令形态：未识别只是 warn，运行期忽略，脚本继续；")
    L.append(";   · 函数形态：**只能裸写** `NAME(...)`；写进赋值或 %…% 会在运行期抛")
    L.append(";     「未定义的函数」把脚本打断，裸写则整行在装载期作废、跳过；")
    L.append(";   · 不带实参、只能裸写的名字（%s）发不出诊断，" % "、".join(skipped))
    L.append(";     登记成 in_scene=0，本文件里一行都不许出现。")
    L.append(";")
    L.append("; 本文件当前列了 %d 次调用、%d 个名字（SQL 族 %d 个 eratw 在用 + %d 个只有文档）。"
             % (len(call_rows), len(names), len(sql_used), len(set(r["name"] for r in sql_doc_only))))
    L.append("@EXAMPLE_EXT_SCENE_06")
    L.append("#DIM FAILS")
    L.append("")
    L.append("PRINTL == 场景6：eraTW 扩展命令清单（%d 个名字，test_cli 收集 + 文档提取） =="
             % len(names))
    L.append("DRAWLINE")
    L.append("")

    for group, title, note in GROUPS:
        rows = [r for r in call_rows if r["group"] == group]
        if not rows:
            continue
        L.append(";---- %s（%d）----" % (title, len(rows)))
        L.append("; %s" % note)
        for r in rows:
            d = doc.get(r["name"]) or {}
            trail = ""
            if d.get("page") and d["page"] != "-":
                trail = "  ; 文档：docs/Reference/%s.md" % d["page"]
            L.append("%s%s" % (r["call"], trail))
        L.append("")

    L.append(";---- 清单里 in_scene=0、本场景调不动的名字（%d 个）----" % len(skipped))
    for name in skipped:
        row = names[name]
        L.append("; %s：%s" % (name, row["note"] or "脚本里调不到"))
    L.append("; 这些都在 ext_commands.tsv 里登记（in_scene=0），结算时打 [SKIP]。")
    L.append("")
    L.append("PRINTL 清单调用完毕（未实现的名字由 test_unified 按装载诊断标 XFAIL）")
    L.append("")
    L.append("CALL TEST_SUMMARY, FAILS")
    L.append("RETURN FAILS")
    return "\n".join(L) + "\n"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--table", default=TABLE)
    ap.add_argument("--calls", default=CALLS)
    ap.add_argument("--docs", default=DOCS)
    ap.add_argument("--out", default=OUT)
    ap.add_argument("--check", action="store_true")
    args = ap.parse_args()

    text = build(args.table, args.calls, args.docs)
    old = None
    if os.path.exists(args.out):
        with io.open(args.out, encoding="utf-8") as fh:
            old = fh.read()
    if args.check:
        if old != text:
            print("%s 与生成器不一致（改场景请改 ext_calls.tsv，然后跑 gen_ext_scene.py）"
                  % SCENE_NAME)
            return 1
        print("[PASS] %s 与 ext_calls.tsv 同步" % SCENE_NAME)
        return 0
    if old != text:
        with io.open(args.out, "w", encoding="utf-8", newline="\n") as fh:
            fh.write(text)
        print("写入 %s" % SCENE_NAME)
    return 0


if __name__ == "__main__":
    sys.exit(main())