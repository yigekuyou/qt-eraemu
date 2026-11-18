#!/usr/bin/env python3
"""Run stateful or aborting contracts in disposable games, preserving their expectations.

The main manifest/generated ERB remains complete. Only the runner's disposable
copy excludes these blocks; each exact snippet executes in its own game below.
Unexpected setup errors are never eligible for a registered XFAIL.
"""
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

from gen_doc_smoke import decode_tsv_snippet


def main():
    cli, game = sys.argv[1], Path(sys.argv[2])
    root = Path(__file__).resolve().parent
    erb = game / 'ERB/21_DOC_SMOKE.ERB'
    original = erb.read_text(encoding='utf-8')
    helpers = original[original.index('@SMOKE_DEFAULTS'):].split('@TEST_DOC_SMOKE', 1)[0]
    modified = original
    for line in (root / 'data/doc_smoke.tsv').read_text(encoding='utf-8').splitlines():
        row = line.split('\t')
        if len(row) < 8 or '隔离契约：' not in row[4]:
            continue
        name, kind, mode, snippet, note, _, expected, xfail = row
        if mode != 'call' or not expected.startswith(('int:', 'str:')):
            raise ValueError(f'{name}: isolated contract requires call and value expectation')
        diagnostic = note.split('隔离契约：', 1)[1]
        pattern = rf'^; DOC_SMOKE {re.escape(name)} {kind} call[^\n]*\n.*?(?=^; (?:DOC_SMOKE|DOC_EXAMPLE) |\Z)'
        modified, count = re.subn(pattern, f'; isolated contract {name}: run_doc_isolated.py\n', modified, flags=re.M | re.S)
        if count != 1:
            raise ValueError(f'{name}: expected one generated block, got {count}')
        typ, want = expected.split(':', 1)
        actual = 'RESULT' if kind == 'cmd' else ('CVTMP_S' if typ == 'str' else 'CVTMP')
        literal = f'"{want}"' if typ == 'str' else want
        with tempfile.TemporaryDirectory(prefix='emuera-contract-') as directory:
            fixture = Path(directory)
            shutil.copytree(game / 'CSV', fixture / 'CSV')
            (fixture / 'ERB').mkdir()
            shutil.copy2(erb.with_suffix('.ERH'), fixture / 'ERB/T.ERH')
            body = '\n'.join(['@SYSTEM_TITLE', '#DIM CVTMP', '#DIMS CVTMP_S',
                decode_tsv_snippet(snippet), f'IF {actual} == {literal}',
                f'PRINTL [PASS] {name}', 'ELSE', f'PRINTL [FAIL] {name}: value mismatch',
                'ENDIF', 'QUIT', helpers])
            (fixture / 'ERB/T.ERB').write_text(body, encoding='utf-8')
            result = subprocess.run([cli, str(fixture), '--script', '0', '--frames', '1'],
                                    stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                    stderr=subprocess.STDOUT, text=True)
            output = result.stdout
            assertion = re.search(rf'^\s*\[(PASS|FAIL)\] {re.escape(name)}(?:$|:.*$)', output, re.M)
            if assertion and result.returncode == 0 and '执行出错' not in output:
                print(assertion.group(0).strip())
            elif xfail.startswith('xfail: ') and diagnostic != '仅值断言' and re.search(rf'^.+:\d+:\d+：{re.escape(diagnostic)}\s*$', output, re.M) and '执行出错' in output:
                print(f'[FAIL] {name}: {diagnostic}')
            else:
                # Name deliberately differs: the main runner must reject this
                # as an unregistered failure instead of accepting an XFAIL.
                print(f'[FAIL] ISOLATION_{name}: unexpected fixture outcome (status={result.returncode})')
                print(output)
    erb.write_text(modified, encoding='utf-8')


if __name__ == '__main__':
    main()
