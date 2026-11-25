#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Run identical GUI workloads in alternating baseline/candidate order.

Each harness uses its build's own compiler/includes and shared library. Raw
summaries are saved immediately per run, including failed-run return codes, so
an interrupted later run cannot silently discard earlier observations.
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


def run_ranges(summaries):
    """Per-quantile ranges across runs; never pool unequal frame samples."""
    ranges = {}
    for name in ("submit", "inputToModelEcho", "inputToEchoFrame", "frameInterval", "qsgRender"):
        ranges[name] = {}
        for quantile in summaries[0][name]:
            if not quantile.startswith("p"):
                continue
            values = [run[name][quantile] for run in summaries]
            ranges[name][quantile] = {"min": min(values), "max": max(values),
                                      "spread": max(values) - min(values)}
    return ranges


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--baseline-build", required=True, type=Path)
    parser.add_argument("--current-build", default=Path("build/gcc-release"), type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--platform", default="offscreen", choices=("offscreen", "wayland", "xcb"))
    parser.add_argument("--samples", type=int, default=100)
    parser.add_argument("--windows", type=int, default=150)
    parser.add_argument("--runs", type=int, default=3)
    parser.add_argument("--frame-us", type=float, default=16666.667,
                        help="Explicit acceptance allowance; not an inferred refresh period")
    parser.add_argument("--sprites", action="store_true")
    parser.add_argument("--occluded-ms", type=int, default=0)
    args = parser.parse_args()
    if min(args.samples, args.windows, args.runs) <= 0 or args.occluded_ms < 0 or args.frame_us <= 0:
        parser.error("samples/windows/runs/frame-us must be positive; occluded-ms must be nonnegative")
    args.output = args.output.resolve()
    args.output.mkdir(parents=True, exist_ok=True)
    builds = {"baseline": args.baseline_build.resolve(), "threaded": args.current_build.resolve()}
    for label, build in builds.items():
        compile_harness(build, args.output / f"{label}-gui", label == "baseline")
    env = os.environ | {"QT_QPA_PLATFORM": args.platform, "QSG_RENDER_TIMING": "1",
                        "QT_LOGGING_RULES": "qt.scenegraph.time.renderloop=true",
                        "EMUERA_BENCH_WINDOWS": str(args.windows),
                        "EMUERA_BENCH_OCCLUDED_MS": str(args.occluded_ms)}
    if args.sprites:
        env["EMUERA_BENCH_SPRITES"] = "1"
    runs = {label: [] for label in builds}
    order = []
    for number in range(1, args.runs + 1):
        for label in builds:  # A B A B A B, never A A A B B B.
            prefix = args.output / f"{label}-{number}"
            with prefix.with_suffix(".log").open("w") as stream:
                result = subprocess.run([str(args.output / f"{label}-gui"), str(args.samples)], env=env,
                                        stdout=stream, stderr=subprocess.STDOUT, timeout=100)
            prefix.with_suffix(".rc").write_text(f"{result.returncode}\n")
            if result.returncode:
                raise SystemExit(f"{label} run {number} exited {result.returncode}; see {prefix}.log")
            text = prefix.with_suffix(".log").read_text()
            summary = next(json.loads(line) for line in reversed(text.splitlines()) if line.startswith("{"))
            render = [float(value) for value in re.findall(r"frame rendered in (\d+)ms", text)]
            if not render:
                render = [float(value) for value in re.findall(r"renderloop in (\d+)ms", text)]
            if not render:
                raise SystemExit(f"{label} run {number} has no QSG timing samples")
            summary["qsgRender"] = percentile(render)
            prefix.with_suffix(".json").write_text(json.dumps(summary, ensure_ascii=False, indent=2) + "\n")
            runs[label].append(summary)
            order.append({"side": label, "run": number, "summary": prefix.with_suffix(".json").name})
    ranges = {label: run_ranges(values) for label, values in runs.items()}
    envelope = {}
    for metric in ("inputToModelEcho", "inputToEchoFrame"):
        baseline = ranges["baseline"][metric]["p50_us"]
        lower, upper = max(0, baseline["min"] - args.frame_us), baseline["max"] + args.frame_us
        envelope[metric] = {"min_us": lower, "max_us": upper, "frame_allowance_us": args.frame_us,
                            "candidate_p50_within": all(lower <= run[metric]["p50_us"] <= upper
                                                        for run in runs["threaded"])}
    report = {"order": order, "runs": runs, "ranges": ranges, "p50Envelope": envelope}
    (args.output / "summary.json").write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n")
    for label, build in builds.items():
        with (args.output / f"{label}-print.log").open("w") as stream:
            subprocess.run([str(build / "src/eraengine/bench_print"), "15"], check=True,
                           stdout=stream, stderr=subprocess.STDOUT)
    print(json.dumps(report, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()
