#!/usr/bin/env python3
"""Run pure ERB lifetime contracts: run_extension_lifetimes.py CLI GAME.

GAME supplies example CSV data only. Each disposable game contains the dedicated
VarExt.csv and MAIN.ERB; writer and reader use separate CLI processes, so ordinary
and global restores must decode the real files rather than reuse cached snapshots.
Writer row ids travel in separate text files, independent of the extension saves.
"""
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

FIXTURE = Path(__file__).resolve().parent / 'fixtures/extension_lifetimes'
TIMEOUT = 30
DIAGNOSTIC = re.compile(
    r'\[FAIL\]|\[parse (?:error|warn)\]|\[era\.[^]]+\]|\[状态机错误\]|'
    r'执行出错|装载失败|未定义的|错误|警告|\b(?:error|warning|fatal|exception)\b|'
    r'\[save\]|\[!\]', re.IGNORECASE)
PASS = re.compile(r'^\[PASS\] EXT_LIFETIME ([0-9]+) ([A-Z0-9_]+)$')
DONE = re.compile(r'^\[DONE\] EXT_LIFETIME ([A-Z_]+) ([0-9]+)$')


def verification(phase, cleared=''):
    names = []
    for group in 'SGTU':
        suffixes = ['MAP_OBJECT', 'DT_OBJECT', 'DT_SCHEMA_LENGTH', 'DT_SCHEMA_ID',
                    'DT_SCHEMA_VALUE', 'DT_SCHEMA_NUMBER', 'DT_SCHEMA_ID_TYPE',
                    'DT_SCHEMA_VALUE_TYPE', 'DT_SCHEMA_NUMBER_TYPE']
        if group in cleared:
            suffixes += ['MAP_EMPTY', 'MAP_KEYS_EMPTY', 'XML_REMOVED', 'DT_ROWS_EMPTY',
                         'DT_SCHEMA_REUSABLE', 'DT_SCHEMA_STRING', 'DT_SCHEMA_INTEGER']
        else:
            suffixes += ['MAP_SIZE', 'MAP_ORDER', 'MAP_PAYLOAD', 'MAP_TAIL',
                         'XML_OBJECT', 'XML_PAYLOAD', 'DT_ROWS', 'DT_STRING', 'DT_INTEGER']
        suffixes += ['DT_ROW_ID', 'DT_STRING_BY_ID', 'DT_INTEGER_BY_ID']
        names.extend(f'{phase}_{group}_{suffix}' for suffix in suffixes)
    return names


def expectations(mode):
    if mode in (0, 1):
        return 'WRITE', (verification('WRITE_FULL') if mode else []) + ['WRITE_NORMAL_READABLE']
    if mode in (2, 3):
        phase, cleared = ('RESETDATA', 'S') if mode == 2 else ('RESETGLOBAL', 'GT')
        return phase, verification(f'BEFORE_{phase}') + verification(phase, cleared)
    if mode in (4, 5):
        names = verification('BEFORE_LOADDATA') + ['LOADDATA_SYSTEM_LOADEND', 'LOADDATA_SLOT_RESTORED']
        return 'LOADDATA', names + verification('LOADDATA_EMPTY' if mode == 4 else 'LOADDATA_FULL',
                                               'S' if mode == 4 else '')
    names = verification('BEFORE_LOADGLOBAL') + ['LOADGLOBAL_SUCCESS']
    phase = 'LOADGLOBAL_EMPTY' if mode == 6 else 'LOADGLOBAL_FULL'
    return 'LOADGLOBAL', names + [f'{phase}_VARIABLE_RESTORED'] + verification(phase, 'G' if mode == 6 else '')


def run(cli, game, mode):
    phase, expected = expectations(mode)
    result = subprocess.run(
        [str(cli), str(game), '--script', f'i {mode}', '--log', '--check', '--frames', '0'],
        stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
        encoding='utf-8', errors='replace', timeout=TIMEOUT)
    output = result.stdout
    lines = [line.strip() for line in output.splitlines()]
    assertions = [PASS.fullmatch(line) for line in lines if '[PASS]' in line]
    completions = [DONE.fullmatch(line) for line in lines if '[DONE]' in line]
    valid = (result.returncode == 0 and not DIAGNOSTIC.search(output)
             and all(assertions) and all(completions)
             and [(int(m[1]), m[2]) for m in assertions] == list(enumerate(expected, 1))
             and [(m[1], int(m[2])) for m in completions] == [(phase, len(expected))])
    if not valid:
        raise RuntimeError(f'mode {mode} ({phase}), CLI status {result.returncode}: '
                           f'expected {len(expected)} assertions and one completion\n{output}')
    print(f'[PASS] EXTENSION_LIFETIMES mode={mode} {phase}: {len(expected)} assertions')
    return len(expected)


def prepare(game, destination):
    shutil.copytree(game / 'CSV', destination / 'CSV')
    shutil.copy2(FIXTURE / 'CSV/VarExt.csv', destination / 'CSV/VarExt.csv')
    (destination / 'ERB').mkdir()
    shutil.copy2(FIXTURE / 'ERB/MAIN.ERB', destination / 'ERB/MAIN.ERB')
    # Same compact multidimensional sizes as test_extension_roundtrip.cpp:
    # ordinary saves otherwise visit every element of the large default arrays.
    (destination / 'CSV/VariableSize.csv').write_text(
        'DITEMTYPE,2,3\nTA,2,3,4\nTB,2,3,4\n'
        'DA,2,3\nDB,2,3\nDC,2,3\nDD,2,3\nDE,2,3\n', encoding='utf-8')
    (destination / 'emuera.config').write_text(
        'SystemSaveInBinary:YES\nSystemSaveInZip:NO\n'
        'セーブデータをバイナリ形式で保存する:YES\n'
        '履歴ログの行数:5000\n', encoding='utf-8')


def saved_files(game):
    payloads = {}
    for name in ('save80.sav', 'global.sav'):
        path = game / 'sav' / name
        data = path.read_bytes()
        if not data.startswith(b'\x89ERA\r\n\x1a\n'):
            raise RuntimeError(f'{name}: expected an uncompressed binary save')
        payloads[name] = data
    return payloads


def main():
    if len(sys.argv) != 3:
        print('usage: run_extension_lifetimes.py CLI GAME', file=sys.stderr)
        return 2
    cli, game = (Path(value).resolve() for value in sys.argv[1:])
    total = 0
    try:
        with tempfile.TemporaryDirectory(prefix='emuera-extension-lifetimes-') as directory:
            root = Path(directory)
            for writer, readers in ((0, (4, 6)), (1, (5, 7))):
                destination = root / f'save-{writer}'
                prepare(game, destination)
                total += run(cli, destination, writer)
                saved = saved_files(destination)
                for reader in readers:
                    total += run(cli, destination, reader)
                    if saved_files(destination) != saved:
                        raise RuntimeError(f'mode {reader}: load unexpectedly rewrote the save files')
            for mode in (2, 3):
                destination = root / f'reset-{mode}'
                prepare(game, destination)
                total += run(cli, destination, mode)
    except (OSError, RuntimeError, subprocess.TimeoutExpired) as error:
        print(f'[FAIL] EXTENSION_LIFETIMES: {error}', file=sys.stderr)
        return 1
    print(f'[PASS] EXTENSION_LIFETIMES_COMPLETE: 8 modes, {total} assertions')
    return 0


if __name__ == '__main__':
    sys.exit(main())
