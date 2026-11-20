#!/usr/bin/env python3
"""核对「文档记载的扩展」与「本目录的记录」之间的差集，写成 文档缺口.md。

为什么要有这一步：`ext_commands.tsv` 的采集口径是**装载诊断** —— 只有「eratw 在用、
本移植不认」的名字才会进表，外加 `extract_sk_docs.py` 的 `DOC_ONLY` 手写白名单
（目前只有 11 个 SQL 名字）。于是「文档有、eratw 不用、移植也没有」的整族名字
谁都不会想起 —— MAP_ 族就是这么被漏掉的（`MAP_CREATE`…`MAP_FINDKEY` 18 个，
一个都没进过记录）。本脚本把这条口径盲区摊开成一张可核对的表。

数据源：

    · `docs/Reference/README.md` —— 官方 `命令・式中関数の一覧`，每行带来源图标
      （Iconeramaker / IconEmuera / IconEM / IconEE / Icondotnet / IconSK / Iconetc）。
      取 `SK` `EM` `EE` `dotnet` `etc` 五类 = **扩展**（Emuera 基线由端口核心承担，
      不在本目录的「扩展」口径里）。
    · `ext_commands.tsv` + `sk_docs.tsv` —— 本目录已有的记录（43 个名字）。
    · `src/eraengine` `src/eraqt` —— 端口是否实现了这个名字（找字符串字面量 `"NAME"`）。

产出三类：

    A 文档有 / 端口无 / 记录无   —— 真缺口，同 MAP_，实现前没有任何人知道它缺
    B 文档有 / 端口有 / 记录无   —— 功能在，语义记录缺（场景 1–5 覆盖，但没进 sk_docs）
    C 记录名反向核对             —— 43 个名字里哪些文档查不到、SQL 族是否整族齐

用法：

    python3 test/扩展/scan_doc_coverage.py            # 写 文档缺口.md
    python3 test/扩展/scan_doc_coverage.py --check    # 只核对，漂了返回 1
    ERA_SK_DOCS=/path/to/emuera.sk.doc python3 ...    # 换文档源
"""
import argparse
import io
import os
import re
import subprocess
import sys
from collections import OrderedDict

sys.dont_write_bytecode = True

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
DEFAULT_SRC = "/tmp/logs/emuera.sk.doc"
OUT = os.path.join(HERE, "文档缺口.md")

EXT_ICONS = {"SK", "EM", "EE", "dotnet", "etc"}
ICON_NOTE = {
    "SK": "Skia（SkiaSharp 版）",
    "EM": "EM（EvilMask 版）",
    "EE": "EE（Enter's Edition）",
    "dotnet": "Emuera.NET",
    "etc": "其他贡献者",
}
LINK = re.compile(r"\[(?:<code>(.*?)</code>|`([^`]*)`)\]\(\./([^)]*)\)")


def load_table():
    """README.md 的名单表 → OrderedDict[name] = {icons, pages}。"""
    path = os.path.join(SRC, "docs", "Reference", "README.md")
    table = OrderedDict()
    for line in io.open(path, encoding="utf-8"):
        if not line.startswith("|") or "](" not in line:
            continue
        icons = set(re.findall(r"Icon([A-Za-z]+)\.webp", line))
        if not icons:
            continue
        found = LINK.findall(line)
        if not found:
            continue
        code, tick, page = found[-1]
        name = (code or tick).replace("\\|", "|").strip()
        for concrete in explode(name):
            row = table.setdefault(concrete, {"icons": set(), "pages": set()})
            row["icons"] |= icons
            row["pages"].add(page[:-3] if page.endswith(".md") else page)
    return table


def explode(name):
    """把名单表里的多形态写法展开成具体名字。

    `HTML_PRINT(C|LC)` → HTML_PRINTC / HTML_PRINTLC；
    `PRINT(|V|S|FORM|FORMS)N` → PRINTN / PRINTVN / …（组内可空 = 该形态可省）。
    """
    m = re.search(r"\(([^()]*)\)", name)
    if not m:
        return [name]
    out = []
    for alt in m.group(1).split("|"):
        out += explode(name[:m.start()] + alt + name[m.end():])
    return out


def load_record():
    """本目录的记录：ext_commands.tsv ∪ sk_docs.tsv。"""
    names = OrderedDict()
    for fn in ("ext_commands.tsv", "sk_docs.tsv"):
        path = os.path.join(HERE, fn)
        if not os.path.exists(path):
            continue
        for i, line in enumerate(io.open(path, encoding="utf-8")):
            if i == 0 or line.startswith("#") or not line.strip():
                continue
            names[line.split("\t")[0]] = fn
    return names


def grep_alternation(patterns, paths, boundary=False):
    """一次 grep 拿到 map: 命中串 → 命中文件集合。

    boundary=False：朴素字面量（用于 `"NAME"` 这种自带定界符的串）；
    boundary=True ：加 `(?<![A-Za-z0-9_])…(?![A-Za-z0-9_])`，避免 `MAP_SET` 命中
                    `ODEKAKEMAP_SETTING`、`SIN` 命中 `SINGLE` 这类子串假阳性。
    """
    if boundary:
        # GNU grep 的 -P 只吃**一个**模式串（-f 多行会直接报错），所以拼成一条
        # 带捕获的交替式；-o 打出来的命中串仍然是名字本身，可以直接反查。
        pat = r"(?<![A-Za-z0-9_])(%s)(?![A-Za-z0-9_])" % "|".join(patterns)
        out = subprocess.run(["grep", "-rHoP", pat] + paths,
                             capture_output=True, text=True).stdout
    else:
        tmp = os.path.join(os.path.dirname(OUT), ".scan_quoted")
        io.open(tmp, "w", encoding="utf-8").write("\n".join(patterns) + "\n")
        try:
            out = subprocess.run(["grep", "-rHoF", "-f", tmp] + paths,
                                 capture_output=True, text=True).stdout
        finally:
            os.remove(tmp)
    hits = {}
    for line in out.splitlines():
        if ":" not in line:
            continue
        path, _, hit = line.rpartition(":")
        hits.setdefault(hit, set()).add(path)
    return hits


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--check", action="store_true")
    ap.add_argument("--src", default=os.environ.get("ERA_SK_DOCS", DEFAULT_SRC))
    args = ap.parse_args()

    global SRC
    SRC = args.src
    if not os.path.isdir(os.path.join(SRC, "docs", "Reference")):
        print(f"[SKIP] 文档源不在：{SRC}（设 ERA_SK_DOCS 换源）")
        return 0

    table = load_table()
    record = load_record()
    src_dirs = [os.path.join(ROOT, d) for d in ("src/eraengine", "src/eraqt")
                if os.path.isdir(os.path.join(ROOT, d))]

    ext_names = [n for n, r in table.items() if r["icons"] & EXT_ICONS]
    unrecorded = [n for n in ext_names if n not in record]
    plain = [n for n in unrecorded if not re.search(r"[()|]", n)]
    impl = grep_alternation(['"%s"' % n for n in plain], src_dirs)
    implemented = {n for n in plain if '"%s"' % n in impl}

    gap = [n for n in unrecorded if n not in implemented]           # A 真缺口
    semantic = [n for n in unrecorded if n in implemented]          # B 记录缺

    used = grep_alternation(gap + semantic, [os.path.join(ROOT, "eraTW", "ERB")],
                            boundary=True) \
        if os.path.isdir(os.path.join(ROOT, "eraTW", "ERB")) else {}
    used_by = {}
    for hit, paths in used.items():
        used_by[hit] = sorted(paths)[0].replace(ROOT + "/", "")

    md = render(table, record, ext_names, gap, semantic, used_by)
    if args.check:
        old = io.open(OUT, encoding="utf-8").read() if os.path.exists(OUT) else ""
        if old != md:
            print(f"[FAIL] {os.path.relpath(OUT, ROOT)} 与文档源/tsv/源码不一致，"
                  f"重跑本脚本")
            return 1
        print(f"[OK] 文档缺口.md 与源一致（{len(gap)} 真缺口 / "
              f"{len(semantic)} 记录缺）")
        return 0

    io.open(OUT, "w", encoding="utf-8", newline="\n").write(md)
    print(f"写出 {os.path.relpath(OUT, ROOT)}："
          f"A 真缺口 {len(gap)} / B 记录缺 {len(semantic)} / 记录 {len(record)}")
    return 0


def by_page(names, table):
    pages = OrderedDict()
    for n in names:
        for p in sorted(table[n]["pages"]):
            pages.setdefault(p, []).append(n)
            break
    return OrderedDict(sorted(pages.items()))


def render(table, record, ext_names, gap, semantic, used_by):
    out = io.StringIO()
    w = out.write
    w("# 文档缺口：还没进记录的名字\n\n")
    w("> 由 `scan_doc_coverage.py` 生成，**别手改**（`--check` 会逐字比对）。\n"
      "> 口径：`docs/Reference/README.md` 里带 `SK`/`EM`/`EE`/`dotnet`/`etc` 图标的名字\n"
      "> = 扩展；记录 = `ext_commands.tsv` ∪ `sk_docs.tsv`；实现 = `src/` 里存在\n"
      "> `\"NAME\"` 字面量。\n\n")

    w("## 结论\n\n")
    w(f"- 文档名字总数 **{len(table)}**，其中带扩展图标 **{len(ext_names)}**；\n")
    w(f"- 本目录已记录 **{len(record)}**，覆盖其中 "
      f"**{len(ext_names) - len(gap) - len(semantic)}** 个；\n")
    w(f"- **A 真缺口 {len(gap)} 个**：文档有、端口无、记录也无 —— 没人知道它缺（MAP_ 就属于这类）；\n")
    w(f"- **B 记录缺 {len(semantic)} 个**：端口已实现，但没进 `sk_docs.tsv` / 逐名文档；\n")
    w(f"- B 里 eraTW 真在用的 **{len([n for n in semantic if n in used_by])}** 个，"
      f"A 里 eraTW 在用的 **{len([n for n in gap if n in used_by])}** 个。\n\n")

    w("## A. 真缺口：文档有 / 端口无 / 记录无\n\n")
    w("同 MAP_ 的漏法：`collect_commands.py` 只收装载诊断，eratw 不用的名字永远进不来；\n"
      "`extract_sk_docs.py` 的 `DOC_ONLY` 白名单又只点了 SQL。下面这些要么整族补进\n"
      "`DOC_ONLY`，要么明确写「不做」。\n\n")
    w("| 页（族） | 个数 | 名字 | 图标 |\n|---|---:|---|---|\n")
    for page, names in by_page(gap, table).items():
        cell = " ".join(f"`{n}`" for n in names)
        icons = "/".join(sorted({i for n in names for i in table[n]["icons"] & EXT_ICONS}))
        w(f"| `{page}` | {len(names)} | {cell} | {icons} |\n")

    w("\n")
    from collections import Counter
    src_count = Counter(i for n in gap for i in table[n]["icons"] & EXT_ICONS)
    w("来源分布：" + "、".join(f"{ICON_NOTE[i]} {c} 个"
                          for i, c in sorted(src_count.items(), key=lambda kv: -kv[1])) + "。\n")
    w("整族缺席的族（同 MAP_ 的漏法）一眼可见：上表里每行就是一个族 —— "
      "只要 `DOC_ONLY` 不加它们，`sk_docs.tsv` 永远不会有这些名字。\n\n")

    w("## B. 记录缺：端口已实现，但没进 `sk_docs.tsv`\n\n")
    w("这些名字在 `src/` 里有实现（多数由场景 1–5 的断言覆盖过），但它们没有逐名文档，\n"
      "也没有文档提取的签名/参数/示例。要补语义时按族一起补，别单点补。\n\n")
    w("| 页（族） | 个数 | 名字 |\n|---|---:|---|\n")
    for page, names in by_page(semantic, table).items():
        cell = " ".join(f"`{n}`" for n in names)
        w(f"| `{page}` | {len(names)} | {cell} |\n")

    used_sem = [n for n in semantic if n in used_by]
    used_gap = [n for n in gap if n in used_by]
    if used_sem or used_gap:
        w("\n**eratw 真在用的（优先补记录，因为调用点观察现成）：**\n\n")
        for n in used_gap:
            w(f"- `{n}` —— **未实现**，首见 `{used_by[n]}`\n")
        for n in used_sem:
            w(f"- `{n}` —— 已实现，首见 `{used_by[n]}`\n")

    w("\n## C. 已记录的 43 名反向核对\n\n")
    missing_doc = [n for n in record if n not in table]
    w(f"- 记录里 {len(record)} 个名字，文档名单表查不到的 **{len(missing_doc)}** 个：")
    w("、".join(f"`{n}`" for n in missing_doc) + "（`ModelSet`/`Chat` 是\n"
      "  `plugins/ChatCallSharp.dll` 的方法；`TINPUTNF`/`TINPUTSNF` 是页内变体，\n"
      "  名单表只列了 `TINPUT` 形态）\n")
    sql_doc = [n for n in table if n.startswith("SQL_")]
    sql_rec = [n for n in record if n.startswith("SQL_")]
    w(f"- SQL 族：文档 **{len(sql_doc)}** 个 / 记录 **{len(sql_rec)}** 个 / 差集 "
      f"**{sorted(set(sql_doc) ^ set(sql_rec)) or '无'}** —— 整族齐。\n")
    w("\n## D. 口径边界\n\n")
    w("本表只用 `docs/Reference/README.md` 的名单表。逐页核对过一次：页内独有的名字只有\n"
      "`TINPUTNF` `TINPUTSNF` `TONEINPUTNF` `TONEINPUTSNF`（Emuera 基线，且已在记录里）\n"
      "和 `PRINTDATA` 的 `DATA`/`ENDDATA` 这类控制词；扩展侧没有页内独有、名单表漏收的名字\n"
      "（`HTML_PRINTC`/`HTML_PRINTLC` 是名单表的多形态写法，已展开计入）。\n")

    w("\n## E. 怎么用这份表\n\n")
    w("1. **A 类**按族决策：整族进 `DOC_ONLY`（`extract_sk_docs.py`）→ 重跑提取 →\n"
      "   在 `ext_commands.tsv` 里记 `xfail: 未实现`、`in_scene=0`，或直接记「不做」；\n"
      "2. **B 类**等该族有实现动作时一起补，别为它们单开一轮；\n"
      "3. 改完重跑本脚本，`文档缺口.md` 的 diff 就是本轮缩小了多少盲区。\n")
    return out.getvalue()


if __name__ == "__main__":
    sys.exit(main())