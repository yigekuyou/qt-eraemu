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
#ifndef CONSOLE_LAYOUT_H
#define CONSOLE_LAYOUT_H

#include <QFont>
#include <QString>
#include <QList>
#include "console_types.h"

// ---------------------------------------------------------------------------
// 按固定逻辑列排版；字体只影响字形绘制，不参与几何计算。
// ---------------------------------------------------------------------------
class ConsoleLayout {
public:
    void setFontName(const QString& name) { m_fontName = name; }
    [[nodiscard]] const QString& fontName() const { return m_fontName; }
    [[nodiscard]] QFont fontForStyle(const ConsoleStyle& style) const;
    [[nodiscard]] bool usesMsGothic(const ConsoleStyle& style) const;
    [[nodiscard]] int textColumnWidthPx(const ConsoleStyle& style) const;
    void setFontSize(int px) { if (px > 0) m_fontSize = px; }
    [[nodiscard]] int fontSize() const { return m_fontSize; }

    void setLineHeight(int px) { if (px > 0) m_lineHeight = px; }
    [[nodiscard]] int lineHeight() const { return m_lineHeight; }

    void setTabWidth(int columns) { m_tabWidth = qBound(0, columns, 64); }
    [[nodiscard]] int tabWidth() const { return m_tabWidth; }

    // 一个「区块长」（列）等于多少像素 —— QML 侧也应取同一个值
    [[nodiscard]] int columnWidthPx() const { return qMax(1, m_fontSize / 2); }
    // 逻辑网格列/行数：只由配置推导后显式固定（syncConsoleGrid），不再随窗口变化
    void setGridColumns(int columns) { if (columns > 0) m_gridColumns = columns; }
    [[nodiscard]] int gridColumns() const { return m_gridColumns; }
    void setGridRows(int rows) { if (rows > 0) m_gridRows = rows; }
    [[nodiscard]] int gridRows() const { return m_gridRows; }
    // root 全平面的固定列数
    [[nodiscard]] int maxCols() const;
    [[nodiscard]] int stageWidthPx() const { return m_stageWidthPx; }
    void setStageWidthPx(int width) { m_stageWidthPx = width; }
    [[nodiscard]] int maxWidthPx() const {
        return m_stageWidthPx > 0 ? m_stageWidthPx : maxCols() * columnWidthPx();
    }

    // ---- 单位（网格）换算 ----
    [[nodiscard]] QString fillLine(const QString& pattern, const ConsoleStyle& style, int columns) const;
    [[nodiscard]] int measureUnits(const QString& text, int startColumn = 0) const;

    void setButtonWrap(bool on) { m_buttonWrap = on; }
    void setCompatiLinefeedAs1739(bool on) { m_compatiLinefeed = on; }

    // ---- 排版 ----
    // 根据逻辑列和显式图片/形状尺寸计算区块几何
    void measurePart(ConsoleSpan& part, qreal startPx = 0) const;
    // 填绝对网格坐标：col = 对齐平移 + relCol，row = rowIndex
    void placeLine(ConsoleDisplayLine& line, int rowIndex) const;
    void padCell(QList<ConsoleSegment>& segments, qsizetype first, qreal widthPx, bool alignRight) const;
    // 按该行的排版单位折行
    [[nodiscard]] QList<ConsoleDisplayLine> wrapSegments(QList<ConsoleSegment> segments,
                                                         ConsoleAlign align, ConsoleFlow flow) const;
private:
    [[nodiscard]] int lineWidthPx(ConsoleFlow flow) const {
        return flow == ConsoleFlow::Grid ? maxCols() * columnWidthPx() : maxWidthPx();
    }
    qreal layoutSegments(QList<ConsoleSegment>& segments) const;
    [[nodiscard]] qreal measureText(QStringView text, qreal startPx, int textCell,
                                    ConsoleSpan* part = nullptr) const;
    [[nodiscard]] int divideIndex(const ConsoleSpan& part, qreal remainingPx, bool forceOne) const;

    QString m_fontName;
    int  m_fontSize = 18;
    int  m_lineHeight = 19;
    int  m_tabWidth = ConsoleText::defaultTabWidth;
    int  m_stageWidthPx = 0;

    int  m_gridColumns = 80;
    int  m_gridRows = 25;
    bool m_buttonWrap = true;
    bool m_compatiLinefeed = false;
};

#endif // CONSOLE_LAYOUT_H
