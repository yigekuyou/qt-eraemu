#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QStringList>
#include <QTemporaryDir>
#include <QTimer>
#include <cstdio>

#include "config_loader.h"
#include "era_parse_table.h"
#include "execution_engine.h"
#include "eraengine.h"
#include "system_state_machine.h"
#include "variable_storage.h"

static int failures = 0;
static void check(bool ok, const char* label) {
    std::fprintf(stderr, "[%s] %s\n", ok ? "ok" : "FAIL", label);
    if (!ok) ++failures;
}
static bool writeText(const QString& path, const QString& text) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    return TextCodecUtil::writeFile(path, text, TextEncoding::Utf8Bom);
}
static QByteArray bytes(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

static void parserAndPersistence() {
    QTemporaryDir temp;
    const QString replace = temp.filePath("_rEpLaCe.CsV");
    const QString main = temp.filePath("emuera.config");
    const QString fixed = temp.filePath("_fixed.config");
    check(writeText(main, QStringLiteral("販売アイテム数:42\nフォントサイズ:21\n")), "write ordinary config");
    check(writeText(replace, QStringLiteral(
        " ; comment\r\n販売アイテム数, 0\r\n"
        "お金の単位: gold,coin:unit\nシステムメニュー0, \"quoted\"\n"
        "COM_ABLE初期値:0\n単位の位置,後\nPBANDの初期値, 9223372036854775807\n"
        "RELATIONの初期値,-7\nBAR文字1,■\n"
        "販売アイテム数,invalid\nBAR文字1,too long\n"
        "フォントサイズ,99\n未知の設定,1\n_Replace.csvを利用する,NO\n"
        "missing delimiter\n時間切れ表示,\n")), "write BOM/CRLF replacement config");
    const QByteArray original = bytes(replace);
    ConfigLoader loader;
    check(loader.loadConfigFile(main), "load main config");
    check(loader.loadReplaceFile(temp.filePath("_Replace.csv")), "load mixed-case replacement path");
    check(loader.getInt(QStringLiteral("販売アイテム数"), 100) == 0,
          "replacement overrides main and invalid later number preserves valid value");
    qint64 number = 0;
    check(loader.integerConfigValueInErb(QStringLiteral("販売アイテム数"), number) && number == 0,
          "GETCONFIG integer cache sees replacement");
    check(loader.integerConfigValueInErb(QStringLiteral("PBANDの初期値"), number)
              && number == Q_INT64_C(9223372036854775807), "Int64 value is not narrowed");
    check(loader.getInt(QStringLiteral("RELATIONの初期値")) == -7, "signed integer replacement");
    check(loader.configText(QStringLiteral("お金の単位")) == QStringLiteral("gold,coin:unit"),
          "value keeps subsequent comma and colon");
    check(loader.configText(QStringLiteral("システムメニュー0")) == QStringLiteral("\"quoted\""),
          "replacement strings retain literal quotes");
    check(loader.configText(QStringLiteral("BAR文字1")) == QStringLiteral("■"),
          "invalid multi-character value preserves previous character");
    check(!loader.getBool(QStringLiteral("単位の位置"), true), "Japanese currency position is parsed");
    check(loader.getInt(QStringLiteral("フォントサイズ")) == 21
              && !loader.hasConfig(QStringLiteral("未知の設定"))
              && !loader.hasConfig(QStringLiteral("_Replace.csvを利用する")),
          "replacement whitelist rejects ordinary config keys and unknown keys");
    check(loader.configInt(QStringLiteral("表示するセーブデータ数")) == 20,
          "omitted keys retain built-in defaults");
    check(writeText(fixed, QStringLiteral("販売アイテム数:9\n")) && loader.loadConfigFile(fixed),
          "load fixed declaration");
    check(loader.getInt(QStringLiteral("販売アイテム数")) == 9, "fixed declaration remains locked");
    loader.setConfig(QStringLiteral("フォントサイズ"), "23");
    check(loader.saveAll() == 2 && bytes(replace) == original,
          "saving ordinary settings leaves replacement file byte-for-byte intact");
    loader.clearFiles();
    check(!loader.hasConfig(QStringLiteral("販売アイテム数"))
              && loader.configInt(QStringLiteral("販売アイテム数")) == 100,
          "clearFiles discards replacement values and converted caches");
    if (TextCodecUtil::canEncode(TextEncoding::ShiftJis)) {
        check(TextCodecUtil::writeFile(replace, QStringLiteral("販売アイテム数,3\n"), TextEncoding::ShiftJis),
              "write Shift-JIS replacement");
        loader.setReadEncoding(TextEncoding::ShiftJis);
        check(loader.loadReplaceFile(replace) && loader.configInt(QStringLiteral("販売アイテム数")) == 3,
              "replacement honors configured text encoding");
    }
}

static bool load(EraEngine& engine, const QString& game, bool async) {
    if (!async) {
        if (engine.getGameDirectory() == game) engine.reload();
        else engine.setGameDirectory(game);
        return !engine.hasError();
    }
    QEventLoop loop;
    bool completed = false;
    bool ok = false;
    const auto connection = QObject::connect(&engine, &EraEngine::scriptsLoaded, &loop, [&](bool loaded) {
        completed = true;
        ok = loaded;
        loop.quit();
    });
    QTimer guard;
    guard.setSingleShot(true);
    QObject::connect(&guard, &QTimer::timeout, &loop, &QEventLoop::quit);
    guard.start(10000);
    if (engine.getGameDirectory() == game) engine.reloadAsync();
    else engine.loadAsync(game);
    if (!completed) loop.exec();
    QObject::disconnect(connection);
    return completed && ok && !engine.hasError();
}

// Check the values after production loading, not by injecting ConfigLoader into storage.
static void replacementState(EraEngine& engine, bool enabled) {
    auto* storage = engine.getVariableStorage();
    check(storage->variableConfig().getSize1D("EXPLV") == 1001
              && storage->getExplv(1000) == (enabled ? 73 : 0)
              && storage->getExplv(1) == (enabled ? 0 : 1)
              && storage->getPband(0) == (enabled ? 9 : 4)
              && storage->getPalamlv(1) == (enabled ? 91 : 100)
              && storage->getPalamlv(2) == (enabled ? 0 : 500),
          "replacement defaults are applied after VariableSize, or restored on reload");
    check(engine.property("titleMenu0").toString() == (enabled ? QStringLiteral("New game") : QStringLiteral("最初からはじめる"))
              && engine.property("titleMenu1").toString() == (enabled ? QStringLiteral("Continue") : QStringLiteral("ロードしてはじめる"))
              && engine.property("loadingMessage").toString() == (enabled ? "Loading fixture" : "Now Loading...")
              && engine.property("drawLineText").toString() == (enabled ? "+-" : "-"),
          "QML display properties read replacement text or C# defaults after reload");
}

static void gameLoading(bool async) {
    QTemporaryDir temp;
    const QString game = temp.path();
    const QString replace = temp.filePath("cSv/_rEpLaCe.CsV");
    // EXPLV:1000 is beyond the built-in capacity: injecting before VariableSize loses it.
    const QString replacements = QStringLiteral(
        "販売アイテム数,0\nPBANDの初期値,9\nPALAMLVの初期値,0/91\n"
        "RELATIONの初期値,-17\n汚れの初期値,8/9\n"
        "システムメニュー0,New game\nシステムメニュー1,Continue\n"
        "起動時簡略表示,Loading fixture\nDRAWLINE文字,+-\nEXPLVの初期値,")
        + QStringLiteral("0/").repeated(1000) + QStringLiteral("73\n");
    check(writeText(temp.filePath("cSv/_default.config"), QStringLiteral("販売アイテム数:17\n"))
              && writeText(temp.filePath("emuera.config"), QStringLiteral("販売アイテム数:42\nオートセーブを行なう:NO\n"))
              && writeText(replace, replacements)
              && writeText(temp.filePath("cSv/VariableSize.csv"), QStringLiteral(
                  "EXPLV,1001\nPALAMLV,3\nPBAND,2\nSTAIN,3\nRELATION,4\n"))
              && writeText(temp.filePath("cSv/Chara7.csv"), QStringLiteral("NO,7\nNAME,Seven\nRELATION,1,0\n"))
              && writeText(temp.filePath("eRb/MAIN.ERB"), QStringLiteral(
                  "@SYSTEM_TITLE\nRESETDATA\nADDCHARA 7\nDRAWLINE\nBEGIN SHOP\n@SHOW_SHOP\nRETURN\n"
                  "@USERSHOP\nDRAWLINE\nFLAG:0 += 1\nFLAG:1 = RESULT\nRETURN 1\n")), "write replacement/SHOP fixture");
    EraEngine engine;
    engine.getSystemStateMachine()->setPacingEnabled(false);
    int displayNotifications = 0;
    QObject::connect(&engine, &EraEngine::replacementDisplayChanged, &engine,
                     [&] { ++displayNotifications; });
    QStringList printedLines;
    QObject::connect(engine.getExecutionEngine(), &ExecutionEngine::consolePrint, &engine,
                     [&](const QString& text, bool newline) { if (newline) printedLines.append(text); });
    const bool loaded = load(engine, game, async);
    check(loaded, async ? "asynchronous load succeeds" : "synchronous load succeeds");
    if (!loaded) return;
    check(displayNotifications > 0, "loading replacement display values notifies QML");
    check(engine.configValue(QStringLiteral("販売アイテム数")) == "0", "game load applies replacement after main/default");
    replacementState(engine, true);
    auto* storage = engine.getVariableStorage();
    storage->addChara(7);
    check(storage->getCharaInt("RELATION", 0, 0) == -17
              && storage->getCharaInt("RELATION", 0, 1) == 0,
          "loaded replacement defaults reach ADDCHARA while preserving CSV explicit zero");
    storage->setPband(0, 123);
    storage->setExplv(1000, 123);
    storage->setPalamlv(1, 123);
    engine.getExecutionEngine()->setMaxLineUnits(5);
    engine.runSystem();
    replacementState(engine, true);
    check(storage->charaNum() == 1 && storage->getCharaInt("RELATION", 0, 0) == -17
              && storage->getCharaInt("RELATION", 0, 1) == 0,
          "real RESETDATA and ADDCHARA restore loaded defaults and retain CSV templates");
    storage->resetStain(0);
    check(storage->getCharaInt("STAIN", 0, 0) == 8 && storage->getCharaInt("STAIN", 0, 2) == 0,
          "loaded STAIN replacement reaches character reset");
    check(printedLines.contains("+-+-+"), "real DRAWLINE repeats and clips loaded replacement text");
    for (qint64 input : {0, 1, 999}) {
        const qint64 before = storage->getSystemVariable(QStringLiteral("FLAG"), 0);
        engine.provideInput(input);
        check(!engine.hasError()
                  && storage->getSystemVariable(QStringLiteral("FLAG"), 0) == before + 1
                  && storage->getSystemVariable(QStringLiteral("FLAG"), 1) == input,
              "real SHOP input reaches USERSHOP with original RESULT");
    }

    const QString fixed = temp.filePath("cSv/_fixed.config");
    const auto reloadAndCheck = [&](bool enabled) {
        const int before = displayNotifications;
        const bool ok = load(engine, game, async);
        check(ok, "replacement fixture reload succeeds");
        if (!ok) return;
        check(displayNotifications > before, "reload publishes replacement display changes");
        check(storage->charaNum() == 0, "reload clears runtime character list");
        replacementState(engine, enabled);
        check(engine.configValue(QStringLiteral("販売アイテム数")) == (enabled ? "0" : "42"),
              "reload applies replacement gating without stale config cache");
        printedLines.clear();
        engine.getExecutionEngine()->setMaxLineUnits(5);
        engine.runSystem();
        storage->resetStain(0);
        check(!engine.hasError() && printedLines.contains(enabled ? "+-+-+" : "-----")
                  && storage->getCharaInt("RELATION", 0, 0) == (enabled ? -17 : 0)
                  && storage->getCharaInt("RELATION", 0, 1) == 0
                  && storage->getCharaInt("STAIN", 0, 0) == (enabled ? 8 : 0)
                  && storage->getCharaInt("STAIN", 0, 2) == (enabled ? 0 : 2),
              "real DRAWLINE and character defaults follow the reloaded replacement state");
    };
    check(writeText(fixed, QStringLiteral("启用_Replace.csv:NO\n")), "disable replacement via Chinese alias");
    reloadAndCheck(false);
    // Exercise live edits with replacement disabled, so file precedence does not mask them.
    struct DisplayChange { const char* key; const char* property; const char* value; };
    for (const auto& change : {DisplayChange{"システムメニュー0", "titleMenu0", "Live new"},
                              DisplayChange{"システムメニュー1", "titleMenu1", "Live load"},
                              DisplayChange{"起動時簡略表示", "loadingMessage", "Live loading"},
                              DisplayChange{"DRAWLINE文字", "drawLineText", "="}}) {
        const int before = displayNotifications;
        check(engine.setConfigValue(QString::fromUtf8(change.key), QString::fromUtf8(change.value))
                  && displayNotifications > before
                  && engine.property(change.property).toString() == QString::fromUtf8(change.value),
              "setConfigValue updates each display property and emits its notification");
    }
    printedLines.clear();
    engine.provideInput(999);
    check(!engine.hasError() && printedLines.contains("====="), "real DRAWLINE reads live configuration updates");

    check(writeText(fixed, QStringLiteral("_Replace.csvを利用する:YES\n")), "enable replacement via canonical key");
    reloadAndCheck(true);
    check(QFile::remove(replace), "remove replacement file");
    reloadAndCheck(false);
}

static void directoryConfiguration() {
    EraEngine engine;
    check(engine.configValue("DirectoryLoadMode") == "ShallowFirst", "directory mode defaults to ShallowFirst");
    for (const QString& mode : {QStringLiteral("DeepFirst"), QStringLiteral("ShallowFirst"), QStringLiteral("Configured")})
        check(engine.setConfigValue("DirectoryLoadMode", mode) && engine.configValue("DirectoryLoadMode") == mode,
              "setConfigValue accepts each directory mode");
    for (const QString& invalid : {QString(), QStringLiteral("deepfirst"), QStringLiteral("Unknown")})
        check(!engine.setConfigValue("DirectoryLoadMode", invalid) && engine.configValue("DirectoryLoadMode") == "Configured",
              "setConfigValue rejects invalid directory mode without changing current value");
}

static void directoryLoading(bool async) {
    QTemporaryDir temp;
    check(writeText(temp.filePath("ERB/MAIN.ERB"), QStringLiteral(
                  "@SYSTEM_TITLE\nCALL ORDER_WIN\nWAIT\n@ORDER_WIN\nFLAG:10 = 11\nRETURN\n"))
              && writeText(temp.filePath("ERB/child/WIN.ERB"), QStringLiteral(
                  "@ORDER_WIN\nFLAG:10 = 22\nRETURN\n@CHILD_ONLY\nRETURN\n"))
              && writeText(temp.filePath("CSV/Abl.csv"), QStringLiteral("0,Root\n"))
              && writeText(temp.filePath("CSV/child/Abl.csv"), QStringLiteral("0,Child\n"))
              && writeText(temp.filePath("CSV/Item.csv"), QStringLiteral("0,RootPotion,10\n"))
              && writeText(temp.filePath("CSV/child/Item.csv"), QStringLiteral("0,ChildPotion,99\n"))
              && writeText(temp.filePath("CSV/child/Talent.csv"), QStringLiteral("0,ChildOnly\n"))
              && writeText(temp.filePath("CSV/CharaSame.csv"), QStringLiteral("NO,7\nNAME,Root\nABL,0,7\n"))
              && writeText(temp.filePath("CSV/child/CharaSame.csv"), QStringLiteral("NO,7\nNAME,Child\nBASE,1,9\n"))
              && writeText(temp.filePath("CSV/child/CharaOnly.csv"), QStringLiteral("NO,8\nNAME,ChildOnly\n")),
          "write public directory-mode fixture");
    // One root/child conflict covers production config propagation. The direct loader
    // tests own detailed ordering, priority-directory and parallel-parse matrices.
    struct Case { const char* mode; bool recursive; };
    const Case cases[] = {{"DeepFirst", true}, {"ShallowFirst", true}, {"Configured", false},
                          {"Configured", true}, {"DeepFirst", false}, {"", false}};
    EraEngine engine;
    engine.getSystemStateMachine()->setPacingEnabled(false);
    for (const auto& c : cases) {
        const QString mode = QString::fromLatin1(c.mode);
        const bool deep = mode == "DeepFirst";
        const bool erbRecursive = mode != "Configured" || c.recursive;
        const QString context = QStringLiteral("%1 %2 SearchSubdir=%3")
            .arg(async ? "async" : "sync", mode.isEmpty() ? "default ShallowFirst" : mode).arg(c.recursive);
        const QString config = QStringLiteral("TextEncoding:UTF-8\nサブディレクトリを検索する:%1\n")
            .arg(c.recursive ? "YES" : "NO")
            + (mode.isEmpty() ? QString() : QStringLiteral("DirectoryLoadMode:%1\n").arg(mode));
        check(writeText(temp.filePath("emuera.config"), config), "write directory-mode config");
        const bool loaded = load(engine, temp.path(), async);
        check(loaded, qPrintable(context + ": public loading succeeds"));
        if (!loaded) continue;
        check(engine.configValue("DirectoryLoadMode") == (mode.isEmpty() ? "ShallowFirst" : mode),
              qPrintable(context + ": effective mode comes from current config/default"));
        const auto* table = engine.getParseTable();
        const auto* winner = table->userFunction("ORDER_WIN");
        check(winner && winner->script == (deep ? "child/WIN.ERB" : "MAIN.ERB")
                  && table->labelIndex().value("ORDER_WIN").size() == (erbRecursive ? 2 : 1)
                  && table->hasLabel("CHILD_ONLY") == erbRecursive,
              qPrintable(context + ": first function wins; legacy modes recurse and Configured obeys switch"));
        auto* storage = engine.getVariableStorage();
        const QString csvWinner = deep && c.recursive ? "Child" : "Root";
        check(storage->getGlobalStr1DInCurrentFrame("ABLNAME", 0) == csvWinner
                  && storage->getGlobalStr1DInCurrentFrame("TALENTNAME", 0)
                     == (c.recursive ? "ChildOnly" : "")
                  && storage->existCsv(8) == c.recursive,
              qPrintable(context + ": CSV names use mode order but all CSV recursion obeys switch"));
        check(storage->getGlobalStr1DInCurrentFrame("ITEMNAME", 0) == (deep && c.recursive ? "ChildPotion" : "RootPotion")
                  && storage->getSystemVariable("ITEMPRICE", 0) == (deep && c.recursive ? 99 : 10),
              qPrintable(context + ": item names and prices come from the same selected file"));
        check(storage->csvCharaStr("NAME", 7, 0) == csvWinner
                  && storage->csvCharaInt("ABL", 7, 0) == (csvWinner == "Root" ? 7 : 0)
                  && storage->csvCharaInt("BASE", 7, 1) == (csvWinner == "Child" ? 9 : 0),
              qPrintable(context + ": duplicate NO keeps first whole template without merging losing fields"));
        storage->addChara(7);
        check(storage->getCharaStr("NAME", 0, 0) == csvWinner,
              qPrintable(context + ": ADDCHARA uses selected CSV snapshot"));
        engine.runSystem();
        check(!engine.hasError() && storage->getSystemVariable("FLAG", 10) == (deep ? 22 : 11),
              qPrintable(context + ": real CALL executes the first loaded root/child function"));
    }
}

static void invalidDimensions(bool async) {
    QTemporaryDir temp;
    check(writeText(temp.filePath("ERB/MAIN.ERB"), "@SYSTEM_TITLE\nWAIT\n")
              && writeText(temp.filePath("CSV/VariableSize.csv"),
                           "CFLAG,5000\nCDFLAG,100,200\nCDFLAGNAME1,100\n"),
          "write inconsistent CDFLAG dimensions");
    EraEngine engine;
    bool signalled = false;
    bool result = true;
    QObject::connect(&engine, &EraEngine::scriptsLoaded, &engine,
                     [&](bool ok) { signalled = true; result = ok; });
    check(!load(engine, temp.path(), async) && engine.hasError() && signalled && !result,
          "invalid CDFLAG dimensions fail the public load and set the engine error");
    check(!engine.getParseTable()->hasLabel("SYSTEM_TITLE"),
          "dimension failure prevents starting ERB parsing");
    check(writeText(temp.filePath("CSV/VariableSize.csv"),
                    "CFLAG,5000\nCDFLAG,100,200\nCDFLAGNAME1,100\nCDFLAGNAME2,200\n"),
          "correct CDFLAG dimensions");
    check(load(engine, temp.path(), async) && !engine.hasError()
              && engine.getVariableStorage()->variableConfig().getSize1D("CFLAG") == 5000,
          "corrected dimensions reload successfully and clear the previous failure");
}

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    parserAndPersistence();
    directoryConfiguration();
    gameLoading(false);
    gameLoading(true);
    directoryLoading(false);
    directoryLoading(true);
    invalidDimensions(false);
    invalidDimensions(true);
    return failures ? 1 : 0;
}
