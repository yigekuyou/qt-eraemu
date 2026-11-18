#!/usr/bin/env python3
# ---------------------------------------------------------------------------
# check_doc_smoke.py —— 组 35（文档语义冒烟）的静态校验（不执行 ERB）
#
# 检查项：
#   1. 清单与组文件一致：doc_smoke.tsv 里 mode=call 的条目数 == ERB 里的语句数
#      （skip 条目必须留下 `; SKIP <name> —— <原因>` 注释）
#   2. 组内每条命令语句的首个标识符必须是已知命令（标准/EE 清单）或已知变量赋值
#   3. 用到的变量必须在组内 #DIM/#DIMS 声明，或属于内置变量/伪变量/CSV 变量白名单
#   4. 结构关键字不得作为独立语句出现（IF/FOR/BREAK/BEGIN/RETURN…）
#   5. 代码块/字符串引号配对、无制表符、无全角括号
#
# 用法：python3 test/check_doc_smoke.py
# ---------------------------------------------------------------------------
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
DATA = ROOT / "test/data"
ERB = ROOT / "test/example/ERB/21_DOC_SMOKE.ERB"

# 块结构（按名字规则判定，而非枚举）
#   开块 → 闭块：PRINTDATA*/STRDATA → ENDDATA；DATALIST → ENDLIST；
#   TRYC*（带 C 的 catch 族）→ ENDCATCH；*LIST 族 → ENDFUNC（FUNC 行是块内条目）
CATCH_FAMILY = {"TRYCCALL", "TRYCCALLFORM", "TRYCJUMP", "TRYCJUMPFORM",
                "TRYCGOTO", "TRYCGOTOFORM"}
LIST_FAMILY = {"TRYCALLLIST", "TRYJUMPLIST", "TRYGOTOLIST"}
CLOSERS = {"ENDIF", "ENDSELECT", "NEXT", "WEND", "LOOP", "REND", "ENDDATA",
           "ENDLIST", "ENDFUNC", "ENDCATCH"}
# 完全不能作为独立语句出现（必须由块携带）
FORBIDDEN_ALONE = {
    "SIF", "ELSE", "ELSEIF", "CASE", "CASEELSE", "BREAK", "CONTINUE", "BEGIN",
    "SET", "REF", "REFBYNAME",
}
# 这些是「块内条目」，只有对应块开着时才合法
BLOCK_BODY = {"DATA": "ENDDATA", "DATAFORM": "ENDDATA", "CATCH": "ENDCATCH"}
# 组体中间禁止提前返回（组自身收尾的 RETURN 在末尾，见下方 allowed_tail）
RETURN_FAMILY = {"RETURN", "RETURNF", "RETURNFORM"}


def opener_of(head: str, stack) -> str | None:
    """返回该语句头期望的闭块关键字；不是开块则 None。"""
    if head.startswith("PRINTDATA") or head == "STRDATA":
        return "ENDDATA"
    if head == "DATALIST":
        return "ENDLIST"
    if head in CATCH_FAMILY:
        return "ENDCATCH"
    if head in LIST_FAMILY:
        return "ENDFUNC"
    if head == "FUNC":
        # LIST 块内的 FUNC 是列表条目，不再开块
        if stack and stack[-1][1] == "ENDFUNC":
            return None
        return "ENDFUNC"
    if head in ("IF", "SELECTCASE", "FOR", "WHILE", "DO", "REPEAT"):
        return {"IF": "ENDIF", "SELECTCASE": "ENDSELECT", "FOR": "NEXT",
                "WHILE": "WEND", "DO": "LOOP", "REPEAT": "REND"}[head]
    return None


# 内置变量 / 伪变量 / CSV 变量（允许直接出现）
BUILTIN = {
    "RESULT", "RESULTS", "COUNT", "TARGET", "MASTER", "ASSI", "PLAYER", "ASSIPLAY",
    "MONEY", "DAY", "TIME", "NO", "CHARANUM", "RAND", "LINECOUNT", "ISTIMEOUT",
    "SELECTCOM", "PREVCOM", "NEXTCOM", "LOSEBASE", "UP", "DOWN", "PALAMLV",
    "EXPLV", "EJAC", "FLAG", "TFLAG", "CFLAG", "CDFLAG", "CSTR", "CDOWN", "CUP",
    "DOWNBASE", "TCVAR", "TSTR", "TEQUIP", "TALENT", "EXP", "MARK", "RELATION",
    "JUEL", "EQUIP", "BASE", "MAXBASE", "ABL", "NOITEM", "ITEM", "ITEMPRICE",
    "NICKNAME", "CALLNAME", "NAME", "MASTERNAME", "CFLAG", "PALAM", "STAIN",
    "STR", "SAVESTR", "GLOBALS", "GLOBAL", "LOCAL", "LOCALS", "ARG", "ARGS",
    "A", "B", "C", "D", "E", "F", "G", "H", "I", "J", "K", "L", "M", "N", "O",
    "P", "Q", "R", "S", "T", "U", "V", "W", "X", "Y", "Z", "DA", "DB", "DC",
    "DD", "DE", "TA", "TB", "DITEMTYPE", "GAMEBASE_TITLE", "WINDOW_TITLE",
}
# 组内允许调用的“辅助”：断言与汇总（由其它组定义）
HELPERS = {"ASSERT_TRUE", "ASSERT_TYPE_FREE", "ASSERT_EQUAL", "TEST_SUMMARY"}
# 声明可带修饰符：#DIM(S) [GLOBAL|SAVEDATA] [CONST] [REF|REFBYNAME] [DYNAMIC] NAME
VAR_DECL = re.compile(
    r"^#DIMS?(?:\s+(?:GLOBAL|SAVEDATA|CONST|REF|REFBYNAME|DYNAMIC))*\s+([A-Za-z_][A-Za-z0-9_]*)")
CALL_RE = re.compile(r"^([A-Z][A-Z_0-9]*)\b")


def load_cmd_names() -> set[str]:
    names = set()
    for f in ("emuera_standard_cmds.txt", "emuera_ee_cmds.txt", "emuera_standard_funcs.txt"):
        for line in (DATA / f).read_text(encoding="utf-8").splitlines():
            line = line.strip()
            if line and not line.startswith("#"):
                names.add(line)
    return names


def closer_check(blocks_map, closer, lineno, problems, stack):
    """闭合关键字需与最近的未闭合块匹配。"""
    if not stack:
        problems.append(f"{lineno}: 出现闭合关键字 «{closer}» 但无未闭合块")
        return
    open_kw, expect, at = stack[-1]
    if expect != closer:
        problems.append(f"{lineno}: 闭合 «{closer}» 与第 {at} 行的 «{open_kw}»（应为 «{expect}»）不匹配")
        return
    stack.pop()


def main() -> int:
    text = ERB.read_text(encoding="utf-8")
    # Validate generated content, excluding its separate scene entry.
    text = text[text.index(";============================================================="): ]
    lines = text.splitlines()
    problems: list[str] = []

    declared = {m.group(1).upper() for line in lines if (m := VAR_DECL.match(line))}
    erh = ERB.with_suffix(".ERH")
    if erh.exists():
        declared |= {m.group(1).upper() for line in erh.read_text(encoding="utf-8").splitlines()
                     if (m := VAR_DECL.match(line))}
    cmds = load_cmd_names()

    n_stmt = n_skip = 0
    blocks: list[tuple[str, str, int]] = []
    for i, line in enumerate(lines, 1):
        s = line.strip()
        if not s or s.startswith(";"):
            if s.startswith("; SKIP "):
                n_skip += 1
            continue
        if s.startswith("@") or s.startswith("#"):
            continue
        # `$标签` 是跳转目标而不是语句，语句计数与关键字分类都不应看它
        if s.startswith("$"):
            continue
        # `[IF_DEBUG]` / `[IF_NDEBUG]` / `[ENDIF]` 是预处理块标记，装载期由预处理器
        # 消费掉，既不是语句也不参与块配对检查
        if re.fullmatch(r"\[[A-Z_]+\]", s):
            continue
        if "\t" in line:
            problems.append(f"{i}: 含制表符")
        if s.count('"') % 2:
            problems.append(f"{i}: 引号不成对：{s[:60]}")
        # 赋值：必须真的含 `=`（`NAME[i] = …` 或 `NAME += …`），目标须已声明
        # 判定顺序：已知命令 → 赋值（目标须已声明/内置）→ 块关键字 → 未知
        m = CALL_RE.match(s)
        head = m.group(1) if m else None
        is_cmd = head in cmds or head in declared or head in BUILTIN or head in HELPERS
        m_asg = re.match(r"^([A-Za-z_][A-Za-z0-9_]*)(\[[^\]]*\])*\s*(\+|-|\*|/|%|')?=(?!=)", s)
        if m_asg and not is_cmd:
            tgt = m_asg.group(1).upper()
            if tgt not in declared and tgt not in BUILTIN:
                problems.append(f"{i}: 赋值目标未声明 «{tgt}»")
            n_stmt += 1
            continue
        if head:
            helper_head = next((prior.strip() for prior in reversed(lines[:i - 1])
                                if prior.strip().startswith("@")), "")
            in_helper = helper_head in {"@SMOKE_DEFAULTS(VALUE, EXTRA = 7)", "@SMOKE_PICK(POOL, POS = 0)"}
            if head in BLOCK_BODY:
                want = BLOCK_BODY[head]
                if not any(exp == want for _, exp, _ in blocks):
                    problems.append(f"{i}: «{head}» 不在 {want} 块内，不得单独成句")
            elif head in RETURN_FAMILY:
                in_helper = any(line.strip().startswith(("@SMOKE_DEFAULTS", "@SMOKE_PICK")) for line in lines[:i - 1])
                if not in_helper and i < len(lines) - 4:
                    problems.append(f"{i}: 组体中间出现 «{head}»，会提前结束本组")
            elif head in FORBIDDEN_ALONE:
                if not in_helper:
                    problems.append(f"{i}: 该关键字不得单独成句 «{head}»")
            elif (exp := opener_of(head, blocks)) is not None:
                blocks.append((head, exp, i))
            elif head in CLOSERS:
                closer_check(None, head, i, problems, blocks)
            elif not is_cmd:
                problems.append(f"{i}: 未知语句头 «{head}»")
            n_stmt += 1
            continue
        problems.append(f"{i}: 无法归类的语句 «{s[:60]}»")

    for open_kw, expect, at in blocks:
        problems.append(f"第 {at} 行的 «{open_kw}» 未见 «{expect}» 闭合")

    # 清单一致性：逐条比对生成标记，防止删除、重排遗漏或 skip 被渲染成调用。
    rows = [l.split("\t") for l in (DATA / "doc_smoke.tsv").read_text(encoding="utf-8").splitlines()
            if l.strip() and not l.startswith("#")]
    # 历史 TSV 有 5 列，后续增加 input / expected；统一补齐可选列。
    normalized = []
    for row in rows:
        if not 5 <= len(row) <= 8:
            problems.append(f"清单行列数错误（应为 5 至 8 列，实际 {len(row)} 列）: {row[0] if row else '<空行>'}")
            continue
        normalized.append(row + [""] * (8 - len(row)))
        if len(row) >= 8 and row[7] and (not row[7].startswith("xfail: ") or not row[7][7:].strip()):
            problems.append(f"清单条目 «{row[0]}» 的 xfail 原因必须是非空的 'xfail: ...'")
    manifest = {}
    for row in normalized:
        manifest.setdefault((row[0], row[1]), []).append(row)
    marker_rows = []
    for i, line in enumerate(lines, 1):
        m = re.fullmatch(r"; (?:DOC_SMOKE|DOC_EXAMPLE) (\S+) (\w+) (call|skip)(?: xfail=(.+))?", line.strip())
        if m:
            marker_rows.append((m.group(1), m.group(2), m.group(3), i, m.group(4) or "") )
    from collections import Counter
    marker_keys = [(name, kind) for name, kind, _, _, _ in marker_rows]
    manifest_keys = Counter((r[0], r[1]) for r in normalized)
    if Counter(marker_keys) != manifest_keys:
        problems.append("生成物条目集合与完整清单不一致（缺失/多余条目）")
    seen = Counter()
    for marker_index, (name, kind, mode, at, marker_xfail) in enumerate(marker_rows):
        key = (name, kind)
        index = seen[key]
        seen[key] += 1
        candidates = manifest.get(key, [])
        row = candidates[index] if index < len(candidates) else None
        next_marker_at = (marker_rows[marker_index + 1][3]
                          if marker_index + 1 < len(marker_rows) else len(lines) + 1)
        block = lines[at:next_marker_at - 1]
        executable = [line.strip() for line in block
                      if line.strip() and not line.strip().startswith((";", "//", "@", "#"))]
        if len(executable) >= 3 and executable[-3] == 'CALL ASSERT_TRUE, 1, @"组35 文档语义冒烟执行完毕（无异常中断）"' and executable[-2:] == ["NONG += RESULT", "RETURN NONG"]:
            del executable[-3:]
        next_line = lines[at].strip() if at < len(lines) else ""
        if mode == "call" and kind not in ("error", "warning") and not executable:
            problems.append(f"call 条目 «{name}/{kind}» 没有可执行 snippet")
        if row and row[2] != mode:
            problems.append(f"生成物条目 «{name}/{kind}» mode 与清单 {row[2]} 不一致")
        if row and marker_xfail != (row[7][7:] if row[7] else ""):
            problems.append(f"生成物条目 «{name}/{kind}» xfail 与清单不一致")
        if row and kind == "language" and name.startswith("DOC_EXAMPLE_"):
            if at >= len(lines) or not lines[at].strip().startswith("; SOURCE test/data/"):
                problems.append(f"文档示例 «{name}» 缺文档来源标记")
        elif row and kind == "language" and (at >= len(lines) or not lines[at].strip().startswith("; SOURCE test/data/language/")):
            problems.append(f"语言条目 «{name}» 缺文档来源标记")
        if row and kind in ("error", "warning"):
            expected = row[6]
            prefix = "warn:" if kind == "warning" else "err:"
            if mode != "call":
                problems.append(f"负向条目 «{name}» 必须使用 call 隔离执行")
            if not expected.startswith(prefix) or not expected[len(prefix):].strip():
                problems.append(f"{kind} 条目 «{name}» 缺少 {prefix}<消息要点>")
            if not any(line.strip() == f"; ISOLATED_FIXTURE {name} {expected}" for line in block):
                problems.append(f"{kind} 条目 «{name}» 缺少隔离夹具标记")
            elif not any(line.startswith(";   ") and line[4:].strip() for line in block):
                problems.append(f"{kind} 条目 «{name}» 没有隔离执行语句")
        if row and mode == "call" and kind not in ("error", "warning"):
            expected = row[6]
            decoded = re.sub(r"\\\\|\\n", lambda match: "\\" if match.group(0) == "\\\\" else "\n", row[3])
            expected_exec = [part.strip() for part in decoded.splitlines()
                             if part.strip() and not part.strip().startswith((";", "//"))]
            actual_exec = executable
            if expected:
                assertion_re = re.compile(rf'^CALL ASSERT_(?:EQ|SEQ)\(.+,\s*"{re.escape(name)}"\)$')
                if len(actual_exec) < len(expected_exec) + 2:
                    problems.append(f"call 条目 «{name}» 生成语句少于清单 snippet/断言")
                else:
                    tail = actual_exec[len(expected_exec):]
                    if len(tail) != 2 or not assertion_re.fullmatch(tail[0]) or tail[1] != "NONG += RESULT":
                        problems.append(f"call 条目 «{name}» snippet 后缺少对应断言与 NONG 累计")
                    actual_exec = actual_exec[:len(expected_exec)]
            if actual_exec != expected_exec:
                problems.append(f"call 条目 «{name}» 生成 snippet 与清单不一致")
        if row and mode == "skip":
            skip_line = next((line.strip() for line in block if line.strip().startswith("; SKIP ")), "")
            wanted_skip = f"; SKIP {name} —— {row[4]}".rstrip()
            if skip_line != wanted_skip:
                problems.append(f"skip 条目 «{name}» 的 SKIP 注释与清单 note 不一致")
        if mode == "call" and next_line.startswith(f"; SKIP {name} ——"):
            problems.append(f"call 条目 «{name}» 被渲染为 SKIP")
    for row in normalized:
        name, kind, mode, _, note, _, expected, *_ = row
        if kind in ("func", "cmd") and mode == "call" and not expected:
            problems.append(f"公共条目 «{name}» 不得静默无期望")
        if kind in ("func", "cmd") and mode == "skip":
            # 每个 skip 条目都要给出「定论」：要么指向真实存在的具名断言，
            # 要么明确「引擎侧不测（理由）」。「无法在无交互环境判定」这种
            # 含糊措辞不再接受 —— 它等于没判定。
            ordinary = re.fullmatch(
                r"跳过：(需要玩家交互|需要图形/音频/宿主|控制流语句本身)；(由组.+覆盖(?:（.+）)?|引擎侧不测（.+）)", note)
            special = note in {"跳过：非 C# 命令的伪名；无对应实现", "跳过：宿主文本框；引擎侧不测（文本框内容由宿主控件持有）"}
            if not ordinary and not special:
                problems.append(f"公共 skip 条目 «{name}» 缺少规范类别及覆盖理由")
            reference = re.search(r"由组(\d+)覆盖（(.+)）$", note)
            if reference:
                group, assertion = reference.groups()
                # Manifest references retain historical assertion labels. Resolve
                # their named evidence across the consolidated scene sources.
                files = list((ROOT / "test/example/ERB").rglob("*.ERB"))
                files += list((ROOT / f"test/interaction/{int(group)}").glob("*.ERB"))
                found = any(any((f'"{assertion}"' in line and "CALL ASSERT_" in line or line.strip() == f"PRINTL [PASS] {assertion}")
                                for line in path.read_text(encoding="utf-8").splitlines())
                            for path in files)
                if not found:
                    problems.append(f"公共 skip 条目 «{name}» 引用组{group}但找不到具名断言 «{assertion}»")
    n_call_manifest = sum(1 for r in normalized if r[2] == "call")
    n_skip_manifest = sum(1 for r in normalized if r[2] == "skip")
    expected_rows = {r[0]: r[6] for r in normalized if r[6].startswith(("int:", "str:", "same:"))}
    expected_calls = {}
    for i, line in enumerate(lines, 1):
        m = re.match(r'^CALL ASSERT_(EQ|SEQ)\([^,]+,\s*(.*?),\s*"([^"]+)"\)', line.strip())
        if m:
            expected_calls[m.group(3)] = (i, m.group(1), m.group(2))
            if i >= len(lines) or lines[i].strip() != "NONG += RESULT":
                problems.append(f"第 {i} 行语义断言后缺少失败计数累计")
    if len(expected_calls) != len(expected_rows):
        problems.append(f"生成物断言数 {len(expected_calls)} != 清单带期望行数 {len(expected_rows)}")
    for name, value in expected_rows.items():
        if name not in expected_calls:
            problems.append(f"期望条目 «{name}» 缺少生成断言")
        elif not re.fullmatch(r"(int|str|err|warn|same):.*", value):
            problems.append(f"期望格式非法 «{name}»: {value}")
        else:
            kind, want = value.split(":", 1)
            _line, assertion, actual = expected_calls[name]
            if kind == "same":
                # 还原断言：读回值必须等于快照变量（不依赖初始值绝对值）
                if assertion not in ("EQ", "SEQ") or actual != want:
                    problems.append(f"期望条目 «{name}» 的还原断言与清单不一致")
                continue
            escaped = want.replace('\\', '\\\\').replace('"', '\\"').replace('\n', '\\n').replace('\t', '\\t')
            want_literal = want if kind in ("int", "err", "warn") else f'"{escaped}"'
            expect_assertion = "SEQ" if kind == "str" else "EQ"
            if assertion != expect_assertion or actual != want_literal:
                problems.append(f"期望条目 «{name}» 的生成断言与清单不一致")
    if set(expected_calls) - set(expected_rows):
        problems.append("生成物包含清单未声明的期望断言: " + ", ".join(sorted(set(expected_calls) - set(expected_rows))))

    print(f"ERB 语句 {n_stmt} 条、SKIP 注释 {n_skip} 条、语义断言 {len(expected_calls)} 条")
    print(f"清单 call {n_call_manifest} / skip {n_skip_manifest} / 带期望 {len(expected_rows)}")
    if n_skip != n_skip_manifest:
        problems.append(f"SKIP 注释条数 {n_skip} != 清单 skip {n_skip_manifest}")
    if n_stmt < n_call_manifest:
        problems.append(f"ERB 语句数 {n_stmt} < 清单 call {n_call_manifest}（多行前置属正常，不得少于）")

    if problems:
        print(f"\n[!] {len(problems)} 个问题：")
        for x in problems[:40]:
            print("   ", x)
        return 1
    print("\n[OK] 静态校验通过")
    return 0


if __name__ == "__main__":
    sys.exit(main())
