#!/usr/bin/env python3
"""Turn ERB documentation examples into executable doc smoke manifest rows.

Unannotated examples execute without an assertion. Unsupported annotated
examples fail generation instead of silently becoming non-executable candidates.
"""
from __future__ import annotations

import argparse
import hashlib
import os
import pathlib
import re
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
DATA = ROOT / "test/data"
DOC_DIRS = (DATA / "commands", DATA / "functions", DATA / "language")
MANIFEST = DATA / "doc_smoke.tsv"
CANDIDATES = DATA / "doc_smoke.candidates.tsv"
EXCEPTIONS = DATA / "doc_examples.exceptions.tsv"
BEGIN = "<!-- AUTO:BEGIN ex -->"
END = "<!-- AUTO:END ex -->"
EXPECTED = re.compile(r";\s*==>\s*(int|str):(.*)\s*$")
ASSIGN = re.compile(r"^\s*([A-Za-z_][A-Za-z0-9_]*)\s*(?:'=|=)\s*(.*?)\s*$")
SAFE_EXPR = re.compile(r'''^(?:[-+]?\d+|"(?:[^"\\]|\\.)*"|[A-Z_][A-Z_0-9]*\s*\([^;]*\))$''')
# Pure getter implementations: GROUPMATCH:3440, NOSAMES:3492, INRANGE:3969,
# STRLENS:4228, STRLENSU:4243, ISNUMERIC:4754, HTML_TOPLAINTEXT:5127,
# HTML_ESCAPE:5140, LOG/LOG10:3148, REGEXPMATCH:689 (two-argument form only;
# output mutation requires optional output arguments).
SAFE_FUNCTIONS = {"ABS", "ALLSAMES", "BARSTR", "CBRT", "CHARATU", "CONVERT", "ESCAPE", "EXPONENT", "GETBIT", "LIMIT", "MAX", "MIN", "POWER", "REPLACE", "SIGN", "SQRT", "STRCOUNT", "STRFIND", "STRFINDU", "STRLEN", "STRLENU", "SUBSTRING", "SUBSTRINGU", "TOFULL", "TOHALF", "TOINT", "TOLOWER", "TOSTR", "TOUPPER", "UNICODE", "UNICODEBYTE", "GROUPMATCH", "HTML_ESCAPE", "HTML_TOPLAINTEXT", "INRANGE", "ISNUMERIC", "LOG", "LOG10", "NOSAMES", "REGEXPMATCH", "STRLENS", "STRLENSU"}
SAFE_COMMANDS = {"ENCODETOUNI", "STRLEN", "STRLENU"}
# 只改自身整型变量的位操作，参数限字面量与同块先前字面量赋值 → 可独立执行
SCRATCH_COMMANDS = {"CLEARBIT", "SETBIT", "INVERTBIT"}
INT_LITERAL = re.compile(r"^[-+]?\d+$")
COMMAND_LINE = re.compile(r"^([A-Z][A-Z_0-9]*)\s+(.+)$")


def read(path: pathlib.Path) -> str:
    return path.read_text(encoding="utf-8", errors="replace")


def kind_for(path: pathlib.Path) -> str:
    return "cmd" if path.parent.name == "commands" else "func" if path.parent.name == "functions" else "language"


def blocks(text: str):
    return re.findall(r"```erb\s*\n(.*?)```", text, re.S)


def normalize_block(block: str, typ: str | None = None, target: str | None = None) -> str:
    """Keep the example's statements intact; redirect one asserted assignment."""
    lines = block.splitlines()
    normalized = []
    for index, raw in enumerate(lines):
        line = raw.strip().replace("\t", " ")
        match = EXPECTED.search(line)
        # Preserve every unannotated documentation line verbatim.
        if not match:
            normalized.append(line)
            continue
        if typ is None or match.group(1) != typ:
            raise ValueError("期望标注类型不一致")
        # Markers may follow explanatory comment text; only the code before
        # the first comment delimiter is executable.
        code = line.split(";", 1)[0].rstrip()
        assignment = ASSIGN.match(code)
        if assignment:
            destination = target or ("CVTMP_S" if typ == "str" else "CVTMP")
            operator = "'= " if "'=" in code else "= "
            normalized.append(f"{destination} {operator}{assignment.group(2).strip()}")
        else:
            command = COMMAND_LINE.fullmatch(code.strip())
            if not command or command.group(1) not in SAFE_COMMANDS:
                raise ValueError(f"第 {index + 1} 行期望标注必须位于支持的赋值或纯计算命令")
            normalized.append(code.strip())
    return "\n".join(line for line in normalized if line.strip())


def tsv_field(value: str) -> str:
    return value.replace("\\", "\\\\").replace("\n", "\\n")


def decode_snippet(value: str) -> str:
    return re.sub(r"\\\\|\\n", lambda match: "\\" if match.group(0) == "\\\\" else "\n", value)


def isolated_block(block: str) -> bool:
    executable = [line.strip() for line in block.splitlines()
                  if line.strip() and not line.strip().startswith(";")]
    if not executable:
        return False
    scratch = set()
    for line in executable:
        code = line.split(";", 1)[0].strip()
        assignment = ASSIGN.fullmatch(code)
        if not assignment:
            command = COMMAND_LINE.fullmatch(code)
            if not command:
                return False
            if command.group(1) in SCRATCH_COMMANDS:
                operands = [item.strip() for item in command.group(2).split(",")]
                if not operands or not INT_LITERAL.fullmatch(operands[0]):
                    if not operands or operands[0] not in scratch:
                        return False
                if not all(INT_LITERAL.fullmatch(item) for item in operands[1:]):
                    return False
                continue
            if command.group(1) not in SAFE_COMMANDS or not re.fullmatch(r'"[^"\n]*"', command.group(2).strip()):
                return False
            continue
        expression = assignment.group(2).strip()
        if INT_LITERAL.fullmatch(expression):
            scratch.add(assignment.group(1))
            continue
        if expression in scratch:
            scratch.add(assignment.group(1))
            continue
        if not SAFE_EXPR.fullmatch(expression):
            return False
        calls = re.findall(r"\b([A-Z_][A-Z_0-9]*)\s*\(", expression)
        if not calls or any(name not in SAFE_FUNCTIONS for name in calls):
            return False
        residue = re.sub(r"\b[A-Z_][A-Z_0-9]*\s*\(", "(", expression)
        residue = re.sub(r'"(?:[^"\\]|\\.)*"|[-+]?\d+', "", residue)
        if re.search(r"[A-Za-z_]", residue):
            return False
    return True


_EXC_CACHE = None


def block_digest(block: str) -> str:
    """Content digest so an exempted block cannot change unnoticed."""
    normalized = "\n".join(line.rstrip() for line in block.strip("\n").splitlines())
    return hashlib.sha256(normalized.encode("utf-8")).hexdigest()[:12]


def load_exceptions():
    """Read the auditable exemption table: doc, index, reason, content digest."""
    global _EXC_CACHE
    if _EXC_CACHE is None:
        table = {}
        if EXCEPTIONS.exists():
            for line in EXCEPTIONS.read_text(encoding="utf-8").splitlines():
                if not line.strip() or line.startswith("#"):
                    continue
                cols = line.split("\t")
                if len(cols) >= 3 and cols[1].strip().isdigit():
                    table[(cols[0].strip(), int(cols[1]))] = (
                        cols[2].strip(), cols[3].strip() if len(cols) > 3 else "")
        _EXC_CACHE = table
    return _EXC_CACHE


def parse(path: pathlib.Path):
    result = []
    for index, block in enumerate(blocks(read(path)), 1):
        found = [(n, m.group(1), m.group(2).strip())
                 for n, line in enumerate(block.splitlines(), 1)
                 if (m := EXPECTED.search(line))]
        name = f"DOC_EXAMPLE_{path.stem}_{index}"
        note = f"{path.relative_to(ROOT).as_posix()} 示例 {index}"
        if found:
            note += "；期望来源：文档示例"
        if len(found) > 1:
            raise ValueError(f"{note}: 每个代码块最多允许一条期望标注")
        if found:
            if not isolated_block(block):
                raise ValueError(f"{note}: 带期望示例含不可安全独立执行的语句")
            try:
                _line, typ, value = found[0]
                if kind_for(path) == "cmd" and typ != "int":
                    raise ValueError("命令示例只支持 int 期望（写成 RESULT 供组35断言）")
                snippet = normalize_block(block, typ, target="RESULT" if kind_for(path) == "cmd" else None)
            except ValueError as error:
                raise ValueError(f"{note}: 带期望示例无法执行: {error}") from error
            expected = f"{typ}:{value}"
            result.append((name, kind_for(path), "call", snippet, note, expected))
            continue
        if not isolated_block(block):
            doc_key = path.relative_to(DATA).as_posix()
            entry = load_exceptions().get((doc_key, index))
            if not entry or not entry[0]:
                raise ValueError(
                    f"{note}: 示例需要上下文，既未执行也未登记豁免；"
                    f"请让它可独立执行，或在 {EXCEPTIONS.relative_to(ROOT).as_posix()} 登记原因")
            reason, digest = entry
            actual = block_digest(block)
            if not digest:
                raise ValueError(
                    f"{note}: 豁免登记缺少内容摘要；请重新运行 python3 test/gen_doc_exceptions.py")
            if digest != actual:
                raise ValueError(
                    f"{note}: 豁免内容已变更（登记摘要 {digest}，当前 {actual}）；"
                    f"请审核新内容后重新生成 {EXCEPTIONS.relative_to(ROOT).as_posix()}")
            note += f"：豁免（{reason}；摘要 {digest}）"
            result.append((name, kind_for(path), "candidate", "", note, ""))
            continue
        snippet = normalize_block(block)
        expected = ""
        if not snippet or not any(line.strip() and not line.strip().startswith(";") for line in snippet.splitlines()):
            result.append((name, kind_for(path), "candidate", "", note + "：仅注释示例，无可执行语句", ""))
            continue
        result.append((name, kind_for(path), "call", snippet, note, expected))
    return result


def auto_text(rows):
    executable = [row for row in rows if row[2] == "call"]
    asserted = [row for row in executable if row[5]]
    if not executable:
        return BEGIN + "\n- 已抽取 0 个可执行示例，其中 0 个带期望断言。\n" + END
    lines = [BEGIN, f"- 已抽取 {len(executable)} 个可执行示例，其中 {len(asserted)} 个带期望断言。"]
    for name, _kind, _mode, _snippet, note, expected in asserted:
        lines.append(f"- {note}：`{name}`，文档期望 `{expected}`。")
    for name, _kind, _mode, _snippet, note, _expected in executable:
        if not _expected:
            lines.append(f"- {note}：`{name}`，仅执行，不校验结果。")
    lines.append(END)
    return "\n".join(lines)


def measured_auto_text(rows, measured):
    executable = [row for row in rows if row[2] == "call"]
    asserted = [row for row in executable if row[5]]
    lines = [BEGIN, f"- 已抽取 {len(executable)} 个可执行示例，其中 {len(asserted)} 个带期望断言。"]
    for row in asserted:
        value = measured.get(row[0])
        if value is None:
            raise ValueError(f"{row[0]}: 运行器没有提供可核验的实测值")
        lines.append(f"- {row[4]}：`{row[0]}`，文档期望 `{row[5]}`；实测：`{value}`。")
    for row in executable:
        if not row[5]:
            lines.append(f"- {row[4]}：`{row[0]}`，仅执行，不校验结果。")
    lines.append(END)
    return "\n".join(lines)


def replace_auto(text: str, block: str) -> str:
    pattern = re.compile(re.escape(BEGIN) + r"[\s\S]*?" + re.escape(END))
    if pattern.search(text):
        return pattern.sub(block, text, count=1)
    return text.rstrip() + "\n\n## 可执行示例\n\n" + block + "\n"


def load_manifest(*, include_xfail=False):
    rows = []
    if MANIFEST.exists():
        for line in MANIFEST.read_text(encoding="utf-8").splitlines():
            if line.strip() and not line.startswith("#"):
                cols = line.split("\t") + [""] * 8
                cols[3] = decode_snippet(cols[3])
                rows.append(cols[:8] if include_xfail else cols[:7])
    return rows


def write_manifest(rows):
    MANIFEST.write_text(
        "# name\tkind\tmode\tsnippet\tnote\tinput\texpected\txfail\n" +
        "\n".join("\t".join([row[0], row[1], row[2], tsv_field(row[3]), row[4], row[5], row[6], row[7] if len(row) > 7 else ""]) for row in rows) + "\n", encoding="utf-8")


def find_runner() -> pathlib.Path:
    """Locate test_unified (the in-process scene runner) and its sibling test_cli."""
    for key in ("EMIERA_TEST_UNIFIED", "ERA_TEST_UNIFIED"):
        value = os.environ.get(key)
        if value:
            return pathlib.Path(value)
    candidates = []
    build = os.environ.get("ERA_BUILD_DIR")
    if build:
        candidates.append(pathlib.Path(build) / "src/eraengine/test_unified")
    candidates.append(ROOT / "build" / "src/eraengine/test_unified")
    candidates.extend(sorted(ROOT.glob("build*/src/eraengine/test_unified")))
    for candidate in candidates:
        if candidate.is_file() and os.access(candidate, os.X_OK):
            return candidate
    raise ValueError(
        "找不到 test_unified：先 cmake --build <build> --target test_unified，"
        "或用 ERA_BUILD_DIR / ERA_TEST_UNIFIED 指定"
    )


def run_engine() -> tuple[int, str]:
    """Run group 35 with MEASURE_ON enabled and return (exit code, full output)."""
    runner = find_runner()
    cli = runner.parent / "test_cli"
    erb = ROOT / "test/example/ERB/21_DOC_SMOKE.ERB"
    original = erb.read_bytes()
    anchor = 'PRINTL == 组35'.encode('utf-8')
    if original.count(anchor) != 1:
        raise ValueError("generated group 35 body not found uniquely")
    env = dict(os.environ)
    # 组35的隔离/负向契约由 test_unified 起 python 驱动，它们要 test_cli。
    env.setdefault("ERA_TEST_CLI", str(cli))
    try:
        erb.write_bytes(original.replace(anchor, b"MEASURE_ON = 1\n" + anchor, 1))
        completed = subprocess.run(
            [str(runner), "--emit-scene", "--scene", "21"], cwd=ROOT, text=True,
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env,
        )
    finally:
        erb.write_bytes(original)
    return completed.returncode, completed.stdout


def runtime_results(output: str, examples: set[str]) -> tuple[dict[str, str], list[str]]:
    measured = {}
    failures = []
    name_parts = []
    for line in output.splitlines():
        if line.startswith("[MEASURE]"):
            part = line[len("[MEASURE]"):]
            if part.startswith("got="):
                name = "".join(name_parts)
                if name in examples:
                    measured[name] = part[len("got="):].strip()
                name_parts.clear()
            else:
                name_parts.append(part)
        if "[FAIL]" in line:
            failed = re.search(r"\[FAIL\]\s+(\S+)\s*:\s*got=.*?\s+want=.*$", line)
            if failed and failed.group(1) in examples:
                failures.append(line.strip())
    return measured, failures


def measured_value(row, raw):
    typ, wanted = row[5].split(":", 1)
    if typ == "int":
        try:
            actual = str(int(raw))
            expected = str(int(wanted))
        except ValueError:
            return None
        return f"int:{actual}" if actual == expected else None
    actual = raw.strip('"')
    return f"str:{actual}" if actual == wanted else None


def current_auto(text: str) -> str | None:
    """Return the existing AUTO ex block body, or None."""
    pattern = re.compile(re.escape(BEGIN) + r"([\s\S]*?)" + re.escape(END))
    match = pattern.search(text)
    return match.group(1) if match else None


def canonical(block: str) -> str:
    """Ignore measured values; they are verified at runtime by --verify."""
    block = re.sub(r"；实测：`[^`]*`", "", block)
    block = block.replace("已在组35执行（无期望标注）", "仅执行，不校验结果")
    return block.strip()


def same_example_set(block: str, rows) -> bool:
    """True when the recorded example names match the freshly parsed ones."""
    recorded = set(re.findall(r"`(DOC_EXAMPLE_[^`]+)`", block))
    fresh = {row[0] for row in rows if row[2] == "call"}
    return recorded == fresh


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--check", action="store_true")
    parser.add_argument("--verify", action="store_true")
    args = parser.parse_args()
    all_rows = []
    try:
        for directory in DOC_DIRS:
            for path in sorted(directory.glob("*.md")):
                rows = parse(path)
                all_rows.extend(rows)
                if not args.check and not args.verify:
                    original = read(path)
                    existing = current_auto(original)
                    accepted = existing is not None and same_example_set(existing, rows) and (
                        "实测：" in existing or existing.strip() == auto_text(rows).strip())
                    if accepted:
                        pass  # 示例未变化，保留已验收的实测内容
                    else:
                        updated = replace_auto(original, auto_text(rows))
                        if updated != original:
                            path.write_text(updated, encoding="utf-8", newline="")
    except ValueError as error:
        print(f"[FAIL] {error}")
        return 1
    if not args.check:
        CANDIDATES.write_text(
            "# name\tkind\tstatus\tsnippet\tnote\texpected\n" +
            "\n".join("\t".join([row[0], row[1], row[2], tsv_field(row[3]), row[4], row[5]]) for row in all_rows) + "\n", encoding="utf-8")
    examples = [row for row in all_rows if row[2] == "call"]
    annotated = [row for row in examples if row[5]]
    invalid = [row for row in all_rows if row[2] == "invalid"]
    measured = {}
    if args.verify or args.check:
        current = {row[0]: row for row in load_manifest() if row[0].startswith("DOC_EXAMPLE_")}
        mismatched = []
        for doc in examples:
            row = current.get(doc[0])
            expected_row = [doc[0], doc[1], "call", doc[3], doc[4], "", doc[5]]
            if row != expected_row:
                mismatched.append(doc[0])
        if mismatched and args.verify:
            for name in mismatched:
                print(f"[FAIL] {name}: 文档期望与执行清单不一致")
            return 1
        static = subprocess.run(
            [sys.executable, str(ROOT / "test/check_doc_smoke.py")], cwd=ROOT,
            text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
        )
        if static.returncode:
            print("[FAIL] 生成 ERB 与 manifest 未同步，拒绝运行时验收")
            print(static.stdout[-4000:])
            return 1
        # Only registered defects actually classified XFAIL by the runner may
        # satisfy the defect gate; never record their output as a passing value.
        registry = subprocess.run(
            [sys.executable, str(ROOT / "test/gen_known_defects.py"), "--check"],
            cwd=ROOT, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
        )
        if registry.returncode:
            print(registry.stdout)
            return 1
        expected_xfails = {row[0] for row in load_manifest(include_xfail=True)
                           if row[7].startswith("xfail: ")}
        example_names = {row[0] for row in annotated}
        status_code, output = run_engine()
        raw_results, failures = runtime_results(output, example_names)
        confirmed_xfails = set(re.findall(r"^\[XFAIL\] (\S+):", output, re.M))
        accepted_xfails = expected_xfails & confirmed_xfails
        failures = [line for line in failures
                    if re.match(r"\[FAIL\]\s+(\S+)\s*:", line).group(1)
                    not in accepted_xfails]
        measured = {}
        for row in annotated:
            if row[0] in accepted_xfails:
                continue
            value = measured_value(row, raw_results.get(row[0], ""))
            if value is None:
                failures.append(f"[FAIL] {row[0]}: 缺少实测值或实测值与文档期望不符（got={raw_results.get(row[0], '<missing>')} want={row[5]}）")
            else:
                measured[row[0]] = value
        runner_ok = (status_code == 0 and not failures
                 and ("全部断言通过" in output or "run_example：通过" in output))
        if failures:
            for failure in failures:
                print("[FAIL] runtime", failure)
        elif not runner_ok:
            print("[FAIL] 组35运行失败或缺少断言成功汇总")
        print(f"[{'VERIFY' if args.verify else 'CHECK'}] runner=35 exit={status_code} annotated={len(annotated)} runtime={'pass' if runner_ok else 'fail'}")
        if not runner_ok:
            print(output[-4000:])
            return 1
        if args.verify:
            for directory in DOC_DIRS:
                for path in sorted(directory.glob("*.md")):
                    parsed = parse(path)
                    if not parsed:
                        continue
                    local = {row[0]: measured[row[0]] for row in parsed if row[0] in measured}
                    if any(row[5] and row[0] not in local for row in parsed):
                        continue
                    updated = replace_auto(read(path), measured_auto_text(parsed, local))
                    path.write_text(updated, encoding="utf-8", newline="")
            return 0
    if not args.check:
        previous = {row[0]: row for row in load_manifest(include_xfail=True)}
        existing = [row for row in previous.values() if not row[0].startswith("DOC_EXAMPLE_")]
        for name, kind, mode, snippet, note, expected in examples:
            if mode == "call":
                existing.append([name, kind, "call", snippet, note, "", expected,
                                 previous[name][7] if name in previous else ""])
        write_manifest(existing)
    problems = []
    if invalid:
        problems.extend(f"{r[4]}: 期望行无法归一化" for r in invalid)
    if args.check:
        manifest = load_manifest()
        manifest_examples = {r[0]: r for r in manifest if r[0].startswith("DOC_EXAMPLE_")}
        actual_examples = {r[0]: r for r in examples}
        missing = sorted(set(actual_examples) - set(manifest_examples))
        stale = sorted(set(manifest_examples) - set(actual_examples))
        if missing:
            problems.append("manifest 缺少文档示例: " + ", ".join(missing))
        if stale:
            problems.append("manifest 含文档中已删除/未标注示例: " + ", ".join(stale))
        for name in sorted(set(actual_examples) & set(manifest_examples)):
            doc = actual_examples[name]
            row = manifest_examples[name]
            expected_row = [name, doc[1], "call", doc[3], doc[4], "", doc[5]]
            if row != expected_row:
                problems.append(f"{name}: 文档示例与清单行不一致")
        for directory in DOC_DIRS:
            for path in sorted(directory.glob("*.md")):
                rows = parse(path)
                if not rows:
                    continue
                text = read(path)
                block = re.search(re.escape(BEGIN) + r"([\s\S]*?)" + re.escape(END), text)
                wanted = auto_text(rows)
                if not block or canonical(block.group(0)) != canonical(wanted):
                    problems.append(f"{path.relative_to(ROOT).as_posix()}: AUTO ex 实测区块缺失/过期；请先 --verify")
        print(f"[CHECK] annotated={len(annotated)} candidates={len(all_rows) - len(annotated)}")
    else:
        print(f"[WRITE] annotated={len(annotated)} candidates={len(all_rows) - len(annotated)}")
    if problems:
        for problem in problems[:40]:
            print("[FAIL]", problem)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
