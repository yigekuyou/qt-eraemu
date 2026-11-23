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
// ---------------------------------------------------------------------------
// fork_xml.cpp —— XML_* 族（18 条）「仿照语义」自研实现
//
// C# 语义：System.Xml.XmlDocument + **XPath SelectNodes**（Creator.Method.cs:54-1270）。
// 本移植不引入第三方 XML 库，也**不链接 Qt6::Xml**：
//   · 解析/序列化：Qt6::Core 的 QXmlStreamReader（已链接，零新依赖）
//   · 文档模型  ：自建小 DOM（元素/文本/属性/注释/PI + 父指针，够增删改查）
//   · 路径选择  ：**自研 XPath 子集**（Qt 6 已移除 XML Patterns，没有现成的）
//      支持：`/a/b`、`./k`、`//t`、`.`、`..`、`@attr`、`*`、`[n]`（1 起算）、`[@attr='value']`（单双引号）
//      —— 覆盖 era 游戏与本文档用例里出现的全部写法（见 test/data/functions/XML_*.md）。
//
// 文档字典 = C# VariableData.DataXmlDocument（键 = 下标字符串）。
// 取值样式（XML_GET/SET）：0=Value / 1=InnerText / 2=InnerXml / 3=OuterXml / 4=Name。
// ---------------------------------------------------------------------------

#include "print_template.h"
#include <QList>
#include <QString>
#include <QStringList>
#include <QXmlStreamReader>
#include <algorithm>
#include <memory>
#include <stdexcept>

#include "fork_support.h"
#include "ExtensionApi/extension_api.h"
#include "extension_context.h"
#include "extension_registry.h"
#include "expression_ast.h"
#include "variable_storage.h"
#include "era_binary_data.h"
#include <QCoreApplication>

namespace forkxml {

struct XNode;
using XNodePtr = std::shared_ptr<XNode>;

struct XNode : public std::enable_shared_from_this<XNode> {
    enum Kind { Document, Element, Text, Attribute, Comment, PI };
    Kind kind = Element;
    QString name;                                        // 元素/属性/PI 名
    QString text;                                        // 文本内容 / 属性值
    QList<QPair<QString, QString>> attrs;                // 元素属性（有序）
    QList<XNodePtr> children;                            // 元素子节点
    XNode* parent = nullptr;                             // 便于 InsertBefore/After/Remove

    [[nodiscard]] bool isElement() const { return kind == Element; }
};

struct Store { QHash<QString, XNodePtr> objects; };

namespace {

using namespace forksupport;

// ---------------------------------------------------------------------------
// 小 DOM
// ---------------------------------------------------------------------------
[[nodiscard]] QString escapeText(const QString& s) {
    QString o;
    o.reserve(s.size());
    for (const QChar c : s) {
        if (c == QLatin1Char('&')) o += QLatin1String("&amp;");
        else if (c == QLatin1Char('<')) o += QLatin1String("&lt;");
        else if (c == QLatin1Char('>')) o += QLatin1String("&gt;");
        else o += c;
    }
    return o;
}

[[nodiscard]] QString escapeAttr(const QString& s) {
    QString o;
    o.reserve(s.size());
    for (const QChar c : s) {
        if (c == QLatin1Char('&')) o += QLatin1String("&amp;");
        else if (c == QLatin1Char('<')) o += QLatin1String("&lt;");
        else if (c == QLatin1Char('>')) o += QLatin1String("&gt;");
        else if (c == QLatin1Char('"')) o += QLatin1String("&quot;");
        else if (c == QLatin1Char('\n')) o += QLatin1String("&#xA;");
        else if (c == QLatin1Char('\r')) o += QLatin1String("&#xD;");
        else if (c == QLatin1Char('\t')) o += QLatin1String("&#x9;");
        else o += c;
    }
    return o;
}

[[nodiscard]] QString serializeAttribute(const QString& name, const QString& value) {
    return name + QStringLiteral("=\"") + escapeAttr(value) + QLatin1Char('"');
}

[[nodiscard]] QString serialize(const XNodePtr& n);

[[nodiscard]] QString serializeChildren(const XNodePtr& n) {
    QString o;
    for (const XNodePtr& c : n->children) o += serialize(c);
    return o;
}

[[nodiscard]] QString serialize(const XNodePtr& n) {
    if (!n) return QString();
    switch (n->kind) {
    case XNode::Document: return serializeChildren(n);
    case XNode::Text:     return escapeText(n->text);
    case XNode::Comment:  return QStringLiteral("<!--") + n->text + QStringLiteral("-->");
    case XNode::PI:       return QStringLiteral("<?") + n->name + QLatin1Char(' ')
                               + n->text + QStringLiteral("?>");
    case XNode::Attribute: return serializeAttribute(n->name, n->text);
    case XNode::Element: {
        QString o = QLatin1Char('<') + n->name;
        for (const auto& a : n->attrs)
            o += QLatin1Char(' ') + serializeAttribute(a.first, a.second);
        if (n->children.isEmpty()) { o += QStringLiteral(" />"); return o; }
        o += QLatin1Char('>');
        o += serializeChildren(n);
        o += QStringLiteral("</") + n->name + QLatin1Char('>');
        return o;
    }
    }
    return QString();
}

// InnerText：子树内全部文本拼接（对齐 XmlNode.InnerText）
void collectInnerText(const XNodePtr& n, QString& out) {
    if (!n) return;
    if (n->kind == XNode::Text || n->kind == XNode::Attribute
        || n->kind == XNode::Comment || n->kind == XNode::PI) out += n->text;
    for (const XNodePtr& c : n->children) collectInnerText(c, out);
}

[[nodiscard]] QString nodeName(const XNodePtr& n) {
    switch (n->kind) {
    case XNode::Text:    return QStringLiteral("#text");
    case XNode::Document: return QStringLiteral("#document");
    case XNode::Comment: return QStringLiteral("#comment");
    default: return n->name;
    }
}

[[nodiscard]] QString nodeValue(const XNodePtr& n) {
    switch (n->kind) {
    case XNode::Attribute:
    case XNode::Text:
    case XNode::Comment:
    case XNode::PI: return n->text;
    default: return QString();          // 元素/文档：XmlNode.Value == null -> ""
    }
}


// ---------------------------------------------------------------------------
// 解析（QXmlStreamReader -> 小 DOM）
// ---------------------------------------------------------------------------
XNodePtr parseXml(const QString& xml, bool& ok, bool preserveWhitespace = false) {
    ok = false;
    QXmlStreamReader r(xml);
    XNodePtr doc = std::make_shared<XNode>();
    doc->kind = XNode::Document;
    XNode* cur = doc.get();
    while (!r.atEnd()) {
        const QXmlStreamReader::TokenType t = r.readNext();
        switch (t) {
        case QXmlStreamReader::StartElement: {
            XNodePtr e = std::make_shared<XNode>();
            e->kind = XNode::Element;
            e->name = r.name().toString();
            for (const QXmlStreamAttribute& a : r.attributes())
                e->attrs.append({ a.name().toString(), a.value().toString() });
            e->parent = cur;
            cur->children.append(e);
            cur = e.get();
            break;
        }
        case QXmlStreamReader::EndElement:
            if (cur->parent != nullptr) cur = cur->parent;
            break;
        case QXmlStreamReader::Characters:
            if (preserveWhitespace || !r.isWhitespace() || r.isCDATA()) {
                XNodePtr txt = std::make_shared<XNode>();
                txt->kind = XNode::Text;
                txt->text = r.text().toString();
                txt->parent = cur;
                cur->children.append(txt);
            }
            break;
        case QXmlStreamReader::Comment: {
            XNodePtr c = std::make_shared<XNode>();
            c->kind = XNode::Comment;
            c->text = r.text().toString();
            c->parent = cur;
            cur->children.append(c);
            break;
        }
        case QXmlStreamReader::ProcessingInstruction: {
            XNodePtr p = std::make_shared<XNode>();
            p->kind = XNode::PI;
            p->name = r.processingInstructionTarget().toString();
            p->text = r.processingInstructionData().toString();
            p->parent = cur;
            cur->children.append(p);
            break;
        }
        default: break;
        }
    }
    if (r.hasError() || doc->children.isEmpty()) return nullptr;
    ok = true;
    return doc;
}

// ---------------------------------------------------------------------------
// XPath 子集
//   path := ('/' | '//')? step ('/' | '//') step*
//   step := '.' | '..' | '@' name | '*' | name   （可带 [n] 位置谓词或 [@attr='value'] 属性等值谓词）
// ---------------------------------------------------------------------------
struct XStep {
    enum Type { Name, Wildcard, Self, Parent, Attr } type = Name;
    QString name;
    int index = -1;          // [n]，1 起算；-1 = 无谓词
    QString attrName;
    QString attrValue;
    bool descendant = false; // 该步前面是 '//'
};

bool parseXPath(const QString& path, QList<XStep>& steps) {
    int i = 0;
    const int n = path.size();
    // 跳过开头空白
    while (i < n && path.at(i).isSpace()) ++i;
    bool pendingDescendant = false;
    if (i < n && path.at(i) == QLatin1Char('/')) { ++i; pendingDescendant = (i < n && path.at(i) == QLatin1Char('/')); if (pendingDescendant) ++i; }
    while (i < n) {
        XStep s;
        s.descendant = pendingDescendant;
        pendingDescendant = false;
        if (path.at(i) == QLatin1Char('.')) {
            if (i + 1 < n && path.at(i + 1) == QLatin1Char('.')) { s.type = XStep::Parent; i += 2; }
            else { s.type = XStep::Self; i += 1; }
        } else if (path.at(i) == QLatin1Char('@')) {
            ++i;
            const int b = i;
            while (i < n && (path.at(i).isLetterOrNumber() || path.at(i) == QLatin1Char('_')
                             || path.at(i) == QLatin1Char('-') || path.at(i) == QLatin1Char('.'))) ++i;
            s.type = XStep::Attr;
            s.name = path.mid(b, i - b);
            if (s.name.isEmpty()) return false;
        } else if (path.at(i) == QLatin1Char('*')) {
            s.type = XStep::Wildcard;
            ++i;
        } else if (path.at(i).isLetterOrNumber() || path.at(i) == QLatin1Char('_')) {
            const int b = i;
            while (i < n && (path.at(i).isLetterOrNumber() || path.at(i) == QLatin1Char('_')
                             || path.at(i) == QLatin1Char('-') || path.at(i) == QLatin1Char('.')
                             || path.at(i) == QLatin1Char(':'))) ++i;
            s.type = XStep::Name;
            s.name = path.mid(b, i - b);
        } else {
            return false;
        }
        // XPath literals may contain '/' or ']'; only an unquoted ']' ends
        // the predicate. Attribute names and values remain case-sensitive,
        // as in XmlDocument.SelectNodes (Creator.Method.cs:112).
        if (i < n && path.at(i) == QLatin1Char('[')) {
            int close = i + 1;
            QChar quote;
            for (; close < n; ++close) {
                const QChar c = path.at(close);
                if (!quote.isNull()) {
                    if (c == quote) quote = QChar();
                } else if (c == QLatin1Char('\'') || c == QLatin1Char('"')) {
                    quote = c;
                } else if (c == QLatin1Char(']')) {
                    break;
                }
            }
            if (close == n) return false;
            const QString predicate = path.mid(i + 1, close - i - 1).trimmed();
            if (predicate.startsWith(QLatin1Char('@'))) {
                int pos = 1;
                while (pos < predicate.size()) {
                    const QChar c = predicate.at(pos);
                    if (!c.isLetterOrNumber() && c != QLatin1Char('_')
                        && c != QLatin1Char('-') && c != QLatin1Char('.')
                        && c != QLatin1Char(':')) break;
                    ++pos;
                }
                s.attrName = predicate.mid(1, pos - 1);
                const QString tail = predicate.mid(pos).trimmed();
                if (s.attrName.isEmpty() || !tail.startsWith(QLatin1Char('='))) return false;
                const QString literal = tail.mid(1).trimmed();
                if (literal.size() < 2) return false;
                const QChar delimiter = literal.front();
                if ((delimiter != QLatin1Char('\'') && delimiter != QLatin1Char('"'))
                    || literal.back() != delimiter) return false;
                s.attrValue = literal.mid(1, literal.size() - 2);
                if (s.attrValue.contains(delimiter)) return false;
            } else {
                bool okNum = false;
                const int idx = predicate.toInt(&okNum);
                if (!okNum || idx < 1) return false;
                s.index = idx;
            }
            i = close + 1;
        }
        steps.append(s);
        if (i < n && path.at(i) == QLatin1Char('/')) {
            ++i;
            pendingDescendant = (i < n && path.at(i) == QLatin1Char('/'));
            if (pendingDescendant) ++i;
        } else if (i < n) {
            return false;                          // 多余字符
        }
    }
    return true;
}

void collectDescendants(const XNodePtr& n, QList<XNodePtr>& out) {
    for (const XNodePtr& c : n->children) {
        out.append(c);
        collectDescendants(c, out);
    }
}

// 单步选择（不含谓词）
void selectStep(const QList<XNodePtr>& cur, const XStep& s, QList<XNodePtr>& out) {
    for (const XNodePtr& n : cur) {
        if (s.type == XStep::Self) { out.append(n); continue; }
        if (s.type == XStep::Parent) { if (n->parent) out.append(n->parent->shared_from_this()); continue; }

        // 属性步：属性不在 children 里，直接在元素自身的 attrs 中找
        // （`//a/@id`、`/root/b/@k` 这类路径）
        if (s.type == XStep::Attr) {
            QList<XNodePtr> elems = s.descendant ? QList<XNodePtr>{ n } : QList<XNodePtr>{ n };
            if (s.descendant) { elems.clear(); elems.append(n); collectDescendants(n, elems); }
            for (const XNodePtr& e : elems) {
                if (e->kind != XNode::Element) continue;
                for (const auto& a : e->attrs) {
                    if (a.first != s.name) continue;
                    XNodePtr an = std::make_shared<XNode>();
                    an->kind = XNode::Attribute;
                    an->name = a.first;
                    an->text = a.second;
                    an->parent = e.get();
                    out.append(an);
                }
            }
            continue;
        }

        QList<XNodePtr> cand;
        if (s.descendant) {
            collectDescendants(n, cand);
        } else {
            cand = n->children;
        }
        for (const XNodePtr& c : cand) {
            if (s.type == XStep::Name) {
                if (c->kind == XNode::Element && c->name == s.name) out.append(c);
            } else if (s.type == XStep::Wildcard) {
                if (c->kind == XNode::Element) out.append(c);
            }
        }
    }
}

QList<XNodePtr> selectNodes(const XNodePtr& doc, const QString& path, bool& ok) {
    QList<XNodePtr> cur{ doc };
    QList<XStep> steps;
    ok = parseXPath(path, steps);
    if (!ok) return {};
    for (const XStep& s : steps) {
        QList<XNodePtr> next;
        selectStep(cur, s, next);
        if (!s.attrName.isEmpty()) {
            next.removeIf([&s](const XNodePtr& node) {
                for (const auto& attr : node->attrs)
                    if (attr.first == s.attrName && attr.second == s.attrValue) return false;
                return true;
            });
        }
        if (s.index > 0) {
            if (next.size() < s.index) next.clear();
            else next = { next.at(s.index - 1) };
        }
        cur = next;
        if (cur.isEmpty()) break;
    }
    return cur;
}

// ---------------------------------------------------------------------------
// 文档字典与「参数 0」解析
// ---------------------------------------------------------------------------


// 参数 0 的重载形态：
//   返回 true  -> 直接操作字典里的文档 id（docId 有效）
//   返回 false -> 参数 0 是 XML 文本（临时文档；若为变量则 saveToVar 保留完整引用）
bool resolveDocArg(const QList<QVariant>& a, const QList<const ExpressionNode*>& nodes,
                   bool byName, QString& docId, const ExpressionNode*& saveToVar, XNodePtr& tempDoc, bool& ok)
{
    ok = true;
    saveToVar = nullptr;
    const ExpressionNode* node0 = nodes.isEmpty() ? nullptr : nodes.at(0);
    const bool argIsInt = node0 != nullptr && node0->valueType() == OperandType::Int;
    const bool argIsStr = node0 != nullptr && node0->valueType() == OperandType::Str;
    if (argIsInt || (byName && argIsStr)) {
        docId = stringText(a.value(0));
        return true;
    }
    // 临时文档：解析 XML 文本
    bool parsed = false;
    tempDoc = parseXml(stringText(a.value(0)), parsed);
    if (!parsed) { ok = false; return false; }
    if (node0 && node0->kind() == NodeKind::Variable) saveToVar = node0;
    return false;
}

// 回写单个字符串变量时必须保留下标与作用域，不能按数组输出的方式固定写 :0。
void saveDocToVariable(const ExtensionContext& ctx, const ExpressionNode* target,
                       const XNodePtr& doc)
{
    if (!target) return;
    if (!ctx.assignVariable || !ctx.assignVariable(*target, serialize(doc)))
        throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "XML 无法回写字符串变量").toStdString());
}

// XML_GET 的样式取值
QString styleValue(const XNodePtr& n, qint64 style) {
    switch (style) {
    case 1: { QString t; collectInnerText(n, t); return t; }
    case 2: return n->kind == XNode::Attribute ? escapeAttr(n->text) : serializeChildren(n);
    case 3: return serialize(n);
    case 4: return nodeName(n);
    default: return nodeValue(n);
    }
}

// XPath represents attribute hits as temporary views of the owner's ordered attribute list.
bool setAttributeValue(const XNodePtr& n, QString val, qint64 style) {
    if (!n->parent) return false;
    if (style == 2) {
        // Parse as attribute content: entities are expanded and literal markup is rejected.
        val.replace(QLatin1Char('"'), QStringLiteral("&quot;"));
        QXmlStreamReader reader(QStringLiteral("<_ a=\"") + val + QStringLiteral("\"/>"));
        if (!reader.readNextStartElement()) return false;
        val = reader.attributes().value(QLatin1String("a")).toString();
    }
    for (auto& attr : n->parent->attrs) {
        if (attr.first == n->name) {
            attr.second = val;
            n->text = val;
            return true;
        }
    }
    return false;
}

bool setStyleValue(const XNodePtr& n, const QString& val, qint64 style) {
    if (n->kind == XNode::Attribute) return setAttributeValue(n, val, style);
    switch (style) {
    case 1: {
        // InnerText = val：清空子节点，放一个文本节点
        n->children.clear();
        XNodePtr t = std::make_shared<XNode>();
        t->kind = XNode::Text;
        t->text = val;
        t->parent = n.get();
        n->children.append(t);
        return true;
    }
    case 2: {
        // InnerXml = val：解析后替换子节点
        bool ok = false;
        XNodePtr frag = parseXml(QStringLiteral("<_>") + val + QStringLiteral("</_>"), ok);
        if (!ok) return false;
        n->children.clear();
        if (frag->children.isEmpty()) return true;
        for (const XNodePtr& c : frag->children.at(0)->children) {
            c->parent = n.get();
            n->children.append(c);
        }
        return true;
    }
    default:
        if (n->kind == XNode::Text) {
            n->text = val;
            return true;
        }
        if (n->kind == XNode::Element) {
            n->children.clear();
            XNodePtr text = std::make_shared<XNode>();
            text->kind = XNode::Text;
            text->text = val;
            text->parent = n.get();
            n->children.append(text);
            return true;
        }
        return false;
    }
}

// 增删改（父指针维护）
XNodePtr cloneNode(const XNodePtr& node, XNode* parent = nullptr) {
    XNodePtr copy = std::make_shared<XNode>();
    copy->kind = node->kind;
    copy->name = node->name;
    copy->text = node->text;
    copy->attrs = node->attrs;
    copy->parent = parent;
    for (const XNodePtr& child : node->children) copy->children.append(cloneNode(child, copy.get()));
    return copy;
}

bool insertRelative(const XNodePtr& target, const XNodePtr& child, int method, bool isAttr) {
    if (isAttr) {
        XNode* owner = method == 0 ? target.get() : target->parent;
        if (!owner || !owner->isElement() || (method != 0 && target->kind != XNode::Attribute))
            return false;
        auto& attrs = owner->attrs;
        qsizetype at = attrs.size();
        if (method != 0) {
            const auto ref = std::find_if(attrs.cbegin(), attrs.cend(), [&](const auto& attr) {
                return attr.first == target->name;
            });
            if (ref == attrs.cend()) return false;
            if (child->name == target->name) {
                attrs[ref - attrs.cbegin()].second = child->text;
                return true;
            }
            at = ref - attrs.cbegin() + (method == 2 ? 1 : 0);
        }
        // An element may contain only one attribute with a given name.
        const auto existing = std::find_if(attrs.cbegin(), attrs.cend(), [&](const auto& attr) {
            return attr.first == child->name;
        });
        if (existing != attrs.cend()) {
            const qsizetype index = existing - attrs.cbegin();
            attrs.removeAt(index);
            if (index < at) --at;
        }
        attrs.insert(at, { child->name, child->text });
        return true;
    }
    if (method == 0) {
        if (!target->isElement()) return false;
        target->children.append(cloneNode(child, target.get()));
        return true;
    }
    XNode* parent = target->parent;
    // Sibling insertion must not put a second root element in the document.
    if (!parent || !parent->isElement()) return false;
    const qsizetype at = parent->children.indexOf(target);
    if (at < 0) return false;
    parent->children.insert(at + (method == 2 ? 1 : 0), cloneNode(child, parent));
    return true;
}

bool removeNode(const XNodePtr& n) {
    if (n->parent == nullptr) return false;
    XNode* p = n->parent;
    if (n->kind == XNode::Attribute) {
        for (int i = 0; i < p->attrs.size(); ++i) {
            if (p->attrs.at(i).first == n->name) { p->attrs.removeAt(i); return true; }
        }
        return false;
    }
    for (int i = 0; i < p->children.size(); ++i) {
        if (p->children.at(i).get() == n.get()) { p->children.removeAt(i); return true; }
    }
    return false;
}

bool replaceNode(const XNodePtr& oldNode, const XNodePtr& newNode) {
    if (oldNode->parent == nullptr) return false;
    XNode* parent = oldNode->parent;
    if (!parent->children.contains(oldNode)) return false;
    // XmlNode.ReplaceChild moves an already attached replacement node.
    if (XNode* previousParent = newNode->parent)
        previousParent->children.removeOne(newNode);
    const qsizetype index = parent->children.indexOf(oldNode);
    newNode->parent = parent;
    oldNode->parent = nullptr;
    parent->children.replace(index, newNode);
    return true;
}

} // namespace

bool readMapXml(const QString& xml, QList<QPair<QString, QString>>& entries)
{
    bool parsed = false;
    const XNodePtr doc = parseXml(xml, parsed, true);
    if (!parsed) return false;
    bool pathOk = false;
    if (selectNodes(doc, QStringLiteral("/map"), pathOk).isEmpty()) return false;
    for (const XNodePtr& entry : selectNodes(doc, QStringLiteral("/map/p"), pathOk)) {
        const auto keys = selectNodes(entry, QStringLiteral("k"), pathOk);
        const auto values = selectNodes(entry, QStringLiteral("v"), pathOk);
        if (keys.size() != 1 || values.size() != 1) continue;
        const XNodePtr& value = values.first();
        // Plain text (including escaped markup) round-trips as decoded text. Keep
        // actual nested XML as markup for callers importing hand-written MAP XML.
        const bool hasMarkup = std::any_of(value->children.cbegin(), value->children.cend(),
                                           [](const XNodePtr& n) { return n->kind != XNode::Text; });
        entries.append({ styleValue(keys.first(), 1), styleValue(value, hasMarkup ? 2 : 1) });
    }
    return true;
}

// 读档用：把存档扩展段里的 Xml（C# `doc.OuterXml`）写回文档字典。
// 与 XML_DOCUMENT 的区别只在用途：那个是 ERB 显式建文档、同名算失败；
// 这里是**恢复**存档里的同名文档（读档本来就要覆盖当前状态），解析失败不动既有项。
QList<EraBinaryData::Extension> capture(const VariableStorage& owner, const QStringList& keys)
{
    QList<EraBinaryData::Extension> out;
    for (const QString& key : keys) {
        const auto it = owner.forkDocuments().objects.constFind(key);
        if (it == owner.forkDocuments().objects.cend()) continue;
        EraBinaryData::Extension e; e.tag = quint8(EraSave1808::EmTag::Xml); e.key = key;
        e.strings = {serialize(it.value())}; out.append(std::move(e));
    }
    return out;
}

void clear(VariableStorage& owner, const QStringList& keys)
{
    for (const QString& key : keys) owner.forkDocuments().objects.remove(key);
}

bool validateDocument(const QString& outerXml)
{
    bool ok = false;
    (void)parseXml(outerXml, ok);
    return ok;
}

bool restoreDocument(VariableStorage& owner, const QString& id, const QString& outerXml)
{
    bool ok = false;
    XNodePtr doc = parseXml(outerXml, ok);
    if (!ok) return false;
    owner.forkDocuments().objects.insert(id, doc);
    return true;
}

bool document(VariableStorage& owner, const QString& id, const QString& xml)
{
    auto& objects = owner.forkDocuments().objects;
    if (objects.contains(id)) return false;
    bool ok = false;
    XNodePtr parsed = parseXml(xml, ok);
    if (!ok) return false;
    objects.insert(id, parsed);
    return true;
}

bool exists(const VariableStorage& owner, const QString& id)
{
    return owner.forkDocuments().objects.contains(id);
}

bool release(VariableStorage& owner, const QString& id)
{
    return owner.forkDocuments().objects.remove(id) > 0;
}

QString toString(const VariableStorage& owner, const QString& id)
{
    const auto& objects = owner.forkDocuments().objects;
    return objects.contains(id) ? serialize(objects.value(id)) : QString();
}

void registerBasicXmlExtensions(emuera::extension::Registrar& registrar)
{
    using emuera::extension::ValueType;
    registrar.registerExpression(QStringLiteral("XML_DOCUMENT"), ValueType::Int, 2, 2,
        [](const emuera::extension::Call& call, emuera::extension::Runtime& runtime, QVariant& out) {
            const auto& a = call.arguments;
            out = QVariant::fromValue<qint64>(runtime.xml.document && runtime.xml.document(a.at(0).value.toString(), a.at(1).value.toString()) ? 1 : 0);
            return true;
        });
    registrar.registerExpression(QStringLiteral("XML_EXIST"), ValueType::Int, 1, 1,
        [](const emuera::extension::Call& call, emuera::extension::Runtime& runtime, QVariant& out) {
            out = QVariant::fromValue<qint64>(runtime.xml.exists && runtime.xml.exists(call.arguments.at(0).value.toString()) ? 1 : 0);
            return true;
        });
    registrar.registerExpression(QStringLiteral("XML_RELEASE"), ValueType::Int, 1, 1,
        [](const emuera::extension::Call& call, emuera::extension::Runtime& runtime, QVariant& out) {
            out = QVariant::fromValue<qint64>(runtime.xml.release && runtime.xml.release(call.arguments.at(0).value.toString()) ? 1 : 0);
            return true;
        });
    registrar.registerExpression(QStringLiteral("XML_TOSTR"), ValueType::Str, 1, 1,
        [](const emuera::extension::Call& call, emuera::extension::Runtime& runtime, QVariant& out) {
            out = runtime.xml.toString ? runtime.xml.toString(call.arguments.at(0).value.toString()) : QString();
            return true;
        });
}

// ---------------------------------------------------------------------------
// 注册
// ---------------------------------------------------------------------------
void registerXmlExtensions(ExtensionRegistry& ext, ExtensionContext& context)
{
    const ExtensionContext& ctx = context;
    // XML_DOCUMENT / XML_EXIST / XML_RELEASE（Creator.Method.cs:739）
    ext.regExpr(QStringLiteral("XML_DOCUMENT"), OperandType::Int, 2, 2,
        [&ctx](const QList<QVariant>& a, const QList<const ExpressionNode*>&, QVariant& out) {
            const QString id = stringText(a.value(0));
            auto& store = ctx.storage->forkDocuments().objects;
            if (store.contains(id)) { out = QVariant::fromValue<qint64>(0); return true; }
            bool ok = false;
            XNodePtr doc = parseXml(stringText(a.value(1)), ok);
            if (!ok) { out = QVariant::fromValue<qint64>(0); return true; }   // C# 抛 CodeEE；容错记 0
            store.insert(id, doc);
            out = QVariant::fromValue<qint64>(1);
            return true;
        });

    ext.regExpr(QStringLiteral("XML_EXIST"), OperandType::Int, 1, 1,
        [&ctx](const QList<QVariant>& a, const QList<const ExpressionNode*>&, QVariant& out) {
            out = QVariant::fromValue<qint64>(ctx.storage->forkDocuments().objects.contains(stringText(a.value(0))) ? 1 : 0);
            return true;
        });

    ext.regExpr(QStringLiteral("XML_RELEASE"), OperandType::Int, 1, 1,
        [&ctx](const QList<QVariant>& a, const QList<const ExpressionNode*>&, QVariant& out) {
            out = QVariant::fromValue<qint64>(ctx.storage->forkDocuments().objects.remove(stringText(a.value(0))) > 0 ? 1 : 0);
            return true;
        });

    ext.regExpr(QStringLiteral("XML_TOSTR"), OperandType::Str, 1, 1,
        [&ctx](const QList<QVariant>& a, const QList<const ExpressionNode*>&, QVariant& out) {
            auto& store = ctx.storage->forkDocuments().objects;
            const QString id = stringText(a.value(0));
            out = store.contains(id) ? serialize(store.value(id)) : QString();
            return true;
        });

    // XML_GET / XML_GET_BYNAME: argument 3 is an output array or a nonzero RESULTS flag.
    auto xmlGet = [&ctx](bool byName) {
        return [&ctx, byName](const QList<QVariant>& a, const QList<const ExpressionNode*>& nodes,
                               QVariant& out) {
            QString docId;
            const ExpressionNode* saveToVar = nullptr;
            XNodePtr temp;
            bool ok = true;
            const bool byId = resolveDocArg(a, nodes, byName, docId, saveToVar, temp, ok);
            if (!ok) { out = QVariant::fromValue<qint64>(0); return true; }
            XNodePtr doc = byId ? ctx.storage->forkDocuments().objects.value(docId) : temp;
            if (!doc) { out = QVariant::fromValue<qint64>(-1); return true; }

            bool pathOk = false;
            const QList<XNodePtr> hits = selectNodes(doc, stringText(a.value(1)), pathOk);
            if (!pathOk) { out = QVariant::fromValue<qint64>(0); return true; }

            if (const ExpressionNode* output = nodes.value(2)) {
                const bool useFlag = output->valueType() == OperandType::Int;
                const QString target = useFlag
                    ? (a.value(2).toLongLong() != 0 ? QStringLiteral("RESULTS") : QString())
                    : refTargetName(output);
                if (!target.isEmpty()) {
                    const qint64 style = a.value(3).toLongLong();
                    const int cap = arrayCapacity(ctx.storage, target);
                    const qsizetype count = cap > 0 ? qMin(hits.size(), cap) : hits.size();
                    for (int i = 0; i < count; ++i)
                        writeStr(ctx.storage, target, i, styleValue(hits.at(i), style));
                }
            }
            out = QVariant::fromValue<qint64>(hits.size());
            return true;
        };
    };
    ext.regExpr(QStringLiteral("XML_GET"), OperandType::Int, 2, 4, xmlGet(false));
    ext.regExpr(QStringLiteral("XML_GET_BYNAME"), OperandType::Int, 2, 4, xmlGet(true));

    // XML_SET / XML_SET_BYNAME（Creator.Method.cs:791）
    auto xmlSet = [](bool byName) {
        return [byName](const QList<QVariant>& a, const QList<const ExpressionNode*>& nodes,
                        QVariant& out, const ExtensionContext* ctx) {
            QString docId;
            const ExpressionNode* saveToVar = nullptr;
            XNodePtr temp;
            bool ok = true;
            const bool byId = resolveDocArg(a, nodes, byName, docId, saveToVar, temp, ok);
            if (!ok) { out = QVariant::fromValue<qint64>(0); return; }
            XNodePtr doc = byId ? ctx->storage->forkDocuments().objects.value(docId) : temp;
            if (!doc) { out = QVariant::fromValue<qint64>(-1); return; }
            bool pathOk = false;
            const QList<XNodePtr> hits = selectNodes(doc, stringText(a.value(1)), pathOk);
            if (!pathOk) { out = QVariant::fromValue<qint64>(0); return; }
            const QString val = stringText(a.value(2));
            const bool setAll = a.size() >= 4 && a.value(3).toLongLong() != 0;
            qint64 style = a.size() >= 5 ? a.value(4).toLongLong() : 0;
            if (style < 0 || style > 2) style = 0;
            if (!hits.isEmpty()) {
                if (hits.size() == 1) setStyleValue(hits.at(0), val, style);
                else if (setAll) for (const XNodePtr& n : hits) setStyleValue(n, val, style);
                saveDocToVariable(*ctx, saveToVar, doc);
            }
            out = QVariant::fromValue<qint64>(hits.size());
        };
    };
    {
        auto f = xmlSet(false);
        ext.regExpr(QStringLiteral("XML_SET"), OperandType::Int, 3, 5,
            [f, &ctx](const QList<QVariant>& a, const QList<const ExpressionNode*>& nodes, QVariant& out) {
                f(a, nodes, out, &ctx);
                return true;
            });
        auto g = xmlSet(true);
        ext.regExpr(QStringLiteral("XML_SET_BYNAME"), OperandType::Int, 3, 5,
            [g, &ctx](const QList<QVariant>& a, const QList<const ExpressionNode*>& nodes, QVariant& out) {
                g(a, nodes, out, &ctx);
                return true;
            });
    }

    // XML_ADDNODE / XML_ADDNODE_BYNAME（Creator.Method.cs:893）
    auto xmlAddNode = [](bool byName, bool attribute) {
        return [byName, attribute](const QList<QVariant>& a,
                                   const QList<const ExpressionNode*>& nodes,
                                   QVariant& out, const ExtensionContext* ctx) {
            QString docId;
            const ExpressionNode* saveToVar = nullptr;
            XNodePtr temp;
            bool ok = true;
            const bool byId = resolveDocArg(a, nodes, byName, docId, saveToVar, temp, ok);
            if (!ok) { out = QVariant::fromValue<qint64>(0); return; }
            XNodePtr doc = byId ? ctx->storage->forkDocuments().objects.value(docId) : temp;
            if (!doc) { out = QVariant::fromValue<qint64>(-1); return; }
            bool pathOk = false;
            const QList<XNodePtr> hits = selectNodes(doc, stringText(a.value(1)), pathOk);
            if (!pathOk) { out = QVariant::fromValue<qint64>(0); return; }

            const int methodPos = attribute ? 5 : 4;      // C#: methodPos
            int method = a.size() >= methodPos ? static_cast<int>(a.value(methodPos - 1).toLongLong()) : 0;
            if (method < 0 || method > 2) method = 0;

            if (hits.isEmpty()) { out = QVariant::fromValue<qint64>(0); return; }
            XNodePtr child;
            if (attribute) {
                child = std::make_shared<XNode>();
                child->kind = XNode::Attribute;
                child->name = stringText(a.value(2));
                if (a.size() >= 4) child->text = stringText(a.value(3));
            } else {
                bool parsed = false;
                XNodePtr frag = parseXml(stringText(a.value(2)), parsed);
                if (!parsed) { out = QVariant::fromValue<qint64>(0); return; }
                const auto root = std::find_if(frag->children.cbegin(), frag->children.cend(),
                                               [](const XNodePtr& node) { return node->isElement(); });
                if (root == frag->children.cend()) { out = QVariant::fromValue<qint64>(0); return; }
                child = *root;
            }
            const int setAllPos = attribute ? 6 : 5;
            const bool setAll = a.size() == setAllPos && a.value(setAllPos - 1).toLongLong() != 0;
            if (hits.size() == 1) {
                if (!insertRelative(hits.at(0), child, method, attribute) && method > 0) {
                    out = QVariant::fromValue<qint64>(0);
                    return;
                }
            } else if (setAll) {
                for (const XNodePtr& n : hits) insertRelative(n, child, method, attribute);
            }
            saveDocToVariable(*ctx, saveToVar, doc);
            out = QVariant::fromValue<qint64>(hits.size());
        };
    };
    {
        auto f = xmlAddNode(false, false);
        ext.regExpr(QStringLiteral("XML_ADDNODE"), OperandType::Int, 3, 5,
            [f, &ctx](const QList<QVariant>& a, const QList<const ExpressionNode*>& nodes, QVariant& out) {
                f(a, nodes, out, &ctx); return true; });
        auto g = xmlAddNode(true, false);
        ext.regExpr(QStringLiteral("XML_ADDNODE_BYNAME"), OperandType::Int, 3, 5,
            [g, &ctx](const QList<QVariant>& a, const QList<const ExpressionNode*>& nodes, QVariant& out) {
                g(a, nodes, out, &ctx); return true; });
        auto h = xmlAddNode(false, true);
        ext.regExpr(QStringLiteral("XML_ADDATTRIBUTE"), OperandType::Int, 3, 6,
            [h, &ctx](const QList<QVariant>& a, const QList<const ExpressionNode*>& nodes, QVariant& out) {
                h(a, nodes, out, &ctx); return true; });
        auto i = xmlAddNode(true, true);
        ext.regExpr(QStringLiteral("XML_ADDATTRIBUTE_BYNAME"), OperandType::Int, 3, 6,
            [i, &ctx](const QList<QVariant>& a, const QList<const ExpressionNode*>& nodes, QVariant& out) {
                i(a, nodes, out, &ctx); return true; });
    }

    // XML_REMOVENODE / XML_REMOVEATTRIBUTE（Creator.Method.cs:1048）
    auto xmlRemoveNode = [](bool byName, bool attribute) {
        return [byName, attribute](const QList<QVariant>& a,
                                   const QList<const ExpressionNode*>& nodes,
                                   QVariant& out, const ExtensionContext* ctx) {
            QString docId;
            const ExpressionNode* saveToVar = nullptr;
            XNodePtr temp;
            bool ok = true;
            const bool byId = resolveDocArg(a, nodes, byName, docId, saveToVar, temp, ok);
            if (!ok) { out = QVariant::fromValue<qint64>(0); return; }
            XNodePtr doc = byId ? ctx->storage->forkDocuments().objects.value(docId) : temp;
            if (!doc) { out = QVariant::fromValue<qint64>(-1); return; }
            bool pathOk = false;
            const QList<XNodePtr> hits = selectNodes(doc, stringText(a.value(1)), pathOk);
            if (!pathOk) { out = QVariant::fromValue<qint64>(0); return; }
            if (!hits.isEmpty()) {
                const bool setAll = a.size() == 3 && a.value(2).toLongLong() != 0;
                bool failed = false;
                if (hits.size() == 1) { if (!removeNode(hits.at(0))) failed = true; }
                else if (setAll) for (const XNodePtr& n : hits) removeNode(n);
                if (failed) { out = QVariant::fromValue<qint64>(0); return; }
                saveDocToVariable(*ctx, saveToVar, doc);
            }
            Q_UNUSED(attribute);
            out = QVariant::fromValue<qint64>(hits.size());
        };
    };
    {
        auto f = xmlRemoveNode(false, false);
        ext.regExpr(QStringLiteral("XML_REMOVENODE"), OperandType::Int, 2, 4,
            [f, &ctx](const QList<QVariant>& a, const QList<const ExpressionNode*>& nodes, QVariant& out) {
                f(a, nodes, out, &ctx); return true; });
        auto g = xmlRemoveNode(true, false);
        ext.regExpr(QStringLiteral("XML_REMOVENODE_BYNAME"), OperandType::Int, 2, 4,
            [g, &ctx](const QList<QVariant>& a, const QList<const ExpressionNode*>& nodes, QVariant& out) {
                g(a, nodes, out, &ctx); return true; });
        auto h = xmlRemoveNode(false, true);
        ext.regExpr(QStringLiteral("XML_REMOVEATTRIBUTE"), OperandType::Int, 2, 4,
            [h, &ctx](const QList<QVariant>& a, const QList<const ExpressionNode*>& nodes, QVariant& out) {
                h(a, nodes, out, &ctx); return true; });
        auto i = xmlRemoveNode(true, true);
        ext.regExpr(QStringLiteral("XML_REMOVEATTRIBUTE_BYNAME"), OperandType::Int, 2, 4,
            [i, &ctx](const QList<QVariant>& a, const QList<const ExpressionNode*>& nodes, QVariant& out) {
                i(a, nodes, out, &ctx); return true; });
    }

    // XML_REPLACE / XML_REPLACE_BYNAME（Creator.Method.cs:1146）
    auto xmlReplace = [](bool byName) {
        return [byName](const QList<QVariant>& a, const QList<const ExpressionNode*>& nodes,
                        QVariant& out, const ExtensionContext* ctx) {
            // 裸写语句也走这里，不经过式中函数的参数个数校验。
            if (byName && a.size() < 3)
                throw std::runtime_error("XML_REPLACE_BYNAME requires at least 3 arguments");

            const bool wholeDocument = a.size() == 2;
            bool parsed = false;
            XNodePtr replacement = parseXml(stringText(a.value(wholeDocument ? 1 : 2)), parsed);
            if (!parsed) throw std::runtime_error("XML_REPLACE: invalid replacement XML");

            // 2 参形态的整数和字符串都作为字典键，不读取 XPath 或回写参数。
            if (wholeDocument) {
                auto& store = ctx->storage->forkDocuments().objects;
                const auto it = store.find(stringText(a.value(0)));
                if (it == store.end()) { out = QVariant::fromValue<qint64>(-1); return; }
                it.value() = std::move(replacement);
                out = QVariant::fromValue<qint64>(1);
                return;
            }

            QString docId;
            const ExpressionNode* saveToVar = nullptr;
            XNodePtr temp;
            bool ok = true;
            const bool byId = resolveDocArg(a, nodes, byName, docId, saveToVar, temp, ok);
            if (!ok) throw std::runtime_error("XML_REPLACE: invalid source XML");
            XNodePtr doc = byId ? ctx->storage->forkDocuments().objects.value(docId) : temp;
            if (!doc) { out = QVariant::fromValue<qint64>(-1); return; }
            bool pathOk = false;
            const QList<XNodePtr> hits = selectNodes(doc, stringText(a.value(1)), pathOk);
            if (!pathOk) throw std::runtime_error("XML_REPLACE: invalid XPath");
            if (!hits.isEmpty()) {
                const bool setAll = a.size() >= 4 && a.value(3).toLongLong() != 0;
                if (hits.size() == 1 || setAll) {
                    const auto& children = replacement->children;
                    const auto root = std::find_if(children.cbegin(), children.cend(),
                                                   [](const XNodePtr& child) { return child->isElement(); });
                    if (root == children.cend()) { out = QVariant::fromValue<qint64>(0); return; }

                    const XNodePtr child = *root;
                    for (const XNodePtr& hit : hits) {
                        if (!replaceNode(hit, child) && hits.size() == 1) {
                            out = QVariant::fromValue<qint64>(0);
                            return;
                        }
                    }
                }
                saveDocToVariable(*ctx, saveToVar, doc);
            }
            out = QVariant::fromValue<qint64>(hits.size());
        };
    };
    {
        auto f = xmlReplace(false);
        ext.regExpr(QStringLiteral("XML_REPLACE"), OperandType::Int, 2, 4,
            [f, &ctx](const QList<QVariant>& a, const QList<const ExpressionNode*>& nodes, QVariant& out) {
                f(a, nodes, out, &ctx); return true; });
        auto g = xmlReplace(true);
        ext.regExpr(QStringLiteral("XML_REPLACE_BYNAME"), OperandType::Int, 3, 4,
            [g, &ctx](const QList<QVariant>& a, const QList<const ExpressionNode*>& nodes, QVariant& out) {
                g(a, nodes, out, &ctx); return true; });
    }
}

} // namespace forkxml

const forkxml::Store& VariableStorage::forkDocuments() const
{
    if (!m_forkDocuments) m_forkDocuments = std::make_shared<forkxml::Store>();
    return *m_forkDocuments;
}

forkxml::Store& VariableStorage::forkDocuments()
{
    return const_cast<forkxml::Store&>(std::as_const(*this).forkDocuments());
}
