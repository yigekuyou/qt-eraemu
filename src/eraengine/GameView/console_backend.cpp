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
#include "console_backend.h"
#include "image_operation_queue.h"
#include "graphics_store.h"
#include "ExtensionApi/extension_api.h"
#include "button_string_creator.h"
#include "resource_image_provider.h"
#include "key_map.h"
#include "GameData/ast/ast_builder.h"
#include "GameData/ast/print_template.h"
#include "GameData/ast/print_lines.h"
#include "eraengine_log.h"   // eraTrace（文本框/输入裁决留痕）

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>
#include <QElapsedTimer>
#include <QRegularExpression>
#include <QFile>
#include <QTextStream>
#include <QCoreApplication>
#include <QFont>
#include <QFontMetrics>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QMetaProperty>
#include <QJsonDocument>
#include <QScopeGuard>
#include <QThread>
#include <chrono>

namespace {
QString strictFontText(const QString& text, const QString& family, int pixelSize, bool strict)
{
    if (!strict || family.isEmpty() || text.isEmpty()) return text;
    QFont font(family);
    if (pixelSize > 0) font.setPixelSize(pixelSize);
    const QFontMetrics metrics(font);
    QString result;
    result.reserve(text.size());
    for (qsizetype i = 0; i < text.size();) {
        const uint codePoint = text.at(i).isHighSurrogate() && i + 1 < text.size()
            && text.at(i + 1).isLowSurrogate()
            ? QChar::surrogateToUcs4(text.at(i), text.at(i + 1))
            : text.at(i).unicode();
        const int units = codePoint > 0xFFFF ? 2 : 1;
        result += metrics.inFontUcs4(codePoint) ? text.mid(i, units) : QString(QChar(0x25A1));
        i += units;
    }
    return result;
}

// Map glyphs share the advances used by ConsoleLayout, even when Qt's
// rasterizer or a substitute font gives a glyph a different native advance.
bool appendGridPaintRuns(QVariantList& runs, const ConsoleSpan::TextRun& run,
                         const QFontMetricsF& metrics, int cellWidth) {
    const QStringView text(run.text);
    if (text.isEmpty()) return false;
    const auto append = [&runs](QStringView chunk, qreal x, qreal scale = 1.) {
        runs.append(QVariantMap{{QStringLiteral("text"), chunk.toString()},
                                {QStringLiteral("x"), x}, {QStringLiteral("scaleX"), scale}});
    };
    if (text.isRightToLeft()) {
        append(text, run.x);
        return false;
    }
    qreal x = run.x;
    qreal chunkX = x;
    qsizetype chunkStart = 0;
    bool adjusted = false;
    QTextBoundaryFinder boundary(QTextBoundaryFinder::Grapheme, text);
    for (qsizetype start = 0, end; (end = boundary.toNextBoundary()) >= 0; start = end) {
        const QStringView glyph = text.sliced(start, end - start);
        const qreal advance = ConsoleText::glyphColumns(glyph) * cellWidth;
        const qreal natural = glyph.size() == 1 ? metrics.horizontalAdvance(glyph.front())
                                               : metrics.horizontalAdvance(glyph.toString());
        if (!qFuzzyCompare(natural, advance)) {
            if (start > chunkStart) append(text.sliced(chunkStart, start - chunkStart), chunkX);
            append(glyph, x, natural > 0 ? advance / natural : 1.);
            chunkStart = end;
            chunkX = x + advance;
            adjusted = true;
        }
        x += advance;
    }
    if (chunkStart < text.size()) append(text.sliced(chunkStart), chunkX);
    return adjusted;
}

bool isInputKind(InstructionToken token, InputKind kind) {
    return token.keyword == InstructionKeyword::Input && token.mode<InputKind>() == kind;
}

bool inputExpectsString(InstructionToken token) {
    return token.keyword == InstructionKeyword::Input && token.has(InstructionSuffix::String);
}

bool inputExpectsAnyKey(InstructionToken token) {
    return token.keyword == InstructionKeyword::Wait && token.mode<WaitKind>() != WaitKind::Async;
}

// Expand the Skia textbox repeat syntax before splitting into submissions.
// Bound script-driven expansion independently of the recursion depth.
bool expandInputMacro(QStringView source, qsizetype& pos, QString& result, int depth = 0) {
    constexpr qsizetype maxSize = 1024 * 1024;
    if (depth > 64) return false;
    bool skipBreak = false;
    while (pos < source.size() && (depth == 0 || source.at(pos) != QLatin1Char(')'))) {
        const QChar ch = source.at(pos++);
        if (ch == QLatin1Char('(')) {
            QString group;
            if (!expandInputMacro(source, pos, group, depth + 1)) return false;
            qsizetype count = 1;
            if (pos < source.size() && source.at(pos++) == QLatin1Char(')')
                && pos < source.size() && source.at(pos) == QLatin1Char('*')) {
                const qsizetype begin = ++pos;
                while (pos < source.size() && source.at(pos).isDigit()) ++pos;
                count = source.sliced(begin, pos - begin).toLongLong();
            }
            if (!group.isEmpty()) {
                if (count > (maxSize - result.size()) / group.size()) return false;
                result += group.repeated(count);
            }
        } else if (ch == QLatin1Char('\\') && pos < source.size()) {
            const QChar escaped = source.at(pos++);
            if (escaped == QLatin1Char('e')) {
                result += QStringLiteral("\\e\n");
                skipBreak = true;
            } else if (escaped == QLatin1Char('n')) {
                if (!skipBreak) result += QLatin1Char('\n');
                skipBreak = false;
            } else if (escaped == QLatin1Char('r')) {
                result += QLatin1Char('\r');
            } else if (escaped != QLatin1Char('\n')) {
                result += escaped;
            }
        } else {
            result += ch;
        }
        if (result.size() > maxSize) return false;
    }
    return true;
}

// C# newGeneration() 只处理需要值的输入请求，并把请求分成两个世代分支：
//   * StrValue / AnyValue / StrButton -> 字符串分支；
//   * IntValue / IntButton            -> 整数分支。
// EnterKey/Void（WAIT、WAITANYKEY、FORCEWAIT、ANYKEY、TWAIT）不需要值，
// PrimitiveMouseKey（INPUTMOUSEKEY）虽然需要值，却不属于上述两个分支。
enum class InputGenerationKind { NoValue, MouseKey, String, Integer };

InputGenerationKind inputGenerationKind(InstructionToken token) {
    if (inputExpectsAnyKey(token)) return InputGenerationKind::NoValue;
    if (isInputKind(token, InputKind::MouseKey)) return InputGenerationKind::MouseKey;
    if (inputExpectsString(token) || isInputKind(token, InputKind::Any))
        return InputGenerationKind::String;
    return InputGenerationKind::Integer;
}

// 区块的绘制范围折算成「相对所属显示行的行号区间」（含端点）：
//   上端 = ceil(topPx / lineH)                 —— C# ConsoleEscapedParts.Add：
//          `(int)Math.Ceiling((float)p.Top / Config.LineHeight) + lineNo`
//          （ypos 为负时探到上一行，因此可以是负数）
//   下端 = floor((topPx + height - 1) / lineH) —— C#：
//          `(int)Math.Floor((float)Math.Max(0, p.Bottom - 1) / Config.LineHeight) + lineNo`
// 普通的一行文本得到 (0, 0)。
void spanRowExtent(const ConsoleSpan& part, int lineHeight, int& topRow, int& bottomRow) {
    const int lineH = qMax(1, lineHeight);
    // measurePart() 已将 positionedTopPx 合并进 part.top；这里直接使用最终的
    // 相对锚点行像素，避免 div span 被重复加一遍 rect.y。
    const int topPx = part.top;
    int heightPx = part.height;
    // Box 在 measurePart 里只按「1 行」记账，可见高度在 boxHeightPx
    // （<div rect> 的背景/边框可以比一行高得多）。
    if (part.kind == ConsoleSpanKind::Box && part.boxHeightPx > 0)
        heightPx = part.boxHeightPx;
    if (heightPx <= 0) heightPx = lineH;
    topRow = static_cast<int>(std::ceil(static_cast<double>(topPx) / lineH));
    bottomRow = static_cast<int>(std::floor(
        static_cast<double>(topPx + heightPx - 1) / lineH));
}

// 该行有没有画出本行范围的区块（跨行图 / ypos 负偏移 / <div rect> 像素层）。
bool lineHasOverhang(const ConsoleDisplayLine& line, int lineHeight) {
    for (const ConsoleSegment& seg : line.segments) {
        for (const ConsoleSpan& part : seg.spans) {
            int topRow = 0, bottomRow = 0;
            spanRowExtent(part, lineHeight, topRow, bottomRow);
            if (topRow < 0 || bottomRow > 0) return true;
        }
    }
    return false;
}
// Serialize display facts, not the HTML source: ordinary PRINT and wrapped
// continuations participate in HTML_GETPRINTEDSTR too (C# DisplayLine2Html).
QString htmlEscape(const QString& text) {
    return text.toHtmlEscaped().replace(QLatin1Char('\''), QStringLiteral("&apos;"));
}

QString htmlColor(const QColor& color) {
    return color.name(color.alpha() == 255 ? QColor::HexRgb : QColor::HexArgb);
}

QString spanHtml(const ConsoleSpan& span) {
    if (span.kind == ConsoleSpanKind::Image) {
        QString html = QStringLiteral("<img src='%1'").arg(htmlEscape(span.text));
        if (!span.imageButton.isEmpty())
            html += QStringLiteral(" srcb='%1'").arg(htmlEscape(span.imageButton));
        const auto length = [&html](const char* name, int value, bool pixels) {
            if (value != 0)
                html += QStringLiteral(" %1='%2%3'").arg(QLatin1String(name))
                            .arg(value).arg(pixels ? "px" : "");
        };
        length("width", qMax(0, int(span.imageSize.width())),
               span.widthIsPixels);
        length("height", qMax(0, int(span.imageSize.height())),
               span.heightIsPixels);
        length("ypos", span.yposRaw, span.yposIsPixels);
        return html + QLatin1Char('>');
    }
    if (span.kind == ConsoleSpanKind::Shape) {
        QStringList params;
        for (int value : span.shapeParams) params.append(QString::number(value));
        return QStringLiteral("<shape type='%1' param='%2'>")
            .arg(htmlEscape(span.shapeType), params.join(QLatin1Char(',')));
    }
    if (span.kind != ConsoleSpanKind::Text) return span.altText;

    const auto& style = span.style;
    QString start, end;
    const auto tag = [&start, &end](const QString& open, const QString& close) {
        start += open;
        end.prepend(close);
    };
    QString font;
    if (!style.fontName.isEmpty())
        font += QStringLiteral(" face='%1'").arg(htmlEscape(style.fontName));
    if (style.colorChanged && style.color.isValid())
        font += QStringLiteral(" color='%1'").arg(htmlColor(style.color));
    if (style.bgColor.isValid())
        font += QStringLiteral(" bgcolor='%1'").arg(htmlColor(style.bgColor));
    if (style.buttonColor.isValid())
        font += QStringLiteral(" bcolor='%1'").arg(htmlColor(style.buttonColor));
    if (!font.isEmpty()) tag("<font" + font + ">", "</font>");
    if (style.strike) tag("<s>", "</s>");
    if (style.underline) tag("<u>", "</u>");
    if (style.italic) tag("<i>", "</i>");
    if (style.bold) tag("<b>", "</b>");
    return start + htmlEscape(span.text) + end;
}

QString displayLineHtml(const ConsoleDisplayLine& line) {
    QString html;
    for (const auto& seg : line.segments) {
        const bool tagged = seg.isButton || !seg.tooltip.isEmpty() || seg.pointXLocked;
        if (tagged) {
            html += seg.isButton
                ? QStringLiteral("<button value='%1'").arg(htmlEscape(
                      seg.isInteger ? QString::number(seg.intValue) : seg.strValue))
                : QStringLiteral("<nonbutton");
            if (!seg.tooltip.isEmpty())
                html += QStringLiteral(" title='%1'").arg(htmlEscape(seg.tooltip));
            if (seg.pointXLocked)
                html += QStringLiteral(" pos='%1'").arg(seg.positionPercent);
            html += QLatin1Char('>');
        }
        for (const auto& span : seg.spans) html += spanHtml(span);
        if (tagged) html += seg.isButton ? "</button>" : "</nonbutton>";
    }
    return html;
}
} // namespace

ConsoleBackend::ConsoleBackend(QObject* parent)
    : QAbstractListModel(parent)
{
    m_documentSnapshot.setRebaseRows(true);
    m_historyModel.setSourceModel(this);
    // The source model is immediate for existing headless consumers. In GUI
    // mode it mirrors the document's aggregate notifications and snapshot data.
    connect(&m_documentSnapshot, &QAbstractItemModel::rowsAboutToBeInserted, this,
            [this](const QModelIndex&, int first, int last) {
                if (framePacingAttached()) beginInsertRows({}, first, last);
            });
    connect(&m_documentSnapshot, &QAbstractItemModel::rowsInserted, this,
            [this] { if (framePacingAttached()) endInsertRows(); });
    connect(&m_documentSnapshot, &QAbstractItemModel::rowsAboutToBeRemoved, this,
            [this](const QModelIndex&, int first, int last) {
                if (framePacingAttached()) beginRemoveRows({}, first, last);
            });
    connect(&m_documentSnapshot, &QAbstractItemModel::rowsRemoved, this,
            [this] { if (framePacingAttached()) endRemoveRows(); });
    connect(&m_documentSnapshot, &QAbstractItemModel::modelAboutToBeReset, this,
            [this] { if (framePacingAttached()) beginResetModel(); });
    connect(&m_documentSnapshot, &QAbstractItemModel::modelReset, this,
            [this] { if (framePacingAttached()) endResetModel(); });
    connect(&m_documentSnapshot, &QAbstractItemModel::dataChanged, this,
            [this](const QModelIndex& first, const QModelIndex& last, const QList<int>& roles) {
                if (framePacingAttached()) emit dataChanged(index(first.row()), index(last.row()), roles);
            });
    m_publicationWake.setSingleShot(true);
    m_publicationWake.setTimerType(Qt::PreciseTimer);
    connect(&m_publicationWake, &QTimer::timeout, this, &ConsoleBackend::requestWindowUpdate);
    connect(&m_animeTimer, &QTimer::timeout, this, [this] {
        if (m_waitingInput && !m_timedInput) {
            const QStringList animated = GraphicsStore::animatedSpriteNames();
            if (m_publicationSink) {
                bool changed = false;
                for (const auto& sprite : animated) {
                    if (!ResourceImageProvider::refreshPinnedImage(sprite)) continue;
                    m_publicationSprites.insert(sprite);
                    changed = true;
                }
                if (changed) requestRefresh();
            } else if (!animated.isEmpty()) emit spriteImagesChanged(animated);
        }
    });
    connect(&GraphicsStore::instance(), &GraphicsStore::spritePixelsDirty, this, [this] {
        if (m_autoRedraw) scheduleFrame();
    });
    connect(&GraphicsStore::instance(), &GraphicsStore::cbgSpriteLayersChanged, this, [this] {
        if (QThread::currentThread() == thread()) rebuildCbgSpriteLayers();
    }, Qt::DirectConnection);
    // An unexposed window may miss its UI acknowledgement.
    m_presentationFallback.setSingleShot(true);
    m_presentationFallback.setInterval(50);
    connect(&m_presentationFallback, &QTimer::timeout, this, [this]() {
        const auto generation = m_presentationGeneration;
        if (m_presentationNeedsPublication) flush();
        notifyFramePresented(generation);
    });
}

void ConsoleBackend::setPublicationSink(std::function<void(Publication)> sink) {
    m_publicationSink = std::move(sink);
    if (!m_publicationSink) return;
    // QObject notifications are local to the producer. Coalesce property-only
    // changes too: INPUT, SETTEXTBOX and layer changes may print no new line.
    QSet<int> connected;
    const auto stateSlot = metaObject()->method(metaObject()->indexOfSlot("scheduleStatePublication()"));
    for (int i = QAbstractListModel::staticMetaObject.propertyCount(); i < metaObject()->propertyCount(); ++i) {
        const auto property = metaObject()->property(i);
        if (!property.hasNotifySignal() || property.notifySignal().parameterCount() != 0
            || connected.contains(property.notifySignalIndex())) continue;
        connected.insert(property.notifySignalIndex());
        connect(this, property.notifySignal(), this, stateSlot, Qt::UniqueConnection);
    }
}

void ConsoleBackend::adoptTimers() {
    m_publicationWake.setParent(this);
    m_animeTimer.setParent(this);
    m_presentationFallback.setParent(this);
}

ConsoleBackend::Publication ConsoleBackend::preparePublication() {
    const auto version = ++m_rangeVersion;
    m_publishedMarks.push_back({version, m_buffer.count(), m_imageLayerTrimmedRows, m_documentEpoch});
    while (m_publishedMarks.size() > 64)
        m_publishedMarks.pop_front();
    const auto acknowledged = m_rangeAck->load(std::memory_order_acquire);
    while (!m_changedRanges.empty() && m_changedRanges.front().version <= acknowledged)
        m_changedRanges.pop_front();
    // Buffer count the GUI reached with the last acknowledged publication.
    // The document snapshot can be suppressed (REDRAW 0) while the buffer
    // still advances; in that case no changed range is recorded and `first`
    // may land on the stale snapshot's tail row, one row past the consumer.
    while (m_publishedMarks.size() > 1 && m_publishedMarks.front().version < acknowledged)
        m_publishedMarks.pop_front();
    int acknowledgedRows = 0;
    if (!m_publishedMarks.empty() && m_publishedMarks.front().version == acknowledged
        && m_publishedMarks.front().epoch == m_documentEpoch) {
        const qint64 trimSinceAck = m_imageLayerTrimmedRows - m_publishedMarks.front().trimmedRows;
        acknowledgedRows = int(qBound<qint64>(qint64(0),
                                              m_publishedMarks.front().bufferCount - trimSinceAck,
                                              qint64(std::numeric_limits<int>::max())));
    }
    const int total = m_documentSnapshot.rowCount();
    quint64 firstSerial = m_buffer.issuedSerial() + 1;
    for (const auto& change : m_changedRanges)
        if (change.epoch == m_documentEpoch) firstSerial = qMin(firstSerial, change.firstSerial);
    const auto& lines = m_buffer.lines();
    const auto boundary = std::lower_bound(lines.cbegin(), lines.cend(), firstSerial,
        [](const ConsoleDisplayLine& line, quint64 serial) { return line.serial < serial; });
    int first = qMin(total, static_cast<int>(boundary - lines.cbegin()));
    first = qBound(0, first, total);
    // Never start past the row count the consumer acknowledged: the tail is
    // cumulative, so re-sending an overlap is safe while skipping a row is not.
    first = qMin(first, acknowledgedRows);
    auto rows = m_documentSnapshot.rowsFrom(first);
    const int firstBuffer = qMin(first, m_buffer.count());
    auto bufferTail = m_buffer.lines().mid(firstBuffer);
    QMap<int, PublishedImages> images;
    for (auto it = m_publishedImages.lowerBound(first); it != m_publishedImages.cend(); ++it)
        images.insert(it.key(), it.value());
    m_publishedRangeRows += rows.size();
    return [rows = std::move(rows), first, total, version, ack = m_rangeAck,
        bufferTail = std::move(bufferTail), firstBuffer, bufferCount = m_buffer.count(),
        capacity = m_buffer.capacity(), logical = m_buffer.logicalLineCount(), issuedSerial = m_buffer.issuedSerial(),
        stageRows = m_stageSnapshot.rowsSnapshot(),
        tail = m_tailRow ? std::optional<ConsoleDisplayLine>{displayLine(m_buffer.count())} : std::nullopt,
        images = std::move(images),
        m_imageReach = m_imageReach,
        m_publishedLineHeight = m_publishedLineHeight,
        m_layout = m_layout,
        m_stageImageBlocks = m_stageImageBlocks,
        m_stageBackImageBlocks = m_stageBackImageBlocks,
        m_stageStart = m_stageStart,
        m_stageMode = m_stageMode,
        m_stageInputRowReserved = m_stageInputRowReserved,
        m_stageCanvasRows = m_stageCanvasRows,
        m_stageVisible = m_stageVisible,
        m_autoRedraw = m_autoRedraw,
        m_pendingParts = m_pendingParts,
        m_sealed = m_sealed,
        m_pendingDiv = m_pendingDiv,
        m_nextTabGroup = m_nextTabGroup,
        m_style = m_style,
        m_align = m_align,
        m_documentEpoch = m_documentEpoch,
        dirtyFrom = m_documentDirtyFrom,
        rangeCount = m_changedRanges.size(),
        m_tailRevision = m_tailRevision,
        m_pendingOpen = m_pendingOpen,
        m_pendingFlow = m_pendingFlow,
        m_lineTextBackground = m_lineTextBackground,
        m_dirty = m_dirty,
        m_wrapLines = m_wrapLines,
        m_lineHeight = m_lineHeight,
        m_maxSpanReach = m_maxSpanReach,
        m_frameMs = m_frameMs,
        m_generation = m_generation,
        m_newGeneration = m_newGeneration,
        m_lastGeneration = m_lastGeneration,
        m_updatedGeneration = m_updatedGeneration,
        m_lastButtonIsInput = m_lastButtonIsInput,
        m_lastValueInputLine = m_lastValueInputLine,
        m_bitmapCacheEnabled = m_bitmapCacheEnabled,
        m_textBackground = m_textBackground,
        m_textDrawingMode = m_textDrawingMode,
        m_skiaImageQuality = m_skiaImageQuality,
        m_skiaFontHinting = m_skiaFontHinting,
        m_skiaFontEdging = m_skiaFontEdging,
        m_strictFontFallback = m_strictFontFallback,
        m_toolTipFontFamily = m_toolTipFontFamily,
        m_toolTipPointSize = m_toolTipPointSize,
        m_toolTipDelay = m_toolTipDelay,
        m_toolTipDuration = m_toolTipDuration,
        m_toolTipFormat = m_toolTipFormat,
        m_toolTipCustom = m_toolTipCustom,
        m_toolTipImage = m_toolTipImage,
        m_toolTipForeColor = m_toolTipForeColor,
        m_toolTipBackColor = m_toolTipBackColor,
        m_bgImages = m_bgImages,
        m_islandLines = m_islandLines,
        m_islandMode = m_islandMode,
        m_inputKind = m_inputKind,
        m_inputToken = m_inputToken,
        m_inputNoFocus = m_inputNoFocus,
        m_timedInput = m_timedInput,
        m_timedWait = m_timedWait,
        m_inputRequest = m_inputRequest,
        m_inputLine = m_inputLine,
        m_inputSeries = m_inputSeries,
        m_inputSeriesKind = m_inputSeriesKind,
        m_buttonInvalidation = m_buttonInvalidation,
        m_inputMacroEnabled = m_inputMacroEnabled,
        m_sequenceInputParsesMacros = m_sequenceInputParsesMacros,
        m_pendingSequenceInput = m_pendingSequenceInput,
        m_sequenceInput = m_sequenceInput,
        m_sequenceSkipping = m_sequenceSkipping,
        m_mouseInput = m_mouseInput,
        m_inputDefault = m_inputDefault,
        m_waitingInput = m_waitingInput,
        m_inputSubmitted = m_inputSubmitted,
        m_submittedText = m_submittedText,
        m_hasModifierState = m_hasModifierState,
        m_modifierState = m_modifierState,
        m_textboxText = m_textboxText,
        m_textboxRevisionNs = m_textboxRevisionNs,
        m_textboxRect = m_textboxRect,
        m_defaultTextboxRect = m_defaultTextboxRect,
        m_pendingTextboxRect = m_pendingTextboxRect,
        m_clientSize = m_clientSize,
        m_imageLayers = m_imageLayers,
        m_cbgSpriteLayers = m_cbgSpriteLayers,
        m_imageLayerTrimmedRows = m_imageLayerTrimmedRows,
        m_textboxOverride = m_textboxOverride,
        m_atDisplayEnd = m_atDisplayEnd,
        m_pointingButton = m_pointingButton,
        m_pointerFirstRow = m_pointerFirstRow,
        m_pointerViewportAttached = m_pointerViewportAttached,
        m_tailRow = m_tailRow,
        m_tailDirty = m_tailDirty,
        m_publishedLineCount = m_publishedLineCount](ConsoleBackend& target) {
        if (version <= target.m_appliedRangeVersion) return;
        QElapsedTimer drained;
        drained.start();
        const auto measure = qScopeGuard([&] { target.m_drainTiming.observe(drained.nsecsElapsed()); });
        QVariantMap before;
        for (int i = QAbstractListModel::staticMetaObject.propertyCount(); i < target.metaObject()->propertyCount(); ++i) {
            const auto property = target.metaObject()->property(i);
            if (property.hasNotifySignal() && property.notifySignal().parameterCount() == 0)
                before.insert(QString::fromLatin1(property.name()), property.read(&target));
        }
        const auto localTextbox = target.m_textboxText;
        const auto localTextboxTime = target.m_textboxRevisionNs;
        const bool newWait = m_waitingInput && target.m_lastPublishedInputRequest != m_inputRequest;
        if (newWait) target.m_lastPublishedInputRequest = m_inputRequest;
        const bool cleared = target.m_documentEpoch != m_documentEpoch;
        const auto trimmed = m_imageLayerTrimmedRows - target.m_imageLayerTrimmedRows;
        const bool submitted = target.m_inputRequest == m_inputRequest && target.m_inputSubmitted;
        if (cleared) {
            target.m_buffer.clear();
            target.m_documentSnapshot.setTail(0, 0, {}, false);
            target.m_publishedImages.clear();
        } else if (trimmed > 0) {
            target.m_buffer.trimFront(static_cast<int>(trimmed));
            target.m_documentSnapshot.removeFront(static_cast<int>(trimmed));
            QMap<int, PublishedImages> shifted;
            for (auto it = target.m_publishedImages.cbegin(); it != target.m_publishedImages.cend(); ++it) {
                if (it.key() < trimmed) continue;
                const int row = it.key() - static_cast<int>(trimmed);
                auto rebased = it.value();
                for (auto* list : {&rebased.front, &rebased.back}) {
                    for (auto& entry : *list) {
                        auto block = entry.toMap();
                        block.insert("sourceRow", row);
                        entry = block;
                    }
                }
                shifted.insert(row, std::move(rebased));
            }
            target.m_publishedImages = std::move(shifted);
        }
        // A cumulative delta may have been prepared before an earlier one was
        // acknowledged. Reapplying its small overlap is safe; historical rows
        // outside this interval are neither transmitted nor compared.
        if (firstBuffer > target.m_buffer.count()) {
            qWarning() << "[publication] desync"
                       << "firstBuffer" << firstBuffer
                       << "targetRows" << target.m_buffer.count()
                       << "bufferCount" << bufferCount
                       << "total" << total
                       << "trimmed" << trimmed
                       << "autoRedraw" << m_autoRedraw
                       << "dirtyFrom" << dirtyFrom
                       << "ranges" << rangeCount
                       << "producerVersion" << version
                       << "appliedVersion" << target.m_appliedRangeVersion
                       << "epoch" << m_documentEpoch << target.m_documentEpoch;
            return;
        }
        Q_ASSERT(firstBuffer <= target.m_buffer.count());
        target.m_buffer.applyPublishedTail(firstBuffer, bufferCount, bufferTail, capacity, logical, issuedSerial);
        auto image = target.m_publishedImages.lowerBound(first);
        while (image != target.m_publishedImages.end()) image = target.m_publishedImages.erase(image);
        for (auto it = images.cbegin(); it != images.cend(); ++it) target.m_publishedImages.insert(it.key(), it.value());
        target.m_imageReach = m_imageReach;
        target.m_publishedLineHeight = m_publishedLineHeight;
        target.m_layout = m_layout;
        target.m_stageImageBlocks = m_stageImageBlocks;
        target.m_stageBackImageBlocks = m_stageBackImageBlocks;
        target.m_stageStart = m_stageStart;
        target.m_stageMode = m_stageMode;
        target.m_stageInputRowReserved = m_stageInputRowReserved;
        target.m_stageCanvasRows = m_stageCanvasRows;
        target.m_stageVisible = m_stageVisible;
        target.m_autoRedraw = m_autoRedraw;
        target.m_pendingParts = m_pendingParts;
        target.m_sealed = m_sealed;
        target.m_pendingDiv = m_pendingDiv;
        target.m_nextTabGroup = m_nextTabGroup;
        target.m_style = m_style;
        target.m_align = m_align;
        target.m_documentEpoch = m_documentEpoch;
        target.m_tailRevision = m_tailRevision;
        target.m_pendingOpen = m_pendingOpen;
        target.m_pendingFlow = m_pendingFlow;
        target.m_lineTextBackground = m_lineTextBackground;
        target.m_dirty = m_dirty;
        target.m_wrapLines = m_wrapLines;
        target.m_lineHeight = m_lineHeight;
        target.m_maxSpanReach = m_maxSpanReach;
        target.m_frameMs = m_frameMs;
        target.m_generation = m_generation;
        target.m_newGeneration = m_newGeneration;
        target.m_lastGeneration = m_lastGeneration;
        target.m_updatedGeneration = m_updatedGeneration;
        target.m_lastButtonIsInput = m_lastButtonIsInput;
        target.m_lastValueInputLine = m_lastValueInputLine;
        target.m_bitmapCacheEnabled = m_bitmapCacheEnabled;
        target.m_textBackground = m_textBackground;
        target.m_textDrawingMode = m_textDrawingMode;
        target.m_skiaImageQuality = m_skiaImageQuality;
        target.m_skiaFontHinting = m_skiaFontHinting;
        target.m_skiaFontEdging = m_skiaFontEdging;
        target.m_strictFontFallback = m_strictFontFallback;
        target.m_toolTipFontFamily = m_toolTipFontFamily;
        target.m_toolTipPointSize = m_toolTipPointSize;
        target.m_toolTipDelay = m_toolTipDelay;
        target.m_toolTipDuration = m_toolTipDuration;
        target.m_toolTipFormat = m_toolTipFormat;
        target.m_toolTipCustom = m_toolTipCustom;
        target.m_toolTipImage = m_toolTipImage;
        target.m_toolTipForeColor = m_toolTipForeColor;
        target.m_toolTipBackColor = m_toolTipBackColor;
        target.m_bgImages = m_bgImages;
        target.m_islandLines = m_islandLines;
        target.m_islandMode = m_islandMode;
        target.m_inputKind = m_inputKind;
        target.m_inputToken = m_inputToken;
        target.m_inputNoFocus = m_inputNoFocus;
        target.m_timedInput = m_timedInput;
        target.m_inputRequest = m_inputRequest;
        target.m_inputLine = m_inputLine;
        target.m_inputSeries = m_inputSeries;
        target.m_inputSeriesKind = m_inputSeriesKind;
        target.m_buttonInvalidation = m_buttonInvalidation;
        target.m_inputMacroEnabled = m_inputMacroEnabled;
        target.m_sequenceInputParsesMacros = m_sequenceInputParsesMacros;
        target.m_pendingSequenceInput = m_pendingSequenceInput;
        target.m_sequenceInput = m_sequenceInput;
        target.m_sequenceSkipping = m_sequenceSkipping;
        target.m_mouseInput = m_mouseInput;
        target.m_inputDefault = m_inputDefault;
        target.m_waitingInput = m_waitingInput;
        target.m_inputSubmitted = m_inputSubmitted;
        target.m_submittedText = m_submittedText;
        target.m_hasModifierState = m_hasModifierState;
        target.m_modifierState = m_modifierState;
        target.m_textboxText = m_textboxText;
        target.m_textboxRevisionNs = m_textboxRevisionNs;
        if (localTextboxTime > m_textboxRevisionNs) {
            target.m_textboxText = localTextbox;
            target.m_textboxRevisionNs = localTextboxTime;
        }
        target.m_textboxRect = m_textboxRect;
        target.m_defaultTextboxRect = m_defaultTextboxRect;
        target.m_pendingTextboxRect = m_pendingTextboxRect;
        target.m_clientSize = m_clientSize;
        target.m_imageLayers = m_imageLayers;
        target.m_cbgSpriteLayers = m_cbgSpriteLayers;
        target.m_imageLayerTrimmedRows = m_imageLayerTrimmedRows;
        target.m_textboxOverride = m_textboxOverride;
        target.m_atDisplayEnd = m_atDisplayEnd;
        target.m_pointingButton = m_pointingButton;
        target.m_pointerFirstRow = m_pointerFirstRow;
        target.m_pointerViewportAttached = m_pointerViewportAttached;
        target.m_tailRow = m_tailRow;
        target.m_tailDirty = m_tailDirty;
        target.m_publishedLineCount = m_publishedLineCount;
        if (submitted && target.m_waitingInput) target.m_inputSubmitted = true;
        target.m_documentSnapshot.setTail(first, total, rows, false);
        target.m_appliedRangeRows += rows.size();
        target.m_stageSnapshot.setRows(stageRows);
        target.m_publishedTail = tail;
        target.m_historyModel.setStage(target.m_stageStart, target.m_stageVisible);
        target.m_dirty = false;
        target.m_tailDirty = false;
        if (target.m_textboxText != localTextbox) emit target.textboxTextChanged(target.m_textboxText);
        QSet<int> notified;
        for (auto it = before.cbegin(); it != before.cend(); ++it) {
            const auto property = target.metaObject()->property(target.metaObject()->indexOfProperty(it.key().toLatin1()));
            if (property.read(&target) != it.value() && !notified.contains(property.notifySignalIndex())) {
                notified.insert(property.notifySignalIndex());
                property.notifySignal().invoke(&target, Qt::DirectConnection);
            }
        }
        if (newWait) {
            ++target.m_presentationGeneration;
            target.m_presentationPending = true;
            target.m_presentationTimedWait = m_timedWait;
            target.m_ackStartedNs = std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count();
            if (target.framePacingAttached()) {
                target.m_presentationFallback.start();
                emit target.presentationRequested(target.m_presentationGeneration);
            } else target.notifyFramePresented(target.m_presentationGeneration);
        }
        target.m_appliedRangeVersion = version;
        ack->store(version, std::memory_order_release);
    };
}

// ---------------------------------------------------------------------------
// QAbstractListModel
// ---------------------------------------------------------------------------

int ConsoleBackend::rowCount(const QModelIndex& parent) const {
    if (parent.isValid()) return 0;
    return framePacingAttached() ? m_documentSnapshot.rowCount() : bufferedRowCount();
}

int ConsoleBackend::bufferedRowCount() const {
    return m_buffer.count() + (m_tailRow ? 1 : 0);
}

QHash<int, QByteArray> ConsoleBackend::roleNames() const {
    return {
        { BlocksRole,    "blocks" },
        { LineIndexRole, "lineIndex" },
        { SpanRowsRole,  "spanRows" },
        { TextBackgroundRole, "textBackground" },
    };
}

QVariant ConsoleBackend::data(const QModelIndex& index, int role) const {
    const int row = index.row();
    if (row < 0 || row >= rowCount() || index.column() != 0) return {};
    if (framePacingAttached()) return m_documentSnapshot.data(m_documentSnapshot.index(row), role);
    switch (role) {
    case BlocksRole:    return lineBlocks(row);
    case LineIndexRole: return row;
    case SpanRowsRole:  return lineSpanRows(displayLine(row));
    case TextBackgroundRole: {
        const QColor color = displayLine(row).textBackground;
        return color.isValid() ? color.name(QColor::HexArgb) : QString();
    }
    default:            return {};
    }
}

// ---------------------------------------------------------------------------
// 当前行缓冲（C# PrintStringBuffer）
// ---------------------------------------------------------------------------

void ConsoleBackend::ensureLineOpen(ConsoleFlow flow) {
    if (m_pendingOpen && m_pendingFlow != flow) {
        // Buffered HTML shares the current row and uses pixel layout for it.
        if (flow == ConsoleFlow::BufferedHtml)
            m_pendingFlow = flow;
        else if (m_pendingFlow != ConsoleFlow::BufferedHtml)
            newline();
    }
    if (!m_pendingOpen) {
        m_lineTextBackground = m_textBackground;
        m_pendingFlow = flow;
        m_pendingOpen = true;
    }
}

// Keep each print operation as a separate span, even when styles match.
void ConsoleBackend::appendPart(const ConsoleSpan& part) {
    ConsoleSpan normalized = part;
    const QString family = part.style.fontName.isEmpty() ? m_layout.fontName() : part.style.fontName;
    normalized.text = strictFontText(part.text, family, m_layout.fontSize(), m_strictFontFallback);
    m_pendingParts.append(std::move(normalized));
}

// 「未定型」的 part 串 → 已定型的段（C# fromCssToButton）
//
// C# 把 pending 串**整体**交给 ButtonStringCreator 切分，再按字符长度把
// ConsoleStyledString 数组切开。这里同样做：切分点在字符边界上，
// 所以按 part 的字符长度累计即可定位。
void ConsoleBackend::flushPendingToSegments(QList<ConsoleSegment>& out) const {
    if (m_pendingParts.isEmpty()) return;

    const auto buttonText = [](const ConsoleSpan& part) -> const QString& {
        return part.kind == ConsoleSpanKind::Text ? part.text : part.altText;
    };
    QString text = buttonText(m_pendingParts.first());
    if (m_pendingParts.size() == 1 && !text.contains(QLatin1Char('['))) {
        ConsoleSegment seg;
        seg.spans = m_pendingParts;
        out.append(std::move(seg));
        return;
    }
    for (qsizetype i = 1; i < m_pendingParts.size(); ++i)
        text += buttonText(m_pendingParts.at(i));

    const QList<ButtonPrimitive> prims = ButtonStringCreator::split(text);
    if (prims.size() == 1) {
        ConsoleSegment seg;
        seg.spans = m_pendingParts;
        seg.isButton = prims.first().canSelect;
        seg.isInteger = seg.isButton;
        seg.intValue = prims.first().input;
        // C#：单个核时整行是一段；若一个核都没有则不可点击。
        // 新按钮取 newButtonGeneration；lastButtonGeneration 的推进在
        // noteButtonsIn()/assignButtonGeneration()（非 const，需发信号）。
        if (seg.isButton) seg.generation = m_newGeneration;
        out.append(seg);
        return;
    }

    // 多段：按字符长度回切 part 数组
    QList<ConsoleSpan> queue = m_pendingParts;
    int spanIndex = 0;
    int spanCharStart = 0;
    for (const ButtonPrimitive& prim : prims) {
        if (prim.str.isEmpty()) continue;
        const int endChar = spanCharStart + prim.str.size();   // 本段的字符右界
        ConsoleSegment seg;
        seg.isButton = prim.canSelect;
        seg.isInteger = prim.canSelect;
        seg.intValue = prim.input;
        if (seg.isButton) seg.generation = m_newGeneration;

        while (spanIndex < queue.size()) {
            ConsoleSpan part = queue.at(spanIndex);
            const QString pt = (part.kind == ConsoleSpanKind::Text) ? part.text : part.altText;
            const int partEnd = spanCharStart + pt.size();
            if (partEnd > endChar) {
                // 在 part 内部切开（C# ConsoleStyledString.DivideAt）
                const int used = endChar - spanCharStart;
                if (used > 0 && part.kind == ConsoleSpanKind::Text) {
                    ConsoleSpan head = part;
                    ConsoleSpan tail = part;
                    head.text = pt.left(used);
                    head.width = -1;
                    tail.text = pt.mid(used);
                    tail.width = -1;
                    queue.replace(spanIndex, tail);
                    seg.spans.append(head);
                    spanCharStart = endChar;
                }
                break;
            }
            seg.spans.append(part);
            spanCharStart = partEnd;
            ++spanIndex;
            if (spanCharStart >= endChar) break;
        }
        out.append(seg);
    }
    // 收尾：剩下的 part 归到最后一段
    if (spanIndex < queue.size() && !out.isEmpty()) {
        for (int i = spanIndex; i < queue.size(); ++i) out.last().spans.append(queue.at(i));
    }
}

// C# ConsoleButtonString 构造 + EmueraConsole.UpdateGeneration()：
//   新按钮的 Generation = newButtonGeneration；
//   lastButtonGeneration = newButtonGeneration（刚打印的按钮立即可点）。
void ConsoleBackend::assignButtonGeneration(ConsoleSegment& seg) {
    if (!seg.isButton) return;
    seg.generation = m_newGeneration;
    if (m_lastGeneration != m_newGeneration) {
        m_lastGeneration = m_newGeneration;
        emit clickableGenerationChanged();
    }
    m_updatedGeneration = true;
}

// 非 const 的「本批确实产生了按钮」登记：pending 里的内联按钮（`@B:` / PRINTTEXT）
// 由 buildLine()/sealSpan() 定型，这里把 lastButtonGeneration 推到新世代。
void ConsoleBackend::noteButtonsIn(const QList<ConsoleSegment>& segments) {
    for (const ConsoleSegment& seg : segments) {
        if (!seg.isButton || seg.generation != m_newGeneration) continue;
        if (m_lastGeneration != m_newGeneration) {
            m_lastGeneration = m_newGeneration;
            emit clickableGenerationChanged();
        }
        m_updatedGeneration = true;
        return;
    }
}

void ConsoleBackend::sealSpan() {
    flushPendingToSegments(m_sealed);
    noteButtonsIn(m_sealed);
    m_pendingParts.clear();
}

ConsoleDisplayLine ConsoleBackend::buildLine() const {
    ConsoleDisplayLine line;
    // 与 C# 的绘制次序一致（QML 的 z = 段序号，序号越大越靠前）：
    //     depth > 0（降序，远 -> 近） → 本行正文 → depth <= 0（降序）
    // EmueraConsole.cs:1699 起逐个 depth 画，`depth == 0` 那一步先画正文行、
    // 再画 depth 0 的 div —— 所以正的 depth 在正文**下面**，0 与负的在上面。
    // m_pendingDiv 已经按 depth 降序稳定排好，这里只是把正文插到分界处。
    for (const ConsoleSegment& seg : m_pendingDiv)
        if (seg.divDepth > 0) line.segments.append(seg);
    line.segments += m_sealed;
    flushPendingToSegments(line.segments);
    for (const ConsoleSegment& seg : m_pendingDiv)
        if (seg.divDepth <= 0) line.segments.append(seg);
    line.align = m_align;
    if (m_pendingOpen) line.flow = m_pendingFlow;
    line.textBackground = m_lineTextBackground;
    return line;
}

QString ConsoleBackend::currentLineText() const {
    ConsoleDisplayLine line = buildLine();
    return line.plainText();
}

bool ConsoleBackend::lastLineIsEmpty() const {
    if (m_buffer.isEmpty())
        return buildLine().plainText().isEmpty();
    return m_buffer.at(m_buffer.count() - 1).plainText().isEmpty();
}

// ---------------------------------------------------------------------------
// 显示写入
// ---------------------------------------------------------------------------

void ConsoleBackend::print(const QString& text) {
    forEachPrintLine(text, [&](const QString& body, bool lineBreak) {
        appendPrintText(body);
        if (lineBreak) newline();
    });
}

void ConsoleBackend::appendPrintText(const QString& text, bool defaultColor) {
    if (text.isEmpty()) return;
    ensureLineOpen();
    ConsoleSpan part;
    part.kind = ConsoleSpanKind::Text;
    part.text = text;
    part.raw = text;
    part.style = m_style;
    if (defaultColor) {
        part.style.color = QColor();
        part.style.colorChanged = false;
    }
    appendPart(part);
    markDirty();
}

// C# PrintC uses Append(force_button: true): seal both sides of the cell.
void ConsoleBackend::printCell(const QString& text, bool defaultColor, int columns, qsizetype padding) {
    forEachPrintLine(text, [&](const QString& body, bool lineBreak) {
        if (!body.isEmpty()) {
            sealSpan();
            // Opening a different flow may commit the previous row and clear m_sealed.
            ensureLineOpen();
            const qsizetype first = m_sealed.size();
            appendPrintText(body, defaultColor);
            sealSpan();
            if (columns > 0 && first != m_sealed.size()) {
                auto& edge = padding < 0 ? m_sealed[first].spans.first() : m_sealed.last().spans.last();
                edge.fieldColumns = columns;
                edge.fieldPadding = padding;
                for (qsizetype i = first; i < m_sealed.size(); ++i)
                    for (const auto& span : std::as_const(m_sealed[i].spans))
                        if (&span != &edge) edge.fieldOtherRuns.append(span.text);
            }
        }
        if (lineBreak) newline();
    });
}

// Flush existing text normally, then commit unwrapped output.
void ConsoleBackend::printSingleLine(const QString& text, bool defaultColor, bool temporary) {
    if (text.isEmpty()) return;
    if (m_pendingOpen || !m_pendingParts.isEmpty() || !m_sealed.isEmpty()) newline();
    const bool savedWrap = m_wrapLines;
    m_wrapLines = false;
    forEachPrintLine(text, [&](const QString& body, bool lineBreak) {
        appendPrintText(body, defaultColor);
        if (lineBreak) newline();
    });
    newlineInternal(temporary);
    m_wrapLines = savedWrap;
}

// PRINTD uses the default foreground for this output only.
void ConsoleBackend::printIgnoringSetColor(const QString& text) {
    forEachPrintLine(text, [&](const QString& body, bool lineBreak) {
        appendPrintText(body, true);
        if (lineBreak) newline();
    });
}

QString ConsoleBackend::lineText(int lineNo) const {
    if (lineNo < 0 || lineNo >= m_buffer.count()) return QString();
    QString text;
    for (const ConsoleSegment& seg : m_buffer.at(lineNo).segments)
        for (const ConsoleSpan& span : seg.spans)
            text += span.text.isEmpty() ? span.altText : span.text;
    return text;
}

QString ConsoleBackend::displayLineText(int lineNo) const {
    const auto textOf = [](const ConsoleDisplayLine& line) {
        QString text;
        for (const ConsoleSegment& seg : line.segments)
            for (const ConsoleSpan& span : seg.spans)
                text += span.text.isEmpty() ? span.altText : span.text;
        return text;
    };
    const auto& lines = m_buffer.lines();
    if (lineNo < 0) {
        for (auto it = lines.crbegin(); it != lines.crend(); ++it)
            if (it->isLogicalLine && ++lineNo == 0) return textOf(*it);
    } else {
        for (const auto& line : lines)
            if (line.isLogicalLine && lineNo-- == 0) return textOf(line);
    }
    return QString();
}

template<class Predicate>
bool ConsoleBackend::anyEnabledButton(Predicate matches) const {
    const auto eligible = [&](const ConsoleSegment& seg) {
        return seg.isButton && seg.enabled && seg.generation == m_lastGeneration && matches(seg);
    };
    for (const auto* segments : {&m_sealed, &m_pendingDiv}) {
        if (std::any_of(segments->cbegin(), segments->cend(), eligible)) return true;
    }
    // Blank lines and ordinary text do not invalidate buttons. FLpedia prints
    // its div buttons before reserving the panel height with NEWLINE.
    const auto& lines = m_buffer.lines();
    for (auto it = lines.crbegin(); it != lines.crend(); ++it) {
        if (std::any_of(it->segments.cbegin(), it->segments.cend(), eligible)) return true;
    }
    return false;
}

bool ConsoleBackend::hasEnabledButton(bool integersOnly) const {
    return anyEnabledButton([=](const ConsoleSegment& seg) { return !integersOnly || seg.isInteger; });
}

bool ConsoleBackend::acceptsInputValue(qint64 value) const {
    if (!m_waitingInput || !isInputKind(m_inputToken, InputKind::Button)) return true;
    return !inputExpectsString(m_inputToken) && anyEnabledButton([=](const ConsoleSegment& seg) {
        return seg.isInteger && seg.intValue == value;
    });
}

bool ConsoleBackend::acceptsInputValue(const QString& value) const {
    if (!m_waitingInput || !isInputKind(m_inputToken, InputKind::Button)) return true;
    return inputExpectsString(m_inputToken) && anyEnabledButton([&](const ConsoleSegment& seg) {
        return (seg.isInteger ? QString::number(seg.intValue) : seg.strValue) == value;
    });
}

QString ConsoleBackend::htmlPrintedStr(int lineNo) const {
    if (lineNo < 0) return QString();
    int end = m_buffer.count();
    int logical = 0;
    for (int row = end - 1; row >= 0; --row) {
        const auto& line = m_buffer.at(row);
        if (!line.isLogicalLine && row != 0) continue;
        if (logical++ != lineNo) { end = row; continue; }
        const char* align = line.align == ConsoleAlign::Center ? "center"
                          : line.align == ConsoleAlign::Right ? "right" : "left";
        QString html = QStringLiteral("<p align='%1'><nobr>").arg(QLatin1String(align));
        for (int i = row; i < end; ++i) {
            if (i != row) html += QStringLiteral("<br>");
            html += displayLineHtml(m_buffer.at(i));
        }
        return html + QStringLiteral("</nobr></p>");
    }
    return QString();
}

QString ConsoleBackend::htmlPopPrintingStr() {
    if (currentLineEmpty()) return QString();
    ConsoleDisplayLine line = buildLine();
    const auto lines = m_wrapLines
        ? m_layout.wrapSegments(std::move(line.segments), line.align, line.flow)
        : QList<ConsoleDisplayLine>{line};
    QString html;
    for (const auto& display : lines) {
        if (!html.isEmpty()) html += QStringLiteral("<br>");
        html += displayLineHtml(display);
    }
    m_pendingParts.clear();
    m_sealed.clear();
    m_pendingDiv.clear();
    m_pendingOpen = false;
    if (m_tailRow) {
        const int row = m_buffer.count();
        if (!framePacingAttached()) beginRemoveRows({}, row, row);
        m_tailRow = false;
        if (!framePacingAttached()) endRemoveRows();
        markRowsDirty(row);
        ++m_removedRows;
    }
    markDirty();
    return html;
}

bool ConsoleBackend::currentLineEmpty() const {
    return m_pendingParts.isEmpty() && m_sealed.isEmpty() && m_pendingDiv.isEmpty();
}

void ConsoleBackend::printTemplate(const PrintTemplate& output) {
    renderTemplate(output, /*toBuffer=*/false);
}

void ConsoleBackend::printTemplateBuffered(const PrintTemplate& output) {
    renderTemplate(output, /*toBuffer=*/true);
}

void ConsoleBackend::printTemplateCell(const PrintTemplate& output, bool alignRight, int columns, qint64 widthPx) {
    const qreal width = widthPx > 0 ? qMin<qint64>(widthPx, std::numeric_limits<int>::max())
                                    : qreal(columns) * m_layout.columnWidthPx();
    renderTemplate(output, /*toBuffer=*/true, width, alignRight);
}

void ConsoleBackend::renderTemplate(const PrintTemplate& output, bool toBuffer, qreal cellWidthPx,
                                    bool alignRight) {
    // Complete preceding canvas writes before sealing or advancing any output slot.
    imageops::complete();
    const auto flow = toBuffer ? ConsoleFlow::BufferedHtml : ConsoleFlow::Html;
    if (toBuffer) {
        if (output.parts.isEmpty()) return;
        // AppendButton seals the preceding text as a segment in the same row.
        sealSpan();
    } else if (m_pendingOpen) {
        newline();
    }
    qsizetype cellStart = m_sealed.size();
    const auto finishBufferedFragment = [&] {
        sealSpan();
        if (cellWidthPx > 0) m_layout.padCell(m_sealed, cellStart, cellWidthPx, alignRight);
        markDirty();
    };
    const ConsoleAlign savedAlign = m_align;
    const bool savedWrap = m_wrapLines;
    QList<ConsoleAlign> alignments;
    QList<bool> wrapping;
    ConsoleStyle style = m_style;
    QList<ConsoleStyle> styles;
    ConsoleSegment button;
    bool inButton = false;
    // Each div content row gets its own layout group. Sibling divs sharing an
    // origin can overlay each other without sharing a text cursor.
    struct DivisionCursor {
        int x;
        int y;
        quint64 tabGroup = 0;
        // C# ConsoleDivPart.DrawTo：rect 依次减去 margin/border/padding 的四边，
        // 最后 graph.SetClip(内容框) —— 子内容超出就被裁掉。这里存内容框的
        // 宽/高（-1 = 没给 width/height 的 <div>，不裁）与 div 内已排到的行号，
        // 裁剪量一律按「内容框 - 已用掉的像素」算，不掺行号/绝对坐标。
        int contentW = -1;
        int contentH = -1;
        int line = 0;
    };
    QList<DivisionCursor> divisions;
    const auto lengthPx = [this](int value, bool pixels) {
        return pixels ? value : value * m_layout.fontSize() / 100;
    };
    // ---- <div> 行缓冲 ------------------------------------------------------
    // C# ConsoleDivPart 持有自己的 Buffer（内容先排进 div 的行），DrawTo 时整块
    // 画到 rect 位置；div 内的 <br> 只影响 div 自己的行，不会打断正文。
    // 移植侧以前把 div 内容直接排进正文流：`<br>` 会换正文行，于是 FL3.8 拠点
    // 地图的 25 个 `<div rect>` 格子被摊成一列（每格两行）。
    // 现在：捕获期内容进 captures.last()，EndDivision 后按 rect 的 y/行高 落到
    // 对应行，横向位置由布局基于 div 原点和每行的像素游标计算。
    struct DivCapture {
        int yPx = 0;
        int depth = 0;   // C# HtmlDivTag.Depth：绘制层次（**小 = 后画 = 在上面**）
        QList<QList<ConsoleSegment>> lines{1};   // 每行一组段
        // 盒子（背景 + 四条边）单独放，**不占内容行**：C# 的盒子是 DrawBorder
        // 画在 rect 上、行号由 ceil(Top/LineHeight) 记账，div 的第一行内容就
        // 贴在内容框顶部。早先把它塞进 lines.first() 会让「引导空行」不再为空
        // （dropEmpty 靠 isEmpty 判断），每个格子整体下移一行。
        QList<ConsoleSegment> boxSegs;
    };
    QList<DivCapture> captures;
    QList<DivCapture> overlays;
    bool blockStarted = false;                    // 本区块只认第一个顶层 div 的起点
    const auto captureLine = [&captures](QList<ConsoleSegment>& fallback) -> QList<ConsoleSegment>& {
        return captures.isEmpty() ? fallback : captures.last().lines.last();
    };

    const auto sealButton = [&] {
        if (!inButton) return;
        // Preserve the button segment even when it has no drawable label.
        // flattenLine exposes its identity without adding a layout span.
        if (button.isButton && button.spans.isEmpty()) {
            ensureLineOpen(flow);
            markDirty();
        }
        assignButtonGeneration(button);
        captureLine(m_sealed).append(button);
        button = {};
        inButton = false;
    };
    // 换行 = 回到 div 的左边距（C# HtmlManager 在 <br> 时把 PointX 复位到 div.Left）。
    // 不复位的话 div 内的 <br> 会让每一行接着上一行末尾继续向右漂 —— FL3.8 情報
    // 画面的「陥落／淫乱素質／嗜好」就画成斜阶梯（实测每行右移 42px）。
    const auto resetDivisionCursors = [this, &divisions] {
        for (auto& d : divisions) d.tabGroup = ++m_nextTabGroup;
    };
    // ---- div 绘制层：挂在当前行上，**不推进正文行** ---------------------
    // C# ConsoleDivPart 只是 printBuffer 当前行里的一个部件：DrawTo 用
    // `pointY + PointY`（= 行的 y + rect.y）绝对定位，SetWidth 是空实现（不占
    // 宽度、不推进排版），所以画多少 div 都不占一行。FL3.8 拠点地图画完要自己
    // `CALL NEWLINE(26)` 让开正文，正是因为 div 不推进行号。
    //
    // 移植侧曾把 div 内容物化成真实行（rect.y / 行高 = 目标行），于是：
    //   * 每次 HTML_PRINT 调用都让下一批 div 的落位原点下移一大截 —— 拠点地图
    //     的底图/路径图/日志面板/模块窗口各自是一次调用，整体错位几十行；
    //   * 正文行被 div 吃掉一块，脚本再 NEWLINE(26) 就多让了一倍。
    // 现在与 C# 同构：所有 div 的段都留在 m_pendingDiv，随当前行一起提交，
    // 纵向偏移全部由 span 的 positionedTopPx（相对行首的**绝对像素**）表达。
    // 段的相对顺序就是绘制顺序（QML 的 z = 序号），所以按 depth 稳定排序。
    // Completed divs belong to the current body line. Publish them before
    // any outer line boundary, not only at the end of the HTML template.
    const auto flushOverlays = [&] {
        if (overlays.isEmpty()) return;
        // 叠放顺序 = C# 的 depth **降序**绘制（EmueraConsole.cs:1699
        // `Array.Sort(edepth, (a, b) => -a.CompareTo(b))` 后逐个 depth 调
        // DrawPartTo —— 先画大的、最后画小的，所以 **depth 小 = 更靠近观察者**）。
        // FL3.8 拠点地图先打 depth=1 的节点按钮、再打 depth=10 的地图底图、
        // 最后 depth=3 的路径图；打印顺序不能直接当 z，必须按 depth 10 → 3 → 1
        // 排列，QML 的 z（段序号）才会把节点压在底图之上、路径压在底图之上。
        // 稳定排序保持同 depth 的相对顺序（同一深度里仍按脚本书写顺序）。
        const auto dropEmpty = [](const DivCapture& c) {
            QList<QList<ConsoleSegment>> ls = c.lines;
            // `<div><br>…` 的引导换行不该占一行（C# 的 div 缓冲同样不吃它）
            if (ls.size() > 1 && ls.first().isEmpty()) ls.removeFirst();
            while (!ls.isEmpty() && ls.last().isEmpty()) ls.removeLast();
            return ls;
        };
        for (DivCapture& c : overlays) {
            // 盒子（背景/边框）排在该 div 内容之前：QML 的 z 是段序号，盒子
            // 因此压在子内容下面，与 C# 先 DrawBorder 再画子内容一致。
            for (ConsoleSegment& seg : c.boxSegs) {
                seg.divDepth = c.depth;
                m_pendingDiv.append(seg);
            }
            for (QList<ConsoleSegment>& line : dropEmpty(c))
                for (ConsoleSegment& seg : line) {
                    seg.divDepth = c.depth;
                    m_pendingDiv.append(seg);
                }
        }
        // depth 是**整屏**的绘制层次，不是单次 HTML_PRINT 的层内次序：FL3.8 拠点
        // 地图的节点(1) / 底图(10) / 路径(3) / 日志面板各是一次调用，必须合起来
        // 一次排。降序 + 稳定排序 = 先画远、后画近，同深度仍按打印顺序。
        std::stable_sort(m_pendingDiv.begin(), m_pendingDiv.end(),
                         [](const ConsoleSegment& a, const ConsoleSegment& b) {
                             return a.divDepth > b.divDepth;
                         });
        overlays.clear();
        ensureLineOpen(flow);
        markDirty();
    };
    for (const auto& part : output.parts) {
        if (part.kind == PrintTemplatePart::Kind::Division) {
            sealButton();
            { auto& target = captureLine(m_sealed); flushPendingToSegments(target); noteButtonsIn(target); m_pendingParts.clear(); }
            const int parentX = divisions.isEmpty() ? 0 : divisions.last().x;
            const int parentY = divisions.isEmpty() ? 0 : divisions.last().y;
            // C# ShiftChildrenX(PointX + xOffset + divXOffset)：子内容再从 rect
            // 左上角内缩 margin+padding+border，rect 本身不动。
            // 盒模型四边量：像素通道 + 字号百分比通道（C# MixedNum：裸数字 =
            // num*FontSize/100）。顺序 上,右,下,左。
            const auto sideOf = [&lengthPx](const QList<int>& px, const QList<int>& rel, int i) {
                const int p = i < px.size() ? px.at(i) : 0;
                const int r = i < rel.size() ? rel.at(i) : 0;
                return p + lengthPx(r, false);
            };
            const int insetTop = sideOf(part.insetPxSum, part.insetRelSum, 0);
            const int insetRight = sideOf(part.insetPxSum, part.insetRelSum, 1);
            const int insetBottom = sideOf(part.insetPxSum, part.insetRelSum, 2);
            const int insetLeft = sideOf(part.insetPxSum, part.insetRelSum, 3);
            const int marginTop = sideOf(part.marginPx, part.marginRel, 0);
            const int marginRight = sideOf(part.marginPx, part.marginRel, 1);
            const int marginBottom = sideOf(part.marginPx, part.marginRel, 2);
            const int marginLeft = sideOf(part.marginPx, part.marginRel, 3);
            const int divX = parentX + lengthPx(part.x, part.xposIsPixels) + insetLeft;
            const int divY = parentY + lengthPx(part.y, part.yposIsPixels) + insetTop;
            // C# DrawTo：rect 先减 margin、再减 border、再减 padding（四边），
            // SetClip 用的是这个内容框。rect 的左/上由 insetX/insetY 表达，
            // 右/下由 insetRight/insetBottom 表达；divX/divY 已经是内容框左上角。
            const int divW = qAbs(lengthPx(part.width, part.widthIsPixels));
            const int divH = qAbs(lengthPx(part.height, part.heightIsPixels));
            DivisionCursor cursor;
            cursor.tabGroup = ++m_nextTabGroup;
            cursor.x = divX;
            cursor.y = divY;
            const int contentW = divW - insetLeft - insetRight;
            const int contentH = divH - insetTop - insetBottom;
            // 没写 width/height 的 <div> 只是分组，不裁剪（C# 那里 rect 宽高为 0
            // 会裁成空，但实机上这种写法的用途是分组，裁剪反而画不出东西）。
            if (part.width != 0) cursor.contentW = qMax(0, contentW);
            if (part.height != 0) cursor.contentH = qMax(0, contentH);
            // Each ancestor constrains the same absolute content coordinates.
            for (const auto& parent : divisions) {
                if (parent.contentW >= 0) {
                    const int remaining = qMax(0, parent.x + parent.contentW - divX);
                    cursor.contentW = cursor.contentW < 0 ? remaining : qMin(cursor.contentW, remaining);
                }
                if (parent.contentH >= 0) {
                    const int remaining = qMax(0, parent.y + parent.contentH - divY);
                    cursor.contentH = cursor.contentH < 0 ? remaining : qMin(cursor.contentH, remaining);
                }
            }
            divisions.append(cursor);
            // div 永远是**独立部件**：C# HtmlManager 解析 `<div>` 时递归调用
            // html2DisplayLine 并把 buttonsOutput 传成 null（子内容自成一行集合），
            // 外层只把一棵 ConsoleDivPart 塞进 cssList —— 因此无论 PrintHtml 走不走
            // toPrintBuffer（`HTML_PRINT X, 1`），div 都在自己的缓冲里排版、按 rect
            // 落位。缓冲模式唯一的区别是**不在 div 之前换行**：这一批 div 全部叠进
            // 当前正在拼的那一行。FL3.8 拠点地图就是 `HTML += ROOM_DIV:LOCAL` 攒满
            // 25 个格子后一次 `HTML_PRINT HTML, 1`，靠这条并成 5×5；否则每个格子
            // 里的 `<br>` 都会推进正文行，25 个格子被摊成 50 行。
            if (captures.isEmpty() && !blockStarted) {
                // 顶层 div = 独立叠放层：先把正文行定格，再记下本区块的起始行，
                // div 的 rect.y 就是相对这个起始行的像素偏移。
                // 只认**第一个**顶层 div：同一区块里后面的兄弟 div（FL3.8 拠点地图
                // 的 25 个格子、肖像编辑器的 10 张缩略图）都相对同一起点落位，
                // 否则每个 div 都会推进一行、永远合不到同一行上。
                if (!toBuffer && m_pendingOpen
                    && (!m_sealed.isEmpty() || !m_pendingParts.isEmpty()))
                    newline();
                blockStarted = true;
            }
            DivCapture cap;
            cap.yPx = divY;
            cap.depth = part.depth;
            // C# ConsoleDivPart.DrawTo：先 BoxBorder.DrawBorder（背景填充 + 四边
            // 边框），再画子内容。移植侧把盒子拆成「1 个填充块 + 最多 4 条边框」
            // 塞进本 div 的**第一行最前面** —— QML 的 z 就是打印顺序，所以盒子
            // 自然压在子内容下面。盒子只画，不推进排版。
            // 盒子的原点 = **rect 原点**，不是内容原点：divX/divY 已经内缩了
            // margin+border+padding，而盒子（背景/边框）画在 rect 自己身上。
            const int rectX = divX - insetLeft + marginLeft;
            const int rectY = divY - insetTop;
            const int boxTop = rectY + marginTop;
            const int boxW = qMax(0, divW - marginLeft - marginRight);
            const int boxH = qMax(0, divH - marginTop - marginBottom);
            const auto makeBox = [&](int bx, int by, int bw, int bh, const QColor& color) {
                ConsoleSpan box;
                box.kind = ConsoleSpanKind::Box;
                box.style.color = color;
                box.boxWidthPx = qMax(0, bw);
                box.boxHeightPx = qMax(0, bh);
                box.pointXLocked = true;
                box.positionedXpx = rectX + bx;
                box.positionedTopPx = boxTop + by;
                return box;
            };
            QList<ConsoleSpan> boxes;
            if (boxW > 0 && boxH > 0) {
                // 四角圆角（C# BoxBorder.DrawBorder 的 radius 分支）。C# 的做法是
                // 把每个非 0 角按 1/4 圆裁掉；移植侧改成「背景块带 per-corner
                // radius（QML Rectangle 的 topLeftRadius 等）+ 四条边框条各自
                // 在两端让出圆角长度」，视觉上是同一个圆角矩形。
                // 0=左上 1=右上 2=右下 3=左下（radius 的 CSS 简写 [2]=下、[3]=左）
                int rtl = 0, rtr = 0, rbr = 0, rbl = 0;
                if (part.radiusPx.size() == 4 || part.radiusRel.size() == 4) {
                    const int lim = qMin(boxW, boxH) / 2;
                    rtl = qBound(0, sideOf(part.radiusPx, part.radiusRel, 0), lim);
                    rtr = qBound(0, sideOf(part.radiusPx, part.radiusRel, 1), lim);
                    rbr = qBound(0, sideOf(part.radiusPx, part.radiusRel, 2), lim);
                    rbl = qBound(0, sideOf(part.radiusPx, part.radiusRel, 3), lim);
                }
                // C# BoxBorder.DrawBorder：盒子 = 边框环（外沿盒矩形、内沿缩一个
                // 边框宽）+ 背景填充。四边同色时交给 QML 的 Rectangle.border 一次
                // 画完（跟着圆角走，不会在圆角处露缺口）——注意**没有 color 时
                // 环内必须是透空**，不能整块涂边框色（那样拠点地图的格子会变成
                // 一片灰色实心块）。
                // 四边颜色各不相同（C# 逐边画）时才退回「四条直边」的拆法。
                const bool hasBorder = part.borderColors.size() == 4
                    && (part.borderPx.size() == 4 || part.borderRel.size() == 4);
                int bt = 0, br = 0, bb = 0, bl = 0;
                if (hasBorder) {
                    bt = qMin(boxH, sideOf(part.borderPx, part.borderRel, 0));
                    br = qMin(boxW, sideOf(part.borderPx, part.borderRel, 1));
                    bb = qMin(boxH - bt, sideOf(part.borderPx, part.borderRel, 2));
                    bl = qMin(boxW - br, sideOf(part.borderPx, part.borderRel, 3));
                }
                const bool uniformBorder = hasBorder && part.borderColors.at(0) == part.borderColors.at(1)
                    && part.borderColors.at(0) == part.borderColors.at(2)
                    && part.borderColors.at(0) == part.borderColors.at(3)
                    && (bt > 0 || br > 0 || bb > 0 || bl > 0);
                if (uniformBorder) {
                    ConsoleSpan frame = makeBox(0, 0, boxW, boxH, part.borderColors.at(0));
                    if (rtl || rtr || rbr || rbl) frame.boxRadii = {rtl, rtr, rbr, rbl};
                    // 四边宽度不同时取最小值（QML 的 border 只有一个宽度）；
                    // C# 里这种写法极少见（FL3.8 都是 border='1px'/'2px'）。
                    frame.boxBorderWidthPx = qMax(1, qMin(qMin(bt, br), qMin(bb, bl)));
                    if (part.fillColor.isValid()) frame.boxFillColor = part.fillColor;
                    boxes.append(frame);
                } else {
                    // 背景：C# 用 margin 之后、border 之内的 rect 填满（border 自身
                    // 就压在这块底色上）。这里按 rect 全程填充，边框条随后覆盖边缘。
                    if (part.fillColor.isValid()) {
                        ConsoleSpan fill = makeBox(0, 0, boxW, boxH, part.fillColor);
                        if (rtl || rtr || rbr || rbl) fill.boxRadii = {rtl, rtr, rbr, rbl};
                        boxes.append(fill);
                    }
                    if (hasBorder) {
                        const int midH = qMax(0, boxH - bt - bb);
                        const int midW = qMax(0, boxW - bl - br);
                        // 上/下条在左右两端各让出对应角的半径；左/右条同理。
                        const int topX  = qMin(rtl, midW),        topW  = qMax(0, boxW - rtl - rtr);
                        const int botX  = qMin(rbl, midW),        botW  = qMax(0, boxW - rbl - rbr);
                        const int leftY = qMin(rtl, midH),        leftH = qMax(0, boxH - rtl - rbl);
                        const int rightY= qMin(rtr, midH),        rightH= qMax(0, boxH - rtr - rbr);
                        if (bt > 0) boxes.append(makeBox(topX, 0, topW, bt, part.borderColors.at(0)));
                        if (bb > 0) boxes.append(makeBox(botX, boxH - bb, botW, bb, part.borderColors.at(2)));
                        if (bl > 0) boxes.append(makeBox(0, bt + leftY, bl, qMax(0, leftH - bt - bb), part.borderColors.at(3)));
                        if (br > 0) boxes.append(makeBox(boxW - br, bt + rightY, br, qMax(0, rightH - bt - bb), part.borderColors.at(1)));
                    }
                }
            }
            if (!boxes.isEmpty()) {
                ConsoleSegment boxSeg;
                boxSeg.spans = boxes;
                cap.boxSegs.append(boxSeg);
            }
            captures.append(cap);
            continue;
        }
        if (part.kind == PrintTemplatePart::Kind::EndDivision) {
            sealButton();
            { auto& target = captureLine(m_sealed); flushPendingToSegments(target); noteButtonsIn(target); m_pendingParts.clear(); }
            if (!captures.isEmpty()) {
                DivCapture cap = captures.takeLast();
                if (captures.isEmpty()) overlays.append(cap);
                else {
                    auto& parent = captures.last();
                    const int lineH = qMax(1, m_layout.lineHeight());
                    const int firstRow = qMax(0, cap.yPx / lineH - parent.yPx / lineH);
                    while (parent.lines.size() < firstRow + cap.lines.size())
                        parent.lines.append(QList<ConsoleSegment>());
                    for (int i = 0; i < cap.lines.size(); ++i)
                        parent.lines[firstRow + i].append(cap.lines.at(i));
                    // 子 div 的盒子跟着它的第一行进父 div 的行集合（父 div 只是分组）
                    parent.lines[firstRow] += cap.boxSegs;
                }
            }
            if (!divisions.isEmpty()) divisions.removeLast();
            continue;
        }
        if (part.kind == PrintTemplatePart::Kind::Style) {
            styles.append(style);
            if (part.style.color.isValid()) { style.color = part.style.color; style.colorChanged = true; }
            if (part.style.bgColor.isValid()) style.bgColor = part.style.bgColor;
            if (part.style.buttonColor.isValid()) style.buttonColor = part.style.buttonColor;
            if (!part.style.fontName.isEmpty()) style.fontName = part.style.fontName;
            style.bold |= part.style.bold; style.italic |= part.style.italic;
            style.underline |= part.style.underline; style.strike |= part.style.strike;
            continue;
        }
        if (part.kind == PrintTemplatePart::Kind::EndStyle) {
            for (int i = 0; i < part.x && !styles.isEmpty(); ++i) style = styles.takeLast();
            continue;
        }
        // Html2ButtonList leaves row alignment and wrapping to printBuffer.
        if (toBuffer && (part.kind == PrintTemplatePart::Kind::NoWrap
                         || part.kind == PrintTemplatePart::Kind::EndNoWrap
                         || part.kind == PrintTemplatePart::Kind::Alignment
                         || part.kind == PrintTemplatePart::Kind::EndAlignment))
            continue;
        if (part.kind == PrintTemplatePart::Kind::NoWrap) {
            wrapping.append(m_wrapLines); m_wrapLines = false; continue;
        }
        if (part.kind == PrintTemplatePart::Kind::EndNoWrap) {
            if (captures.isEmpty()) flushOverlays();
            if (m_pendingOpen) { sealButton(); newline(); resetDivisionCursors(); }
            if (!wrapping.isEmpty()) m_wrapLines = wrapping.takeLast();
            continue;
        }
        if (part.kind == PrintTemplatePart::Kind::EndAlignment) {
            if (captures.isEmpty()) flushOverlays();
            if (m_pendingOpen) { sealButton(); newline(); resetDivisionCursors(); }
            if (!alignments.isEmpty()) m_align = alignments.takeLast();
            continue;
        }
        if (part.kind == PrintTemplatePart::Kind::Alignment) {
            // C# HtmlManager 的 <p align> 只设置整行对齐，不提交已有片段。
            // eraTW 左对齐会把 <shape type='space'> 拼在 <p> 前面；若在此
            // 换行，每个图层就多占一行，而框的 ypos 只补偿一行，最终下错一格。
            alignments.append(m_align);
            switch (part.align) {
            case PrintTemplatePart::Align::Center: m_align = ConsoleAlign::Center; break;
            case PrintTemplatePart::Align::Right: m_align = ConsoleAlign::Right; break;
            case PrintTemplatePart::Align::Left: m_align = ConsoleAlign::Left; break;
            case PrintTemplatePart::Align::Invalid: break;
            }
            continue;
        }
        if (part.kind == PrintTemplatePart::Kind::Button || part.kind == PrintTemplatePart::Kind::NonButton) {
            sealButton();
            { auto& target = captureLine(m_sealed); flushPendingToSegments(target); noteButtonsIn(target); m_pendingParts.clear(); }
            button.isButton = part.kind == PrintTemplatePart::Kind::Button;
            button.pointXLocked = part.lockedPosition;
            button.positionPercent = part.x;
            button.isInteger = part.buttonNumber.has_value();
            button.intValue = part.buttonNumber.value_or(0);
            button.strValue = part.buttonValue;
            button.tooltip = part.tooltip;
            button.tooltipText = part.tooltipText;
            inButton = true;
            continue;
        }
        if (part.kind == PrintTemplatePart::Kind::EndButton) { sealButton(); continue; }
        if (part.kind == PrintTemplatePart::Kind::Break) {
            const auto continued = button; const bool wasButton = inButton;
            sealButton();
            if (!captures.isEmpty()) {
                // div 内的换行只影响 div 自己的行缓冲，不打断正文；
                // 行内游标回到 div 左边界（C# 在 <br> 时把 PointX 复位到 div.Left）。
                // 先把本行还没定型的 part 冲进 div 的**当前行**，再另起一行；
                // 否则文字会漏到下一行、上一行变空（div 内多行内容只剩一行）。
                { auto& target = captureLine(m_sealed); flushPendingToSegments(target); noteButtonsIn(target); m_pendingParts.clear(); }
                captures.last().lines.append(QList<ConsoleSegment>());
                if (!divisions.isEmpty()) {
                    divisions.last().tabGroup = ++m_nextTabGroup;
                    ++divisions.last().line;   // div 内的 <br> 推进内容行（裁剪用）
                }
            } else {
                flushOverlays();
                if (cellWidthPx > 0) finishBufferedFragment();
                newline();
                cellStart = 0;
                resetDivisionCursors();
            }
            if (wasButton) { button = continued; button.spans.clear(); inButton = true; }
            continue;
        }
        if (cellWidthPx > 0 && part.kind == PrintTemplatePart::Kind::Text && part.text.isEmpty()) continue;
        ConsoleSpan span;
        span.text = strictFontText(part.text, style.fontName, m_layout.fontSize(), m_strictFontFallback);
        span.raw = part.text;
        span.style = style;
        if (part.style.color.isValid()) { span.style.color = part.style.color; span.style.colorChanged = true; }
        if (part.style.bgColor.isValid()) span.style.bgColor = part.style.bgColor;
        if (part.style.buttonColor.isValid()) span.style.buttonColor = part.style.buttonColor;
        if (!part.style.fontName.isEmpty()) span.style.fontName = part.style.fontName;
        span.style.bold |= part.style.bold; span.style.italic |= part.style.italic;
        span.style.underline |= part.style.underline; span.style.strike |= part.style.strike;
        if (part.kind == PrintTemplatePart::Kind::Image) {
            span.kind = ConsoleSpanKind::Image; span.imageSize = QSizeF(part.width, part.height);
            span.widthIsPixels = part.widthIsPixels;
            span.heightIsPixels = part.heightIsPixels;
            span.yposIsPixels = part.yposIsPixels;
            span.yposRaw = part.y;
            span.imageButton = part.imageAlt;   // <img srcb=...> 按钮选中态替换图
            span.altText = QStringLiteral("<img src='%1'>").arg(part.text);
        } else if (part.kind == PrintTemplatePart::Kind::Shape) {
            span.kind = ConsoleSpanKind::Shape; span.shapeType = part.shapeType;
            span.transparentShape = part.transparentShape;
            span.shapeParams = part.shapeParams; span.altText = QStringLiteral("<shape type='%1'>").arg(part.shapeType);
        }
        if (!divisions.isEmpty()) {
            auto& division = divisions.last();
            span.pointXLocked = true;
            span.tabGroup = division.tabGroup;
            span.tabOriginXpx = division.x;
            span.tabContentWidthPx = division.contentW;
            const int divisionLine = output.verified && part.divisionLine >= 0
                ? part.divisionLine : division.line;
            const int lineTop = divisionLine * qMax(1, m_layout.lineHeight());
            span.positionedTopPx = division.y + lineTop;
            // Horizontal clipping is resolved by the div pixel cursor.
            if (division.contentH >= 0) {
                const int yposPx = part.yposIsPixels
                                       ? part.y
                                       : part.y * m_layout.fontSize() / 100;
                const int relTop = lineTop + yposPx;
                span.clipHeightPx = qMax(0, division.contentH - relTop);
            }
        }
        if (span.kind == ConsoleSpanKind::Image) bindPrintImage(span, part.text);
        ensureLineOpen(flow);
        if (inButton) button.spans.append(span); else appendPart(span);
        markDirty();
    }
    sealButton();
    flushOverlays();
    // Keep the final HTML segment separate from the next PRINT on the same row.
    if (toBuffer) finishBufferedFragment();
    else if (m_pendingOpen) newline();
    m_align = savedAlign;
    m_wrapLines = savedWrap;
}

// ---- 工具提示样式（C# TOOLTIP_* 族 -> WinForms ToolTip 的属性）----
void ConsoleBackend::setToolTipColors(const QColor& fore, const QColor& back) {
    if (m_toolTipForeColor == fore && m_toolTipBackColor == back) return;
    m_toolTipForeColor = fore;
    m_toolTipBackColor = back;
    emit toolTipStyleChanged();
}

// ---- SETBGIMAGE 族（C# EmueraConsole.AddBackgroundImage / 背景列表）----
void ConsoleBackend::addBackgroundImage(const QString& name, int depth, int alpha) {
    imageops::complete();
    if (name.isEmpty()) return;
    if (m_publicationSink) (void)ResourceImageProvider::pinImage(name);
    BgImage img;
    img.name = name;
    img.depth = depth;
    img.alpha = qBound(0, alpha, 255);
    // C# AddBackgroundImage：按深度**降序**插入（`(v1.Key >= v2.Key) ? -1 : 1`）；
    // BakeBackground 从头往后画 -> 列表后面的（深度小）盖在前面（深度大）之上。
    int at = 0;
    while (at < m_bgImages.size() && m_bgImages.at(at).depth >= img.depth) ++at;
    m_bgImages.insert(at, img);
    emit backgroundImagesChanged();
}

void ConsoleBackend::clearBackgroundImages() {
    imageops::complete();
    if (m_bgImages.isEmpty()) return;
    m_bgImages.clear();
    emit backgroundImagesChanged();
}

void ConsoleBackend::removeBackgroundImage(const QString& upperName) {
    imageops::complete();
    bool removed = false;
    for (int i = m_bgImages.size() - 1; i >= 0; --i) {
        if (m_bgImages.at(i).name.compare(upperName, Qt::CaseInsensitive) == 0) {
            m_bgImages.removeAt(i);
            removed = true;
        }
    }
    if (removed) emit backgroundImagesChanged();
}

QVariantList ConsoleBackend::backgroundImages() const {
    QVariantList out;
    for (const BgImage& img : m_bgImages) {
        QVariantMap m;
        m.insert(QStringLiteral("name"), img.name);
        m.insert(QStringLiteral("depth"), img.depth);
        m.insert(QStringLiteral("alpha"), img.alpha);
        out.append(m);
    }
    return out;
}

double ConsoleBackend::imageLayerScrollOrigin() const {
    // SK measures scroll at the bottom of the viewport. At the tail the
    // position stays invariant when the window resizes or QML attaches.
    const double trimmed = m_imageLayerTrimmedRows * double(m_lineHeight);
    if (m_atDisplayEnd || !m_pointerViewportAttached)
        return trimmed + m_buffer.count() * double(m_lineHeight);
    return trimmed + m_pointerFirstRow * m_lineHeight + m_clientSize.height();
}

qint64 ConsoleBackend::imageLayerLineY(qint64 line) const {
    const auto row = static_cast<int>(line); // SK's underlying display index is int32.
    return qRound64((qint64(row) + 1) * m_lineHeight - imageLayerScrollOrigin());
}

QVariantMap ConsoleBackend::imageLayerData(const emuera::extension::ImageLayer& spec) {
    (void)ResourceImageProvider::pinImage(spec.sprite);
    int spriteWidth = 0, spriteHeight = 0;
    if (!ResourceImageProvider::intrinsicSize(spec.sprite, spriteWidth, spriteHeight)) return {};
    const int width = spec.width > 0 ? spec.width : spriteWidth;
    const int height = spec.height > 0 ? spec.height : spriteHeight;
    const auto x = qint64(spec.x) + (spec.lineRelative ? qMax(2, fontSize() / 6) : 0);
    const auto y = qint64(spec.y) + (spec.lineRelative
        ? imageLayerLineY(m_imageLayerTrimmedRows + m_buffer.count()) + height - m_lineHeight : 0);
    QStringList coefficients;
    for (float value : spec.colorMatrix) coefficients.append(QString::number(value, 'g', 9));
    return {
        {QStringLiteral("sprite"), spec.sprite}, {QStringLiteral("depth"), spec.depth},
        {QStringLiteral("x"), x}, {QStringLiteral("y"), y},
        {QStringLiteral("width"), width}, {QStringLiteral("height"), height},
        {QStringLiteral("opacity"), coefficients.isEmpty() ? spec.opacity : 255},
        {QStringLiteral("matrix"), coefficients.join(QLatin1Char(','))},
        {QStringLiteral("followScroll"), spec.followScroll},
        {QStringLiteral("initialScroll"), imageLayerScrollOrigin()}
    };
}

void ConsoleBackend::addImageLayer(const emuera::extension::ImageLayer& spec) {
    const QVariantMap layer = imageLayerData(spec);
    if (layer.isEmpty()) return;
    const auto position = std::find_if(m_imageLayers.cbegin(), m_imageLayers.cend(), [&](const QVariant& entry) {
        return entry.toMap().value(QStringLiteral("depth")).toLongLong() < spec.depth;
    });
    m_imageLayers.insert(position - m_imageLayers.cbegin(), layer);
    emit imageLayersChanged();
}

void ConsoleBackend::clearImageLayers(std::optional<qint64> depth) {
    imageops::complete();
    if (m_imageLayers.isEmpty()) return;
    if (depth) {
        if (!m_imageLayers.removeIf([depth](const QVariant& entry) {
            return entry.toMap().value(QStringLiteral("depth")).toLongLong() == *depth;
        })) return;
    } else {
        m_imageLayers.clear();
    }
    emit imageLayersChanged();
}

bool ConsoleBackend::hasImageLayer(qint64 depth) const {
    return std::any_of(m_imageLayers.cbegin(), m_imageLayers.cend(), [depth](const QVariant& entry) {
        return entry.toMap().value(QStringLiteral("depth")).toLongLong() == depth;
    });
}

void ConsoleBackend::rebuildCbgSpriteLayers() {
    if (m_publicationConsumer) return;
    QVariantList layers;
    for (const auto& cbg : GraphicsStore::cbgLayers()) {
        if (!cbg.isSprite || cbg.isButton) continue;
        emuera::extension::ImageLayer spec;
        spec.sprite = cbg.sprite;
        spec.x = cbg.x;
        spec.y = cbg.y;
        spec.depth = cbg.z;
        spec.width = cbg.destSize.width();
        spec.height = cbg.destSize.height();
        spec.opacity = cbg.opacity;
        spec.colorMatrix = cbg.colorMatrix;
        const QVariantMap layer = imageLayerData(spec);
        if (!layer.isEmpty()) layers.append(layer);
    }
    if (layers == m_cbgSpriteLayers) return;
    m_cbgSpriteLayers = std::move(layers);
    emit imageLayersChanged();
}

QVariantList ConsoleBackend::imageLayers() const {
    if (m_cbgSpriteLayers.isEmpty()) return m_imageLayers;
    QVariantList layers = m_imageLayers;
    layers.append(m_cbgSpriteLayers);
    return layers;
}

// ---- HTML_PRINT_ISLAND（C# EmueraConsole.PrintHTMLIsland / _htmlElementList）----
void ConsoleBackend::printHtmlIsland(const PrintTemplate& markup) {
    // 岛层借用**同一走片循环**（风格/图片/按钮/<br> 全部同一套），但正文缓冲的
    // 挂起状态必须原样保留：先存后清，走完还原（renderTemplate 会清空
    // m_pendingParts/m_sealed 并在收尾调用 newline() —— 岛模式下提交进岛层）。
    imageops::complete();
    const QList<ConsoleSpan> savedParts = m_pendingParts;
    const QList<ConsoleSegment> savedSealed = m_sealed;
    const QList<ConsoleSegment> savedDiv = m_pendingDiv;
    const bool savedOpen = m_pendingOpen;
    const ConsoleFlow savedFlow = m_pendingFlow;
    m_pendingParts.clear();
    m_sealed.clear();
    m_pendingDiv.clear();
    m_pendingOpen = false;
    m_islandMode = true;
    renderTemplate(markup, /*toBuffer=*/false);
    m_islandMode = false;
    m_pendingParts = savedParts;
    m_sealed = savedSealed;
    m_pendingDiv = savedDiv;
    m_pendingOpen = savedOpen;
    m_pendingFlow = savedFlow;
    emit htmlIslandChanged();
}

void ConsoleBackend::clearHtmlIsland() {
    if (m_islandLines.isEmpty()) return;
    m_islandLines.clear();
    emit htmlIslandChanged();
}

QVariantList ConsoleBackend::htmlIsland() const {
    // 岛行 -> 已摊平区块（与正文行同一 ConsoleBlock 形状；QML 用同一委托渲染）。
    // lineIndex 用行号占位即可 —— 岛层按钮已禁用（enabled=false），不会有点击回传。
    QVariantList rows;
    for (int i = 0; i < m_islandLines.size(); ++i) {
        QVariantMap row;
        row.insert(QStringLiteral("blocks"),
                   flattenLine(m_islandLines.at(i), i));
        rows.append(row);
    }
    return rows;
}

// BREAKBUTTON（C# Console.forceUpdateGeneration）：
//   newButtonGeneration++; lastButtonGeneration = newButtonGeneration;
// —— 屏上旧按钮的 generation 比新值小，点击/输入判定一律忽略。
void ConsoleBackend::breakButtons() {
    ++m_buttonInvalidation;
    // Freeze inline buttons while they still belong to the old generation.
    // Model reads must not reparse old pending text using the new generation.
    sealSpan();
    ++m_generation;
    ++m_newGeneration;
    m_lastGeneration = m_newGeneration;
    m_updatedGeneration = true;
    emit generationChanged();
    emit clickableGenerationChanged();
    markDirty();
}

void ConsoleBackend::printPlain(const QString& text) {
    forEachPrintLine(text, [&](const QString& body, bool lineBreak) {
        appendPlainText(body);
        if (lineBreak) newline();
    });
}

void ConsoleBackend::appendPlainText(const QString& text) {
    if (text.isEmpty()) return;
    ensureLineOpen();
    // 先定型当前串，再把这一整段作为「不可点击」的段（C# AppendPlainText）
    flushPendingToSegments(m_sealed);
    noteButtonsIn(m_sealed);
    m_pendingParts.clear();
    ConsoleSegment seg;
    ConsoleSpan part;
    part.kind = ConsoleSpanKind::Text;
    part.text = text;
    part.raw = text;
    part.style = m_style;
    seg.spans.append(part);
    seg.generation = m_generation;
    m_sealed.append(seg);
    markDirty();
}

void ConsoleBackend::newline() {
    newlineInternal(false);
}

void ConsoleBackend::printContinuing(const QString& text) {
    bool endedWithBreak = false;
    forEachPrintLine(text, [&](const QString& body, bool lineBreak) {
        appendPrintText(body);
        if (lineBreak) newline();
        endedWithBreak = lineBreak;
    });
    if (!endedWithBreak) newlineInternal(false, !text.isEmpty());
}

void ConsoleBackend::newlineInternal(bool temporary, bool continues) {
    // HTML_PRINT_ISLAND 期间（printHtmlIsland 借用同一走片循环）：行提交进
    // 岛层（C# _htmlElementList）—— 不进正文缓冲、不发模型信号；岛层按钮
    // 不可点（C# 的点击命中走主窗口的正文行列表，岛层只参与绘制）。
    if (m_islandMode) {
        ConsoleDisplayLine line = buildLine();
        m_sealed.clear();
        m_pendingParts.clear();
        m_pendingDiv.clear();
        m_pendingOpen = false;
        auto rows = m_wrapLines && !line.segments.isEmpty()
            ? m_layout.wrapSegments(std::move(line.segments), line.align, line.flow)
            : QList<ConsoleDisplayLine>{std::move(line)};
        for (ConsoleDisplayLine& row : rows) {
            m_layout.placeLine(row, m_islandLines.size());
            for (ConsoleSegment& seg : row.segments) seg.enabled = false;
            m_islandLines.append(std::move(row));
        }
        return;
    }
    // C# PrintSingleLine / PrintFlush：**先把本行成型**（BufferToSingleLine），
    // 再走 addDisplayLine。顺序不能反 —— 反过来（先删舊行、后成型）会把本次
    // 待显示的未定型缓冲一起清掉，DQPRINT 的最后一句就成了空行。
    ConsoleDisplayLine line = buildLine();
    noteButtonsIn(line.segments);
    line.isTemporary = temporary;
    // C# addDisplayLine：`if (LastLineIsTemporary) deleteLine(1);` —— 顶掉上一条
    // 「一時行」；只作用于**已提交的**显示行，不碰 printBuffer。
    if (lastLineIsTemporary())
        deleteTailLogicalLines(1);
    m_sealed.clear();
    m_pendingParts.clear();
    // div 绘制层随本行提交完毕：清空，下一行重新开始（C# 的 div part 也只
    // 属于它被 append 的那一行）。
    m_pendingDiv.clear();
    m_pendingOpen = false;
    m_tailDirty = false;

    QList<ConsoleDisplayLine> committed;
    if (m_wrapLines && !line.segments.isEmpty()) {
        // wrapSegments 只负责切分逻辑行；绝对列/对齐仍由同一入口计算。
        committed = m_layout.wrapSegments(std::move(line.segments), line.align, line.flow);
        if (temporary) {
            // 折行的续行也属于这条一時行：deleteLine(1) 会把整组一起删掉，
            // 尾部判定（LastLineIsTemporary）看的是物理末行。
            for (ConsoleDisplayLine& w : committed) w.isTemporary = true;
        }
    } else {
        committed.append(line);
    }

    const int pendingRow = m_buffer.count();
    // 尾行（未定型行）提交：摘除尾行 -> 追加进缓冲 -> 插入已提交行。
    // Qt 文档（QAbstractItemModel）：begin/end 必须括住数据变更。
    if (m_tailRow) {
        if (!framePacingAttached()) beginRemoveRows({}, pendingRow, pendingRow);
        m_tailRow = false;
        if (!framePacingAttached()) endRemoveRows();
        markRowsDirty(pendingRow);
        ++m_removedRows;
    }
    // Like C# addDisplayLine, append the first new physical row to the last
    // unfinished one after wrapping. Keep the old segments and button generations.
    if (!committed.isEmpty()) {
        committed.last().continues = continues;
        const int lastRow = m_buffer.count() - 1;
        if (lastRow >= 0 && m_buffer.at(lastRow).continues) {
            const auto previousFlow = m_buffer.at(lastRow).flow;
            const auto nextFlow = committed.first().flow;
            const bool sharesBuffer = nextFlow != ConsoleFlow::Html
                && (previousFlow == ConsoleFlow::BufferedHtml || nextFlow == ConsoleFlow::BufferedHtml);
            if (previousFlow != nextFlow && !sharesBuffer) m_buffer.finishContinuation();
        }
        if (lastRow >= 0 && m_buffer.at(lastRow).continues) {
            if (!framePacingAttached()) beginRemoveRows({}, lastRow, lastRow);
            ConsoleDisplayLine previous = m_buffer.takeLastPhysicalLine();
            if (!framePacingAttached()) endRemoveRows();
            markRowsDirty(lastRow);
            ++m_removedRows;
            pruneTailCache();
            ConsoleDisplayLine& next = committed.first();
            if (previous.flow == ConsoleFlow::BufferedHtml) next.flow = previous.flow;
            previous.segments += next.segments;
            next.segments = std::move(previous.segments);
        }
    }
    // 头部批量裁剪：先发信号再裁（appendLine 内部的 trim 不再触发，见 trimFront）
    const int total = m_buffer.count() + committed.size();
    const int trim = ConsoleBuffer::trimAmount(total, m_buffer.capacity());
    if (trim > 0) {
        if (!framePacingAttached()) beginRemoveRows({}, 0, trim - 1);
        m_buffer.trimFront(trim);
        m_imageLayerTrimmedRows += trim;
        if (!framePacingAttached()) endRemoveRows();
        trimPublishedHead(trim);
        m_removedRows += trim;
        pruneHeadCacheIfNeeded();
    }
    if (!committed.isEmpty()) {
        const int insertRow = m_buffer.count();
        if (!framePacingAttached()) beginInsertRows({}, insertRow, insertRow + committed.size() - 1);
        for (int i = 0; i < committed.size(); ++i) {
            m_layout.placeLine(committed[i], insertRow + i);
            trackSpanReach(committed[i]);
            m_buffer.appendLine(committed[i]);
        }
        if (!framePacingAttached()) endInsertRows();
        markRowsDirty(insertRow);
        m_insertedRows += committed.size();
        // 越界行索引：新提交的行若有区块画到本行之外（跨行图 / `<div rect>`
        // 的像素层），记下它的 serial。updateStageModels 只看这批行决定要不要
        // 把锚定行拉进舞台快照（newline() 是行提交的唯一入口，不必每次 flush
        // 扫全部历史行）。
        {
            const int lastRow = m_buffer.count() - 1;
            for (int i = 0; i < committed.size() && lastRow - i >= 0; ++i) {
                const ConsoleDisplayLine& appended = m_buffer.at(lastRow - i);
                if (lineHasOverhang(appended, m_lineHeight))
                    m_overhangSerials.insert(appended.serial);
            }
        }
    }
    notifyBufferCountChanged();
}

void ConsoleBackend::printButton(const QString& text, qint64 value, const QString& tooltip) {
    if (text.isEmpty()) return;
    ensureLineOpen();
    flushPendingToSegments(m_sealed);
    noteButtonsIn(m_sealed);
    m_pendingParts.clear();

    ConsoleSegment seg;
    ConsoleSpan part;
    part.kind = ConsoleSpanKind::Text;
    part.text = text;
    part.raw = text;
    part.style = m_style;
    seg.spans.append(part);
    seg.isButton = true;
    seg.isInteger = true;
    seg.intValue = value;
    seg.tooltip = tooltip;
    seg.tooltipText = PrintTemplateCompiler::tooltipDisplayText(tooltip);
    assignButtonGeneration(seg);
    m_sealed.append(seg);
    markDirty();
}

void ConsoleBackend::printButtonStr(const QString& text, const QString& value, const QString& tooltip) {
    if (text.isEmpty()) return;
    ensureLineOpen();
    flushPendingToSegments(m_sealed);
    noteButtonsIn(m_sealed);
    m_pendingParts.clear();

    ConsoleSegment seg;
    ConsoleSpan part;
    part.kind = ConsoleSpanKind::Text;
    part.text = text;
    part.raw = text;
    part.style = m_style;
    seg.spans.append(part);
    seg.isButton = true;
    seg.isInteger = false;
    seg.strValue = value;
    seg.tooltip = tooltip;
    seg.tooltipText = PrintTemplateCompiler::tooltipDisplayText(tooltip);
    assignButtonGeneration(seg);
    m_sealed.append(seg);
    markDirty();
}

void ConsoleBackend::printButtonCell(const QString& text, const QVariant& value, int columns, qsizetype padding) {
    if (text.isEmpty()) return;
    if (value.metaType().id() == QMetaType::QString) printButtonStr(text, value.toString());
    else printButton(text, value.toLongLong());
    auto& part = m_sealed.last().spans.last();
    part.fieldColumns = columns;
    part.fieldPadding = padding;
}

// 区块生成时记录图像引用；解析不到就把**资源名**交给上层（EraEngine 用当前执行
// 位置落一条可定位诊断）。空名字不算「缺资源」（`<img>` 没写 src 是排版问题，
// 不是资源问题）。
void ConsoleBackend::reportMissingImage(const QString& resourceName) {
    if (resourceName.isEmpty()) return;
    if (!ResourceImageProvider::pinImage(resourceName, m_bitmapCacheEnabled))
        emit imageResolutionFailed(resourceName);
}

bool ConsoleBackend::hasPinnedImage(const QString& resourceName) const {
    return ResourceImageProvider::hasPinnedImage(resourceName);
}

QRectF ConsoleBackend::spritePaintRect(const QString& resourceName, qreal width, qreal height) const {
    return ResourceImageProvider::spritePaintRect(resourceName, width, height);
}

void ConsoleBackend::bindPrintImage(ConsoleSpan& slot, const QString& resourceName) {
    const auto binding = imageops::resolvePrintImage({
        resourceName, slot.imageButton, m_bitmapCacheEnabled, slot.imageSize.width() <= 0});
    if (binding.intrinsicSize.isValid()) slot.imageIntrinsic = binding.intrinsicSize;
    if (binding.missingResource) emit imageResolutionFailed(resourceName);
    if (binding.missingAlternate) emit imageResolutionFailed(slot.imageButton);
}

void ConsoleBackend::printImage(const QString& resourceName, int width, int height, int ypos) {
    if (resourceName.isEmpty()) return;
    ConsoleSpan part;
    part.kind = ConsoleSpanKind::Image;
    part.text = resourceName;          // QML 侧拼 image://emuera/<name>
    part.altText = QStringLiteral("<img src='%1'>").arg(resourceName);   // C# AltText 回退
    part.imageSize = QSizeF(width, height);
    part.yposRaw = ypos;               // 字号百分比的纵向偏移（measurePart 折算成像素）
    bindPrintImage(part, resourceName);
    ensureLineOpen(ConsoleFlow::Graphics);
    part.style = m_style;
    appendPart(part);
    markDirty();
}

void ConsoleBackend::printShape(const QString& type, const QList<int>& params) {
    appendShape(type, params, type == QLatin1String("space"));
}

void ConsoleBackend::printGraphicShape(PrintGraphicKind kind, const QList<int>& params) {
    switch (kind) {
    case PrintGraphicKind::Rectangle: appendShape(QStringLiteral("rect"), params, false); break;
    case PrintGraphicKind::Space: appendShape(QStringLiteral("space"), params, true); break;
    case PrintGraphicKind::Image: break; // Images use printImage().
    }
}

void ConsoleBackend::appendShape(const QString& type, const QList<int>& params, bool transparent) {
    ensureLineOpen(ConsoleFlow::Graphics);
    ConsoleSpan part;
    part.kind = ConsoleSpanKind::Shape;
    part.shapeType = type;
    part.transparentShape = transparent;
    part.text = type;
    part.shapeParams = params;
    part.altText = QStringLiteral("<shape type='%1'>").arg(type);
    part.style = m_style;
    appendPart(part);
    markDirty();
}

// OUTPUTLOG（C# Console.OutputLog）：显示行全文写文件
bool ConsoleBackend::outputLog(const QString& path) const {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
        qWarning() << QCoreApplication::translate("ViewWarnings", "[console] OUTPUTLOG 无法写入：") << path;
        return false;
    }
    QTextStream out(&file);
    out.setEncoding(QStringConverter::Utf8);
    for (const ConsoleDisplayLine& line : m_buffer.lines()) {
        for (const ConsoleSegment& seg : line.segments) {
            for (const ConsoleSpan& span : seg.spans) {
                out << (span.text.isEmpty() ? span.altText : span.text);
            }
        }
        out << '\n';
    }
    return true;
}

// C# deleteLine：从 displayLineList 尾部删掉 n 个**逻辑行**（连同其折行续行）。
// 只动**已提交的显示行**；C# 的 printBuffer（= 本移植的 m_pendingParts/
// m_sealed）原样保留 —— CLEARLINE 之后接着 PRINT，内容仍接在当前行上。
// 「一時行替换」（C# addDisplayLine 的 deleteLine(1)）走同一入口。
void ConsoleBackend::deleteTailLogicalLines(int n, bool compensateShortfall) {
    if (n <= 0 || m_buffer.isEmpty()) return;
    const int oldCount = m_buffer.count();
    // 先预告物理行数，才能把 beginRemoveRows 括在真正的删除外面。
    const int physical = m_buffer.physicalTailCount(n);
    if (physical <= 0) return;
    if (!framePacingAttached()) beginRemoveRows({}, oldCount - physical, oldCount - 1);
    // 按实际删掉的已结束逻辑行递减 LINECOUNT。
    m_buffer.removeLastLogicalLines(n, compensateShortfall);
    if (!framePacingAttached()) endRemoveRows();
    markRowsDirty(oldCount - physical);
    // 预告的物理行数必须与实删一致（both 走同一个「只数逻辑行」的循环）
    Q_ASSERT(m_buffer.count() == oldCount - physical);
    m_removedRows += physical;
    pruneTailCache();
    // C# deleteLine 在现存行不够时提前 break（`if (displayLineList.Count == 0)
    // break;`），但**紧接着**有 `if (delNum < num) logicalLineCount -= num - delNum;`
    // —— 短删的差额照扣，LINECOUNT 因此可以为负（era 系脚本 `CLEARLINE LINECOUNT`
    // 在行为空时就会走到这条）。CLEARLINE 走补偿路径，一時行替换不补。
    notifyBufferCountChanged();
}

bool ConsoleBackend::lastLineIsTemporary() const {
    return !m_buffer.isEmpty() && m_buffer.at(m_buffer.count() - 1).isTemporary;
}

void ConsoleBackend::clearLines(int n) {
    // CLEARLINE 可以删成负数（对齐 C# 的短删补偿），一時行替换不补。
    deleteTailLogicalLines(n, /*compensateShortfall=*/true);
}

void ConsoleBackend::clearAll() {
    if (m_commandSink) { m_commandSink([](ConsoleBackend& t) { t.clearAll(); }); return; }
    qDebug() << "[render] clearAll（清屏，行数" << m_buffer.count() << "）";
    if (!framePacingAttached()) beginResetModel();
    // Keep existing scroll-following layers at the same position when a
    // clear resets the display row index to zero.
    const double oldScroll = m_imageLayers.isEmpty() ? 0 : imageLayerScrollOrigin();
    m_buffer.clear();
    m_imageLayerTrimmedRows = 0;
    for (QVariant& entry : m_imageLayers) {
        auto layer = entry.toMap();
        layer[QStringLiteral("initialScroll")] = layer.value(QStringLiteral("initialScroll")).toDouble() - oldScroll;
        entry = std::move(layer);
    }
    ++m_documentEpoch;   // Buffer serials restart; old published addresses must not.
    ++m_buttonInvalidation;
    m_pendingParts.clear();
    m_sealed.clear();
    m_pendingDiv.clear();
    m_pendingOpen = false;
    m_tailRow = false;
    m_tailDirty = false;
    m_dirty = false;
    m_maxSpanReach = 1;
    m_publishedLineCount = 0;
    // HTML 岛层随清屏一起清空（C# ClearDisplay 清 _htmlElementList：初始化 /
    // 报错 / 返回标题都会走）。背景图是**窗口**的底图（ConsoleBackground），
    // C# 不随正文清屏，保留。
    const bool hadIsland = !m_islandLines.isEmpty();
    m_islandLines.clear();
    m_overhangSerials.clear();       // 越界行索引随清屏整表作废
    // Drop references from console rows. Window backgrounds and image layers
    // outlive CLEAR and still need published references for the threaded provider.
    ResourceImageProvider::clearPinnedImages();
    if (m_publicationSink) {
        for (const auto& image : m_bgImages) (void)ResourceImageProvider::pinImage(image.name);
        for (const auto& layer : imageLayers())
            (void)ResourceImageProvider::pinImage(layer.toMap().value(QStringLiteral("sprite")).toString());
    }
    invalidateLineCache();        // 行全部消失 -> 按行缓存作废
    ++m_generation;
    // 清屏 = 屏上按钮全部消失（C# ClearDisplay 走 forceUpdateGeneration）。
    ++m_newGeneration;
    m_lastGeneration = m_newGeneration;
    m_updatedGeneration = false;
    m_lastValueInputLine.clear();
    m_inputSubmitted = false;
    if (!framePacingAttached()) endResetModel();
    m_documentResetPending = true;
    markRowsDirty(0);
    if (!m_imageLayers.isEmpty()) emit imageLayersChanged();
    emit generationChanged();
    emit clickableGenerationChanged();
    emit cleared();
    notifyBufferCountChanged();
    if (hadIsland) emit htmlIslandChanged();
    // 清屏也必须发布空的舞台图片快照；否则独立 QML 图片层会保留上一帧。
    requestRefresh(true);
}

void ConsoleBackend::setAlignment(ConsoleAlign align) {
    m_align = align;
}

void ConsoleBackend::setColor(const QColor& color) {
    m_style.color = color;
    m_style.colorChanged = true;       // C# StringStyle.ColorChanged
}

void ConsoleBackend::resetColor() {
    m_style.color = QColor();
    m_style.colorChanged = false;
}

// SETBGCOLOR / RESETBGCOLOR（文字背景色，与前景色同样作用到后续 span）
void ConsoleBackend::setBgColor(const QColor& color) { m_style.bgColor = color; }

void ConsoleBackend::resetBgColor() { m_style.bgColor = QColor(); }

void ConsoleBackend::setFontName(const QString& fontName) { m_style.fontName = fontName; }

void ConsoleBackend::setFontStyle(bool bold, bool italic, bool underline, bool strike) {
    m_style.bold = bold;
    m_style.italic = italic;
    m_style.underline = underline;
    m_style.strike = strike;
}

// ---------------------------------------------------------------------------
// 发布（脏状态 -> 模型信号；每帧一次）
// ---------------------------------------------------------------------------

void ConsoleBackend::markDirty() {
    ++m_tailRevision;
    m_dirty = true;
    m_tailDirty = true;
    scheduleFrame();
}

void ConsoleBackend::trimPublishedHead(int count) {
    if (m_publicationSink) {
        const int removed = qMin(count, m_documentSnapshot.rowCount());
        m_documentSnapshot.removeFront(removed);
        if (m_documentDirtyFrom != std::numeric_limits<int>::max())
            m_documentDirtyFrom = qMax(0, m_documentDirtyFrom - removed);
        QMap<int, PublishedImages> images;
        for (auto it = m_publishedImages.cbegin(); it != m_publishedImages.cend(); ++it) {
            if (it.key() < removed) continue;
            auto shifted = it.value();
            for (auto* list : {&shifted.front, &shifted.back}) {
                for (auto& entry : *list) {
                    auto image = entry.toMap();
                    image.insert("sourceRow", it.key() - removed);
                    entry = image;
                }
            }
            images.insert(it.key() - removed, shifted);
        }
        m_publishedImages = std::move(images);
        if (m_autoRedraw) scheduleFrame();
    } else markRowsDirty(0);
}

void ConsoleBackend::markRowsDirty(int first) {
    m_documentDirtyFrom = qMin(m_documentDirtyFrom, first);
    m_maxPendingRows = qMax(m_maxPendingRows, bufferedRowCount() - m_documentDirtyFrom);
    if (m_autoRedraw) scheduleFrame();
}

void ConsoleBackend::notifyBufferCountChanged() {
    if (framePacingAttached()) m_bufferCountDirty = true;
    else emit lineCountChanged();
}

void ConsoleBackend::scheduleStatePublication() {
    if (!m_publicationSink) return;
    m_dirty = true;
    scheduleFrame();
}

bool ConsoleBackend::needsFrame() const {
    if (m_publicationConsumer) return false;
    return m_dirty || m_forceRefresh || m_presentationNeedsPublication
        || (m_autoRedraw && (m_documentDirtyFrom != std::numeric_limits<int>::max()
                             || GraphicsStore::hasDirtySprites()));
}

void ConsoleBackend::scheduleFrame() {
    if (m_refreshQueued) return;
    m_refreshQueued = true;
    if (framePacingAttached()) {
        requestWindowUpdate();
    } else {
        QMetaObject::invokeMethod(this, [this] {
            if (!framePacingAttached()) tick();
        }, Qt::QueuedConnection);
    }
}

void ConsoleBackend::requestWindowUpdate() {
    if (!m_presentationWindow || !m_refreshQueued) return;
    const qint64 remaining = m_lastPublication.isValid() ? m_frameMs - m_lastPublication.elapsed() : 0;
    if (remaining > 0) {
        m_publicationWake.start(static_cast<int>(remaining));
    } else {
        m_presentationWindow->update();
    }
}

void ConsoleBackend::requestRefresh(bool force) {
    m_forceRefresh |= force;
    if (framePacingAttached()) scheduleFrame();
    else if (m_publicationSink) { m_dirty = true; scheduleFrame(); }
    else flush();
}

void ConsoleBackend::flush() {
    if (m_publicationConsumer) return;
    imageops::complete();
    QElapsedTimer publication;
    publication.start();
    const auto measure = qScopeGuard([&] { m_publicationTiming.observe(publication.nsecsElapsed()); });
    const bool force = std::exchange(m_forceRefresh, false);
    m_dirty = false;
    const int n = m_buffer.count();
    if (m_pendingOpen && !m_tailRow) {
        // 未定型行首次入模：insert 1 行（print 打开行缓冲后，到帧才发布）
        if (!framePacingAttached()) beginInsertRows({}, n, n);
        m_tailRow = true;
        if (!framePacingAttached()) endInsertRows();
        markRowsDirty(n);
        ++m_insertedRows;
        m_tailDirty = false;    // 新行的数据即最新
    } else if (m_tailRow && m_tailDirty) {
        if (!framePacingAttached()) emit dataChanged(index(n), index(n), {BlocksRole, SpanRowsRole});
        markRowsDirty(n);
        m_tailDirty = false;
    }
    const bool bufferCountDirty = std::exchange(m_bufferCountDirty, false);
    if (bufferCountDirty || (!framePacingAttached() && m_publishedLineCount != n)) {
        m_publishedLineCount = n;
        emit lineCountChanged();
    }
    // 帧边界统一发布舞台快照，避免 CLEARLINE 到 PRINT 中间状态被呈现。
    updateStageModels(force);
    if (std::exchange(m_presentationNeedsPublication, false))
        emit presentationRequested(m_presentationGeneration);
    if (m_publicationSink) {
        m_publicationSink(preparePublication());
        m_publicationSprites.clear();
        m_dirty = false;
    }
}

void ConsoleBackend::tick() {
    if (m_publicationConsumer) {
        if (!m_refreshQueued) return;
        if (framePacingAttached() && m_lastPublication.isValid()
            && m_lastPublication.elapsed() < m_frameMs) return;
        if (m_publicationDrain) m_publicationDrain();
        m_refreshQueued = false;
        m_publicationWake.stop();
        m_lastPublication.start();
        return;
    }
    if (framePacingAttached() && m_lastPublication.isValid()
        && m_lastPublication.elapsed() < m_frameMs) return;
    m_publicationWake.stop();
    if (needsFrame()) {
        m_lastPublication.start();
        // Signals raised by this flush may mark more work dirty. Defer that work
        // to the next frame and keep the current flush non-reentrant.
        m_refreshQueued = true;
        flush();
    }
    m_refreshQueued = false;
    if (needsFrame()) scheduleFrame();
}

QString ConsoleBackend::perfReport() const {
    const QJsonObject timing{{"publish", m_publicationTiming.report()}, {"drain", m_drainTiming.report()}, {"ack", m_ackTiming.report()}};
    return QStringLiteral(
               "lineFlattenBuilds=%1\nlineFlattenMs=%2\n"
               "modelRows=%3 modelInserts=%4 modelRemoves=%5\n"
               "lineCache=%6 maxSpanReach=%7\n"
               "bufferLines=%8 logicalLines=%9 gridColumns=%10 gridRows=%11\n"
               "timing=%12\npublicationPendingRows=%13 publicationPeakRows=%14\n"
               "rangeSentRows=%15 rangeAppliedRows=%16 rangeJournal=%17\ndocumentRowBuilds=%18")
        .arg(m_lineCacheBuilds)
        .arg(m_lineCacheMs)
        .arg(rowCount())
        .arg(m_insertedRows)
        .arg(m_removedRows)
        .arg(m_lineCache.size())
        .arg(m_maxSpanReach)
        .arg(m_buffer.count())
        .arg(m_buffer.logicalLineCount())
        .arg(m_layout.gridColumns())
        .arg(m_layout.gridRows())
        .arg(QString::fromUtf8(QJsonDocument(timing).toJson(QJsonDocument::Compact)))
        .arg(m_publicationConsumer ? 0 : qMax(0, bufferedRowCount() - m_documentDirtyFrom))
        .arg(m_maxPendingRows)
        .arg(m_publishedRangeRows).arg(m_appliedRangeRows).arg(m_changedRanges.size()).arg(m_documentRowBuilds)
        + (m_externalPerf ? QStringLiteral("\n") + m_externalPerf() : QString());
}

void ConsoleBackend::resetPerfCounters() {
    m_publicationTiming.clear();
    m_drainTiming.clear();
    m_ackTiming.clear();
    if (m_commandSink) { m_commandSink([](ConsoleBackend& t) { t.resetPerfCounters(); }); return; }
    m_documentRowBuilds = 0;
    m_maxPendingRows = qMax(0, bufferedRowCount() - m_documentDirtyFrom);
    m_lineCacheBuilds = 0;
    m_lineCacheMs = 0;
    m_insertedRows = 0;
    m_removedRows = 0;
}

void ConsoleBackend::setTabWidth(int columns) {
    if (m_commandSink) { m_commandSink([columns](ConsoleBackend& t) { t.setTabWidth(columns); }); return; }
    columns = qBound(0, columns, 64);
    if (columns == m_layout.tabWidth()) return;
    m_layout.setTabWidth(columns);
    relayoutHistory();
}

void ConsoleBackend::relayoutHistory() {
    // Preserve physical history rows and LINECOUNT while updating their geometry.
    for (int row = 0; row < m_buffer.count(); ++row)
        m_layout.placeLine(m_buffer.at(row), row);
    for (int row = 0; row < m_islandLines.size(); ++row)
        m_layout.placeLine(m_islandLines[row], row);
    invalidateLineCache();
    if (!framePacingAttached() && rowCount() > 0) emit dataChanged(index(0), index(rowCount() - 1));
    if (!m_islandLines.isEmpty()) emit htmlIslandChanged();
    requestRefresh(true);
}

void ConsoleBackend::setBitmapCacheEnabled(bool enabled) {
    if (m_commandSink) { m_commandSink([enabled](ConsoleBackend& t) { t.setBitmapCacheEnabled(enabled); }); return; }
    if (m_bitmapCacheEnabled == enabled) return;
    m_bitmapCacheEnabled = enabled;
    emit renderingChanged();
}

void ConsoleBackend::setTextBackground(const QColor& color) {
    if (m_textBackground == color) return;
    m_textBackground = color;
    m_lineTextBackground = color;
    emit renderingChanged();
}

void ConsoleBackend::clearTextBackground() {
    if (!m_textBackground.isValid()) return;
    m_textBackground = QColor();
    m_lineTextBackground = QColor();
    emit renderingChanged();
}

void ConsoleBackend::setTextDrawingMode(int mode) {
    if (mode != 1 && mode != 3) return;
    m_textDrawingMode = mode;
    invalidateLineCache();
    emit renderingChanged();
}

int ConsoleBackend::skiaQuality(int type) const {
    if (type == 0) return m_skiaImageQuality;
    if (type == 1) return m_skiaFontHinting;
    if (type == 2) return m_skiaFontEdging;
    return -1;
}

void ConsoleBackend::setSkiaQuality(int quality, int hinting, int edging) {
    if (quality >= 0) m_skiaImageQuality = qBound(0, quality, 3);
    if (hinting >= 0) m_skiaFontHinting = qBound(0, hinting, 3);
    if (edging >= 0) m_skiaFontEdging = qBound(0, edging, 2);
    invalidateLineCache();
    emit renderingChanged();
}

void ConsoleBackend::setStrictFontFallback(bool enabled) {
    if (m_strictFontFallback == enabled) return;
    m_strictFontFallback = enabled;
    invalidateLineCache();
    emit renderingChanged();
}

void ConsoleBackend::setDefaultFontName(const QString& name) {
    if (m_commandSink) {
        m_commandSink([name](ConsoleBackend& target) { target.setDefaultFontName(name); });
        return;
    }
    if (m_layout.fontName() == name) return;
    m_layout.setFontName(name);
    relayoutHistory();
}

void ConsoleBackend::setFontSize(int px) {
    if (m_commandSink) { m_commandSink([px](ConsoleBackend& t) { t.setFontSize(px); }); return; }
    // 字号决定「区块长」像素（columnWidthPx = 字号/2），区块宽被烘焙进按行缓存
    // —— 变了就整表作废，否则改字号后画面（尤其图片尺寸档位）不更新。
    if (px > 0 && px != m_layout.fontSize()) {
        m_layout.setFontSize(px);
        relayoutHistory();
    }
}

// 逻辑网格列/行数：脚本看到的列数（居中、换行都以它为准）。
// 只来自 emuera.config 推导（EraEngine::syncConsoleGrid），装载后固定；
// 窗口缩放是 QML 舞台的等比 transform，不影响行数。
void ConsoleBackend::setGridColumns(int columns) {
    if (m_commandSink) { m_commandSink([columns](ConsoleBackend& t) { t.setGridColumns(columns); }); return; }
    if (columns <= 0 || columns == m_layout.gridColumns()) return;
    m_layout.setGridColumns(columns);
    emit gridChanged();
    relayoutHistory();
}

void ConsoleBackend::setStageInputRowReserved(bool reserved) {
    if (m_commandSink) { m_commandSink([reserved](ConsoleBackend& t) { t.setStageInputRowReserved(reserved); }); return; }
    if (m_stageInputRowReserved == reserved) return;
    m_stageInputRowReserved = reserved;
    emit gridChanged();
    requestRefresh(true);
}

void ConsoleBackend::setStageCanvasRows(int rows) {
    if (m_commandSink) { m_commandSink([rows](ConsoleBackend& t) { t.setStageCanvasRows(rows); }); return; }
    if (rows <= 0 || rows == m_stageCanvasRows) return;
    m_stageCanvasRows = rows;
    emit gridChanged();
    requestRefresh(true);
}

void ConsoleBackend::setGridRows(int rows) {
    if (m_commandSink) { m_commandSink([rows](ConsoleBackend& t) { t.setGridRows(rows); }); return; }
    if (rows <= 0 || rows == m_layout.gridRows()) return;
    m_layout.setGridRows(rows);
    emit gridChanged();
    // 可见行数由 QML 视口决定（ListView 虚拟化），这里只更新布局
    invalidateLineCache();
    if (!framePacingAttached() && rowCount() > 0) emit dataChanged(index(0), index(rowCount() - 1));
}

void ConsoleBackend::setLineHeight(int px) {
    if (m_commandSink) { m_commandSink([px](ConsoleBackend& t) { t.setLineHeight(px); }); return; }
    if (px <= 0 || px == m_lineHeight) return;
    m_lineHeight = px;
    m_layout.setLineHeight(px);     // 区块「高」也按行高算
    relayoutHistory();             // 行高也限制实际用于测量和绘制的字号
}

void ConsoleBackend::setMaxLog(int lines) {
    if (m_commandSink) { m_commandSink([lines](ConsoleBackend& t) { t.setMaxLog(lines); }); return; }
    const int cap = lines > 0 ? lines : 1;
    if (m_buffer.capacity() == cap) return;
    const int removing = ConsoleBuffer::trimAmount(m_buffer.count(), cap);
    if (removing > 0) {
        if (!framePacingAttached()) beginRemoveRows({}, 0, removing - 1);
        m_buffer.setCapacity(cap);
        m_imageLayerTrimmedRows += removing;
        if (!framePacingAttached()) endRemoveRows();
        trimPublishedHead(removing);
        m_removedRows += removing;
        notifyBufferCountChanged();
        pruneHeadCacheIfNeeded();
    } else {
        m_buffer.setCapacity(cap);
    }
}

// ---------------------------------------------------------------------------
// 输入桥接
// ---------------------------------------------------------------------------

void ConsoleBackend::setRedraw(qint64 mode) {
    if (m_commandSink) { m_commandSink([mode](ConsoleBackend& t) { t.setRedraw(mode); }); return; }
    const bool wasAutoRedraw = m_autoRedraw;
    m_autoRedraw = (mode & 1) != 0;
    if ((mode & 2) != 0)
        requestRefresh(true);
    else if (!wasAutoRedraw && m_autoRedraw
             && (m_documentDirtyFrom != std::numeric_limits<int>::max()
                 || GraphicsStore::hasDirtySprites()))
        scheduleFrame();
}

void ConsoleBackend::updateStageModels(bool force) {
    // REDRAW 0 只保留当前舞台前帧；源模型仍遵守正常的 Qt 通知契约。
    if (!force && !m_autoRedraw) return;
    if (!force && m_documentDirtyFrom == std::numeric_limits<int>::max()) {
        publishSpriteChanges();
        return;
    }
    const int total = bufferedRowCount();
    const int visibleRows = m_stageInputRowReserved ? stageRows() : m_layout.gridRows();
    // 舞台快照 = **正文最后 visibleRows 行**（C# OnPaint：`pointY` 从
    // MainPicBox.Height - LineHeight 起往上退，最后一行永远贴画布底）。
    // 不摘行：C# 的 richTextBox1 在画布**下面**（MainPicBox.Height 已经不含它），
    // 正文最后一行就画在画布最底那一行；把它移出舞台会让整屏逐行差一行，
    // 画面最底那一行（分栏边框、菜单底边）也随之消失。
    int start = qMax(0, total - visibleRows);
    // 跨行图只把「锚定行」留在快照里，图片本身可以画到视口里。
    const int viewportStart = start;
    // 越界区块索引只看「有跨行图 / div 像素层」的行索引（newline() 提交时维护）。
    // 此前每次 flush 都扫 0..viewportStart 的**全部**历史行 —— backlog 上限 5000
    // 行（eraMegaten 配置到 50000），存/读档画面每行 flushOut 一次，一次画档 =
    // 40+ 次全量扫描。现在只扫这批行。
    //
    // 条件与 C# ConsoleEscapedParts.GetPartsInRange 一致：区块的**绘制范围**
    // （跨行图的 rows、div 的 rect.y/height）与视口相交，就把它所在的显示行
    // 留在快照里。div 的 ypos/height 是相对锚定行的像素值，锚定行滚出视口后
    // 它自己仍可能画在视口内 —— FL3.8 拠点地图（5×5 的 ypos 排到 300 多像素）
    // 正是如此：只索引图片时，地图所在的显示行一离开舞台快照就整层消失
    //（看起来像「地图被放进历史」）。
    const quint64 firstSerial = m_buffer.firstSerial();
    const quint64 lastSerial = m_buffer.lastSerial();
    m_overhangSerials.erase(m_overhangSerials.begin(), m_overhangSerials.lower_bound(firstSerial));
    m_overhangSerials.erase(m_overhangSerials.upper_bound(lastSerial), m_overhangSerials.end());
    // maxSpanReach bounds both positive and negative pixel overhang. Skip old
    // anchors which cannot reach this frame; keep their metadata for history.
    const quint64 earliest = firstSerial + quint64(qMax(0, viewportStart - maxSpanReach()));
    for (auto it = m_overhangSerials.lower_bound(earliest); it != m_overhangSerials.end();) {
        const quint64 serial = *it;
        // 惰性剪枝：头部裁剪/CLEARLINE 产生的死 serial（区间外，
        // 或 serial 对应的行已不在该下标上）就地清除。
        if (serial < firstSerial || serial > lastSerial) {
            it = m_overhangSerials.erase(it);
            continue;
        }
        const int row = int(serial - firstSerial);
        if (row >= viewportStart) { ++it; continue; }
        if (m_buffer.at(row).serial != serial) { ++it; continue; }   // 下标与 serial 不对齐留下的洞
        const auto line = displayLine(row);
        bool overlaps = false;
        for (const auto& segment : line.segments) {
            for (const auto& part : segment.spans) {
                int topRow = 0, bottomRow = 0;
                spanRowExtent(part, m_lineHeight, topRow, bottomRow);
                // 行的绝对行号区间 = [row + topRow, row + bottomRow]
                if (row + bottomRow >= viewportStart && row + topRow < total) {
                    overlaps = true;
                    break;
                }
            }
            if (overlaps) break;
        }
        if (overlaps) start = qMin(start, row);
        ++it;
    }
    const bool visible = m_stageMode && start < total;
    QVector<QHash<int, QVariant>> rows;
    QVariantList imageBlocks;
    QVariantList backImageBlocks;
    QVector<QHash<int, QVariant>> documentRows;
    const int documentTotal = (m_stageMode || framePacingAttached() || m_publicationSink) ? total : 0;
    const int dirtyFrom = qMin(qMin(m_documentDirtyFrom, m_documentSnapshot.rowCount()), documentTotal);
    const bool documentChanged = dirtyFrom < documentTotal
                                 || m_documentSnapshot.rowCount() != documentTotal;
    bool imagesChanged = false;
    // Replace only the dirty suffix of the row/image indexes. Head trims and
    // metric changes set dirtyFrom=0; ordinary append touches only new rows.
    if (documentChanged) {
        auto it = m_publishedImages.lowerBound(dirtyFrom);
        imagesChanged = it != m_publishedImages.end();
        while (it != m_publishedImages.end()) it = m_publishedImages.erase(it);
        if (dirtyFrom == 0) m_imageReach = 1;
        m_publishedLineHeight = qMax(1, m_lineHeight);
        documentRows.reserve(documentTotal - dirtyFrom);
        for (int row = dirtyFrom; row < documentTotal; ++row) {
            ++m_documentRowBuilds;
            const QVariantList blocks = lineBlocks(row);
            QHash<int, QVariant> item;
            item.insert(BlocksRole, blocks);
            item.insert(LineIndexRole, row);
            item.insert(SpanRowsRole, lineSpanRows(displayLine(row)));
            const QColor background = displayLine(row).textBackground;
            item.insert(TextBackgroundRole, background.isValid()
                ? background.name(QColor::HexArgb) : QString());
            documentRows.append(item);
            PublishedImages images;
            for (const QVariant& value : blocks) {
                QVariantMap image = value.toMap();
                if (image.value(QStringLiteral("spanKind")).toInt() != ImageSpan)
                    continue;
                image.insert(QStringLiteral("sourceRow"), row);
                const double top = image.value(QStringLiteral("pxTop")).toDouble();
                const double height = image.value(QStringLiteral("pxHeight")).toDouble();
                m_imageReach = qMax(m_imageReach, int(std::ceil(
                    (std::abs(top) + height) / m_publishedLineHeight)) + 1);
                if (image.value(QStringLiteral("behindText")).toBool()) images.back.append(image);
                else images.front.append(image);
            }
            if (!images.front.isEmpty() || !images.back.isEmpty()) {
                m_publishedImages.insert(row, images);
                imagesChanged = true;
            }
        }
        m_documentSnapshot.setTail(dirtyFrom, documentTotal, documentRows, m_documentResetPending);
        if (m_publicationSink) {
            m_changedRanges.push_back({m_rangeVersion + 1, m_documentEpoch,
                dirtyFrom < m_buffer.count() ? m_buffer.at(dirtyFrom).serial : m_buffer.issuedSerial() + 1});
            // Compact only the oldest unacknowledged descriptors. This keeps
            // memory bounded even for a long, continuously edited tail line.
            if (m_changedRanges.size() > 64) {
                const auto old = m_changedRanges.front();
                m_changedRanges.pop_front();
                auto& next = m_changedRanges.front();
                if (old.epoch == next.epoch)
                    next.firstSerial = qMin(next.firstSerial, old.firstSerial);
            }
        }
    }
    // The tail stage snapshot remains small; full history lives in the
    // incrementally published document and its ordered image index.
    if (visible) {
        rows.reserve(total - start);
        for (int row = start; row < total; ++row) {
            QHash<int, QVariant> item;
            for (int role = BlocksRole; role <= TextBackgroundRole; ++role)
                item.insert(role, m_documentSnapshot.data(m_documentSnapshot.index(row), role));
            rows.append(item);
        }
        for (auto it = m_publishedImages.lowerBound(start); it != m_publishedImages.end(); ++it) {
            imageBlocks.append(it->front);
            backImageBlocks.append(it->back);
        }
    }
    const bool boundaryChanged = m_stageStart != start || m_stageVisible != visible;
    imagesChanged = imagesChanged || m_stageImageBlocks != imageBlocks
                                 || m_stageBackImageBlocks != backImageBlocks;
    m_stageImageBlocks = imageBlocks;
    m_stageBackImageBlocks = backImageBlocks;
    m_stageSnapshot.setRows(rows);
    m_documentDirtyFrom = std::numeric_limits<int>::max();
    m_documentResetPending = false;
    m_stageStart = start;
    m_stageVisible = visible;
    // 仅在过滤边界变化时更新历史代理和定位；普通行 dataChanged 不重置舞台位置。
    m_historyModel.setStage(start, visible);
    if (boundaryChanged)
        emit stageChanged();
    if (imagesChanged)
        emit stageImageBlocksChanged();
    publishSpriteChanges();
}

void ConsoleBackend::publishSpriteChanges() {
    // 模型刷新完成 -> 把这一轮累计的精灵像素变更一次性推给 QML（缓冲区）。
    if (!GraphicsStore::hasDirtySprites()) return;
    const QStringList changedSprites = GraphicsStore::takeDirtySpriteNames();
    for (const auto& sprite : changedSprites) {
        if (ResourceImageProvider::refreshPinnedImage(sprite) && m_publicationSink)
            m_publicationSprites.insert(sprite);
    }
    if (!changedSprites.isEmpty())
        emit spriteImagesChanged(changedSprites);
}

QVariantList ConsoleBackend::documentImages(bool behind) const {
    QVariantList result;
    for (const auto& images : m_publishedImages)
        result.append(behind ? images.back : images.front);
    return result;
}

QVariantList ConsoleBackend::imageBlocksInRange(double first, double last, bool behind) const {
    QVariantList result;
    const int low = qMax(0, int(std::floor(first)) - m_imageReach);
    const int high = int(std::ceil(last)) + m_imageReach;
    for (auto it = m_publishedImages.lowerBound(low);
         it != m_publishedImages.end() && it.key() <= high; ++it) {
        const auto& images = behind ? it->back : it->front;
        for (const auto& value : images) {
            const QVariantMap image = value.toMap();
            const double top = it.key() + image.value(QStringLiteral("pxTop")).toDouble()
                                         / m_publishedLineHeight;
            const double bottom = top + image.value(QStringLiteral("pxHeight")).toDouble()
                                        / m_publishedLineHeight;
            if (bottom >= first && top <= last) result.append(value);
        }
    }
    return result;
}

bool ConsoleBackend::anyKeyInput() const {
    return m_waitingInput && inputExpectsAnyKey(m_inputToken);
}

bool ConsoleBackend::stringInput() const {
    return m_waitingInput && inputExpectsString(m_inputToken);
}

bool ConsoleBackend::oneInput() const {
    return hasQueuedInput() && m_inputToken.has(InstructionSuffix::OneInput);
}

bool ConsoleBackend::primitiveInput() const {
    return hasQueuedInput() && isInputKind(m_inputToken, InputKind::MouseKey);
}

bool ConsoleBackend::acceptsTextboxInput() const {
    return hasQueuedInput() && !primitiveInput();
}

void ConsoleBackend::setPresentationWindow(QQuickWindow* window) {
    if (m_presentationWindow == window) return;
    disconnect(m_frameConnection);
    disconnect(m_windowDestroyedConnection);
    m_publicationWake.stop();
    m_refreshQueued = false;
    m_lastPublication.invalidate();
    const bool changesModelSource = !m_publicationConsumer
        && (window == nullptr) != (m_presentationWindow == nullptr);
    if (changesModelSource) beginResetModel();
    m_presentationWindow = window;
    if (changesModelSource) endResetModel();
    if (window) {
        // Qt emits afterAnimating on the GUI thread before scene graph sync.
        m_frameConnection = connect(window, &QQuickWindow::afterAnimating, this, &ConsoleBackend::tick);
        m_windowDestroyedConnection = connect(window, &QObject::destroyed, this,
                                              [this] { setPresentationWindow(nullptr); });
    } else {
        const auto generation = m_presentationGeneration;
        if (m_presentationNeedsPublication) flush();
        notifyFramePresented(generation);
    }
    emit framePacingAttachedChanged();
    requestRefresh(m_autoRedraw);
}

void ConsoleBackend::notifyFramePresented(quint64 generation) {
    if (!m_presentationPending || m_presentationNeedsPublication
        || (generation != 0 && generation != m_presentationGeneration))
        return;
    m_presentationPending = false;
    m_presentationFallback.stop();
    const auto timedWait = std::exchange(m_presentationTimedWait, 0);
    if (m_ackStartedNs > 0) {
        const auto now = std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        m_ackTiming.observe(now - m_ackStartedNs);
        m_ackStartedNs = 0;
    }
    emit framePresented();
    if (timedWait) emit timedInputPresented(timedWait);
}

// 输入类型 ↔ 按钮类型的裁决（**唯一事实**，clickAt / QML clickable 都读它）。
// 对齐 C# EmueraConsole：
//   SelectedString（:319-337）接受**任意**按钮 —— 整数按钮返回其 Input.ToString()；
//   SelectedInteger（:1700-1706）才拒绝字符串按钮。
// 所以：字符串输入**不**拒绝整数按钮（此前写反了，BINPUTS 那一屏的 [取消] 点不动）。
bool ConsoleBackend::buttonValueAccepted(bool isIntegerButton) const {
    return m_waitingInput && !m_inputSubmitted && canQueueButton(isIntegerButton);
}

bool ConsoleBackend::canQueueButton(bool isInteger) const {
    if ((!m_waitingInput || m_inputSubmitted) && !repeatableInput()) return false;
    const auto token = m_inputToken;
    if (isInputKind(token, InputKind::MouseKey)) return false;
    return isInteger || isInputKind(token, InputKind::Any) || inputExpectsString(token);
}

// D-Bus 调试探针：一次看清世代两个计数器与两个粘滞标志。
// 「点不动」= 区块的 generation 与 last 不等；这里能立刻回答是谁跑偏了。
QString ConsoleBackend::generationDebug() const {
    return QStringLiteral(
               "lastGeneration=%1\nnewGeneration=%2\nlastButtonIsInput=%3\n"
               "updatedGeneration=%4\nlastInputLine=%5\n"
               "waitingInput=%6 inputSubmitted=%7 inputKind=%8\nlastValueInputLine=%9")
        .arg(m_lastGeneration)
        .arg(m_newGeneration)
        .arg(m_lastButtonIsInput ? 1 : 0)
        .arg(m_updatedGeneration ? 1 : 0)
        .arg(m_inputLine)
        .arg(m_waitingInput ? 1 : 0)
        .arg(m_inputSubmitted ? 1 : 0)
        .arg(m_inputKind)
        .arg(m_lastValueInputLine);
}

// C# EmueraConsole.newGeneration()（:538）的移植。两个细节决定了 ASK_YN 这类
// 「提交非法值后原地重等 INPUT」的画面：
//   * 上一轮没有新建按钮、且还停在同一个输入行 -> 世代不动（按钮继续可点）；
//   * 上一轮新建了按钮（批内 last == new）-> new++，让下一次打印的按钮换世代，
//     但本轮刚打印的按钮仍等于 last，保持可点。
// 旧实现只有一个计数器并在每次提交时自增，于是「点错一次 -> 整屏按钮全死」。
void ConsoleBackend::advanceGenerationForInput(const QString& lineKey) {
    // C# newGeneration() 的首行闸门：不要求取值的等待直接返回。
    // ★ 少了这道闸，一次 WAIT/ANYKEY 就会被当成「整数等待」把
    //   m_lastButtonIsInput 置真；紧随其后的 INPUTS（同一句原地重等，
    //   lineChanged == false）于是走 `m_lastGeneration = m_newGeneration`，
    //   把屏幕上那一批**脚本没有重新打印**的菜单按钮整片判成过期。
    //   QML 的 clickable 读的是同一个判据（blockData.generation ==
    //   backend.clickableGeneration），于是每个按钮的 MouseArea 全部
    //   enabled=false / currentButtons=NoButton —— 界面真的「点不动」，
    //   而且不会自行恢复（FL3.8 的常驻命令菜单正是这种情况）。
    const InputGenerationKind generationKind = inputGenerationKind(m_inputToken);
    if (generationKind == InputGenerationKind::NoValue) return;
    const bool lineChanged = lineKey.isEmpty() || lineKey != m_lastValueInputLine;
    m_lastValueInputLine = lineKey;

    // The runner already found usable buttons in this generation for BINPUT(S).
    // Keep that generation active, even across a change of input line or type.
    if (isInputKind(m_inputToken, InputKind::Button)) {
        m_updatedGeneration = false;
        if (m_lastGeneration == m_newGeneration) ++m_newGeneration;
        m_lastButtonIsInput = generationKind == InputGenerationKind::Integer;
        return;
    }

    if (!m_updatedGeneration && lineChanged) {
        // ボタン無しで次の入力に来たなら強制で世代更新
        if (m_lastGeneration != m_newGeneration) {
            m_lastGeneration = m_newGeneration;
            emit clickableGenerationChanged();
        }
    } else {
        m_updatedGeneration = false;
    }

    // 对齐 C#：AnyValue 与字符串输入共享字符串世代分支；
    // PrimitiveMouseKey 更新输入行，但不走整数或字符串分支。
    if (generationKind == InputGenerationKind::MouseKey) return;
    if (generationKind == InputGenerationKind::String) {
        if (m_lastGeneration == m_newGeneration)
            ++m_newGeneration;
        else if (m_lastButtonIsInput) {
            m_lastGeneration = m_newGeneration;
            emit clickableGenerationChanged();
        }
        m_lastButtonIsInput = false;
    } else {
        if (m_lastGeneration == m_newGeneration)
            ++m_newGeneration;
        else if (!m_lastButtonIsInput) {
            m_lastGeneration = m_newGeneration;
            emit clickableGenerationChanged();
        }
        m_lastButtonIsInput = true;
    }
}

void ConsoleBackend::notifyInputRequested(const QString& kind, const QVariant& defaultValue,
                                          bool mouseInput, const QString& lineKey,
                                          bool noFocus, bool timed) {
    // Compatibility for hosts supplying a name instead of an IR token.
    auto token = AstBuilder::tokenizeInstruction(kind.toUpper());
    if (kind.compare(QLatin1String("ANYKEY"), Qt::CaseInsensitive) == 0)
        token = InstructionToken::keyWait();
    else if (kind.contains(QLatin1String("ARGS"), Qt::CaseInsensitive))
        token = InstructionToken::input(InputKind::Normal, true);
    notifyInputRequested(token, kind, defaultValue, mouseInput, lineKey, noFocus, timed);
}

void ConsoleBackend::notifyInputRequested(InstructionToken token, const QString& kind,
                                          const QVariant& defaultValue, bool mouseInput,
                                          const QString& lineKey, bool noFocus, bool timed, quint64 timedWait) {
    if (m_sequenceSkipping) {
        m_sequenceSkipping = false;
        emit sequenceSkipChanged(false);
    }
    const auto request = ++m_inputRequest;
    if (lineKey.isEmpty() || lineKey != m_inputLine || token != m_inputToken
        || timed != m_timedInput || mouseInput != m_mouseInput) {
        ++m_inputSeries;
        m_queuedInput.clear();
    }
    m_inputLine = lineKey;
    m_inputSeriesKind = kind;
    // C# MainWindow.cs:215-217 assigns SETTEXTBOX immediately; WaitInput
    // never consumes text. endTimer (:874-885) bypasses updateInputs, so both
    // script text and user edits survive a timeout. Clear only at submission.
    m_inputKind = kind;
    m_inputToken = token;
    m_inputNoFocus = noFocus;
    m_timedInput = timed;
    m_timedWait = timedWait;
    m_mouseInput = mouseInput;
    m_inputDefault = defaultValue;
    m_waitingInput = true;
    m_inputSubmitted = false;
    m_submittedText.clear();
    m_hasModifierState = false;
    m_modifierState = 0;
    // C# RunEmueraProgram: PrintFlush(false), then newGeneration().
    // Close the nonempty print buffer for every wait, including WAIT and
    // INPUTMOUSEKEY, so resumed output cannot append to the previous batch.
    // Empty waits must not introduce an extra display line.
    if (!currentLineEmpty()) newline();
    // C# newGeneration()：脚本挂到输入等待时决定世代推进。必须在 waitingInput
    // 置真之后、发布这一帧之前完成，QML 才不会先按旧可点击世代画一帧。
    advanceGenerationForInput(lineKey);
    // The UI snapshot is published after this script turn. REDRAW 0 still
    // needs one forced frame for the input prompt.
    if (!framePacingAttached()) requestRefresh(!m_autoRedraw);
    emit inputRequested(kind);
    emit waitingInputChanged();
    if (framePacingAttached()) {
        ++m_presentationGeneration;
        m_presentationPending = true;
        m_presentationTimedWait = timedWait;
        m_presentationNeedsPublication = true;
        m_presentationFallback.start();
        requestRefresh(!m_autoRedraw);
    }
    scheduleInputDrain();
    if (m_pendingSequenceInput || !m_sequenceInput.isEmpty()) {
        // Wait publication may still be inside the script/system pump.
        QTimer::singleShot(0, this, [this, request] { submitSequenceInput(request); });
    }
}

void ConsoleBackend::setAnimeTimer(int milliseconds) {
    if (milliseconds <= 0) m_animeTimer.stop();
    else m_animeTimer.start(qMax(10, milliseconds));
}

void ConsoleBackend::queueSequenceInput(const QString& text) {
    // Skia queues raw input and applies the macro flag when the next wait consumes it.
    m_pendingSequenceInput = text;
    m_sequenceInput.clear();
}

void ConsoleBackend::submitTextboxText(const QString& text) {
    if (m_commandSink) { m_commandSink([text](ConsoleBackend& t) { t.submitTextboxText(text); }); return; }
    if (!m_waitingInput || m_inputSubmitted || isInputKind(m_inputToken, InputKind::MouseKey)) return;
    queueSequenceInput(text);
    submitSequenceInput(m_inputRequest);
}

void ConsoleBackend::clearSequenceInput() {
    m_pendingSequenceInput.reset();
    m_sequenceInput.clear();
    if (!m_sequenceSkipping) return;
    m_sequenceSkipping = false;
    emit sequenceSkipChanged(false);
}

void ConsoleBackend::submitSequenceInput(quint64 request) {
    if (!m_waitingInput || m_inputSubmitted || request != m_inputRequest
        || isInputKind(m_inputToken, InputKind::MouseKey)) return;
    if (m_pendingSequenceInput) {
        m_sequenceInputParsesMacros = m_inputMacroEnabled;
        QString text = std::move(*m_pendingSequenceInput);
        m_pendingSequenceInput.reset();
        if (!m_sequenceInputParsesMacros) {
            m_sequenceInput.append(std::move(text));
        } else {
            static const QRegularExpression breaks(QStringLiteral(R"(\\n|\r\n|\r|\n)"));
            QString expanded;
            qsizetype pos = 0;
            if (text.contains(QLatin1Char('(')) && expandInputMacro(text, pos, expanded))
                text = std::move(expanded);
            m_sequenceInput = text.split(breaks);
        }
    }
    const bool anyKey = inputExpectsAnyKey(m_inputToken);
    const bool stringValue = inputExpectsString(m_inputToken);
    const QString skipMarker = QStringLiteral("\\e");
    while (!m_sequenceInput.isEmpty()) {
        QString text = m_sequenceInput.takeFirst();
        if (m_sequenceInputParsesMacros && text.contains(skipMarker)) {
            text.remove(skipMarker);
            m_sequenceSkipping = true;
            emit sequenceSkipChanged(true);
        }
        if (anyKey) submitAnyKey();
        else if (stringValue) submitStringText(text, m_sequenceInputParsesMacros);
        else if (isInputKind(m_inputToken, InputKind::Any)) {
            bool integer = false;
            text.toLongLong(&integer);
            if (integer) submitIntegerText(text, m_sequenceInputParsesMacros);
            else submitStringText(text, m_sequenceInputParsesMacros);
        } else submitIntegerText(text, m_sequenceInputParsesMacros);

        if (request != m_inputRequest || !m_waitingInput || m_inputSubmitted) return;
        // Rejected text leaves this same request open for the next segment.
        if (m_sequenceSkipping) {
            m_sequenceSkipping = false;
            emit sequenceSkipChanged(false);
        }
    }
}

void ConsoleBackend::notifyInputDone() {
    if (!m_waitingInput) return;
    sealSpan();
    ++m_generation;
    emit generationChanged();
    m_inputKind.clear();
    // Keep the token available for type-ahead between waits in this timed series.
    m_inputNoFocus = false;
    m_inputDefault = QVariant();
    m_waitingInput = false;
    emit waitingInputChanged();
}

// 提交收尾 = C# doInputToEmueraProgram 的最后两步，顺序相同：
// 写输入（调用方 resume 里做）→ 正文定型（PrintFlush）→ 继续执行。
//
// 回显行在 notifyInputDone() **之前**定型：C# 的 newGeneration() 在
// callEmueraProgram 末尾（DoScript 之后）才执行。可点击世代已与画面版本
// （m_generation）分离，这里不再靠 ++m_generation 作废按钮 —— 是否作废由
// advanceGenerationForInput() 按「是否新建过按钮 / 是否换了输入行」决定。
void ConsoleBackend::notifyInputCommitted(const QString& acceptedText, bool clearTextbox) {
    if (!m_waitingInput) return;
    // Direct engine submissions also clear before resume; backend submissions
    // have already cleared before their reentrant delivery signal.
    if (clearTextbox && !m_inputSubmitted) clearTextboxForSubmission();
    if (inputAccountingLineNeeded())
        sealInputAccountingLine(m_inputSubmitted ? m_submittedText : acceptedText);
    notifyInputDone();
}

// Private UI/Game/EmueraConsole.cs:1087-1089 (original GameView :733):
// Print(str); inputed = true; PrintFlush(false). MainWindow clears the textbox
// separately; the accepted text remains in history, before resumed script output.
void ConsoleBackend::sealInputAccountingLine(const QString& text) {
    // The echo belongs to the document and consumes one logical line. Keep it
    // a plain span: button-looking user input must not create script buttons.
    if (!text.isEmpty()) {
        ensureLineOpen();
        flushPendingToSegments(m_sealed);
        noteButtonsIn(m_sealed);
        m_pendingParts.clear();
        ConsoleSegment segment;
        ConsoleSpan span;
        span.text = text;
        span.raw = text;
        span.style = m_style;
        span.inputEcho = true;
        segment.spans.append(span);
        segment.generation = m_generation;
        m_sealed.append(segment);
        markDirty();
    }
    newline();
}

// C# doInputToEmueraProgram 只在 state == WaitInput 且 InputType 为
// IntValue/StrValue 时拿到非 null 的 str（WAIT/ANYKEY 系走
// callEmueraProgram("")、INPUTMOUSEKEY 走 callEmueraProgram(null)）；
// 那两条路 C# 结尾的 PrintFlush(false) 在缓冲为空时是空操作，不产出行。
bool ConsoleBackend::inputAccountingLineNeeded() const {
    if (!m_waitingInput) return false;
    if (inputExpectsAnyKey(m_inputToken)) return false;
    return !isInputKind(m_inputToken, InputKind::MouseKey);
}

// ---------------------------------------------------------------------------
// EE 文本框（GETTEXTBOX / SETTEXTBOX）
// ---------------------------------------------------------------------------

// SETTEXTBOX <字符串>：整体替换输入栏内容（C# MainWindow.ChangeTextBox：
// `richTextBox1.Text = str`），并通知 QML 输入栏同步显示。
void ConsoleBackend::updateTextboxText(const QString& text) {
    const auto stamp = std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    m_textboxText = text;
    m_textboxRevisionNs = stamp;
    if (m_commandSink) m_commandSink([text, stamp](ConsoleBackend& target) {
        if (target.m_textboxRevisionNs > stamp) return;
        target.m_textboxText = text;
        target.m_textboxRevisionNs = stamp;
    });
}

void ConsoleBackend::setTextboxText(const QString& text) {
    if (m_commandSink) { m_commandSink([text](ConsoleBackend& t) { t.setTextboxText(text); }); return; }
    const bool changed = m_textboxText != text;
    updateTextboxText(text);
    if (changed) emit textboxTextChanged(text);
    if (m_publicationSink) requestRefresh();
}

// Geometry is in logical CLIENTWIDTH/CLIENTHEIGHT pixels, never window pixels.
void ConsoleBackend::setTextboxViewport(int width, int height, int textboxHeight) {
    if (m_commandSink) { m_commandSink([width, height, textboxHeight](ConsoleBackend& t) { t.setTextboxViewport(width, height, textboxHeight); });  }
    if (width > 0 && width != m_layout.stageWidthPx()) {
        m_layout.setStageWidthPx(width);
        relayoutHistory();
    }
    m_clientSize = QSize(qMax(1, width), qMax(1, height));
    m_defaultTextboxRect = QRect(0, height, width, qMax(1, textboxHeight));
    if (!m_textboxOverride) {
        m_pendingTextboxRect = m_defaultTextboxRect;
        if (m_textboxRect != m_defaultTextboxRect) {
            m_textboxRect = m_defaultTextboxRect;
            emit textboxRectChanged();
        }
    }
}

void ConsoleBackend::moveTextbox(int x, int y, int width) {
    const int w = m_clientSize.width();
    const int h = m_clientSize.height();
    const int boxHeight = qMax(1, m_textboxRect.height());
    const int left = qMax(0, qMin(x, w - 50));
    const int top = qMax(0, int(qMin<qint64>(qMax<qint64>(qint64(h) - y - boxHeight, 0), h - boxHeight)));
    m_pendingTextboxRect = QRect(left, top, qMax(50, qMin(width, w - left)), boxHeight);
    m_textboxOverride = true;
    if (m_atDisplayEnd && m_textboxRect != m_pendingTextboxRect) {
        m_textboxRect = m_pendingTextboxRect;
        emit textboxRectChanged();
    }
}

void ConsoleBackend::resumeTextbox() {
    m_textboxOverride = false;
    m_pendingTextboxRect = m_defaultTextboxRect;
    if (m_textboxRect != m_defaultTextboxRect) {
        m_textboxRect = m_defaultTextboxRect;
        emit textboxRectChanged();
    }
}

void ConsoleBackend::setAtDisplayEnd(bool atEnd) {
    if (m_commandSink) { m_commandSink([atEnd](ConsoleBackend& t) { t.setAtDisplayEnd(atEnd); });  }
    if (m_atDisplayEnd == atEnd) return;
    m_atDisplayEnd = atEnd;
    if (atEnd && m_textboxRect != m_pendingTextboxRect) {
        m_textboxRect = m_pendingTextboxRect;
        emit textboxRectChanged();
    }
    emit atDisplayEndChanged();
}

void ConsoleBackend::setPointerViewport(double firstRow) {
    if (m_commandSink) { m_commandSink([firstRow](ConsoleBackend& t) { t.setPointerViewport(firstRow); });  }
    m_pointerFirstRow = firstRow;
    m_pointerViewportAttached = true;
}

void ConsoleBackend::updateViewportPointer(double x, double y) {
    if (m_commandSink) { m_commandSink([x, y](ConsoleBackend& t) { t.updateViewportPointer(x, y); });  }
    // Outside the client rectangle C# retains PointingSring.
    if (x < 0 || y < 0 || x >= m_clientSize.width() || y >= m_clientSize.height()) return;
    const double first = m_pointerViewportAttached ? m_pointerFirstRow
        : bufferedRowCount() - double(m_clientSize.height()) / qMax(1, m_lineHeight);
    updatePointer(first + y / qMax(1, m_lineHeight), x / m_layout.columnWidthPx());
}

void ConsoleBackend::updatePointer(double row, double col) {
    if (m_commandSink) { m_commandSink([row, col](ConsoleBackend& t) { t.updatePointer(row, col); });  }
    // Hit the same published blocks (lineIndex/segmentIndex) used by clickAt.
    // Scanning the overhang range includes images anchored above/below this row.
    m_pointingButton.clear();
    const double x = col * m_layout.columnWidthPx();
    const double y = row * m_lineHeight;
    const int reach = qMax(1, maxSpanReach());
    const int first = qMax(0, int(std::floor(row)) - reach);
    const int last = qMin(bufferedRowCount() - 1, int(std::floor(row)) + reach);
    int bestDepth = std::numeric_limits<int>::max();
    for (int r = first; r <= last; ++r) {
        for (const QVariant& value : lineBlocks(r)) {
            const QVariantMap block = value.toMap();
            const double left = block.value("pxLeft").toDouble();
            const double top = r * m_lineHeight + block.value("pxTop").toDouble();
            const int kind = block.value(QStringLiteral("spanKind")).toInt();
            const bool image = kind == ImageSpan;
            const bool box = kind == BoxSpan;
            // Box layout occupies one grid cell but paints the div background
            // or border rectangle. Match ConsoleBlock's naturalLayoutWidth/Height
            // before applying the same clip limits, in pixels.
            double width = block.value(box ? "boxW" : image ? "pxWidth" : "width").toDouble();
            double height = block.value(box ? "boxH" : image ? "pxHeight" : "height").toDouble();
            if (block.value("clipWidth").toInt() >= 0) width = qMin(width, block.value("clipWidth").toDouble());
            if (block.value("clipHeight").toInt() >= 0) height = qMin(height, block.value("clipHeight").toDouble());
            const int depth = block.value("divDepth").toInt();
            if (x < left || x >= left + width || y < top || y >= top + height || depth > bestDepth) continue;
            bestDepth = depth;
            m_pointingButton = block.value("isButton").toBool() ? block.value("btnValue").toString() : QString();
        }
    }
}

// REUSELASTLINE（C# PrintTemporaryLine -> PrintSingleLine(str, temporary=true)）：
// 先定型未定型缓冲（PrintFlush），再把文本作为一条「一時行」加入。
// 空文本不产生任何输出（C# IsNullOrEmpty 早退）。
void ConsoleBackend::notifyReuseLastLine(const QString& text) {
    printSingleLine(text, /*defaultColor=*/false, /*temporary=*/true);
}

// ---------------------------------------------------------------------------
// 窗口 / 滚动
// ---------------------------------------------------------------------------

ConsoleDisplayLine ConsoleBackend::displayLine(int index) const {
    if (index < m_buffer.count()) return m_buffer.at(index);
    if (m_publicationConsumer && m_publishedTail) return *m_publishedTail;
    ConsoleDisplayLine pending = buildLine();
    m_layout.placeLine(pending, index);
    return pending;
}

// ---------------------------------------------------------------------------
// 按行摊平 + 模型数据
// ---------------------------------------------------------------------------

// 整表作废（布局度量变化：字号/行高/网格）。区块的 width/height/offsetRows
// 是按当前字号与行高**烘焙**进缓存值的 —— 度量一变，旧缓存全部失效，
// 否则「画像サイズ 拡大/縮小」之类改字号后画面不更新。
void ConsoleBackend::invalidateLineCache() {
    m_lineCache.clear();
    markRowsDirty(0);
    m_cacheFirstSerial = 0;
}

// 头部裁剪后，死行（serial < 现存最小 serial）的缓存条目按区间清理。
// 只在 firstSerial 变化时触发 —— 摊平缓存永不因「行号前移」整表作废。
void ConsoleBackend::pruneHeadCacheIfNeeded() const {
    const quint64 first = m_buffer.firstSerial();
    if (m_cacheFirstSerial == first) return;
    m_cacheFirstSerial = first;
    for (auto it = m_lineCache.begin(); it != m_lineCache.end();) {
        if (it.key() < first) it = m_lineCache.erase(it);
        else ++it;
    }
}

// 尾部删除（CLEARLINE）后，被删行的缓存条目成为孤儿 —— 同样按区间清理。
void ConsoleBackend::pruneTailCache() const {
    const quint64 last = m_buffer.lastSerial();
    for (auto it = m_lineCache.begin(); it != m_lineCache.end();) {
        if (it.key() > last) it = m_lineCache.erase(it);
        else ++it;
    }
}

// 该行最高的区块行距（文本恒 1；立絵按资源尺寸跨多行）。委托高度恒为一格，
// 此值供诊断/测试 —— 控制台的行进不因图片变高（网格叠加语义）。
int ConsoleBackend::lineSpanRows(const ConsoleDisplayLine& line) const {
    int rows = 1;
    for (const ConsoleSegment& seg : line.segments)
        for (const ConsoleSpan& part : seg.spans)
            rows = std::max(rows, part.rows);
    return rows;
}

// 摊平一行 = 把行内的段/区块转成 QML 可渲染的数据（网格坐标 + 点击信息）。
// 缓存键 = 行 serial（缓冲下标会被裁剪平移，serial 不会）；行提交后不可变，
// 故只有「已提交且非一時行」进缓存；未定型尾行每次重摊（内容随打印增长）。
QVariantList ConsoleBackend::lineBlocks(int row) const {
    if (row < 0 || row >= bufferedRowCount()) return {};
    if (m_publicationConsumer) return m_documentSnapshot.data(m_documentSnapshot.index(row), BlocksRole).toList();
    const bool isTail = m_tailRow && row == m_buffer.count();
    const bool temporaryTail = row == m_buffer.count() - 1 && lastLineIsTemporary();
    const bool cacheable = !isTail && !temporaryTail;
    if (cacheable) {
        pruneHeadCacheIfNeeded();
        auto it = m_lineCache.find(m_buffer.at(row).serial);
        if (it != m_lineCache.end()) {
            // 裁头只改变地址；只为本次请求的行重绑，不重摊或复制全历史。
            if (it->projectionRow != row) {
                it->projection = addressLineBlocks(it->projection, row);
                it->projectionRow = row;
            }
            return it->projection;
        }
    }

    QElapsedTimer timer;
    timer.start();
    const QVariantList projection = flattenLine(displayLine(row), row);
    ++m_lineCacheBuilds;
    m_lineCacheMs += timer.elapsed();
    if (cacheable)
        m_lineCache.insert(m_buffer.at(row).serial, CachedLine{projection, row});
    return projection;
}

QVariantList ConsoleBackend::addressLineBlocks(const QVariantList& content, int row) {
    QVariantList projection;
    projection.reserve(content.size());
    for (const QVariant& value : content) {
        QVariantMap block = value.toMap();
        block.insert(QStringLiteral("row"), row);
        block.insert(QStringLiteral("lineIndex"), row);
        projection.append(block);
    }
    return projection;
}

QVariantList ConsoleBackend::flattenLine(const ConsoleDisplayLine& line, int row) const {
    QVariantList out;
    int idx = 0;
    QString identity;
    for (int si = 0; si < line.segments.size(); ++si) {
        const ConsoleSegment& seg = line.segments.at(si);
        const auto appendBlock = [&](const ConsoleSpan& part, bool identityOnly) {
            QVariantMap m = part.toVariantMap();
            m.insert(QStringLiteral("spanKind"), static_cast<int>(part.kind));
            m.insert("layer", part.layer());           // text / image / shape
            // 行内叠放顺序（委托内兄弟 z）：图压住先打印的字，后打印的字盖住图。
            // 跨行叠放（立絵/图层）由「后打印的行 = 后创建的委托」天然保序。
            m.insert("z", idx);
            // 所属 div 的绘制层次（0 = 普通正文）。`> 0` = 按 C# 的绘制次序排在
            // 正文**之前**（下面），拠点地图的底图/路径图就是这一类；舞台图片层
            // 据此把图片分成「正文之下」「正文之上」两层。
            m.insert("divDepth", seg.divDepth);
            m.insert("behindText", seg.divDepth > 0);
            const double column = line.layoutOffset + (identityOnly ? seg.layoutColumn : part.layoutColumn);
            m.insert("col", qRound(column));
            m.insert("layoutCol", column);
            m.insert("pxLeft", column * m_layout.columnWidthPx());
            m.insert("pixelLayout", true);
            // 所属 <div> 的裁剪量（**引擎像素**，-1 = 不裁；在生成 span 时按
            // 「内容框 - 已用掉的部分」算好）。C# graph.SetClip(内容框) 只裁
            // 绘制，排版推进不变 —— QML 用这两个值收窄区块自己的宽高。
            m.insert("clipWidth", part.clipWidthPx);
            m.insert("clipHeight", part.clipHeightPx);
            const int spanCols = identityOnly ? 0 : qMax(0, part.cols);
            // 区块占几行：文本/形状恒 1 行，**图片按资源尺寸跨多行**
            // （ConsoleLayout::measurePart 已按 `<img width/height>` 算好 rows）。
            const int spanRows = qMax(1, part.rows);
            // ypos：图片相对本行的纵向偏移（像素 -> 行数；负 = 往上盖）。
            // 图层（枠/特效）才会正好盖在立絵边缘。
            const double offsetRows = m_lineHeight > 0
                                          ? double(part.top) / double(m_lineHeight) : 0.0;
            m.insert("cols", spanCols);
            m.insert("rows", spanRows);
            m.insert("relCol", part.relCol);
            m.insert("relRow", 0);
            m.insert("offsetRows", offsetRows);
            // ypos 的**像素**值（C#：rect.Y = pointY + raw_ypos*FontSize/100）。
            // 图片层在格子上做位移时用这一份：行决定行首，ypos 是加在行首上的
            // 像素位移，不再折算成「负多少格」再乘行高。
            m.insert("pxTop", part.top);
            // 图片的原始像素尺寸。
            m.insert("pxWidth", part.imageWidthPx > 0 ? part.imageWidthPx
                                                      : spanCols * m_layout.columnWidthPx());
            m.insert("pxHeight", part.imageHeightPx > 0 ? part.imageHeightPx
                                                        : spanRows * m_lineHeight);
            m.insert("width", identityOnly ? 0 : part.displayWidth());
            m.insert("height", spanRows * m_lineHeight);
            if (part.kind == ConsoleSpanKind::Text
                && qobject_cast<QGuiApplication*>(QCoreApplication::instance())) {
                const QFontMetricsF metrics(m_layout.fontForStyle(part.style));
                const QString displayed = m.value("text").toString();
                const bool gridFace = !part.inputEcho && m_layout.usesMsGothic(part.style);
                const int textCell = m_layout.textColumnWidthPx(part.style);
                if (!part.expandedText.isNull() || part.fieldColumns > 0) {
                    QVariantList runs;
                    runs.reserve(part.textRuns.size());
                    for (const auto& run : part.textRuns) {
                        if (gridFace) appendGridPaintRuns(runs, run, metrics, textCell);
                        else runs.append(QVariantMap{{QStringLiteral("text"), run.text}, {QStringLiteral("x"), run.x}});
                    }
                    m.insert("textRuns", runs);
                } else if (gridFace) {
                    QVariantList runs;
                    if (appendGridPaintRuns(runs, {displayed, 0}, metrics, textCell))
                        m.insert("textRuns", runs);
                }
                m.insert("inkRect", metrics.tightBoundingRect(displayed));
                m.insert("fontHeight", metrics.height());
            }
            // 段的点击信息（同一个段的所有区块共享）
            m.insert("segmentIndex", si);
            m.insert(QStringLiteral("row"), row);
            m.insert(QStringLiteral("lineIndex"), row);
            if (seg.isButton) {
                if (identity.isNull()) identity = clickIdentity(line);
                m.insert(QStringLiteral("clickIdentity"), identity);
            }
            m.insert("isButton", seg.isButton);
            m.insert("isInteger", seg.isInteger);
            // 绘制缓存只保存按钮自身状态；输入权限由 NOTIFY 属性绑定控制。
            m.insert("clickable", seg.isButton && seg.enabled);
            if (seg.isButton)
                // 按钮值（运行期合法输入）：test_cli 分支选择的兜底候选
                m.insert("btnValue", seg.isInteger ? QVariant(seg.intValue)
                                                   : QVariant(seg.strValue));
            m.insert("tooltip", seg.tooltipText);
            if (seg.isButton)
                m.insert("generation", QVariant::fromValue<qulonglong>(seg.generation));
            out.append(m);
            ++idx;
        };
        for (const ConsoleSpan& part : seg.spans) appendBlock(part, false);
        if (seg.isButton && seg.spans.isEmpty()) {
            // A value-only button has no glyphs or layout extent. Keep the
            // segment addressable by model consumers without a fake text span.
            appendBlock(ConsoleSpan{}, true);
        }
    }
    return out;
}

// 「当前屏幕」（尾部 gridRows 行）的扁平区块列表 —— test_cli 的 :geometry、
// --auto-branch 与 D-Bus /debug 诊断用；QML 运行时不读（视图走模型）。
QVariantList ConsoleBackend::screenBlocks() const {
    QVariantList out;
    const int n = bufferedRowCount();
    const int first = std::max(0, n - std::max(1, m_layout.gridRows()));
    for (int r = first; r < n; ++r) {
        for (const QVariant& b : lineBlocks(r)) out.append(b);
    }
    return out;
}

QString ConsoleBackend::clickIdentity(const ConsoleDisplayLine& line) const {
    // Strings preserve the full identity through QML's numeric conversions.
    // Committed lines are immutable; mutable tails need a content revision.
    const QString location = line.serial != 0 ? QString::number(line.serial)
        : QStringLiteral("tail:%1").arg(m_tailRevision);
    return QStringLiteral("%1:%2").arg(m_documentEpoch).arg(location);
}

void ConsoleBackend::queueWaitInput(Command deliver, bool acrossFrames) {
    if ((!m_waitingInput || m_inputSubmitted) && !(acrossFrames && repeatableInput())) return;
    QueuedInput input{m_inputSeries, acrossFrames ? 0 : m_inputRequest, std::move(deliver)};
    if (m_commandSink) {
        m_commandSink([input = std::move(input)](ConsoleBackend& target) mutable {
            target.enqueueInput(std::move(input));
        });
    } else enqueueInput(std::move(input));
}

void ConsoleBackend::enqueueInput(QueuedInput input) {
    // Ignore events from a previous prompt and bound type-ahead if the script stalls.
    constexpr qsizetype capacity = 32;
    if (input.series != m_inputSeries || m_queuedInput.size() >= capacity) return;
    m_queuedInput.append(std::move(input));
    scheduleInputDrain();
}

void ConsoleBackend::scheduleInputDrain() {
    if (m_inputDrainScheduled || m_queuedInput.isEmpty() || !m_waitingInput || m_inputSubmitted) return;
    m_inputDrainScheduled = true;
    QMetaObject::invokeMethod(this, [this] {
        // Finish any already-started input macro before consuming later UI events.
        if (!m_queuedInput.isEmpty()) submitSequenceInput(m_inputRequest);
        while (m_waitingInput && !m_inputSubmitted && !m_queuedInput.isEmpty()) {
            auto input = m_queuedInput.takeFirst();
            if (input.request == 0 || input.request == m_inputRequest) input.deliver(*this);
        }
        m_inputDrainScheduled = false;
    }, Qt::QueuedConnection);
}

void ConsoleBackend::resetQueuedInput() {
    ++m_inputSeries;
    m_queuedInput.clear();
    m_inputLine.clear();
    if (!m_inputSeriesKind.isEmpty()) {
        m_inputSeriesKind.clear();
        emit waitingInputChanged();
    }
}

void ConsoleBackend::queueBlankClick(int mouseButton, int qtModifiers) {
    queueWaitInput([mouseButton, qtModifiers](ConsoleBackend& target) { target.clickBlank(mouseButton, qtModifiers); }, false);
}

void ConsoleBackend::queueAnyKey() {
    queueWaitInput([](ConsoleBackend& target) { target.submitAnyKey(); }, repeatableInput());
}

void ConsoleBackend::queueMouseKey(int type, int r1, int r2, int r3, int r4) {
    queueWaitInput([type, r1, r2, r3, r4](ConsoleBackend& target) { target.submitMouseKey(type, r1, r2, r3, r4); }, repeatableInput());
}

void ConsoleBackend::queueQtKey(int qtKey, int qtModifiers) {
    queueWaitInput([qtKey, qtModifiers](ConsoleBackend& target) { target.submitQtKey(qtKey, qtModifiers); }, repeatableInput());
}

void ConsoleBackend::queueTextboxEntry(const QString& text, bool titleActive) {
    const QString command = text.trimmed();
    if (command.startsWith(QLatin1Char('\\'))) {
        const auto action = console_command::action(command);
        const bool recognized = action != console_command::Action::Empty
                             && action != console_command::Action::Unknown;
        // During a script wait, unrecognized escapes belong to the script (e.g. \e and \n).
        if (recognized || !hasQueuedInput() || titleActive) {
            clearTextboxForSubmission();
            emit consoleCommandEntered(action, command);
            return;
        }
    }
    if (!titleActive) queueTextboxText(text);
}

void ConsoleBackend::queueTextboxText(const QString& text) {
    if (!acceptsTextboxInput()) return;
    queueWaitInput([text](ConsoleBackend& target) { target.submitTextboxText(text); }, repeatableInput());
}

std::optional<ConsoleBackend::ButtonPress> ConsoleBackend::buttonPress(const QVariantMap& block,
                                                                      int mouseButton) const {
    if (!block.value(QStringLiteral("isButton")).toBool()) return std::nullopt;
    bool segmentOk = false, generationOk = false;
    ButtonPress press;
    press.identity = block.value(QStringLiteral("clickIdentity")).toString();
    press.segment = block.value(QStringLiteral("segmentIndex")).toInt(&segmentOk);
    press.generation = block.value(QStringLiteral("generation")).toULongLong(&generationOk);
    if (!segmentOk || !generationOk || press.segment < 0 || press.identity.isEmpty()) return std::nullopt;
    press.mouseButton = mouseButton;
    // KeyUp can run before delivery. Keep the modifier state of the press.
    if (m_hasModifierState) press.modifierBits = KeyMap::emuModifierBits(m_modifierState);
    return press;
}

void ConsoleBackend::queueBlockClick(const QVariantMap& block, int mouseButton) {
    const auto press = buttonPress(block, mouseButton);
    if (!press) return;
    const auto button = resolveButton(*press);
    if (!button || button->generation != m_lastGeneration || !canQueueButton(button->isInteger)) return;
    const auto request = m_inputRequest;
    const auto invalidation = m_buttonInvalidation;
    queueWaitInput([press = *press, button = *button, request, invalidation](ConsoleBackend& target) {
        if (target.m_buttonInvalidation != invalidation) return;
        if (request == target.m_inputRequest || !target.repeatableInput()) {
            target.deliverBlockClick(press);
            return;
        }
        // CLEARLINE can replace every button between timed frames. Replay the
        // pressed value only if the new generation still offers that choice.
        if (!target.buttonValueAccepted(button.isInteger) || !target.anyEnabledButton([&](const ConsoleSegment& candidate) {
            return candidate.isInteger == button.isInteger && (button.isInteger
                ? candidate.intValue == button.intValue : candidate.strValue == button.strValue);
        })) return;
        if (target.anyKeyInput()) target.submitAnyKey();
        else target.deliverButton(button, press.mouseButton, press.modifierBits.has_value(), press.modifierBits.value_or(0));
    }, !m_inputLine.isEmpty());
}

void ConsoleBackend::clickBlock(const QVariantMap& block, int mouseButton, int qtModifiers) {
    if (m_commandSink) { m_commandSink([block, mouseButton, qtModifiers](ConsoleBackend& t) { t.clickBlock(block, mouseButton, qtModifiers); }); return; }
    if (const auto press = buttonPress(block, mouseButton)) deliverBlockClick(*press);
}

std::optional<ConsoleSegment> ConsoleBackend::resolveButton(const ButtonPress& press) const {
    // Resolve by identity even if a history trim moved the model row.
    const QString& identity = press.identity;
    const QString epoch = QString::number(m_documentEpoch) + QLatin1Char(':');
    if (!identity.startsWith(epoch)) return std::nullopt;
    const auto location = QStringView(identity).mid(epoch.size());
    bool serialOk = false;
    const quint64 serial = location.toULongLong(&serialOk);
    int row = m_buffer.count();
    if (serialOk) {
        const auto& lines = m_buffer.lines();
        const auto it = std::lower_bound(lines.cbegin(), lines.cend(), serial,
            [](const ConsoleDisplayLine& line, quint64 id) { return line.serial < id; });
        if (it == lines.cend() || it->serial != serial) return std::nullopt;
        row = int(it - lines.cbegin());
    }
    if (row >= bufferedRowCount()) return std::nullopt;
    const ConsoleDisplayLine line = displayLine(row);
    if (identity != clickIdentity(line) || press.segment >= line.segments.size()) return std::nullopt;
    const ConsoleSegment& button = line.segments.at(press.segment);
    if (!button.isButton || !button.enabled || press.generation != button.generation) return std::nullopt;
    return button;
}

void ConsoleBackend::deliverBlockClick(const ButtonPress& press) {
    const auto button = resolveButton(press);
    if (!button || button->generation != m_lastGeneration || !buttonValueAccepted(button->isInteger)) return;
    if (anyKeyInput()) {
        submitAnyKey();
        return;
    }
    deliverButton(*button, press.mouseButton, press.modifierBits.has_value(), press.modifierBits.value_or(0));
}

// 点击：segmentIndex 是**段**下标（C# ConsoleButtonString）
void ConsoleBackend::clickAt(int lineIndex, int segmentIndex, int mouseButton,
                             int qtModifiers) {
    if (m_commandSink) { m_commandSink([lineIndex, segmentIndex, mouseButton, qtModifiers](ConsoleBackend& t) { t.clickAt(lineIndex, segmentIndex, mouseButton, qtModifiers); }); return; }
    const int n = bufferedRowCount();
    // 区块里的 lineIndex 是模型行号 —— 点击按行定位。
    if (lineIndex < 0 || lineIndex >= n) {
        return;
    }
    const ConsoleDisplayLine line = displayLine(lineIndex);
    // WAIT/ANYKEY 系：点击任意位置（含按钮文本）都视为「按任意键」继续。
    // 对齐 C# IsWaitingEnterKey —— EnterKey 等待时点击按钮也不会选中按钮，
    // 只会 PressEnterKey 结束等待（SelectedString 对 EnterKey 请求恒为 null）。
    if (m_waitingInput && inputExpectsAnyKey(m_inputToken)) {
        submitAnyKey();
        return;
    }
    const bool inRange = segmentIndex >= 0 && segmentIndex < line.segments.size();
    const ConsoleSegment* seg = inRange ? &line.segments.at(segmentIndex) : nullptr;

    // 这次点击能不能交付「按钮值」？判据与以前逐条一致（按钮 / 启用 / 世代 /
    // 输入类型），只是结果变成一个布尔量 —— 因为 C# 对「没点到按钮」另有分支。
    bool hitButton = false;
    if (seg && seg->isButton) {
        if (!seg->enabled) {
            qDebug() << "[input] 点击忽略（按钮禁用）行" << lineIndex << "段" << segmentIndex;
        } else if (seg->generation != m_lastGeneration) {
            qDebug() << "[input] 点击忽略（世代过期）行" << lineIndex << "段" << segmentIndex;
        } else if (!buttonValueAccepted(seg->isInteger)) {
            qDebug() << "[input] 点击忽略（未等待输入或类型不符）kind" << m_inputKind
                     << "等待中" << m_waitingInput << "段为整数" << seg->isInteger;
        } else {
            hitButton = true;
        }
    }

    if (!hitButton) {
        clickBlank(mouseButton, qtModifiers);
        return;
    }

    qDebug() << "[input] 点击按钮 行" << lineIndex << "段" << segmentIndex
             << (seg->isInteger ? "整数=" + QString::number(seg->intValue)
                                : "字符串=" + seg->strValue);
    deliverButton(*seg, mouseButton, m_hasModifierState,
                  m_hasModifierState ? KeyMap::emuModifierBits(m_modifierState) : 0);
}

void ConsoleBackend::deliverButton(const ConsoleSegment& button, int mouseButton,
                                   bool hasModifiers, int modifierBits) {
    const int emuButton = KeyMap::emuMouseButton(mouseButton);
    // 依据：私家版 fork `emuera.em/Emuera/UI/Framework/Forms/MainWindow.cs:633-663`
    // （EM_私家版_INPUT系機能拡張 分支）：点了按钮，SelectedString != null。
    // 三个槽的顺序与条件都要照抄：
    //   :640 InputInteger(3, GetMappedColor(...))  —— 没有色彩掩码时是 0
    //            （色彩取自 ConsoleButtonString.cs:97 GetMappedColor）
    //   :641-644 if (modifiersWhileWaintingInputWithMouse != null) InputInteger(2, ...)
    //            —— 无按键记录时不写；记录到 NoModifier 时仍须写 0
    //   :646 InputString(1, str) -> RESULTS:1，:647/652/657 InputInteger(1, 3/2/1)
    // 注意：`modifiersWhileWaintingInputWithMouse` 由**等待期间的按键**记录
    // （同文件 :1154-1167：KeyDown 记录、KeyUp 清空），不是鼠标事件自带的修饰位。
    if (m_mouseInput && emuButton >= 1 && emuButton <= 3) {
        const QString buttonString = button.isInteger ? QString::number(button.intValue)
                                                      : button.strValue;
        emit mouseButtonClicked(emuButton, modifierBits, buttonString, true, hasModifiers);
    }
    submitButton(button);
}

void ConsoleBackend::clickBlank(int mouseButton, int qtModifiers) {
    if (m_commandSink) { m_commandSink([mouseButton, qtModifiers](ConsoleBackend& t) { t.clickBlank(mouseButton, qtModifiers); }); return; }
    const int button = KeyMap::emuMouseButton(mouseButton);
    if (!m_mouseInput || !m_waitingInput || inputExpectsAnyKey(m_inputToken)
        || isInputKind(m_inputToken, InputKind::MouseKey) || button < 1 || button > 3)
        return;
    // fork MainWindow.cs:664-694: clear the field, cancel the old timer, write
    // only mouse slots, then press Enter. Integer parsing of empty text waits.
    // Cancel before delivery: a synchronous resume may start a new timed wait.
    clearTextboxForSubmission();
    emit timedWaitCancelRequested();
    emit mouseButtonClicked(button, KeyMap::emuModifierBits(qtModifiers), QString(), false, true);
    if (isInputKind(m_inputToken, InputKind::Button)) {
        if (inputExpectsString(m_inputToken)) submitStringText(QString());
        else submitIntegerText(QString());
    } else if (inputExpectsString(m_inputToken)) {
        submitInputString(QString());
    }
}

void ConsoleBackend::notifyKeyDown(int qtModifiers) {
    if (m_commandSink) m_commandSink([qtModifiers](ConsoleBackend& t) { t.notifyKeyDown(qtModifiers); });
    if ((!m_waitingInput && !repeatableInput()) || !m_mouseInput) return;
    m_hasModifierState = true;
    m_modifierState = qtModifiers;
}

void ConsoleBackend::notifyKeyUp(int qtModifiers) {
    if (m_commandSink) m_commandSink([qtModifiers](ConsoleBackend& t) { t.notifyKeyUp(qtModifiers); });
    if ((!m_waitingInput && !repeatableInput()) || !m_mouseInput) return;
    m_hasModifierState = false;
    m_modifierState = 0;
}

// 按钮命中后的提交：形态由**等待的输入类型**决定（C# EmueraConsole.SelectedString）：
//   字符串型等待 + 整数按钮 -> 交十进制文本（Input.ToString()）；
//   整数型等待（含 INPUTANY）+ 整数按钮 -> 交整数；
//   字符串按钮 -> 交字符串（整数型等待下已在 buttonValueAccepted 被拒）。
void ConsoleBackend::submitButton(const ConsoleSegment& button) {
    if (!button.isInteger) { submitInputString(button.strValue); return; }
    if (inputExpectsString(m_inputToken)) submitInputString(QString::number(button.intValue));
    else submitInput(button.intValue);
}

void ConsoleBackend::submitMouseKey(int type, int r1, int r2, int r3, int r4) {
    if (m_commandSink) { m_commandSink([type, r1, r2, r3, r4](ConsoleBackend& t) { t.submitMouseKey(type, r1, r2, r3, r4); }); return; }
    if (!m_waitingInput || !isInputKind(m_inputToken, InputKind::MouseKey)) {
        qWarning() << QCoreApplication::translate("ViewWarnings", "[input] 鼠标键提交被拒：kind") << m_inputKind << QCoreApplication::translate("ViewWarnings", "等待中") << m_waitingInput;
        return;
    }
    if (type == 1 || type == 2)
        updateViewportPointer(r2, r3 + m_clientSize.height());
    qDebug() << "[input] 提交鼠标键 type" << type << r1 << r2 << r3 << r4;
    m_inputSubmitted = true;
    emit clickableGenerationChanged();   // 「可点集合」变了：QML 立即刷新 clickable
    sealSpan();
    ++m_generation;
    emit generationChanged();
    emit mouseKeySubmitted(type, r1, r2, r3, r4);
}

// QML 键盘入口：把 Qt 键码/修饰符交给键码模型换算成 Emuera 的
// （keycode, keydata），再走与 submitMouseKey(type=3) 完全相同的通路
// （对齐 C# MainWindow.richTextBox1_KeyDown -> PressPrimitiveKey ->
//  InputMouseKey(3, keycode, keydata, 0, 0)）。
// 换算表在 GameView/key_map.h —— QML 侧不再出现任何数字键码。
void ConsoleBackend::submitQtKey(int qtKey, int qtModifiers) {
    if (m_commandSink) { m_commandSink([qtKey, qtModifiers](ConsoleBackend& t) { t.submitQtKey(qtKey, qtModifiers); }); return; }
    const KeyMap::MouseKey k = KeyMap::toMouseKey(qtKey, qtModifiers);
    submitMouseKey(3, k.keyCode, k.keyData, 0, 0);
}

// WAIT/WAITANYKEY/FORCEWAIT/ANYKEY 系等待：点击任意处/回车即继续（C# PressEnterKey）。
// 这类请求没有按钮可点 —— 之前的实现里点击控制台毫无响应，游戏看起来「一直等待」。
// C# private MainWindow.cs:739-776: updateInputs(str) clears richTextBox1
// before console.PressEnterKey. Original Forms/MainWindow.cs:412-443 agrees.
// Clear before emitting any reentrant submission signal, including without an
// EraEngine receiver. A timeout deliberately does not pass through this path.
void ConsoleBackend::clearTextboxForSubmission() {
    updateTextboxText(QString());
    emit clearTextBoxRequested();
}

void ConsoleBackend::submitAnyKey() {
    if (m_commandSink) { m_commandSink([](ConsoleBackend& t) { t.submitAnyKey(); }); return; }
    if (!m_waitingInput || m_inputSubmitted || !inputExpectsAnyKey(m_inputToken)) {
        return;
    }
    qDebug() << "[input] 任意键/点击继续 kind" << m_inputKind;
    m_inputSubmitted = true;
    clearTextboxForSubmission();
    emit clickableGenerationChanged();   // 「可点集合」变了：QML 立即刷新 clickable
    sealSpan();
    ++m_generation;   // 与 submitInput 同源：提交后旧按钮失效
    emit generationChanged();
    emit inputSubmitted(0);   // 仅通知恢复；状态机保留 WAIT 系的 RESULT
}

void ConsoleBackend::submitInput(qint64 value) {
    if (m_commandSink) { m_commandSink([value](ConsoleBackend& t) { t.submitInput(value); }); return; }
    submitIntegerValue(value, QString::number(value));
}

void ConsoleBackend::submitIntegerValue(qint64 value, const QString& text) {
    // 类型分支限制：整数提交只在等待整数型输入（INPUT/TINPUT/ONEINPUT…）时有效。
    // 同一等待只能交付一次；按钮命中和直接 QML/DBus 入口共享这一契约。
    if (!m_waitingInput || m_inputSubmitted || inputExpectsString(m_inputToken)) {
        qWarning() << QCoreApplication::translate("ViewWarnings", "[input] 整数提交被拒：kind") << m_inputKind << QCoreApplication::translate("ViewWarnings", "等待中") << m_waitingInput
                   << QCoreApplication::translate("ViewWarnings", "已提交") << m_inputSubmitted;
        return;
    }
    if (!acceptsInputValue(value)) {
        clearTextboxForSubmission();
        return;
    }
    qDebug() << "[input] 提交整数" << value << "kind" << m_inputKind;
    m_submittedText = text;
    m_inputSubmitted = true;
    clearTextboxForSubmission();
    emit clickableGenerationChanged();   // 「可点集合」变了：QML 立即刷新 clickable
    sealSpan();
    ++m_generation;   // Advance the presentation version without retiring the button generation.
    emit generationChanged();
    emit inputSubmitted(value);
}

// 空输入 / 非法输入的统一处理（对齐 C# EmueraConsole.doInputToEmueraProgram）：
//   IntValue: 空 && HasDefValue && !计时中 -> 交 DefIntValue；
//             空 && !HasDefValue               -> return false（**忽略**，继续等）；
//             非空但 Int64.TryParse 失败        -> return false（忽略）
//   StrValue: 空 && HasDefValue                -> 交 DefStrValue
// eraTW 外出列表（无参 `INPUT`）依赖「空回车什么都不发生」——否则 0 会命中
// `ELSEIF RESULT == MAIN_MAP` 变成「从外面回家」，也就是「没操作就自动返回」。
void ConsoleBackend::submitIntegerText(const QString& text) {
    if (m_commandSink) { m_commandSink([text](ConsoleBackend& t) { t.submitIntegerText(text); }); return; }
    submitIntegerText(text, true);
}

void ConsoleBackend::submitIntegerText(const QString& text, bool truncateOneInput) {
    if (m_commandSink) { m_commandSink([text, truncateOneInput](ConsoleBackend& t) { t.submitIntegerText(text, truncateOneInput); }); return; }
    if (!m_waitingInput || m_inputSubmitted || inputExpectsString(m_inputToken)) {
        qWarning() << QCoreApplication::translate("ViewWarnings", "[input] 整数文本提交被拒：kind") << m_inputKind
                   << QCoreApplication::translate("ViewWarnings", "等待中") << m_waitingInput;
        return;
    }
    // C# doInputToEmueraProgram：OneInput 时键盘输入只取**第 1 个字符**
    //（`if (inputReq.OneInput && … && inputs.Length > 1) inputs = inputs.Remove(1);`）。
    // 鼠标选择按钮走 submitInput（changedByMouse），不做截断。
    const QString t = truncateOneInput && oneInput() ? text.left(1) : text;
    if (t.isEmpty()) {
        if (m_inputDefault.isValid()) {
            const qint64 v = m_inputDefault.toLongLong();
            qDebug() << "[input] 空输入 -> 交缺省值" << v << "kind" << m_inputKind;
            submitInput(v);
        } else {
            // Private MainWindow.cs:739-776 calls updateInputs (clears text)
            // before EmueraConsole.cs:952-953 rejects parsing. Rejected text
            // attempts must clear too, without completing or resuming the wait.
            clearTextboxForSubmission();
            qDebug() << "[input] 空输入且无缺省值 -> 忽略（继续等待）kind" << m_inputKind;
        }
        return;
    }
    bool ok = false;
    const qint64 v = t.toLongLong(&ok);
    if (!ok) {
        clearTextboxForSubmission();
        qWarning() << QCoreApplication::translate("ViewWarnings", "[input] 不是整数，忽略:") << t << "kind" << m_inputKind;
        return;   // C#：Int64.TryParse 失败 -> return false，不交付
    }
    submitIntegerValue(v, t);
}

void ConsoleBackend::submitStringText(const QString& text) {
    if (m_commandSink) { m_commandSink([text](ConsoleBackend& t) { t.submitStringText(text); }); return; }
    submitStringText(text, true);
}

void ConsoleBackend::submitStringText(const QString& text, bool truncateOneInput) {
    if (m_commandSink) { m_commandSink([text, truncateOneInput](ConsoleBackend& t) { t.submitStringText(text, truncateOneInput); }); return; }
    if (!m_waitingInput
        || !(inputExpectsString(m_inputToken) || isInputKind(m_inputToken, InputKind::Any))) {
        qWarning() << QCoreApplication::translate("ViewWarnings", "[input] 字符串文本提交被拒：kind") << m_inputKind
                   << QCoreApplication::translate("ViewWarnings", "等待中") << m_waitingInput;
        return;
    }
    if (text.isEmpty() && !m_inputDefault.isValid()) {
        // 无缺省值的字符串等待：C# 交的是空串本身（StrValue 分支不拦空串）
        submitInputString(text);
        return;
    }
    if (text.isEmpty() && m_inputDefault.isValid()) {
        qDebug() << "[input] 空输入 -> 交缺省字符串 kind" << m_inputKind;
        submitInputString(m_inputDefault.toString());
        return;
    }
    // 同上：OneInput 的键盘输入只取第 1 个字符（C# inputs.Remove(1)）
    submitInputString(truncateOneInput && oneInput() ? text.left(1) : text);
}

void ConsoleBackend::submitInputString(const QString& value) {
    if (m_commandSink) { m_commandSink([value](ConsoleBackend& t) { t.submitInputString(value); }); return; }
    // 字符串提交在等待字符串型输入（INPUTS/SINPUTS/TONEINPUTS…）时有效；
    // EE INPUTANY（AnyValue）双通道，字符串提交同样有效（写 RESULTS）。
    // 同一等待只能交付一次；按钮命中和直接 QML/DBus 入口共享这一契约。
    if (!m_waitingInput || m_inputSubmitted
        || !(inputExpectsString(m_inputToken) || isInputKind(m_inputToken, InputKind::Any))) {
        qWarning() << QCoreApplication::translate("ViewWarnings", "[input] 字符串提交被拒：kind") << m_inputKind
                   << QCoreApplication::translate("ViewWarnings", "等待中") << m_waitingInput << QCoreApplication::translate("ViewWarnings", "已提交") << m_inputSubmitted;
        return;
    }
    if (!acceptsInputValue(value)) {
        clearTextboxForSubmission();
        return;
    }
    qDebug() << "[input] 提交字符串" << value << "kind" << m_inputKind;
    const QString submittedValue = value;
    m_submittedText = submittedValue;
    m_inputSubmitted = true;
    clearTextboxForSubmission();
    emit clickableGenerationChanged();   // 「可点集合」变了：QML 立即刷新 clickable
    sealSpan();
    ++m_generation;
    emit generationChanged();
    emit inputSubmittedString(submittedValue);
}

// ---------------------------------------------------------------------------
// 属性
// ---------------------------------------------------------------------------

void ConsoleBackend::setFrameMs(int ms) {
    ms = std::max(1, ms);
    if (ms == m_frameMs) {
        return;
    }
    m_frameMs = ms;
    if (m_refreshQueued && framePacingAttached()) {
        m_publicationWake.stop();
        requestWindowUpdate();
    }
    emit frameMsChanged();
}

// 记录「区块画到本行之外多少行」：跨行图（rows > 1）、ypos 负偏移、以及
// `<div rect>` 的像素层（rect.y/height 把内容画到锚定行下面几十行）。
// QML 拿它设 ListView 的 displayMargin：锚定行滚出视口后委托仍要实例化，
// 否则画在视口内的图形/div 层会整块消失。只在行定型（measurePart 算完
// cols/rows/top）之后调用。
void ConsoleBackend::trackSpanReach(const ConsoleDisplayLine& line) {
    for (const ConsoleSegment& seg : line.segments) {
        for (const ConsoleSpan& part : seg.spans) {
            int topRow = 0, bottomRow = 0;
            spanRowExtent(part, m_lineHeight, topRow, bottomRow);
            // 锚定行 + 向下探出的行（跨行图 / div 层）；再用区块自身 rows 兜底。
            int reach = qMax(qMax(1, part.rows), bottomRow + 1);
            if (topRow < 0) reach += -topRow;     // 向上探出的行（负 ypos，历史回看也用它）
            m_maxSpanReach = std::max(m_maxSpanReach, reach);
        }
    }
}
