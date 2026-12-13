#!/usr/bin/env python3
"""Measure application or game startup; alternate binaries under isolated settings.

Usage: python3 test/bench_startup.py build/gcc-release/appemuera --runs 7
For the headless load pipeline use test_cli with --test-cli and --game.
Linux uses a private D-Bus session so an existing application cannot steal a run.
This measures warm process launches, not cold disk-cache or physical display time.
"""
import argparse
import json
import os
from pathlib import Path
import re
import selectors
import shutil
import signal
import statistics
import subprocess
import tempfile
import time


def sample(app, platform, game, config, stop_stage, test_cli=False):
    env = dict(os.environ, EMUERA_STARTUP_TIMING="1", QT_QPA_PLATFORM=platform,
               XDG_CONFIG_HOME=config, QT_FORCE_STDERR_LOGGING="1")
    command = [app]
    if test_cli:
        command.extend([str(Path(game).resolve()), "--frames", "1", "--no-stderr-debug"])
    elif game:
        command.append(str(Path(game).resolve()))
    if os.name == "posix" and shutil.which("dbus-run-session"):
        command.insert(0, "dbus-run-session")
    process = subprocess.Popen(command, env=env, stdin=subprocess.DEVNULL,
                               stdout=subprocess.DEVNULL, stderr=subprocess.PIPE,
                               start_new_session=True)
    stages = {}
    output = []
    deadline = time.monotonic() + 15
    try:
        # Read bytes directly: buffered readline can hide already-buffered lines
        # from selectors, and a backend warning need not end with a newline.
        pending = b""
        with selectors.DefaultSelector() as selector:
            selector.register(process.stderr, selectors.EVENT_READ)
            while time.monotonic() < deadline:
                if not selector.select(timeout=0.2):
                    continue
                chunk = os.read(process.stderr.fileno(), 65536)
                if not chunk:
                    break
                pending += chunk
                while b"\n" in pending:
                    line, pending = pending.split(b"\n", 1)
                    text = line.decode(errors="replace")
                    output.append(text)
                    match = re.search(r"\[(?:startup|game-load)\] ([\w-]+) ([\d.]+) ms", text)
                    if match:
                        stages[match[1]] = float(match[2])
                    if stop_stage == "first-game-frame":
                        loader = re.search(r"总耗时 (\d+) ms\s+主线程合并 (\d+) ms"
                                           r"\s+阶段\[枚举\+读解码 (\d+)\s+登记声明 (\d+)"
                                           r"\s+解析 (\d+) \] ms", text)
                        if loader:
                            stages.update(zip(("script-total", "script-merge", "script-read-scan",
                                               "script-declarations", "script-ast"),
                                              map(float, loader.groups())))
                        fragments = re.search(r"immediate IR fragments (\d+) background IR fragments (\d+)", text)
                        if fragments:
                            stages["immediate-fragments"] = int(fragments[1])
                            stages["background-fragments"] = int(fragments[2])
                        finalize = re.search(r"收尾阶段完成: (\d+) ms", text)
                        if finalize:
                            stages["script-finalize"] = float(finalize[1])
                        engine = re.search(r"全链路: .* 共 (\d+) ms", text)
                        if engine:
                            stages["engine-load"] = float(engine[1])
                if stop_stage in stages:
                    # These opt-in engine markers share a clock started after
                    # binding and checks. Compute phase durations per sample.
                    for stage, start, end in (
                        ("program-analysis-phase", "ast-cfg", "program-analysis"),
                        ("string-propagation-phase", "program-analysis", "string-propagation"),
                        ("ir-postprocessing-phase", "string-propagation",
                         "startup-ir-ready" if "startup-ir-ready" in stages else "ir-ready"),
                    ):
                        if start in stages and end in stages:
                            stages[stage] = stages[end] - stages[start]
                    return stages
        raise RuntimeError(f"No {stop_stage} from {app}:\n" + "\n".join(output))
    finally:
        # Clean up only this launch and its private D-Bus daemon.
        try:
            os.killpg(process.pid, signal.SIGTERM)
        except ProcessLookupError:
            pass
        try:
            process.wait(timeout=3)
        except subprocess.TimeoutExpired:
            os.killpg(process.pid, signal.SIGKILL)
            process.wait()
        process.stderr.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("apps", nargs="+")
    parser.add_argument("--runs", type=int, default=7)
    parser.add_argument("--platform", default="offscreen")
    parser.add_argument("--game")
    parser.add_argument("--test-cli", action="store_true",
                        help="run test_cli and stop after the load-time ir-ready marker")
    parser.add_argument("--game-frame", action="store_true",
                        help="wait for the first uncovered game frame (requires --game)")
    args = parser.parse_args()
    if args.runs < 1:
        parser.error("--runs must be positive")
    if args.test_cli and not args.game:
        parser.error("--test-cli requires --game")
    if args.game_frame and not args.game:
        parser.error("--game-frame requires --game")
    if args.test_cli and args.game_frame:
        parser.error("--test-cli and --game-frame cannot be combined")
    stop_stage = "ir-ready" if args.test_cli else ("first-game-frame" if args.game_frame else "first-frame")
    apps = [str(Path(app).resolve(strict=True)) for app in args.apps]
    results = {app: [] for app in apps}
    if len(results) != len(apps):
        parser.error("each app must refer to a distinct path")
    with tempfile.TemporaryDirectory(prefix="emuera-startup-") as config_root:
        configs = {app: str(Path(config_root) / str(i)) for i, app in enumerate(apps)}
        for app in apps:
            sample(app, args.platform, args.game, configs[app], stop_stage, args.test_cli)  # warmup, excluded
        for run in range(args.runs):
            order = apps if run % 2 == 0 else reversed(apps)
            for app in order:
                results[app].append(sample(app, args.platform, args.game, configs[app], stop_stage,
                                            args.test_cli))
    print(json.dumps({
        "platform": args.platform,
        "game": args.game,
        "stop_stage": stop_stage,
        "results": {app: {
            "median_ms": {stage: statistics.median(row[stage] for row in rows)
                          for stage in rows[0] if not stage.endswith("-fragments")},
            "fragment_counts": {stage: rows[0][stage] for stage in rows[0] if stage.endswith("-fragments")},
            "samples_ms": rows,
        } for app, rows in results.items()},
    }, indent=2))


if __name__ == "__main__":
    main()
