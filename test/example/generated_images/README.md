# 遍历生成图片

`bench_generated_images` 生成 64 张 512×512 的 G 画布并注册精灵，遍历六次，每次通过引擎发布图片快照，再调用 Qt 图片 provider 读回像素。`generated_ms` 计入画布创建、填色与精灵注册。`traverse_ms` 计入发布和 provider 查找。`unique_pixel_bytes` 按 `QImage::cacheKey()` 去重，统计画布和已发布快照持有的 CPU 像素字节。

```sh
cmake --preset gcc-release
cmake --build --preset gcc-release --target bench_generated_images
QT_QPA_PLATFORM=offscreen build/gcc-release/src/eraengine/bench_generated_images
QT_QPA_PLATFORM=offscreen build/gcc-release/src/eraengine/bench_generated_images --check
```

`--check` 使用小规模负载，验证整张画布共享像素、修改 G 后旧快照仍正确、裁切尺寸正确、卸载后快照仍可获取，以及清屏释放已钉住图片。完整负载另外验证五张 64 MiB 画布超出 256 MiB 快照预算时，provider 会淘汰最早的快照并保留其余像素。计时范围是 CPU 侧 provider。
