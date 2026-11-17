#!/usr/bin/env python3
"""Compare map-sized HTML calls using the already-built real engine CLI."""
from pathlib import Path
import argparse
import json
import os
import shutil
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parent
REPO = ROOT.parents[2]
p = argparse.ArgumentParser(description=__doc__)
p.add_argument('--cli', type=Path, default=REPO / 'build/src/eraengine/test_cli')
p.add_argument('--timeout', type=float, default=30)
a = p.parse_args()
results = []
for calls in (28, 1):
    with tempfile.TemporaryDirectory(prefix='surface-html-') as temporary:
        game = Path(temporary)
        shutil.copytree(ROOT / 'ERB', game / 'ERB')
        (game / 'CSV').mkdir()
        start = time.monotonic()
        try:
            proc = subprocess.run([str(a.cli.resolve()), str(game), '--script', str(calls),
                                   '--frames', '1', '--no-stderr-debug'],
                                  env={**os.environ, 'QT_QPA_PLATFORM': 'offscreen'},
                                  stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                  stderr=subprocess.STDOUT, timeout=a.timeout)
            output = proc.stdout.decode('utf-8', errors='replace')
            complete = '[PROBE] complete' in output
            result = dict(calls=calls, status=proc.returncode, complete=complete,
                          seconds=round(time.monotonic() - start, 3))
            if not complete or proc.returncode:
                result['diagnostic'] = output[-4000:]
        except subprocess.TimeoutExpired:
            result = dict(calls=calls, status='timeout', complete=False,
                          seconds=round(time.monotonic() - start, 3))
        results.append(result)
        print(json.dumps(result, ensure_ascii=False), flush=True)
# Timings are observational: a timeout is not a documented semantic violation.
raise SystemExit(0 if all(r['complete'] and r['status'] == 0 for r in results) else 1)
