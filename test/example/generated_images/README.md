# 生成图形性能负载

原生 `bench_generated_images` 已迁移到 [`test/bench/ERB/bench.ERB`](../../bench/ERB/bench.ERB) 的 `BENCH_IMAGE_COMMANDS`。该负载使用 ERB 测量 `GCREATE`、`GCLEAR`、`SPRITECREATE` 和 `GDISPOSE`。

```sh
QT_QPA_PLATFORM=offscreen build/gcc-release/src/eraengine/test_cli \
  "$PWD/test/bench" --no-stderr-debug </dev/null
```
