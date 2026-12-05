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
#ifndef CONSOLE_BACKEND_H
#define CONSOLE_BACKEND_H

#include <QObject>
#include <QTimer>
#include <QElapsedTimer>
#include <QQuickWindow>
#include <QColor>
#include <QVariantMap>
#include <QVariantList>
#include <QAbstractListModel>
#include <QSortFilterProxyModel>
#include <QVector>
#include <QHash>
#include <QSet>
#include <QMap>
#include <functional>
#include <atomic>
#include <memory>
#include <deque>
#include <limits>
#include <optional>
#include <set>
#include <QRect>
#include <QtQml/qqmlregistration.h>
#include "console_types.h"
#include "console_command.h"
#include "key_map.h"
#include "GameData/ast/logical_line.h"
#include "console_buffer.h"
#include "console_layout.h"
#include "GameProc/timing_samples.h"

namespace emuera::extension { struct ImageLayer; }

// ---------------------------------------------------------------------------
// ConsoleBackend —— 显示层 C++ 后端，**同时就是行模型**（QAbstractListModel）
//
// 职责边界（对齐 Qt 文档的 Model/View 分工）：
//   * C++ 只负责「规划如何绘制」：打印族维护行缓冲、ConsoleLayout 测量
//     区块网格坐标/尺寸，data() 按需摊平某一行（带按行缓存）；
//   * 缓冲的每次变更**直接翻译成模型区间信号**（QAbstractItemModel 文档）：
//       newline()      -> 尾行摘除 + 新行 insertRows
//       REUSELASTLINE  -> 一時行替换 = 尾部 removeRows + insertRows
//       CLEARLINE      -> 尾部 removeRows
//       容量裁剪       -> 头部 removeRows（批量化）
//       改字号/行高    -> dataChanged(全区间)（行数不变）
//       CLEARTEXT      -> modelReset
//   * 「哪些行需要存在、什么时候创建/复用委托、滚到哪」全部交给 QML 的
//     ListView（虚拟化 + reuseItems + cacheBuffer）—— C++ 不再持有
//     窗口/滚动偏移/增量 diff 的任何簿记。
//
// 模型行 = 缓冲区的一个**显示行**（不是区块）：行高恒为一格（图片/立絵
// 以区块身份溢出绘制，不把后续行往下推 —— 控制台是网格叠加语义）；
// 尾部的「未定型行」（print 后未 newline）是最后一行，内容随打印增长。
//
// 按行摊平缓存以 **行 serial**（ConsoleBuffer 发号，单调递增）为键：
// 缓冲下标会被头部裁剪/CLEARLINE 平移，serial 不会 —— 缓存只在
// [firstSerial, lastSerial] 区间外清理孤儿条目，永不整表作废。
// ---------------------------------------------------------------------------
class ConsoleBackend;

// 历史视图按源行分流；显式刷新避免依赖已废弃的 invalidateFilter API。
class ConsoleLineProxyModel final : public QSortFilterProxyModel {
    Q_OBJECT
public:
    explicit ConsoleLineProxyModel(QObject* parent = nullptr)
        : QSortFilterProxyModel(parent) {}
    void setStage(int row, bool visible) {
        row = qMax(0, row);
        if (m_stageStart == row && m_stageVisible == visible) return;
        beginFilterChange();
        m_stageStart = row;
        m_stageVisible = visible;
        endFilterChange(Direction::Rows);
    }
protected:
    bool filterAcceptsRow(int sourceRow, const QModelIndex& sourceParent) const override {
        Q_UNUSED(sourceParent);
        return !m_stageVisible || sourceRow < m_stageStart;
    }
private:
    int m_stageStart = 0;
    bool m_stageVisible = false;
};

// Per-visible-line slot model. A QVariantList assigned directly to Repeater
// is a replacement model; even one changed span destroys every block Item.
// This model keeps common slot identities and reports only structural suffixes
// and changed values. It owns GUI value copies and never sees runtime storage.
class ConsoleBlockListModel : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QVariantList blocks READ blocks WRITE setBlocks NOTIFY blocksChanged)
public:
    explicit ConsoleBlockListModel(QObject* parent = nullptr) : QAbstractListModel(parent) {}
    QVariantList blocks() const { return m_blocks; }
    int rowCount(const QModelIndex& parent = {}) const override { return parent.isValid() ? 0 : m_blocks.size(); }
    QVariant data(const QModelIndex& index, int role) const override {
        return role == Qt::UserRole + 1 && index.isValid() && index.row() >= 0 && index.row() < m_blocks.size()
            ? m_blocks.at(index.row()) : QVariant{};
    }
    QHash<int, QByteArray> roleNames() const override { return {{Qt::UserRole + 1, "blockValue"}}; }
    void setBlocks(const QVariantList& blocks) {
        if (m_blocks == blocks) return;
        const int oldSize = m_blocks.size();
        const int common = qMin(oldSize, static_cast<int>(blocks.size()));
        if (blocks.size() < oldSize) {
            beginRemoveRows({}, blocks.size(), oldSize - 1);
            m_blocks = m_blocks.mid(0, blocks.size());
            endRemoveRows();
        }
        int first = common, last = -1;
        for (int i = 0; i < common; ++i) {
            if (m_blocks.at(i) == blocks.at(i)) continue;
            m_blocks[i] = blocks.at(i);
            first = qMin(first, i); last = i;
        }
        if (blocks.size() > oldSize) {
            beginInsertRows({}, oldSize, blocks.size() - 1);
            for (int i = oldSize; i < blocks.size(); ++i) m_blocks.append(blocks.at(i));
            endInsertRows();
        }
        if (last >= first) emit dataChanged(index(first), index(last), {Qt::UserRole + 1});
        emit blocksChanged();
    }
signals:
    void blocksChanged();
private:
    QVariantList m_blocks;
};

// 舞台是帧边界发布的稳定快照，不直接观察正在修改的历史源模型。
class ConsoleStageSnapshotModel final : public QAbstractListModel {
    Q_OBJECT
public:
    explicit ConsoleStageSnapshotModel(QObject* parent = nullptr) : QAbstractListModel(parent) {}
    int rowCount(const QModelIndex& parent = {}) const override { return parent.isValid() ? 0 : m_frontRows.size(); }
    QVariant data(const QModelIndex& index, int role) const override {
        if (!index.isValid() || index.row() < 0 || index.row() >= m_frontRows.size()) return {};
        const QVariant value = m_frontRows.at(index.row()).value(role);
        if (!m_rebaseRows) return value;
        if (role == Qt::UserRole + 2) return index.row();
        if (role != Qt::UserRole + 1) return value;
        auto blocks = value.toList();
        if (blocks.isEmpty() || blocks.first().toMap().value("lineIndex").toInt() == index.row()) return value;
        for (auto& entry : blocks) {
            auto block = entry.toMap();
            block.insert("row", index.row());
            block.insert("lineIndex", index.row());
            entry = block;
        }
        return blocks;
    }
    QHash<int, QByteArray> roleNames() const override {
        return {{Qt::UserRole + 1, "blocks"}, {Qt::UserRole + 2, "lineIndex"},
                {Qt::UserRole + 3, "spanRows"}, {Qt::UserRole + 4, "textBackground"}};
    }
    void setRebaseRows(bool enabled) { m_rebaseRows = enabled; }
    [[nodiscard]] QVector<QHash<int, QVariant>> rowsSnapshot() const { return m_frontRows; }
    [[nodiscard]] QVector<QHash<int, QVariant>> rowsFrom(int first) const { return m_frontRows.mid(first); }
    void removeFront(int count) {
        count = qBound(0, count, int(m_frontRows.size()));
        if (!count) return;
        beginRemoveRows({}, 0, count - 1);
        m_frontRows.erase(m_frontRows.begin(), m_frontRows.begin() + count);
        endRemoveRows();
    }
    // Only the dirty suffix is materialized. Unchanged historical rows are neither
    // copied nor compared on append. All data is readable before dataChanged.
    void setTail(int first, int total, const QVector<QHash<int, QVariant>>& tail, bool reset) {
        if (reset && (total > 0 || !m_frontRows.isEmpty())) {
            beginResetModel();
            m_frontRows = tail;
            endResetModel();
            return;
        }
        if (total == 0) {
            if (!m_frontRows.isEmpty()) {
                beginRemoveRows({}, 0, m_frontRows.size() - 1);
                m_frontRows.clear();
                endRemoveRows();
            }
            return;
        }
        const int oldSize = m_frontRows.size();
        const int common = qMin(oldSize, total);
        if (total < oldSize) {
            beginRemoveRows({}, total, oldSize - 1);
            m_frontRows.resize(total);
            endRemoveRows();
        }
        int firstChanged = common;
        int lastChanged = -1;
        for (int row = first; row < common; ++row) {
            if (m_frontRows.at(row) != tail.at(row - first)) {
                m_frontRows[row] = tail.at(row - first);
                firstChanged = qMin(firstChanged, row);
                lastChanged = row;
            }
        }
        if (total > oldSize) {
            beginInsertRows({}, oldSize, total - 1);
            m_frontRows.reserve(total);
            for (int row = oldSize; row < total; ++row)
                m_frontRows.append(tail.at(row - first));
            endInsertRows();
        }
        if (lastChanged >= firstChanged)
            emit dataChanged(index(firstChanged), index(lastChanged));
    }

    // 后台准备完整快照；前台保持可读，交换后只发布变化的行/角色。
    void setRows(const QVector<QHash<int, QVariant>>& rows) {
        if (m_frontRows == rows)
            return;
        if (rows.isEmpty()) {
            beginRemoveRows({}, 0, m_frontRows.size() - 1);
            m_frontRows.clear();
            m_backRows.clear();
            endRemoveRows();
            return;
        }
        m_backRows = rows;
        const int oldSize = m_frontRows.size();
        const int newSize = m_backRows.size();
        const int common = qMin(oldSize, newSize);
        if (newSize < oldSize)
            beginRemoveRows({}, newSize, oldSize - 1);
        else if (newSize > oldSize)
            beginInsertRows({}, oldSize, newSize - 1);
        m_frontRows.swap(m_backRows);
        if (newSize < oldSize)
            endRemoveRows();
        else if (newSize > oldSize)
            endInsertRows();
        int firstChanged = common;
        int lastChanged = -1;
        for (int row = 0; row < common; ++row) {
            if (m_frontRows.at(row) != m_backRows.at(row)) {
                firstChanged = qMin(firstChanged, row);
                lastChanged = row;
            }
        }
        if (lastChanged >= firstChanged) emit dataChanged(index(firstChanged), index(lastChanged));
    }

private:
    bool m_rebaseRows = false;
    QVector<QHash<int, QVariant>> m_frontRows;
    QVector<QHash<int, QVariant>> m_backRows;
};

class ConsoleBackend : public QAbstractListModel {
    Q_OBJECT
    QML_NAMED_ELEMENT(ConsoleBackend)
    QML_UNCREATABLE("ConsoleBackend 由 EraEngine 提供")

public:
    enum SpanKind {
        TextSpan = static_cast<int>(ConsoleSpanKind::Text),
        ImageSpan = static_cast<int>(ConsoleSpanKind::Image),
        ShapeSpan = static_cast<int>(ConsoleSpanKind::Shape),
        BoxSpan = static_cast<int>(ConsoleSpanKind::Box),
    };
    Q_ENUM(SpanKind)

private:

    Q_PROPERTY(QRect textboxRect READ textboxRect NOTIFY textboxRectChanged)
    Q_PROPERTY(bool atDisplayEnd READ atDisplayEnd WRITE setAtDisplayEnd NOTIFY atDisplayEndChanged)
    Q_PROPERTY(int  lineCount        READ lineCount                            NOTIFY lineCountChanged)
    // 逻辑行数 = LINECOUNT（只增不减，除 CLEARLINE；C# MaxLog 裁剪不回退它）
    Q_PROPERTY(int  logicalLineCount READ logicalLineCount                     NOTIFY lineCountChanged)
    // 缓冲里**最长**的区块能往上探出几行（立絵跨行 + 图片 ypos 负偏移）。
    // QML 用它设定 ListView 的 cacheBuffer，跨行图在锚点行滚出视口后仍保持可见。
    Q_PROPERTY(int  maxSpanReach     READ maxSpanReach                         NOTIFY lineCountChanged)
    Q_PROPERTY(int  frameMs          READ frameMs          WRITE setFrameMs    NOTIFY frameMsChanged)
    Q_PROPERTY(QString inputKind     READ inputKind                            NOTIFY waitingInputChanged)
    Q_PROPERTY(bool inputNoFocus READ inputNoFocus NOTIFY waitingInputChanged)
    Q_PROPERTY(bool anyKeyInput READ anyKeyInput NOTIFY waitingInputChanged)
    Q_PROPERTY(bool stringInput READ stringInput NOTIFY waitingInputChanged)
    Q_PROPERTY(bool acceptsIntegerButtons READ acceptsIntegerButtons NOTIFY waitingInputChanged)
    Q_PROPERTY(bool acceptsStringButtons READ acceptsStringButtons NOTIFY waitingInputChanged)
    Q_PROPERTY(bool waitingInput     READ waitingInput                         NOTIFY waitingInputChanged)
    Q_PROPERTY(QString queuedInputKind READ queuedInputKind NOTIFY waitingInputChanged)
    // Both flags remain usable between waits in the same timed input series.
    Q_PROPERTY(bool acceptsTextboxInput READ acceptsTextboxInput NOTIFY waitingInputChanged)
    Q_PROPERTY(bool primitiveInput READ primitiveInput NOTIFY waitingInputChanged)
    // 本次等待是否开了鼠标输入（INPUT/INPUTS 族第 2 实参）。
    // QML 用它决定按钮是否接受右/中键 —— 没开鼠标输入时右中键不该选中按钮。
    Q_PROPERTY(bool mouseInputEnabled READ mouseInputEnabled                   NOTIFY waitingInputChanged)
    // C# InputRequest.OneInput（ONEINPUT/ONEINPUTS/TONEINPUT/TONEINPUTS）：
    // 单字符即时提交 —— 收到第一个字符就结束等待，不需要回车。
    Q_PROPERTY(bool oneInput READ oneInput NOTIFY waitingInputChanged)
    Q_PROPERTY(QQuickWindow* presentationWindow READ presentationWindow
               WRITE setPresentationWindow NOTIFY framePacingAttachedChanged)
    Q_PROPERTY(bool framePacingAttached READ framePacingAttached NOTIFY framePacingAttachedChanged)
    // 画面/状态版本号（帧抓取、限时输入交付检测用）。注意：**不是**按钮可点击
    // 世代的判据 —— C# 用 newButtonGeneration / lastButtonGeneration 两个计数器，
    // 点击只认 lastButtonGeneration；把它和画面版本混成一个会在「提交了非法值，
    // 脚本原地重等同一句 INPUT」时把整屏按钮误判为过期。
    Q_PROPERTY(quint64 generation    READ generation                           NOTIFY generationChanged)
    // 可点击世代（C# lastButtonGeneration）：区块的 generation 与它相等才可点。
    Q_PROPERTY(quint64 clickableGeneration READ clickableGeneration           NOTIFY clickableGenerationChanged)
    // 逻辑网格列/行数：**不是**常量。装载配置后会按「窗口宽 ÷ 单元格宽」重算
    // （eraTW 是 175 列，代码默认只有 80）。若声明为 CONSTANT，QML 会一直用旧值
    // 换算像素格子，而 C++ 给出的区块坐标已按新网格计算，两者比例不一致
    // ——表现就是「内容比窗口宽/高出一倍，只能看见一半」。
    Q_PROPERTY(int gridColumns READ gridColumns NOTIFY gridChanged)
    Q_PROPERTY(int gridRows READ gridRows NOTIFY gridChanged)
    Q_PROPERTY(int stageRows READ stageRows NOTIFY gridChanged)
    Q_PROPERTY(bool stageInputRowReserved READ stageInputRowReserved WRITE setStageInputRowReserved NOTIFY gridChanged)
    Q_PROPERTY(int stageCanvasRows READ stageCanvasRows WRITE setStageCanvasRows NOTIFY gridChanged)
    // 本体即行模型（QML ListView 直接用；CONSTANT：指针生命周期 = 后端本身）
    Q_PROPERTY(QAbstractListModel* lineModel READ lineModel CONSTANT)
    Q_PROPERTY(QAbstractItemModel* historyModel READ historyModel CONSTANT)
    Q_PROPERTY(QAbstractItemModel* stageModel READ stageModel CONSTANT)
    Q_PROPERTY(QAbstractItemModel* documentModel READ documentModel CONSTANT)
    Q_PROPERTY(QVariantList documentImageBlocks READ documentImageBlocks NOTIFY stageImageBlocksChanged)
    Q_PROPERTY(QVariantList documentBackImageBlocks READ documentBackImageBlocks NOTIFY stageImageBlocksChanged)
    // 舞台打印图层：独立于 ListView 行委托，保存来源行及完整图片参数。
    // **画在正文之上**的那一半（普通 `<img>`、depth <= 0 的 div 图片）。
    Q_PROPERTY(QVariantList stageImageBlocks READ stageImageBlocks NOTIFY stageImageBlocksChanged)
    // 同一批图片里 **画在正文之下** 的那一半：`<div depth='N'>`（N > 0）里的图片。
    // C# 逐个 depth 降序绘制，正的 depth 排在正文（depth 0）之前，所以拠点地图
    // 的底图（10）/ 路径图（3）在正文下面、节点文字（1）压在上面。一个图层做不到
    // 「一半在上一半在下」，所以拆成两层（QML 里 z 分别为 5 与 -0.5）。
    Q_PROPERTY(QVariantList stageBackImageBlocks READ stageBackImageBlocks NOTIFY stageImageBlocksChanged)
    Q_PROPERTY(int stageStart READ stageStart NOTIFY stageChanged)
    Q_PROPERTY(bool stageMode READ stageMode WRITE setStageMode NOTIFY stageChanged)
    Q_PROPERTY(bool bitmapCacheEnabled READ bitmapCacheEnabled NOTIFY renderingChanged)
    Q_PROPERTY(int textDrawingMode READ textDrawingMode NOTIFY renderingChanged)
    Q_PROPERTY(int skiaImageQuality READ skiaImageQuality NOTIFY renderingChanged)
    Q_PROPERTY(int skiaFontHinting READ skiaFontHinting NOTIFY renderingChanged)
    Q_PROPERTY(int skiaFontEdging READ skiaFontEdging NOTIFY renderingChanged)
    Q_PROPERTY(bool strictFontFallback READ strictFontFallback NOTIFY renderingChanged)
    // ---- 工具提示样式（C# TOOLTIP_* 族；WinForms ToolTip 的 InitialDelay /
    //      AutoPopDelay / AutoPopDelay / Font / TextFormatFlags / OwnerDraw）----
    // QML 侧把这些绑到**共享 ToolTip 实例**（Qt 文档 qml-qtquick-controls-tooltip
    // 的「Attached Tool Tips」：附加 ToolTip 共用一个实例，delay/timeout 逐项存）。
    Q_PROPERTY(QString toolTipFontFamily READ toolTipFontFamily NOTIFY toolTipStyleChanged)
    Q_PROPERTY(int  toolTipPointSize READ toolTipPointSize NOTIFY toolTipStyleChanged)  // 0 = 用默认字号
    Q_PROPERTY(int  toolTipDelay     READ toolTipDelay     NOTIFY toolTipStyleChanged)  // ms
    Q_PROPERTY(int  toolTipDuration  READ toolTipDuration  NOTIFY toolTipStyleChanged)  // ms；<0 = 不自动隐藏
    Q_PROPERTY(int  toolTipFormat    READ toolTipFormat    NOTIFY toolTipStyleChanged)  // WinForms TextFormatFlags
    Q_PROPERTY(bool toolTipCustom    READ toolTipCustom    NOTIFY toolTipStyleChanged)  // OwnerDraw 开关
    Q_PROPERTY(bool toolTipImage     READ toolTipImage     NOTIFY toolTipStyleChanged)  // 内容是 G 图像 id
    Q_PROPERTY(QColor toolTipForeColor READ toolTipForeColor NOTIFY toolTipStyleChanged)
    Q_PROPERTY(QColor toolTipBackColor READ toolTipBackColor NOTIFY toolTipStyleChanged)
    // ---- SETBGIMAGE 族（C# ConsoleBackground：贴在文字后面的背景图列表）----
    // [{name, depth, alpha}]，深度降序（C# AddBackgroundImage 的排序 +
    // BakeBackground 从头往后画 -> 深度大的在底下）；QML 按序叠放即得同一结果。
    Q_PROPERTY(QVariantList backgroundImages READ backgroundImages NOTIFY backgroundImagesChanged)
    Q_PROPERTY(QVariantList imageLayers READ imageLayers NOTIFY imageLayersChanged)
    Q_PROPERTY(qint64 imageLayerTrimmedRows READ imageLayerTrimmedRows NOTIFY lineCountChanged)
    // ---- HTML_PRINT_ISLAND（C# _htmlElementList：完全独立的 HTML 层）----
    // [{blocks: [...]}]：每岛行一组已摊平区块（与正文行同一 ConsoleBlock 形状），
    // QML 从渲染区顶端 y=0 起按行高排列，不随正文滚动。
    Q_PROPERTY(QVariantList htmlIsland READ htmlIsland NOTIFY htmlIslandChanged)

public:
    enum Roles {
        BlocksRole = Qt::UserRole + 1,   // QVariantList：该行的最小单位区块列表
        LineIndexRole,                   // int：行号（= 模型行 = 缓冲下标）
        SpanRowsRole,                    // int：该行最高的区块行距（立絵 = 跨行数）
        TextBackgroundRole,
    };

    explicit ConsoleBackend(QObject* parent = nullptr);
    using Publication = std::function<void(ConsoleBackend&)>;
    void setPublicationSink(std::function<void(Publication)> sink);
    bool waitsForInputPresentation() const { return framePacingAttached() || bool(m_publicationSink); }
    void setPublicationConsumer(bool consumer) { m_publicationConsumer = consumer; }
    Publication preparePublication();
    [[nodiscard]] QStringList publicationSprites() const { return m_publicationSprites.values(); }
    [[nodiscard]] QString submissionSpelling() const { return m_submittedText; }
    void adoptTimers();
    using Command = std::function<void(ConsoleBackend&)>;
    void setCommandSink(std::function<void(Command)> sink) { m_commandSink = std::move(sink); }
    void setExternalPerf(std::function<QString()> read) { m_externalPerf = std::move(read); }
    void setPublicationDrain(std::function<void()> drain) { m_publicationDrain = std::move(drain); }
    void publishInputSpelling(const QString& spelling) { m_submittedText = spelling; m_inputSubmitted = true; }

    [[nodiscard]] QAbstractItemModel* historyModel() { return &m_historyModel; }
    [[nodiscard]] QAbstractItemModel* stageModel() { return &m_stageSnapshot; }
    [[nodiscard]] QAbstractItemModel* documentModel() { return &m_documentSnapshot; }
    [[nodiscard]] QVariantList documentImageBlocks() const { return documentImages(false); }
    [[nodiscard]] QVariantList documentBackImageBlocks() const { return documentImages(true); }
    // Published image index queried by QML, including anchors outside the view
    // whose pixel rectangles overlap it. Bounds are document row coordinates.
    Q_INVOKABLE QVariantList imageBlocksInRange(double first, double last, bool behind) const;
    [[nodiscard]] QVariantList stageImageBlocks() const { return m_stageImageBlocks; }
    [[nodiscard]] QVariantList stageBackImageBlocks() const { return m_stageBackImageBlocks; }
    [[nodiscard]] int stageStart() const { return m_stageStart; }
    [[nodiscard]] bool stageMode() const { return m_stageMode; }
    void setRedraw(qint64 mode);
    [[nodiscard]] qint64 currentRedraw() const { return m_autoRedraw ? 1 : 0; }
    [[nodiscard]] bool bitmapCacheEnabled() const { return m_bitmapCacheEnabled; }
    void setBitmapCacheEnabled(bool enabled);
    void setTextBackground(const QColor& color);
    void clearTextBackground();
    [[nodiscard]] QColor textBackground() const { return m_textBackground; }
    [[nodiscard]] int textDrawingMode() const { return m_textDrawingMode; }
    void setTextDrawingMode(int mode);
    [[nodiscard]] int skiaQuality(int type) const;
    [[nodiscard]] int skiaImageQuality() const { return m_skiaImageQuality; }
    [[nodiscard]] int skiaFontHinting() const { return m_skiaFontHinting; }
    [[nodiscard]] int skiaFontEdging() const { return m_skiaFontEdging; }
    void setSkiaQuality(int quality, int hinting, int edging);
    [[nodiscard]] bool strictFontFallback() const { return m_strictFontFallback; }
    void setStrictFontFallback(bool enabled);
    void setStageMode(bool on) { if (m_commandSink) { m_commandSink([on](ConsoleBackend& t) { t.setStageMode(on); }); return; } if (m_stageMode == on) return; m_stageMode = on; requestRefresh(true); emit stageChanged(); }

    // ---- 工具提示样式（TOOLTIP_SET*：C# EmueraConsole.SetToolTip*）----
    [[nodiscard]] QString toolTipFontFamily() const { return m_toolTipFontFamily; }
    [[nodiscard]] int  toolTipPointSize() const { return m_toolTipPointSize; }
    [[nodiscard]] int  toolTipDelay() const { return m_toolTipDelay; }
    [[nodiscard]] int  toolTipDuration() const { return m_toolTipDuration; }
    [[nodiscard]] int  toolTipFormat() const { return m_toolTipFormat; }
    [[nodiscard]] bool toolTipCustom() const { return m_toolTipCustom; }
    [[nodiscard]] bool toolTipImage() const { return m_toolTipImage; }
    [[nodiscard]] QColor toolTipForeColor() const { return m_toolTipForeColor; }
    [[nodiscard]] QColor toolTipBackColor() const { return m_toolTipBackColor; }
    // 字体/字号（TOOLTIP_SETFONT / TOOLTIP_SETFONTSIZE）
    // C# 的 tooltip_fontsize 是 `new Font(name, size)`（GraphicsUnit.Point），
    // 所以字号是**磅**；QML 侧写到 ToolTip 的 font.pointSize。
    void setToolTipFontFamily(const QString& family) { const QString f = family.trimmed(); if (m_toolTipFontFamily == f) return; m_toolTipFontFamily = f; emit toolTipStyleChanged(); }
    void setToolTipPointSize(int pointSize) { const int size = pointSize > 0 ? pointSize : 0; if (m_toolTipPointSize == size) return; m_toolTipPointSize = size; emit toolTipStyleChanged(); }
    // 延迟/持续时间（TOOLTIP_SETDELAY / TOOLTIP_SETDURATION）
    void setToolTipDelay(int delayMs) { if (m_toolTipDelay == delayMs) return; m_toolTipDelay = delayMs; emit toolTipStyleChanged(); }
    void setToolTipDuration(int durationMs) { if (m_toolTipDuration == durationMs) return; m_toolTipDuration = durationMs; emit toolTipStyleChanged(); }
    // 对齐/换行（TOOLTIP_FORMAT；WinForms TextFormatFlags 位掩码）
    void setToolTipFormat(int flags) { if (m_toolTipFormat == flags) return; m_toolTipFormat = flags; emit toolTipStyleChanged(); }
    // OwnerDraw 总开关（TOOLTIP_CUSTOM）与「内容是 G 图像」（TOOLTIP_IMG）
    void setToolTipCustom(bool on) { if (m_toolTipCustom == on) return; m_toolTipCustom = on; emit toolTipStyleChanged(); }
    void setToolTipImage(bool on) { if (m_toolTipImage == on) return; m_toolTipImage = on; emit toolTipStyleChanged(); }
    // 前景/背景色（TOOLTIP_SETCOLOR）
    void setToolTipColors(const QColor& fore, const QColor& back);
    // BREAKBUTTON：作废屏上全部按钮（C# forceUpdateGeneration — 世代号自增即可，
    // 旧按钮的 generation 不再等于当前值，点击被忽略）
    void breakButtons();

    // ---- SETBGIMAGE 族（C# EmueraConsole.AddBackgroundImage / 背景列表）----
    void addBackgroundImage(const QString& name, int depth, int alpha);
    void clearBackgroundImages();
    void removeBackgroundImage(const QString& upperName);
    [[nodiscard]] QVariantList backgroundImages() const;
    void addImageLayer(const emuera::extension::ImageLayer& layer);
    void clearImageLayers(std::optional<qint64> depth = std::nullopt);
    [[nodiscard]] bool hasImageLayer(qint64 depth) const;
    [[nodiscard]] qint64 imageLayerLineY(qint64 line) const;
    [[nodiscard]] QVariantList imageLayers() const;
    [[nodiscard]] qint64 imageLayerTrimmedRows() const { return m_imageLayerTrimmedRows; }

    // ---- HTML_PRINT_ISLAND（C# PrintHTMLIsland / _htmlElementList）----
    // 与正文完全独立的 HTML 层：借用同一走片循环（renderTemplate），但行提交
    // 进 m_islandLines（不进正文缓冲、不发模型信号）；CLEAR 清空。
    void printHtmlIsland(const PrintTemplate& markup);
    void clearHtmlIsland();
    [[nodiscard]] QVariantList htmlIsland() const;

    // ---- QAbstractListModel ----
    [[nodiscard]] int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index,
                                int role = Qt::DisplayRole) const override;
    [[nodiscard]] QHash<int, QByteArray> roleNames() const override;
    [[nodiscard]] QAbstractListModel* lineModel() { return this; }

    // ---- 只读属性 ----
    [[nodiscard]] int  lineCount() const { return m_buffer.count(); }
    [[nodiscard]] int  logicalLineCount() const { return m_buffer.logicalLineCount(); }
    [[nodiscard]] int  maxSpanReach() const { return m_maxSpanReach; }
    [[nodiscard]] int  frameMs() const { return m_frameMs; }
    [[nodiscard]] QString inputKind() const { return m_inputKind; }
    [[nodiscard]] QString queuedInputKind() const { return hasQueuedInput() ? m_inputSeriesKind : QString(); }
    [[nodiscard]] bool acceptsTextboxInput() const;
    [[nodiscard]] bool primitiveInput() const;
    [[nodiscard]] bool inputNoFocus() const { return m_inputNoFocus; }
    [[nodiscard]] bool anyKeyInput() const;
    [[nodiscard]] bool stringInput() const;
    [[nodiscard]] bool oneInput() const;
    [[nodiscard]] bool framePacingAttached() const { return m_presentationWindow != nullptr; }
    [[nodiscard]] QQuickWindow* presentationWindow() const { return m_presentationWindow; }
    void setPresentationWindow(QQuickWindow* window);
    // Acknowledge a presentation request for the current input snapshot.
    Q_INVOKABLE void notifyFramePresented(quint64 generation = 0);
    // ---- 输入类型 ↔ 按钮类型的裁决（**唯一事实**）----------------------------
    // C# EmueraConsole.SelectedString（任意类型按钮都接受，整数按钮交
    // Input.ToString()）/ SelectedInteger（只在字符串按钮上返回 null）。
    // clickAt 裁决当前等待，QML 属性还允许在连续限时输入之间排队。
    [[nodiscard]] bool buttonValueAccepted(bool isIntegerButton) const;
    [[nodiscard]] bool acceptsIntegerButtons() const { return canQueueButton(true); }
    [[nodiscard]] bool acceptsStringButtons() const { return canQueueButton(false); }
    [[nodiscard]] bool waitingInput() const { return m_waitingInput; }
    [[nodiscard]] bool mouseInputEnabled() const { return m_mouseInput; }
    [[nodiscard]] quint64 generation() const { return m_generation; }
    [[nodiscard]] quint64 clickableGeneration() const { return m_lastGeneration; }
    // 世代状态快照（D-Bus 调试用）：把 C# 的两个计数器与两个粘滞标志一次说清。
    [[nodiscard]] QString generationDebug() const;
    [[nodiscard]] int gridColumns() const { return m_layout.gridColumns(); }
    [[nodiscard]] int gridRows() const { return m_layout.gridRows(); }
    // 舞台可见**行数**（不是网格行数）。C# EmueraConsole.OnPaint：
    //   pointY = MainPicBox.Height - LineHeight，逐行往上退，最后一行贴画布底；
    // 画布高 = 窗口高 - 一行（最底那一条带子是 richTextBox1）——
    // 所以「看得见的行数」= ceil(画布高 / 行高) = (窗口高 - 1) / 行高（整数除法），
    // 首行可以只露出一部分（本配置 851/14 = 60 行，首行露出 12px）。
    // 窗口高正好是行高整数倍时它会比 gridRows 少一行 —— C# 那边首行整行落在
    // 画布外，同样看不见，所以这个差值是真实的。
    [[nodiscard]] int stageRows() const {
        return qMax(1, (m_stageInputRowReserved && m_stageCanvasRows > 0)
                           ? m_stageCanvasRows : m_layout.gridRows());
    }
    [[nodiscard]] bool stageInputRowReserved() const { return m_stageInputRowReserved; }
    void setStageInputRowReserved(bool reserved);
    // 画布能看到几行（由 EraEngine::syncConsoleGrid 从窗口高/行高推导后注入）
    [[nodiscard]] int stageCanvasRows() const { return m_stageCanvasRows; }
    void setStageCanvasRows(int rows);
    [[nodiscard]] int lineHeight() const { return m_lineHeight; }
    [[nodiscard]] int fontSize() const { return m_layout.fontSize(); }
    // 独立后端默认不折行；EraEngine 启用普通 PRINT 折行，单行输出单独绕过。
    void setWrappingEnabled(bool on) { m_wrapLines = on; }
    [[nodiscard]] bool wrappingEnabled() const { return m_wrapLines; }

    // ---- 显示写入接口（对齐 C# EmueraConsole.Print）----
    Q_INVOKABLE void print(const QString& text);                  // 追加文本（不换行）
    // PRINTC seals the cell separately so automatic buttons cannot absorb adjacent PRINTs.
    void printCell(const QString& text, bool defaultColor = false, int columns = 0, qsizetype padding = 0);
    [[nodiscard]] QString fillLine(const QString& pattern, int columns) const {
        return m_layout.fillLine(pattern, m_style, columns);
    }
    void printSingleLine(const QString& text, bool defaultColor = false, bool temporary = false);
    void printContinuing(const QString& text);
    Q_INVOKABLE void printPlain(const QString& text);             // 整段不可点击（PRINTPLAIN）
    // PRINTD 系（C# IsPrintDFunction / EmueraConsole.Style 的「SETCOLOR を無視」）：
    // 这一行用 Config.ForeColor（QML 的 root.foreColor），字体样式/字体名照旧；
    // 已设定的 SETCOLOR 状态**不改**（后续普通 PRINT 仍用它）。
    Q_INVOKABLE void printIgnoringSetColor(const QString& text);
    Q_INVOKABLE void newline();                                   // 结束当前行（flush）
    Q_INVOKABLE void printButton(const QString& text, qint64 value, const QString& tooltip = QString());
    Q_INVOKABLE void printButtonStr(const QString& text, const QString& value, const QString& tooltip = QString());
    void printButtonCell(const QString& text, const QVariant& value, int columns, qsizetype padding);
    // 内联图（C# PrintImg / <img>）：只给资源名与目标像素尺寸，QML 侧 Image 自己加载
    Q_INVOKABLE bool hasPinnedImage(const QString& resourceName) const;
    Q_INVOKABLE QRectF spritePaintRect(const QString& resourceName, qreal width, qreal height) const;
    Q_INVOKABLE void printImage(const QString& resourceName, int width = 0, int height = 0, int ypos = 0);
    // 资源名解析不到（<img src>/PRINTIMG 打了不存在或拼错的资源）时的留痕。
    // 名字之外**不**携带位置：位置是引擎的事实（EraEngine 从 m_parseTable 取）。
    void reportMissingImage(const QString& resourceName);
    // 图形（C# PrintShape / <shape>）：type ∈ space/rect/polygon，param 为百分比
    Q_INVOKABLE void printShape(const QString& type, const QList<int>& params);
    void printGraphicShape(PrintGraphicKind kind, const QList<int>& params);
    // OUTPUTLOG（C# Console.OutputLog）：把全部显示行文本写进 path
    Q_INVOKABLE bool outputLog(const QString& path) const;
    // 按物理显示行索引读取文本（含折行续行）。
    Q_INVOKABLE QString lineText(int lineNo) const;
    // Qt 移植的 GETDISPLAYLINE 保留逻辑行索引；C# 参考实现按物理行下标取值。
    [[nodiscard]] QString displayLineText(int lineNo) const;
    // Buttons in the current generation, including divs and the pending print line.
    [[nodiscard]] bool hasEnabledButton(bool integersOnly = false) const;
    [[nodiscard]] bool acceptsInputValue(qint64 value) const;
    [[nodiscard]] bool acceptsInputValue(const QString& value) const;
    // HTML_GETPRINTEDSTR：已提交逻辑行回读；HTML_POPPRINTINGSTR：取出未提交打印缓冲。
    Q_INVOKABLE QString htmlPrintedStr(int lineNo) const;
    Q_INVOKABLE QString htmlPopPrintingStr();
    // LINEISEMPTY（C# Console.EmptyLine）：当前打印缓冲是否为空
    Q_INVOKABLE bool currentLineEmpty() const;
    Q_INVOKABLE void clearLines(int n);                           // CLEARLINE（按逻辑行数删）
    Q_INVOKABLE void clearAll();
    Q_INVOKABLE void setAlignment(ConsoleAlign align);
    Q_INVOKABLE void setColor(const QColor& color);
    Q_INVOKABLE void resetColor();
    // SETBGCOLOR / RESETBGCOLOR（文字背景色）
    Q_INVOKABLE void setBgColor(const QColor& color);
    Q_INVOKABLE void resetBgColor();
    // Applies to future spans; pending spans retain their captured style.
    Q_INVOKABLE void setFontName(const QString& fontName);
    Q_INVOKABLE void setDefaultFontName(const QString& fontName);
    Q_INVOKABLE void setFontStyle(bool bold, bool italic, bool underline, bool strike);

    void printTemplate(const PrintTemplate& output);
    // HTML_PRINT 缓冲模式将 HTML 段追加到 PRINT 共用的待提交行。
    void printTemplateBuffered(const PrintTemplate& output);
    void printTemplateCell(const PrintTemplate& output, bool alignRight, int columns, qint64 widthPx);
    Q_INVOKABLE void flush();                 // 立即发布，供 headless / 测试显式推进帧
    void requestRefresh(bool force = false); // GUI 合并发布，headless 立即发布
    Q_INVOKABLE void tick();                  // 帧节拍：脏则 flush

    // 历史保留行数（GuiManager 的 MaxLog）；缩小容量会从头部丢最旧的行
    Q_INVOKABLE void setMaxLog(int lines);
    [[nodiscard]] int maxLog() const { return m_buffer.capacity(); }

    // ---- 排版参数（GuiManager / 配置接线）----
    Q_INVOKABLE void setFontSize(int px);
    Q_INVOKABLE void setTabWidth(int columns);
    // 逻辑网格（脚本看到的列/行数）——由引擎按配置窗口与字号设定，装载后不变；
    // 没有「随窗口像素重排」的入口（窗口缩放是 QML 舞台的等比 transform）
    Q_INVOKABLE void setGridColumns(int columns);
    Q_INVOKABLE void setGridRows(int rows);
    // 行高（GuiManager 的 LineHeight）
    Q_INVOKABLE void setLineHeight(int px);

    // ---- 诊断（test_cli :geometry / D-Bus /debug；返回「当前屏幕」的扁平区块）----
    Q_INVOKABLE QVariantList screenBlocks() const;
    Q_INVOKABLE QVariantList lineBlocks(int row) const;
    // 性能诊断（摊平耗时/模型信号计数；appemuera 的 D-Bus /debug 读取）
    Q_INVOKABLE QString perfReport() const;
    Q_INVOKABLE void resetPerfCounters();

    // ---- 输入桥接 ----
    // defaultValue：本次等待的缺省值（C# InputRequest.HasDefValue/DefIntValue/
    // DefStrValue）。空回车时用它；无缺省则**忽略**这次回车（继续等输入）。
    // mouseInput：C# InputRequest.MouseInput（INPUT/INPUTS 族第 2 实参）。true 时
    // 点击按钮除提交按钮值外，还要把按键号交给脚本（RESULT:1）。
    // lineKey：本次等待所在脚本行（`文件:行号`）。C# newGeneration() 用
    // `process.getCurrentLine != lastInputLine` 判定「是不是换到另一个输入点」；
    // 同一句 INPUT 原地重等（ASK_YN 非法值循环）时不能作废旧按钮。空 = 未知，
    // 按「换了输入点」处理（保守作废旧按钮）。
    void notifyInputRequested(const QString& kind, const QVariant& defaultValue = QVariant(),
                              bool mouseInput = false, const QString& lineKey = QString(),
                              bool noFocus = false, bool timed = false);
    void notifyInputRequested(InstructionToken token, const QString& kind,
                              const QVariant& defaultValue = QVariant(), bool mouseInput = false,
                              const QString& lineKey = QString(), bool noFocus = false, bool timed = false,
                              quint64 timedWait = 0);
    void notifyInputDone();
    void setInputMacroEnabled(bool enabled) { m_inputMacroEnabled = enabled; }
    void queueSequenceInput(const QString& text);
    void clearSequenceInput();
    void resetQueuedInput();
    int animeTimer() const { return m_animeTimer.isActive() ? m_animeTimer.interval() : 0; }
    void setAnimeTimer(int milliseconds);
    // C# private EmueraConsole.cs:1087-1089 Print(str); PrintFlush(false):
    // successful value input echoes before script resume. Text submissions retain
    // their original spelling; direct hosts pass the accepted value as text.
    // Timeouts (:874-885) bypass MainWindow.updateInputs, so do not clear text.
    // WAIT/ANYKEY and INPUTMOUSEKEY have no value echo.
    void notifyInputCommitted(const QString& acceptedText = QString(), bool clearTextbox = true);

    // ---- EE 文本框（GETTEXTBOX / SETTEXTBOX）--------------------------------
    // C# 直接读写主窗口输入框（MainWindow.ChangeTextBox / TextBox.Text）。
    // 本移植把「输入栏当前文本」放在控制台后端：SETTEXTBOX 整体替换（返回 1），
    // GETTEXTBOX 读回；QML 侧输入栏绑到本值（textboxTextChanged）。
    Q_INVOKABLE QString textboxText() const { return m_textboxText; }
    Q_INVOKABLE void setTextboxText(const QString& text);
    // UI-owned edits/clears update GETTEXTBOX without replaying a script preset.
    Q_INVOKABLE void updateTextboxText(const QString& text);
    [[nodiscard]] QRect textboxRect() const { return m_textboxRect; }
    [[nodiscard]] bool atDisplayEnd() const { return m_atDisplayEnd; }
    Q_INVOKABLE void setTextboxViewport(int clientWidth, int clientHeight, int textboxHeight);
    Q_INVOKABLE void moveTextbox(int x, int y, int width);
    Q_INVOKABLE void resumeTextbox();
    void setAtDisplayEnd(bool atEnd);
    // All pointer producers use document coordinates (fractional row/column).
    Q_INVOKABLE void updatePointer(double row, double col);
    Q_INVOKABLE QString pointingButton() const { return m_pointingButton; }
    Q_INVOKABLE void setPointerViewport(double firstRow);
    Q_INVOKABLE void updateViewportPointer(double x, double y);

    // REUSELASTLINE（C# PrintTemporaryLine）：单行输出并标记「一時行」——
    // 下一个显示行输出会**替换**它（C# addDisplayLine 的 LastLineIsTemporary）。
    // DQPRINT 逐字动画靠它把整句动画在一行内完成。
    void notifyReuseLastLine(const QString& text);
    // ---- QML 调用 ----
    // mouseButton：1=左 2=右 3=中（Qt MouseEvent.button）。qtModifiers：同一次
    // 事件的 Qt 修饰键（MouseEvent.modifiers），在 C++ 边界换算成 C# 的修饰位。
    // 只有本次等待开了鼠标输入（C# InputRequest.MouseInput，见
    // notifyInputRequested）才会交付 RESULT:1/2/3、RESULTS:1。
    // segmentIndex 传 -1（或指向非按钮段）= 点在空白处，走私家版 fork
    // `emuera.em/.../Forms/MainWindow.cs:664-694` 的分支（写 RESULT:1/2，
    // 字符串等待提交空串，并清掉等待的超时；整数等待仍因空串解析失败而继续等待）。
    // QML presses carry the published block identity; reject stale snapshots
    // before interpreting their row/segment address or writing mouse results.
    Q_INVOKABLE void clickBlock(const QVariantMap& block, int mouseButton = 1,
                                int qtModifiers = 0);
    Q_INVOKABLE void queueBlockClick(const QVariantMap& block, int mouseButton);
    Q_INVOKABLE void queueBlankClick(int mouseButton, int qtModifiers);
    Q_INVOKABLE void queueAnyKey();
    Q_INVOKABLE void queueMouseKey(int type, int r1, int r2, int r3, int r4);
    Q_INVOKABLE void queueQtKey(int qtKey, int qtModifiers);
    Q_INVOKABLE void queueTextboxEntry(const QString& text, bool titleActive);
    Q_INVOKABLE void queueTextboxText(const QString& text);
    Q_INVOKABLE void clickAt(int lineIndex, int segmentIndex, int mouseButton = 1,
                             int qtModifiers = 0);
    // Empty canvas has no model row; share blank-input rules with clickAt.
    Q_INVOKABLE void clickBlank(int mouseButton, int qtModifiers);
    // 按钮命中后的提交形态（clickAt 专用）：由**等待的输入类型**决定，
    // 不由按钮形态决定 —— 字符串型等待收到整数按钮时交十进制文本。
    void submitButton(const ConsoleSegment& button);
    Q_INVOKABLE void submitMouseKey(int type, int r1, int r2, int r3, int r4);
    // fork MainWindow.cs:1154-1167 的等待期间修饰键记录。KeyDown 只在
    // 鼠标输入等待中生效；KeyUp 清空当前记录。
    Q_INVOKABLE void notifyKeyDown(int qtModifiers);
    Q_INVOKABLE void notifyKeyUp(int qtModifiers = 0);
    // QML 键盘入口：直接上报 Qt 键码与 Qt 修饰符（KeyEvent.key /
    // KeyEvent.modifiers），由 C++ 的键码模型（GameView/key_map.h）换算成
    // INPUTMOUSEKEY 期待的 Emuera 键码 —— QML 不再硬编码任何数字键码。
    // 等价于 submitMouseKey(3, keyCode, keyData, 0, 0)（对齐 C# PressPrimitiveKey）。
    Q_INVOKABLE void submitQtKey(int qtKey, int qtModifiers);
    Q_INVOKABLE void submitInput(qint64 value);
    Q_INVOKABLE void submitInputString(const QString& value);
    // 提交（整数型等待）。text 为空时按 C# doInputToEmueraProgram 处理：
    //   有缺省值 -> 交缺省值；没有 -> **忽略**（不交付，继续等）；
    //   非空但解析不出整数 -> 同样忽略。
    // 以前 QML 直接交 `parseInt(text)||0`，空回车会变成 RESULT=0 ——
    // eraTW 外出列表里 0 == MAIN_MAP 就是「从外面回家」=「没操作就自动返回」。
    Q_INVOKABLE void submitTextboxText(const QString& text);
    Q_INVOKABLE void submitIntegerText(const QString& text);
    // 提交（字符串型等待）：空串同样按缺省值规则处理。
    Q_INVOKABLE void submitStringText(const QString& text);
    // WAIT/WAITANYKEY/FORCEWAIT/ANYKEY：点击控制台任意处或回车即继续
    //（对齐 C# IsWaitingEnterKey 的鼠标/按键裁决）
    Q_INVOKABLE void submitAnyKey();

    // ---- 滚动请求（所有权在 QML 视图；C++/D-Bus/菜单只能请求）----
    Q_INVOKABLE void requestScrollBy(int lines) { emit scrollRequested(lines); }
    Q_INVOKABLE void requestScrollToBottom() { emit scrollToBottomRequested(); }

    // 供 C++/测试
    ConsoleBuffer& buffer() { return m_buffer; }
    const ConsoleBuffer& buffer() const { return m_buffer; }
    [[nodiscard]] const ConsoleLayout& layout() const { return m_layout; }
    [[nodiscard]] QString currentLineText() const;   // 未 flush 的当前行文本（调试）
    // C# EmueraConsole.LastLineIsTemporary：尾部已提交行是否为一时行。
    [[nodiscard]] bool lastLineIsTemporary() const;
    // C# EmueraConsole.LastLineIsEmpty：已提交末行没有可见文本。
    [[nodiscard]] bool lastLineIsEmpty() const;

public slots:
    void setFrameMs(int ms);

signals:
    void toolTipStyleChanged();
    void backgroundImagesChanged();
    void imageLayersChanged();
    void stageImageBlocksChanged();
    // 运行期精灵的像素变了（GDRAWSPRITE/GFILLRECTANGLE…）。
    // QML 的 image:// 有 URL 级缓存，收到本信号后要主动重载对应 <img>。
    void spriteImagesChanged(const QStringList& names);
    void htmlIslandChanged();
    void gridChanged();
    void lineCountChanged();
    void cleared();
    void frameMsChanged();
    void generationChanged();
    // 可点击世代变化（新按钮 / BREAKBUTTON / 换输入点）。QML 的 clickable 绑定它。
    void clickableGenerationChanged();
    void stageChanged();
    void inputRequested(const QString& kind);
    void consoleCommandEntered(console_command::Action action, const QString& command);
    // 一次**鼠标**点击的变量交付：mouseButton 1=左 2=右 3=中；
    // modifierBits 是 C# 的修饰位（见 KeyMap::emuModifierBits）；
    // buttonString 是这次点击的 SelectedString（没点到按钮时为空）；
    // hitButton 区分 C# 的两个分支：
    //   true  = fork MainWindow.cs:633-663（str != null，点了按钮）：
    //           RESULT:3=0、RESULT:2 只在有按键记录时写（含 0）、RESULT:1、RESULTS:1；
    //   false = fork MainWindow.cs:664-694（str == null，点在空白处）：
    //           RESULT:1、RESULT:2 无条件写，RESULTS:1 不动。
    // hasModifierState 对应 C# nullable Keys 的非 null；数值 0 也是有效记录。
    // 空白分支直接使用鼠标事件修饰位，始终有值。
    void mouseButtonClicked(int mouseButton, int modifierBits, const QString& buttonString,
                            bool hitButton, bool hasModifierState);
    // H1：空白点击清除状态机的限时等待；不代表输入已经提交。
    void timedWaitCancelRequested();
    void waitingInputChanged();
    void mouseKeySubmitted(int type, int r1, int r2, int r3, int r4);
    void sequenceSkipChanged(bool skipping);
    void inputSubmitted(qint64 value);
    void inputSubmittedString(const QString& value);
    // 区块生成时资源解析不到（pinImage 失败）。消费点：EraEngine 的连接
    // （拼当前执行位置 + 去重后写运行期日志）。装载期告警**不**收这条。
    void imageResolutionFailed(const QString& resourceName);
    // CLEARTEXTBOX：QML 输入栏清空请求（C# Console.ClearTextBox）
    void clearTextBoxRequested();
    // EE SETTEXTBOX：输入栏整体替换为指定文本（C# MainWindow.ChangeTextBox）
    // —— QML 侧输入栏据此更新显示（引擎侧状态见 textboxText()）
    void textboxTextChanged(const QString& text);
    void textboxRectChanged();
    void atDisplayEndChanged();
    // 滚动请求（D-Bus /debug、菜单栏；QML 视图消费 —— contentY 是视图的状态）
    void scrollRequested(int lines);
    void scrollToBottomRequested();
    // 输入等待的快照已发布：
    // QML 收到后把这一帧的委托建好再回报 notifyFramePresented()。
    void presentationRequested(quint64 generation);
    // The presenter finished processing a UI presentation request.
    void framePresented();
    void timedInputPresented(quint64 waitGeneration);
    void framePacingAttachedChanged();
    void renderingChanged();

private:
    int displayLineCount() const { return m_buffer.count() + (m_pendingOpen ? 1 : 0); }
    ConsoleDisplayLine displayLine(int index) const;
    // printTemplate / printTemplateBuffered 的共用走片循环。
    // toBuffer=false：进**前**冲刷未定型行、走完**收尾换行**（C# 非缓冲
    // PrintHtml 的 `if (!printBuffer.IsEmpty) Flush; addRangeDisplayLine` ——
    // HTML_PRINT 自动换行、类似 PRINTSL）；toBuffer=true：两端都不动，
    // 内容挂在打开中的当前行上（C# AppendButton 进 printBuffer）。
    void renderTemplate(const PrintTemplate& output, bool toBuffer, qreal cellWidthPx = 0,
                        bool alignRight = false);
    void bindPrintImage(ConsoleSpan& slot, const QString& resourceName);
    void ensureLineOpen(ConsoleFlow flow = ConsoleFlow::Grid);
    void appendPrintText(const QString& text, bool defaultColor = false);
    void appendPlainText(const QString& text);
    void appendPart(const ConsoleSpan& part);          // 追加到「未定型」串
    void sealSpan();                                   // 未定型 part → 段
    // C# Print(str); PrintFlush(false), before the resumed script can print.
    void sealInputAccountingLine(const QString& text);
    void submitIntegerValue(qint64 value, const QString& text);
    template<class Predicate> bool anyEnabledButton(Predicate matches) const;
    void clearTextboxForSubmission();
    // 取值等待回显；WAIT/ANYKEY 和 INPUTMOUSEKEY 不回显。
    [[nodiscard]] bool inputAccountingLineNeeded() const;
    // 把「未定型」串按 ButtonStringCreator 切段（对齐 C# fromCssToButton）。
    // const：buildLine()/displayLine() 的纯查询路径也会调用它；新按钮只读
    // newButtonGeneration，lastButtonGeneration 的推进交给 noteButtonsIn()。
    void flushPendingToSegments(QList<ConsoleSegment>& out) const;
    // C# ConsoleButtonString 构造 + UpdateGeneration：新按钮取 newButtonGeneration，
    // 并把 lastButtonGeneration 推到同一个值（刚打印出来的按钮可点）。
    void assignButtonGeneration(ConsoleSegment& seg);
    // pending 内联按钮定型后的登记（见 flushPendingToSegments 注释）。
    void noteButtonsIn(const QList<ConsoleSegment>& segments);
    // C# EmueraConsole.newGeneration()：脚本挂到输入等待时决定世代推进。
    // lineChanged = 本次等待所在行与上一次不同（C# process.getCurrentLine != lastInputLine）。
    void advanceGenerationForInput(const QString& lineKey);
    ConsoleDisplayLine buildLine() const;
    // 提交当前待打包的行（C# addDisplayLine）。
    // temporary：本行是「一時行」（C# PrintSingleLine(str, temporary=true)），
    // 下一行显示输出会把它顶掉 —— 行缓冲里带 isTemporary。
    void newlineInternal(bool temporary, bool continues = false);
    // C# deleteLine：从尾部删 n 个**逻辑行**（连同折行续行）。
    // 只动已提交的显示行（m_buffer），**不碰**未定型的打印缓冲
    // （C# printBuffer）—— CLEARLINE 与「一時行替换」共用这一个实体。
    void deleteTailLogicalLines(int n, bool compensateShortfall = false);
    void markDirty();                                  // 内容变化：等 flush 发布
    // The bounded ConsoleBuffer stores completed rows until the next publication.
    // GUI observers see the published snapshot rather than these mutations.
    void markRowsDirty(int first);
    void trimPublishedHead(int count);
    void notifyBufferCountChanged();
    [[nodiscard]] int bufferedRowCount() const;
    Q_SLOT void scheduleStatePublication();
    void scheduleFrame();
    void requestWindowUpdate();
    [[nodiscard]] bool needsFrame() const;
    struct QueuedInput {
        quint64 series;
        // Zero permits delivery at a later wait in the same series.
        quint64 request;
        Command deliver;
    };
    void appendShape(const QString& type, const QList<int>& params, bool transparent);
    bool repeatableInput() const { return m_timedInput && !m_inputLine.isEmpty(); }
    bool hasQueuedInput() const { return m_waitingInput || repeatableInput(); }
    void queueWaitInput(Command deliver, bool acrossFrames);
    void enqueueInput(QueuedInput input);
    void scheduleInputDrain();
    bool canQueueButton(bool isInteger) const;
    void publishSpriteChanges();
    void submitSequenceInput(quint64 request);
    void submitIntegerText(const QString& text, bool truncateOneInput);
    void submitStringText(const QString& text, bool truncateOneInput);
    // 模型区块携带当前行地址，裁剪后可只重绑地址。
    QString clickIdentity(const ConsoleDisplayLine& line) const;
    struct ButtonPress {
        QString identity;
        int segment = -1;
        quint64 generation = 0;
        int mouseButton = 0;
        std::optional<int> modifierBits;
    };
    std::optional<ButtonPress> buttonPress(const QVariantMap& block, int mouseButton) const;
    std::optional<ConsoleSegment> resolveButton(const ButtonPress& press) const;
    void deliverBlockClick(const ButtonPress& press);
    void deliverButton(const ConsoleSegment& button, int mouseButton, bool hasModifiers, int modifierBits);
    QVariantList flattenLine(const ConsoleDisplayLine& line, int row) const;
    static QVariantList addressLineBlocks(const QVariantList& content, int row);
    // 该行最高的区块行距（立絵行 > 1；委托高度恒为一格，此值供诊断/测试）
    int lineSpanRows(const ConsoleDisplayLine& line) const;
    // 记录「区块最多往上探出几行」（QML 的 cacheBuffer 依据）
    void trackSpanReach(const ConsoleDisplayLine& line);
    // 按行缓存：键 = 行 serial。头部裁剪/CLEARLINE 只按 serial 区间清理
    // 孤儿条目 —— 永不因「行号前移」整表作废。
    void pruneHeadCacheIfNeeded() const;
    void pruneTailCache() const;
    void relayoutHistory();
    void invalidateLineCache();
    void updateStageModels(bool force = false);
    QVariantList documentImages(bool behind) const;
    int m_documentDirtyFrom = 0;
    bool m_documentResetPending = false;
    int m_maxPendingRows = 0;
    bool m_bufferCountDirty = false;
    TimingSamples m_publicationTiming;
    TimingSamples m_drainTiming;
    TimingSamples m_ackTiming;
    qint64 m_ackStartedNs = 0;
    struct PublishedImages {
        QVariantList front;
        QVariantList back;
    };
    QMap<int, PublishedImages> m_publishedImages;
    int m_imageReach = 1;
    int m_publishedLineHeight = 1;

    ConsoleBuffer m_buffer;
    ConsoleLayout m_layout;
    ConsoleLineProxyModel m_historyModel{this};
    ConsoleStageSnapshotModel m_stageSnapshot{this};
    // Whole published document: history and current stage share one scroll plane.
    // Like the stage snapshot it changes only at REDRAW/input frame boundaries.
    ConsoleStageSnapshotModel m_documentSnapshot{this};
    QVariantList m_stageImageBlocks;
    QVariantList m_stageBackImageBlocks;
    int m_stageStart = 0;
    bool m_stageMode = false;
    bool m_stageInputRowReserved = false;
    int m_stageCanvasRows = 0;   // 0 = 未知：退回 gridRows
    bool m_stageVisible = false;
    bool m_autoRedraw = true;

    // ---- 「当前行」打印缓冲（C# PrintStringBuffer）----
    QList<ConsoleSpan>    m_pendingParts;     // 还没成段的 part（m_stringList/builder）
    QList<ConsoleSegment> m_sealed;           // 已经定型的段（m_buttonList）
    // `<div>` 的绘制层（C# ConsoleDivPart）：**挂在当前行上，不推进正文行**。
    // C# 的 div part 只是 printBuffer 当前行里的一个部件（PointX 锁定、纵向
    // 用 part.Top = rect.y 偏移绘制），整块 div 不占一行 —— FL3.8 拠点地图画完
    // 之后要自己 `CALL NEWLINE(26)` 把正文让开，正是因为 div 不推进行号。
    // 移植侧曾把 div 内容物化成真实行：每多一次 HTML_PRINT 调用，下一批 div
    // 的落位原点就下移一截（底图/路径图/日志面板整体错位），正文还要再多让
    // 26 行。现在改成和 C# 一样：内容留在 m_pendingDiv 里，随当前行一起提交，
    // 纵向偏移全部由 span 的 positionedTopPx（绝对像素）表达。
    QList<ConsoleSegment> m_pendingDiv;
    quint64 m_nextTabGroup = 0;
    ConsoleStyle m_style;
    ConsoleAlign m_align = ConsoleAlign::Left;
    quint64      m_documentEpoch = 1;   // Distinguishes serials across clearAll().
    quint64      m_tailRevision = 0;    // Distinguishes mutable tail snapshots.
    bool         m_pendingOpen = false;
    ConsoleFlow  m_pendingFlow = ConsoleFlow::Grid;
    QColor       m_lineTextBackground;
    bool         m_dirty = false;
    bool         m_wrapLines = false;         // 容器自由 → 默认不折行

    int  m_lineHeight = 19;
    int  m_maxSpanReach = 1;
    int  m_frameMs = 16;
    // 画面/状态版本号（帧抓取、限时输入交付检测）。与下面的按钮世代分开：
    // 提交输入会推进它（新画面），但**不能**因此作废旧按钮（C# 不这样做）。
    quint64 m_generation = 1;
    // ---- C# EmueraConsole 的按钮世代（两个计数器）----
    // newButtonGeneration：下一个新建按钮的世代号。Input 之间按需自增，
    //   新打印的按钮取它，从而把上一批按钮挤成旧世代。
    // lastButtonGeneration：**当前可点击**的世代号（QML 的 clickableGeneration）。
    //   新建按钮时同步到 new（UpdateGeneration）；BREAKBUTTON / 换输入点时推进。
    quint64 m_newGeneration = 1;
    quint64 m_lastGeneration = 1;
    // C# updatedGeneration：本世代内是否新建过按钮（newGeneration 的消抖标记）。
    bool m_updatedGeneration = false;
    // C# lastButtonIsInput：上一次输入等待是整数型（IntValue/IntButton）还是字符串型。
    bool m_lastButtonIsInput = true;
    // C# lastInputLine：上一次需要取值的等待所在的脚本行（`文件:行号`）。同一行原地
    // 重等（ASK_YN 的非法值循环）不作废旧按钮；换行才强制推进。
    QString m_lastValueInputLine;

    // ---- SK 渲染状态 ------------------------------------------------------
    bool m_bitmapCacheEnabled = false;
    QColor m_textBackground;
    int m_textDrawingMode = 3;
    int m_skiaImageQuality = 3;
    int m_skiaFontHinting = 0;
    int m_skiaFontEdging = 2;
    bool m_strictFontFallback = false;

    // ---- 工具提示样式（TOOLTIP_*；默认值对齐 WinForms ToolTip 的缺省）----
    QString m_toolTipFontFamily;         // 空 = 跟随应用默认字体
    int     m_toolTipPointSize = 0;      // 0 = 跟随默认字号
    int     m_toolTipDelay = 500;        // InitialDelay（WinForms 默认 500ms）
    int     m_toolTipDuration = 5000;    // AutoPopDelay（WinForms 默认 5000ms）
    int     m_toolTipFormat = 0;         // TextFormatFlags（0 = 左对齐、单行）
    bool    m_toolTipCustom = false;     // OwnerDraw
    bool    m_toolTipImage = false;      // 内容为 G 图像 id
    // 透明（a == 0）= 未设置，QML 侧据此沿用样式默认色（QColor() 的无效值在
    // QML 里会退化成不透明的黑，用透明的有效值当哨兵才不会把提示框刷黑）。
    QColor  m_toolTipForeColor = QColor(Qt::transparent);
    QColor  m_toolTipBackColor = QColor(Qt::transparent);

    // ---- SETBGIMAGE 族（C# ConsoleBackground 的背景列表）----
    struct BgImage { QString name; int depth = 0; int alpha = 255; };
    QList<BgImage> m_bgImages;          // 深度降序（后叠的深度小、盖在上面）
    // ---- HTML_PRINT_ISLAND（C# _htmlElementList）----
    QList<ConsoleDisplayLine> m_islandLines;   // 岛层的行（借用正文走片，独立提交）
    bool m_islandMode = false;                 // renderTemplate 期间：行提交走岛层

    QString m_inputKind;
    InstructionToken m_inputToken;
    bool m_inputNoFocus = false;
    bool m_timedInput = false;
    quint64 m_inputRequest = 0;
    quint64 m_timedWait = 0;
    quint64 m_inputSeries = 0;
    QString m_inputLine;
    QString m_inputSeriesKind;
    quint64 m_buttonInvalidation = 0;
    QList<QueuedInput> m_queuedInput;  // Interpreter only. Publications carry stamps, not pending events.
    bool m_inputDrainScheduled = false;
    bool m_inputMacroEnabled = true;
    bool m_sequenceInputParsesMacros = true;
    std::optional<QString> m_pendingSequenceInput;
    QStringList m_sequenceInput;
    bool m_sequenceSkipping = false;
    // 本次等待是否接受鼠标输入（C# InputRequest.MouseInput，默认 false）
    bool    m_mouseInput = false;
    // 本次等待的缺省值（C# InputRequest.HasDefValue/DefIntValue/DefStrValue）：
    // 空回车时交付它；无效表示「无缺省」-> 空回车被忽略。
    QVariant m_inputDefault;
    bool    m_waitingInput = false;
    // 本次等待已被提交（C# 提交后 state=WaitInput -> Running）：旧按钮在脚本
    // 重新挂到输入点之前不可点。与 m_waitingInput 分开是因为提交收尾
    // notifyInputCommitted() 还要在「等待中」补一条记账行。
    bool    m_inputSubmitted = false;
    QString m_submittedText; // accepted spelling, captured before textbox clearing/signals
    // H3：只记录本次鼠标输入等待期间发生的 KeyDown。等待前按住的键
    // 不会被带入按钮点击；下一次 notifyInputRequested 会重新清空状态。
    bool    m_hasModifierState = false;
    int     m_modifierState = 0;
    // 「一時行」标记不另设成员：它随行一起存在 ConsoleDisplayLine::isTemporary
    //（C# 的 LastLineIsTemporary 也是读 displayLineList 尾部那一行）——
    // 另立布尔值就会与「行被删/被顶掉」的时机脱钩，进而算错要删的行数。

    // EE 文本框内容（GETTEXTBOX / SETTEXTBOX；C# MainWindow 输入框文本）
    QString m_textboxText;
    qint64 m_textboxRevisionNs = 0;
    QRect m_textboxRect;
    QRect m_defaultTextboxRect;
    QRect m_pendingTextboxRect;
    QSize m_clientSize;
    QVariantList m_imageLayers;
    QVariantList m_cbgSpriteLayers;
    QVariantMap imageLayerData(const emuera::extension::ImageLayer& spec);
    void rebuildCbgSpriteLayers();
    qint64 m_imageLayerTrimmedRows = 0;
    [[nodiscard]] double imageLayerScrollOrigin() const;
    bool m_textboxOverride = false;
    bool m_atDisplayEnd = true;
    QString m_pointingButton;
    double m_pointerFirstRow = 0;
    bool m_pointerViewportAttached = false;

    std::function<void(Command)> m_commandSink;
    std::function<QString()> m_externalPerf;
    std::function<void(Publication)> m_publicationSink;
    struct ChangedRange {
        quint64 version;
        quint64 epoch;
        quint64 firstSerial;
    };
    // Acknowledgements cross threads only as an atomic sequence number. The
    // bounded journal retains dirty ranges until a GUI has consumed them.
    std::shared_ptr<std::atomic<quint64>> m_rangeAck = std::make_shared<std::atomic<quint64>>(0);
    std::deque<ChangedRange> m_changedRanges;
    // A publication is a cumulative buffer delta, so the next base must not
    // pass the buffer count of the frame the GUI last acknowledged. Range
    // journaling can be suppressed with the document snapshot (REDRAW 0);
    // these marks keep that invariant even when no range was recorded.
    struct PublishedMark {
        quint64 version;
        int bufferCount;
        qint64 trimmedRows;
        quint64 epoch;
    };
    std::deque<PublishedMark> m_publishedMarks;
    quint64 m_rangeVersion = 0;
    quint64 m_appliedRangeVersion = 0;
    quint64 m_publishedRangeRows = 0;
    quint64 m_appliedRangeRows = 0;
    bool m_publicationConsumer = false;
    QSet<QString> m_publicationSprites;
    std::function<void()> m_publicationDrain;
    QTimer m_publicationWake; // Throttles update requests. Only the window publishes frames.
    QElapsedTimer m_lastPublication;
    QTimer m_animeTimer;
    QQuickWindow* m_presentationWindow = nullptr;
    QMetaObject::Connection m_frameConnection;
    QMetaObject::Connection m_windowDestroyedConnection;
    bool m_refreshQueued = false;
    bool m_forceRefresh = false;
    // Release the UI acknowledgement if the window cannot present.
    QTimer m_presentationFallback;
    quint64 m_presentationGeneration = 0;
    quint64 m_presentationTimedWait = 0;
    bool m_presentationPending = false;
    bool m_presentationNeedsPublication = false;

    // ---- 模型发布状态 ----
    // 尾部「未定型行」是否已在模型里（print 打开后由 flush 插入，newline 摘除）。
    // m_pendingOpen 是打印状态，m_tailRow 是模型状态 —— 每帧只发一次信号。
    std::optional<ConsoleDisplayLine> m_publishedTail;
    quint64 m_lastPublishedInputRequest = 0;
    bool m_tailRow = false;
    bool m_tailDirty = false;
    int  m_publishedLineCount = 0;

    // ---- 按行摊平缓存（serial 键；显示行提交后不可变 -> 每行只摊平一次）----
    // 失效：clearAll 全清；字号/行高/网格变化（区块尺寸被烘焙进缓存值）全清。
    // 头部裁剪/CLEARLINE 只按 [firstSerial, lastSerial] 区间清理孤儿条目。
    struct CachedLine {
        QVariantList projection;    // 最近一次读取该行时的带地址投影
        int projectionRow = -1;
    };
    mutable QHash<quint64, CachedLine> m_lineCache;
    // 「越出行界」的行的 serial 集合（newline() 提交行时维护，clearAll 清空，
    // updateStageModels 惰性剪枝）。含两类：
    //   * 跨行图（立絵 / 画像枠：rows > 1 或 ypos < 0）
    //   * `<div rect>` 的像素层（div 内容按 rect.y 画到锚定行之外，FL3.8 拠点
    //     地图 5×5 的 ypos 一直排到 300 多像素 = 20 多行）
    // C# ConsoleEscapedParts.GetPartsInRange：div 的**像素范围**与视口相交就画，
    // 即使它所在的显示行已经滚到视口上方。此前只索引图片，div 行一滚出舞台
    // 快照（stageStart）就整层消失 —— 拠点地图「被放进历史」即此。
    // 只索引越界行，updateStageModels 不必扫全部历史（backlog 上限 5000 行，
    // eraMegaten 配置到 50000）。
    std::set<quint64> m_overhangSerials;
    mutable quint64 m_cacheFirstSerial = 0;   // 上次剪枝时现存行的最小 serial

    // 性能计数器（perfReport 读取；D-Bus /debug 转发）
    mutable qint64 m_lineCacheBuilds = 0;    // 摊平次数（缓存未命中）
    mutable qint64 m_lineCacheMs = 0;        // 摊平累计耗时
    qint64 m_documentRowBuilds = 0;         // 本次发布实际构造的文档行
    qint64 m_insertedRows = 0;               // insertRows 发出的行数
    qint64 m_removedRows = 0;                // removeRows 发出的行数
};

#endif // CONSOLE_BACKEND_H
