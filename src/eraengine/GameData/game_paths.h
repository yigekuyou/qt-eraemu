#pragma once
#include <QString>
#include <QStringList>

// SAF document IDs are opaque. Resolve existing children by enumerating their
// display names, retaining the URI returned by the provider.
namespace GamePaths {
bool isContent(const QString& path);
QString normalize(const QString& path);
QString join(const QString& base, const QString& relative);
QString storageRoot(const QString& game);
// Content URIs have no inferable parent. Explicit CSV is returned verbatim;
// local ERB paths retain sibling CSV discovery. A missing SAF source is diagnosed.
QStringList renameDirectories(const QString& erb, const QString& csv, QString* error = nullptr);
}
