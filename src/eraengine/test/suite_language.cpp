/*
 * emuera —— Emuera（ERB 脚本引擎）的 Qt6 + QML/C++ 移植
 * Copyright (C) 2026  yigekuyou
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */
// ---------------------------------------------------------------------------
// suite_language.cpp —— 「语言语义」测试组（由 test/language 各用例合并而来）
//
// 为什么是组而不是一文件一可执行：每个小用例都自带 QCoreApplication 与 main，
// 90 多个可执行文件既是注册表的噪声，也让 `ctest -R` 的粒度细到没有意义。
// 合并规则很窄，只为可机械核对而设：
//   * 每个用例原样保留自己的注释头与函数体，包进 `namespace suite_language`；
//   * 原 `main` 改名 `run_<用例名>`，仍然各自创建/销毁 QCoreApplication
//     （Qt 允许顺序创建：未销毁前才禁止第二个实例）；
//   * 生成的 main 顺序调用，失败数相加后统一返回。
// 因此断言文本、夹具、失败信息与合并前逐字一致，只少了 90 多次进程启动。
//
// 成员：
//   test_statements.cpp
//   test_expression_types.cpp
//   test_builtin_functions.cpp
//   test_user_functions.cpp
//   test_argument_types.cpp
//   test_print_template.cpp
//   test_tag_print_chain.cpp
// ---------------------------------------------------------------------------
#include <QCoreApplication>
#include <cstdio>
#include <QDebug>
#include <QStringList>
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <algorithm>
#include "ast/script_time.h"
#include <QTimeZone>
#include "ast/ast_builder.h"
#include "ast/expression_evaluator.h"
#include "ast/function_types.h"
#include "ast/name_interner.h"
#include "process_state.h"
#include "era_parse_table.h"
#include "execution_engine.h"
#include "eraengine.h"
#include "script_runner.h"
#include "variable_storage.h"
#include "Content/erb_preprocessor.h"
#include <QTemporaryDir>
#include <QTextStream>
#include "operand_type.h"
#include "operator_table.h"
#include "function_types.h"
#include "expression_lexer.h"
#include "expression_parser.h"
#include "expression_ast.h"
#include "expression_evaluator.h"
#include "variable_table.h"
#include "strform_parser.h"
#include "constant_table.h"
#include <QEventLoop>
#include <QTimer>
#include "ast/expression_ast.h"
#include "ast/expression_lexer.h"
#include "ast/expression_parser.h"
#include "ast/variable_table.h"
#include "era_binary_data.h"
#include "ast/user_function.h"
#include "ast/argument_parser.h"
#include <type_traits>
#include "print_template.h"
#include "ast_builder.h"
#include "console_backend.h"
#include <QLoggingCategory>

namespace suite_language {

// ===========================================================================
// 原 test_statements.cpp
// ===========================================================================
namespace statements {
/*
 * emuera —— Emuera（ERB 脚本引擎）的 Qt6 + QML/C++ 移植
 * Copyright (C) 2026  yigekuyou
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */
// ---------------------------------------------------------------------------
// test_statements.cpp
//
// 保留 AST/参数定型、宿主信号、存储容器和负向路径。
// 通用脚本值断言见 example 组43/44/47；下标 SWAP、私有初值等独有路径仍在这里。
// ---------------------------------------------------------------------------



[[maybe_unused]] static QString scopeKeyOfFunction(const VariableTable& vt, const QString& function) {
    for (const VariableDecl& d : vt.declarations()) {
        if (!d.scopeKey.isEmpty() && d.function.compare(function, Qt::CaseInsensitive) == 0)
            return d.scopeKey;
    }
    return QString();
}

static int g_failures = 0;

// 测试侧：函数名 -> 段身份文本（声明表是唯一事实来源；同名第二份取第一份）。
// 生产代码不做这种映射：运行期一律读行上的 scopeKey。

static void check(bool cond, const QString& what) {
    if (cond) qDebug().noquote() << "  [ok ]" << what;
    else { std::fprintf(stderr, "[FAIL] %s\n", qPrintable(what)); ++g_failures; }
}

// Ad hoc instruction fixtures compile in their own loading table. The engine's
// finalized table owns executable ASTs and cannot compile new source.
static QSharedPointer<ExpressionNode> compileFixture(EraParseTable& runtime, const QString& text) {
    EraParseTable compiler(nullptr);
    auto ast = compiler.expressionAst(text);
    const auto* current = runtime.lineAt(runtime.currentScript(), runtime.currentLine());
    if (ast) VariableTable::applyTypes(*ast, runtime.variableTable(),
                                     current ? current->scopeKey : QString());
    return ast;
}

static QList<LogicalLine> buildLines(EraParseTable& table, const QStringList& src) {
    const AstResolver resolve = [&table](const QString& e) { return compileFixture(table, e); };
    QList<LogicalLine> out;
    for (int i = 0; i < src.size(); ++i) {
        out.append(AstBuilder::build(src.at(i), ScriptPosition("s.ERB", i, 0), resolve));
    }
    return out;
}

int run_statements(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);

    qDebug() << "Statement/variable semantics regression";
    qDebug() << "======================================";

    VariableStorage storage;
    ProcessState state;
    EraParseTable table(&state);
    ExpressionEvaluator evaluator;
    table.setExpressionEvaluator(&evaluator);
    table.setVariableStorage(&storage);
    ExecutionEngine engine(&storage, nullptr);
    engine.setParseTable(&table);
    engine.setExpressionEvaluator(&evaluator);
    ScriptRunner runner(&table, &engine, &state, &storage);
    runner.setExpressionEvaluator(&evaluator);
    runner.setStepLimit(200000);   // 死循环保护（回归用）

    // Group 74: use the production config -> instruction -> backend path.
    {
        EraEngine host;
        auto* printer = host.getExecutionEngine();
        auto* console = host.getConsole();
        const AstResolver resolve = [&host](const QString& expr) {
            return compileFixture(*host.getParseTable(), expr);
        };
        const auto run = [&](const QString& command) {
            check(printer->executeInstruction(AstBuilder::build(command, {}, resolve)), command);
        };
        host.setConfigValue(QStringLiteral("PRINTCの文字数"), "28");
        host.setConfigValue(QStringLiteral("PRINTCを並べる数"), "4");
        host.getGuiManager()->setWindowWidth(1100);
        check(printer->printCLength() == 28 && console->wrappingEnabled(),
              "PRINTC layout reads current config and enables ordinary wrapping");
        const auto lengthAst = resolve("PRINTCLENGTH()");
        check(lengthAst && host.getExpressionEvaluator()->evaluate(
                  *lengthAst, host.getVariableStorage(), nullptr).toLongLong() == printer->printCLength(),
              "PRINTCLENGTH and padding share the same configured width");
        run("PRINTC abc"); run("PRINTL");
        check(console->displayLineText(0) == QString(25, QLatin1Char(' ')) + "abc",
              "PRINTC right-aligns ASCII to configured width 28");
        run("PRINTLC abc"); run("PRINTLC de"); run("PRINTL");
        check(console->displayLineText(1) == "abc" + QString(25, QLatin1Char(' '))
                  + "de" + QString(26, QLatin1Char(' ')),
              "PRINTLC left-aligns consecutive cells to width 28");
        run(QStringLiteral("PRINTC 能力表示[400]")); run("PRINTL");
        check(console->displayLineText(2) == QString(15, QLatin1Char(' ')) + QStringLiteral("能力表示[400]"),
              "PRINTC counts CJK as two columns");
        check(printer->padPrintC("1234567890123456789012345678", true)
                  == "1234567890123456789012345678"
                  && printer->padPrintC("123456789012345678901234567890", true)
                  == "123456789012345678901234567890",
              "PRINTC preserves strings at or above its threshold");
        const int emptyBase = console->lineCount();
        host.getVariableStorage()->setGlobalStr1DInCurrentFrame("RESULTS", 0, QString());
        run("PRINTFORMC %RESULTS:0%"); run("PRINTFORMLC %RESULTS:0%");
        check(console->currentLineEmpty() && console->lineCount() == emptyBase,
              "empty PRINTC/PRINTLC leaves the print buffer and line count untouched");
        run("PRINTS \"x\""); run("PRINTL");
        check(console->buffer().at(emptyBase).plainText() == "x", "empty PRINTC contributes no padding");
        host.setConfigValue(QStringLiteral("PRINTCの文字数"), "31");
        check(printer->padPrintC("abc", true).size() == 31, "padding follows subsequent config changes");
        host.setConfigValue(QStringLiteral("PRINTCの文字数"), "28");

        console->clearAll();
        // A system-menu grouping of two does not split ordinary PRINTC cells.
        host.setConfigValue(QStringLiteral("PRINTCを並べる数"), "2");
        for (int i = 300; i < 308; ++i) run(QStringLiteral("PRINTC 甲[%1]").arg(i));
        run("PRINTL");
        check(console->buffer().count() == 2 && console->logicalLineCount() == 1,
              "eight 28-column PRINTC buttons wrap into two physical rows");
        int buttons = 0;
        bool geometry = true;
        for (int row = 0; row < console->buffer().count(); ++row) {
            const auto& line = console->buffer().at(row);
            geometry &= line.segments.size() == 4;
            for (const auto& segment : line.segments) {
                geometry &= segment.isButton && segment.intValue == 300 + buttons
                    && segment.cols == 28 && segment.col == (buttons % 4) * 28;
                ++buttons;
            }
            for (const auto& block : console->lineBlocks(row)) {
                const auto map = block.toMap();
                geometry &= map.value("col").toInt() + map.value("cols").toInt() <= 122;
            }
        }
        check(buttons == 8 && geometry, "all eight buttons retain cell boundaries, values and visible coordinates");
        console->updatePointer(1.5, 1.0);
        check(console->pointingButton() == "304", "wrapped button padding remains a clickable part of its cell");
        console->clearAll();
        run("PRINT prefix"); run("PRINTC abc"); run("PRINT suffix"); run("PRINTL");
        check(!console->hasEnabledButton(), "PRINTC without brackets never invents a button");

        console->clearAll();
        host.getGuiManager()->setWindowWidth(36);
        run("PRINT abcdef"); run("PRINTSINGLE 123456789"); run("PRINTL xy");
        check(console->buffer().count() == 4 && console->buffer().at(0).plainText() == "abcd"
                  && console->buffer().at(1).plainText() == "ef"
                  && console->buffer().at(2).plainText() == "123456789"
                  && console->buffer().at(3).plainText() == "xy" && console->wrappingEnabled(),
              "PRINTSINGLE flushes pending PRINT with wrapping, commits itself once, and restores wrapping");
        const int singleBase = console->lineCount();
        run("PRINTSINGLE"); run("PRINTL");
        check(console->lineCount() == singleBase + 1 && console->buffer().at(singleBase).plainText().isEmpty(),
              "empty PRINTSINGLE emits no row while empty PRINTL preserves one blank row");
    }

    // System-generated cells share PRINTC's wrapping and hit geometry.
    {
        EraEngine host;
        auto* printer = host.getExecutionEngine();
        auto* console = host.getConsole();
        auto* values = host.getVariableStorage();
        const AstResolver resolve = [&host](const QString& expr) {
            return compileFixture(*host.getParseTable(), expr);
        };
        const auto run = [&](const QString& command) {
            check(printer->executeInstruction(AstBuilder::build(command, {}, resolve)), command);
        };
        host.setConfigValue(QStringLiteral("PRINTCを並べる数"), "4");
        host.setConfigValue(QStringLiteral("お金の単位"), "$");
        host.setConfigValue(QStringLiteral("単位の位置"), "1");
        values->addChara(0);
        values->resetItemprice();
        values->setPalamlv(1, 100);
        for (int i = 0; i < 4; ++i) {
            const QString name(QChar('A' + i));
            values->setGlobalStr1D("ITEMNAME", i, name, eravar::kGlobalScope);
            values->setItemsales(i, 1);
            values->setItemprice(i, i + 1);
            values->setGlobalStr1D("PALAMNAME", i, name, eravar::kGlobalScope);
        }
        const auto verifyCells = [&](const QString& command, const QString& direct,
                                     const QStringList& texts, int cellWidth, bool buttons) {
            for (const int columns : {cellWidth * 2, cellWidth * 2 - 1}) {
                console->clearAll();
                host.getGuiManager()->setWindowWidth(columns * console->layout().columnWidthPx());
                run(command);
                const auto actual = console->buffer().lines();
                const int perRow = columns / cellWidth;
                // Buttons wrap atomically; ordinary text can split at the
                // window edge, just as in direct PRINTC and C# PrintStringBuffer.
                const int expectedRows = buttons ? (4 + perRow - 1) / perRow
                                                 : (4 * cellWidth + columns - 1) / columns;
                check(actual.size() == expectedRows,
                      command + QString(" wraps at %1 columns").arg(columns));
                int consumed = 0;
                bool geometry = true;
                for (int row = 0; row < actual.size(); ++row) {
                    for (const auto& segment : actual.at(row).segments) {
                        const int cell = consumed / cellWidth;
                        const int offset = consumed % cellWidth;
                        const int expectedCol = buttons ? (cell % perRow) * cellWidth
                                                        : consumed % columns;
                        const int expectedCols = buttons ? cellWidth
                            : std::min(cellWidth - offset, columns - expectedCol);
                        geometry &= cell < texts.size() && segment.cols == expectedCols
                            && segment.col == expectedCol
                            && row == (buttons ? cell / perRow : consumed / columns)
                            && segment.col + segment.cols <= columns
                            && segment.isButton == buttons;
                        if (cell < texts.size()) {
                            const QString expected = buttons
                                ? texts.at(cell).leftJustified(cellWidth)
                                : texts.at(cell).rightJustified(cellWidth);
                            geometry &= segment.plainText() == expected.mid(offset, expectedCols);
                        }
                        if (buttons) geometry &= segment.isInteger && segment.intValue == cell;
                        consumed += segment.cols;
                    }
                }
                check(consumed == 4 * cellWidth && geometry,
                      command + " retains alignment, padding, values and boundary coordinates");
                if (buttons) {
                    console->updatePointer(1.5, 0.5);
                    check(console->pointingButton() == QString::number(perRow),
                          "wrapped shop button starts at its cell boundary");
                    console->updatePointer(1.5, cellWidth - 0.5);
                    check(console->pointingButton() == QString::number(perRow),
                          "wrapped shop button padding belongs to its cell");
                }
                console->clearAll();
                for (const QString& text : texts) run(direct + ' ' + text);
                run("PRINTL");
                const auto& reference = console->buffer().lines();
                bool same = actual.size() == reference.size();
                for (int row = 0; same && row < actual.size(); ++row) {
                    same &= actual.at(row).segments.size() == reference.at(row).segments.size();
                    for (int col = 0; same && col < actual.at(row).segments.size(); ++col) {
                        const auto& a = actual.at(row).segments.at(col);
                        const auto& b = reference.at(row).segments.at(col);
                        same &= a.plainText() == b.plainText() && a.col == b.col
                            && a.cols == b.cols && a.isButton == b.isButton
                            && a.intValue == b.intValue;
                    }
                }
                check(same, command + " matches direct " + direct + " cell layout");
            }
        };
        host.setConfigValue(QStringLiteral("PRINTCの文字数"), "10");
        verifyCells("PRINT_SHOPITEM", "PRINTLC",
                    {"[0] A($1)", "[1] B($2)", "[2] C($3)", "[3] D($4)"}, 10, true);
        host.setConfigValue(QStringLiteral("PRINTCの文字数"), "24");
        verifyCells("PRINT_PALAM 0", "PRINTC",
                    {"A[..........]     0", "B[..........]     0",
                     "C[..........]     0", "D[..........]     0"}, 24, false);
    }

    // Exercise the production SETFONT -> GETFONT -> backend style wiring, including
    // multiple pending PRINTs on one line. No installed font is required.
    {
        EraEngine host;
        auto* fontEngine = host.getExecutionEngine();
        auto* fontConsole = host.getConsole();
        auto* fontEvaluator = host.getExpressionEvaluator();
        auto* fontStorage = host.getVariableStorage();
        auto* fontTable = host.getParseTable();
        const QString defaultFont = QStringLiteral("Configured Default");
        host.getGuiManager()->setFontName(defaultFont);
        const AstResolver resolve = [fontTable](const QString& expr) {
            return compileFixture(*fontTable, expr);
        };
        const auto run = [&](const QString& command) {
            const LogicalLine line = AstBuilder::build(command, ScriptPosition("font.ERB", 0, 0), resolve);
            check(fontEngine->executeInstruction(line), command);
        };
        const auto getFont = [&] {
            const auto ast = resolve(QStringLiteral("GETFONT()"));
            return ast ? stringText(fontEvaluator->evaluate(*ast, fontStorage, nullptr)) : QString();
        };
        check(getFont() == defaultFont, "GETFONT initially returns the configured font");
        run("PRINT before");
        run("SETCOLOR 0x123456");
        run("SETBGCOLOR 0x654321");
        run("FONTBOLD");
        run("SETFONT \"Quoted Font\"");
        check(getFont() == QStringLiteral("Quoted Font"), "SETFONT evaluates a quoted string");
        run("PRINT quoted");
        fontStorage->setGlobalStr1DInCurrentFrame("STR", 0, "Variable");
        run("SETFONT STR:0 + \" Font\"");
        check(getFont() == QStringLiteral("Variable Font"), "SETFONT evaluates variables and concatenation");
        run("PRINT <b>literal</b>");
        run("SETFONT \"\"");
        check(getFont() == defaultFont, "SETFONT empty string restores the configured font");
        run("PRINT reset");
        run("SETFONT \"Other Font\"");
        run("SETFONT");
        check(getFont() == defaultFont, "SETFONT omitted argument restores the configured font");
        run("PRINTL omitted");
        check(fontConsole->buffer().count() == 1, "font switches preserve a single pending line");
        QList<ConsoleSpan> spans;
        if (fontConsole->buffer().count() == 1)
            for (const auto& segment : fontConsole->buffer().at(0).segments) spans += segment.spans;
        check(spans.size() == 5, "each ordinary PRINT retains its span");
        if (spans.size() == 5) {
            check(spans[0].style.fontName.isEmpty() && !spans[0].style.bold,
                  "initial PRINT keeps an unset font for configured fallback and its original style");
            check(spans[1].style.fontName == QStringLiteral("Quoted Font")
                      && spans[2].style.fontName == QStringLiteral("Variable Font")
                      && spans[3].style.fontName.isEmpty() && spans[4].style.fontName.isEmpty(),
                  "ordinary PRINT spans capture each evaluated font and reset");
            check(spans[2].text == QStringLiteral("<b>literal</b>"), "ordinary PRINT keeps markup literal");
            check(spans[1].style.bold && spans[1].style.color == QColor(0x12, 0x34, 0x56)
                      && spans[1].style.bgColor == QColor(0x65, 0x43, 0x21),
                  "font application preserves text color, background, and font style");
        }
        run("SETFONT \"Inherited Font\"");
        run("PRINTD default-color");
        run("PRINTBUTTON \"integer-button\", 1");
        run("PRINTBUTTON \"string-button\", \"value\"");
        run("HTML_PRINT \"<font face='HTML Font'>explicit-face</font>inherited-html\", 1");
        run("SETFONT \"Future Font\"");
        run("PRINTL future");
        const auto findSpan = [&](const QString& text) {
            for (const auto& line : fontConsole->buffer().lines())
                for (const auto& segment : line.segments)
                    for (const auto& span : segment.spans)
                        if (span.text == text) return span;
            return ConsoleSpan{};
        };
        const auto hasFont = [&](const QString& text, const QString& font) {
            const ConsoleSpan span = findSpan(text);
            return span.text == text && span.style.fontName == font;
        };
        check(hasFont("default-color", "Inherited Font"), "PRINTD captures the current font");
        check(!findSpan("default-color").style.color.isValid(), "PRINTD still ignores SETCOLOR");
        check(hasFont("integer-button", "Inherited Font") && hasFont("string-button", "Inherited Font"),
              "integer and string buttons capture the current font");
        check(hasFont("explicit-face", "HTML Font") && hasFont("inherited-html", "Inherited Font"),
              "HTML face overrides the current font and closing the tag restores inheritance");
        check(hasFont("future", "Future Font"), "later SETFONT only affects future spans");
        run("HTML_PRINT \"unbuffered-html\"");
        check(hasFont("unbuffered-html", "Future Font"), "unbuffered HTML inherits the current font");
        run("SETFONT \"DEFAULT\"");
        check(getFont() == QStringLiteral("DEFAULT"), "DEFAULT is a literal font name, not a reset keyword");
        run(QStringLiteral("SETFONT \"標準\""));
        check(getFont() == QStringLiteral("標準"), "標準 is a literal font name, not a reset keyword");
        run("SETFONT \"  Spaced Font  \"");
        check(getFont() == QStringLiteral("  Spaced Font  "), "SETFONT preserves the evaluated font name");
        run("PRINT before-reload");
        fontEngine->clearForReload();
        check(getFont() == defaultFont, "reloading clears the prior game's font override");
        run("PRINTL after-reload");
        check(hasFont("before-reload", "  Spaced Font  ") && hasFont("after-reload", QString()),
              "reload resets future spans to configured fallback and preserves pending snapshots");
    }

    // Exercise the production background color providers with a non-black default.
    {
        EraEngine host;
        auto* colors = host.getExecutionEngine();
        const AstResolver resolve = [&host](const QString& expr) {
            return compileFixture(*host.getParseTable(), expr);
        };
        const auto run = [&](const QString& command) {
            check(colors->executeInstruction(AstBuilder::build(command, {}, resolve)), command);
        };
        const auto current = resolve("GETBGCOLOR()");
        const auto defaultColor = resolve("GETDEFBGCOLOR()");
        const auto value = [&](const QSharedPointer<ExpressionNode>& ast) -> qint64 {
            if (!ast) return -1;
            bool ok = false;
            const qint64 rgb = host.getExpressionEvaluator()->evaluate(*ast, host.getVariableStorage()).toLongLong(&ok);
            return ok ? rgb : -1;
        };
        check(host.setConfigValue("BackColor", "18,52,86"), "set default background using English config alias");
        check(value(current) == 0x123456 && value(defaultColor) == 0x123456,
              "both background getters initially return the configured color");
        run("SETBGCOLOR 4, 5, 6");
        check(value(current) == 0x040506 && value(defaultColor) == 0x123456,
              "SETBGCOLOR changes only the current background getter");
        run("SETBGCOLOR 0x000000");
        check(value(current) == 0, "explicit black does not fall back to the default background");
        run("SETBGCOLORBYNAME BLUE");
        check(value(current) == 0x0000FF, "SETBGCOLORBYNAME updates GETBGCOLOR");
        run("SETBGCOLORARGB 0x00445566");
        check(value(current) == 0x445566, "GETBGCOLOR strips alpha from an explicit ARGB color");
        run("RESETBGCOLOR");
        check(value(current) == 0x123456, "RESETBGCOLOR restores the configured background");
        check(host.setConfigValue(QStringLiteral("背景色"), "#abcdef"), "set background in the Qt config format");
        check(value(defaultColor) == 0xABCDEF, "GETDEFBGCOLOR accepts the Qt config format");
        run("SETBGCOLOR 0x654321");
        colors->clearForReload();
        check(value(current) == 0xABCDEF, "game reload clears the explicit background");
    }

    // Invalid batch deletes must leave the list intact; positive game paths
    // and original-index ordering are exercised by test/example group 72.
    {
        VariableStorage characters;
        ExecutionEngine commands(&characters, nullptr);
        commands.setExpressionEvaluator(&evaluator);
        QString error;
        QObject::connect(&commands, &ExecutionEngine::errorOccurred,
                         [&](const QString& message) { error = message; });
        const auto run = [&](const QString& text) {
            error.clear();
            commands.executeInstruction(buildLines(table, {text}).first());
        };
        run("ADDSPCHARA 0, 1, 2");
        check(error.isEmpty() && characters.charaNum() == 3
                  && characters.isSpChara(0) && characters.isSpChara(1)
                  && characters.isSpChara(2), "ADDSPCHARA appends every argument");
        for (const QString& invalid : QStringList{
                 "DELCHARA 0, 0", "DELCHARA 0, 3", "DELCHARA 1, -1",
                 "DELCHARA 0, 4294967296"}) {
            run(invalid);
            check(error.contains("DELCHARA") && characters.charaNum() == 3,
                  "invalid batch does not delete earlier targets: " + invalid);
        }
        run("DELCHARA 0, CHARANUM-1");
        check(error.isEmpty() && characters.charaNum() == 1
                  && characters.charaCsvNo(0) == 1 && characters.isSpChara(0),
              "batch deletion retains original middle character and its SP flag");
    }

    const QStringList src = {
        "@MAIN",                          // 0
        "#DIM CONST BLK_O = 3",           // 1
        "#DIM CONST BLK_S = 4",           // 2
        "#DIM BAG, 8",                    // 3
        "BAG:0 = 10", "BAG:1 = 20", "SWAP BAG:0, BAG:1",
        "CONST_SUM = BLK_O + BLK_S",
        "CALL F",
        "CALL G",                         // 20 私有初值（第一次）
        "CALL G",                         // 21 私有初值（第二次：应重新取初值）
        "@F",                             // 22
        "#DIM FIX_N = 7",                     // 23 函数私有初值
        "NVAL = FIX_N",                       // 24
        "RETURN",                         // 25
        "@G",                             // 26
        "#DIM FIX_M = 7",                     // 27 私有初值 + 调用计划回归
        "IF CALLG == 0",                  // 28
        "	GV_FIRST = FIX_M",               // 29 第一次进来：FIX_M 应为初值 7
        "ELSE",                           // 30
        "	GV_SECOND = FIX_M",              // 31 第二次进来：FIX_M 应被**重新**置回 7
        "ENDIF",                          // 32（上一轮退出前把 FIX_M 改成了 99）
        "CALLG = CALLG + 1",              // 33
        "FIX_M = 99",                         // 34 弄脏 FIX_M，检验下次进函数是否重置
        "RETURN"                          // 35
    };
    check(table.loadScript("s", buildLines(table, src)), "loadScript");
    table.setEntryPoint("MAIN");
    table.markLoadComplete();

    const ExecState st = runner.runToCompletion();
    check(st == ExecState::Halt, "脚本正常结束（无死循环）");

    // Group 43 swaps scalars; indexed array lvalues remain a distinct path.
    storage.setPrivateScope(eravar::internName(scopeKeyOfFunction(table.variableTable(), "MAIN")), {"BAG"});
    check(storage.getGlobalInt1DInCurrentFrame("BAG", 0) == 20
          && storage.getGlobalInt1DInCurrentFrame("BAG", 1) == 10,
          "SWAP indexed array elements exchanges both slots");

    qDebug() << "\n3) #DIM CONST 常量";
    check(storage.getGlobalInt1DInCurrentFrame("CONST_SUM", 0) == 7, "BLK_O + BLK_S == 7");

    qDebug() << "\n4) 函数私有初值（每次进入函数）";
    check(storage.getGlobalInt1DInCurrentFrame("NVAL", 0) == 7, "NVAL == 7（N 初值生效）");
    // 调用计划（装载期静态的存储键/尺寸/初值表）替代了旧的「每次 CALL 都按
    // 裸名走 storageName + ensureArraySize」路径 —— 这里锁定逐次应用语义：
    // 第二次进入 @G 时 M 必须重新取初值 7（上一轮把 M 改脏成 99）。
    check(storage.getGlobalInt1DInCurrentFrame("GV_FIRST", 0) == 7, "G 首调：M 初值 7 生效");
    check(storage.getGlobalInt1DInCurrentFrame("GV_SECOND", 0) == 7,
          "G 二调：M 重新取初值 7（调用计划逐次应用，脏值 99 被覆盖）");

    qDebug() << "\n6) '=（単一代入）与「同指令前缀的变量名」";
    // eraTW：改名用 `NAME:ARG '= RESULTS`，称呼用 `CALLNAME:ARG '= RESULTS`。
    // 两处都曾经失效：
    //   * `'=` 没有被执行链处理 -> 落到「未实现指令静默跳过」；
    //   * `CALLNAME…` 命中 isKnownInstructionName 的 "CALL" 前缀启发式
    //     -> 整行被当成 CALL 族指令，连赋值都不是。
    // 后果：点了改名/称呼没反应；函数内静态串（#DIMS html）不再重置，重绘时越接越长。
    {
        const AstResolver resolveOne = [&table](const QString& e) { return compileFixture(table, e); };
        const auto execOne = [&](const QString& src) {
            LogicalLine l = AstBuilder::build(src, ScriptPosition("t.ERB", 0, 0), resolveOne);
            engine.executeInstruction(l);
            return l;
        };
        const LogicalLine assign = execOne(QStringLiteral("CALLNAME:3 '= \"新称呼\""));
        check(assign.functionName == QLatin1String("'="),
              "CALLNAME:3 '= … 解析为赋值（不再被 CALL 前缀误判为指令）");
        check(storage.getCharaStr(QStringLiteral("CALLNAME"), 3, 0) == QStringLiteral("新称呼"),
              "称呼写入生效");

        // RESULTS 是**全局**字符串数组（C# VariableData.cs:202），不是 LOCALS:0；
        // 这里经全局槽设置，与引擎（求值器 / 赋值 / 函数返回）保持一致。
        storage.setGlobalStr1DInCurrentFrame(QStringLiteral("RESULTS"), 0, QStringLiteral("新名字"));
        execOne(QStringLiteral("NAME:3 '= RESULTS"));
        check(storage.getCharaStr(QStringLiteral("NAME"), 3, 0) == QStringLiteral("新名字"),
              "NAME:3 '= RESULTS 写入生效");

        // `=` 也有同样的前缀假阳性（eraTW：CALLNAME:MASTER = %CALLNAME:nNo%）
        const LogicalLine eqAssign = execOne(QStringLiteral("CALLNAME:4 = \"克勞恩皮絲\""));
        check(eqAssign.functionName == QLatin1String("="),
              "CALLNAME:4 = … 解析为赋值");
        check(storage.getCharaStr(QStringLiteral("CALLNAME"), 4, 0) == QStringLiteral("\"克勞恩皮絲\""),
              "= 写入原始 FORM（保留双引号）");

        // 负向：真指令不能被误判成赋值
        check(AstBuilder::build(QStringLiteral("PRINTFORML a = b"), {}, resolveOne)
                  .functionName != QLatin1String("="),
              "PRINTFORML a = b 仍是指令（左值含空白）");
        check(AstBuilder::build(QStringLiteral("CALL FOO, 1"), {}, resolveOne)
                  .functionName == QLatin1String("CALL"),
              "CALL FOO, 1 仍是 CALL 指令");
        check(AstBuilder::build(QStringLiteral("PRINTFORM  ({BASE:MASTER:体力,5})"), {}, resolveOne)
                  .functionName == QLatin1String("PRINTFORM"),
              "PRINTFORM  ({…}) 仍是指令");
    }

    // eraTW TRACHECK_ORGASM.ERB:92 `POWER Multiplier, 2, MultipleEc`：
    // POWER 的**语句形式**是 SP_POWER 指令（<变量>, X, Y -> 变量 = X^Y，3 参），
    // 与式中函数 POWER(X, Y)（2 参）并存。此前语句被「内置函数名开头 -> 整行
    // 按函数调用归约」劫持：既触发双重参数告警（指令侧 3 参只见 1 个操作数、
    // 函数侧 2 参收到 3 个），又丢掉对变量的赋值。
    qDebug() << "\n7) POWER 语句（变量 = X^Y）";
    {
        const AstResolver resolveOne = [&table](const QString& e) { return compileFixture(table, e); };
        LogicalLine p = AstBuilder::build(QStringLiteral("POWER BAG:2, 2, 10"),
                                          ScriptPosition("t.ERB", 0, 0), resolveOne);
        check(p.functionName == QLatin1String("POWER") && !p.isFunctionCall,
              "POWER 语句按指令解析（不再被归约为函数调用）");
        check(!p.argument.hasError(),
              "POWER 语句 3 参通过校验（" + p.argument.typeError + "）");
    }


    // SYSTEM_DATA_FUNC.ERB:49/197 `SAVENOS L_MAX`：SAVENOS / PRINTCPERLINE 的
    // **语句形式**是 SP_GETINT 指令「<数值变量>」——把配置值写进该变量
    // （C# Process.ScriptProc.cs 的 `SpGetIntArgument.VarToken.SetValue(Config.…, exm)`），
    // 与 0 参式中函数 SAVENOS() / PRINTCPERLINE() 同名不同形。此前语句被
    // 「内置函数名开头 -> 整行按函数调用归约」劫持：报「参数过多（最多 0 个，实得 1）」，
    // 并且丢掉对变量的赋值。
    qDebug() << "\n8) SAVENOS / PRINTCPERLINE 语句（变量 = 配置值）";
    {
        const AstResolver resolveOne = [&table](const QString& e) { return compileFixture(table, e); };
        const ScriptPosition pos(QStringLiteral("t.ERB"), 0, 0);
        LogicalLine s = AstBuilder::build(QStringLiteral("SAVENOS BAG:3"), pos, resolveOne);
        check(s.functionName == QLatin1String("SAVENOS") && !s.isFunctionCall,
              "SAVENOS 语句按指令解析（不再被归约为函数调用）");
        check(!s.argument.hasError(), "SAVENOS 语句通过校验（" + s.argument.typeError + "）");
        const eravar::ScopeId mainScope =
            eravar::internName(scopeKeyOfFunction(table.variableTable(), QStringLiteral("MAIN")));
        storage.setPrivateScope(mainScope, {});
        engine.executeInstruction(s, mainScope);
        check(storage.getGlobalInt1DInCurrentFrame("BAG", 3) == 20,
              QString("SAVENOS BAG:3 -> 20（Config.SaveDataNos 默认值；得到 %1）")
                  .arg(storage.getGlobalInt1DInCurrentFrame("BAG", 3)));

        LogicalLine p = AstBuilder::build(QStringLiteral("PRINTCPERLINE BAG:3"), pos, resolveOne);
        check(p.functionName == QLatin1String("PRINTCPERLINE") && !p.isFunctionCall,
              "PRINTCPERLINE 语句按指令解析");
        engine.executeInstruction(p, mainScope);
        check(storage.getGlobalInt1DInCurrentFrame("BAG", 3) == 3,
              QString("PRINTCPERLINE BAG:3 -> 3（Config.PrintCPerLine 默认值；得到 %1）")
                  .arg(storage.getGlobalInt1DInCurrentFrame("BAG", 3)));
    }

    // ecd/docs/translation/Command.html: PRINTBUTTON accepts integer or string values.
    {
        QString text, stringValue;
        qint64 integerValue = -1;
        bool isString = false;
        int emitted = 0;
        const auto connection = QObject::connect(&engine, &ExecutionEngine::consolePrintButton,
            [&](const QString& t, qint64 i, const QString& s, bool str) {
                text = t; integerValue = i; stringValue = s; isString = str; ++emitted;
            });
        auto execute = [&](const QString& source) {
            engine.executeInstruction(buildLines(table, {source}).first());
        };
        execute("PRINTBUTTON \"A\", \"123\"");
        check(text == "A" && isString && stringValue == "123",
              "button literals retain text and string input type");
        execute("PRINTBUTTON \"[穗月]\", \"穗月\"");
        check(text == "[穗月]" && isString && stringValue == "穗月",
              "documented name button preserves string value");
        // C# EmueraConsole.Print.cs PrintButton: `if (string.IsNullOrEmpty(str)) return;`
        // —— 空文本不产生任何输出（不是打印一个空按钮，更不能回退成参数原文）。
        const int beforeEmpty = emitted;
        execute("PRINTBUTTON \"\", 40 + 2");
        check(emitted == beforeEmpty,
              "empty button text emits nothing (C# PrintButton returns early)");
        // FL3.8 画像尺寸按钮：`PRINTBUTTON strText, …` 的实参是空串时，
        // 旧实现回退输出参数原文，画面上出现变量名 "strText"。
        storage.setGlobalStr1DInCurrentFrame(QStringLiteral("RESULTS"), 0, QString());
        execute("PRINTBUTTON RESULTS:0, 42");
        check(emitted == beforeEmpty,
              "empty string variable emits nothing (no identifier fallback)");
        storage.setGlobalStr1DInCurrentFrame(QStringLiteral("RESULTS"), 0, QStringLiteral("X"));
        execute("PRINTBUTTON RESULTS:0, 42");
        check(emitted == beforeEmpty + 1 && text == QStringLiteral("X") && integerValue == 42,
              "non-empty string variable renders its value");
        execute("PRINTBUTTON \"a\" + \"b\", 7");
        check(text == "ab" && !isString && integerValue == 7,
              "button string concatenation is an expression");
        check(emitted == 4, "only the four non-empty buttons emit, once each");
        QObject::disconnect(connection);
    }

    // ecd/docs/reference/ERB_Statements.html / C# PRINT_IMG: one string
    // expression is forwarded as an inline resource image.
    {
        QString imageName;
        int imageWidth = -1, imageHeight = -1, imageY = -1;
        const auto connection = QObject::connect(&engine, &ExecutionEngine::consolePrintImage,
            [&](const QString& name, int width, int height, int ypos) {
                imageName = name; imageWidth = width; imageHeight = height; imageY = ypos;
            });
        engine.executeInstruction(buildLines(table, {"PRINT_IMG \"face_01\""}).first());
        check(imageName == "face_01" && imageWidth == 0 && imageHeight == 0 && imageY == 0,
              "PRINT_IMG forwards the resource expression with inline defaults");

        // 字符串变量形态（eraTW 惯用法：资源名几乎总是变量）：
        // 此前 PRINT_IMG 一律走整数上下文 evaluate() -> 字符串变量得到 0
        // -> QML 去找 image://emuera/0（provider 失败日志刷屏）。
        // 现在按 C# 的 Term.GetStrValue 走字符串求值。
        //（RESULTS = 引擎里现成的全局字符串变量）
        storage.setGlobalStr1DInCurrentFrame(QStringLiteral("RESULTS"), 0, QStringLiteral("face_02"));
        engine.executeInstruction(buildLines(table, {"PRINT_IMG RESULTS"}).first());
        check(imageName == "face_02",
              "PRINT_IMG <字符串变量> 取变量内容（不是 0）");
        QObject::disconnect(connection);
    }
    // SP_PRINT_SHAPE takes whole integer expressions separated by top-level commas.
    {
        VariableStorage vars;
        ProcessState ps;
        EraParseTable pt(&ps);
        ExpressionEvaluator ev;
        ExecutionEngine ex(&vars, nullptr);
        pt.setVariableStorage(&vars);
        pt.setExpressionEvaluator(&ev);
        ex.setParseTable(&pt);
        ex.setExpressionEvaluator(&ev);
        ScriptRunner run(&pt, &ex, &ps, &vars);
        run.setExpressionEvaluator(&ev);
        run.setStepLimit(1000);

        const QStringList program{
            "@MAIN", "FLAG:12 = 8",
            "PRINT_RECT 400 / 2 - FLAG:12 / 2 - 4 * 3",
            "PRINT_RECT 1 + 2, 50 / 2, MAX(FLAG:12, 10) * 4, 75 - 25",
            "PRINT_SPACE 10",
            "RETURN"
        };
        check(pt.loadScript("print_rect", pt.buildScriptAst("print_rect", program, "rect.ERB")),
              "PRINT_RECT regression script loads");
        pt.markLoadComplete();
        check(pt.parseDiagnostics().all().isEmpty(), "PRINT_RECT compounds have no load diagnostics");

        QList<PrintGraphicKind> kinds;
        QList<QList<int>> shapes;
        const auto connection = QObject::connect(&ex, &ExecutionEngine::consolePrintShape,
            [&](PrintGraphicKind kind, const QList<int>& params) { kinds << kind; shapes << params; });
        pt.setEntryPoint("MAIN");
        check(run.runToCompletion() == ExecState::Halt, "PRINT_RECT regression script completes");
        check(kinds == QList<PrintGraphicKind>{PrintGraphicKind::Rectangle, PrintGraphicKind::Rectangle,
                                                PrintGraphicKind::Space}
                  && shapes == QList<QList<int>>{{184}, {3, 25, 40, 50}, {10}},
              "PRINT_RECT and PRINT_SPACE forward typed shapes and evaluated geometry");
        QObject::disconnect(connection);
    }
    // ecd/docs/reference/ERB_Commands.html：BAR / BARL / SETCOLORBYNAME /
    // CLEARTEXTBOX 此前只在解析表登记，运行期落到「未完成」被静默忽略。
    {
        QString printed;
        bool printedNewline = false;
        int colorEmits = 0;
        QString lastName;
        int clearEmits = 0;
        const auto c1 = QObject::connect(&engine, &ExecutionEngine::consolePrint,
            [&](const QString& t, bool nl) { printed = t; printedNewline = nl; });
        const auto c2 = QObject::connect(&engine, &ExecutionEngine::consoleColor,
            [&](const QString& n) { ++colorEmits; lastName = n; });
        const auto c3 = QObject::connect(&engine, &ExecutionEngine::clearTextBox,
            [&] { ++clearEmits; });
        evaluator.setBarChars(QLatin1Char('*'), QLatin1Char('.'));

        engine.executeInstruction(buildLines(table, {"BAR 50, 100, 10"}).first());
        check(printed == QStringLiteral("[*****.....]") && !printedNewline,
              QStringLiteral("BAR <值>,<最大>,<长度> 画进度条（不换行） got=%1").arg(printed));
        engine.executeInstruction(buildLines(table, {"BARL 0, 100, 4"}).first());
        check(printed == QStringLiteral("[....]") && printedNewline, "BARL = BAR + 换行");
        engine.executeInstruction(buildLines(table, {"BAR 1, 0, 4"}).first());
        check(printed.isEmpty(), "BAR 最大值 0 -> 空串（C# 是 CodeEE，这里保守不报错）");

        engine.executeInstruction(buildLines(table, {"SETCOLORBYNAME \"RED\""}).first());
        check(colorEmits == 1 && lastName == QStringLiteral("RED"),
              "SETCOLORBYNAME 按色名设置颜色（C# Color.FromName）");
        engine.executeInstruction(buildLines(table, {"CLEARTEXTBOX"}).first());
        check(clearEmits == 1, "CLEARTEXTBOX 发出清空输入栏请求");
        QObject::disconnect(c1);
        QObject::disconnect(c2);
        QObject::disconnect(c3);
    }

    {
        QString color;
        QString error;
        int colorEmits = 0;
        const auto colorConnection = QObject::connect(&engine, &ExecutionEngine::consoleColor,
            [&](const QString& value) { color = value; ++colorEmits; });
        const auto errorConnection = QObject::connect(&engine, &ExecutionEngine::errorOccurred,
            [&](const QString& value) { error = value; });
        engine.executeInstruction(buildLines(table, {"SETCOLOR 17, 34, 51"}).first());
        check(colorEmits == 1 && color == "0x112233" && error.isEmpty(),
              "SETCOLOR RGB emits the composed color to the console");
        for (const QString& args : QStringList{
                "-1, 34, 51", "17, -1, 51", "17, 34, -1",
                "256, 34, 51", "17, 256, 51", "17, 34, 256",
                "4294967296, 34, 51", "17, 34", "", "17, 34, 51, 68"}) {
            error.clear();
            engine.executeInstruction(buildLines(table, {"SETCOLOR " + args}).first());
            check(!error.isEmpty() && error.contains("SETCOLOR") && error.contains("s.ERB")
                      && colorEmits == 1 && engine.currentColorValue() == 0x112233,
                  "invalid SETCOLOR reports its position without changing color: " + args);
        }
        QObject::disconnect(colorConnection);
        QObject::disconnect(errorConnection);
    }

    qDebug() << "\n7) VARSET / SETS / CVARSET 族";
    // 以前 ArgKind::VarSet 只在 argument_parser 里登记，执行期没有任何分支：
    // `PRINT_STATE.ERB:336 VARSET TLNT_CNT` 被静默跳过 -> 计数器不清零 ->
    // 素質/性的特徴/身体的特徴 列表越叠越长。这里覆盖各目标类型与范围语义。
    {
        const AstResolver resolveOne = [&table](const QString& e) { return compileFixture(table, e); };
        // 全局声明（头文件级 -> 全局作用域）：1D 整型 / 2D 整型 / 1D 字符串
        check(table.beginIncrementalLoad(), "增量装载 v.ERH 前 beginIncrementalLoad");
        table.loadScript("v.ERH",
                         buildLines(table, {"#DIM VSCNT, 6",
                                            "#DIM VSNO, 6, 100",
                                            "#DIMS VSSARR, 4",
                                            "#DIMS VSS2D, 6, 100"}),
                         true);
        table.markLoadComplete();
        const auto execV = [&](const QString& src) {
            LogicalLine l = AstBuilder::build(src, ScriptPosition("v.ERB", 0, 0), resolveOne);
            engine.executeInstruction(l);
            return l;
        };

        // --- 2D 字符串数组：元素赋值必须写进**2 维**表（读侧按 getGlobalStr2DInCurrentFrame 取）---
        // 此前 writeStringValue 无论几个下标都只取第一个写 1 维表，于是
        // `#DIMS X, a, b` 的 `X:i:j = …` 读回恒为空串（COLUMN_LIB 这类
        // 「每列一条字符串缓冲」的 ERB 库整个失效）。
        execV(QStringLiteral("VSS2D:3:7 '= \"hi\""));
        check(storage.getGlobalStr1DInCurrentFrame("VSS2D", 3).isEmpty(),
              "2D 字符串数组元素赋值不落进 1 维表（不与单下标读混槽）");
        // Group 44 covers valid compound assignments; seed the negative cases.
        execV(QStringLiteral("VSS2D:3:7 += \"!\""));
        execV(QStringLiteral("VSS2D:3:7 *= 2"));

        // Repetition follows the expression contract before any qint64 -> int cast.
        for (const QString& count : {QStringLiteral("-1"), QStringLiteral("10000"),
                                     QStringLiteral("4294967297"), QStringLiteral("-4294967295"),
                                     QStringLiteral("9223372036854775807")}) {
            execV(QStringLiteral("VSS2D:3:7 *= ") + count);
            check(storage.getGlobalStr2DInCurrentFrame("VSS2D", 3, 7) == QStringLiteral("hi!hi!"),
                  QStringLiteral("invalid repeat count preserves slot: %1").arg(count));
        }
        const QString html = QStringLiteral("<b>left</b>");
        const FlatStringValue structured(html, PrintTemplateCompiler::parseRuntimeMarkup(html));
        storage.setStringSlotInCurrentFrame("VSS2D", {3, 7}, structured);
        execV(QStringLiteral("VSS2D:3:7 += \"!\""));
        const auto appended = storage.getStringSlotInCurrentFrame("VSS2D", {3, 7});
        const auto expected = flatString(concatenateStrings(QVariant::fromValue(structured), QVariant(QStringLiteral("!"))));
        check(appended.text == expected.text && appended.markup.parts.size() == expected.markup.parts.size()
              && appended.markup.parts.first().kind == expected.markup.parts.first().kind,
              "2D += preserves structured markup through shared concatenation");

        // --- 角色变量：VARSET TEQUIP:1:0, 7, 10, 13 ---
        storage.addChara(0);
        storage.addChara(1);
        storage.addChara(2);
        storage.setCharaInt("TEQUIP", 1, 10, 1);
        storage.setCharaInt("TEQUIP", 1, 12, 1);
        execV(QStringLiteral("VARSET TEQUIP:1:0, 7, 10, 13"));
        check(storage.getCharaInt("TEQUIP", 1, 10) == 7 && storage.getCharaInt("TEQUIP", 1, 12) == 7,
              "VARSET 角色变量 TEQUIP:1 [10,13) = 7");

        // --- 系统变量：VARSET ITEM, 0, 101, 110 ---
        storage.setSystemVariable("ITEM", 101, 1);
        storage.setSystemVariable("ITEM", 109, 1);
        execV(QStringLiteral("VARSET ITEM, 0, 101, 110"));
        check(storage.getSystemVariable("ITEM", 101) == 0 && storage.getSystemVariable("ITEM", 109) == 0,
              "VARSET 系统变量 ITEM [101,110) 清空");

        // --- LOCAL 数组 ---
        storage.setLocalInt(0, 3);
        storage.setLocalInt(7, 3);
        execV(QStringLiteral("VARSET LOCAL, 5, 0, 8"));
        check(storage.getLocalInt(0) == 5 && storage.getLocalInt(7) == 5,
              "VARSET LOCAL [0,8) = 5");

        // Omitted VARSET end must use frame size, including #LOCALSIZE growth.
        // eraAkumaMaid CONVERTSTR clears LOCALS between comma and '+' splits;
        // stale fields otherwise become image names ('928', '0', titles).
        storage.ensureLocalSize(180);
        storage.setLocalInt(179, 9);
        storage.setLocalStr(179, QStringLiteral("stale-image-field"));
        execV(QStringLiteral("VARSET LOCAL"));
        execV(QStringLiteral("VARSET LOCALS"));
        check(storage.getLocalInt(179) == 0 && storage.getLocalStr(179).isEmpty(),
              "VARSET LOCAL/LOCALS without end clears the expanded frame");
        storage.setArgInt(7, 9);
        storage.setArgStr(7, QStringLiteral("stale-argument"));
        execV(QStringLiteral("VARSET ARG"));
        execV(QStringLiteral("VARSET ARGS"));
        check(storage.getArgInt(7) == 0 && storage.getArgStr(7).isEmpty(),
              "VARSET ARG/ARGS without end clears argument slots");

        // --- FINDELEMENT 字符串数组：必须按字符串比较 ---
        // eraTW 的 BASE_BAR 用 `FINDELEMENT(BASENAME, "体力")` 取元素下标；
        // 以前被 readIntArray 当整数读 -> 恒 0，于是体力/気力 都指向同一槽，
        // 两根条「一起变」。这里用 #DIMS 字符串数组复现。
        storage.setGlobalStr1DInCurrentFrame("VSSARR", 0, QStringLiteral("体力"));
        storage.setGlobalStr1DInCurrentFrame("VSSARR", 1, QStringLiteral("気力"));
        {
            const QSharedPointer<ExpressionNode> ast =
                compileFixture(table, QStringLiteral("FINDELEMENT(VSSARR, \"気力\")"));
            const qint64 idx = ast ? evaluator.evaluate(*ast, &storage, nullptr).toLongLong() : -999;
            check(idx == 1, "FINDELEMENT 字符串数组按字符串比较（気力 -> 1）");

            // 空实参 = 「省略」，不是显式 0：eraTW 的
            //   FINDELEMENT(CLASS_NAME, ESCAPE(ARGS:0), 1, , 1)
            // 第 4 实参省略时取**数组末尾**；若被当 0 则区间 [1,0) 恒空 -> -1
            // -> eraTW 的 EXISTOBJ 抛「未設定の変数です」并卡住新开局。
            storage.setGlobalStr1DInCurrentFrame("VSSARR", 2, QStringLiteral("Ｃ感"));
            const QSharedPointer<ExpressionNode> ast2 =
                compileFixture(table, QStringLiteral("FINDELEMENT(VSSARR, ESCAPE(\"気力\"), 1, , 1)"));
            const qint64 idx2 = ast2 ? evaluator.evaluate(*ast2, &storage, nullptr).toLongLong() : -999;
            check(idx2 == 1, "FINDELEMENT 第4实参省略 = 数组末尾，且 ESCAPE 模式按正则整串匹配");

            const QSharedPointer<ExpressionNode> ast3 =
                compileFixture(table, QStringLiteral("FINDELEMENT(VSSARR, \"^Ｃ感$\", 1, , 1)"));
            const qint64 idx3 = ast3 ? evaluator.evaluate(*ast3, &storage, nullptr).toLongLong() : -999;
            check(idx3 == 2, "FINDELEMENT 字符串分支按正则匹配（^Ｃ感$ -> 2）");
        }

    }

    qDebug() << "\n8) 函数语句（一行以内置函数名开头）+ SETBIT 族";
    // 对齐 C# LogicalLineType.Function / METHOD_Instruction：
    //   返回值是整型 -> RESULT，字符串 -> RESULTS:0。
    // eraTW 里 GETMILLISECOND / CURRENTREDRAW / GETTIME / REPLACE / SUBSTRING …
    // 全都是这种写法，以前整行落到「未知指令」被静默丢弃。
    {
        const AstResolver resolveOne = [&table](const QString& e) { return compileFixture(table, e); };
        const auto execOne = [&](const QString& src) {
            LogicalLine l = AstBuilder::build(src, ScriptPosition("f.ERB", 0, 0), resolveOne);
            engine.executeInstruction(l);
            return l;
        };

        // --- 解析定性 ---
        const LogicalLine ts = AstBuilder::build(QStringLiteral("GETMILLISECOND"), {},
                                                 resolveOne);
        check(ts.isFunctionCall && ts.functionName == QLatin1String("GETMILLISECOND"),
              "GETMILLISECOND 解析为「函数语句」");
        check(AstBuilder::build(QStringLiteral("RAND:3 = 5"), {}, resolveOne).functionName
                  == QLatin1String("="),
              "`RAND:3 = 5` 仍是赋值（函数名不得抢走变量赋值）");
        check(!AstBuilder::build(QStringLiteral("PRINTL GETMILLISECOND"), {}, resolveOne)
                   .isFunctionCall,
              "PRINTL … 不被误判为函数语句");

        // --- 整型返回值写 RESULT ---
        execOne(QStringLiteral("GETMILLISECOND"));
        check(storage.getSystemVariable("RESULT", 0) > 0,
              "GETMILLISECOND -> RESULT（毫秒时间戳 > 0）");

        // --- 系统变量查询 ---
        execOne(QStringLiteral("CURRENTREDRAW"));
        check(storage.getSystemVariable("RESULT", 0) == 1, "CURRENTREDRAW -> RESULT == 1");
        const QTimeZone east(9 * 60 * 60);
        check(ScriptTime::milliseconds(QDateTime(QDate(1, 1, 1), QTime(0, 0), east)) == 0,
              "C# epoch starts at local 0001-01-01, without UTC conversion");
        check(ScriptTime::milliseconds(QDateTime(QDate(1970, 1, 1), QTime(0, 0), east))
                  == Q_INT64_C(62135596800000), "C# epoch differs from Unix epoch");
        const QDateTime leap(QDate(2000, 2, 29), QTime(12, 34, 56, 789), east);
        check(ScriptTime::milliseconds(leap) == Q_INT64_C(63087424496789),
              "C# ticks preserve leap days and local milliseconds");
        check(ScriptTime::number(leap) == Q_INT64_C(20000229123456789),
              "GETTIME numeric calendar encoding");
        storage.setGlobalStr1DInCurrentFrame("RESULTS", 0, "stale");
        storage.setGlobalStr1DInCurrentFrame("RESULTS", 1, "preserved");
        execOne(QStringLiteral("GETTIME"));
        const QString stamp = QString::number(storage.getSystemVariable("RESULT", 0));
        const QString formatted = storage.getGlobalStr1DInCurrentFrame("RESULTS", 0);
        QString digits = formatted;
        digits.remove('/').remove(' ').remove(':');
        check(stamp.size() == 17 && formatted.size() == 19 && digits == stamp.left(14),
              "GETTIME writes matching numeric and string timestamps");
        check(storage.getGlobalStr1DInCurrentFrame("RESULTS", 1) == "preserved",
              "GETTIME only writes RESULTS:0");

        // --- 带实参 + 字符串返回值写 RESULTS:0 ---
        // REPLACE 的第 2 引数是**正则**（C# ReplaceMethod 用 new Regex()）；
        // eraTW 用它去首尾空格：REPLACE LOCALS, "(^ +| +$)", ""
        // RESULTS 全局槽（见上）；REPLACE/SUBSTRING 语句形式读写同一槽。
        storage.setGlobalStr1DInCurrentFrame(QStringLiteral("RESULTS"), 0, QStringLiteral("  x  "));
        execOne(QStringLiteral("REPLACE RESULTS, \"(^ +| +$)\", \"\""));
        check(storage.getGlobalStr1DInCurrentFrame(QStringLiteral("RESULTS"), 0) == QStringLiteral("x"),
              "REPLACE RESULTS, 正则去首尾空格 -> RESULTS:0");
        storage.setGlobalStr1DInCurrentFrame(QStringLiteral("RESULTS"), 0, QStringLiteral("a//b"));
        execOne(QStringLiteral("REPLACE RESULTS, \"/+\", \"/\""));
        check(storage.getGlobalStr1DInCurrentFrame(QStringLiteral("RESULTS"), 0) == QStringLiteral("a/b"),
              "REPLACE 正则 /+ -> /（斜杠压缩）");

        storage.setGlobalStr1DInCurrentFrame(QStringLiteral("RESULTS"), 0, QStringLiteral("  x  "));
        execOne(QStringLiteral("SUBSTRING RESULTS, 2, 2"));
        check(storage.getGlobalStr1DInCurrentFrame(QStringLiteral("RESULTS"), 0) == QStringLiteral("x "),
              "SUBSTRING RESULTS, 2, 2 -> RESULTS:0");

        // --- STRLENFORM：实参是 FORM_STR（C# STRLEN_Instruction(argisform=true) ->
        //     FunctionArgType.FORM_STR_NULLABLE）。**无 %…%/{…} 标记时整个实参是
        //     字面量**（IsConst/ConstStr），不是变量引用；要取值须写 %…%
        //     （eraTW：`STRLENFORM %ForagePlaceName(SpotID)%`）。
        storage.setGlobalStr1DInCurrentFrame(QStringLiteral("RESULTS"), 0, QStringLiteral("abcd"));
        execOne(QStringLiteral("STRLENFORMU RESULTS"));
        check(storage.getSystemVariable("RESULT", 0) == 7,
              "STRLENFORMU RESULTS -> 字面量 \"RESULTS\" 的长度 == 7");
        execOne(QStringLiteral("STRLENFORMU %RESULTS%"));
        check(storage.getSystemVariable("RESULT", 0) == 4,
              "STRLENFORMU %RESULTS% -> RESULTS 展开后长度 == 4");
        execOne(QStringLiteral("STRLENFORM %RESULTS%"));
        check(storage.getSystemVariable("RESULT", 0) == 4,
              "STRLENFORM %RESULTS% -> 语言编码字节数 == 4");

        // --- 角色变量 + 下标表达式（eraTW：SETBIT CFLAG:C_ID:口上実装状況, N）---
        // Seed the independent character-bit case after removing group 44 duplicates.
        storage.setCharaInt("CFLAG", 0, 5, 9);
        execOne(QStringLiteral("SETBIT CFLAG:0:5, 4"));
        check(storage.getCharaInt("CFLAG", 0, 5) == 25,
              "SETBIT CFLAG:0:5, 4 -> 25（角色变量 + 下标，位运算叠加）");
    }

    // C8: exercise preprocessing, load-time FORM reduction and '= execution.
    {
        ErbPreprocessor pp;
        pp.setMacroTable(ErbPreprocessor::collectMacroTable(QStringLiteral(
            "#DEFINE FIX_MACRO 42\n#DEFINE FIX_ADD(a,b) (a+b)\n"
            "#DEFINE FIX_TEXT \"x,(y)\"\n")));
        const QString source = QString::fromUtf8(R"ERB(@MAIN
#DIMS FIX_CURLY
#DIMS FIX_PERCENT
#DIMS FIX_ADD_RESULT
#DIMS FIX_NESTED
#DIMS FIX_LITERAL
#DIMS FIX_LITERAL_FORM
#DIMS FIX_LITERAL_SEGMENT
#DIMS FIX_CONDITIONAL
#DIMS FIX_QUOTED_BODY
FIX_CURLY '= @"{FIX_MACRO}"
FIX_PERCENT '= @"%FIX_MACRO%"
FIX_ADD_RESULT '= @"{FIX_ADD(1,2)}"
FIX_NESTED '= @"{FIX_ADD(FIX_MACRO,1)}"
FIX_LITERAL '= "FIX_MACRO"
FIX_LITERAL_FORM '= "a{FIX_MACRO}b"
FIX_LITERAL_SEGMENT '= @"FIX_MACRO {FIX_MACRO}"
FIX_CONDITIONAL '= \@ FIX_MACRO ? {FIX_MACRO} # %FIX_MACRO% \@
FIX_QUOTED_BODY '= @"%FIX_TEXT% {FIX_MACRO}"
CHECK = TOINT(FIX_CURLY) + TOINT(FIX_PERCENT) + TOINT(FIX_ADD_RESULT) + TOINT(FIX_NESTED)
RETURN
)ERB");
        QStringList warnings;
        const auto expanded = pp.process(source, &warnings, "c8.ERB");
        QStringList lines;
        for (int i = 0; i < expanded.size(); ++i) lines.append(expanded.textAt(i));
        VariableStorage vs;
        ProcessState ps;
        EraParseTable pt(&ps);
        ExpressionEvaluator ev;
        ExecutionEngine ex(&vs, nullptr);
        pt.setVariableStorage(&vs); pt.setExpressionEvaluator(&ev);
        ex.setParseTable(&pt); ex.setExpressionEvaluator(&ev);
        ScriptRunner run(&pt, &ex, &ps, &vs);
        run.setExpressionEvaluator(&ev);
        run.setStepLimit(1000);
        check(warnings.isEmpty(), "C8 preprocessing has no warnings");
        check(pt.loadScript("c8", pt.buildScriptAst("c8", lines, "c8.ERB")), "C8 FORM script loads");
        pt.markLoadComplete();
        check(pt.parseDiagnostics().all().isEmpty(), "C8 FORM macros reduce without diagnostics");
        pt.setEntryPoint("MAIN");
        check(run.runToCompletion() == ExecState::Halt, "C8 FORM assignment script completes");
        check(vs.getGlobalInt1DInCurrentFrame("CHECK", 0) == 130, "C8 FORM TOINT results 42 + 42 + 3 + 43");
        const QStringList names = {"FIX_CURLY", "FIX_PERCENT", "FIX_ADD_RESULT", "FIX_NESTED",
            "FIX_LITERAL", "FIX_LITERAL_FORM", "FIX_LITERAL_SEGMENT", "FIX_CONDITIONAL", "FIX_QUOTED_BODY"};
        const QStringList expected = {"42", "42", "3", "43", "FIX_MACRO", "a{FIX_MACRO}b",
            "FIX_MACRO 42", "42", "x,(y) 42"};
        vs.setPrivateScope(eravar::internName(scopeKeyOfFunction(pt.variableTable(), "MAIN")), names);
        for (int i = 0; i < names.size(); ++i)
            check(vs.getGlobalStr1DInCurrentFrame(names[i], 0) == expected[i], "C8 '= result: " + names[i]);
    }

    // =====================================================================
    // C# 字符串 '='：右侧为原始 FORM，裸变量名一律保留为文本。
    // 字符串引用使用 '= 或 %…%；整数插值使用 {…}。
    qDebug() << "\n9) 字符串 = 原始 FORM 与 '= 表达式引用";
    {
        VariableStorage vs;
        ProcessState ps;
        EraParseTable pt(&ps);
        ExecutionEngine ex(&vs, nullptr);
        ExpressionEvaluator ev;
        ex.setParseTable(&pt); ex.setExpressionEvaluator(&ev);
        pt.setVariableStorage(&vs); pt.setExpressionEvaluator(&ev);
        ScriptRunner run(&pt, &ex, &ps, &vs);
        run.setExpressionEvaluator(&ev);
        run.setStepLimit(10000);
        const QStringList program = {
            QStringLiteral("@MAIN"),
            QStringLiteral("#DIM CONST 斜角的竹林 = 430"),   // 与地点名字符串同名的整数常量
            QStringLiteral("#DIMS OUT_LIT"),
            QStringLiteral("#DIMS OUT_SYS"),
            QStringLiteral("#DIMS OUT_REF"),
            QStringLiteral("#DIMS SRC_STR"),
            QStringLiteral("#DIMS OUT_EXPR"),
            QStringLiteral("#DIMS OUT_FORM"),
            QStringLiteral("#DIMS OUT_INDEX"),
            QStringLiteral("#DIMS OUT_CALL"),
            QStringLiteral("SRC_STR '= \"值\""),
            QStringLiteral("OUT_LIT = 斜角的竹林"),          // 整数常量名 -> 字面量
            QStringLiteral("OUT_SYS = FLAG"),                // 整数系统变量名 -> 字面量
            QStringLiteral("OUT_REF = SRC_STR"),             // 字符串变量名 -> 字面量
            QStringLiteral("OUT_EXPR '= SRC_STR"),           // 字符串表达式引用
            QStringLiteral("OUT_FORM = %SRC_STR%"),          // FORM 字符串插值
            QStringLiteral("OUT_INDEX = SRC_STR:0"),         // 下标引用形态也是字面量
            QStringLiteral("OUT_CALL = GETDOINGFUNCTION()"), // 函数调用形态也是字面量
            QStringLiteral("RETURN")
        };
        // 脚本级构建（唯一入口）：#DIMS OUT_* 在构建期可见 —— 「= 的右值是 FORM、
        // '= 的右值是表达式」在这一步定死（收尾不再按最终变量表补一次）。
        check(pt.loadScript("strap", pt.buildScriptAst("strap", program, "s.ERB")),
              "load string-assignment script");
        pt.markLoadComplete();
        pt.setEntryPoint("MAIN");
        check(run.runToCompletion() == ExecState::Halt, "string-assignment script completes");
        vs.setPrivateScope(eravar::internName(scopeKeyOfFunction(pt.variableTable(), QStringLiteral("MAIN"))),
                           {QStringLiteral("OUT_LIT"), QStringLiteral("OUT_SYS"),
                            QStringLiteral("OUT_REF"), QStringLiteral("SRC_STR"),
                            QStringLiteral("OUT_EXPR"), QStringLiteral("OUT_FORM"),
                            QStringLiteral("OUT_INDEX"), QStringLiteral("OUT_CALL")});
        check(vs.getGlobalStr1DInCurrentFrame(QStringLiteral("OUT_LIT"), 0) == QStringLiteral("斜角的竹林"),
              "OUT_LIT = 斜角的竹林（整数常量名）-> 字面量，而非常量值 430");
        check(vs.getGlobalStr1DInCurrentFrame(QStringLiteral("OUT_SYS"), 0) == QStringLiteral("FLAG"),
              "OUT_SYS = FLAG（整数系统变量名）-> 字面量 \"FLAG\"");
        check(vs.getGlobalStr1DInCurrentFrame(QStringLiteral("OUT_REF"), 0) == QStringLiteral("SRC_STR"),
              "OUT_REF = SRC_STR -> 字面量变量名");
        check(vs.getGlobalStr1DInCurrentFrame(QStringLiteral("OUT_EXPR"), 0) == QStringLiteral("值"),
              "OUT_EXPR '= SRC_STR -> 字符串变量的值");
        check(vs.getGlobalStr1DInCurrentFrame(QStringLiteral("OUT_FORM"), 0) == QStringLiteral("值"),
              "OUT_FORM = %SRC_STR% -> FORM 字符串插值");
        check(vs.getGlobalStr1DInCurrentFrame(QStringLiteral("OUT_INDEX"), 0) == QStringLiteral("SRC_STR:0"),
              "= 不求值裸字符串下标引用");
        check(vs.getGlobalStr1DInCurrentFrame(QStringLiteral("OUT_CALL"), 0) == QStringLiteral("GETDOINGFUNCTION()"),
              "= 不求值裸函数调用");
    }

    // =====================================================================
    // 原始 FORM 中的双引号和 @ 均是普通文本；'= 才按表达式剥除定界符。
    qDebug() << "\n10) 字符串 = 保留引号、严格插值类型与参数 gate";
    {
        VariableStorage vs;
        ProcessState ps;
        EraParseTable pt(&ps);
        ExecutionEngine ex(&vs, nullptr);
        ExpressionEvaluator ev;
        ex.setParseTable(&pt);
        ex.setExpressionEvaluator(&ev);
        pt.setVariableStorage(&vs);
        pt.setExpressionEvaluator(&ev);
        ScriptRunner run(&pt, &ex, &ps, &vs);
        run.setExpressionEvaluator(&ev);
        run.setStepLimit(10000);
        const QStringList program = {
            QStringLiteral("@MAIN"),
            QStringLiteral("#DIM FIX_N"),
            QStringLiteral("#DIMS FIX_Q"),
            QStringLiteral("#DIMS FIX_F"),
            QStringLiteral("#DIMS FIX_B"),
            QStringLiteral("#DIMS FIX_E"),
            QStringLiteral("#DIMS QE"),
            QStringLiteral("#DIMS FE"),
            QStringLiteral("#DIMS B2"),
            QStringLiteral("#DIMS B3"),
            QStringLiteral("FIX_N = 7"),
            QStringLiteral("FIX_Q = \"quote\""),          // 字符串字面量 -> quote
            QStringLiteral("FIX_F = @\"lit_{FIX_N}\""),        // 格式化字符串字面量 -> lit_7
            QStringLiteral("FIX_B = bare_{FIX_N}"),            // 裸格式化串 -> bare_7
            QStringLiteral("FIX_E = @\"[PN:{FIX_N}]\""),       // eraTW 精灵名样式 -> [PN:7]
            QStringLiteral("QE '= \"quote\""),
            QStringLiteral("FE '= @\"lit_{FIX_N}\""),
            // `%…%` 走 C# FormatPercent -> GetStrValue（Int 合法）；
            // `{…}` 走 FormatCurlyBrace -> GetIntValue，C# 装载期不做类型检查
            // （CheckArgumentType 抛 ExeEE），Str 要到运行期才报错。本移植对
            // `{str}` 装载期即接受并按文本输出，因此这两行都是**合法**赋值。
            QStringLiteral("B2 = %FIX_N%"),
            QStringLiteral("B3 = {QE}"),
            QStringLiteral("RETURN")
        };
        check(pt.loadScript("qstr", pt.buildScriptAst("qstr", program, "s.ERB")),
              "load quoted string-assignment script");
        pt.markLoadComplete();
        pt.setEntryPoint("MAIN");
        check(run.runToCompletion() == ExecState::Halt, "quoted string-assignment script completes");
        vs.setPrivateScope(eravar::internName(scopeKeyOfFunction(pt.variableTable(), QStringLiteral("MAIN"))),
                           {QStringLiteral("FIX_Q"), QStringLiteral("FIX_F"), QStringLiteral("FIX_B"),
                            QStringLiteral("FIX_E"), QStringLiteral("QE"), QStringLiteral("FE"),
                            QStringLiteral("B2"), QStringLiteral("B3")});
        check(vs.getGlobalStr1DInCurrentFrame(QStringLiteral("FIX_Q"), 0) == QStringLiteral("\"quote\""),
              "FIX_Q = \"quote\" -> 保留双引号");
        check(vs.getGlobalStr1DInCurrentFrame(QStringLiteral("FIX_F"), 0) == QStringLiteral("@\"lit_7\""),
              "FIX_F = @\"lit_{FIX_N}\" -> 保留 @ 与双引号，并插值");
        check(vs.getGlobalStr1DInCurrentFrame(QStringLiteral("FIX_B"), 0) == QStringLiteral("bare_7"),
              "FIX_B = bare_{FIX_N} -> 整数插值");
        check(vs.getGlobalStr1DInCurrentFrame(QStringLiteral("FIX_E"), 0) == QStringLiteral("@\"[PN:7]\""),
              "FIX_E = @\"[PN:{FIX_N}]\" -> 保留原始 FORM 定界文本");
        check(vs.getGlobalStr1DInCurrentFrame(QStringLiteral("QE"), 0) == QStringLiteral("quote"),
              "QE '= \"quote\" -> 字符串表达式去引号");
        check(vs.getGlobalStr1DInCurrentFrame(QStringLiteral("FE"), 0) == QStringLiteral("lit_7"),
              "FE '= @\"lit_{FIX_N}\" -> 格式化字符串表达式");
        check(vs.getGlobalStr1DInCurrentFrame(QStringLiteral("B2"), 0) == QStringLiteral("7"),
              "FIX_B = %FIX_N% -> 7（%int% 合法：C# GetStrValue）");
        check(vs.getGlobalStr1DInCurrentFrame(QStringLiteral("B3"), 0) == QStringLiteral("quote"),
              "FIX_B = {QE} -> quote（{str} 装载期合法）");

        const AstResolver resolve = [&pt](const QString& text) { return compileFixture(pt, text); };
        const QStringList invalidForms = {
            "FIX_B = %QE", "FIX_B = {FIX_N", "FIX_B = % %", "FIX_B = {}"
        };
        for (const auto& source : invalidForms) {
            vs.setGlobalStr1DInCurrentFrame("FIX_B", 0, "unchanged");
            auto line = AstBuilder::build(source, {}, resolve);
            line.ownerFunction = "MAIN";
            check(!ex.executeInstruction(line), "非法 FORM 拒绝：" + source);
            check(vs.getGlobalStr1DInCurrentFrame("FIX_B", 0) == "unchanged", "非法 FORM 不写入：" + source);
        }
        auto blocked = AstBuilder::build("FIX_B = valid_{FIX_N}", {}, resolve);
        blocked.ownerFunction = "MAIN";
        blocked.argument.typeOk = false;
        blocked.argument.typeError = "assignment validation failed";
        vs.setGlobalStr1DInCurrentFrame("FIX_B", 0, "unchanged");
        check(!ex.executeInstruction(blocked), "typeOk=false 的字符串 = 必须拒绝");
        check(vs.getGlobalStr1DInCurrentFrame("FIX_B", 0) == "unchanged", "参数 gate 拒绝时不写入");
    }

    // 8) eraMegaten 解析回归（本次修复；原报 705 条「Expected #」+ 19 条「未识别的指令」）
    qDebug() << "\n8) eraMegaten 解析回归（'= 空格 LHS / 全角空格断词 / 括号内 == 的自增）";
    {
        const AstResolver resolveOne = [&table](const QString& e) { return compileFixture(table, e); };

        // (a) '= 的 LHS 允许含空格：`LOCALS:(LOCAL + 1) '= …` 此前整行被丢弃
        const LogicalLine s1 = AstBuilder::build(
            QStringLiteral("LOCALS:(LOCAL + 1) '= \" \" * 8 + \"x\""), {}, resolveOne);
        check(s1.functionName == QLatin1String("'="),
              "LOCALS:(LOCAL + 1) '= … 解析为 '= 赋值（LHS 含空格）");
        check(s1.arguments.size() == 2
                  && s1.arguments.at(0).raw.trimmed() == QStringLiteral("LOCALS:(LOCAL + 1)"),
              "LHS 原样保留（含表达式下标）");
        const LogicalLine s1b = AstBuilder::build(
            QStringLiteral("CSTR:ARG:(29 + RESULT) '= RESULTS"), {}, resolveOne);
        check(s1b.functionName == QLatin1String("'="),
              "CSTR:ARG:(29 + RESULT) '= RESULTS 解析为 '= 赋值");

        // (b) 全角空格 U+3000 断词：`IF　絶頂変動値:…` 此前把指令名吞成 "IF　絶頂変動値"
        const LogicalLine s2 = AstBuilder::build(
            QStringLiteral("IF\u3000絶頂変動値:0:(LOCAL+1)"), {}, resolveOne);
        check(s2.functionName == QLatin1String("IF"),
              "IF<U+3000>… 按 IF 指令解析（全角空格断词）");
        check(s2.condition != nullptr, "IF 的条件表达式已归约");

        // (c) 后缀自增：括号内的 == 不应否掉整条语句
        const LogicalLine s3 = AstBuilder::build(
            QStringLiteral("LOCAL:(CFLAG:(FLAG:LOCALS):ゲスト加入フラグ == 0)++"), {}, resolveOne);
        check(s3.functionName == QLatin1String("++"),
              "LOCAL:(… == 0)++ 仍是自增语句（== 在括号内）");
        // 负向：顶层 == 的 `IF A == B++` 不是自增语句
        const LogicalLine s4 = AstBuilder::build(QStringLiteral("IF A == B++"), {}, resolveOne);
        check(s4.functionName != QLatin1String("++"), "IF A == B++ 不是自增语句");

        // (d) 赋值右值走**静默** resolver（临时解析不刷语法错误；AST 与原来一致）
        bool loudCalled = false, quietCalled = false;
        const AstResolver loudR = [&](const QString&) -> QSharedPointer<ExpressionNode> {
            loudCalled = true; return {};
        };
        const AstResolver quietR = [&](const QString&) -> QSharedPointer<ExpressionNode> {
            quietCalled = true; return {};
        };
        const LogicalLine s5 = AstBuilder::build(
            QStringLiteral("CSTR:ARG:(29 + RESULT) '= RESULTS"), {}, loudR, quietR);
        check(s5.functionName == QLatin1String("'=") && quietCalled && !loudCalled,
              "赋值右值走静默 resolver（loud 未被调用）");
        // 负向：非赋值行（如 IF 的条件）仍走 loud resolver
        loudCalled = quietCalled = false;
        AstBuilder::build(QStringLiteral("IF A == B"), {}, loudR, quietR);
        check(loudCalled && !quietCalled, "非赋值行（IF 条件）仍走 loud resolver");
    }

    // C# rejects numeric RHS terms before evaluating any item in a string assignment.
    for (const QString& assignment : QStringList{
             QStringLiteral("RESULTS:0 '= FLAG:0++"),
             QStringLiteral("RESULTS:0 '= TOSTR(FLAG:0++), 42")}) {
        ProcessState ps;
        EraParseTable pt(&ps);
        VariableStorage vs;
        ExpressionEvaluator ev;
        ExecutionEngine ex(&vs);
        ex.setParseTable(&pt); ex.setExpressionEvaluator(&ev);
        pt.setVariableStorage(&vs); pt.setExpressionEvaluator(&ev);
        ScriptRunner run(&pt, &ex, &ps, &vs);
        run.setExpressionEvaluator(&ev);
        QStringList errors;
        QObject::connect(&run, &ScriptRunner::errorOccurred,
                         [&errors](const QString& message) { errors.append(message); });
        check(pt.loadScript("string-rhs-error", pt.buildScriptAst("string-rhs-error", {
                  "@MAIN", R"ERB(RESULTS:0 '= "original")ERB", assignment, "FLAG:1 = 99", "RETURN"}, "rhs.ERB")),
              "load numeric RHS error script");
        pt.markLoadComplete();
        pt.setEntryPoint("MAIN");
        check(run.runToCompletion() == ExecState::Error, assignment + " halts script");
        check(errors.size() == 1 && errors.first().contains(QStringLiteral("不能把数值赋给字符串变量")),
              "numeric RHS reports the C# diagnostic exactly once");
        check(vs.getStringSlot(QStringLiteral("RESULTS"), {0}, eravar::kGlobalScope).text == "original"
                  && vs.getSystemVariable("FLAG", 0) == 0 && vs.getSystemVariable("FLAG", 1) == 0,
              "invalid string assignment preserves the destination and skips RHS side effects and the next line");
    }

    // SAVEDATA must reject an evaluated LF before touching the existing save.
    {
        QTemporaryDir savedir;
        ProcessState ps;
        EraParseTable pt(&ps);
        VariableStorage vs;
        vs.initialize(10, 10);
        ExpressionEvaluator ev;
        ExecutionEngine ex(&vs);
        ex.setParseTable(&pt); ex.setExpressionEvaluator(&ev);
        pt.setVariableStorage(&vs); pt.setExpressionEvaluator(&ev);
        ScriptRunner run(&pt, &ex, &ps, &vs);
        run.setExpressionEvaluator(&ev);
        QStringList errors;
        QObject::connect(&run, &ScriptRunner::errorOccurred,
                         [&errors](const QString& message) { errors.append(message); });
        check(savedir.isValid(), "temporary save directory is valid");
        if (savedir.isValid()) {
            ex.setGameDataDir(savedir.path());
            check(pt.loadScript("save-lf-error", pt.buildScriptAst("save-lf-error", {
                      "@MAIN", R"ERB(SAVEDATA 3, "original")ERB",
                      R"ERB(SAVEDATA 3, "bad" + "\nline")ERB", "FLAG:0 = 99", "RETURN"}, "save.ERB")),
                  "load SAVEDATA LF error script");
            pt.markLoadComplete();
            pt.setEntryPoint("MAIN");
            check(run.runToCompletion() == ExecState::Error, "SAVEDATA LF halts script");
            check(errors.size() == 1 && errors.first().contains(QStringLiteral("SAVEDATA 的存档文本中包含换行符")),
                  "SAVEDATA LF reports the C# diagnostic exactly once");
            QFile savedFile(savedir.filePath("sav/save03.sav"));
            EraBinaryData::Document header;
            check(savedFile.open(QIODevice::ReadOnly)
                      && EraBinaryData::decodeNormalHeader(savedFile.readAll(), header)
                      && header.description == "original"
                      && vs.getSystemStr("SAVEDATA_TEXT", 0) == "original"
                      && vs.getSystemVariable("FLAG", 0) == 0,
                  "SAVEDATA LF leaves the original file and save text intact and skips the next line");
        }
    }

    // Math errors must reach the script host and halt before the next instruction.
    {
        ProcessState ps;
        EraParseTable pt(&ps);
        VariableStorage vs;
        ExpressionEvaluator ev;
        ExecutionEngine ex(&vs, nullptr);
        ex.setParseTable(&pt); ex.setExpressionEvaluator(&ev);
        pt.setVariableStorage(&vs); pt.setExpressionEvaluator(&ev);
        ScriptRunner run(&pt, &ex, &ps, &vs);
        run.setExpressionEvaluator(&ev);
        run.setExpressionEvaluator(&ev); // Reconfiguration must not duplicate diagnostics.
        QStringList errors;
        QObject::connect(&run, &ScriptRunner::errorOccurred,
                         [&errors](const QString& message) { errors.append(message); });
        check(pt.loadScript("math-error", buildLines(pt, {
            "@MAIN", "RESULT = LOG(0)", "FLAG:0 = 99", "RETURN"})), "load math error script");
        pt.markLoadComplete();
        pt.setEntryPoint("MAIN");
        check(run.runToCompletion() == ExecState::Error, "math error halts script");
        check(errors.size() == 1 && errors.first().contains("0或0以下的值"),
              "math error reaches host exactly once with C# diagnostic");
        check(vs.getSystemVariable("FLAG", 0) == 0, "math error skips subsequent instructions");
    }

    // 10) eraMegaten 解析告警清零（第二批）——共同验收面 = parseWarningCount()==0
    qDebug() << "\n10) 解析告警清零（@\"%…%\" 跨度 / DEBUGPRINT 族 / VARSIZE 变量名 / 前缀 ++）";
    {
        ProcessState ps;
        EraParseTable pt(&ps);
        VariableStorage vs;
        ExecutionEngine ex(&vs, nullptr);
        ExpressionEvaluator ev;
        ex.setParseTable(&pt); ex.setExpressionEvaluator(&ev);
        pt.setVariableStorage(&vs); pt.setExpressionEvaluator(&ev);
        ScriptRunner run(&pt, &ex, &ps, &vs);
        run.setExpressionEvaluator(&ev);
        run.setStepLimit(10000);

        // (a) 只验解析：SIF 条件里 @"…%"expr, width, align"…"（内层引号 + 逗号参数）
        const QStringList scriptA = {
            QStringLiteral("@COND_ONLY"),
            QStringLiteral("SIF ARGS == @\"%\"\uFF37\uFF21\uFF29\uFF34\", ACTOR_LENS, LEFT%\""),
            QStringLiteral("\tRETURN 0"),
            QStringLiteral("RETURN")
        };
        // (b) DEBUGPRINT 族实参是文本；(c) VARSIZE 取标识符名；(d) 前缀自增
        // C# UserDefinedVariable.cs: GLOBAL is a declaration modifier; SHARED is not.
        // Keep the observed size outside RESULT, which RETURN overwrites.
        const QStringList program = {
            QStringLiteral("@MAIN"),
            QStringLiteral("#DIM GLOBAL ARR_V, 4"),
            QStringLiteral("#DIM GLOBAL SIZE_IDENT"),
            QStringLiteral("#DIM GLOBAL RESULT2"),
            QStringLiteral("DEBUGPRINTL 米吉多拉翁モードon(咬緊牙關フラグ)"),
            QStringLiteral("DEBUGPRINTFORML {1 + 2}"),
            QStringLiteral("ARR_V:0 = 7"),            // 元素值 7：若被当成值求值就会拿到 7
            QStringLiteral("SIZE_IDENT = VARSIZE(ARR_V)"),   // 标识符形态（eraMegaten 用法）
            QStringLiteral("RESULT2 = VARSIZE(\"ARR_V\")"), // 字符串形态
            QStringLiteral("++ARR_V"),
            QStringLiteral("RETURN")
        };
        check(pt.loadScript("warnA", buildLines(pt, scriptA)), "load SIF '@\"%…%\"' script");
        check(pt.loadScript("warnB", buildLines(pt, program)), "load DEBUGPRINT/VARSIZE/prefix script");
        pt.markLoadComplete();
        check(pt.parseWarningCount() == 0,
              QStringLiteral("解析告警为 0（实得 %1）").arg(pt.parseWarningCount()));
        for (const QString& w : pt.parseWarnings()) qDebug().noquote() << "      warn:" << w;
        pt.setEntryPoint("MAIN");
        check(run.runToCompletion() == ExecState::Halt, "warning-regression script completes");
        const qint64 vsIdent = vs.getGlobalInt1DInCurrentFrame(QStringLiteral("SIZE_IDENT"), 0);
        const qint64 vsStr   = vs.getGlobalInt1DInCurrentFrame(QStringLiteral("RESULT2"), 0);
        check(vsIdent == 4 && vsStr == 4,
              QStringLiteral("VARSIZE array identity/string expected 4/4, observed %1/%2").arg(vsIdent).arg(vsStr));
    }

    {
        ProcessState ps;
        EraParseTable pt(&ps);
        VariableStorage vs;
        ExpressionEvaluator ev;
        ExecutionEngine ex(&vs);
        pt.setVariableStorage(&vs); pt.setExpressionEvaluator(&ev);
        ex.setParseTable(&pt); ex.setExpressionEvaluator(&ev);
        const QStringList program{"@SIZE_TEST", "#DIMS REF ARG_COM, 0, 0", "#DIMS DECLARED_COM, 5, 7",
                                  // 目标数组必须有**声明**：VARSIZE(REF) 跟的是目标的形状，
                                  // 而形状只来自装载期事实（声明 -> VariableSize）。旧夹具
                                  // 让目标 ACTUAL_COM 完全未声明、靠「写到 [2][3] 长出来的
                                  // 外接几何」当形状 —— 那条来源已删除（它让 VARSIZE 依赖
                                  // 执行历史），见 test_array_shape 第 6 节。
                                  "#DIMS GLOBAL ACTUAL_COM, 3, 4",
                                  "#DIM CHARADATA SIZE_CHARA, 2, 3",
                                  "VARSIZE ARG_COM", "RETURN"};
        pt.loadScript("varsize_ref", buildLines(pt, program)); pt.markLoadComplete();
        check(pt.parseWarningCount() == 0, "VARSIZE multidimensional REF array needs no indices");
        vs.setGlobalStr2DInCurrentFrame("ACTUAL_COM", 2, 3, "x");
        vs.setReference("ARG_COM", "ACTUAL_COM");
        const AstResolver resolve = [&](const QString& text) { return compileFixture(pt, text); };
        ex.executeInstruction(AstBuilder::build("VARSIZE ARG_COM", {}, resolve));
        check(vs.getSystemVariable("RESULT", 0) == 3 && vs.getSystemVariable("RESULT", 1) == 4,
              "VARSIZE REF resolves target declaration and writes all dimension lengths");
        vs.setLocalInt(0, 8);
        ex.executeInstruction(AstBuilder::build("VARSIZE ARG_COM:(LOCAL++):999", {}, resolve));
        check(vs.getLocalInt(0) == 8 && vs.getSystemVariable("RESULT", 1) == 4,
              "VARSIZE ignores supplied index values and side effects");
        pt.setPosition("varsize_ref", 3);
        ex.executeInstruction(AstBuilder::build("VARSIZE DECLARED_COM", {}, resolve));
        check(vs.getSystemVariable("RESULT", 0) == 5 && vs.getSystemVariable("RESULT", 1) == 7,
              "VARSIZE uses declared dimensions before array elements are written");
        ex.executeInstruction(AstBuilder::build("VARSIZE SIZE_CHARA", {}, resolve));
        check(vs.getSystemVariable("RESULT", 0) == 2 && vs.getSystemVariable("RESULT", 1) == 3,
              "VARSIZE statement accepts declared CHARADATA dimensions");
        // C# Creator.Method.cs:2365-2382: REF 未声明目标必须报非变量名错误，
        // 与「有没有人先写过」无关 —— 形状不再回答容器边界。
        vs.setSystemVariable(QStringLiteral("RESULT"), 0, 7);
        vs.setSystemVariable(QStringLiteral("RESULT"), 1, 7);
        vs.setGlobalStr2DInCurrentFrame("RUNTIME_COM", 2, 3, "y");
        check(vs.shapeOf(QStringLiteral("RUNTIME_COM"), eravar::kGlobalScope).isEmpty(),
              "runtime-only 2D target: 写入后 shapeOf 仍为空");
        vs.setReference("ARG_COM", "RUNTIME_COM");
        QStringList sizeErrors;
        QObject::connect(&ex, &ExecutionEngine::errorOccurred,
                         [&](const QString& error) { sizeErrors.append(error); });
        const bool sizeAccepted = ex.executeInstruction(AstBuilder::build("VARSIZE ARG_COM", {}, resolve));
        check(!sizeAccepted && sizeErrors.size() == 1
                  && sizeErrors.first().contains("不是变量名")
                  && sizeErrors.first().contains("RUNTIME_COM"),
              "VARSIZE REF -> unknown target reports not a variable name");
        check(vs.getSystemVariable("RESULT", 0) == 7 && vs.getSystemVariable("RESULT", 1) == 7,
              "VARSIZE REF -> 无声明目标：越界写长出来的边界不写进 RESULT");
        bool lengthsRejected = false;
        try { (void)vs.arrayLengths("ARG_COM", pt.executionScopeId()); }
        catch (const std::runtime_error& error) {
            lengthsRejected = QString::fromUtf8(error.what()).contains("不是变量名");
        }
        check(lengthsRejected, "arrayLengths validates REF target identity too");
        ScriptRunner sizeRunner(&pt, &ex, &ps, &vs);
        sizeRunner.setExpressionEvaluator(&ev);
        pt.setEntryPoint("SIZE_TEST");
        check(sizeRunner.runToCompletion() == ExecState::Error,
              "VARSIZE unknown REF target stops the production runner");
        check(vs.getSystemVariable("RESULT", 0) == 7 && vs.getSystemVariable("RESULT", 1) == 7,
              "runner failure preserves RESULT");
        auto array = QSharedPointer<VariableNode>::create("ARG_COM", OperandType::Str);
        array->dimension = 2;
        check(!validateExpression(*array).isEmpty(), "ordinary multidimensional element read still requires indices");
    }

    // C# AnalyzePrintV apostrophe ends at comma, not a matching quote.
    {
        EraParseTable pt(&state);
        const AstResolver resolve = [&pt](const QString& e) { return pt.expressionAst(e); };
        ExpressionEvaluator ev;
        auto render = [&](const QString& source) {
            const auto line = AstBuilder::build(source, ScriptPosition("printv.ERB", 1, 1), resolve);
            QString result;
            for (const auto& arg : line.arguments)
                result += arg.isString ? arg.raw : (arg.ast ? stringText(ev.evaluate(*arg.ast, &storage)) : "<missing>");
            return result;
        };
        storage.setGlobalInt1DInCurrentFrame("PRINTV_A", 0, 2);
        const auto printvLine = AstBuilder::build("PRINTV 'LV,PRINTV_A,'(,PRINTV_A * 4,')",
                                                   ScriptPosition("printv.ERB", 1, 1), resolve);
        check(printvLine.arguments.size() == 5, "PRINTV splits legacy label into five arguments");
        check(render("PRINTV 'LV,PRINTV_A,'(,PRINTV_A * 4,')") == "LV2(8)",
              "PRINTV preserves label and literal parentheses");
        check(render("PRINTVL '(,1,')") == "(1)", "PRINTVL legacy literal parentheses");
        check(render("PRINTV 'hello") == "hello", "PRINTV apostrophe needs no closing quote");
        check(render("PRINTV 'hello' world") == "hello' world", "PRINTV extra apostrophe is literal");
        check(render("PRINTV 'a\\,b,MAX(2, 3),')") == "a,b3)", "PRINTV escaped comma and nested function arguments");
        check(render("PRINTV '{A}%A%") == "{A}%A%", "PRINTV apostrophe text does not expand FORM");
    }

    // 12) 变量分词的访问描述符（装载期静态解析 -> 运行期直取）
    //     这是「运行期名字解析搬到装载期」的行为锁：kind/键错了会直接造成
    //     读写槽位错位（头文件全局曾被误判成复合键、系统名 COUNT 曾被私有声明
    //     遮蔽、字符串曾丢 markup —— 全部是本节要锁住的回归面）。
    qDebug() << "\n12) 变量分词的访问描述符";
    {
        check(table.beginIncrementalLoad(), "增量装载 va.ERH/va.ERB 前 beginIncrementalLoad");
        table.loadScript("va.ERH",
                         buildLines(table, {"#DIM VA_HDR2, 3, 4", "#DIMS VA_HDRS, 3"}), true);
        table.loadScript("va.ERB", buildLines(table, {
            "; 顶层注释（函数外：ownerFunction 为空）",   // 0
            "@VAFN(VAP1)",                             // 1
            "#DIM VAP1",                               // 2
            "#DIM VAPRIV, 5",                          // 3
            "#DIMS VASPRIV, 2",                        // 4
            "#DIM VAPRIV2, 2, 2",                      // 5 函数私有 2 维（维数守卫用）
            "RETURN",                                   // 6
        }));
        table.markLoadComplete();
        // 定型后的 expressionAst 按「当前 PC 行的 ownerFunction」取作用域 ——
        // 把 PC 指到目标函数体内/函数外来模拟行归属。
        // runtimeVariableReference：收尾后允许解析的入口（GETVAR/SETVAR 同款），
        // 作用域 = 当前 PC 行的 ownerFunction —— 把 PC 指到目标函数内/外来模拟行归属。
        // runtimeVariableReference 每次**新解析**一棵 AST（返回 QSharedPointer）。
        // 指针必须由调用方续命 —— 不能返回指向局部 QSharedPointer 的裸指针
        //（旧写法是悬垂读，靠分配器运气通过）。
        QList<QSharedPointer<ExpressionNode>> keptAsts;
        const auto accessOf = [&table, &keptAsts](const QString& expr,
                                                 int pcLine) -> const VariableNode* {
            table.setPosition(QStringLiteral("va.ERB"), pcLine, false);
            const auto ast = table.runtimeVariableReference(expr);
            if (!ast || ast->kind() != NodeKind::Variable) return nullptr;
            keptAsts.append(ast);
            return static_cast<const VariableNode*>(ast.data());
        };
        // 私有键 = makePrivateStorageKey(段身份文本, 名字)：唯一构造点，
        // 期望值不再手写 "VAFN\x1f..." 这份第二副本。
        const QString vafnScope = table.segmentKeyOfLabel(QStringLiteral("va.ERB"),
                                                        QStringLiteral("VAFN"));
        const auto* priv = accessOf("VAPRIV:1", 3);
        check(priv && priv->accessKind == VariableNode::AccessKind::GlobalInt1
                  && priv->accessKey.debugKeyText()
                         == eravar::makePrivateStorageKey(vafnScope, QStringLiteral("VAPRIV")),
              "函数私有 int 数组 -> GlobalInt1 + 复合键");
        const auto* privs = accessOf("VASPRIV:0", 3);
        check(privs && privs->accessKind == VariableNode::AccessKind::GlobalStr1
                  && privs->accessKey.debugKeyText()
                         == eravar::makePrivateStorageKey(vafnScope, QStringLiteral("VASPRIV")),
              "函数私有 str 数组 -> GlobalStr1 + 复合键");
        const auto* hdr2 = accessOf("VA_HDR2:1:2", 0);
        check(hdr2 && hdr2->accessKind == VariableNode::AccessKind::GlobalInt2
                  && hdr2->accessKey.debugKeyText() == QStringLiteral("VA_HDR2"),
              "头文件级 #DIM 2 维 -> GlobalInt2 + 裸键（不进作用域映射）");
        const auto* param = accessOf("VAP1", 3);
        check(param && param->accessKind == VariableNode::AccessKind::Param,
              "形参名 -> Param（值绑定/别名/REF 仍是运行期语义，但类别已定型）");
        const auto* sys = accessOf("COUNT", 0);
        check(sys && sys->accessKind == VariableNode::AccessKind::System,
              "系统槽名 COUNT -> System（旧路 hasSystemVariable 优先，私有声明遮蔽不了）");
        const auto* local = accessOf("LOCAL:3", 0);
        check(local && local->accessKind == VariableNode::AccessKind::LocalSlot,
              "LOCAL -> LocalSlot（槽位直取）");
        const auto* undecl = accessOf("VA_UNDEF:0", 0);
        check(undecl && undecl->accessKind == VariableNode::AccessKind::GlobalInt1
                  && undecl->accessKey.debugKeyText() == QStringLiteral("VA_UNDEF"),
              "未声明名 -> GlobalInt1 + 裸键（与运行期裸槽一致）");
        const auto* priv2 = accessOf("VAPRIV2:1:0", 5);
        check(priv2 && priv2->accessKind == VariableNode::AccessKind::GlobalInt2
                  && priv2->accessKey.debugKeyText()
                         == eravar::makePrivateStorageKey(vafnScope, QStringLiteral("VAPRIV2")),
              "函数私有 2 维数组 -> GlobalInt2 + 复合键");

        // 维数守卫（第七轮，镜像旧路）：旧路只对**非重映射名**（裸键 = 全局声明/
        // 未声明/槽位）在「下标个数 != 声明维数」时 throw；私有名经重映射
        // （aliased）恒跳过该检查、按 1 维宽松读。快路径据此分键：
        //   · 裸键维数不符 -> 回退完整解析（旧路行为，含其 throw）
        //   · 复合键（私有名）保持宽松（旧路本就宽松）
        // evaluate() 入口先跑 validateExpression 会把整棵树拦下，测不到守卫；
        // 真正可达的旁路是 resolveIndices -> resolveIndex -> evaluateNode
        //（不带预检；FOR/NEXT 计数器、GETVAR 的下标求值都走它）。
        // 守卫前：`X:(2D_NAME:1)` 的内层名被快路径按 1 维静默读成 0；
        // 守卫后：回退旧路 -> throw「下标维数错误」与分词前一致。
        ExpressionEvaluator evaluator;   // 局部求值器：只测 evaluateVariable 语义
        const auto indexThrows = [&table, &storage, &evaluator](const QString& expr,
                                                                int pcLine) {
            table.setPosition(QStringLiteral("va.ERB"), pcLine, false);
            const auto ast = table.runtimeVariableReference(expr);
            try {
                const QList<int> ignored =
                    evaluator.resolveIndices(*static_cast<const VariableNode*>(ast.data()),
                                             &storage, nullptr);
                Q_UNUSED(ignored);
                return false;
            } catch (const std::exception&) {
                return true;
            }
        };
        check(indexThrows(QStringLiteral("ZZZ:(VA_HDR2:1)"), 0),
              "裸键 2 维名只给 1 个下标（下标表达式内）-> 回退旧路 throw（分词前行为）");
        check(indexThrows(QStringLiteral("ZZZ:(LOCAL:0:1)"), 0),
              "槽位名给 2 个下标（下标表达式内）-> 回退旧路 throw（分词前行为）");
        check(indexThrows(QStringLiteral("ZZZ:(VA_UNDEF:0:1)"), 0),
              "未声明 1 维名给 2 个下标（下标表达式内）-> 回退旧路 throw（分词前行为）");
        storage.setPrivateScope(eravar::internName(scopeKeyOfFunction(table.variableTable(), QStringLiteral("VAFN"))),
                                {"VAPRIV", "VASPRIV", "VAPRIV2"});
        {
            table.setPosition(QStringLiteral("va.ERB"), 5, false);
            const auto ast = table.runtimeVariableReference(
                QStringLiteral("ZZZ:(VAPRIV2:1)"));
            bool threw = false;
            QList<int> resolved;
            try {
                resolved = evaluator.resolveIndices(*static_cast<const VariableNode*>(ast.data()),
                                                    &storage, nullptr);
            } catch (const std::exception&) {
                threw = true;
            }
            check(!threw && resolved == QList<int>{0},
                  "私有 2 维名只给 1 个下标 -> 宽松 1 维读（旧路 aliased 跳过 throw，快路径保持）");
        }
        // 还原共享存储的作用域状态，不影响后续小节
        storage.setPrivateScope(eravar::internName(scopeKeyOfFunction(table.variableTable(), QStringLiteral("MAIN"))), {"BAG"});
    }

    // 11) DEBUGPRINT 族：**实参形态**与 PRINT 族同规则（按后缀走 Literal/FormStr/
    //     StrExpression），但**执行路径不同** —— 它写调试日志、不进游戏画面。
    //     若 isPrintFamily 把它也算进去，执行链会先命中 handlePrintInstruction，
    //     把游戏的调试文本刷进控制台（eraTW 实测一屏 1458 行 / 10680 行输出里
    //     5541 行 VARSET + 1458 行 DEBUGPRINT）。
    qDebug() << "\n11) DEBUGPRINT 族：解析形态同 PRINT，执行路径不同";
    {
        check(AstBuilder::printInfo(QStringLiteral("DEBUGPRINTFORML")).mode
                  == AstBuilder::PrintArgMode::FormStr,
              "DEBUGPRINTFORML 实参形态 = FormStr（按格式串解析）");
        check(AstBuilder::printInfo(QStringLiteral("DEBUGPRINTL")).mode
                  == AstBuilder::PrintArgMode::Literal,
              "DEBUGPRINTL 实参形态 = Literal（原文，不再当表达式归约）");
        check(AstBuilder::printInfo(QStringLiteral("DEBUGPRINTV")).mode
                  == AstBuilder::PrintArgMode::PrintV,
              "DEBUGPRINTV 实参形态 = PrintV");
        check(!AstBuilder::isPrintFamily(QStringLiteral("DEBUGPRINTFORML"))
                  && !AstBuilder::isPrintFamily(QStringLiteral("DEBUGPRINTL"))
                  && !AstBuilder::isPrintFamily(QStringLiteral("DEBUGPRINT")),
              "DEBUGPRINT* **不属于** PRINT 族（不写游戏控制台）");
        check(AstBuilder::isPrintFamily(QStringLiteral("PRINTFORML"))
                  && AstBuilder::isPrintFamily(QStringLiteral("PRINTL")),
              "PRINT* 仍属于 PRINT 族（守卫不过度收窄）");
        check(AstBuilder::isKnownInstructionName(QStringLiteral("DEBUGPRINTFORML")),
              "DEBUGPRINTFORML 仍被认作已知指令名");

        const auto htmlDefault = AstBuilder::htmlPrintInfo(AstBuilder::tokenizeInstruction(QStringLiteral("HTML_PRINT")));
        const auto htmlRight = AstBuilder::htmlPrintInfo(AstBuilder::tokenizeInstruction(QStringLiteral("HTML_PRINTC")));
        const auto htmlLeft = AstBuilder::htmlPrintInfo(AstBuilder::tokenizeInstruction(QStringLiteral("HTML_PRINTLC")));
        check(htmlDefault.mode == AstBuilder::HtmlPrintMode::Default
                  && htmlRight.mode == AstBuilder::HtmlPrintMode::Right
                  && htmlLeft.mode == AstBuilder::HtmlPrintMode::Left,
              "HTML_PRINT* 合法变体由统一后缀解析器识别");
        check(AstBuilder::isKnownInstructionName(QStringLiteral("HTML_PRINTC"))
                  && AstBuilder::isKnownInstructionName(QStringLiteral("HTML_PRINTLC")),
              "HTML_PRINTC/HTML_PRINTLC 不再依赖无条件前缀放行");
        {
            const auto resolve = [&table](const QString& expression) {
                return compileFixture(table, expression);
            };
            const LogicalLine cell = AstBuilder::build(
                QStringLiteral("HTML_PRINTC \"<b>x</b>\", 200"), {}, resolve);
            check(cell.arguments.size() == 2 && cell.functionName == QStringLiteral("HTML_PRINTC"),
                  "HTML_PRINTC 接受字符串和可选 cellWidth");
        }
        check(!AstBuilder::isKnownInstructionName(QStringLiteral("HTML_PRINTXYZ")),
              "HTML_PRINTXYZ 不被 HTML_PRINT 前缀误放行");

        const QStringList validTryCallNames = {
            QStringLiteral("TRYCALL"), QStringLiteral("TRYCALLFORM"),
            QStringLiteral("TRYCALLF"), QStringLiteral("TRYCALLFORMF")};
        for (const QString& name : validTryCallNames) {
            check(AstBuilder::isCallFamilyInstruction(AstBuilder::tokenizeInstruction(name))
                      && AstBuilder::isKnownInstructionName(name),
                  name + QStringLiteral(" 由 TRYCALL 族统一解析并放行"));
        }
        for (const QString& name : {QStringLiteral("TRYCALLFORMSTR"),
                                    QStringLiteral("TRYCCALLF"),
                                    QStringLiteral("TRYCJUMPSTRF")}) {
            check(!AstBuilder::isCallFamilyInstruction(AstBuilder::tokenizeInstruction(name))
                      && !AstBuilder::isKnownInstructionName(name),
                  name + QStringLiteral(" 不被 TRYCALL 前缀误放行"));
        }

        // 任何族的前缀启发式都必须在完整后缀校验后才放行。未实现的
        // JUMP/GOTO/CALLEVENT/PRINTDATA 变体要留下装载期未识别诊断，不能
        // 因为共享前缀而在运行期静默落入“未完成”桩。
        for (const QString& name : {QStringLiteral("JUMPFORMSTR"),
                                    QStringLiteral("TRYJUMPF"),
                                    QStringLiteral("GOTOXYZ"),
                                    QStringLiteral("CALLEVENTXYZ"),
                                    QStringLiteral("PRINTXYZ"),
                                    QStringLiteral("DEBUGPRINTXYZ"),
                                    QStringLiteral("HTML_PRINTXYZ"),
                                    QStringLiteral("PRINTDATAQ")}) {
            check(!AstBuilder::isKnownInstructionName(name),
                  name + QStringLiteral(" 不被未知前缀变体放行"));
        }
        for (const QString& name : {QStringLiteral("PRINTDATAD"),
                                    QStringLiteral("PRINTDATAKL"),
                                    QStringLiteral("PRINTDATAKW")}) {
            check(AstBuilder::isKnownInstructionName(name),
                  name + QStringLiteral(" 的合法后缀仍被放行"));
        }
    }

    // Standalone increment statements used by both real games must carry a
    // VariableNode even before finalize; finalize restores missing legacy nodes.
    {
        ProcessState ps;
        EraParseTable pt(&ps);
        VariableStorage vs;
        ExpressionEvaluator ev;
        ExecutionEngine ex(&vs);
        pt.setVariableStorage(&vs); pt.setExpressionEvaluator(&ev);
        ex.setParseTable(&pt); ex.setExpressionEvaluator(&ev);
        const AstResolver resolve = [&](const QString& text) { return compileFixture(pt, text); };
        QStringList errors;
        QObject::connect(&ex, &ExecutionEngine::errorOccurred, [&](const QString& error) { errors.append(error); });
        const QString root = QDir(QFileInfo(QString::fromUtf8(__FILE__)).absolutePath()).absoluteFilePath("../../..");
        const QList<QPair<QString, int>> fixtures{
            {"eraTW/ERB/COLOREDMAPS/DRAW_COLOREDMAP.ERB", 318},
            {"eraMegaten/data/ERB/SHOW_STATUS.ERB", 1925},
            {"eraMegaten/data/ERB/RPG/スキル関係/CSTR専用スキル/外部作品/KingExit/1.ベロー/SKILL_KE_クロスマジック.ERB", 118}
        };
        for (const auto& fixture : fixtures) {
            QFile file(root + '/' + fixture.first);
            if (!file.exists()) { qDebug() << "optional game fixture absent:" << fixture.first; continue; }
            check(file.open(QIODevice::ReadOnly), "open actual game increment fixture");
            const auto physical = QString::fromUtf8(file.readAll()).split('\n');
            check(physical.size() >= fixture.second, "real fixture has source line");
            if (physical.size() < fixture.second) continue;
            auto line = AstBuilder::build(physical.at(fixture.second - 1),
                ScriptPosition(fixture.first, fixture.second), resolve);
            check(line.functionName == "++" && line.arguments.size() == 1
                  && line.arguments.first().ast && line.arguments.first().ast->kind() == NodeKind::Variable,
                  "actual eraTW/eraMegaten increment has load-time VariableNode: " + fixture.first);
            // Named CSV index is checked structurally here; numeric/system and
            // user variables run the same instruction directly without reparsing.
            if (fixture.second == 318) {
                vs.setGlobalInt1DInCurrentFrame("EFFECT_SEED", 0, 7);
                ex.executeInstruction(line);
                check(vs.getGlobalInt1DInCurrentFrame("EFFECT_SEED", 0) == 8, "eraTW EFFECT_SEED++ executes");
            } else if (fixture.second == 1925) {
                vs.setLocalInt(1, 9);
                ex.executeInstruction(line);
                check(vs.getLocalInt(1) == 10, "eraMegaten LOCAL:1++ executes");
            }
        }
        // C# Instraction.Child.cs:360-362 copies into the token's declared array.
        // Prewriting five cells does not declare a five-element array.
        const QStringList source{"@INCREMENT", "#DIM COUNTERS, 4", "#DIMS GLOBAL HTML_PARTS, 5", "COUNTERS:0 = 5",
            "COUNTERS:(SIDE_EFFECT++)++", "--COUNTERS:0", "++COUNTERS:0", "COUNTERS:0--", "RETURN"};
        auto lines = buildLines(pt, source);
        check(lines[4].arguments.first().ast && lines[5].arguments.first().ast,
              "prefix and postfix build LHS AST before finalize");
        // Simulate an already built flattened row whose old fast path omitted AST.
        lines[4].arguments[0].ast.clear();
        pt.loadScript("increments", lines); pt.markLoadComplete();
        const auto* script = pt.script("increments");
        check(script && script->lines[4].arguments.first().ast
              && script->lines[4].argument.params.first().ast,
              "finalize repairs missing increment LHS and typed params in owner scope");
        ScriptRunner run(&pt, &ex, &ps, &vs); run.setExpressionEvaluator(&ev);
        vs.setGlobalInt1DInCurrentFrame("SIDE_EFFECT", 0, 0);
        pt.setEntryPoint("INCREMENT");
        check(run.runToCompletion() == ExecState::Halt, "increment program completes");
        vs.setPrivateScope(eravar::internName(scopeKeyOfFunction(pt.variableTable(), "INCREMENT")), {"COUNTERS"});
        check(vs.getGlobalInt1DInCurrentFrame("COUNTERS", 0) == 5 && vs.getGlobalInt1DInCurrentFrame("SIDE_EFFECT", 0) == 1,
              "four increment forms write private array and evaluate index once");
        // C# HTML_TAGSPLIT uses source, string-array destination, count LHS;
        // omitted destinations default to RESULTS and RESULT respectively.
        ex.executeInstruction(AstBuilder::build(
            "HTML_TAGSPLIT \"<b>x</b>\"", {}, resolve));
        vs.setGlobalStr1DInCurrentFrame("HTML_PARTS", 0, "old0");
        vs.setGlobalStr1DInCurrentFrame("HTML_PARTS", 1, "old1");
        vs.setGlobalStr1DInCurrentFrame("HTML_PARTS", 2, "old2");
        vs.setGlobalStr1DInCurrentFrame("HTML_PARTS", 3, "old3");
        vs.setGlobalStr1DInCurrentFrame("HTML_PARTS", 4, "old4");
        ex.executeInstruction(AstBuilder::build(
            "HTML_TAGSPLIT \"a<i>b</i>c\", HTML_PARTS:2, LOCAL:4", {}, resolve));
        ex.executeInstruction(AstBuilder::build(
            "HTML_TAGSPLIT \"a<i>b</i>c<u>d\", HTML_PARTS, LOCAL:4", {}, resolve));
        check(vs.getGlobalStr1DInCurrentFrame("HTML_PARTS", 5).isEmpty()
              && vs.getGlobalStr1DInCurrentFrame("HTML_PARTS", 6).isEmpty(),
              "HTML_TAGSPLIT does not allocate slots beyond declared capacity");
        ex.executeInstruction(AstBuilder::build("SPLIT \"a/b\", \"/\", LOCALS", {}, resolve));
        ex.executeInstruction(AstBuilder::build("SORTCHARA BACK", {}, resolve));
        check(errors.isEmpty(), "optional variable parameters do not resolve a null node");
        check(errors.isEmpty(), "valid increment statements emit no missing-node errors");
        const auto oldLocal = vs.getLocalInt(1);
        auto broken = AstBuilder::build("LOCAL:1++", ScriptPosition("broken.ERB", 42), resolve);
        broken.arguments[0].ast.clear();
        ex.executeInstruction(broken);
        check(errors.size() == 1 && errors.first().contains("++")
              && errors.first().contains("broken.ERB:42") && errors.first().contains("LOCAL:1"),
              "missing-node error includes instruction, source line and argument");
        check(vs.getLocalInt(1) == oldLocal,
              "missing node never invokes runtime parsing fallback");
        ProcessState badState;
        EraParseTable bad(&badState);
        bad.setExpressionEvaluator(&ev); bad.setVariableStorage(&vs);
        bad.loadScript("bad_increment", buildLines(bad, {"@BAD", "#DIMS INCREMENT_STRING", "#DIM CONST INCREMENT_CONST = 1", "++INCREMENT_STRING", "INCREMENT_CONST++"}));
        bad.markLoadComplete();
        check(bad.script("bad_increment")->lines[3].isError
              && bad.script("bad_increment")->lines[4].isError,
              "string and const increment targets fail at load time");
    }

    // ------------------------------------------------------------------
    // 12) FL3.8 剩余告警的五个语义点（C# 权威见 test/data/commands/*.md）
    // ------------------------------------------------------------------
    qDebug() << "\n12) FL3.8 剩余告警的语义点（VARI 原文 / HTML_PRINT 第2参 / TINPUTS 6参 / GSETFONT 4参 / X++）";
    {
        const AstResolver resolveOne = [&table](const QString& e) { return compileFixture(table, e); };
        const ScriptPosition pos(QStringLiteral("t.ERB"), 0, 0);

        // ① VARI/VARS 是**声明型**语句：C# ParseLine 专用分支直接取原文、不做词法
        //    （此前按 Raw 逐 token 归约，`VARI X = 0` 里的 `=` 刷「表达式无法归约」，
        //    FL3.8 曾 70 条）。
        {
            // 执行链构造时经 ExtensionRegistry 登记过（ee_extension.cpp -> regOpaque），
            // 静态表跨测试进程共享 —— 这里直接按装载路径 build。
            LogicalLine v = AstBuilder::build(QStringLiteral("VARI SEX_MAIN_CHARA = 0"), pos, resolveOne);
            check(v.functionName == QLatin1String("VARI") && v.arguments.size() == 1
                  && !v.arguments.first().ast
                  && v.arguments.first().raw == QStringLiteral("SEX_MAIN_CHARA = 0"),
                  "VARI 行的实参是**一个不透明操作数**（不切分、不归约）");
            check(!v.isError && !v.argument.hasError(),
                  "VARI 行装载期零诊断（" + v.errMes() + v.argument.typeError + "）");
        }

        // ② HTML_PRINT <字符串式>{, <数值式>}：C# SP_HTML_PRINT（ArgumentBuilder.cs:355）
        //    1~2 参；第 2 参非 0 = 输出进打印缓冲（EM 私家版_HTML_PRINT拡張）。
        //    切分必须是**词法级**逗号 —— HTML 文本 rect='620px,0,…' 的逗号在引号内。
        {
            LogicalLine h = AstBuilder::build(
                QStringLiteral("HTML_PRINT @\"<div rect='620px,0,550px,400px'>%text%</div>\", 1"),
                pos, resolveOne);
            check(h.arguments.size() == 2 && h.arguments.at(0).ast
                  && h.arguments.at(0).ast->kind() == NodeKind::StrForm
                  && h.arguments.at(1).ast && h.arguments.at(1).ast->valueType() == OperandType::Int,
                  "HTML_PRINT 的第 2 实参（缓冲标志）被解析（引号内的逗号不切分）");
            check(!h.isError && !h.argument.hasError(),
                  "HTML_PRINT 2 参形态通过校验（" + h.errMes() + h.argument.typeError + "）");
            LogicalLine one = AstBuilder::build(QStringLiteral("HTML_PRINT LOCALS"), pos, resolveOne);
            check(one.arguments.size() == 1 && !one.isError,
                  "HTML_PRINT 单参形态不受影响");
            for (const QString& command : {QStringLiteral("HTML_PRINT"), QStringLiteral("HTML_PRINTC"),
                                           QStringLiteral("HTML_PRINTLC"), QStringLiteral("HTML_PRINT_ISLAND")}) {
                const int maxArgs = command == QLatin1String("HTML_PRINT_ISLAND") ? 1 : 2;
                const auto overflow = AstBuilder::build(command + QStringLiteral(" \"<b>x</b>\", 1, 2"),
                                                        pos, resolveOne);
                const QString expected = QStringLiteral("%1 参数过多（最多 %2 个，实得 3）")
                                             .arg(command).arg(maxArgs);
                check(overflow.isError && overflow.errMes() == expected
                          && overflow.argument.typeError == expected && !overflow.printTemplate,
                      command + " retains the original arity error after argument validation");
            }
            const auto empty = AstBuilder::build(QStringLiteral("HTML_PRINT"), pos, resolveOne);
            check(empty.argument.typeError == QStringLiteral("HTML_PRINT 参数过少（需要至少 1 个，实得 0）"),
                  "HTML_PRINT requires its HTML expression");
        }

        // ③ TINPUTS <超时>, <缺省字符串>{, <显示剩余时间>, <超时字符串>, <鼠标标志>, <可跳过>}
        //    C# SP_TINPUTS：`[long,string,long,string,long,long]`、minArg=2（2~6 参）。
        {
            LogicalLine t = AstBuilder::build(
                QStringLiteral("TINPUTS 1000, \"TIME_OVER\", 0, \"\", 1"), pos, resolveOne);
            check(!t.argument.hasError(),
                  "TINPUTS 5 参通过校验（" + t.argument.typeError + "）");
            LogicalLine bad = AstBuilder::build(QStringLiteral("TINPUTS 1000"), pos, resolveOne);
            check(bad.argument.hasError(),
                  "TINPUTS 只给 1 参仍按 C# 报「参数过少」");
        }

        {
            const auto shortCopy = AstBuilder::build(QStringLiteral("ARRAYCOPY 1"), pos, resolveOne);
            const auto wrongCopy = AstBuilder::build(QStringLiteral("ARRAYCOPY 1, 2"), pos, resolveOne);
            const auto longCopy = AstBuilder::build(QStringLiteral("ARRAYCOPY 1, 2, 3"), pos, resolveOne);
            check(shortCopy.argument.typeError == QStringLiteral("ARRAYCOPY 参数过少（需要至少 2 个，实得 1）")
                      && longCopy.argument.typeError == QStringLiteral("ARRAYCOPY 参数过多（最多 2 个，实得 3）")
                      && wrongCopy.argument.typeError == QStringLiteral("ARRAYCOPY 需要两个字符串表达式数组名"),
                  "ARRAYCOPY checks arity before operand types");

            const auto shortOptions = AstBuilder::build(QStringLiteral("DT_COLUMN_OPTIONS \"t\", \"c\""), pos, resolveOne);
            const auto badDefault = AstBuilder::build(QStringLiteral("DT_COLUMN_OPTIONS \"t\", \"c\", OTHER = 1"),
                                                       pos, resolveOne);
            check(shortOptions.argument.typeError == QStringLiteral("DT_COLUMN_OPTIONS 参数过少（需要至少 3 个，实得 2）")
                      && badDefault.argument.typeError == QStringLiteral("DT_COLUMN_OPTIONS 需要合法 DEFAULT 选项"),
                  "DT_COLUMN_OPTIONS distinguishes an omitted option from incorrect option syntax");
        }

        // ④ GSETFONT(ID, 字体名{, 字号, 字体样式})：C# `argumentTypeArrayEx` 的
        //    `{Int, String, Int, Int}, OmitStart = 2`（第 4 参 = EE 字体样式位掩码，
        //    见 test/data/functions/GSETFONT.md）。
        {
            const BuiltinFunctionSpec* font = findBuiltinFunction("GSETFONT");
            check(font != nullptr, "GSETFONT 在核心表中");
            const auto parse = [&resolveOne](const char* text) { return resolveOne(text); };
            check(validateBuiltinCall(*font, {parse("10000"), parse("\"Arial\""), parse("14")}).isEmpty(),
                  "GSETFONT 3 参通过");
            check(validateBuiltinCall(*font,
                                      {parse("10000"), parse("\"Arial\""), parse("14"), parse("0")}).isEmpty(),
                  "GSETFONT 4 参（字体样式，EE 扩展）通过");
            check(!validateBuiltinCall(*font, {parse("10000")}).isEmpty(),
                  "GSETFONT 1 参按 C#（OmitStart=2）报「参数过少」");
        }

        // ⑤ `X ++`（X 是**以指令前缀开头**的变量名）：C# 命令判定是**精确查表**
        //    （GetFunctionIdentifier），查不到即赋值行；ReadAssignmentOperator 把
        //    `X ++` 归约为 Increment。此前前缀启发式把 `PRINT_CNT ++` 当成 PRINT 族
        //    指令，整行失效（FL3.8 的技能计数全靠它）。
        {
            LogicalLine inc = AstBuilder::build(QStringLiteral("PRINT_SKILL_NUM ++"), pos, resolveOne);
            check(inc.functionName == QLatin1String("++"),
                  "PRINT_SKILL_NUM ++ 按自增语句解析（前缀启发式不吞赋值形状）");
            LogicalLine realPrint = AstBuilder::build(QStringLiteral("PRINTL hello world"), pos, resolveOne);
            check(realPrint.functionName == QLatin1String("PRINTL"),
                  "真正的 PRINT 指令不受影响");
        }
    }

    // ------------------------------------------------------------------
    // 13) TOOLTIP_* / BREAKBUTTON 语句（C# Instraction.Child.cs 的指令族）
    // ------------------------------------------------------------------
    qDebug() << "\n13) TOOLTIP_* / BREAKBUTTON 分发";
    {
        const AstResolver resolveOne = [&table](const QString& e) { return compileFixture(table, e); };
        const ScriptPosition pos(QStringLiteral("t.ERB"), 0, 0);
        QString family; int size = -1, format = -1, delay = -1, duration = -1;
        bool custom = false, image = false, brokeButtons = false;
        // 信号按字段拆（TOOLTIP_* 一条指令一个字段）：每个信号只带自己那个值。
        QObject::connect(&engine, &ExecutionEngine::consoleToolTipFontFamily,
                         [&](const QString& f) { family = f; });
        QObject::connect(&engine, &ExecutionEngine::consoleToolTipPointSize,
                         [&](int ps) { size = ps; });
        QObject::connect(&engine, &ExecutionEngine::consoleToolTipFormat,
                         [&](int fmt) { format = fmt; });
        QObject::connect(&engine, &ExecutionEngine::consoleToolTipCustom,
                         [&](bool c) { custom = c; });
        QObject::connect(&engine, &ExecutionEngine::consoleToolTipImage,
                         [&](bool im) { image = im; });
        QObject::connect(&engine, &ExecutionEngine::consoleToolTipDelay,
                         [&](int d) { delay = d; });
        QObject::connect(&engine, &ExecutionEngine::consoleToolTipDuration,
                         [&](int du) { duration = du; });
        QObject::connect(&engine, &ExecutionEngine::consoleBreakButtons,
                         [&] { brokeButtons = true; });
        const auto run = [&](const char* text) {
            // 源串是 UTF-8（源文件编码）——用 fromLatin1 会把 "ＭＳ" 变成 mojibake
            LogicalLine l = AstBuilder::build(QString::fromUtf8(text), pos, resolveOne);
            return engine.executeInstruction(l);
        };
        check(run("TOOLTIP_SETFONT \"ＭＳ ゴシック\""), "TOOLTIP_SETFONT 可执行");
        check(family == QStringLiteral("ＭＳ ゴシック"), "TOOLTIP_SETFONT -> consoleToolTipFontFamily(字体)");
        check(run("TOOLTIP_SETFONTSIZE 10"), "TOOLTIP_SETFONTSIZE 可执行");
        check(size == 10, "TOOLTIP_SETFONTSIZE -> 磅字号 10");
        check(run("TOOLTIP_CUSTOM 1"), "TOOLTIP_CUSTOM 可执行");
        check(custom, "TOOLTIP_CUSTOM 1 -> OwnerDraw 打开");
        check(run("TOOLTIP_FORMAT 0"), "TOOLTIP_FORMAT 可执行");
        check(format == 0, "TOOLTIP_FORMAT 0 -> TextFormatFlags 0");
        check(run("TOOLTIP_SETDELAY 120"), "TOOLTIP_SETDELAY 可执行");
        check(delay == 120, "TOOLTIP_SETDELAY -> 120ms");
        check(run("TOOLTIP_SETDURATION 300"), "TOOLTIP_SETDURATION 可执行");
        check(duration == 300, "TOOLTIP_SETDURATION -> 300ms");
        check(run("BREAKBUTTON"), "BREAKBUTTON 可执行");
        check(brokeButtons, "BREAKBUTTON -> consoleBreakButtons");
        check(run("SPRITEDISPOSEALL 0"), "SPRITEDISPOSEALL 0 可执行");
    }

    // ------------------------------------------------------------------
    // 14) SETBGIMAGE 族 / HTML_PRINT_ISLAND 分发
    // ------------------------------------------------------------------
    qDebug() << "\n14) SETBGIMAGE 族 / HTML_PRINT_ISLAND 分发";
    {
        const AstResolver resolveOne = [&table](const QString& e) { return compileFixture(table, e); };
        const ScriptPosition pos(QStringLiteral("t.ERB"), 0, 0);
        QString bgName; int bgDepth = -1, bgAlpha = -1, isClear = 0, islandPrinted = 0, islandCleared = 0;
        // 连接必须显式断开：lambda 按引用捕获块内局部，块结束后仍连着 = 悬垂引用
        //（后续段落再发同名信号就会踩到已析构的 QString）。
        QList<QMetaObject::Connection> conns;
        conns << QObject::connect(&engine, &ExecutionEngine::consoleSetBackgroundImage,
                                  [&](const QString& n, int d, int a) { bgName = n; bgDepth = d; bgAlpha = a; });
        conns << QObject::connect(&engine, &ExecutionEngine::consoleClearBackgroundImages, [&] { ++isClear; });
        conns << QObject::connect(&engine, &ExecutionEngine::consoleRemoveBackgroundImage,
                                  [&](const QString& n) { bgName = n; });
        conns << QObject::connect(&engine, &ExecutionEngine::consolePrintHtmlIsland,
                                  [&](const PrintTemplate&) { ++islandPrinted; });
        conns << QObject::connect(&engine, &ExecutionEngine::consoleClearHtmlIsland,
                                  [&] { ++islandCleared; });
        const auto run = [&](const char* text) {
            LogicalLine l = AstBuilder::build(QString::fromUtf8(text), pos, resolveOne);
            return engine.executeInstruction(l);
        };
        // SETBGIMAGE（裸名/深度/不透明度；C# FORM_STR_ANY -> 移植按 AST 或原文取）
        check(run("SETBGIMAGE bg_room.png, 10, 128"), "SETBGIMAGE 可执行");
        check(bgName == "bg_room.png" && bgDepth == 10 && bgAlpha == 128,
              "SETBGIMAGE 的裸名 + 深度 + 不透明度");
        check(run("SETBGIMAGE \"bg2\""), "SETBGIMAGE 引号名可执行");
        check(bgName == "bg2" && bgDepth == 0 && bgAlpha == 255,
              "SETBGIMAGE 省略深度/不透明度 -> 缺省 0/255");
        check(run("REMOVEBGIMAGE BG_ROOM"), "REMOVEBGIMAGE 可执行");
        check(run("CLEARBGIMAGE") && isClear == 1, "CLEARBGIMAGE 可执行");
        // HTML_PRINT_ISLAND / _CLEAR
        check(run("HTML_PRINT_ISLAND \"<b>HUD</b>\""), "HTML_PRINT_ISLAND 可执行");
        check(islandPrinted == 1, "HTML_PRINT_ISLAND -> consolePrintHtmlIsland");
        check(run("HTML_PRINT_ISLAND_CLEAR") && islandCleared == 1,
              "HTML_PRINT_ISLAND_CLEAR 可执行");
        for (const auto& c : conns) QObject::disconnect(c);
    }

    // ------------------------------------------------------------------
    // 15) PRINTD 系（忽略 SETCOLOR）与 N 后缀（PRINTN 系）
    // ------------------------------------------------------------------
    qDebug() << "\n15) PRINTD 系 / N 后缀";
    {
        const AstResolver resolveOne = [&table](const QString& e) { return compileFixture(table, e); };
        const ScriptPosition pos(QStringLiteral("t.ERB"), 0, 0);
        QString continuingText, defaultText;
        bool plainNewline = false, defaultNewline = false;
        int plainCount = 0, defaultCount = 0, anyKeyCount = 0;
        QList<QMetaObject::Connection> conns;
        conns << QObject::connect(&engine, &ExecutionEngine::consolePrint,
                                  [&](const QString&, bool nl) {
                                      plainNewline = nl; ++plainCount;
                                  });
        conns << QObject::connect(&engine, &ExecutionEngine::consolePrintContinuing,
                                  [&](const QString& t) { continuingText = t; });
        conns << QObject::connect(&engine, &ExecutionEngine::consolePrintDefaultColor,
                                  [&](const QString& t, bool nl) {
                                      defaultText = t; defaultNewline = nl; ++defaultCount;
                                  });
        conns << QObject::connect(&engine, &ExecutionEngine::requestAnyKey,
                                  [&] { ++anyKeyCount; });
        const auto run = [&](const char* text) {
            LogicalLine l = AstBuilder::build(QString::fromUtf8(text), pos, resolveOne);
            return engine.executeInstruction(l);
        };
        // D 后缀（C# IsPrintDFunction）：走 consolePrintDefaultColor（后端据此忽略 SETCOLOR）
        check(run("PRINTFORMDL 体力"), "PRINTFORMDL 可执行");
        check(defaultCount == 1 && plainCount == 0 && defaultText == QStringLiteral("体力")
                  && defaultNewline,
              "PRINTFORMDL -> consolePrintDefaultColor（忽略 SETCOLOR）+ 换行");
        check(run("PRINTD 素質"), "PRINTD 可执行");
        check(defaultCount == 2 && !defaultNewline, "PRINTD 不换行");
        check(run("PRINTL 通常"), "PRINTL 可执行");
        check(plainCount == 1 && plainNewline, "无 D 后缀的 PRINTL 仍走 consolePrint");
        check(run("PRINTN 続き") && continuingText == QStringLiteral("続き")
                  && plainCount == 1 && anyKeyCount == 1,
              "PRINTN publishes an unfinished line before waiting");
        check(run("PRINTFORMN {1 + 2}") && continuingText == QStringLiteral("3")
                  && plainCount == 1 && anyKeyCount == 2,
              "PRINTFORMN expands FORM, publishes an unfinished line and waits");

        const QStringList validPrintNames = {
            QStringLiteral("PRINT"), QStringLiteral("PRINTL"), QStringLiteral("PRINTW"),
            QStringLiteral("PRINTN"), QStringLiteral("PRINTV"), QStringLiteral("PRINTVL"),
            QStringLiteral("PRINTVW"), QStringLiteral("PRINTVN"), QStringLiteral("PRINTS"),
            QStringLiteral("PRINTSL"), QStringLiteral("PRINTSW"), QStringLiteral("PRINTSN"),
            QStringLiteral("PRINTFORM"), QStringLiteral("PRINTFORML"), QStringLiteral("PRINTFORMW"),
            QStringLiteral("PRINTFORMN"), QStringLiteral("PRINTFORMS"), QStringLiteral("PRINTFORMSL"),
            QStringLiteral("PRINTFORMSW"), QStringLiteral("PRINTFORMSN"),
            QStringLiteral("PRINTC"), QStringLiteral("PRINTLC"), QStringLiteral("PRINTFORMC"),
            QStringLiteral("PRINTFORMLC"), QStringLiteral("PRINTD"), QStringLiteral("PRINTDL"),
            QStringLiteral("PRINTDW"), QStringLiteral("PRINTVD"), QStringLiteral("PRINTVDL"),
            QStringLiteral("PRINTVDW"), QStringLiteral("PRINTSD"), QStringLiteral("PRINTSDL"),
            QStringLiteral("PRINTSDW"), QStringLiteral("PRINTFORMD"), QStringLiteral("PRINTFORMDL"),
            QStringLiteral("PRINTFORMDW"), QStringLiteral("PRINTFORMSD"),
            QStringLiteral("PRINTFORMSDL"), QStringLiteral("PRINTFORMSDW"),
            QStringLiteral("PRINTK"), QStringLiteral("PRINTKL"), QStringLiteral("PRINTKW"),
            QStringLiteral("PRINTVK"), QStringLiteral("PRINTVKL"), QStringLiteral("PRINTVKW"),
            QStringLiteral("PRINTSK"), QStringLiteral("PRINTSKL"), QStringLiteral("PRINTSKW"),
            QStringLiteral("PRINTFORMK"), QStringLiteral("PRINTFORMKL"), QStringLiteral("PRINTFORMKW"),
            QStringLiteral("PRINTFORMSK"), QStringLiteral("PRINTFORMSKL"), QStringLiteral("PRINTFORMSKW"),
            QStringLiteral("PRINTCK"), QStringLiteral("PRINTCD"), QStringLiteral("PRINTLCD"),
            QStringLiteral("PRINTLCK"), QStringLiteral("PRINTFORMCK"), QStringLiteral("PRINTFORMCD"),
            QStringLiteral("PRINTFORMLCK"), QStringLiteral("PRINTFORMLCD"),
            QStringLiteral("PRINTSINGLE"), QStringLiteral("PRINTSINGLEV"), QStringLiteral("PRINTSINGLES"),
            QStringLiteral("PRINTSINGLEFORM"), QStringLiteral("PRINTSINGLEFORMS"),
            QStringLiteral("PRINTSINGLEK"), QStringLiteral("PRINTSINGLEVK"),
            QStringLiteral("PRINTSINGLESK"), QStringLiteral("PRINTSINGLEFORMK"),
            QStringLiteral("PRINTSINGLEFORMSK"), QStringLiteral("PRINTSINGLED"),
            QStringLiteral("PRINTSINGLEVD"), QStringLiteral("PRINTSINGLESD"),
            QStringLiteral("PRINTSINGLEFORMD"), QStringLiteral("PRINTSINGLEFORMSD"),
            QStringLiteral("DEBUGPRINT"), QStringLiteral("DEBUGPRINTFORM"),
            QStringLiteral("DEBUGPRINTL"), QStringLiteral("DEBUGPRINTFORML")
        };
        for (const QString& name : validPrintNames) {
            check(AstBuilder::printInfo(name).mode != AstBuilder::PrintArgMode::NotPrint,
                  name + QStringLiteral(" 是合法 PRINT 后缀"));
        }
        for (const QString& name : {QStringLiteral("PRINTKD"), QStringLiteral("PRINTDK"),
                                    QStringLiteral("PRINTSNL"), QStringLiteral("PRINTVNW"),
                                    QStringLiteral("PRINTFORMNC"), QStringLiteral("PRINTSINGLEL"),
                                    QStringLiteral("PRINTSINGLEW"), QStringLiteral("PRINTSINGLEC"),
                                    QStringLiteral("DEBUGPRINTN"), QStringLiteral("DEBUGPRINTSINGLE")}) {
            check(AstBuilder::printInfo(name).mode == AstBuilder::PrintArgMode::NotPrint,
                  name + QStringLiteral(" 不是合法 PRINT 后缀"));
        }
        using Key = InstructionKeyword;
        using Suffix = InstructionSuffix;
        const auto df = AstBuilder::tokenizeInstruction(u"PRINTDATADW");
        check(df.keyword == Key::PrintData && df.has(Suffix::DefaultColor)
                  && df.has(Suffix::Newline) && df.has(Suffix::WaitInput) && !df.has(Suffix::Kana),
              "PRINTDATADW -> D + 换行 + 等键");
        const auto dfk = AstBuilder::tokenizeInstruction(u"PRINTDATAK");
        check(dfk.keyword == Key::PrintData && dfk.has(Suffix::Kana)
                  && !dfk.has(Suffix::DefaultColor) && !dfk.has(Suffix::Newline), "PRINTDATAK -> 只置 K");
        const auto bare = AstBuilder::tokenizeInstruction(u"PRINTDATA");
        check(bare.keyword == Key::PrintData && bare.has(Suffix::None), "裸 PRINTDATA 仍开启数据块");
        check(AstBuilder::tokenizeInstruction(u"PRINTDATADQ").keyword == Key::Other
                  && AstBuilder::tokenizeInstruction(u"PRINTDATAKDW").keyword == Key::Other,
              "非法 PRINTDATA 后缀不会开启数据块");
        for (const auto& c : conns) QObject::disconnect(c);
    }

    // ------------------------------------------------------------------
    // 16) NOSKIP / ENDNOSKIP（跳过中仍要显示的一段）
    // ------------------------------------------------------------------
    qDebug() << "\n16) NOSKIP / ENDNOSKIP";
    {
        const AstResolver resolveOne = [&table](const QString& e) { return compileFixture(table, e); };
        const ScriptPosition pos(QStringLiteral("t.ERB"), 0, 0);
        QStringList printed;
        const auto printedConn = QObject::connect(&engine, &ExecutionEngine::consolePrint,
                                                  [&](const QString& t, bool) { printed << t; });
        const auto run = [&](const char* text) {
            LogicalLine l = AstBuilder::build(QString::fromUtf8(text), pos, resolveOne);
            return engine.executeInstruction(l);
        };
        printed.clear();
        check(run("SKIPDISP 1") && engine.skipDisp(), "SKIPDISP 1 -> 跳过打印");
        check(run("PRINT 跳过"), "跳过中 PRINT 可执行");
        check(printed.isEmpty(), "跳过中 PRINT 不输出");
        // C# NOSKIP：saveSkip = skipPrint; skipPrint = false
        check(run("NOSKIP") && !engine.skipDisp(), "NOSKIP 期间临时关闭跳过");
        check(run("PRINT 显示"), "NOSKIP 中 PRINT 可执行");
        check(printed == QStringList{QStringLiteral("显示")}, "NOSKIP 中的 PRINT 真的输出");
        // C# ENDNOSKIP：if (saveSkip) skipPrint = true
        check(run("ENDNOSKIP") && engine.skipDisp(), "ENDNOSKIP 还原跳过状态");
        check(run("PRINT 再跳过"), "还原后 PRINT 可执行");
        check(printed.size() == 1, "ENDNOSKIP 之后的 PRINT 又被跳过");
        // 不处于跳过时 NOSKIP/ENDNOSKIP 是幂等的
        check(run("SKIPDISP 0"), "SKIPDISP 0 关闭跳过");
        check(run("NOSKIP") && !engine.skipDisp(), "非跳过状态下 NOSKIP 不改变状态");
        check(run("ENDNOSKIP") && !engine.skipDisp(), "ENDNOSKIP 也不会误开跳过");
        QObject::disconnect(printedConn);
    }

    // ------------------------------------------------------------------
    // 17) 私有常量的作用域 = **求值参数**（eravar::ScopeId），不是
    //     「解释器此刻执行到哪一行」。旧实现的四个常数回调自己按运行期
    //     位置推导作用域：运行期看起来「碰巧对」，装载期则整段错位。
    //     这里钉住两件事：
    //       a) 同名不同值的私有常量在各自函数里取到自己的值；
    //       c) 广域常量（scope 0）仍然命中；
    //       d) 同一棵 AST 用两个 scope 各求值一次 -> 两个不同结果
    //          （作用域是参数，不是被回调缓存在内部的状态）。
    // ------------------------------------------------------------------
    qDebug() << "\n17) 私有常量的作用域是求值参数";
    {
        VariableStorage cs;
        ProcessState cps;
        EraParseTable ct(&cps);
        ExpressionEvaluator cev;
        ExecutionEngine cex(&cs, nullptr);
        cex.setParseTable(&ct);
        cex.setExpressionEvaluator(&cev);
        ct.setExpressionEvaluator(&cev);
        ct.setVariableStorage(&cs);
        ScriptRunner crun(&ct, &cex, &cps, &cs);
        crun.setExpressionEvaluator(&cev);
        crun.setStepLimit(10000);

        // IF 条件**不会**在 2/6 被重新折叠（只重新定型）：它是运行期真正
        // 经常数回调取值的路径（赋值右值会被 rebuildAssignmentAsts 折成字面量）。
        const QStringList constSrc = {
            QStringLiteral("@MAIN"),
            // `#DIM GLOBAL`：广域常量（.ERB 里 # 行必须跟在函数标签后）。
            QStringLiteral("#DIM GLOBAL CONST GLOBAL_C = 99"),
            QStringLiteral("CALL A"),
            QStringLiteral("CALL B"),
            QStringLiteral("GC = GLOBAL_C"),             // 广域常量处处可见
            QStringLiteral("RETURN"),
            QStringLiteral("@A"),
            QStringLiteral("#DIM CONST SHARED = 11"),
            QStringLiteral("GA = 0"),
            QStringLiteral("IF SHARED == 11"),
            QStringLiteral("GA = SHARED"),
            QStringLiteral("ENDIF"),
            QStringLiteral("RETURN"),
            QStringLiteral("@B"),
            QStringLiteral("#DIM CONST SHARED = 22"),
            QStringLiteral("GB = 0"),
            QStringLiteral("IF SHARED == 22"),
            QStringLiteral("GB = SHARED"),
            QStringLiteral("ENDIF"),
            QStringLiteral("RETURN"),
        };
        check(ct.loadScript("const_scope", buildLines(ct, constSrc)), "loadScript(const_scope)");
        ct.setEntryPoint("MAIN");
        ct.markLoadComplete();
        check(crun.runToCompletion() == ExecState::Halt, "const_scope 程序正常结束");
        check(cs.getGlobalInt1DInCurrentFrame("GA", 0) == 11, "@A 的 IF/GA 取到 @A 的 SHARED=11");
        check(cs.getGlobalInt1DInCurrentFrame("GB", 0) == 22, "@B 的 IF/GB 取到 @B 的 SHARED=22");
        check(cs.getGlobalInt1DInCurrentFrame("GC", 0) == 99, "广域常量 GLOBAL_C 在两个函数里都命中");

        // 同一棵 AST、不同 scope：A/B 各一次。
        // 先按 A 定型，让节点成为 Const 类别（不经存储槽）；求值时按传入的
        // scope 查常数表 —— 私有常量同名不同值，结果必须随 scope 变。
        EraParseTable astCompiler(nullptr);
        const QSharedPointer<ExpressionNode> sharedAst = astCompiler.expressionAst("SHARED");
        // 私有常量的 owner = **段身份文本**（与声明同一个键），不是函数名。
        const QString scopeA = ct.segmentKeyOfLabel(QStringLiteral("const_scope"), QStringLiteral("A"));
        const QString scopeB = ct.segmentKeyOfLabel(QStringLiteral("const_scope"), QStringLiteral("B"));
        VariableTable::applyTypes(*sharedAst, ct.variableTable(), scopeA);
        const eravar::ScopeId idA = eravar::internName(scopeA);
        const eravar::ScopeId idB = eravar::internName(scopeB);
        const qint64 vA = cev.evaluate(*sharedAst, &cs, nullptr, idA).toLongLong();
        const qint64 vB = cev.evaluate(*sharedAst, &cs, nullptr, idB).toLongLong();
        check(vA == 11 && vB == 22,
              QString("同一 AST 两次求值：scope=A -> %1, scope=B -> %2（作用域是参数）")
                  .arg(vA).arg(vB));

        // (c) 广域常量：scope=0 与任意函数 scope 都命中（先查私有、再回落广域）。
        const QSharedPointer<ExpressionNode> globalAst = astCompiler.expressionAst("GLOBAL_C");
        VariableTable::applyTypes(*globalAst, ct.variableTable(), scopeA);
        const qint64 g0 = cev.evaluate(*globalAst, &cs, nullptr, eravar::kGlobalScope).toLongLong();
        const qint64 ga = cev.evaluate(*globalAst, &cs, nullptr, idA).toLongLong();
        check(g0 == 99 && ga == 99,
              QString("广域常量：scope=0 -> %1, scope=A -> %2（回落广域）").arg(g0).arg(ga));
    }

    qDebug() << "\n======================================";
    if (g_failures == 0) {
        qDebug() << "[SUCCESS] statement tests passed";
        return 0;
    }
    qDebug() << "[FAILURE]" << g_failures << "check(s) failed";
    return 1;
}
} // namespace

// ===========================================================================
// 原 test_expression_types.cpp
// ===========================================================================
namespace expression_types {
/*
 * emuera —— Emuera（ERB 脚本引擎）的 Qt6 + QML/C++ 移植
 * Copyright (C) 2026  yigekuyou
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */
// ---------------------------------------------------------------------------
// test_expression_types.cpp
//
// 验证强类型 AST：
//   1. 字面量/变量/运算符/函数/三目 的类型标注（OperandType）
//   2. 运算符表（constexpr）：优先级 + 类型签名（含编译期 static_assert）
//   3. 类型不匹配检测（BinaryOpNode::typesValid）
//   4. StrForm 解析（文本 + {expr}/%expr% + 引号）与求值
//   5. 用户自定义函数返回类型（FunctionTypeProvider）
// ---------------------------------------------------------------------------



// ---- 编译期（C++23 constexpr）自检 ----
static_assert(operatorPrecedence(TokenType::MULTIPLY) > operatorPrecedence(TokenType::PLUS),
              "'*' 优先级高于 '+'");
static_assert(operatorPrecedence(TokenType::PLUS) > operatorPrecedence(TokenType::EQUALS),
              "'+' 优先级高于 '=='");
static_assert(*inferBinaryType(TokenType::PLUS, OperandType::Int, OperandType::Int) == OperandType::Int);
static_assert(*inferBinaryType(TokenType::PLUS, OperandType::Str, OperandType::Str) == OperandType::Str);
static_assert(*inferBinaryType(TokenType::MULTIPLY, OperandType::Str, OperandType::Int) == OperandType::Str);
static_assert(*inferBinaryType(TokenType::EQUALS, OperandType::Str, OperandType::Str) == OperandType::Int,
              "字符串比较结果仍是整数");
static_assert(!inferBinaryType(TokenType::AND, OperandType::Str, OperandType::Int).has_value(),
              "逻辑运算不接受字符串");
static_assert(!inferBinaryType(TokenType::BIT_AND, OperandType::Str, OperandType::Str).has_value(),
              "位运算不接受字符串");
static_assert(inferUnaryType(TokenType::MINUS, OperandType::Int) == OperandType::Int);
static_assert(!inferUnaryType(TokenType::MINUS, OperandType::Str).has_value());
static_assert(builtinFunctionReturnType("STRLENS") == OperandType::Int);
static_assert(builtinFunctionReturnType("TOSTR") == OperandType::Str);
static_assert(builtinFunctionReturnType("GETTIMES") == OperandType::Str);
static_assert(builtinFunctionReturnType("NOSUCHFN") == OperandType::Unknown);
static_assert(isBuiltinFunction("SUBSTRING") && !isBuiltinFunction("STRSUB"));
static_assert(kBuiltinFunctionCount >= 160);

static int g_failures = 0;

static void check(bool cond, const QString& what) {
    if (cond) qDebug().noquote() << "  [ok ]" << what;
    else { qDebug().noquote() << "  [FAIL]" << what; ++g_failures; }
}

static QSharedPointer<ExpressionNode> parse(ExpressionParser& parser, const QString& text) {
    ExpressionLexer lexer;
    return parser.parse(lexer.tokenize(text, 1));
}

[[maybe_unused]] static QString typeName(OperandType t) { return QString::fromLatin1(operandTypeName(t)); }

int run_expression_types(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);

    qDebug() << "Strong-typed AST test";
    qDebug() << "=====================";

    ExpressionParser parser;

    qDebug() << "\n1) 字面量与变量类型";
    auto litInt = parse(parser, "42");
    auto litStr = parse(parser, "\"hi\"");
    auto varInt = parse(parser, "VA");
    auto varStr = parse(parser, "RESULTS");
    check(litInt && litInt->valueType() == OperandType::Int, "42 -> Int");
    check(litStr && litStr->valueType() == OperandType::Str, "\"hi\" -> Str");
    check(varInt && varInt->valueType() == OperandType::Int, "VA -> Int");
    check(varStr && varStr->valueType() == OperandType::Str, "RESULTS -> Str（已知字符串变量）");

    qDebug() << "\n2) 运算符类型推断";
    auto addII = parse(parser, "1 + 2");
    auto addSS = parse(parser, "\"a\" + \"b\"");
    auto cmpSS = parse(parser, "\"a\" < \"b\"");
    auto mulSI = parse(parser, "\"ab\" * 3");
    auto cmpII = parse(parser, "1 == 1");
    check(addII && addII->valueType() == OperandType::Int, "1 + 2 -> Int");
    check(addSS && addSS->valueType() == OperandType::Str, "\"a\" + \"b\" -> Str");
    check(cmpSS && cmpSS->valueType() == OperandType::Int, "\"a\" < \"b\" -> Int");
    check(mulSI && mulSI->valueType() == OperandType::Str, "\"ab\" * 3 -> Str");
    check(cmpII && cmpII->valueType() == OperandType::Int, "1 == 1 -> Int");

    qDebug() << "\n3) 类型不匹配检测";
    auto badAdd = parse(parser, "1 + \"x\"");
    auto badAnd = parse(parser, "\"a\" && 1");
    check(badAdd && !static_cast<BinaryOpNode*>(badAdd.get())->typesValid(), "1 + \"x\" 标记为类型不匹配");
    check(badAnd && !static_cast<BinaryOpNode*>(badAnd.get())->typesValid(), "\"a\" && 1 标记为类型不匹配");

    qDebug() << "\n4) 一元与三目";
    auto neg = parse(parser, "-5");
    auto tern = parse(parser, "1 ? \"a\" # \"b\"");
    check(neg && neg->valueType() == OperandType::Int, "-5 -> Int");
    check(tern && tern->valueType() == OperandType::Str, "1 ? \"a\" # \"b\" -> Str");

    qDebug() << "\n5) 函数返回类型（内置表 + 用户函数提供者）";
    auto strlen = parse(parser, "STRLENS(\"abcd\")");
    auto tostr = parse(parser, "TOSTR(1)");
    check(strlen && strlen->valueType() == OperandType::Int, "STRLENS(...) -> Int");
    check(tostr && tostr->valueType() == OperandType::Str, "TOSTR(...) -> Str");

    ExpressionParser userParser;
    userParser.setFunctionTypeProvider([](const QString& name) {
        return name == QLatin1String("MYNAME") ? OperandType::Str : OperandType::Unknown;
    });
    auto myname = parse(userParser, "MYNAME(1)");
    check(myname && myname->valueType() == OperandType::Str, "用户函数 MYNAME() -> Str（#FUNCTIONS）");

    qDebug() << "\n6) StrForm 解析";
    ExpressionParser sfParser;
    auto sf = StrFormParser::parse("HP={VA}/{VB}",
                                   [&sfParser](const QString& e) { return parse(sfParser, e); });
    check(sf && sf->valueType() == OperandType::Str, "StrForm -> Str");
    check(sf && sf->parts().size() == 4, "HP={VA}/{VB} -> 4 片段");
    if (sf) {
        check(sf->parts()[0].type == StrFormPartType::Text && sf->parts()[0].text == "HP=", "片段0 = 文本 HP=");
        check(sf->parts()[1].type == StrFormPartType::Expression, "片段1 = 表达式");
        check(sf->parts()[2].text == "/", "片段2 = 文本 /");
        check(sf->parts()[3].type == StrFormPartType::Expression, "片段3 = 表达式");
    }
    auto sfPct = StrFormParser::parse("%RESULTS%円", [&sfParser](const QString& e) { return parse(sfParser, e); });
    check(sfPct && sfPct->parts().size() == 2
          && sfPct->parts()[0].type == StrFormPartType::Expression
          && sfPct->parts()[1].text == "円", "{VA}円 -> [Expr, Text(円)]");
    // 格式串里的引号**只是普通字符**（对齐 C# AnalyseFormattedString）：
    // 只有 @"…" 这种上下文才把 " 当终止符，所以这里引号照原样输出
    auto sfQuote = StrFormParser::parse("\"hello\" {VA}", [&sfParser](const QString& e) { return parse(sfParser, e); });
    check(sfQuote && sfQuote->parts()[0].type == StrFormPartType::Text
          && sfQuote->parts()[0].text == "\"hello\" ", "引号原样保留为文本");

    // Runtime logical side effects are asserted in example groups 43/46/47.
    qDebug() << "\n7) StrForm 求值";
    VariableStorage storage;
    storage.setGlobalInt1DInCurrentFrame("VA", 0, 30);
    storage.setGlobalInt1DInCurrentFrame("VB", 0, 7);
    ExpressionEvaluator evaluator;
    ExpressionParser evalParser;
    const auto resolve = [&evalParser](const QString& e) { return parse(evalParser, e); };
    EraParseTable expressionTable(nullptr);
    const auto evalSource = [&](const QString& text) {
        const auto ast = expressionTable.expressionAst(text);
        return ast ? evaluator.evaluate(*ast, &storage) : QVariant();
    };
    // Exercise the comparison fast path on storage-backed strings with
    // embedded NULs and distinct UTF-16 code units after the NUL.
    storage.setLocalStr(0, QStringLiteral("猫\0A"));
    storage.setLocalStr(1, QStringLiteral("猫\0a"));
    storage.setLocalStr(2, QStringLiteral("猫\0A"));
    for (const auto& [source, expected] : std::initializer_list<std::pair<const char*, qint64>>{
             {"LOCALS:0 == LOCALS:2", 1}, {"LOCALS:0 != LOCALS:1", 1},
             {"LOCALS:0 < LOCALS:1", 1}, {"LOCALS:0 <= LOCALS:2", 1},
             {"LOCALS:1 > LOCALS:0", 1}, {"LOCALS:0 >= LOCALS:1", 0}}) {
        const auto value = evalSource(QString::fromLatin1(source));
        check(value.typeId() == QMetaType::LongLong && value.toLongLong() == expected,
              QString::fromLatin1(source));
    }

    auto sfEval = StrFormParser::parse("HP={VA}/{VB}", resolve);
    const QString rendered = evaluator.evaluate(*sfEval, &storage).toString();
    check(rendered == "HP=30/7", QString("StrForm 求值 == HP=30/7（得到 %1）").arg(rendered));

    qDebug() << "\n8) 系统变量类型表（system_variables.h）";
    check(parse(parser, "RESULTS")->valueType() == OperandType::Str, "RESULTS -> Str");
    check(parse(parser, "GLOBALS:3")->valueType() == OperandType::Str, "GLOBALS:3 -> Str");
    check(parse(parser, "STR:5")->valueType() == OperandType::Str, "STR:5 -> Str");
    check(parse(parser, "ARGS:0")->valueType() == OperandType::Str, "ARGS:0 -> Str");
    check(parse(parser, "CFLAG:1:2")->valueType() == OperandType::Int, "CFLAG:1:2 -> Int");
    check(parse(parser, "CSTR:1:2")->valueType() == OperandType::Str, "CSTR:1:2 -> Str");
    check(parse(parser, "FLAG:7")->valueType() == OperandType::Int, "FLAG:7 -> Int");
    qDebug() << "\\n8b) 系统变量维数与表达式校验";
    VariableTable systemTable;
    auto checkSystem = [&](const QString& text, const QString& function = QString()) {
        auto node = parse(parser, text);
        VariableTable::applyTypes(*node, systemTable, function);
        return node;
    };
    auto cflag = checkSystem("CFLAG:0:1");
    auto badCflag = checkSystem("CFLAG:0");
    auto cdflag = checkSystem("CDFLAG:0:1:2");
    auto badCdflag = checkSystem("CDFLAG:0:1");
    auto time = checkSystem("TIME:0");
    check(cflag && validateExpression(*cflag).isEmpty(), "系统角色一维 CFLAG 接受角色+元素下标");
    check(badCflag && validateExpression(*badCflag).isEmpty(), "角色一维 CFLAG 单下标为元素，角色默认 TARGET");
    check(cdflag && validateExpression(*cdflag).isEmpty(), "系统角色二维 CDFLAG 接受三项下标");
    check(badCdflag && !validateExpression(*badCdflag).isEmpty(), "系统角色二维 CDFLAG 拒绝缺少下标");
    check(time && validateExpression(*time).isEmpty(), "普通一维 TIME 接受单项下标");

    qDebug() << "\n8c) 装载期数组身份只在对应实参位置生效";
    const auto loadArrayCall = [&](const QString& expression, bool valid) {
        EraParseTable table(nullptr);
        const QStringList source = {
            "@MAIN", "#DIM keys, 4", "#DIM matrix, 4, 3", "#DIMS texts, 4, 3",
            "#DIM cube, 4, 3, 2", "#DIM CONST fixed, 4 = 1,2,3,4",
            "LOCAL = " + expression, "RETURN",
            "@MouseUIStore_Select_ItemType(rDisplays,aCurType)", "#FUNCTION",
            "#DIM REF rDisplays,0,0", "#DIM aCurType", "RETURNF aCurType",
            "@ByValue(value)", "#FUNCTION", "#DIM value", "RETURNF value",
            "@Forward(rDisplays)", "#FUNCTION", "#DIM REF rDisplays,0,0",
            "RETURNF MouseUIStore_Select_ItemType(rDisplays,0)"
        };
        QList<LogicalLine> lines;
        const AstResolver resolve = [&table](const QString& text) { return table.expressionAst(text); };
        for (int i = 0; i < source.size(); ++i)
            lines.append(AstBuilder::build(source[i], ScriptPosition("arrays.ERB", i, 0), resolve));
        check(table.loadScript("arrays", lines), "load array argument fixture");
        table.markLoadComplete();
        const auto* main = table.lineAt("arrays", 6);
        if (main && main->isError == valid) qDebug() << main->errMes() << table.parseWarnings();
        check(main && main->isError != valid, expression + (valid ? " accepts" : " rejects"));
        const auto* forward = table.lineAt("arrays", source.size() - 1);
        check(forward && !forward->isError, "REF-to-REF forwarding accepts");
        if (main && valid) {
            for (const auto& ast : main->assignmentAsts) {
                const auto clone = cloneExpression(ast);
                check(clone && validateExpression(*clone).isEmpty(), "assignment array argument retains binding after clone");
            }
        }
    };
    for (const QString& expression : QStringList{
             "ARRAYMSORT(keys,matrix)", "ARRAYMSORT(keys,matrix,texts,matrix)",
             "MouseUIStore_Select_ItemType(matrix,0)", "Forward(matrix)"})
        loadArrayCall(expression, true);
    for (const QString& expression : QStringList{
             "matrix", "matrix + 1", "ABS(matrix)", "ByValue(matrix)",
             "MouseUIStore_Select_ItemType(matrix,matrix)",
             "MouseUIStore_Select_ItemType(keys,0)", "MouseUIStore_Select_ItemType(texts,0)",
             "MouseUIStore_Select_ItemType(matrix + 1,0)",
             "MouseUIStore_Select_ItemType(,0)", "MouseUIStore_Select_ItemType()",
             "ARRAYMSORT(matrix,keys)", "ARRAYMSORT(keys,matrix + 1)",
             "ARRAYMSORT(keys,fixed)", "ARRAYMSORT(keys,matrix:keys:0:0)",
             "ARRAYMSORT(keys,matrix:99:0)", "ARRAYMSORT(keys,matrix:matrix:0)"})
        loadArrayCall(expression, false);

    qDebug() << "\n9) 下标只取单项（对齐 C# ReduceVariableArgument）";
    auto indexed = parse(parser, "LOCALS:LOCAL == \"0\" || TOINT(LOCALS:LOCAL)");
    check(indexed && indexed->valueType() == OperandType::Int,
          "LOCALS:LOCAL == \"0\" || ... -> Int（下标不会吞掉比较运算）");
    auto idxPlus = parse(parser, "A:1+2");
    check(idxPlus && idxPlus->valueType() == OperandType::Int && idxPlus->toString().contains("+"),
          "A:1+2 解析为 (A:1)+2");

    qDebug() << "\n10) 数字字面量（0x/0b/p/e）";
    check(parse(parser, "0b11111")->toString().contains("31"), "0b11111 -> 31");
    check(parse(parser, "1p3")->toString().contains("8"), "1p3 -> 8");
    check(parse(parser, "0x1FG") == nullptr || parse(parser, "0x1F")->toString().contains("31"),
          "0x1F -> 31");
    // 全角数字开头的是标识符，不是数字
    auto wideDigit = parse(parser, "１moreフラグ");
    check(wideDigit && wideDigit->kind() == NodeKind::Variable, "１moreフラグ 解析为标识符");

    qDebug() << "\n11) 格式化串 \\@...#...\\@ 与 @\"...\"";
    ExpressionLexer formLexer;
    ExpressionParser formParser;
    const auto formResolve = [&formParser, &formLexer](const QString& e) {
        return formParser.parse(formLexer.tokenize(e, 1));
    };
    formParser.setFormProvider([&formResolve](const QString& text, bool yenAt) {
        if (yenAt) return StrFormParser::parseYenAt(text, formResolve);
        return QSharedPointer<ExpressionNode>(StrFormParser::parse(text, formResolve));
    });
    storage.setSystemVariable(QStringLiteral("FLAG"), 0, 1);
    auto yenAt = formParser.parse(formLexer.tokenize("\\@ FLAG:0 ? {VA} # 零 \\@", 1));
    check(yenAt && yenAt->valueType() == OperandType::Str, "\\@..\\@ -> Str");
    check(yenAt && evaluator.evaluate(*yenAt, &storage).toString() == "30",
          "\\@ 1 ? {VA} # 零 \\@ -> 30");
    storage.setSystemVariable(QStringLiteral("FLAG"), 0, 0);
    check(yenAt && evaluator.evaluate(*yenAt, &storage).toString() == "零",
          "\\@ 0 ? {VA} # 零 \\@ -> 零");
    auto atStr = formParser.parse(formLexer.tokenize("@\"HP={VA}\"", 1));
    check(atStr && evaluator.evaluate(*atStr, &storage).toString() == "HP=30",
          "@\"HP={VA}\" -> HP=30");

    qDebug() << "\n12) 字符串下标（CSV 常量名）经 ConstantTable 解析";
    {
        QTemporaryDir tmp;
        const QString csvDir = tmp.filePath(QStringLiteral("CSV"));
        QDir().mkpath(csvDir);
        auto writeCsv = [&](const QString& name, const QString& body) {
            QFile f(QDir(csvDir).absoluteFilePath(name));
            if (f.open(QIODevice::WriteOnly | QIODevice::Text)) {
                QTextStream ts(&f);
                ts.setEncoding(QStringConverter::Utf8);
                ts << body;
            }
        };
        // 行号即下标：現在位置 在第 3 行（下标 2）
        writeCsv(QStringLiteral("FLAG.csv"),
                 QStringLiteral(";comment\n時間停止,10\n甲,0\n現在位置,1234\n"));
        writeCsv(QStringLiteral("TFLAG.csv"), QStringLiteral("一時フラグ,1\n"));

        ConstantTable ct;
        check(ct.loadCsvDirectory(csvDir, false) == 2, "装载 2 个常量表");
        check(ct.indexOf(QStringLiteral("FLAG.CSV"), QStringLiteral("現在位置")) == 2,
              "FLAG.CSV 中 現在位置 -> 2（跳过注释行，行号即下标）");
        check(ConstantTable::csvForVariable(QStringLiteral("flag")) == QStringLiteral("FLAG.CSV"),
              "变量名大小写不敏感 FLAG -> FLAG.CSV");

        ExpressionEvaluator idxEval;
        idxEval.setConstantTable(&ct);
        storage.setSystemVariable(QStringLiteral("FLAG"), 2, 1234);
        ExpressionLexer idxLexer;
        ExpressionParser idxParser;
        idxParser.setConstantNameProvider([&ct](const QString& var, const QString& name, int position, int count) {
            return ct.indexForVariable(var, name, position, count) >= 0;
        });
        const auto parse1 = [&](const QString& e) { return idxParser.parse(idxLexer.tokenize(e, 1)); };
        auto strIdx = parse1("FLAG:現在位置");
        check(strIdx && idxEval.evaluate(*strIdx, &storage).toLongLong() == 1234,
              "FLAG:現在位置 -> FLAG[2]（字符串下标映射为行号 2）");
        auto numIdx = parse1("FLAG:3");
        storage.setSystemVariable(QStringLiteral("FLAG"), 3, 99);
        check(numIdx && idxEval.evaluate(*numIdx, &storage).toLongLong() == 99,
              "FLAG:3 -> FLAG[3]（整数下标不受影响）");
    }


    qDebug() << "Compatibility boundaries";
    const QList<QPair<QString, qint64>> numbers = {
        {"012", 12}, {"0x1e3", 483}, {"0x1p10", 65536}, {"0b1p10", 4},
        {"3e-1", 0}, {"0x1p4", 16},
        {"9007199254740993p1", 18014398509481986LL},
        {"9007199254740993e1", 90071992547409930LL},
        {"9223372036854775807p-1", 4611686018427387903LL},
        {"0x8000000000000000p0", std::numeric_limits<qint64>::min()}, {"9007199254740993p0", 9007199254740993LL},
        {"0xFFFFFFFFFFFFFFFF", -1}, {"0x8000000000000000", std::numeric_limits<qint64>::min()},
        {"1p63", std::numeric_limits<qint64>::min()}
    };
    for (const auto& [text, expected] : numbers) {
        auto n = parse(parser, text);
        check(n && evaluator.evaluate(*n, &storage).toLongLong() == expected, text);
        check(n && evaluator.evaluate(*n, &storage).typeId() == QMetaType::LongLong,
              text + " uses the integer AST value type");
    }
    for (const char* text : {"0x", "0b2", "1e", "1e+", "1e309", "0x10000000000000000",
                                "9223372036854775808", "!!1", "-~1", "++1", "!VA++", "VA++++",
                                "LOCAL:", "LOCAL::1", "A:1:2:3:4", "'abc'", "{A}", "1$2", "\"abc"})
        check(!parse(parser, text), QString(text) + " rejects");
    check(parse(parser, "!(VA++)") != nullptr, "parenthesized postfix under NOT");
    check(parse(parser, "!(!1)") != nullptr, "parenthesized unary operators");
    for (const char* text : {"{}", "%%", "{1,,LEFT}", "{1,2,CENTER}",
                            "{1,2,LEFT,3}", "{1", "%RESULTS", "\\@ 1 ? x", "\\@ x \\@"})
        check(!StrFormParser::parse(text, resolve), QString(text) + " FORM rejects");
    // C# StrForm.FormattedStringMethod.CheckArgumentType 直接抛 ExeEE（装载期不做
    // 类型检查）：`%…%` 走 FormatPercent -> GetStrValue，`{…}` 走
    // FormatCurlyBrace -> GetIntValue。因此 `%int%`、`%1%` 在装载期合法；
    // 本移植对 `{str}` 也在装载期接受并按文本输出（比 C# 宽松，C# 要到运行期
    // 调 GetIntValue 才报错），所以这两条不再属于「应拒绝」清单。
    const auto formOf = [&resolve](const char* text) {
        return StrFormParser::parse(QString::fromLatin1(text), resolve);
    };
    const auto one = formOf("%1%");
    check(one && evaluator.evaluate(*one, &storage).toString() == "1", "%1% -> 1");
    const auto quoted = formOf("{\"a\"}");
    check(quoted && evaluator.evaluate(*quoted, &storage).toString() == "a",
          "{\"a\"} -> a");
    for (const char* text : {"1 / 0", "1 % 0", "1 ? 1 # \"x\"", "\"x\" ? 1 # 2", "{VA}"}) {
        check(!evalSource(text).isValid(), QString(text) + " invalid result");
    }
    storage.setGlobalInt1DInCurrentFrame("VA", 0, 2);
    check(evalSource("VA++ / VA++").toLongLong() == 1
          && storage.getGlobalInt1DInCurrentFrame("VA", 0) == 4, "division evaluates right before left");
    auto mask = parse(parser, "1p63");
    check(mask && static_cast<const LiteralNode&>(*mask).integerRepresentation() == LiteralNode::IntegerRepresentation::Bits64
          && static_cast<const LiteralNode&>(*mask).integerBits() == (quint64(1) << 63), "highest bit has Bits64 AST representation");
    check(evalSource("0xFFFFFFFFFFFFFFFF & 1p63").toLongLong() == std::numeric_limits<qint64>::min(), "highest bit mask evaluates exactly");
    check(!parse(parser, "1p64"), "bit pattern overflow rejects");
    check(evalSource("1 << 64").toLongLong() == 1, "shift count masked");
    check(evalSource("0x7FFFFFFFFFFFFFFF + 1").toLongLong() == std::numeric_limits<qint64>::max(), "ordinary addition clamps on overflow");
    check(!evalSource("0x8000000000000000 / -1").isValid(), "division overflow rejects");
    check(evalSource("@\"HP={VA}\"").toString() == "HP=4", "direct FORM binding");
    check(evalSource("STRFORM(\"HP={VA}\")").toString() == "HP=4", "STRFORM binding");
    check(!evalSource("FLAG:\"unknown\"").isValid(), "unknown keyword rejects");
    const auto triple = StrFormParser::parse("***+++===///$$$", resolve);
    check(triple && triple->parts().size() == 5, "triple symbols bind role variables");
    const auto ignoredTriple = StrFormParser::parse("***", resolve, true);
    check(ignoredTriple && ignoredTriple->parts().first().text == "***", "triple symbol disabling preserves text");
    for (const auto symbols : {u"***", u"+++", u"===", u"///", u"$$$"}) {
        check(!StrFormParser::isPlainText(symbols), "FORMS defers triple symbols to the parser");
    }
    ExpressionLexer singleLexer;
    singleLexer.setAllowSingleQuotation(true);
    check(parser.parse(singleLexer.tokenize("'abc'")) != nullptr, "dedicated single quote context");
    auto trailing = parse(parser, "TOSTR(1,)");
    check(trailing && static_cast<FunctionNode*>(trailing.data())->arguments().size() == 1, "trailing comma has no extra slot");

    // C# LexicalAnalyzer.IsWhiteSpace 认 '　'（U+3000）：全角空格是分隔符，
    // 不能吞进标识符（FL3.8 实测 `IF 子音　== 1` 被读成未声明变量 子音　）。
    {
        ExpressionLexer u3000Lexer;
        const auto u3000 = u3000Lexer.tokenize(QString::fromUtf8("子音　== 1"));
        check(u3000.size() >= 2 && u3000.at(0).type() == TokenType::IDENTIFIER
                  && u3000.at(0).value() == QString::fromUtf8("子音"),
              "U+3000 是分隔符：标识符止于全角空格");
        check(u3000.size() >= 2 && u3000.at(1).type() == TokenType::EQUALS,
              "U+3000 之后紧跟 == 运算符");
        const auto joined = u3000Lexer.tokenize(QString::fromUtf8("A　B"));
        check(joined.size() == 3 && joined.at(0).value() == QStringLiteral("A")
                  && joined.at(1).value() == QStringLiteral("B"),
              "U+3000 分隔两个标识符");
    }

    qDebug() << "\n=====================";
    if (g_failures == 0) {
        qDebug() << "[SUCCESS] strong-typed AST tests passed";
        return 0;
    }
    qDebug() << "[FAILURE]" << g_failures << "check(s) failed";
    return 1;
}
} // namespace

// ===========================================================================
// 原 test_builtin_functions.cpp
// ===========================================================================
namespace builtin_functions {
/*
 * emuera —— Emuera（ERB 脚本引擎）的 Qt6 + QML/C++ 移植
 * Copyright (C) 2026  yigekuyou
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */
// ---------------------------------------------------------------------------
// test_builtin_functions.cpp
//
// 验证 AST 中的「内部命令（内置函数）表达式」实现：
//   1. 内置函数目录（uiltin_functions）完整性 —— 对齐 C# FunctionMethodCreator
//   2. 解析期函数解析：内置 / 用户自定义 / 未定义 三分
//   3. 参数个数 + 逐位类型校验（复刻 FunctionMethod.CheckArgumentType）
//   4. 求值：数学边界 / 编码诊断 / 扩展转换 / 宿主配置与装载回归
//   5. EraParseTable 集成：校验告警汇总（markLoadComplete）
// ---------------------------------------------------------------------------



// ---- 编译期自检 ----
static_assert(findBuiltinFunction("STRLENS") != nullptr);
static_assert(findBuiltinFunction("MAXARRAY") != nullptr);
static_assert(findBuiltinFunction("GCREATE") != nullptr);
static_assert(findBuiltinFunction("NOSUCHFUNCTION") == nullptr);
static_assert(builtinFunctionReturnType("GETTIME") == OperandType::Int);
static_assert(builtinFunctionReturnType("GETTIMES") == OperandType::Str);
// builtinFunctionIndex 已改为运行期 O(1) 哈希索引（不再是 constexpr 线性扫），
// 编译期自检改走 findBuiltinFunction（解析期线性版本，装载期一次性开销）。
static_assert(findBuiltinFunction("STRLENS") != findBuiltinFunction("MAXARRAY"));

static int g_failures = 0;

static void check(bool cond, const QString& what) {
    if (cond) qDebug().noquote() << "  [ok ]" << what;
    else { qDebug().noquote() << "  [FAIL]" << what; ++g_failures; }
}

static QSharedPointer<ExpressionNode> parse(const QString& text, ExpressionParser* outParser = nullptr) {
    static ExpressionLexer lexer;
    static ExpressionParser parser;
    if (outParser) *outParser = parser;
    return parser.parse(lexer.tokenize(text, 1));
}

static QSharedPointer<ExpressionNode> parseWith(ExpressionParser& parser, const QString& text) {
    ExpressionLexer lexer;
    return parser.parse(lexer.tokenize(text, 1));
}

static const BuiltinFunctionSpec& spec(const char* name) {
    const BuiltinFunctionSpec* s = findBuiltinFunction(name);
    Q_ASSERT(s != nullptr);
    return *s;
}

int run_builtin_functions(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);

    qDebug() << "Built-in function (internal command) expressions test";
    qDebug() << "====================================================";

    // =====================================================================
    qDebug() << "\n1) 内置函数目录完整性";
    check(kBuiltinFunctionCount >= 160, QString("目录条目 %1 >= 160").arg(kBuiltinFunctionCount));
    {
        bool dup = false;
        for (std::size_t i = 0; i < kBuiltinFunctionCount && !dup; ++i) {
            for (std::size_t j = i + 1; j < kBuiltinFunctionCount; ++j) {
                if (kBuiltinFunctions[i].name == kBuiltinFunctions[j].name) { dup = true; break; }
            }
        }
        check(!dup, "无重名条目");
    }
    {
        bool badRange = false;
        bool badPattern = false;
        for (const auto& s : kBuiltinFunctions) {
            if (s.maxArgs >= 0 && s.maxArgs < s.minArgs) badRange = true;
            for (char c : s.argPattern) {
                if (!(c == 'a' || c == 'i' || c == 's' || c == 'd' || c == 'v'
                      || c == 'n' || c == 't' || c == 'A' || c == '1' || c == 'c')) badPattern = true;
            }
        }
        check(!badRange, "参数个数范围合法（min <= max）");
        check(!badPattern, "参数形态模式字符合法");
    }
    // C# methodDic 的代表性条目
    const char* kJsNames[] = {"GETCHARA", "CSVNAME", "CSVCSTR", "FINDCHARA", "VARSIZE",
                              "CHKFONT", "GETTIME", "GETTIMES", "ABS", "SIGN", "RAND",
                              "MIN", "MAX", "LIMIT", "SUMARRAY", "MAXARRAY", "INRANGEARRAY",
                              "GETBIT", "GETNUM", "STRLENS", "STRLENSU", "SUBSTRING",
                              "STRFIND", "STRCOUNT", "TOSTR", "TOINT", "TOHALF", "TOFULL",
                              "REPLACE", "UNICODE", "ENCODETOUNI", "CHARATU", "STRFORM",
                              "STRJOIN", "GETCONFIG", "GETCONFIGS", "MONEYSTR", "BARSTR",
                              "HTML_ESCAPE", "GCREATE", "SPRITECREATE", "CBGSETG"};
    int missing = 0;
    for (const char* n : kJsNames) if (!isBuiltinFunction(n)) { ++missing; qDebug() << "    缺:" << n; }
    check(missing == 0, QString("C# methodDic 代表条目齐全（缺 %1）").arg(missing));

    check(builtinFunctionReturnType("GETTIMES") == OperandType::Str, "GETTIMES -> Str");
    check(builtinFunctionReturnType("CSVCSTR") == OperandType::Str, "CSVCSTR -> Str");
    check(builtinFunctionReturnType("MAXARRAY") == OperandType::Int, "MAXARRAY -> Int");
    {
        // 参数区间直接读核心函数表（与 validateBuiltinCall 同一条生产查询）。
        const BuiltinFunctionSpec* randSpec = findBuiltinFunction("RAND");
        check(randSpec && randSpec->minArgs == 1 && randSpec->maxArgs == 2, "RAND 参数 1..2");
        const BuiltinFunctionSpec* minSpec = findBuiltinFunction("MIN");
        check(minSpec && minSpec->maxArgs == -1, "MIN 参数 1..*");
        const BuiltinFunctionSpec* lensSpec = findBuiltinFunction("STRLENS");
        check(lensSpec && lensSpec->minArgs == 1 && lensSpec->maxArgs == 1, "STRLENS 参数 1..1");
        check(findBuiltinFunction("NOPE") == nullptr, "未登记函数无参数范围");
    }

    // =====================================================================
    qDebug() << "\n2) 解析期函数解析（内置 / 用户 / 未定义）";
    {
        auto f = parse("STRLENS(\"ab\")");
        auto* fn = f ? static_cast<FunctionNode*>(f.get()) : nullptr;
        check(fn && fn->kind() == NodeKind::Function, "STRLENS(...) 解析为函数调用");
        check(fn && fn->isBuiltin(), "STRLENS 识别为内置函数");
        check(fn && fn->arityError().isEmpty(), "STRLENS(\"ab\") 参数校验通过");
        const auto tooFew = parse("STRLENS()");
        const auto tooMany = parse("STRLENS(1, 2)");
        const auto* missing = dynamic_cast<const FunctionNode*>(tooFew.get());
        const auto* extra = dynamic_cast<const FunctionNode*>(tooMany.get());
        check(missing && missing->arityError() == QStringLiteral("STRLENS 参数过少（需要至少 1 个，实得 0）")
                  && extra && extra->arityError() == QStringLiteral("STRLENS 参数过多（最多 1 个，实得 2）"),
              "built-ins use the shared argument count messages before type validation");
        check(f && f->valueType() == OperandType::Int, "STRLENS(...) -> Int");

        auto f2 = parse("GETTIMES()");
        check(f2 && f2->valueType() == OperandType::Str, "GETTIMES() -> Str");

        ExpressionParser userParser;
        userParser.setFunctionTypeProvider([](const QString& name) {
            return name == QLatin1String("MYSTRING") ? OperandType::Str : OperandType::Unknown;
        });
        auto u = parseWith(userParser, "MYSTRING(1)");
        auto* unf = u ? static_cast<FunctionNode*>(u.get()) : nullptr;
        check(unf && unf->isUserFunction(), "MYSTRING 识别为用户自定义函数");
        check(u && u->valueType() == OperandType::Str, "MYSTRING() -> Str（#FUNCTIONS）");

        auto x = parseWith(userParser, "NOSUCHFN(1)");
        auto* xf = x ? static_cast<FunctionNode*>(x.get()) : nullptr;
        check(xf && !xf->isBuiltin() && !xf->isUserFunction(), "NOSUCHFN 既非内置也非用户函数");
        check(xf && !xf->arityError().isEmpty(), "未定义函数带出错消息（对齐 C# ThrowException）");
        check(x && x->valueType() == OperandType::Unknown, "未定义函数类型为 Unknown");
    }

    // =====================================================================
    qDebug() << "\n3) 参数个数 / 类型校验（CheckArgumentType 复刻）";
    {
        const QList<QSharedPointer<ExpressionNode>> none;
        check(!validateBuiltinCall(spec("ABS"), none).isEmpty(), "ABS() -> 参数过少");
        check(!validateBuiltinCall(spec("ABS"), {parse("1"), parse("2")}).isEmpty(), "ABS(1,2) -> 参数过多");
        check(validateBuiltinCall(spec("ABS"), {parse("1")}).isEmpty(), "ABS(1) -> 通过");
        check(!validateBuiltinCall(spec("STRLENS"), {parse("1")}).isEmpty(), "STRLENS(1) -> 需要字符串");
        check(validateBuiltinCall(spec("STRLENS"), {parse("\"s\"")}).isEmpty(), "STRLENS(\"s\") -> 通过");
        check(!validateBuiltinCall(spec("SUMARRAY"), {parse("1")}).isEmpty(), "SUMARRAY(1) -> 需要变量");
        check(validateBuiltinCall(spec("SUMARRAY"), {parse("FLAG")}).isEmpty(), "SUMARRAY(FLAG) -> 通过");
        check(!validateBuiltinCall(spec("MAXARRAY"), {parse("RESULTS")}).isEmpty(),
              "MAXARRAY(RESULTS) -> 需要整型数组变量");
        check(validateBuiltinCall(spec("MIN"), {parse("1"), parse("2"), parse("3")}).isEmpty(),
              "MIN(1,2,3) -> 通过（变长）");
        check(!validateBuiltinCall(spec("RAND"), none).isEmpty(), "RAND() -> 参数过少");
        check(!validateBuiltinCall(spec("RAND"), {parse("1"), parse("2"), parse("3")}).isEmpty(),
              "RAND(1,2,3) -> 参数过多");

        // eraTW CHARA_DIARY.ERB：LOADTEXT (1700+LOCAL)（1 参）/ SAVETEXT SAVESTR:1, (1700+RESULT)（2 参）
        // —— C# LoadTextMethod/SaveTextMethod 的尾参 force_savdir / force_UTF8 可省略。
        // 此前 min 参误写为 3/4，eraTW 的合法写法刷「参数过少」告警。
        check(validateBuiltinCall(spec("LOADTEXT"), {parse("1700")}).isEmpty(),
              "LOADTEXT(1700) -> 通过（1 参合法）");
        check(validateBuiltinCall(spec("LOADTEXT"), {parse("1700"), parse("0"), parse("0")}).isEmpty(),
              "LOADTEXT(1700,0,0) -> 通过（3 参合法）");
        check(!validateBuiltinCall(spec("LOADTEXT"), none).isEmpty(),
              "LOADTEXT() -> 参数过少");
        check(!validateBuiltinCall(spec("LOADTEXT"),
                                   {parse("1"), parse("2"), parse("3"), parse("4")}).isEmpty(),
              "LOADTEXT(1,2,3,4) -> 参数过多");
        check(validateBuiltinCall(spec("SAVETEXT"), {parse("\"s\""), parse("1700")}).isEmpty(),
              "SAVETEXT(\"s\",1700) -> 通过（2 参合法）");
        check(validateBuiltinCall(spec("SAVETEXT"),
                                  {parse("\"s\""), parse("1700"), parse("0"), parse("0")}).isEmpty(),
              "SAVETEXT(\"s\",1700,0,0) -> 通过（4 参合法）");
        check(!validateBuiltinCall(spec("SAVETEXT"), {parse("\"s\"")}).isEmpty(),
              "SAVETEXT(\"s\") -> 参数过少");
        // EM 私家版_LoadText＆SaveText機能拡張：第 1/第 2 实参是**字符串**时走
        // **路径形态**（C# 的实参表是 `ArgType.Any` / `ArgType.Any`）——
        // FL3.8 正是 `LOADTEXT "XML/SKILL_LIFE.xml"` / `SAVETEXT TEXT, @"sav/x.txt"`。
        // 此前实参表写死 "iii"/"siii"，这 57 处合法调用全被判「需要整型表达式」。
        check(validateBuiltinCall(spec("LOADTEXT"), {parse("\"XML/x.xml\"")}).isEmpty(),
              "LOADTEXT(\"XML/x.xml\") -> 通过（路径形态）");
        check(validateBuiltinCall(spec("LOADTEXT"), {parse("DOCS:0")}).isEmpty(),
              "LOADTEXT(DOCS:0) -> 通过（字符串变量实参）");
        check(validateBuiltinCall(spec("SAVETEXT"), {parse("\"s\""), parse("\"sav/a.txt\"")}).isEmpty(),
              "SAVETEXT(\"s\",\"sav/a.txt\") -> 通过（路径形态）");
        check(validateBuiltinCall(spec("SAVETEXT"),
                                  {parse("\"s\""), parse("\"sav/a.txt\""), parse("0")}).isEmpty(),
              "SAVETEXT(\"s\",\"sav/a.txt\",0) -> 通过（路径形态 + force_savdir）");

        // 解析内嵌调用时的校验（"1 + ABS()"）
        auto nested = parse("1 + ABS()");
        bool found = false;
        if (nested) {
            walkExpression(*nested, [&found](ExpressionNode& n) {
                if (n.kind() == NodeKind::Function) {
                    found = !static_cast<const FunctionNode&>(n).arityError().isEmpty();
                }
            });
        }
        check(found, "1 + ABS() 内的 ABS 报参数过少");
    }

    // =====================================================================
    // 普通数学/字符串/数组值断言见 example 组 45；短路见组 46，随机快照见组 7。
    // 组35不进默认自动路径，保留仅由该组覆盖的四项缩微回归。
    qDebug() << "\n4) 求值：数学边界与诊断";
    VariableStorage storage;

    ExpressionEvaluator ev;
    ev.setLanguageEncoding(TextEncoding::ShiftJis);
    ev.setMoneyLabel(QStringLiteral("円"), false);

    const auto num = [&](const QString& text) -> qint64 {
        auto n = parse(text);
        return n ? ev.evaluate(*n, &storage).toLongLong() : -999999;
    };
    const auto str = [&](const QString& text) -> QString {
        auto n = parse(text);
        return n ? ev.evaluate(*n, &storage).toString() : QStringLiteral("<null>");
    };

    for (const auto encoding : {TextEncoding::Utf8, TextEncoding::Auto}) {
        ev.setLanguageEncoding(encoding);
        const QString mixed = QStringLiteral("Aé林😀");
        const QString isolatedSurrogate = QString(QChar(0xd800));
        check(ev.langByteCount(mixed) == mixed.toUtf8().size()
                  && ev.langByteCount(isolatedSurrogate) == isolatedSurrogate.toUtf8().size(),
              "UTF-8 byte count handles BMP characters, surrogate pairs and lone surrogates");
        check(num("STRFIND(\"Aé林😀\", \"😀\", 3)") == 6
                  && str("SUBSTRING(\"Aé林😀\", 1, 5)") == QStringLiteral("é林"),
              "UTF-8 STRFIND and SUBSTRING preserve byte offsets");
    }
    ev.setLanguageEncoding(TextEncoding::ShiftJis);
    check(num("LIMIT(2, 0, 5)") == 2, "LIMIT preserves a value within bounds");
    check(num("TOINT(\"１２３\")") == 0, "TOINT rejects fullwidth digits");
    check(!str("ESCAPE(\"a.b\")").isEmpty(), "ESCAPE handles regex metacharacters");
    storage.addVoidChara();
    storage.writeIntByName(QStringLiteral("NO"), {0}, 9731001, eravar::kGlobalScope);
    check(num("NO:0") == 9731001 && num("GETCHARA(9731001)") == 0,
          "NO expression and GETCHARA both use the writable character field");
    storage.delAllChara();

    {
        const auto& getSp = spec("GETSPCHARA");
        check(getSp.ret == OperandType::Int && !getSp.canRestructure
                  && validateBuiltinCall(getSp, {parse("0")}).isEmpty()
                  && !validateBuiltinCall(getSp, {}).isEmpty()
                  && !validateBuiltinCall(getSp, {parse("0"), parse("1")}).isEmpty()
                  && !validateBuiltinCall(getSp, {parse("\"0\"")}).isEmpty(),
              "GETSPCHARA metadata requires one integer argument and prevents constant folding");

        EraEngine engine;
        auto* const evaluator = engine.getExpressionEvaluator();
        auto* const characters = engine.getVariableStorage();
        QString error;
        QObject::connect(evaluator, &ExpressionEvaluator::evaluationError, &engine,
                         [&](const QString&, const QString& message) { error = message; });
        const auto lookup = parse("GETSPCHARA(4294967297)");
        const auto sideEffect = parse("GETSPCHARA(FLAG:0++)");
        const auto eval = [&](const QSharedPointer<ExpressionNode>& ast) {
            error.clear();
            return ast ? evaluator->evaluate(*ast, characters) : QVariant();
        };
        const auto expect = [&](qint64 index, const QString& reason) {
            const QVariant got = eval(lookup);
            check(got.isValid() && got.toLongLong() == index && error.isEmpty(), reason);
        };
        check(!eval(sideEffect).isValid() && error.contains("GETSPCHARA")
                  && error.contains(QStringLiteral("使用SP角色"))
                  && eval(parse("FLAG:0")).toLongLong() == 0,
              "GETSPCHARA gates before evaluating a side-effecting argument");
        check(engine.setConfigValue("Allow SP Characters", "YES"), "set English SP config alias");
        expect(-1, "GETSPCHARA on an empty list returns -1");

        characters->addSpChara(1);
        characters->addChara(1);
        characters->addChara(1);
        for (int i = 0; i < 3; ++i)
            characters->writeIntByName("NO", {i}, 4294967297LL, eravar::kGlobalScope);
        check(characters->isSpChara(0) && !characters->isSpChara(1),
              "GETSPCHARA fixture distinguishes Qt SP registration from live CFLAG");
        expect(-1, "GETSPCHARA skips registered SP characters with zero CFLAG:0");
        characters->setCharaInt("CFLAG", 1, 0, -1);
        characters->setCharaInt("CFLAG", 2, 0, 1);
        expect(1, "GETSPCHARA uses live 64-bit NO and returns the first nonzero CFLAG:0 match");
        characters->setCharaInt("CFLAG", 1, 0, 0);
        expect(2, "GETSPCHARA immediately observes CFLAG:0 being cleared");
        characters->writeIntByName("NO", {2}, 1, eravar::kGlobalScope);
        expect(-1, "GETSPCHARA immediately observes NO changing");

        QTemporaryDir configDir;
        QFile fixed(configDir.filePath("_fixed.config"));
        const QByteArray fixedConfig = "CompatiSPChara:NO\n";
        check(fixed.open(QIODevice::WriteOnly)
                  && fixed.write(fixedConfig) == fixedConfig.size(),
              "write fixed config with alternate SP key spelling");
        fixed.close();
        engine.mergeConfig(fixed.fileName(), 2);
        check(!eval(lookup).isValid() && error.contains("GETSPCHARA"),
              "fixed SP config disables GETSPCHARA despite the enabled alias");
    }

    // C# Creator.Method.cs:3094-3108,3121-3127,3170-3190.
    // Invalid math must emit a diagnostic and return no value, never numeric zero.
    {
        QStringList errors;
        const auto connection = QObject::connect(&ev, &ExpressionEvaluator::evaluationError,
            [&errors](const QString&, const QString& message) { errors.append(message); });
        const auto rejects = [&](const QString& expression, const QString& message) {
            errors.clear();
            const auto ast = parse(expression);
            const QVariant value = ast ? ev.evaluate(*ast, &storage) : QVariant();
            check(ast && !value.isValid() && errors.size() == 1 && errors.first().contains(message),
                  expression + " rejects with " + message);
        };
        rejects("LOG(0)", "LOG函数: 第1个参数被是0或0以下的值(0)");
        rejects("LOG(-1)", "0或0以下的值(-1)");
        rejects("LOG10(0)", "LOG10函数: 第1个参数被是0或0以下的值(0)");
        rejects("LOG10(-1)", "0或0以下的值(-1)");
        rejects("SQRT(-1)", "SQRT函数: 第1个参数被是负值(-1)");
        rejects("POWER(0, -1)", "计算结果为无限大");
        rejects("POWER(2, 1024)", "计算结果为无限大");
        rejects("POWER(2, 63)", "超出64位带符号整数的范围");
        rejects("POWER(-2, 63)", "超出64位带符号整数的范围");
        // Largest Int64 rounds to 2^63 as double and is also rejected by C#.
        rejects("POWER(9223372036854775807, 1)", "超出64位带符号整数的范围");
        storage.setGlobalInt1DInCurrentFrame("SIDE", 0, 0);
        rejects("LOG(SIDE++)", "0或0以下的值(0)");
        check(storage.getGlobalInt1DInCurrentFrame("SIDE", 0) == 1, "LOG evaluates its argument once");
        errors.clear();
        check(num("SQRT(0)") == 0 && num("LOG(1)") == 0 && num("LOG10(1)") == 0,
              "valid zero results are preserved");
        check(num("POWER(2, -1)") == 0 && num("POWER(0, 0)") == 1
                  && num("POWER(-2, 3)") == -8
                  && num("POWER(2, 62)") == Q_INT64_C(4611686018427387904),
              "POWER preserves truncation, zero exponent, sign and in-range large values");
        check(errors.isEmpty(), "valid math produces no diagnostic");
        QObject::disconnect(connection);
    }
    // =====================================================================
    qDebug() << "\n5) 求值：扩展字符转换、宿主默认值与编码诊断";
    // SAVENOS()（式中函数）：对齐 C# GetSaveNosMethod —— 返回 Config.SaveDataNos
    // （默认 20），**不碰任何文件**。此前这里被实现成「把 NOS 数组写进
    // sav/nos.dat 并返回 1」，与 C# 语义不符（C# 全库没有 nos.dat）。
    check(num("SAVENOS()") == 20, "SAVENOS() == 20（Config.SaveDataNos 默认值）");
    check(num("PRINTCPERLINE()") == 3, "PRINTCPERLINE() == 3（Config.PrintCPerLine 默认值）");
    check(str("TOFULL(\"｡｢｣､･ｦｧｨｩｪｫｬｭｮｯｰｱｲｳｴｵｶｷｸｹｺｻｼｽｾｿﾀﾁﾂﾃﾄﾅﾆﾇﾈﾉﾊﾋﾌﾍﾎﾏﾐﾑﾒﾓﾔﾕﾖﾗﾘﾙﾚﾛﾜﾝ\")")
              == QStringLiteral("。「」、・ヲァィゥェォャュョッーアイウエオカキクケコサシスセソタチツテトナニヌネノハヒフヘホマミムメモヤユヨラリルレロワン"),
          "TOFULL: complete halfwidth punctuation and kana repertoire");
    check(str("TOHALF(\"。「」、・ヲァィゥェォャュョッーアイウエオカキクケコサシスセソタチツテトナニヌネノハヒフヘホマミムメモヤユヨラリルレロワン\")")
              == QStringLiteral("｡｢｣､･ｦｧｨｩｪｫｬｭｮｯｰｱｲｳｴｵｶｷｸｹｺｻｼｽｾｿﾀﾁﾂﾃﾄﾅﾆﾇﾈﾉﾊﾋﾌﾍﾎﾏﾐﾑﾒﾓﾔﾕﾖﾗﾘﾙﾚﾛﾜﾝ"),
          "TOHALF: complete fullwidth punctuation and kana repertoire");
    check(str("TOFULL(\"ｶﾞｷﾞｸﾞｹﾞｺﾞｻﾞｼﾞｽﾞｾﾞｿﾞﾀﾞﾁﾞﾂﾞﾃﾞﾄﾞﾊﾞﾋﾞﾌﾞﾍﾞﾎﾞﾊﾟﾋﾟﾌﾟﾍﾟﾎﾟｳﾞ\")")
              == QStringLiteral("ガギグゲゴザジズゼゾダヂヅデドバビブベボパピプペポヴ"),
          "TOFULL composes voiced and semi-voiced kana");
    check(str("TOHALF(\"ガギグゲゴザジズゼゾダヂヅデドバビブベボパピプペポヴ\")")
              == QStringLiteral("ｶﾞｷﾞｸﾞｹﾞｺﾞｻﾞｼﾞｽﾞｾﾞｿﾞﾀﾞﾁﾞﾂﾞﾃﾞﾄﾞﾊﾞﾋﾞﾌﾞﾍﾞﾎﾞﾊﾟﾋﾟﾌﾟﾍﾟﾎﾟｳﾞ"),
          "TOHALF expands voiced and semi-voiced kana");
    check(str("TOFULL(\"ﾞﾟｱﾞ 漢字が①😀\")") == QStringLiteral("゛゜ア゛　漢字が①😀"),
          "TOFULL preserves uncomposable voice marks and unrelated Unicode");
    check(str("TOHALF(\"゛゜ガパ　漢字が①😀\")") == QStringLiteral("ﾞﾟｶﾞﾊﾟ 漢字が①😀"),
          "TOHALF handles combining marks without normalizing unrelated Unicode");
    check(str("TOFULL(\"\")").isEmpty() && str("TOHALF(\"\")").isEmpty(),
          "width conversion preserves empty strings");
    check(str("MONEYSTR(100)") == QString::fromUtf8("100円"), "MONEYSTR(100) == 100円（单位在后）");
    // 运行期求值**不处理编码问题**：语言编码表示不了某个字符时，只是拿不到宽度，
    // 不是「编码故障」，不得往 stderr 刷告警（文本编码只在装载/读取期间转换，
    // 之后整条链路只处理 Qt 原生字符）。
    {
        static int g_encWarnings = 0;
        g_encWarnings = 0;
        QtMessageHandler prev = qInstallMessageHandler(
            [](QtMsgType, const QMessageLogContext&, const QString& message) {
                if (message.contains(QLatin1String("TextCodecUtil"))) ++g_encWarnings;
            });
        const qint64 width = num(QStringLiteral("STRLENS(\"%1\")").arg(QString::fromUtf8("你")));
        qInstallMessageHandler(prev);
        check(width >= 1, QString("STRLENS(简体字) 仍有取值（得到 %1）").arg(width));
        check(g_encWarnings == 0, "运行期求值不刷编码告警（LangManager 字节长度）");
    }

    // =====================================================================
    qDebug() << "\n6) 求值：变量默认尺寸 / 宿主配置 / CSV 与 ERD 装载";
    check(num("VARSIZE(\"FLAG\")") == 10000, "VARSIZE(\"FLAG\") == 10000（默认表）");

    {
        int calls = 0;
        const QString kMoney = QString::fromUtf8("お金の単位");
        const QString kMax   = QString::fromUtf8("最大所持数");
        ev.setConfigProvider([&calls, kMoney, kMax](const QString& key, QString& value) {
            ++calls;
            if (key == kMoney) { value = QString::fromUtf8("円"); return true; }
            if (key == kMax)   { value = QStringLiteral("999"); return true; }
            return false;
        });
        check(str("GETCONFIGS(\"お金の単位\")") == QString::fromUtf8("円"), "GETCONFIGS 命中配置");
        check(num("GETCONFIG(\"最大所持数\")") == 999, "GETCONFIG 解析为整数");
        check(num("GETCONFIG(\"不存在\")") == 0, "GETCONFIG 未命中 -> 0");
        check(calls > 0, "配置回调被调用");
    }

    {
        // GETNUM：CSV 常量名 -> 下标
        QTemporaryDir tmp;
        const QString csvDir = tmp.filePath(QStringLiteral("CSV"));
        QDir().mkpath(csvDir);
        QFile f(QDir(csvDir).absoluteFilePath(QStringLiteral("FLAG.csv")));
        if (f.open(QIODevice::WriteOnly | QIODevice::Text)) {
            QTextStream ts(&f);
            ts.setEncoding(QStringConverter::Utf8);
            ts << "; c\n時間停止,10\n甲,0\n現在位置,1234\n";
        }
        ConstantTable ct;
        ct.loadCsvDirectory(csvDir, false);
        ev.setConstantTable(&ct);
        check(num("GETNUM(FLAG, \"現在位置\")") == 2, "GETNUM(FLAG,\"現在位置\") == 2");
        check(num("GETNUM(FLAG, \"未知\")") == -1, "GETNUM 未命中 -> -1");
        check(num("GETNUMB(\"FLAG\", \"現在位置\")") == 2, "GETNUMB string variable name");
        check(str("ERDNAME(FLAG, 2)").isEmpty(), "ERDNAME does not use built-in CSV tables");
        ev.setConstantTable(nullptr);
    }

    {
        // Real disk -> header declarations -> ERD dictionaries -> expression execution.
        // C# ErhLoader.cs:295-330, ConstantData.cs:721-756,830-874;
        // Creator.Method.cs:3803-3818 (GETNUMB uses the ERD keyword dictionary).
        QTemporaryDir game;
        QDir().mkpath(game.filePath("ERB/names"));
        QDir().mkpath(game.filePath("ERB/z-aliases"));
        QDir().mkpath(game.filePath("CSV"));
        const auto write = [&](const QString& path, const QByteArray& bytes) {
            QFile file(game.filePath(path));
            check(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(), path);
        };
        write("CSV/GameBase.csv", "; ERD contract fixture\n");
        write("CSV/ABL.csv", "2,Skill\n");
        // File order is deliberately opposite to template NO order (review regression).
        // ConstantData.loadCharacterDataFile:1459 / LoadData:702-713: NO 7 owns Ally.
        write("CSV/Chara1.csv", "NO,9\nNAME,Bob\nCALLNAME,Ally\nNICKNAME,Boss\nMASTERNAME,Ali\n");
        write("CSV/Chara2.csv", "NO,7\nNAME,Alice\nCALLNAME,Ally\nNICKNAME,Ali\nMASTERNAME,Boss\n");
        write("ERB/G.ERH", "#DIM FOO,3\n#DIM ERD_BAR,3,3\n#DIM CUBE,3,3,3\n#DIM MISSING,3\n#DIMS WORDS,3,3\n#DIM CHARADATA UC,3\n#DIM CHARADATA UC2,3,3\n");
        write("ERB/MAIN.ERB", R"ERB(@SYSTEM_TITLE
PRINTL ERD fixture
QUIT
@GETNUMB_CONTRACT
#DIM PRIVATE_NUMBER
PRINTVL GETNUMB("CHARANUM", "unknown")
A:0 = GETNUMB("CHARANUM", "unknown")
A:1 = GETNUMB("NO", "unknown")
A:2 = GETNUMB("NAME", "Alice")
A:3 = GETNUMB("CALLNAME", "Ally")
A:4 = GETNUMB("NAME", "Ally")
A:5 = GETNUMB("CALLNAME", "Alice")
A:6 = GETNUMB("NAME", "Ali")
A:7 = GETNUMB("CALLNAME", "Boss")
A:8 = GETNUMB("NAME", "unknown")
A:9 = GETNUMB("CALLNAME", "alice")
A:10 = GETNUMB("ABL", "Skill")
A:11 = GETNUMB("FOO", "One")
A:12 = GETNUMB("FOO", "Uno")
A:13 = GETNUMB("PRIVATE_NUMBER", "unknown")
A:14 = GETNUMB("NAME", "Bob")
A:15 = GETNUMB("RELATION", "Ally")
PRINTVL GETNUMB("NAME", "Ally")
PRINTVL GETNUMB("CALLNAME", "Ally")
PRINTVL GETNUMB("RELATION", "Ally")
A:16 = GETNUMB("RELATION", "Boss")
A:17 = GETNUMB("RELATION", "Ali")
RETURN
@ERD_INDEX_CONTRACT
FOO:0 = 11
FOO:1 = 42
A:20 = FOO:One
FOO:Uno = 43
A:21 = FOO:"One"
ERD_BAR:Row2:Column1 = 51
A:22 = ERD_BAR:2:1
ERD_BAR:"Row2":@"Column1" = 52
A:23 = ERD_BAR:@"Row2":"Column1"
CUBE:Plane1:Row1:Depth2 = 61
A:24 = CUBE:1:1:2
CUBE:@"Plane1":"Row1":@"Depth2" = 62
A:25 = CUBE:"Plane1":@"Row1":"Depth2"
WORDS:Row2:Column1 '= "word"
A:27 = STRLENS(WORDS:@"Row2":"Column1")
ERD_BAR:Shared:Shared = 71
A:26 = ERD_BAR:0:2
UC:One = 81
A:28 = UC:0:"One"
UC:0:@"One" = 82
A:29 = UC:@"One"
UC2:0:Row2:Column1 = 91
A:30 = UC2:0:"Row2":@"Column1"
UC2:0:Row2:Column1 = 92
A:31 = UC2:0:@"Row2":"Column1"
RETURN
@GETNUMB_UNKNOWN
A:0 = GETNUMB("NOT_A_VARIABLE", "unknown")
RETURN
@GETNUMB_OTHER_SCOPE
A:0 = GETNUMB("PRIVATE_NUMBER", "unknown")
RETURN
)ERB");
        write("ERB/names/foo.erd", "0,Zero\n1,One\n2,Two\n3,Outside\n-1,Negative\n");
        // Same index, distinct keyword in a second file: both forward aliases survive.
        write("ERB/z-aliases/FOO.ERD", "1,Uno\n2,Second\n");
        write("ERB/ERD_BAR@1.ERD", "0,Row0\n2,Row2\n");
        write("ERB/names/ERD_BAR@1.ERD", "0,Shared\n");
        write("ERB/names/ERD_BAR@2.ERD", "2,Shared\n");
        write("ERB/UC.ERD", "1,One\n");
        write("ERB/UC2@1.ERD", "2,Row2\n");
        write("ERB/UC2@2.ERD", "1,Column1\n");
        write("ERB/WORDS@1.ERD", "2,Row2\n");
        write("ERB/WORDS@2.ERD", "1,Column1\n");
        write("ERB/ERD_BAR@2.ERD", "1,Column1\n");
        write("ERB/CUBE@1.ERD", "1,Plane1\n");
        write("ERB/CUBE@2.ERD", "1,Row1\n");
        write("ERB/CUBE@3.ERD", "2,Depth2\n");
        // A file alone cannot register a built-in variable as a user ERD table.
        write("ERB/ABL.ERD", "2,NotRegistered\n");
        const auto verify = [&](EraEngine& engine) {
            const auto value = [&](const QString& expression) {
                const auto ast = parse(expression);
                check(bool(ast), expression + " parses");
                return ast ? engine.getExpressionEvaluator()->evaluate(
                    *ast, engine.getVariableStorage()).toString() : QStringLiteral("<null>");
            };
            // Execute loaded ERB, including the review's PRINTVL scalar reproducer.
            auto* runner = engine.getScriptRunner();
            runner->setStepLimit(1000);
            engine.getParseTable()->setEntryPoint("GETNUMB_CONTRACT");
            check(runner->runToCompletion() == ExecState::Halt, "GETNUMB contract script halts normally");
            const QList<qint64> expected = {-1, -1, 7, 7, 7, 7, 7, 7, -1, -1, 2, 1, 1, -1, 9, 7, 7, 7};
            for (int i = 0; i < expected.size(); ++i)
                check(engine.getVariableStorage()->getSystemVariable("A", i) == expected.at(i),
                      QStringLiteral("GETNUMB script A:%1 == %2").arg(i).arg(expected.at(i)));
            for (const QString& entry : {QStringLiteral("GETNUMB_UNKNOWN"), QStringLiteral("GETNUMB_OTHER_SCOPE")}) {
                QString diagnostic;
                const auto connection = QObject::connect(runner, &ScriptRunner::errorOccurred,
                    [&](const QString& message) { diagnostic = message; });
                engine.getParseTable()->setEntryPoint(entry);
                check(runner->runToCompletion() == ExecState::Error, entry + " rejects unknown token");
                check(diagnostic.contains(QStringLiteral("不是变量名")), entry + " variable-name diagnostic");
                QObject::disconnect(connection);
            }
            engine.getVariableStorage()->addChara(7);
            engine.getVariableStorage()->setSystemVariable("TARGET", 0, 0);
            engine.getParseTable()->setEntryPoint("ERD_INDEX_CONTRACT");
            check(runner->runToCompletion() == ExecState::Halt, "loaded ERD keyword reads and writes halt normally");
            const QList<qint64> indexValues = {42, 43, 51, 52, 61, 62, 71};
            for (int i = 0; i < indexValues.size(); ++i)
                check(engine.getVariableStorage()->getSystemVariable("A", 20 + i) == indexValues.at(i),
                      QStringLiteral("ERD keyword script A:%1 == %2").arg(20 + i).arg(indexValues.at(i)));
            check(engine.getVariableStorage()->getSystemVariable("A", 27) == 4,
                  "multidimensional string array uses ERD keywords");
            for (int i = 0; i < 4; ++i)
                check(engine.getVariableStorage()->getSystemVariable("A", 28 + i)
                          == QList<qint64>{81, 82, 91, 92}.at(i),
                      QStringLiteral("CHARADATA ERD with explicit/implicit character A:%1").arg(28 + i));
            for (const ParseDiagnostic& diagnostic : engine.getParseTable()->parseDiagnostics().all())
                check(!diagnostic.message.contains(QStringLiteral("字符串下标")),
                      "valid ERD literal indices have no unknown-keyword diagnostic");
            check(engine.constantTable().indexForVariable("UC2", "Row2", 0, 2) == 2
                      && engine.constantTable().indexForVariable("UC2", "Column1", 1, 2) == 1,
                  "CHARADATA ERD lookup accounts for an omitted character argument");
            check(engine.constantTable().indexForVariable("UC", "One", 0, 2) == -1,
                  "explicit character ID does not use the element ERD dictionary");
            check(engine.constantTable().indexForVariable("ERD_BAR", "Row2", 1, 2) == -1,
                  "ERD keyword is not resolved from another dimension");
            check(engine.constantTable().indexForVariable("ERD_BAR", "Shared", 0, 2) == 0
                      && engine.constantTable().indexForVariable("ERD_BAR", "Shared", 1, 2) == 2,
                  "same ERD keyword can have different indices in each dimension");
            check(value("ERDNAME(FOO,1)") == "One", "ERD 1D from nested lowercase filename");
            check(value("GETNUMB(\"FOO\",\"One\")") == "1", "GETNUMB real ERD keyword");
            check(value("GETNUMB(\"FOO\",\"Uno\")") == "1", "GETNUMB cross-file ERD alias");
            check(value("GETNUM(FOO,\"One\")") == "1", "GETNUM real ERD keyword");
            check(value("GETNUM(FOO,\"Uno\")") == "1", "GETNUM cross-file ERD alias");
            for (const char* keyword : {"Unknown", "one", "Outside", "Negative", ""}) {
                check(value(QStringLiteral("GETNUMB(\"FOO\",\"%1\")").arg(keyword)) == "-1",
                      QStringLiteral("GETNUMB missing/case-sensitive/out-of-bounds keyword: %1").arg(keyword));
                check(value(QStringLiteral("GETNUM(FOO,\"%1\")").arg(keyword)) == "-1",
                      QStringLiteral("GETNUM missing/case-sensitive/out-of-bounds keyword: %1").arg(keyword));
            }
            check(value("ERDNAME(ERD_BAR,2,1)") == "Row2", "ERD 2D @1");
            check(value("ERDNAME(ERD_BAR,1,2)") == "Column1", "ERD 2D @2");
            check(value("ERDNAME(CUBE,1,1)") == "Plane1", "ERD 3D @1");
            check(value("ERDNAME(CUBE,1,2)") == "Row1", "ERD 3D @2");
            check(value("ERDNAME(CUBE,2,3)") == "Depth2", "ERD 3D @3");
            for (const char* expression : {
                     "ERDNAME(ABL,2)", "ERDNAME(MISSING,1)", "ERDNAME(FOO,-1)",
                     "ERDNAME(FOO,3)", "ERDNAME(FOO,2147483648)", "ERDNAME(ERD_BAR,1,1)",
                     "ERDNAME(ERD_BAR,2)", "ERDNAME(ERD_BAR,2,3)", "ERDNAME(FOO,1,1)"})
                check(value(expression).isEmpty(), QString::fromLatin1(expression) + " -> empty");
        };
        const auto verifyCleared = [&](EraEngine& engine) {
            check(engine.constantTable().erdNameAt("FOO", 1).isEmpty(), "stale reverse ERD entry cleared");
            for (const char* expression : {"GETNUMB(\"FOO\",\"One\")", "GETNUMB(\"FOO\",\"Uno\")",
                                          "GETNUM(FOO,\"One\")", "GETNUM(FOO,\"Uno\")"}) {
                const auto ast = parse(QString::fromLatin1(expression));
                check(bool(ast), QString::fromLatin1(expression) + " parses after reload");
                check(ast && engine.getExpressionEvaluator()->evaluate(
                          *ast, engine.getVariableStorage()).toLongLong() == -1,
                      QString::fromLatin1(expression) + " stale forward ERD entry cleared");
            }
        };
        EraEngine engine;
        engine.setGameDirectory(game.path());
        verify(engine);
        engine.getExecutionEngine()->getErbLoader().setParallelLoad(false);
        engine.reload();
        verify(engine);   // The serial loader must publish ERD before AST construction too.
        // Reload must replace tables, including when UseERD is disabled.
        write("emuera.config", QStringLiteral("ERD機能を利用する:NO\n").toUtf8());
        engine.reload();
        verifyCleared(engine);
        write("emuera.config", QStringLiteral("ERD機能を利用する:YES\n").toUtf8());
        QEventLoop loop;
        QTimer timeout;
        timeout.setSingleShot(true);
        bool loaded = false;
        QObject::connect(&engine, &EraEngine::scriptsLoaded, &loop, [&](bool ok) {
            loaded = ok;
            loop.quit();
        });
        QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
        timeout.start(20000);
        engine.reloadAsync();
        loop.exec();
        check(loaded, "async real ERD fixture loaded");
        if (loaded) verify(engine);
        // clear() must discard both maps, independently of directory reload.
        ConstantTable cleared = engine.constantTable();
        cleared.clear();
        check(cleared.erdNameAt("FOO", 1).isEmpty(), "clear removes reverse ERD names");
        check(cleared.indexForVariable("FOO", "One") == -1 &&
              cleared.indexForVariable("FOO", "Uno") == -1, "clear removes all forward ERD aliases");
        QFile::remove(game.filePath("ERB/names/foo.erd"));
        QFile::remove(game.filePath("ERB/z-aliases/FOO.ERD"));
        engine.reload();
        verifyCleared(engine);
        write("ERB/names/foo.erd", "1,Duplicate\n2,Duplicate\n");
        bool syncFailed = false;
        const auto failedConnection = QObject::connect(&engine, &EraEngine::scriptsLoaded,
            [&](bool ok) { syncFailed = !ok; });
        engine.reload();
        QObject::disconnect(failedConnection);
        check(syncFailed && engine.getParseTable()->scripts().isEmpty(),
              "duplicate ERD keyword fails synchronous loading before AST construction");
        loaded = true;
        timeout.start(20000);
        engine.reloadAsync();
        loop.exec();
        check(timeout.isActive() && !loaded && engine.getParseTable()->scripts().isEmpty(),
              "duplicate ERD keyword fails asynchronous loading before AST construction");
        timeout.stop();
    }

    // =====================================================================
    qDebug() << "\n6) 角色数据存档：FIND_CHARADATA / CHKCHARADATA";
    {
        // 语义来源：test/data/functions/FIND_CHARADATA.md（C# FindFilesMethod）
        // 与 CHKCHARADATA.md（C# CheckdataStrMethod）。
        //   FIND_CHARADATA(pattern="*") -> 返回 dat/chara_<pattern>.dat 的命中**个数**，
        //     并把去掉 chara_ 前缀 / .dat 后缀的保存名写进 RESULTS:0..；
        //   CHKCHARADATA(名) -> 0 可读 / 1 不存在 / 2 代码不同 / 3 版本不同 / 4 损坏，
        //     RESULTS:0 = 存档注释串（不存在时 "----"）。
        // eraFL 的自定角色一览靠这一对遍历 1000 个槽位；此前 FIND_CHARADATA 被当成
        // 「检索 CHARADATA 变量」实现，脚本传字符串式时恒 -1（IF 判真），
        // 于是 20 行按钮全打成 RESULTS 的残留值（实际显示成一片「眼鏡」）。
        QTemporaryDir tmp;
        QDir().mkpath(tmp.filePath(QStringLiteral("sav")));
        QDir().mkpath(tmp.filePath(QStringLiteral("dat")));
        const QDir datDir(tmp.filePath(QStringLiteral("dat")));
        const auto writeCharData = [&datDir](const QString& name, const QString& mes) {
            EraBinaryData::Document doc;
            doc.type = EraBinaryData::FileType::Character;
            doc.description = mes;
            QByteArray bytes;
            if (!EraBinaryData::encode(doc, bytes)) return false;
            QFile f(datDir.absoluteFilePath(QStringLiteral("chara_") + name + QStringLiteral(".dat")));
            return f.open(QIODevice::WriteOnly) && f.write(bytes) == bytes.size();
        };
        check(writeCharData(QStringLiteral("0"), QString::fromUtf8("アリス")), "写入 dat/chara_0.dat");
        check(writeCharData(QStringLiteral("-1"), QString::fromUtf8("モブ")), "写入 dat/chara_-1.dat");
        {   // 解码不出角色数据的坏文件：CHKCHARADATA 应报 4，而不是「不存在」
            QFile bad(datDir.absoluteFilePath(QStringLiteral("chara_broken.dat")));
            if (bad.open(QIODevice::WriteOnly)) bad.write("not an era dat", 13);
        }
        {   // 1808 旧容器（C# Emuera 写的那种）：内容完整，只是头里的版本号是 1808。
            // 现在可读 —— CHKCHARADATA 应报 0 并把注释串写进 RESULTS:0。
            EraBinaryData::Document doc;
            doc.type = EraBinaryData::FileType::Character;
            doc.description = QString::fromUtf8("旧档");
            QByteArray bytes;
            if (EraBinaryData::encode(doc, bytes)) {
                qToLittleEndian<quint32>(EraBinaryData::LegacyVersion1808, bytes.data() + 8);
                QFile oldVer(datDir.absoluteFilePath(QStringLiteral("chara_old.dat")));
                if (oldVer.open(QIODevice::WriteOnly)) oldVer.write(bytes);
            }
        }
        {   // 不认识的容器版本（1808/1809 之外）：仍要报 3（版本不同），不是「损坏」。
            // 夹具写成**完整**的档（只改头里的版本字段）：探针与 decode() 共用同一个
            // 16 字节头读法，截断的文件本来就该算「损坏」，不是「版本不同」。
            EraBinaryData::Document doc;
            doc.type = EraBinaryData::FileType::Character;
            doc.description = QString::fromUtf8("未来档");
            QByteArray bytes;
            if (EraBinaryData::encode(doc, bytes)) {
                qToLittleEndian<quint32>(1810, bytes.data() + 8);
                QFile future(datDir.absoluteFilePath(QStringLiteral("chara_future.dat")));
                if (future.open(QIODevice::WriteOnly)) future.write(bytes);
            }
        }

        VariableStorage st;
        ExpressionEvaluator cev;
        cev.setLanguageEncoding(TextEncoding::ShiftJis);
        cev.setSaveDirectory(tmp.filePath(QStringLiteral("sav")));   // 角色数据目录 = <tmp>/dat
        const auto cnum = [&](const QString& text) -> qint64 {
            auto n = parse(text);
            return n ? cev.evaluate(*n, &st).toLongLong() : -999999;
        };
        const auto results = [&st](int i) {
            return st.getGlobalStr1D(QStringLiteral("RESULTS"), i, eravar::kGlobalScope);
        };

        check(cnum("FIND_CHARADATA()") == 5, "FIND_CHARADATA() == 5（含坏文件：C# 只按文件名计数）");
        check(!results(0).contains(QLatin1String("chara_")) && !results(0).endsWith(QLatin1String(".dat")),
              "RESULTS 是保存名，不带 chara_ 前缀 / .dat 后缀");

        check(cnum("FIND_CHARADATA(\"0\")") == 1, "FIND_CHARADATA(0) == 1");
        check(results(0) == QStringLiteral("0"), "FIND_CHARADATA(0) -> RESULTS:0 == 0");
        check(cnum("FIND_CHARADATA(\"9\")") == 0, "FIND_CHARADATA(9) == 0（无此存档）");

        check(cnum("CHKCHARADATA(\"0\")") == 0, "CHKCHARADATA(0) == 0（可读）");
        check(results(0) == QString::fromUtf8("アリス"), "CHKCHARADATA 把注释串写进 RESULTS:0");
        check(cnum("CHKCHARADATA(\"9\")") == 1 && results(0) == QStringLiteral("----"),
              "CHKCHARADATA 不存在 -> 1 / ----");
        check(cnum("CHKCHARADATA(\"broken\")") == 4, "CHKCHARADATA 坏文件 -> 4");
        check(cnum("CHKCHARADATA(\"old\")") == 0 && results(0) == QString::fromUtf8("旧档"),
              "CHKCHARADATA 1808 旧容器 -> 0 可读（读侧兼容，写侧仍是 1809）");
        check(cnum("CHKCHARADATA(\"future\")") == 3 && results(0) == QString::fromUtf8("存档版本不同"),
              "CHKCHARADATA 不认识的容器版本（1810）-> 3（不是「损坏」）");

        // 回归点：FINDCHARA 仍是「检索角色变量」，不受上面改动影响
        check(cnum("FINDCHARA(NAME, \"X\")") == -1, "FINDCHARA 仍按变量检索（无匹配 -> -1）");
    }
    // MOVETEXTBOX takes coordinates, RESUMETEXTBOX only restores the textbox.
    {
        ExpressionEvaluator input;
        bool resume = false;
        int calls = 0;
        QList<int> rect;
        input.setMouseButtonProvider([] { return QStringLiteral("42"); });
        input.setTextboxPositionHandler([&](bool restore, int x, int y, int width) {
            resume = restore;
            rect = {x, y, width};
            ++calls;
        });
        const auto call = [&](const QString& text) {
            auto ast = parse(text);
            return ast ? input.evaluate(*ast, &storage) : QVariant();
        };
        check(call("MOUSEB()").toString() == "42", "MOUSEB reads backend pointing state");
        check(call("MOVETEXTBOX(12, 34, 120)").toLongLong() == 1
                  && !resume && rect == QList<int>({12, 34, 120}) && calls == 1,
              "MOVETEXTBOX forwards all coordinates and returns 1");
        check(call("RESUMETEXTBOX()").toLongLong() == 1 && resume && calls == 2,
              "RESUMETEXTBOX accepts no arguments and restores the textbox");
        check(!call("MOVETEXTBOX(0, 0)").isValid(), "MOVETEXTBOX requires all three arguments");
        check(!call("RESUMETEXTBOX(0, 0, 0)").isValid(), "RESUMETEXTBOX rejects the MOVETEXTBOX signature");
        check(!call("MOVETEXTBOX(0, 0, \"120\")").isValid(), "MOVETEXTBOX requires integer width");
        check(!call("MOUSEB(0)").isValid(), "MOUSEB takes no arguments");
    }

    // C# HotkeyState.cs:46-61: initialization, bounds and independent state.
    {
        ExpressionEvaluator hotkeys;
        QString error;
        QObject::connect(&hotkeys, &ExpressionEvaluator::evaluationError,
                         [&error](const QString&, const QString& message) { error = message; });
        const auto call = [&](const QString& text) {
            error.clear();
            auto ast = parse(text);
            return ast ? hotkeys.evaluate(*ast, &storage) : QVariant();
        };
        check(!call("HOTKEY_STATE(0, 1)").isValid()
                  && error == QStringLiteral("use HOTKEY_STATE_INIT before using HOTKEY_STATE"),
              "HOTKEY_STATE 未初始化时报告 C# 原文错误");
        check(call("HOTKEY_STATE_INIT(3)").isValid() && error.isEmpty(),
              "HOTKEY_STATE_INIT 成功分配数组");
        check(call("HOTKEY_STATE(2, 9223372036854775807)").toLongLong() == 0 && error.isEmpty(),
              "HOTKEY_STATE 接受末尾下标与 64 位值，返回 0");
        check(!call("HOTKEY_STATE(3, 1)").isValid() && error.contains("index out of range"),
              "HOTKEY_STATE 拒绝上界外写入");
        check(!call("HOTKEY_STATE(-1, 1)").isValid() && error.contains("index out of range"),
              "HOTKEY_STATE 拒绝负下标");
        check(!call("HOTKEY_STATE_INIT(-1)").isValid() && error.contains("size out of range"),
              "HOTKEY_STATE_INIT 拒绝负长度");
        check(call("HOTKEY_STATE(2, 1)").isValid() && error.isEmpty(),
              "失败的 INIT 保留原状态数组");
        check(call("HOTKEY_STATE_INIT(1)").isValid() && error.isEmpty()
                  && !call("HOTKEY_STATE(1, 1)").isValid(),
              "重新 INIT 替换数组长度");
        check(call("HOTKEY_STATE_INIT(0)").isValid() && error.isEmpty(),
              "HOTKEY_STATE_INIT(0) 创建空数组");
        check(!call("HOTKEY_STATE(0, 1)").isValid() && error.contains("index out of range"),
              "空数组已初始化，写入报告越界而非未初始化");
        ExpressionEvaluator independent;
        auto ast = parse("HOTKEY_STATE(0, 1)");
        check(ast && !independent.evaluate(*ast, &storage).isValid(),
              "另一求值器不共享初始化状态");
        check(!call("HOTKEY_STATE(0)").isValid() && !error.isEmpty(),
              "HOTKEY_STATE 缺少值参数报错");
        check(!call("HOTKEY_STATE_INIT(\"3\")").isValid() && !error.isEmpty(),
              "HOTKEY_STATE_INIT 拒绝字符串参数");
    }

    // =====================================================================
    qDebug() << "\n7) EraParseTable 集成：函数校验告警";
    {
        ProcessState state;
        EraParseTable table(&state);
        VariableStorage st2;
        table.setVariableStorage(&st2);

        const AstResolver resolve = [&table](const QString& e) { return table.expressionAst(e); };
        const QStringList source = {
            QStringLiteral("@MAIN"),
            QStringLiteral("A = STRLENS(1)"),      // 类型错误（需要字符串）
            QStringLiteral("B = ABS()"),           // 参数过少
            QStringLiteral("C = NOSUCHFUNC(1)"),   // 未定义函数
            QStringLiteral("D = ABS(-1)"),         // 正常
            QStringLiteral("E = SUMARRAY(3)"),     // 需要变量
        };
        QList<LogicalLine> script;
        for (int i = 0; i < source.size(); ++i) {
            script.append(AstBuilder::build(source.at(i), ScriptPosition(QStringLiteral("t.ERB"), i, 0), resolve));
        }
        table.loadScript(QStringLiteral("t"), script);
        table.markLoadComplete();

        const QList<QString>& warns = table.parseWarnings();
        const QString joined = warns.join(QLatin1Char('\n'));
        check(table.parseWarningCount() >= 4,
              QString("校验告警 >= 4（实得 %1）").arg(table.parseWarningCount()));
        check(joined.contains(QStringLiteral("STRLENS")), "包含 STRLENS 类型告警");
        check(joined.contains(QStringLiteral("ABS")), "包含 ABS 参数过少告警");
        check(joined.contains(QStringLiteral("NOSUCHFUNC")), "包含未定义函数告警");
        check(joined.contains(QStringLiteral("SUMARRAY")), "包含 SUMARRAY 变量告警");
        check(!joined.contains(QStringLiteral("ABS(-1)")), "正常调用 ABS(-1) 不产生告警");
    }

    qDebug() << "\n====================================================";
    if (g_failures == 0) {
        qDebug() << "[SUCCESS] built-in function tests passed";
        return 0;
    }
    qDebug() << "[FAILURE]" << g_failures << "check(s) failed";
    return 1;
}
} // namespace

// ===========================================================================
// 原 test_user_functions.cpp
// ===========================================================================
namespace user_functions {
/*
 * emuera —— Emuera（ERB 脚本引擎）的 Qt6 + QML/C++ 移植
 * Copyright (C) 2026  yigekuyou
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */
// ---------------------------------------------------------------------------
// test_user_functions.cpp
//
// 验证「用户自定义函数」在 AST 中的建模（对齐 C# FunctionLabelLine +
// ErbLoader.parseLabel / Process.callFunction）：
//   1. 形参归类 classifyUserParam（ARG / ARGS / 私有变量）
//   2. 标签两种语法的解析：@F(A,B) 与 @F, ARGS, ARG, ARGS:1
//   3. 声明节点：名字 / 形参表 / #FUNCTION(FIX_S) 返回类型 / #SINGLE 等 / 体区间
//   4. 作用域与参数绑定：CALL 语句调用 + 式中调用（表达式函数）
//   5. 固定形参之外的实参丢弃（装载期 Info）
// ---------------------------------------------------------------------------



static int g_failures = 0;

static void check(bool cond, const QString& what) {
    if (cond) qDebug().noquote() << "  [ok ]" << what;
    else { qDebug().noquote() << "  [FAIL]" << what; ++g_failures; }
}

static QList<LogicalLine> buildLines(EraParseTable& table, const QStringList& src) {
    const AstResolver resolve = [&table](const QString& e) { return table.expressionAst(e); };
    QList<LogicalLine> out;
    for (int i = 0; i < src.size(); ++i) {
        out.append(AstBuilder::build(src.at(i), ScriptPosition("test.ERB", i, 0), resolve));
    }
    return out;
}

// C# GetNonEventLabel selects one global declaration; the caller's file cannot
// change its body, parameter binding or private scope. Exercise both directory
// load indices and the direct-loader filename fallback, including synchronous
// expression calls and TRY-list return addresses.
static void testDuplicateFunctionCalls() {
    struct Case { QStringList body; bool jumps = false; bool method = false; };
    const QList<Case> cases = {
        {{"CALL TARGET(23)"}},
        {{"TRYCALL TARGET(23)"}},
        {{"CALLFORM TARGET(23)"}},
        {{"TRYCALLFORM TARGET(23)"}},
        {{"TRYCALLLIST", "FUNC MISSING", "FUNC TARGET(23)", "ENDFUNC"}},
        {{"JUMP TARGET(23)"}, true},
        {{"JUMPFORM TARGET(23)"}, true},
        {{"TRYJUMP TARGET(23)"}, true},
        {{"TRYJUMPFORM TARGET(23)"}, true},
        {{"TRYJUMPLIST", "FUNC MISSING", "FUNC TARGET(23)", "ENDFUNC"}, true},
        {{"FLAG:3 = TARGET(23)"}, false, true},
    };
    for (bool indexed : {false, true}) {
        for (bool bindBefore : {false, true}) {
            for (const Case& test : cases) {
                VariableStorage vars;
                ProcessState state;
                EraParseTable table(&state);
                ExecutionEngine engine(&vars, nullptr);
                ExpressionEvaluator evaluator;
                table.setVariableStorage(&vars);
                table.setExpressionEvaluator(&evaluator);
                engine.setParseTable(&table);
                engine.setExpressionEvaluator(&evaluator);
                ScriptRunner runner(&table, &engine, &state, &vars);
                runner.setExpressionEvaluator(&evaluator);
                runner.setTestBindBeforeEnter(bindBefore);
                runner.setStepLimit(200);
                // Explicit load order intentionally contradicts filename order.
                const QString winner = indexed ? "z-first.ERB" : "a-first.ERB";
                const QString caller = indexed ? "a-caller.ERB" : "z-caller.ERB";
                const auto load = [&](const QString& name, const QStringList& source, qint64 index) {
                    const auto built = table.buildScriptAst(name, source, name);
                    check(table.loadScript(name, built.lines, false, name, &built.scan, index),
                          "load duplicate-function fixture " + name);
                };
                QStringList target = {"@TARGET(VALUE:0)", "#DIM VALUE", "#DIM SCRATCH = 17"};
                if (test.method) target << "#FUNCTION";
                target << "FLAG:0 = VALUE" << "FLAG:1 = SCRATCH" << "GOTO DONE"
                       << "FLAG:0 = 998" << "$DONE" << "RETURN VALUE";
                load(winner, target, indexed ? 0 : -1);
                QStringList source = {"@MAIN"};
                if (test.jumps) source << "CALL DISPATCH" << "FLAG:2 = 1" << "RETURN" << "@DISPATCH";
                source << test.body << "FLAG:4 = 1" << "RETURN"
                       << "@TARGET(VALUE:0)" << "#DIM VALUE" << "#DIM SCRATCH = 99";
                if (test.method) source << "#FUNCTION";
                source << "FLAG:0 = 999" << "FLAG:1 = SCRATCH" << "$DONE" << "RETURN 999";
                load(caller, source, indexed ? 1 : -1);
                table.markLoadComplete();
                table.setEntryPoint("MAIN");
                const QString context = QString("%1 indexed=%2 bindBefore=%3")
                    .arg(test.body.join(" / ")).arg(indexed).arg(bindBefore);
                const UserFunctionDecl* info = table.userFunction("TARGET");
                check(info && info->script == winner, context + " selects global declaration");
                check(runner.runToCompletion() == ExecState::Halt, context + " terminates");
                check(vars.getFlag(0) == 23, context + " executes winner with bound private parameter");
                check(vars.getFlag(1) == 17, context + " uses winner's private initialization and GOTO scope");
                check(vars.getFlag(4) == (test.jumps ? 0 : 1), context + " preserves return address");
                if (test.jumps) check(vars.getFlag(2) == 1, context + " returns to dispatch caller");
                if (test.method) check(vars.getFlag(3) == 23, context + " returns expression result");
            }
        }
    }
}

int run_user_functions(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);

    testDuplicateFunctionCalls();

    qDebug() << "User-defined function (AST) test";
    qDebug() << "================================";

    // =====================================================================
    qDebug() << "\n1) 形参归类 classifyUserParam";
    {
        const UserParamDecl a = classifyUserParam(QStringLiteral("ARG"));
        check(a.target == UserParamTarget::Arg && a.index == 0 && a.type == OperandType::Int,
              "ARG -> Arg(0) Int");
        const UserParamDecl a3 = classifyUserParam(QStringLiteral("ARG:2"));
        check(a3.target == UserParamTarget::Arg && a3.index == 2, "ARG:2 -> Arg(2)");
        const UserParamDecl s = classifyUserParam(QStringLiteral("ARGS"));
        check(s.target == UserParamTarget::Args && s.index == 0 && s.type == OperandType::Str,
              "ARGS -> Args(0) Str");
        const UserParamDecl s1 = classifyUserParam(QStringLiteral("ARGS:1"));
        check(s1.target == UserParamTarget::Args && s1.index == 1, "ARGS:1 -> Args(1)");
        const UserParamDecl v = classifyUserParam(QStringLiteral("PNAME"));
        check(v.target == UserParamTarget::LocalVar && v.varName == QStringLiteral("PNAME"),
              "PNAME -> 私有变量");
    }

    // =====================================================================
    qDebug() << "\n2) 标签语法解析（两种形参写法）";
    {
        ProcessState state;
        EraParseTable table(&state);
        VariableStorage storage;
        table.setVariableStorage(&storage);

        const AstResolver resolve = [&table](const QString& e) { return table.expressionAst(e); };

        const LogicalLine paren = AstBuilder::build(
            QStringLiteral("@F(A, B)"), ScriptPosition(QStringLiteral("t.ERB"), 0, 0), resolve);
        check(paren.kind == LineKind::FunctionLabel && paren.labelName == QStringLiteral("F"),
              "@F(A, B) -> labelName == F");
        check(paren.labelArgs() == QStringList({QStringLiteral("A"), QStringLiteral("B")}),
              "@F(A, B) -> labelArgs == [A, B]");

        const LogicalLine comma = AstBuilder::build(
            QStringLiteral("@IN_ROOM_MEMBER, ARGS, ARG, ARGS:1, ARG:1"),
            ScriptPosition(QStringLiteral("t.ERB"), 0, 0), resolve);
        check(comma.labelName == QStringLiteral("IN_ROOM_MEMBER"),
              "@IN_ROOM_MEMBER, ARGS, ... -> labelName == IN_ROOM_MEMBER");
        check(comma.labelArgs()
                  == QStringList({QStringLiteral("ARGS"), QStringLiteral("ARG"),
                                  QStringLiteral("ARGS:1"), QStringLiteral("ARG:1")}),
              "逗号式形参表解析正确");

        const LogicalLine defv = AstBuilder::build(
            QStringLiteral("@K17_RS, ARGS, ARGS:1 = \"/\", ARG = 1"),
            ScriptPosition(QStringLiteral("t.ERB"), 0, 0), resolve);
        check(defv.labelName == QStringLiteral("K17_RS"), "带默认值的形参表 -> labelName == K17_RS");
        check(defv.labelArgs()
                  == QStringList({QStringLiteral("ARGS"), QStringLiteral("ARGS:1"),
                                  QStringLiteral("ARG")}),
              "默认值 '=' 被剥离（ARGS / ARGS:1 / ARG）");

        const LogicalLine noArg = AstBuilder::build(
            QStringLiteral("@PLAIN"), ScriptPosition(QStringLiteral("t.ERB"), 0, 0), resolve);
        check(noArg.labelName == QStringLiteral("PLAIN") && noArg.labelArgs().isEmpty(),
              "@PLAIN -> 无形参");
    }

    // =====================================================================
    qDebug() << "\n3) 声明节点（形参 / 返回类型 / 标志 / 体区间）";
    VariableStorage storage;
    ProcessState state;
    EraParseTable table(&state);
    ExecutionEngine engine(&storage, nullptr);
    engine.setParseTable(&table);
    ExpressionEvaluator evaluator;
    engine.setExpressionEvaluator(&evaluator);
    table.setExpressionEvaluator(&evaluator);
    table.setVariableStorage(&storage);
    ScriptRunner runner(&table, &engine, &state, &storage);
    runner.setExpressionEvaluator(&evaluator);
    QObject::connect(&state, &ProcessState::continueExecution,
                     &runner, &ScriptRunner::onContinueExecution);

    const QStringList src = {
        QStringLiteral("@MAIN"),                       // 0
        QStringLiteral("CALL STR_FN(3, \"hi\")"),       // 1  ARG<-3, ARGS<-"hi"
        QStringLiteral("AFTER_ARG = ARG"),                  // 2  ARG 应指向 LOCAL[0]
        QStringLiteral("AFTER_ARGS = STRLENS(ARGS)"),        // 3  ARGS 应指向 LOCALS[0]
        QStringLiteral("LOCAL = INT_FN(4)"),           // 4  式中调用
        QStringLiteral("RETURN"),                      // 5
        QStringLiteral("@STR_FN, ARG, ARGS"),          // 6  逗号式：arg0->ARG, arg1->ARGS
        QStringLiteral("OUT1 = ARG"),
        QStringLiteral("OUT2 = STRLENS(ARGS)"),                      // 7
        QStringLiteral("RETURN"),                      // 8
        QStringLiteral("@INT_FN(FIX_X)"),                  // 9  #FUNCTION
        QStringLiteral("#DIM FIX_X"),                      // 私有整型变量 -> Int
        QStringLiteral("#FUNCTION"),                   // 10
        QStringLiteral("RETURN FIX_X * 10"),               // 11
        QStringLiteral("@EVT()"),                      // 12 #SINGLE
        QStringLiteral("#SINGLE"),                     // 13
        QStringLiteral("RETURN")                       // 14
    };

    check(table.loadScript("main", buildLines(table, src)), "loadScript(main)");
    // 形参/返回类型要在 markLoadComplete（变量声明全部就绪）之后才定下来
    table.markLoadComplete();

    const UserFunctionDecl* strFn = table.userFunction("STR_FN");
    check(strFn != nullptr, "STR_FN 已注册");
    if (strFn) {
        check(strFn->paramCount() == 2, "STR_FN 形参 2 个");
        check(strFn->params.at(0).target == UserParamTarget::Arg
                  && strFn->params.at(0).index == 0, "形参0 -> ARG:0");
        check(strFn->params.at(1).target == UserParamTarget::Args
                  && strFn->params.at(1).index == 0, "形参1 -> ARGS:0");
        check(strFn->maxArgIndex == 0 && strFn->maxArgsIndex == 0, "maxArg/maxArgs 下标 == 0");
        check(!strFn->isMethod, "STR_FN 不是 #FUNCTION（语句函数）");
        check(strFn->labelLine == 6 && strFn->endLine == 9,
              QString("STR_FN 体区间 [%1, %2] == [6, 9]").arg(strFn->labelLine).arg(strFn->endLine));
    }

    const UserFunctionDecl* intFn = table.userFunction("INT_FN");
    check(intFn && intFn->isMethod && intFn->returnType == OperandType::Int,
          "INT_FN 是 #FUNCTION，返回 Int");
    check(intFn && intFn->paramCount() == 1 && intFn->params.at(0).target == UserParamTarget::LocalVar,
          "INT_FN 形参 FIX_X 归为私有变量");
    check(intFn && intFn->params.at(0).typeKnown && intFn->params.at(0).type == OperandType::Int,
          "INT_FN 形参 FIX_X 类型由 #DIM 回填为 Int（强类型）");

    const UserFunctionDecl* evt = table.userFunction("EVT");
    check(evt && evt->isSingle, "EVT 带 #SINGLE 标志");

    qDebug() << "\n4) 作用域与参数绑定（CALL 语句 + 式中调用）";
    table.setEntryPoint("MAIN");
    const ExecState st = runner.runToCompletion();
    check(st == ExecState::Halt, "执行到 Halt");
    check(storage.getGlobalInt1DInCurrentFrame("OUT1", 0) == 3, "ARG 收到第 1 个实参 3（ARG 目标）");
    check(storage.getGlobalInt1DInCurrentFrame("OUT2", 0) == 2,
          "ARGS 收到第 2 个实参 \"hi\"（STRLENS == 2）");
    check(storage.getLocalInt(0) == 40, "式中调用 INT_FN(4) -> 40（LOCAL 是用户函数局部槽）");

    check(storage.getGlobalInt1DInCurrentFrame("AFTER_ARG", 0) == 0, "CALL restores caller integer locals");
    check(storage.getGlobalInt1DInCurrentFrame("AFTER_ARGS", 0) == 0, "CALL restores caller string locals");

    // =====================================================================
    qDebug() << "\n5) Skia ConvertArg discards fixed surplus actuals";
    {
        VariableStorage vars;
        ProcessState ps;
        EraParseTable pt(&ps);
        ExecutionEngine ex(&vars, nullptr);
        ExpressionEvaluator ev;
        ex.setParseTable(&pt); ex.setExpressionEvaluator(&ev);
        pt.setVariableStorage(&vars); pt.setExpressionEvaluator(&ev);
        ScriptRunner run(&pt, &ex, &ps, &vars);
        run.setExpressionEvaluator(&ev); run.setStepLimit(1000);
        const auto program = QString::fromLatin1(R"ERB(@MAIN
FLAG:1 = FIXED(4, , SURPLUS(), "ignored")
CALL PLAIN(6, , SURPLUS())
CALLF FIXED(7, , SURPLUS(), "ignored")
CALLSTR "PLAIN(8, , SURPLUS())"
SAVESTR:0 '= "PLAIN"
CALLFORM %SAVESTR:0%(9, , SURPLUS())
FLAG:5 = -1
CALL ZERO(SURPLUS())
FLAG:6 = VAR_ARGS(1, 2, 3)
CALL VAR_PLAIN(1, 2, 3)
SAVESTR:0 '= "FIXED"
FLAG:8 = GETMETH(SAVESTR:0, 0, 3, , SURPLUS())
CALLFORMF %SAVESTR:0%(7, , SURPLUS(), "ignored")
FLAG:9 = GETMETH("fixed", 0, 2, , SURPLUS())
TRYCALL PLAIN(1, , SURPLUS())
REPEAT 2
  CALLSTR "PLAIN(8, , SURPLUS())"
REND
RETURN
@FIXED(ARG, ARG:1 = 2)
#FUNCTION
FLAG:2 = ARG * 10 + ARG:1
RETURNF FLAG:2
@PLAIN(ARG, ARG:1 = 2)
FLAG:3 = ARG * 10 + ARG:1
FLAG:4 += 1
RETURN
@ZERO
FLAG:5 = ARG
RETURN
@SURPLUS
#FUNCTION
FLAG:0 += 1
RETURNF 999
@VAR_ARGS(VARIADIC ARG)
#FUNCTION
RETURNF ARG:0 + ARG:1 + ARG:2
@VAR_PLAIN(VARIADIC ARG)
FLAG:7 = ARG:0 + ARG:1 + ARG:2
RETURN)ERB").split(u'\n');
        const AstResolver resolve = [&pt](const QString& text) { return pt.expressionAst(text); };
        QList<LogicalLine> lines;
        for (int i = 0; i < program.size(); ++i) {
            lines.append(AstBuilder::build(program.at(i), ScriptPosition("surplus.ERB", i + 1, 1), resolve));
        }
        check(pt.loadScript("surplus", lines), "load fixed surplus/variadic fixture");
        pt.markLoadComplete();
        const QHash<int, QString> expectedNotices{
            {2, QStringLiteral("函数 @FIXED 收到 4 个实参，声明了 2 个形参，丢弃 2 个多余实参")},
            {3, QStringLiteral("函数 @PLAIN 收到 3 个实参，声明了 2 个形参，丢弃 1 个多余实参")},
            {4, QStringLiteral("函数 @FIXED 收到 4 个实参，声明了 2 个形参，丢弃 2 个多余实参")},
            {9, QStringLiteral("函数 @ZERO 收到 1 个实参，声明了 0 个形参，丢弃 1 个多余实参")},
            {15, QStringLiteral("函数 @FIXED 收到 3 个实参，声明了 2 个形参，丢弃 1 个多余实参")},
            {16, QStringLiteral("函数 @PLAIN 收到 3 个实参，声明了 2 个形参，丢弃 1 个多余实参")},
        };
        QSet<int> reportedLines;
        for (const auto& diagnostic : pt.parseDiagnostics().all()) {
            if (!diagnostic.message.contains(QStringLiteral("多余实参"))) continue;
            check(diagnostic.severity == DiagSeverity::Info && diagnostic.effect == DiagEffect::ReportOnly
                  && diagnostic.code == QLatin1String(DiagCode::kArgCheck), "surplus is report-only info");
            check(diagnostic.file == QStringLiteral("surplus.ERB") && diagnostic.column == 1
                  && expectedNotices.value(diagnostic.line) == diagnostic.message
                  && !reportedLines.contains(diagnostic.line), "one located surplus notice with the discarded count");
            reportedLines.insert(diagnostic.line);
        }
        check(reportedLines.size() == expectedNotices.size(), "static surplus calls are reported once each");
        const auto* exprLine = pt.lineAt("surplus", 1);
        const auto* exprCall = exprLine && exprLine->arguments.size() > 1
            ? dynamic_cast<const FunctionNode*>(exprLine->arguments.at(1).ast.data()) : nullptr;
        check(exprCall && exprCall->arityError().isEmpty() && !exprLine->isError,
              "surplus info leaves the bound expression callable");
        const auto diagnosticCount = pt.parseDiagnostics().all().size();
        ParseDiagnostics dynamicExpressionDiagnostics;
        const auto dynamicExpression = pt.runtimeExpression("FIXED(1, 2, 3)", dynamicExpressionDiagnostics);
        check(dynamicExpression && dynamicExpressionDiagnostics.count(DiagSeverity::Info) == 1
              && dynamicExpressionDiagnostics.size() == 1,
              "runtime expression compilation returns surplus Info without rejecting the expression");
        ParseDiagnostics dynamicCallDiagnostics;
        const auto dynamicCall = pt.runtimeCommand("CALL PLAIN(1, 2, 3)", dynamicCallDiagnostics);
        check(!dynamicCall.isError && dynamicCallDiagnostics.count(DiagSeverity::Info) == 1
              && dynamicCallDiagnostics.size() == 1,
              "runtime CALL compilation returns surplus Info without rejecting the line");
        QList<ScriptDiagnostic> runtimeNotices;
        QObject::connect(&run, &ScriptRunner::diagnosticReported, &run,
            [&](const ScriptDiagnostic& diagnostic) { runtimeNotices.append(diagnostic); });
        pt.setEntryPoint("MAIN");
        check(run.runToCompletion() == ExecState::Halt, "all surplus calls complete");
        check(pt.parseDiagnostics().all().size() == diagnosticCount, "execution does not change the load diagnostics");
        const QHash<int, QString> expectedRuntime{
            {5, expectedNotices.value(3)}, {7, expectedNotices.value(3)},
            {13, expectedNotices.value(15)}, {14, expectedNotices.value(4)}, {18, expectedNotices.value(3)},
        };
        QSet<int> runtimeLines;
        for (const auto& diagnostic : runtimeNotices) {
            check(diagnostic.severity == DiagSeverity::Info && diagnostic.effect == DiagEffect::ReportOnly
                  && diagnostic.phase == DiagPhase::Runtime && diagnostic.code == QLatin1String(DiagCode::kArgCheck)
                  && diagnostic.file == QStringLiteral("surplus.ERB") && diagnostic.column == 1
                  && expectedRuntime.value(diagnostic.line) == diagnostic.message
                  && !runtimeLines.contains(diagnostic.line), "dynamic surplus reports once with original script position");
            runtimeLines.insert(diagnostic.line);
        }
        check(runtimeLines.size() == expectedRuntime.size(), "each dynamic surplus case reports runtime Info");
        check(vars.getFlag(0) == 0, "surplus expressions never execute");
        check(vars.getFlag(1) == 42 && vars.getFlag(2) == 22 && vars.getFlag(8) == 32 && vars.getFlag(9) == 22,
              "expression, CALLF and GETMETH keep the fixed prefix and default");
        check(vars.getFlag(3) == 82 && vars.getFlag(4) == 6,
              "CALL, CALLSTR and CALLFORM execute and bind the fixed prefix and default");
        check(vars.getFlag(5) == 0, "zero-formal CALL receives no surplus ARG");
        check(vars.getFlag(6) == 6 && vars.getFlag(7) == 6,
              "expression and CALL bind the entire variadic tail");
    }

    // =====================================================================
    qDebug() << "\n6) 强类型：形参类型 / 返回类型 / 调用点校验";
    {
        ProcessState s3;
        EraParseTable t3(&s3);
        VariableStorage st3;
        t3.setVariableStorage(&st3);
        const QStringList typed = {
            QStringLiteral("@MAIN"),                 // 0
            QStringLiteral("R1 = TYPED(1, \"s\")"),  // 1 正确
            QStringLiteral("R2 = BAD(\"str\", 99)"), // 2 首实参类型错误，多余实参不掩盖
            QStringLiteral("R3 = AUTOCONV(42)"),     // 3 Int -> Str 形参：允许（自动 TOSTR）
            QStringLiteral("R4 = TOOMANY(1, 2, 3)"), // 4 忽略多余实参
            QStringLiteral("RETURN"),                // 5
            QStringLiteral("@TYPED(FIX_N, FIX_S)"),          // 6
            QStringLiteral("#DIM FIX_N"),                // 7
            QStringLiteral("#DIMS FIX_S"),               // 8
            QStringLiteral("#FUNCTION"),             // 9
            QStringLiteral("RETURN FIX_N"),              // 10
            QStringLiteral("@BAD(FIX_X)"),               // 11
            QStringLiteral("#DIM FIX_X"),                // 12
            QStringLiteral("#FUNCTION"),             // 13
            QStringLiteral("RETURN FIX_X"),              // 14
            QStringLiteral("@AUTOCONV(S2)"),         // 15
            QStringLiteral("#DIMS S2"),              // 16
            QStringLiteral("#FUNCTIONS"),            // 17
            QStringLiteral("RETURNF S2"),            // 18
            QStringLiteral("@TOOMANY(A)"),           // 19
            QStringLiteral("OUT1 = ARG"),
        QStringLiteral("OUT2 = STRLENS(ARGS)"),                // 20
            QStringLiteral("#FUNCTION"),             // 21
            QStringLiteral("RETURN A"),              // 22
            QStringLiteral("@CONCAT"), QStringLiteral("RESULTS = AUTOCONV(1) + \"x\"")
        };
        t3.loadScript(QStringLiteral("typed"), buildLines(t3, typed));
        t3.markLoadComplete();

        const UserFunctionDecl* tdecl = t3.userFunction("TYPED");
        check(tdecl && tdecl->paramCount() == 2, "TYPED 形参 2 个");
        check(tdecl && tdecl->params.at(0).typeKnown && tdecl->params.at(0).type == OperandType::Int,
              "形参 FIX_N（#DIM）-> Int");
        check(tdecl && tdecl->params.at(1).typeKnown && tdecl->params.at(1).type == OperandType::Str,
              "形参 FIX_S（#DIMS）-> Str");
        check(tdecl && tdecl->isMethod && tdecl->returnType == OperandType::Int,
              "TYPED #FUNCTION -> 返回 Int");

        const UserFunctionDecl* adecl = t3.userFunction("AUTOCONV");
        check(adecl && adecl->isMethod && adecl->returnType == OperandType::Str,
              "AUTOCONV #FUNCTIONS -> 返回 Str");
        check(adecl && adecl->params.at(0).typeKnown && adecl->params.at(0).type == OperandType::Str,
              "AUTOCONV 形参 S2（#DIMS）-> Str");

        const QString joined = t3.parseWarnings().join(QLatin1Char('\n'));

        check(joined.contains(QStringLiteral("BAD")) && joined.contains(QStringLiteral("字符串")),
              "Str 实参 -> Int 形参：报错（不能从字符串转换为整数）");
        check(!joined.contains(QStringLiteral("AUTOCONV")),
              "Int 实参 -> Str 形参：允许（自动 TOSTR，无告警）");
        check(!joined.contains(QStringLiteral("TYPED")), "类型匹配的调用无告警");
        check(!joined.contains(QStringLiteral("@TOOMANY 参数过多")), "多余实参不产生参数诊断");

        // 式中调用：返回类型进入 AST 强类型
        const QSharedPointer<ExpressionNode> intCall = t3.lineAt("typed", 1)->arguments.at(1).ast;
        check(intCall && intCall->valueType() == OperandType::Int, "TYPED(...) 的 AST 类型 == Int");
        const QSharedPointer<ExpressionNode> strCall = t3.lineAt("typed", 3)->arguments.at(1).ast;
        check(strCall && strCall->valueType() == OperandType::Str, "AUTOCONV(...) 的 AST 类型 == Str");
        // 字符串返回值可直接参与字符串运算（强类型传播）
        const QSharedPointer<ExpressionNode> concat =
            t3.lineAt("typed", typed.size() - 1)->arguments.at(1).ast;
        check(concat && concat->valueType() == OperandType::Str, "AUTOCONV(1) + \"x\" -> Str");
    }

    // Rendering-style nested calls: parameters must survive LOCAL loops and
    // both implicit return forms (next function label and physical EOF).
    {
        VariableStorage vars;
        ProcessState ps;
        EraParseTable pt(&ps);
        ExecutionEngine ex(&vars, nullptr);
        ExpressionEvaluator ev;
        ex.setParseTable(&pt);
        ex.setExpressionEvaluator(&ev);
        pt.setVariableStorage(&vars);
        pt.setExpressionEvaluator(&ev);
        ScriptRunner run(&pt, &ex, &ps, &vars);
        run.setExpressionEvaluator(&ev);
        run.setStepLimit(10000);
        const QStringList program = {
            "@MAIN", "LOCAL = 99", "CALL ROW(7, 9)",
            "PRESERVED = LOCAL", "CALL COUNTER", "CALL COUNTER", "RETURN",
            "@COUNTER", "LOCAL = LOCAL + 1", "PERSISTED_LOCAL = LOCAL", "RETURN",
            "@ROW(ROWNUM, OTHER)", "#DIM ROWNUM", "#DIM OTHER",
            "FOR LOCAL:0, 0, 12", "FOR LOCAL:1, 0, 3",
            "CALL COLOR(ROWNUM, OTHER)", "CELLS = CELLS + 1", "NEXT", "NEXT",
            "AFTER_ROW = ROWNUM", "RETURN",
            "@COLOR(COLORNUM, SECOND)", "#DIM COLORNUM", "#DIM SECOND",
            "LOCAL = 123", "COLORNUM = COLORNUM + 1", "CALL LAST(COLORNUM, SECOND)",
            "AFTER_COLOR = COLORNUM",
            "@LAST(VALUE, SECOND)", "#DIM VALUE", "#DIM SECOND",
            "SEEN = VALUE * 100 + SECOND", "LOCAL = 456"
        };
        check(pt.loadScript("regression", buildLines(pt, program)), "load nested rendering regression");
        pt.markLoadComplete();
        pt.setEntryPoint("MAIN");
        check(run.runToCompletion() == ExecState::Halt, "nested rendering terminates");
        check(vars.getGlobalInt1DInCurrentFrame("CELLS", 0) == 36, "12 columns x 3 cells despite callee LOCAL writes");
        check(vars.getGlobalInt1DInCurrentFrame("SEEN", 0) == 809, "all call arguments evaluated in caller context");
        check(vars.getGlobalInt1DInCurrentFrame("AFTER_COLOR", 0) == 8, "EOF return restores named parameter");
        check(vars.getGlobalInt1DInCurrentFrame("AFTER_ROW", 0) == 7, "function-label return restores named parameter");
        check(vars.getGlobalInt1DInCurrentFrame("PRESERVED", 0) == 99, "explicit return restores caller LOCAL");
        check(vars.getGlobalInt1DInCurrentFrame("PERSISTED_LOCAL", 0) == 2, "function LOCAL persists between calls");
        check(!vars.hasParameter("ROWNUM") && !vars.hasParameter("VALUE"), "parameters do not leak after return");
    }
    {
        VariableStorage vars;
        ProcessState ps;
        EraParseTable pt(&ps);
        ExecutionEngine ex(&vars, nullptr);
        ExpressionEvaluator ev;
        ex.setParseTable(&pt); ex.setExpressionEvaluator(&ev);
        pt.setVariableStorage(&vars); pt.setExpressionEvaluator(&ev);
        ScriptRunner run(&pt, &ex, &ps, &vars);
        run.setExpressionEvaluator(&ev); run.setStepLimit(1000);
        const QStringList program = {
            "@MAIN", "FOR LOCAL, 0, 12", "ASCENDING_COUNT = ASCENDING_COUNT + 1", "NEXT",
            "FOR LOCAL, 3, -1, -1", "DESCENDING_COUNT = DESCENDING_COUNT + 1", "NEXT",
            "FOR LOCAL, 4, 4", "BAD = BAD + 1", "NEXT",
            "FOR LOCAL, 4, 4, -1", "BAD = BAD + 1", "NEXT",
            "FOR LOCAL, 0, 10, 0", "BAD = BAD + 1", "NEXT", "RETURN"
        };
        pt.loadScript("bounds", buildLines(pt, program)); pt.markLoadComplete(); pt.setEntryPoint("MAIN");
        check(run.runToCompletion() == ExecState::Halt, "FOR edge cases terminate");
        check(vars.getGlobalInt1DInCurrentFrame("ASCENDING_COUNT", 0) == 12, "FOR positive bound is exclusive");
        check(vars.getGlobalInt1DInCurrentFrame("DESCENDING_COUNT", 0) == 4, "FOR negative bound is exclusive");
        check(vars.getGlobalInt1DInCurrentFrame("BAD", 0) == 0, "equal bounds and zero step skip loop body");
    }

    {
        VariableStorage vars;
        ProcessState ps;
        EraParseTable pt(&ps);
        ExecutionEngine ex(&vars, nullptr);
        ExpressionEvaluator ev;
        ex.setParseTable(&pt); ex.setExpressionEvaluator(&ev);
        pt.setVariableStorage(&vars); pt.setExpressionEvaluator(&ev);
        ScriptRunner run(&pt, &ex, &ps, &vars);
        run.setExpressionEvaluator(&ev); run.setStepLimit(1000);
        const QStringList program = {
            "@MAIN", "CALL OUTER(6, 3)", "CALL OUTER(8, 4)", "RETURN",
            "@OUTER(POS:0, POS:1)", "#DIM POS, 2", "#DIM TEMP, 2",
            "TEMP:0 = POS:0 + 1", "TEMP:1 = POS:1 + 2",
            "CALL INNER(TEMP:0, TEMP:1)",
            "SEEN_X = POS:0", "SEEN_Y = POS:1", "SEEN_TEMP = TEMP:0", "RETURN",
            "@INNER(POS:0, POS:1)", "#DIM POS, 2", "#DIM TEMP, 2",
            "INNER_X = POS:0", "INNER_Y = POS:1", "TEMP:0 = 99", "RETURN"
        };
        pt.loadScript("private_arrays", buildLines(pt, program)); pt.markLoadComplete(); pt.setEntryPoint("MAIN");
        check(run.runToCompletion() == ExecState::Halt, "private array calls terminate");
        check(vars.getGlobalInt1DInCurrentFrame("SEEN_X", 0) == 8 && vars.getGlobalInt1DInCurrentFrame("SEEN_Y", 0) == 4,
              "nested collision helper preserves caller coordinate array");
        check(vars.getGlobalInt1DInCurrentFrame("SEEN_TEMP", 0) == 9, "same-name private scratch arrays isolated");
        check(vars.getGlobalInt1DInCurrentFrame("INNER_X", 0) == 9 && vars.getGlobalInt1DInCurrentFrame("INNER_Y", 0) == 6,
              "repeated CALL evaluates original argument AST on each invocation");
    }

    // NEXT must advance the actual variable after assignments in the body,
    // including nonzero LOCAL/ARG and global array slots.
    for (const QString& counter : QStringList{"LOCAL:0", "LOCAL:2", "ARG:1", "LOOP_COUNTER:2"}) {
        VariableStorage vars;
        ProcessState ps;
        EraParseTable pt(&ps);
        ExecutionEngine ex(&vars, nullptr);
        ExpressionEvaluator ev;
        ex.setParseTable(&pt); ex.setExpressionEvaluator(&ev);
        pt.setVariableStorage(&vars); pt.setExpressionEvaluator(&ev);
        ScriptRunner run(&pt, &ex, &ps, &vars);
        run.setExpressionEvaluator(&ev); run.setStepLimit(1000);
        const QStringList program = {
            "@MAIN", QString("FOR %1, 3, 0, -1").arg(counter),
            "DESCENDING_COUNT += 1", "SIF DESCENDING_COUNT == 1",
            QString("%1 += 1").arg(counter), "NEXT",
            QString("DESCENDING_FINAL = %1").arg(counter),
            QString("FOR %1, 0, 3, 1").arg(counter),
            "ASCENDING_COUNT += 1", "SIF ASCENDING_COUNT == 1",
            QString("%1 -= 1").arg(counter), "NEXT",
            QString("ASCENDING_FINAL = %1").arg(counter), "RETURN"
        };
        check(pt.loadScript("modified_counter", buildLines(pt, program)), "load counter assignment regression");
        pt.markLoadComplete(); pt.setEntryPoint("MAIN");
        check(run.runToCompletion() == ExecState::Halt, counter + " modified loops terminate");
        check(vars.getGlobalInt1DInCurrentFrame("DESCENDING_COUNT", 0) == 4,
              counter + " descending FOR rechecks counter incremented by first body");
        check(vars.getGlobalInt1DInCurrentFrame("ASCENDING_COUNT", 0) == 4,
              counter + " ascending FOR rechecks counter decremented by first body");
        check(vars.getGlobalInt1DInCurrentFrame("DESCENDING_FINAL", 0) == 0
                  && vars.getGlobalInt1DInCurrentFrame("ASCENDING_FINAL", 0) == 3,
              counter + " modified loops retain exclusive bounds");
    }

    // eraTetris CHECK_STAGE_LINE / DELETE_STAGE_LINE pattern, with each
    // STAGE entry holding the occupied-cell count of one row. Adjacent full
    // rows must both be cleared by revisiting the row shifted down by CALL.
    {
        VariableStorage vars;
        ProcessState ps;
        EraParseTable pt(&ps);
        ExecutionEngine ex(&vars, nullptr);
        ExpressionEvaluator ev;
        ex.setParseTable(&pt); ex.setExpressionEvaluator(&ev);
        pt.setVariableStorage(&vars); pt.setExpressionEvaluator(&ev);
        ScriptRunner run(&pt, &ex, &ps, &vars);
        run.setExpressionEvaluator(&ev); run.setStepLimit(1000);
        const QStringList program = {
            "@MAIN", "STAGE:0 = 4", "STAGE:1 = 10", "STAGE:2 = 10",
            "CALL CHECK_STAGE_LINE", "RETURN",
            "@CHECK_STAGE_LINE", "FOR LOCAL:0, 2, -1, -1",
            "VISITS += 1", "CALL CHECK_STAGE_LINE_MINO_COUNT(LOCAL:0)",
            "IF RESULT:0 == 10", "CALL DELETE_STAGE_LINE(LOCAL:0)",
            "CLEARED += 1", "LOCAL:0 += 1", "ENDIF", "NEXT", "RETURN",
            "@CHECK_STAGE_LINE_MINO_COUNT(ROW)", "#DIM ROW", "RETURN STAGE:ROW",
            "@DELETE_STAGE_LINE(ROW)", "#DIM ROW", "FOR LOCAL:0, ROW, 0, -1",
            "STAGE:(LOCAL:0) = STAGE:(LOCAL:0 - 1)", "NEXT", "STAGE:0 = 0", "RETURN"
        };
        check(pt.loadScript("clear_lines", buildLines(pt, program)), "load shifted-row regression");
        pt.markLoadComplete(); pt.setEntryPoint("MAIN");
        check(run.runToCompletion() == ExecState::Halt, "shifted-row clearing terminates");
        check(vars.getGlobalInt1DInCurrentFrame("CLEARED", 0) == 2, "both adjacent full rows are cleared");
        check(vars.getGlobalInt1DInCurrentFrame("VISITS", 0) == 5, "each cleared row is rechecked after shifting");
        check(vars.getGlobalInt1DInCurrentFrame("STAGE", 0) == 0 && vars.getGlobalInt1DInCurrentFrame("STAGE", 1) == 0
                  && vars.getGlobalInt1DInCurrentFrame("STAGE", 2) == 4,
              "partial row shifts to bottom and vacated rows are empty");
    }

    // eraTW new-game menu: indexed string parameters are collected into a
    // private array and passed by REF to a loop bounded by VARSIZE. Group48
    // fills its REF fixture directly, so indexed-parameter binding plus iteration remains unique.
    {
        VariableStorage vars;
        ProcessState ps;
        EraParseTable pt(&ps);
        ExpressionEvaluator ev;
        ExecutionEngine ex(&vars, nullptr);
        ex.setParseTable(&pt); ex.setExpressionEvaluator(&ev);
        ScriptRunner run(&pt, &ex, &ps, &vars);
        run.setExpressionEvaluator(&ev); run.setStepLimit(1000);
        pt.setVariableStorage(&vars); pt.setExpressionEvaluator(&ev);
        const QStringList program = {
            "@MAIN", "CALL COLLECT(\"START\", \"ROLE\")", "RETURN",
            "@COLLECT(choices:0=\"\", choices:1=\"\")", "#DIMS choices, 10",
            "OUTER_SIZE = VARSIZE(\"choices\")", "CALL INSPECT(choices)", "RETURN",
            "@INSPECT(refChoices, cancel=-1)", "#DIMS REF refChoices, 0", "#DIMS html", "#DIM DYNAMIC cancel",
            "REF_SIZE = VARSIZE(\"refChoices\")", "FOR LOCAL, 0, VARSIZE(\"refChoices\")",
            "IF refChoices:LOCAL != \"\"", "html += refChoices:LOCAL", "NONEMPTY += 1", "ENDIF",
            "NEXT", "HTML_LEN = STRLENS(html)", "RETURN"
        };
        check(pt.loadScript("ref_menu", buildLines(pt, program)), "load REF menu regression");
        pt.markLoadComplete();
        pt.setEntryPoint("MAIN");
        check(run.runToCompletion() == ExecState::Halt, "REF menu loop terminates");
        // 组48检查REF的VARSIZE结果；这里保留元素形参绑定后经REF循环读取。
        check(vars.getGlobalInt1DInCurrentFrame("NONEMPTY", 0) == 2, "REF reads indexed string parameters");
        const UserFunctionDecl* inspect = pt.userFunction("INSPECT");
        check(inspect && inspect->params.value(0).isReference, "#DIMS REF annotates matching parameter");
        check(inspect && inspect->params.value(1).hasDefault
                  && inspect->params.value(1).defaultInt == -1,
              "function default parameter is retained in AST");
        EraParseTable compiler(nullptr);
        const auto ast = compiler.expressionAst(QStringLiteral("\"ROLE\" + \"!\""));
        check(ast && ast->valueType() == OperandType::Str && ast->isStaticallyTyped(),
              "string concatenation remains statically string-typed");
    }

    // =====================================================================
    // 标签名大小写不敏感（对齐 C# ErbLoader.LabelDic 以 ToUpper 为键）
    // 回归：eraTW `@ForagePlaceName`（混大小写）经式子 `%ForagePlaceName(x)%`
    // 调用，曾因求值回调把名字 toUpper 后去查**大小写敏感**的 labelPositions
    // 而恒返回 0 —— 「採集場所一覧」选项全显示成 0、输入 99 无法返回。
    qDebug() << "\n7) 标签名大小写不敏感（式子调用混大小写用户函数）";
    {
        VariableStorage vs;
        ProcessState ps;
        EraParseTable pt(&ps);
        ExecutionEngine ex(&vs, nullptr);
        ExpressionEvaluator ev;
        ex.setParseTable(&pt);
        ex.setExpressionEvaluator(&ev);
        pt.setVariableStorage(&vs);
        pt.setExpressionEvaluator(&ev);
        ScriptRunner run(&pt, &ex, &ps, &vs);
        run.setExpressionEvaluator(&ev);
        run.setStepLimit(10000);
        const QStringList program = {
            QStringLiteral("@MAIN"),
            QStringLiteral("MIXED_LEN = STRLENS(MixStr())"),   // 式子调用混大小写 #FUNCTIONS
            QStringLiteral("LOWER_LEN = STRLENS(mixstr())"),   // 全小写调用（大小写不敏感）
            QStringLiteral("CALL PlainFn"),                    // 语句调用（对照）
            QStringLiteral("RETURN"),
            QStringLiteral("@MixStr()"),
            QStringLiteral("#FUNCTIONS"),
            QStringLiteral("RETURNF \"ok\""),
            QStringLiteral("@PLAINFN"),
            QStringLiteral("PLAIN_OUT = 7"),
            QStringLiteral("RETURN")
        };
        check(pt.loadScript("case", buildLines(pt, program)), "load mixed-case function script");
        pt.markLoadComplete();
        pt.setEntryPoint("MAIN");
        check(run.runToCompletion() == ExecState::Halt, "mixed-case function script completes");
        check(vs.getGlobalInt1DInCurrentFrame("MIXED_LEN", 0) == 2,
              "式子 %MixStr()% -> \"ok\"（STRLENS == 2，混大小写标签能查到）");
        check(vs.getGlobalInt1DInCurrentFrame("LOWER_LEN", 0) == 2,
              "式子 %mixstr()% 大小写不敏感 -> 2");
        check(vs.getGlobalInt1DInCurrentFrame("PLAIN_OUT", 0) == 7, "CALL PlainFn 语句调用正常");
    }

    // 系统 TARGET 的 REF 读写和 DYNAMIC/STATIC 跨调用生命周期由组48覆盖。

    // ---- 非正常退出也必须回收 DYNAMIC 调用帧快照 ----
    // THROW 会停止执行而不经过 RETURN；随后重载/读档会清理调用栈。
    // 若清理只丢弃 m_callContexts，动态槽会把被调帧的值泄漏到下一轮。
    {
        VariableStorage vars;
        ProcessState ps;
        EraParseTable pt(&ps);
        ExecutionEngine ex(&vars, nullptr);
        ExpressionEvaluator ev;
        ex.setParseTable(&pt); ex.setExpressionEvaluator(&ev);
        pt.setVariableStorage(&vars); pt.setExpressionEvaluator(&ev);
        ScriptRunner run(&pt, &ex, &ps, &vars);
        run.setExpressionEvaluator(&ev); run.setStepLimit(1000);
        const QStringList program = {
            QStringLiteral("@MAIN"),
            QStringLiteral("CALL FAIL_DYNAMIC"),
            QStringLiteral("RETURN"),
            QStringLiteral("@FAIL_DYNAMIC"),
            QStringLiteral("#DIM DYNAMIC LEAK"),
            QStringLiteral("LEAK = 9"),
            QStringLiteral("THROW \"abort\"")
        };
        check(pt.loadScript("dynamic-unwind", buildLines(pt, program)),
              "load DYNAMIC unwind script");
        pt.markLoadComplete();
        pt.setEntryPoint("MAIN");
        check(run.runToCompletion() == ExecState::Error,
              "THROW leaves an unfinished dynamic call frame");
        check(vars.getGlobalInt1DInCurrentFrame(QStringLiteral("LEAK"), 0) == 9,
              "unfinished frame has modified DYNAMIC value before cleanup");
        run.clearForReload();
        check(vars.getGlobalInt1DInCurrentFrame(QStringLiteral("LEAK"), 0) == 0,
              "clearForReload restores/removes unfinished DYNAMIC frame");
    }

    // Dynamic method lookup and ConvertArg, through real loader and execution chain.
    // C#: IdentifierDictionary:580; CalledFunction:154; ErbLoader:634.
    {
        struct Case { QString expression; QVariant expected; QString error; bool shadow = false; };
        const QList<Case> cases = {
            {"EXISTMETH(\"GETSECOND\")", 0, {}},
            {"GETMETH(\"ABS\", -9, -5)", -9, {}},
            {"GETMETHS(\"TOUPPER\", \"fallback\", \"a\")", "fallback", {}},
            {"GETMETH(\"ABS\", -9, -5)", 95, {}, true},
            {"GETMETHS(\"TOUPPER\", \"fallback\", \"a\")", "user:a", {}, true},
            {"EXISTMETH(\"ABS\")", 1, {}, true},
            {"EXISTMETH(\"TOUPPER\")", 2, {}, true},
            {"EXISTMETH(\"PLAIN\")", 0, {}},
            {"GETMETH(\"PLAIN\", -9)", {}, "不是行内函数"},
            {"GETMETHS(\"PLAIN\", \"fallback\")", {}, "不是行内函数"},
            {"GETMETH(\"MISSING\")", {}, "没有找到行内函数"},
            {"GETMETHS(\"MISSING\")", {}, "没有找到行内函数"},
            {"GETMETH(\"F\", -9, 3)", 4, {}},
            {"GETMETH(\"F\", -9, 3, 1 / FLAG:0)", 4, {}},
            {"GETMETH(\"F\", -9, \"text\")", {}, "字符串"},
            {"GETMETHS(\"FIX_S\", \"fallback\", \"a\", \"b\")", "a", {}},
            {"GETMETHS(\"FIX_S\", \"fallback\", 3)", {}, "类型不正确"},
            {"GETMETH(\"FIX_S\", -9)", {}, "返回值的类型"},
            {"GETMETHS(\"F\", \"fallback\")", {}, "返回值的类型"},
            {"GETMETH(\"F\", -9)", 1, {}},
            {"GETMETHS(\"FIX_S\", \"fallback\")", "", {}},
            {"EXISTMETH(\"F\")", 1, {}},
            {"EXISTMETH(\"FIX_S\")", 2, {}},
            {"GETMETH(\"DEFAULT_I\", -9)", 72, {}},
            {"GETMETH(\"DEFAULT_I\", -9, , 3)", 73, {}},
            {"GETMETHS(\"DEFAULT_S\", \"fallback\", , \"!\")", "default!", {}},
            {"GETMETH(\"REQUIRED\", -9)", {}, "不能省略"},
            {"GETMETHS(\"REQUIRED_S\", \"fallback\")", {}, "不能省略"},
            {"EXISTMETH(\"REQUIRED\")", 0, {}},
            {"EXISTMETH(\"REQUIRED_S\")", 0, {}},
            {"EXISTMETH(\"RI\")", 0, {}},
            {"EXISTMETH(\"RS\")", 0, {}},
            {"GETMETH(\"RI\", -9)", {}, "REF"},
            {"GETMETHS(\"RS\", \"fallback\")", {}, "REF"},
            {"GETMETH(\"RI\", -9, , 1)", {}, "REF"},
            {"GETMETHS(\"RS\", \"fallback\", , 1)", {}, "REF"},
            {"GETMETH(\"RI\", -9, 3)", {}, "REF"},
            {"GETMETHS(\"RS\", \"fallback\", \"text\")", {}, "REF"},
            {"GETMETH(\"RI\", -9, TEXTS)", {}, "REF"},
            {"GETMETHS(\"RS\", \"fallback\", NUMBERS)", {}, "REF"},
            {"GETMETH(\"RI\", -9, MATRIX)", {}, "REF"},
            {"GETMETH(\"RI\", -9, LIMITS)", {}, "REF"},
            {"GETMETH(\"RI\", -9, ABL)", {}, "REF"},
            {"GETMETHS(\"RS\", \"fallback\", TEXT_MATRIX)", {}, "REF"},
            {"GETMETH(\"RI\", -9, NUMBERS)", 42, {}},
            {"GETMETHS(\"RS\", \"fallback\", TEXTS)", "ref", {}},
            {"GETMETH(\"R2\", -9, MATRIX)", 87, {}}
        };
        for (const auto& test : cases) {
            VariableStorage vars;
            ProcessState ps;
            EraParseTable pt(&ps);
            ExecutionEngine ex(&vars, nullptr);
            ExpressionEvaluator ev;
            ex.setParseTable(&pt); ex.setExpressionEvaluator(&ev);
            pt.setVariableStorage(&vars); pt.setExpressionEvaluator(&ev);
            ScriptRunner run(&pt, &ex, &ps, &vars);
            run.setExpressionEvaluator(&ev); run.setStepLimit(1000);
            QString error;
            QObject::connect(&ev, &ExpressionEvaluator::evaluationError, &ev,
                [&error](const QString&, const QString& message) { error += message; });
            const bool text = test.expression.startsWith("GETMETHS");
            QStringList program = {
                "@MAIN", "#DIM NUMBERS, 2", "#DIMS TEXTS, 2", "#DIM CONST LIMITS, 2 = 1, 2",
                "#DIM MATRIX, 2, 2", "#DIMS TEXT_MATRIX, 2, 2",
                // buildLines has no declaration view for bare string FORM assignment.
                // Use an explicit string expression and verify it before REF binding.
                "NUMBERS:0 = 42", "TEXTS:0 '= \"ref\"", "MATRIX:0:0 = 87",
                "FLAG:3 = TEXTS:0 == \"ref\"", "FLAG:0 = 0",
                (text ? "SAVESTR:2 '= " : "FLAG:2 = ") + test.expression, "RETURN",
                "@F(FIX_X)", "#FUNCTION", "#DIM FIX_X", "FLAG:0 = 1", "RETURNF FIX_X + 1",
                "@FIX_S(FIX_X)", "#FUNCTIONS", "#DIMS FIX_X", "FLAG:0 = 1", "RETURNF FIX_X",
                "@DEFAULT_I(FIX_X = 7, FIX_Y = 2)", "#FUNCTION", "#DIM FIX_X", "#DIM FIX_Y", "RETURNF FIX_X * 10 + FIX_Y",
                "@DEFAULT_S(FIX_X = \"default\", FIX_Y = \"?\")", "#FUNCTIONS", "#DIMS FIX_X", "#DIMS FIX_Y", "RETURNF FIX_X + FIX_Y",
                "@REQUIRED(FLAG:1)", "#FUNCTION", "FLAG:0 = 1", "RETURNF FLAG:1",
                "@REQUIRED_S(SAVESTR:0)", "#FUNCTIONS", "FLAG:0 = 1", "RETURNF SAVESTR:0",
                "@RI(FIX_X, ARG)", "#FUNCTION", "#DIM REF FIX_X, 0", "FLAG:0 = 1", "RETURNF FIX_X:0",
                "@RS(FIX_X, ARG)", "#FUNCTIONS", "#DIMS REF FIX_X, 0", "FLAG:0 = 1", "RETURNF FIX_X:0",
                "@R2(FIX_X)", "#FUNCTION", "#DIM REF FIX_X, 0, 0", "RETURNF FIX_X:0:0",
                "@PLAIN", "FLAG:0 = 1", "RETURN"
            };
            if (test.shadow) program.append({
                "@ABS(ARG)", "#FUNCTION", "RETURNF 100 + ARG",
                "@TOUPPER(ARGS)", "#FUNCTIONS", "RETURNF \"user:\" + ARGS"
            });
            check(pt.loadScript("dynamic-method", buildLines(pt, program)), test.expression + " loads");
            pt.markLoadComplete();
            pt.setEntryPoint("MAIN");
            const ExecState result = run.runToCompletion();
            check(vars.getFlag(3) == 1, test.expression + " initializes caller string array");
            if (!test.error.isEmpty()) {
                check(result == ExecState::Error && error.contains(test.error),
                      test.expression + " rejects: " + error);
                check(vars.getFlag(0) == 0,
                      test.expression + " does not execute method body");
            } else {
                check(result == ExecState::Halt && error.isEmpty(), test.expression + " completes: " + error);
                const QVariant actual = text ? QVariant(vars.getGlobalStr1DInCurrentFrame("SAVESTR", 2))
                    : QVariant::fromValue<qint64>(vars.getFlag(2));
                check(actual.toString() == test.expected.toString(),
                      test.expression + " returns " + actual.toString() + " expected " + test.expected.toString());
                if (test.expression.startsWith("GETMETH(\"F\"")
                    || test.expression.startsWith("GETMETHS(\"FIX_S\"")
                    || test.expression.startsWith("GETMETH(\"RI\"")
                    || test.expression.startsWith("GETMETHS(\"RS\""))
                    check(vars.getFlag(0) == 1,
                          test.expression + " executes method body (positive control)");
            }
        }
    }

    qDebug() << "\n================================";
    if (g_failures == 0) {
        qDebug() << "[SUCCESS] user function tests passed";
        return 0;
    }
    qDebug() << "[FAILURE]" << g_failures << "check(s) failed";
    return 1;
}
} // namespace

// ===========================================================================
// 原 test_argument_types.cpp
// ===========================================================================
namespace argument_types {
/*
 * emuera —— Emuera（ERB 脚本引擎）的 Qt6 + QML/C++ 移植
 * Copyright (C) 2026  yigekuyou
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */
// ---------------------------------------------------------------------------
// test_argument_types.cpp
//
// 验证「语句参数类型化」（对齐 C# ArgumentParser/Argument*.cs）：
//   1. 指令规范表 -> ArgKind 分类（constexpr，编译期自检）
//   2. TypedArgument：操作数/参数/表达式/分支归约
//   3. 解析期「个数 + 类型」校验（typeError）
//   4. 通过 EraParseTable 汇总为结构化解析告警
// ---------------------------------------------------------------------------



// 编译期：规范表查询
static_assert(findInstructionSpec("FOR")->kind == ArgKind::ForNext);
static_assert(findInstructionSpec("IF")->kind == ArgKind::IntExpression);
static_assert(findInstructionSpec("CALL")->kind == ArgKind::Call);
static_assert(findInstructionSpec("ENDIF")->kind == ArgKind::Void);
static_assert(findInstructionSpec("NOSUCH") == nullptr);
// `END` **不是**指令：C# Emuera 的函数表里没有 END（只有 ENDIF/ENDSELECT/…）。
// eraTW MOVEMENT_キャラ移動処理.ERB 用 `#DIM END` + `END = 0`，把它当指令会让
// 赋值被吞、`IF END` 恒假、函数早退失效（角色移动死循环）。
static_assert(findInstructionSpec("END") == nullptr);
// 原版指令补全（2026-10）：此前这些名字回落 Raw（无个数/类型校验）
static_assert(findInstructionSpec("ASSERT")->kind == ArgKind::IntExpression);
static_assert(findInstructionSpec("ADDCHARA")->kind == ArgKind::Expressions);
// 同时是内置函数的名字**不得**入规范表（行会转函数语句，加规范会误报「参数过多」）
static_assert(findInstructionSpec("PUTFORM") == nullptr);
static_assert(findInstructionSpec("STRLEN") == nullptr);

static int g_failures = 0;

static void check(bool cond, const QString& what) {
    if (cond) qDebug().noquote() << "  [ok ]" << what;
    else { qDebug().noquote() << "  [FAIL]" << what; ++g_failures; }
}

static LogicalLine build(EraParseTable& table, const QString& text, int lineNo = 1) {
    const AstResolver resolve = [&table](const QString& e) { return table.expressionAst(e); };
    return AstBuilder::build(text, ScriptPosition("t.ERB", lineNo, 1), resolve);
}

int run_argument_types(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);

    qDebug() << "Typed statement-argument test";
    qDebug() << "=============================";

    ProcessState state;
    EraParseTable table(&state);

    // These command arguments are not ordinary expressions. Record every failed
    // reduction, as ErbLoader does, to catch false-positive load diagnostics.
    QStringList failed;
    const AstResolver strict = [&table, &failed](const QString& text) {
        auto ast = table.expressionAst(text);
        if (!ast) failed.append(text);
        return ast;
    };
    for (const QString& text : QStringList{"CUSTOMDRAWLINE =", "CASE 1101 TO 1106",
            "CASE 4510 TO 4512", "CASE 4000 TO 4839", "CASE IS >= 8, 1 TO 3"})
        AstBuilder::build(text, {}, strict);
    check(failed.isEmpty(), "literal and CASE grammar produce no expression diagnostics");
    const auto literal = AstBuilder::build("customdrawline a, {LOCAL} ", {}, strict);
    check(literal.arguments.size() == 1 && literal.arguments.first().raw == "a, {LOCAL} ",
          "CUSTOMDRAWLINE preserves comma, form text and trailing space");
    AstBuilder::build("CASE 1 TO (", {}, strict);
    check(!failed.isEmpty(), "invalid CASE endpoint still reaches diagnostic resolver");

    failed.clear();
    for (const QString& factor : QStringList{"1.50", "0.80", "-2.5", "1e-2", "+.5"}) {
        const auto line = AstBuilder::build("TIMES LOCAL, " + factor, {}, strict);
        check(line.argument.typeOk && !line.arguments.last().ast
                  && line.arguments.last().realValue && *line.arguments.last().realValue == factor.toDouble(),
              "TIMES real constant is not an integer AST: " + factor);
    }
    check(failed.isEmpty(), "TIMES valid multipliers never reach expression resolver");
    for (const QString& text : QStringList{"TIMES LOCAL, 1+2", "TIMES LOCAL, nan", "TIMES LOCAL, inf", "TIMES LOCAL, 1e309",
            "TIMES LOCAL, 1e", "TIMES LOCAL, 0x1.8",
            "TIMES LOCAL, \"1.5\"", "TIMES LOCALS, 2", "TIMES LOCAL", "CUSTOMDRAWLINE"})
        check(!build(table, text).argument.typeOk, "invalid special argument diagnosed: " + text);
    const QString form = QString::fromUtf8(R"ERB(@"\@ARGS == "a,b TO c" ? 是 # 否\@")ERB");
    for (const QString& prefix : QStringList{"PRINTBUTTON ", "CALL F, ", "RETURN "}) {
        const auto line = AstBuilder::build(prefix + form + ",1", {}, strict);
        check(line.argument.operands.size() == (prefix.startsWith("CALL") ? 3 : 2),
              "FORM internal quotes and commas stay inside argument: " + prefix);
    }
    auto caseLine = AstBuilder::build("CASE " + form + ", IS\t>= 2, 3 TO 5", {}, strict);
    AstBuilder::buildCaseClauses(caseLine, strict);
    check(caseLine.caseCache.size() == 3 && caseLine.caseCache[0].kind == CaseClause::Kind::Equal
          && caseLine.caseCache[1].kind == CaseClause::Kind::IsOp
          && caseLine.caseCache[2].kind == CaseClause::Kind::Range,
          "CASE skips FORM spans for commas/TO and accepts tab after IS");
    for (const QString& target : QStringList{"COMTYPE_{ARG % 10000}",
            "CGEX_{LOCAL:(LOCAL:10)}", QString::fromUtf8(R"ERB(\@!LOCAL ? FGO # EX\@_SUMMON_{LOCAL})ERB")}) {
        const auto line = AstBuilder::build("TRYCCALLFORM " + target + ", 1", {}, strict);
        check(line.arguments.size() == 2 && line.arguments.first().raw == target,
              "CALLFORM target retains complete interpolation: " + target);
    }
    check(failed.isEmpty(), "shared FORM spans produce no false expression failures");

    failed.clear();
    for (const QString& text : QStringList{"CALL INPUTINT (0,99)", "CALL INPUTINT\t(1,2,3,4)",
            "CALL ADDS_ABNORMAL_EXP (\"拡張初体験\", LOCAL)", "CALL F, !(1), (2 + 3)"}) {
        const auto line = AstBuilder::build(text, {}, strict);
        check(line.arguments.size() == (text.contains("1,2,3,4") ? 5 : 3),
              "CALL whitespace before parentheses preserves arguments: " + text);
    }
    for (const QString& text : QStringList{"%RESULTS%", "%NAME:CHARA%", "%NAME:LOCAL%", "a,b,", "\"A\"", ""}) {
        const auto line = AstBuilder::build("ENCODETOUNI " + text, {}, strict);
        check(!line.isFunctionCall && line.argument.kind == ArgKind::FormStr
              && line.argument.typeOk && line.arguments.first().raw == text,
              "ENCODETOUNI statement keeps FORM text: " + text);
    }
    check(failed.isEmpty(), "CALL and ENCODETOUNI FORM produce no false diagnostics");
    check(!table.expressionAst("ENCODETOUNI(%RESULTS%)"), "ordinary expression rejects bare FORM");
    check(bool(table.expressionAst("ENCODETOUNI(\"A\")")), "expression function still accepts string");

    qDebug() << "\n1) 分类（ArgKind）";
    check(build(table, "FOR II, 0, 2").argument.kind == ArgKind::ForNext, "FOR -> ForNext");
    check(build(table, "IF 1 == 1").argument.kind == ArgKind::IntExpression, "IF -> IntExpression");
    check(build(table, "CALL SUB(5)").argument.kind == ArgKind::Call, "CALL -> Call");
    check(build(table, "ENDIF").argument.kind == ArgKind::Void, "ENDIF -> Void");
    check(build(table, "VARSET A, 0, 10").argument.kind == ArgKind::VarSet, "VARSET -> VarSet（SP_SET 族）");
    check(build(table, "SOMETHING 1 2").argument.kind == ArgKind::Raw, "未知指令 -> Raw");
    // `END = 0`：ERA 的 END 是变量（eraTW `#DIM END`），不是指令。
    // 回归：曾经 functionName == "END"（指令），右侧 "= 0" 被丢弃。
    check(build(table, "END = 0").functionName == QLatin1String("="),
          "END = 0 -> 赋值（END 是变量名，不是指令）");
    check(build(table, "END = 1").functionName == QLatin1String("="),
          "END = 1 -> 赋值");
    check(build(table, "ENDIF").functionName == QLatin1String("ENDIF"),
          "ENDIF 邻近关键字不受影响，仍是指令");

    qDebug() << "\n2) 归约后的参数与表达式";
    {
        const LogicalLine forLine = build(table, "FOR II, 0, 2");
        check(forLine.argument.params.size() == 3, "FOR params == [II,0,2]");
        check(forLine.argument.exprs.size() == 2, "FOR exprs == 2（0,2）");
        check(forLine.argument.params.value(0).raw == "II", "FOR 变量名 = II");
    }
    {
        const LogicalLine callLine = build(table, "CALL SUB(5)");
        check(callLine.argument.params.value(0).raw == "SUB", "CALL 函数名 = SUB");
        check(callLine.argument.exprs.size() == 1, "CALL 实参表达式 == 1");
    }
    {
        const LogicalLine ifLine = build(table, "IF 1 == 1");
        check(ifLine.argument.exprs.size() == 1, "IF exprs == 1（整行条件）");
    }

    qDebug() << "\n3) 解析期个数/类型校验";
    check(build(table, "IF 1 == 1").argument.typeOk, "IF 1==1 类型正确");
    check(!build(table, "IF \"a\"").argument.typeOk, "IF \"a\" -> 类型错误（需要整型）");
    // RETURN 对齐 C# INT_ANY：接受逗号分隔的整型表达式序列（RESULT:0..n）
    check(build(table, "RETURN 1, 2").argument.typeOk, "RETURN 1,2 -> 多值返回合法");
    check(build(table, "RETURN").argument.typeOk, "RETURN 无参合法");
    check(!build(table, "ENDIF 1").argument.typeOk, "ENDIF 1 -> 不接受参数");
    check(build(table, "SOMETHING 1 2").argument.typeOk, "未知指令宽松处理（不误报）");
    check(build(table, "FOR II, 0, 2").argument.typeOk, "FOR II,0,2 合法");
    check(!build(table, "SETFONT 1").argument.typeOk, "SETFONT 1 -> 需要字符串");
    check(build(table, "SETFONT \"msgothic\"").argument.typeOk, "SETFONT \"..\" 合法");

    for (const QString& command : QStringList{"SETCOLOR", "SETBGCOLOR"}) {
        check(build(table, command + " 0x112233").argument.typeOk,
              command + " accepts packed RGB");
        const auto rgb = build(table, command + " 17, 34, 51");
        check(rgb.argument.typeOk && rgb.argument.params.size() == 3
                  && rgb.argument.exprs.size() == 3,
              command + " retains all three RGB expressions");
        for (const QString& args : QStringList{"", " 17, 34", " 17, 34, 51, 68"})
            check(!build(table, command + args).argument.typeOk,
                  command + " rejects invalid argument count: " + args);
    }

    const auto emptyRect = build(table, "PRINT_RECT");
    const auto longRect = build(table, "PRINT_RECT 0, 1, 2, 3, 4");
    check(emptyRect.argument.typeError == argumentCountError("PRINT_RECT", 0, 1, 4)
              && longRect.argument.typeError == argumentCountError("PRINT_RECT", 5, 1, 4),
          "PRINT_RECT uses the shared count diagnostics at its arity bounds");
    for (const QString& args : QStringList{"1, 2", "1, 2, 3", "1,,3,4", "\"20\""}) {
        check(build(table, "PRINT_RECT " + args).argument.hasError(),
              "PRINT_RECT rejects invalid arguments: " + args);
    }

    // ---- 原版指令补全（2026-10）：此前回落 Raw（无个数/类型校验）----
    // ASSERT <整型表达式>（整行一个表达式：`1 == 1` 不能被空白切散）
    check(build(table, "ASSERT 1 == 1").argument.typeOk, "ASSERT 1 == 1 合法（整行归约）");
    check(!build(table, "ASSERT").argument.typeOk, "ASSERT 无参 -> 参数过少");
    // 注：引号字面量按既有规则豁免（isString 跳过类型检查，同 IF 的实现）；
    // 用静态字符串变量 RESULTS 验证整型检查确实生效。
    check(!build(table, "ASSERT RESULTS").argument.typeOk, "ASSERT RESULTS（字符串变量）-> 需要整型");
    // 多参族必须走 Expressions（逗号族逐参归约），不能用 IntExpression（整行归约）
    check(build(table, "ADDCHARA 3").argument.typeOk, "ADDCHARA 3 合法");
    check(build(table, "ADDCHARA 3, 5").argument.typeOk,
          "ADDCHARA 3, 5 合法（多参，按顶层逗号切分）");
    check(!build(table, "ADDCHARA").argument.typeOk, "ADDCHARA 无参 -> 参数过少");
    check(build(table, "TOOLTIP_SETCOLOR 0, 0").argument.typeOk, "TOOLTIP_SETCOLOR 0,0 合法");
    check(!build(table, "TOOLTIP_SETCOLOR 0").argument.typeOk, "TOOLTIP_SETCOLOR 0 -> 参数过少");
    // VOID 族
    check(build(table, "FONTBOLD").argument.typeOk, "FONTBOLD 无参合法");
    check(!build(table, "FONTBOLD 1").argument.typeOk, "FONTBOLD 1 -> 参数过多");
    check(build(table, "FONTSTYLE").argument.typeOk, "FONTSTYLE 无参合法（可省略）");
    check(build(table, "FONTSTYLE 1 + 2").argument.typeOk, "FONTSTYLE 1 + 2 合法");
    // 裸记号型（CALLEVENT <事件名>：eraTW 不加引号）——用 Expressions 只校验个数
    check(build(table, "CALLEVENT EVENTTURNEND").argument.typeOk, "CALLEVENT 裸名合法");
    // SAVENOS / PRINTCPERLINE：**语句形式**是 SP_GETINT「<数值变量>」，与 0 参式中
    // 函数同名不同形（C# FunctionIdentifier.cs 的 argb[SP_GETINT]）。它们必须按
    // 指令解析（否则被归约成 SAVENOS() 而报「参数过多」），且首参必须是变量。
    {
        const LogicalLine savenos = build(table, "SAVENOS L_MAX");
        check(savenos.functionName == QLatin1String("SAVENOS") && !savenos.isFunctionCall,
              "SAVENOS <变量> 按指令解析（不归约为函数调用）");
        check(savenos.argument.typeOk, "SAVENOS L_MAX 合法：" + savenos.argument.typeError);
        check(!build(table, "SAVENOS").argument.typeOk, "SAVENOS 无参 -> 参数过少");
        check(!build(table, "SAVENOS 3").argument.typeOk, "SAVENOS 3（字面量）-> 需要变量");
        const LogicalLine perline = build(table, "PRINTCPERLINE L_MAX");
        check(perline.functionName == QLatin1String("PRINTCPERLINE") && !perline.isFunctionCall,
              "PRINTCPERLINE <变量> 按指令解析");
        check(perline.argument.typeOk, "PRINTCPERLINE L_MAX 合法：" + perline.argument.typeError);
    }

    qDebug() << "\n4) 结构化解析告警（EraParseTable）";
    AstResolver resolve = [&table](const QString& e) { return table.expressionAst(e); };
    QList<LogicalLine> script;
    script << AstBuilder::build("@MAIN", ScriptPosition("t.ERB", 0, 1), resolve);
    script << AstBuilder::build("IF \"bad\"", ScriptPosition("t.ERB", 1, 1), resolve);
    script << AstBuilder::build("RETURN 1, 2", ScriptPosition("t.ERB", 2, 1), resolve);
    script << AstBuilder::build("ENDIF", ScriptPosition("t.ERB", 3, 1), resolve);
    table.loadScript("warn", script);
    table.markLoadComplete();   // 参数/类型校验在类型回填之后进行
    check(table.parseWarningCount() == 1, QString("告警数 == 1（得到 %1）").arg(table.parseWarningCount()));
    if (table.parseWarningCount() > 0) {
        check(table.parseWarnings().first().contains("t.ERB:1"), "首条告警含位置 t.ERB:1");
    }

    // One rejecting error per malformed call, with no warning mirror.
    for (const QString& statement : QStringList{
             "RESULT = ABS(\"x\")", "REF RESULT, FLAG", "REFBYNAME RESULT, \"FLAG\""}) {
        ProcessState badState;
        EraParseTable badTable(&badState);
        const AstResolver badResolve = [&badTable](const QString& e) { return badTable.expressionAst(e); };
        QList<LogicalLine> lines;
        lines << AstBuilder::build("@MAIN", ScriptPosition("bad.ERB", 1, 1), badResolve)
              << AstBuilder::build(statement, ScriptPosition("bad.ERB", 2, 1), badResolve);
        badTable.loadScript("bad", lines);
        badTable.markLoadComplete();
        int errors = 0, warnings = 0;
        for (const auto& d : badTable.parseDiagnostics().all()) {
            if (d.line != 2) continue;
            if (d.severity == DiagSeverity::Error && d.effect == DiagEffect::RejectLine) ++errors;
            if (d.severity == DiagSeverity::Warning) ++warnings;
        }
        check(errors == 1 && warnings == 0, statement + " reports one rejecting error and no warnings");
        check(badTable.lineAt("bad", 1)->isError, statement + " is rejected during loading");
    }

    qDebug() << "\n=============================";
    if (g_failures == 0) {
        qDebug() << "[SUCCESS] typed-argument tests passed";
        return 0;
    }
    qDebug() << "[FAILURE]" << g_failures << "check(s) failed";
    return 1;
}
} // namespace

// ===========================================================================
// 原 test_print_template.cpp
// ===========================================================================
namespace print_template {


// 段 -> span 摊平（行结构是「行 -> 段 -> span」两层；断言按最小单位读）
static QList<ConsoleSpan> flatSpansOf(const ConsoleDisplayLine& line) {
    QList<ConsoleSpan> flat;
    for (const ConsoleSegment& seg : line.segments) flat += seg.spans;
    return flat;
}

static_assert(!std::is_convertible_v<QString, FlatStringValue>);

int run_print_template(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    int failures = 0;
    const auto check = [&](bool ok, const char* message) { if (!ok) { qCritical() << message; ++failures; } };
    // Whitespace is an AST contract as well as a rendering behavior.
    for (const auto& fixture : QList<QPair<QString, QString>>{
             {"PRINT text   ", "text   "},
             {QString::fromUtf8("PRINTFORM 分数{SCORE}    "), QString::fromUtf8("分数{SCORE}    ")},
             {"PRINTS \"hello   \"", "hello   "},
             {"PRINTC col1    ", "col1    "}}) {
        const auto line = AstBuilder::build(fixture.first, {}, nullptr);
        check(line.kind == LineKind::Instruction
                  && line.functionName == fixture.first.section(' ', 0, 0)
                  && line.arguments.size() == 1,
              "PRINT whitespace fixture retains instruction and operand shape");
        check(line.arguments.size() == 1 && line.arguments.first().raw == fixture.second,
              "PRINT/PRINTFORM/PRINTS/PRINTC preserve trailing operand spaces");
        if (line.functionName == "PRINTS")
            check(line.printTemplate && line.printTemplate->parts.size() == 1
                      && line.printTemplate->parts.first().kind == PrintTemplatePart::Kind::Text
                      && line.printTemplate->parts.first().text == fixture.second,
                  "PRINTS unquotes text while retaining trailing spaces in the template");
    }
    ProcessState state;
    EraParseTable table(&state);
    VariableStorage storage;
    ExpressionEvaluator evaluator;
    ExecutionEngine engine(&storage);
    engine.setParseTable(&table); engine.setExpressionEvaluator(&evaluator);
    {
        using Source = execution::PrintPlan::Source;
        const AstResolver resolve = [&table](const QString& text) { return table.expressionAst(text); };
        // The two AST views can be shared without allocating a second IR template.
        auto literal = AstBuilder::build("PRINTL spaces   ", {}, resolve);
        const auto literalIr = execution::Instruction::lower(literal);
        check(literal.printTemplate && !literalIr.printTemplate && literalIr.print.source == Source::Literal,
              "PRINTL lowers directly to its raw operand");
        for (const auto& command : {QStringLiteral("PRINTSL LOCALS"), QStringLiteral("PRINTFORML n={LOCAL++}")}) {
            const auto line = AstBuilder::build(command, {}, resolve);
            const auto ir = execution::Instruction::lower(line);
            check(line.printTemplate && !ir.printTemplate && ir.print.source == Source::Value,
                  "PRINTSL/PRINTFORML lower directly to the existing expression operand");
        }
        // If the views diverge, the compiled template remains authoritative.
        literal.arguments.first().raw = QStringLiteral("different");
        const auto separateIr = execution::Instruction::lower(literal);
        check(separateIr.printTemplate && separateIr.print.source == Source::Fragment
              && separateIr.printTemplate->parts.first().text == QStringLiteral("spaces   "),
              "PRINTL retains a template that differs from the raw operand");
    }
    {
        // Two source occurrences intentionally use exactly the same AST pointer.
        const auto increment = table.expressionAst("LOCAL++");
        const auto repeated = QSharedPointer<StrFormNode>::create(QList<StrFormPart>{
            StrFormPart::makeText("<button value='"), StrFormPart::makeExpr(increment),
            StrFormPart::makeText("'>"), StrFormPart::makeExpr(increment),
            StrFormPart::makeText("</button>")});
        PrintTemplateCompiler::prepare(repeated);
        storage.setLocalInt(0, 7);
        auto value = evaluator.evaluateFlat(*repeated, &storage);
        check(value.text == "<button value='7'>8</button>" && storage.getLocalInt(0) == 9
              && value.markup.parts.at(0).buttonValue == "7" && value.markup.parts.at(1).text == "8",
              "shared AST pointer executes once for each source occurrence, raw/markup reuse its value");
        const auto failing = table.expressionAst("1 / 0");
        const auto aborting = QSharedPointer<StrFormNode>::create(QList<StrFormPart>{
            StrFormPart::makeText("<b>"), StrFormPart::makeExpr(increment),
            StrFormPart::makeExpr(failing), StrFormPart::makeExpr(increment), StrFormPart::makeText("</b>")});
        PrintTemplateCompiler::prepare(aborting);
        storage.setLocalInt(0, 10);
        check(!evaluator.evaluate(*aborting, &storage).isValid() && storage.getLocalInt(0) == 11,
              "failed occurrence aborts flattening before later side effects");
        storage.setStringSlotInCurrentFrame("LOCALS", {0}, value);
        storage.setStringSlotInCurrentFrame("ARGS", {0}, value);
        auto frame = storage.localContext();
        storage.setLocalStr(0, "replacement"); storage.setArgStr(0, "replacement");
        storage.setLocalContext(frame);
        check(storage.getStringSlotInCurrentFrame("LOCALS", {0}).markup.parts.at(0).buttonValue == "7"
              && storage.getStringSlotInCurrentFrame("ARGS", {0}).text == value.text,
              "local and argument frames preserve eager values after evaluation");
        storage.setStringSlotInCurrentFrame("FLAT3D", {1, 2, 3}, value);
        storage.registerCharaDataVariable("FLATCHARA", true, 2);
        storage.addChara(20); storage.addChara(30);
        storage.setStringSlotInCurrentFrame("FLATCHARA", {0, 1, 2}, value);
        storage.swapChara(0, 1);
        check(storage.getStringSlotInCurrentFrame("FLAT3D", {1, 2, 3}).markup.parts.at(0).buttonValue == "7"
              && storage.getStringSlotInCurrentFrame("FLATCHARA", {1, 1, 2}).text == value.text,
              "multidimensional and reordered character slots preserve flattened structure");
        storage.setStringSlotInCurrentFrame("FLAT3D", {1, 2, 3}, FlatStringValue(value.text));
        check(storage.getStringSlotInCurrentFrame("FLAT3D", {1, 2, 3}).markup.parts.size() == 1,
              "plain multidimensional writes replace structure with opaque text");
    }
    {
        FlatStringValue detached;
        QWeakPointer<ExpressionNode> sourceLifetime;
        {
            auto source = QSharedPointer<LiteralNode>::create(QStringLiteral("<b>retained</b>"));
            sourceLifetime = source;
            PrintTemplateCompiler::prepare(source);
            detached = evaluator.evaluateFlat(*source, &storage);
            storage.setStringSlotInCurrentFrame("ARGS", {1}, detached);
        }
        check(sourceLifetime.isNull() && detached.text == "<b>retained</b>"
              && detached.markup.parts.first().kind == PrintTemplatePart::Kind::Style
              && storage.getStringSlotInCurrentFrame("ARGS", {1}).text == detached.text,
              "flat result and argument slot release all source AST references on return");
        check(!toVariant(detached).canConvert<QString>() && toVariant(detached).toString().isEmpty(),
              "flat values require explicit text conversion");
    }
    const auto resolve = [&](const QString& e) { return table.expressionAst(e); };
    for (const QString& source : QStringList{
        QString::fromUtf8(R"ERB(CALL F, @"前缀/\@1 ? 哥哥 # 姐姐\@后缀")ERB"),
        QString::fromUtf8(R"ERB(SPLIT @"前缀/\@1 ? 哥哥 # 姐姐\@后缀", ",", LOCALS)ERB")}) {
        const auto line = AstBuilder::build(source, {}, resolve);
        const auto& operand = line.arguments.at(source.startsWith("CALL") ? 1 : 0);
        check(operand.ast && evaluator.evaluate(*operand.ast, &storage).toString()
              == QString::fromUtf8("前缀/哥哥后缀"), "load-time FORM AST removes delimiters and evaluates parts");
    }
    for (const QString& command : QStringList{"REUSELASTLINE", "DATAFORM", "THROW"}) {
        const QString source = command + QString::fromUtf8(R"ERB( \@ LOCAL ? yes # no \@tail.%"." * LOCAL%)ERB");
        int wholeSourceResolutions = 0;
        const auto formResolve = [&](const QString& text) {
            if (text.startsWith("\\@")) ++wholeSourceResolutions;
            return resolve(text);
        };
        auto formLine = AstBuilder::build(source, {}, formResolve);
        storage.setLocalInt(0, 2);
        check(formLine.arguments.first().ast
              && evaluator.evaluate(*formLine.arguments.first().ast, &storage).toString() == "yestail..."
              && wholeSourceResolutions == 0, "FORM command parses conditional plus trailing text at load time");
        storage.setLocalInt(0, 0);
        check(formLine.arguments.first().ast
              && evaluator.evaluate(*formLine.arguments.first().ast, &storage).toString() == "notail.",
              "FORM command evaluates false branch and trailing interpolation");
    }
    const auto quoted = AstBuilder::build(QStringLiteral("CALL F, \"literal {1} % text\""), {}, resolve);
    check(quoted.arguments.at(1).ast && quoted.arguments.at(1).ast->kind() == NodeKind::Literal,
          "plain quoted string has Literal AST and no FORM interpolation");
    const auto moduloTextForm = AstBuilder::build(R"ERB(CALL F, @"A %= 2")ERB", {}, resolve);
    check(moduloTextForm.argument.typeOk && moduloTextForm.arguments.at(1).ast
          && evaluator.evaluate(*moduloTextForm.arguments.at(1).ast, &storage).toString() == "A %= 2",
          "FORM keeps an unpaired %= operator as load-time text");
    const auto invalidFormCall = AstBuilder::build(R"ERB(CALL F, @"A % 2")ERB", {}, resolve);
    check(!invalidFormCall.argument.typeOk && !invalidFormCall.arguments.at(1).ast,
          "an unpaired percent remains a load-time FORM error");
    const auto escapedFormCall = AstBuilder::build(R"ERB(CALL F, @"A \%= 2")ERB", {}, resolve);
    check(escapedFormCall.argument.typeOk && escapedFormCall.arguments.at(1).ast
          && evaluator.evaluate(*escapedFormCall.arguments.at(1).ast, &storage).toString() == "A %= 2",
          "escaped FORM percent compiles and evaluates without runtime parsing");
    const auto parenthesizedStatement = AstBuilder::build("ABS(-7)", {}, resolve);
    check(parenthesizedStatement.arguments.first().ast
          && evaluator.evaluate(*parenthesizedStatement.arguments.first().ast, &storage).toLongLong() == 7,
          "parenthesized function statement is not wrapped twice");
    {
        ProcessState scopedState;
        EraParseTable scoped(&scopedState);
        scoped.setVariableStorage(&storage);
        ExpressionEvaluator scopedEvaluator;
        scoped.setExpressionEvaluator(&scopedEvaluator);
        const auto localResolve = [&](const QString& e) { return scoped.expressionAst(e); };
        QList<LogicalLine> localLines;
        for (const auto& source : QStringList{"@FIRST", "#DIMS SHARED", R"ERB(PRINTS @"%SHARED%")ERB",
                                              "@SECOND", "#DIM SHARED", "RETURN"})
            localLines.append(AstBuilder::build(source, {}, localResolve));
        scoped.loadScript("private_form", localLines);
        scoped.markLoadComplete();
        const auto* loaded = scoped.lineAt("private_form", 2);
        check(loaded && loaded->arguments.first().ast && !loaded->isError
              && loaded->argument.typeOk && validateExpression(*loaded->arguments.first().ast).isEmpty(),
              "FORM recompiles at load time with owner private string type");
    }
    const auto modulo = AstBuilder::build("CALL F, 10 % 3 % 2", {}, resolve);
    check(modulo.arguments.at(1).ast && modulo.arguments.at(1).ast->valueType() == OperandType::Int,
          "percent operators remain integer expressions");
    // Quoted strings in a yen-at condition do not end the outer @"...".
    for (int truth : {0, 1}) {
        storage.setLocalStr(0, truth ? "变身形態" : "通常");
        auto ast = table.expressionAst(QString::fromUtf8(R"ERB(@"\@LOCALS=="变身形態" ? 惡魔變身 # \@技能ロック設定")ERB"));
        check(bool(ast), "quoted conditional form parses");
        if (ast) check(evaluator.evaluate(*ast, &storage).toString() ==
            (truth ? QString::fromUtf8("惡魔變身技能ロック設定") : QString::fromUtf8("技能ロック設定")),
            "conditional prefix selects correct branch, including empty false branch");
    }
    auto indexed = table.expressionAst(QString::fromUtf8(R"ERB(CFLAG:ARG:@"\@形態=="变身形態" ? 惡魔變身 # \@技能ロック設定")ERB"));
    check(indexed && indexed->kind() == NodeKind::Variable &&
          static_cast<const VariableNode&>(*indexed).indices().size() == 2,
          "Megaten formatted CFLAG index retains both indices");
    auto spaces = table.expressionAst(QString::fromUtf8(R"ERB(@"\@1 ? 　x　 # y\@")ERB"));
    check(spaces && evaluator.evaluate(*spaces, &storage).toString() == QString::fromUtf8("　x　"),
          "conditional branch preserves full-width spaces");
    for (const auto& sample : QList<QPair<QString, QString>>{
        {QString::fromUtf8(R"ERB(@"\@1 ? " # 否\@")ERB"), "\""},
        {QString::fromUtf8(R"ERB(@"\@0 ? " # 否\@")ERB"), QString::fromUtf8("否")},
        {QString::fromUtf8(R"ERB(@"%"a%b",6,LEFT%")ERB"), "a%b   "},
        {QStringLiteral(R"ERB(@"%"あ😀é",6,RIGHT%")ERB"), QStringLiteral(" あ😀é")},
        {QString::fromUtf8(R"ERB(@"{STRLEN("}"),3}")ERB"), "  1"},
        {QString::fromUtf8(R"ERB(@"\@1 ? {1 ? 2 # 3} # no\@")ERB"), "2"}}) {
        auto ast = table.expressionAst(sample.first);
        check(ast && evaluator.evaluate(*ast, &storage).toString() == sample.second,
              "FORM separators respect expression spans and literal branch quotes");
    }
    storage.setLocalInt(0, 7);
    engine.executeInstruction(AstBuilder::build("TIMES LOCAL, -1.5", {}, resolve));
    check(storage.getLocalInt(0) == -11, "TIMES defaults to round half away from zero");
    storage.setLocalInt(0, 1000);
    engine.executeInstruction(AstBuilder::build("TIMES LOCAL, 1e-2", {}, resolve));
    check(storage.getLocalInt(0) == 10, "TIMES accepts scientific notation");
    auto rounding = ExecutionEngine::RealRounding::Round;
    engine.setRealRoundingProvider([&rounding] { return rounding; });
    auto times = AstBuilder::build("TIMES LOCAL, 0.75", {}, resolve);
    // 原始文本变化不应改变装载期保存的 double 倍率。
    times.arguments.last().raw = "invalid";
    times.argument.params.last().raw = "invalid";
    for (const auto mode : {ExecutionEngine::RealRounding::Round,
                           ExecutionEngine::RealRounding::Floor,
                           ExecutionEngine::RealRounding::Ceil}) {
        rounding = mode;
        storage.setLocalInt(0, 10);
        engine.executeInstruction(times);
        check(storage.getLocalInt(0) == (mode == ExecutionEngine::RealRounding::Floor ? 7 : 8),
              "positive product uses selected rounding and cached double");
        storage.setLocalInt(0, -10);
        engine.executeInstruction(times);
        check(storage.getLocalInt(0) == (mode == ExecutionEngine::RealRounding::Ceil ? -7 : -8),
              "negative product uses selected rounding");
        storage.setLocalInt(0, 4294967296LL);
        engine.executeInstruction(AstBuilder::build("TIMES LOCAL, 1.25", {}, resolve));
        check(storage.getLocalInt(0) == 5368709120LL, "rounding keeps values beyond 32-bit range");
    }
    QString timesError;
    const auto timesErrorConnection = QObject::connect(&engine, &ExecutionEngine::errorOccurred,
        [&timesError](const QString& text) { timesError = text; });
    storage.setLocalInt(0, 10);
    engine.executeInstruction(AstBuilder::build("TIMES LOCAL, 1e308", {}, resolve));
    check(!timesError.isEmpty() && storage.getLocalInt(0) == 10,
          "overflow reports error and keeps target unchanged");
    QObject::disconnect(timesErrorConnection);
    ConsoleBackend console;
    QObject::connect(&engine, &ExecutionEngine::consolePrintTemplate, &console, &ConsoleBackend::printTemplate);
    QObject::connect(&engine, &ExecutionEngine::consolePrintTemplateBuffered,
                     &console, &ConsoleBackend::printTemplateBuffered);
    QString drawn;
    const auto drawConnection = QObject::connect(&engine, &ExecutionEngine::consolePrint,
        [&drawn](const QString& text, bool) { drawn = text; });
    engine.executeInstruction(AstBuilder::build("CUSTOMDRAWLINE =", {}, resolve));
    check(!drawn.isEmpty() && drawn == QString(drawn.size(), '='), "literal equals draws separator");
    engine.executeInstruction(AstBuilder::build("CUSTOMDRAWLINE a,b", {}, resolve));
    check(drawn.startsWith("a,ba,b"), "CUSTOMDRAWLINE repeats entire comma-containing pattern");
    QObject::disconnect(drawConnection);
    storage.setLocalInt(0, 7);
    check(engine.executeInstruction(AstBuilder::build("SKIPDISP 1", {}, resolve)), "enable HTML SKIPDISP fixture");
    check(engine.executeInstruction(AstBuilder::build(
              R"ERB(HTML_PRINT @"<b>{LOCAL++}</b>")ERB", {}, resolve)),
          "SKIPDISP consumes direct HTML_PRINT");
    check(engine.executeInstruction(AstBuilder::build(
              R"ERB(HTML_PRINT @"<b>{LOCAL++}</b>", LOCAL++)ERB", {}, resolve)),
          "SKIPDISP consumes buffered HTML_PRINT");
    check(storage.getLocalInt(0) == 7, "SKIPDISP skips HTML_PRINT text and buffer flag evaluation");
    check(console.lineCount() == 0 && console.currentLineText().isEmpty(),
          "SKIPDISP suppresses direct and buffered HTML_PRINT output");
    check(engine.executeInstruction(AstBuilder::build("SKIPDISP 0", {}, resolve)), "disable HTML SKIPDISP fixture");
    console.clearAll();
    auto line = AstBuilder::build(QStringLiteral("HTML_PRINT @\"<button value='{LOCAL++}' title='a > b'><b>{LOCAL++}</b><i>%LOCALS%</i></button><br>\""), {}, resolve);
    check(bool(line.printTemplate), "formatted literal compiles at load time");
    storage.setLocalInt(0, 7); storage.setLocalStr(0, "<b>&amp;</b>");
    engine.executeInstruction(line);
    check(storage.getLocalInt(0) == 9, "each interpolation evaluated once");
    check(console.buffer().count() == 1, "br without attributes recognized");
    if (console.buffer().count()) {
        const auto& row = console.buffer().at(0);
        // 变量读取是**取变量节点**：值在打印期抽取成结构（`<b>&amp;</b>` →
        // 粗体 "&"），不再是转义后的一整段字面量文本。
        check(row.plainText() == "8&", "variable read is extracted and tokenized at print time");
        check(row.segments.size() == 1 && row.segments.first().isButton && row.segments.first().intValue == 7, "button expression value retained");
        const auto spans = flatSpansOf(row);
        check(spans.size() == 2 && spans[0].style.bold && !spans[0].style.italic
              && spans[1].style.italic && spans[1].style.bold,
              "nested button styles restored (value tag nests inside the outer one)");
        check(row.segments.first().tooltip == "a > b", "quoted greater-than scanner");
    }

    // CLOSE_COMBAT's title is a FORM with adjacent interpolations and a nested
    // yen-at conditional.  Keep the exact shape here: the first string read
    // must remain visible between the literal '<' and 'の攻撃', not be consumed
    // by markup parsing or lost at a FORM boundary.
    console.clearAll();
    storage.setLocalStr(0, QStringLiteral("艾露"));
    storage.setLocalInt(0, 0);
    line = AstBuilder::build(QString::fromUtf8(
        R"ERB(HTML_PRINT @"<%LOCALS%の\@LOCAL == 0 ? 攻撃 # @"追撃({LOCAL})"\@>")ERB"), {}, resolve);
    engine.executeInstruction(line);
    check(console.buffer().count() == 1
          && console.buffer().at(0).plainText() == QString::fromUtf8("<艾露の攻撃>"),
          "CLOSE_COMBAT title keeps the actor name across adjacent FORM interpolations");

    const auto printHtmlFixture = [&](const QString& text) {
        const auto compiled = PrintTemplateCompiler::compile(QSharedPointer<LiteralNode>::create(text));
        console.printTemplate(PrintTemplateCompiler::evaluateOccurrences(*execution::ExpressionLowering{}.lower(*compiled), [](const execution::Expr&, int) { return QVariant(QString()); }));
    };
    // FL3.8 WindowDrawer overlays a background, border and content on one row.
    console.clearAll();
    console.setFontSize(16);
    printHtmlFixture("<nobr><button pos='0' value='_'><shape type='rect' param='0,0,8500,100' color='#000000'></button>"
                     "<nonbutton pos='100' title='label'><font color='red'>A</font><b>B</b></nonbutton>"
                     "<button pos='3300' value='1000'>Quest</button>tail</nobr>");
    check(console.buffer().count() == 1, "positioned window layers stay on one row");
    if (console.buffer().count() == 1) {
        const auto& row = console.buffer().at(0);
        check(row.segments.size() == 4, "nonbutton owns a separate non-clickable segment");
        if (row.segments.size() == 4) {
            const auto& label = row.segments.at(1);
            const auto& quest = row.segments.at(2);
            check(!label.isButton && label.tooltip == "label" && label.spans.size() == 2
                      && label.spans[0].positionedXpx == 16 && label.spans[1].positionedXpx == 24,
                  "nonbutton pos uses font percentages and styled children advance within it");
            check(quest.isButton && quest.intValue == 1000 && quest.spans.first().positionedXpx == 528
                      && row.segments.last().relCol == quest.relCol + quest.cols,
                  "button pos resets X after a wide background and following text continues at its end");
        }
    }
    console.clearAll();
    printHtmlFixture("<nobr><button pos='0'>plain</button><nonbutton pos='50'>x</nonbutton></nobr>");
    check(console.buffer().count() == 1 && console.buffer().at(0).segments.size() == 2
              && !console.buffer().at(0).segments.first().isButton
              && !console.buffer().at(0).segments.last().isButton,
          "button without value and nonbutton are both non-clickable");
    // FORM attributes and runtime-generated HTML take the same positioning path.
    console.clearAll();
    storage.setLocalInt(0, 125);
    engine.executeInstruction(AstBuilder::build(
        "HTML_PRINT @\"<nobr><nonbutton pos='{LOCAL++}'>X</nonbutton></nobr>\"", {}, resolve));
    check(storage.getLocalInt(0) == 126 && console.buffer().count() == 1
              && flatSpansOf(console.buffer().at(0)).first().positionedXpx == 20,
          "FORM pos evaluates once and retains pixel coordinates between grid columns");
    console.clearAll();
    console.printTemplate(PrintTemplateCompiler::parseRuntimeMarkup(
        "<nobr><nonbutton pos='200'>runtime</nonbutton></nobr>"));
    check(console.buffer().count() == 1
              && flatSpansOf(console.buffer().at(0)).first().positionedXpx == 32,
          "runtime nonbutton markup preserves pos");
    check(PrintTemplateCompiler::parseRuntimeMarkup("<nonbutton pos='0'>x</nonbutton>")
              .problems.contains("CanNotUsePosWithoutNobr"), "pos without nobr is diagnosed");
    check(PrintTemplateCompiler::parseRuntimeMarkup("<p align='right'><nobr><nonbutton pos='0'>x</nonbutton></nobr></p>")
              .problems.contains("CanOnlyUsePosAssignmentLR"), "pos with non-left alignment is diagnosed");
    check(PrintTemplateCompiler::parseRuntimeMarkup("<nobr><nonbutton pos='bad'>x</nonbutton></nobr>")
              .problems.contains("AttributeCanNotInterpretNum: pos"), "invalid pos is diagnosed");
    check(PrintTemplateCompiler::parseRuntimeMarkup("<button value='1'><nonbutton>x</nonbutton></button>")
              .problems.contains("NestedButtonTag"), "nested button/nonbutton is diagnosed");
    console.clearAll();
    printHtmlFixture("<nobr><button pos='0' value='7'>click</button><nonbutton pos='500'>label</nonbutton></nobr>");
    console.notifyInputRequested("INPUT");
    qint64 positionedInput = -1;
    const auto positionedConnection = QObject::connect(&console, &ConsoleBackend::inputSubmitted,
        [&](qint64 value) { positionedInput = value; });
    console.clickAt(0, 1);
    check(positionedInput == -1, "positioned nonbutton does not submit input");
    console.clickAt(0, 0);
    check(positionedInput == 7, "positioned button retains its input value");
    QObject::disconnect(positionedConnection);
    console.notifyInputDone();
    const auto background = PrintTemplateCompiler::parseRuntimeMarkup(
        "<shape type='rect' param='0,0,100,100' color='#000000' bcolor='#ffffff'>");
    check(background.parts.first().style.color == QColor("#000000")
              && background.parts.first().style.buttonColor == QColor("#ffffff"),
          "window background shape preserves explicit normal and focus colors");
    const int savedFontSize = console.fontSize();
    const int savedLineHeight = console.lineHeight();
    // eraTW stores each layer in TEMP_HTML, then prepends a spacer before <p>.
    // Exercise structured values and plain-text replacement through the same slot.
    for (const bool plainReplacement : {false, true}) {
        console.clearAll();
        console.setFontSize(16);
        console.setLineHeight(16);
        const QString faceHtml = QStringLiteral(
            "<shape type='space' param='0'><p align='left'>"
            "<img src='face' width='400' height='400'>");
        const QString frameHtml = QStringLiteral(
            "<shape type='space' param='0'><p align='left'>"
            "<img src='frame' width='400' height='400' ypos='-100'>");
        for (int layer = 0; layer < 2; ++layer) {
            const QString html = layer == 0 ? faceHtml : frameHtml;
            storage.setStringSlotInCurrentFrame("LOCALS", {layer},
                FlatStringValue(html, PrintTemplateCompiler::parseRuntimeMarkup(html)));
            if (plainReplacement) {
                // Text-only reads (including save-file restoration) must replace old IR.
                storage.setLocalStr(layer, "stale");
                storage.setLocalStr(layer, html);
            }
        }
        engine.executeInstruction(AstBuilder::build("HTML_PRINT LOCALS:0", {}, resolve));
        engine.executeInstruction(AstBuilder::build("HTML_PRINT LOCALS:1", {}, resolve));
        check(storage.getStringSlotInCurrentFrame("LOCALS", {1}).text == frameHtml,
              "layer slot preserves ypos through storage and replacement");
        check(console.buffer().count() == 2,
              "stored layer markup does not submit spacer as an extra line");
        if (console.buffer().count() == 2) {
            const auto face = flatSpansOf(console.buffer().at(0)).last();
            const auto frameImage = flatSpansOf(console.buffer().at(1)).last();
            check(face.kind == ConsoleSpanKind::Image && face.text == "face"
                  && frameImage.kind == ConsoleSpanKind::Image && frameImage.text == "frame"
                  && frameImage.yposRaw == -100 && frameImage.top == -16,
                  "structured and text-only readback keep frame image and pixel compensation");
        }
    }
    console.setFontSize(savedFontSize);
    console.setLineHeight(savedLineHeight);
    console.clearAll();
    printHtmlFixture("<shape type = 'space' param = '100'><button value = '0' title = 'start'>START</button><br>");
    check(console.buffer().count() == 1
          && console.buffer().at(0).segments.size() == 2
          && !console.buffer().at(0).segments.first().isButton
          && console.buffer().at(0).segments.last().isButton
          && console.buffer().at(0).segments.last().intValue == 0
          && console.buffer().at(0).segments.last().tooltip == "start",
          "HTML button retains value and tooltip after a nonbutton spacer");
    console.notifyInputRequested("INPUT");
    qint64 submittedButton = -1;
    const auto inputConnection = QObject::connect(&console, &ConsoleBackend::inputSubmitted,
        [&](qint64 value) { submittedButton = value; });
    const auto blocks = console.lineBlocks(0);
    bool clickableStart = false;
    for (const auto& block : blocks) {
        const auto data = block.toMap();
        if (data.value("text").toString() != "START") continue;
        clickableStart = data.value("clickable").toBool();
        console.clickAt(data.value("lineIndex").toInt(), data.value("segmentIndex").toInt());
    }
    check(clickableStart && submittedButton == 0, "HTML button zero submits through flattened block coordinates");
    QObject::disconnect(inputConnection);
    console.notifyInputDone();
    console.clearAll();
    printHtmlFixture("<font color='red'><img src='a&amp;b' width='200'><shape type='rect' param='100,50'></font><b>x</b>y &amp;lt; &#65; &#x1F600;<br/>");
    check(console.buffer().count() == 1, "self closing break");
    if (console.buffer().count()) {
        const auto& row = console.buffer().at(0); const auto spans = flatSpansOf(row);
        check(row.plainText() == QString::fromUtf8("xy &lt; A 😀"), "entities decoded once including numeric Unicode");
        check(spans.size() >= 4 && spans[0].kind == ConsoleSpanKind::Image && spans[0].text == "a&b" && spans[0].imageSize.width() == 200 && spans[0].style.color == QColor("red") && spans[1].kind == ConsoleSpanKind::Shape && spans[1].style.color == QColor("red"), "image and shape inherit style and attributes");
        check(spans.size() >= 4 && !spans.last().style.bold && !spans.last().style.color.isValid(), "closing styles restored");
    }
    // 结构问题（C# 的 UnexpectedCloseTag / 未闭合栈）由唯一词法器记录在模板上：
    // 装载期只能对 verified（整串一次分词）的静态模板报诊断，动态值必须等到
    // 打印期整串重新分词那一次。这里分别验证两条路径都拿得到问题清单。
    {
        const auto staticLine = AstBuilder::build(
            QStringLiteral("HTML_PRINT @\"<font>x</font></b>\""), {}, resolve);
        check(staticLine.printTemplate && !staticLine.printTemplate->problems.isEmpty()
                  && staticLine.printTemplate->problems.first().contains(QLatin1String("</b>")),
              "load-time template records UnexpectedCloseTag");
        check(PrintTemplateCompiler::parseRuntimeMarkup(QStringLiteral("<font>x")).problems.size() == 1
                  && PrintTemplateCompiler::parseRuntimeMarkup(QStringLiteral("<font>x"))
                         .problems.first().contains(QLatin1String("UnclosedTag")),
              "runtime re-lex records UnclosedTag");
        // 结构标签不进样式栈：`</p>`/`</button>`/`</nobr>` 不得被误报。
        check(PrintTemplateCompiler::parseRuntimeMarkup(
                  QStringLiteral("<p align='left'>[x]</p><button value='1'>b</button><nobr></nobr>"))
                  .problems.isEmpty(),
              "structural closing tags are not style-stack problems");
    }
    {
        QList<PrintTemplate> printed;
        const auto capture = QObject::connect(&engine, &ExecutionEngine::consolePrintTemplate,
            [&](const PrintTemplate& output) { printed.append(output); });
        const auto form = AstBuilder::build(R"ERB(HTML_PRINT @"<b>%LOCALS:0%text</font></b>")ERB", {}, resolve);
        for (const QString& local : QStringList{QStringLiteral("<font>"), QString()}) {
            console.clearAll();
            storage.setLocalStr(0, local);
            engine.executeInstruction(form);
            check(console.buffer().count() == 1 && console.buffer().at(0).plainText() == "text",
                  "eraTW dynamic FORM prints the same body with or without a font opener");
        }
        QObject::disconnect(capture);
        int ends = 0;
        if (!printed.isEmpty())
            for (const auto& part : printed.first().parts)
                if (part.kind == PrintTemplatePart::Kind::EndStyle) ++ends;
        check(printed.size() == 2 && printed.first().problems.isEmpty() && ends == 2,
              "HTML_PRINT pairs the local font opener and both literal closes without a warning");
        check(printed.size() == 2 && printed.last().problems == QStringList{QStringLiteral("UnexpectedCloseTag </font>")},
              "HTML_PRINT reports the unmatched font close when the same local is empty");
    }
    console.clearAll();
    printHtmlFixture("<font color='red'><b>inner</font>after</b>");
    if (console.buffer().count()) {
        const auto spans = flatSpansOf(console.buffer().at(0));
        check(console.buffer().at(0).plainText() == "innerafter"
              && spans.size() >= 2
              && spans.at(0).style.bold && spans.at(0).style.color == QColor("red")
              && spans.at(1).style.bold && spans.at(1).style.color == QColor("red"),
              "mismatched closing tag does not shift the style stack");
    } else check(false, "mismatched closing tag produces a line");
    console.clearAll();
    // eraTW IMAGE.ERB:98-110 的原样复刻（画像表示設定 的角色条）：
    //   开标签走已分词的片段，闭标签 `sPrint_Text += @"</font>"` 是**单独**一段。
    // `@"</font>"` 自身没有结构化片段（装载期编译结果为空），运行期就是普通字符串；
    // 一旦拼进已分词的值，整条 IR 的结构就不再可证明（verified=false），
    // 打印期必须按同一词法器重新分词 —— 否则闭标签作为字面量留在行里，
    // 实测把行打成 `--------[霊夢]</font>--------`（宽度多出 7 格，后续按钮错位）。
    {
        const auto runAssignment = [&](const QString& source) {
            const auto assignment = AstBuilder::build(source, {}, resolve);
            // 装载器在收尾步骤做的事：给每条字符串右值准备 Template IR
            for (const auto& operand : assignment.arguments)
                PrintTemplateCompiler::prepare(operand.ast);
            engine.executeInstruction(assignment);
        };
        runAssignment(QStringLiteral("LOCALS =  <p align='left'><nobr>"));
        runAssignment(QStringLiteral("LOCALS += @\"<font color='#66ffff'>\""));
        runAssignment(QStringLiteral("LOCALS += @\"<button value='1001' title='t1'>[x]</button>\""));
        runAssignment(QStringLiteral("LOCALS += @\"</font>\""));
        runAssignment(QStringLiteral("LOCALS += @\"<shape type='space' param='10'>\""));
        runAssignment(QStringLiteral("HTML_PRINT LOCALS"));
        if (console.buffer().count() == 1) {
            const auto& row = console.buffer().at(0);
            const auto spans = flatSpansOf(row);
            bool button = false;
            for (const auto& segment : row.segments)
                if (segment.isButton && segment.intValue == 1001) button = true;
            // 闭标签之后的 <shape> 不得继承 #66ffff：这就是「高亮/错位」的第二种形态
            // （EndStyle 缺失时尾部 spacer 吃掉按钮颜色，测量宽度也跟着漂）。
            bool trailingLeaksColor = false;
            for (const auto& span : spans)
                if (span.kind == ConsoleSpanKind::Shape && span.style.color.isValid()) trailingLeaksColor = true;
            check(!row.plainText().contains(QLatin1String("</font>"))
                  && row.plainText() == "[x]"
                  && button && !spans.isEmpty() && spans.first().style.color == QColor("#66ffff")
                  && !trailingLeaksColor,
                  "closing tag spliced in as a plain string is re-parsed, not printed literally");
        } else {
            check(false, "mixed compiled/plain += chain produces one line");
        }
    }
    console.clearAll();
    // 更严格的一档：两个片段**各自**都是结构化 IR（开标签一段、`</font><shape>` 一段），
    // 单独分词的栈状态都自洽，但跨片段的配对证明不了。拼接一律作废 IR，
    // 否则闭标签会被当成空栈上的噪声消费掉，尾部 <shape> 继承红色。
    {
        const auto runAssignment = [&](const QString& source) {
            const auto assignment = AstBuilder::build(source, {}, resolve);
            for (const auto& operand : assignment.arguments)
                PrintTemplateCompiler::prepare(operand.ast);
            engine.executeInstruction(assignment);
        };
        runAssignment(QStringLiteral("LOCALS =  <font color='#ff0000'>"));
        runAssignment(QStringLiteral("LOCALS += @\"</font><shape type='space' param='5'>\""));
        runAssignment(QStringLiteral("HTML_PRINT LOCALS"));
        if (console.buffer().count() == 1) {
            bool leaked = false;
            for (const auto& span : flatSpansOf(console.buffer().at(0)))
                if (span.kind == ConsoleSpanKind::Shape && span.style.color.isValid()) leaked = true;
            check(!leaked && console.buffer().at(0).plainText().isEmpty(),
                  "tags straddling two separately compiled pieces are re-paired at print time");
        } else {
            check(false, "straddling compiled pieces produce one line");
        }
    }
    console.clearAll();
    storage.setLocalStr(0, "<u>runtime</u><br>");
    line = AstBuilder::build("HTML_PRINT LOCALS", {}, resolve);
    check(line.arguments.first().ast && line.printTemplate, "HTML string is compiled during load");
    engine.executeInstruction(line);
    // 装入变量的裸文本在装载期无法构筑标签（值的来源与 AST 无关）—— 但 C#
    // PrintHtml 本来就是**打印时**从最终字符串解析（Html2DisplayLine）。
    // 现在与 C# 对齐：coversText 失败 -> parseRuntimeMarkup 补解析，
    // 标签生效（此前按文本输出 + [未完成] 留痕；FL3.8 立绘框 div 正是这种写法）。
    // 尾部 <br> 只冲刷其前的内容（不留空行）—— 与正文 PRINT 的换行语义一致。
    check(console.buffer().count() == 1
          && console.buffer().at(0).plainText() == "runtime"
          && flatSpansOf(console.buffer().at(0)).first().style.underline,
          "运行期拼出的标签在打印时补解析（<u> 生效、<br> 冲刷成行）");
    console.clearAll();
    // eraTW INFO_CLOCK_IMAGE 的原样复刻：`=` 裸文本 + 三次 `+=`，其中 <img> 被
    // 拆成两段。装载期检查完整字符串，运行期取当前值并解析出 Image 片段。
    storage.setLocalStr(0, QString());
    {
        EraParseTable clockTable(&state);
        clockTable.setExpressionEvaluator(&evaluator);
        clockTable.setVariableStorage(&storage);
        ExecutionEngine clockEngine(&storage);
        clockEngine.setParseTable(&clockTable);
        clockEngine.setExpressionEvaluator(&evaluator);
        QObject::connect(&clockEngine, &ExecutionEngine::consolePrintTemplate,
                         &console, &ConsoleBackend::printTemplate);
        QList<LogicalLine> clockLines;
        int clockLine = 0;
        for (const QString& source : QStringList{
                 QStringLiteral("LOCALS =  <p align='right'><nobr>"),
                 QStringLiteral("LOCALS += @\"<img src='clock_07_00' height='500'\""),
                 QStringLiteral("LOCALS += @\"ypos='201'>\""),
                 QStringLiteral("LOCALS += @\"</p>\""),
                 QStringLiteral("HTML_PRINT LOCALS"),
                 QStringLiteral("LOCALS = <b>"),
                 QStringLiteral("LOCALS += @\"{LOCAL++}</b>\""),
                 QStringLiteral("HTML_PRINT LOCALS")}) {
            clockLines.append(AstBuilder::build(source,
                ScriptPosition(QStringLiteral("clock.ERB"), ++clockLine, 1),
                [&clockTable](const QString& text) { return clockTable.expressionAst(text); }));
        }
        clockTable.loadScript(QStringLiteral("CLOCK.ERB"), clockLines);
        clockTable.markLoadComplete();
        storage.setLocalInt(0, 7);
        console.clearAll();
        for (int i = 0; i < clockLines.size(); ++i)
            clockEngine.executeInstruction(*clockTable.lineAt(QStringLiteral("CLOCK.ERB"), i));
        check(console.buffer().count() == 2 && console.buffer().at(1).plainText() == "7"
                  && storage.getLocalInt(0) == 8,
              "traced HTML_PRINT reads the stored result; assignment interpolation runs only once");
        if (console.buffer().count() >= 1) {
            bool image = false;
            for (const auto& span : flatSpansOf(console.buffer().at(0))) {
                if (span.kind == ConsoleSpanKind::Image && span.text == "clock_07_00"
                    && span.imageSize.height() == 500 && span.yposRaw == 201) image = true;
            }
            check(image && console.buffer().at(0).plainText().isEmpty(),
                  "split tag renders from the runtime += chain (eraTW clock)");
        } else {
            check(false, "stitched clock line did not print a single line");
        }
        // provider 挂在**共享** evaluator 上并捕获本表（维数 provider / 常量 provider）：
        // 离开作用域前必须摘掉并交还给外层表，否则留下悬空捕获。
        evaluator.setConstProvider({});
        evaluator.setConstArrayProvider({});
        evaluator.setConstArrayChecker({});
        table.setExpressionEvaluator(&evaluator);
    }
    console.clearAll();
    storage.setLocalStr(0, "blue");
    line = AstBuilder::build("HTML_PRINT @\"<font color='%LOCALS%'><b>blue</b></font><br>\"", {}, resolve);
    engine.executeInstruction(line);
    check(console.buffer().count() == 1 && flatSpansOf(console.buffer().at(0)).first().style.color == QColor("blue"), "dynamic font attribute");

    console.clearAll(); storage.setLocalInt(0, 1);
    line = AstBuilder::build("HTML_PRINT @\"[{LOCAL, 3}] [{LOCAL, 3, LEFT}]<br>\"", {}, resolve);
    engine.executeInstruction(line);
    check(console.buffer().count() == 1 && console.buffer().at(0).plainText() == "[  1] [1  ]", "format width and alignment preserve actual value");
    console.clearAll();
    console.setGridColumns(4);          // 36px ÷ 9px = 4 列
    console.setWrappingEnabled(true);
    printHtmlFixture("<p align='right'><nobr>abcdefghijk</nobr></p>");
    check(console.buffer().count() == 1 && console.buffer().at(0).align == ConsoleAlign::Right,
          "nobr keeps long paragraph together with requested alignment");
    check(console.wrappingEnabled(), "wrapping restored after template");
    console.print("x"); console.newline();
    check(console.buffer().at(console.buffer().count()-1).align == ConsoleAlign::Left,
          "paragraph alignment does not leak into ordinary print");
    console.setWrappingEnabled(false);

    console.clearAll();
    storage.setLocalInt(0, 4);
    auto titleImage = AstBuilder::build(R"ERB(HTML_PRINT "<p align='center'><img src='TW_title" + TOSTR(LOCAL, "000") + "'></p>")ERB", {}, resolve);
    engine.executeInstruction(titleImage);
    check(console.buffer().count() > 0
          && flatSpansOf(console.buffer().at(0)).first().kind == ConsoleSpanKind::Image
          && flatSpansOf(console.buffer().at(0)).first().text == "TW_title004",
          "concatenated HTML compiles image structure at load time with dynamic src");
    // Truncated markup must preserve its text and the next complete tag.
    for (const QString& source : QStringList{
        "prefix<font color='red'", "prefix<font title='a > b", "prefix<"}) {
        console.clearAll();
        printHtmlFixture(source);
        console.flush();
        check(console.buffer().count() == 1 && console.buffer().at(0).plainText() == source,
              "unfinished tag and quoted attribute preserve the complete tail");
    }
    console.clearAll();
    printHtmlFixture("prefix<font color=red<b>bold</b>tail<br>");
    check(console.buffer().count() == 1
          && console.buffer().at(0).plainText() == "prefix<font color=redboldtail"
          && flatSpansOf(console.buffer().at(0)).at(2).style.bold,
          "unfinished tag does not swallow the next complete tag");
    console.clearAll();
    storage.setLocalStr(0, "suffix");
    line = AstBuilder::build(R"ERB(HTML_PRINT "<font title='a > " + @"b' color='red'>%LOCALS%" + "</font><br>")ERB", {}, resolve);
    engine.executeInstruction(line);
    check(console.buffer().count() == 1
          && console.buffer().at(0).plainText() == "suffix"
          && flatSpansOf(console.buffer().at(0)).first().style.color == QColor("red"),
          "FORM inside concatenation completes a quoted tag across AST boundaries");
    console.clearAll();
    line = AstBuilder::build(R"ERB(HTML_PRINT @"<but" + @"ton value='{LOCAL++}' title='a > b'>" + @"[%LOCALS,8,LEFT%]</button><br>")ERB", {}, resolve);
    storage.setLocalInt(0, 12);
    storage.setLocalStr(0, "<b>");
    engine.executeInstruction(line);
    check(console.buffer().count() == 1 && console.buffer().at(0).plainText() == "[<b>     ]"
          && console.buffer().at(0).segments.first().isButton
          && console.buffer().at(0).segments.first().intValue == 12
          && console.buffer().at(0).segments.first().tooltip == "a > b"
          && storage.getLocalInt(0) == 13,
          "FORM composite retains structure, alignment and exactly-once interpolation");
    console.clearAll();
    line = AstBuilder::build(R"ERB(HTML_PRINT @"%"<b>literal</b>&amp;"%<br>")ERB", {}, resolve);
    engine.executeInstruction(line);
    check(console.buffer().count() == 1
          && console.buffer().at(0).plainText() == "<b>literal</b>&amp;"
          && !flatSpansOf(console.buffer().at(0)).first().style.bold,
          "literal interpolation stays opaque text including markup and entities");
    console.clearAll();
    storage.setLocalStr(0, "<font>");
    storage.setLocalStr(1, "<u>");
    line = AstBuilder::build(R"ERB(HTML_PRINT @"<b>%LOCALS:0%%"<i>&amp;</i>"%[%LOCALS:1,5,LEFT%]</font></b>")ERB", {}, resolve);
    engine.executeInstruction(line);
    check(console.buffer().count() == 1 && console.buffer().at(0).plainText() == "<i>&amp;</i>[<u>  ]",
          "pairing dynamic markup does not lex sibling literal or padded interpolation values");
    console.clearAll();
    line = AstBuilder::build(R"ERB(HTML_PRINT @"<b%LOCALS%>tail<br>")ERB", {}, resolve);
    storage.setLocalStr(0, "r");
    engine.executeInstruction(line);
    // 不做运行期解析：插值拼出来的 `>` 不会把前面的 `<b` 收成标签（装载期单向编译）。
    // C# 对齐（此前是「装载期单向编译」的移植特有行为）：插值拼出来的 `<b%LOCALS%>`
    // 在装载期无法收成标签（Text 部件留着未闭合的 '<'）→ coversText 失败 →
    // 打印时从**最终字符串** `<br>tail<br>` 补解析（Html2DisplayLine 同款）。
    // 插值仍然只求值一次（OccurrenceContext 先算文本，再走 parseRuntimeMarkup）。
    check(console.buffer().count() == 2
          && console.buffer().at(0).plainText().isEmpty()
          && console.buffer().at(1).plainText() == "tail",
          "动态拼出的标签名（<b%LOCALS%> -> <br>）按 C# 在打印时解析");
    QList<LogicalLine> lines;
    for (const QString& text : QStringList{"@STR", "#DIMS SHARED", "PRINTS SHARED", "@INT", "#DIM SHARED", "PRINTV SHARED"}) lines.append(AstBuilder::build(text, {}, resolve));
    table.loadScript("scope", lines); table.markLoadComplete();
    const auto str = table.lineAt("scope", 2)->arguments.first().ast;
    const auto num = table.lineAt("scope", 5)->arguments.first().ast;
    check(str && num && str != num && str->valueType() == OperandType::Str && num->valueType() == OperandType::Int, "same text bound independently in distinct scopes");
    check(!table.expressionAst("SHARED"), "finalized table rejects source compilation");
    EraParseTable loadCompiler(nullptr);
    const auto compile = [&](const QString& source) { return loadCompiler.expressionAst(source); };
    // The statement's AST is authoritative; raw text must not be reparsed.
    storage.setLocalInt(0, 10);
    auto assignment = AstBuilder::build("RESULT = LOCAL++", {}, compile);
    assignment.arguments[1].raw = "999";
    engine.executeInstruction(assignment);
    check(storage.getLocalInt(0) == 11 && storage.getSystemVariable("RESULT", 0) == 10, "assignment consumes AST exactly once");
    auto staticForm = compile("STRFORM(\"value={LOCAL}\")");
    storage.setLocalInt(0, 23);
    check(staticForm && staticForm->kind() == NodeKind::StrForm
          && evaluator.evaluate(*staticForm, &storage).toString() == "value=23",
          "STRFORM evaluates its load-time FORM node");
    // 字符串实参只有「求值」一条取值路径：STRLEN 拿到的是展开后的 "value=23"
    //（8 个字符），不是 FORM 原文（13 个字符）。原文副本已从 StrFormNode 删除。
    auto expandedConsumer = compile("STRLEN(STRFORM(\"value={LOCAL}\"))");
    check(expandedConsumer && evaluator.evaluate(*expandedConsumer, &storage).toLongLong() == 8,
          "string consumers read the expanded form (single evaluation path)");
    storage.setLocalStr(0, "raw {LOCAL}");
    auto rawForm = compile("STRFORM(LOCALS)");
    check(rawForm && evaluator.evaluate(*rawForm, &storage).toString() == "raw {LOCAL}",
          "STRFORM variable reads raw text without runtime parsing");
    QString formsOutput;
    bool formsNewline = false;
    const auto formsConnection = QObject::connect(&engine, &ExecutionEngine::consolePrint,
        [&](const QString& text, bool newline) { formsOutput = text; formsNewline = newline; });
    const auto runForms = [&](const QString& source) {
        return engine.executeInstruction(AstBuilder::build(source, {}, compile));
    };
    storage.setLocalInt(0, 42);
    storage.setLocalStr(0, "LOCAL}; value=%LOCALS:1%");
    storage.setLocalStr(1, "{LOCAL++}");
    auto forms = AstBuilder::build(R"ERB(PRINTFORMSL "score={" + LOCALS)ERB", {}, compile);
    check(forms.arguments.first().ast && forms.arguments.first().ast->kind() == NodeKind::BinaryOp,
          "FORMS compiles only its input expression");
    forms.arguments.first().raw = "invalid source";
    engine.executeInstruction(forms);
    check(formsOutput == "score=42; value={LOCAL++}" && formsNewline && storage.getLocalInt(0) == 42,
          "FORMS parses across concatenation boundaries and expands only once");
    storage.setLocalInt(0, 9);
    storage.setLocalStr(0, "LOCAL}; changed");
    engine.executeInstruction(forms);
    check(formsOutput == "score=9; changed", "FORMS uses the changed source string on the next execution");
    runForms(R"ERB(PRINTFORMS "{LOCAL}")ERB");
    check(formsOutput == "9" && !formsNewline, "FORMS uses quoted literals as runtime FORM source");
    const auto plainFormsText = QStringLiteral("  中文; [7] \"quoted\" A+B/C=D\r\nsecond line\t ");
    storage.setLocalStr(0, plainFormsText);
    runForms("PRINTFORMSL LOCALS");
    check(formsOutput == plainFormsText && formsNewline,
          "FORMS preserves plain multiline text including whitespace, punctuation, and quotes");
    storage.setLocalStr(0, QStringLiteral("prefix\0{LOCAL++}"));
    runForms("PRINTFORMS LOCALS");
    check(formsOutput == "prefix" && storage.getLocalInt(0) == 9,
          "FORMS truncates at embedded NUL before parsing later interpolation");
    storage.setLocalStr(0, "{LOCAL++}");
    runForms(R"ERB(PRINTFORMS @"%LOCALS%:{LOCAL++}")ERB");
    check(formsOutput == "10:9" && storage.getLocalInt(0) == 11,
          "FORMS evaluates its FORM operand before the runtime expansion, once per pass");
    storage.setLocalStr(0, QStringLiteral(R"ERB(\{LOCAL\} \%LOCALS\% C:\temp\name \\ \@1 ? yes # no\@ \)ERB"));
    runForms("PRINTFORMS LOCALS");
    check(formsOutput == QStringLiteral(R"ERB({LOCAL} %LOCALS% C:\temp\name \ yes \)ERB"),
          "FORMS keeps FORM escapes and conditional syntax while protecting ordinary backslashes");
    const QString conditional = QStringLiteral(R"ERB(\@ LOCAL % 2 ? A\\@;%1 ? "x" # "y"%,{1 + 1} # no \@)ERB");
    storage.setLocalStr(0, conditional);
    runForms("PRINTFORMS LOCALS");
    const QString expectedConditional = QStringLiteral(R"ERB(A\@;x,2)ERB");
    check(formsOutput == expectedConditional, "runtime FORMS preserves escaped YenAt and inner separators");
    runForms(QStringLiteral("PRINTFORM ") + conditional);
    check(formsOutput == expectedConditional, "loaded PRINTFORM and runtime FORMS share conditional syntax");
    ParseDiagnostics conditionalDiagnostics;
    const auto noElse = table.runtimeForm(QStringLiteral(R"ERB(\@ 0 ? yes \@)ERB"), conditionalDiagnostics);
    const auto warnings = conditionalDiagnostics.all();
    check(noElse && evaluator.evaluate(*noElse, &storage).toString().isEmpty()
          && warnings.size() == 1 && warnings.first().code == QLatin1String(DiagCode::kFormMissingElse)
          && warnings.first().effect == DiagEffect::ReportOnly,
          "runtime FORM with no false branch yields empty text and one structured warning");
    storage.setLocalStr(0, "{LOCAL}\n{LOCAL++}");
    runForms("PRINTFORMS LOCALS");
    check(formsOutput == "11\n11" && storage.getLocalInt(0) == 12,
          "runtime FORM expands the entire multiline source once");
    storage.setLocalInt(0, 11);
    runForms(R"ERB(PRINTFORMSW "{LOCAL}")ERB");
    check(formsOutput == "11" && formsNewline && engine.consumePrintWaitKey(),
          "FORMSW expands before printing and waiting");
    QString pendingFormsOutput;
    const auto pendingFormsConnection = QObject::connect(&engine, &ExecutionEngine::consolePrintContinuing,
        [&](const QString& text) { pendingFormsOutput = text; });
    runForms(R"ERB(PRINTFORMSN "{LOCAL}")ERB");
    const bool formsNWaits = engine.consumePrintWaitKey();
    check(pendingFormsOutput == "11" && formsNWaits,
          "FORMSN expands and publishes the unfinished line before waiting");
    QObject::disconnect(pendingFormsConnection);
    runForms("FORCEKANA 1");
    storage.setLocalStr(0, "%LOCALS:1%");
    storage.setLocalStr(1, QStringLiteral("かな"));
    runForms("PRINTFORMSKL LOCALS");
    check(formsOutput == QStringLiteral("カナ") && formsNewline,
          "FORMSKL converts kana in the expansion result");
    runForms("FORCEKANA 0");
    QString singleFormsOutput;
    bool singleFormsDefaultColor = false;
    const auto singleFormsConnection = QObject::connect(&engine, &ExecutionEngine::consolePrintSingleLine,
        [&](const QString& text, bool defaultColor) {
            singleFormsOutput = text;
            singleFormsDefaultColor = defaultColor;
        });
    runForms(R"ERB(PRINTSINGLEFORMSD "{LOCAL}")ERB");
    check(singleFormsOutput == "11" && singleFormsDefaultColor,
          "PRINTSINGLEFORMSD shares expansion while retaining single-line and default-color output");
    QObject::disconnect(singleFormsConnection);
    runForms("SKIPDISP 1");
    runForms(R"ERB(PRINTFORMSW "{LOCAL++}")ERB");
    check(storage.getLocalInt(0) == 11 && !engine.consumePrintWaitKey(),
          "skipped PRINTFORMSW does not expand or request input");
    runForms("SKIPDISP 0");
    QObject::disconnect(formsConnection);
    {
        ProcessState scopedState;
        EraParseTable scopedTable(&scopedState);
        VariableStorage scopedStorage;
        ExpressionEvaluator scopedEvaluator;
        ExecutionEngine scopedEngine(&scopedStorage);
        scopedTable.setVariableStorage(&scopedStorage);
        scopedTable.setExpressionEvaluator(&scopedEvaluator);
        scopedEngine.setParseTable(&scopedTable);
        scopedEngine.setExpressionEvaluator(&scopedEvaluator);
        ScriptRunner runner(&scopedTable, &scopedEngine, &scopedState, &scopedStorage);
        runner.setExpressionEvaluator(&scopedEvaluator);
        QStringList output;
        QObject::connect(&scopedEngine, &ExecutionEngine::consolePrint,
                         [&](const QString& text, bool) { output.append(text); });
        QList<int> warningLines;
        QObject::connect(&scopedEngine, &ExecutionEngine::diagnosticReported,
                         [&](const ScriptDiagnostic& diagnostic) {
            if (diagnostic.code == QLatin1String(DiagCode::kFormMissingElse))
                warningLines.append(diagnostic.line);
        });
        scopedTable.loadScript("forms_scope", statements::buildLines(scopedTable, {
            "@MAIN", "CALL FIRST(23)", "CALL SECOND", "RETURN",
            "@FIRST(FORM_ARG)", "#DIM FORM_ARG", "#DIM FORM_PRIVATE", "FORM_PRIVATE = 7",
            R"ERB(PRINTFORMS "{FORM_PRIVATE}:{FORM_ARG}")ERB",
            "REPEAT 2", R"ERB(PRINTFORMS "{FORM_PRIVATE++}")ERB", "REND", "RETURN",
            "@SECOND", "#DIM FORM_PRIVATE", "FORM_PRIVATE = 92",
            R"ERB(PRINTFORMS "{FORM_PRIVATE++}")ERB", "RETURN",
            "@WARN_FORM", R"ERB(PRINTFORMS "\\@ 1 ? yes \\@")ERB",
            R"ERB(PRINTFORMS "\\@ 1 ? yes \\@")ERB", "RETURN",
            "@BAD_FORM", R"ERB(PRINTFORMSW "{LOCAL++}{")ERB", "PRINTL unreachable", "RETURN"
        }));
        scopedTable.markLoadComplete(EraParseTable::IrLoadMode::Eager, EraParseTable::AstRetention::Release);
        check(scopedTable.script("forms_scope")->lines.isEmpty(), "FORMS regression runs with the AST released");
        scopedTable.setEntryPoint("MAIN");
        check(runner.runToCompletion() == ExecState::Halt && output == QStringList{"7:23", "7", "8", "92"},
              "FORMS evaluates side effects on every execution and binds identical source in the current segment");
        output.clear();
        scopedTable.setEntryPoint("WARN_FORM");
        check(runner.runToCompletion() == ExecState::Halt && output == QStringList{"yes", "yes"}
                  && warningLines.size() == 2 && warningLines.at(0) > 0
                  && warningLines.at(1) == warningLines.at(0) + 1,
              "repeated runtime FORM warnings retain each PRINT instruction's source line");
        output.clear();
        scopedTable.setEntryPoint("BAD_FORM");
        check(runner.runToCompletion() == ExecState::Error && output.isEmpty()
                  && !scopedEngine.consumePrintWaitKey(),
              "malformed runtime FORM stops execution before printing or waiting");
    }
    auto preloaded = compile("123 + 456");
    check(preloaded && evaluator.evaluate(*preloaded, &storage).toLongLong() == 579,
          "runtime evaluator consumes compiled node");
    storage.setLocalInt(1, 0); // allocate the second local slot before bounded list assignment
    auto listAssignment = AstBuilder::build("LOCAL = 11, 22", {}, compile);
    listAssignment.arguments[1].raw = "999, LOCAL++";
    engine.executeInstruction(listAssignment);
    check(storage.getLocalInt(0) == 11 && storage.getLocalInt(1) == 22,
          "array assignment evaluates stored list ASTs without splitting raw source");
    auto lhsAssignment = AstBuilder::build("LOCAL:2 = 77", {}, compile);
    lhsAssignment.arguments[0].raw = "LOCAL:999";
    engine.executeInstruction(lhsAssignment);
    check(storage.getLocalInt(2) == 77, "assignment uses VariableNode instead of raw colon parsing");
    storage.setLocalInt(0, 0);
    storage.setLocalStr(0, "left");
    auto compoundString = AstBuilder::build("LOCALS:(LOCAL++) += \"+\"", {}, compile);
    engine.executeInstruction(compoundString);
    check(storage.getLocalInt(0) == 1 && storage.getLocalStr(0) == "left+",
          "string compound assignment evaluates lvalue index exactly once");
    int missingErrors = 0;
    const auto errorConnection = QObject::connect(&engine, &ExecutionEngine::errorOccurred, [&] { ++missingErrors; });
    auto missingLhs = AstBuilder::build("LOCAL:2 = 99", {}, compile);
    missingLhs.arguments[0].ast.clear();
    check(!engine.executeInstruction(missingLhs) && missingErrors > 0 && storage.getLocalInt(2) == 77,
          "missing lvalue AST fails without modifying slot zero");
    QObject::disconnect(errorConnection);
    auto caseLine = AstBuilder::build("CASE 1 TO 3, IS >= 8", {}, compile);
    check(caseLine.caseCacheReady && caseLine.caseCache.size() == 2,
          "CASE clauses are ready before execution");
    {
        // 标签**语法**位置的洞：`<div %LOCALS%>`。标签身份与属性名单在装载期就
        // 定了，运行期只把这段值拆成 `名字 = 值` 对并按名单筛（不重新分词）。
        PrintTemplate result;
        auto tagAst = compile(QStringLiteral("STRFORM(\"<div %LOCALS% border='1px'>x</div>\")"));
        const auto compiled = PrintTemplateCompiler::compile(tagAst);
        if (compiled) {
            result = PrintTemplateCompiler::evaluateOccurrences(*execution::ExpressionLowering{}.lower(*compiled), [](const execution::Expr&, int) {
                return QVariant(QStringLiteral("rect = '600, 0, 60px, 60px'"));
            });
        }
        bool div = false, foreignDropped = true;
        for (const auto& part : result.parts)
            if (part.kind == PrintTemplatePart::Kind::Division && part.x == 600 && part.width == 60) div = true;
        check(compiled && div, "bare attribute fragment supplies the attribute list of a load-time div");
        // C# ConsoleDivPart：margin/padding/border 只内缩**子内容**起点，
        // rect 原点不变（divXOffset / yOffset）。
        {
            PrintTemplate t2 = PrintTemplateCompiler::parseRuntimeMarkup(
                QStringLiteral("<div rect='600,0,60px,60px' margin='2' padding='3px,4px' "
                               "border='1px,2px,3px,5px'>x</div>"));
            bool found = false;
            for (const auto& part : t2.parts) {
                if (part.kind != PrintTemplatePart::Kind::Division) continue;
                found = part.x == 600 && part.y == 0;
                check(found, "div rect origin stays untouched by margin/padding/border");
                // 四边量分两条通道（顺序 上,右,下,左）：
                //   px  = padding 3/4/3/4 + border 1/2/3/5
                //   rel = margin '2'（裸数字 = 字号百分比，C# MixedNum）
                const auto pxSum = [&part](int i) { return i < part.insetPxSum.size() ? part.insetPxSum.at(i) : -1; };
                const auto relSum = [&part](int i) { return i < part.insetRelSum.size() ? part.insetRelSum.at(i) : -1; };
                check(pxSum(0) == 4 && pxSum(1) == 6 && pxSum(2) == 6 && pxSum(3) == 9,
                      qPrintable(QString("div inset px 通道 (上%1 右%2 下%3 左%4)")
                                     .arg(pxSum(0)).arg(pxSum(1)).arg(pxSum(2)).arg(pxSum(3))));
                check(relSum(0) == 2 && relSum(1) == 2 && relSum(2) == 2 && relSum(3) == 2,
                      qPrintable(QString("裸数字 margin 进 rel 通道（不当作像素）：%1")
                                     .arg(relSum(0))));
            }
            check(found, "div part present for inset check");
        }
        // Bare dynamic attributes must use the same box-model parser as literal attributes.
        for (const QString& sides : {QStringLiteral("7px"), QStringLiteral("3px,25"),
                                     QStringLiteral("3px,25,5px"), QStringLiteral("3px,25,5px,50")}) {
            if (!compiled) break;
            const QString attrs = QStringLiteral("padding='%1' margin='%1' radius='%1'").arg(sides);
            const auto dynamic = PrintTemplateCompiler::evaluateOccurrences(*execution::ExpressionLowering{}.lower(*compiled),
                [&attrs](const execution::Expr&, int) { return QVariant(attrs); });
            const auto literal = PrintTemplateCompiler::parseRuntimeMarkup(
                QStringLiteral("<div %1 border='1px'>x</div>").arg(attrs));
            const bool hasDiv = !dynamic.parts.isEmpty() && !literal.parts.isEmpty()
                && dynamic.parts.first().kind == PrintTemplatePart::Kind::Division
                && literal.parts.first().kind == PrintTemplatePart::Kind::Division;
            check(hasDiv, "dynamic and literal box-model fixtures contain a div");
            if (!hasDiv) continue;
            const auto& actual = dynamic.parts.first();
            const auto& expected = literal.parts.first();
            check(actual.insetPxSum == expected.insetPxSum && actual.insetRelSum == expected.insetRelSum,
                  "dynamic padding and margin preserve literal pixel and relative insets for 1-4 values");
            check(actual.marginPx == expected.marginPx && actual.marginRel == expected.marginRel,
                  "dynamic margin preserves literal pixel and relative margins for 1-4 values");
            check(actual.radiusPx == expected.radiusPx && actual.radiusRel == expected.radiusRel,
                  "dynamic radius preserves literal pixel and relative radii for 1-4 values");
        }
        {
            ConsoleBackend paddedConsole;
            const auto paddedTemplate = PrintTemplateCompiler::compile(
                compile(QStringLiteral("STRFORM(\"<div %LOCALS%>x</div>\")")));
            check(bool(paddedTemplate), "dynamic padded div compiles");
            if (paddedTemplate)
                paddedConsole.printTemplate(PrintTemplateCompiler::evaluateOccurrences(*execution::ExpressionLowering{}.lower(*paddedTemplate),
                    [](const execution::Expr&, int) {
                        return QVariant(QStringLiteral(
                            "rect='10px,20px,100px,80px' padding='3px,4px,5px,6px'"));
                    }));
            check(paddedConsole.buffer().count() == 1, "dynamic padding renders on one console row");
            if (paddedConsole.buffer().count() == 1) {
                const auto spans = flatSpansOf(paddedConsole.buffer().at(0));
                check(spans.size() == 1 && spans.first().text == "x"
                          && spans.first().positionedXpx == 16 && spans.first().positionedTopPx == 23
                          && spans.first().clipWidthPx == 90 && spans.first().clipHeightPx == 72,
                      "HTML_PRINT dynamic padding offsets content and shrinks its clipping rectangle");
            }
        }
        for (const QString& inset : {QStringLiteral(","), QStringLiteral(" , , "), QStringLiteral("1,2,3,4,5")}) {
            const auto t = PrintTemplateCompiler::parseRuntimeMarkup(
                QStringLiteral("<div padding='%1'>x</div>").arg(inset));
            const auto& p0 = t.parts.first();
            const auto total = [](const QList<int>& l) {
                int sum = 0; for (int v : l) sum += v; return sum;
            };
            check(!t.parts.isEmpty() && total(p0.insetPxSum) == 0 && total(p0.insetRelSum) == 0,
                  "malformed inset list safely falls back to zero");
        }
        auto lockedAst = compile(QStringLiteral("STRFORM(\"<div %LOCALS%></div>\")"));
        const auto lockedCompiled = PrintTemplateCompiler::compile(lockedAst);
        if (lockedCompiled) {
            const auto locked = PrintTemplateCompiler::evaluateOccurrences(*execution::ExpressionLowering{}.lower(*lockedCompiled), [](const execution::Expr&, int) {
                return QVariant(QStringLiteral("rect = '1, 0, 9px, 9px' nonsense = 'x'"));
            });
            for (const auto& part : locked.parts)
                if (part.kind == PrintTemplatePart::Kind::Division)
                    foreignDropped = part.x == 1 && part.width == 9;
            check(foreignDropped, "attributes outside the div set are ignored (locked attribute names)");
        } else check(false, "locked fragment compiles");
    }
    qInfo() << "print template failures:" << failures;
    return failures ? 1 : 0;
}
} // namespace

// ===========================================================================
// 原 test_tag_print_chain.cpp
// ===========================================================================
namespace tag_print_chain {
/*
 * emuera —— Emuera（ERB 脚本引擎）的 Qt6 + QML/C++ 移植
 * Copyright (C) 2026  yigekuyou
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */
// ---------------------------------------------------------------------------
// test_tag_print_chain.cpp
//
// FL3.8 `TAG_PRINT` → `PRINTBUTTON` 链条的可执行回归。
//
// 现场：颜色屏（ポートレイト制御.ERB:329）
//     CALLF TAG_PRINT(@"@B:999999999@[决定是这个颜色]@/B@", 5)
// 文字打出来了、按钮没有 → ONEINPUTS 永远等不到 999999999，界面卡死。
// 分支级定位（Function_TagSetText.ERB:879-884）已确认实际走 ELSE
// （`PRINTPLAINFORM %strText%`），即 `arrTagInfo:1` 为空或非数字。
//
// 本测试把该分支依赖的每个引擎原语单独钉住，再接整条链：
//   1) SUBSTRINGU(str, 0, 1) / SUBSTRINGU(str, 1, -1)   —— 标签解除判定
//   2) SPLIT str, ":", LOCALS                           —— 标签拆分（写 LOCALS 槽）
//   3) SELECTCASE <字符串> / CASE "B"                    —— 标签类型分派
//   4) `#DIMS REF arr, 0` 形参写回调用方                 —— arrTagInfo 的传递
//   5) `@"…"` 書式付き文字列リテラル                      —— `{…}`/`%…%` 在进 TAG_PRINT 前展开
//   6) 整链：TAG_PRINT(@"@B:999999999@[X]@/B@", 5) 必须产出
//      文本 "[X]" + 整数按钮 999999999
// ---------------------------------------------------------------------------



static int g_failures = 0;

static void check(bool cond, const QString& what) {
    if (cond) qDebug().noquote() << "  [ok ]" << what;
    else { std::fprintf(stderr, "FAIL: %s\n", qPrintable(what)); ++g_failures; }
}

static QList<LogicalLine> buildLines(EraParseTable& table, const QStringList& src,
                                     const QString& file) {
    const AstResolver resolve = [&table](const QString& e) { return table.expressionAst(e); };
    QList<LogicalLine> out;
    for (int i = 0; i < src.size(); ++i)
        out.append(AstBuilder::build(src.at(i), ScriptPosition(file, i, 0), resolve));
    return out;
}

// FL3.8 用到的全局观测槽（#DIMS 在 ERH 里 = 大域字符串数组）
static const QStringList kHeader = {
    QStringLiteral("#DIMS OBS_PRIM_B, 4"),
    QStringLiteral("#DIMS OBS_PRIM_SLASH, 4"),
    QStringLiteral("#DIMS OBS_SPLIT, 4"),
    QStringLiteral("#DIMS OBS_SEL, 4"),
    QStringLiteral("#DIMS OBS_REF, 4"),
    QStringLiteral("#DIMS OBS_FORM, 4"),
    QStringLiteral("#DIMS FIX_O, 8"),
    QStringLiteral("#DIMS OA, 8"),
    QStringLiteral("#DIM IA, 8"),
    // The old integer writeback assertion used #DIMS IV, contrary to
    // C# Process.CalledFunction.cs:192 / VariableToken.cs:534 MatchType.
    QStringLiteral("#DIM IV, 4"),
    QStringLiteral("#DIMS OBS_REF_A, 4"),
    QStringLiteral("#DIMS OBS_REF_B, 4"),
};

// 被测函数：除「搬运」以外与 FL3.8 逐行同形。
//   P_PRIM_B / P_PRIM_SLASH —— SUBSTRINGU（Function_TagSetText.ERB:402/404）
//   P_SPLIT                 —— SPLIT strText, ":", LOCALS（:409-411）
//   P_SEL                   —— SELECTCASE strTagType / CASE "B"（:419-425）
//   P_REF                   —— #DIMS REF arr, 0 写回
//   P_FORM                  —— @"…" 書式付き文字列
//   FTAG_PRINT / FTAG_TAGSETTEXT / FTAG_SETTAGINFO
//                           —— FL3.8 三函数原样副本（只改名加前缀）
static const QStringList kScript = {
    QStringLiteral("@MAIN"),
    QStringLiteral("CALLF P_PRIM_B()"),
    QStringLiteral("CALLF P_PRIM_SLASH()"),
    QStringLiteral("CALLF P_SPLIT()"),
    QStringLiteral("CALLF P_SEL(\"B\")"),
    QStringLiteral("CALLF P_REF(FIX_O)"),
    QStringLiteral("OA:0 '= \"preset\""),
    QStringLiteral("CALLF P_REF_A(OA)"),
    QStringLiteral("CALLF P_REF_B()"),
    QStringLiteral("CALLF P_REF_I(IV)"),
    QStringLiteral("CALLF P_REF_IA(IA)"),
    QStringLiteral("CALLF P_FORM()"),
    QStringLiteral("CALLF FTAG_PRINT(@\"@B:999999999@[X]@/B@\", 5)"),
    QStringLiteral("RETURN"),

    // ---- 1) SUBSTRINGU ----
    QStringLiteral("@P_PRIM_B()"),
    QStringLiteral("#FUNCTION"),
    QStringLiteral("OBS_PRIM_B:0 '= SUBSTRINGU(\"B:999999999\", 0, 1)"),
    QStringLiteral("OBS_PRIM_B:1 '= SUBSTRINGU(\"B:999999999\", 1, -1)"),
    QStringLiteral("OBS_PRIM_B:2 = STRLENS(SUBSTRINGU(\"B:999999999\", 0, 1))"),
    QStringLiteral("RETURNF 0"),

    QStringLiteral("@P_PRIM_SLASH()"),
    QStringLiteral("#FUNCTION"),
    QStringLiteral("OBS_PRIM_SLASH:0 '= SUBSTRINGU(\"/B\", 0, 1)"),
    QStringLiteral("OBS_PRIM_SLASH:1 '= SUBSTRINGU(\"/B\", 1, -1)"),
    QStringLiteral("RETURNF 0"),

    // ---- 2) SPLIT → LOCALS ----
    QStringLiteral("@P_SPLIT()"),
    QStringLiteral("#FUNCTION"),
    QStringLiteral("VARSET LOCALS, \"\""),
    QStringLiteral("SPLIT \"B:999999999\", \":\", LOCALS"),
    QStringLiteral("OBS_SPLIT:0 '= LOCALS:0"),
    QStringLiteral("OBS_SPLIT:1 '= LOCALS:1"),
    QStringLiteral("OBS_SPLIT:2 '= TOSTR(RESULT)"),
    QStringLiteral("RETURNF 0"),

    // ---- 3) 字符串 SELECTCASE ----
    QStringLiteral("@P_SEL(FIX_T)"),
    QStringLiteral("#FUNCTION"),
    QStringLiteral("#DIMS FIX_T"),
    QStringLiteral("SELECTCASE FIX_T"),
    QStringLiteral("CASE \"B\""),
    QStringLiteral("OBS_SEL:0 '= \"hit\""),
    QStringLiteral("CASEELSE"),
    QStringLiteral("OBS_SEL:0 '= \"miss\""),
    QStringLiteral("ENDSELECT"),
    QStringLiteral("RETURNF 0"),

    // ---- 4) REF 数组形参写回 ----
    QStringLiteral("@P_REF(OUT)"),
    QStringLiteral("#FUNCTION"),
    QStringLiteral("#DIMS REF OUT, 0"),
    QStringLiteral("OUT:0 '= \"written\""),
    QStringLiteral("OUT:1 = 42"),
    QStringLiteral("OBS_REF:2 '= OUT:0"),
    QStringLiteral("RETURNF 0"),

    // 变体 A：REF 且不写长度
    QStringLiteral("@P_REF_A(OUT)"),
    QStringLiteral("#FUNCTION"),
    QStringLiteral("#DIMS REF OUT"),
    QStringLiteral("OBS_REF_A:1 '= OUT:0"),
    QStringLiteral("OUT:0 '= \"no-size\""),
    QStringLiteral("OBS_REF_A:0 '= OUT:0"),
    QStringLiteral("RETURNF 0"),

    // 变体 B：非 REF，私有数组声明长度 4（对照）
    QStringLiteral("@P_REF_B()"),
    QStringLiteral("#FUNCTION"),
    QStringLiteral("#DIMS OUT, 4"),
    QStringLiteral("OUT:0 '= \"plain\""),
    QStringLiteral("OBS_REF_B:0 '= OUT:0"),
    QStringLiteral("RETURNF 0"),

    // REF 标量（eraTW 画像合成 / FL3.8 的 `#DIM REF` 整数写法）
    QStringLiteral("@P_REF_I(FIX_V)"),
    QStringLiteral("#FUNCTION"),
    QStringLiteral("#DIM REF FIX_V"),
    QStringLiteral("FIX_V = 77"),
    QStringLiteral("RETURNF 0"),

    // REF 到整数数组（`#DIM REF` 的数组写法）
    QStringLiteral("@P_REF_IA(OUT)"),
    QStringLiteral("#FUNCTION"),
    QStringLiteral("#DIM REF OUT"),
    QStringLiteral("OUT:0 = 55"),
    QStringLiteral("RETURNF 0"),

    // ---- 5) @"…" 書式付き文字列 ----
    QStringLiteral("@P_FORM()"),
    QStringLiteral("#FUNCTION"),
    QStringLiteral("OBS_FORM:0 '= @\"@B:{1+2}@[X]@/B@\""),
    QStringLiteral("OBS_FORM:1 '= @\"@C:{3*4}@@/C@\""),
    QStringLiteral("RETURNF 0"),

    // ---- 6) FL3.8 三函数原样副本 ----
    QStringLiteral("@FTAG_PRINT( strText, nExFlag )"),
    QStringLiteral("#FUNCTION"),
    QStringLiteral("#DIMS strText"),
    QStringLiteral("#DIM  nExFlag"),
    QStringLiteral("#DIMS arrTagInfoDefault, 20"),
    QStringLiteral("#DIMS arrTagInfo, 20"),
    QStringLiteral("#DIMS strSplitBuf, 500"),
    QStringLiteral("#DIM  nSplitCount"),
    QStringLiteral("#DIM  nLoop"),
    QStringLiteral("#DIM  nBtnIsNum"),
    QStringLiteral("VARSET arrTagInfoDefault, \"\""),
    QStringLiteral("arrTagInfoDefault:0 '= \"0x\" + TOSTR( GETCOLOR(), \"X6\" )"),
    QStringLiteral("arrTagInfoDefault:2 '= GETFONT()"),
    QStringLiteral("arrTagInfoDefault:4 '= TOSTR( GETSTYLE() )"),
    QStringLiteral("VARSET arrTagInfo, \"\""),
    QStringLiteral("VARSET strSplitBuf, \"\""),
    QStringLiteral("nBtnIsNum = ((nExFlag & 0x04) ? 1 # 0)"),
    QStringLiteral("SPLIT strText, \"@\", strSplitBuf"),
    QStringLiteral("nSplitCount = RESULT"),
    QStringLiteral("FOR nLoop, 0, nSplitCount"),
    QStringLiteral("	IF nLoop % 2 == 0"),
    QStringLiteral("		CALLF FTAG_TAGSETTEXT( strSplitBuf:nLoop, arrTagInfo, nBtnIsNum )"),
    QStringLiteral("	ELSE"),
    QStringLiteral("		SIF (nExFlag & 0x02) > 0"),
    QStringLiteral("			CONTINUE"),
    QStringLiteral("		CALLF FTAG_SETTAGINFO( strSplitBuf:nLoop, arrTagInfo )"),
    QStringLiteral("		CALLF FTAG_TAGSETTEXT( \"\", arrTagInfoDefault, nBtnIsNum )"),
    QStringLiteral("	ENDIF"),
    QStringLiteral("NEXT"),
    QStringLiteral("CALLF FTAG_TAGSETTEXT( \"\", arrTagInfoDefault, nBtnIsNum )"),
    QStringLiteral("IF (nExFlag & 0x01) > 0"),
    QStringLiteral("	PRINTL"),
    QStringLiteral("ENDIF"),
    QStringLiteral("RETURNF 0"),

    QStringLiteral("@FTAG_TAGSETTEXT( strText, arrTagInfo, nBtnIsNum )"),
    QStringLiteral("#FUNCTION"),
    QStringLiteral("#DIMS strText"),
    QStringLiteral("#DIMS REF arrTagInfo, 0"),
    QStringLiteral("#DIM  nBtnIsNum"),
    QStringLiteral("#DIM  nBuf"),
    QStringLiteral("IF STRLENS( arrTagInfo:0 ) > 0"),
    QStringLiteral("	IF ISNUMERIC( arrTagInfo:0 ) == 1"),
    QStringLiteral("		nBuf = TOINT( arrTagInfo:0 )"),
    QStringLiteral("		IF nBuf >= 0"),
    QStringLiteral("			SETCOLOR nBuf"),
    QStringLiteral("		ELSE"),
    QStringLiteral("			RESETCOLOR"),
    QStringLiteral("		ENDIF"),
    QStringLiteral("	ENDIF"),
    QStringLiteral("ENDIF"),
    QStringLiteral("IF STRLENS( arrTagInfo:2 ) > 0"),
    QStringLiteral("	IF CHKFONT( arrTagInfo:2 ) == 1"),
    QStringLiteral("		SETFONT arrTagInfo:2"),
    QStringLiteral("	ENDIF"),
    QStringLiteral("ENDIF"),
    QStringLiteral("IF STRLENS( arrTagInfo:4 ) > 0"),
    QStringLiteral("	nBuf = TOINT( arrTagInfo:4 )"),
    QStringLiteral("	IF nBuf >= 0"),
    QStringLiteral("		FONTSTYLE nBuf"),
    QStringLiteral("	ELSE"),
    QStringLiteral("		FONTSTYLE 0"),
    QStringLiteral("	ENDIF"),
    QStringLiteral("ENDIF"),
    QStringLiteral("IF STRLENS( arrTagInfo:3 ) > 0"),
    QStringLiteral("	VARSET LOCALS, \"\""),
    QStringLiteral("	SPLIT arrTagInfo:3, \",\", LOCALS"),
    QStringLiteral("	PRINT_IMG @\"%LOCALS:0%\""),
    QStringLiteral("ELSEIF STRLENS( arrTagInfo:1 ) > 0"),
    QStringLiteral("	IF nBtnIsNum == 1 && ISNUMERIC( arrTagInfo:1 )"),
    QStringLiteral("		PRINTBUTTON strText, TOINT( arrTagInfo:1 )"),
    QStringLiteral("	ELSE"),
    QStringLiteral("		PRINTBUTTON strText, arrTagInfo:1"),
    QStringLiteral("	ENDIF"),
    QStringLiteral("ELSE"),
    QStringLiteral("	PRINTPLAINFORM %strText%"),
    QStringLiteral("ENDIF"),
    QStringLiteral("RETURNF 0"),

    QStringLiteral("@FTAG_SETTAGINFO( strText, arrTagInfo )"),
    QStringLiteral("#FUNCTION"),
    QStringLiteral("#DIMS strText"),
    QStringLiteral("#DIMS REF arrTagInfo, 0"),
    QStringLiteral("#DIMS strTagType"),
    QStringLiteral("#DIMS strTagValue"),
    QStringLiteral("IF SUBSTRINGU( strText, 0, 1 ) == \"/\""),
    QStringLiteral("	strTagType  '= SUBSTRINGU( strText, 1, -1 )"),
    QStringLiteral("	strTagValue '= \"\""),
    QStringLiteral("ELSE"),
    QStringLiteral("	VARSET LOCALS, \"\""),
    QStringLiteral("	SPLIT strText, \":\", LOCALS"),
    QStringLiteral("	strTagType  '= LOCALS:0"),
    QStringLiteral("	strTagValue '= LOCALS:1"),
    QStringLiteral("	IF RESULT > 1"),
    QStringLiteral("		FOR LOCAL ,2 ,RESULT"),
    QStringLiteral("			strTagValue += \":\" + LOCALS:LOCAL"),
    QStringLiteral("		NEXT"),
    QStringLiteral("	ENDIF"),
    QStringLiteral("ENDIF"),
    QStringLiteral("SELECTCASE strTagType"),
    QStringLiteral("	CASE \"C\""),
    QStringLiteral("		arrTagInfo:0 '= strTagValue"),
    QStringLiteral("	CASE \"B\""),
    QStringLiteral("		arrTagInfo:1 '= strTagValue"),
    QStringLiteral("	CASE \"F\""),
    QStringLiteral("		arrTagInfo:2 '= strTagValue"),
    QStringLiteral("	CASE \"I\""),
    QStringLiteral("		arrTagInfo:3 '= strTagValue"),
    QStringLiteral("	CASE \"S\""),
    QStringLiteral("		arrTagInfo:4 '= strTagValue"),
    QStringLiteral("ENDSELECT"),
    QStringLiteral("RETURNF 0"),
};

int run_tag_print_chain(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);

    qDebug() << "TAG_PRINT -> PRINTBUTTON chain test";
    qDebug() << "=================================";

    VariableStorage storage;
    ProcessState state;
    EraParseTable table(&state);
    ExecutionEngine engine(&storage, nullptr);
    engine.setParseTable(&table);

    ExpressionEvaluator evaluator;
    engine.setExpressionEvaluator(&evaluator);
    table.setExpressionEvaluator(&evaluator);
    table.setVariableStorage(&storage);

    ScriptRunner runner(&table, &engine, &state, &storage);
    runner.setExpressionEvaluator(&evaluator);
    QObject::connect(&state, &ProcessState::continueExecution,
                     &runner, &ScriptRunner::onContinueExecution);
    QObject::connect(&runner, &ScriptRunner::errorOccurred, [](const QString& message) {
        qWarning().noquote() << "[engine]" << message;
    });

    // 记录 PRINTBUTTON 的产出（文本 + 值 + 是否字符串按钮）
    struct Button { QString text; qint64 intValue; QString strValue; bool isString; };
    QList<Button> buttons;
    QObject::connect(&engine, &ExecutionEngine::consolePrintButton,
                     [&buttons](const QString& text, qint64 intValue,
                                const QString& strValue, bool isString) {
        buttons.append({text, intValue, strValue, isString});
    });

    const bool okHeader = table.loadScript(QStringLiteral("tag.ERH"),
                                           buildLines(table, kHeader, QStringLiteral("tag.ERH")),
                                           /*isHeaderFile=*/true);
    check(okHeader, "loadScript(tag.ERH)");
    check(table.loadScript(QStringLiteral("tag.ERB"),
                           buildLines(table, kScript, QStringLiteral("tag.ERB"))),
          "loadScript(tag.ERB)");
    table.setEntryPoint(QStringLiteral("MAIN"));
    table.markLoadComplete();

    // Reject the old string actual for an integer REF at the real load entry.
    // Keep it isolated so an invalid call cannot suppress the valid chain.
    {
        VariableStorage mismatchStorage;
        ProcessState mismatchState;
        EraParseTable mismatchTable(&mismatchState);
        mismatchTable.setVariableStorage(&mismatchStorage);
        mismatchStorage.setSaveVariableTable(&mismatchTable.variableTable());
        const QString file = QStringLiteral("ref_type_mismatch.ERB");
        mismatchTable.loadScript(file, mismatchTable.buildScriptAst(file, {
            QStringLiteral("@MAIN"),
            QStringLiteral("#DIMS IV, 4"),
            QStringLiteral("CALLF P_REF_I(IV)"),
            QStringLiteral("RETURN"),
            QStringLiteral("@P_REF_I(FIX_V)"),
            QStringLiteral("#FUNCTION"),
            QStringLiteral("#DIM REF FIX_V"),
            QStringLiteral("FIX_V = 77"),
            QStringLiteral("RETURNF 0"),
        }, file));
        mismatchTable.markLoadComplete();
        bool rejected = false;
        for (const auto& diagnostic : mismatchTable.parseDiagnostics().all())
            if (diagnostic.severity == DiagSeverity::Error
                && diagnostic.message.contains(QStringLiteral("REF"))) rejected = true;
        check(rejected, "#DIM REF rejects #DIMS actual at load time (C# MatchType)");
        // The container also refuses an integer view of a declared string REF target.
        mismatchStorage.installPrivateScopeTable(mismatchTable.variableTable().buildPrivateNameTable());
        const auto* data = mismatchTable.script(file);
        const QString owner = data->lines.first().scopeKey;
        mismatchStorage.writeString(mismatchStorage.resolveSlot(QStringLiteral("IV"), {0},
            eravar::internName(owner), OperandType::Str), FlatStringValue(QStringLiteral("unchanged")));
        mismatchStorage.setReference(QStringLiteral("FIX_V"),
            eravar::makePrivateStorageKey(owner, QStringLiteral("IV")));
        const auto wrongType = mismatchStorage.resolveSlot(QStringLiteral("FIX_V"), {0},
            eravar::kGlobalScope, OperandType::Int);
        mismatchStorage.writeInt(wrongType, 77);
        check(wrongType.elementType == OperandType::Str
                  && mismatchStorage.readInt(wrongType) == 0
                  && mismatchStorage.readString(mismatchStorage.resolveSlot(QStringLiteral("IV"), {0},
                      eravar::internName(owner), OperandType::Str)).text == QStringLiteral("unchanged"),
              "string REF target rejects integer write without changing token type or value");
    }

    const ExecState st = runner.runToCompletion();
    check(st == ExecState::Halt, "run finished (Halt)");

    const auto gstr = [&storage](const QString& name, int idx) {
        return storage.getStringSlot(name, QList<int>{idx}, eravar::kGlobalScope).text;
    };

    qDebug() << "\n1) SUBSTRINGU（Function_TagSetText.ERB:402/404）";
    check(gstr(QStringLiteral("OBS_PRIM_B"), 0) == QLatin1String("B"),
          "SUBSTRINGU(\"B:999999999\", 0, 1) == \"B\"");
    check(gstr(QStringLiteral("OBS_PRIM_B"), 1) == QLatin1String(":999999999"),
          "SUBSTRINGU(\"B:999999999\", 1, -1) == \":999999999\"");
    check(gstr(QStringLiteral("OBS_PRIM_SLASH"), 0) == QLatin1String("/"),
          "SUBSTRINGU(\"/B\", 0, 1) == \"/\"（解除标签判定）");
    check(gstr(QStringLiteral("OBS_PRIM_SLASH"), 1) == QLatin1String("B"),
          "SUBSTRINGU(\"/B\", 1, -1) == \"B\"");

    qDebug() << "\n2) SPLIT 写入 LOCALS（:409-411）";
    check(gstr(QStringLiteral("OBS_SPLIT"), 0) == QLatin1String("B"),
          "LOCALS:0 == \"B\"（标签类型）");
    check(gstr(QStringLiteral("OBS_SPLIT"), 1) == QLatin1String("999999999"),
          "LOCALS:1 == \"999999999\"（按钮值）");
    check(gstr(QStringLiteral("OBS_SPLIT"), 2) == QLatin1String("2"),
          "RESULT == 2（元素个数）");

    qDebug() << "\n3) 字符串 SELECTCASE / CASE（:419-425）";
    check(gstr(QStringLiteral("OBS_SEL"), 0) == QLatin1String("hit"),
          "SELECTCASE \"B\" 命中 CASE \"B\"");

    qDebug() << "\n4) #DIMS REF 数组形参写回（arrTagInfo 传递）";
    check(gstr(QStringLiteral("FIX_O"), 0) == QLatin1String("written"),
          "#DIMS REF 数组的字符串写入对调用方可见");
    check(gstr(QStringLiteral("OBS_REF"), 2) == QLatin1String("written"),
          "被调函数内读回自己写入的值");
    check(gstr(QStringLiteral("OA"), 0) == QLatin1String("no-size"),
          "#DIMS REF（不写长度）同样写回调用方");
    check(storage.getGlobalInt1DInCurrentFrame(QStringLiteral("IV"), 0) == 77,
          "#DIM REF 标量写回调用方");
    check(storage.getGlobalInt1DInCurrentFrame(QStringLiteral("IA"), 0) == 55,
          "#DIM REF 整数数组元素写回调用方");
    check(gstr(QStringLiteral("OBS_REF_A"), 1) == QLatin1String("preset"),
          "REF 别名让被调函数读到实参的既有内容（读方向）");
    check(gstr(QStringLiteral("OBS_REF_B"), 0) == QLatin1String("plain"),
          "对照：非 REF 的私有数组照旧独立");

    qDebug() << "\n5) @\"…\" 書式付き文字列（{…} 在进 TAG_PRINT 前展开）";
    check(gstr(QStringLiteral("OBS_FORM"), 0) == QLatin1String("@B:3@[X]@/B@"),
          "@\"@B:{1+2}@[X]@/B@\" -> \"@B:3@[X]@/B@\"");
    check(gstr(QStringLiteral("OBS_FORM"), 1) == QLatin1String("@C:12@@/C@"),
          "@\"@C:{3*4}@@/C@\" -> \"@C:12@@/C@\"");

    qDebug() << "\n6) 整链：TAG_PRINT(@\"@B:999999999@[X]@/B@\", 5)";
    check(!buttons.isEmpty(), "至少产出一个按钮（不是只打出文字）");
    if (!buttons.isEmpty()) {
        const Button& b = buttons.last();
        check(b.text == QLatin1String("[X]"), "按钮文本 == \"[X]\"");
        check(!b.isString, "整数按钮（nExFlag & 0x04 + ISNUMERIC）");
        check(b.intValue == 999999999, "按钮值 == 999999999");
    }

    // =====================================================================
    // 7) 外部游戏源文件端到端（可选，默认不做）
    //    外部游戏是别人的成品，不属于本仓库：默认**不**去找它，也不假设它
    //    在哪。只有显式设置 ERA_FL38_ROOT=<游戏目录> 时才跑这一段，
    //    用来在真机脚本上做一次冒烟（路径相对该目录解析）。
    // =====================================================================
    qDebug() << "\n7) 外部游戏源文件（可选：ERA_FL38_ROOT）";
    QStringList candidates;
    const QByteArray rootEnv = qgetenv("ERA_FL38_ROOT");   // 持有临时对象，别取 constData()
    if (!rootEnv.isEmpty())
        candidates.append(QString::fromLocal8Bit(rootEnv)
                          + QStringLiteral("/ERB/SYSTEM/LIBRARY/Function_TagSetText.ERB"));
    QString realPath;
    for (const QString& c : candidates)
        if (QFile::exists(c)) { realPath = c; break; }
    if (realPath.isEmpty()) {
        qDebug().noquote() << "  [skip] 未设置 ERA_FL38_ROOT（外部游戏不在本仓库内，默认跳过）";
    } else {
        QFile file(realPath);
        check(file.open(QIODevice::ReadOnly), "打开 " + realPath);
        const QString text = QString::fromUtf8(file.readAll());
        QStringList src = text.split(QLatin1Char('\n'));
        for (QString& line : src)
            if (line.endsWith(QLatin1Char('\r'))) line.chop(1);

        VariableStorage realStorage;
        ProcessState realState;
        EraParseTable realTable(&realState);
        ExecutionEngine realEngine(&realStorage, nullptr);
        realEngine.setParseTable(&realTable);
        ExpressionEvaluator realEvaluator;
        realEngine.setExpressionEvaluator(&realEvaluator);
        realTable.setExpressionEvaluator(&realEvaluator);
        realTable.setVariableStorage(&realStorage);
        ScriptRunner realRunner(&realTable, &realEngine, &realState, &realStorage);
        realRunner.setExpressionEvaluator(&realEvaluator);
        QObject::connect(&realState, &ProcessState::continueExecution,
                         &realRunner, &ScriptRunner::onContinueExecution);

        QList<Button> realButtons;
        QObject::connect(&realEngine, &ExecutionEngine::consolePrintButton,
                         [&realButtons](const QString& t, qint64 i, const QString& sv, bool isStr) {
            realButtons.append({t, i, sv, isStr});
        });

        check(realTable.loadScript(QStringLiteral("Function_TagSetText.ERB"),
                                   buildLines(realTable, src, realPath)),
              "loadScript(Function_TagSetText.ERB)");
        // 颜色屏那条调用（ポートレイト制御.ERB:329）原样搬过来
        const QStringList callSrc = {
            QStringLiteral("@REAL_MAIN"),
            QStringLiteral("CALLF TAG_PRINT(@\"@B:999999999@[X]@/B@\", 5)"),
            QStringLiteral("RETURN"),
        };
        check(realTable.loadScript(QStringLiteral("caller.ERB"),
                                   buildLines(realTable, callSrc, QStringLiteral("caller.ERB"))),
              "loadScript(caller.ERB)");
        realTable.setEntryPoint(QStringLiteral("REAL_MAIN"));
        realTable.markLoadComplete();
        const ExecState realState2 = realRunner.runToCompletion();
        check(realState2 == ExecState::Halt, "real run finished (Halt)");
        bool found = false;
        for (const Button& b : realButtons)
            if (b.text == QLatin1String("[X]") && !b.isString && b.intValue == 999999999) found = true;
        check(found, "真实 ERB：TAG_PRINT(@\"@B:999999999@[X]@/B@\", 5) 产出 999999999 按钮");
    }

    qDebug() << (g_failures == 0 ? "\nALL OK" : "\nFAILURES: " + QString::number(g_failures));
    return g_failures == 0 ? 0 : 1;
}
} // namespace

} // namespace

// 进程级状态是按进程存在的，不按用例存在：有的用例会把日志过滤器改成
// `*.critical=true` 并装一个吞消息的 handler（它自己进程里无所谓，合并后会让
// 后面的用例一句都印不出来），有的会 QDir::setCurrent。每个用例前后复位，
// 合并后的输出才与逐个跑逐字节一致。
static void resetProcessState() {
    qInstallMessageHandler(nullptr);
    QLoggingCategory::setFilterRules(QString());
}

int main(int argc, char** argv) {
    int failures = 0;
    const QString startDir = QDir::currentPath();
    failures += suite_language::statements::run_statements(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_language::expression_types::run_expression_types(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_language::builtin_functions::run_builtin_functions(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_language::user_functions::run_user_functions(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_language::argument_types::run_argument_types(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_language::print_template::run_print_template(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_language::tag_print_chain::run_tag_print_chain(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    return failures == 0 ? 0 : 1;
}
