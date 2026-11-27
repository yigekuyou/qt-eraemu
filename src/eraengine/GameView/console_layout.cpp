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
#include "console_layout.h"

#include <QtGlobal>
#include <QtMath>
#include <QHash>
#include <algorithm>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QVarLengthArray>
#include <optional>

QFont ConsoleLayout::fontForStyle(const ConsoleStyle& style) const {
    QFont font(style.fontName.isEmpty() ? m_fontName : style.fontName);
    font.setPixelSize(qMin(m_fontSize, m_lineHeight));
    font.setBold(style.bold);
    font.setItalic(style.italic);
    font.setUnderline(style.underline);
    font.setStrikeOut(style.strike);
    return font;
}

qreal ConsoleLayout::measureText(QStringView text, qreal startPx, const QFontMetricsF* metrics,
                                 ConsoleSpan* part) const {
    const int cell = columnWidthPx();
    const auto runWidth = [metrics, cell](QStringView run) -> qreal {
        if (run.isEmpty()) return 0;
        return metrics ? metrics->horizontalAdvance(run.toString()) : ConsoleText::columns(run) * cell;
    };
    const QChar tabChar = QLatin1Char('\t');
    if (!text.contains(tabChar)) return runWidth(text);

    qreal cursor = startPx;
    qsizetype from = 0;
    const auto advanceRun = [&](QStringView run) {
        if (run.isEmpty()) return;
        if (part) {
            part->expandedText += run;
            if (metrics) part->textRuns.append({run.toString(), cursor - startPx});
        }
        cursor += runWidth(run);
    };
    for (qsizetype tab; (tab = text.indexOf(tabChar, from)) >= 0; from = tab + 1) {
        advanceRun(text.sliced(from, tab - from));
        const int column = qFloor(cursor / cell);
        const int spaces = ConsoleText::tabAdvance(column, m_tabWidth);
        // The tab is geometry. Spaces are only for the character-plane projection.
        if (m_tabWidth > 0) cursor = (column + spaces) * qreal(cell);
        else cursor += spaces * cell;
        if (part) part->expandedText += QString(spaces, QLatin1Char(' '));
    }
    advanceRun(text.sliced(from));
    return cursor - startPx;
}

int ConsoleLayout::divideIndex(const ConsoleSpan& part, qreal remainingPx, bool forceOne) const {
    if (!part.canDivide() || part.text.isEmpty()) return 0;
    std::optional<QFontMetricsF> metrics;
    if (qobject_cast<QGuiApplication*>(QCoreApplication::instance())) {
        if (part.fieldColumns > 0) return 0; // Move a formatted field to the next row as a unit.
        metrics.emplace(fontForStyle(part.style));
    }
    QTextBoundaryFinder boundary(QTextBoundaryFinder::Grapheme, part.text);
    QVarLengthArray<int, 128> ends{0};
    for (qsizetype end; (end = boundary.toNextBoundary()) >= 0;)
        ends.append(static_cast<int>(end));
    qsizetype low = 0;
    qsizetype high = ends.size();
    while (low + 1 < high) {
        const qsizetype middle = low + (high - low) / 2;
        if (measureText(QStringView(part.text).left(ends[middle]), part.tabStart, metrics ? &*metrics : nullptr)
            <= remainingPx)
            low = middle;
        else
            high = middle;
    }
    // Even an oversized grapheme must make progress when it starts a line.
    if (forceOne && low == 0 && ends.size() > 1) return ends[1];
    return ends[low];
}

QString ConsoleLayout::fillLine(const QString& pattern, const ConsoleStyle& style, int columns) const {
    if (pattern.isEmpty()) return {};
    const QFontMetricsF metrics(fontForStyle(style));
    const auto width = [&](QStringView text) { return measureText(text, 0, &metrics); };
    if (width(pattern) <= 0) return {};
    const qreal limit = columns * qreal(columnWidthPx());
    // Measure the whole candidate: kerning and ligatures can cross repeats.
    constexpr qsizetype maxLength = 1024 * 1024;
    const qsizetype maxRepeats = qMax<qsizetype>(1, maxLength / pattern.size());
    qsizetype low = 0;
    qsizetype high = 1;
    while (width(pattern.repeated(high)) <= limit) {
        low = high;
        if (high == maxRepeats) break;
        high = qMin(high * 2, maxRepeats);
    }
    while (low + 1 < high) {
        const qsizetype mid = low + (high - low) / 2;
        if (width(pattern.repeated(mid)) <= limit) low = mid;
        else high = mid;
    }
    QString text = pattern.repeated(low);
    const qsizetype baseSize = text.size();
    QTextBoundaryFinder boundary(QTextBoundaryFinder::Grapheme, pattern);
    for (qsizetype from = 0, end; (end = boundary.toNextBoundary()) >= 0; from = end) {
        text += QStringView(pattern).sliced(from, end - from);
        if (width(text) > limit) {
            text.truncate(baseSize + from);
            break;
        }
    }
    return text;
}

int ConsoleLayout::measureUnits(const QString& text, int startColumn) const {
    const int cell = columnWidthPx();
    return qRound(measureText(text, startColumn * qreal(cell), nullptr) / cell);
}

int ConsoleLayout::maxCols() const {
    // The ERB logical grid is fixed. Window pixels are a QML presentation
    // concern and must not change script wrapping or span coordinates.
    return qMax(1, m_gridColumns);
}

void ConsoleLayout::measurePart(ConsoleSpan& part, qreal startPx) const {
    switch (part.kind) {
    case ConsoleSpanKind::Image: {
        // C# ConsoleImagePart: resolve default height before deriving width.
        // Missing/zero height is FontSize (not line height or intrinsic pixels).
        int hPx = part.imageSize.height() > 0
                      ? (part.heightIsPixels
                             ? static_cast<int>(part.imageSize.height())
                             : static_cast<int>(part.imageSize.height() * m_fontSize / 100.0))
                      : m_fontSize;
        int wPx = 0;
        if (part.imageSize.width() > 0) {
            wPx = part.widthIsPixels
                      ? static_cast<int>(part.imageSize.width())
                      : static_cast<int>(part.imageSize.width() * m_fontSize / 100.0);
        } else if (!part.imageIntrinsic.isEmpty() && part.imageIntrinsic.height() > 0) {
            wPx = static_cast<int>(part.imageIntrinsic.width() * hPx
                                   / part.imageIntrinsic.height());
        }
        if (wPx <= 0) wPx = m_fontSize;
        if (hPx <= 0) hPx = m_fontSize;
        part.cols = qMax(1, qRound(wPx / static_cast<double>(columnWidthPx())));
        // PX_NEWLINE/C# 的 PrintFlush 组合按像素高度覆盖到最后一行：
        // 需要 ceil(height / lineHeight) 行，而不是 qRound。qRound 会在
        // 29px/20px 这类尺寸上只占一行，下一行文字就会压进图片底部。
        const int lineHeight = qMax(1, m_lineHeight);
        part.rows = qMax(1, (hPx + lineHeight - 1) / lineHeight);
        part.width = wPx;
        part.height = part.rows * m_lineHeight;
        part.imageWidthPx = wPx;
        part.imageHeightPx = hPx;
        // C# ConsoleImagePart：top = raw_ypos * FontSize / 100（**像素**，负值合法）。
        // eraTW 的画像枠/時間停止/特效各自在被打印的那一行，靠负 ypos 被拉回来盖在
        // 立絵上 —— 这里不折算，QML 就只能在立絵下面一行画框（「边框没有在立绘边缘」）。
        part.top = part.yposIsPixels
                       ? part.yposRaw
                       : part.yposRaw * m_fontSize / 100;
        part.top += part.positionedTopPx;
        part.bottom = part.top + part.height;
        break;
    }
    case ConsoleSpanKind::Shape: {
        // C# ConsoleShapePart uses rect=(x,y,width,height), with bare numbers
        // expressed as percentages of FontSize. The old port treated only the
        // first value as width, so SET_MASTER's 0,y,width,500 rectangles became
        // a one-cell strip instead of the intended full-height background.
        const auto px = [this](int value) { return value * m_fontSize / 100; };
        int xPx = 0;
        int yPx = 0;
        int wPx = 0;
        int hPx = m_lineHeight;
        if (part.shapeParams.size() >= 4) {
            xPx = px(part.shapeParams.at(0));
            yPx = px(part.shapeParams.at(1));
            wPx = px(part.shapeParams.at(2));
            hPx = px(part.shapeParams.at(3));
        } else if (!part.shapeParams.isEmpty()) {
            wPx = px(part.shapeParams.first());
        }
        part.shapeX = xPx;
        part.shapeY = yPx;
        part.shapeWidth = qMax(0, wPx);
        part.shapeHeight = qMax(1, hPx);
        part.cols = wPx > 0 ? qMax(1, qRound(wPx / static_cast<double>(columnWidthPx()))) : 0;
        part.rows = qMax(1, qRound(hPx / static_cast<double>(qMax(1, m_lineHeight))));
        part.width = qMax(0, wPx);
        part.height = qMax(1, hPx);
        part.top = yPx + part.positionedTopPx;
        part.bottom = part.top + part.height;
        break;
    }
    case ConsoleSpanKind::Box:
        part.cols = 1;
        part.rows = 1;
        part.width = 0;
        part.height = m_lineHeight;
        part.top = part.positionedTopPx;
        part.bottom = part.top + m_lineHeight;
        break;
    case ConsoleSpanKind::Text: {
        part.tabStart = startPx;
        part.expandedText = {};
        part.textRuns.clear();
        std::optional<QFontMetricsF> metrics;
        if (qobject_cast<QGuiApplication*>(QCoreApplication::instance()) && !part.text.isEmpty())
            metrics.emplace(fontForStyle(part.style));
        if (metrics && part.fieldColumns > 0) {
            // Preserve the padded string for script readback; spaces do not set visual positions.
            const auto text = part.fieldText();
            const qreal advance = measureText(text, startPx, &*metrics, &part);
            qreal used = advance;
            for (const auto& other : part.fieldOtherRuns)
                used += measureText(other, startPx + used, &*metrics);
            const qreal gap = qMax(0., part.fieldColumns * qreal(columnWidthPx()) - used);
            const qreal left = part.fieldPadding < 0 ? gap : 0;
            if (part.expandedText.isNull()) {
                if (!text.isEmpty()) part.textRuns.append({text.toString(), left});
            } else {
                for (auto& run : part.textRuns) run.x += left;
                part.expandedText = {};
            }
            part.width = advance + gap;
        } else {
            part.width = measureText(part.text, startPx, metrics ? &*metrics : nullptr, &part);
        }
        part.cols = qRound(part.width / columnWidthPx());
        part.rows = 1;
        part.height = m_lineHeight;
        part.top = part.positionedTopPx;
        part.bottom = part.top + m_lineHeight;
        break;
    }
}
}

qreal ConsoleLayout::layoutSegments(QList<ConsoleSegment>& segments) const {
    const int cell = columnWidthPx();
    qreal body = 0;
    QHash<quint64, qreal> divCursors;
    for (ConsoleSegment& seg : segments) {
        qreal cursor = body;
        if (seg.pointXLocked) cursor = seg.positionPercent * m_fontSize / 100;
        const bool positioned = !seg.spans.isEmpty()
            && std::all_of(seg.spans.cbegin(), seg.spans.cend(),
                           [](const ConsoleSpan& part) { return part.pointXLocked; });
        for (ConsoleSpan& part : seg.spans) {
            if (part.tabGroup != 0) {
                qreal& usedPx = divCursors[part.tabGroup];
                measurePart(part, seg.pointXLocked ? cursor : usedPx);
                if (!seg.pointXLocked) cursor = part.tabOriginXpx + usedPx;
                if (part.tabContentWidthPx >= 0)
                    part.clipWidthPx = qMax(0., part.tabContentWidthPx - usedPx);
                usedPx += part.displayWidth();
            } else {
                if (!seg.pointXLocked && part.pointXLocked) cursor = part.positionedXpx;
                measurePart(part, cursor);
            }
            if (seg.pointXLocked) part.pointXLocked = true;
            if (part.pointXLocked) part.positionedXpx = cursor;
            part.layoutColumn = cursor / cell;
            part.relCol = qRound(part.layoutColumn);
            cursor += part.displayWidth();
        }
        seg.layoutColumn = seg.spans.isEmpty() ? body / cell : seg.spans.first().layoutColumn;
        seg.layoutColumns = seg.spans.isEmpty() ? 0 : qMax(0., cursor / cell - seg.layoutColumn);
        seg.relCol = qRound(seg.layoutColumn);
        seg.cols = qRound(seg.layoutColumn + seg.layoutColumns) - seg.relCol;
        seg.width = qRound(seg.layoutColumns * cell);
        if (!seg.spans.isEmpty() && (seg.pointXLocked || !positioned)) body = cursor;
    }
    return body;
}

void ConsoleLayout::placeLine(ConsoleDisplayLine& line, int rowIndex) const {
    const qreal used = layoutSegments(line.segments);
    line.layoutOffset = 0;
    if (line.align != ConsoleAlign::Left) {
        const qreal remaining = qMax(0., lineWidthPx(line.flow) - used);
        line.layoutOffset = remaining / columnWidthPx() / (line.align == ConsoleAlign::Center ? 2 : 1);
    }
    line.pointOffset = qRound(line.layoutOffset);

    for (ConsoleSegment& seg : line.segments) {
        seg.col = qRound(line.layoutOffset + seg.layoutColumn);
        seg.row = rowIndex;
        for (ConsoleSpan& part : seg.spans) {
            part.relRow = 0;
            part.col = qRound(line.layoutOffset + part.layoutColumn);
            part.row = rowIndex;
            if (part.rows <= 0) part.rows = 1;
        }
    }
}

QList<ConsoleDisplayLine> ConsoleLayout::wrapSegments(QList<ConsoleSegment> segments,
                                                      ConsoleAlign align, ConsoleFlow flow) const {
    QList<ConsoleDisplayLine> out;
    if (segments.isEmpty()) return out;

    const int cell = columnWidthPx();
    const qreal limit = lineWidthPx(flow) + 1e-9;
    QList<ConsoleSegment> current;

    const auto emitLine = [&](QList<ConsoleSegment> segs, bool logical) {
        ConsoleDisplayLine line;
        line.segments = std::move(segs);
        line.align = align;
        line.flow = flow;
        line.isLogicalLine = logical;
        out.append(line);
    };
    const auto relayoutFrom = [&](int from) {
        QList<ConsoleSegment> rest;
        for (int i = from; i < segments.size(); ++i) rest.append(segments.at(i));
        layoutSegments(rest);
        for (int i = 0; i < rest.size(); ++i) segments.replace(from + i, rest.at(i));
    };

    layoutSegments(segments);
    for (int i = 0; i < segments.size(); ++i) {
        const ConsoleSegment& seg = segments.at(i);
        const bool positioned = !seg.spans.isEmpty()
            && std::all_of(seg.spans.cbegin(), seg.spans.cend(),
                           [](const ConsoleSpan& part) { return part.pointXLocked; });
        if (positioned || (seg.layoutColumn + seg.layoutColumns) * cell <= limit
            || (current.isEmpty() && seg.isButton)) {
            current.append(seg);
            continue;
        }
        // 段内切分
        int headCount = 0;
        int splitIndex = -1;
        int splitLength = 0;
        bool canCut = false;
        if (!seg.isButton) {
            for (int k = 0; k < seg.spans.size(); ++k) {
                const ConsoleSpan& part = seg.spans.at(k);
                const qreal remaining = limit - part.layoutColumn * cell;
                if (part.displayWidth() <= remaining) continue;
                if ((splitLength = divideIndex(part, remaining, current.isEmpty() && k == 0)) > 0) {
                    headCount = k + 1;
                    splitIndex = k;
                    canCut = true;
                } else if (k > 0) {
                    // A style boundary is also a legal break: preceding spans
                    // fit even when the next glyph/tab cannot fit this row.
                    headCount = k;
                    canCut = true;
                }
                break;
            }
        }
        if (canCut) {
            ConsoleSegment head = seg;
            ConsoleSegment tail = seg;
            head.spans.clear();
            tail.spans.clear();
            for (int k = 0; k < seg.spans.size(); ++k) {
                ConsoleSpan part = seg.spans.at(k);
                if (k == splitIndex) {
                    const int n = splitLength;
                    ConsoleSpan a = part;
                    ConsoleSpan b = part;
                    a.text = part.text.left(n);
                    a.cols = -1;
                    b.text = part.text.mid(n);
                    b.cols = -1;
                    a.width = -1;
                    b.width = -1;
                    head.spans.append(a);
                    if (!b.text.isEmpty()) tail.spans.append(b);
                } else if (k < headCount) {
                    head.spans.append(part);
                } else {
                    tail.spans.append(part);
                }
            }
            if (!head.spans.isEmpty()) {
                current.append(head);
                emitLine(current, out.isEmpty());
                current.clear();
            }
            if (tail.spans.isEmpty()) {
                relayoutFrom(i + 1);
            } else {
                segments.replace(i, tail);
                relayoutFrom(i);
                --i;
            }
            continue;
        }
        if (current.isEmpty()) {
            current.append(seg);
            continue;
        }
        emitLine(current, out.isEmpty());
        current.clear();
        relayoutFrom(i);
        --i;
    }
    if (!current.isEmpty()) emitLine(current, out.isEmpty());
    return out;
}
