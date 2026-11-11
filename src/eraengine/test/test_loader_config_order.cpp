#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QDebug>
#include <cstdio>
#include "eraengine.h"
#include "era_parse_table.h"

static bool writeFile(const QString& path, const QByteArray& bytes) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

// Exercise the public game/config loading path, including both directory scans.
// Compare against a separate, explicitly unsorted enumeration: NoSort would
// inherit QDir's default Name | IgnoreCase sorting and hide the regression.
int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    QString tempRoot = QDir::tempPath();
#ifdef Q_OS_LINUX
    // tmpfs supplies a useful non-name order even on hosts whose /tmp happens
    // to enumerate these names alphabetically. Other platforms use their temp FS.
    if (QFileInfo("/dev/shm").isWritable()) tempRoot = "/dev/shm";
#endif
    QTemporaryDir dir(QDir(tempRoot).filePath("emuera-sort-XXXXXX"));
    if (!dir.isValid()) return 2;
    bool passed = true;
    for (const QString& kind : QStringList{"files", "directories", "hash", "nested-hash"}) {
        const QString game = dir.filePath(kind);
        const QString erb = QDir(game).filePath("ERB");
        if (!QDir().mkpath(QDir(game).filePath("CSV")) || !QDir().mkpath(erb)) return 2;
        const bool files = kind == "files";
        for (const QString& stem : QStringList{"Z", "a", "m", "z"}) {
            QString relative = stem + ".ERB";
            if (!files) {
                const QString child = stem + (kind == "hash" ? "#MOD" : "");
                relative = child + (kind == "nested-hash" ? "/#MOD/X.ERB" : "/X.ERB");
                if (!QDir().mkpath(QFileInfo(QDir(erb).filePath(relative)).path())) return 2;
            }
            if (!writeFile(QDir(erb).filePath(relative), "@SORT_CONFIG_WIN\nRETURN 1\n")) return 2;
        }
        const QDir::Filters filter = files ? QDir::Files : QDir::Dirs | QDir::NoDotAndDotDot;
        const QStringList provider = QDir(erb).entryList(filter, QDir::Unsorted);
        const QStringList inherited = QDir(erb).entryList(filter, QDir::Name | QDir::IgnoreCase);
        QStringList sorted = provider;
        sorted.sort(Qt::CaseSensitive);
        // Require a fixture that catches inherited name sorting as well as the
        // engine's explicit UTF-16 sorting; never silently accept a vacuous test.
        if (provider.isEmpty() || provider.first() == inherited.first() || provider.first() == sorted.first()) {
            std::fprintf(stderr, "%s fixture needs non-name provider order: provider=[%s] name=[%s]\n",
                         qPrintable(kind), qPrintable(provider.join(",")), qPrintable(inherited.join(",")));
            return 3;
        }
        for (const auto& setting : {QByteArray("NO"), QByteArray("YES"), QByteArray("default")}) {
            const QByteArray config = setting == "default" ? QByteArray()
                : QStringLiteral("読み込み順をファイル名順にソートする:").toUtf8() + setting + '\n';
            if (!writeFile(QDir(game).filePath("emuera.config"), config)) return 2;
            EraEngine engine;
            engine.setGameDirectory(game);
            const auto* winner = engine.getParseTable()->userFunction("SORT_CONFIG_WIN");
            const QString first = setting == "NO" ? provider.first() : sorted.first();
            const QString relative = files ? first : first + (kind == "nested-hash" ? "/#MOD/X.ERB" : "/X.ERB");
            const QString expected = relative;
            const QString actual = winner ? winner->script : QString();
            std::fprintf(stderr, "%s SortWithFilename=%s provider=[%s] expected=%s actual=%s\n",
                         qPrintable(kind), setting.constData(), qPrintable(provider.join(",")),
                         qPrintable(expected), qPrintable(actual));
            if (engine.hasError() || actual != expected) passed = false;
        }
    }
    return passed ? 0 : 1;
}
