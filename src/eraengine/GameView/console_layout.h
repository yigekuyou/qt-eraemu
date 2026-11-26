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

#include <QString>
#include <QList>
#include "console_types.h"

// ---------------------------------------------------------------------------
// ConsoleLayout —— 在配置画布的逻辑像素中推进、折行和对齐。
// 同时保留列/行投影供字符平面使用。窗口缩放由 QML 舞台处理。
// ---------------------------------------------------------------------------
class ConsoleLayout {
public:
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
    [[nodiscard]] int measureUnits(const QString& text, int startColumn = 0) const;

    void setButtonWrap(bool on) { m_buttonWrap = on; }
    void setCompatiLinefeedAs1739(bool on) { m_compatiLinefeed = on; }

    // ---- 排版 ----
    // 设置行内坐标和尺寸，返回正文的像素推进量。
    int layoutSegments(QList<ConsoleSegment>& segments) const;
    // 动态测量一个区块的格子数（cols/rows）与像素参考值
    void measurePart(ConsoleSpan& part, int startColumn = 0) const;
    // 填绝对网格坐标：col = 对齐平移 + relCol，row = rowIndex
    void placeLine(ConsoleDisplayLine& line, int rowIndex) const;
    // 按逻辑像素宽度折行（C# ButtonsToDisplayLines）
    [[nodiscard]] QList<ConsoleDisplayLine> wrapSegments(QList<ConsoleSegment> segments,
                                                         ConsoleAlign align) const;
    // C# getDivideIndex：一个文本区块在像素限内能放下的字符数
    [[nodiscard]] int divideIndex(const ConsoleSpan& part) const;

private:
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
