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
#include <QHash>
#include <algorithm>

// ---------------------------------------------------------------------------
// 单位（网格）坐标
//
//   「区块长」= 一个半角字符宽；「区块高」= 一行高。
//   区块的 cols/rows 是**单位数**（动态测量），col/row 是**单位坐标**。
//   像素大小由 QML/容器决定（px = col × cellW 等），所以这里只在需要
//   折行判定时把窗口宽度换算成列数。
//
//   C# 的度量基准（TextDrawingMode=TEXTRENDERER + 等宽日文字体）：
//     半角 = FontSize/2 px，全角 = FontSize px  →  一列 = FontSize/2 px
// ---------------------------------------------------------------------------

// 文本占几个半角单位（全角 2，半角 1）
int ConsoleLayout::measureUnits(const QString& text, int startColumn) const {
    int column = startColumn;
    for (const QChar c : text) column += ConsoleText::advance(c, column, m_tabWidth);
    return column - startColumn;
}

int ConsoleLayout::maxCols() const {
    // The ERB logical grid is fixed. Window pixels are a QML presentation
    // concern and must not change script wrapping or span coordinates.
    return qMax(1, m_gridColumns);
}

void ConsoleLayout::measurePart(ConsoleSpan& part, int startColumn) const {
    switch (part.kind) {
    case ConsoleSpanKind::Image: {
        // 尺寸有两种来源：
        //   * imageSizeIsPixels：资源**固有像素**尺寸（`<img src='X'>` 不带宽高时的正解）
        //   * 否则：`<img width=N>` 的 N 是**字号百分比**（C# 语义）
        int wPx = 0;
        int hPx = 0;
        if (part.imageSizeIsPixels && part.imageSize.width() > 0) {
            wPx = static_cast<int>(part.imageSize.width());
            hPx = static_cast<int>(part.imageSize.height());
        } else {
            // C# ConsoleImagePart：
            //   height = raw_height==0 ? FontSize : FontSize*raw_height/100
            //   Width  = raw_width==0  ? 固有宽 * height / 固有高 : FontSize*raw_width/100
            hPx = part.imageSize.height() > 0
                      ? (part.heightIsPixels
                             ? static_cast<int>(part.imageSize.height())
                             : static_cast<int>(part.imageSize.height() * m_fontSize / 100.0))
                      : 0;
            if (part.imageSize.width() > 0) {
                wPx = part.widthIsPixels
                          ? static_cast<int>(part.imageSize.width())
                          : static_cast<int>(part.imageSize.width() * m_fontSize / 100.0);
            } else if (hPx > 0 && !part.imageIntrinsic.isEmpty()
                       && part.imageIntrinsic.height() > 0) {
                // 只写了 height（eraTW 立絵 `<img src=… height='{iFont_Hei_mag}'>`）：
                // 宽度按资源纵横比补，这样「画像サイズ 拡大/縮小」设置才生效。
                wPx = static_cast<int>(part.imageIntrinsic.width() * hPx
                                       / part.imageIntrinsic.height());
            }
        }
        if (wPx <= 0) wPx = m_fontSize;                  // 缺省 = 1 个全角宽
        if (hPx <= 0) hPx = m_lineHeight;
        part.cols = qMax(1, qRound(wPx / static_cast<double>(columnWidthPx())));
        // PX_NEWLINE/C# 的 PrintFlush 组合按像素高度覆盖到最后一行：
        // 需要 ceil(height / lineHeight) 行，而不是 qRound。qRound 会在
        // 29px/20px 这类尺寸上只占一行，下一行文字就会压进图片底部。
        const int lineHeight = qMax(1, m_lineHeight);
        part.rows = qMax(1, (hPx + lineHeight - 1) / lineHeight);
        part.width = part.cols * columnWidthPx();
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
    default:
        part.tabColumn = startColumn;
        part.tabWidth = m_tabWidth;
        part.cols = measureUnits(part.text, startColumn);
        part.rows = 1;
        part.width = part.cols * columnWidthPx();
        part.height = m_lineHeight;
        part.top = part.positionedTopPx;
        part.bottom = part.top + m_lineHeight;
        break;
    }
}

void ConsoleLayout::layoutSegments(QList<ConsoleSegment>& segments) const {
    int col = 0;
    struct DivCursor { int col = 0; int px = 0; };
    QHash<quint64, DivCursor> divCursors;
    for (ConsoleSegment& seg : segments) {
        int c = col;
        int positionedPx = seg.positionPercent * m_fontSize / 100;
        if (seg.pointXLocked) c = qRound(double(positionedPx) / columnWidthPx());
        // 整段都是 `<div rect>` 绝对定位的区块（肖像 / 缩略图 / 图层）时，这一段
        // **不推进正文游标**：C# 的 LockPointX 只给该 part 定死 X，div 结束后正文
        // 仍从 div 之前的位置继续。推进的话，div 的右边缘会被当成下一段的起点 ——
        // FL3.8 情報画面 SHOW_PORTRAIT 之后紧接的「基礎／体力」整条 HUD 就被推到
        // 肖像右边第 173 列（超出 226 列画布，右端被窗口裁掉）。
        bool lockedSegment = !seg.spans.isEmpty();
        for (const ConsoleSpan& p : seg.spans) {
            if (!p.pointXLocked || p.relCol < 0) { lockedSegment = false; break; }
        }
        for (ConsoleSpan& part : seg.spans) {
            if (part.tabGroup != 0) {
                auto& cursor = divCursors[part.tabGroup];
                measurePart(part, seg.pointXLocked ? c : cursor.col);
                part.relCol = part.tabOriginCol + cursor.col;
                part.positionedXpx = part.tabOriginXpx + cursor.px;
                if (part.tabContentWidthPx >= 0)
                    part.clipWidthPx = qMax(0, part.tabContentWidthPx - cursor.px);
                cursor.col += part.cols;
                cursor.px += part.kind == ConsoleSpanKind::Image && part.imageWidthPx > 0
                                 ? part.imageWidthPx : qMax(0, part.width);
            }
            if (seg.pointXLocked) {
                measurePart(part, c);
                part.pointXLocked = true;
                part.positionedXpx = positionedPx;
                part.relCol = c;
                positionedPx += qMax(0, part.width);
            }
            if (part.pointXLocked && part.relCol >= 0) {
                c = part.relCol;                 // C# LockPointX：绝对定位
            }
            part.relCol = c;
            // Ordinary text follows the shared line cursor, even after a wrap
            // or a previous layout pass. Div spans were measured at their own
            // content cursor before being absolutely positioned.
            if (part.cols <= 0 || (!part.pointXLocked && part.kind == ConsoleSpanKind::Text)) {
                measurePart(part, c);
            }
            c += part.cols;
        }
        if (!seg.spans.isEmpty()) {
            seg.relCol = seg.spans.first().relCol;
            const ConsoleSpan& last = seg.spans.last();
            seg.cols = qMax(0, last.relCol + last.cols - seg.relCol);
            seg.width = seg.cols * columnWidthPx();
            if (seg.pointXLocked || !lockedSegment) col = seg.relCol + seg.cols;
        } else {
            seg.relCol = col;
            seg.cols = 0;
            seg.width = 0;
        }
    }
}

int ConsoleLayout::divideIndex(const ConsoleSpan& part, int col) const {
    if (!part.canDivide() || part.text.isEmpty()) return 0;
    const int limit = maxCols() - col;
    if (limit <= 0) return 0;
    int best = 0;
    int used = 0;
    const int n = part.text.size();
    for (int i = 1; i <= n; ++i) {
        used += ConsoleText::advance(part.text.at(i - 1), col + used, m_tabWidth);
        if (used <= limit) best = i;
        else break;
    }
    return best;
}

// 填「网格坐标」：relCol 是行内相对列，col/row 是绝对列/行
void ConsoleLayout::placeLine(ConsoleDisplayLine& line, int rowIndex) const {
    layoutSegments(line.segments);
    // 整行平移（对齐）：C# SetAlignment 按窗口宽算
    int offset = 0;
    const int w = line.widthUnits();
    if (line.align == ConsoleAlign::Center) {
        offset = maxCols() / 2 - w / 2;
    } else if (line.align == ConsoleAlign::Right) {
        offset = maxCols() - w;
    }
    if (offset < 0) offset = 0;
    line.pointOffset = offset;

    for (ConsoleSegment& seg : line.segments) {
        seg.col = offset + seg.relCol;
        seg.row = rowIndex;
        for (ConsoleSpan& part : seg.spans) {
            part.relRow = 0;
            part.col = offset + part.relCol;
            part.row = rowIndex;
            if (part.rows <= 0) part.rows = 1;
        }
    }
}

// 对齐 C# PrintStringBuffer.ButtonsToDisplayLines 的骨架（按**列数**折行）
QList<ConsoleDisplayLine> ConsoleLayout::wrapSegments(QList<ConsoleSegment> segments,
                                                      ConsoleAlign align) const {
    QList<ConsoleDisplayLine> out;
    if (segments.isEmpty()) return out;

    const int limitCols = maxCols();
    QList<ConsoleSegment> current;

    const auto emitLine = [&](QList<ConsoleSegment> segs, bool logical) {
        ConsoleDisplayLine line;
        line.segments = std::move(segs);
        line.align = align;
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
        if (positioned || seg.relCol + seg.cols <= limitCols
            || (current.isEmpty() && seg.isButton)) {
            current.append(seg);
            continue;
        }
        // 段内切分
        int headCount = 0;
        int splitIndex = -1;
        bool canCut = false;
        if (!seg.isButton) {
            int c = seg.relCol;
            for (int k = 0; k < seg.spans.size(); ++k) {
                const ConsoleSpan& part = seg.spans.at(k);
                if (c + part.cols <= limitCols) { c += part.cols; continue; }
                if (part.canDivide() && divideIndex(part, c) > 0) {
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
                    const int n = divideIndex(part, part.relCol);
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
            segments.replace(i, tail);
            relayoutFrom(i);
            --i;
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
