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
// ---------------------------------------------------------------------------
// test_resource_image.cpp
//
// 资源图服务（"image://emuera/<name>"）的名称解析单测（无 GUI）：
//   1. resources/ 优先于根目录
//   2. 未写扩展名时按 png/jpg/... 探测
//   3. 显式扩展名不追加
//   4. 去查询串 / 前导斜杠
//   5. requestImage 对存在/不存在文件的行为
//   6. 图集输出偏移（CSV 第 7/8 列）与「尺寸头回退」（Qt 解不了的 webp）
// ---------------------------------------------------------------------------

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QImage>
#include <QTemporaryDir>

#include "resource_image_provider.h"
#include "graphics_store.h"

static int g_failures = 0;

static void check(bool cond, const QString& what) {
    if (cond) qDebug().noquote() << "  [ok ]" << what;
    else { qDebug().noquote() << "  [FAIL]" << what; ++g_failures; }
}

static void writeImage(const QString& path) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QImage img(4, 4, QImage::Format_ARGB32);
    img.fill(Qt::red);
    img.save(path);
}

// 34 字节的 VP8L「全透明 180x180」webp —— 与 eraTW 的 resources/ダミー.webp
// 逐字节相同。Qt 的 webp 解码器读不了它（libwebp 可以），所以它同时是
// 「尺寸头回退」的夹具。
static const unsigned char kLosslessTransparentWebp[] = {
    0x52, 0x49, 0x46, 0x46, 0x1a, 0x00, 0x00, 0x00, 0x57, 0x45, 0x42, 0x50,
    0x56, 0x50, 0x38, 0x4c, 0x0d, 0x00, 0x00, 0x00, 0x2f, 0xb3, 0xc0, 0x2c,
    0x10, 0x07, 0x10, 0x11, 0x11, 0x88, 0x88, 0xfe, 0x07, 0x00};

// 36 字节的 VP8L「4×4 纯品红」webp。Qt 的 libqwebp 同样读不了它，libwebp 能读。
// 它是「图像覆盖」修正的守卫：Qt 解不了时**不能**退化成全透明（那会让精灵图
// 拼接缺块、差分/特效画不出来），必须直连 libwebp 解出真像素。
static const unsigned char kLosslessSolidMagentaWebp[] = {
    0x52, 0x49, 0x46, 0x46, 0x1c, 0x00, 0x00, 0x00, 0x57, 0x45, 0x42, 0x50,
    0x56, 0x50, 0x38, 0x4c, 0x10, 0x00, 0x00, 0x00, 0x2f, 0x03, 0xc0, 0x00,
    0x00, 0x07, 0x10, 0xfd, 0xef, 0x7f, 0xff, 0x03, 0x11, 0xd1, 0xff, 0x00};

static QStringList g_resourceWarnings;

static void testDuplicateSprites() {
    QTemporaryDir dir;
    check(dir.isValid(), "create duplicate sprite fixture");
    if (!dir.isValid()) return;
    const QString firstImage = dir.filePath("resources/A/face.png");
    const QString secondImage = dir.filePath("resources/B/face.png");
    writeImage(firstImage);
    writeImage(secondImage);
    QImage blue(4, 4, QImage::Format_ARGB32);
    blue.fill(Qt::blue);
    check(blue.save(secondImage), "write distinct pixels for same-basename source images");
    const QString firstCsv = dir.filePath("resources/A/list.csv");
    const QString secondCsv = dir.filePath("resources/B/list.csv");
    {
        QFile file(firstCsv);
        check(file.open(QIODevice::WriteOnly), "create first sprite CSV");
        file.write("; comment\n\nFace,face.png,0,0,2,3,1,2\n"
                   "FACE,../B/face.png,0,0,1,1,7,8\n");
    }
    {
        QFile file(secondCsv);
        check(file.open(QIODevice::WriteOnly), "create second sprite CSV");
        file.write("face,face.png,0,0,1,1,7,8\n"
                   "FACE,face.png\nSECOND,face.png,0,0,3,2\n");
    }
    const auto captureWarnings = [](QtMsgType type, const QMessageLogContext&, const QString& message) {
        if (type == QtWarningMsg) g_resourceWarnings.append(message);
    };
    g_resourceWarnings.clear();
    const QtMessageHandler previous = qInstallMessageHandler(captureWarnings);
    ResourceImageProvider::setRoot(dir.path());
    qInstallMessageHandler(previous);
    check(ResourceImageProvider::staticSpriteCount() == 2,
          "case-insensitive duplicate sprite names keep one entry, and loading continues");
    check(g_resourceWarnings.size() == 3, "each same-file or cross-file duplicate emits one warning");
    const QStringList locations = {firstCsv + ":4", secondCsv + ":1", secondCsv + ":2"};
    for (qsizetype i = 0; i < locations.size(); ++i) {
        check(i < g_resourceWarnings.size() && g_resourceWarnings.at(i).contains(locations.at(i))
                  && g_resourceWarnings.at(i).contains("FACE")
                  && g_resourceWarnings.at(i).contains(QStringLiteral("保留首次定义")),
              "duplicate warning identifies skipped CSV line and sprite: " + locations.at(i));
    }
    ResourceImageProvider provider;
    for (const QString& name : {QStringLiteral("Face"), QStringLiteral("face"), QStringLiteral("FACE")}) {
        int x = 0, y = 0, width = 0, height = 0;
        check(ResourceImageProvider::hasResource(name)
                  && ResourceImageProvider::spriteOffset(name, x, y) && x == 1 && y == 2
                  && ResourceImageProvider::intrinsicSize(name, width, height) && width == 2 && height == 3,
              "first sprite rectangle and offsets survive duplicates for " + name);
        const QImage image = provider.requestImage(name, nullptr, {});
        check(image.size() == QSize(2, 3) && image.pixelColor(0, 0) == QColor(Qt::red),
              "first sprite pixels survive duplicates for " + name);
    }
    const QImage second = provider.requestImage("second", nullptr, {});
    check(second.size() == QSize(3, 2) && second.pixelColor(0, 0) == QColor(Qt::blue),
          "distinct sprite loads the same-basename image relative to its own CSV directory");
    for (int repeat = 0; repeat < 2; ++repeat) {
        const QImage first = provider.requestImage("A/face.png", nullptr, {});
        const QImage other = provider.requestImage("B/face.png", nullptr, {});
        check(!first.isNull() && first.pixelColor(0, 0) == QColor(Qt::red)
                  && !other.isNull() && other.pixelColor(0, 0) == QColor(Qt::blue),
              "file and sprite cache hits preserve paths for same-basename image files");
    }
    check(QFile::remove(firstCsv), "remove first CSV before explicit reload");
    g_resourceWarnings.clear();
    const QtMessageHandler beforeReload = qInstallMessageHandler(captureWarnings);
    ResourceImageProvider::reloadAtlas();
    qInstallMessageHandler(beforeReload);
    const QImage reloaded = provider.requestImage("Face", nullptr, {});
    check(g_resourceWarnings.size() == 1 && reloaded.size() == QSize(1, 1)
              && reloaded.pixelColor(0, 0) == QColor(Qt::blue),
          "reload rebuilds first-wins definitions and invalidates old cached pixels");
    ResourceImageProvider::setRoot(QString());
}

int main(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);

    qDebug() << "ResourceImageProvider test";
    qDebug() << "==========================";

    QTemporaryDir dir;
    const QString root = dir.path();
    writeImage(QDir(root).filePath(QStringLiteral("resources/face_01.png")));
    writeImage(QDir(root).filePath(QStringLiteral("bg.jpg")));
    writeImage(QDir(root).filePath(QStringLiteral("resources/icon.bmp")));
    writeImage(QDir(root).filePath(QStringLiteral("resources/服_笑顔.webp")));
    writeImage(QDir(root).filePath(QStringLiteral("resources/title.webp")));
    {
        QFile atlas(QDir(root).filePath(QStringLiteral("resources/list.csv")));
        if (atlas.open(QIODevice::WriteOnly | QIODevice::Text))
            atlas.write(QByteArrayLiteral("TW_title004,title.webp,0,1,2,2\n"));
    }
    // 图集里的输出偏移（第 7/8 列）+ 一个 Qt 解不了的全透明 webp。
    // 注意：图集清单是按 root 缓存的，所有夹具必须在第一次 setRoot() 之前写好。
    const QString webpPath = QDir(root).filePath(QStringLiteral("resources/transparent.webp"));
    {
        QFile webp(webpPath);
        if (webp.open(QIODevice::WriteOnly))
            webp.write(reinterpret_cast<const char*>(kLosslessTransparentWebp),
                       int(sizeof(kLosslessTransparentWebp)));
    }
    // 4×4 纯品红 VP8L：Qt 读不了，libwebp 能读 -> 用来守卫「解出真像素」。
    const QString solidPath = QDir(root).filePath(QStringLiteral("resources/solid.webp"));
    {
        QFile webp(solidPath);
        if (webp.open(QIODevice::WriteOnly))
            webp.write(reinterpret_cast<const char*>(kLosslessSolidMagentaWebp),
                       int(sizeof(kLosslessSolidMagentaWebp)));
    }
    {
        QFile atlas(QDir(root).filePath(QStringLiteral("resources/offset.csv")));
        if (atlas.open(QIODevice::WriteOnly | QIODevice::Text)) {
            atlas.write("part,title.webp,0,0,2,2,3,2\n");        // 带偏移
            atlas.write("plain,title.webp,0,0,2,2\n");           // 6 列：无偏移
            atlas.write("plainzero,title.webp,0,0,2,2,0,0\n");   // 显式 (0,0)
            atlas.write("transparent,transparent.webp\n");       // 尺寸头回退
        }
    }

    qDebug() << "\n1) 资源名解析";
    check(ResourceImageProvider::resolvePath(QStringLiteral("face_01"), root)
              == QDir(root).filePath(QStringLiteral("resources/face_01.png")),
          "resources/ 优先 + 探测 .png");
    check(ResourceImageProvider::resolvePath(QStringLiteral("bg"), root)
              == QDir(root).filePath(QStringLiteral("bg.jpg")),
          "根目录回退 + 探测 .jpg");
    check(ResourceImageProvider::resolvePath(QStringLiteral("bg.jpg"), root)
              == QDir(root).filePath(QStringLiteral("bg.jpg")),
          "显式扩展名不追加");
    check(ResourceImageProvider::resolvePath(QStringLiteral("/icon.bmp"), root)
              == QDir(root).filePath(QStringLiteral("resources/icon.bmp")),
          "前导斜杠 + 显式 .bmp");
    check(ResourceImageProvider::resolvePath(QStringLiteral("face_01.png?x=1"), root)
              == QDir(root).filePath(QStringLiteral("resources/face_01.png")),
          "去查询串");
    check(ResourceImageProvider::resolvePath(QStringLiteral("%E6%9C%8D_%E7%AC%91%E9%A1%94"), root)
              == QDir(root).filePath(QStringLiteral("resources/服_笑顔.webp")),
          "URL 编码的日文资源名");
    check(ResourceImageProvider::resolvePath(QStringLiteral("nope"), root).isEmpty(),
          "不存在的资源 -> 空");
    check(ResourceImageProvider::resolvePath(QStringLiteral("face_01"), QString()).isEmpty(),
          "根目录为空 -> 空");

    ResourceImageProvider::setRoot(root);
    {
        QFile atlas(QDir(root).filePath(QStringLiteral("resources/reload.csv")));
        check(atlas.open(QIODevice::WriteOnly), "create late atlas");
        atlas.write("late,title.webp,0,0,1,1\n"); atlas.close();
        check(!ResourceImageProvider::hasResource(QStringLiteral("late")), "lookup does not parse late CSV");
        ResourceImageProvider::reloadAtlas();
        check(ResourceImageProvider::hasResource(QStringLiteral("late")), "explicit reload sees external CSV");
        atlas.remove();
        check(ResourceImageProvider::hasResource(QStringLiteral("late")), "loaded atlas survives CSV removal");
        ResourceImageProvider::reloadAtlas();
        check(!ResourceImageProvider::hasResource(QStringLiteral("late")), "reload removes stale atlas");
    }
    qDebug() << "\n2) requestImage";
    {
        ResourceImageProvider::setRoot(root);
        ResourceImageProvider prov;
        QSize atlasSize;
        const QImage atlasImage = prov.requestImage(QStringLiteral("TW_title004"), &atlasSize, QSize());
        check(!atlasImage.isNull(), "list.csv 图集资源返回有效图片");
        check(atlasSize == QSize(2, 2), "图集资源按 CSV 裁剪尺寸");
    }
    {
        // 固有尺寸：`<img src='X'>` 不带 width/height 时排版要用它，否则图片会被
        // 当成「一个字号见方」压成小方块（eraTW 标题画面 35 张 1041×16 条图曾如此）。
        ResourceImageProvider::setRoot(root);
        int w = 0, h = 0;
        check(ResourceImageProvider::intrinsicSize(QStringLiteral("TW_title004"), w, h)
                  && w == 2 && h == 2,
              "图集资源固有尺寸取自 list.csv 的矩形");
        w = h = 0;
        check(ResourceImageProvider::intrinsicSize(QStringLiteral("face_01"), w, h)
                  && w == 4 && h == 4,
              "独立图片固有尺寸取自文件实际大小");
        w = h = 0;
        check(!ResourceImageProvider::intrinsicSize(QStringLiteral("ghost"), w, h),
              "不存在的资源 -> false");
    }
    {
        ResourceImageProvider::setRoot(root);
        ResourceImageProvider prov;
        QSize size;
        const QImage img = prov.requestImage(QStringLiteral("face_01"), &size, QSize());
        check(!img.isNull(), "已存在资源返回有效 QImage");
        check(size == QSize(4, 4), "size 出参 == 4x4");

        QSize size2;
        const QImage missing = prov.requestImage(QStringLiteral("ghost"), &size2, QSize());
        check(missing.isNull(), "不存在资源返回空 QImage");

        QSize size3;
        const QImage scaled = prov.requestImage(QStringLiteral("face_01"), &size3, QSize(2, 2));
        check(scaled.width() == 2 && scaled.height() == 2, "按 requestedSize 缩放为 2x2");
    }

    qDebug() << "\n3) 图集输出偏移（CSV 第 7/8 列 = C# SpriteF.DestBasePosition）";
    {
        ResourceImageProvider::setRoot(root);
        int x = -1, y = -1;
        check(ResourceImageProvider::spriteOffset(QStringLiteral("part"), x, y) && x == 3 && y == 2,
              "带第 7/8 列的条目 -> (3,2)");
        x = y = -1;
        check(ResourceImageProvider::spriteOffset(QStringLiteral("plain"), x, y) && x == 0 && y == 0,
              "只有 6 列（旧写法）-> (0,0)");
        x = y = -1;
        check(ResourceImageProvider::spriteOffset(QStringLiteral("plainzero"), x, y) && x == 0 && y == 0,
              "显式 (0,0) -> (0,0)");
        x = y = -1;
        check(!ResourceImageProvider::spriteOffset(QStringLiteral("ghost"), x, y),
              "不是图集条目 -> false");
    }

    qDebug() << "\n4) 尺寸头回退（Qt 解不了的 34 字节全透明 webp）";
    {
        ResourceImageProvider::setRoot(root);
        // 前提：Qt 的 webp 解码器确实读不了它（C# 走 libwebp 直连能读）。
        const QImage direct(webpPath);
        if (!direct.isNull())
            qDebug() << "  [note] 本机 Qt 能解码该 webp，用例退化为普通解码路径";
        else
            check(true, "前提成立：QImage 直接读该 webp 失败");

        const QImage fallback = ResourceImageProvider::loadImageFile(webpPath);
        check(fallback.size() == QSize(180, 180), "按文件头（VP8L）回退出 180x180");
        check(!fallback.isNull() && qAlpha(fallback.pixel(0, 0)) == 0, "回退图是全透明");
        check(ResourceImageProvider::loadImageFile(QStringLiteral("/no/such/file.png")).isNull(),
              "不存在的路径 -> 空图");
        int w = 0, h = 0;
        check(ResourceImageProvider::intrinsicSize(QStringLiteral("transparent"), w, h)
                  && w == 180 && h == 180,
              "intrinsicSize 走回退 -> SPRITEWIDTH/SPRITEHEIGHT 得 180");
        // 正常图不能被回退逻辑影响
        const QImage ok = ResourceImageProvider::loadImageFile(
            QDir(root).filePath(QStringLiteral("resources/face_01.png")));
        check(ok.size() == QSize(4, 4), "能解码的图照常返回原图（4x4）");

        // 关键：Qt 解不了的 webp 里有**内容非透明**的（4×4 纯品红）。若只做
        // 「按文件头回退全透明」，这里会得到一块透明 —— 合成立绘/差分特效就会
        // 缺块。修正后应直连 libwebp 解出真像素（对齐 C# WebPWrapper）。
        const QImage directSolid(solidPath);
        if (!directSolid.isNull())
            qDebug() << "  [note] 本机 Qt 能解码纯色 webp，用例退化为普通解码路径";
        else
            check(true, "前提成立：QImage 直接读纯色 webp 失败");
        const QImage solid = ResourceImageProvider::loadImageFile(solidPath);
        check(solid.size() == QSize(4, 4), "纯色 webp 解出 4x4（不是 0x0）");
        check(!solid.isNull() && qAlpha(solid.pixel(0, 0)) != 0,
              "纯色 webp 解出不透明像素（未退化成全透明 = 图像内容没丢）");
        check(!solid.isNull() && solid.pixel(0, 0) == 0xFFFF00FFu,
              "纯色 webp 像素 = 品红 0xFFFF00FF（真解码）");
    }

    qDebug() << "\n6) 解码 / 裁切缓存（第二次起不再读盘）";
    {
        // eraTW 的立绘 / 地图合成一屏要做几十~上百次 GDRAWSPRITE。以前
        // loadImageFile 每次都 QImage::load(path)，等于**每次**都把整张图集 PNG
        // 从磁盘重新解码再 copy 子矩形；「外出」那段 42×128=5376 格的
        // DRAW_COLOREDMAP 重画是主要受害者。缓存后第二次起不再读盘 —— 用
        // 「先加载、删掉源文件、再加载仍能取到」来判定（没有缓存必然拿到空图）。
        const QString p = QDir(root).filePath(QStringLiteral("resources/face_01.png"));
        const QImage first = ResourceImageProvider::loadImageFile(p);
        check(!first.isNull(), "loadImageFile 首次加载成功");
        check(QFile::remove(p), "缓存测试：删除源文件");
        const QImage again = ResourceImageProvider::loadImageFile(p);
        check(!again.isNull() && again.size() == first.size(),
              "loadImageFile 第二次命中解码缓存（源文件已删仍可取出）");
    }
    {
        // 图集精灵的**裁切结果**也缓存（否则每次都要重新解码整张图集再 copy）
        const QString p = QDir(root).filePath(QStringLiteral("resources/transparent.webp"));
        const QImage first = ResourceImageProvider::loadResourceImage(QStringLiteral("transparent"));
        check(!first.isNull(), "loadResourceImage 首次取图集精灵成功");
        check(QFile::remove(p), "缓存测试：删除图集源文件");
        const QImage again = ResourceImageProvider::loadResourceImage(QStringLiteral("transparent"));
        check(!again.isNull() && again.size() == first.size(),
              "loadResourceImage 第二次命中裁切缓存（图集源文件已删仍可取出）");
    }

    qDebug() << "\n7) 区块取图钉住（C# ConsoleImagePart 的 cImage 语义：QUIT/RESETDATA 卸载资源后仍要画）";
    {
        // 场景：QUIT -> closeGame() 会 ResourceImageProvider::setRoot("")
        // （清图集/解码缓存）+ GraphicsStore::clearAll()（清运行期精灵），而
        // 最后一屏的 <img> 区块仍留在窗口上。QML 是**异步按名取图**，所以
        // 区块生成时必须先把像素钉住，否则就是那 5 条
        // 「QML Image: Failed to get image from provider」。
        QTemporaryDir dir2;
        const QString root2 = dir2.path();
        writeImage(QDir(root2).filePath(QStringLiteral("resources/pinned.png")));
        ResourceImageProvider::setRoot(root2);
        ResourceImageProvider prov;
        QSize size;
        check(!prov.requestImage(QStringLiteral("pinned"), &size, QSize()).isNull(),
              "钉住前：资源根在位时可取图");

        check(ResourceImageProvider::pinImage(QStringLiteral("pinned")),
              "pinImage 返回值：解析到资源 -> true（ConsoleBackend 据此决定是否报缺图）");
        ResourceImageProvider::setRoot(QString());        // 模拟 QUIT/closeGame 卸载资源
        const QImage afterQuit = prov.requestImage(QStringLiteral("pinned"), &size, QSize());
        check(!afterQuit.isNull() && afterQuit.size() == QSize(4, 4),
              "QUIT 后：钉住的静态资源仍可取图（不再 Failed to get image）");
        check(!afterQuit.isNull() && afterQuit.pixel(0, 0) == qRgb(255, 0, 0),
              "QUIT 后：钉住的像素内容正确（红 4x4）");

        ResourceImageProvider::clearPinnedImages();       // 控制台清屏
        check(prov.requestImage(QStringLiteral("pinned"), &size, QSize()).isNull(),
              "清屏后：钉住的副本已释放（不常驻）");
        check(!ResourceImageProvider::pinImage(QStringLiteral("no_such_resource")),
              "pinImage 返回值：解析不到 -> false（唯一消费者据此报 [img] 诊断）");
    }
    {
        // 运行期精灵（SPRITECREATE）：C# 的 ConsoleImagePart 同样持有像素，
        // 于是 RESETDATA（本移植 GraphicsStore::clearAll）之后已显示的区块仍要能画。
        ResourceImageProvider::setRoot(QString());
        GraphicsStore::gCreate(9001, 4, 4);
        GraphicsStore::gClear(9001, QColor(0, 128, 255));
        GraphicsStore::spriteCreate(QStringLiteral("pinned_sprite"), 9001);
        check(ResourceImageProvider::pinImage(QStringLiteral("pinned_sprite")),
              "运行期精灵同样能钉住（pinImage 返回 true）");
        GraphicsStore::clearAll();                        // 模拟 RESETDATA
        ResourceImageProvider prov;
        QSize size;
        const QImage after = prov.requestImage(QStringLiteral("pinned_sprite"), &size, QSize());
        check(!after.isNull() && after.size() == QSize(4, 4),
              "RESETDATA 后：钉住的运行期精灵仍可取图");
        check(!after.isNull() && after.pixel(0, 0) == qRgb(0, 128, 255),
              "RESETDATA 后：钉住的精灵像素正确");
        GraphicsStore::clearAll();
    }

    {
        // A registered SpriteG with disposed G must not fall back to pinned pixels.
        QTemporaryDir shadowRoot;
        writeImage(shadowRoot.filePath("resources/live_provider.png"));
        ResourceImageProvider::setRoot(shadowRoot.path());
        ResourceImageProvider::clearPinnedImages();
        GraphicsStore::gCreate(9002, 2, 2);
        GraphicsStore::gClear(9002, Qt::red);
        GraphicsStore::spriteCreate("live_provider", 9002);
        check(ResourceImageProvider::pinImage("live_provider"), "pin live provider sprite");
        ResourceImageProvider prov;
        QSize size;
        GraphicsStore::gClear(9002, Qt::blue);
        check(prov.requestImage("live_provider", &size, {}).pixelColor(0, 0) == QColor(Qt::blue),
              "provider reads changed G instead of pinned red pixels");
        GraphicsStore::gClear(9002, Qt::transparent);
        check(prov.requestImage("live_provider", &size, {}).pixelColor(0, 0).alpha() == 0,
              "provider reads transparent GCLEAR instead of pinned pixels");
        GraphicsStore::gDispose(9002);
        check(prov.requestImage("live_provider", &size, {}).isNull() && size.isEmpty(),
              "GDISPOSE invalidates provider output even with a pinned snapshot");
        int width = -1, height = -1;
        check(ResourceImageProvider::hasResource("live_provider")
                  && !ResourceImageProvider::intrinsicSize("live_provider", width, height),
              "disposed runtime sprite shadows same-name static resource dimensions");
        GraphicsStore::gCreate(9002, 2, 2);
        GraphicsStore::gClear(9002, Qt::green);
        check(prov.requestImage("live_provider", &size, {}).pixelColor(0, 0) == QColor(Qt::green),
              "recreated G restores provider output with new pixels");
        GraphicsStore::spriteDispose("live_provider");
        GraphicsStore::gDispose(9002);
        ResourceImageProvider::clearPinnedImages();
        ResourceImageProvider::setRoot(QString());
    }

    qDebug() << "\n8) RESOURCES / 混合大小写目录（Linux 上兼容 Windows 游戏素材布局）";
    for (const QString& directory : {QStringLiteral("RESOURCES"), QStringLiteral("ReSoUrCeS")}) {
        QTemporaryDir assets;
        check(assets.isValid(), "建立大小写资源夹具");
        if (!assets.isValid()) continue;
        const QString resources = assets.filePath(directory);
        writeImage(QDir(resources).filePath(QStringLiteral("title.png")));
        writeImage(QDir(resources).filePath(QStringLiteral("nested/part.png")));
        writeImage(QDir(resources).filePath(QStringLiteral("direct.PNG")));
        writeImage(assets.filePath(QStringLiteral("title.png")));
        writeImage(assets.filePath(QStringLiteral("fallback.png")));
        QFile atlas(QDir(resources).filePath(QStringLiteral("list.csv")));
        check(atlas.open(QIODevice::WriteOnly), "建立大写目录图集清单");
        atlas.write("TITLE,TITLE.PNG,0,0,3,2\n");
        atlas.close();
        QFile nested(QDir(resources).filePath(QStringLiteral("nested/parts.CSV")));
        check(nested.open(QIODevice::WriteOnly), "建立嵌套图集清单");
        nested.write(QStringLiteral("部件,PART.PNG,1,1,2,2\n").toUtf8());
        nested.close();

        check(ResourceImageProvider::resolvePath(QStringLiteral("title"), assets.path())
                  == QDir(resources).filePath(QStringLiteral("title.png")),
              directory + " 显式根解析仍优先资源目录");
        ResourceImageProvider::setRoot(assets.path());
        check(ResourceImageProvider::staticSpriteCount() == 2,
              directory + " 递归装载 CSV（含大写扩展名）");
        check(ResourceImageProvider::hasResource(QStringLiteral("TITLE")),
              directory + " TITLE 注册为静态精灵");
        int w = 0, h = 0;
        check(ResourceImageProvider::intrinsicSize(QStringLiteral("TITLE"), w, h)
                  && w == 3 && h == 2,
              directory + " TITLE 固有尺寸取图集矩形");
        ResourceImageProvider provider;
        QSize size;
        const QImage title = provider.requestImage(QStringLiteral("TITLE"), &size, QSize());
        check(size == QSize(3, 2) && !title.isNull() && title.pixelColor(0, 0) == QColor(Qt::red),
              directory + " provider 返回裁切后的真实像素");
        const QImage part = provider.requestImage(QStringLiteral("部件"), &size, QSize());
        check(size == QSize(2, 2) && !part.isNull() && part.pixelColor(0, 0) == QColor(Qt::red),
              directory + " 嵌套 CSV 图片相对其所在目录解析");
        check(ResourceImageProvider::resolvePath(QStringLiteral("title"))
                  == QDir(resources).filePath(QStringLiteral("title.png")),
              directory + " 默认根直接文件解析");
        check(ResourceImageProvider::resolvePath(QStringLiteral("fallback"))
                  == assets.filePath(QStringLiteral("fallback.png")),
              directory + " 缺图仍回退根目录");
        check(GraphicsStore::gCreateFromFile(9200, QStringLiteral("DIRECT.png")),
              directory + " GCREATEFROMFILE 可读取直接文件");
        check(GraphicsStore::gImage(9200).size() == QSize(4, 4),
              directory + " GCREATEFROMFILE 返回原始尺寸");
        GraphicsStore::clearAll();
    }
    ResourceImageProvider::setRoot(QString());

    qDebug() << "\n9) CSV 精灵名重复：保留首次定义并警告（C# 语义）";
    testDuplicateSprites();

    qDebug() << "\n==========================";
    if (g_failures == 0) {
        qDebug() << "[SUCCESS] resource-image tests passed";
        return 0;
    }
    qDebug() << "[FAILURE]" << g_failures << "check(s) failed";
    return 1;
}
