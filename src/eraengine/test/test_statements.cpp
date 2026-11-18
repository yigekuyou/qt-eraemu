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

int main(int argc, char* argv[]) {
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
        console->setGridColumns(122);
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
        check(console->displayLineText(1) == "abc" + QString(26, QLatin1Char(' '))
                  + "de" + QString(27, QLatin1Char(' ')),
              "PRINTLC left-aligns consecutive cells to width 29");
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

        console->clearAll(); console->setGridColumns(4);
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
                console->setGridColumns(columns);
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
                    {"[0] A($1)", "[1] B($2)", "[2] C($3)", "[3] D($4)"}, 11, true);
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
        QString plainText, defaultText;
        bool plainNewline = false, defaultNewline = false;
        int plainCount = 0, defaultCount = 0, anyKeyCount = 0;
        QList<QMetaObject::Connection> conns;
        conns << QObject::connect(&engine, &ExecutionEngine::consolePrint,
                                  [&](const QString& t, bool nl) {
                                      plainText = t; plainNewline = nl; ++plainCount;
                                  });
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
        // N 后缀：不换行 + 等键（C# isLineEnd=false + PRINT_WAITINPUT）
        check(run("PRINTN 続き"), "PRINTN 可执行");
        check(plainText == QStringLiteral("続き") && !plainNewline,
              "PRINTN 不换行（保持在未定型行，后续输出接着写）");
        check(anyKeyCount == 1, "PRINTN 打印后等一次按键");
        check(run("PRINTFORMN {1 + 2}"), "PRINTFORMN 可执行");
        check(plainText == QStringLiteral("3") && !plainNewline, "PRINTFORMN 展开格式化串且不换行");
        check(anyKeyCount == 2, "PRINTFORMN 也等键");
        // PRINTDATA 后缀解析（K/D/L/W）
        const auto df = AstBuilder::printDataFlags(QStringLiteral("PRINTDATADW"));
        check(df.debug && df.newline && df.waitInput && !df.kana,
              "PRINTDATADW -> D + 换行 + 等键");
        const auto dfk = AstBuilder::printDataFlags(QStringLiteral("PRINTDATAK"));
        check(dfk.kana && !dfk.debug && !dfk.newline, "PRINTDATAK -> 只置 K");
        check(AstBuilder::printDataFlags(QStringLiteral("PRINTDATADQ")).newline == false
                  && AstBuilder::printDataFlags(QStringLiteral("PRINTDATADQ")).debug == false,
              "PRINTDATADQ（非法后缀）-> 全部缺省");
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
