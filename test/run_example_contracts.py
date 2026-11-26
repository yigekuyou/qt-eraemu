#!/usr/bin/env python3
"""Scene-owned terminating contracts, selected by function name in disposable games."""
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile


CONTRACTS = {
    '15': [('TEST_BEGIN', 'title')],
    '16': [('TEST_THROW', 'error:THROW: THROW 的测试消息'),
           ('TEST_DOTRAIN', 'error:DOTRAIN 命令不能在此位置执行')],
    '17': [('TEST_RESTART_QUIT', 'restart'), ('TEST_FORCE_RESTART_QUIT', 'restart')],
    '19': [('TEST_IMAGE_INVALID_ANIMATION_SIZE', 'error:SPRITEANIMECREATE: invalid canvas dimensions')],
}


def run(cli, game, function, expected):
    with tempfile.TemporaryDirectory(prefix='emuera-example-contract-') as directory:
        fixture = pathlib.Path(directory)
        shutil.copytree(game, fixture, dirs_exist_ok=True)
        main = fixture / 'ERB/MAIN.ERB'
        original = main.read_text(encoding='utf-8-sig')
        # On BEGIN TITLE or a host restart the new title must be observed once.
        main.write_text('@SYSTEM_TITLE\nPRINTL CONTRACT_TITLE\nINPUT\n'
                        f'CALL {function}\nPRINTL [FAIL] CONTRACT_FELL_THROUGH\nQUIT\n\n'
                        + original[original.index('@TEST_SUMMARY(FAILS)'):])
        result = subprocess.run([cli, str(fixture), '--script', 'i 1', '--check', '--frames', '0'],
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                stdin=subprocess.DEVNULL, text=True, timeout=30)
    output = result.stdout
    errors = [line for line in output.splitlines() if '[era.error]' in line]
    bad = bool(re.search(r'^\s*\[(FAIL|XPASS)\]|不应执行到这里|★不应出现在这里★', output, re.M))
    if expected.startswith('error:'):
        message = expected.removeprefix('error:')
        passed = message in output and '执行出错（Error）' in output and errors and all(message in line for line in errors)
    else:
        passed = not errors and '执行出错（Error）' not in output
        if expected == 'title':
            passed = passed and output.count('CONTRACT_TITLE') >= 2
        elif expected == 'restart':
            passed = passed and '[restart] 脚本请求重启' in output and 'CONTRACT_TITLE' in output.split('[restart] 脚本请求重启', 1)[-1]
    # Shared intentional diagnostics must still be the exact fixture allowlist.
    allowed = re.compile(r'/(06_FUNCTION\.ERB:\d+:1: 找不到与 TRYCJUMP 对应的 CATCH|18_ENVIRONMENT\.ERB:\d+:1: 找不到与 TRYCJUMPFORM 对应的 CATCH|05_CONTROL\.ERB:\d+:1: 无法解析的行: CLEAR)$')
    bad = bad or any(not allowed.search(line) for line in output.splitlines() if '[parse error]' in line)
    if result.returncode or bad or not passed:
        print(f'[FAIL] {function}: isolated {expected} contract\n{output}')
        return False
    print(f'[PASS] {function}: isolated {expected} contract')
    return True


def main():
    cli, game, scene = sys.argv[1:]
    failed = False
    for function, expected in CONTRACTS.get(scene, []):
        if not run(cli, pathlib.Path(game), function, expected):
            failed = True
    return int(failed)


if __name__ == '__main__':
    sys.exit(main())
