#!/usr/bin/env python3
"""从 emuera.sk.doc（蛇版官方文档）里提取扩展名字的**结构化事实**，写成 sk_docs.tsv。

为什么要这一步：`ext_commands.tsv` 说的是「eratw 真实目录在用、本移植不认」，
它只有名字、命中数与首见位置 —— 语义全靠猜（本目录早先的逐名文档里到处是
「推定 / 无依据」）。`emuera.sk.doc` 的 `docs/Reference/*.md` 给了权威签名、
返回值、参数表、形态（命令 / 式中関数）和可运行示例，这些是可以结构化搬过来的
**事实**，不该在 44 篇文档里手抄一遍。

提取的东西（每行一个名字）：

    name     标识符
    page     出处页（docs/Reference/<page>.md，页内 `# 标题` 就是名字族）
    icon     文档给这名字打的来源图标（SK / EM / EE / dotnet / Emuera / eramaker …）
    forms    形态，取自该页提示或 Skia 变更说明：both / cmd / func / -（未说明）
    args     参数列（原样，反引号去掉）
    returns  返回列（原样）
    sig      `{ #language-erbapi }` 块里属于这个名字的签名行，多条用 ` ; ` 连接
    example  该页 `!!! example` 块的落盘路径（sk_examples/<NAME>.erb），没有则为空
    used     1 = ext_commands.tsv 里有 eratw 诊断记录；0 = 无诊断记录
    skia     该页 `!!! skia` 变更块压成一行（空 = 文档没写 Skia 改了什么）
    hint     该页 hint 原话（截断）

**不搬散文**：API 正文留在文档里（逐名 md 只引 `page`），这里只搬可机读的字段，
免得同一段话在仓库里出现两份、然后开始互相矛盾。示例是唯一整段搬过来的东西 ——
它是文档自己给的可运行写法，正是逐名文档「用法」要的上下文。

数据源在仓库外（`/tmp/logs/emuera.sk.doc`），所以：

    · 源目录不在 → 本脚本**跳过**（返回 0 并说明），不把「机器上没这份文档」
      变成红色失败；
    · 源目录在 → `--check` 逐字段比对 sk_docs.tsv 与 sk_examples/，漂了就红。

用法：
    python3 test/扩展/extract_sk_docs.py            # 写 sk_docs.tsv + sk_examples/
    python3 test/扩展/extract_sk_docs.py --check    # 只核对
    ERA_SK_DOCS=/path/to/emuera.sk.doc python3 ...  # 换源
"""
import argparse
import io
import os
import re
import sys

sys.dont_write_bytecode = True

HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_SRC = "/tmp/logs/emuera.sk.doc"
REF_DIR = os.path.join("docs", "Reference")
OUT_TSV = os.path.join(HERE, "sk_docs.tsv")
OUT_EX = os.path.join(HERE, "sk_examples")
TABLE = os.path.join(HERE, "ext_commands.tsv")

# 文档里记载、但 eratw 一次都没用过、本移植也一条都没有的名字。
# 为什么单独列：这些是「实现 SQL 族时必须一起做」的成员，只看 eratw 的命中数
# 会漏掉它们（连接管理、浮点变体、转义、XML 进出四件套）。它们的 used=0。
DOC_ONLY = [
    "SQL_CONNECTION_OPEN", "SQL_DISCONNECT", "SQL_ESCAPE",
    "SQL_EXECUTE_SCALAR_LONG", "SQL_EXECUTE_SCALAR_FLOAT",
    "SQL_P_EXECUTE_SCALAR_FLOAT",
    "SQL_READER_GET_FLOAT",
    "SQL_IMPORT_DT_XML", "SQL_EXPORT_MAP_XML", "SQL_EXPORT_DT_XML",
    "SQL_IMPORT_XML_CUSTOM",
]

# 扩展图标 = 扩展命令（Emuera 基线由端口核心承担，不进「扩展」口径）。
EXT_ICONS = ("SK", "EM", "EE", "dotnet", "etc")

HEADER = ["#name", "page", "icon", "forms", "args", "returns", "sig",
          "example", "used", "skia", "hint"]

RE_TBL_NAME = re.compile(r"\[`([A-Za-z_][A-Za-z0-9_]*)`\]\(\./([A-Za-z0-9_]+)\.md\)")
RE_ICON = re.compile(r"Icon([A-Za-z]+)\.webp")
RE_FENCE = re.compile(r"^(\s*)```(.*)$")
RE_SIG = re.compile(r"^\s*(?:(?:int|str|float|long|string|void|integer|bool)"
                    r"(?:/float)?\s+)?([A-Z][A-Za-z0-9_]*)")
RE_HINT_BOTH = ("両方対応", "両方に対応")
RE_HINT_CMD = ("命令のみ",)
RE_HINT_FUNC = ("式中関数として", "すべて式中関数")


def forms_from(text):
    """从一段文档原话里读出形态。更具体的「…のみ」优先于笼统的「両方対応」。"""
    flat = re.sub(r"\s+", " ", text)
    if re.search(r"式中関数としては(?:呼び出せ|使用でき)ません", flat):
        return "cmd"
    if "式中関数のみ" in flat or "式中関数としては" in flat:
        return "func"
    if "命令構文のみ" in flat or "命令のみ" in flat or "命令としてのみ" in flat:
        return "cmd"
    if "両方対応" in flat or "両方に対応" in flat:
        return "both"
    if "式中関数として" in flat:
        return "func"
    return ""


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


RE_ROW_LINK = re.compile(r"\[(?:<code>(.*?)</code>|`([^`]*)`)\]\(\./([^)]*)\)")


def readme_ext_names(src):
    """`docs/Reference/README.md` 里带扩展图标的名字（**全部**，不只 eratw 在用 / DOC_ONLY）。

    为什么要全量：`ext_commands.tsv` 的采集口径是装载诊断，只有「eratw 在用、端口不认」
    的名字才进表；`DOC_ONLY` 又是手写白名单。于是「文档有、eratw 不用」的整族名字
    （MAP_ / XML_ / DT_ / AUDIO_ …）谁都不会想起 —— 逐名文档也就永远缺一篇。
    这里按名单表的图标一次性把**所有**扩展名字捞进来，逐名文档由 gen_ext_docs.py 渲染。
    """
    path = os.path.join(src, REF_DIR, "README.md")
    names = set()
    if not os.path.exists(path):
        return names
    with io.open(path, encoding="utf-8") as fh:
        for line in fh:
            if not line.startswith("|") or "](" not in line:
                continue
            if not any("Icon%s.webp" % i in line for i in EXT_ICONS):
                continue
            found = RE_ROW_LINK.findall(line)
            if not found:
                continue
            code, tick, _page = found[-1]
            names.update(explode((code or tick).replace("\\|", "|").strip()))
    return names


def read_table_names(path):
    """ext_commands.tsv 里**在 eratw 真有调用点**的名字（used 列的来源）。

    表里还有 first_site 以 `doc:` 开头的行 —— 那是本脚本反过来登记的「只有文档记载」，
    不能算 used，否则提取物自己会把自己标成「真在用」。
    """
    names = []
    if not os.path.exists(path):
        return names
    with io.open(path, encoding="utf-8") as fh:
        for line in fh:
            if line.startswith("#") or not line.strip():
                continue
            cols = line.rstrip("\n").split("\t")
            if len(cols) < 4 or not cols[0]:
                continue
            if cols[3].startswith("doc:"):
                continue
            names.append(cols[0])
    return names


def split_blocks(text):
    """把页面切成 (kind, quote, body) 的块：`!!! x "q"` 起、四空格缩进为其体。"""
    blocks = []
    cur = None
    for line in text.splitlines():
        m = re.match(r'^!!!\s+(\w+)(?:\s+"([^"]*)")?\s*$', line)
        if m:
            cur = (m.group(1), m.group(2) or "", [])
            blocks.append(cur)
            continue
        if cur is not None:
            if line.strip() == "" or line.startswith(("    ", "\t")):
                cur[2].append(line)
                continue
            cur = None
    return blocks


def fenced(body_lines, want_lang=""):
    """从块体里取出 fenced code 块的内容（去掉每行四空格缩进）。"""
    out = []
    inside = False
    for raw in body_lines:
        line = raw[4:] if raw.startswith("    ") else raw.lstrip("\t")
        m = RE_FENCE.match(line)
        if m:
            if not inside:
                lang = m.group(2)
                # `language-erb` 是 erb 代码块，`language-erbapi` 是签名块 —— 别混
                if want_lang and (want_lang not in lang or "erbapi" in lang) \
                        and not (want_lang == "language-erbapi" and "erbapi" in lang):
                    inside = None          # 跳过不想要的 fence
                    continue
                inside = True
                cur = []
                out.append(cur)
                continue
            if inside is True:
                inside = False
                continue
            if inside is None:
                inside = False
                continue
        if inside is True:
            cur.append(line)
    return out


def parse_page(path, page, wanted):
    """一页里属于 wanted 的那些名字的表格行与签名。"""
    with io.open(path, encoding="utf-8") as fh:
        text = fh.read()
    lines = text.splitlines()
    rows = {}
    for line in lines:
        if not line.startswith("|"):
            continue
        m = RE_TBL_NAME.search(line)
        if not m or m.group(1) not in wanted:
            continue
        name = m.group(1)
        cells = [c.strip() for c in line.strip().strip("|").split("|")]
        # 单元格：| 函数名 | 引数 | 戻り値 |
        icons = RE_ICON.findall(line)
        args = cells[1] if len(cells) > 1 else ""
        rets = cells[2] if len(cells) > 2 else ""
        rows[name] = {
            "icon": icons[0] if icons else "",
            "args": args.replace("`", ""),
            "returns": rets.replace("`", ""),
        }

    blocks = split_blocks(text)
    # 签名：所有 erbapi 块里，行首（可带返回类型）就是该名字的行
    sigs = {n: [] for n in rows}
    for kind, quote, body in blocks:
        if kind != "info":
            continue
        for chunk in fenced(body, "language-erbapi"):
            for line in chunk:
                s = line.strip()
                if not s:
                    continue
                m = RE_SIG.match(s)
                if m and m.group(1) in sigs:
                    sigs[m.group(1)].append(re.sub(r"\s+", " ", s))

    # Skia 改了什么（类 C：语义变化）
    skia = ""
    for kind, quote, body in blocks:
        if kind != "skia":
            continue
        flat = " ".join(l.strip() for l in body if l.strip())
        skia = re.sub(r"\s+", " ", flat)[:300]
        break

    # 形态：先看 hint 原话，再看正文（文档把「命令構文のみ対応」「式中関数として
    # 使用できます」这类话放在 warning / 段落里，不一定有 hint 块）。
    hint = ""
    for kind, quote, body in blocks:
        if kind != "hint":
            continue
        hint = " ".join(l.strip() for l in body if l.strip())
        break
    def page_forms(name):
        """这个名字的形态证据：hint（先看点了名的那句）→ 含名字的块正文 → 返回值。"""
        # Skia 变更表与源码都明确只注册命令，优先于本页互相矛盾的 hint。
        if name == "BITMAP_CACHE_ENABLE" and "Skia版では命令に再実装" in skia:
            return "cmd"
        if hint:
            probe = hint
            if name in hint:
                # hint 里点了名的（「SETANIMETIMERは命令のみ。GETANIMETIMERは両方」），
                # 只看提到这个名字的那一句，别拿邻句的形态硬套。
                probe = " ".join(s for s in re.split(r"(?<=。)", hint) if name in s)
            got = forms_from(probe)
            if got:
                return got
        single = len(rows) == 1
        for kind, quote, body in blocks:
            flat = re.sub(r"\s+", " ", " ".join(l.strip() for l in body if l.strip()))
            if not (single or any(n in flat for n in rows)):
                continue
            got = forms_from(flat)
            if got:
                return got
        # 最后一层：返回值列说 `なし`/`void` 的只可能是命令
        if rows[name]["returns"].rstrip("⁰¹²³⁴⁵⁶⁷⁸⁹") in ("なし", "void", ""):
            return "cmd"
        return "-"

    # 示例：页里第一个 example 块的 erb 代码；没有 example 块就往回退到页里
    # 第一个 ```erb fence（TINPUTNF 的「典型的な用途」就是这么写的）。
    example = []
    for kind, quote, body in blocks:
        if kind != "example":
            continue
        chunks = fenced(body, "language-erb")
        if chunks:
            example = chunks[0]
            break
    if not example:
        for chunk in fenced([l for l in lines], "language-erb"):
            if chunk:
                example = chunk
                break

    if page == "DT_SERIALIZATION":
        # DATA 是本移植的保留名。沿用已提交的往返示例别名与行号。
        rename = {
            "#DIMS data": "#DIMS dataXml",
            "data '= DT_TOXML(\"db\", schema)": "dataXml '= DT_TOXML(\"db\", schema)",
            'DT_FROMXML "db", schema, data': 'DT_FROMXML "db", schema, dataXml',
        }
        example = [line.replace(line.strip(), rename[line.strip()], 1)
                   if line.strip() in rename else line for line in example]

    for name in rows:
        rows[name]["sig"] = " ; ".join(sigs[name])
        rows[name]["forms"] = page_forms(name)
        rows[name]["skia"] = skia
        rows[name]["hint"] = hint[:160]
        rows[name]["example_code"] = example
        rows[name]["page"] = page
    return rows


def collect(src, names):
    """返回 {name: 行}；顺带给出 example_code（不写盘，由调用方落盘）。"""
    ref = os.path.join(src, REF_DIR)
    if not os.path.isdir(ref):
        return None
    wanted = set(names)
    found = {}
    dup = []
    for fn in sorted(os.listdir(ref)):
        if not fn.endswith(".md") or fn.endswith(".en.md") or fn.endswith(".zh.md"):
            continue
        if fn == "README.md":
            continue
        page = fn[:-3]
        rows = parse_page(os.path.join(ref, fn), page, wanted)
        for name, row in rows.items():
            if name in found:
                dup.append((name, found[name]["page"], page))
                continue
            found[name] = row
    return found, dup


def render_tsv(found, used):
    lines = []
    lines.append("# 由 extract_sk_docs.py 从 emuera.sk.doc/docs/Reference 提取（不要手改）：")
    lines.append("#   python3 test/扩展/extract_sk_docs.py          # 重新提取")
    lines.append("#   python3 test/扩展/extract_sk_docs.py --check  # 只核对")
    lines.append("# 列：name / page / icon(文档的来源图标) / forms(both|cmd|func|-) / args / returns")
    lines.append("#     / sig(erbapi 签名行) / example(sk_examples/ 下的落盘文件) / used(1=有 eratw 诊断记录)")
    lines.append("#     / skia(文档写明的 Skia 变更，类 C) / hint(该页 hint 原话)")
    lines.append("\t".join(HEADER))
    for name in sorted(found):
        row = found[name]
        cells = [
            name,
            row["page"],
            row["icon"],
            row["forms"],
            row["args"],
            row["returns"],
            row["sig"] or "-",
            row["example"] or "",
            "1" if name in used else "0",
            row["skia"] or "",
            row["hint"] or "",
        ]
        lines.append("\t".join(c.replace("\t", " ") for c in cells).rstrip("\t"))
    return "\n".join(lines) + "\n"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--src", default=os.environ.get("ERA_SK_DOCS", DEFAULT_SRC))
    ap.add_argument("--table", default=TABLE)
    ap.add_argument("--out", default=OUT_TSV)
    ap.add_argument("--examples", default=OUT_EX)
    ap.add_argument("--check", action="store_true", help="只核对，不写盘")
    args = ap.parse_args()

    used = set(read_table_names(args.table))
    # 三个来源并起来：eratw 真在用 + SQL 手写白名单 + 名单表里**所有**扩展图标名字。
    # 第三条是「补齐逐名文档」的关键：缺口族（MAP_/XML_/DT_/AUDIO_…）全部由此进记录。
    ext_names = readme_ext_names(args.src)
    names = sorted(used | set(DOC_ONLY) | ext_names)
    print("[info] 名字来源：eratw 在用 %d / DOC_ONLY %d / 名单表扩展 %d → 合计 %d"
          % (len(used), len(DOC_ONLY), len(ext_names), len(names)))
    got = collect(args.src, names)
    if got is None:
        msg = ("[SKIP] 没有文档源 %s —— 提取跳过（设 ERA_SK_DOCS 指向 emuera.sk.doc 可启用）"
               % args.src)
        print(msg)
        return 0
    found, dup = got
    # 文档没收录的名字：照样出一行（page 留 `-`）。这不是错误 ——
    # `ModelSet` / `Chat` 是插件方法名，连蛇版文档都没有，正是要记下来的事实。
    missing = [n for n in names if n not in found]
    for name in missing:
        found[name] = {
            "page": "-", "icon": "-", "forms": "-", "args": "", "returns": "",
            "sig": "", "example": "", "skia": "", "hint": "",
            "example_code": [],
        }
    if missing:
        print("[info] 文档未收录（page=-，逐名 md 会写明无文档可引）：%s"
              % ", ".join(sorted(missing)))
    for name, a, b in dup:
        print("[warn] %s 同时出现在 %s.md 与 %s.md，取前者" % (name, a, b))

    # 示例落盘：文件名就是名字，内容是该页 example 块的 erb 代码
    for name in found:
        code = found[name]["example_code"]
        if code:
            found[name]["example"] = "sk_examples/%s.erb" % name
        else:
            found[name]["example"] = ""

    tsv = render_tsv(found, used)
    files = {}
    for name, row in found.items():
        if row["example"]:
            body = []
            body.append("; 摘自 emuera.sk.doc 的 docs/Reference/%s.md 的 `!!! example` 块"
                        % row["page"])
            body.append("; 这是文档作者给的写法，不是本移植能跑的东西：这些名字在本移植里")
            body.append("; 装载期就报「未识别」，照抄只会得到诊断。")
            body.extend(row["example_code"])
            files[os.path.basename(row["example"])] = "\n".join(body) + "\n"

    drift = []
    old = None
    if os.path.exists(args.out):
        with io.open(args.out, encoding="utf-8") as fh:
            old = fh.read()
    if old is None or [line.rstrip("\t") for line in old.splitlines()] != [
            line.rstrip("\t") for line in tsv.splitlines()]:
        drift.append(os.path.basename(args.out))
    for fn, text in files.items():
        p = os.path.join(args.examples, fn)
        old_t = None
        if os.path.exists(p):
            with io.open(p, encoding="utf-8") as fh:
                old_t = fh.read()
        if old_t != text:
            drift.append("sk_examples/" + fn)
    extra = []
    if os.path.isdir(args.examples):
        extra = sorted(set(os.listdir(args.examples)) - set(files))

    if args.check:
        if drift or extra:
            print("提取物与文档源不一致（重跑 extract_sk_docs.py）：")
            for d in drift:
                print("  - " + d)
            for d in extra:
                print("  - 多余的 sk_examples/%s" % d)
            return 1
        print("[PASS] sk_docs.tsv %d 个名字（eratw 在用 %d、只有文档 %d）、示例 %d 段，与文档源一致"
              % (len(found), len([n for n in found if n in used]),
                 len([n for n in found if n not in used]), len(files)))
        return 0

    if not os.path.isdir(args.examples):
        os.makedirs(args.examples)
    if old != tsv:
        with io.open(args.out, "w", encoding="utf-8", newline="\n") as fh:
            fh.write(tsv)
        print("写入 %s" % os.path.basename(args.out))
    for fn, text in sorted(files.items()):
        p = os.path.join(args.examples, fn)
        old_t = None
        if os.path.exists(p):
            with io.open(p, encoding="utf-8") as fh:
                old_t = fh.read()
        if old_t != text:
            with io.open(p, "w", encoding="utf-8", newline="\n") as fh:
                fh.write(text)
            print("写入 sk_examples/%s" % fn)
    for fn in extra:
        os.remove(os.path.join(args.examples, fn))
        print("删除 sk_examples/%s（文档源里没有对应示例）" % fn)
    print("[OK] sk_docs.tsv %d 个名字、示例 %d 段" % (len(found), len(files)))
    return 0


if __name__ == "__main__":
    sys.exit(main())