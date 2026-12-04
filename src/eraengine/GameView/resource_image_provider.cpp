#include "../GameData/game_paths.h"
#include "../GameData/file_system_io.h"
#include <functional>
#include <algorithm>
/*
 * emuera —— Emuera（ERB 脚本引擎）的 Qt6 + QML/C++ 移植
 * Copyright (C) 2026  yigekuyou
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */
#include "resource_image_provider.h"
#include "image_operation_queue.h"

#include "graphics_store.h"
#include "eraengine_log.h"
#include "../GameData/resource_pack.h"
#include "../Content/encoding/text_encoding.h"
#include <QBuffer>
#include <QDir>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QSet>
#include <climits>
#include <QSize>
#include <QStringList>
#include <QUrl>
#include <QUrlQuery>
#include <cmath>
#include <QFile>
#include <QCache>
#include <QElapsedTimer>
#include <QLibrary>
#include <QMutex>
#include <atomic>
#include <QPointer>
#include <memory>
#include <QCoreApplication>

QString ResourceImageProvider::s_root;
QHash<QString, ResourceImageProvider::Sprite> ResourceImageProvider::s_atlas;
QHash<QString, ResourceImageProvider::PinnedImage> ResourceImageProvider::s_pinnedImages;
quint64 ResourceImageProvider::s_atlasGeneration = 0;
QString ResourceImageProvider::s_atlasRoot;
QString ResourceImageProvider::s_resourcesDir;

// ---- 解码/裁切缓存 ---------------------------------------------------------
// 以前 loadImageFile 是「每次调用都 QImage::load(path)」，于是**每一次**
// GDRAWSPRITE / SPRITEWIDTH / QML <img> 都会把整张图集 PNG 从磁盘重新解码，
// 再 copy 出子矩形。eraTW 的立绘/地图合成一屏要做几十~上百次，实测
// 「外出」那段（FIELD.ERB 画地图）就花了 ~470ms，全部耗在重复解码上。
//
// Emuera 的语义本来就是常驻内存：AppContents.LoadContents 一次性把所有
// resources 解码进 imageDictionary（每个 sprite 各自持有一个 Bitmap）。
// 这里改成「用过才缓存 + 上限」，效果等价而峰值更小。
namespace {
std::atomic<bool> threadedRendering = false;
QPointer<FileSystem> sharedFileSystem;
std::shared_ptr<const ResourcePack> currentPack;
bool forcePack = false;

std::shared_ptr<const ResourcePack> openResourcePack(FileSystem& fileSystem, const QString& root) {
    const QString path = fileSystem.resolveRelativePath(root, QStringLiteral("resources.pak"));
    return fileSystem.treeDirectory(path) ? nullptr : ResourcePack::open(path);
}

ResourceImageFile packedFile(const std::shared_ptr<const ResourcePack>& pack, const QString& name) {
    if (pack) {
        if (const QString path = pack->find(name); !path.isEmpty()) return {path, pack};
    }
    return {};
}

// QML samples published metadata while the interpreter updates resources.
QRecursiveMutex& resourceMutex() {
    static QRecursiveMutex mutex;
    return mutex;
}

// Pixel decoding can take much longer than metadata lookup or publication.
// Code holding this lock must not acquire resourceMutex().
QRecursiveMutex& decodeMutex() {
    static QRecursiveMutex mutex;
    return mutex;
}

FileSystem& resourceFileSystem(const QString& root) {
    if (sharedFileSystem && (root.isEmpty() || root == sharedFileSystem->getRootDir()
        || (!GamePaths::isContent(root)
            && root == QDir(sharedFileSystem->getRootDir()).absolutePath())))
        return *sharedFileSystem;

    // Tests and standalone providers have no EraEngine to supply the tree.
    static std::unique_ptr<FileSystem> owned;
    if (!owned) owned = std::make_unique<FileSystem>();
    if (owned->getRootDir() != root) owned->setRootDir(root);
    return *owned;
}

constexpr int kDecodedCacheBytes = 256 * 1024 * 1024;   // 解码后的文件缓存上限
constexpr int kAnimationCacheBytes = 128 * 1024 * 1024;
constexpr int kSpriteCacheBytes  = 128 * 1024 * 1024;   // 裁切后的精灵缓存上限

// Ordinary and retained entries share one byte budget. Each tier is LRU;
// ordinary insertions can only displace ordinary entries.
template<class Key, class Value>
class ImageCache {
    struct Entry {
        Value value;
        qsizetype cost;
    };
    QCache<Key, Entry> m_ordinary;
    QCache<Key, Entry> m_retained;

    void rebalance() {
        m_ordinary.setMaxCost(m_retained.maxCost() - m_retained.totalCost());
    }

public:
    explicit ImageCache(qsizetype capacity) : m_ordinary(capacity), m_retained(capacity) {}

    const Value* object(const Key& key, bool retain = false) {
        if (const auto* entry = m_retained.object(key)) return &entry->value;
        if (!retain) {
            const auto* entry = m_ordinary.object(key);
            return entry ? &entry->value : nullptr;
        }
        if (auto* entry = m_ordinary.take(key)) {
            m_retained.insert(key, entry, entry->cost);
            rebalance();
            return &entry->value;
        }
        return nullptr;
    }

    void remove(const Key& key) {
        m_ordinary.remove(key);
        if (m_retained.remove(key)) rebalance();
    }

    void insert(const Key& key, Value value, qsizetype cost, bool retain = false) {
        remove(key);
        if (retain) {
            m_retained.insert(key, new Entry{std::move(value), cost}, cost);
            rebalance();
        } else {
            m_ordinary.insert(key, new Entry{std::move(value), cost}, cost);
        }
    }

    void clearRetained() {
        m_retained.clear();
        rebalance();
    }

    void clear() {
        m_ordinary.clear();
        clearRetained();
    }
};

// Captured under resourceMutex, then checked under decodeMutex. Clear takes
// both locks so an in-flight QML request cannot restore cleared retention.
quint64 staticRetentionEpoch = 1;

ImageCache<QString, QImage>& decodedCache() {
    static ImageCache<QString, QImage> cache(kDecodedCacheBytes);
    return cache;
}
struct CropKey {
    QString path;
    QRect rect;
    bool operator==(const CropKey&) const = default;
    friend size_t qHash(const CropKey& key, size_t seed) noexcept {
        return qHashMulti(seed, key.path, key.rect.x(), key.rect.y(), key.rect.width(), key.rect.height());
    }
};
ImageCache<CropKey, QImage>& spriteCache() {
    static ImageCache<CropKey, QImage> cache(kSpriteCacheBytes);
    return cache;
}

using FileAnimationPtr = std::shared_ptr<const FileSpriteAnimation>;
ImageCache<QString, FileAnimationPtr>& fileAnimations() {
    static ImageCache<QString, FileAnimationPtr> cache(kAnimationCacheBytes);
    return cache;
}
QHash<QString, QElapsedTimer>& animationClocks() {
    static QHash<QString, QElapsedTimer> clocks;
    return clocks;
}
QSet<QString>& activeAnimations() {
    static QSet<QString> names;
    return names;
}

// Account for up to one maximum-sized G canvas (8192² ARGB32) or multiple
// smaller sprites. Full-canvas QImages share their buffer with GraphicsStore.
constexpr qsizetype kRuntimeCacheBytes = 256 * 1024 * 1024;
ImageCache<QString, QImage>& runtimePixels() {
    static ImageCache<QString, QImage> cache(kRuntimeCacheBytes);
    return cache;
}
QCache<QString, QSize>& imageSizes() {
    static QCache<QString, QSize> cache(4096);
    return cache;
}
} // namespace

QString ResourceImageFile::displayPath() const {
    return pack ? pack->path() + QStringLiteral("!/") + path : path;
}

QString ResourceImageFile::cacheKey() const {
    return pack ? pack->cachePrefix() + path : path;
}

ResourceImageProvider::ResourceImageProvider()
    : QQuickImageProvider(QQuickImageProvider::Image)
{
}

void ResourceImageProvider::setThreadedRendering(bool enabled) {
    threadedRendering.store(enabled, std::memory_order_release);
}

void ResourceImageProvider::setFileSystem(FileSystem* fileSystem) {
    QMutexLocker lock(&resourceMutex());
    sharedFileSystem = fileSystem;
}

void ResourceImageProvider::setRoot(const QString& dir) {
    imageops::complete();
    QMutexLocker lock(&resourceMutex());
    const QString normalized = dir.isEmpty() ? QString() : (GamePaths::isContent(dir) ? dir : QDir(dir).absolutePath());

    s_root = normalized;
    reloadAtlas();
}

void ResourceImageProvider::clearAtlas() {
    QMutexLocker lock(&resourceMutex());
    for (auto clock = animationClocks().cbegin(); clock != animationClocks().cend(); ++clock) {
        auto it = s_pinnedImages.find(clock.key());
        if (it != s_pinnedImages.end() && it->file.generation == s_atlasGeneration)
            it->file.stoppedAt = clock->elapsed();
    }
    ++s_atlasGeneration;
    animationClocks().clear();
    activeAnimations().clear();
    imageSizes().clear();
    s_atlas.clear();
    QMutexLocker decodeLock(&decodeMutex());
    ++staticRetentionEpoch;
    decodedCache().clear();
    spriteCache().clear();
    fileAnimations().clear();
}

int ResourceImageProvider::staticSpriteCount() {
    QMutexLocker lock(&resourceMutex());
    return s_atlas.size();
}

void ResourceImageProvider::reloadAtlas() {
    QMutexLocker lock(&resourceMutex());
    const QString base = s_root;
    clearAtlas();
    s_atlasRoot = base;
    s_resourcesDir.clear();
    currentPack.reset();
    forcePack = qEnvironmentVariableIntValue("ERATW_FORCE_PAK") == 1;
    if (base.isEmpty()) return;
    FileSystem& fileSystem = resourceFileSystem(base);
    // Explicit reload refreshes the standalone snapshot. A supplied engine tree
    // remains authoritative and is never rescanned by the image provider.
    if (&fileSystem != sharedFileSystem.data()) fileSystem.setRootDir(base);
    currentPack = openResourcePack(fileSystem, base);
    const QString resources = fileSystem.resolveRelativePath(base, QStringLiteral("resources"));
    const DirNode* resourceTree = fileSystem.treeDirectory(resources);
    if (!resourceTree && !currentPack) return;
    if (resourceTree) s_resourcesDir = resourceTree->path;
    struct CsvFile {
        ResourceImageFile file;
        QString relativePath;
        QString diskDirectory;
    };
    QList<CsvFile> csvFiles;
    QSet<QString> looseCsvPaths;
    const auto collect = [&](const auto& self, const DirNode& dir, const QString& prefix) -> void {
        for (const auto& child : dir.subdirs) self(self, child, prefix + child.name + u'/');
        for (const auto& file : dir.files) {
            if (!file.name.endsWith(QLatin1String(".csv"), Qt::CaseInsensitive)) continue;
            const QString relative = prefix + file.name;
            if (forcePack && currentPack && !currentPack->find(relative).isEmpty()) continue;
            looseCsvPaths.insert(relative.toCaseFolded());
            csvFiles.append({{file.path, {}}, relative, dir.path});
        }
    };
    if (resourceTree) collect(collect, *resourceTree, {});
    if (currentPack) {
        for (const QString& relative : currentPack->csvPaths()) {
            if (!looseCsvPaths.contains(relative.toCaseFolded()))
                csvFiles.append({{relative, currentPack}, relative, {}});
        }
    }
    // Match the loose tree's lexical depth-first order, even when CSVs from
    // both sources are present. Each '/' terminates a directory name.
    std::sort(csvFiles.begin(), csvFiles.end(), [](const CsvFile& a, const CsvFile& b) {
        return std::lexicographical_compare(a.relativePath.cbegin(), a.relativePath.cend(),
            b.relativePath.cbegin(), b.relativePath.cend(), [](QChar lhs, QChar rhs) {
                if (lhs == u'/' || rhs == u'/') return lhs == u'/' && rhs != u'/';
                return lhs < rhs;
            });
    });
    // 缺失源文件的条目按 C# 口径跳过；逐条日志在大型游戏里会是万行级噪音
    // （eraTW 的清单引用了一万多个未随包发布的 webp），所以逐条走 era.trace，
    // 默认可见的只留一条带「首个」定位的汇总。
    int missingSourceEntries = 0;
    QString firstMissingSource;
    for (const auto& csv : csvFiles) {
        // 与引擎的 CSV 装载**同一套处理**（CsvTextTable → TextCodecUtil::readFile）：
        // 按文件嗅探编码（UTF-8 / UTF-8-BOM / Shift-JIS / GBK …），BOM 由解码层剥离。
        // 以前这里是 QString::fromUtf8(file.readLine())：日文游戏里 Shift-JIS 的
        // 资源清单（例：eraTW/パッチ/eraTW用クラピ裸絵/resources/顔.csv）会把精灵名
        // 读成乱码 → 名字查不到 → 立绘"读不到"，而且只在查表失败时才间接暴露。
        const QString displayPath = csv.file.displayPath();
        bool csvOk = false;
        QString text;
        if (csv.file.pack) {
            if (const auto bytes = csv.file.pack->read(csv.file.path)) {
                text = TextCodecUtil::decode(*bytes);
                csvOk = true;
            }
        } else {
            text = TextCodecUtil::readFile(csv.file.path, TextEncoding::Auto, nullptr, &csvOk);
        }
        if (!csvOk) {
            qWarning().noquote() << QCoreApplication::translate("ViewWarnings", "[load] 图片清单读取失败: %1").arg(displayPath);
            continue;
        }
        QSet<QString> animeInThisFile;
        QSet<QString> animeWithMissingFrames;
        const QString relativeDirectory = csv.relativePath.left(csv.relativePath.lastIndexOf(u'/') + 1);
        const QStringList lines = text.split(QLatin1Char('\n'));
        for (int index = 0; index < lines.size(); ++index) {
            const int lineNumber = index + 1;
            QString line = lines.at(index).trimmed();   // 含 CRLF 的 '\r'
            if (line.startsWith(QChar(0xFEFF))) line.remove(0, 1);
            if (line.isEmpty() || line.startsWith(QLatin1Char(';'))
                || line.startsWith(QLatin1Char('#'))) continue;
            const QStringList fields = line.split(QLatin1Char(','));
            if (fields.size() < 2) continue;
            const QString name = fields.at(0).trimmed();
            const QString source = fields.at(1).trimmed();
            if (name.isEmpty() || source.isEmpty()) continue;

            const QString spriteKey = name.toUpper();
            const bool isHeader = source.compare(QLatin1String("ANIME"), Qt::CaseInsensitive) == 0;
            const auto integer = [&](qsizetype column) { return fields.at(column).toInt(); };
            const auto sizeAt = [&](qsizetype column) {
                const QSize size(integer(column), integer(column + 1));
                return size.isEmpty() ? QSize() : size;
            };
            const bool isFrame = !isHeader && animeInThisFile.contains(spriteKey);
            if (s_atlas.contains(spriteKey) && !isFrame) {
                qWarning().noquote() << QCoreApplication::translate("ViewWarnings", "[load] %1:%2: 重复的图片资源名 \"%3\"，保留首次定义，跳过此项")
                    .arg(displayPath).arg(lineNumber).arg(spriteKey);
                continue;
            }
            if (isHeader) {
                if (fields.size() < 4) continue;
                Sprite sprite;
                sprite.destSize = sizeAt(2);
                if (sprite.destSize.isEmpty() || sprite.destSize.width() > 8192
                    || sprite.destSize.height() > 8192) continue;
                sprite.isAnime = true;
                s_atlas.insert(spriteKey, std::move(sprite));
                animeInThisFile.insert(spriteKey);
                continue;
            }
            Frame frame;
            QString relativeSource = source;
            relativeSource.replace(u'\\', u'/');
            const QString packedSource = QDir::isAbsolutePath(relativeSource) || relativeSource.contains(u':')
                ? QString() : relativeDirectory + relativeSource;
            if (forcePack) frame.sourceFile = packedFile(currentPack, packedSource);
            if (frame.sourceFile.isEmpty()) {
                QString diskPath;
                if (!csv.diskDirectory.isEmpty()) {
                    diskPath = fileSystem.resolveRelativePath(csv.diskDirectory, source);
                } else if (!packedSource.isEmpty() && !s_resourcesDir.isEmpty()) {
                    const QString relative = ResourcePack::normalizePath(packedSource);
                    if (!relative.isEmpty()) diskPath = fileSystem.resolveRelativePath(s_resourcesDir, relative);
                }
                if (!fileSystem.treeDirectory(diskPath)) frame.sourceFile.path = diskPath;
            }
            if (frame.sourceFile.isEmpty() && !forcePack) frame.sourceFile = packedFile(currentPack, packedSource);
            if (frame.sourceFile.isEmpty()) {
                if (isFrame) animeWithMissingFrames.insert(spriteKey);
                ++missingSourceEntries;
                if (firstMissingSource.isEmpty())
                    firstMissingSource = QStringLiteral("%1:%2 精灵 \"%3\" 源 \"%4\"")
                        .arg(displayPath).arg(lineNumber).arg(spriteKey, source);
                qCDebug(eraTrace) << "[load] 图片资源文件缺失:"
                                  << displayPath << lineNumber << spriteKey << source;
                continue;
            }
            if (fields.size() >= 6) {
                const int x = integer(2), y = integer(3), w = integer(4), h = integer(5);
                if (w > 0 && h > 0 && qint64(x) + w <= INT_MAX && qint64(y) + h <= INT_MAX)
                    frame.crop = QRect(x, y, w, h);
            }
            if (fields.size() >= 8) frame.offset = QPoint(integer(6), integer(7));
            if (isFrame) {
                auto& frames = s_atlas[spriteKey].frames;
                frame.endTime = (frames.isEmpty() ? 0 : frames.constLast().endTime)
                    + qMax(1, fields.size() >= 9 ? integer(8) : 0);
                frames.append(std::move(frame));
            } else {
                Sprite sprite;
                sprite.image = std::move(frame);
                if (fields.size() >= 11) sprite.destSize = sizeAt(9);
                s_atlas.insert(spriteKey, std::move(sprite));
            }
        }
        // An animation with only missing source frames must not register a blank sprite.
        for (const auto& name : animeWithMissingFrames) {
            auto sprite = s_atlas.find(name);
            if (sprite->frames.isEmpty()) s_atlas.erase(sprite);
        }
    }
    if (missingSourceEntries > 0)
        qInfo().noquote() << QCoreApplication::translate("ViewWarnings",
            "[load] 图片资源文件缺失: 跳过 %1 个条目（首个 %2；逐条见 era.trace）")
            .arg(missingSourceEntries).arg(firstMissingSource);
    qDebug() << "[load] 图集清单" << (s_resourcesDir.isEmpty() ? currentPack->path() : s_resourcesDir) << "->" << s_atlas.size() << "项";
}

QString ResourceImageProvider::root() {
    QMutexLocker lock(&resourceMutex());
    return s_root;
}

namespace {

// 去掉 image:// 查询串与首尾空白
QString normalizeId(QString id) {
    // QML 侧可能在 id 上带 ?v=… 一类的后缀（缓存键/调试用）：Qt 只保证去掉
    // "image:" scheme 与 provider 名，不保证剥 query，这里统一剥掉。
    const qsizetype queryAt = id.indexOf(QLatin1Char('?'));
    if (queryAt >= 0) id.truncate(queryAt);
    const qsizetype fragAt = id.indexOf(QLatin1Char('#'));
    if (fragAt >= 0) id.truncate(fragAt);
    // QML percent-encodes non-ASCII resource names in image provider IDs.
    id = QUrl::fromPercentEncoding(id.toUtf8()).trimmed();
    id.replace(QLatin1Char('\\'), QLatin1Char('/'));
    while (id.startsWith(QLatin1Char('/'))) id.remove(0, 1);
    return id;
}

bool hasExtension(const QString& name) {
    const int slash = name.lastIndexOf(QLatin1Char('/'));
    const int dot = name.lastIndexOf(QLatin1Char('.'));
    return dot > slash;
}

quint32 le32(const QByteArray& d, int off) {
    if (off < 0 || off + 4 > d.size()) return 0;
    return quint32(quint8(d.at(off))) | (quint32(quint8(d.at(off + 1))) << 8)
           | (quint32(quint8(d.at(off + 2))) << 16) | (quint32(quint8(d.at(off + 3))) << 24);
}
quint32 be32(const QByteArray& d, int off) {
    if (off < 0 || off + 4 > d.size()) return 0;
    return (quint32(quint8(d.at(off))) << 24) | (quint32(quint8(d.at(off + 1))) << 16)
           | (quint32(quint8(d.at(off + 2))) << 8) | quint32(quint8(d.at(off + 3)));
}

// 从文件头解析图片尺寸（Qt 解不了的图也要能排版）。成功返回 true。
// 支持 WebP(VP8/VP8L/VP8X) / PNG / JPEG / BMP / GIF。
bool parseImageSizeFromHeader(const QByteArray& d, int& width, int& height) {
    const auto at = [&d](int i) { return i < d.size() ? quint8(d.at(i)) : 0; };
    if (d.size() >= 16 && d.startsWith(QByteArrayLiteral("RIFF"))
        && d.mid(8, 4) == QByteArrayLiteral("WEBP")) {
        const QByteArray fourcc = d.mid(12, 4);
        if (fourcc == QByteArrayLiteral("VP8 ")) {
            // 有损：帧头在 payload[6..9]（宽 14 位 + 高 14 位，小端）
            width = int((at(26) | (at(27) << 8)) & 0x3FFF);
            height = int((at(28) | (at(29) << 8)) & 0x3FFF);
            return width > 0 && height > 0;
        }
        if (fourcc == QByteArrayLiteral("VP8L")) {
            // 无损：payload[0] 是签名 0x2f，随后 14 位宽-1、14 位高-1（LSB first）
            const quint32 v = at(21) | (quint32(at(22)) << 8) | (quint32(at(23)) << 16)
                              | (quint32(at(24)) << 24);
            width = int(v & 0x3FFF) + 1;
            height = int((v >> 14) & 0x3FFF) + 1;
            return true;
        }
        if (fourcc == QByteArrayLiteral("VP8X")) {
            // 扩展：payload[4..6] = 宽-1，payload[7..9] = 高-1（24 位小端）
            width = int(quint32(at(24)) | (quint32(at(25)) << 8) | (quint32(at(26)) << 16)) + 1;
            height = int(quint32(at(27)) | (quint32(at(28)) << 8) | (quint32(at(29)) << 16)) + 1;
            return true;
        }
        return false;
    }
    if (d.size() >= 24 && at(0) == 0x89 && at(1) == 'P' && at(2) == 'N' && at(3) == 'G') {
        width = int(be32(d, 16));
        height = int(be32(d, 20));
        return width > 0 && height > 0;
    }
    if (d.size() >= 10 && (d.startsWith(QByteArrayLiteral("GIF87a"))
                           || d.startsWith(QByteArrayLiteral("GIF89a")))) {
        width = at(6) | (at(7) << 8);
        height = at(8) | (at(9) << 8);
        return width > 0 && height > 0;
    }
    if (d.size() >= 26 && d.startsWith(QByteArrayLiteral("BM"))) {
        width = int(qint32(le32(d, 18)));
        height = qAbs(int(qint32(le32(d, 22))));
        return width > 0 && height > 0;
    }
    if (d.size() >= 4 && at(0) == 0xFF && at(1) == 0xD8) {
        // JPEG：扫 SOFn（C0..CF，去掉 C4/C8/CC）里的高/宽（大端 16 位）
        int i = 2;
        while (i + 9 < d.size()) {
            if (at(i) != 0xFF) { ++i; continue; }
            const int marker = at(i + 1);
            if (marker >= 0xC0 && marker <= 0xCF && marker != 0xC4 && marker != 0xC8
                && marker != 0xCC) {
                height = int((at(i + 5) << 8) | at(i + 6));
                width = int((at(i + 7) << 8) | at(i + 8));
                return width > 0 && height > 0;
            }
            const int len = (at(i + 2) << 8) | at(i + 3);
            if (len < 2) return false;
            i += 2 + len;
        }
        return false;
    }
    return false;
}

// ---- libwebp 直连兜底（对齐 C# WebPWrapper）--------------------------------
// C# 的 ImgUtils.LoadImage 对 *.webp 走 WebPWrapper（P/Invoke libwebp），能解出
// 真正的像素；Qt 的 libqwebp 插件在部分合法 VP8L 流上会失败（例：34 字节的
// 4x4 纯色 / 180x180 全透明小图）。若此时只按文件头回退成全透明图，图像内容
// 就丢了 —— 精灵图无法拼接、差分/特效画不出来。所以 Qt 解码失败后**再直连一次
// libwebp**，把本来能解出来的图真正解出来；实在解不出才回退全透明。
QImage decodeWebpViaLibwebp(const QByteArray& data) {
    using GetInfoFn = int (*)(const uint8_t*, size_t, int*, int*);
    using DecodeIntoFn = uint8_t* (*)(const uint8_t*, size_t, uint8_t*, size_t, int);

    static QLibrary* lib = [] {
        const char* kNames[] = {
            "libwebp.so.7", "libwebp.so.6", "libwebp.so",   // Linux
            "libwebp.dylib", "libwebp.7.dylib",             // macOS
            "libwebp.dll", "webp",                          // Windows / 兜底
        };
        for (const char* name : kNames) {
            auto* l = new QLibrary(QString::fromLatin1(name));
            if (l->load()) return l;
            delete l;
        }
        return static_cast<QLibrary*>(nullptr);
    }();
    if (lib == nullptr) return QImage();
    auto getInfo = reinterpret_cast<GetInfoFn>(lib->resolve("WebPGetInfo"));
    auto decodeInto = reinterpret_cast<DecodeIntoFn>(lib->resolve("WebPDecodeRGBAInto"));
    if (getInfo == nullptr || decodeInto == nullptr) return QImage();

    int w = 0, h = 0;
    const auto* bytes = reinterpret_cast<const uint8_t*>(data.constData());
    if (getInfo(bytes, size_t(data.size()), &w, &h) == 0 || w <= 0 || h <= 0) return QImage();
    QImage image(w, h, QImage::Format_RGBA8888);
    if (decodeInto(bytes, size_t(data.size()), image.bits(),
                   size_t(image.sizeInBytes()), image.bytesPerLine()) == nullptr)
        return QImage();
    return image.convertToFormat(QImage::Format_ARGB32);
}

// Size queries are metadata-only, including Qt's failing small lossless WebP case.
QSize fileImageSize(const ResourceImageFile& source) {
    if (source.isEmpty()) return {};
    const QString key = source.cacheKey();
    if (const auto* cached = imageSizes().object(key)) return *cached;
    const auto probe = [&](QIODevice& file) {
        QSize size;
        // Some WebP plugins read the entire stream even for a size probe.
        // A header probe is enough for the supported WebP variants.
        if (!source.path.endsWith(QLatin1String(".webp"), Qt::CaseInsensitive))
            size = QImageReader(&file).size();
        if (size.isEmpty() && file.seek(0)) {
            int w = 0, h = 0;
            if (parseImageSizeFromHeader(file.read(64), w, h) && w > 0 && h > 0)
                size = QSize(w, h);
        }
        return size;
    };
    QSize size;
    if (source.pack) {
        if (const auto bytes = source.pack->read(source.path)) {
            QBuffer file;
            file.setData(*bytes);
            if (file.open(QIODevice::ReadOnly)) size = probe(file);
        }
    } else {
        QFile file(source.path);
        if (file.open(QIODevice::ReadOnly)) size = probe(file);
    }
    if (!size.isEmpty()) imageSizes().insert(key, new QSize(size));
    return size;
}

QImage loadResolvedImageFile(const ResourceImageFile& source, bool retain = false,
                             QByteArray packedBytes = {}) {
    if (source.isEmpty()) return {};
    QMutexLocker lock(&decodeMutex());
    const QString key = source.cacheKey();
    const QString& path = source.path;
    if (const QImage* hit = decodedCache().object(key, retain)) return *hit;
    QImage image;
    if (source.pack) {
        if (packedBytes.isNull()) {
            auto bytes = source.pack->read(path);
            if (!bytes || bytes->isEmpty()) return {};
            packedBytes = std::move(*bytes);
        }
        image.loadFromData(packedBytes);
    } else {
        image.load(path);
    }
    if (!image.isNull()) {
        decodedCache().insert(key, image, image.sizeInBytes(), retain);
        return image;
    }

    // Qt 解不了 -> 若是 webp，直连 libwebp 再试一次（对齐 C# WebPWrapper）。
    // 这一步让「Qt 读不了但内容是真的」的精灵能正常参与合成，而不是被
    // 静默替换成全透明（那会让拼接出来的立绘/特效缺块）。
    if (path.endsWith(QLatin1String(".webp"), Qt::CaseInsensitive)) {
        QByteArray bytes;
        if (source.pack) {
            bytes = packedBytes;
        } else {
            QFile webpFile(path);
            if (webpFile.open(QIODevice::ReadOnly)) bytes = webpFile.readAll();
        }
        if (!bytes.isEmpty()) {
            const QImage webp = decodeWebpViaLibwebp(bytes);
            if (!webp.isNull()) {
                decodedCache().insert(key, webp, webp.sizeInBytes(), retain);
                return webp;
            }
        }
    }

    // 仍失败 -> 按文件头补一个同尺寸的全透明图（见头文件里的 ダミー.webp 说明）。
    // 这是「排版正确、像素为空」的静默降级：QML 侧 status 是 Ready，不会报错，
    // 所以必须留一条**默认可见**的告警（qCDebug(eraTrace) 默认级别是 Warning，
    // 在 Android logcat 里根本不会出现）。同一路径每个 setRoot 周期只走一次。
    QByteArray head;
    if (source.pack) {
        head = packedBytes.left(64);
    } else {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) return {};
        head = file.read(64);
    }
    int w = 0, h = 0;
    if (!parseImageSizeFromHeader(head, w, h) || w <= 0 || h <= 0 || w > 8192 || h > 8192)
        return QImage();
    qWarning().noquote() << QCoreApplication::translate("ViewWarnings",
        "[load] 图片解码失败，按文件头尺寸回退为全透明图: %1 (%2x%3)").arg(source.displayPath()).arg(w).arg(h);
    image = QImage(w, h, QImage::Format_ARGB32);
    image.fill(Qt::transparent);
    decodedCache().insert(key, image, image.sizeInBytes(), retain);
    return image;
}

} // namespace

QImage ResourceImageProvider::loadImageFile(const QString& requestedPath) {
    if (requestedPath.isEmpty()) return {};
    QString path;
    {
        QMutexLocker lock(&resourceMutex());
        path = resourceFileSystem(s_root).resolvePath(requestedPath);
    }
    return loadResolvedImageFile({path, {}});
}

QImage ResourceImageProvider::loadImageFile(const ResourceImageFile& source) {
    return loadResolvedImageFile(source);
}

QString ResourceImageProvider::resolvePath(const QString& id, const QString& root) {
    return resolveFile(id, root).displayPath();
}

ResourceImageFile ResourceImageProvider::resolveFile(const QString& id, const QString& root) {
    QMutexLocker lock(&resourceMutex());
    if (GamePaths::isContent(id))
        return {resourceFileSystem(root.isEmpty() ? s_root : root).resolvePath(id), {}};
    const QString name = normalizeId(id);
    const QString base = root.isEmpty() ? s_root : root;
    if (name.isEmpty() || base.isEmpty()) return {};

    const QStringList exts = hasExtension(name)
                                 ? QStringList{QString()}
                                 : QStringList{QStringLiteral(".png"), QStringLiteral(".jpg"),
                                               QStringLiteral(".jpeg"), QStringLiteral(".bmp"),
                                               QStringLiteral(".webp"), QStringLiteral(".gif")};
    FileSystem& fileSystem = resourceFileSystem(base);
    const QString resources = base == s_atlasRoot ? s_resourcesDir
        : fileSystem.resolveRelativePath(base, QStringLiteral("resources"));
    const auto pack = base == s_atlasRoot ? currentPack : openResourcePack(fileSystem, base);
    const bool preferPack = base == s_atlasRoot ? forcePack : qEnvironmentVariableIntValue("ERATW_FORCE_PAK") == 1;
    const auto findPacked = [&]() -> ResourceImageFile {
        if (!pack) return {};
        for (const QString& ext : exts) {
            const auto file = packedFile(pack, name + ext);
            if (!file.isEmpty()) return file;
        }
        return {};
    };
    if (preferPack) {
        if (const auto file = findPacked(); !file.isEmpty()) return file;
    }
    const QStringList dirs = {resources, base};

    for (const QString& dir : dirs) {
        if (dir.isEmpty()) continue;
        for (const QString& ext : exts) {
            const QString candidate = fileSystem.resolveRelativePath(dir, name + ext);
            if (candidate.isEmpty() || fileSystem.treeDirectory(candidate)) continue;
            // Indexed files already have their original provider path. Avoid
            // probing them again merely to confirm their type.
            if (!fileSystem.resolveFromTree(candidate).isEmpty()
                || QFileInfo(candidate).isFile())
                return {candidate, {}};
        }
    }
    return preferPack ? ResourceImageFile{} : findPacked();
}

bool ResourceImageProvider::hasResource(const QString& id) {
    QMutexLocker lock(&resourceMutex());
    const QString normalized = normalizeId(id);
    if (normalized.isEmpty()) return false;
    if (s_atlas.contains(normalized.toUpper())) return true;
    return !resolveFile(id).isEmpty();
}

bool ResourceImageProvider::hasStaticSprite(const QString& name) {
    QMutexLocker lock(&resourceMutex());
    return s_atlas.contains(name.toUpper());
}

QImage FileSpriteAnimation::frameAt(qint64 elapsed) const {
    const auto end = std::upper_bound(frameEnds.cbegin(), frameEnds.cend(),
                                      elapsed % frameEnds.constLast());
    return frames.at(end - frameEnds.cbegin());
}

namespace {
FileAnimationPtr loadFileAnimationCached(const ResourceImageFile& source, bool useCache,
                                         bool retain = false, QByteArray* packedBytes = nullptr) {
    QMutexLocker lock(&decodeMutex());
    if (source.isEmpty()) return {};
    const QString key = source.cacheKey();
    if (useCache) {
        if (const auto* hit = fileAnimations().object(key)) {
            if (retain && *hit) hit = fileAnimations().object(key, true);
            return *hit;
        }
    }

    QBuffer buffer;
    QImageReader reader;
    if (source.pack) {
        const auto bytes = source.pack->read(source.path);
        if (!bytes) return {};
        if (packedBytes) *packedBytes = *bytes;
        buffer.setData(*bytes);
        if (!buffer.open(QIODevice::ReadOnly)) return {};
        reader.setDevice(&buffer);
    } else {
        reader.setFileName(source.path);
    }
    FileAnimationPtr result;
    qsizetype bytes = 0;
    const int count = reader.supportsAnimation() ? reader.imageCount() : 0;
    if (count > 1) {
        auto animation = std::make_shared<FileSpriteAnimation>();
        qint64 end = 0;
        for (int i = 0; i < count; ++i) {
            QImage frame = reader.read();
            if (frame.isNull()) break;
            bytes += frame.sizeInBytes();
            if (bytes > kAnimationCacheBytes) break;
            const int delay = reader.nextImageDelay();
            end += delay > 0 ? delay : 100;
            animation->frames.append(std::move(frame));
            animation->frameEnds.append(end);
        }
        if (animation->frames.size() == count) result = std::move(animation);
    }
    // Cache negative probes too. Atlas aliases share their decoded source frames.
    if (useCache) fileAnimations().insert(key, result, result ? bytes : 1, retain && result);
    return result;
}
} // namespace

std::shared_ptr<const FileSpriteAnimation> ResourceImageProvider::loadFileAnimation(const QString& path, bool useCache) {
    return loadFileAnimationCached({path, {}}, useCache);
}

QStringList ResourceImageProvider::animatedResourceNames() {
    QMutexLocker lock(&resourceMutex());
    return activeAnimations().values();
}

ResourceImageProvider::StaticImage ResourceImageProvider::staticImage(const QString& name) {
    const auto it = s_atlas.constFind(name.toUpper());
    if (it != s_atlas.cend()) return {*it, s_atlasGeneration};
    Sprite sprite;
    sprite.image.sourceFile = resolveFile(name);
    return {std::move(sprite), s_atlasGeneration};
}

QSize ResourceImageProvider::resourceSize(const QString& id) {
    QMutexLocker lock(&resourceMutex());
    const auto definition = staticImage(normalizeId(id));
    const auto& sprite = definition.sprite;
    if (!sprite.destSize.isEmpty()) return sprite.destSize;
    if (sprite.image.crop.isValid()) return sprite.image.crop.size();
    return fileImageSize(sprite.image.sourceFile);
}

bool ResourceImageProvider::intrinsicSize(const QString& id, int& width, int& height) {
    const QSize size = GraphicsStore::spriteSize(normalizeId(id));
    if (size.isEmpty()) return false;
    width = size.width();
    height = size.height();
    return true;
}

bool ResourceImageProvider::spriteOffset(const QString& id, int& x, int& y) {
    QMutexLocker lock(&resourceMutex());
    const auto it = s_atlas.constFind(normalizeId(id).toUpper());
    if (it == s_atlas.cend()) return false;
    x = it->image.offset.x();
    y = it->image.offset.y();
    return true;
}

qint64 ResourceImageProvider::animationElapsed(const QString& key, const StaticImage& image) {
    QMutexLocker lock(&resourceMutex());
    if (image.generation != s_atlasGeneration) return image.stoppedAt;
    auto& clock = animationClocks()[key];
    if (!clock.isValid()) clock.start();
    activeAnimations().insert(key);
    return clock.elapsed();
}

QImage ResourceImageProvider::loadStaticImage(const QString& key, const StaticImage& image,
                                             quint64 retentionEpoch) {
    const auto& sprite = image.sprite;
    if (sprite.isAnime) {
        if (sprite.frames.isEmpty()) return GraphicsStore::composeAnimeFrame(sprite.destSize, {}, {}, {});
        const qint64 elapsed = sprite.frames.size() > 1
            ? animationElapsed(key, image) % sprite.frames.constLast().endTime : 0;
        const auto frame = std::upper_bound(sprite.frames.cbegin(), sprite.frames.cend(), elapsed,
            [](qint64 time, const Frame& f) { return time < f.endTime; });
        QImage source;
        {
            QMutexLocker lock(&decodeMutex());
            source = loadResolvedImageFile(frame->sourceFile, retentionEpoch == staticRetentionEpoch);
        }
        return GraphicsStore::composeAnimeFrame(sprite.destSize, source, frame->crop, frame->offset);
    }
    const auto& file = sprite.image.sourceFile;
    const auto& crop = sprite.image.crop;
    if (file.isEmpty()) return {};
    const auto clip = [&](const QImage& source) {
        if (source.isNull() || !crop.isValid() || crop == source.rect()) return source;
        const QRect clipped = crop.intersected(source.rect());
        return clipped.isEmpty() ? QImage() : source.copy(clipped);
    };
    FileAnimationPtr animation;
    {
        QMutexLocker lock(&decodeMutex());
        const bool retain = retentionEpoch == staticRetentionEpoch;
        const CropKey cacheKey{file.cacheKey(), crop};
        if (crop.isValid()) {
            if (const auto* hit = spriteCache().object(cacheKey, retain)) return *hit;
        }
        QByteArray packedBytes;
        animation = loadFileAnimationCached(file, true, retain, &packedBytes);
        if (!animation) {
            const QImage source = loadResolvedImageFile(file, retain && !crop.isValid(), std::move(packedBytes));
            const QImage result = clip(source);
            if (!result.isNull() && result.cacheKey() != source.cacheKey())
                spriteCache().insert(cacheKey, result, result.sizeInBytes(), retain);
            else if (retain && !result.isNull() && crop.isValid())
                (void)decodedCache().object(cacheKey.path, true); // The crop covers the full source.
            return result;
        }
    }
    return clip(animation->frameAt(animationElapsed(key, image)));
}

QImage ResourceImageProvider::loadResourceImage(const QString& id) {
    const QString name = normalizeId(id);
    StaticImage image;
    {
        QMutexLocker lock(&resourceMutex());
        image = staticImage(name);
    }
    return loadStaticImage(name.toUpper(), image);
}

bool ResourceImageProvider::pinImageLocked(const QString& name, const QString& key, bool retain) {
    const auto existing = s_pinnedImages.constFind(key);
    PinnedImage snapshot;
    snapshot.retain = retain || (existing != s_pinnedImages.cend() && existing->retain);
    int x = 0, y = 0;
    GraphicsStore::spriteBasePos(name, x, y);
    snapshot.offset = QPoint(x, y);
    if (GraphicsStore::hasRuntimeSprite(name)) {
        // Only publish this name after a console element references it. QImage
        // keeps a full canvas shared until the next write detaches the G image.
        QImage pixels = GraphicsStore::spriteImage(name);
        const bool valid = !pixels.isNull();
        if (valid) {
            snapshot.pixelSize = pixels.size();
            if (!snapshot.offset.isNull()) snapshot.baseSize = GraphicsStore::spriteSize(name);
            const auto* previous = runtimePixels().object(key);
            if (!previous || previous->cacheKey() != pixels.cacheKey()) {
                const auto bytes = pixels.sizeInBytes();
                runtimePixels().insert(key, std::move(pixels), bytes, snapshot.retain);
            } else if (snapshot.retain) {
                (void)runtimePixels().object(key, true);
            }
        } else {
            runtimePixels().remove(key);
        }
        s_pinnedImages.insert(key, std::move(snapshot));
        return valid;
    }

    // Keep unresolved references so runtime sprite creation can wake their delegates.
    const auto unresolved = [&]() {
        if (existing == s_pinnedImages.cend()) s_pinnedImages.insert(key, std::move(snapshot));
        return false;
    };
    snapshot.file = staticImage(name);
    if (!snapshot.file.isValid()) return unresolved();
    const auto& sprite = snapshot.file.sprite;
    if (sprite.isAnime) {
        snapshot.pixelSize = sprite.destSize;
    } else {
        const QSize sourceSize = fileImageSize(sprite.image.sourceFile);
        snapshot.pixelSize = sprite.image.crop.isValid()
            ? sprite.image.crop.intersected(QRect(QPoint(), sourceSize)).size() : sourceSize;
    }
    if (snapshot.pixelSize.isEmpty()) {
        snapshot.file = {};
        return unresolved();
    }
    if (!snapshot.offset.isNull()) {
        snapshot.baseSize = !sprite.destSize.isEmpty() ? sprite.destSize
            : sprite.image.crop.isValid() ? sprite.image.crop.size() : snapshot.pixelSize;
    }
    runtimePixels().remove(key);
    s_pinnedImages.insert(key, std::move(snapshot));
    return true;
}

bool ResourceImageProvider::pinImage(const QString& id, bool retain) {
    imageops::complete();
    const QString name = normalizeId(id);
    if (name.isEmpty()) return false;
    QMutexLocker lock(&resourceMutex());
    return pinImageLocked(name, name.toUpper(), retain);
}

bool ResourceImageProvider::hasPinnedImage(const QString& id) {
    QMutexLocker lock(&resourceMutex());
    const auto it = s_pinnedImages.constFind(normalizeId(id).toUpper());
    return it != s_pinnedImages.cend() && !it->pixelSize.isEmpty();
}

bool ResourceImageProvider::refreshPinnedImage(const QString& id) {
    imageops::complete();
    const QString name = normalizeId(id);
    const QString key = name.toUpper();
    QMutexLocker lock(&resourceMutex());
    // Use the already resolved definition for unmodified or unloaded files. A
    // sprite position override still updates paint geometry during publication.
    const auto it = s_pinnedImages.find(key);
    if (it == s_pinnedImages.end()) return false;
    const bool runtime = GraphicsStore::hasRuntimeSprite(name);
    if (!runtime && it->file.isValid() && it->file.generation == s_atlasGeneration) {
        int x = 0, y = 0;
        GraphicsStore::spriteBasePos(name, x, y);
        it->offset = QPoint(x, y);
        const auto& sprite = it->file.sprite;
        it->baseSize = !sprite.destSize.isEmpty() ? sprite.destSize
            : sprite.image.crop.isValid() ? sprite.image.crop.size() : it->pixelSize;
    } else if (runtime || (!it->file.isValid() && !s_root.isEmpty())) {
        (void)pinImageLocked(name, key, it->retain);
    }
    return true;
}

QRectF ResourceImageProvider::spritePaintRect(const QString& id, qreal width, qreal height) {
    QMutexLocker lock(&resourceMutex());
    const auto it = s_pinnedImages.constFind(normalizeId(id).toUpper());
    if (it == s_pinnedImages.cend() || it->offset.isNull() || it->baseSize.isEmpty()) return {0, 0, width, height};
    const qreal scaleX = width / it->baseSize.width();
    const qreal scaleY = height / it->baseSize.height();
    return {qreal(std::trunc(it->offset.x() * scaleX)), qreal(std::trunc(it->offset.y() * scaleY)),
            qreal(std::trunc(it->pixelSize.width() * scaleX)), qreal(std::trunc(it->pixelSize.height() * scaleY))};
}

void ResourceImageProvider::clearPinnedImages() {
    imageops::complete();
    QMutexLocker lock(&resourceMutex());
    s_pinnedImages.clear();
    runtimePixels().clear();
    QMutexLocker decodeLock(&decodeMutex());
    ++staticRetentionEpoch;
    decodedCache().clearRetained();
    spriteCache().clearRetained();
    fileAnimations().clearRetained();
}

QImage ResourceImageProvider::requestImage(const QString& id, QSize* size, const QSize& requestedSize) {
    const QString normalizedId = normalizeId(id);
    const auto queryAt = id.indexOf(QLatin1Char('?'));
    const QString matrix = queryAt >= 0 ? QUrlQuery(id.mid(queryAt + 1)).queryItemValue(QStringLiteral("cm")) : QString();
    const auto finish = [&](QImage image) {
        if (!matrix.isEmpty() && !image.isNull()) {
            const auto coefficients = matrix.split(QLatin1Char(','));
            if (coefficients.size() == 20) {
                float transform[5][5]{};
                for (int i = 0; i < 20; ++i) {
                    bool valid = false;
                    const float value = coefficients.at(i).toFloat(&valid);
                    if (!valid || !std::isfinite(value)) return QImage{};
                    // SK supplies output rows. GraphicsStore uses the transposed GDI+ layout.
                    transform[i % 5][i / 5] = value;
                }
                GraphicsStore::applyColorMatrix(image, transform);
            }
        }
        if (size) *size = image.size();
        if (!image.isNull() && requestedSize.isValid() && !requestedSize.isEmpty())
            image = image.scaled(requestedSize, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        return image;
    };

    const QString key = normalizedId.toUpper();
    const bool threaded = threadedRendering.load(std::memory_order_acquire);
    if (!threaded && GraphicsStore::hasRuntimeSprite(normalizedId)) {
        // The same-thread provider can read the live G image. An inactive
        // SpriteG still shadows static resources and old snapshots.
        return finish(GraphicsStore::spriteImage(normalizedId));
    }

    QImage pixels;
    StaticImage file;
    quint64 retentionEpoch = 0;
    {
        QMutexLocker lock(&resourceMutex());
        const auto it = s_pinnedImages.constFind(key);
        if (it != s_pinnedImages.cend() && it->retain) retentionEpoch = staticRetentionEpoch;
        if (!threaded) file = staticImage(normalizedId);
        if (!file.isValid()) {
            if (it != s_pinnedImages.cend()) file = it->file;
            if (const auto* pinned = runtimePixels().object(key)) pixels = *pinned;
        }
    }
    if (pixels.isNull() && file.isValid()) pixels = loadStaticImage(key, file, retentionEpoch);
    qCDebug(eraTrace) << "[render] 图片" << normalizedId << pixels.size();
    return finish(std::move(pixels));
}
