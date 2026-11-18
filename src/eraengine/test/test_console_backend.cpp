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
// test_console_backend.cpp
//
// 验证显示层（GameView/ConsoleBackend，本身即 QAbstractListModel）：
//   1. 输出写入（print/newline/printButton）与对齐
//   2. 行模型信号：未定型尾行 flush 后 insertRows，newline 摘尾行插已提交行
//   3. CLEARLINE / 容量裁剪 -> removeRows；rowCount 与缓冲恒一致
//   4. 按钮命中 -> 输入信号；generation 失效旧按钮
//   5. 跨行图片 / ypos 图层的区块数据（立絵行距、offsetRows 对齐）
//   6. 空输入语义（对齐 C# doInputToEmueraProgram）
//
// 滚动/窗口的簿记已移交 QML ListView（虚拟化 + reuseItems），不再在此测试。
// ---------------------------------------------------------------------------

#include <QCoreApplication>
#include <QElapsedTimer>
#include <cstdio>
#include <QDebug>
#include <QEventLoop>
#include <QTimer>

#include "ast/print_template.h"
#include "console_backend.h"
#include "console_plane.h"
#include "graphics_store.h"
#include "key_map.h"
#include "resource_image_provider.h"

// 段 -> span 摊平（行结构是「行 -> 段 -> span」两层；断言按最小单位读）
static QList<ConsoleSpan> flatSpansOf(const ConsoleDisplayLine& line) {
    QList<ConsoleSpan> flat;
    for (const ConsoleSegment& seg : line.segments) flat += seg.spans;
    return flat;
}

static int g_failures = 0;

static void check(bool cond, const QString& what) {
    if (cond) {
        qDebug().noquote() << "  [ok ]" << what;
    } else {
        qDebug().noquote() << "  [FAIL]" << what;
        ++g_failures;
    }
}

static QString textOf(const QVariantList& blocks, const QString& name) {
    for (const QVariant& v : blocks) {
        const QVariantMap m = v.toMap();
        if (m.value("text").toString() == name) return m.value("text").toString();
    }
    return QString();
}

static QVariantMap blockOf(const QVariantList& blocks, const QString& name) {
    for (const QVariant& v : blocks) {
        const QVariantMap m = v.toMap();
        if (m.value("text").toString() == name) return m;
    }
    return QVariantMap();
}

int main(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);

    // Opt-in repeatable publication benchmark; no timing thresholds in CI.
    if (qEnvironmentVariableIsSet("EMUERA_STAGE_BENCH")) {
        for (const int count : {1000, 10000, 50000}) {
            for (const bool images : {false, true}) {
                ConsoleBackend c;
                c.setMaxLog(count + 100);
                c.setGridRows(10);
                c.setStageMode(true);
                for (int row = 0; row < count; ++row) {
                    if (images && row % 10 == 0) c.printImage("missing-bench", 100, 100);
                    else c.print("history");
                    c.newline();
                }
                QElapsedTimer timer;
                timer.start();
                c.flush();
                const qint64 initial = timer.nsecsElapsed();
                timer.restart();
                for (int row = 0; row < 20; ++row) {
                    c.print("append"); c.newline(); c.flush();
                }
                std::fprintf(stderr, "BENCH rows=%d images=%d initial_ns=%lld append20_ns=%lld\n",
                             count, images ? count / 10 : 0,
                             static_cast<long long>(initial), static_cast<long long>(timer.nsecsElapsed()));
            }
        }
        return 0;
    }

    // Publication cost is bounded by the dirty suffix, independently of history.
    {
        ConsoleBackend c;
        c.setStageMode(true);
        c.setMaxLog(10001);
        for (int row = 0; row < 10000; ++row) { c.print("history"); c.newline(); }
        c.flush();
        c.resetPerfCounters();
        c.printButton("new", 7); c.newline(); c.flush();
        check(c.perfReport().contains("documentRowBuilds=1"), "append projects only one document row");
        c.resetPerfCounters(); c.flush();
        check(c.perfReport().contains("documentRowBuilds=0"), "unchanged flush projects no history");
        c.print("trim"); c.newline(); c.flush();
        const int last = c.documentModel()->rowCount() - 2;
        const QVariantList blocks = c.documentModel()->data(c.documentModel()->index(last, 0),
                                                           ConsoleBackend::BlocksRole).toList();
        check(blockOf(blocks, "new").value("lineIndex").toInt() == last,
              "incremental document rebinds button row after head trim");
    }
    {
        ConsoleBackend c;
        c.setLineHeight(20); c.setFontSize(20); c.setStageMode(true);
        c.printImage("overhang", 100, 1000); c.newline();
        for (int row = 0; row < 8; ++row) { c.print("plain"); c.newline(); }
        c.printImage("negative", 100, 100, -1000); c.newline();
        c.flush();
        check(c.imageBlocksInRange(5, 6, false).size() == 1,
              "window includes image anchored above visible rows");
        check(c.imageBlocksInRange(-1, 1, false).size() == 2,
              "window includes negative-ypos image anchored below visible rows");
        c.setRedraw(0); c.clearLines(10); c.flush();
        check(c.imageBlocksInRange(5, 6, false).size() == 1, "REDRAW 0 retains published image index");
        c.setRedraw(3);
        check(c.imageBlocksInRange(-1, 6, false).isEmpty(), "forced empty frame clears image index");
    }

    qDebug() << "ConsoleBackend test";
    qDebug() << "===================";

    // PRINTC uses force_button boundaries even beside ordinary PRINT text.
    {
        ConsoleBackend c;
        c.print("prefix");
        c.setColor(Qt::red);
        c.printCell("   end[999]", /*defaultColor=*/true);
        c.print("suffix"); c.newline();
        const auto& segments = c.buffer().at(0).segments;
        check(segments.size() == 3 && !segments.first().isButton && segments.at(1).isButton
                  && segments.at(1).intValue == 999 && !segments.last().isButton,
              "PRINTC seals both boundaries and makes only the bracketed cell clickable");
        check(segments.size() == 3 && !segments.at(1).spans.first().style.color.isValid()
                  && segments.last().spans.first().style.color == QColor(Qt::red),
              "PRINTCD ignores SETCOLOR for the cell and restores it for following PRINT");
        c.clearAll();
        c.printCell(QString());
        check(c.currentLineEmpty() && c.lineCount() == 0, "empty cell creates no pending spans or rows");
    }
    {
        ConsoleBackend c;
        c.setWrappingEnabled(true); c.setGridColumns(4);
        c.newline();
        check(c.buffer().count() == 1 && c.logicalLineCount() == 1,
              "wrapped console preserves an explicit empty newline");
        c.notifyReuseLastLine("123456789");
        check(c.buffer().count() == 2 && c.buffer().at(1).plainText() == "123456789"
                  && c.buffer().at(1).isTemporary && c.wrappingEnabled(),
              "REUSELASTLINE remains a single temporary row when ordinary wrapping is enabled");
        c.notifyReuseLastLine("replacement");
        check(c.buffer().count() == 2 && c.buffer().at(1).plainText() == "replacement",
              "unwrapped temporary row is replaced as one logical line");
    }

    // C# PointingSring: buttons, ordinary spans, blank space and client exit.
    {
        ConsoleBackend c;
        c.setFontSize(20);
        c.setLineHeight(20);
        c.setTextboxViewport(320, 180, 20);
        c.printButton("integer", -42);
        c.newline();
        c.printButtonStr("string", "choice");
        c.newline();
        c.print("plain");
        c.flush();
        c.updatePointer(0.5, 0.5);
        check(c.pointingButton() == "-42", "MOUSEB integer button uses decimal text");
        c.updatePointer(1.5, 0.5);
        check(c.pointingButton() == "choice", "MOUSEB string button uses input text");
        c.updatePointer(2.5, 0.5);
        check(c.pointingButton().isEmpty(), "ordinary span clears pointer button");
        c.updatePointer(0.5, 0.5);
        c.setPointerViewport(0);
        c.updateViewportPointer(-1, 10);
        check(c.pointingButton() == "-42", "client exit retains previous pointer span");
        c.updateViewportPointer(300, 10);
        check(c.pointingButton().isEmpty(), "blank space clears pointer button");
        c.notifyInputRequested("INPUTMOUSEKEY");
        c.submitMouseKey(1, 10, 5, -170, 0);
        check(c.pointingButton() == "-42", "primitive injection shares viewport hit test");
    }
    {
        ConsoleBackend c;
        c.setTextboxViewport(320, 180, 20);
        const QRect initial(0, 180, 320, 20);
        check(c.textboxRect() == initial, "textbox defaults to client bottom row");
        c.moveTextbox(0, 0, 120);
        check(c.textboxRect() == QRect(0, 160, 120, 20), "MOVETEXTBOX applies C# bottom offset");
        c.setAtDisplayEnd(false);
        c.moveTextbox(999, -999, 999);
        check(c.textboxRect() == QRect(0, 160, 120, 20), "backlog keeps applied rectangle");
        c.setAtDisplayEnd(true);
        check(c.textboxRect() == QRect(270, 160, 50, 20), "tail applies clamped pending rectangle");
        c.moveTextbox(-1, 999, -1);
        check(c.textboxRect() == QRect(0, 0, 50, 20), "negative width clamps to minimum 50");
        c.resumeTextbox();
        check(c.textboxRect() == initial, "RESUMETEXTBOX restores original geometry");
        c.setAtDisplayEnd(false);
        c.moveTextbox(1, 1, 100);
        c.resumeTextbox();
        c.setAtDisplayEnd(true);
        check(c.textboxRect() == initial, "RESUMETEXTBOX also clears deferred override");
    }

    // Empty combat labels must retain their explicit button value in the model.
    {
        ConsoleBackend console;
        console.printTemplate(PrintTemplateCompiler::parseRuntimeMarkup(
            QStringLiteral("<button value='7'></button>")));
        console.flush();
        int buttons = 0;
        for (int row = 0; row < console.rowCount(); ++row) {
            for (const QVariant& block : console.lineBlocks(row)) {
                const QVariantMap item = block.toMap();
                if (!item.value("isButton").toBool()) continue;
                ++buttons;
                check(item.value("btnValue").toString() == QStringLiteral("7"),
                      "empty combat button model value is 7 (never _)");
            }
        }
        check(buttons == 1, "empty combat label creates exactly one model button");
        console.newline();
        check(ConsolePlane::inspect(console.buffer(), console.layout()).isEmpty(),
              "empty combat button has no invalid drawable span");
        check(console.lineText(0).isEmpty(), "empty combat button adds no placeholder text");
        check(flatSpansOf(console.buffer().at(0)).isEmpty(),
              "value-only button does not add layout extent");
    }

    // ---- 1. 输出写入 ----
    qDebug() << "\n1) 输出写入（print/newline）";
    {
        ConsoleBackend console;
        for (const QString& s : QStringList{"A", "B", "C", "D", "E"}) {
            console.print(s);
            console.newline();
        }
        check(console.lineCount() == 5, "lineCount == 5");
        check(console.rowCount() == 5, "rowCount == 5（已提交行全部入模）");
        check(console.lineText(0) == "A" && console.lineText(4) == "E",
              "缓冲行序 A..E");
    }

    // Insertion notifications must bracket the mutation, including head trim.
    {
        ConsoleBackend c;
        c.setMaxLog(3);
        int before = -1;
        QObject::connect(&c, &QAbstractItemModel::rowsAboutToBeInserted,
                         [&](const QModelIndex&, int first, int) {
            before = c.rowCount();
            check(first == before, "insert starts at pre-mutation rowCount");
        });
        QObject::connect(&c, &QAbstractItemModel::rowsInserted,
                         [&](const QModelIndex&, int first, int last) {
            check(c.rowCount() == before + last - first + 1,
                  "rowsInserted observes the completed mutation");
        });
        for (int i = 0; i < 6; ++i) { c.print(QString::number(i)); c.newline(); }
        check(c.rowCount() == 3 && c.lineText(0) == "3", "trimmed insertion preserves rows");
    }

    // ---- 2. 行模型信号：未定型尾行 ----
    qDebug() << "\n2) 行模型信号（尾行 insert/dataChanged）";
    {
        ConsoleBackend c;
        int inserted = 0, removed = 0, dataChanges = 0;
        QObject::connect(&c, &QAbstractItemModel::rowsInserted,
                         [&](const QModelIndex&, int, int) { ++inserted; });
        QObject::connect(&c, &QAbstractItemModel::rowsRemoved,
                         [&](const QModelIndex&, int, int) { ++removed; });
        QObject::connect(&c, &QAbstractItemModel::dataChanged,
                         [&](const QModelIndex&, const QModelIndex&, const QList<int>&) { ++dataChanges; });

        c.print("A");
        check(inserted == 0, "print 不发信号（未定型行等帧发布）");
        c.flush();
        check(inserted == 1 && c.rowCount() == 1, "flush：尾行 insertRows 1 次");
        check(textOf(c.lineBlocks(0), "A") == "A", "尾行数据可读（A）");

        c.print("B");
        c.flush();
        check(dataChanges == 1 && inserted == 1 && removed == 0,
              "尾行内容增长只走 dataChanged（行数不变，不重建）");
        check(c.lineBlocks(0).size() >= 2, "尾行摊平含 A、B 两个区块");

        c.newline();
        check(removed == 1 && inserted == 2 && c.rowCount() == 1,
              "newline：尾行摘除 + 已提交行插入（rowCount 不变）");

        for (int i = 0; i < 100; ++i) { c.print("batch"); c.newline(); }
        check(c.rowCount() == c.lineCount(), "rowCount 与缓冲行数恒一致");
        check(textOf(c.lineBlocks(c.rowCount() - 1), "batch") == "batch",
              "最后一行数据可读");
    }

    // ---- 3. CLEARLINE / 容量裁剪 -> removeRows ----
    qDebug() << "\n3) CLEARLINE 与容量裁剪";
    {
        ConsoleBackend c;
        c.print("A"); c.newline();
        c.print("B"); c.newline();
        c.print("C"); c.newline();
        c.flush();
        check(c.lineCount() == 3 && c.logicalLineCount() == 3, "3 行，LINECOUNT == 3");

        int removed = 0, first = -1, last = -1;
        QObject::connect(&c, &QAbstractItemModel::rowsRemoved,
                         [&](const QModelIndex&, int f, int l) {
                             ++removed; first = f; last = l;
                         });
        c.clearLines(2);
        check(removed == 1 && first == 1 && last == 2, "CLEARLINE 2 -> 尾部区间 removeRows(1..2)");
        check(c.lineCount() == 1 && c.lineText(0) == "A", "只剩 A");
        check(c.logicalLineCount() == 1, "CLEARLINE 后 LINECOUNT == 1");

        c.clearLines(0);
        check(c.lineCount() == 1 && c.logicalLineCount() == 1,
              "CLEARLINE 0 不删除且不改变 LINECOUNT");
        c.clearLines(-1);
        check(c.lineCount() == 1 && c.logicalLineCount() == 1,
              "CLEARLINE 负数不删除且不改变 LINECOUNT");
        c.clearLines(4);
        // C# deleteLine：`while (delNum < num) { if (displayLineList.Count == 0) break; … }`
        // 之后还有 `if (delNum < num) logicalLineCount -= num - delNum;`
        // —— 短删的差额照扣，LINECOUNT **可以为负**（era 系脚本的
        // `CLEARLINE LINECOUNT` 在行为空时就走到这条）。这里剩 1 行、请求 4，
        // 实删 1 -> logicalLineCount = 0 - (4-1) = -3。
        check(c.lineCount() == 0 && c.logicalLineCount() == -3,
              "CLEARLINE 超量请求：按 C# 短删补偿，LINECOUNT 变负（0-3 = -3）");
        // 一時行替换走同一入口但**不**做补偿（C# 只在 LastLineIsTemporary 时
        // deleteLine(1)，请求量与现存行数总是相等）—— 这里直接验证语义边界：
        // 负数计数下再删一行仍是「按实际删除递减」。
        c.print("D"); c.newline(); c.flush();
        check(c.logicalLineCount() == -2, "负数计数下追加一行：-3 + 1 = -2");
    }
    // 「一時行」（REUSELASTLINE / DQPRINT）：
    //   * 一時行本身要出现在屏上；
    //   * 紧跟的下一行输出**顶掉**它（C# addDisplayLine 的 deleteLine(1)），
    //     而不是把它自己（以及下一行）一起吞掉。
    {
        ConsoleBackend c;
        c.print("[A] first"); c.newline();
        c.notifyReuseLastLine("[B] temp1");
        c.flush();
        check(c.lineCount() == 2 && c.lineText(1) == "[B] temp1",
              "一時行（REUSELASTLINE）自身可见");
        check(c.lineBlocks(1).size() > 0, "一時行摊平非空（不是空行）");

        c.print("[C] plain-after-temp");
        c.newline();
        c.flush();
        check(c.lineCount() == 2, "紧随一時行的下一行顶掉它（行数不变）");
        check(c.lineText(0) == "[A] first" && c.lineText(1) == "[C] plain-after-temp",
              "顶掉的是舊一時行，本行文本完整（不再被吞）");
        check(c.logicalLineCount() == 2, "一時行替换不动 LINECOUNT");

        // 连续 REUSELASTLINE（DQPRINT 逐字动画）：整句始终只占一行
        for (int i = 0; i < 5; ++i)
            c.notifyReuseLastLine(QStringLiteral("[D] tick %1").arg(i));
        c.flush();
        check(c.lineCount() == 3 && c.lineText(2) == "[D] tick 4",
              "连续一時行只保留最后一条（动画不堆行）");
        check(c.logicalLineCount() == 3, "连续一時行替换仍不动 LINECOUNT");

        c.clearLines(1);
        check(c.lineCount() == 2 && c.lineText(1) == "[C] plain-after-temp",
              "CLEARLINE 能删掉一時行（按逻辑行）");
        check(c.logicalLineCount() == 2, "删一時行后 LINECOUNT 按实际行数递减");
    }
    {
        ConsoleBackend c;
        c.setMaxLog(24);   // 小容量：min(kTrimBatch, cap) = 24，溢出即裁
        int removedBatches = 0;
        QObject::connect(&c, &QAbstractItemModel::rowsRemoved,
                         [&](const QModelIndex&, int, int) { ++removedBatches; });
        for (int i = 0; i < 100; ++i) { c.print(QStringLiteral("L%1").arg(i)); c.newline(); }
        check(c.lineCount() == 24, "容量 24 -> lineCount 恒为 24");
        check(c.rowCount() == c.lineCount(), "rowCount 与缓冲一致（头部裁剪有信号）");
        check(removedBatches > 0, "头部裁剪发出 removeRows");
        check(c.lineText(0) == QStringLiteral("L76"), "最旧保留 L76（丢最旧 76 行）");
    }

    // ---- 4. 按钮与输入；generation 失效 ----
    qDebug() << "\n4) 按钮与输入";
    {
        ConsoleBackend console;
        int submitted = -1;
        QObject::connect(&console, &ConsoleBackend::inputSubmitted,
                         [&submitted](qint64 v) { submitted = static_cast<int>(v); });

        console.clearAll();
        console.notifyInputRequested("INPUT");   // 输入裁决：等待整数型输入后按钮才可提交
        console.printButton("[1] 选择一", 1);
        console.printButton("[2] 选择二", 2);
        console.newline();
        const int buttonRow = console.lineCount() - 1;

        // 两个按钮在同一行；点击第 2 个
        console.clickAt(buttonRow, 1);
        check(submitted == 2, "clickAt(button#1) -> inputSubmitted(2)");

        // 提交后引擎会走 notifyInputCommitted：等待结束 -> 同一批按钮不可再点
        //（C# state != WaitInput 时 selectingButton 被清空）
        console.notifyInputCommitted();
        submitted = -1;
        console.clickAt(buttonRow, 0);
        check(submitted == -1, "提交后等待结束，旧按钮不可再点");

        // 脚本在**同一句 INPUT** 原地重等（ASK_YN 非法值循环）：没有新按钮时
        // C# 不推进世代 -> 旧按钮恢复可点。旧实现每次提交都 ++generation，把
        // 整屏按钮误杀成「点一下就全死」。
        console.notifyInputRequested("INPUT", QVariant(), false,
                                     QStringLiteral("SYSTEM/FUNCTION/_FUNCTION.ERB:2744"));
        submitted = -1;
        console.clickAt(buttonRow, 0);
        check(submitted == 1, "同一输入行原地重等：旧按钮仍可点");

        // 但换到另一个输入行（仍然没有新按钮）-> C# 强制推进世代，旧按钮失效
        console.notifyInputDone();
        console.notifyInputRequested("INPUT", QVariant(), false,
                                     QStringLiteral("SYSTEM/FUNCTION/_FUNCTION.ERB:9999"));
        submitted = -1;
        console.clickAt(buttonRow, 0);
        check(submitted == -1, "换输入行后旧按钮失效");

        // 新一批按钮可点击
        console.printButton("[3] 新选择", 3);
        console.newline();
        console.clickAt(console.lineCount() - 1, 0);
        check(submitted == 3, "new generation button clickable");

        // 输入权限通过 QObject 属性更新，不替换任何行的绘制数据。
        ConsoleBackend partial;
        partial.print("静态文本");
        partial.newline();
        partial.printButton("按钮", 1);
        partial.newline();
        int changedRows = 0;
        QObject::connect(&partial, &QAbstractItemModel::dataChanged,
                         [&](const QModelIndex&, const QModelIndex&, const QList<int>& roles) {
            if (roles == QList<int>{ConsoleBackend::BlocksRole}) ++changedRows;
        });
        partial.notifyInputRequested("INPUT");
        check(changedRows == 0, "输入请求不替换按钮行的 BlocksRole");
        partial.notifyInputDone();
        check(changedRows == 0, "输入结束不替换绘制数据");
    }

    // ---- 4b. 鼠标输入的交付槽：键号 / 修饰位 / 按钮串 / 空白点击 ----
    // 依据是私家版 fork `emuera.em/Emuera/UI/Framework/Forms/MainWindow.cs`：
    //   :640 RESULT[3]、:641 RESULT[2]（等待期间按过修饰键才写）、
    //   :646 RESULTS[1]、:647/652/657 RESULT[1]；:664-694 是「没点到按钮」的另一支。
    // 原版 `Emuera/` 树里没有这些分支（RESULT:1..4 只由 InputMouseKey 写），
    // 引错树会把 FL3.8 的鼠标交互抄没 —— 见 test/README.md「参考树」一节。
    // 这里钉住两个易错点：Qt 的 MiddleButton 是 4（脚本侧要 3），
    // 以及没开鼠标输入的等待**不该**产生这些槽。
    {
        ConsoleBackend console;
        int gotButton = 0;
        int gotMods = -1;
        QString gotString;
        bool gotHit = false;
        int clicks = 0;
        QObject::connect(&console, &ConsoleBackend::mouseButtonClicked,
                         [&](int button, int mods, const QString& text, bool hit) {
            ++clicks;
            gotButton = button;
            gotMods = mods;
            gotString = text;
            gotHit = hit;
        });
        console.clearAll();
        console.notifyInputRequested("INPUTS", QVariant(), /*mouseInput=*/true);
        console.printButton(QStringLiteral("角色"), 100005);
        console.newline();
        const int row = console.lineCount() - 1;

        // fork MainWindow.cs:1154-1167：修饰键必须先在等待期间按下才被记账。
        console.notifyKeyDown(Qt::ShiftModifier | Qt::ControlModifier);
        console.clickAt(row, 0, Qt::MiddleButton,
                        Qt::ShiftModifier | Qt::ControlModifier);
        check(gotButton == 3, "中键换算成脚本编号 3（Qt MiddleButton 是 4）");
        check(gotMods == (KeyMap::EmuShift | KeyMap::EmuControl),
              "修饰位 = Shift|Control（WinForms Keys 值）");
        check(gotString == QStringLiteral("100005"),
              "按钮字符串进 RESULTS:1 的载荷");
        check(gotHit, "点到按钮 -> C# :636-664 分支（hitButton = true）");

        // 点在空白处（segmentIndex = -1）：C# :666-693 分支，同样要发信号，
        // 但 hitButton = false、没有按钮串。
        console.clickAt(row, -1, Qt::LeftButton, Qt::NoModifier);
        check(clicks == 2, "空白点击也发 mouseButtonClicked（C# 分支B）");
        check(!gotHit, "空白点击 -> hitButton = false");
        check(gotString.isEmpty(), "空白点击没有按钮串");

        // H5：整数等待的空白点击不能把空串当成 0 提交，也不能推进按钮世代。
        ConsoleBackend integerBlank;
        int integerSubmits = 0;
        QObject::connect(&integerBlank, &ConsoleBackend::inputSubmitted,
                         [&](qint64) { ++integerSubmits; });
        integerBlank.notifyInputRequested("INPUT", QVariant(), /*mouseInput=*/true);
        integerBlank.printButton(QStringLiteral("整数按钮"), 9);
        integerBlank.newline();
        const quint64 integerGeneration = integerBlank.clickableGeneration();
        integerBlank.clickAt(integerBlank.lineCount() - 1, -1, Qt::LeftButton, Qt::NoModifier);
        check(integerSubmits == 0 && integerBlank.waitingInput(),
              "整数等待点空白不提交空串（fork :664-694 交空串，Int64.TryParse 失败即不提交）");
        check(integerBlank.clickableGeneration() == integerGeneration,
              "整数等待点空白不推进按钮世代");

        // 没开鼠标输入：同一个按钮被点击时不该发这个信号
        ConsoleBackend plain;
        int plainClicks = 0;
        QObject::connect(&plain, &ConsoleBackend::mouseButtonClicked,
                         [&](int, int, const QString&, bool) { ++plainClicks; });
        plain.clearAll();
        plain.notifyInputRequested("INPUT");    // mouseInput 缺省 false
        plain.printButton(QStringLiteral("普通"), 7);
        plain.newline();
        plain.clickAt(plain.lineCount() - 1, 0, Qt::RightButton, Qt::ShiftModifier);
        check(plainClicks == 0, "未开鼠标输入时右键不发 mouseButtonClicked");

        // H3：等待开始后按下 Ctrl 才能进入按钮分支的 RESULT:2。
        ConsoleBackend afterWait;
        int afterWaitMods = -1;
        QObject::connect(&afterWait, &ConsoleBackend::mouseButtonClicked,
                         [&](int, int mods, const QString&, bool hit) {
            if (hit) afterWaitMods = mods;
        });
        afterWait.notifyInputRequested("INPUTS", QVariant(), true);
        afterWait.printButton(QStringLiteral("after-wait"), 11);
        afterWait.newline();
        afterWait.notifyKeyDown(Qt::ControlModifier);
        afterWait.clickAt(afterWait.lineCount() - 1, 0, Qt::LeftButton, Qt::NoModifier);
        check(afterWaitMods == KeyMap::EmuControl,
              "H3：等待后按下 Ctrl -> RESULT:2 含 Ctrl 位");

        // H3：等待前按住 Ctrl 没有等待期间的 KeyDown，按下新等待后点击不应写修饰位。
        ConsoleBackend beforeWait;
        int beforeWaitMods = -1;
        QObject::connect(&beforeWait, &ConsoleBackend::mouseButtonClicked,
                         [&](int, int mods, const QString&, bool hit) {
            if (hit) beforeWaitMods = mods;
        });
        beforeWait.notifyKeyDown(Qt::ControlModifier);
        beforeWait.notifyInputRequested("INPUTS", QVariant(), true);
        beforeWait.printButton(QStringLiteral("before-wait"), 12);
        beforeWait.newline();
        beforeWait.clickAt(beforeWait.lineCount() - 1, 0, Qt::LeftButton, Qt::ControlModifier);
        check(beforeWaitMods == 0,
              "H3：等待前按住 Ctrl -> RESULT:2 不写（旧值保持）");
    }
    // 直接暴露给 QML/DBus 的提交入口也必须遵守一次等待只交付一次；
    // clickAt 通过 buttonValueAccepted 已有同等保护，但公开提交函数此前没有。
    {
        ConsoleBackend c;
        int integerSignals = 0;
        int stringSignals = 0;
        QObject::connect(&c, &ConsoleBackend::inputSubmitted,
                         [&integerSignals](qint64) { ++integerSignals; });
        QObject::connect(&c, &ConsoleBackend::inputSubmittedString,
                         [&stringSignals](const QString&) { ++stringSignals; });

        c.notifyInputRequested(QStringLiteral("INPUT"));
        c.submitInput(11);
        c.submitInput(12);
        check(integerSignals == 1, "同一整数等待重复 submitInput 只交付一次");

        c.notifyInputDone();
        c.notifyInputRequested(QStringLiteral("INPUTS"));
        c.submitInputString(QStringLiteral("a"));
        c.submitInputString(QStringLiteral("b"));
        check(stringSignals == 1, "同一字符串等待重复 submitInputString 只交付一次");

        c.notifyInputDone();
        c.notifyInputRequested(QStringLiteral("WAIT"));
        c.submitAnyKey();
        c.submitAnyKey();
        check(integerSignals == 2, "同一任意键等待重复 submitAnyKey 只交付一次");
    }
    {
        ConsoleBackend c;
        check(c.lastLineIsEmpty(), "空控制台的末行视为空");
        c.print("普通行");
        c.newline();
        check(!c.lastLineIsTemporary() && !c.lastLineIsEmpty(),
              "普通提交行不是临时行且非空");
        c.notifyReuseLastLine("临时行");
        c.flush();
        check(c.lastLineIsTemporary() && !c.lastLineIsEmpty(),
              "临时提交行状态可见");
        c.clearLines(2);
        check(c.lastLineIsEmpty(), "删除临时行和前行后末行状态为空");
    }
    // INPUTMOUSEKEY（C# InputType.PrimitiveMouseKey）在 newGeneration() 里
    // **两个分支都不进**：不 ++newButtonGeneration，也不翻 lastButtonIsInput。
    // 所以它不作废屏上已有按钮。旧实现把它并进「整数分支」，一次鼠标等待就把
    // 常驻菜单的世代推走 —— FL3.8 的界面随即「点不动」（QML 的 clickable 读
    // 同一个判据，MouseArea 整片 disabled）。
    {
        ConsoleBackend c;
        const QString key = QStringLiteral("SHOP/SHOP.ERB:179");
        c.printButton("old", 9);
        c.newline();
        c.notifyInputRequested("INPUTMOUSEKEY", QVariant(), false, key);
        c.notifyInputDone(); // a timer or direct engine input resumed execution
        c.printButton("new", 10);
        c.newline();
        c.notifyInputRequested("INPUT", QVariant(), false, key);
        int value = -1;
        QObject::connect(&c, &ConsoleBackend::inputSubmitted, [&](qint64 v) { value = v; });
        c.clickAt(1, 0);
        check(value == 10, "new prompt remains clickable after automatic completion");
        // 同句重等（lineChanged == false）：屏上 gen=1 的 old 按钮必须仍然可点。
        // 旧实现让 INPUTMOUSEKEY 走整数分支，new 在这里已经被推到 2，于是一次
        // 鼠标等待就把 old 判成过期 —— 界面上就是「整屏按钮点不动」。
        value = -1;
        c.notifyInputDone();
        c.notifyInputRequested("INPUT", QVariant(), false, key);
        c.clickAt(0, 0);
        check(value == 9, "INPUTMOUSEKEY 不作废屏上旧按钮（C# 两支都不进）");
    }
    // WAIT/ANYKEY：C# newGeneration() 第一行 `if (!inputReq.NeedValue) return;`
    // —— 世代簿记完全不动。回归「一次 WAIT 之后整屏按钮全死」：
    // 字符串等待 -> WAIT（同一输入行）-> 再次字符串等待，按钮必须仍可点。
    {
        ConsoleBackend c;
        const QString key = QStringLiteral("SHOP/SHOP.ERB:179");
        c.printButton("[菜单]", 7);
        c.newline();
        c.notifyInputRequested("INPUTS", QVariant(), false, key);
        check(c.hasEnabledButton(), "字符串等待：刚打印的按钮可点");
        c.notifyInputDone();

        c.notifyInputRequested("WAIT", QVariant(), false, key);
        check(c.hasEnabledButton(), "WAIT 不作废屏上按钮（不翻 lastButtonIsInput）");
        c.notifyInputDone();

        c.notifyInputRequested("TWAIT", QVariant(), false, key);
        check(c.hasEnabledButton(), "TWAIT（无值等待）不作废屏上按钮");
        c.notifyInputDone();

        c.notifyInputRequested("INPUTS", QVariant(), false, key);
        check(c.hasEnabledButton(),
              "WAIT 之后的同句重等：按钮仍可点（旧实现此处整屏按钮过期）");
        check(c.clickableGeneration() == 1,
              QString("WAIT 不推进可点击世代（实际 %1）").arg(c.clickableGeneration()));
    }
    // FLpedia reserves panel height with empty body lines after a div. Empty
    // lines and ordinary text do not invalidate buttons; generation changes do.
    for (const bool divButton : {false, true}) {
        ConsoleBackend c;
        if (divButton)
            c.printTemplate(PrintTemplateCompiler::parseRuntimeMarkup(QStringLiteral(
                "<div rect='0px,0px,200px,600px'><button value='exit'>关闭</button></div>")));
        else { c.printButtonStr("关闭", "exit"); c.newline(); }
        for (int i = 0; i < 40; ++i) c.newline();
        c.print("footer"); c.newline();
        check(c.hasEnabledButton(), "BINPUT 跨过空行和普通正文仍能找到当前世代按钮");
        c.breakButtons();
        check(!c.hasEnabledButton(), "跨空行查询仍排除 BREAKBUTTON 作废的按钮");
        c.print("new prompt"); c.newline();
        check(!c.hasEnabledButton(), "新提示不会复活历史世代按钮");
        c.clearAll();
        check(!c.hasEnabledButton(), "清屏后没有遗留按钮");
    }
    // INPUTANY（C# InputType.AnyValue）两条都要成立，缺一条就退化：
    //   1) NeedValue 为**真**（InputRequest.cs:36）-> 不能像 WAIT 那样直接返回；
    //   2) 落**字符串**分支（EmueraConsole.cs:563-572 `case InputType.AnyValue:`
    //      与 StrValue 同组，落 lastButtonIsInput = false）。
    // 判据：与 INPUTS 结果一致、与 WAIT 不一致。
    {
        // print 按钮 -> 一次该类型等待 -> 同一输入行的整数等待。
        // 字符串分支把 lastButtonIsInput 置假，随后的整数等待会作废旧按钮；
        // WAIT 不碰标志，旧按钮保持可点。
        auto probe = [](const QString& kind) {
            ConsoleBackend c;
            const QString key = QStringLiteral("SHOP/SHOP.ERB:179");
            c.printButton("[old]", 7);
            c.newline();
            c.notifyInputRequested(kind, QVariant(), false, key);
            c.notifyInputDone();
            c.notifyInputRequested("INPUT", QVariant(), false, key);
            return QPair<quint64, bool>(c.clickableGeneration(), c.hasEnabledButton());
        };
        const auto any = probe(QStringLiteral("INPUTANY"));
        const auto str = probe(QStringLiteral("INPUTS"));
        const auto wait = probe(QStringLiteral("WAIT"));
        check(any == str,
              QString("INPUTANY 与 INPUTS 世代结果一致（AnyValue 走字符串分支）"
                      " any=%1/%2 str=%3/%4")
                  .arg(any.first).arg(any.second).arg(str.first).arg(str.second));
        check(any != wait,
              QString("INPUTANY 需要取值，不像 WAIT 那样直接返回"
                      " any=%1/%2 wait=%3/%4")
                  .arg(any.first).arg(any.second).arg(wait.first).arg(wait.second));
        check(!any.second && any.first == 2,
              QString("INPUTANY 走字符串分支：旧按钮作废、世代推进到 2（实际 gen=%1 enabled=%2）")
                  .arg(any.first).arg(any.second));
    }

    // Private EmueraConsole.cs:1087-1089 Print(str); PrintFlush(false).
    // Reverse the old "value only in textbox, body empty" contract.
    {
        ConsoleBackend c;
        c.print("[A]");
        c.newline();
        c.notifyInputRequested("INPUT");
        c.submitIntegerText("+0012");
        c.notifyInputCommitted();
        check(c.buffer().count() == 2, "提交后正文多一条回显行（CLEARLINE 记账）");
        check(c.lineText(1) == "+0012", "回显原始整数文本，不只打印转换后的数值");
        check(c.textboxText().isEmpty(), "回显留在正文，输入栏清空");
        check(!c.waitingInput(), "提交收尾结束等待");
        check(c.displayLineText(1) == "+0012", "回显对显示模型可见");
    }
    {
        ConsoleBackend c;
        c.print("prompt>");
        c.notifyInputRequested("INPUTS");
        c.submitStringText("[99]"); c.notifyInputCommitted(); c.flush();
        check(c.lineCount() == 2 && c.logicalLineCount() == 2,
              "等待入口提交提示语，输入回显独立成行");
        check(c.lineText(0) == "prompt>" && c.lineText(1) == "[99]",
              "提示语与回显不跨等待拼接");
        const auto blocks = c.lineBlocks(c.lineCount() - 1);
        const auto echo = blocks.last().toMap();
        check(echo.value("inputEcho").toBool() && !echo.value("isButton").toBool(),
              "回显是 QML 输入框文本，即使像按钮也不创建按钮");
        c.clearLines(1);
        check(c.lineCount() == 1 && c.logicalLineCount() == 1 && c.lineText(0) == "prompt>",
              "CLEARLINE 1 仅删除真实输入回显行");
    }
    {
        // WAIT / ANYKEY 与 INPUTMOUSEKEY 没有 str（C# PrintFlush(false) 空操作），不占行
        ConsoleBackend c;
        c.print("[A]");
        c.newline();
        c.notifyInputRequested("WAIT");
        c.notifyInputCommitted();
        check(c.buffer().count() == 1, "WAIT 提交不产出行");
        c.notifyInputRequested("INPUTMOUSEKEY");
        c.notifyInputCommitted();
        check(c.buffer().count() == 1, "INPUTMOUSEKEY 提交不产出行");
        // 未在等待时调用：无副作用
        c.notifyInputCommitted();
        check(c.buffer().count() == 1, "非等待状态下提交流程无副作用");
    }

    // ---- 输入类型 ↔ 按钮类型的裁决（C# SelectedString / SelectedInteger）----
    // 用户现场：FL3.8 的 CHARACTER_EDIT 屏（BINPUTS，字符串输入）按钮全是整数
    // 按钮（[取消]=30000），旧规则「字符串输入只收字符串按钮」把整屏按钮变成死键。
    qDebug() << "\n输入裁决";
    {
        ConsoleBackend c;
        int intValue = -1;
        QString strValue;
        bool strSubmitted = false;
        QObject::connect(&c, &ConsoleBackend::inputSubmitted,
                         [&](qint64 v) { intValue = static_cast<int>(v); });
        QObject::connect(&c, &ConsoleBackend::inputSubmittedString,
                         [&](const QString& v) { strSubmitted = true; strValue = v; });

        // 1) 字符串输入（BINPUTS）+ 整数按钮 -> 可点，交按钮值的十进制文本
        c.printButton("[取消]", 30000);
        c.newline();
        c.notifyInputRequested("BINPUTS");
        check(c.acceptsIntegerButtons() && c.acceptsStringButtons(),
              "BINPUTS：整数按钮与字符串按钮都接受（QML clickable 由此取值）");
        c.clickAt(0, 0);
        check(strSubmitted && strValue == "30000",
              QString("BINPUTS + 整数按钮 -> inputSubmittedString(\"30000\")，实得 \"%1\"").arg(strValue));
        check(intValue == -1, "BINPUTS + 整数按钮不走 inputSubmitted");

        // 2) 整数输入（INPUT）+ 字符串按钮 -> 仍被忽略（C# SelectedInteger 返回 null）
        ConsoleBackend d;
        int dInt = -1;
        QString dStr;
        bool dStrSubmitted = false;
        QObject::connect(&d, &ConsoleBackend::inputSubmitted,
                         [&](qint64 v) { dInt = static_cast<int>(v); });
        QObject::connect(&d, &ConsoleBackend::inputSubmittedString,
                         [&](const QString& v) { dStrSubmitted = true; dStr = v; });
        d.printButtonStr("[字符串]", "abc");
        d.newline();
        d.notifyInputRequested("INPUT");
        check(d.acceptsIntegerButtons() && !d.acceptsStringButtons(),
              "INPUT：只接受整数按钮");
        d.clickAt(0, 0);
        check(!dStrSubmitted && dInt == -1, "INPUT + 字符串按钮 -> 忽略（不交付、不推进世代）");

        // 3) 整数输入（INPUT）+ 整数按钮 -> 仍是 inputSubmitted（不回归）
        ConsoleBackend e;
        int eInt = -1;
        bool eStrSubmitted = false;
        QObject::connect(&e, &ConsoleBackend::inputSubmitted,
                         [&](qint64 v) { eInt = static_cast<int>(v); });
        QObject::connect(&e, &ConsoleBackend::inputSubmittedString,
                         [&](const QString&) { eStrSubmitted = true; });
        e.printButton("[1] 选择一", 1);
        e.newline();
        e.notifyInputRequested("INPUT");
        e.clickAt(0, 0);
        check(eInt == 1 && !eStrSubmitted, "INPUT + 整数按钮 -> inputSubmitted(1)");

        // 4) INPUTANY（AnyValue）：字符串按钮仍交字符串（不被整数通道吞掉）
        ConsoleBackend f;
        int fInt = -1;
        QString fStr;
        QObject::connect(&f, &ConsoleBackend::inputSubmitted,
                         [&](qint64 v) { fInt = static_cast<int>(v); });
        QObject::connect(&f, &ConsoleBackend::inputSubmittedString,
                         [&](const QString& v) { fStr = v; });
        f.printButtonStr("[任意]", "任意值");
        f.newline();
        f.notifyInputRequested("INPUTANY");
        check(f.acceptsIntegerButtons() && f.acceptsStringButtons(),
              "INPUTANY：两种按钮都接受");
        f.clickAt(0, 0);
        check(fStr == QString::fromUtf8("任意值") && fInt == -1,
              "INPUTANY + 字符串按钮 -> inputSubmittedString");
    }

    // ---- 菜单项 `[n]` 自动变按钮（对齐 C# ButtonStringCreator）----
    qDebug() << "\n菜单按钮";
    {
        ConsoleBackend c;
        c.print(QString::fromUtf8("[0] 开始游戏"));
        c.newline();
        const ConsoleDisplayLine& l = c.buffer().at(0);
        check(l.segments.size() == 1, "[0] -> 1 段（整行）");
        if (l.segments.size() == 1) {
            check(l.segments.first().isButton, "这一段可点击");
            check(l.segments.first().isInteger && l.segments.first().intValue == 0,
                  "按钮值 == 0");
            check(l.segments.first().spans.size() == 1
                      && l.segments.first().spans.first().text == QString::fromUtf8("[0] 开始游戏"),
                  "整行一个最小单位区块（文本未切碎）");
        }
        check(l.plainText() == QString::fromUtf8("[0] 开始游戏"), "文本保留原样");

        ConsoleBackend c2;
        c2.print(QString::fromUtf8("[9999] 設定完毕"));
        c2.newline();
        check(c2.buffer().at(0).segments.size() == 1
                  && c2.buffer().at(0).segments.first().isButton
                  && c2.buffer().at(0).segments.first().intValue == 9999, "[9999] -> 9999");

        // 非数字 `[abc]`：不是核 → 整行不可点击
        ConsoleBackend c3;
        c3.print(QString::fromUtf8("[abc] 不是数字"));
        c3.newline();
        check(!c3.buffer().at(0).segments.isEmpty()
                  && !c3.buffer().at(0).segments.first().isButton, "[abc] 不建按钮");

        // 十六进制 / 指数 / 带符号（C# 正则允许）
        ConsoleBackend c4;
        c4.print(QString::fromUtf8("[0x10] 十六进制"));
        c4.newline();
        check(c4.buffer().at(0).segments.first().isButton
                  && c4.buffer().at(0).segments.first().intValue == 16,
              "[0x10] -> 16（C# 正则支持 0x 前缀）");
    }

    qDebug() << "\n多个按钮切段";
    {
        ConsoleBackend c;
        c.print(QString::fromUtf8("[1] 选择一 [2] 选择二"));
        c.newline();
        const ConsoleDisplayLine& l = c.buffer().at(0);
        int buttons = 0;
        for (const ConsoleSegment& s : l.segments) if (s.isButton) ++buttons;
        check(buttons == 2, "两个核 -> 两段可点击");
        check(l.plainText() == QString::fromUtf8("[1] 选择一 [2] 选择二"), "切段不改变文本");
    }

    qDebug() << "\nPRINTBUTTON";
    {
        ConsoleBackend c;
        c.printButton(QString::fromUtf8("[←]"), 4);
        c.printButton(QString::fromUtf8("[↓]"), 2);
        c.newline();
        const ConsoleDisplayLine& l = c.buffer().at(0);
        check(l.segments.size() == 2, "两个 PRINTBUTTON -> 2 段");
        check(l.segments.at(0).intValue == 4 && l.segments.at(1).intValue == 2, "值 4/2");
    }

    // ---- 资源名解析不到 -> imageResolutionFailed（引擎据此落可定位诊断）----
    // 资源名多是运行期插值出来的，装载期静态不可判；所以「打了不存在的资源」
    // 由区块生成点（pinImage 失败）上报，EraEngine 拼当前执行位置写日志。
    qDebug() << "\n缺图留痕";
    {
        ConsoleBackend c;
        QStringList missing;
        QObject::connect(&c, &ConsoleBackend::imageResolutionFailed,
                         [&missing](const QString& n) { missing << n; });
        c.printImage(QStringLiteral("NO_SUCH_RESOURCE"), 100, 100);
        c.newline();
        check(missing == QStringList{QStringLiteral("NO_SUCH_RESOURCE")},
              "PRINTIMG 打了不存在的资源 -> imageResolutionFailed(资源名)");

        missing.clear();
        c.reportMissingImage(QString());
        check(missing.isEmpty(), "空资源名不报缺图（<img> 没写 src 是排版问题）");

        // 资源在位（运行期精灵）时不得报：钉住成功 = 真的能画
        GraphicsStore::gCreate(9101, 2, 2);
        GraphicsStore::spriteCreate(QStringLiteral("present_img"), 9101);
        c.printImage(QStringLiteral("present_img"), 100, 100);
        c.newline();
        check(missing.isEmpty(), "资源存在时不报缺图");
        GraphicsStore::clearAll();
        ResourceImageProvider::clearPinnedImages();
    }

    qDebug() << "\n最小单位区块 / 图 / 形";
    {
        ConsoleBackend c;
        c.print("A");
        c.printImage("face_01", 100, 100);   // width/height 是 FontSize 的百分比
        c.printShape("rect", {100});
        c.newline();
        const ConsoleDisplayLine& l = c.buffer().at(0);
        check(flatSpansOf(l).size() == 3, "3 个最小单位区块（文本/图/形）");
        if (flatSpansOf(l).size() == 3) {
            const QList<ConsoleSpan> parts = flatSpansOf(l);
            check(parts.at(0).kind == ConsoleSpanKind::Text, "第 1 个是 text");
            check(parts.at(1).kind == ConsoleSpanKind::Image
                      && parts.at(1).text == "face_01", "第 2 个是 image(face_01)");
            check(parts.at(2).kind == ConsoleSpanKind::Shape
                      && parts.at(2).shapeType == "rect", "第 3 个是 shape(rect)");
            check(parts.at(0).relCol == 0, "区块自带相对列 relCol");
            check(parts.at(0).cols == 1, "文本 'A' 占 1 个单位长");
            check(parts.at(1).cols == 2, "图片 100% FontSize = 18px = 2 个单位长");
        }
    }

    // ---- 5. 跨行图片 / ypos 图层的区块数据 ----
    // 立絵跨多行（rows）、<img ypos=N> 折算成 offsetRows（负 = 往上盖）：
    // eraTW 的画像枠/特效靠它与立絵同坐标叠加。可见性（谁在视口里）由
    // QML ListView 的虚拟化 + cacheBuffer 决定，C++ 数据永远完整产出。
    qDebug() << "\n跨行图片：行距与 ypos 图层叠加";
    {
        ConsoleBackend c;
        c.setFontSize(16);
        c.setLineHeight(16);
        c.setGridColumns(40);
        c.setGridRows(10);

        for (int i = 0; i < 7; ++i) { c.print(QStringLiteral("T%1").arg(i)); c.newline(); }   // 0..6
        c.printImage(QStringLiteral("face"), 400, 400); c.newline();                          // 7
        for (int i = 0; i < 7; ++i) { c.print(QStringLiteral("M%1").arg(i)); c.newline(); }   // 8..14
        c.printImage(QStringLiteral("frame"), 400, 400, -800); c.newline();                   // 15
        for (int i = 0; i < 5; ++i) { c.print(QStringLiteral("B%1").arg(i)); c.newline(); }   // 16..20
        // 400% * 16px = 64px = 4 行高；ypos=-800 -> -800*16/100 = -128px = -8 行
        check(c.lineCount() == 21, "21 行（图片各占 1 个逻辑行）");
        check(c.maxSpanReach() >= 12, "maxSpanReach >= 12（立絵 4 行 + 框上探 8 行，QML cacheBuffer 依据）");

        const QVariantMap face = blockOf(c.lineBlocks(7), "face");
        check(!face.isEmpty(), "第 7 行含立絵区块");
        check(face.value("rows").toInt() == 4, "跨行：rows == 4（64px / 行高 16）");
        check(face.value("height").toInt() == 64, "跨行：height == rows * 行高 = 64px");
        check(face.value("offsetRows").toDouble() == 0.0, "立絵本身没有 ypos");
        check(face.value("lineIndex").toInt() == 7, "lineIndex == 7（点击回传行号）");

        const QVariantMap frame = blockOf(c.lineBlocks(15), "frame");
        check(!frame.isEmpty(), "第 15 行含框图层区块");
        check(frame.value("rows").toInt() == 4, "框同样 4 行高");
        check(qFuzzyCompare(frame.value("offsetRows").toDouble(), -8.0),
              "ypos=-800 -> offsetRows == -8（-128px / 行高 16）");
        check(face.value("row").toInt() + face.value("offsetRows").toDouble()
                  == frame.value("row").toInt() + frame.value("offsetRows").toDouble(),
              "框与立絵**同一纵坐标**（图层叠加对齐 -> 边框落在立绘边缘）");
    }

    // ---- 5a. eraTW 画像枠：两层各占一行，不许有额外空行 ----
    // eraTW 的 `@画像一斉表示` 每一层是一次 HTML_PRINT：立絵（包在 <button> 里）
    // 一层、画像枠（裸 <img ypos='-100'>）一层。ypos 的补偿只够**一行**
    //（-100% × 字号 / 100 = -16px = 一行高），所以两层之间必须**正好隔一行**：
    // 多出一行，框就整体掉到立絵下面一格 —— 正是 QML 里看到的「错开一格」。
    qDebug() << "\n5a) eraTW 画像枠两层之间只隔一行";
    {
        ConsoleBackend c;
        c.setFontSize(16);
        c.setLineHeight(16);
        c.setGridColumns(40);
        c.setGridRows(10);
        c.print(QStringLiteral("▼"));
        c.newline();                                                                    // 0
        c.printTemplate(PrintTemplateCompiler::parseRuntimeMarkup(QStringLiteral(
            "<shape type='space' param='0'><p align='left'><button value='1001' title='t'>"
            "<img src='face' width='1125' height='1125' ypos='0'></button>")));  // 1
        c.printTemplate(PrintTemplateCompiler::parseRuntimeMarkup(QStringLiteral(
            "<shape type='space' param='0'><p align='left'>"
            "<img src='frame' width='1125' height='1125' ypos='-100'>")));       // 2
        c.flush();
        check(c.lineCount() == 3, "立絵/枠各占一行（没有多出空行）");
        const QVariantMap face = blockOf(c.lineBlocks(1), "face");
        const QVariantMap frame = blockOf(c.lineBlocks(2), "frame");
        check(!face.isEmpty() && !frame.isEmpty(), "两层都在预期的行上");
        check(frame.value("row").toInt() - face.value("row").toInt() == 1,
              "框在立絵的**下一行**（相隔 1 行，不是 2 行）");
        check(frame.value("pxTop").toInt() == -16, "ypos=-100 -> pxTop == -16（一行高）");
        check(face.value("pxTop").toInt() == 0, "立絵本身没有 ypos");
        check(frame.value("row").toInt() * 16 + frame.value("pxTop").toInt()
                  == face.value("row").toInt() * 16 + face.value("pxTop").toInt(),
              "框与立絵同一纵坐标（像素位移正好抵消一行）");
    }

    // ---- 5b. 舞台快照的图锚（updateStageModels 的含图行索引）----
    // 此前每次 flush 都扫 0..viewportStart 的全部历史行找 Image span（backlog
    // 上限 5000 行，eraMegaten 配置 50000）。改为 publishLine 维护「含图行」
    // serial 集合 + updateStageModels 只看含图行。这里锁定**行为不变**：
    // 锚定行被拉进快照、纯文本行不被误认、clearAll 后索引复位。
    qDebug() << "\n5b) 舞台快照的图锚（含图行索引）";
    {
        // 纯文本基线：12 行 / 舞台 5 行 -> 快照从第 7 行起
        {
            ConsoleBackend c;
            c.setFontSize(16);
            c.setLineHeight(16);
            c.setGridColumns(40);
            c.setGridRows(5);
            c.setStageMode(true);
            for (int i = 0; i < 12; ++i) { c.print(QStringLiteral("A%1").arg(i)); c.newline(); }
            c.flush();
            check(c.stageStart() == 7, "纯文本：stageStart == 7（12 - 5）");
            check(c.stageModel()->rowCount() == 5, "纯文本：快照只有视口 5 行");
        }
        // 视口上方（第 3 行）的 8 行高立絵：图像底部盖进视口 -> 锚定行拉进快照
        {
            ConsoleBackend c;
            c.setFontSize(16);
            c.setLineHeight(16);
            c.setGridColumns(40);
            c.setGridRows(5);
            c.setStageMode(true);
            for (int i = 0; i < 3; ++i) { c.print(QStringLiteral("B%1").arg(i)); c.newline(); }
            c.printImage(QStringLiteral("tall_face"), 400, 800); c.newline();   // 行 3：8 行高
            for (int i = 0; i < 8; ++i) { c.print(QStringLiteral("C%1").arg(i)); c.newline(); }
            check(c.lineCount() == 12, "12 行（图占 1 个逻辑行）");
            c.flush();
            check(c.stageStart() == 3, "图锚：视口上方 8 行高的立絵把锚定行 3 拉进快照");
            check(c.stageModel()->rowCount() == 9, "图锚：快照 9 行（3..11）");
            // 更多文本行把视口推到锚定行之外（不再盖到）-> 锚定行不再被拉进
            for (int i = 0; i < 6; ++i) { c.print(QStringLiteral("D%1").arg(i)); c.newline(); }
            c.flush();
            check(c.stageStart() == 13, "图锚出界：18 - 5 == 13（锚不再盖视口）");
        }
        // clearAll 后索引复位：之前的图行 serial 全部失效，不残留
        {
            ConsoleBackend c;
            c.setFontSize(16);
            c.setLineHeight(16);
            c.setGridColumns(40);
            c.setGridRows(5);
            c.setStageMode(true);
            for (int i = 0; i < 3; ++i) { c.print(QStringLiteral("E%1").arg(i)); c.newline(); }
            c.printImage(QStringLiteral("gone_face"), 400, 800); c.newline();
            for (int i = 0; i < 8; ++i) { c.print(QStringLiteral("F%1").arg(i)); c.newline(); }
            c.flush();
            check(c.stageStart() == 3, "清屏前：图锚生效");
            c.clearAll();
            for (int i = 0; i < 10; ++i) { c.print(QStringLiteral("G%1").arg(i)); c.newline(); }
            c.flush();
            check(c.stageStart() == 5, "clearAll 后：索引复位，stageStart == 5（10 - 5）");
        }
    }

    // ---- 5b-2. 舞台快照的 div 锚（C# GetPartsInRange 的 display:relative）----
    // FL3.8 拠点地图是 `<div rect='x,y,w,h'>` 拼出的 5×5 网格：25 个格子的
    // rect.y 从 12px 一直排到 300 多像素，全部挂在**同一条显示行**上，随后
    // `CALL NEWLINE(26)` 让开正文。一旦这条锚定行滚出舞台快照（backlog/对话框
    // 把内容顶过一屏），整层地图就消失 —— 看起来像「地图被放进历史」。
    // C# ConsoleEscapedParts.GetPartsInRange：div 的**像素范围**与视口相交
    // 就画，不管锚定行在不在视口里。这里锁定同一条判定。
    qDebug() << "\n5b-2) div 像素层的锚定行（C# GetPartsInRange）";
    {
        // 锚定行 0 的 div 画到 144px（9 行）之后、高 32px（2 行）：像素范围
        // 9..10 与视口 8..12 相交 -> 锚定行 0 必须留在舞台快照里。
        {
            ConsoleBackend c;
            c.setFontSize(16);
            c.setLineHeight(16);
            c.setGridColumns(40);
            c.setGridRows(5);          // 舞台 = 最后 5 行
            c.setStageMode(true);
            // 非缓冲 printTemplate 自带换行（HTML_PRINT 自动换行），不要再 newline。
            c.printTemplate(PrintTemplateCompiler::parseRuntimeMarkup(
                QStringLiteral("<div rect='0px,144px,80px,32px' border='1px' "
                               "bcolor='#ffffff'>M</div>")));
            for (int i = 0; i < 12; ++i) { c.print(QStringLiteral("Y%1").arg(i)); c.newline(); }
            c.flush();
            check(c.lineCount() == 13, "13 行（div 只占 1 个逻辑行）");
            check(c.stageStart() == 0, "div 像素范围盖到视口：锚定行 0 拉进快照");
            check(c.stageModel()->rowCount() == 13, "快照从锚定行起（0..12）");
            check(c.maxSpanReach() >= 11,
                  "maxSpanReach >= 11（div 下探 9 行 + 盒高 2 行，QML displayMargin 依据）");
            const QVariantList stageBlocks = c.stageModel()
                ->data(c.stageModel()->index(0, 0), ConsoleBackend::BlocksRole).toList();
            const QVariantMap cell = blockOf(stageBlocks, QStringLiteral("M"));
            check(!cell.isEmpty(), "舞台快照第 0 行仍带 div 内容（绘制/点击数据都在）");
            check(cell.value("pxTop").toInt() >= 144,
                  "div 内容的像素纵向偏移保留（QML 按它落到视口内）");
        }
        // 反向：div 的像素范围完全落到视口下方（20 行后）-> 不拉锚定行
        {
            ConsoleBackend c;
            c.setFontSize(16);
            c.setLineHeight(16);
            c.setGridColumns(40);
            c.setGridRows(5);
            c.setStageMode(true);
            c.printTemplate(PrintTemplateCompiler::parseRuntimeMarkup(
                QStringLiteral("<div rect='0px,320px,80px,32px' border='1px' "
                               "bcolor='#ffffff'>N</div>")));
            for (int i = 0; i < 12; ++i) { c.print(QStringLiteral("Z%1").arg(i)); c.newline(); }
            c.flush();
            check(c.stageStart() == 8, "div 范围在视口外：锚定行不拉进快照（13 - 5）");
        }
    }

    // ---- 5c. 预留输入行（正文最底一行仍留在舞台上）----
    // C# MainWindow：客户端最底一整行是 richTextBox1（输入框），MainPicBox
    // 的高度（winHeight - menuHeight - LineHeight）已经不含它；EmueraConsole
    // 的 OnPaint 又让 `pointY` 从 MainPicBox.Height - LineHeight 起往上退 ——
    // 也就是说**正文最后一行就画在画布最底那一行**。以「预留输入行」把最底
    // 一行从舞台快照里摘出去，会让整屏逐行差一行，分栏窗的底边（最底一行）
    // 也跑出舞台。所以预留只减少可见行数，不摘行。
    qDebug() << "\n5c) 预留输入行（最底一行仍在舞台上）";
    {
        ConsoleBackend c;
        c.setFontSize(16);
        c.setLineHeight(16);
        c.setGridColumns(40);
        c.setGridRows(5);
        c.setStageMode(true);
        for (int i = 0; i < 12; ++i) { c.print(QStringLiteral("H%1").arg(i)); c.newline(); }
        c.flush();
        check(c.stageStart() == 7 && c.stageModel()->rowCount() == 5,
              "未预留输入行：舞台占满 5 行（12 - 5 == 7）");

        c.setStageInputRowReserved(true);
        c.setStageCanvasRows(4);   // 画布只容得下 4 行（C# 画布高 / 行高）
        check(c.stageRows() == 4, "舞台行数 = 画布行数（网格 5 行里画布只看得见 4 行）");
        check(c.stageModel()->rowCount() == 4, "舞台快照 4 行");
        check(c.stageStart() == 8, "舞台起点 12 - 4 == 8（正文最后 4 行）");
        const auto stageLast = [&c] {
            return c.stageModel()
                ->data(c.stageModel()->index(c.stageModel()->rowCount() - 1, 0),
                       ConsoleBackend::BlocksRole)
                .toList();
        };
        check(textOf(stageLast(), QStringLiteral("H11")) == QStringLiteral("H11"),
              "最底一行（H11）仍在舞台最后一行（C# OnPaint 画在画布底）");
        check(textOf(stageLast(), QStringLiteral("H10")).isEmpty(),
              "舞台最后一行只有 H11，不把上一行一起并进来");

        // 未定型尾行（print 后未 newline）同样是「最底一行」，照样留在舞台上
        c.clearAll();
        for (int i = 0; i < 5; ++i) { c.print(QStringLiteral("K%1").arg(i)); c.newline(); }
        c.print(QStringLiteral("＞"));
        c.flush();
        check(c.stageModel()->rowCount() == 4, "舞台仍是 4 行");
        check(textOf(stageLast(), QStringLiteral("＞")) == QStringLiteral("＞"),
              "未定型尾行（＞）占舞台最后一行（输入提示在画布最底）");

        // 最底一行的按钮照旧可点（与正文同源的 generation/clickable 数据）
        c.clearAll();
        c.notifyInputRequested(QStringLiteral("INPUT"));
        for (int i = 0; i < 3; ++i) { c.print(QStringLiteral("M%1").arg(i)); c.newline(); }
        c.printButton(QStringLiteral("[0] 戻る"), 0);
        c.newline();
        c.flush();
        const QVariantMap stageButton = blockOf(stageLast(), QStringLiteral("[0] 戻る"));
        check(!stageButton.isEmpty() && stageButton.value("clickable").toBool(),
              "舞台最底一行的按钮带点击数据");
        check((stageButton.value("generation").toLongLong()) == qint64(c.clickableGeneration()),
              "该按钮的世代 == 当前可点击世代（未被 BREAKBUTTON 作废）");
        c.notifyInputDone();
    }
    // 正好装满时不滚：eraTW 标题是 45 行定页画面（gridRows 46 - 输入行 = 45），
    // 全部行都在舞台上，stageStart 保持 0 —— 否则标题会整体上移一行。
    {
        ConsoleBackend c;
        c.setFontSize(16);
        c.setLineHeight(16);
        c.setGridColumns(40);
        c.setGridRows(6);              // 舞台 5 行
        c.setStageMode(true);
        c.setStageInputRowReserved(true);
        c.setStageCanvasRows(5);   // 画布容得下 5 行（= 网格行数 - 1）
        for (int i = 0; i < 5; ++i) { c.print(QStringLiteral("T%1").arg(i)); c.newline(); }
        c.flush();
        check(c.stageStart() == 0 && c.stageModel()->rowCount() == 5,
              "正好装满舞台：5 行全在舞台上（自第 0 行起）");
        c.print(QStringLiteral("[1] 存檔再開"));
        c.newline();
        c.flush();
        check(c.stageStart() == 1 && c.stageModel()->rowCount() == 5,
              "溢出 1 行：滚动一行（T0 滚出），舞台仍是 5 行");
        check(textOf(c.stageModel()->data(c.stageModel()->index(4, 0),
                                         ConsoleBackend::BlocksRole).toList(),
                     QStringLiteral("[1] 存檔再開")) == QStringLiteral("[1] 存檔再開"),
              "最新一行（[1] 存檔再開）占舞台最后一行");
    }

    // ---- 8. 工具提示样式（TOOLTIP_*）与 BREAKBUTTON ----
    qDebug() << "\n8) 工具提示样式（TOOLTIP_*）/ BREAKBUTTON";
    {
        ConsoleBackend c;
        // 默认值对齐 WinForms ToolTip：InitialDelay 500ms / AutoPopDelay 5000ms
        check(c.toolTipDelay() == 500 && c.toolTipDuration() == 5000,
              "工具提示默认延迟 500ms / 时长 5000ms（WinForms 缺省）");
        check(!c.toolTipCustom() && c.toolTipPointSize() == 0,
              "默认非 OwnerDraw、未指定字号");
        int changed = 0;
        QObject::connect(&c, &ConsoleBackend::toolTipStyleChanged, [&] { ++changed; });
        // TOOLTIP_SETFONT / TOOLTIP_SETFONTSIZE（C# SetToolTipFontName / FontSize，磅）
        // 一条指令 = 一个字段 = 一次写入（信号按字段拆，见 ExecutionEngine）
        c.setToolTipFontFamily(QStringLiteral("ＭＳ ゴシック"));
        check(c.toolTipFontFamily().isEmpty() == false
              && c.toolTipFontFamily() == QStringLiteral("ＭＳ ゴシック"),
              "SETFONT 生效");
        check(changed == 1, "一次变更发一次 toolTipStyleChanged");
        c.setToolTipPointSize(10);
        check(c.toolTipPointSize() == 10, "SETFONTSIZE 生效（磅）");
        check(changed == 2, "字号变更同样只发一次 toolTipStyleChanged");
        // TOOLTIP_CUSTOM / TOOLTIP_FORMAT（OwnerDraw 与 TextFormatFlags）
        c.setToolTipCustom(true);
        c.setToolTipFormat(0);
        check(c.toolTipCustom() && changed == 3, "SETCUSTOM 生效（OwnerDraw）");
        // TOOLTIP_SETDELAY / TOOLTIP_SETDURATION
        c.setToolTipDelay(120);
        c.setToolTipDuration(300);
        check(c.toolTipDelay() == 120 && c.toolTipDuration() == 300, "SETDELAY/SETDURATION 生效");
        // TOOLTIP_SETCOLOR（ARGB 前景/背景）
        c.setToolTipColors(QColor(0xFF, 0xFF, 0x00), QColor(0, 0, 0));
        check(c.toolTipForeColor() == QColor(0xFF, 0xFF, 0x00)
              && c.toolTipBackColor() == QColor(0, 0, 0), "SETCOLOR 生效");

        // BREAKBUTTON：世代号自增 -> 屏上旧按钮点击失效
        ConsoleBackend b;
        b.printButton(QStringLiteral("btn"), 7);
        b.flush();
        const quint64 before = b.generation();
        check(b.hasEnabledButton(), "BREAKBUTTON 前按钮可点");
        b.breakButtons();
        check(b.generation() == before + 1, "BREAKBUTTON 令世代号 +1");
        check(!b.hasEnabledButton(), "BREAKBUTTON 后旧按钮不再可点");

        // 舞台发布不能从旧按钮反推 clickableGeneration。
        // 否则 BREAKBUTTON 后的一次 flush 会让旧按钮重新可点。
        ConsoleBackend staged;
        staged.setStageMode(true);
        staged.printButton(QStringLiteral("old"), 1);
        staged.newline();
        staged.notifyInputRequested(QStringLiteral("INPUT"), QVariant(), false,
                                    QStringLiteral("SHOP/SHOP.ERB:179"));
        staged.flush();
        staged.breakButtons();
        staged.flush();
        check(!staged.hasEnabledButton(),
              "舞台发布不会复活 BREAKBUTTON 作废的旧按钮");
    }

    // Pending inline buttons must keep their creation generation across BREAKBUTTON.
    for (const bool explicitNext : {false, true}) {
        ConsoleBackend c;
        c.print("[99] old");
        c.flush();
        const auto oldGeneration = c.lineBlocks(0).first().toMap().value("generation");
        c.breakButtons();
        c.flush();
        check(c.lineBlocks(0).first().toMap().value("generation") == oldGeneration,
              "BREAKBUTTON 不把未换行内联旧按钮重新标成新世代");
        if (explicitNext) c.printButton("new", 1);
        else c.print("[1] new");
        c.notifyInputRequested("INPUT");
        qint64 submitted = -1;
        QObject::connect(&c, &ConsoleBackend::inputSubmitted,
                         [&](qint64 value) { submitted = value; });
        c.clickAt(0, 0);
        check(submitted == -1 && c.waitingInput(),
              "BREAKBUTTON 后点击旧内联按钮不交付 99");
        const auto blocks = c.lineBlocks(0);
        c.clickAt(0, blocks.last().toMap().value("segmentIndex").toInt());
        check(submitted == 1, "同一行新世代按钮仍提交正确值 1");
    }

    // C# RunEmueraProgram: PrintFlush(false) before newGeneration, for every wait kind.
    for (const QString& kind : {QStringLiteral("WAIT"), QStringLiteral("ANYKEY"),
                                QStringLiteral("INPUTMOUSEKEY"), QStringLiteral("INPUT")}) {
        ConsoleBackend c;
        c.print("[99] old");
        c.notifyInputRequested(kind);
        check(c.lineCount() == 1 && c.rowCount() == 1 && c.currentLineEmpty(),
              kind + ": 等待入口提交非空尾行并清空打印缓冲");
        c.notifyInputCommitted("0");
        const int nextRow = c.lineCount();
        c.print("[1] new");
        c.notifyInputRequested("INPUT");
        check(c.lineText(0) == "[99] old" && c.lineText(nextRow) == "[1] new",
              kind + ": 恢复后的新输出独立成行，旧新世代不混行");
        const int count = c.lineCount();
        c.notifyInputDone();
        c.notifyInputRequested("WAIT");
        check(c.lineCount() == count, kind + ": 空缓冲等待不制造额外空行");
    }

    // Snapshot addresses may be reused without changing the button generation.
    for (const QString& change : {QStringLiteral("replace"), QStringLiteral("trim"),
                                  QStringLiteral("clear"), QStringLiteral("tail"),
                                  QStringLiteral("break")}) {
        ConsoleBackend c;
        c.setStageMode(true);
        c.notifyInputRequested("INPUTS", QVariant(), true);
        c.printButton("old", 99);
        if (change != "tail") c.newline();
        c.flush();
        const QVariantMap old = c.lineBlocks(0).first().toMap();
        int submissions = 0, mouseWrites = 0;
        QString submitted;
        QObject::connect(&c, &ConsoleBackend::inputSubmittedString,
                         [&](const QString& value) { ++submissions; submitted = value; });
        QObject::connect(&c, &ConsoleBackend::mouseButtonClicked,
                         [&] { ++mouseWrites; });
        c.setRedraw(0);
        if (change == "replace") c.clearLines(1);
        if (change == "trim") c.setMaxLog(1);
        if (change == "clear") c.clearAll();
        if (change == "break") c.breakButtons();
        if (change == "tail") c.printPlain(" prefix");
        else if (change != "break") c.printButton("new", 1);
        if (change != "tail" && change != "break") c.newline();
        c.flush();
        c.clickBlock(old, Qt::LeftButton, Qt::ControlModifier);
        check(submissions == 0 && mouseWrites == 0 && c.waitingInput(),
              change + ": 旧快照点击不交付值、不写鼠标附加槽、不结束等待");
        c.setRedraw(3);
        if (change != "break") {
            const auto fresh = c.lineBlocks(0).first().toMap();
            check(old.value("clickIdentity") != fresh.value("clickIdentity"),
                  change + ": 同地址的新内容具有独立点击身份");
            c.clickBlock(fresh);
            check(submissions == 1 && mouseWrites == 1
                      && submitted == (change == "tail" ? "99" : "1"),
                  change + ": 刷新后当前按钮交付正确值");
        }
    }

    // HTML readback uses committed logical lines, never a separate source cache.
    {
        ConsoleBackend c;
        c.setGridColumns(4);
        c.setWrappingEnabled(true);
        c.printPlain("abcdef"); c.newline();
        check(c.htmlPrintedStr(0) == "<p align='left'><nobr>abcd<br>ef</nobr></p>",
              "HTML readback includes wrapped continuations in display order");
        c.printPlain("<&'\""); c.newline();
        check(c.htmlPrintedStr(0).contains("&lt;&amp;&apos;&quot;"),
              "HTML readback escapes ordinary PRINT text");
        c.print("pending"); c.flush();
        check(c.htmlPrintedStr(1).contains("abcd<br>ef"),
              "pending published tail does not change logical readback indices");
        const int committed = c.lineCount();
        check(c.htmlPopPrintingStr() == "pend<br>ing" && c.currentLineEmpty(),
              "HTML_POPPRINTINGSTR consumes the pending buffer without p/nobr wrappers");
        c.flush();
        check(c.lineCount() == committed && c.rowCount() == 3
                  && c.htmlPopPrintingStr().isEmpty(),
              "popping removes a published pending tail without committing or consuming history");
        c.clearLines(1);
        check(c.htmlPrintedStr(0).contains("abcd<br>ef") && c.htmlPrintedStr(1).isEmpty()
                  && c.htmlPrintedStr(-1).isEmpty(),
              "CLEARLINE and out-of-range HTML reads follow retained history");
        c.setMaxLog(1);
        c.printPlain("new"); c.newline();
        check(c.htmlPrintedStr(1).isEmpty(), "HTML readback excludes trimmed history");
        c.clearAll();
        check(c.htmlPrintedStr(0).isEmpty(), "CLEARALL leaves no stale HTML history");
    }
    {
        ConsoleBackend c;
        c.printTemplate(PrintTemplateCompiler::parseRuntimeMarkup(QStringLiteral(
            "<p align='right'><nobr><button value='42' title='tip' pos='200'>"
            "<b><font color='#123456'>preview</font></b>"
            "<img src='clothes71' srcb='hover71' width='180px' height='100px' ypos='-20'>"
            "</button><nonbutton pos='0'>menu</nonbutton></nobr></p>")));
        const QString captured = c.htmlPrintedStr(0);
        c.clearLines(1);
        c.printTemplate(PrintTemplateCompiler::parseRuntimeMarkup(captured));
        const auto line = c.buffer().at(0);
        const auto spans = flatSpansOf(line);
        check(line.align == ConsoleAlign::Right && line.segments.size() == 2
                  && line.segments[0].isButton && line.segments[0].intValue == 42
                  && line.segments[0].tooltip == "tip" && line.segments[0].positionPercent == 200
                  && line.segments[1].pointXLocked && line.segments[1].positionPercent == 0,
              "HTML capture/replay preserves alignment, button value/title and nonbutton position");
        check(spans.size() == 3 && spans[0].style.bold
                  && spans[0].style.color == QColor("#123456")
                  && spans[1].kind == ConsoleSpanKind::Image && spans[1].text == "clothes71"
                  && spans[1].imageButton == "hover71" && spans[1].imageWidthPx == 180
                  && spans[1].imageHeightPx == 100 && spans[1].yposRaw == -20,
              "HTML capture/replay preserves styled text, image dimensions/units, hover and ypos");
    }

    // fork_qt HTML color roundtrip: alpha=0 is an explicit color, not an unset one.
    for (const int alpha : {0, 128, 255}) {
        const QColor foreground(0x12, 0x34, 0x56, alpha);
        const QColor background(0xab, 0xcd, 0xef, alpha);
        const QString foregroundHtml = alpha == 255 ? "#123456"
            : (alpha == 0 ? "#00123456" : "#80123456");
        const QString backgroundHtml = alpha == 255 ? "#abcdef"
            : (alpha == 0 ? "#00abcdef" : "#80abcdef");
        const QString body = QStringLiteral("<font color='%1' bgcolor='%2'>alpha</font>")
                                 .arg(foregroundHtml, backgroundHtml);
        ConsoleBackend source;
        source.setColor(foreground);
        source.setBgColor(background);
        source.print("alpha"); source.newline();
        const QString captured = source.htmlPrintedStr(0);
        check(captured == "<p align='left'><nobr>" + body + "</nobr></p>",
              QString("HTML capture preserves foreground/background alpha=%1 with compact opaque hex").arg(alpha));

        const auto parsed = PrintTemplateCompiler::parseRuntimeMarkup(captured);
        check(parsed.problems.isEmpty(), "captured alpha HTML parses without problems");
        ConsoleBackend replay;
        // Override unrelated current colors, including when replaying transparent colors.
        replay.setColor(Qt::red); replay.setBgColor(Qt::blue);
        replay.printTemplate(parsed); replay.flush();
        const auto spans = flatSpansOf(replay.buffer().at(0));
        check(spans.size() == 1 && spans[0].text == "alpha"
                  && spans[0].style.colorChanged && spans[0].style.color == foreground
                  && spans[0].style.bgColor == background,
              QString("HTML replay restores both QColor channels for alpha=%1").arg(alpha));
        const QVariantMap block = blockOf(replay.lineBlocks(0), "alpha");
        check(block.value("color").toString() == foreground.name(QColor::HexArgb)
                  && block.value("bgColor").toString() == background.name(QColor::HexArgb),
              "HTML replay publishes both alpha colors to QML block data");
        check(replay.htmlPrintedStr(0) == captured, "alpha HTML capture is stable after replay");

        source.print("alpha");
        const QString pending = source.htmlPopPrintingStr();
        check(pending == body && source.currentLineEmpty(),
              "HTML_POPPRINTINGSTR preserves both alpha colors and consumes the buffer");
        ConsoleBackend buffered;
        buffered.printTemplateBuffered(PrintTemplateCompiler::parseRuntimeMarkup(pending));
        buffered.newline();
        const auto bufferedSpans = flatSpansOf(buffered.buffer().at(0));
        check(bufferedSpans.size() == 1 && bufferedSpans[0].style.color == foreground
                  && bufferedSpans[0].style.bgColor == background,
              "buffered HTML replay preserves foreground/background alpha");
    }
    {
        ConsoleBackend c;
        c.printTemplate(PrintTemplateCompiler::parseRuntimeMarkup(QStringLiteral(
            "<font color='#123456' bcolor='#abcdef'>opaque</font>")));
        check(c.htmlPrintedStr(0) == "<p align='left'><nobr>"
                  "<font color='#123456' bcolor='#abcdef'>opaque</font></nobr></p>",
              "existing opaque HTML remains byte-for-byte unchanged without a background");
        c.printTemplate(PrintTemplateCompiler::parseRuntimeMarkup(QStringLiteral(
            "<font bcolor='#40112233'>hover</font>")));
        const QString captured = c.htmlPrintedStr(0);
        ConsoleBackend replay;
        replay.printTemplate(PrintTemplateCompiler::parseRuntimeMarkup(captured));
        const auto spans = flatSpansOf(replay.buffer().at(0));
        check(captured.contains("bcolor='#40112233'") && spans.size() == 1
                  && spans[0].style.buttonColor == QColor(0x11, 0x22, 0x33, 0x40)
                  && !spans[0].style.bgColor.isValid(),
              "HTML bcolor keeps alpha and remains the button highlight, separate from bgcolor");
    }
    {
        ConsoleBackend c;
        const auto parsed = PrintTemplateCompiler::parseRuntimeMarkup(QStringLiteral(
            "<font bgcolor='#80112233'>A<font color='#445566'>B</font>"
            "<font bgcolor='#00abcdef'>C</font><font bgcolor='invalid'>D</font>E</font>F"));
        check(parsed.problems.isEmpty(), "nested bgcolor HTML parses without problems");
        c.printTemplate(parsed); c.flush();
        const auto blocks = c.lineBlocks(0);
        for (const QString& text : {QStringLiteral("A"), QStringLiteral("B"),
                                    QStringLiteral("D"), QStringLiteral("E")}) {
            check(blockOf(blocks, text).value("bgColor").toString() == "#80112233",
                  "nested font inherits/restores background alpha: " + text);
        }
        check(blockOf(blocks, "C").value("bgColor").toString() == "#00abcdef"
                  && !blockOf(blocks, "F").contains("bgColor"),
              "transparent background overrides an outer font and closing it restores unset background");
    }

    // ---- 7. HTML_PRINT 的打印缓冲模式（C# PrintHtml(str, toPrintBuffer)）----
    qDebug() << "\n7) HTML_PRINT 缓冲模式（printTemplateBuffered）";
    {
        ConsoleBackend c;
        // 模板 = 「[」+ 文本 X + 「]」
        PrintTemplate html;
        PrintTemplatePart open;  open.kind = PrintTemplatePart::Kind::Text;  open.text = "[";
        PrintTemplatePart body;  body.kind = PrintTemplatePart::Kind::Text;  body.text = "X";
        PrintTemplatePart close; close.kind = PrintTemplatePart::Kind::Text; close.text = "]";
        html.parts = { open, body, close };

        // 非缓冲（默认）：先冲刷挂起的当前行，HTML 自成一行（HTML_PRINT 自动换行）
        c.print(QStringLiteral("A"));
        c.printTemplate(html);
        check(c.lineCount() == 2 && c.lineText(0) == "A" && c.lineText(1) == "[X]",
              QString("非缓冲 HTML_PRINT：A 与 [X] 各成一行（实得 %1 行：%2|%3）")
                  .arg(c.lineCount()).arg(c.lineText(0)).arg(c.lineText(1)));

        // 缓冲（第 2 实参非 0）：挂进当前行 —— 前后 print 接在同一行
        ConsoleBackend b;
        b.print(QStringLiteral("A"));
        b.printTemplateBuffered(html);
        // 观察口径：lineCount 只数**已定型**行；挂起行在模型里是**尾行**
        //（print 打开后由 flush 发布 —— 生产环境由帧节拍驱动）
        b.flush();
        check(b.lineCount() == 0 && b.rowCount() == 1,
              QString("缓冲 HTML_PRINT 不冲刷：未定型行仍只有 1 个（lineCount %1 / rowCount %2）")
                  .arg(b.lineCount()).arg(b.rowCount()));
        b.print(QStringLiteral("B"));
        b.newline();
        check(b.lineCount() == 1 && b.lineText(0) == "A[X]B",
              QString("缓冲模式与后续 PRINT 合成同一行（实得 %1 行：%2）")
                  .arg(b.lineCount()).arg(b.lineText(0)));
        // 下一次**非缓冲** HTML_PRINT 把挂起的缓冲行先发布（C# 的 Flush 时机）：
        //   挂起的 "C" 先成一行（不与 HTML 合并），[X] 再自成一行
        b.print(QStringLiteral("C"));
        b.printTemplate(html);
        check(b.lineCount() == 3 && b.lineText(0) == "A[X]B"
              && b.lineText(1) == "C" && b.lineText(2) == "[X]",
              QString("非缓冲输出先冲刷挂起行，HTML 仍自成一行（实得 %1 行：%2|%3|%4）")
                  .arg(b.lineCount()).arg(b.lineText(0)).arg(b.lineText(1)).arg(b.lineText(2)));
        // 缓冲模板内的 <br>：中间仍然断行，只有尾部留在未定型行
        ConsoleBackend d;
        PrintTemplate br;
        PrintTemplatePart t1; t1.kind = PrintTemplatePart::Kind::Text; t1.text = "1";
        PrintTemplatePart brk; brk.kind = PrintTemplatePart::Kind::Break;
        PrintTemplatePart t2; t2.kind = PrintTemplatePart::Kind::Text; t2.text = "2";
        br.parts = { t1, brk, t2 };
        d.printTemplateBuffered(br);
        d.print(QStringLiteral("3"));
        d.newline();
        check(d.lineCount() == 2 && d.lineText(0) == "1" && d.lineText(1) == "23",
              QString("缓冲模板内的 <br> 照常断行，尾段留在当前行（实得 %1|%2）")
                  .arg(d.lineText(0)).arg(d.lineText(1)));
    }

    // ---- 6. 空输入语义（对齐 C# doInputToEmueraProgram）----
    qDebug() << "\n空输入语义";
    {
        ConsoleBackend c;
        qint64 got = -999;
        QString gotStr = QStringLiteral("<none>");
        int intCount = 0, strCount = 0;
        QObject::connect(&c, &ConsoleBackend::inputSubmitted,
                         [&](qint64 v) { got = v; ++intCount; });
        QObject::connect(&c, &ConsoleBackend::inputSubmittedString,
                         [&](const QString& v) { gotStr = v; ++strCount; });

        // ① 无参 INPUT：空回车必须**什么都不发生**
        c.notifyInputRequested(QStringLiteral("INPUT"));
        c.submitIntegerText(QString());
        check(intCount == 0, "无缺省值的 INPUT：空回车被忽略（不交付）");

        // ② 非法文本同样忽略
        c.submitIntegerText(QStringLiteral("abc"));
        check(intCount == 0, "非整数文本被忽略（C# 的 Int64.TryParse 失败）");

        // ③ 正常整数照常交付
        c.submitIntegerText(QStringLiteral("7"));
        check(intCount == 1 && got == 7, "正常整数 7 照常交付");

        // ④ TINPUT 带缺省：空回车交缺省值（不是 0）
        c.notifyInputRequested(QStringLiteral("TINPUT"), QVariant(qint64(1234)));
        c.submitIntegerText(QString());
        check(intCount == 2 && got == 1234, "TINPUT 缺省 1234：空回车交 1234");

        // ⑤ INPUT 带实参：空回车交该缺省值
        c.notifyInputRequested(QStringLiteral("INPUT"), QVariant(qint64(5)));
        c.submitIntegerText(QString());
        check(intCount == 3 && got == 5, "INPUT 5：空回车交 5");

        // ⑥ 字符串型：空回车同样按缺省值
        c.notifyInputRequested(QStringLiteral("TINPUTS"), QVariant(QStringLiteral("-1")));
        c.submitStringText(QString());
        check(strCount == 1 && gotStr == QLatin1String("-1"),
              "TINPUTS 缺省 \"-1\"：空回车交 \"-1\"");

        // ⑦ kind 必须是输入类型而不是系统状态名（QML 提示文本与校验路由都用它）
        check(c.inputKind() == QLatin1String("TINPUTS") && c.waitingInput(),
              "inputKind 是输入类型（TINPUTS），不是系统状态名");
    }

    // ---- 单字符即时输入（C# InputRequest.OneInput / doInputToEmueraProgram）----
    qDebug() << "\n单字符即时输入（OneInput）";
    {
        ConsoleBackend c;
        check(!c.oneInput(), "没有等待输入时不是 OneInput");

        // TONEINPUT：单字符即时输入（eraTetris 的限时按钮/按键循环）
        c.notifyInputRequested(QStringLiteral("TONEINPUT"));
        check(c.oneInput(), "TONEINPUT 是 OneInput");
        qint64 gotInt = -1;
        int intCount = 0;
        QObject::connect(&c, &ConsoleBackend::inputSubmitted,
                         [&](qint64 v) { gotInt = v; ++intCount; });
        c.submitIntegerText(QStringLiteral("12"));
        check(intCount == 1 && gotInt == 1,
              "OneInput 的键盘输入只取第 1 个字符（12 -> 1）");

        // ONEINPUT / ONEINPUTS 同样是 OneInput
        c.notifyInputDone();
        c.notifyInputRequested(QStringLiteral("ONEINPUT"));
        check(c.oneInput(), "ONEINPUT 是 OneInput");
        c.notifyInputDone();
        c.notifyInputRequested(QStringLiteral("TONEINPUTS"));
        check(c.oneInput(), "TONEINPUTS 是 OneInput");

        QString gotStr;
        int strCount = 0;
        QObject::connect(&c, &ConsoleBackend::inputSubmittedString,
                         [&](const QString& v) { gotStr = v; ++strCount; });
        c.submitStringText(QStringLiteral("ab"));
        check(strCount == 1 && gotStr == QLatin1String("a"),
              "OneInput 的字符串输入只取第 1 个字符（ab -> a）");

        // 普通（非 OneInput）输入保持原样：多字符不截断
        c.notifyInputDone();
        c.notifyInputRequested(QStringLiteral("TINPUT"));
        check(!c.oneInput(), "TINPUT 不是 OneInput");
        gotInt = -1;
        c.submitIntegerText(QStringLiteral("12"));
        check(gotInt == 12, "普通 TINPUT 不截断（12 -> 12）");
        c.notifyInputDone();
        c.notifyInputRequested(QStringLiteral("INPUTS"));
        check(!c.oneInput(), "INPUTS 不是 OneInput");
        gotStr.clear();
        c.submitStringText(QStringLiteral("ab"));
        check(gotStr == QLatin1String("ab"), "普通 INPUTS 不截断（ab -> ab）");
    }

    // ---- 帧呈现闸门（C# need_settimer：计时器等这一帧画完再启动）----
    qDebug() << "\n帧呈现闸门";
    {
        ConsoleBackend c;
        int presented = 0;
        int asked = 0;
        quint64 firstGeneration = 0;
        quint64 secondGeneration = 0;
        QObject::connect(&c, &ConsoleBackend::framePresented, [&] { ++presented; });
        QObject::connect(&c, &ConsoleBackend::presentationRequested,
                         [&](quint64 generation) {
            ++asked;
            if (firstGeneration == 0) firstGeneration = generation;
            else secondGeneration = generation;
        });

        c.notifyInputRequested(QStringLiteral("TINPUT"));
        check(asked == 0, "没有 QML 视图时不请求呈现（CLI 立即计时）");

        c.setFramePacingAttached(true);
        c.notifyInputRequested(QStringLiteral("TINPUT"));
        check(asked == 1 && firstGeneration != 0, "有视图时请求一次呈现并取得 token");
        check(presented == 0, "视图还没回报就不放行");
        c.notifyFramePresented(firstGeneration);
        check(presented == 1, "视图回报后放行计时器");

        // 旧 QML callLater 不能确认新一轮请求；同一请求的重复回报也只能生效一次。
        c.notifyInputRequested(QStringLiteral("TINPUT"));
        check(asked == 2 && secondGeneration != firstGeneration, "新请求使用新 token");
        c.notifyFramePresented(firstGeneration);
        check(presented == 1, "旧 token 不会提前放行新请求");
        c.notifyFramePresented(secondGeneration);
        check(presented == 2, "当前 token 放行新请求");
        c.notifyFramePresented(secondGeneration);
        check(presented == 2, "重复回报不会重复放行");

        // 兜底：视图没能回报（销毁/未接线）时也必须放行，否则限时输入会卡死
        c.notifyInputRequested(QStringLiteral("TINPUT"));
        QEventLoop loop;
        QTimer::singleShot(200, &loop, &QEventLoop::quit);
        loop.exec();
        check(presented == 3, "视图未回报时 50ms 兜底放行");
    }

    // ---- 9. SETBGIMAGE 族与 HTML_PRINT_ISLAND ----
    qDebug() << "\n9) SETBGIMAGE 族 / HTML_PRINT_ISLAND";
    {
        // SETBGIMAGE：深度排序（降序：深度大的在列表前 = 底层）+ 移除/清空
        ConsoleBackend c;
        c.addBackgroundImage("bg_a", 0, 255);
        c.addBackgroundImage("bg_b", 10, 128);
        c.addBackgroundImage("bg_c", 5, 255);
        QVariantList bgs = c.backgroundImages();
        check(bgs.size() == 3
              && bgs.at(0).toMap().value("name").toString() == "bg_b"      // 深度 10 最底
              && bgs.at(1).toMap().value("name").toString() == "bg_c"
              && bgs.at(2).toMap().value("name").toString() == "bg_a"
              && bgs.at(0).toMap().value("alpha").toInt() == 128,
              "SETBGIMAGE 按深度降序列表（深度大 = 底层）、alpha 保留");
        c.removeBackgroundImage("BG_A");   // 大小写不敏感（C# GetSprite 统一大写）
        check(c.backgroundImages().size() == 2, "REMOVEBGIMAGE 按名移除（大小写不敏感）");
        c.clearBackgroundImages();
        check(c.backgroundImages().isEmpty(), "CLEARBGIMAGE 清空全部");

        // PRINTD 系：printIgnoringSetColor 让这一段不带 color（QML 落到 foreColor），
        // 且不改动已设定的 SETCOLOR 状态。
        {
            ConsoleBackend d;
            d.setColor(QColor(0xff, 0x00, 0x00));
            d.print("red");
            d.printIgnoringSetColor("plain");
            d.print("red2");
            d.newline();
            check(d.lineCount() == 1 && d.lineText(0) == QStringLiteral("redplainred2"),
                  "printIgnoringSetColor 与前后文接在同一行");
            const QVariantList blocks =
                d.data(d.index(0), ConsoleBackend::BlocksRole).toList();
            bool sawColor = false, plainHasColor = true, tailHasColor = false;
            for (const QVariant& v : blocks) {
                const QVariantMap m = v.toMap();
                const QString text = m.value("text").toString();
                if (text == QLatin1String("red")) sawColor = m.contains("color");
                else if (text == QLatin1String("plain")) plainHasColor = m.contains("color");
                else if (text == QLatin1String("red2")) tailHasColor = m.contains("color");
            }
            check(sawColor && !plainHasColor && tailHasColor,
                  "PRINTD 只让本段不带 SETCOLOR 颜色（前后段仍带）");
        }

        // HTML_PRINT_ISLAND：独立层 —— 不进正文缓冲、不影响挂起行；CLEAR 清空
        ConsoleBackend b;
        b.print("A");                    // 挂起的正文行
        PrintTemplate island;
        PrintTemplatePart t1; t1.kind = PrintTemplatePart::Kind::Text; t1.text = "HUD";
        PrintTemplatePart brk; brk.kind = PrintTemplatePart::Kind::Break;
        PrintTemplatePart t2; t2.kind = PrintTemplatePart::Kind::Text; t2.text = "line2";
        island.parts = { t1, brk, t2 };
        b.printHtmlIsland(island);
        check(b.lineCount() == 0,
              "HTML_PRINT_ISLAND 不动正文（已定型行数仍为 0）");
        const QVariantList rows = b.htmlIsland();
        check(rows.size() == 2
              && rows.at(0).toMap().value("blocks").toList().at(0).toMap().value("text").toString() == "HUD"
              && rows.at(1).toMap().value("blocks").toList().at(0).toMap().value("text").toString() == "line2",
              "岛层两行（<br> 断行），blocks 与正文行同一形状");
        b.print("B");
        b.newline();
        check(b.lineCount() == 1 && b.lineText(0) == "AB",
              "岛层之后正文照常续行（AB 未被岛内容打断）");
        b.clearHtmlIsland();
        check(b.htmlIsland().isEmpty(), "HTML_PRINT_ISLAND_CLEAR 清空岛层");
        b.clearAll();
        b.printHtmlIsland(island);
        check(!b.htmlIsland().isEmpty(), "岛层可再次使用");
        b.clearAll();
        check(b.htmlIsland().isEmpty(), "clearAll 清屏同时清岛层（C# ClearDisplay）");
    }

    // ---- 10. `<div rect>` 的像素左边界（不允许逐段取整累进）----
    // FL3.8 肖像编辑器把 10 张 80px 缩略图整体放进一个 div：
    //   `<div rect='{COL*80}px,{ROW*80}px,80px,80px'>`
    // 若把每段的 division.x 单独 qRound(80/7) 成列，会得到
    // 0,11,23,34,46,57 —— 第 10 张比真实位置少 3 格（21px）。
    // 现在 flattenLine 直接给**累计像素** pxLeft，QML 只折回一次。
    qDebug() << "\n10) HTML div 连续像素列（80px 缩略图不累进）";
    {
        ConsoleBackend c;
        c.setFontSize(14);          // columnWidthPx() == 7
        c.setLineHeight(14);
        c.setGridColumns(226);
        c.setGridRows(60);
        QString html;
        for (int col = 0; col < 10; ++col) {
            html += QStringLiteral("<div rect='%1px,0px,80px,80px'>"
                                   "<img src='thumb%2' width='80px' height='80px'>"
                                   "</div>")
                        .arg(col * 80).arg(col);
        }
        c.printTemplate(PrintTemplateCompiler::parseRuntimeMarkup(html));
        c.flush();
        const QVariantList blocks = c.lineBlocks(0);
        QList<int> pxLefts;
        for (const QVariant& v : blocks) {
            const QVariantMap m = v.toMap();
            if (m.value("kind").toString() != "image") continue;
            pxLefts.append(m.value("pxLeft").toInt());
        }
        check(pxLefts.size() == 10,
              QString("10 张缩略图都在同一行（实得 %1）").arg(pxLefts.size()));
        QList<int> expected;
        for (int col = 0; col < 10; ++col) expected.append(col * 80);
        check(pxLefts == expected,
              QString("pxLeft 是累计像素 0,80,...,720（实得 %1）")
                  .arg([&] {
                      QStringList s;
                      for (int v : pxLefts) s << QString::number(v);
                      return s.join(',');
                  }()));
        // 反证：旧的 col 口径会累进（0,11,23,34,46,57），必须与像素口径分离。
        QList<int> cols;
        for (const QVariant& v : blocks) {
            const QVariantMap m = v.toMap();
            if (m.value("kind").toString() != "image") continue;
            cols.append(m.value("col").toInt());
        }
        // col 是「80px / 7px = 11.43」逐段取整后的列：步进 11/12 交替，
        // 换算回像素会得到 0,77,161,238,… —— 与 pxLeft 的 0,80,160,240,… 不同。
        // 这正是 QML 必须用 pxLeft（像素）而不是 col（量化列）的原因。
        QList<int> colPx;
        for (int c : cols) colPx.append(c * 7);
        check(colPx != pxLefts,
              QString("col × 列宽 != pxLeft（量化列 %1）")
                  .arg([&] {
                      QStringList s;
                      for (int v : colPx) s << QString::number(v);
                      return s.join(',');
                  }()));
        // 没有 div 定位的普通区块：pxLeft == -1（继续按网格列定位）。
        ConsoleBackend d;
        d.setFontSize(14);
        d.setLineHeight(14);
        d.setGridColumns(226);
        d.setGridRows(60);
        d.printTemplate(PrintTemplateCompiler::parseRuntimeMarkup(
            QStringLiteral("<img src='plain' width='80px' height='80px'>")));
        d.flush();
        const QVariantMap plain = blockOf(d.lineBlocks(0), "plain");
        check(!plain.isEmpty() && plain.value("pxLeft").toInt() == -1,
              "非 div 区块 pxLeft == -1（走 col × 格宽）");
    }

    // ---- 10c. div 超出 rect 的绘制裁剪（C# graph.SetClip(内容框)）----
    // C# ConsoleDivPart.DrawTo 里 SetClip 只影响**绘制**：子内容越过 rect 就被裁掉，
    // 排版推进不变。C++ 侧给出「本区块还剩多少可见宽/高」（引擎像素，-1 = 不裁），
    // QML 再把区块自己的宽高收进这个上限（clip: true）。
    qDebug() << "\n10c) div 超出 rect 的绘制裁剪（C# SetClip）";
    {
        ConsoleBackend c;
        c.setFontSize(14);          // 列宽 7px、行高 14px
        c.setLineHeight(14);
        c.setGridColumns(226);
        c.setGridRows(60);
        // rect 200×60 里放一张 300px 宽的图：横向必须裁到 200px（纵向正好 60px）。
        c.printTemplate(PrintTemplateCompiler::parseRuntimeMarkup(
            QStringLiteral("<div rect='0px,0px,200px,60px'>"
                           "<img src='wide' width='300px' height='60px'></div>")));
        c.flush();
        const QVariantMap wide = blockOf(c.lineBlocks(0), "wide");
        check(!wide.isEmpty(), "rect 内的图区块存在");
        check(wide.value("pxWidth").toInt() == 300,
              QString("图片原始宽仍是 300px（实得 %1）").arg(wide.value("pxWidth").toInt()));
        check(wide.value("clipWidth").toInt() == 200,
              QString("超出 rect 的绘制被裁到 200px（实得 %1）").arg(wide.value("clipWidth").toInt()));
        check(wide.value("clipHeight").toInt() == 60,
              QString("纵向裁剪高 = rect 高 60px（实得 %1）").arg(wide.value("clipHeight").toInt()));

        // padding 四边各 10px：内容框 180×40，左边界同时内缩到 10px。
        ConsoleBackend p;
        p.setFontSize(14);
        p.setLineHeight(14);
        p.setGridColumns(226);
        p.setGridRows(60);
        p.printTemplate(PrintTemplateCompiler::parseRuntimeMarkup(
            QStringLiteral("<div rect='0px,0px,200px,60px' padding='10px'>"
                           "<img src='pad' width='300px' height='60px'></div>")));
        p.flush();
        const QVariantMap pad = blockOf(p.lineBlocks(0), "pad");
        check(pad.value("pxLeft").toInt() == 10,
              QString("padding 内缩子内容起点到 10px（实得 %1）").arg(pad.value("pxLeft").toInt()));
        check(pad.value("clipWidth").toInt() == 180,
              QString("裁剪宽 = rect - 左右 padding = 180px（实得 %1）").arg(pad.value("clipWidth").toInt()));
        check(pad.value("clipHeight").toInt() == 40,
              QString("裁剪高 = rect - 上下 padding = 40px（实得 %1）").arg(pad.value("clipHeight").toInt()));

        // 同一 div 里第二张图已经越过右边界一半：只剩 50px 可见。
        ConsoleBackend s;
        s.setFontSize(14);
        s.setLineHeight(14);
        s.setGridColumns(226);
        s.setGridRows(60);
        s.printTemplate(PrintTemplateCompiler::parseRuntimeMarkup(
            QStringLiteral("<div rect='0px,0px,200px,60px'>"
                           "<img src='first' width='150px' height='60px'>"
                           "<img src='second' width='150px' height='60px'></div>")));
        s.flush();
        const QVariantMap second = blockOf(s.lineBlocks(0), "second");
        check(second.value("pxLeft").toInt() == 150,
              QString("第二张图从 150px 起（实得 %1）").arg(second.value("pxLeft").toInt()));
        check(second.value("clipWidth").toInt() == 50,
              QString("越过右边界的部分被裁掉（clipWidth 实得 %1）").arg(second.value("clipWidth").toInt()));

        // 没给 width/height 的 <div> 只是分组：不裁剪；div 外的正文也不裁剪。
        ConsoleBackend d;
        d.setFontSize(14);
        d.setLineHeight(14);
        d.setGridColumns(226);
        d.setGridRows(60);
        d.printTemplate(PrintTemplateCompiler::parseRuntimeMarkup(
            QStringLiteral("<div><img src='nodim' width='300px' height='60px'></div>")));
        d.printPlain(QStringLiteral("tail"));
        d.flush();
        const QVariantMap nodim = blockOf(d.lineBlocks(0), "nodim");
        check(nodim.value("clipWidth").toInt() == -1 && nodim.value("clipHeight").toInt() == -1,
              "没给 rect 尺寸的 <div> 不裁剪（clipWidth/clipHeight == -1）");
    }

    // ---- 10e. div 自身的盒子（C# BoxBorder.DrawBorder）----
    // FL3.8 拠点地图的每格就是 `<div rect='…' border='2px' bcolor='#C0C0C0'>`：
    // 只画文字不画盒子，格子就只剩孤零零的标签（实机截图上整张地图是空的）。
    // C++ 把盒子拆成「背景填充 1 块 + 四边 4 条」，几何用**引擎像素**。
    qDebug() << "\n10e) div 自身的盒子（C# BoxBorder.DrawBorder）";
    {
        ConsoleBackend c;
        c.setFontSize(14); c.setLineHeight(14);
        c.setGridColumns(226); c.setGridRows(60);
        c.printTemplate(PrintTemplateCompiler::parseRuntimeMarkup(
            QStringLiteral("<div rect='100px,0px,200px,60px' border='2px' "
                           "bcolor='#C0C0C0' color='#112233'>A</div>")));
        c.flush();
        QList<QVariantMap> boxes;
        QVariantMap label;
        for (int r = 0; r < c.rowCount(); ++r) {
            for (const QVariant& v : c.lineBlocks(r)) {
                const auto m = v.toMap();
                if (m.value("kind").toString() == "box") boxes.append(m);
                if (m.value("text").toString() == "A") label = m;
            }
        }
        // 四边同色 -> 一个盒子块：边框环（外沿盒矩形、内沿缩一个边框宽）由
        // QML 的 Rectangle.border 画，color 属性是环内的背景填充。
        check(boxes.size() == 1,
              QString("边框 + 底色合成一个盒子块（实得 %1）").arg(boxes.size()));
        if (!boxes.isEmpty()) {
            const QVariantMap b = boxes.first();
            check(b.value("boxW").toInt() == 200 && b.value("boxH").toInt() == 60
                      && b.value("pxLeft").toInt() == 100 && b.value("pxTop").toInt() == 0,
                  QString("盒子铺满 rect（实得 %1x%2 @ %3,%4）")
                      .arg(b.value("boxW").toInt()).arg(b.value("boxH").toInt())
                      .arg(b.value("pxLeft").toInt()).arg(b.value("pxTop").toInt()));
            check(b.value("borderW").toInt() == 2,
                  QString("边框宽度 2px（实得 %1）").arg(b.value("borderW").toInt()));
            check(b.value("color").toString().compare(QStringLiteral("#ffc0c0c0"),
                                                      Qt::CaseInsensitive) == 0,
                  "color 位置放的是 bcolor（边框色）");
            check(b.value("fill").toString().compare(QStringLiteral("#ff112233"),
                                                     Qt::CaseInsensitive) == 0,
                  QString("color 属性成为环内的背景填充（实得 %1）")
                      .arg(b.value("fill").toString()));
        }
        check(label.value("pxLeft").toInt() == 102,
              QString("子内容再内缩 border 2px（pxLeft 实得 %1）").arg(label.value("pxLeft").toInt()));

        // 只给 bcolor 不给 color：不画背景，只画四条边。
        ConsoleBackend n;
        n.setFontSize(14); n.setLineHeight(14);
        n.setGridColumns(226); n.setGridRows(60);
        n.printTemplate(PrintTemplateCompiler::parseRuntimeMarkup(
            QStringLiteral("<div rect='0px,0px,100px,40px' border='1px' bcolor='#FF0000'>B</div>")));
        n.flush();
        int count = 0;
        for (int r = 0; r < n.rowCount(); ++r)
            for (const QVariant& v : n.lineBlocks(r))
                if (v.toMap().value("kind").toString() == "box") ++count;
        // 没有 color 时环内必须透空：块还是 1 个（边框），但不能带 fill ——
        // 否则拠点地图的格子会整块涂成边框色（灰底实心块）。
        check(count == 1, QString("没有 color 就只有边框一块（实得 %1）").arg(count));

        // 10e1) tooltip 数据通路（C++ 区块 -> QML ToolTip）
        // C# 的 ButtonString.Title 有两条来源：`<button title='…'>` 和
        // `PRINT_BUTTON(…, title)`。二者都必须落到区块的 tooltip 字段上，
        // 否则 QML 侧 ToolTip.text（ConsoleBlock.qml:506）永远是空串。
        qDebug() << "\n10e1) tooltip 数据通路";
        {
            ConsoleBackend tip;
            tip.setFontSize(14); tip.setLineHeight(14);
            tip.setGridColumns(226); tip.setGridRows(60);
            tip.printButton(QStringLiteral("A"), 7, QStringLiteral("来自 printButton"));
            tip.newline();
            tip.printTemplate(PrintTemplateCompiler::parseRuntimeMarkup(
                QStringLiteral("<button value='8' title='来自 title 属性'>B</button>")));
            tip.newline();
            tip.printTemplate(PrintTemplateCompiler::parseRuntimeMarkup(
                QStringLiteral("<nonbutton title='不可点的标题'>C</nonbutton>")));
            tip.flush();
            QVariantMap a, b, c;
            for (int r = 0; r < tip.rowCount(); ++r)
                for (const QVariant& v : tip.lineBlocks(r)) {
                    const auto m = v.toMap();
                    const QString text = m.value("text").toString();
                    if (text == QLatin1String("A")) a = m;
                    if (text == QLatin1String("B")) b = m;
                    if (text == QLatin1String("C")) c = m;
                }
            check(a.value("tooltip").toString() == QStringLiteral("来自 printButton"),
                  QString("PRINT_BUTTON 的 title 进区块（实得「%1」）")
                      .arg(a.value("tooltip").toString()));
            check(b.value("tooltip").toString() == QStringLiteral("来自 title 属性"),
                  QString("<button title> 进区块（实得「%1」）")
                      .arg(b.value("tooltip").toString()));
            check(c.value("tooltip").toString() == QStringLiteral("不可点的标题")
                      && !c.value("clickable").toBool(),
                  QString("<nonbutton title> 有 tooltip 但不可点（clickable=%1）")
                      .arg(c.value("clickable").toBool()));
        }

        // 10e4) 起居室立绘：画像セット_P 生成的是
        // `<button value='7' title='【名】<br>描述'><img src='FACE_0' …></button>`
        // ——按钮里只包着一张图、没有文字。C++ 必须仍然把 tooltip 传给带图的区块，
        // 否则悬停立绘什么都没有。
        qDebug() << "\n10e4) 立绘按钮（button 包 img，无文字）的 tooltip";
        {
            ConsoleBackend c;
            c.setFontSize(14); c.setLineHeight(14);
            c.setGridColumns(226); c.setGridRows(60);
            c.printTemplate(PrintTemplateCompiler::parseRuntimeMarkup(QStringLiteral(
                "<button value='7' title='【艾露】<br>在走廊挑选着商品'>"
                "<img src='FACE_0' width='161px' height='161px'></button>")));
            c.flush();
            bool sawImage = false, sawTip = false;
            for (int r = 0; r < c.rowCount(); ++r)
                for (const QVariant& v : c.lineBlocks(r)) {
                    const auto m = v.toMap();
                    if (m.value("kind").toString() != QLatin1String("image"))
                        continue;
                    sawImage = true;
                    if (m.value("tooltip").toString().contains(QStringLiteral("艾露")))
                        sawTip = true;
                }
            check(sawImage, "图标区块存在");
            check(sawTip, "立绘区块带上了 tooltip（否则悬停无提示）");
        }

        // 10e3) 起居室命令栏的 tooltip 原文（FL3.8 USERCOM.ERB 第 177/196 行）
        // `@B:5900$%TT_OPS_実行对象反転%@[実行⇔对象]@/B@` 经 TAG_PRINTH 展开成
        // `<button value='5900' title='…'>`；另外四个 tab（交流・活動 等）与
        // [対象重置]、[交流終了] 走的是两参 PRINTBUTTON，没有 title。
        qDebug() << "\n10e3) 起居室命令栏 tooltip";
        {
            ConsoleBackend bar;
            bar.setFontSize(14); bar.setLineHeight(14);
            bar.setGridColumns(226); bar.setGridRows(60);
            bar.printTemplate(PrintTemplateCompiler::parseRuntimeMarkup(QStringLiteral(
                " <button value='5900' title='コマンドの実行者と对象者を入れ替えます'>[実行⇔对象]</button> ")));
            bar.printButton(QStringLiteral(" [对象重置]"), 5901);
            bar.printTemplate(PrintTemplateCompiler::parseRuntimeMarkup(QStringLiteral(
                "<button value='5995' title='NPCによる動的なコマンド実行(リアクション、割込)の実行可否を指定します'>[NPC自动指令:許可]</button>")));
            bar.flush();
            QString reverseTip, resetTip, npcTip;
            qint64 reverseValue = -1;
            for (int r = 0; r < bar.rowCount(); ++r)
                for (const QVariant& v : bar.lineBlocks(r)) {
                    const auto m = v.toMap();
                    const QString text = m.value("text").toString();
                    const QString tip = m.value("tooltip").toString();
                    if (text.contains(QStringLiteral("[実行⇔对象]"))) {
                        reverseTip = tip; reverseValue = m.value("btnValue").toLongLong();
                    } else if (text.contains(QLatin1String("对象重置"))) {
                        resetTip = tip;
                    } else if (text.contains(QStringLiteral("[NPC自动指令"))) {
                        npcTip = tip;
                    }
                }
            check(reverseTip == QStringLiteral("コマンドの実行者と对象者を入れ替えます"),
                  QString("[実行⇔对象] 的提示（实得「%1」）").arg(reverseTip));
            check(reverseValue == 5900, QString("按钮值 5900（实得 %1）").arg(reverseValue));
            check(resetTip.isEmpty(),
                  QString("[对象重置] 是两参 PRINTBUTTON，不该有提示（实得「%1」）").arg(resetTip));
            check(npcTip == QStringLiteral(
                      "NPCによる動的なコマンド実行(リアクション、割込)の実行可否を指定します"),
                  QString("[NPC自动指令] 的提示（实得「%1」）").arg(npcTip));
        }

        // 10e2) FL3.8 立絵：DRAW_PORTRAIT 生成的 div 用的是**等号/逗号两侧都带
        // 空格**的写法（`rect = '50, 0, 161px, 161px'`、`<img src = 'FACE_0'
        // width = '161px'>`）。这里按原样字符串回归：盒子必须铺满 161x161，
        // 立絵块必须落在盒子内（否则立絵只剩光图、没有外框，框的位置也错）。
        qDebug() << "\n10e2) 立絵 div（FL3.8 DRAW_PORTRAIT 原样字符串）";
        {
            ConsoleBackend face;
            face.setFontSize(14); face.setLineHeight(14);
            face.setGridColumns(226); face.setGridRows(60);
            face.printTemplate(PrintTemplateCompiler::parseRuntimeMarkup(
                QStringLiteral("<div rect = '50, 0, 161px, 161px' border = '1px' "
                               "bcolor='#C0C0C0' depth='1' display='relative'>"
                               "<img src = 'FACE_0' width = '161px' height = '161px'></div>")));
            face.flush();
            QVariantMap box, pic;
            for (int r = 0; r < face.rowCount(); ++r)
                for (const QVariant& v : face.lineBlocks(r)) {
                    const auto m = v.toMap();
                    if (m.value("kind").toString() == "box") box = m;
                    if (m.value("kind").toString() == "image") pic = m;
                }
            check(!box.isEmpty(), "立絵 div 画出盒子（灰色 1px 外框）");
            if (!box.isEmpty())
                check(box.value("boxW").toInt() == 161 && box.value("boxH").toInt() == 161,
                      QString("立絵盒子 = rect 的 161x161（实得 %1x%2）")
                          .arg(box.value("boxW").toInt()).arg(box.value("boxH").toInt()));
            check(!pic.isEmpty(), "立絵块存在");
            if (!pic.isEmpty())
                check(pic.value("pxWidth").toInt() == 161 && pic.value("pxHeight").toInt() == 161,
                      QString("立絵像素尺寸 161x161（实得 %1x%2）")
                          .arg(pic.value("pxWidth").toInt()).arg(pic.value("pxHeight").toInt()));
        }

        // 10f) radius 圆角：外圈（边框色）带 per-corner 半径，内圈半径随边框宽收缩。
        qDebug() << "\n10f) radius 圆角（C# BoxBorder 的 radius 分支）";
        ConsoleBackend rad;
        rad.setFontSize(14); rad.setLineHeight(14);
        rad.setGridColumns(226); rad.setGridRows(60);
        rad.printTemplate(PrintTemplateCompiler::parseRuntimeMarkup(
            QStringLiteral("<div rect='0px,0px,100px,50px' border='2px' bcolor='#00FF00' "
                           "color='#223344' radius='10px'>R</div>")));
        rad.flush();
        QVariantMap rfill;
        for (int r = 0; r < rad.rowCount(); ++r)
            for (const QVariant& v : rad.lineBlocks(r)) {
                const auto m = v.toMap();
                if (m.value("kind").toString() == "box" && m.contains("radii")) rfill = m;
            }
        check(!rfill.isEmpty(), "radius 让盒子带上圆角信息");
        if (!rfill.isEmpty()) {
            // 外圈半径 = 10；内圈（底色）半径 = 10 - 边框 2 = 8。
            const QVariantList rr = rfill.value("radii").toList();
            check(rr.size() == 4 && rr.at(0).toInt() == 10 && rr.at(3).toInt() == 10,
                  QString("外圈四角半径都取 10px（实得 %1 个角）").arg(rr.size()));
            check(rfill.value("borderW").toInt() == 2,
                  QString("圆角盒子同时带 2px 边框宽（实得 %1）")
                      .arg(rfill.value("borderW").toInt()));
            check(rfill.value("fill").toString().compare(QStringLiteral("#ff223344"),
                                                         Qt::CaseInsensitive) == 0,
                  "圆角盒子保留背景填充色");
        }

        ConsoleBackend margined;
        margined.setFontSize(14); margined.setLineHeight(14);
        margined.setGridColumns(226); margined.setGridRows(60);
        margined.printTemplate(PrintTemplateCompiler::parseRuntimeMarkup(
            QStringLiteral("<div rect='10px,10px,100px,40px' margin='5px' border='1px' "
                           "bcolor='#f00' color='#fff'>M</div>")));
        margined.flush();
        QVariantMap marginBox;
        int marginRow = 0;
        for (int r = 0; r < margined.rowCount(); ++r)
            for (const QVariant& v : margined.lineBlocks(r)) {
                const auto m = v.toMap();
                if (m.value("kind").toString() == "box" && m.value("boxW").toInt() == 90) {
                    marginBox = m;
                    marginRow = r;
                }
            }
        check(!marginBox.isEmpty() && marginBox.value("boxH").toInt() == 30,
              "margin 从盒子四边各扣除 5px");
        check(marginBox.value("pxLeft").toInt() == 15
                  && marginBox.value("pxTop").toInt() + marginRow * 14 == 15,
              QString("margin 后盒子从 rect (10,10) 落在 (15,15), 实得 (%1,%2)")
                  .arg(marginBox.value("pxLeft").toInt())
                  .arg(marginBox.value("pxTop").toInt() + marginRow * 14));

        ConsoleBackend negative;
        negative.setFontSize(14); negative.setLineHeight(14);
        negative.printTemplate(PrintTemplateCompiler::parseRuntimeMarkup(
            QStringLiteral("<div rect='0px,0px,-100px,-40px' color='#f00'>N</div>")));
        negative.flush();
        bool positiveExtent = false;
        for (int r = 0; r < negative.rowCount(); ++r)
            for (const QVariant& v : negative.lineBlocks(r)) {
                const auto m = v.toMap();
                positiveExtent |= m.value("kind").toString() == "box"
                                  && m.value("boxW").toInt() == 100
                                  && m.value("boxH").toInt() == 40;
            }
        check(positiveExtent, "负 div 宽高按 C# 语义取绝对值");

        ConsoleBackend extreme;
        extreme.setFontSize(14); extreme.setLineHeight(14);
        extreme.printTemplate(PrintTemplateCompiler::parseRuntimeMarkup(
            QStringLiteral("<div rect='0px,0px,4px,4px' border='999px,-1px,999px,999px' bcolor='#f00'>X</div>")));
        extreme.flush();
        for (int r = 0; r < extreme.rowCount(); ++r)
            for (const QVariant& v : extreme.lineBlocks(r)) {
                const auto m = v.toMap();
                if (m.value("kind").toString() == "box") {
                    check(m.value("boxW").toInt() >= 0 && m.value("boxH").toInt() >= 0,
                          "极端 border 值不会生成负盒子几何");
                    check(m.value("boxW").toInt() <= 4 && m.value("boxH").toInt() <= 4,
                          "border 宽度限制在 rect 尺寸内");
                }
            }
    }

    // Tabs advance to the next eight-column stop, using the shared line cursor.
    qDebug() << "\n10g) 制表位跨文本段、按钮和换行保持一致";
    {
        ConsoleBackend tabs;
        tabs.setFontSize(14); tabs.setLineHeight(14);
        tabs.setGridColumns(226); tabs.setGridRows(60);
        tabs.print(QStringLiteral("A\t\tB"));
        tabs.newline();
        const auto first = tabs.lineBlocks(0).first().toMap();
        check(first.value("text").toString() == "A" + QString(15, ' ') + "B"
                  && first.value("cols").toInt() == 17,
              "连续 tab 分别推进到第 8、16 列，QML 只接收展开文本");
        check(flatSpansOf(tabs.buffer().at(0)).first().text == "A\t\tB",
              "原始 tab 保留在文档中，供重新布局");

        tabs.print(QStringLiteral("月A"));
        tabs.setColor(Qt::red);
        tabs.print(QStringLiteral("\t"));
        tabs.printButton(QStringLiteral("B\tC"), 42);
        tabs.newline();
        const auto blocks = tabs.lineBlocks(1);
        check(blocks.at(1).toMap().value("cols").toInt() == 5,
              "混合全半角与换色不重置制表游标");
        const auto button = blocks.last().toMap();
        check(button.value("col").toInt() == 8 && button.value("cols").toInt() == 9
                  && button.value("text").toString() == "B       C",
              "按钮从同一行的制表位继续推进");
        tabs.notifyInputRequested("INPUT");
        tabs.updatePointer(1.5, 16.5);
        check(tabs.pointingButton() == "42", "制表后的按钮末尾参与命中");
        tabs.updatePointer(1.5, 17.5);
        check(tabs.pointingButton().isEmpty(), "按钮命中不超出展开后的宽度");
        tabs.notifyInputDone();
        tabs.printPlain("\tD"); tabs.newline();
        check(tabs.lineBlocks(2).first().toMap().value("text").toString() == "        D",
              "新行从第零列重新计算制表位");

        ConsoleBackend wrapped;
        wrapped.setGridColumns(10);
        wrapped.setWrappingEnabled(true);
        wrapped.printPlain("123456789X");
        wrapped.printPlain("A\tB");
        wrapped.newline();
        check(wrapped.buffer().count() == 2
                  && wrapped.lineBlocks(1).first().toMap().value("text").toString() == "A       B",
              "跨行搬移的文本在新行重新计算 tab");
        wrapped.clearAll();
        wrapped.printPlain("123456789A\tB"); wrapped.newline();
        check(wrapped.buffer().count() == 2
                  && wrapped.lineBlocks(1).first().toMap().value("text").toString() == "        B",
              "单个长文本段折行后仍保留真实制表位");

        wrapped.clearAll();
        wrapped.print("1234567890");
        wrapped.setColor(Qt::red);
        wrapped.print("\tX"); wrapped.newline();
        check(wrapped.buffer().count() == 2
                  && wrapped.lineBlocks(1).first().toMap().value("text").toString() == "        X",
              "行末颜色边界可折行，不会使 tab 溢出视口");

        ConsoleBackend div;
        div.setFontSize(14); div.setLineHeight(14);
        div.printTemplate(PrintTemplateCompiler::parseRuntimeMarkup(QStringLiteral(
            "<div rect='13px,0px,200px,60px' padding='2px'>A<font color='red'>\tB</font>"
            "<br>\tC</div>")));
        const auto positioned = div.lineBlocks(0);
        const auto middle = positioned.at(1).toMap();
        const auto last = positioned.last().toMap();
        check(middle.value("text").toString() == "       B"
                  && middle.value("pxLeft").toInt() == 22
                  && middle.value("cols").toInt() == 8,
              "div 制表位以 padding 后的内容原点为基准，跨颜色段保持游标");
        check(last.value("text").toString() == "        C"
                  && last.value("pxLeft").toInt() == 15
                  && last.value("pxTop").toInt() == 16,
              "div 内 br 重置制表位，保留 padding 和行高");
        ConsolePlaneOptions options;
        options.terminalSafe = false;
        const auto plane = ConsolePlane::render(tabs.buffer(), tabs.layout(), options);
        check(plane.at(0) == "A" + QString(15, ' ') + "B", "诊断字符平面与 QML 共用 tab 展开");
    }

    qDebug() << "\n10g2) 可配置制表位同步文本、按钮、div 和字符平面";
    {
        ConsoleBackend tabs;
        tabs.setFontSize(14); tabs.setLineHeight(14);
        tabs.setGridColumns(80); tabs.setGridRows(10);
        tabs.setStageMode(true);
        tabs.print("月A"); tabs.setColor(Qt::red); tabs.print("\t");
        tabs.printButton("B\tC", 42); tabs.newline(); tabs.flush();
        const int logical = tabs.logicalLineCount();
        tabs.setTabWidth(4);
        const auto blocks = tabs.lineBlocks(0);
        check(blocks.at(1).toMap().value("text").toString() == " "
                  && blocks.last().toMap().value("col").toInt() == 4
                  && blocks.last().toMap().value("text").toString() == "B   C",
              "修改宽度后已缓存的跨颜色文本和按钮同步重排");
        check(tabs.logicalLineCount() == logical && tabs.buffer().count() == 1,
              "修改显示设置保留已有物理行与 LINECOUNT");
        tabs.notifyInputRequested("INPUT");
        tabs.updatePointer(0.5, 8.5);
        check(tabs.pointingButton() == "42", "新制表位下按钮末尾可命中");
        tabs.updatePointer(0.5, 9.5);
        check(tabs.pointingButton().isEmpty(), "旧按钮宽度不残留命中区");
        tabs.notifyInputDone();
        ConsolePlaneOptions options; options.terminalSafe = false;
        check(ConsolePlane::render(tabs.buffer(), tabs.layout(), options).first() == "月A B   C",
              "字符平面使用配置中的制表符宽度");
        tabs.printPlain("A\tB"); tabs.flush();
        tabs.setTabWidth(3);
        check(tabs.lineBlocks(1).first().toMap().value("text").toString() == "A  B",
              "未提交尾行也使用新制表位");
        tabs.newline();

        ConsoleBackend wrapped;
        wrapped.setTabWidth(4); wrapped.setGridColumns(6); wrapped.setWrappingEnabled(true);
        wrapped.printPlain("123456A\tB"); wrapped.newline();
        check(wrapped.buffer().count() == 2
                  && wrapped.lineBlocks(1).first().toMap().value("text").toString() == "A   B",
              "新文本折行使用配置的四列制表位");

        ConsoleBackend div;
        div.setFontSize(14); div.setLineHeight(14);
        div.printTemplate(PrintTemplateCompiler::parseRuntimeMarkup(QStringLiteral(
            "<div rect='13px,0px,80px,60px' padding='2px'>A<font color='red'>\tB</font>"
            "<font color='blue'>Z</font><br>\tC</div>")));
        div.lineBlocks(0); // Populate the old-width cache before changing settings.
        div.setTabWidth(4);
        const auto positioned = div.lineBlocks(0);
        check(positioned.at(1).toMap().value("text").toString() == "   B"
                  && positioned.at(2).toMap().value("pxLeft").toInt() == 50
                  && positioned.at(2).toMap().value("clipWidth").toInt() == 41,
              "div 跨颜色段重算制表位、后续像素位置和裁剪范围");
        check(positioned.last().toMap().value("text").toString() == "    C"
                  && positioned.last().toMap().value("pxLeft").toInt() == 15,
              "div 换行后的制表位从内容原点起算");
        ConsoleBackend single;
        single.setTabWidth(4);
        single.printTemplate(PrintTemplateCompiler::parseRuntimeMarkup(QStringLiteral(
            "<div rect='0px,0px,200px,60px'>A<font color='red'>\tB</font>Z</div>")));
        check(ConsolePlane::render(single.buffer(), single.layout(), options).first() == "A   BZ",
              "div 字符平面与 QML 坐标一致");

        ConsoleBackend positionedButton;
        positionedButton.setFontSize(14);
        positionedButton.printTemplate(PrintTemplateCompiler::parseRuntimeMarkup(QStringLiteral(
            "<div rect='0px,0px,400px,100px'><nobr>"
            "<button pos='800' value='7'>A\tB</button>"
            "<nonbutton pos='1600'>C</nonbutton></nobr></div>")));
        const int positionedRow = positionedButton.rowCount() - 1;
        const auto initial = positionedButton.lineBlocks(positionedRow);
        check(initial.size() == 2, "div 显式定位夹具含两个文本区块");
        check(initial.size() == 2 && initial.first().toMap().value("pxLeft").toInt() == 112
                  && initial.last().toMap().value("pxLeft").toInt() == 224,
              "div 内显式 pos 定位优先于内容游标");
        positionedButton.setTabWidth(4);
        const auto changed = positionedButton.lineBlocks(positionedRow);
        check(changed.size() == 2 && changed.first().toMap().value("pxLeft").toInt() == 112
                  && changed.first().toMap().value("text").toString() == "A   B"
                  && changed.last().toMap().value("pxLeft").toInt() == 224,
              "修改制表符宽度后保留 div 内 button/nonbutton 的显式定位");
    }

    // 10h) 缓冲模式的 div：C# PrintHtml(str, toPrintBuffer=true) 仍然把 div 变成
    // ConsoleDivPart（HtmlManager 递归时 buttonsOutput 传 null），只是**不在 div
    // 前换行**——整批 div 叠进当前正在拼的那一行。FL3.8 拠点地图 25 个格子一次
    // `HTML_PRINT HTML, 1` 就是靠这条并成 5×5；盒子也不许占内容行。
    qDebug() << "\n10h) 缓冲模式（HTML_PRINT X, 1）的 div 仍按 rect 落位";
    {
        ConsoleBackend buf;
        buf.setFontSize(14); buf.setLineHeight(14);
        buf.setGridColumns(226); buf.setGridRows(60);
        buf.printTemplateBuffered(PrintTemplateCompiler::parseRuntimeMarkup(QStringLiteral(
            // div 的**背景填充**来自 color 属性（C# ConsoleDivPart.backgroundColor
            // = tag.Color），bcolor 是边框色；两格都用 color 填底色。
            "<div rect='0px,0px,100px,40px' color='#C0C0C0'><br>[L]<br>[l]</div>"
            "<div rect='120px,0px,100px,40px' color='#C0C0C0'><br>[R]<br>[r]</div>")));
        buf.flush();
        QMap<QString, QVariantMap> byText;
        int boxCount = 0;
        for (int r = 0; r < buf.rowCount(); ++r)
            for (const QVariant& v : buf.lineBlocks(r)) {
                const auto m = v.toMap();
                if (m.value("kind").toString() == "box") { ++boxCount; continue; }
                const QString text = m.value("text").toString().trimmed();
                if (!text.isEmpty()) byText.insert(text, m);
            }
        check(boxCount > 0, QString("缓冲模式的 div 也画出盒子（实得 %1 个盒子块）").arg(boxCount));
        check(byText.contains(QStringLiteral("[L]")) && byText.contains(QStringLiteral("[R]")),
              "两个格子的内容都进来了");
        if (byText.contains(QStringLiteral("[L]")) && byText.contains(QStringLiteral("[R]"))) {
            check(byText.value(QStringLiteral("[L]")).value("row").toInt()
                      == byText.value(QStringLiteral("[R]")).value("row").toInt(),
                  "同一 y 的两个 div 落在同一行（C# 整批叠进当前行，不是每格一行）");
            check(byText.value(QStringLiteral("[L]")).value("col").toInt() == 0
                      && byText.value(QStringLiteral("[R]")).value("col").toInt() == 17,
                  QString("x 仍由 rect 决定（左 %1，右 %2；120px/7px≈17 列）")
                      .arg(byText.value(QStringLiteral("[L]")).value("col").toInt())
                      .arg(byText.value(QStringLiteral("[R]")).value("col").toInt()));
        }
        check(byText.value(QStringLiteral("[L]")).value("row").toInt() == 0,
              "盒子不占内容行：div 的第一行内容就贴在第 0 行");
    }

    // SHOW_HEADER places the occupation below the sex/faction divs with an
    // outer BR. Both buffered and direct HTML must commit the earlier divs
    // before advancing the body line, while keeping the buffered tail open.
    qDebug() << "\n10h-2) 外层 BR 分开 div 所属行";
    for (const bool buffered : {false, true}) {
        ConsoleBackend header;
        header.setFontSize(14); header.setLineHeight(14);
        header.setGridColumns(226); header.setGridRows(60);
        const auto html = PrintTemplateCompiler::parseRuntimeMarkup(QStringLiteral(
            "<div rect='0,0,2200,110'><b>◆ NAME</b></div>"
            "<div rect='2200,0,1400,110'>性別:<font color='#8000FF'>男性</font></div>"
            "<div rect='3600,0,1400,110'>所属:月</div><BR>"
            "<div rect='2200,0,1400,110'>职业:学者</div>"));
        if (buffered) header.printTemplateBuffered(html);
        else header.printTemplate(html);
        header.flush();
        check(header.lineCount() == (buffered ? 1 : 2) && header.rowCount() == 2,
              "外层 BR 提交第一行，缓冲模式仅保留第二行未定型");
        const auto first = header.lineBlocks(0);
        const auto second = header.lineBlocks(1);
        const auto sex = blockOf(first, QStringLiteral("性別:"));
        const auto male = blockOf(first, QStringLiteral("男性"));
        const auto job = blockOf(second, QStringLiteral("职业:学者"));
        check(!sex.isEmpty() && !male.isEmpty() && !job.isEmpty()
                  && !blockOf(first, QStringLiteral("所属:月")).isEmpty()
                  && blockOf(first, QStringLiteral("职业:学者")).isEmpty(),
              "性别、所属保留在首行，职业只出现在次行");
        check(sex.value("pxLeft").toInt() == 308 && male.value("pxLeft").toInt() == 343
                  && job.value("pxLeft").toInt() == 308
                  && sex.value("pxTop").toInt() == 0 && job.value("pxTop").toInt() == 0
                  && sex.value("row").toInt() == 0 && job.value("row").toInt() == 1,
              "职业保留相同横坐标与行内偏移，但所属行下移一行");
        if (buffered) {
            header.print("TAIL"); header.newline();
            check(header.lineCount() == 2 && header.lineText(1).contains("职业:学者")
                      && header.lineText(1).contains("TAIL"),
                  "缓冲 div 在外层 BR 后仍与后续 PRINT 共用尾行");
        }
    }
    {
        ConsoleBackend trailing;
        trailing.printTemplate(PrintTemplateCompiler::parseRuntimeMarkup(QStringLiteral(
            "<div>first</div><br><br><div>second</div><br>")));
        check(trailing.lineCount() == 3 && trailing.lineText(0) == "first"
                  && trailing.lineText(1).isEmpty() && trailing.lineText(2) == "second",
              "连续外层 BR 保留空行，尾部 BR 不把 div 留到额外一行");
    }
    for (const QString& markup : {
             QStringLiteral("<nobr><div>first</div></nobr>second"),
             QStringLiteral("<p align='left'><div>first</div></p>second")}) {
        ConsoleBackend boundary;
        boundary.printTemplate(PrintTemplateCompiler::parseRuntimeMarkup(markup));
        check(boundary.lineCount() == 2 && boundary.lineText(0) == "first"
                  && boundary.lineText(1) == "second",
              "外层 nobr/p 结束时先提交当前 div，正文从下一行继续");
    }

    // 10i) div 的 depth：C# 按 depth **降序**绘制叠放层（EmueraConsole.cs:1699
    //      `-a.CompareTo(b)` 后逐个 depth 画 → 小的后画 = 更靠前），与打印顺序无关。
    //      FL3.8 地图先打 depth=1 的节点按钮、再 depth=10 的底图、最后 depth=3 的路径图。
    qDebug() << "\n10i) div depth 决定叠放顺序（与打印顺序无关）";
    {
        ConsoleBackend z;
        z.setFontSize(14); z.setLineHeight(14);
        z.setGridColumns(226); z.setGridRows(60);
        z.printTemplate(PrintTemplateCompiler::parseRuntimeMarkup(QStringLiteral(
            "<div rect='0px,0px,60px,20px' depth='10'>HIGH</div>"
            "<div rect='0px,0px,60px,20px' depth='3'>LOW</div>")));
        z.flush();
        QStringList order;
        for (int r = 0; r < z.rowCount(); ++r)
            for (const QVariant& v : z.lineBlocks(r)) {
                const auto m = v.toMap();
                if (m.value("kind").toString() != "text") continue;
                const QString t = m.value("text").toString().trimmed();
                if (!t.isEmpty()) order << t;
            }
        check(order.size() >= 2 && order.first() == QStringLiteral("HIGH")
                  && order.last() == QStringLiteral("LOW"),
              QString("depth 大的先画、小的压在上面（顺序：%1）")
                  .arg(order.join(QLatin1String(", "))));
    }

    // 10i-2) depth 是**整屏**层次，不限于单次 HTML_PRINT：FL3.8 拠点地图的节点 /
    //        底图 / 路径图各是一次 `HTML_PRINT …, 1` 调用，合并到同一行后仍要按
    //        depth 10 → 3 → 1 排（先打的节点不能因为打印早而留在底图下面）。
    qDebug() << "\n10i-2) depth 跨多次 HTML_PRINT 仍然生效（拠点地图的打印顺序）";
    {
        ConsoleBackend z;
        z.setFontSize(14); z.setLineHeight(14);
        z.setGridColumns(226); z.setGridRows(60);
        z.printTemplateBuffered(PrintTemplateCompiler::parseRuntimeMarkup(QStringLiteral(
            "<div rect='0px,0px,60px,60px' depth='1'>NODE</div>")));
        z.printTemplateBuffered(PrintTemplateCompiler::parseRuntimeMarkup(QStringLiteral(
            "<div rect='0px,0px,60px,60px' depth='10'>MAP</div>")));
        z.printTemplateBuffered(PrintTemplateCompiler::parseRuntimeMarkup(QStringLiteral(
            "<div rect='0px,0px,60px,60px' depth='3'>PATH</div>")));
        z.newline();
        z.flush();
        QStringList order;
        for (int r = 0; r < z.rowCount(); ++r)
            for (const QVariant& v : z.lineBlocks(r)) {
                const auto m = v.toMap();
                if (m.value("kind").toString() != "text") continue;
                const QString t = m.value("text").toString().trimmed();
                if (!t.isEmpty()) order << t;
            }
        check(order == QStringList({"MAP", "PATH", "NODE"}),
              QString("三次调用的 div 按 depth 10 → 3 → 1 排序（实得：%1）")
                  .arg(order.join(QLatin1String(", "))));
    }

    // 10i-3) 舞台图片分层：`depth > 0` 的 div 图片在 C# 的绘制次序里排在正文**之前**，
    //        所以它必须画在正文下面（拠点地图的底图/路径图不能被节点文字压在下面，
    //        也不能反过来盖住节点文字）。depth 0 / 普通 <img> 仍在正文之上。
    qDebug() << "\n10i-3) 舞台图片按 depth 分成「正文之下 / 之上」两层";
    {
        ConsoleBackend c;
        c.setFontSize(14); c.setLineHeight(14);
        c.setGridColumns(226); c.setGridRows(60);
        c.setStageMode(true);
        c.printTemplateBuffered(PrintTemplateCompiler::parseRuntimeMarkup(QStringLiteral(
            "<div rect='0px,0px,600px,400px' depth='10'>"
            "<img src='bg_map' width='600px' height='400px'></div>")));
        c.newline();
        c.flush();
        const QVariantList back = c.stageBackImageBlocks();
        const QVariantList front = c.stageImageBlocks();
        check(back.size() == 1 && front.isEmpty(),
              QString("depth=10 的 div 图片进「正文之下」层（下 %1 / 上 %2）")
                  .arg(back.size()).arg(front.size()));
        if (back.size() == 1) {
            const auto m = back.first().toMap();
            check(m.value("text").toString() == QStringLiteral("bg_map")
                      && m.value("pxWidth").toInt() == 600
                      && m.value("pxHeight").toInt() == 400,
                  "底图尺寸仍是 600x400px（C# destRect 拉伸填满）");
        }

        // 普通 <img>（没有 div / depth 0）留在正文之上
        c.clearAll();
        c.printImage(QStringLiteral("plain_img"), 100, 100);
        c.newline();
        c.flush();
        check(c.stageBackImageBlocks().isEmpty() && c.stageImageBlocks().size() == 1,
              QString("普通 <img> 进「正文之上」层（下 %1 / 上 %2）")
                  .arg(c.stageBackImageBlocks().size()).arg(c.stageImageBlocks().size()));
    }

    // Nested captures retain all rows; positioned layers cannot consume trailing body text.
    {
        ConsoleBackend c;
        c.setFontSize(14); c.setLineHeight(20);
        c.printTemplate(PrintTemplateCompiler::parseRuntimeMarkup(QStringLiteral(
            "<div rect='0px,20px,100px,100px'><div rect='0px,20px,100px,80px'>"
            "A<br>B</div></div>TAIL")));
        c.flush();
        bool a = false, b = false, tail = false;
        for (int r = 0; r < c.rowCount(); ++r) {
            for (const QVariant& v : c.lineBlocks(r)) {
                const auto m = v.toMap();
                const QString text = m.value("text").toString();
                if (text == "A") { a = true; check(r * 20 + m.value("pxTop").toInt() == 40, "nested A vertical offset counted once"); }
                if (text == "B") { b = true; check(r * 20 + m.value("pxTop").toInt() == 60, "nested B retains second line"); }
                tail |= text == "TAIL";
            }
        }
        check(a && b && tail, "nested div retains both lines and trailing body text");
        ConsoleBackend empty;
        empty.printTemplate(PrintTemplateCompiler::parseRuntimeMarkup(QStringLiteral(
            // padding 用 px 才表达「四边各 8px、把 10px 的盒子吃空」；
            // 裸数字按 C# MixedNum 是字号百分比（8% ≈ 1px），吃不空。
            "<div rect='0px,0px,10px,10px' padding='8px'><img src='empty' width='30px' height='30px'></div>")));
        empty.flush();
        const auto clipped = blockOf(empty.lineBlocks(0), "empty");
        check(clipped.value("clipWidth").toInt() == 0 && clipped.value("clipHeight").toInt() == 0,
              "insets exhausting content box produce empty clip, not unlimited drawing");
    }

    // ---- 10b. 同一个 <div> 内的多段必须顺次前进（不能都回到 div 原点）----
    // FL3.8 情報画面表头：`SEX '= @"性別:%RESULTS:1%"`，RESULTS:1 带 <font color>，
    // 于是同一个 div 里出现「性別:」+「男性」两段。若每段都拿 division.x 当左边界，
    // 「男性」会整个压在「性別:」上（屏幕上表现为字形叠加/彩色毛边）。
    qDebug() << "\n10b) 同一 div 内多段顺次前进";
    {
        ConsoleBackend c;
        c.setFontSize(14);          // columnWidthPx() == 7
        c.setLineHeight(14);
        c.setGridColumns(226);
        c.setGridRows(60);
        c.printTemplate(PrintTemplateCompiler::parseRuntimeMarkup(
            QStringLiteral("<div rect='2200,0,2000,110'>性別:"
                           "<font color='#FF0080'>男性</font></div>")));
        c.flush();
        const QVariantList blocks = c.lineBlocks(0);
        const QVariantMap label = blockOf(blocks, QStringLiteral("性別:"));
        const QVariantMap value = blockOf(blocks, QStringLiteral("男性"));
        check(!label.isEmpty() && !value.isEmpty(),
              "div 内的两段都出现在同一行");
        // 2200 单位 × 14px / 100 = 308px；「性別:」= 2 全角 + 1 半角 = 5 列 = 35px
        check(label.value("pxLeft").toInt() == 308,
              QString("首段左边界 = div 原点 308px（实得 %1）")
                  .arg(label.value("pxLeft").toInt()));
        check(value.value("pxLeft").toInt() == 308 + 35,
              QString("次段接在前一段右边 343px（实得 %1）")
                  .arg(value.value("pxLeft").toInt()));
        check(value.value("pxLeft").toInt() != label.value("pxLeft").toInt(),
              "两段不会共用同一个 pxLeft（旧实现就是共用的）");

        // 同一个 div 里的两张 80px 缩略图：按**原始像素**前进，不是 11 列 × 7px。
        ConsoleBackend d;
        d.setFontSize(14);
        d.setLineHeight(14);
        d.setGridColumns(226);
        d.setGridRows(60);
        d.printTemplate(PrintTemplateCompiler::parseRuntimeMarkup(
            QStringLiteral("<div rect='0,0,400,80'>"
                           "<img src='thumbA' width='80px' height='80px'>"
                           "<img src='thumbB' width='80px' height='80px'></div>")));
        d.flush();
        const QVariantList shots = d.lineBlocks(0);
        const QVariantMap a = blockOf(shots, QStringLiteral("thumbA"));
        const QVariantMap b = blockOf(shots, QStringLiteral("thumbB"));
        check(a.value("pxLeft").toInt() == 0 && b.value("pxLeft").toInt() == 80,
              QString("div 内缩略图按像素前进 0/80（实得 %1/%2）")
                  .arg(a.value("pxLeft").toInt()).arg(b.value("pxLeft").toInt()));

        // div 内的 <br>：每一行都回到 div 的左边距（C# HtmlManager 的 PointX 复位）。
        // 不复位时每一行接着上一行末尾继续右移 —— FL3.8 情報画面「陥落」块就是
        // 一条 42px/行的斜阶梯（实测 700,742,784,854…）。
        ConsoleBackend e;
        e.setFontSize(14);
        e.setLineHeight(14);
        e.setGridColumns(226);
        e.setGridRows(60);
        e.printTemplate(PrintTemplateCompiler::parseRuntimeMarkup(
            QStringLiteral("<div rect='5000,0,3600,600'>・陥落<br>　　無<br>・嗜好</div>")));
        e.flush();
        // div 的**全部内容都挂在同一行上**（C# ConsoleDivPart 只是当前行的部件，
        // 不推进正文行号）：三行文字在同一个模型行里，靠 pxTop 0/14/28 分行。
        const QVariantList divLines = e.lineBlocks(0);
        QList<int> lineStarts;
        QList<int> lineTops;
        for (const QVariant& v : divLines) {
            if (!v.toMap().value("text").toString().isEmpty()) {
                lineStarts.append(v.toMap().value("pxLeft").toInt());
                lineTops.append(v.toMap().value("pxTop").toInt());
            }
        }
        // 5000 单位 × 14px / 100 = 700px；行距 = 配置「一行の高さ」= 14px
        check(lineStarts == QList<int>({700, 700, 700}),
              QString("div 内 3 行都从 700px 起（实得 %1/%2/%3）")
                  .arg(lineStarts.value(0)).arg(lineStarts.value(1)).arg(lineStarts.value(2)));
        check(lineTops == QList<int>({0, 14, 28}),
              QString("div 内 3 行纵向偏移 0/14/28（实得 %1/%2/%3）")
                  .arg(lineTops.value(0)).arg(lineTops.value(1)).arg(lineTops.value(2)));
        check(e.rowCount() == 1,
              QString("div 内容不推进正文行号（模型行数实得 %1）").arg(e.rowCount()));

        // <div rect> 的肖像之后接正文：正文必须回到行首，不能被 div 右边缘推走。
        // FL3.8「SHOW_PORTRAIT 之后紧接 SMALL_TITLE("基礎") + SHOW_BASE」就是这条：
        // 之前 基礎/体力 整条 HUD 被推到第 173 列（超出画布，右端被裁掉）。
        ConsoleBackend g;
        g.setFontSize(14);
        g.setLineHeight(14);
        g.setGridColumns(226);
        g.setGridRows(60);
        g.printTemplateBuffered(PrintTemplateCompiler::parseRuntimeMarkup(
            QStringLiteral("<div rect='7200,0,200px,200px'>"
                           "<img src='face' width='200px' height='200px'></div>")));
        g.print(QStringLiteral("体力:"));
        g.flush();
        const QVariantList withFace = g.lineBlocks(0);
        const QVariantMap face = blockOf(withFace, QStringLiteral("face"));
        const QVariantMap bodyLabel = blockOf(withFace, QStringLiteral("体力:"));
        check(face.value("col").toInt() == 144,
              QString("肖像 div 定位在第 144 列（实得 %1）").arg(face.value("col").toInt()));
        check(bodyLabel.value("col").toInt() == 0,
              QString("div 之后的正文回到第 0 列（实得 %1）").arg(bodyLabel.value("col").toInt()));    }

    qDebug() << "\n===================";
    if (g_failures == 0) {
        qDebug() << "[SUCCESS] console backend tests passed";
        return 0;
    }
    qDebug() << "[FAILURE]" << g_failures << "check(s) failed";
    return 1;
}
