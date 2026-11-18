#!/usr/bin/env python3
"""Validate doc, isolated interaction and actual inline XFAIL registrations."""
import argparse
import pathlib
import re
import sys
from run_interaction_contracts import SCENE_OWNERS

ROOT = pathlib.Path(__file__).resolve().parent.parent
DATA = ROOT / "test/data"
REGISTRY = DATA / "known-defects.tsv"
MANIFEST = DATA / "doc_smoke.tsv"


def remove_xfail(name: str) -> int:
    interaction = DATA / "interaction-contracts.tsv"
    matches = []
    for kind, manifest, name_col, xfail_col in (
        ("doc", MANIFEST, 0, 7),
        ("interaction", interaction, 1, 4),
    ):
        lines = manifest.read_text(encoding="utf-8").splitlines()
        for index, line in enumerate(lines):
            fields = line.split("\t")
            if (not line.startswith("#") and len(fields) > xfail_col
                    and fields[name_col] == name and fields[xfail_col].startswith("xfail: ")):
                matches.append((kind, manifest, lines, index, xfail_col))
    if len(matches) != 1:
        print(f"[FAIL] --remove 需唯一匹配一个 xfail: {name}（匹配 {len(matches)} 行）")
        return 1
    kind, manifest, lines, index, xfail_col = matches[0]
    fields = lines[index].split("\t")
    fields[xfail_col] = ""
    if kind == "interaction" and not fields[-1]:
        fields[-1] = "-"
    lines[index] = "\t".join(fields)
    manifest.write_text("\n".join(lines) + "\n", encoding="utf-8")
    registry = REGISTRY.read_text(encoding="utf-8").splitlines()
    registry = [line for line in registry if not (line and not line.startswith("#")
                and len(line.split("\t")) == 5 and line.split("\t")[:2] == [kind, name])]
    REGISTRY.write_text("\n".join(registry) + "\n", encoding="utf-8")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--check", action="store_true")
    parser.add_argument("--remove", metavar="NAME")
    args = parser.parse_args()
    if args.remove:
        return remove_xfail(args.remove)
    problems = []
    defects = {}
    for line_no, line in enumerate(REGISTRY.read_text(encoding="utf-8").splitlines(), 1):
        if not line.strip() or line.startswith("#"):
            continue
        fields = line.split("\t")
        if len(fields) != 5:
            problems.append(f"{REGISTRY.name}:{line_no}: 应为 5 列")
            continue
        doc, name, reason, evidence, reproduce = fields
        key = (doc, name)
        if key in defects:
            problems.append(f"{REGISTRY.name}:{line_no}: 重复登记 {doc}/{name}")
        defects[key] = (reason, evidence, reproduce)
        if not all(value.strip() for value in fields):
            problems.append(f"{REGISTRY.name}:{line_no}: 登记字段不得为空")
            continue
        if ":" not in evidence:
            problems.append(f"{REGISTRY.name}:{line_no}: C# 证据须为 file:line")
        else:
            source, raw_line = evidence.rsplit(":", 1)
            path = ROOT / source
            try:
                line_number = int(raw_line)
                source_lines = path.read_text(encoding="utf-8").splitlines() if path.is_file() else []
                if not source_lines or line_number < 1 or line_number > len(source_lines):
                    problems.append(f"{REGISTRY.name}:{line_no}: C# 证据不存在或行号越界: {evidence}")
                else:
                    evidence_line = source_lines[line_number - 1]
                    if name.startswith("ARRAYCOPY_"):
                        context = "\n".join(source_lines[max(0, line_number - 3):min(len(source_lines), line_number + 2)])
                        if not any(token in context for token in ("Arraycopy", "DifferentArraycopyArgs", "IsConst", "GetVariableToken", "NotVariableName")):
                            problems.append(f"{REGISTRY.name}:{line_no}: ARRAYCOPY 证据上下文未体现变量查找/类型/维数/只读检查: {evidence}")
                    if name.startswith("UNDECLARED_") and "ThrowException" not in evidence_line:
                        problems.append(f"{REGISTRY.name}:{line_no}: 未声明标识符证据行未体现异常路径: {evidence}")
            except ValueError:
                problems.append(f"{REGISTRY.name}:{line_no}: C# 证据行号非法: {evidence}")

    xfails = {}
    name_counts = {}
    for line_no, line in enumerate(MANIFEST.read_text(encoding="utf-8").splitlines(), 1):
        if not line.strip() or line.startswith("#"):
            continue
        fields = line.split("\t")
        name_counts[fields[0]] = name_counts.get(fields[0], 0) + 1
        if len(fields) > 7 and fields[7]:
            if not fields[7].startswith("xfail: ") or not fields[7][7:].strip():
                problems.append(f"{MANIFEST.name}:{line_no}: xfail 原因为空或格式非法")
            key = ("doc", fields[0])
            if key in xfails:
                problems.append(f"{MANIFEST.name}:{line_no}: 重复 xfail 登记 {key[0]}/{key[1]}")
            xfails[key] = fields[7][7:].strip()
    # Enumerate actual calls independently of the manifests: deleting both TSV
    # rows must not make a still-active expected failure disappear from the gate.
    inline_calls = {}
    value_calls = {}
    for path in sorted((ROOT / "test/example/ERB").rglob("*.ERB")):
        relative = path.relative_to(ROOT / "test/example/ERB")
        for line_no, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
            code = line.split(";", 1)[0].strip()
            value_call = re.fullmatch(r'CALL\s+ASSERT_EQ\s*,.+,.+,\s*@"([A-Z0-9_]+)"', code, re.I)
            group_match = re.match(r"(\d+)(?:_|$)", relative.parts[0])
            if value_call and group_match:
                value_calls.setdefault(value_call.group(1), []).append(str(int(group_match.group(1))))
            if not re.match(r"CALL\s+ASSERT_INTERACTION_XEQ\b", code, re.I):
                continue
            call = re.fullmatch(r'CALL\s+ASSERT_INTERACTION_XEQ\s*,.+,.+,\s*@"([A-Z0-9_]+)"', code, re.I)
            group_match = re.match(r"(\d+)(?:_|$)", relative.parts[0])
            location = f"{relative}:{line_no}"
            if not call or not group_match:
                problems.append(f"{location}: inline XFAIL 须有静态 ASCII 名称和所属组号")
                continue
            name = call.group(1)
            group = str(int(group_match.group(1)))
            if name in inline_calls:
                problems.append(f"{location}: 重复 inline XFAIL 调用 {name}")
            inline_calls[name] = group

    inline_rows = {}
    contract_names = set()
    # Group-owned isolated interaction contracts share the same registry.
    for line_no, line in enumerate((DATA / "interaction-contracts.tsv").read_text(encoding="utf-8").splitlines(), 1):
        if not line.strip() or line.startswith("#"):
            continue
        fields = line.split("\t")
        if len(fields) != 6:
            problems.append(f"interaction-contracts.tsv:{line_no}: 应为6列")
            continue
        group, name, script, expected, xfail, missing = fields
        if name in contract_names:
            problems.append(f"interaction-contracts.tsv:{line_no}: 重复契约名称 {name}")
        contract_names.add(name)
        if not group.isdecimal():
            problems.append(f"interaction-contracts.tsv:{line_no}: 组号非法 {group}")
            continue
        group = str(int(group))
        fixture = ROOT / f"test/interaction/{group}/{name}.ERB"
        owner = SCENE_OWNERS.get(group, group)
        if missing == "@inline":
            inline_rows[name] = owner
            if xfail:
                found = inline_calls.get(name) == owner
            else:
                calls = value_calls.get(name, [])
                found = calls == [owner]
                if len(calls) > 1:
                    problems.append(f"重复 inline 值断言 {name}")
                if calls and owner not in calls:
                    problems.append(f"inline 值断言组号不符: {name}")
                if name in inline_calls:
                    problems.append(f"interaction-contracts.tsv:{line_no}: inline XFAIL 调用必须登记 xfail 原因")
        else:
            found = fixture.is_file() and f"[PASS] {name}" in fixture.read_text(encoding="utf-8")
        if not found:
            problems.append(f"interaction-contracts.tsv:{line_no}: 缺少具名夹具断言")
        if xfail:
            if not xfail.startswith("xfail: ") or not xfail[7:].strip():
                problems.append(f"interaction-contracts.tsv:{line_no}: xfail 原因格式非法")
            xfails[("interaction", name)] = xfail[7:].strip()
    for name in sorted(set(inline_calls) - set(inline_rows)):
        problems.append(f"inline XFAIL 未登记到 interaction-contracts.tsv @inline: 组{inline_calls[name]}/{name}")
    for name in sorted(set(inline_rows) & set(inline_calls)):
        if inline_rows[name] != inline_calls[name]:
            problems.append(f"inline XFAIL 组号不符: {name}: 调用组{inline_calls[name]}，登记组{inline_rows[name]}")
    # The runner classifies assertions by name, including unmarked rows.
    # An xfail must not share its identity with any other manifest row.
    for doc, name in xfails:
        if doc == "doc" and name_counts[name] != 1:
            problems.append(f"{MANIFEST.name}: xfail 名称必须在全部条目中唯一: {name}")
    for key in sorted(set(xfails) - set(defects)):
        problems.append(f"xfail 未登记到 known-defects.tsv: {key[0]}/{key[1]}")
    for key in sorted(set(defects) - set(xfails)):
        problems.append(f"known-defects.tsv 过期登记（无对应 xfail）: {key[0]}/{key[1]}")
    for key in sorted(set(xfails) & set(defects)): 
        reason = defects[key][0]
        if reason != xfails[key]:
            problems.append(f"{key[0]}/{key[1]}: xfail 原因与缺陷登记不一致")

    if problems:
        print("\n".join("[FAIL] " + item for item in problems))
        return 1
    print(f"known-defects 校验通过：{len(defects)} 个登记，{len(xfails)} 个 xfail")
    return 0


if __name__ == "__main__":
    sys.exit(main())
