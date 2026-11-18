#!/usr/bin/env python3
"""List and validate the numbered example scenes, or run the full suite.

The scene count is whatever test/example_groups.tsv declares: the registry is the
single source of truth, so adding a scene needs no edit here.
"""
import argparse
import pathlib
import re
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
REGISTRY = ROOT / 'test/example_groups.tsv'
ERB = ROOT / 'test/example/ERB'


def load_groups():
    groups = {}
    for line in REGISTRY.read_text(encoding='utf-8').splitlines():
        if not line or line.startswith('#'):
            continue
        number, name, filename = line.split('\t')
        number = int(number)
        if number in groups:
            raise ValueError(f'duplicate scene: {number}')
        groups[number] = (name, filename)
    expected = list(range(1, len(groups) + 1))
    if sorted(groups) != expected:
        raise ValueError(f'scenes must be a contiguous 1..{len(groups)} range')
    return groups


def check_groups(groups):
    main = (ERB / 'MAIN.ERB').read_text(encoding='utf-8-sig')
    actual = {p.name for p in ERB.rglob('*.ERB') if re.match(r'^\d+_', p.name)}
    if actual != {filename for _, filename in groups.values()}:
        raise ValueError(f'numbered ERB files must be exactly the {len(groups)} scene files')
    menu = [(int(n), name) for n, name in re.findall(r'^PRINTL  \[(\d+)\] (.+)$', main, re.M) if int(n)]
    if menu != [(n, name) for n, (name, _) in groups.items()]:
        raise ValueError('MAIN menu and scene registry differ')
    dispatch = re.findall(r'^\tCASE (\d+)\n\t\tCALL (EXAMPLE_SCENE_\d+)$', main, re.M)
    if dispatch != [(str(n), f'EXAMPLE_SCENE_{n:02d}') for n in groups]:
        raise ValueError('MAIN must dispatch directly to each same-numbered scene')
    entries = []
    for n, (_, filename) in groups.items():
        if not filename.startswith(f'{n:02d}_'):
            raise ValueError(f'scene/file number mismatch: {n}')
        text = (ERB / filename).read_text(encoding='utf-8-sig')
        entries.extend(re.findall(r'^@(EXAMPLE_SCENE_\d+)$', text, re.M))
    if sorted(entries) != [f'EXAMPLE_SCENE_{n:02d}' for n in groups]:
        raise ValueError('each scene must have exactly one numbered entry')
    if 'EXAMPLE_LEGACY_CASE' in main or 'EXAMPLE_THEME' in main or 'RESULT == -2' in main:
        raise ValueError('obsolete scenario dispatch remains')
    print(f'[OK] exactly {len(groups)} scene files and {len(groups)} direct scene entries', flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    action = parser.add_mutually_exclusive_group(required=True)
    action.add_argument('--list', action='store_true')
    action.add_argument('--check-groups', action='store_true')
    action.add_argument('--all', action='store_true')
    args = parser.parse_args()
    try:
        groups = load_groups()
        check_groups(groups)
        if args.list:
            for n, (name, filename) in groups.items():
                print(f'{n:2}  {name}  [{filename}]')
        if args.all:
            failed = []
            for n, (name, _) in groups.items():
                print(f'\n== scene {n}: {name} ==', flush=True)
                result = subprocess.run(['bash', str(ROOT / 'test/run_example.sh'), str(n)], cwd=ROOT)
                if result.returncode:
                    failed.append(n)
            if failed:
                print(f'[FAIL] scenes: {",".join(map(str, failed))}', flush=True)
                return 1
            print(f'[PASS] all {len(groups)} scenes completed', flush=True)
        return 0
    except (OSError, ValueError) as error:
        parser.error(str(error))


if __name__ == '__main__':
    sys.exit(main())
