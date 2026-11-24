#!/usr/bin/env python3
"""Run the scene 12 input and state-transition fixtures in disposable games."""

import argparse
import os
from pathlib import Path
import re
import subprocess
import tempfile
from typing import NamedTuple


class Contract(NamedTuple):
    name: str
    script: str
    erb: str
    markers: tuple[str, ...]
    config: str = ""
    cli_options: tuple[str, ...] = ()


CONTRACTS = (
    # 20-wait-result-contract.puml: only the selected result slot changes.
    Contract("INPUTANY", "b,b", '''\
@SYSTEM_TITLE
RESULT = 701
RESULTS '= "untouched"
PRINTL [42] Numeric choice
INPUTANY
ASSERT RESULT == 42 && RESULTS == "untouched"
PRINTBUTTON "Text choice", "meta-word"
NEWLINE
INPUTANY
ASSERT RESULT == 42 && RESULTS == "meta-word"
PRINTL META_INPUTANY_OK
QUIT
''', ("--- 等待输入 [INPUTANY]", "--- 等待输入 [INPUTANY]", "META_INPUTANY_OK")),
    # 15-console-qml-handshake.puml: let the CLI event loop deliver the defaults
    # in one run and feed input before the timeout in a separate run.
    Contract("TINPUTNF/TINPUTSNF timeout", "i 0", '''\
@SYSTEM_TITLE
INPUT
RESULT = 701
RESULTS '= "untouched"
TINPUTNF 20, 42, 0
ASSERT RESULT == 42 && RESULTS == "untouched"
TINPUTSNF 20, "meta-default", 0
ASSERT RESULT == 42 && RESULTS == "meta-default"
PRINTL META_TIMED_DEFAULTS_OK
QUIT
''', ("META_TIMED_DEFAULTS_OK",)),
    Contract("TINPUTNF/TINPUTSNF supplied", "i 42,s meta-value", '''\
@SYSTEM_TITLE
RESULT = 701
RESULTS '= "untouched"
TINPUTNF 2000, -1, 0
ASSERT RESULT == 42 && RESULTS == "untouched"
TINPUTSNF 2000, "wrong", 0
ASSERT RESULT == 42 && RESULTS == "meta-value"
PRINTL META_TIMED_INPUT_OK
QUIT
''', ("--- 等待输入 [TINPUT]", "--- 等待输入 [TINPUTS]", "META_TIMED_INPUT_OK")),
    # With --run-ms the headless CLI keeps pumping while the console delivers
    # queued input. The script has no external replies for its last two waits.
    Contract("SEQUENCEINPUT", "i 0", r'''
@SYSTEM_TITLE
INPUT
RESULT = 701
RESULTS '= "untouched"
ASSERT SEQUENCEINPUT(@"42\nmeta-word") == 0
ASSERT RESULT == 701 && RESULTS == "untouched"
INPUTANY
ASSERT RESULT == 42 && RESULTS == "untouched"
INPUTANY
ASSERT RESULT == 42 && RESULTS == "meta-word"
PRINTL META_SEQUENCE_INPUT_OK
QUIT
''', ("META_SEQUENCE_INPUT_OK",), cli_options=("--run-ms", "1500")),
    # 13-runtime-control-loop.puml: BEGIN abandons the script owner at the floor.
    # SHOW_SHOP has no __CAN_BEGIN__ flag. FORCE_BEGIN must bypass that guard.
    Contract("FORCE_BEGIN", "i 0", '''\
@SYSTEM_TITLE
INPUT
FORCE_BEGIN SHOP
PRINTL META_FELL_THROUGH
QUIT

@EVENTSHOP
PRINTL META_EVENT_SHOP

@SHOW_SHOP
PRINTL META_SHOW_SHOP
CALL META_FORCE_TRANSFER
PRINTL META_FELL_THROUGH
QUIT

@META_FORCE_TRANSFER
FORCE_BEGIN TURNEND
PRINTL META_FELL_THROUGH
QUIT

@EVENTTURNEND
PRINTL META_EVENT_TURNEND
QUIT
''', ("META_EVENT_SHOP", "META_SHOW_SHOP", "META_EVENT_TURNEND"),
             "オートセーブを行なう:NO\n"),
    # Restart is owned by EraEngine. Feed the second input only after the new
    # title wait. A global written before restarting must have its initial value.
    Contract("FORCE_QUIT_AND_RESTART", "i 1,i 2", '''\
@SYSTEM_TITLE
PRINTL META_RESTART_TITLE
INPUT
IF RESULT == 1
    GLOBAL:0 = 42
    FORCE_QUIT_AND_RESTART
    PRINTL META_FELL_THROUGH
ENDIF
ASSERT RESULT == 2 && GLOBAL:0 == 0
PRINTL META_RESTART_OK
QUIT
''', ("META_RESTART_TITLE", "[restart] 脚本请求重启", "META_RESTART_TITLE", "META_RESTART_OK")),
    Contract("GETDISPLAYLINE", "i 0", '''\
@SYSTEM_TITLE
PRINTL META_DISPLAY_FIRST
PRINT META_DISPLAY_PENDING
ASSERT GETDISPLAYLINE(-1) != "META_DISPLAY_PENDING"
WAIT
ASSERT GETDISPLAYLINE(0) == "META_DISPLAY_FIRST"
ASSERT GETDISPLAYLINE(-1) == "META_DISPLAY_PENDING"
ASSERT GETDISPLAYLINE(-2) == GETDISPLAYLINE(0)
ASSERT GETDISPLAYLINE(-3) == "" && GETDISPLAYLINE(2) == ""
PRINTL META_DISPLAY_LINES_OK
QUIT
''', ("--- 等待输入 [WAIT]", "META_DISPLAY_LINES_OK")),
    # The URL/request signal path is exercised by suite_extension.cpp. Here the
    # config reaches the instruction through the real loader and title script.
    Contract("UPDATECHECK forbidden", "i 0", '''\
@SYSTEM_TITLE
INPUT
RESULT = -1
UPDATECHECK
ASSERT RESULT == 4
PRINTL META_UPDATECHECK_FORBIDDEN_OK
QUIT
''', ("META_UPDATECHECK_FORBIDDEN_OK",), "UPDATECHECKを許可しない:YES\n"),
)


def run(cli: Path, contract: Contract) -> bool:
    with tempfile.TemporaryDirectory(prefix="emuera-meta-") as directory:
        fixture = Path(directory)
        (fixture / "ERB").mkdir()
        (fixture / "CSV").mkdir()
        (fixture / "ERB" / "MAIN.ERB").write_text(contract.erb, encoding="utf-8")
        (fixture / "CSV" / "_default.config").write_text(contract.config, encoding="utf-8")
        environment = os.environ.copy()
        environment.setdefault("QT_QPA_PLATFORM", "offscreen")
        try:
            result = subprocess.run(
                [str(cli), str(fixture), "--script", contract.script, "--frames", "0",
                 *contract.cli_options],
                stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                encoding="utf-8", env=environment, timeout=15,
            )
        except subprocess.TimeoutExpired:
            print(f"[FAIL] {contract.name}: CLI timed out")
            return False
    output = result.stdout
    if result.returncode or re.search(
        r"\[parse (?:error|warn)\]|\[era\.error\]|\[FAIL\]|执行出错|META_FELL_THROUGH",
        output,
    ):
        print(f"[FAIL] {contract.name}: unexpected status or diagnostic\n{output}")
        return False
    lines = iter(output.splitlines())
    for marker in contract.markers:
        if not any(line.startswith(marker) for line in lines):
            print(f"[FAIL] {contract.name}: missing ordered marker {marker!r}\n{output}")
            return False
    print(f"[PASS] {contract.name}")
    return True


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cli", type=Path, help="path to test_cli")
    args = parser.parse_args()
    results = [run(args.cli.resolve(), contract) for contract in CONTRACTS]
    return 0 if all(results) else 1


if __name__ == "__main__":
    raise SystemExit(main())
