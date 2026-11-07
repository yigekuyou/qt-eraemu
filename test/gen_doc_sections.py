#!/usr/bin/env python3
"""Generate source-backed return/result AUTO sections in documentation."""
from __future__ import annotations

import argparse
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
DATA = ROOT / "test/data"
SOURCE_ROOT = ROOT / "emuera.em/Emuera/Runtime/Script/Statements"
DOC_DIRS = (("command", DATA / "commands"), ("function", DATA / "functions"))
BEGIN = "<!-- AUTO:BEGIN ret -->"
END = "<!-- AUTO:END ret -->"
TYPE = r"(?:int|str|long|float|string|void)"
FUNCTION_CREATOR = SOURCE_ROOT / "Function/Creator.cs"
FUNCTION_METHODS = SOURCE_ROOT / "Function/Creator.Method.cs"
COMMAND_CREATOR = SOURCE_ROOT / "Command/Creator.cs"
COMMAND_METHODS = SOURCE_ROOT / "Command/Creator.Method.cs"
LEGACY_COMMAND_CREATOR = SOURCE_ROOT / "FunctionIdentifier.cs"
LEGACY_COMMAND_METHODS = SOURCE_ROOT / "Instraction.Child.cs"
TABLES = {
    "command": (DATA / "emuera_standard_cmds.txt", DATA / "emuera_ee_cmds.txt"),
    "function": (DATA / "emuera_standard_funcs.txt",),
}


def authoritative_names(kind: str) -> set[str]:
    return {line.strip().upper() for path in TABLES[kind] for line in path.read_text(encoding="utf-8").splitlines()
            if line.strip() and not line.lstrip().startswith("#")}


def section(text: str, title: str) -> str:
    match = re.search(rf"^##\s*{re.escape(title)}\s*$([\s\S]*?)(?=^##\s|\Z)", text, re.M)
    return match.group(1) if match else ""


def signature_types(text: str, name: str) -> list[str]:
    # Documents use both a single **签名** line and a list of backtick entries.
    candidates = re.findall(rf"\b({TYPE})\s+{re.escape(name)}\s*\(", text, re.I)
    return list(dict.fromkeys(x.lower() for x in candidates))


def refs(text: str) -> list[str]:
    # Generated citations must not become inputs to their own next generation.
    text = re.sub(re.escape(BEGIN) + r"[\s\S]*?" + re.escape(END), "", text)
    found = re.findall(r"(?:`|\()([^`()\n]*?\.cs):(\d+(?:-\d+)?)(?:`|\))", text)
    return list(dict.fromkeys(f"`{p}:{n}`" for p, n in found))


def source_evidence(kind: str, name: str):
    """Locate exact registry entry and implementation; missing source stays explicit."""
    creator, methods = ((FUNCTION_CREATOR, FUNCTION_METHODS) if kind == "function"
                        else (COMMAND_CREATOR, COMMAND_METHODS))
    legacy = kind == "command" and (not creator.exists() or not methods.exists())
    if legacy:
        creator, methods = LEGACY_COMMAND_CREATOR, LEGACY_COMMAND_METHODS
    if not creator.exists() or not methods.exists():
        return []
    creator_lines = creator.read_text(encoding="utf-8", errors="replace").splitlines()
    registration = re.compile(rf'^\s*\["{re.escape(name)}"\]\s*=\s*new\s+(\w+)\(')
    legacy_registration = re.compile(rf'addFunction\(FunctionCode\.{re.escape(name)},\s*new\s+(\w+)')
    evidence = []
    method_lines = methods.read_text(encoding="utf-8", errors="replace").splitlines()
    for line_no, line in enumerate(creator_lines, 1):
        match = registration.match(line)
        if legacy and not match:
            match = legacy_registration.search(line)
        if not match:
            continue
        evidence.append((creator.relative_to(ROOT).as_posix(), line_no, match.group(1)))
        declaration = re.compile(rf'^\s*(?:(?:private|public|internal|protected)\s+)?(?:sealed\s+)?class\s+{re.escape(match.group(1))}\b')
        impl = next((n for n, candidate in enumerate(method_lines, 1) if declaration.match(candidate)), None)
        if impl:
            evidence.append((methods.relative_to(ROOT).as_posix(), impl, match.group(1)))
        break
    if not evidence and kind == "function":
        # Planned functions may have a commented-out registry entry while
        # sharing a concrete implementation class with a registered sibling.
        commented = re.compile(rf'^\s*//.*\["{re.escape(name)}"\]\s*=\s*new\s+(\w+)\(')
        match = next(((n, commented.match(line)) for n, line in enumerate(creator_lines, 1)
                      if commented.match(line)), None)
        if match:
            line_no, registration_match = match
            class_name = registration_match.group(1)
            evidence.append((creator.relative_to(ROOT).as_posix(), line_no, class_name + " (commented registration)"))
            declaration = re.compile(rf'^\s*(?:private\s+)?(?:sealed\s+)?class\s+{re.escape(class_name)}\b')
            impl = next((n for n, candidate in enumerate(method_lines, 1) if declaration.match(candidate)), None)
            if impl:
                evidence.append((methods.relative_to(ROOT).as_posix(), impl, class_name))
    return evidence


def generated(kind: str, name: str, text: str) -> str:
    out = [BEGIN]
    listed = name.upper() in authoritative_names(kind)
    evidence = source_evidence(kind, name)
    details = []
    if kind == "function":
        types, details = [], []
        for path, line, _class_name in evidence:
            if not path.endswith("Creator.Method.cs"):
                continue
            lines = (ROOT / path).read_text(encoding="utf-8", errors="replace").splitlines()
            depth = 0
            started = False
            for line_no, candidate in enumerate(lines[line - 1:], line):
                depth += candidate.count("{") - candidate.count("}")
                started = started or "{" in candidate
                if not started:
                    continue
                match = re.search(r'ReturnType\s*=\s*typeof\((long|int|string|double|float)\)', candidate)
                if match:
                    types.append(match.group(1))
                    details.append((path, line_no, f"ReturnType={match.group(1)}"))
                if re.search(r"throw new CodeEE", candidate):
                    details.append((path, line_no, "显式抛出 CodeEE"))
                if "CheckdataMethod" in _class_name and "CheckData(" in candidate:
                    details.append((path, line_no, "调用 CheckData(target, type)，返回状态码并写 RESULTS 与 RESULT:1"))
                if re.search(r"return\s+(?:-1|0|null|false|true)\b", candidate):
                    details.append((path, line_no, "边界分支 " + candidate.strip()))
                if depth == 0:
                    break
        if types:
            out.append(f"- 返回 C# 类型：`{', '.join(dict.fromkeys(types))}`（实现类 ReturnType）。")
            if any("commented registration" in signal for _path, _line, signal in evidence):
                out.append("- 注册状态：源码注册行被注释；当前运行时不可调用。")
        else:
            out.append("- 返回 C# 类型：未从可定位的注册实现中提取；语义未知。")
        out.append("- 边界/异常：" + ("；".join(f"{item}（`{path}:{line}`）" for path, line, item in details if item != f"ReturnType={types[0] if types else ''}") or "未从有限源码模式确定，行为未知。"))
    else:
        evidence_text = []
        result_types = []
        result_one = []
        state_writes = []
        for path, line, _class_name in evidence:
            lines = (ROOT / path).read_text(encoding="utf-8", errors="replace").splitlines()
            if not path.endswith(("Creator.Method.cs", "Instraction.Child.cs")):
                continue
            depth = 0
            started = False
            for line_no, candidate in enumerate(lines[line - 1:], line):
                depth += candidate.count("{") - candidate.count("}")
                started = started or "{" in candidate
                if not started:
                    continue
                code = candidate.strip()
                if code.startswith('//'):
                    continue
                assignment = re.search(r'\b(RESULTS?|Results)\s*(?:\[\s*(\d+)\s*\])?\s*=\s*(.+?);', code)
                setter = re.search(r'\b(?:RESULTS?|Results)\s*\.\s*SetValue\s*\(', code)
                if assignment:
                    target, index, expr = assignment.groups()
                    record = (path, line_no, code)
                    if index == '1':
                        result_one.append(record)
                    elif index in (None, '0'):
                        evidence_text.append(record)
                        if target == 'RESULTS' or re.search(r'GetStrValue\s*\(|^"', expr):
                            result_types.append('str')
                        elif target == 'RESULT' or re.search(r'GetIntValue\s*\(|^-?\d+\b', expr):
                            result_types.append('int/long')
                elif setter:
                    evidence_text.append((path, line_no, code))
                if re.search(r'\bSetValue\s*\(', code) and not setter:
                    state_writes.append((path, line_no, code))
                if depth == 0:
                    break
        if evidence_text:
            types = '、'.join(dict.fromkeys(result_types)) or '未解析'
            out.append(f"- RESULT:0 类型：{types}；写入表达式见下方实现证据（未推断表达式的业务含义）。")
        else:
            out.append("- RESULT:0：源码未显式写 RESULT；间接调用的行为未解析。")
        out.append("- RESULT:1：" + ("发现显式写入，见下方实现证据。" if result_one else "未定位到明确写入；间接调用未知。"))
        out.append("- 角色/全局状态：" + ("存在 SetValue 调用，写入对象见下方证据；影响范围未解析。" if state_writes else "未发现 SetValue 调用；其他赋值及间接调用的影响未解析。"))
        for path, line, detail in evidence_text + result_one + state_writes:
            details.append((path, line, detail))
    if evidence:
        for path, line, _signals in evidence:
            out.append(f"- 权威源码定位：`{path}:{line}`。")
        for path, line, detail in details:
            out.append(f"- 实现证据：{detail}（`{path}:{line}`）。")
    else:
        out.append("- 权威源码：" + ("名录无此条目。" if not listed else "未找到任务指定 Creator/Method 文件内的注册/实现；行为未知。"))
    doc_refs = refs(text)
    if doc_refs:
        out.append("- 文档源码引用：" + "、".join(doc_refs) + "。")
    out.append(END)
    return "\n".join(out)


def transform(kind: str, name: str, text: str) -> str:
    block = generated(kind, name, text)
    pattern = re.compile(re.escape(BEGIN) + r"[\s\S]*?" + re.escape(END))
    if pattern.search(text):
        return pattern.sub(lambda _match: block, text, count=1)
    heading = "## 返回值" if kind == "function" else "## 结果输出"
    return text.rstrip() + f"\n\n{heading}\n\n{block}\n"


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    changed = []
    for kind, directory in DOC_DIRS:
        for path in sorted(directory.glob("*.md")):
            original = path.read_text(encoding="utf-8")
            updated = transform(kind, path.stem, original)
            if updated != original:
                changed.append(path.relative_to(ROOT).as_posix())
                if not args.check:
                    path.write_text(updated, encoding="utf-8", newline="")
    if args.check and changed:
        print("AUTO ret 内容过期或缺失:")
        print("\n".join(changed))
        return 1
    print(f"{'发现' if args.check else '更新'} {len(changed)} 篇文档")
    return 0


if __name__ == "__main__":
    sys.exit(main())
