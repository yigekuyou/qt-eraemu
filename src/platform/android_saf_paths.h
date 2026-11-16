#pragma once

#include <QString>
#include <QList>

struct SafDirectoryEntry {
    QString name;
    QString path;
    bool directory;
};

namespace AndroidSafPaths {
#ifdef Q_OS_ANDROID
// false requests a Qt fallback; true includes successfully listed empty directories.
bool listDirectory(const QString& path, QList<SafDirectoryEntry>& entries);
#endif
QString join(const QString& base, const QString& relative);
QString storageRoot(const QString& game);
}
