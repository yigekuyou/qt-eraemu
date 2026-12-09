[架构图](docs/uml/README.md) · [核心与扩展命令边界](docs/command-boundaries.md) · [C++ 风格](docs/cpp-style.md)

## 图片资源包 `resources.pak`

把 `resources.pak` 放在游戏根目录，与 `ERB/`、`CSV/` 同级。资源包使用 ZIP 或
ZIP64 格式，包内图片和图片清单 CSV 按 `resources/` 的相对路径查找。可以从
`resources/` 内打包其内容，也可以在 ZIP 中保留外层 `resources/` 目录。

默认优先使用散装资源，资源包补齐缺少的图片和清单。设置 `ERATW_FORCE_PAK=1`
后优先使用包内条目。Qt 通过 ZIP 中央目录定位条目，`.rpk-index.bin` 可以省略。
