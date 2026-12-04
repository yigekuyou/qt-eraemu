#pragma once

#include <QFile>
#include <QHash>
#include <QMutex>
#include <QStringList>
#include <memory>
#include <optional>

// Read-only ZIP resource pack. The catalog is immutable after open(); snapshots
// can keep the archive alive across a game/atlas reload on another thread.
class ResourcePack {
public:
    static std::shared_ptr<const ResourcePack> open(const QString& path);
    static QString normalizePath(QString path);

    [[nodiscard]] const QString& path() const { return m_path; }
    [[nodiscard]] const QString& cachePrefix() const { return m_cachePrefix; }
    [[nodiscard]] const QStringList& csvPaths() const { return m_csvPaths; }
    [[nodiscard]] QString find(const QString& relativePath) const;
    [[nodiscard]] std::optional<QByteArray> read(const QString& relativePath) const;

private:
    struct Entry {
        QString name;
        quint64 localHeader;
        quint32 compressed;
        quint32 size;
        quint32 crc;
        quint16 method;
    };

    explicit ResourcePack(const QString& path);
    bool loadDirectory();

    const QString m_path;
    mutable QFile m_file;
    mutable QMutex m_io;
    QString m_cachePrefix;
    QStringList m_csvPaths;
    QHash<QString, Entry> m_entries;
    quint64 m_directoryOffset = 0;
};
