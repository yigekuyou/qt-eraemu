// SPDX-License-Identifier: GPL-3.0-or-later
#include "graphics_store.h"
#include "resource_image_provider.h"

#include <QElapsedTimer>
#include <QGuiApplication>
#include <QSet>
#include <QTextStream>

int main(int argc, char** argv) {
    QGuiApplication app(argc, argv);
    const auto args = app.arguments();
    const bool quick = args.contains(QStringLiteral("--check"));
    const int count = quick ? 4 : 64;
    const int edge = quick ? 32 : 512;
    const int passes = quick ? 2 : 6;
    const auto color = [](int i) { return QColor(i, 255 - i, 73); };
    QStringList names;
    ResourceImageProvider provider;
    ResourceImageProvider::setThreadedRendering(true);
    QElapsedTimer timer;
    timer.start();
    for (int i = 0; i < count; ++i) {
        names.append(QStringLiteral("generated_%1").arg(i));
        if (!GraphicsStore::gCreate(i, edge, edge) || !GraphicsStore::gClear(i, color(i))
            || !GraphicsStore::spriteCreate(names.at(i), i)) return 1;
    }
    const auto generated = timer.nsecsElapsed();
    timer.restart();
    for (int pass = 0; pass < passes; ++pass) {
        for (const auto& name : names)
            if (!ResourceImageProvider::pinImage(name)) return 1;
        for (int i = 0; i < count; ++i) {
            const QImage image = provider.requestImage(names.at(i), nullptr, {});
            if (image.size() != QSize(edge, edge) || image.pixelColor(edge - 1, edge - 1) != color(i)) return 1;
        }
    }
    const auto traversed = timer.nsecsElapsed();
    QSet<qint64> pixelKeys;
    qsizetype bytes = 0;
    const auto measure = [&](const QImage& image) {
        if (pixelKeys.contains(image.cacheKey())) return;
        pixelKeys.insert(image.cacheKey());
        bytes += image.sizeInBytes();
    };
    for (int i = 0; i < count; ++i) {
        measure(GraphicsStore::gImage(i));
        measure(provider.requestImage(names.at(i), nullptr, {}));
    }
    if (quick && bytes != qsizetype(count) * edge * edge * 4) return 1;

    // A write detaches G and does not mutate a snapshot already handed to Qt.
    const auto old = provider.requestImage(names.first(), nullptr, {});
    if (!GraphicsStore::gClear(0, Qt::red) || !ResourceImageProvider::pinImage(names.first())
        || old.pixelColor(0, 0) != color(0)) return 1;
    const QString crop = QStringLiteral("generated_crop");
    if (!GraphicsStore::spriteCreate(crop, 0, QRect(1, 1, 2, 3))
        || !ResourceImageProvider::pinImage(crop)) return 1;
    GraphicsStore::clearAll();
    const auto retained = provider.requestImage(names.first(), nullptr, {});
    const auto retainedCrop = provider.requestImage(crop, nullptr, {});
    if (retained.size() != QSize(edge, edge) || retained.pixelColor(0, 0) != QColor(Qt::red)
        || retainedCrop.size() != QSize(2, 3) || retainedCrop.pixelColor(1, 2) != QColor(Qt::red)) return 1;
    ResourceImageProvider::clearPinnedImages();
    if (!provider.requestImage(crop, nullptr, {}).isNull()) return 1;
    if (!quick) {
        // Five 64 MiB canvases exceed the provider's 256 MiB retention budget.
        // Drop each G after publication so only the snapshots own its pixels.
        constexpr int largeEdge = 4096;
        QStringList largeNames;
        for (int i = 0; i < 5; ++i) {
            const QString name = QStringLiteral("large_%1").arg(i);
            largeNames.append(name);
            if (!GraphicsStore::gCreate(i, largeEdge, largeEdge)
                || !GraphicsStore::gClear(i, color(i)) || !GraphicsStore::spriteCreate(name, i)
                || !ResourceImageProvider::pinImage(name) || !GraphicsStore::gDispose(i)) return 1;
        }
        if (!provider.requestImage(largeNames.first(), nullptr, {}).isNull()) return 1;
        for (int i = 1; i < largeNames.size(); ++i) {
            const QImage image = provider.requestImage(largeNames.at(i), nullptr, {});
            if (image.size() != QSize(largeEdge, largeEdge) || image.pixelColor(0, 0) != color(i)) return 1;
        }
        GraphicsStore::clearAll();
        ResourceImageProvider::clearPinnedImages();
    }
    ResourceImageProvider::setThreadedRendering(false);
    QTextStream(stdout) << "generated_ms=" << generated / 1000000.0
                        << " traverse_ms=" << traversed / 1000000.0
                        << " images=" << count << " passes=" << passes
                        << " unique_pixel_bytes=" << bytes << '\n';
}
