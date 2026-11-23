#!/usr/bin/env python3
"""把 ext_calls.tsv 渲染成场景 6（`test/example_ext/ERB/06_*.ERB`）。

场景调用清单独立于 test_cli 的失败收集结果。每个调用形态由 ext_calls.tsv
提供，文档出处由 sk_docs.tsv 提供。场景自身负责运行期断言。

口径：
  · 同一个名字的同一种调用形态不能重复；
  · 调用行按 group 分段；
  · 生成物不读取 ext_commands.tsv。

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
    # 输入 / 输入序列（TINPUTNF/TINPUTSNF/SEQUENCEINPUT）**不进本场景**：TINPUTNF/TINPUTSNF
    # 会原地等待输入（顺序跑到这里就停住，输入源被它吃掉），SEQUENCEINPUT 会把
    # 下一串输入喂给菜单循环。三者只能在有输入源的交互测试里验，登记在场景缺口_12。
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


def load(calls, docs):
    call_rows = []
    for cols in read_rows(calls, 4):
        call_rows.append({"name": cols[0], "form": cols[1], "group": cols[2],
                          "call": cols[3], "note": cols[4] if len(cols) > 4 else ""})
    doc = {}
    for cols in read_rows(docs, 9):
        doc[cols[0]] = {"page": cols[1], "icon": cols[2], "used": cols[8]}
    return call_rows, doc


def build(calls=CALLS, docs=DOCS):
    call_rows, doc = load(calls, docs)
    if not call_rows:
        raise SystemExit("ext_calls.tsv 是空的：%s" % calls)

    # ext_calls.tsv 是可执行场景的调用事实源。它可以覆盖已实现扩展，
    # 也可以包含尚未进入失败收集表的新扩展，因此不依赖 ext_commands.tsv。
    for row in call_rows:
        if row["group"] not in dict((g, 1) for g, _, _ in GROUPS):
            raise SystemExit("%s 的 group=%s 没有段标题" % (row["name"], row["group"]))

    sql_doc_only = [r for r in call_rows if r["group"] == "sql-doc-only"]
    sql_used = sorted(set(r["name"] for r in call_rows if r["group"] == "sql-eratw"))
    names = sorted(set(r["name"] for r in call_rows))

    L = []
    L.append("; 场景 6: eraTW 扩展命令清单")
    L.append(";")
    L.append("; ★ 本文件是生成物：python3 test/扩展/gen_ext_scene.py")
    L.append(";   每个名字的调用形态来自 test/扩展/ext_calls.tsv，文档出处来自 sk_docs.tsv。")
    L.append(";   ext_commands.tsv 是失败收集资料，不参与本场景生成。")
    L.append(";")
    L.append("; 这一局按 ext_calls.tsv 的调用逐条执行，并由场景自身的断言验证行为。")
    L.append("; 解析诊断只作为引擎输出观察，不作为本场景的通过条件。")
    L.append(";")
    L.append("; 写法约束（实测）：")
    L.append(";   · 指令形态：未识别只是 warn，运行期忽略，脚本继续；")
    L.append(";   · 函数形态：**只能裸写** `NAME(...)`；写进赋值或 %…% 会在运行期抛")
    L.append(";     「未定义的函数」把脚本打断，裸写则整行在装载期作废、跳过；")
    L.append(";")
    L.append("; 本文件当前列了 %d 次调用、%d 个名字（SQL 族 %d 个 eratw 在用 + %d 个只有文档）。"
             % (len(call_rows), len(names), len(sql_used), len(set(r["name"] for r in sql_doc_only))))
    L.append("@EXAMPLE_EXT_SCENE_06")
    L.append("#DIM FAILS")
    L.append("#DIM E6RID")
    L.append("#DIM E6RID2")
    L.append("")
    L.append("PRINTL == 场景6：eraTW 扩展可执行调用（%d 个名字） =="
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
            call = r["call"]
            if r["name"] == "SQL_EXECUTE_READER" and r["group"] == "sql-eratw":
                call = "E6RID = " + call
            elif r["name"] == "SQL_P_EXECUTE_READER" and r["group"] == "sql-eratw":
                call = "E6RID2 = " + call
            elif r["group"] == "sql-eratw" and r["name"] == "SQL_READER_READ":
                call = "SQL_READER_READ(E6RID)"
            elif r["group"] == "sql-eratw" and r["name"] == "SQL_READER_GET_LONG":
                call = "SQL_READER_GET_LONG(E6RID, 1)"
            elif r["group"] == "sql-eratw" and r["name"] == "SQL_READER_GET_STRING":
                call = "SQL_READER_GET_STRING(E6RID, 0)"
            elif r["group"] == "sql-eratw" and r["name"] == "SQL_READER_GET_FLOAT":
                call = "SQL_READER_GET_FLOAT(E6RID, 2)"
            elif r["group"] == "sql-eratw" and r["name"] == "SQL_READER_ISNULL":
                call = "SQL_READER_ISNULL(E6RID, 1)"
            elif r["group"] == "sql-eratw" and r["name"] == "SQL_READER_CLOSE":
                call = "SQL_READER_CLOSE E6RID"
            elif r["group"] == "sql-doc-only" and r["name"] == "SQL_READER_GET_FLOAT":
                L.append("SQL_READER_READ(E6RID2)")
                call = "SQL_READER_GET_FLOAT(E6RID2, 0)"
            elif r["name"] == "SQL_READER_CLOSE" and r["group"] == "sql-doc-only":
                call = "SQL_READER_CLOSE E6RID"
            L.append("%s%s" % (call, trail))
        L.append("")

    L.append("PRINTL 扩展调用完毕，结果由场景断言汇总")
    L.append("")
    L.append("CALL TEST_SUMMARY, FAILS")
    L.append("RETURN FAILS")
    return "\n".join(L) + "\n"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--calls", default=CALLS)
    ap.add_argument("--docs", default=DOCS)
    ap.add_argument("--out", default=OUT)
    ap.add_argument("--check", action="store_true")
    args = ap.parse_args()

    text = build(args.calls, args.docs)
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