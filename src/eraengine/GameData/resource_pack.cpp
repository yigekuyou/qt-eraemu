#include "resource_pack.h"

#include <QDir>
#include <QStringDecoder>
#include <QUuid>
#include <QtEndian>
#include <limits>
#include <zlib.h>

namespace {
constexpr quint32 EndSignature = 0x06054b50;
constexpr quint32 Zip64LocatorSignature = 0x07064b50;
constexpr quint32 Zip64EndSignature = 0x06064b50;
constexpr quint32 DirectorySignature = 0x02014b50;
constexpr quint32 LocalSignature = 0x04034b50;
constexpr quint16 Stored = 0;
constexpr quint16 Deflated = 8;
constexpr quint32 Limit16 = std::numeric_limits<quint16>::max();
constexpr quint32 Limit32 = std::numeric_limits<quint32>::max();
constexpr quint64 MaxEntryBytes = 256 * 1024 * 1024;

template<class T>
T le(const QByteArray& bytes, qsizetype offset)
{
    if (!bytes.size() || offset > bytes.size() - qsizetype(sizeof(T))) return 0;
    return qFromLittleEndian<T>(bytes.constData() + offset);
}

bool within(quint64 offset, quint64 length, quint64 end)
{
    return offset <= end && length <= end - offset;
}

QByteArray readAt(QFile& file, quint64 offset, qint64 length)
{
    return file.seek(qint64(offset)) ? file.read(length) : QByteArray();
}

struct Directory {
    quint64 count, size, offset;
};

std::optional<Directory> readDirectoryInfo(QFile& file)
{
    constexpr qint64 endSize = 22;
    const qint64 fileSize = file.size();
    const qint64 start = qMax(qint64(0), fileSize - endSize - Limit16);
    const QByteArray tail = readAt(file, start, fileSize - start);
    for (qsizetype i = tail.size() - endSize; i >= 0; --i) {
        if (le<quint32>(tail, i) != EndSignature
            || i + endSize + le<quint16>(tail, i + 20) != tail.size()) continue;
        if (le<quint32>(tail, i + 4) != 0) return {}; // No split archives.
        Directory dir{le<quint16>(tail, i + 10), le<quint32>(tail, i + 12), le<quint32>(tail, i + 16)};
        quint64 end = quint64(start + i);
        // ZIP64 writers can emit the locator even if the legacy fields fit.
        const QByteArray locator = end >= 20 ? readAt(file, end - 20, 20) : QByteArray();
        if (locator.size() == 20 && le<quint32>(locator, 0) == Zip64LocatorSignature) {
            const quint64 zip64 = le<quint64>(locator, 8);
            if (le<quint32>(locator, 4) != 0 || le<quint32>(locator, 16) != 1
                || !within(zip64, 56, end - 20)) return {};
            const QByteArray record = readAt(file, zip64, 56);
            if (record.size() != 56 || le<quint32>(record, 0) != Zip64EndSignature
                || le<quint64>(record, 4) < 44 || !within(zip64 + 12, le<quint64>(record, 4), end - 20)
                || le<quint64>(record, 16) != 0
                || le<quint64>(record, 24) != le<quint64>(record, 32)) return {};
            dir = {le<quint64>(record, 32), le<quint64>(record, 40), le<quint64>(record, 48)};
            end = zip64;
        } else if (le<quint16>(tail, i + 8) != dir.count || dir.size == Limit32 || dir.offset == Limit32) {
            return {};
        }
        if (dir.count > dir.size / 46 || !within(dir.offset, dir.size, end)) return {};
        return dir;
    }
    return {};
}

bool readZip64Extra(const QByteArray& extra, quint64& size, quint64& compressed, quint64& offset)
{
    for (qsizetype pos = 0; pos + 4 <= extra.size();) {
        const quint16 tag = le<quint16>(extra, pos);
        const qsizetype length = le<quint16>(extra, pos + 2);
        pos += 4;
        if (length > extra.size() - pos) return false;
        if (tag == 1) {
            const qsizetype end = pos + length;
            for (quint64* field : {&size, &compressed, &offset}) {
                if (*field != Limit32) continue;
                if (end - pos < 8) return false;
                *field = le<quint64>(extra, pos);
                pos += 8;
            }
            return true;
        }
        pos += length;
    }
    return false;
}
} // namespace

ResourcePack::ResourcePack(const QString& path)
    : m_path(path), m_file(path), m_cachePrefix(QStringLiteral("pak:") + QUuid::createUuid().toString() + u'/')
{
}

std::shared_ptr<const ResourcePack> ResourcePack::open(const QString& path)
{
    if (path.isEmpty()) return {};
    auto pack = std::shared_ptr<ResourcePack>(new ResourcePack(path));
    if (pack->m_file.open(QIODevice::ReadOnly) && !pack->m_file.isSequential() && pack->loadDirectory())
        return pack;
    qWarning().noquote() << "[load] Cannot read resource pack:" << path;
    return {};
}

QString ResourcePack::normalizePath(QString path)
{
    path.replace(u'\\', u'/');
    if (path.contains(u'\0') || path.contains(u':') || QDir::isAbsolutePath(path)) return {};
    path = QDir::cleanPath(path);
    if (path == u"." || path == u".." || path.startsWith(QLatin1String("../"))) return {};
    return path;
}

bool ResourcePack::loadDirectory()
{
    const auto dir = readDirectoryInfo(m_file);
    if (!dir || !m_file.seek(qint64(dir->offset))) return false;
    m_directoryOffset = dir->offset;
    const quint64 end = dir->offset + dir->size;
    for (quint64 i = 0; i < dir->count; ++i) {
        const quint64 pos = quint64(m_file.pos());
        if (!within(pos, 46, end)) return false;
        const QByteArray header = m_file.read(46);
        if (header.size() != 46 || le<quint32>(header, 0) != DirectorySignature) return false;
        const quint16 nameLength = le<quint16>(header, 28);
        const quint16 extraLength = le<quint16>(header, 30);
        const quint16 commentLength = le<quint16>(header, 32);
        if (!within(pos + 46, nameLength + extraLength + commentLength, end)) return false;
        const QByteArray rawName = m_file.read(nameLength);
        const QByteArray extra = m_file.read(extraLength);
        if (rawName.size() != nameLength || extra.size() != extraLength
            || (commentLength && !m_file.seek(m_file.pos() + commentLength))) return false;

        const quint16 flags = le<quint16>(header, 8);
        const quint16 method = le<quint16>(header, 10);
        if ((flags & 0x2041) || (method != Stored && method != Deflated)
            || le<quint16>(header, 34) != 0 || rawName.endsWith('/') || rawName.endsWith('\\')) continue;
        QStringDecoder utf8(QStringDecoder::Utf8);
        QString name = utf8(rawName);
        // Skia ZipArchive writes UTF-8. Also accept UTF-8 names without the flag.
        if (utf8.hasError()) continue;
        const bool rooted = name.startsWith(QLatin1String("resources/"), Qt::CaseInsensitive)
            || name.startsWith(QLatin1String("resources\\"), Qt::CaseInsensitive);
        if (rooted) name.remove(0, 10);
        const QString relative = normalizePath(name);
        // Archive names must never escape the virtual resource directory.
        name.replace(u'\\', u'/');
        if (relative.isEmpty() || name.split(u'/').contains(QStringLiteral(".."))
            || relative.compare(QLatin1String(".rpk-index.bin"), Qt::CaseInsensitive) == 0) continue;
        quint64 size = le<quint32>(header, 24);
        quint64 compressed = le<quint32>(header, 20);
        quint64 offset = le<quint32>(header, 42);
        if ((size == Limit32 || compressed == Limit32 || offset == Limit32)
            && !readZip64Extra(extra, size, compressed, offset)) continue;
        if (size > MaxEntryBytes || compressed > MaxEntryBytes || (method == Stored && size != compressed)
            || !within(offset, 30 + compressed, m_directoryOffset)) continue;
        const QString key = relative.toCaseFolded();
        if (!m_entries.contains(key)) {
            m_entries.insert(key, {relative, offset, quint32(compressed), quint32(size), le<quint32>(header, 16), method});
            if (relative.endsWith(QLatin1String(".csv"), Qt::CaseInsensitive)) m_csvPaths.append(relative);
        }
    }
    return true;
}

QString ResourcePack::find(const QString& relativePath) const
{
    const auto entry = m_entries.constFind(normalizePath(relativePath).toCaseFolded());
    return entry == m_entries.cend() ? QString() : entry->name;
}

std::optional<QByteArray> ResourcePack::read(const QString& relativePath) const
{
    const auto entry = m_entries.constFind(relativePath.toCaseFolded());
    if (entry == m_entries.cend()) return {};
    QByteArray data;
    {
        QMutexLocker lock(&m_io);
        const QByteArray header = readAt(m_file, entry->localHeader, 30);
        if (header.size() != 30 || le<quint32>(header, 0) != LocalSignature
            || (le<quint16>(header, 6) & 0x2041) || le<quint16>(header, 8) != entry->method) return {};
        const quint64 offset = entry->localHeader + 30 + le<quint16>(header, 26) + le<quint16>(header, 28);
        if (!within(offset, entry->compressed, m_directoryOffset)) return {};
        data = readAt(m_file, offset, entry->compressed);
        if (data.size() != entry->compressed) return {};
    }
    if (entry->method == Deflated) {
        QByteArray output(qMax(quint32(1), entry->size), Qt::Uninitialized);
        z_stream stream{};
        stream.next_in = reinterpret_cast<Bytef*>(data.data());
        stream.avail_in = uInt(data.size());
        stream.next_out = reinterpret_cast<Bytef*>(output.data());
        stream.avail_out = uInt(output.size());
        if (::inflateInit2(&stream, -MAX_WBITS) != Z_OK) return {};
        const int status = ::inflate(&stream, Z_FINISH);
        ::inflateEnd(&stream);
        if (status != Z_STREAM_END || stream.total_in != entry->compressed || stream.total_out != entry->size) return {};
        output.truncate(entry->size);
        data = std::move(output);
    }
    if (::crc32(0, reinterpret_cast<const Bytef*>(data.constData()), uInt(data.size())) != entry->crc) return {};
    return data;
}
