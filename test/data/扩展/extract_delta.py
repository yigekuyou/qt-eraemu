#!/usr/bin/env python3
"""列出 eraTW 画蛇添足版 ERB 里出现、但 emuera.em 基线没有的名字。

基线 = emuera.em 的 BuiltInFunctionCode 枚举 ∪ emuera.em 全树引号字面量
      ∪ test/data/commands|functions 的文件名。
语料 = <game>/ERB 下的 .ERB/.ERH（去掉注释与字符串），再排除 ERB 自身定义的名字
      （@函数、#DIM/#DIMS/#DIMCONST/#DEFINE、CSV 列名）。

输出两张候选表：后有括号的（表达式）与语句位置的（命令）。
候选仍需人工筛：局部变量、注释里的声明、被当语句的赋值都会残留。

    python3 test/data/扩展/extract_delta.py --game /tmp/logs/eratw-sub-modding
"""
import argparse
import collections
import pathlib
import re
import subprocess

KEYWORDS = set("""
IF ELSEIF ELSE ENDIF FOR NEXT WHILE WEND DO LOOP REPEAT REND BREAK CONTINUE RETURN GOTO GOSUB
BEGIN END SELECTCASE CASE CASEELSE ENDSELECT TRY CATCH CATCHALL ENDTRY THROW
PRINT PRINTL PRINTW PRINTS PRINTV PRINTSL PRINTVL PRINTFORML PRINTVFORML PRINTFORMW PRINTVFORMW
PRINTFORM PRINTSINGLE PRINTFORMSINGLE PRINTDATA DATAFORM DATAFORMN ENDDATA STRDATA ENDSTRDATA HEADER
REDRAW AWAIT WAIT TWAIT CALL CALLFORM JUMP TOSTR TOINT TOFLOAT ENCODETOUNI SPLIT
""".split())


def strip_code(text):
    """去掉 ; 注释与 "..." 字符串，保留行结构（行号对得上）。"""
    out = []
    for line in text.splitlines():
        s = list(line)
        i, n, instr = 0, len(s), False
        while i < n:
            c = s[i]
            if instr:
                if c == '"':
                    if i + 1 < n and s[i + 1] == '"':
                        i += 2
                        continue
                    instr = False
                s[i] = " "
            elif c == '"':
                instr = True
                s[i] = " "
            elif c == ";":
                for j in range(i, n):
                    s[j] = " "
                break
            i += 1
        out.append("".join(s))
    return out


def baseline(repo):
    names = set()
    enum_src = repo / "emuera.em/Emuera/Runtime/Script/Statements/BuiltInFunctionCode.cs"
    if enum_src.exists():
        body = enum_src.read_text(encoding="utf-8", errors="replace").split("{", 1)[1].rsplit("}", 1)[0]
        for line in body.splitlines():
            line = line.split("//")[0].strip().rstrip(",")
            if not line:
                continue
            name = line.split("=")[0].strip()
            if re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*", name):
                names.add(name.upper())
    q = subprocess.run(["rg", "-o", "-N", '"[A-Z][A-Z0-9_]{1,40}"', str(repo / "emuera.em")],
                       capture_output=True, text=True).stdout
    names |= {m.group(1) for m in re.finditer(r'"([A-Z][A-Z0-9_]{1,40})"', q)}
    for sub in ("commands", "functions"):
        for md in (repo / "test/data" / sub).glob("*.md"):
            names.add(md.stem.upper())
    return names


DIM_RE = re.compile(r"^\s*#\s*(?:DIM|DIMS|DIMCONST|DIMCHARADATA|DIMSAVEDATA|DIMGLOBAL|DEFINE|FUNCTION|FUNCTIONS|LOCALSIZE|LOCALSSIZE)\b\s*(.*)$", re.I)


def site_names(game, files):
    names = set()
    for p in files:
        try:
            text = p.read_text(encoding="utf-8", errors="replace")
        except OSError:
            continue
        for line in strip_code(text):
            for m in re.finditer(r"@([A-Za-z_][A-Za-z0-9_]*)", line):
                names.add(m.group(1).upper())
            m = DIM_RE.match(line)
            if m:
                for tok in re.split(r"[,\s]+", m.group(1)):
                    tok = tok.split("=")[0].split("(")[0].strip()
                    if re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*", tok):
                        names.add(tok.upper())
    csv_dir = game / "CSV"
    if csv_dir.is_dir():
        for p in list(csv_dir.rglob("*.csv")) + list(csv_dir.rglob("*.als")):
            try:
                for line in p.read_text(encoding="utf-8", errors="replace").splitlines()[:4000]:
                    tok = line.split(",")[0].strip()
                    if re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*", tok):
                        names.add(tok.upper())
            except OSError:
                pass
    return names


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--game", default="/tmp/logs/eratw-sub-modding")
    ap.add_argument("--repo", default=str(pathlib.Path(__file__).resolve().parents[3]))
    args = ap.parse_args()
    game, repo = pathlib.Path(args.game), pathlib.Path(args.repo)

    files = [f for f in (game / "ERB").rglob("*") if f.suffix.lower() in (".erb", ".erh")]
    base = baseline(repo)
    site = site_names(game, files)

    hits = collections.defaultdict(list)
    counts = collections.Counter()
    tok_re = re.compile(r"(?<![A-Za-z0-9_#@$%.])([A-Z][A-Z0-9_]{2,})(\s*\()?")
    for p in files:
        try:
            text = p.read_text(encoding="utf-8", errors="replace")
        except OSError:
            continue
        for lineno, line in enumerate(strip_code(text), 1):
            for m in tok_re.finditer(line):
                name, paren = m.group(1), bool(m.group(2))
                if name.endswith("_") or name in base or name in site or name in KEYWORDS:
                    continue
                if not paren and not re.match(r"^\s*" + name + r"\b", line):
                    continue  # 只看语句位置
                counts[(name, paren)] += 1
                if len(hits[(name, paren)]) < 3:
                    hits[(name, paren)].append(f"{p.relative_to(game)}:{lineno}")

    print(f"# 基线 {len(base)} 名 / ERB 自身定义 {len(site)} 名 / 语料 {len(files)} 文件\n")
    for paren, title in ((True, "## 表达式（后有括号）"), (False, "## 命令（语句位置）")):
        print(title)
        rows = sorted(((k, v) for k, v in counts.items() if k[1] is paren), key=lambda kv: -kv[1])
        for (name, _), n in rows:
            print(f"{name}\t{n}\t{hits[(name, paren)][0]}")
        print()


if __name__ == "__main__":
    main()