#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Run the identical GUI workload against original and current shared libraries.

Configure/build bench_print in an archived original source directory first.
The script compiles the harness using each build's own compiler/includes, so it
cannot silently benchmark an old executable against a new library's ABI.
"""
import argparse
import json
import math
import os
from pathlib import Path
import re
import shlex
import subprocess


def percentile(values):
    ordered = sorted(values)
    if not ordered:
        return {}
    return {f"p{q}_ms": ordered[math.ceil(len(ordered) * q / 100) - 1]
            for q in (50, 95, 99, 100)} | {"n": len(ordered)}


def compile_harness(build, output, legacy):
    entries = json.loads((build / "compile_commands.json").read_text())
    entry = next(item for item in entries if item["file"].endswith("test/bench_print.cpp"))
    command = shlex.split(entry["command"])
    options = []
    it = iter(command[1:])
    for option in it:
        if option in ("-I", "-isystem"):
            options.extend((option, next(it)))
        elif option.startswith(("-I", "-D", "-std=")):
            options.append(option)
    source = Path(__file__).with_name("bench_gui_thread.cpp")
    qml = Path(entry["file"]).parents[2] / "qml" / "Console.qml"
    library = build / "src" / "eraengine"
    subprocess.run([command[0], "-O3", *options,
                    f'-DCONSOLE_QML_PATH="{qml}"',
                    *(["-DEMUERA_TIMING_LEGACY"] if legacy else []),
                    str(source), "-o", str(output), f"-L{library}",
                    f"-Wl,-rpath,{library}", "-leraengine", "-lQt6Core", "-lQt6Gui",
                    "-lQt6Qml", "-lQt6Quick", "-lQt6Sql"], check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--baseline-build", required=True, type=Path)
    parser.add_argument("--current-build", default=Path("build/gcc-release"), type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--platform", default="offscreen", choices=("offscreen", "wayland", "xcb"))
    parser.add_argument("--samples", type=int, default=100)
    parser.add_argument("--windows", type=int, default=150)
    parser.add_argument("--sprites", action="store_true")
    parser.add_argument("--occluded-ms", type=int, default=0)
    args = parser.parse_args()
    if args.samples <= 0 or args.windows <= 0 or args.occluded_ms < 0:
        parser.error("samples and windows must be positive; occluded-ms must be nonnegative")
    args.output = args.output.resolve()
    args.output.mkdir(parents=True, exist_ok=True)
    report = {}
    for label, build, legacy in (("baseline", args.baseline_build.resolve(), True),
                                 ("threaded", args.current_build.resolve(), False)):
        executable = args.output / f"{label}-gui"
        compile_harness(build, executable, legacy)
        env = os.environ | {"QT_QPA_PLATFORM": args.platform, "QSG_RENDER_TIMING": "1",
                            "QT_LOGGING_RULES": "qt.scenegraph.time.renderloop=true",
                            "EMUERA_BENCH_WINDOWS": str(args.windows)}
        if args.sprites: env["EMUERA_BENCH_SPRITES"] = "1"
        env["EMUERA_BENCH_OCCLUDED_MS"] = str(args.occluded_ms)
        logfile = args.output / f"{label}-gui.log"
        with logfile.open("w") as stream:
            result = subprocess.run([str(executable), str(args.samples)], env=env,
                                    stdout=stream, stderr=subprocess.STDOUT, timeout=100)
        if result.returncode:
            raise SystemExit(f"{label} exited {result.returncode}; see {logfile}")
        text = logfile.read_text()
        summary = next(json.loads(line) for line in reversed(text.splitlines()) if line.startswith("{"))
        render = [float(value) for value in re.findall(r"frame rendered in (\d+)ms", text)]
        if not render:
            render = [float(value) for value in re.findall(r"renderloop in (\d+)ms", text)]
        summary["qsgRender"] = percentile(render)
        report[label] = summary
        benchlog = args.output / f"{label}-print.log"
        with benchlog.open("w") as stream:
            subprocess.run([str(build / "src/eraengine/bench_print"), "15"], check=True,
                           stdout=stream, stderr=subprocess.STDOUT)
    (args.output / "summary.json").write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n")
    print(json.dumps(report, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()
