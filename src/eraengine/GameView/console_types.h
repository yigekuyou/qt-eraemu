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
#ifndef CONSOLE_TYPES_H
#define CONSOLE_TYPES_H

#include <QString>
#include <QStringList>
#include <QColor>
#include <QList>
#include <QVariantMap>
#include <QVariantList>
#include <QSizeF>
#include <QTextBoundaryFinder>
#include <algorithm>

// ---------------------------------------------------------------------------
// 控制台显示数据模型 —— 与 C# GameView 一一对应
//
//   C# AConsoleDisplayPart              -> ConsoleSpan      （最小单位区块）
//   C# ConsoleStyledString/Image/Shape  -> ConsoleSpan.kind
//   C# ConsoleButtonString              -> ConsoleSegment   （可点击段）
//   C# ConsoleDisplayLine               -> ConsoleDisplayLine（显示行）
//
// 层级（对齐 C# GameView/PrintStringBuffer.cs 顶部注释）：
//     ConsoleSpan  = 文本/图/形 + 样式 + 行内位置与宽度
//     ConsoleSegment = ConsoleSpan[] + 点击值 + 世代
//     ConsoleDisplayLine = ConsoleSegment[]
//
// 「最小单位区块」是 ConsoleSpan：它自带 pointX/width，QML 只需要为一
// 个 span 创建一个可视对象并按 pointX 摆放（也可以忽略 pointX 用 Row
// 自然排版）。段（ConsoleSegment）负责「是否可点击 / 点击值 / 世代」。
// ---------------------------------------------------------------------------

enum class ConsoleAlign { Left = 0, Center = 1, Right = 2 };

// C# StringStyle（GameView/StringStyle.cs）
struct ConsoleStyle {
    QColor  color;              // 前景色（无效表示用默认前景）
    QColor  bgColor;            // 背景色（SETBGCOLOR；无效表示透明=默认背景）
    QColor  buttonColor;        // 选中/悬停高亮色（无效表示默认）
    bool    bold = false;
    bool    italic = false;
    bool    underline = false;
    bool    strike = false;
    QString fontName;
    // C# ConsoleStyledString.colorChanged：这一段是否被显式改过颜色
    // （历史/日志模式下「没改过色」的段用 Config.LogColor 画）
    bool    colorChanged = false;

    bool operator==(const ConsoleStyle& o) const {
        return color == o.color && bgColor == o.bgColor && buttonColor == o.buttonColor
               && bold == o.bold && italic == o.italic && underline == o.underline
               && strike == o.strike && fontName == o.fontName;
    }
    bool operator!=(const ConsoleStyle& o) const { return !(*this == o); }
};

// Deterministic logical columns shared by GUI layout and headless callers.
// Grapheme boundaries keep combining sequences and surrogate pairs intact.
namespace ConsoleText {
inline constexpr int defaultTabWidth = 0;
inline int glyphColumns(QStringView glyph) {
    const QChar first = glyph.front();
    const ushort ch = first.unicode();
    if (ch < 0x80 || ch == 0x00a5 || (ch >= 0xff61 && ch <= 0xffdc)
        || (ch >= 0xffe8 && ch <= 0xffee)) return 1;
    // MS Gothic at 18px, measured with WinForms TextRenderer under Wine.
    // Unicode's Ambiguous class includes both 9px and 18px glyphs in this
    // face, e.g. —/―, ▪/■ and ╬/┼. Keep the distinction without font lookup.
    if (ch == 0x00a0 || ch == 0x00a9 || ch == 0x00ad || ch == 0x00b7
        || ch == 0x2000 || ch == 0x2002 || (ch >= 0x2004 && ch <= 0x200b)
        || (ch >= 0x2011 && ch <= 0x2014) || ch == 0x2022 || ch == 0x2122
        || (ch >= 0x2194 && ch <= 0x21ae) || ch == 0x21e7 || ch == 0x2219
        || ch == 0x2264 || ch == 0x2265 || (ch >= 0x254c && ch <= 0x2595)
        || (ch >= 0x25a2 && ch <= 0x25b1) || (ch >= 0x2660 && ch <= 0x2667)
        || ch == 0x2669 || ch == 0x266b || ch == 0x266c) return 1;
    // Fullwidth Latin letters belong to Script_Latin too.
    if (ch < 0xff00 && first.script() == QChar::Script_Latin) return 1;
    return 2;
}
inline int columns(QStringView text) {
    // Each printable ASCII code unit is its own one-column grapheme.
    if (std::all_of(text.begin(), text.end(), [](QChar ch) {
            return ch.unicode() >= 0x20 && ch.unicode() <= 0x7e;
        })) return static_cast<int>(text.size());
    QTextBoundaryFinder boundary(QTextBoundaryFinder::Grapheme, text);
    int count = 0;
    for (qsizetype start = 0, end; (end = boundary.toNextBoundary()) >= 0; start = end)
        count += glyphColumns(text.sliced(start, end - start));
    return count;
}
inline int tabAdvance(int column, int tabWidth) {
    // TextRenderer without ExpandTabs uses a two-column tab advance in MS Gothic.
    return tabWidth == 0 ? 2 : tabWidth - ((column % tabWidth + tabWidth) % tabWidth);
}
} // namespace ConsoleText

enum class ConsoleSpanKind { Text, Image, Shape, Box };
enum class ConsoleFlow { Grid, Graphics, Html, BufferedHtml };

// ---------------------------------------------------------------------------
// ConsoleSpan —— 最小单位区块（C# AConsoleDisplayPart）
// ---------------------------------------------------------------------------
struct ConsoleSpan {
    ConsoleSpanKind kind = ConsoleSpanKind::Text;
    QString  text;              // Text：内容；Image：资源名；Shape：形状类型
    ConsoleStyle style;
    bool inputEcho = false;    // Real counted display span, painted with QML TextField
    QString  raw;               // 原始文本（调试/回退）
    qreal tabStart = 0;          // Pixel cursor relative to the line/div origin
    QString expandedText;       // Character-plane projection when text contains tabs
    struct TextRun {
        QString text;
        qreal x;
    };
    QList<TextRun> textRuns;     // Runs with explicit pixel positions (tabs and field padding)
    int fieldColumns = 0;
    qsizetype fieldPadding = 0; // Left-aligned: trailing spaces; right-aligned: -(leading spaces + 1)
    QStringList fieldOtherRuns; // Other spans in this field when it contains multiple inline buttons
    [[nodiscard]] QStringView fieldText() const {
        if (fieldPadding < 0) return QStringView(text).sliced(-fieldPadding - 1);
        return QStringView(text).chopped(fieldPadding);
    }
    // Div content cursors survive flattening, so settings can remeasure them.
    quint64 tabGroup = 0;
    int tabOriginXpx = 0;
    int tabContentWidthPx = -1;
    [[nodiscard]] const QString& displayText() const {
        return expandedText.isNull() ? text : expandedText;
    }
    QString  altText;           // Image/Shape 取不到资源时的替代文本（C# AltText）

    // ---- 相对网格坐标（单位：区块长 / 区块高）----
    //   「区块长」= 一列（字号 / 2），「区块高」= 一行高。
    //   整数列用于字符平面。QML 消费排版给出的像素位置和宽度。
    //
    //   绝对坐标：col / row        —— 相对 root 全平面
    //   相对坐标：relCol / relRow  —— 相对所属「行」（QML 想按行容器摆放时用）
    //   格子数  ：cols / rows      —— 区块占几个单位（动态测量：文本按字符宽度，
    //                                 图片按目标尺寸、图形按百分比参数）
    int   col     = -1;         // 绝对列（<0 = 未布局）
    int   row     = 0;          // 绝对行（单位 = 行高）
    int   relCol  = -1;         // 行内相对列
    int   relRow  = 0;          // 行内相对行（恒 0）
    int   cols    = 0;          // 宽（单位数）
    int   rows    = 1;          // 高（单位数）

    // Exact position in logical columns. Explicit media geometry can start
    // between cell boundaries. relCol/col are the integer grid projection.
    double layoutColumn = 0;
    // ---- 绘制尺寸 ----
    qreal width    = -1;
    int   height   = -1;
    float xSubPixel = 0.0f;     // 亚像素累积（C# XsubPixel）
    // `<div rect='Xpx,...'>`：区块在 HTML 原点坐标系里的**累计像素** X。
    // 不能再把它逐段量化成列：80px / 7px = 11.428…，每段独立 qRound 得到
    // 0,11,23,34,46,57，第 10 个缩略图就比真实位置少 23px（约 3 格）。
    // 仅在 pointXLocked 为真时使用，允许负坐标。
    qreal positionedXpx = -1;
    int positionedTopPx = 0;   // relative HTML div origin, added after image ypos
    // C# ConsoleDivPart.DrawTo：graph.SetClip(内容框) —— 子内容越过 rect 就被裁掉，
    // 但**排版推进不变**（裁剪只影响绘制）。这里是本区块在所属 div 内容框里
    // **还剩多少可见**（引擎像素，已扣掉 margin/border/padding 与前面已排的内容）；
    // -1 = 不在 div 内、或 div 没给 width/height → 不裁。
    qreal clipWidthPx = -1;
    int clipHeightPx = -1;
    bool  pointXLocked = false; // <img pos=…> / <shape> 的绝对定位
    int   top = 0;              // 命中测试用（C# Top/Bottom）
    int   bottom = 0;

    // 兼容旧名（= relCol）
    [[nodiscard]] int pointX() const { return relCol; }

    // ---- Image / Shape 附加参数 ----
    int      imageId = -1;      // 资源 id（-1 = 未解析）
    // C#：未指定/零高度 = 字号；未指定/零宽度 = 按固有纵横比补宽度。
    // 显式数值默认是字号百分比，带 px 的维度由各自的标志标记。
    QSizeF   imageSize;
    // 资源自身的**固有像素**尺寸（宽度未指定时按它算纵横比，见 C# ConsoleImagePart：
    //   raw_width==0 -> Width = DestBaseSize.Width * height / DestBaseSize.Height）。
    // 由 ConsoleBackend 在生成 span 时一次性查好（避免排版期反复解码图片）。
    QSizeF   imageIntrinsic;
    // 量出来的**原始尺寸**（= C# ConsoleImagePart 的 Width/height，px）。
    // 摆放位置用格子（col/row + ypos 像素位移），**尺寸**用这一份：
    // 按整格（cols×列宽、rows×行高）画会把 180×180 的画像枠画成 184×176，
    // 立絵 180×260 画成 184×256 —— 图像本身被拉伸，边缘自然对不上。
    int      imageWidthPx  = 0;
    int      imageHeightPx = 0;
    // `<img ypos=N>`：N 是**字号百分比**的纵向偏移（C# ConsoleImagePart.raw_ypos）。
    // eraTW 的画像枠・時間停止・特效都是「另一张图叠在立絵上」：它们各自在被打印的
    // 那一行，靠 ypos 负偏移被拉回去盖住立絵 —— 不实现 ypos，框就落在立絵下面一行。
    int      yposRaw = 0;
    bool     widthIsPixels = false;
    bool     heightIsPixels = false;
    bool     yposIsPixels = false;
    // `<img srcb=...>`：按钮**选中/悬停态**的替换图（C# ButtonResourceName：
    // DrawTo 在 isSelecting||isFocus 时改画 cImageB —— eraTW 立绘在按钮里
    // 平时显示 src、被指向时显示 srcb）。仅显示语义，不影响布局。
    QString  imageButton;
    // C# BoxBorder.DrawBorder 的 div 盒子（背景填充 / 一条边框）：几何是**引擎
    // 像素**，QML 按它直接摆，不参与网格推进。
    int      boxWidthPx  = 0;
    int      boxHeightPx = 0;
    // 四角圆角半径（左上, 右上, 右下, 左下，px）；空/Qt<6.7 时退化为直角。
    // 只有背景填充块带它（边框条是矩形，四角由圆角留白体现）。
    QList<int> boxRadii;
    // 盒子边框宽度（px，0 = 无边框）。C# BoxBorder.DrawBorder 画的是「边框环 +
    // 背景填充」两层：环的外沿是盒子矩形、内沿缩进一个边框宽。
    // 这里交给 QML 的 Rectangle.border 一次画完（能跟着圆角走）。
    //  > 0 时 style.color = **边框色**，boxFillColor = 背景填充（无效 = 透明）；
    //  == 0 时 style.color 就是填充色（旧语义，保持兼容）。
    int boxBorderWidthPx = 0;
    QColor boxFillColor;
    QString  shapeType;         // "space" | "rect" | "line" | "polygon"
    QList<int> shapeParams;     // 百分比参数（× FontSize / 100）
    // rect 四参数按 C# 语义为 x, y, width, height；这里保存换算后的像素几何。
    int shapeX = 0;
    int shapeY = 0;
    int shapeWidth = 0;
    int shapeHeight = 0;
    bool     transparentShape = false;
    bool     error = false;     // 字体/资源异常（C# part.Error）

    [[nodiscard]] bool canDivide() const { return kind == ConsoleSpanKind::Text && !error; }

    // 图层名：QML 侧按 root / text / image（含图形）分三层渲染
    [[nodiscard]] static QString layerName(ConsoleSpanKind k) {
        switch (k) {
        case ConsoleSpanKind::Image: return QStringLiteral("image");
        case ConsoleSpanKind::Shape: return QStringLiteral("shape");
        case ConsoleSpanKind::Box:   return QStringLiteral("shape");
        default:                     return QStringLiteral("text");
        }
    }
    [[nodiscard]] QString layer() const { return layerName(kind); }
    [[nodiscard]] qreal displayWidth() const { return width > 0 ? width : 0; }

    QVariantMap toVariantMap() const {
        QVariantMap m;
        switch (kind) {
        case ConsoleSpanKind::Image: m.insert("kind", "image"); break;
        case ConsoleSpanKind::Shape: m.insert("kind", "shape"); break;
        case ConsoleSpanKind::Box:   m.insert("kind", "box");   break;
        default:                     m.insert("kind", "text");  break;
        }
        m.insert("text", displayText());
        m.insert("inputEcho", inputEcho);
        m.insert("altText", altText);
        // 网格坐标（单位 = 区块长 / 区块高）—— QML 用它 × 自己的单元格大小
        m.insert("col", col);
        m.insert("row", row);
        m.insert("cols", cols);
        m.insert("rows", rows);
        m.insert("relCol", relCol);
        m.insert("relRow", relRow);
        // 像素参考值（可忽略）
        m.insert("w", width);
        m.insert("h", height);
        m.insert("xSubPixel", xSubPixel);
        m.insert("pointXLocked", pointXLocked);
        m.insert("positionedXpx", positionedXpx);
        m.insert("clipWidth", clipWidthPx);
        m.insert("clipHeight", clipHeightPx);
        m.insert("top", top);
        m.insert("bottom", bottom);
        m.insert("boxW", boxWidthPx);
        if (boxBorderWidthPx > 0) m.insert("borderW", boxBorderWidthPx);
        // 与 style.color 同口径给 #AARRGGBB 字符串，QML 端两处都用 color 属性接收。
        if (boxFillColor.isValid()) m.insert("fill", boxFillColor.name(QColor::HexArgb));
        m.insert("boxH", boxHeightPx);
        if (!boxRadii.isEmpty()) {
            QVariantList radii;
            for (int r : boxRadii) radii.append(r);
            m.insert("radii", radii);
        }
        m.insert("imageId", imageId);
        m.insert("imageW", imageSize.width());
        m.insert("imageH", imageSize.height());
        if (!imageButton.isEmpty()) m.insert("imageButton", imageButton);
        m.insert("shapeType", shapeType);
        if (transparentShape) m.insert(QStringLiteral("transparentShape"), true);
        m.insert("shapeX", shapeX);
        m.insert("shapeY", shapeY);
        m.insert("shapeWidth", shapeWidth);
        m.insert("shapeHeight", shapeHeight);
        QVariantList params;
        for (int p : shapeParams) params.append(p);
        m.insert("shapeParams", params);
        if (style.color.isValid())       m.insert("color", style.color.name(QColor::HexArgb));
        if (style.bgColor.isValid())     m.insert("bgColor", style.bgColor.name(QColor::HexArgb));
        if (style.buttonColor.isValid()) m.insert("buttonColor", style.buttonColor.name(QColor::HexArgb));
        m.insert("bold", style.bold);
        m.insert("italic", style.italic);
        m.insert("underline", style.underline);
        m.insert("strike", style.strike);
        if (!style.fontName.isEmpty()) m.insert("fontName", style.fontName);
        m.insert("colorChanged", style.colorChanged);
        m.insert("error", error);
        return m;
    }
};

// ---------------------------------------------------------------------------
// ConsoleSegment —— 可点击段（C# ConsoleButtonString）
//
// 一个显示行由若干段组成：文本段（IsButton=false）与按钮段（IsButton=true）。
// `generation` 与 EmueraConsole 的世代机制对应：新一批输出/新的 INPUT
// 之后，旧世代的段不再可点击。
// ---------------------------------------------------------------------------
struct ConsoleSegment {
    // `<div depth='N'>` 的绘制层次（C# HtmlDivTag.Depth / ConsoleDivPart.Depth）。
    // 0 = 普通正文段（也是没写 depth 的 div 的默认值）。C# 在 EmueraConsole
    // 绘制时把可见 div 按 depth **降序**排开（EmueraConsole.cs:1699
    // `Array.Sort(edepth, (a, b) => -a.CompareTo(b))`），逐个 depth 调
    // DrawPartTo，其中 depth == 0 那一步先画正文再画 depth 0 的 div：
    //     depth > 0 降序 → 正文 → depth <= 0 降序
    // 所以 **depth 小 = 后画 = 更靠近观察者**（FL3.8 拠点地图的节点 depth=1
    // 压在底图 depth=10 之上，depth=-1 的面板压在正文之上）。
    // 段在行内是扁平数组、QML 的 z = 段序号，所以这个顺序必须在这里排好。
    int  divDepth = 0;
    // HTML button/nonbutton pos: font-size percentage, independent of div cursors.
    bool pointXLocked = false;
    int positionPercent = 0;
    QList<ConsoleSpan> spans;
    qreal leadingSpacePx = 0;     // HTML cell padding, consumed by layout only
    qreal trailingSpacePx = 0;
    qsizetype cellSegmentCount = 0; // Nonzero on the first segment of an HTML cell
    bool    isButton  = false;
    bool    isInteger = false;      // 点击值是整数（INPUT 才可用）
    qint64  intValue  = 0;
    QString strValue;
    QString tooltip;                // C# Title（ToolTip）
    QString tooltipText;             // Presentation text from the print operation.
    quint64 generation = 0;
    bool    enabled = true;
    bool    errPos  = false;        // C# ErrPos != null（错误行按钮）

    // ---- 网格坐标（单位 = 区块长 / 区块高）----
    double layoutColumn = 0;       // 行内逻辑列位置
    double layoutColumns = 0;      // 排版宽度（逻辑列）
    int relCol = 0;                 // 行内相对列
    int col    = 0;                 // 绝对列
    int row    = 0;                 // 绝对行
    int cols   = 0;                 // 宽（单位数）
    int width  = 0;                 // 像素参考宽

    [[nodiscard]] QString plainText() const {
        QString s;
        for (const ConsoleSpan& sp : spans) {
            if (sp.kind == ConsoleSpanKind::Text) s += sp.text;
        }
        return s;
    }

    // 这一段是否含某个图层的区块（QML 分层渲染时用来分发）
    [[nodiscard]] bool hasLayer(const QString& layer) const {
        for (const ConsoleSpan& sp : spans) {
            if (ConsoleSpan::layerName(sp.kind) == layer) return true;
        }
        return false;
    }

    QVariantMap toVariantMap() const {
        QVariantList parts;
        parts.reserve(spans.size());
        for (const ConsoleSpan& sp : spans) parts.append(sp.toVariantMap());
        QVariantMap m;
        m.insert("parts", parts);
        m.insert("isButton", isButton);
        m.insert("isInteger", isInteger);
        m.insert("intValue", intValue);
        m.insert("strValue", strValue);
        m.insert("tooltip", tooltip);
        m.insert("generation", QVariant::fromValue<qulonglong>(generation));
        m.insert("enabled", enabled && isButton);
        m.insert("relCol", relCol);
        m.insert("col", col);
        m.insert("row", row);
        m.insert("cols", cols);
        m.insert("width", width);
        m.insert("plain", plainText());
        return m;
    }
};

// ---------------------------------------------------------------------------
// ConsoleDisplayLine —— 显示行（C# ConsoleDisplayLine）
// ---------------------------------------------------------------------------
struct ConsoleDisplayLine {
    QList<ConsoleSegment> segments;
    ConsoleAlign align = ConsoleAlign::Left;
    ConsoleFlow flow = ConsoleFlow::Grid;
    int  lineNo = -1;                  // 全局行号（C# LineNo）
    bool isLogicalLine = true;         // 折行产生的续行为 false
    bool continues = false;            // PRINTN：下一次提交接到本显示行
    bool isTemporary = false;          // 临时行（下一行加入时被顶掉）
    QColor textBackground;             // TEXT_BGC_ON，按行捕获；无效表示透明
    double layoutOffset = 0;          // 对齐平移量（逻辑列）
    int  pointOffset = 0;              // 对齐产生的整行平移（C# SetAlignment）
    // 行的**稳定身份**（ConsoleBuffer 在 appendLine 时发号，单调递增）。
    // 按行缓存用它作键：头部裁剪/CLEARLINE 会平移缓冲下标，但 serial 不变
    // —— 缓存不再因「行号前移」整表作废。
    quint64 serial = 0;

    [[nodiscard]] bool isEmpty() const { return segments.isEmpty(); }

    [[nodiscard]] QString plainText() const {
        QString s;
        for (const ConsoleSegment& seg : segments) s += seg.plainText();
        return s;
    }

    [[nodiscard]] int width() const {
        int w = 0;
        for (const ConsoleSegment& seg : segments) w += seg.width;
        return w;
    }
    // 行宽（单位 = 区块长）
    [[nodiscard]] int widthUnits() const {
        int w = 0;
        for (const ConsoleSegment& seg : segments) w += seg.cols;
        return w;
    }

    QVariantMap toVariantMap() const {
        QVariantList segs;
        segs.reserve(segments.size());
        for (const ConsoleSegment& seg : segments) segs.append(seg.toVariantMap());
        QVariantMap out;
        out.insert("segments", segs);
        out.insert("align", static_cast<int>(align));
        out.insert("lineNo", lineNo);
        out.insert("isLogicalLine", isLogicalLine);
        out.insert("temporary", isTemporary);
        if (textBackground.isValid())
            out.insert("textBackground", textBackground.name(QColor::HexArgb));
        out.insert("pointOffset", pointOffset);
        out.insert("width", width());
        out.insert("cols", widthUnits());
        out.insert("kind", segments.size() == 1 && segments.first().isButton
                               ? "button" : "text");
        out.insert("plain", plainText());
        return out;
    }
};

#endif // CONSOLE_TYPES_H
