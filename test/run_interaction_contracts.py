#!/usr/bin/env python3
"""Execute group-owned C# contracts in isolated games, including missing APIs.

A missing API may fail at load time. Only the exact registered function diagnostic
is eligible for XFAIL; crashes, timeouts and unrelated setup errors always fail.
"""
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent

# Historical manifest labels identify assertions; scene IDs select execution.
SCENE_OWNERS = {"9": "11", "11": "13", "15": "13", "16": "12", "17": "18", "23": "12"}


def main():
    cli, game, selection = sys.argv[1:]
    failed = False
    for line in (ROOT / 'test/data/interaction-contracts.tsv').read_text().splitlines():
        if not line or line.startswith('#'):
            continue
        group, name, script, expected, xfail, missing = line.split('\t')
        owner = SCENE_OWNERS[group]
        if selection != owner:
            continue
        if missing == "@inline":
            continue
        with tempfile.TemporaryDirectory(prefix=f'emuera-input-{group}-') as directory:
            fixture = pathlib.Path(directory)
            shutil.copytree(pathlib.Path(game) / 'CSV', fixture / 'CSV')
            (fixture / 'ERB').mkdir()
            shutil.copy2(ROOT / f'test/interaction/{group}/{name}.ERB', fixture / 'ERB/T.ERB')
            result = subprocess.run([cli, str(fixture), '--script', script, '--frames', '0'],
                                    stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                    stderr=subprocess.STDOUT, text=True, timeout=15)
        output = result.stdout
        passed = re.search(rf'^\s*\[PASS\] {name}\s*$', output, re.M)
        mismatch = re.search(rf'^\s*\[FAIL\] {name}: value mismatch\s*$', output, re.M)
        missing_names = missing.split('|') if missing and missing != "-" else []
        missing_api = any(f'未定义的函数 {api}' in output for api in missing_names)
        errors = '执行出错' in output or '[parse error]' in output
        all_required = all(marker in output for marker in (['[PASS] SAVEGAME_CANCEL_100_RESUMES', '[PASS] LOADGAME_CANCEL_100_RESUMES'] if name == 'SAVEGAME_LOADGAME_CANCEL_100' else []))
        # Setup failures are never eligible for a contract's expected failure.
        setup_failure = any('[FAIL]' in line and not re.fullmatch(
            rf'\s*\[FAIL\] {re.escape(name)}: value mismatch\s*', line)
            for line in output.splitlines())
        if name == 'MOUSEB_PRIMITIVE_NO_HOVER_EMPTY':
            required = [f'[PASS] MOUSEB_INJECTED_SLOT{i}_{value}'
                        for i, value in enumerate((1, 10, 10, 1, 0))]
            setup_failure = setup_failure or not all(marker in {line.strip() for line in output.splitlines()}
                                                    for marker in required)
        if setup_failure:
            failed = True
            print(f'[FAIL] ISOLATION_{name}: injection/setup assertion failed')
            print(output)
        elif result.returncode != 0:
            failed = True
            print(f'[FAIL] ISOLATION_{name}: CLI status {result.returncode}')
            print(output)
        elif passed and not errors and all_required:
            if xfail:
                failed = True
                print(f'[XPASS] {name}: remove both xfail registrations')
            else:
                print(f'[PASS] {name}')
        elif xfail and ((mismatch and not errors) or missing_api):
            # Missing function is accepted only if every parse/runtime diagnostic
            # refers to that API; unrelated errors cannot hide behind the XFAIL.
            diagnostics = [s for s in output.splitlines()
                           if '[parse error]' in s or '[era.error]' in s]
            if missing_api and (not diagnostics or any(not any(f'未定义的函数 {api}' in s for api in missing_names) for s in diagnostics)):
                failed = True
                print(f'[FAIL] ISOLATION_{name}: unrelated diagnostic')
                print(output)
            else:
                print(f'[XFAIL] {name}: {xfail}')
        else:
            failed = True
            print(f'[FAIL] ISOLATION_{name}: contract did not complete ({expected})')
            print(output)
    return int(failed)


if __name__ == '__main__':
    sys.exit(main())
