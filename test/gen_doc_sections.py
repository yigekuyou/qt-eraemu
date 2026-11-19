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
NORMALIZED_TYPES = {"long": "long", "int": "int", "string": "string", "double": "double", "float": "float",
                   "Int64": "long", "Int32": "int", "String": "string", "Double": "double", "Single": "float"}
NON_SOURCE_DOCS = {"文档冒烟示例"}  # 索引页，不是单个命令/函数文档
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
            declaration = re.compile(
                rf'^\s*(?://\s*)?(?:private\s+|public\s+)?(?:sealed\s+)?class\s+{re.escape(class_name)}\b')
            impl = next((n for n, candidate in enumerate(method_lines, 1) if declaration.match(candidate)), None)
            if impl:
                evidence.append((methods.relative_to(ROOT).as_posix(), impl, class_name))
    return evidence


def strip_comments(lines: list[str]) -> list[str]:
    """Remove // and /* */ comments; keep line numbers and string literals."""
    cleaned, in_block = [], False
    for line in lines:
        buf, index, in_string = [], 0, False
        while index < len(line):
            if in_block:
                if line.startswith("*/", index):
                    in_block, index = False, index + 2
                else:
                    index += 1
                continue
            if in_string:
                buf.append(line[index])
                if line[index] == "\\" and index + 1 < len(line):
                    buf.append(line[index + 1])
                    index += 2
                    continue
                if line[index] == '"':
                    in_string = False
                index += 1
                continue
            if line.startswith("//", index):
                break
            if line.startswith("/*", index):
                in_block, index = True, index + 2
                continue
            if line[index] == '"':
                in_string = True
            buf.append(line[index])
            index += 1
        cleaned.append("".join(buf))
    return cleaned


def brace_range(lines: list[str], start: int) -> int:
    """Index of the line closing the block opened at or after `start`."""
    depth, opened = 0, False
    for index in range(start, len(lines)):
        depth += lines[index].count("{") - lines[index].count("}")
        opened = opened or "{" in lines[index]
        if opened and depth <= 0:
            return index
    return len(lines) - 1


def evaluation_methods(lines: list[str], first: int, last: int):
    """Return (name, begin, end) for GetIntValue/GetStrValue implementations."""
    declaration = re.compile(
        r"^\s*(?:public|protected|internal|private)?\s*(?:override\s+|virtual\s+)*"
        r"(?:long|string|Int64|Int32|String)\s+(GetIntValue|GetStrValue)\s*\(")
    found, index = [], first
    while index <= last:
        match = declaration.match(lines[index])
        if not match:
            index += 1
            continue
        opened = next((n for n in range(index, min(index + 3, last + 1)) if "{" in lines[n]), None)
        if opened is None:
            index += 1
            continue
        end = brace_range(lines, opened)
        found.append((match.group(1), index, end))
        index = end + 1
    return found


def paren_condition(text: str) -> str | None:
    start = text.find("(")
    if start < 0:
        return None
    depth = 0
    for index in range(start, len(text)):
        if text[index] == "(":
            depth += 1
        elif text[index] == ")":
            depth -= 1
            if depth == 0:
                return " ".join(text[start + 1:index].split())
    return None


def guard_of(lines: list[str], index: int, lower: int) -> str | None:
    """Nearest `if (...)` condition or `catch (...)` clause guarding `index`."""
    for back in range(index - 1, max(lower, index - 9) - 1, -1):
        joined = " ".join(line.strip() for line in lines[back:min(back + 4, index)])
        caught = re.search(r"\bcatch\s*\(", joined)
        if caught:
            clause = paren_condition(joined[caught.start():])
            if clause:
                return f"捕获 `{clause}`"
            return "捕获异常"
        match = re.search(r"\b(?:else\s+)?if\s*\(", joined)
        if match:
            condition = paren_condition(joined[match.start():])
            if condition:
                return f"条件 `{condition}`"
    return None


def fold_boolean(expr: str, values: dict[str, str]):
    """Fold known booleans into an expression; None when undecidable."""
    folded = expr
    for name, value in values.items():
        # 只折叠“注册实参确定的值 vs 枚举成员/布尔字面量”，
        # 属性访问（exm.Console.Alignment）不在 values 里，绝不猜
        def fold_compare(match, known=value):
            operator, right = match.group(1), match.group(2)
            if "." not in right and right not in ("true", "false"):
                return match.group(0)
            same = known == right
            return "true" if (same if operator == "==" else not same) else "false"

        folded = re.sub(rf"\b{re.escape(name)}\s*(==|!=)\s*([\w.]+)", fold_compare, folded)
        folded = re.sub(rf"\b{re.escape(name)}\b", value, folded)
    if re.search(r"[^truefals()!&| ]", folded):
        return None
    py = folded.replace("&&", " and ").replace("||", " or ").replace("!", " not ")
    py = re.sub(r"\btrue\b", "True", py)
    py = re.sub(r"\bfalse\b", "False", py)
    try:
        return bool(eval(py, {"__builtins__": {}}, {}))
    except Exception:
        return None


def after_condition(text: str, keyword: str) -> str:
    """Text after the balanced parenthesised condition, or after the keyword."""
    start = text.find("(", len(keyword))
    if start < 0:
        return text[len(keyword):].strip()
    depth = 0
    for index in range(start, len(text)):
        if text[index] == "(":
            depth += 1
        elif text[index] == ")":
            depth -= 1
            if depth == 0:
                return text[index + 1:].strip()
    return ""


def split_top(expression: str, operator: str) -> list[str]:
    """Split on an operator that sits outside parentheses/strings."""
    parts, buffer, depth, in_string = [], [], 0, False
    index = 0
    while index < len(expression):
        char = expression[index]
        if char == '"':
            in_string = not in_string
        if not in_string:
            if char == "(":
                depth += 1
            elif char == ")":
                depth -= 1
            elif depth == 0 and expression.startswith(operator, index):
                parts.append("".join(buffer).strip())
                buffer = []
                index += len(operator)
                continue
        buffer.append(char)
        index += 1
    parts.append("".join(buffer).strip())
    return [part for part in parts if part]


def simplify_guard(guard: str, values: dict[str, str]):
    """Fold concrete conjuncts; False means unreachable, str means simplified guard."""
    kept = []
    for part in split_top(guard, "&&"):
        folded = fold_boolean(part, values)
        if folded is False:
            return False, None
        if folded is True:
            continue
        kept.append(part)
    return (True, None) if not kept else (None, " && ".join(kept))


def negate(condition: str) -> str:
    return f"!({condition})"


ATOMIC_GUARD = re.compile(r"^!?[\w.]+$|^!?\(.*\)$")


def compose(guards: list[str]) -> str | None:
    """Join guards with &&, parenthesising anything that is not atomic."""
    parts = [guard for guard in guards if guard]
    if not parts:
        return None
    if len(parts) == 1:
        return parts[0]
    return " && ".join(part if ATOMIC_GUARD.match(part) else f"({part})" for part in parts)


LOOP_HEADER = re.compile(r"^(?:for|foreach|while|do|using|lock)\b")
LAMBDA_MARK = re.compile(r"=>|\bdelegate\b|^\s*(?:long|int|string|bool|void|double)\s+\w+\s*\(")


def statement_head(text: str):
    """Split at the first top-level ';' or block-closing '}'; report whether terminated."""
    depth = 0
    quote = None
    escaped = False
    for position, char in enumerate(text):
        if quote:
            if escaped:
                escaped = False
            elif char == "\\":
                escaped = True
            elif char == quote:
                quote = None
            continue
        if char in "\"'":
            quote = char
        elif char in "([{":
            depth += 1
        elif char in ")]}":
            if depth == 0:
                return text[:position], True
            depth -= 1
        elif char == ";" and depth == 0:
            return text[:position], True
    return text, False


def return_expression(lines: list[str], number: int, end: int) -> str | None:
    """Return expression, joining continuation lines until the statement terminates."""
    match = re.search(r"\breturn\s+(.*)$", lines[number].strip())
    if not match:
        return None
    expression, complete = statement_head(match.group(1))
    if not complete:
        for following in range(number + 1, min(number + 12, end + 1)):
            expression += " " + lines[following].strip()
            expression, complete = statement_head(expression)
            if complete:
                break
    expression = " ".join(expression.split())
    if not complete:
        expression += " …"
    for marker in ("=>", "delegate"):
        if marker in expression:
            head = expression.split(marker, 1)[0].rstrip()
            expression = f"{head} {marker} {{ … }})"
            break
    return expression[:160] + "…" if len(expression) > 160 else expression


def flow_guards(lines: list[str], begin: int, end: int):
    """Map statement line index -> guard expression from if/else/catch/switch scopes."""
    guards: dict[int, str | None] = {}
    stack: list[dict] = []
    pending: list[dict] = []
    closed: dict[int, list[str]] = {}
    cases: list[str] = []
    case_guard: str | None = None
    case_label: str | None = None
    switch_expr: str | None = None
    # (switch 结束行, switch 表达式, 分支标签, 已证明必然返回的标签)
    reports: list[tuple[int, str | None, list[str], set[str]]] = []
    if_reports: list[tuple[int, str]] = []
    terminals: dict[str, set[str]] = {}

    def assign(number: int, value: str | None):
        """Record a guard, noting switch branches that always return."""
        guards[number] = value
        if not value or value == "lambda":
            return
        text = lines[number].strip()
        inline = re.match(r"^case\s+[^:]+:\s*(.*)$", text)
        if inline:
            text = inline.group(1).strip()
        while text.startswith("{"):
            text = text[1:].strip()
        pieces = [piece.strip().strip("{}").strip() for piece in text.split(";")]
        pieces = [piece for piece in pieces if piece]
        tail = pieces[-1] if pieces else ""
        if not re.match(r"(return|throw)\b", tail):
            return
        if case_label and case_guard and value == case_guard:
            terminals.setdefault(switch_expr or "", set()).add(case_label)
        context = compose([item["guard"] for item in stack if item.get("guard")]
                          + ([case_guard] if case_guard else []))
        if stack and value == context and stack[-1]["kind"] in ("if", "elseif", "else"):
            # 该 if 块一进入就必然返回，块之后的语句对已知条件不可达
            stack[-1]["terminal"] = True

    def remember_label(label: str):
        owner = next((item for item in reversed(stack) if item["kind"] == "switch"), None)
        if owner is not None:
            owner.setdefault("labels", []).append(label)

    def header(text: str):
        caught = re.match(r"catch\s*\(", text)
        if caught:
            return "catch", f"捕获 `{paren_condition(text) or '异常'}`"
        switched = re.match(r"switch\s*\(", text)
        if switched:
            return "switch", paren_condition(text)
        if re.match(r"else\s+if\s*\(", text):
            return "elseif", paren_condition(text)
        if re.match(r"else\b", text):
            return "else", None
        if re.match(r"if\s*\(", text):
            return "if", paren_condition(text)
        if re.match(r"try\b", text):
            return "try", None
        if LOOP_HEADER.match(text):
            return "loop", None
        if LAMBDA_MARK.search(text) and not text.startswith("return "):
            # return 后接 lambda 仍是本函数的返回语句，lambda 体在后续 { 处建帧
            return "lambda", None
        return None, None

    def nested(frame: dict) -> bool:
        return frame["kind"] == "lambda"

    for index in range(begin, end + 1):
        text = lines[index].strip()
        if not text:
            continue
        closes = 0
        while text.startswith("}"):
            closes += 1
            text = text[1:].strip()
        for _ in range(closes):
            if stack:
                frame = stack.pop()
                if frame["kind"] in ("if", "elseif", "else"):
                    closed[len(stack)] = frame["chain"]
                    if frame.get("terminal") and frame.get("guard"):
                        if_reports.append((index, frame["guard"]))
                if frame["kind"] == "switch":
                    reports.append((index, frame.get("switch"), list(frame.get("labels", [])),
                                    set(terminals.get(frame.get("switch") or "", set()))))
                    switch_expr, case_guard, case_label = None, None, None
            pending.clear()
        if not text:
            continue
        if text.startswith("case ") and text.endswith(":"):
            label = text[len("case "):-1].strip().strip('"')
            cases.append(label)
            remember_label(label)
            case_guard = f'switch({switch_expr}) == "{label}"' if switch_expr else f'case "{label}"'
            case_label = label
            continue
        inline_case = re.match(r"^case\s+([^:]+):\s*(\S.*)$", text)
        if inline_case:
            # `case Operation.Check: { return ...; }` 单行 case 必须带自己的分支条件
            label = inline_case.group(1).strip().strip('"')
            cases.append(label)
            remember_label(label)
            case_guard = f'switch({switch_expr}) == "{label}"' if switch_expr else f'case "{label}"'
            case_label = label
            text = inline_case.group(2).strip()
        if text == "default:":
            case_guard = f"switch({switch_expr}) default" if switch_expr else "switch default"
            case_label = None
            continue
        if text.startswith("break") or text.startswith("continue"):
            # 无括号 if 的单语句分支到此结束，不能把条件带给后续语句
            pending.clear()
            case_guard, case_label = None, None
            continue
        kind, condition = header(text)
        if kind:
            depth = len(stack)
            if kind == "if":
                chain = [condition] if condition else []
                guard = condition or "条件未解析"
            elif kind == "elseif":
                previous = closed.pop(depth, [])
                chain = previous + ([condition] if condition else [])
                guard = compose([negate(item) for item in previous] + ([condition] if condition else []))
            elif kind == "else":
                previous = closed.pop(depth, [])
                chain = previous
                guard = compose([negate(item) for item in previous]) or "条件未解析"
            elif kind == "switch":
                switch_expr = condition
                chain, guard = [], None
            else:
                chain, guard = [], condition
            frame = {"kind": kind, "guard": guard, "chain": chain}
            if kind == "switch":
                frame["switch"] = condition
                frame["labels"] = []
            rest = after_condition(text, {"if": "if", "elseif": "else if", "else": "else",
                                          "catch": "catch", "switch": "switch", "try": "try",
                                          "loop": text.split()[0], "lambda": "lambda"}[kind])
            inline_balanced = text.count("{") == text.count("}") and "{" in text
            if inline_balanced:
                # 单行内闭合的块不是外层作用域；但本行的语句仍受这一行的 if/else 约束
                is_lambda = bool(re.search(r"=>|\bdelegate\b", text))
                assign(index, "lambda" if is_lambda else compose(
                    [item["guard"] for item in stack if item.get("guard")]
                    + ([guard] if guard else [])
                    + ([case_guard] if case_guard else [])))
                if kind in ("if", "elseif"):
                    closed[depth] = chain
                continue
            if "{" in text:
                stack.append(frame)
                if kind == "switch":
                    case_guard, case_label = None, None
            elif rest and not rest.startswith(("{", "(")):
                # switch/try 的 rest 只是括号里的表达式，语句体在后续行
                assign(index, "lambda" if any(nested(item) for item in stack) else compose(
                    [item["guard"] for item in stack if item.get("guard")]
                    + ([guard] if guard else [])
                    + ([case_guard] if case_guard else [])))
                if kind in ("if", "elseif"):
                    closed[depth] = chain
            else:
                pending.append(frame)
            continue
        if text == "{":
            if pending:
                for frame in pending:
                    stack.append(frame)
                    if frame["kind"] == "switch":
                        switch_expr = frame.get("switch")
                pending.clear()
            else:
                previous = lines[index - 1].strip() if index > begin else ""
                kind = "lambda" if re.search(r"=>|\bdelegate\b", previous) else "block"
                stack.append({"kind": kind, "guard": None, "chain": []})
            continue
        if pending:
            frames = stack + pending
            last = pending[-1]
            if last["kind"] in ("if", "elseif"):
                closed[len(stack)] = last["chain"]
            pending.clear()
        else:
            frames = stack
        assign(index, "lambda" if any(nested(item) for item in frames) else compose(
            [item["guard"] for item in frames if item.get("guard")] + ([case_guard] if case_guard else [])))
    return guards, cases, reports, if_reports


def simplify_expression(expression: str, values: dict[str, str]) -> str:
    """Fold a ternary whose condition is decided by known registration values."""
    text = expression.strip()
    depth = 0
    quote = None
    escaped = False
    question = None
    colon = None
    nested = 0
    for position, char in enumerate(text):
        if quote:
            if escaped:
                escaped = False
            elif char == "\\":
                escaped = True
            elif char == quote:
                quote = None
            continue
        if char in "\"'":
            quote = char
        elif char in "([{":
            depth += 1
        elif char in ")]}":
            depth -= 1
        elif char == "?" and depth == 0:
            if question is None:
                question = position
            else:
                nested += 1
        elif char == ":" and depth == 0 and question is not None:
            if nested == 0:
                colon = position
                break
            nested -= 1
    if question is None or colon is None:
        return expression
    decision = fold_boolean(text[:question].strip(), values)
    if decision is None:
        return expression
    branch = text[question + 1:colon] if decision else text[colon + 1:]
    return simplify_expression(branch.strip(), values)


def dead_region_end(lines: list[str], start: int, end: int) -> int:
    """First line at/after `start` that closes the block enclosing `start`."""
    level = 0
    for number in range(start, end + 1):
        level += lines[number].count("{") - lines[number].count("}")
        if level < 0:
            return number
    return end


def constructor_location(kind: str, name: str, evidence):
    """Locate the constructor this registration uses: (lines, class, start, end, params)."""
    creator = FUNCTION_CREATOR if kind == "function" else COMMAND_CREATOR
    if not creator.exists():
        return None
    creator_lines = creator.read_text(encoding="utf-8", errors="replace").splitlines()
    call = re.compile(rf'\["{re.escape(name)}"\]\s*=\s*new\s+(\w+)\s*\(([^)]*)\)')
    match = next((item for line in creator_lines if (item := call.search(line))), None)
    if not match:
        return None
    class_name, argument_text = match.group(1), match.group(2)
    consumed = [item.strip() for item in argument_text.split(",")] if argument_text.strip() else []
    for path, line, _signal in evidence:
        if not path.endswith("Creator.Method.cs"):
            continue
        raw = (ROOT / path).read_text(encoding="utf-8", errors="replace").splitlines()
        lines = strip_comments(raw)
        first = line - 1
        last = brace_range(lines, first)
        candidates = []
        for number in range(first, last + 1):
            declaration = re.match(rf"\s*public\s+{re.escape(class_name)}\s*\(([^)]*)\)", lines[number])
            if declaration:
                names = []
                for parameter in declaration.group(1).split(","):
                    parts = parameter.split()
                    if parts:
                        names.append(parts[-1])
                candidates.append((number, names))
        if not candidates:
            continue
        # 注册实参个数决定重载；构造参数名按该重载的位置对齐
        number, names = next((item for item in candidates if len(item[1]) == len(consumed)), candidates[-1])
        # `XmlGetMethod(bool b) : this()` 这类委托构造：基构造里的 ReturnType 同样适用
        chain = []
        current = number
        for _ in range(4):
            chained = re.search(r"\)\s*:\s*this\s*\(([^)]*)\)", lines[current])
            if not chained:
                break
            target_args = [item.strip() for item in chained.group(1).split(",") if item.strip()]
            target = next((item for item in candidates if len(item[1]) == len(target_args)), None)
            if not target or target[0] == current:
                break
            chain.insert(0, (target[0], brace_range(lines, target[0])))
            current = target[0]
        return lines, class_name, number, brace_range(lines, number), names, consumed, chain
    return None


def constructor_values(kind: str, name: str, evidence) -> dict[str, str]:
    """Fold constructor literals (e.g. new MatchMethod(true)) into field values."""
    located = constructor_location(kind, name, evidence)
    if not located:
        return {}
    lines, _class_name, number, body_end, names, consumed, chain = located
    values = {}
    for position, argument in enumerate(consumed):
        if position >= len(names):
            continue
        if argument.lower() in ("true", "false"):
            values[names[position]] = argument.lower()
        elif re.fullmatch(r"[\w.]+", argument):
            # 枚举实参：new DataTableManagementMethod(DataTableManagementMethod.Operation.Create)
            values[names[position]] = ".".join(argument.split(".")[-2:])
    for area in chain + [(number, body_end)]:
        for line_text in lines[area[0]:area[1] + 1]:
            assignment = re.match(r"\s*(\w+)\s*=\s*(\w+)\s*;", line_text)
            if not assignment:
                continue
            field, source = assignment.group(1), assignment.group(2)
            if source.lower() in ("true", "false"):
                values[field] = source.lower()
            elif source in values:
                values[field] = values[source]
    return values


RETURN_TYPEOF = re.compile(r"typeof\(\s*(long|int|string|double|float|Int64|Int32|String|Double|Single)\s*\)")


def evaluate_type(expression: str, values: dict[str, str]) -> str | None:
    """Evaluate a ReturnType expression; None when it depends on unknown state."""
    text = expression.strip()
    ternary = re.match(r"^(.*?)\?(.*?):(.+)$", text)
    if ternary:
        decision = fold_boolean(ternary.group(1).strip(), values)
        if decision is None:
            return None
        text = ternary.group(2) if decision else ternary.group(3)
    found = RETURN_TYPEOF.search(text)
    return NORMALIZED_TYPES[found.group(1)] if found else None


def registered_return_type(kind: str, name: str, evidence, values: dict[str, str]):
    """Return (type, status) for this registration; status says how sure we are."""
    located = constructor_location(kind, name, evidence)
    if not located:
        return None, "未找到构造函数"
    lines, _class_name, number, body_end, _names, _consumed, chain = located
    seen = []
    for start, finish in chain + [(number, body_end)]:
        guards, _cases, _switches, _ifs = flow_guards(lines, start, finish)
        for line_no in range(start, finish + 1):
            match = re.search(r"\bReturnType\s*=\s*(.+?);", lines[line_no])
            if not match:
                continue
            guard = guards.get(line_no)
            decision = True if not guard else simplify_guard(guard, values)[0]
            seen.append((decision, evaluate_type(match.group(1), values), match.group(1).strip()))
    if not seen:
        return None, "构造函数未给 ReturnType"
    reachable = [(decision, kind_of, raw) for decision, kind_of, raw in seen if decision is not False]
    if not reachable:
        return None, "构造条件均为假，无法确定"
    if len(reachable) == 1:
        decision, kind_of, _raw = reachable[0]
        return (kind_of, "按注册实参推导" if decision is True else "构造条件未能判定")
    kinds = {kind_of for _decision, kind_of, _raw in reachable}
    if len(kinds) == 1:
        return kinds.pop(), "按注册实参推导"
    return None, "构造条件无法判定（多个可能类型）"


# 人工核对过的边界语义：生成器只扫描 GetIntValue/GetStrValue **方法体内**的 throw，
# 校验发生在被调方（如 p.IsArrayRangeValid）时，机械扫描会退化成「未解析」。
# 这些结论已按源码复核（MAXARRAY/MINARRAY：Creator.Method.cs:3679 校验 + 3680 的
# GetMaxArray 无条件读 p[start]），固定在这里，避免每次生成丢失。
BOUNDARY_OVERRIDES = {
    "MAXARRAY": "`IsArrayRangeValid` 检查原变量下标和范围边界（`Function/Creator.Method.cs:3679`）；`start` 等于数组长度时，`VariableEvaluator.GetMaxArray` 的初值读取越界。",
    "MINARRAY": "`IsArrayRangeValid` 检查原变量下标和范围边界（`Function/Creator.Method.cs:3679`）；`start` 等于数组长度时，`VariableEvaluator.GetMaxArray` 的初值读取越界。",
}

def generated(kind: str, name: str, text: str) -> str:
    out = [BEGIN]
    listed = name.upper() in authoritative_names(kind)
    evidence = source_evidence(kind, name)
    details = []
    dead_details = []
    if kind == "function":
        types, returns, boundaries, disabled = [], [], [], []
        parsed_methods, shared_note = [], []
        values = constructor_values(kind, name, evidence)
        return_type, return_type_status = registered_return_type(kind, name, evidence, values)
        # 本注册的 ReturnType 决定唯一入口：string -> GetStrValue，其余整型 -> GetIntValue
        wanted_entry = ("GetStrValue" if return_type == "string" else "GetIntValue") if return_type else None
        for path, line, _class_name in evidence:
            if not path.endswith("Creator.Method.cs"):
                continue
            raw = (ROOT / path).read_text(encoding="utf-8", errors="replace").splitlines()
            lines = strip_comments(raw)
            first = line - 1
            if raw[first].lstrip().startswith("//"):
                disabled.append(f"`{_class_name}`（`{path}:{line}`）")
                continue
            last = brace_range(lines, first)
            for constructor_line in lines[first:last + 1]:
                if "ReturnType" not in constructor_line:
                    continue
                for type_match in re.finditer(
                        r'typeof\(\s*(long|int|string|double|float|Int64|Int32|String|Double|Single)\s*\)',
                        constructor_line):
                    types.append(NORMALIZED_TYPES[type_match.group(1)])
            guards, cases, reports, if_reports = flow_guards(lines, first, last)
            matched = name.upper() in {case.upper() for case in cases}
            # 构造参数已确定枚举值时，命中“必然返回”分支之后的语句对该注册不可达
            dead_lines: set[int] = set()
            for end_index, switch_name, _labels, terminal_labels in reports:
                known = values.get(switch_name) if switch_name else None
                if known and known in terminal_labels:
                    stop = dead_region_end(lines, end_index + 1, last)
                    dead_lines |= set(range(end_index + 1, stop))
            for end_index, condition in if_reports:
                decision, _ = simplify_guard(condition, values)
                if decision is True:
                    stop = dead_region_end(lines, end_index + 1, last)
                    dead_lines |= set(range(end_index + 1, stop))
            for method, begin, end in evaluation_methods(lines, first, last):
                if wanted_entry and method != wanted_entry:
                    # 另一个入口在本注册下会被 ReturnType 拒绝，不能当作本函数的求值实现
                    continue
                parsed_methods.append(f"{method}（`{path}:{begin + 1}-{end + 1}`）")
                for number in range(begin, end + 1):
                    code = lines[number].strip()
                    if not code:
                        continue
                    if number in dead_lines:
                        continue
                    guard = guards.get(number)
                    if guard == "lambda":
                        continue
                    if guard:
                        decision, guard = simplify_guard(guard, values)
                        if decision is False:
                            continue
                        if decision is True:
                            guard = None
                    switched = re.search(r'switch\((\w+)\) == "([^"]+)"', guard or "")
                    if switched:
                        switch_name, label = switched.group(1), switched.group(2)
                        expected = values.get(switch_name)
                        if expected is not None:
                            # 注册实参已确定枚举值：只保留本注册操作自己的分支
                            if expected != label:
                                continue
                        elif matched:
                            if label.upper() != name.upper():
                                continue
                        elif cases:
                            shared_note.append(f"共享实现按 `switch({switch_name})` 分派，本注册名不在 case 列表中")
                    if re.search(r"throw\s+new\s+CodeEE", code):
                        boundaries.append((path, number + 1, guard))
                    returned = return_expression(lines, number, end)
                    if returned:
                        returns.append((path, number + 1, simplify_expression(returned, values), guard))
        if return_type:
            out.append(f"- 返回 C# 类型：`{return_type}`（{return_type_status}）。")
        elif types:
            out.append("- 返回 C# 类型：未从注册实参确定（实现类中出现 "
                       f"`{', '.join(dict.fromkeys(types))}`，{return_type_status}）；语义未知。")
            out.append("- 语义状态：ReturnType 未确定，下列返回值可能混入多个求值入口，不可作为本函数的权威契约。")
        else:
            out.append("- 返回 C# 类型：未从可定位的注册实现中提取；语义未知。")
        if any("commented registration" in signal for _path, _line, signal in evidence):
            out.append("- 注册状态：源码注册行被注释；当前运行时不可调用。")
        if disabled:
            out.append("- 实现状态：" + "、".join(disabled) + " 整段被注释；当前运行时不可调用，无返回值语义。")
        if parsed_methods:
            out.append("- 求值实现：" + "、".join(parsed_methods) + "。")
        if shared_note:
            out.append("- 共享实现：" + "；".join(dict.fromkeys(shared_note)) + "。")
        if returns and not disabled:
            unique = list(dict.fromkeys(returns))
            rendered = []
            for path, line, expr, guard in unique[:6]:
                rendered.append(f"当 `{guard}` 时 `{expr}`（`{path}:{line}`）" if guard
                                else f"`{expr}`（`{path}:{line}`）")
            suffix = f"；另有 {len(unique) - 6} 处返回见实现" if len(unique) > 6 else ""
            out.append("- 正常返回：" + "；".join(rendered) + suffix + "。")
        elif not disabled:
            out.append("- 正常返回：未在 GetIntValue/GetStrValue 中找到 return 语句；语义未知。")
        if boundaries and not disabled:
            unique = list(dict.fromkeys(boundaries))
            rendered = []
            for path, line, guard in unique[:8]:
                if not guard:
                    rendered.append(f"直接抛 CodeEE（`{path}:{line}`）")
                elif guard.startswith("捕获"):
                    rendered.append(f"{guard} 时抛 CodeEE（`{path}:{line}`）")
                else:
                    rendered.append(f"条件 `{guard}` 时抛 CodeEE（`{path}:{line}`）")
            suffix = f"；另有 {len(unique) - 8} 处见实现" if len(unique) > 8 else ""
            out.append("- 边界/异常：" + "；".join(rendered) + suffix + "。")
        elif not disabled:
            if name in BOUNDARY_OVERRIDES:
                out.append("- 边界/异常：" + BOUNDARY_OVERRIDES[name])
            else:
                scanned = wanted_entry or "GetIntValue/GetStrValue"
                out.append(f"- 边界/异常：{scanned} 中未找到显式 CodeEE；依赖的被调函数异常未解析。")
    else:
        zero_int = []
        zero_str = []
        zero_int_types = []
        one_int = []
        one_str = []
        odd_index = []
        dead = []
        dead_at = []
        state_writes = []
        for path, line, _class_name in evidence:
            if not path.endswith(("Creator.Method.cs", "Instraction.Child.cs")):
                continue
            raw = (ROOT / path).read_text(encoding="utf-8", errors="replace").splitlines()
            lines = strip_comments(raw)
            depth = 0
            opened = False
            # 复用控制流守卫：只有不带任何条件的 throw 才算“无条件终止”
            guards, _cases, _reports, _if_reports = flow_guards(lines, line - 1, brace_range(lines, line - 1))
            terminators: dict[int, tuple] = {}
            for line_no, candidate in enumerate(lines[line - 1:], line):
                code = candidate.strip()
                depth += code.count("{") - code.count("}")
                opened = opened or "{" in code
                for key in [k for k in terminators if k > depth]:
                    del terminators[key]
                plain = "{" not in code and "}" not in code
                if plain and re.match(r'throw\s+new\b', code) and code.endswith(";") \
                        and guards.get(line_no - 1) is None:
                    terminators[depth] = (path, line_no, code)   # 同层之后的语句不可达
                # 权威实现里既有 RESULT / RESULTS，也有 RESULT_ARRAY[i] / RESULTS_ARRAY[i]
                assignment = re.search(
                    r'\b(RESULT_ARRAY|RESULTS_ARRAY|RESULTS?|Results)\s*'
                    r'(?:\[\s*([^\]]*?)\s*\])?\s*=\s*(.+?);', code)
                setter = re.search(
                    r'\b(RESULT_ARRAY|RESULTS_ARRAY|RESULTS?|Results)\s*'
                    r'(?:\[\s*([^\]]*?)\s*\])?\s*\.\s*SetValue\s*\(', code)
                matched = assignment or setter
                if matched:
                    target = matched.group(1)
                    index = matched.group(2)
                    expr = assignment.group(3) if assignment else ""
                    is_string = target.startswith("RESULTS")
                    record = (path, line_no, code)
                    spot = (index or "0").strip()
                    # 外层已无条件抛错，本层写入同样不可达
                    term = next((terminators[key] for key in sorted(terminators) if key <= depth), None)
                    if term:
                        dead.append(record)
                        if term not in dead_at:
                            dead_at.append(term)
                    elif spot == "1":
                        (one_str if is_string else one_int).append(record)
                    elif spot == "0":
                        if is_string or re.search(r'GetStrValue\s*\(|^"', expr):
                            zero_str.append(record)
                        else:
                            zero_int.append(record)
                            zero_int_types.append('int/long' if re.search(r'GetIntValue\s*\(|^-?\d+\b', expr) else '未解析')
                    else:
                        odd_index.append(record)
                if re.search(r'\bSetValue\s*\(', code) and not setter:
                    state_writes.append((path, line_no, code))
                if opened and depth == 0:
                    break
        for path, line_no, code in dead_at:
            out.append(f"- 执行入口：`{path}:{line_no}` 处无条件 `{code}`，其后的同块语句不可达。")
        if zero_int:
            types = '、'.join(dict.fromkeys(zero_int_types)) or '未解析'
            out.append(f"- RESULT:0 类型：{types}；写入表达式见下方实现证据（未推断表达式的业务含义）。")
        else:
            out.append("- RESULT:0：源码未显式写 RESULT；间接调用的行为未解析。")
        if zero_str:
            out.append("- RESULTS:0 类型：str；写入表达式见下方实现证据（未推断表达式的业务含义）。")
        else:
            out.append("- RESULTS:0：源码未显式写 RESULTS；间接调用的行为未解析。")
        out.append("- RESULT:1：" + ("发现显式写入，见下方实现证据。" if one_int else "未定位到明确写入；间接调用未知。"))
        out.append("- RESULTS:1：" + ("发现显式写入，见下方实现证据。" if one_str else "未定位到明确写入；间接调用未知。"))
        if odd_index:
            out.append("- 其他下标：写入下标不是字面量 0/1，对应 RESULT 下标未推断；见下方实现证据。")
        out.append("- 角色/全局状态：" + ("存在 SetValue 调用，写入对象见下方证据；影响范围未解析。" if state_writes else "未发现 SetValue 调用；其他赋值及间接调用的影响未解析。"))
        for path, line, detail in zero_int + zero_str + one_int + one_str + odd_index:
            details.append((path, line, detail))
        for path, line, detail in state_writes:
            details.append((path, line, detail))
        for path, line, detail in dead:
            dead_details.append((path, line, detail))
    if evidence:
        for path, line, _signals in evidence:
            out.append(f"- 权威源码定位：`{path}:{line}`。")
        for path, line, detail in details:
            out.append(f"- 实现证据：{detail}（`{path}:{line}`）。")
        for path, line, detail in dead_details:
            out.append(f"- 不可达证据（历史实现，勿当作当前行为）：{detail}（`{path}:{line}`）。")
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
            if path.stem in NON_SOURCE_DOCS:
                continue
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
