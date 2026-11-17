#include <QCoreApplication>
#include <cstdio>

#include "console_backend.h"
#include "dbus_debug.h"
#include "eraengine.h"
#include "print_template.h"
#include "era_parse_table.h"
#include "system_state_machine.h"
#include "variable_storage.h"

namespace {
int failures = 0;

void check(bool condition, const QString& message) {
    std::fprintf(stderr, "%s %s\n", condition ? "[ok]" : "[FAIL]", qPrintable(message));
    if (!condition) ++failures;
}

void missingAndEmptyValues() {
    // C# HtmlManager: value != null, including an explicitly empty value.
    ConsoleBackend console;
    console.printTemplate(PrintTemplateCompiler::parseRuntimeMarkup(QStringLiteral(
        "<button>│</button><button value='410000'>[自由]</button>"
        "<button>│</button><button value=''>empty</button>")));
    console.flush();
    const QVariantList blocks = console.screenBlocks();
    check(blocks.size() == 4, "missing/empty value fixture publishes four blocks");
    int borders = 0;
    int buttons = 0;
    int emptySegment = -1;
    int row = -1;
    int submissions = 0;
    QString submitted;
    QObject::connect(&console, &ConsoleBackend::inputSubmitted,
                     [&](qint64) { ++submissions; });
    QObject::connect(&console, &ConsoleBackend::inputSubmittedString,
                     [&](const QString& value) { ++submissions; submitted = value; });
    console.notifyInputRequested(QStringLiteral("ONEINPUTS"));
    for (const QVariant& block : blocks) {
        const QVariantMap item = block.toMap();
        if (item.value("text").toString() == QStringLiteral("│")) {
            ++borders;
            check(!item.value("isButton").toBool() && !item.value("clickable").toBool()
                      && !item.contains("btnValue"),
                  "missing value border is not registered as a button");
            console.clickAt(item.value("lineIndex").toInt(), item.value("segmentIndex").toInt());
            check(submissions == 0 && console.waitingInput(),
                  "missing value border click does not submit or end input");
        }
        if (item.value("isButton").toBool() && item.value("clickable").toBool()) {
            ++buttons;
            check(item.contains("btnValue"), "each listed button has an explicit value");
            if (item.value("text").toString() == QStringLiteral("empty")) {
                check(!item.value("isInteger").toBool() && item.value("btnValue").toString().isEmpty(),
                      "explicit empty value remains a string button");
                emptySegment = item.value("segmentIndex").toInt();
                row = item.value("lineIndex").toInt();
            }
        }
    }
    check(borders == 2 && buttons == 2 && emptySegment >= 0,
          "only the integer and explicit empty value are buttons");
    if (emptySegment >= 0) console.clickAt(row, emptySegment);
    check(submissions == 1 && submitted.isEmpty()
              && console.generationDebug().contains(QStringLiteral("inputSubmitted=1")),
          "explicit empty value click delivers the empty string");
}

void diagnosticValues() {
    EraEngine engine;
    auto* console = engine.getConsole();
    console->setGridColumns(240);
    console->printTemplate(PrintTemplateCompiler::parseRuntimeMarkup(QStringLiteral(
        "<button>│</button><button value='410000'>[自由]</button>"
        "<button value='_'><shape type='rect' param='0,0,100,100'></button>"
        "<button value='\\[TIMETABLE:3\\]'>time</button>"
        "<button value='[CHANGE_COM_OPTION:700]'>option</button>"
        "<button value='\\[MODULE_LIST_IDX:2\\]'>module</button>"
        "<button value=''>empty</button><button>│</button>")));
    console->flush();
    EraDBusDebug debug(&engine);
    QStringList expectedList;
    int buttons = 0;
    int backgrounds = 0;
    const QVariantList blocks = console->screenBlocks();
    for (int index = 0; index < blocks.size(); ++index) {
        const QVariantMap item = blocks.at(index).toMap();
        if (!item.value("isButton").toBool() || !item.value("clickable").toBool()) continue;
        ++buttons;
        const QString value = item.value("btnValue").toString();
        const int row = item.value("row").toInt();
        expectedList.append(QStringLiteral("[%1,%2]=%3")
                                .arg(item.value("lineIndex").toInt())
                                .arg(item.value("segmentIndex").toInt()).arg(value));
        check(row == 0, "integer and string diagnostic buttons share one row");
        // dumpRow has a header followed by blocks in screenBlocks order.
        const QStringList dump = debug.dumpRow(row).split(QLatin1Char('\n'));
        check(dump.value(index + 1).contains(QStringLiteral(" btn=%1 gen=").arg(value)),
              QStringLiteral("dumpRow preserves button value <%1>").arg(value));
        if (value == QStringLiteral("_")) {
            ++backgrounds;
            check(item.value("kind").toString() == QStringLiteral("shape"),
                  "script background shape remains a button with value _");
        }
    }
    check(buttons == 6 && backgrounds == 1, "diagnostic fixture contains six real buttons");
    check(debug.listButtons() == expectedList.join(QLatin1Char('\n')),
          "listButtons matches screenBlocks including explicit empty value");
}
void plainPrintsDoNotCreateButtons() {
    for (const QString& command : {QStringLiteral("PRINTPLAIN"), QStringLiteral("PRINTPLAINFORM")}) {
        for (const QString& mode : {QStringLiteral("mixed"), QStringLiteral("only"),
                                   QStringLiteral("empty"), QStringLiteral("skip")}) {
            EraEngine engine;
            engine.getSystemStateMachine()->setPacingEnabled(false);
            auto* table = engine.getParseTable();
            QStringList source{"@SYSTEM_TITLE"};
            QString expectedText;
            if (mode == "mixed") {
                source << "PRINT [4]left";
                expectedText = "[4]left";
            }
            if (mode == "empty" || mode == "skip") {
                source << "PRINT [";
                if (mode == "skip") source << "SKIPDISP 1";
                source << (command + (mode == "skip" ? " [99]hidden" : ""));
                if (mode == "skip") source << "SKIPDISP 0";
                source << "PRINT 4]joined";
                expectedText = "[4]joined";
            } else {
                source << "SETCOLOR 0x123456";
                source << (command + (command == "PRINTPLAINFORM" ? " [{8}]plain" : " [8]plain"));
                source << "RESETCOLOR";
                expectedText += "[8]plain";
                if (mode == "mixed") {
                    source << "PRINT [6]right";
                    expectedText += "[6]right";
                }
            }
            source << "PRINTL" << "INPUT" << "FLAG:1 = RESULT" << "WAIT";
            check(table->loadScript("PLAIN.ERB", table->buildScriptAst("PLAIN.ERB", source)),
                  command + "/" + mode + ": load print regression");
            table->markLoadComplete();
            engine.runSystem();
            auto* console = engine.getConsole();
            check(console->buffer().at(0).plainText() == expectedText,
                  command + "/" + mode + ": preserve literal/formatted text without implicit newline");
            QStringList values;
            QVariantMap firstButton;
            bool sawPlain = false;
            int lastButtonSegment = -1;
            for (const QVariant& block : console->lineBlocks(0)) {
                const auto item = block.toMap();
                if (item.value("isButton").toBool()) {
                    const int segment = item.value("segmentIndex").toInt();
                    if (segment != lastButtonSegment) values.append(item.value("btnValue").toString());
                    lastButtonSegment = segment;
                    if (firstButton.isEmpty()) firstButton = item;
                }
                if (item.value("text").toString() == "[8]plain") {
                    sawPlain = true;
                    check(!item.value("isButton").toBool() && !item.value("clickable").toBool()
                              && item.value("color").toString() == "#ff123456",
                          command + "/" + mode + ": plain span keeps SETCOLOR and is not a button");
                    console->clickBlock(item);
                    check(console->waitingInput() && console->inputKind() == "INPUT"
                              && engine.getVariableStorage()->getFlag(1) == 0,
                          command + "/" + mode + ": plain click cannot resume integer input");
                }
            }
            const QStringList expectedValues = mode == "mixed" ? QStringList{"4", "6"}
                : mode == "only" ? QStringList{} : QStringList{"4"};
            check(values == expectedValues && (sawPlain == (mode == "mixed" || mode == "only")),
                  command + "/" + mode + ": only ordinary PRINT text creates buttons");
            if (!firstButton.isEmpty()) {
                console->clickBlock(firstButton);
                check(engine.getVariableStorage()->getFlag(1) == 4
                          && console->waitingInput() && console->inputKind() == "WAIT",
                      command + "/" + mode + ": adjacent normal button delivers its own value");
            }
        }
    }
}
} // namespace

int main(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);
    missingAndEmptyValues();
    diagnosticValues();
    plainPrintsDoNotCreateButtons();
    return failures == 0 ? 0 : 1;
}
