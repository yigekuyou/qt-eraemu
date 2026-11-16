#!/usr/bin/env python3
"""Measure main-to-first-frame startup; alternate binaries under isolated settings.

Usage: python3 test/bench_startup.py build/gcc-release/appemuera --runs 7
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


def sample(app, platform, game, config):
    env = dict(os.environ, EMUERA_STARTUP_TIMING="1", QT_QPA_PLATFORM=platform,
               XDG_CONFIG_HOME=config, QT_FORCE_STDERR_LOGGING="1")
    command = [app]
    if game:
        command.append(str(Path(game).resolve()))
    if os.name == "posix" and shutil.which("dbus-run-session"):
        command.insert(0, "dbus-run-session")
    process = subprocess.Popen(command, env=env, stdout=subprocess.DEVNULL,
                               stderr=subprocess.PIPE, start_new_session=True)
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
                    match = re.search(r"\[startup\] ([\w-]+) ([\d.]+) ms", text)
                    if match:
                        stages[match[1]] = float(match[2])
                if "first-frame" in stages:
                    return stages
        raise RuntimeError(f"No first frame from {app}:\n" + "\n".join(output))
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
    args = parser.parse_args()
    if args.runs < 1:
        parser.error("--runs must be positive")
    apps = [str(Path(app).resolve(strict=True)) for app in args.apps]
    results = {app: [] for app in apps}
    with tempfile.TemporaryDirectory(prefix="emuera-startup-") as config:
        for app in apps:
            sample(app, args.platform, args.game, config)  # warmup, excluded
        for _ in range(args.runs):
            for app in apps:
                results[app].append(sample(app, args.platform, args.game, config))
    print(json.dumps({
        "platform": args.platform,
        "game": args.game,
        "results": {app: {
            "median_ms": {stage: statistics.median(row[stage] for row in rows)
                          for stage in rows[0]},
            "samples_ms": rows,
        } for app, rows in results.items()},
    }, indent=2))


if __name__ == "__main__":
    main()
