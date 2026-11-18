#include <QCoreApplication>
#include <QDir>
#include <QTemporaryDir>
#include <cstdio>

#include "ast/expression_evaluator.h"
#include "ast/print_template.h"
#include "config_loader.h"
#include "console_backend.h"
#include "eraengine.h"
#include "era_parse_table.h"
#include "execution_engine.h"
#include "system_state_machine.h"
#include "variable_storage.h"

static int failures = 0;
static void check(bool ok, const char* label) {
    std::fprintf(stderr, "[%s] %s\n", ok ? "ok" : "FAIL", label);
    if (!ok) ++failures;
}

static QString evaluate(EraEngine& engine, const QString& expression) {
    // Finalized runtime tables cannot compile new source. Match the ad hoc
    // expression fixtures in test_statements: compile in a separate loading
    // table, then bind types from the engine's runtime declarations.
    EraParseTable compiler(nullptr);
    const auto ast = compiler.expressionAst(expression);
    if (ast) VariableTable::applyTypes(*ast, engine.getParseTable()->variableTable(), QString());
    check(bool(ast), "display expression parses");
    return ast ? stringText(engine.getExpressionEvaluator()->evaluate(*ast, engine.getVariableStorage()))
               : QStringLiteral("<parse error>");
}

static QString consoleText(EraEngine& engine) {
    QStringList lines;
    const auto& buffer = engine.getConsole()->buffer();
    for (int i = 0; i < buffer.count(); ++i) lines.append(buffer.at(i).plainText());
    return lines.join(QLatin1Char('\n'));
}

static void displayConfiguration() {
    QTemporaryDir temp;
    QDir().mkpath(temp.filePath("CSV"));
    QDir().mkpath(temp.filePath("ERB"));
    check(TextCodecUtil::writeFile(temp.filePath("CSV/_Replace.csv"), QStringLiteral(
        "お金の単位,円\n単位の位置,後\nBAR文字1,■\nBAR文字2,□\n時間切れ表示,終了\n"),
        TextEncoding::Utf8Bom), "write display replacement fixture");
    check(TextCodecUtil::writeFile(temp.filePath("CSV/Item.csv"), QStringLiteral("0,Potion,12\n"),
        TextEncoding::Utf8Bom), "write shop item fixture");
    check(TextCodecUtil::writeFile(temp.filePath("ERB/MAIN.ERB"), QStringLiteral(
        "@SYSTEM_TITLE\nBAR 1, 2, 4\nBARL 0, 2, 4\nITEMSALES:0 = 1\nPRINT_SHOPITEM\n"
        "TINPUTS 600, \"fallback\", 0\nWAIT\n"), TextEncoding::Utf8Bom), "write display script fixture");
    EraEngine engine;
    engine.setGameDirectory(temp.path());
    check(!engine.hasError(), "load replacement display fixture");
    check(evaluate(engine, "BARSTR(1, 2, 4)") == QStringLiteral("[■■□□]"),
          "BARSTR reads replacement characters through production configuration wiring");
    check(evaluate(engine, "MONEYLABEL") == QStringLiteral("円"), "MONEYLABEL reads replacement currency");
    check(engine.getExpressionEvaluator()->timeupLabel() == QStringLiteral("終了"),
          "timeout label reads replacement text through production configuration wiring");
    check(evaluate(engine, "MONEYSTR(1234)") == QStringLiteral("1234円"),
          "MONEYSTR reads replacement suffix position");
    check(evaluate(engine, "MONEYSTR(1234, \"N0\")") == QStringLiteral("1,234円"),
          "MONEYSTR honors optional standard number format");
    check(evaluate(engine, "MONEYSTR(12, \"00000\")") == QStringLiteral("00012円"),
          "MONEYSTR honors optional custom zero padding");
    check(evaluate(engine, "MONEYSTR(-12,)") == QStringLiteral("-12円"),
          "MONEYSTR omitted number format preserves signed decimal output");
    QList<QPair<QString, bool>> printed;
    auto connection = QObject::connect(engine.getExecutionEngine(), &ExecutionEngine::consolePrint,
        &engine, [&](const QString& text, bool newline) { printed.append({text, newline}); });
    auto cellConnection = QObject::connect(engine.getExecutionEngine(), &ExecutionEngine::consolePrintC,
        &engine, [&](const QString& text, bool) { printed.append({text, false}); });
    auto* machine = engine.getSystemStateMachine();
    machine->setPacingEnabled(false);
    std::function<void()> expire;
    machine->setTimer([&](int, std::function<void()> callback) { expire = std::move(callback); });
    engine.runSystem();
    check(!engine.hasError(), "display script executes without runtime errors");
    check(printed.size() >= 1 && printed.at(0).first == QStringLiteral("[■■□□]")
              && !printed.at(0).second, "BAR shares BARSTR replacement characters");
    check(printed.size() >= 2 && printed.at(1).first == QStringLiteral("[□□□□]")
              && printed.at(1).second, "BARL shares replacement characters and appends newline");
    check(printed.size() >= 3 && printed.at(2).first.contains(QStringLiteral("[0] Potion(12円)")),
          "PRINT_SHOPITEM reads replacement suffix position");
    QObject::disconnect(connection);
    QObject::disconnect(cellConnection);
    check(bool(expire), "replacement fixture reaches timed input");
    if (expire) expire();
    check(consoleText(engine).contains(QStringLiteral("終了")) && engine.getConsole()->inputKind() == "WAIT",
          "real timed input prints replacement timeout label before continuing");
    EraEngine live;
    live.setConfigValue(QStringLiteral("お金の単位"), "G");
    live.setConfigValue(QStringLiteral("単位の位置"), "1");
    check(evaluate(live, "MONEYSTR(12)") == "G12", "runtime config changes are read without rebuilding the evaluator");
    live.setConfigValue(QStringLiteral("お金の単位"), QStringLiteral(""));
    check(evaluate(live, "MONEYSTR(12)") == "12", "empty currency label is retained");
    live.setConfigValue(QStringLiteral("時間切れ表示"), QStringLiteral(""));
    check(live.getExpressionEvaluator()->timeupLabel().isEmpty(), "empty configured timeout label is retained");
    live.setConfigValue(QStringLiteral("BAR文字1"), "+");
    live.setConfigValue(QStringLiteral("BAR文字2"), "-");
    check(evaluate(live, "BARSTR(1, 2, 4)") == "[++--]", "BARSTR reads live configuration changes");
    check(TextCodecUtil::writeFile(temp.filePath("CSV/_fixed.config"), QStringLiteral(
        "_Replace.csvを利用する:NO\n"), TextEncoding::Utf8Bom), "disable display replacement fixture");
    engine.reload();
    check(evaluate(engine, "BARSTR(1, 2, 4)") == "[**..]" && evaluate(engine, "MONEYSTR(12)") == "$12"
              && engine.getExpressionEvaluator()->timeupLabel() == QStringLiteral("時間切れ"),
          "reload with replacement disabled restores default bar, currency and timeout text");
}

static void timedMessages() {
    struct Case { QString instruction; QString expected; bool submit; bool mouse; };
    const QList<Case> cases = {
        {"TINPUT MIN(600, 600), 7, 0", QStringLiteral("expired"), false, false},
        {"TINPUTS 600, \"fallback\", 0", QStringLiteral("expired"), false, false},
        {"TONEINPUT 600, 7, 0", QStringLiteral("expired"), false, false},
        {"TONEINPUTS 600, \"f\", 0", QStringLiteral("expired"), false, false},
        {"TINPUT 600, 7, 0, \"script message\"", "script message", false, false},
        {"TINPUTS 600, \"fallback\", , \"script message\", 1", "script message", false, true},
        {"TONEINPUTS 600, \"f\", , , 1", QStringLiteral("expired"), false, true},
        {"TINPUTS 600, \"fallback\", 0, \"\"", QStringLiteral(""), false, false},
        {"TINPUT 600, 7, 0", QString(), true, false}
    };
    for (const auto& c : cases) {
        EraEngine engine;
        engine.setConfigValue(QStringLiteral("時間切れ表示"), "expired");
        auto* machine = engine.getSystemStateMachine();
        machine->setPacingEnabled(false);
        QList<std::function<void()>> timers;
        machine->setTimer([&](int, std::function<void()> callback) { timers.append(std::move(callback)); });
        auto* table = engine.getParseTable();
        check(table->loadScript("TIMEOUT.ERB", table->buildScriptAst("TIMEOUT.ERB", {
            "@SYSTEM_TITLE", c.instruction, "WAIT"})), "load timed display script");
        table->markLoadComplete();
        engine.runSystem();
        check(!engine.hasError() && timers.size() == 1, "timed request arms one timer");
        check(engine.getConsole()->mouseInputEnabled() == c.mouse, "omitted fields preserve the fifth mouse argument");
        engine.setConfigValue(QStringLiteral("時間切れ表示"), "changed after request");
        if (c.submit) engine.provideInput(9);
        else if (!timers.isEmpty()) timers.first()();
        check(!engine.hasError() && engine.getConsole()->inputKind() == "WAIT", "timed request continues to following WAIT");
        const QString text = consoleText(engine);
        if (!c.expected.isEmpty())
            check(text.contains(c.expected), "timeout prints configured or explicit message captured for this request");
        else
            check(!text.contains("expired") && !text.contains("changed after request"),
                  "explicit empty message and manual input do not print configuration fallback");
        const QString before = consoleText(engine);
        if (!timers.isEmpty()) timers.first()();
        check(consoleText(engine) == before && engine.getConsole()->inputKind() == "WAIT",
              "stale timeout emits no duplicate message and cannot resume following WAIT");
    }
}

static void bareEvaluatorDefaults() {
    ExpressionEvaluator evaluator;
    check(evaluator.createBar(1, 2, 4) == "[**..]" && evaluator.moneyLabel() == "$"
              && evaluator.moneyFirst() && evaluator.timeupLabel() == QStringLiteral("時間切れ"),
          "unwired evaluator retains default display values");
    evaluator.setBarChars(QLatin1Char('+'), QLatin1Char('-'));
    evaluator.setMoneyLabel("coin", false);
    check(evaluator.createBar(1, 2, 4) == "[++--]" && evaluator.moneyLabel() == "coin" && !evaluator.moneyFirst(),
          "explicit setters remain valid fallbacks for hosts without config providers");
}

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    bareEvaluatorDefaults();
    displayConfiguration();
    timedMessages();
    return failures ? 1 : 0;
}
