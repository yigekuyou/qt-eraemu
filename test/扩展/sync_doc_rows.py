#!/usr/bin/env python3
"""把 `sk_docs.tsv` 里有文档、`ext_commands.tsv` 里还没登记的名字补成**登记行**。

为什么需要这一步：`ext_commands.tsv` 的采集口径是**装载诊断**（`collect_commands.py`
跑一遍 test_cli，只收「eratw 在用、本移植不认」的名字）。于是「文档里有、eratw 不用」
的族（MAP_ / XML_ / DT_ / AUDIO_ / 数学函数 …）永远进不了表 —— 没有登记行，
`gen_ext_docs.py` 就不会为它们生成逐名文档，`文档缺口` 也就永远是缺口。

本脚本补的正是这一类：一行一个名字，字段全部**可推导、不手写**：

    hits        = 0                                  （eratw 零调用）
    first_site  = doc:Reference/<page>.md            （出处是文档页，不是调用点）
    in_scene    = 0                                  （场景 6 不调用 → 结算打 [SKIP]）
    status      = ok / xfail: 未实现                  （端口有没有这个名字）
    note        = 文档记载（<page>.md）；eratw 零调用

`status` 的判据是「`src/eraengine` `src/eraqt` 里存在 `"NAME"` 字面量」，但**排除
只在 `GameData/ast/csharp_identifier_names.h` 出现的名字** —— 那张表是 C# 声明名清单，
该表里的单独命中只表示兼容名。`BITMAP_CACHE_ENABLE` 的实现登记在 `fork_sk.cpp`。

只追加、不改既有行：已有的 43 行（eratw 调用点 + SQL 手写行）原样保留，顺序也不动，
追加部分按名字排序 —— 这样 `--check` 才能逐字节比对。

用法：
    python3 test/扩展/sync_doc_rows.py            # 写 ext_commands.tsv
    python3 test/扩展/sync_doc_rows.py --check    # 只核对
"""
import argparse
import io
import os
import re
import subprocess
import sys

sys.dont_write_bytecode = True

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
TSV = os.path.join(HERE, "ext_commands.tsv")
SK_DOCS = os.path.join(HERE, "sk_docs.tsv")
CSHARP_NAMES = "csharp_identifier_names.h"

# 追加段的抬头：让下一个人一眼看出这些行不是装载诊断的产物。
MARK = ("# ---- 以下由 sync_doc_rows.py 追加：文档有、eratw 零调用的名字 ----\n"
        "# 列同上面；first_site=doc:<页> 表示出处是文档页而不是调用点；in_scene=0 表示\n"
        "# 场景 6 不调用（结算打 [SKIP]）。这些行由 sk_docs.tsv 推导，别手改。\n")


def read_lines(path):
    with io.open(path, encoding="utf-8") as fh:
        return fh.read().splitlines()


def load_sk_docs(path=SK_DOCS):
    """name -> {page, forms, returns}"""
    rows = {}
    for line in read_lines(path):
        if line.startswith("#") or not line.strip():
            continue
        cols = line.split("\t")
        if len(cols) < 6:
            continue
        rows[cols[0]] = {"page": cols[1], "forms": cols[3], "returns": cols[5]}
    return rows


def load_table(path=TSV):
    """既有行，返回 (头部注释行, 数据行列表, 追加段之后的注释行)。

    文件结构固定为：头部注释 → 装载诊断行（collect_commands.py 产出）→ 追加段 MARK
    → sync_doc_rows.py 追加的行。MARK 之后的行每次重新推导，所以只保留 MARK 之前的部分
    作为「既有行」，否则重跑会把上次追加的结果当成既有行（`--check` 立刻自相矛盾）。
    """
    head, rows, mark = [], [], False
    for line in read_lines(path):
        if line.strip() == MARK.splitlines()[0]:
            mark = True
            continue
        if mark:
            continue
        if line.startswith("#") or not line.strip():
            if not rows:
                head.append(line)
            continue
        rows.append(line)
    return head, rows


def name_of(line):
    return line.split("\t")[0]


def implemented(names):
    """端口有没有这个名字（字面量判据；只在 C# 名清单里的不算）。

    标准 PRINT 后缀由 AstBuilder::printInfo 按组合规则识别，源码不需要为
    每个变体重复写名字。因此这些核心变体也必须纳入同步判据。
    """
    print_suffixes = {
        "PRINTFORMN", "PRINTFORMSN", "PRINTN", "PRINTSN", "PRINTVN",
    }
    if not names:
        return set()
    dirs = [os.path.join(ROOT, d) for d in ("src/eraengine", "src/eraqt")
            if os.path.isdir(os.path.join(ROOT, d))]
    tmp = os.path.join(HERE, ".sync_quoted")
    io.open(tmp, "w", encoding="utf-8").write(
        "\n".join('"%s"' % n for n in names) + "\n")
    try:
        out = subprocess.run(["grep", "-rHoF", "-f", tmp] + dirs,
                             capture_output=True, text=True).stdout
    finally:
        os.remove(tmp)
    hits = {}
    for line in out.splitlines():
        if ":" not in line:
            continue
        path, _, hit = line.rpartition(":")
        hits.setdefault(hit.strip('"'), set()).add(path)
    # 只在 csharp_identifier_names.h 里出现的 = 认名不实现。
    # PRINT 后缀的实现位于 AstBuilder::printInfo，不依赖逐名字面量。
    return ({n for n, ps in hits.items()
             if not all(os.path.basename(p) == CSHARP_NAMES for p in ps)}
            | (print_suffixes & set(names)))


def kind_of(info):
    forms = info["forms"]
    if forms == "both":
        return "cmd+func"
    if forms in ("cmd", "func"):
        return forms
    # 文档没写形态：返回值 `なし`/`void`/空 → 只可能是命令
    return "cmd" if info["returns"] in ("", "なし", "void") else "func"


def build():
    docs = load_sk_docs()
    head, rows = load_table()
    known = {name_of(r) for r in rows}
    todo = sorted(n for n in docs if n not in known)
    impl = implemented(todo)

    added = []
    for name in todo:
        info = docs[name]
        status = "ok" if name in impl else "xfail: 未实现"
        added.append("\t".join([
            name,
            kind_of(info),
            "0",
            "doc:Reference/%s.md" % info["page"] if info["page"] != "-" else "doc:-",
            "0",
            status,
            "文档记载（%s.md）；eratw 零调用" % info["page"] if info["page"] != "-"
            else "文档未收录（名单表有、没有专页）；eratw 零调用",
        ]))
    return head, rows, added


def render(head, rows, added):
    out = list(head)
    out += rows
    if added:
        out.append(MARK.rstrip("\n"))
        out += added
    return "\n".join(out) + "\n"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--check", action="store_true")
    args = ap.parse_args()

    if not os.path.exists(SK_DOCS):
        print("[SKIP] 没有 sk_docs.tsv（先跑 extract_sk_docs.py）")
        return 0
    head, rows, added = build()
    md = render(head, rows, added)

    if args.check:
        old = io.open(TSV, encoding="utf-8").read() if os.path.exists(TSV) else ""
        if old != md:
            print("[FAIL] ext_commands.tsv 没有跟上 sk_docs.tsv（重跑 sync_doc_rows.py）")
            return 1
        print("[OK] ext_commands.tsv 与 sk_docs.tsv 一致（既有 %d 行 + 文档补 %d 行）"
              % (len(rows), len(added)))
        return 0

    io.open(TSV, "w", encoding="utf-8", newline="\n").write(md)
    print("写出 ext_commands.tsv：既有 %d 行 + 文档补 %d 行 = %d 行"
          % (len(rows), len(added), len(rows) + len(added)))
    return 0


if __name__ == "__main__":
    sys.exit(main())