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

#include "graphics_store.h"
#include "eraengine_log.h"
#include "../Content/encoding/text_encoding.h"
#include <QDir>
#include <QFileInfo>
#include <QImage>
#include <QSize>
#include <QStringList>
#include <QUrl>
#include <QUrlQuery>
#include <cmath>
#include <QFile>
#include <QTextStream>
#include <QRegularExpression>
#include <QCache>
#include <QFileInfo>
#include <QLibrary>
#include <QMutex>
#include <atomic>
#include <QPointer>
#include <memory>
#include <QCoreApplication>

QString ResourceImageProvider::s_root;
QHash<QString, ResourceImageProvider::Sprite> ResourceImageProvider::s_atlas;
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
constexpr int kSpriteCacheBytes  = 128 * 1024 * 1024;   // 裁切后的精灵缓存上限

QCache<QString, QImage>& decodedCache() {
    static QCache<QString, QImage> cache(kDecodedCacheBytes);
    return cache;
}
QCache<QString, QImage>& spriteCache() {
    static QCache<QString, QImage> cache(kSpriteCacheBytes);
    return cache;
}

// 钉住的图像（C# ConsoleImagePart 的 cImage）：区块生成时取的像素副本。
// decodedCache/spriteCache 会在 setRoot()/reloadAtlas() 时清空（QUIT ->
// closeGame() -> setRoot("")），钉住的副本必须活过这些卸载，最后一屏才画得出来。
// requestImage 在**图像加载线程**上跑，pin/clear 在游戏线程上跑 —— 用互斥锁保护。
constexpr int kPinnedCacheBytes = 128 * 1024 * 1024;
QCache<QString, QImage>& pinnedCache() {
    static QCache<QString, QImage> cache(kPinnedCacheBytes);
    return cache;
}
QMutex& pinnedMutex() {
    static QMutex mutex;
    return mutex;
}
} // namespace

ResourceImageProvider::ResourceImageProvider()
    : QQuickImageProvider(QQuickImageProvider::Image)
{
}

void ResourceImageProvider::setThreadedRendering(bool enabled) {
    threadedRendering.store(enabled, std::memory_order_release);
}

void ResourceImageProvider::setFileSystem(FileSystem* fileSystem) {
    sharedFileSystem = fileSystem;
}

void ResourceImageProvider::setRoot(const QString& dir) {
    const QString normalized = dir.isEmpty() ? QString() : (GamePaths::isContent(dir) ? dir : QDir(dir).absolutePath());

    s_root = normalized;
    s_atlas.clear();
    s_atlasRoot.clear();
    decodedCache().clear();
    spriteCache().clear();
    reloadAtlas();
}

void ResourceImageProvider::clearAtlas() {
    // 与 reloadAtlas 的清理部分同源：像素缓存 + 定义表一起丢（C# 的
    // resourceImageDictionary.Clear() + 丢弃缓存的位图）。
    decodedCache().clear();
    spriteCache().clear();
    s_atlas.clear();
}

int ResourceImageProvider::staticSpriteCount() {
    return s_atlas.size();
}

void ResourceImageProvider::reloadAtlas() {
    const QString base = s_root;
    decodedCache().clear();
    spriteCache().clear();

    s_atlas.clear();
    s_atlasRoot = base;
    s_resourcesDir.clear();
    if (base.isEmpty()) return;
    FileSystem& fileSystem = resourceFileSystem(base);
    // Explicit reload refreshes the standalone snapshot. A supplied engine tree
    // remains authoritative and is never rescanned by the image provider.
    if (&fileSystem != sharedFileSystem.data()) fileSystem.setRootDir(base);
    const QString resources = fileSystem.resolveRelativePath(base, QStringLiteral("resources"));
    const DirNode* resourceTree = resources.isEmpty() ? nullptr : fileSystem.treeDirectory(resources);
    if (!resourceTree) return;
    s_resourcesDir = resourceTree->path;
    const QString resDir = s_resourcesDir;
    QList<QPair<QString, QString>> csvFiles; // original file URI and containing directory
    const std::function<void(const DirNode&)> collect = [&](const DirNode& dir) {
        struct Entry { QString name; const DirEntry* file; const DirNode* child; };
        QList<Entry> entries;
        for (const auto& file : dir.files) entries.append({file.name, &file, nullptr});
        for (const auto& child : dir.subdirs) entries.append({child.name, nullptr, &child});
        std::sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) { return a.name < b.name; });
        for (const auto& entry : entries) {
            if (entry.child) collect(*entry.child);
            else if (entry.name.endsWith(QLatin1String(".csv"), Qt::CaseInsensitive))
                csvFiles.append({entry.file->path, dir.path});
        }
    };
    collect(*resourceTree);
    for (const auto& csv : csvFiles) {
        // 与引擎的 CSV 装载**同一套处理**（CsvTextTable → TextCodecUtil::readFile）：
        // 按文件嗅探编码（UTF-8 / UTF-8-BOM / Shift-JIS / GBK …），BOM 由解码层剥离。
        // 以前这里是 QString::fromUtf8(file.readLine())：日文游戏里 Shift-JIS 的
        // 资源清单（例：eraTW/パッチ/eraTW用クラピ裸絵/resources/顔.csv）会把精灵名
        // 读成乱码 → 名字查不到 → 立绘"读不到"，而且只在查表失败时才间接暴露。
        bool csvOk = false;
        const QString text = TextCodecUtil::readFile(csv.first, TextEncoding::Auto, nullptr, &csvOk);
        if (!csvOk) {
            qWarning().noquote() << QCoreApplication::translate("ViewWarnings", "[load] 图片清单读取失败: %1").arg(csv.first);
            continue;
        }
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

            // C# AppContents uppercases sprite names and keeps the first definition.
            // Source image paths retain their original spelling and directory identity.
            const QString spriteKey = name.toUpper();
            if (s_atlas.contains(spriteKey)) {
                qWarning().noquote() << QCoreApplication::translate("ViewWarnings", "[load] %1:%2: 重复的图片资源名 \"%3\"，保留首次定义，跳过此项")
                    .arg(csv.first).arg(lineNumber).arg(spriteKey);
                continue;
            }

            Sprite sprite;
            sprite.sourceFile = fileSystem.resolveRelativePath(csv.second, source);
            if (fields.size() >= 6) {
                bool okX = false, okY = false, okW = false, okH = false;
                sprite.x = fields.at(2).trimmed().toInt(&okX);
                sprite.y = fields.at(3).trimmed().toInt(&okY);
                sprite.w = fields.at(4).trimmed().toInt(&okW);
                sprite.h = fields.at(5).trimmed().toInt(&okH);
                sprite.hasRect = okX && okY && okW && okH && sprite.w > 0 && sprite.h > 0;
            }
            // 第 7/8 列 = 输出偏移（C# 在同一层里读 tokens[6],tokens[7]）。
            // 只有两列都能解析才算数（eraTW 里大量行以逗号结尾 -> 列数是 7，
            // 偏移缺席，按 (0,0) 处理）。
            if (fields.size() >= 8) {
                bool okOX = false, okOY = false;
                const int ox = fields.at(6).trimmed().toInt(&okOX);
                const int oy = fields.at(7).trimmed().toInt(&okOY);
                if (okOX && okOY) {
                    sprite.hasOffset = true;
                    sprite.offsetX = ox;
                    sprite.offsetY = oy;
                }
            }
            s_atlas.insert(spriteKey, sprite);
        }
    }
    qDebug() << "[load] 图集清单" << resDir << "->" << s_atlas.size() << "项";
}

QString ResourceImageProvider::root() {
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
    const int q = id.indexOf(QLatin1Char('?'));
    if (q >= 0) id.truncate(q);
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

} // namespace

QImage ResourceImageProvider::loadImageFile(const QString& requestedPath) {
    QImage image;
    if (requestedPath.isEmpty()) return image;
    const QString path = resourceFileSystem(s_root).resolvePath(requestedPath);
    if (path.isEmpty()) return image;
    const QString key = GamePaths::isContent(path) ? path : QFileInfo(path).absoluteFilePath();
    if (const QImage* hit = decodedCache().object(key)) return *hit;   // 命中：免解码
    if (image.load(path) && !image.isNull()) {
        decodedCache().insert(key, new QImage(image), image.sizeInBytes());
        return image;
    }

    // Qt 解不了 -> 若是 webp，直连 libwebp 再试一次（对齐 C# WebPWrapper）。
    // 这一步让「Qt 读不了但内容是真的」的精灵能正常参与合成，而不是被
    // 静默替换成全透明（那会让拼接出来的立绘/特效缺块）。
    if (path.endsWith(QLatin1String(".webp"), Qt::CaseInsensitive)) {
        QFile webpFile(path);
        if (webpFile.open(QIODevice::ReadOnly)) {
            const QImage webp = decodeWebpViaLibwebp(webpFile.readAll());
            if (!webp.isNull()) {
                decodedCache().insert(key, new QImage(webp), webp.sizeInBytes());
                return webp;
            }
        }
    }

    // 仍失败 -> 按文件头补一个同尺寸的全透明图（见头文件里的 ダミー.webp 说明）。
    // 这是「排版正确、像素为空」的静默降级：QML 侧 status 是 Ready，不会报错，
    // 所以必须留一条**默认可见**的告警（qCDebug(eraTrace) 默认级别是 Warning，
    // 在 Android logcat 里根本不会出现）。同一路径每个 setRoot 周期只走一次。
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return QImage();
    const QByteArray head = file.read(64);   // 头解析最多用到 ~30 字节
    int w = 0, h = 0;
    if (!parseImageSizeFromHeader(head, w, h) || w <= 0 || h <= 0 || w > 8192 || h > 8192)
        return QImage();
    qWarning().noquote() << QCoreApplication::translate("ViewWarnings",
        "[load] 图片解码失败，按文件头尺寸回退为全透明图: %1 (%2x%3)").arg(path).arg(w).arg(h);
    image = QImage(w, h, QImage::Format_ARGB32);
    image.fill(Qt::transparent);
    decodedCache().insert(key, new QImage(image), image.sizeInBytes());
    return image;
}

QString ResourceImageProvider::resolvePath(const QString& id, const QString& root) {
    if (GamePaths::isContent(id)) return resourceFileSystem(root.isEmpty() ? s_root : root).resolvePath(id);
    const QString name = normalizeId(id);
    if (name.isEmpty()) {
        return QString();
    }
    const QString base = root.isEmpty() ? s_root : root;
    if (base.isEmpty()) {
        return QString();
    }

    const QStringList exts = hasExtension(name)
                                 ? QStringList{QString()}
                                 : QStringList{QStringLiteral(".png"), QStringLiteral(".jpg"),
                                               QStringLiteral(".jpeg"), QStringLiteral(".bmp"),
                                               QStringLiteral(".webp"), QStringLiteral(".gif")};
    FileSystem& fileSystem = resourceFileSystem(base);
    const QString resources = base == s_atlasRoot ? s_resourcesDir
        : fileSystem.resolveRelativePath(base, QStringLiteral("resources"));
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
                return candidate;
        }
    }
    return QString();
}

bool ResourceImageProvider::hasResource(const QString& id) {
    const QString normalized = normalizeId(id);
    if (normalized.isEmpty()) return false;
    if (s_atlas.contains(normalized.toUpper())) return true;
    return !resolvePath(normalized).isEmpty();
}

bool ResourceImageProvider::hasStaticSprite(const QString& name) {
    return s_atlas.contains(name.toUpper());
}

// 资源图片固有尺寸：优先用清单里的矩形（图集裁剪后的真实尺寸，无需解码图片），
// 否则退回加载文件取原始尺寸。只用于排版测量；失败不影响实际渲染。
bool ResourceImageProvider::intrinsicSize(const QString& id, int& width, int& height) {
    const QString normalized = normalizeId(id);

    // 先查运行期精灵，再回退静态资源或裸图文件。
    {
        const QImage runtimeSprite = GraphicsStore::spriteImage(normalized);
        if (!runtimeSprite.isNull()) {
            width = runtimeSprite.width();
            height = runtimeSprite.height();
            return true;
        }
    }

    if (GraphicsStore::hasRuntimeSprite(normalized)) return false;

    const auto atlasIt = s_atlas.constFind(normalized.toUpper());
    if (atlasIt != s_atlas.constEnd()) {
        const Sprite& sprite = atlasIt.value();
        if (sprite.hasRect && sprite.w > 0 && sprite.h > 0) {
            width = sprite.w;
            height = sprite.h;
            return true;
        }
        const QString source = sprite.sourceFile;
        const QImage image = loadImageFile(source);
        if (!image.isNull()) {
            width = image.width();
            height = image.height();
            return true;
        }
        return false;
    }

    const QString path = resolvePath(normalized);
    if (path.isEmpty()) return false;
    const QImage image = loadImageFile(path);
    if (image.isNull()) return false;
    width = image.width();
    height = image.height();
    return true;
}

bool ResourceImageProvider::spriteOffset(const QString& id, int& x, int& y) {
    const QString normalized = normalizeId(id);
    const auto it = s_atlas.constFind(normalized.toUpper());
    if (it == s_atlas.constEnd()) return false;
    x = it.value().offsetX;
    y = it.value().offsetY;
    return true;
}


// 仅按静态资源（图集 / 文件）取图，不含运行期精灵回退。
// GraphicsStore::spriteImage 依赖它做「静态资源即精灵」的兜底，
// 两者不得互相递归。
QImage ResourceImageProvider::loadResourceImage(const QString& id) {
    const QString normalizedId = normalizeId(id);
    // 已裁切过的精灵直接返回（Emuera 的 imageDictionary 也是这个语义）：
    // 省掉「重新解码整张图集 + copy 子矩形」。
    if (const QImage* hit = spriteCache().object(normalizedId)) return *hit;

    QImage image;
    const auto atlasIt = s_atlas.constFind(normalizedId.toUpper());
    if (atlasIt != s_atlas.constEnd()) {
        const Sprite& sprite = atlasIt.value();
        const QString source = sprite.sourceFile;
        image = loadImageFile(source);
        if (!image.isNull() && sprite.hasRect) {
            const QRect rect(sprite.x, sprite.y, sprite.w, sprite.h);
            if (rect.left() < image.width() && rect.top() < image.height())
                image = image.copy(rect.intersected(image.rect()));
            else
                image = QImage();
        }
    } else {
        const QString path = resolvePath(normalizedId);
        // 与图集分支一致：走 loadImageFile，Qt 解不了的图片（eraTW 的
        // ダミー.webp：VP8L 全透明，libqwebp 拒读）按文件头尺寸回退，
        // 否则 QML 的 <img src='ダミー.webp'> 会退化成 AltText。
        if (!path.isEmpty()) image = loadImageFile(path);
    }
    if (!image.isNull())
        spriteCache().insert(normalizedId, new QImage(image), image.sizeInBytes());
    return image;
}

bool ResourceImageProvider::pinImage(const QString& id) {
    const QString name = normalizeId(id);
    if (name.isEmpty()) return false;
    // 注意：运行期精灵**必须**保留 pin 的像素副本。RESETDATA 会同时清空
    // sprites() 与图集，那时「最后一屏」只能靠这里（测试
    // “RESETDATA 后：钉住的运行期精灵仍可取图” 就是锁这条）。
    // 旧快照盖住新像素的问题已在 requestImage() 用「活精灵优先」解决。
    // 运行期精灵 → 静态资源图集/文件（与 requestImage 同一解析顺序）
    QImage image = GraphicsStore::spriteImage(name);
    if (image.isNull()) {
        if (GraphicsStore::hasRuntimeSprite(name)) {
            QMutexLocker lock(&pinnedMutex());
            pinnedCache().remove(name.toUpper());
        }
        return false;
    }
    QMutexLocker lock(&pinnedMutex());
    // 同一像素（cacheKey 相同）不重复搬运；精灵被重建/同名文件换了内容时刷新。
    const QImage* existing = pinnedCache().object(name.toUpper());
    if (existing && existing->cacheKey() == image.cacheKey()) return true;
    pinnedCache().insert(name.toUpper(), new QImage(std::move(image)));
    return true;
}

void ResourceImageProvider::clearPinnedImages() {
    QMutexLocker lock(&pinnedMutex());
    pinnedCache().clear();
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

    QImage image;
    if (threadedRendering.load(std::memory_order_acquire)) {
        { QMutexLocker lock(&pinnedMutex());
          if (const QImage* pinned = pinnedCache().object(normalizedId.toUpper())) image = *pinned; }
        return finish(image);
    }
    // 运行期精灵优先：合成像（FL3.8 的
    // FACE_*）会往源 G 上反复画，这里必须拿**当前**像素，不能被 pin 的旧快照挡住。
    image = GraphicsStore::spriteImage(normalizedId);
    if (!image.isNull()) return finish(image);
    // An existing SpriteG with a disposed source is invalid, not a missing
    // registration. Neither a pinned copy nor a same-name CSV may revive it.
    if (GraphicsStore::hasRuntimeSprite(normalizedId)) {
        if (size) *size = QSize();
        return {};
    }
    // 精灵已经没了才退回 pin 住的像素：QUIT/RESETDATA 之后资源根与运行期精灵都
    // 清空了，但最后一屏仍要画出来（C# ConsoleImagePart 持有 cImage 的语义）。
    {
        QMutexLocker lock(&pinnedMutex());
        if (const QImage* pinned = pinnedCache().object(normalizedId.toUpper())) image = *pinned;
    }
    if (!image.isNull()) return finish(image);

    image = loadResourceImage(normalizedId);

    if (image.isNull()) {
        qCDebug(eraTrace) << "[render] 图片未命中" << normalizedId;
        if (size) *size = QSize();
        return QImage();
    }
    qCDebug(eraTrace) << "[render] 图片" << normalizedId << image.size();
    return finish(image);
}
