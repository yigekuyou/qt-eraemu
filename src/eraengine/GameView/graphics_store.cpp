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
#include "graphics_store.h"
#include "image_operation_queue.h"

#include "resource_image_provider.h"

#include <QDebug>
#include <cmath>
#include <algorithm>
#include <cstring>
#include <QGuiApplication>
#include <QPainter>
#include <QPolygonF>
#include <QSet>
#include <limits>

namespace {
QHash<int, QImage>& gImages() {
    static QHash<int, QImage> store;
    return store;
}
QHash<QString, GraphicsStore::Sprite>& sprites() {
    static QHash<QString, GraphicsStore::Sprite> store;   // 键统一大写（ICVariable）
    return store;
}
// 像素被改动过的运行期精灵名（大写）。合并窗口 = 一次模型刷新。
QSet<QString>& dirtySprites() {
    static QSet<QString> store;
    return store;
}
void markSpriteNameDirty(const QString& key) {
    const bool wasClean = dirtySprites().isEmpty();
    dirtySprites().insert(key);
    if (wasClean) emit GraphicsStore::instance().spritePixelsDirty();
}
// 静态资源（CSV 精灵）被 SPRITESETPOS/SPRITEMOVE 改过的位置。
QHash<QString, QPoint>& spritePosOverrides() {
    static QHash<QString, QPoint> store;   // 键统一大写
    return store;
}

struct GExtra {
    QHash<int, GraphicsStore::PenState> pen;
    QHash<int, GraphicsStore::BrushState> brush;
    QHash<int, GraphicsStore::FontState> font;
    QHash<int, QPolygonF> polygonPoints;
    QList<GraphicsStore::CbgLayer> cbg;
    QHash<QString, GraphicsStore::Anime> anime;   // 键统一大写
};
GExtra& gExtra() {
    static GExtra store;
    return store;
}
QPen drawingPen(const GraphicsStore::PenState& ps, const QColor& fallbackColor) {
    QPen pen(ps.valid ? ps.color : fallbackColor);
    pen.setWidth(ps.valid ? qMax(1, ps.width) : 1);
    // System.Drawing.Drawing2D.DashStyle：0=Solid 1=Dash 2=Dot 3=DashDot 4=DashDotDot
    switch (ps.dashStyle) {
    case 1: pen.setStyle(Qt::DashLine); break;
    case 2: pen.setStyle(Qt::DotLine); break;
    case 3: pen.setStyle(Qt::DashDotLine); break;
    case 4: pen.setStyle(Qt::DashDotDotLine); break;
    default: pen.setStyle(Qt::SolidLine); break;
    }
    // DashCap：0=Flat 2=Round 3=Triangle（GDI+ 枚举，1 未定义）
    if (ps.dashCap == 2) pen.setCapStyle(Qt::RoundCap);
    else if (ps.dashCap == 3) pen.setCapStyle(Qt::SquareCap);
    else pen.setCapStyle(Qt::FlatCap);
    return pen;
}
} // namespace

GraphicsStore& GraphicsStore::instance() {
    static GraphicsStore store;
    return store;
}

void GraphicsStore::markSpriteDirty(int gId) {
    const bool wasClean = dirtySprites().isEmpty();
    for (auto it = sprites().constBegin(); it != sprites().constEnd(); ++it) {
        if (it->ownedImage.isNull() && it->sourceGId == gId)
            dirtySprites().insert(it.key());
    }
    for (auto it = gExtra().anime.cbegin(); it != gExtra().anime.cend(); ++it) {
        if (std::any_of(it->frames.cbegin(), it->frames.cend(), [gId](const auto& frame) { return frame.gId == gId; }))
            dirtySprites().insert(it.key());
    }
    if (wasClean && !dirtySprites().isEmpty()) emit instance().spritePixelsDirty();
}

bool GraphicsStore::hasDirtySprites() {
    imageops::complete();
    return !dirtySprites().isEmpty();
}

QStringList GraphicsStore::takeDirtySpriteNames() {
    imageops::complete();
    QStringList out(dirtySprites().constBegin(), dirtySprites().constEnd());
    dirtySprites().clear();
    out.sort();
    return out;
}

bool GraphicsStore::hasRuntimeSprite(const QString& name) {
    return sprite(name) != nullptr || gExtra().anime.contains(name.toUpper());
}

bool GraphicsStore::gCreate(int id, int width, int height) {
    imageops::complete();
    if (gCreated(id)) return false;
    if (width <= 0 || height <= 0 || width > 8192 || height > 8192) return false;
    QImage image(width, height, QImage::Format_ARGB32);
    if (image.isNull()) return false;
    image.fill(Qt::transparent);
    gImages().insert(id, image);
    markSpriteDirty(id);
    return true;
}

bool GraphicsStore::gCreateFromFile(int id, const QString& resourceName) {
    imageops::complete();
    if (gImages().contains(id)) return false;   // C#：已存在的 G 不重建
    const QString path = ResourceImageProvider::resolvePath(resourceName);
    if (path.isEmpty()) return false;
    // loadImageFile：Qt 解不了的图（eraTW 的 34 字节全透明 ダミー.webp）也要拿到尺寸
    QImage image = ResourceImageProvider::loadImageFile(path);
    if (image.isNull()) return false;
    gImages().insert(id, image.convertToFormat(QImage::Format_ARGB32));
    markSpriteDirty(id);
    return true;
}

bool GraphicsStore::gDispose(int id) {
    imageops::complete();
    if (!gImages().remove(id)) return false;
    gExtra().pen.remove(id);
    gExtra().brush.remove(id);
    gExtra().font.remove(id);
    gExtra().polygonPoints.remove(id);
    markSpriteDirty(id);
    return true;
}

bool GraphicsStore::gCreated(int id) {
    return gImages().contains(id);
}

// These writes can return the exact result before touching pixels. Creation,
// disposal and reads use the synchronous FIFO path, so the validated canvas
// and its geometry survive until the queued write runs.
bool GraphicsStore::gClear(int id, const QColor& color) {
    if (!gImages().contains(id)) return false;
    imageops::submit([id, color] {
        gImages()[id].fill(color.isValid() ? color : QColor(0, 0, 0, 0));
        markSpriteDirty(id);
    });
    return true;
}

bool GraphicsStore::gClearRectangle(int id, const QColor& color, const QRect& rect) {
    const auto it = gImages().constFind(id);
    if (it == gImages().cend()) return false;
    const QRect clipped = rect.intersected(it->rect());
    if (clipped.isEmpty()) return true;
    const QRgb rgba = color.rgba();
    imageops::submit([id, clipped, rgba] {
        // Replace straight ARGB bytes, including hidden RGB at alpha zero.
        auto& image = gImages()[id];
        for (int y = clipped.top(); y <= clipped.bottom(); ++y) {
            auto* row = reinterpret_cast<QRgb*>(image.scanLine(y));
            std::fill_n(row + clipped.left(), clipped.width(), rgba);
        }
        markSpriteDirty(id);
    });
    return true;
}

bool GraphicsStore::gSetColor(int id, const QColor& color, int x, int y) {
    const auto it = gImages().constFind(id);
    if (it == gImages().cend() || !it->rect().contains(x, y)) return false;
    imageops::submit([id, color, x, y] {
        // Keep straight ARGB bytes: SetPixel must preserve even transparent RGB.
        gImages()[id].setPixelColor(x, y, color);
        markSpriteDirty(id);
    });
    return true;
}

bool GraphicsStore::gFillRectangle(int id, const QColor& color, const QRect& rect) {
    if (!gImages().contains(id)) return false;
    imageops::submit([id, color, rect] {
        {
            QPainter painter(&gImages()[id]);
            painter.fillRect(rect, color);
        }
        markSpriteDirty(id);
    });
    return true;
}

bool GraphicsStore::gDrawImage(int id, const QImage& src, const QRect& destRect,
                               const float colorMatrix[5][5]) {
    if (!gImages().contains(id) || src.isNull()) return false;
    // The matrix usually lives on the evaluator's stack. Copy it and hold the
    // source by value so the job never reaches back into the evaluator.
    const auto paint = [id, destRect](QImage drawn, const float matrix[5][5]) {
        if (matrix) applyColorMatrix(drawn, matrix);
        {
            QPainter painter(&gImages()[id]);
            painter.setRenderHint(QPainter::SmoothPixmapTransform);
            painter.drawImage(destRect, drawn);
        }
        markSpriteDirty(id);
    };
    // Bound retained source pixels as well as the number of jobs. Large
    // images take the synchronous path in the same FIFO.
    if (src.sizeInBytes() > 4 * 1024 * 1024) {
        imageops::invoke([&] { paint(src, colorMatrix); });
    } else if (colorMatrix) {
        struct Matrix { float values[5][5]; } matrix;
        std::memcpy(matrix.values, colorMatrix, sizeof(matrix.values));
        imageops::submit([paint, src, matrix] { paint(src, matrix.values); });
    } else {
        imageops::submit([paint, src] { paint(src, nullptr); });
    }
    return true;
}

bool GraphicsStore::gDrawG(int id, int srcId, const QRect& destRect, const QRect& srcRect,
                           const float colorMatrix[5][5]) {
    const QImage src = gImage(srcId);
    if (src.isNull()) return false;
    const QRect rect = srcRect.isNull() ? src.rect() : srcRect;
    return gDrawImage(id, src.copy(rect), destRect, colorMatrix);
}

QImage GraphicsStore::gImage(int id) {
    imageops::complete();
    return gImages().value(id);
}

int GraphicsStore::spriteDisposeAll(bool delCsvImage) {
    imageops::complete();
    const int runtime = sprites().size() + gExtra().anime.size();
    // C#：delCsv -> imageDictionary.Clear()（运行期 + CSV）返回 **总条数**；
    //     否则 imageDictionary = new(resourceImageDictionary)，返回 **运行期条数**
    //     （= sprites - csprites）。
    sprites().clear();
    gExtra().anime.clear();
    dirtySprites().clear();
    if (!delCsvImage) return runtime;
    const int statics = ResourceImageProvider::staticSpriteCount();
    ResourceImageProvider::clearAtlas();
    return runtime + statics;
}

bool GraphicsStore::spriteCreate(const QString& name, int gId, const QRect& rect,
                                 const QPoint& offset, const QSize& destSize) {
    imageops::complete();
    if (name.isEmpty() || spriteCreated(name)) return false;
    const QImage src = gImage(gId);
    if (src.isNull()) return false;   // C#：G 未建立 -> 0
    Sprite sprite;
    sprite.sourceGId = gId;
    sprite.sourceRect = rect.isNull() ? src.rect() : rect;
    sprite.destSize = destSize;
    sprite.posX = offset.x();
    sprite.posY = offset.y();
    if (sprite.sourceRect.intersected(src.rect()).isEmpty()) return false;
    const QString key = name.toUpper();
    sprites().insert(key, sprite);
    markSpriteNameDirty(key);
    return true;
}

bool GraphicsStore::spriteCreateFromFile(const QString& name, const QString& path,
                                         qint64 x, qint64 y, qint64 width, qint64 height) {
    imageops::complete();
    if (name.isEmpty() || path.isEmpty() || hasRuntimeSprite(name) || spriteCreated(name)) return false;
    if (x < 0 || y < 0 || width < 0 || height < 0) return false;
    // Keep the decoded file alive for the lifetime of the runtime sprite.
    auto animation = ResourceImageProvider::loadFileAnimation(path, false);
    QImage image = animation ? animation->frames.constFirst() : QImage(path);
    if (image.isNull() || x >= image.width() || y >= image.height()) return false;
    if (width == 0) width = image.width();
    if (height == 0) height = image.height();
    // Intersect with image bounds before constructing QRect (or adding coordinates).
    const QRect crop(int(x), int(y), int(qMin(width, image.width() - x)),
                     int(qMin(height, image.height() - y)));
    if (crop != image.rect()) image = image.copy(crop);
    if (image.isNull()) return false;

    Sprite sprite;
    sprite.ownedImage = std::move(image);
    sprite.fileAnimation = std::move(animation);
    sprite.sourceRect = crop;
    const QString key = name.toUpper();
    sprites().insert(key, std::move(sprite));
    markSpriteNameDirty(key);
    return true;
}

bool GraphicsStore::Sprite::isCreated() const {
    return !ownedImage.isNull() || GraphicsStore::gCreated(sourceGId);
}

bool GraphicsStore::spriteDispose(const QString& name) {
    imageops::complete();
    const QString key = name.toUpper();
    if (const Sprite* s = sprite(name)) {
        // An inactive SpriteG stays registered and can revive with its source G.
        if (!s->isCreated()) return false;
        dirtySprites().remove(key);
        return sprites().remove(key) > 0;
    }
    spritePosOverrides().remove(key);
    return gExtra().anime.remove(key) > 0;
}

bool GraphicsStore::spriteSetPos(const QString& name, int x, int y) {
    imageops::complete();
    const QString key = name.toUpper();
    auto it = sprites().find(key);
    if (it != sprites().end()) {
        if (!it->isCreated()) return false;
        it->posX = x;
        it->posY = y;
        markSpriteNameDirty(key);
        return true;
    }
    auto anime = gExtra().anime.find(key);
    if (anime != gExtra().anime.end()) {
        anime->offset = QPoint(x, y);
        markSpriteNameDirty(key);
        return true;
    }
    // 静态资源：C# 里 SPRITESETPOS 对 CSV 精灵同样有效 -> 记到覆盖表。
    int sx = 0, sy = 0;
    if (!ResourceImageProvider::spriteOffset(name, sx, sy)) return false;
    spritePosOverrides().insert(key, QPoint(x, y));
    markSpriteNameDirty(key);
    return true;
}

bool GraphicsStore::spriteBasePos(const QString& name, int& x, int& y) {
    if (const Sprite* s = sprite(name)) {
        if (!s->isCreated()) return false;
        x = s->posX;
        y = s->posY;
        return true;
    }
    const auto anime = gExtra().anime.constFind(name.toUpper());
    if (anime != gExtra().anime.cend()) {
        x = anime->offset.x();
        y = anime->offset.y();
        return true;
    }
    int sx = 0, sy = 0;
    if (!ResourceImageProvider::spriteOffset(name, sx, sy)) return false;
    const auto ov = spritePosOverrides().constFind(name.toUpper());
    if (ov != spritePosOverrides().constEnd()) {
        x = ov->x();
        y = ov->y();
    } else {
        x = sx;
        y = sy;
    }
    return true;
}

bool GraphicsStore::spriteCreated(const QString& name) {
    if (const Sprite* s = sprite(name)) return s->isCreated();
    return gExtra().anime.contains(name.toUpper()) || ResourceImageProvider::hasStaticSprite(name);
}

QSize GraphicsStore::spriteSize(const QString& name) {
    if (const Sprite* s = sprite(name)) {
        if (!s->isCreated()) return {};
        return s->destSize.isValid() ? s->destSize : s->sourceRect.size();
    }
    const auto anime = gExtra().anime.constFind(name.toUpper());
    if (anime != gExtra().anime.cend()) return anime->size;
    return ResourceImageProvider::resourceSize(name);
}

QImage GraphicsStore::composeAnimeFrame(const QSize& size, const QImage& source,
                                        const QRect& crop, const QPoint& offset) {
    QImage canvas(size, QImage::Format_ARGB32_Premultiplied);
    if (canvas.isNull()) return {};
    canvas.fill(Qt::transparent);
    if (!source.isNull()) {
        QPainter painter(&canvas);
        const QRect rect = crop.isValid() ? crop : source.rect();
        if (offset.x() < size.width() && offset.y() < size.height()
            && qint64(offset.x()) + rect.width() > 0 && qint64(offset.y()) + rect.height() > 0)
            painter.drawImage(offset, source, rect);
    }
    return canvas;
}

QImage GraphicsStore::spriteImage(const QString& name) {
    imageops::complete();
    if (const Sprite* s = sprite(name)) {
        if (s->fileAnimation) {
            if (!s->animationStart.isValid()) s->animationStart.start();
            const QImage frame = s->fileAnimation->frameAt(s->animationStart.elapsed());
            return s->sourceRect == frame.rect() ? frame : frame.copy(s->sourceRect);
        }
        if (!s->ownedImage.isNull()) return s->ownedImage;
        const QImage current = gImage(s->sourceGId);
        // Full-canvas snapshots share Qt's pixel buffer. The next draw on G
        // detaches it while consumers keep the pixels they were given.
        if (current.isNull() || s->sourceRect == current.rect()) return current;
        return current.copy(s->sourceRect);
    }
    const auto anime = gExtra().anime.constFind(name.toUpper());
    if (anime != gExtra().anime.cend()) {
        if (anime->frames.isEmpty()) return composeAnimeFrame(anime->size, {}, {}, {});
        if (!anime->start.isValid()) anime->start.start();
        const qint64 elapsed = anime->start.elapsed() % anime->frames.constLast().endTime;
        const auto frame = std::upper_bound(anime->frames.cbegin(), anime->frames.cend(), elapsed,
            [](qint64 time, const AnimeFrame& f) { return time < f.endTime; });
        return composeAnimeFrame(anime->size, gImage(frame->gId), frame->rect, frame->offset);
    }
    return ResourceImageProvider::loadResourceImage(name);
}

const GraphicsStore::Sprite* GraphicsStore::sprite(const QString& name) {
    auto it = sprites().constFind(name.toUpper());
    return it != sprites().constEnd() ? &it.value() : nullptr;
}

bool GraphicsStore::applyColorMatrix(QImage& image, const float colorMatrix[5][5]) {
    if (image.isNull()) return false;
    QImage argb = image.convertToFormat(QImage::Format_ARGB32);
    // GDI+ uses a row vector (R,G,B,A,1) * matrix; row 4 translates RGBA.
    for (int y = 0; y < argb.height(); ++y) {
        QRgb* line = reinterpret_cast<QRgb*>(argb.scanLine(y));
        for (int x = 0; x < argb.width(); ++x) {
            const QRgb c = line[x];
            const float in[4] = { float(qRed(c)), float(qGreen(c)), float(qBlue(c)), float(qAlpha(c)) };
            float out[4];
            for (int row = 0; row < 4; ++row) {
                float v = colorMatrix[4][row] * 255.0f;   // 平移行（0..1 -> 0..255）
                for (int col = 0; col < 4; ++col)
                    v += in[col] * colorMatrix[col][row];
                out[row] = qBound(0.0f, v, 255.0f);
            }
            line[x] = qRgba(int(out[0]), int(out[1]), int(out[2]), int(out[3]));
        }
    }
    image = argb;
    return true;
}

// ---------------- 画笔 / 刷子 / 字体 ----------------

bool GraphicsStore::gSetBrush(int id, const QColor& color) {
    imageops::complete();
    if (!gImages().contains(id)) return false;
    gExtra().brush[id] = BrushState{ color };
    return true;
}

QColor GraphicsStore::brushColor(int id) {
    const auto it = gExtra().brush.constFind(id);
    // C# 缺省用 Config.BackColor；GraphicsStore 是静态层、无 Config 通道，
    // 未设画刷时回退透明（不产生可见填充）。实际游戏都会先 GSETBRUSH。
    return it == gExtra().brush.constEnd() ? QColor(0, 0, 0, 0) : it.value().color;
}

bool GraphicsStore::gSetPen(int id, const QColor& color, int width) {
    imageops::complete();
    if (!gImages().contains(id)) return false;
    // 对齐 C# `pen = new Pen(color, width)`：整支换新（GDASHSTYLE 此前设置的虚线
    // 样式随之重置 —— GDI+ 语义同样如此）。valid=true 才会被 GDRAWLINE/GGETPEN 采用。
    PenState ps;
    ps.color = color;
    ps.width = qMax(1, width);
    ps.valid = true;
    gExtra().pen[id] = ps;
    return true;
}

bool GraphicsStore::gSetFont(int id, const QString& name, int size, int style) {
    imageops::complete();
    if (!gImages().contains(id)) return false;
    gExtra().font[id] = FontState{ name, qMax(1, size), style, true };
    return true;
}

bool GraphicsStore::fontState(int id, FontState& out) {
    if (!gImages().contains(id)) return false;
    const auto it = gExtra().font.constFind(id);
    if (it == gExtra().font.constEnd()) { out = FontState{}; return true; }
    out = it.value();
    return true;
}

bool GraphicsStore::penState(int id, PenState& out) {
    if (!gImages().contains(id)) return false;
    const auto it = gExtra().pen.constFind(id);
    if (it == gExtra().pen.constEnd()) { out = PenState{}; return true; }
    out = it.value();
    return true;
}

QColor GraphicsStore::brushState(int id) {
    const auto it = gExtra().brush.constFind(id);
    return it == gExtra().brush.constEnd() ? QColor(0, 0, 0, 0) : it.value().color;
}

// QFont 工具：EE 样式位掩码 -> QFont。C# 用 `GraphicsUnit.Pixel`（像素字号）。
QFont GraphicsStore::makeFont(const QString& name, int size, int style) {
    QFont font(name);
    font.setPixelSize(qMax(1, size));
    font.setBold((style & 1) != 0);
    font.setItalic((style & 2) != 0);
    font.setStrikeOut((style & 4) != 0);
    font.setUnderline((style & 8) != 0);
    return font;
}

QSize GraphicsStore::measureText(const QString& text, const QString& fontName,
                                 int size, int style) {
    // 无 GUI 应用时 QFont/QFontMetrics 会 qFatal（"no QGuiApplication instance"）——
    // test_cli、编辑器工具这类纯控制台宿主里 `GGETTEXTSIZE` 会直接
    // 核心转储。这里给一条**确定性**回退：按字号留出等宽近似，宽随字数与字号
    // 单调、高 = 字号（行高 ≈ 字号），让排版逻辑（TOOLTIP/HTML 预计算）在无字体
    // 环境下仍能跑完并保持可断言的性质。
    // 注意：QGuiApplication::instance() 对纯 QCoreApplication 宿主也返回**非空**
    // （内部只是 static_cast），必须按类型判。
    if (!qobject_cast<QGuiApplication*>(QCoreApplication::instance())) {
        const qint64 unit = qMax<qint64>(1, size) * 5 / 10;
        const qint64 chars = qMax<qint64>(1, text.size());
        const qint64 rawWidth = unit > std::numeric_limits<qint64>::max() / chars
            ? std::numeric_limits<qint64>::max()
            : unit * chars;
        const int width = rawWidth > std::numeric_limits<int>::max()
            ? std::numeric_limits<int>::max()
            : static_cast<int>(rawWidth);
        const int height = qBound(1, size, std::numeric_limits<int>::max());
        return { qMax(1, width), height };
    }
    const QFontMetrics metrics(makeFont(fontName, size, style));
    // C# MeasureString + StringFormat.GenericTypographic = 紧排前进量（无内边距）
    return { metrics.horizontalAdvance(text), metrics.height() };
}

// GDRAWTEXT：C# GraphicsImage.GDrawString(text, x, y)（GraphicsPath.AddString +
// FillPath，原点是文本块**左上角**）。QPainter 用 QRect+AlignTop|AlignLeft 对齐该语义，
// 文字颜色 = 画刷色（GDI+ 用 brush 填充文本；未设置时用调用方的兜底 = Config.ForeColor）。
bool GraphicsStore::gDrawString(int id, const QString& text, int x, int y,
                                const QFont& fallbackFont, const QColor& fallbackBrush,
                                int* measuredW, int* measuredH) {
    imageops::complete();
    auto it = gImages().find(id);
    if (it == gImages().end() || it->isNull()) return false;
    const FontState fs = gExtra().font.value(id);
    const QFont font = fs.valid ? makeFont(fs.name, fs.size, fs.style) : fallbackFont;
    const QFontMetrics metrics(font);
    if (measuredW) *measuredW = metrics.horizontalAdvance(text);
    if (measuredH) *measuredH = metrics.height();
    const QColor brush = fs.valid && gExtra().brush.contains(id) ? brushColor(id) : fallbackBrush;
    QPainter painter(&*it);
    painter.setFont(font);
    painter.setPen(brush);
    painter.drawText(QRect(x, y, metrics.horizontalAdvance(text) + 64, metrics.height() * 2),
                     Qt::TextDontClip | Qt::AlignTop | Qt::AlignLeft, text);
    return true;
}

// GDRAWLINE：C# GraphicsImage.GDrawLine —— 用该 G 的画笔（GSETPEN 的色+宽；
// GDASHSTYLE 的虚线/端点），未设置时用兜底色、宽 1（C# Config.ForeColor）。
bool GraphicsStore::gDrawLine(int id, int x1, int y1, int x2, int y2,
                               const QColor& fallbackColor) {
    const auto it = gImages().constFind(id);
    if (it == gImages().cend() || it->isNull()) return false;
    const PenState ps = gExtra().pen.value(id);
    imageops::submit([id, ps, fallbackColor, line = QLineF(x1, y1, x2, y2)]() mutable {
        // Qt excludes the end point. Extend the line by half a pixel to
        // include it as GDI+ does.
        const qreal length = std::hypot(line.dx(), line.dy());
        if (length > 0) line.setLength(length + 0.5);
        {
            QPainter painter(&gImages()[id]);
            painter.setPen(drawingPen(ps, fallbackColor));
            painter.drawLine(line);
        }
        markSpriteDirty(id);
    });
    return true;
}

bool GraphicsStore::gPolygonPointAdd(int id, int x, int y) {
    imageops::complete();
    if (!gCreated(id)) return false;
    gExtra().polygonPoints[id].append(QPointF(x, y));
    return true;
}

bool GraphicsStore::gPolygonPointClear(int id) {
    imageops::complete();
    if (!gCreated(id)) return false;
    gExtra().polygonPoints.remove(id);
    return true;
}

bool GraphicsStore::gDrawPolygon(int id, bool fill) {
    imageops::complete();
    auto image = gImages().find(id);
    if (image == gImages().end()) return false;
    const auto points = gExtra().polygonPoints.constFind(id);
    if (points == gExtra().polygonPoints.cend() || points->isEmpty()) return false;
    // A two-point outline is a line. A fill needs at least three vertices.
    if (points->size() < (fill ? 3 : 2)) return true;
    {
        QPainter painter(&*image);
        if (fill) {
            const auto brush = gExtra().brush.constFind(id);
            painter.setPen(Qt::NoPen);
            painter.setBrush(brush != gExtra().brush.cend() ? brush->color : QColor(Qt::black));
            painter.drawPolygon(*points, Qt::WindingFill);
        } else {
            painter.setPen(drawingPen(gExtra().pen.value(id), QColor(Qt::black)));
            if (points->size() == 2) painter.drawPolyline(*points);
            else painter.drawPolygon(*points);
        }
    }
    markSpriteDirty(id);
    return true;
}

// GDASHSTYLE：只改画笔的虚线样式/端点；未 GSETPEN 过时不创建具色画笔
//（颜色留给 GDRAWLINE 的兜底 = Config.ForeColor），与 C# 的「pen==null 时先 new
// Pen(Config.ForeColor)」在**最终画出的线**上等价。
bool GraphicsStore::gDashStyle(int id, int dashStyle, int dashCap) {
    imageops::complete();
    if (!gImages().contains(id)) return false;
    PenState& ps = gExtra().pen[id];
    ps.dashStyle = dashStyle;
    ps.dashCap = dashCap;
    return true;
}

// GDRAWGWITHROTATE：C# `Translate(-px,-py, Append); Rotate(angle, Append);
// Translate(px,py, Append); DrawImage(src, 0,0)` —— 组合起来就是**绕 (px,py)
// 旋转**。QPainter 的坐标系操作同序可表达：translate(P) · rotate · translate(-P)。
bool GraphicsStore::gDrawGWithRotate(int dstId, int srcId, double angle, int px, int py) {
    imageops::complete();
    auto it = gImages().find(dstId);
    const QImage src = gImage(srcId);
    if (it == gImages().end() || it->isNull() || src.isNull()) return false;
    QPainter painter(&*it);
    painter.translate(px, py);
    painter.rotate(angle);
    painter.translate(-px, -py);
    painter.drawImage(QPoint(0, 0), src);
    return true;
}

// ---------------- GSAVE / GLOAD ----------------
bool GraphicsStore::gSave(int id, const QString& path) {
    const QImage image = gImage(id);
    if (image.isNull() || path.isEmpty()) return false;
    return image.save(path, "png");
}

bool GraphicsStore::gLoad(int id, const QString& path) {
    imageops::complete();
    if (path.isEmpty()) return false;
    QImage image(path);
    if (image.isNull()) return false;
    gImages().insert(id, image.convertToFormat(QImage::Format_ARGB32));
    gExtra().polygonPoints.remove(id);
    markSpriteDirty(id);
    return true;
}

// ---------------- GDRAWGWITHMASK ----------------
bool GraphicsStore::gDrawGWithMask(int dstId, int srcId, int maskId, int dx, int dy) {
    const QImage src = gImage(srcId);
    const QImage mask = gImage(maskId);
    QImage dst = gImage(dstId);
    if (src.isNull() || mask.isNull() || dst.isNull()) return false;
    // 对齐 C# GraphicsDrawGWithMaskMethod（= Command.html 的失败条件）：
    //   * srcID 与 maskID 的宽高必须完全一致；
    //   * 绘制区域不得超出 destID。
    if (src.width() != mask.width() || src.height() != mask.height()) return false;
    if (dx + src.width() > dst.width() || dy + src.height() > dst.height()) return false;
    const QImage s = src.convertToFormat(QImage::Format_ARGB32);
    const QImage m = mask.convertToFormat(QImage::Format_ARGB32);
    QImage out = dst.convertToFormat(QImage::Format_ARGB32);
    // 文档：掩码图像的**蓝色值**作为不透明度应用到源图（纯白=原样、纯黑=全透明）。
    // C# GraphicsImage.GDrawGWithMask 用的就是 BGRA 的首字节（= 蓝），并做
    // (mask+1)/256 近似混合 —— 这里逐像素对齐。
    const auto mix = [](int srcC, int dstC, int a256) {
        return (srcC * a256 + dstC * (256 - a256)) >> 8;
    };
    for (int y = 0; y < s.height(); ++y) {
        const QRgb* mline = reinterpret_cast<const QRgb*>(m.constScanLine(y));
        const QRgb* sline = reinterpret_cast<const QRgb*>(s.constScanLine(y));
        QRgb* oline = reinterpret_cast<QRgb*>(out.scanLine(dy + y));
        for (int x = 0; x < s.width(); ++x) {
            const int maskv = qBlue(mline[x]);
            if (maskv == 0) continue;                 // 掩码蓝=0 -> 完全透明，保留 dst
            QRgb* d = &oline[dx + x];
            if (maskv == 255) { *d = sline[x]; continue; }
            const int a256 = maskv + 1;
            *d = qRgba(mix(qRed(sline[x]), qRed(*d), a256),
                       mix(qGreen(sline[x]), qGreen(*d), a256),
                       mix(qBlue(sline[x]), qBlue(*d), a256),
                       mix(qAlpha(sline[x]), qAlpha(*d), a256));
        }
    }
    gImages().insert(dstId, out);
    return true;
}

// ---------------- CBG 角色背景层 ----------------
bool GraphicsStore::cbgSetG(int gId, int x, int y, int z) {
    imageops::complete();
    if (!gImages().contains(gId)) return false;
    CbgLayer layer;
    layer.gId = gId; layer.x = x; layer.y = y; layer.z = z;
    gExtra().cbg.append(layer);
    return true;
}

bool GraphicsStore::cbgSetSprite(const QString& sprite, int x, int y, int z,
                                 const QSize& destSize, int opacity, const QList<float>& colorMatrix) {
    imageops::complete();
    // C# CBGSetCIMGMethod 用 AppContents.GetSprite(name) —— imageDictionary 里
    // 既有运行期精灵也有 resources/CSV 静态资源，所以这里同样接受静态资源。
    if (!spriteCreated(sprite) && !ResourceImageProvider::hasResource(sprite)) return false;
    CbgLayer layer;
    layer.isSprite = true; layer.sprite = sprite.toUpper();
    layer.x = x; layer.y = y; layer.z = z;
    layer.destSize = destSize;
    layer.opacity = opacity;
    layer.colorMatrix = colorMatrix;
    gExtra().cbg.append(layer);
    emit instance().cbgSpriteLayersChanged();
    return true;
}

bool GraphicsStore::cbgSetButtonSprite(qint64 value, const QString& sprite,
                                       const QString& selectedSprite, int x, int y, int z,
                                       const QString& tooltip) {
    imageops::complete();
    // C# CBGSetButtonSpriteMethod：只校验按钮值范围 0..0xFFFFFF，**不校验精灵是否存在**
    // （`spriteName` / `spriteNameB` 允许空串 —— 空串/未知名的层在绘制时跳过）。
    if (value < 0 || value > 0xFFFFFF) return false;
    CbgLayer layer;
    layer.isSprite = true; layer.isButton = true;
    layer.sprite = sprite.toUpper();
    layer.selectedSprite = selectedSprite.toUpper();
    layer.buttonValue = value;
    layer.x = x; layer.y = y; layer.z = z; layer.tooltip = tooltip;
    gExtra().cbg.append(layer);
    return true;
}

bool GraphicsStore::cbgSetBmapG(int gId) {
    imageops::complete();
    if (!gImages().contains(gId)) return false;
    CbgLayer layer;
    layer.gId = gId; layer.isBmap = true;
    gExtra().cbg.append(layer);
    return true;
}

void GraphicsStore::cbgClear() {
    imageops::complete();
    if (gExtra().cbg.isEmpty()) return;
    gExtra().cbg.clear();
    emit instance().cbgSpriteLayersChanged();
}

void GraphicsStore::cbgClearButton() {
    imageops::complete();
    auto& cbg = gExtra().cbg;
    for (int i = cbg.size() - 1; i >= 0; --i)
        if (cbg.at(i).isButton) cbg.removeAt(i);
}

bool GraphicsStore::cbgRemoveRange(int zMin, int zMax) {
    imageops::complete();
    // 对齐 C# CBG_ClearRange：zmin > zmax 什么都不做；zdepth == 0 的层（占位）不删。
    // 注意 C# 的 CBGREMOVERANGE 命令**恒返回 1**（与本函数的返回值无关，
    // 由 expression_evaluator 固定给出）。
    if (zMin > zMax) return false;
    auto& cbg = gExtra().cbg;
    const int before = cbg.size();
    for (int i = cbg.size() - 1; i >= 0; --i) {
        const int z = cbg.at(i).z;
        if (z != 0 && z >= zMin && z <= zMax) cbg.removeAt(i);
    }
    if (cbg.size() == before) return false;
    emit instance().cbgSpriteLayersChanged();
    return true;
}

void GraphicsStore::cbgRemoveBmap() {
    imageops::complete();
    auto& cbg = gExtra().cbg;
    for (int i = cbg.size() - 1; i >= 0; --i)
        if (cbg.at(i).isBmap) cbg.removeAt(i);
}

const QList<GraphicsStore::CbgLayer>& GraphicsStore::cbgLayers() {
    return gExtra().cbg;
}

// ---------------- 精灵动画 ----------------
QStringList GraphicsStore::animatedSpriteNames() {
    QStringList names = ResourceImageProvider::animatedResourceNames();
    for (auto it = sprites().cbegin(); it != sprites().cend(); ++it)
        if (it->fileAnimation && it->animationStart.isValid()) names.append(it.key());
    for (auto it = gExtra().anime.cbegin(); it != gExtra().anime.cend(); ++it)
        if (it->frames.size() > 1 && it->start.isValid()) names.append(it.key());
    return names;
}

bool GraphicsStore::spriteAnimeCreate(const QString& name, int width, int height) {
    imageops::complete();
    if (name.isEmpty() || spriteCreated(name) || width <= 0 || height <= 0
        || width > 8192 || height > 8192) return false;
    const QString key = name.toUpper();
    // Replace an inactive SpriteG in the shared sprite namespace.
    sprites().remove(key);
    dirtySprites().remove(key);
    Anime anime;
    anime.size = QSize(width, height);
    gExtra().anime.insert(key, anime);
    markSpriteNameDirty(key);
    return true;
}

bool GraphicsStore::spriteAnimeAddFrame(const QString& name, int gId, int x, int y,
                                        int width, int height, int dx, int dy, int delay) {
    imageops::complete();
    const QString key = name.toUpper();
    auto it = gExtra().anime.find(key);
    const QImage source = gImage(gId);
    if (it == gExtra().anime.end() || source.isNull() || delay <= 0
        || x < 0 || y < 0 || width <= 0 || height <= 0
        || width > source.width() - x || height > source.height() - y) return false;
    const qint64 endTime = (it->frames.isEmpty() ? 0 : it->frames.constLast().endTime) + delay;
    it->frames.append({gId, QRect(x, y, width, height), QPoint(dx, dy), endTime});
    markSpriteNameDirty(key);
    return true;
}

void GraphicsStore::clearAll() {
    imageops::complete();
    gImages().clear();
    sprites().clear();
    dirtySprites().clear();
    spritePosOverrides().clear();
    gExtra().pen.clear();
    gExtra().brush.clear();
    gExtra().font.clear();
    gExtra().polygonPoints.clear();
    gExtra().anime.clear();
    cbgClear();
}
