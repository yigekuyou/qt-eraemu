#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QTemporaryDir>
#include <QTimer>
#include <cstdio>

#include "config_loader.h"
#include "eraengine.h"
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
    bool ok = false;
    const auto connection = QObject::connect(&engine, &EraEngine::scriptsLoaded, &loop, [&](bool loaded) {
        ok = loaded;
        loop.quit();
    });
    QTimer guard;
    guard.setSingleShot(true);
    QObject::connect(&guard, &QTimer::timeout, &loop, &QEventLoop::quit);
    guard.start(10000);
    engine.loadAsync(game);
    loop.exec();
    QObject::disconnect(connection);
    return ok && !engine.hasError();
}

static void gameLoading(bool async) {
    QTemporaryDir temp;
    const QString game = temp.path();
    const QString replace = temp.filePath("cSv/_rEpLaCe.CsV");
    check(writeText(temp.filePath("cSv/_default.config"), QStringLiteral("販売アイテム数:17\n"))
              && writeText(temp.filePath("emuera.config"), QStringLiteral("販売アイテム数:42\nオートセーブを行なう:NO\n"))
              && writeText(replace, QStringLiteral("販売アイテム数,0\n"))
              && writeText(temp.filePath("eRb/MAIN.ERB"), QStringLiteral(
                  "@SYSTEM_TITLE\nBEGIN SHOP\n@SHOW_SHOP\nRETURN\n"
                  "@USERSHOP\nFLAG:0 += 1\nFLAG:1 = RESULT\nRETURN 1\n")), "write SHOP fixture");
    EraEngine engine;
    check(load(engine, game, async), async ? "asynchronous load succeeds" : "synchronous load succeeds");
    check(engine.configValue(QStringLiteral("販売アイテム数")) == "0", "game load applies replacement after main/default");
    engine.runSystem();
    auto* storage = engine.getVariableStorage();
    for (qint64 input : {0, 1, 999}) {
        const qint64 before = storage->getSystemVariable(QStringLiteral("FLAG"), 0);
        engine.provideInput(input);
        check(!engine.hasError()
                  && storage->getSystemVariable(QStringLiteral("FLAG"), 0) == before + 1
                  && storage->getSystemVariable(QStringLiteral("FLAG"), 1) == input,
              "real SHOP input reaches USERSHOP with original RESULT");
    }
    const QString fixed = temp.filePath("cSv/_fixed.config");
    check(writeText(fixed, QStringLiteral("启用_Replace.csv:NO\n")), "disable replacement via Chinese alias");
    check(load(engine, game, async) && engine.configValue(QStringLiteral("販売アイテム数")) == "42",
          "reload with replacement disabled clears previous values");
    check(writeText(fixed, QStringLiteral("_Replace.csvを利用する:YES\n")), "enable replacement via canonical key");
    check(load(engine, game, async) && engine.configValue(QStringLiteral("販売アイテム数")) == "0",
          "reload with replacement enabled restores CSV override");
    check(QFile::remove(replace), "remove replacement file");
    check(load(engine, game, async) && engine.configValue(QStringLiteral("販売アイテム数")) == "42",
          "missing replacement file falls back without stale cache");
}

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    parserAndPersistence();
    gameLoading(false);
    gameLoading(true);
    return failures ? 1 : 0;
}
