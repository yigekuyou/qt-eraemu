# fork_qt：ARGB 文字颜色扩展

这是 Qt 移植专有的扩展，入口在 `src/eraengine/GameProc/fork_qt.cpp`，由
`ExtensionCatalog` 默认装入；不修改 C# 原版函数表，不要求游戏启用开关。

| 接口 | 参数或返回值 |
| --- | --- |
| `SETCOLORARGB <ARGB>` | 设置文字前景色，整数 `0xAARRGGBB` |
| `SETCOLORARGB <A>, <R>, <G>, <B>` | 分量形式，各分量都是 0～255 的整数表达式 |
| `SETBGCOLORARGB <ARGB>` | 设置文字背景色（作用范围与 SETBGCOLOR 相同） |
| `SETBGCOLORARGB <A>, <R>, <G>, <B>` | 背景色分量形式 |
| `GETCOLORARGB()` | 返回当前文字前景色的完整 `0xAARRGGBB` |
| `GETBGCOLORARGB()` | 返回当前显式文字背景色；未设置或 RESETBGCOLOR 后返回 0 |

Alpha 在最高字节：0 完全透明，255 完全不透明，中间值按 Qt 的 SourceOver 合成。
返回值使用 ERB 的 64 位整数承载无符号32位色值，范围 `0～0xFFFFFFFF`。
单参数也严格检查该范围，不接受负数；分量、数量错误或字符串实参会报运行期错误，
包含指令名和脚本位置，失败前不改变颜色。设置指令不写 RESULT/RESULTS。
两个 GET 接口可用于表达式；作为独立语句调用时遵循扩展函数规则，将返回值写入 RESULT。

```erb
SETCOLORARGB 128, 255, 128, 0
SETBGCOLORARGB 0x400000FF
PRINTL 半透明橙色文字、四分之一不透明度的蓝色文字背景
LOCAL = GETCOLORARGB()
SETCOLORARGB 0x00112233
; 完全透明，RGB 字节仍保留，GETCOLORARGB() 返回 0x00112233。
SETCOLORARGB LOCAL
RESETCOLOR
RESETBGCOLOR
```

原有 `SETCOLOR`、`SETBGCOLOR`、`SETCOLORBYNAME`、`SETBGCOLORBYNAME` 设置不透明颜色；
`RESETCOLOR` 恢复不透明的配置文字色。`GETCOLOR` 保持只返回低24位 RGB，
保存/恢复 Alpha 时应使用 `GETCOLORARGB()` / `SETCOLORARGB` 配对。
`GETBGCOLORARGB()` 中的背景专指文字背景，不代表主题背景或整个窗口底色。
`PRINTD` 族仍使用默认文字色，忽略自定义前景 Alpha。

HTML 打印支持 `#AARRGGBB`（同 Qt，Alpha 在前，非 CSS 的 RGBA 顺序）。
`<font color='#80112233' bgcolor='#400000ff'>文字</font>` 同时设置透明前景和文字背景。
`bgcolor` 是 fork_qt 新增的属性；`bcolor` 仍表示按钮高亮颜色。
`HTML_GETPRINTEDSTR` / `HTML_POPPRINTINGSTR` 为非不透明颜色输出八位十六进制，
不透明颜色保留六位格式。回交 `HTML_PRINT` 后保留颜色和 Alpha；C# 旧引擎不支持此新增背景属性。

验证：`./build/src/eraengine/test_unified --scene 2`（同时被 CTest 组0覆盖）；
`test_extension_registry` 检查扩展注册、信号、非法实参和状态不变；
`test_console_backend` 检查 HTML 透明颜色往返、嵌套背景继承；
`test_qml_console` 的 `ConsoleView::test_forkQtArgb` 检查生产接线和 Alpha 0/128/255 的实际合成像素。
