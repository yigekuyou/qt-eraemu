#!/usr/bin/env python3
# ---------------------------------------------------------------------------
# check_erb_fixtures.py —— ERB 夹具角色闸门
#
# 背景：test/example/ERB 下有一批「不算断言」的 ERB —— 它们是被断言文件 CALL /
# TRYCCALL 的库（名字表、分派器、探针、装载层）。这类文件本身没有 ASSERT_，
# 若只是「存在」，跑起来等于空跑，却会被覆盖率报告算成「已有用例执行」。
#
# 本闸门要求没有具名断言的文件显式登记。library 必须被带断言的文件引用；
# benchmark 只作为性能工作负载。两种角色的文件一旦新增断言，都需要移除登记。
#
# 清单：test/data/erb_fixture_roles.tsv
#   <相对 ERB 目录的路径> \t <library 或 benchmark> \t <原因>
#
# 用法：
#   python3 test/check_erb_fixtures.py           # 校验（红=退出码1）
#   python3 test/check_erb_fixtures.py --list    # 列出当前缺断言的未登记文件
# ---------------------------------------------------------------------------
import pathlib
import re
import sys
from run_example_contracts import CONTRACTS

ROOT = pathlib.Path(__file__).resolve().parent.parent
ERB_DIR = ROOT / "test/example/ERB"
ROLES_TSV = ROOT / "test/data/erb_fixture_roles.tsv"
ASSERT_CALL = re.compile(r"ASSERT_(EQ|SEQ|TRUE|S)\b")
FUNCTION_DECL = re.compile(r"^@([A-Za-z_][A-Za-z0-9_]*)", re.M)


def erb_files() -> dict[str, pathlib.Path]:
    return {p.relative_to(ERB_DIR).as_posix(): p for p in sorted(ERB_DIR.rglob("*.ERB"))}


def has_assertion(path: pathlib.Path, visited=None) -> bool:
    visited = set() if visited is None else visited
    if path in visited:
        return False
    visited.add(path)
    text = path.read_text(encoding="utf-8", errors="replace")
    if ASSERT_CALL.search(text):
        return True
    # Direct scene entries may delegate to assertion-bearing deep fixtures.
    if not re.match(r"^\d+_", path.name):
        return False
    definitions = set(FUNCTION_DECL.findall(text))
    scene = str(int(path.name.split("_", 1)[0]))
    if any(name in definitions for name, _ in CONTRACTS.get(scene, [])):
        return True
    calls = set(re.findall(r"^CALL ([A-Za-z_][A-Za-z0-9_]*)", text, re.M))
    return any(calls.intersection(FUNCTION_DECL.findall(other.read_text(encoding="utf-8")))
               and has_assertion(other, visited)
               for other in ERB_DIR.rglob("*.ERB") if other != path)


def load_roles() -> dict[str, tuple[str, str]]:
    roles: dict[str, tuple[str, str]] = {}
    if not ROLES_TSV.exists():
        return roles
    for number, line in enumerate(ROLES_TSV.read_text(encoding="utf-8").splitlines(), 1):
        if not line.strip() or line.startswith("#"):
            continue
        fields = line.split("\t")
        if len(fields) != 3 or fields[1] not in {"library", "benchmark"} or not fields[2].strip():
            raise SystemExit(f"{ROLES_TSV.name}:{number}: 需要 <路径>\\t<library 或 benchmark>\\t<原因>")
        roles[fields[0]] = (fields[1], fields[2])
    return roles


def main() -> int:
    listing = "--list" in sys.argv
    files = erb_files()
    roles = load_roles()
    if listing:
        for rel, path in files.items():
            if not has_assertion(path) and rel not in roles:
                print(rel)
        return 0

    problems: list[str] = []
    unregistered = sorted(rel for rel, path in files.items()
                          if not has_assertion(path) and rel not in roles)
    for rel in unregistered:
        problems.append(f"[缺登记] {rel} 没有具名断言，也没在 {ROLES_TSV.name} 登记角色")

    for rel, (role, reason) in sorted(roles.items()):
        path = files.get(rel)
        if path is None:
            problems.append(f"[幽灵登记] {rel} 登记为 {role}，但文件不存在")
            continue
        if has_assertion(path):
            problems.append(f"[角色过期] {rel} 已自带断言，请移除 {role} 登记")
            continue
        if role == "benchmark":
            continue
        stem = path.stem
        text = path.read_text(encoding="utf-8", errors="replace")
        # 引用判定用**文件里声明的函数名**，不用文件名：夹具文件名（ENTRY / DISPATCH）
        # 与它导出的函数名（IN_FLOW_USERCOM）经常不同，按文件名找引用会漏。
        names = {stem} | set(FUNCTION_DECL.findall(text))
        callers = [other for other, other_path in files.items()
                   if other != rel and has_assertion(other_path)
                   and any(re.search(rf"\b{re.escape(name)}\b",
                                     other_path.read_text(encoding="utf-8", errors="replace"))
                           for name in names)]
        if not callers:
            problems.append(f"[空跑] {rel} 声明为 library，但没有任何带断言的文件引用"
                            f" {'/'.join(sorted(names)[:3])}（原因：{reason}）")

    # 游戏用法组复用本闸门，不另设清单和可执行校验脚本。
    semantic_file = files.get("26_LOAD_SEMANTICS.ERB")
    if semantic_file is None:
        problems.append("[语义组] 缺少 26_LOAD_SEMANTICS.ERB")
    else:
        text = semantic_file.read_text(encoding="utf-8")
        text = text[text.index("@TEST_GAME_SEMANTICS"): ]
        code = [line.strip() for line in text.splitlines()
                if line.strip() and not line.lstrip().startswith(";")]
        names = []
        for index, line in enumerate(code):
            if not line.startswith("CALL ASSERT_"):
                continue
            match = re.search(r',\s*"([A-Z0-9_]+)"$', line)
            if not match:
                problems.append(f"[语义组] 断言需要稳定名称：{line}")
            else:
                names.append(match.group(1))
            if index + 1 == len(code) or code[index + 1] != "FAILS += RESULT":
                problems.append(f"[语义组] 断言未立即累计失败数：{line}")
        expected = re.search(r'^#DIM CONST EXPECTED_COUNT = (\d+)$', text, re.M)
        if not expected or len(names) != int(expected.group(1)) + 1:
            problems.append("[语义组] 具名语义断言数与入口 EXPECTED_COUNT 不一致（数量断言另计）")
        if len(names) != len(set(names)):
            problems.append("[语义组] 存在重复断言名")

    if problems:
        for problem in problems:
            print(problem)
        print(f"[FAIL] ERB 夹具角色校验未通过：{len(problems)} 项")
        return 1
    library_count = sum(role == "library" for role, _ in roles.values())
    benchmark_count = len(roles) - library_count
    print(f"[OK] ERB 夹具角色校验通过：{len(files)} 个文件，"
          f"{library_count} 个 library，{benchmark_count} 个 benchmark")
    return 0


if __name__ == "__main__":
    sys.exit(main())
