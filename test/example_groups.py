#!/usr/bin/env python3
"""Run the 30 public example themes without mixing legacy scenario state."""
import argparse
import collections
import pathlib
import re
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
REGISTRY = ROOT / "test/example_groups.tsv"
MAIN = ROOT / "test/example/ERB/MAIN.ERB"
RUNNER = ROOT / "test/run_example.sh"


def load_groups():
    groups = {}
    for line in REGISTRY.read_text(encoding="utf-8").splitlines():
        if not line or line.startswith("#"):
            continue
        number, name, scenarios = line.split("\t")
        number = int(number)
        if number in groups:
            raise ValueError(f"duplicate theme: {number}")
        groups[number] = (name, [int(case) for case in scenarios.split(",")])
    if sorted(groups) != list(range(1, 31)):
        raise ValueError("public themes must be exactly 1..30")
    return groups


def check_groups(groups):
    source = MAIN.read_text(encoding="utf-8-sig")
    public, internal = source.split("@EXAMPLE_LEGACY_CASE(CASE_ID)", 1)
    legacy_cases = [int(case) for case in re.findall(r"^\tCASE (\d+)$", internal, re.M)]
    actual = [case for _, cases in groups.values() for case in cases]
    if collections.Counter(actual) != collections.Counter(case for case in legacy_cases if case):
        raise ValueError("registry must cover every internal nonzero scenario exactly once")
    menu = [(int(number), name) for number, name in re.findall(
        r"^PRINTL  \[(\d+)\] (.+)$", public, re.M) if int(number)]
    if menu != [(number, name) for number, (name, _) in groups.items()]:
        raise ValueError("MAIN menu and theme registry differ")
    dispatch, native = public.split("@EXAMPLE_THEME(THEME_ID)", 1)
    for number in groups:
        if f"\tCASE {number}\n\t\tCALL EXAMPLE_THEME, {number}\n" not in dispatch:
            raise ValueError(f"missing menu dispatch: {number}")
    # Safe themes may compose in-game; other themes explicitly direct users to
    # the shell, which supplies each scenario's exact input and configuration.
    for number, (_, cases) in groups.items():
        block = re.search(rf"^\tCASE {number}\n(.*?)(?=^\tCASE |^ENDSELECT)", native, re.M | re.S)
        if block is None:
            raise ValueError(f"missing native theme: {number}")
        called = [int(case) for case in re.findall(r"CALL EXAMPLE_LEGACY_CASE, (\d+)", block[1])]
        if called != cases and "请使用上述命令完整运行" not in block[1]:
            raise ValueError(f"incomplete native theme: {number}")
    print(f"[OK] 30 themes cover all {len(actual)} legacy scenarios exactly once", flush=True)


def run_cases(cases):
    failed = []
    for case in cases:
        print(f"\n== legacy case {case} ==", flush=True)
        result = subprocess.run(["bash", str(RUNNER), "--case", str(case)], cwd=ROOT)
        if result.returncode:
            failed.append(case)
    if failed:
        print(f"[FAIL] legacy cases: {','.join(map(str, failed))}", flush=True)
        return 1
    print("[PASS] all requested scenarios completed", flush=True)
    return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("selection", nargs="?", default="0", help="0: original auto + 74/75; 1..30: theme")
    action = parser.add_mutually_exclusive_group()
    action.add_argument("--list", action="store_true", help="show public themes and legacy mapping")
    action.add_argument("--all", action="store_true", help="run every scenario in all 30 themes")
    action.add_argument("--check-groups", action="store_true", help="validate registry/menu coverage without a build")
    action.add_argument("--validate-case", metavar="CASE", help=argparse.SUPPRESS)
    args = parser.parse_args()
    try:
        groups = load_groups()
        legacy = {case for _, cases in groups.values() for case in cases}
        if args.validate_case is not None:
            if str(int(args.validate_case)) != args.validate_case or int(args.validate_case) not in legacy | {0}:
                parser.error(f"unknown legacy scenario: {args.validate_case}")
            return 0
        if args.check_groups:
            check_groups(groups)
            return 0
        if args.list:
            for number, (name, cases) in groups.items():
                print(f"{number:2}  {name}  [--case {','.join(map(str, cases))}]")
            return 0
        if args.all:
            return run_cases([case for _, cases in groups.values() for case in cases])
        number = int(args.selection)
        if number == 0:
            # Keep the original shared-state auto sequence unchanged, then run
            # the two regressions with their own input/configuration/process.
            return run_cases([0, 74, 75])
        if number in groups:
            name, cases = groups[number]
            print(f"== theme {number}: {name} ==", flush=True)
            return run_cases(cases)
        # Existing generators (e.g. gen_doc_examples.py) and historical links
        # still pass old IDs > 30. These remain explicit single-case aliases;
        # 1..30 always mean the new public themes.
        if number in legacy and number > 30:
            print(f"legacy alias {number}; prefer --case {number}", file=sys.stderr)
            return run_cases([number])
        parser.error("theme must be 0 or 1..30; use --case for a legacy scenario")
    except (ValueError, OSError) as error:
        parser.error(str(error))


if __name__ == "__main__":
    sys.exit(main())
