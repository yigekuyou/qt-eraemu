#include "editor_window.h"
#include "project.h"

#include <QtWidgets>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QUuid>
#include <algorithm>
#include <cmath>
#include <functional>
#include <stdexcept>

namespace ErbBlocks {
namespace {
QString newId() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }
QString kindName(const QString &kind)
{
    static const QMap<QString, QString> names{{"print", "输出文本"}, {"set", "设置变量"},
        {"call", "调用函数"}, {"if", "条件分支"}, {"return", "返回"}, {"raw", "原始 ERB"}};
    return names.value(kind, kind);
}
QStringList outputs(const QString &kind)
{
    if (kind == "if") return {"yes", "no"};
    if (kind == "return") return {};
    return {"next"};
}
QString portName(const QString &port)
{
    return port == "yes" ? QStringLiteral("是") : port == "no" ? QStringLiteral("否") : QStringLiteral("下一步");
}
QColor kindColor(const QString &kind)
{
    if (kind == "if") return QColor("#b77922");
    if (kind == "set") return QColor("#6b53ab");
    if (kind == "call") return QColor("#287ba5");
    if (kind == "return") return QColor("#a64c65");
    if (kind == "raw") return QColor("#596577");
    return QColor("#26806c");
}

class BlockItem final : public QGraphicsItem {
public:
    QJsonObject node;
    bool entry = false;
    QString pending;
    std::function<void(const QString &, const QString &)> portClicked;
    std::function<void(const QString &, QPointF)> moved;

    explicit BlockItem(QJsonObject value) : node(std::move(value))
    {
        setFlags(ItemIsMovable | ItemIsSelectable | ItemSendsGeometryChanges);
        setCursor(Qt::OpenHandCursor);
        setToolTip(QStringLiteral("拖动积木移动；点击右侧输出圆点，再点击目标积木左侧输入圆点连接。"));
        setZValue(1);
    }
    QRectF boundingRect() const override { return {-12, -3, 248, 122}; }
    QPointF portPosition(const QString &port) const
    {
        if (port == "input") return {0, 58};
        return {224, port == "no" ? 88.0 : 58.0};
    }
    void paint(QPainter *p, const QStyleOptionGraphicsItem *, QWidget *) override
    {
        p->setRenderHint(QPainter::Antialiasing);
        const QColor color = kindColor(node["kind"].toString());
        p->setPen(QPen(isSelected() ? QColor("#6eb6ff") : QColor("#a7b2bf"), isSelected() ? 3 : 1));
        p->setBrush(QColor("#f7f9fc"));
        p->drawRoundedRect(QRectF(0, 0, 224, 112), 9, 9);
        p->setPen(Qt::NoPen);
        p->setBrush(color);
        p->drawRoundedRect(QRectF(1, 1, 222, 31), 8, 8);
        p->setPen(Qt::white);
        QFont title = p->font(); title.setBold(true); p->setFont(title);
        p->drawText(QRectF(12, 2, 202, 27), Qt::AlignVCenter,
                    (entry ? QStringLiteral("▶ 入口 · ") : QString()) + kindName(node["kind"].toString()));
        title.setBold(false); p->setFont(title);
        QString detail;
        const QString kind = node["kind"].toString();
        if (kind == "if") detail = node["condition"].toString();
        else if (kind == "set") detail = node["variableLabel"].toString() + " = " + node["value"].toString();
        else if (kind == "call") detail = node["targetLabel"].toString();
        else detail = node["text"].toString();
        detail.replace('\n', ' ');
        p->setPen(QColor("#263443"));
        p->drawText(QRectF(14, 38, 192, 25), Qt::AlignVCenter, p->fontMetrics().elidedText(detail, Qt::ElideRight, 188));
        p->setPen(QColor("#69788a"));
        p->drawText(QRectF(14, 77, 110, 22), Qt::AlignVCenter, QStringLiteral("输入"));
        auto drawPort = [&](const QString &port, QColor fill) {
            p->setPen(QPen(QColor("#ffffff"), 2));
            p->setBrush(pending == port ? QColor("#ffca4b") : fill);
            p->drawEllipse(portPosition(port), 7, 7);
        };
        drawPort("input", QColor("#60758c"));
        for (const auto &port : outputs(kind)) {
            drawPort(port, port == "no" ? QColor("#ce6570") : color);
            p->setPen(QColor("#526173"));
            p->drawText(QRectF(138, portPosition(port).y() - 11, 72, 22), Qt::AlignRight | Qt::AlignVCenter, portName(port));
        }
    }
protected:
    void mousePressEvent(QGraphicsSceneMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton) {
            QStringList ports = outputs(node["kind"].toString()); ports.prepend("input");
            for (const auto &port : ports) {
                if (QLineF(event->pos(), portPosition(port)).length() <= 12) {
                    if (portClicked) portClicked(node["id"].toString(), port);
                    event->accept();
                    return;
                }
            }
        }
        QGraphicsItem::mousePressEvent(event);
    }
    QVariant itemChange(GraphicsItemChange change, const QVariant &value) override
    {
        if (change == ItemPositionHasChanged && moved) moved(node["id"].toString(), value.toPointF());
        return QGraphicsItem::itemChange(change, value);
    }
};

class CanvasView final : public QGraphicsView {
public:
    explicit CanvasView(QGraphicsScene *scene) : QGraphicsView(scene)
    {
        setRenderHint(QPainter::Antialiasing);
        setDragMode(QGraphicsView::RubberBandDrag);
        setTransformationAnchor(QGraphicsView::AnchorUnderMouse);
        setBackgroundBrush(QColor("#e8edf3"));
    }
protected:
    void wheelEvent(QWheelEvent *event) override
    {
        if (event->modifiers().testFlag(Qt::ControlModifier)) {
            const qreal factor = event->angleDelta().y() > 0 ? 1.15 : 1.0 / 1.15;
            const qreal next = transform().m11() * factor;
            if (next >= 0.25 && next <= 3.0) scale(factor, factor);
            event->accept();
        } else QGraphicsView::wheelEvent(event);
    }
};

bool writeFile(const QString &path, const QByteArray &bytes, QString &error)
{
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
        error = file.errorString();
        return false;
    }
    return true;
}
} // namespace

struct EditorWindow::Impl {
    EditorWindow *q;
    Project project;
    QString filePath, currentFunction, selectedNode, pendingNode, pendingPort;
    bool dirty = false, rebuilding = false;
    QGraphicsScene *scene = nullptr;
    CanvasView *view = nullptr;
    QMap<QString, BlockItem *> blocks;
    QList<QGraphicsItem *> wires;
    QListWidget *functions = nullptr;
    QLineEdit *projectName = nullptr;
    QWidget *properties = nullptr;
    QFormLayout *form = nullptr;
    QTabWidget *codeTabs = nullptr;
    QLabel *validation = nullptr;
    QTimer *previewTimer = nullptr;

    explicit Impl(EditorWindow *window) : q(window), project(Project::example()) {}

    QJsonArray array(const QString &key) const { return project.data[key].toArray(); }
    QJsonObject find(const QString &key, const QString &id) const
    {
        for (const auto &value : array(key)) if (value.toObject()["id"].toString() == id) return value.toObject();
        return {};
    }
    void put(const QString &key, const QString &id, const QJsonObject &object)
    {
        auto values = array(key);
        for (qsizetype i = 0; i < values.size(); ++i) {
            if (values[i].toObject()["id"].toString() == id) { values[i] = object; project.data[key] = values; return; }
        }
    }
    QString name(const QString &key, const QString &id) const
    {
        const auto object = find(key, id);
        return object.isEmpty() ? QStringLiteral("（未选择或已删除）") : object["name"].toString();
    }
    void title()
    {
        q->setWindowTitle(QStringLiteral("%1%2 — ERB 积木编辑器")
            .arg(dirty ? "* " : "", project.data["name"].toString()));
    }
    void changed()
    {
        dirty = true; title(); previewTimer->start();
    }
    void preview()
    {
        const int oldTab = codeTabs->currentIndex();
        while (codeTabs->count()) { QWidget *widget = codeTabs->widget(0); codeTabs->removeTab(0); delete widget; }
        try {
            const auto generated = project.generate();
            for (auto it = generated.cbegin(); it != generated.cend(); ++it) {
                auto *editor = new QPlainTextEdit;
                editor->setReadOnly(true); editor->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
                editor->setPlainText(it.value()); codeTabs->addTab(editor, it.key());
            }
            validation->setText(QStringLiteral("✓ 校验通过 · 预览已更新"));
            validation->setStyleSheet("color: #26806c; padding: 6px;");
        } catch (const std::exception &error) {
            validation->setText(QStringLiteral("校验未通过：%1").arg(QString::fromUtf8(error.what())));
            validation->setStyleSheet("color: #b23c39; padding: 6px;");
            auto *editor = new QPlainTextEdit; editor->setReadOnly(true);
            editor->setPlainText(QStringLiteral("请修正项目后继续导出。\n\n%1").arg(QString::fromUtf8(error.what())));
            codeTabs->addTab(editor, QStringLiteral("校验信息"));
        }
        if (oldTab >= 0 && oldTab < codeTabs->count()) codeTabs->setCurrentIndex(oldTab);
    }
    void cancelConnection()
    {
        if (blocks.contains(pendingNode)) { blocks[pendingNode]->pending.clear(); blocks[pendingNode]->update(); }
        pendingNode.clear(); pendingPort.clear();
        q->statusBar()->showMessage(QStringLiteral("点击输出端口，再点击输入端口连线；Ctrl + 滚轮缩放；Esc 取消连线。"));
    }
    void connectPort(const QString &id, const QString &port)
    {
        if (port != "input") {
            cancelConnection(); pendingNode = id; pendingPort = port;
            blocks[id]->pending = port; blocks[id]->update();
            q->statusBar()->showMessage(QStringLiteral("已选择「%1」输出，请点击目标积木左侧输入圆点（Esc 取消）。").arg(portName(port)));
            return;
        }
        if (pendingNode.isEmpty()) {
            q->statusBar()->showMessage(QStringLiteral("请先点击一个积木的右侧输出圆点。")); return;
        }
        if (pendingNode == id) {
            q->statusBar()->showMessage(QStringLiteral("不能连接积木自身。请选择其他积木，或按 Esc 取消。")); return;
        }
        auto node = find("nodes", pendingNode); node[pendingPort] = id; put("nodes", pendingNode, node);
        cancelConnection(); drawWires(); changed(); inspector();
    }
    void drawWires()
    {
        for (auto *wire : wires) { scene->removeItem(wire); delete wire; }
        wires.clear();
        for (auto it = blocks.cbegin(); it != blocks.cend(); ++it) {
            const auto node = find("nodes", it.key());
            for (const auto &port : outputs(node["kind"].toString())) {
                const QString target = node[port].toString();
                if (!blocks.contains(target)) continue;
                const QPointF start = it.value()->mapToScene(it.value()->portPosition(port));
                const QPointF end = blocks[target]->mapToScene(blocks[target]->portPosition("input"));
                const qreal bend = qMax(65.0, std::abs(end.x() - start.x()) * 0.45);
                QPainterPath path(start); path.cubicTo(start + QPointF(bend, 0), end - QPointF(bend, 0), end);
                const QColor color = port == "no" ? QColor("#ce6570") : port == "yes" ? QColor("#369275") : QColor("#557994");
                auto *wire = scene->addPath(path, QPen(color, 2.5)); wire->setZValue(-1); wires.append(wire);
                QPolygonF arrow; arrow << end << end + QPointF(-11, -5) << end + QPointF(-11, 5);
                auto *head = scene->addPolygon(arrow, QPen(color), QBrush(color)); head->setZValue(-1); wires.append(head);
            }
        }
        scene->setSceneRect(scene->itemsBoundingRect().adjusted(-300, -250, 300, 250));
    }
    void refreshBlock(const QString &id)
    {
        if (!blocks.contains(id)) return;
        auto object = find("nodes", id);
        object["variableLabel"] = name("variables", object["variable"].toString());
        object["targetLabel"] = name("functions", object["target"].toString());
        blocks[id]->node = object; blocks[id]->update();
    }
    void graph()
    {
        rebuilding = true; cancelConnection(); blocks.clear(); wires.clear(); scene->clear();
        const QString entry = find("functions", currentFunction)["entry"].toString();
        for (const auto &value : array("nodes")) {
            const auto node = value.toObject();
            if (node["function"].toString() != currentFunction) continue;
            const QString id = node["id"].toString();
            auto *block = new BlockItem(node); block->entry = entry == id;
            block->setPos(node["x"].toDouble(), node["y"].toDouble()); scene->addItem(block); blocks[id] = block;
            block->portClicked = [this](const QString &nodeId, const QString &port) { connectPort(nodeId, port); };
            block->moved = [this](const QString &nodeId, QPointF position) {
                if (rebuilding) return;
                auto object = find("nodes", nodeId); object["x"] = position.x(); object["y"] = position.y();
                put("nodes", nodeId, object); drawWires(); changed();
            };
            refreshBlock(id);
            if (id == selectedNode) block->setSelected(true);
        }
        drawWires(); rebuilding = false; inspector();
    }
    void functionList()
    {
        const QSignalBlocker blocker(functions); functions->clear();
        for (const auto &value : array("functions")) {
            const auto object = value.toObject(); auto *item = new QListWidgetItem(object["name"].toString(), functions);
            item->setData(Qt::UserRole, object["id"]);
            if (object["id"].toString() == currentFunction) functions->setCurrentItem(item);
        }
        if (!functions->currentItem() && functions->count()) {
            functions->setCurrentRow(0); currentFunction = functions->currentItem()->data(Qt::UserRole).toString();
        }
        if (!functions->count()) currentFunction.clear();
    }
    void editNode(const QString &field, const QJsonValue &value)
    {
        if (selectedNode.isEmpty() || rebuilding) return;
        auto node = find("nodes", selectedNode); if (node.isEmpty()) return;
        node[field] = value; put("nodes", selectedNode, node); refreshBlock(selectedNode); changed();
    }
    void inspector()
    {
        while (form->rowCount()) form->removeRow(0);
        const auto node = find("nodes", selectedNode);
        if (node.isEmpty() || node["function"].toString() != currentFunction) {
            form->addRow(new QLabel(QStringLiteral("选择一个积木以编辑属性。\n\n从左侧添加积木，拖动调整位置。\n点击输出圆点，再点输入圆点连线。\n每个函数需要指定一个入口积木。")));
            return;
        }
        auto *heading = new QLabel(kindName(node["kind"].toString()));
        heading->setStyleSheet("font-weight: bold; font-size: 16px; padding: 4px;"); form->addRow(heading);
        auto addText = [this, node](const QString &label, const QString &field, bool multiline) {
            std::function<void(const QString &)> insert;
            if (multiline) {
                auto *edit = new QPlainTextEdit(node[field].toString()); edit->setMinimumHeight(80); edit->setMaximumHeight(160);
                form->addRow(label, edit);
                QObject::connect(edit, &QPlainTextEdit::textChanged, q, [this, edit, field] { editNode(field, edit->toPlainText()); });
                insert = [edit](const QString &token) { edit->insertPlainText(token); edit->setFocus(); };
            } else {
                auto *edit = new QLineEdit(node[field].toString()); form->addRow(label, edit);
                QObject::connect(edit, &QLineEdit::textEdited, q, [this, field](const QString &text) { editNode(field, text); });
                insert = [this, edit, field](const QString &token) {
                    edit->insert(token); editNode(field, edit->text()); edit->setFocus();
                };
            }
            if (node["kind"].toString() == "print") return;
            auto *button = new QPushButton(QStringLiteral("插入绑定变量…"));
            auto *menu = new QMenu(button);
            for (const auto &value : array("variables")) {
                const auto variable = value.toObject();
                const bool local = variable["scope"].toString() == "local";
                if (local && variable["function"].toString() != currentFunction) continue;
                auto *action = menu->addAction(variable["name"].toString()
                    + (local ? QStringLiteral("（局部）") : QStringLiteral("（全局）")));
                const QString token = "{{" + variable["id"].toString() + "}}";
                QObject::connect(action, &QAction::triggered, button, [insert, token] { insert(token); });
            }
            button->setMenu(menu); button->setEnabled(!menu->isEmpty()); form->addRow(button);
            auto *hint = new QLabel(QStringLiteral("绑定标记随变量重命名保持引用；直接输入的普通变量名不会自动改名。"));
            hint->setWordWrap(true); form->addRow(hint);
        };
        const QString kind = node["kind"].toString();
        if (kind == "print") addText(QStringLiteral("输出文字（字面量）"), "text", true);
        if (kind == "raw") addText(QStringLiteral("ERB 代码"), "text", true);
        if (kind == "return") addText(QStringLiteral("返回表达式（可留空）"), "text", false);
        if (kind == "if") addText(QStringLiteral("条件表达式"), "condition", false);
        if (kind == "set" || kind == "call") {
            auto *combo = new QComboBox; combo->addItem(QStringLiteral("请选择…"), "");
            const QString key = kind == "set" ? "variables" : "functions";
            const QString field = kind == "set" ? "variable" : "target";
            for (const auto &value : array(key)) {
                const auto object = value.toObject();
                if (kind == "set" && object["scope"].toString() == "local" && object["function"].toString() != currentFunction) continue;
                QString label = object["name"].toString();
                if (kind == "set") label += object["scope"].toString() == "local" ? QStringLiteral("（局部）") : QStringLiteral("（全局）");
                combo->addItem(label, object["id"].toString());
            }
            int index = combo->findData(node[field].toString());
            if (index < 0 && !node[field].toString().isEmpty()) {
                combo->addItem(QStringLiteral("（无效引用：请重新选择）"), node[field].toString()); index = combo->count() - 1;
            }
            combo->setCurrentIndex(qMax(0, index)); form->addRow(kind == "set" ? QStringLiteral("绑定变量") : QStringLiteral("调用函数"), combo);
            QObject::connect(combo, &QComboBox::currentIndexChanged, q, [this, combo, field] { editNode(field, combo->currentData().toString()); });
            if (kind == "set") addText(QStringLiteral("赋值表达式"), "value", false);
        }
        auto *entry = new QPushButton(QStringLiteral("设为当前函数入口")); form->addRow(entry);
        QObject::connect(entry, &QPushButton::clicked, q, [this] {
            auto function = find("functions", currentFunction); function["entry"] = selectedNode;
            put("functions", currentFunction, function); changed(); graph();
        });
        for (const auto &port : outputs(kind)) {
            auto *combo = new QComboBox; combo->addItem(QStringLiteral("（未连接）"), "");
            for (const auto &value : array("nodes")) {
                const auto candidate = value.toObject();
                if (candidate["function"].toString() != currentFunction || candidate["id"] == node["id"]) continue;
                QString label = kindName(candidate["kind"].toString()) + " · " + candidate["id"].toString().left(8);
                if (!candidate["text"].toString().isEmpty()) label += " · " + candidate["text"].toString().left(18);
                combo->addItem(label, candidate["id"].toString());
            }
            const QString target = node[port].toString(); int index = combo->findData(target);
            if (index < 0 && !target.isEmpty()) { combo->addItem(QStringLiteral("（无效连接）"), target); index = combo->count() - 1; }
            combo->setCurrentIndex(qMax(0, index)); form->addRow(portName(port), combo);
            QObject::connect(combo, &QComboBox::currentIndexChanged, q, [this, combo, port] { editNode(port, combo->currentData().toString()); drawWires(); });
        }
        auto *remove = new QPushButton(QStringLiteral("删除此积木")); form->addRow(remove);
        QObject::connect(remove, &QPushButton::clicked, q, [this] { deleteNodes(); });
    }
    void addNode(const QString &kind)
    {
        if (currentFunction.isEmpty()) { QMessageBox::information(q, QStringLiteral("添加积木"), QStringLiteral("请先添加一个函数。")); return; }
        QPointF position = view->mapToScene(view->viewport()->rect().center()) - QPointF(112, 56);
        // Keep newly added blocks accessible instead of stacking them exactly.
        for (int attempt = 0; attempt < 200; ++attempt) {
            bool occupied = false;
            for (auto *block : blocks) {
                if (QRectF(position, QSizeF(224, 112)).intersects(block->sceneBoundingRect())) { occupied = true; break; }
            }
            if (!occupied) break;
            position += QPointF(35, 135);
        }
        QJsonObject node{{"id", newId()}, {"function", currentFunction}, {"kind", kind},
            {"text", kind == "print" ? QStringLiteral("你好，ERB！") : QString()},
            {"x", position.x()}, {"y", position.y()}};
        if (kind == "if") node["condition"] = "1";
        if (kind == "set") node["value"] = "0";
        auto nodes = array("nodes"); nodes.append(node); project.data["nodes"] = nodes;
        auto function = find("functions", currentFunction);
        if (function["entry"].toString().isEmpty()) { function["entry"] = node["id"]; put("functions", currentFunction, function); }
        selectedNode = node["id"].toString(); changed(); graph();
        view->ensureVisible(blocks.value(selectedNode), 45, 45);
    }
    void deleteNodes()
    {
        QSet<QString> ids;
        for (auto *item : scene->selectedItems()) {
            auto *block = dynamic_cast<BlockItem *>(item); if (block) ids.insert(block->node["id"].toString());
        }
        if (ids.isEmpty()) return;
        QJsonArray nodes;
        for (const auto &value : array("nodes")) {
            auto node = value.toObject(); if (ids.contains(node["id"].toString())) continue;
            for (const auto &port : {"next", "yes", "no"}) if (ids.contains(node[port].toString())) node.remove(port);
            nodes.append(node);
        }
        project.data["nodes"] = nodes;
        auto funcs = array("functions");
        for (qsizetype i = 0; i < funcs.size(); ++i) {
            auto function = funcs[i].toObject();
            if (ids.contains(function["entry"].toString())) function["entry"] = "";
            funcs[i] = function;
        }
        project.data["functions"] = funcs; selectedNode.clear(); changed(); graph();
    }
    void addFunction()
    {
        bool ok = false;
        const QString text = QInputDialog::getText(q, QStringLiteral("新建函数"), QStringLiteral("ERB 函数名（不含 @）："), QLineEdit::Normal, "NEW_FUNCTION", &ok).trimmed();
        if (!ok || text.isEmpty()) return;
        const QString id = newId(); auto funcs = array("functions");
        funcs.append(QJsonObject{{"id", id}, {"name", text}, {"entry", ""}}); project.data["functions"] = funcs;
        currentFunction = id; selectedNode.clear(); changed(); functionList(); graph();
    }
    void renameFunction()
    {
        auto function = find("functions", currentFunction); if (function.isEmpty()) return;
        bool ok = false;
        const QString text = QInputDialog::getText(q, QStringLiteral("重命名函数"), QStringLiteral("ERB 函数名（不含 @）："), QLineEdit::Normal, function["name"].toString(), &ok).trimmed();
        if (!ok || text.isEmpty()) return;
        function["name"] = text; put("functions", currentFunction, function); changed(); functionList(); graph();
    }
    void deleteFunction()
    {
        if (currentFunction.isEmpty()) return;
        if (QMessageBox::question(q, QStringLiteral("删除函数"), QStringLiteral("删除函数「%1」及其所有积木和局部变量？\n调用此函数的积木将取消绑定。").arg(name("functions", currentFunction))) != QMessageBox::Yes) return;
        const QString id = currentFunction;
        for (const auto &key : {"functions", "nodes", "variables"}) {
            QJsonArray kept;
            for (const auto &value : array(key)) {
                auto object = value.toObject();
                if ((QString(key) == "functions" && object["id"].toString() == id)
                    || (QString(key) == "nodes" && object["function"].toString() == id)
                    || (QString(key) == "variables" && object["scope"].toString() == "local" && object["function"].toString() == id)) continue;
                if (QString(key) == "nodes" && object["target"].toString() == id) object["target"] = "";
                kept.append(object);
            }
            project.data[key] = kept;
        }
        // Clear bindings to the deleted function's local variables.
        QSet<QString> validVariables;
        for (const auto &value : array("variables")) validVariables.insert(value.toObject()["id"].toString());
        auto nodes = array("nodes");
        for (qsizetype i = 0; i < nodes.size(); ++i) {
            auto node = nodes[i].toObject();
            if (!validVariables.contains(node["variable"].toString())) node.remove("variable");
            nodes[i] = node;
        }
        project.data["nodes"] = nodes; currentFunction.clear(); selectedNode.clear(); changed(); functionList(); graph();
    }
    void variablesDialog()
    {
        QDialog dialog(q); dialog.setWindowTitle(QStringLiteral("变量管理")); dialog.resize(760, 430);
        auto *layout = new QVBoxLayout(&dialog);
        layout->addWidget(new QLabel(QStringLiteral("局部变量仅可在所属函数内绑定。初始值填写 ERB 表达式，字符串可用双引号。")));
        auto *bindingHint = new QLabel(QStringLiteral("使用“插入绑定变量”可生成重命名后仍有效的标记，无需了解 ID。普通变量名不会自动改名。"));
        bindingHint->setWordWrap(true); layout->addWidget(bindingHint);
        auto *table = new QTableWidget(0, 4); table->setHorizontalHeaderLabels({QStringLiteral("变量名"), QStringLiteral("类型"), QStringLiteral("作用域 / 所属函数"), QStringLiteral("初始值")});
        table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch); table->setSelectionBehavior(QAbstractItemView::SelectRows); layout->addWidget(table);
        auto append = [this, table](const QJsonObject &variable) {
            const int row = table->rowCount(); table->insertRow(row);
            auto *item = new QTableWidgetItem(variable["name"].toString()); item->setData(Qt::UserRole, variable["id"].toString().isEmpty() ? newId() : variable["id"].toString()); table->setItem(row, 0, item);
            auto *type = new QComboBox; type->addItem(QStringLiteral("整数"), "int"); type->addItem(QStringLiteral("字符串"), "string");
            type->setCurrentIndex(variable["type"].toString() == "string" ? 1 : 0); table->setCellWidget(row, 1, type);
            auto *scope = new QComboBox; scope->addItem(QStringLiteral("全局"), "");
            for (const auto &value : array("functions")) { const auto f = value.toObject(); scope->addItem(QStringLiteral("局部 · %1").arg(f["name"].toString()), f["id"].toString()); }
            if (variable["scope"].toString() == "local") {
                int index = scope->findData(variable["function"].toString());
                if (index < 0) { scope->addItem(QStringLiteral("局部 · （函数已删除）"), variable["function"].toString()); index = scope->count() - 1; }
                scope->setCurrentIndex(index);
            }
            table->setCellWidget(row, 2, scope); table->setItem(row, 3, new QTableWidgetItem(variable["initial"].toString()));
        };
        for (const auto &value : array("variables")) append(value.toObject());
        auto *buttons = new QHBoxLayout; auto *add = new QPushButton(QStringLiteral("添加变量")); auto *remove = new QPushButton(QStringLiteral("删除选中变量"));
        auto *insertInitial = new QPushButton(QStringLiteral("向选中变量初始值插入绑定变量…"));
        buttons->addWidget(add); buttons->addWidget(remove); buttons->addWidget(insertInitial); buttons->addStretch(); layout->addLayout(buttons);
        QObject::connect(insertInitial, &QPushButton::clicked, &dialog, [table, insertInitial] {
            const int row = table->currentRow();
            if (row < 0) return;
            const QString owner = static_cast<QComboBox *>(table->cellWidget(row, 2))->currentData().toString();
            QMenu menu(insertInitial);
            for (int candidate = 0; candidate < table->rowCount(); ++candidate) {
                auto *scope = static_cast<QComboBox *>(table->cellWidget(candidate, 2));
                const bool local = scope->currentIndex() != 0;
                if (local && (owner.isEmpty() || scope->currentData().toString() != owner)) continue;
                auto *item = table->item(candidate, 0);
                const QString label = item->text().trimmed();
                if (label.isEmpty()) continue;
                auto *action = menu.addAction(label + (local ? QStringLiteral("（局部）") : QStringLiteral("（全局）")));
                action->setData("{{" + item->data(Qt::UserRole).toString() + "}}");
            }
            if (menu.isEmpty()) return;
            if (auto *action = menu.exec(insertInitial->mapToGlobal(QPoint(0, insertInitial->height())))) {
                auto *initial = table->item(row, 3);
                initial->setText(initial->text() + action->data().toString());
                table->setCurrentCell(row, 3);
            }
        });
        QObject::connect(add, &QPushButton::clicked, &dialog, [append] { append(QJsonObject{{"name", "NEW_VAR"}, {"type", "int"}, {"scope", "global"}, {"initial", "0"}}); });
        QObject::connect(remove, &QPushButton::clicked, &dialog, [table] {
            QSet<int> rows; for (const auto &index : table->selectionModel()->selectedRows()) rows.insert(index.row());
            QList<int> sorted = rows.values(); std::sort(sorted.begin(), sorted.end(), std::greater<int>());
            for (int row : sorted) table->removeRow(row);
        });
        auto *box = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel); layout->addWidget(box);
        QObject::connect(box, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        QObject::connect(box, &QDialogButtonBox::accepted, &dialog, [this, table, &dialog] {
            QJsonArray variables;
            QSet<QString> names;
            for (int row = 0; row < table->rowCount(); ++row) {
                const QString variableName = table->item(row, 0)->text().trimmed();
                auto *scope = static_cast<QComboBox *>(table->cellWidget(row, 2));
                const QString function = scope->currentData().toString();
                const QString key = function + ":" + variableName.toUpper();
                if (variableName.isEmpty() || names.contains(key)) { QMessageBox::warning(&dialog, QStringLiteral("检查变量"), QStringLiteral("变量名不能为空，且同一作用域内不能重名。")); return; }
                names.insert(key);
                QJsonObject variable{{"id", table->item(row, 0)->data(Qt::UserRole).toString()}, {"name", variableName},
                    {"type", static_cast<QComboBox *>(table->cellWidget(row, 1))->currentData().toString()},
                    {"scope", scope->currentIndex() == 0 ? "global" : "local"}, {"initial", table->item(row, 3)->text()}};
                if (scope->currentIndex() != 0) variable["function"] = function;
                variables.append(variable);
            }
            project.data["variables"] = variables; changed(); dialog.accept();
        });
        if (dialog.exec() == QDialog::Accepted) graph();
    }
    bool save(bool saveAs = false)
    {
        QString path = filePath;
        if (saveAs || path.isEmpty()) {
            path = QFileDialog::getSaveFileName(q, QStringLiteral("保存积木项目"), path.isEmpty() ? "library.erbblocks" : path, QStringLiteral("ERB 积木项目 (*.erbblocks)"));
            if (path.isEmpty()) return false;
            if (!path.endsWith(".erbblocks", Qt::CaseInsensitive)) path += ".erbblocks";
        }
        try {
            QString error;
            if (!writeFile(path, project.toJson(), error)) { QMessageBox::critical(q, QStringLiteral("保存失败"), error); return false; }
        } catch (const std::exception &error) { QMessageBox::critical(q, QStringLiteral("保存失败"), QString::fromUtf8(error.what())); return false; }
        filePath = path; dirty = false; title(); q->statusBar()->showMessage(QStringLiteral("已保存 %1").arg(path), 5000); return true;
    }
    bool discard()
    {
        if (!dirty) return true;
        const auto answer = QMessageBox::warning(q, QStringLiteral("保存更改"), QStringLiteral("当前项目有未保存的更改。是否保存？"), QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
        if (answer == QMessageBox::Save) return save();
        return answer == QMessageBox::Discard;
    }
    void exportLibrary()
    {
        QMap<QString, QString> generated;
        try { generated = project.generate(); }
        catch (const std::exception &error) { preview(); QMessageBox::warning(q, QStringLiteral("无法导出"), QString::fromUtf8(error.what())); return; }
        const QString directory = QFileDialog::getExistingDirectory(q, QStringLiteral("选择 ERB 库导出目录")); if (directory.isEmpty()) return;
        QStringList existing;
        for (auto it = generated.cbegin(); it != generated.cend(); ++it) {
            if (QFileInfo(it.key()).fileName() != it.key() || it.key() == "." || it.key() == "..") {
                QMessageBox::critical(q, QStringLiteral("导出失败"), QStringLiteral("生成器返回了无效文件名。")); return;
            }
            if (QFile::exists(QDir(directory).filePath(it.key()))) existing.append(it.key());
        }
        if (!existing.isEmpty() && QMessageBox::question(q, QStringLiteral("覆盖文件"), QStringLiteral("以下文件已存在，是否覆盖？\n%1").arg(existing.join('\n'))) != QMessageBox::Yes) return;
        for (auto it = generated.cbegin(); it != generated.cend(); ++it) {
            QString error;
            if (!writeFile(QDir(directory).filePath(it.key()), it.value().toUtf8(), error)) { QMessageBox::critical(q, QStringLiteral("导出失败"), QStringLiteral("%1\n%2\n已成功写入的文件会保留。").arg(it.key(), error)); return; }
        }
        q->statusBar()->showMessage(QStringLiteral("已导出 ERB 库到 %1").arg(directory), 8000);
    }
    void resetUi()
    {
        selectedNode.clear(); currentFunction.clear();
        { const QSignalBlocker blocker(projectName); projectName->setText(project.data["name"].toString()); }
        functionList(); graph(); view->resetTransform();
        if (!blocks.isEmpty()) {
            view->fitInView(scene->itemsBoundingRect().adjusted(-40, -40, 40, 40), Qt::KeepAspectRatio);
            QTimer::singleShot(0, q, [this] {
                if (!blocks.isEmpty()) view->fitInView(scene->itemsBoundingRect().adjusted(-40, -40, 40, 40), Qt::KeepAspectRatio);
            });
        } else view->centerOn(0, 0);
        preview(); title();
    }
    void setup()
    {
        q->resize(1440, 920);
        previewTimer = new QTimer(q); previewTimer->setSingleShot(true); previewTimer->setInterval(220);
        QObject::connect(previewTimer, &QTimer::timeout, q, [this] { preview(); });
        auto *fileMenu = q->menuBar()->addMenu(QStringLiteral("文件(&F)"));
        auto *toolbar = q->addToolBar(QStringLiteral("项目")); toolbar->setMovable(false);
        auto action = [this, fileMenu, toolbar](const QString &label, const QKeySequence &shortcut, const std::function<void()> &callback) {
            auto *a = fileMenu->addAction(label); a->setShortcut(shortcut); toolbar->addAction(a);
            QObject::connect(a, &QAction::triggered, q, callback);
        };
        action(QStringLiteral("新建"), QKeySequence::New, [this] {
            if (!discard()) return;
            project.data = QJsonObject{{"version", 1}, {"name", QStringLiteral("新建 ERB 库")}, {"variables", QJsonArray()},
                {"functions", QJsonArray{QJsonObject{{"id", newId()}, {"name", "MAIN"}, {"entry", ""}}}}, {"nodes", QJsonArray()}};
            filePath.clear(); dirty = false; resetUi();
        });
        action(QStringLiteral("打开…"), QKeySequence::Open, [this] {
            const QString path = QFileDialog::getOpenFileName(q, QStringLiteral("打开积木项目"), filePath, QStringLiteral("ERB 积木项目 (*.erbblocks);;JSON (*.json)"));
            if (!path.isEmpty()) q->loadFile(path);
        });
        action(QStringLiteral("保存"), QKeySequence::Save, [this] { save(); });
        action(QStringLiteral("另存为…"), QKeySequence::SaveAs, [this] { save(true); });
        action(QStringLiteral("导出 ERB 库…"), QKeySequence(QStringLiteral("Ctrl+Shift+E")), [this] { exportLibrary(); });
        action(QStringLiteral("载入示例"), {}, [this] { if (discard()) { project = Project::example(); filePath.clear(); dirty = false; resetUi(); } });
        toolbar->addSeparator();
        auto *variables = toolbar->addAction(QStringLiteral("变量管理…")); QObject::connect(variables, &QAction::triggered, q, [this] { variablesDialog(); });
        auto *fit = toolbar->addAction(QStringLiteral("适应画布")); QObject::connect(fit, &QAction::triggered, q, [this] {
            if (!blocks.isEmpty()) view->fitInView(scene->itemsBoundingRect().adjusted(-40, -40, 40, 40), Qt::KeepAspectRatio);
        });
        auto *remove = new QAction(q); remove->setShortcut(QKeySequence::Delete); remove->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        auto *cancel = new QAction(q); cancel->setShortcut(QKeySequence(Qt::Key_Escape)); q->addAction(cancel);
        QObject::connect(cancel, &QAction::triggered, q, [this] { cancelConnection(); });
        auto *central = new QWidget; auto *outer = new QVBoxLayout(central);
        auto *nameRow = new QHBoxLayout; nameRow->addWidget(new QLabel(QStringLiteral("库名称"))); projectName = new QLineEdit; nameRow->addWidget(projectName);
        nameRow->addWidget(new QLabel(QStringLiteral("连线：输出 → 输入  |  Ctrl + 滚轮缩放"))); outer->addLayout(nameRow);
        QObject::connect(projectName, &QLineEdit::textEdited, q, [this](const QString &text) { project.data["name"] = text; changed(); });
        auto *split = new QSplitter; outer->addWidget(split, 1); q->setCentralWidget(central);
        auto *left = new QWidget; auto *leftLayout = new QVBoxLayout(left); left->setMinimumWidth(180);
        leftLayout->addWidget(new QLabel(QStringLiteral("函数"))); functions = new QListWidget; leftLayout->addWidget(functions, 1);
        auto *functionButtons = new QHBoxLayout;
        for (const auto &label : {QStringLiteral("添加"), QStringLiteral("改名"), QStringLiteral("删除")}) {
            auto *button = new QPushButton(label); functionButtons->addWidget(button);
            QObject::connect(button, &QPushButton::clicked, q, [this, label] {
                if (label == QStringLiteral("添加")) addFunction(); else if (label == QStringLiteral("改名")) renameFunction(); else deleteFunction();
            });
        }
        leftLayout->addLayout(functionButtons); leftLayout->addWidget(new QLabel(QStringLiteral("积木面板 · 点击添加")));
        for (const auto &kind : {"print", "set", "call", "if", "return", "raw"}) {
            auto *button = new QPushButton(kindName(kind)); button->setMinimumHeight(33); leftLayout->addWidget(button);
            QObject::connect(button, &QPushButton::clicked, q, [this, kind] { addNode(kind); });
        }
        auto *variableButton = new QPushButton(QStringLiteral("全局 / 局部变量…")); leftLayout->addWidget(variableButton);
        QObject::connect(variableButton, &QPushButton::clicked, q, [this] { variablesDialog(); }); split->addWidget(left);
        scene = new QGraphicsScene(q); view = new CanvasView(scene); view->setMinimumWidth(350); split->addWidget(view); view->addAction(remove);
        QObject::connect(remove, &QAction::triggered, q, [this] { deleteNodes(); });
        auto *right = new QSplitter(Qt::Vertical); right->setMinimumWidth(300);
        auto *scroll = new QScrollArea; scroll->setWidgetResizable(true); properties = new QWidget; form = new QFormLayout(properties);
        form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow); form->setRowWrapPolicy(QFormLayout::WrapLongRows); scroll->setWidget(properties); right->addWidget(scroll);
        auto *previewWidget = new QWidget; auto *previewLayout = new QVBoxLayout(previewWidget); previewLayout->setContentsMargins(0, 0, 0, 0);
        validation = new QLabel; validation->setWordWrap(true); validation->setTextInteractionFlags(Qt::TextSelectableByMouse); previewLayout->addWidget(validation);
        codeTabs = new QTabWidget; previewLayout->addWidget(codeTabs); right->addWidget(previewWidget); right->setSizes({380, 400}); split->addWidget(right);
        split->setStretchFactor(0, 0); split->setStretchFactor(1, 1); split->setStretchFactor(2, 0); split->setSizes({210, 760, 420});
        QObject::connect(functions, &QListWidget::currentItemChanged, q, [this](QListWidgetItem *item) {
            currentFunction = item ? item->data(Qt::UserRole).toString() : QString(); selectedNode.clear(); graph();
            if (!blocks.isEmpty()) view->centerOn(blocks.first());
        });
        QObject::connect(scene, &QGraphicsScene::selectionChanged, q, [this] {
            if (rebuilding) return;
            selectedNode.clear();
            const auto selected = scene->selectedItems();
            if (!selected.isEmpty()) if (auto *block = dynamic_cast<BlockItem *>(selected.first())) selectedNode = block->node["id"].toString();
            inspector();
        });
        resetUi();
    }
};

EditorWindow::EditorWindow(QWidget *parent) : QMainWindow(parent), d(std::make_unique<Impl>(this)) { d->setup(); }
EditorWindow::~EditorWindow()
{
    // The scene belongs to the window, while callbacks capture Impl. Tear it
    // down before Impl is destroyed and before QObject deletes its children.
    d->rebuilding = true;
    QObject::disconnect(d->scene, nullptr, this, nullptr);
    d->scene->clear();
}

bool EditorWindow::loadFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) { QMessageBox::critical(this, QStringLiteral("打开失败"), file.errorString()); return false; }
    Project loaded;
    try { loaded = Project::fromJson(file.readAll()); }
    catch (const std::exception &error) { QMessageBox::critical(this, QStringLiteral("项目格式错误"), QString::fromUtf8(error.what())); return false; }
    if (!d->discard()) return false;
    d->project = loaded; d->filePath = path; d->dirty = false; d->resetUi(); return true;
}
void EditorWindow::closeEvent(QCloseEvent *event)
{
    if (d->discard()) event->accept(); else event->ignore();
}

} // namespace ErbBlocks
