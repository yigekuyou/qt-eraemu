#!/usr/bin/env python3
"""生成并校验文档示例豁免表（test/data/doc_examples.exceptions.tsv）。

每个 ```erb 块只有两种合法状态：
  1. 自包含 → 被 gen_doc_examples.py 执行并进入组35；
  2. 非自包含 → 必须在本表登记原因，供审计。
表里出现「不存在的块」或「已经可执行的块」都视为过期，--check 会报错。
"""
from __future__ import annotations

import argparse
import pathlib
import re
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import gen_doc_examples as g  # noqa: E402

FLOW = re.compile(
    r"^\s*(IF|ELSEIF|ELSE|ENDIF|SELECTCASE|CASE|ENDSELECT|FOR|NEXT|WHILE|WEND|"
    r"REPEAT|LOOP|RETURN|CALL|GOTO|GOSUB|BREAK|CONTINUE|PRINT|PRINTL|PRINTW|"
    r"PRINTFORM|PRINTFORML|PRINTFORMW|DRAWLINE|INPUT|ONEINPUT|WAIT|QUIT|END|"
    r"STRDATA|DT_|DT_CLEAR|SQL_)\b")
STATE = re.compile(
    r"\b(FLAG|CFLAG|TFLAG|STR|RESULT|RESULTS|LOCAL|LOCALS|ARG|ARGS|TARGET|MASTER|"
    r"ASSI|UP|DOWN|DAY|TIME|MONEY|BASE|MAXBASE|ABL|TALENT|MARK|EXP|PALAM|CSTR)\b")
NONERB = re.compile(r"<\?xml|^\s*<[A-Za-z]|^\s*\[[A-Za-z]|^\s*\{|^\s*\[\[")


def classify(block: str) -> str:
    lines = [ln for ln in block.splitlines() if ln.strip() and not ln.strip().startswith(";")]
    if any(NONERB.search(ln) for ln in lines):
        return "非ERB片段（XML/配置/伪代码）"
    if any(FLOW.match(ln) for ln in lines):
        return "含流程或输出语句，需上下文"
    if any(STATE.search(ln) for ln in lines):
        return "依赖游戏状态变量"
    return "多语句需前文或含未声明变量"


def scan():
    """返回 [(doc, index, reason, digest)]，只含非自包含块。"""
    rows = []
    for directory in g.DOC_DIRS:
        for path in sorted(directory.glob("*.md")):
            for index, block in enumerate(g.blocks(g.read(path)), 1):
                if g.isolated_block(block):
                    continue
                rows.append((path.relative_to(g.DATA).as_posix(), index,
                             classify(block), g.block_digest(block)))
    return rows


def blocking_construct(block: str) -> str:
    """First construct that prevents an exempted block from running in isolation."""
    for line in block.splitlines():
        code = line.strip().split(";", 1)[0].strip()
        if not code:
            continue
        assignment = g.ASSIGN.fullmatch(code)
        if not assignment:
            head = code.split()[0] if code.split() else "空行"
            return f"非赋值语句 {head}"
        expression = assignment.group(2).strip()
        calls = re.findall(r"\b([A-Z_][A-Z_0-9]*)\s*\(", expression)
        if not calls:
            return "赋值右侧无白名单函数"
        outside = [name for name in calls if name not in g.SAFE_FUNCTIONS]
        if outside:
            return f"非白名单函数 {outside[0]}"
        residue = re.sub(r"\b[A-Z_][A-Z_0-9]*\s*\(", "(", expression)
        residue = re.sub(r'"(?:[^"\\]|\\.)*"|[-+]?\d+', "", residue)
        if re.search(r"[A-Za-z_]", residue):
            return "表达式引用未声明变量"
    return "其他"


def stats() -> int:
    counts = {}
    for directory in g.DOC_DIRS:
        for path in sorted(directory.glob("*.md")):
            for block in g.blocks(g.read(path)):
                if g.isolated_block(block):
                    continue
                key = blocking_construct(block)
                counts[key] = counts.get(key, 0) + 1
    print(f"非自包含块 {sum(counts.values())} 个，首个阻塞结构分布：")
    for key, value in sorted(counts.items(), key=lambda item: -item[1]):
        print(f"  {value:4d}  {key}")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--check", action="store_true")
    parser.add_argument("--stats", action="store_true")
    args = parser.parse_args()
    if args.stats:
        return stats()
    fresh = scan()
    if args.check:
        table = g.load_exceptions()
        errors = []
        for doc, index, _reason, digest in fresh:
            if (doc, index) not in table:
                errors.append(f"未登记：{doc} 示例 {index}")
            elif table[(doc, index)][1] != digest:
                errors.append(f"内容已变更：{doc} 示例 {index}（登记 {table[(doc, index)][1] or '无摘要'}，当前 {digest}）")
        fresh_keys = {(d, i) for d, i, _reason, _digest in fresh}
        for key in table:
            if key not in fresh_keys:
                errors.append(f"过期登记：{key[0]} 示例 {key[1]}（该块已可执行或不存在）")
        for doc, index in table:
            if not table[(doc, index)][0].strip():
                errors.append(f"原因为空：{doc} 示例 {index}")
        if errors:
            for line in errors[:40]:
                print(f"[FAIL] {line}")
            print(f"[FAIL] 共 {len(errors)} 条豁免表问题")
            return 1
        print(f"[OK] 豁免表一致：{len(table)} 条登记，{len(fresh)} 个非自包含块")
        return 0
    g.EXC_CACHE = None
    g.EXCEPTIONS.write_text(
        "# 文档示例豁免表：doc<TAB>块序号<TAB>原因<TAB>内容摘要（由 gen_doc_exceptions.py 生成）\n"
        + "\n".join(f"{d}\t{i}\t{r}\t{h}" for d, i, r, h in fresh) + "\n",
        encoding="utf-8")
    print(f"[WRITE] {len(fresh)} 条登记 -> {g.EXCEPTIONS.relative_to(g.ROOT)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
