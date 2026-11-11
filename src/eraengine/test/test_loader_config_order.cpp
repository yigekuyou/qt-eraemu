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

// Exercise the public game/config loading path. This intentionally needs no
// sorting setter, so the identical probe also builds on the pre-fix revision.
int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    QTemporaryDir dir;
    if (!dir.isValid() || !QDir(dir.path()).mkpath("CSV") || !QDir(dir.path()).mkpath("ERB")) return 2;
    const QString erb = dir.filePath("ERB");
    for (const QString& name : QStringList{"Z.ERB", "a.ERB", "m.ERB", "z.ERB"})
        if (!writeFile(QDir(erb).filePath(name), "@SORT_CONFIG_WIN\nRETURN 1\n")) return 2;
    const QStringList provider = QDir(erb).entryList(QDir::Files, QDir::NoSort);
    QStringList sorted = provider;
    sorted.sort(Qt::CaseSensitive);
    // An alphabetical provider cannot distinguish the two contracts. Fail with
    // diagnostics rather than silently claiming to have reproduced a defect.
    if (provider.isEmpty() || provider.first() == sorted.first()) {
        std::fprintf(stderr, "fixture needs nonalphabetical provider enumeration: %s\n", qPrintable(provider.join(",")));
        return 3;
    }
    for (const auto& setting : {QByteArray("NO"), QByteArray("YES")}) {
        const QByteArray config = QStringLiteral("読み込み順をファイル名順にソートする:").toUtf8() + setting + '\n';
        if (!writeFile(dir.filePath("emuera.config"), config)) return 2;
        EraEngine engine;
        engine.setGameDirectory(dir.path());
        const auto* winner = engine.getParseTable()->userFunction("SORT_CONFIG_WIN");
        const QString expected = setting == "NO" ? provider.first() : sorted.first();
        const QString actual = winner ? QFileInfo(winner->script).fileName() : QString();
        std::fprintf(stderr, "SortWithFilename=%s provider=[%s] expected=%s actual=%s\n",
                     setting.constData(), qPrintable(provider.join(",")), qPrintable(expected), qPrintable(actual));
        if (engine.hasError() || actual != expected) return 1;
    }
    return 0;
}
