# Full surface map HTML performance probe

Conclusion: **the reported 30-second slowdown is not reproduced by this isolated
real-engine CLI fixture; no HTML semantic defect has been established**. Timings
are observations, not a performance contract or proof of GUI responsiveness.

The fixture builds a 28-row × 40-cell map. Each of its 1,120 cells is a button
containing an image, using a real sprite generated through GCREATE/GCLEAR/
SPRITECREATE. There are no external images or game dependencies. Input `1` emits
one `<nobr>` string with 27 explicit `<br>` separators; input `28` emits one
`<nobr>` string per row. Both branches use the same cells and row count. The
single-call payload is 154,681 ASCII bytes. Setup and string construction are
included in the measured process duration.

From the repository root:

```sh
python3 test/example/surface_full_map_html/run.py
```

From the game directory `无名深潜`:

```sh
python3 ../test/example/surface_full_map_html/run.py
```

The runner uses the existing `build/src/eraengine/test_cli`, without rebuilding.
Override it with `--cli /absolute/path/to/test_cli`; `--timeout 30` sets the
per-process timeout. Each branch runs in a fresh temporary game with only the
standalone ERB and empty CSV directory. The runner captures engine output,
requires `[PROBE] complete` and exit code zero, and reports JSON timing records.
A timeout/missing marker/nonzero exit makes the runner exit 1; this is an execution
failure, not automatically a semantic violation. Run the standalone ERB directly
with the CLI or a GUI and choose 1/28 to investigate another rendering path.

On the existing local build, the preliminary slightly smaller payload completed
in 0.144 s (28 calls) and 0.137 s (1 call). The subsequent 154,681-byte run exited with signal 11 in both branches before
the ready marker, so that run does not measure HTML performance. This instability
is recorded rather than attributed to HTML parsing. No 30-second timeout was observed.

## Documentation and limits

Reviewed `test/data/commands/HTML_PRINT.md` (also present in the game's
`命令参照表/commands/HTML_PRINT.md`) and `test/data/language/HTML显示.md`, especially `nobr` and `br` (the same reference material
is available under `test/data/`). HTML_PRINT takes a string expression and adds a
newline. `<nobr>` suppresses implicit wrapping, while explicit `<br>` remains
valid. A single opening nobr before the first content and closing nobr after the
last content follows those rules. Neither reference states an input-size ceiling
or latency guarantee. A large valid payload being slow alone would establish a
performance problem, not a documented semantic incompatibility.

This probe exercises the real CLI HTML parsing/layout/display-model path. It does
not launch the QML GUI, inspect pixels, verify every button's hit region, or
reproduce the original game's distinct resource lookups and state. Success here
does not disprove a GUI/resource-dependent slowdown in the original game. The
original 30-second observation needs that exact workload and rendering path
captured before its cause can be assigned to the engine. Row-by-row output is a
reasonable operational workaround, but this result supplies no evidence that
one full-map call is semantically invalid.
