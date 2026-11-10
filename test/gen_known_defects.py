#!/usr/bin/env python3
"""Validate the known-defect registry against doc_smoke.tsv xfail entries."""
import argparse
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
DATA = ROOT / "test/data"
REGISTRY = DATA / "known-defects.tsv"
MANIFEST = DATA / "doc_smoke.tsv"


def remove_xfail(name: str) -> int:
    lines = MANIFEST.read_text(encoding="utf-8").splitlines()
    matches = []
    for index, line in enumerate(lines):
        fields = line.split("\t")
        if len(fields) >= 8 and fields[0] == name and fields[7].startswith("xfail: "):
            matches.append(index)
    if len(matches) != 1:
        print(f"[FAIL] --remove 需唯一匹配一个 xfail: {name}（匹配 {len(matches)} 行）")
        return 1
    fields = lines[matches[0]].split("\t")
    fields[7] = ""
    lines[matches[0]] = "\t".join(fields).rstrip("\t")
    MANIFEST.write_text("\n".join(lines) + "\n", encoding="utf-8")
    registry = REGISTRY.read_text(encoding="utf-8").splitlines()
    registry = [line for line in registry if not (line and not line.startswith("#")
                and len(line.split("\t")) == 5 and line.split("\t")[:2] == ["doc", name])]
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
    # Group-owned isolated interaction contracts share the same registry.
    for line_no, line in enumerate((DATA / "interaction-contracts.tsv").read_text(encoding="utf-8").splitlines(), 1):
        if not line.strip() or line.startswith("#"):
            continue
        fields = line.split("\t")
        if len(fields) != 6:
            problems.append(f"interaction-contracts.tsv:{line_no}: 应为6列")
            continue
        group, name, script, expected, xfail, missing = fields
        fixture = ROOT / f"test/interaction/{group}/{name}.ERB"
        if missing == "@inline":
            files = list((ROOT / "test/example/ERB").glob(f"{int(group):02d}_*.ERB"))
            found = any(re.search(rf'CALL ASSERT_INTERACTION_XEQ, .*, @"{re.escape(name)}"', p.read_text(encoding="utf-8")) for p in files)
        else:
            found = fixture.is_file() and f"[PASS] {name}" in fixture.read_text(encoding="utf-8")
        if not found:
            problems.append(f"interaction-contracts.tsv:{line_no}: 缺少具名夹具断言")
        if xfail:
            if not xfail.startswith("xfail: ") or not xfail[7:].strip():
                problems.append(f"interaction-contracts.tsv:{line_no}: xfail 原因格式非法")
            xfails[("interaction", name)] = xfail[7:].strip()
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
