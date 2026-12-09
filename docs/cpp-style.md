# C++ 风格

以 Qt 官方文档的约定为准，只记录能被编辑器或 `grep` 机检的条目；无法机检的美学偏好不写进来。
Qt 的完整条目见 [Qt Coding Style](https://wiki.qt.io/Qt_Coding_Style) 与下列 API 文档。

## 约定

1. 缩进用制表符，一个缩进层级一个 `\t`，制表符宽度按 4 列显示；续行在所属层级的制表符后用空格补到目标列（列宽不是 4 的倍数时余数留空格）。行尾不留空白；UTF-8、LF、文件末尾一个换行。本文件只管 C++，QML 仍按 qmlformat 的 4 空格。见 [.editorconfig](../.editorconfig)。
2. 编译期字符串用 `QStringLiteral`；只做比较时用 `QLatin1StringView`。`QString("...")` 每次求值都要分配并转码，不再新增。
   —— [QStringLiteral](https://doc.qt.io/qt-6/qstring.html#QStringLiteral)、[QLatin1StringView](https://doc.qt.io/qt-6/qstring.html#QLatin1StringView)
3. 未使用的形参或局部变量用 `Q_UNUSED(name)`；丢弃返回值写 `(void)expr;`。两种抑制方式不混用。
   —— [Q_UNUSED](https://doc.qt.io/qt-6/qtpreprocessorsupport.html#Q_UNUSED)
4. 不用 C 风格强制转换，用 `static_cast` / `const_cast` / `reinterpret_cast`。
5. 覆写虚函数写 `override`，终结写 `final`；信号槽用指针成员 `connect`，不用 `SIGNAL()` / `SLOT()` 宏。
6. 头文件用 include guard，形如 `PROCESS_STATE_H`；include 顺序为本文件头 → Qt → 项目内 → 标准库。
7. 列宽以 100 为界（当前仓库 p95 = 95）；超长条件按运算符对齐换行。
8. 指针与引用贴着类型写（`EraParseTable* table`），沿用本仓库现状；与 Qt 源码的 `Type *name` 不同，不做批量改写。

## 检查

```sh
# 用空格缩进的行（应无输出；许可证注释块的 " *" 续行与 raw string 内部除外，它们本就不是缩进）
grep -rnP '^ {4}' --include=*.cpp --include=*.h src

# 行尾空白（应无输出）
grep -rnP '[ \t]+$' --include=*.cpp --include=*.h src

# 运行时构造的字符串字面量（应无输出）
grep -rn 'QString("' --include=*.cpp --include=*.h src

# C 风格转换（注释里的 C# 引用会命中，需人工确认）
grep -rnP '\((?:int|long|double|float|char|bool|QString)\s*\*?\)\s*[A-Za-z_(]' --include=*.cpp --include=*.h src
```

## 2026-12 清理记录

- 缩进统一为制表符（制表符宽度 4）：250 个文件、约 7 万行行首空白转换；`git diff -w` 与 raw string 内部逐字节比对均确认只改空白。
- 33 个文件的制表符与行尾空白先前已归一，本轮是在此基础上把缩进改为制表符。
- 35 处 `QString("…")` 改为 `QStringLiteral("…")`。
- 4 处抑制未使用形参/变量的 `(void)param;` 改为 `Q_UNUSED(param);`；其余 `(void)expr;` 是丢弃返回值，保留。
- `src/**` 现行首缩进全部为制表符，无行尾空白、C 风格转换与 `QString("…")` 字面量构造。
- 构建验证：`cmake --build build-debug/gcc-release -j12` 全部目标通过；`ctest -R test_unified|test_mcp|test_lsp|test_eproto|test_erbblocks` 全部通过（test_unified 127s）。