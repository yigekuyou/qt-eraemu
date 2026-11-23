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
// fork_datatable.cpp —— DT_* 族（21 条）+ DT_COLUMN_OPTIONS「仿照语义」自研实现
//
// C# 语义：System.Data.DataTable（Creator.Method.cs:1270-1780 + Utils.cs:283-327）。
// 本移植**不用数据库**：自建内存类型化表 ——
//   · 列：名字 / 类型（int8,int16,int32,int64,string）/ AllowDBNull / DefaultValue
//   · 行：QList<QVariant>（无效 QVariant == DBNull）
//   · 第 0 列恒为 `id`（long，非空、唯一、主键；不可改、不可删）
//   · 过滤/排序：**自研 DataView 子集**（= <> > >= < <= AND OR NOT LIKE IN
//     IS [NOT] NULL + 括号；排序 col [ASC|DESC] 逗号分隔）
//   · TOXML/FROMXML：自洽的架构+数据 XML（形状对齐 .NET DataSet，见文件尾说明）
// ---------------------------------------------------------------------------

#include "print_template.h"
#include <QDateTime>
#include <QHash>
#include <QList>
#include <QSet>
#include <QRegularExpression>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>

#include <algorithm>
#include <climits>

#include "fork_support.h"
#include "ExtensionApi/extension_api.h"
#include "extension_context.h"
#include "extension_registry.h"
#include "expression_ast.h"
#include "logical_line.h"
#include "variable_storage.h"
#include "era_binary_data.h"

namespace forkdt {

// These values are the type codes shared by DT_COLUMN_ADD and DT_COLUMN_EXIST.
enum class DType { Int8 = 1, Int16 = 2, Int32 = 3, Int64 = 4, Str = 5 };

struct DColumn {
    QString name;
    DType   type = DType::Str;
    bool    nullable = true;
    QVariant defaultValue;          // DT_COLUMN_OPTIONS DEFAULT（无效 = 无默认值）
    bool    implicitType = false;
};

struct DTable {
    QString name;
    bool    caseSensitive = true;   // DT_NOCASE
    bool    hasDefaultedRows = false;
    QList<DColumn> columns;
    QList<QList<QVariant>> rows;    // 无效 QVariant == DBNull

    [[nodiscard]] int exactColumnIndex(const QString& col) const {
        for (int i = 0; i < columns.size(); ++i) {
            if (columns.at(i).name == col) return i;
        }
        return -1;
    }

    [[nodiscard]] int columnIndex(const QString& col) const {
        // DataColumnCollection resolves exact names before a unique folded name.
        // DataTable.CaseSensitive controls cell comparisons, not column lookup.
        const int exact = exactColumnIndex(col);
        if (exact >= 0) return exact;
        int match = -1;
        for (int i = 0; i < columns.size(); ++i) {
            if (columns.at(i).name.compare(col, Qt::CaseInsensitive) != 0) continue;
            if (match >= 0) return -1; // Contains() rejects ambiguous names.
            match = i;
        }
        return match;
    }
    [[nodiscard]] int idColumn() const { return columns.isEmpty() ? -1 : 0; }
};

struct Store { QHash<QString, DTable> objects; };

namespace {

using namespace forksupport;

// ---------------------------------------------------------------------------
// 类型（对齐 Utils.DataTable：内置类型与数值码 1..5）
// ---------------------------------------------------------------------------
bool codeToType(int code, DType& out) {
    if (code < static_cast<int>(DType::Int8) || code > static_cast<int>(DType::Str)) return false;
    out = static_cast<DType>(code);
    return true;
}

bool nameToType(const QString& n, DType& out) {
    const QString s = n.trimmed().toLower();
    if (s == QLatin1String("int8"))  { out = DType::Int8;  return true; }
    if (s == QLatin1String("int16")) { out = DType::Int16; return true; }
    if (s == QLatin1String("int32")) { out = DType::Int32; return true; }
    if (s == QLatin1String("int64")) { out = DType::Int64; return true; }
    if (s == QLatin1String("string")){ out = DType::Str;   return true; }
    return false;
}

// 整数按列类型夹取（对齐 Utils.DataTable.ConvertInt）
qint64 clampInt(qint64 v, DType t) {
    switch (t) {
    case DType::Int8:  return std::max<qint64>(-128, std::min<qint64>(v, 127));
    case DType::Int16: return std::max<qint64>(-32768, std::min<qint64>(v, 32767));
    case DType::Int32: return std::max<qint64>(INT32_MIN, std::min<qint64>(v, INT32_MAX));
    case DType::Str:
    case DType::Int64: return v;
    }
    return v;
}



// 新行 id（对齐 C# Utils.TimePoint()：高精度时间基准 + 计数器，唯一且不可预测）
qint64 nextTimePoint() {
    static qint64 counter = 0;
    const qint64 base = QDateTime::currentMSecsSinceEpoch() * 10000;
    return base + (++counter);
}

// ---------------------------------------------------------------------------
// 过滤/排序表达式（DataTable.Select 子集）
// ---------------------------------------------------------------------------
struct DValue {
    enum Kind { Null, Int, Str } kind = Null;
    qint64  i = 0;
    QString s;
    [[nodiscard]] bool isNull() const { return kind == Null; }
    static DValue fromVariant(const QVariant& v) {
        DValue d;
        if (!v.isValid()) return d;
        if (isStringValue(v)) { d.kind = Str; d.s = stringText(v); return d; }
        d.kind = Int;
        d.i = v.toLongLong();
        return d;
    }
};

enum class FT { Name, Number, Str };
struct FToken { FT type = FT::Name; QString text; };

bool tokenizeFilter(const QString& in, QList<FToken>& out) {
    int i = 0;
    const int n = in.size();
    while (i < n) {
        const QChar c = in.at(i);
        if (c.isSpace()) { ++i; continue; }
        if (c == QLatin1Char('\'')) {
            const int end = in.indexOf(QLatin1Char('\''), i + 1);
            if (end < 0) return false;
            out.append({ FT::Str, in.mid(i + 1, end - i - 1) });
            i = end + 1;
            continue;
        }
        if (c == QLatin1Char('"')) {          // 双引号：C# 视为列名（此处按名字处理）
            const int end = in.indexOf(QLatin1Char('"'), i + 1);
            if (end < 0) return false;
            out.append({ FT::Name, in.mid(i + 1, end - i - 1) });
            i = end + 1;
            continue;
        }
        if (c.isDigit() || (c == QLatin1Char('-') && i + 1 < n && in.at(i + 1).isDigit())) {
            const int b = i;
            if (in.at(i) == QLatin1Char('-')) ++i;
            while (i < n && in.at(i).isDigit()) ++i;
            out.append({ FT::Number, in.mid(b, i - b) });
            continue;
        }
        if (c.isLetter() || c == QLatin1Char('_')) {
            const int b = i;
            while (i < n && (in.at(i).isLetterOrNumber() || in.at(i) == QLatin1Char('_')
                             || in.at(i) == QLatin1Char(':'))) ++i;
            out.append({ FT::Name, in.mid(b, i - b) });
            continue;
        }
        // 运算符/括号/逗号
        if (c == QLatin1Char('<') || c == QLatin1Char('>')) {
            QString op(c);
            if (i + 1 < n && in.at(i + 1) == QLatin1Char('=')) { op += QLatin1Char('='); ++i; }
            else if (i + 1 < n && in.at(i + 1) == QLatin1Char('>') && c == QLatin1Char('<')) { op += QLatin1Char('>'); ++i; }
            out.append({ FT::Name, op });
            ++i;
            continue;
        }
        if (c == QLatin1Char('=')) { out.append({ FT::Name, QStringLiteral("=") }); ++i; continue; }
        if (c == QLatin1Char('(') || c == QLatin1Char(')') || c == QLatin1Char(',')) {
            out.append({ FT::Name, QString(c) });
            ++i;
            continue;
        }
        if (c == QLatin1Char('!')) { out.append({ FT::Name, QStringLiteral("<>") }); ++i; continue; }
        return false;
    }
    return true;
}

struct FilterParser {
    const QList<FToken>& t;
    const DTable& table;
    int pos = 0;
    bool ok = true;

    FilterParser(const QList<FToken>& tokens, const DTable& dt) : t(tokens), table(dt) {}

    [[nodiscard]] bool atEnd() const { return pos >= t.size(); }
    [[nodiscard]] const FToken* peek() const { return atEnd() ? nullptr : &t.at(pos); }
    bool acceptKeyword(const char* kw) {
        if (!atEnd() && t.at(pos).type == FT::Name
            && t.at(pos).text.compare(QLatin1String(kw), Qt::CaseInsensitive) == 0) {
            ++pos;
            return true;
        }
        return false;
    }

    DValue operand(const QList<QVariant>& row) {
        const FToken* tk = peek();
        if (tk == nullptr) { ok = false; return {}; }
        if (tk->type == FT::Number) {
            ++pos;
            DValue d; d.kind = DValue::Int; d.i = tk->text.toLongLong();
            return d;
        }
        if (tk->type == FT::Str) {
            ++pos;
            DValue d; d.kind = DValue::Str; d.s = tk->text;
            return d;
        }
        // 列名
        ++pos;
        const int idx = table.columnIndex(tk->text);
        if (idx < 0) return DValue{};                 // 未知列 -> NULL
        return DValue::fromVariant(row.value(idx));
    }

    bool literalList(const QList<QVariant>& row, QList<DValue>& out) {
        if (peek() == nullptr || peek()->text != QLatin1String("(")) { ok = false; return false; }
        ++pos;
        while (!atEnd()) {
            out.append(operand(row));
            if (peek() != nullptr && peek()->text == QLatin1String(",")) { ++pos; continue; }
            break;
        }
        if (peek() == nullptr || peek()->text != QLatin1String(")")) { ok = false; return false; }
        ++pos;
        return true;
    }

    static int compare(const DValue& a, const DValue& b, bool caseSensitive) {
        if (a.kind == DValue::Str || b.kind == DValue::Str) {
            const QString as = a.kind == DValue::Str ? a.s : QString::number(a.i);
            const QString bs = b.kind == DValue::Str ? b.s : QString::number(b.i);
            return as.compare(bs, caseSensitive ? Qt::CaseSensitive : Qt::CaseInsensitive);
        }
        if (a.i < b.i) return -1;
        if (a.i > b.i) return 1;
        return 0;
    }

    bool like(const QString& value, const QString& pattern) const {
        QString re;
        for (const QChar c : pattern) {
            if (c == QLatin1Char('%')) re += QStringLiteral(".*");
            else if (c == QLatin1Char('_')) re += QLatin1Char('.');
            else re += QRegularExpression::escape(QString(c));
        }
        auto options = QRegularExpression::PatternOptions(QRegularExpression::DotMatchesEverythingOption);
        if (!table.caseSensitive) options |= QRegularExpression::CaseInsensitiveOption;
        return QRegularExpression(QRegularExpression::anchoredPattern(re), options).match(value).hasMatch();
    }

    bool primary(const QList<QVariant>& row) {
        if (peek() != nullptr && peek()->text == QLatin1String("(")) {
            ++pos;
            const bool v = orExpr(row);
            if (peek() != nullptr && peek()->text == QLatin1String(")")) ++pos;
            else ok = false;
            return v;
        }
        const DValue lhs = operand(row);
        const FToken* op = peek();
        if (op == nullptr) { ok = false; return false; }

        if (op->type == FT::Name && op->text.compare(QLatin1String("IS"), Qt::CaseInsensitive) == 0) {
            ++pos;
            const bool neg = acceptKeyword("NOT");
            if (!acceptKeyword("NULL")) { ok = false; return false; }
            return neg ? !lhs.isNull() : lhs.isNull();
        }
        if (op->type == FT::Name
            && (op->text.compare(QLatin1String("LIKE"), Qt::CaseInsensitive) == 0)) {
            ++pos;
            const DValue rhs = operand(row);
            return like(lhs.kind == DValue::Str ? lhs.s : QString::number(lhs.i), rhs.s);
        }
        if (op->type == FT::Name
            && (op->text.compare(QLatin1String("IN"), Qt::CaseInsensitive) == 0)) {
            ++pos;
            QList<DValue> list;
            if (!literalList(row, list)) return false;
            for (const DValue& v : list) if (compare(lhs, v, table.caseSensitive) == 0) return true;
            return false;
        }
        if (op->type == FT::Name && op->text.size() <= 2
            && QStringLiteral("= <> < > <= >=").contains(op->text)) {
            const QString o = op->text;
            ++pos;
            const DValue rhs = operand(row);
            const int c = compare(lhs, rhs, table.caseSensitive);
            if (o == QLatin1String("="))  return c == 0;
            if (o == QLatin1String("<>")) return c != 0;
            if (o == QLatin1String("<"))  return c < 0;
            if (o == QLatin1String(">"))  return c > 0;
            if (o == QLatin1String("<=")) return c <= 0;
            return c >= 0;
        }
        ok = false;
        return false;
    }

    bool notExpr(const QList<QVariant>& row) {
        if (acceptKeyword("NOT")) return !notExpr(row);
        return primary(row);
    }

    bool andExpr(const QList<QVariant>& row) {
        bool v = notExpr(row);
        while (acceptKeyword("AND")) v = notExpr(row) && v;
        return v;
    }

    bool orExpr(const QList<QVariant>& row) {
        bool v = andExpr(row);
        while (acceptKeyword("OR")) v = andExpr(row) || v;
        return v;
    }
};

// 排序规格：col [ASC|DESC]{, …}
struct SortKey { int column = -1; bool desc = false; };

bool parseSort(const QString& spec, const DTable& table, QList<SortKey>& out) {
    for (const QString& partRaw : spec.split(QLatin1Char(','))) {
        const QString part = partRaw.trimmed();
        if (part.isEmpty()) continue;
        const QStringList toks = part.split(QRegularExpression(QStringLiteral("\\s+")),
                                            Qt::SkipEmptyParts);
        if (toks.isEmpty()) continue;
        SortKey k;
        k.column = table.columnIndex(toks.at(0));
        if (k.column < 0) return false;
        if (toks.size() >= 2) {
            const QString dir = toks.at(1).toUpper();
            if (dir == QLatin1String("DESC")) k.desc = true;
            else if (dir != QLatin1String("ASC")) return false;
        }
        out.append(k);
    }
    return true;
}

// 选出命中行（下标）；filter 为空 = 全部
bool selectRows(const DTable& table, const QString& filter, const QString& sort,
                QList<int>& out)
{
    QList<int> idx;
    if (filter.trimmed().isEmpty()) {
        for (int i = 0; i < table.rows.size(); ++i) idx.append(i);
    } else {
        QList<FToken> tokens;
        if (!tokenizeFilter(filter, tokens)) return false;
        FilterParser p(tokens, table);
        for (int i = 0; i < table.rows.size(); ++i) {
            p.pos = 0;
            p.ok = true;
            if (p.orExpr(table.rows.at(i))) idx.append(i);
        }
        if (!p.ok) return false;
    }
    if (!sort.trimmed().isEmpty()) {
        QList<SortKey> keys;
        if (!parseSort(sort, table, keys)) return false;
        std::stable_sort(idx.begin(), idx.end(), [&](int a, int b) {
            for (const SortKey& k : keys) {
                const int c = FilterParser::compare(
                    DValue::fromVariant(table.rows.at(a).value(k.column)),
                    DValue::fromVariant(table.rows.at(b).value(k.column)), table.caseSensitive);
                if (c != 0) return k.desc ? c > 0 : c < 0;
            }
            return false;
        });
    }
    out = idx;
    return true;
}

// ---------------------------------------------------------------------------
// 取实参中的「数组」（列名数组 / 值数组 / 输出数组）：由节点名 + storage 读
// ---------------------------------------------------------------------------
QString arrayNameOf(const QList<const ExpressionNode*>& nodes, int i) {
    return nodes.size() > i ? refTargetName(nodes.at(i)) : QString();
}

// ---------------------------------------------------------------------------
// 通用：把「列名 → 值」写进行（成对形态 / 数组形态共用）
//   return: 写入个数；blk 报告错误（列不存在 / id 列 / 类型不符）
// ---------------------------------------------------------------------------
struct SetOutcome { int written = 0; bool idColumn = false; bool unknownColumn = false; bool typeMismatch = false; };

void applyCell(DTable& t, QList<QVariant>& row, int col, const QVariant& v, SetOutcome& r) {
    if (col < 0 || col >= t.columns.size()) { r.unknownColumn = true; return; }
    if (col == 0) { r.idColumn = true; return; }
    const DColumn& c = t.columns.at(col);
    if (!v.isValid()) { row[col] = QVariant(); ++r.written; return; }    // DBNull
    if (c.type == DType::Str) {
        if (!isStringValue(v) && !c.implicitType) { r.typeMismatch = true; return; }
        row[col] = isStringValue(v) ? stringText(v) : QString::number(v.toLongLong());
    } else {
        if (isStringValue(v)) { r.typeMismatch = true; return; }
        row[col] = clampInt(v.toLongLong(), c.type);
    }
    ++r.written;
}

QList<QVariant> newRow(DTable& t, bool& ok) {
    ok = true;
    QList<QVariant> row;
    row.reserve(t.columns.size());
    for (const DColumn& c : t.columns) {
        if (c.defaultValue.isValid()) row.append(c.defaultValue);
        else row.append(QVariant());        // DBNull
    }
    return row;
}

// ---------------------------------------------------------------------------
// XML（TOXML/FROMXML）：**形状自定**，只要求「调用成功 + 返回值/往返正确」
//
//   架构 XML：<xs:schema id="表名"> … <xs:element name="列" type="xs:byte|short|int|long|string"/> …
//   数据 XML：<DocumentElement><表名><列>值</列>…</表名>…</DocumentElement>
//
// 不做「与 .NET 逐位一致」：本移植的目标是**命令语义**（DT_TOXML 返回数据 XML、
//   第 2 参得到架构 XML；DT_FROMXML 用这一对把表读回来），而不是与 .NET 的
//   `WriteXmlSchema/WriteXml`（带 msdata:* 的 DataSet 专属形状）互换字节。
//   因此这里选最小自洽形状，由本实现的 DT_FROMXML 原样读回（组 39 已断言往返）。
// ---------------------------------------------------------------------------
// XML element names use XmlConvert-compatible _xHHHH_ escapes. Attribute
// values are escaped by QXmlStreamWriter, including quotes and ampersands.
QString encodeXmlName(const QString& name) {
    QString out;
    for (qsizetype i = 0; i < name.size(); ++i) {
        const QChar c = name[i];
        const bool literalEscape = c == u'_' && i + 6 < name.size()
            && name[i + 1] == u'x' && name[i + 6] == u'_';
        const bool valid = c.isLetter() || c == u'_' || (i > 0 && (c.isDigit() || c == u'-' || c == u'.'));
        if (!valid || literalEscape)
            out += QStringLiteral("_x%1_").arg(uint(c.unicode()), 4, 16, QLatin1Char('0'));
        else out += c;
    }
    return out;
}

QString decodeXmlName(const QString& name) {
    QString out;
    for (qsizetype i = 0; i < name.size(); ++i) {
        if (name[i] == u'_' && i + 6 < name.size() && name[i + 1] == u'x' && name[i + 6] == u'_') {
            bool ok = false;
            const ushort value = name.mid(i + 2, 4).toUShort(&ok, 16);
            if (ok) { out += QChar(value); i += 6; continue; }
        }
        out += name[i];
    }
    return out;
}

QString typeToXsd(DType t) {
    switch (t) {
    case DType::Int8:  return QStringLiteral("xs:byte");
    case DType::Int16: return QStringLiteral("xs:short");
    case DType::Int32: return QStringLiteral("xs:int");
    case DType::Int64: return QStringLiteral("xs:long");
    case DType::Str:   return QStringLiteral("xs:string");
    }
    return QStringLiteral("xs:string");
}

bool xsdToType(const QString& xsd, DType& out) {
    const QString s = xsd.trimmed();
    if (s.endsWith(QLatin1String("byte")))  { out = DType::Int8;  return true; }
    if (s.endsWith(QLatin1String("short"))) { out = DType::Int16; return true; }
    if (s.endsWith(QLatin1String("int")))   { out = DType::Int32; return true; }
    if (s.endsWith(QLatin1String("long")))  { out = DType::Int64; return true; }
    if (s.endsWith(QLatin1String("string"))){ out = DType::Str;   return true; }
    return false;
}

QString tableSchemaXml(const DTable& t) {
    QString xml;
    QXmlStreamWriter w(&xml);
    w.writeStartDocument();
    w.writeStartElement("xs:schema");
    w.writeNamespace("http://www.w3.org/2001/XMLSchema", "xs");
    w.writeNamespace("urn:schemas-microsoft-com:xml-msdata", "msdata");
    const QString tableName = encodeXmlName(t.name);
    w.writeAttribute("id", tableName);
    w.writeAttribute("msdata:CaseSensitive", t.caseSensitive ? "true" : "false");
    w.writeStartElement("xs:element"); w.writeAttribute("name", tableName);
    w.writeStartElement("xs:complexType"); w.writeStartElement("xs:sequence");
    for (const DColumn& c : t.columns) {
        w.writeStartElement("xs:element");
        w.writeAttribute("name", encodeXmlName(c.name));
        w.writeAttribute("type", typeToXsd(c.type));
        w.writeAttribute("minOccurs", c.nullable ? "0" : "1");
        if (c.defaultValue.isValid()) w.writeAttribute("default", stringText(c.defaultValue));
        w.writeEndElement();
    }
    w.writeEndElement(); w.writeEndElement(); w.writeEndElement(); w.writeEndElement();
    w.writeEndDocument();
    return xml;
}

QString tableDataXml(const DTable& t) {
    QString xml;
    QXmlStreamWriter w(&xml);
    w.writeStartDocument(); w.writeStartElement("DocumentElement");
    for (const QList<QVariant>& row : t.rows) {
        w.writeStartElement(encodeXmlName(t.name));
        for (int i = 0; i < t.columns.size(); ++i) {
            // .NET WriteXml omits DBNull cells. An empty element is a real
            // empty string, so it must not be conflated with an absent cell.
            if (row.value(i).isValid())
                w.writeTextElement(encodeXmlName(t.columns[i].name), stringText(row[i]));
        }
        w.writeEndElement();
    }
    w.writeEndElement(); w.writeEndDocument();
    return xml;
}

// Shared by DT_FROMXML and save restore. QXmlStreamReader decodes entities,
// attributes and CDATA, and rejects malformed XML before the store is touched.
bool parseTableXml(const QString& key, const QString& schemaXml, const QString& dataXml, DTable& t)
{
    const QString xs = QStringLiteral("http://www.w3.org/2001/XMLSchema");
    const QString ms = QStringLiteral("urn:schemas-microsoft-com:xml-msdata");
    t = DTable{};
    t.name = key;
    QString schemaTableName;
    QXmlStreamReader schema(schemaXml);
    bool root = false;
    while (!schema.atEnd()) {
        schema.readNext();
        if (!schema.isStartElement()) continue;
        const auto attrs = schema.attributes();
        if (!root) {
            if (schema.name() != u"schema" || schema.namespaceUri() != xs) return false;
            root = true;
            schemaTableName = decodeXmlName(attrs.value("id").toString());
            const auto mainTable = attrs.value(ms, "MainDataTable");
            if (!mainTable.isEmpty()) schemaTableName = decodeXmlName(mainTable.toString());
        }
        const auto sensitive = attrs.value(ms, "CaseSensitive");
        if (!sensitive.isEmpty()) t.caseSensitive = sensitive == u"true" || sensitive == u"1";
        if (schema.namespaceUri() != xs || schema.name() != u"element" || !attrs.hasAttribute("type")) continue;
        DType type;
        if (!xsdToType(attrs.value("type").toString(), type)) return false;
        const QString name = decodeXmlName(attrs.value("name").toString());
        if (name.isEmpty() || t.exactColumnIndex(name) >= 0) return false;
        const bool nullable = attrs.hasAttribute("minOccurs") ? attrs.value("minOccurs") == u"0" : name != u"id";
        QVariant defaultValue;
        if (attrs.hasAttribute("default")) {
            const QString value = attrs.value("default").toString();
            if (type == DType::Str) defaultValue = value;
            else {
                bool ok = false; const qint64 number = value.toLongLong(&ok);
                if (!ok) return false;
                defaultValue = clampInt(number, type);
            }
        }
        t.columns.append(DColumn{name, type, nullable, defaultValue, false});
    }
    if (schema.hasError() || !root || t.columns.isEmpty()) return false;

    QXmlStreamReader data(dataXml);
    if (!data.readNextStartElement()) return false;
    QString rowName;
    while (data.readNextStartElement()) {
        const QString currentName = decodeXmlName(data.name().toString());
        if (rowName.isEmpty()) rowName = currentName;
        else if (rowName != currentName) return false;
        QList<QVariant> row(t.columns.size());
        QSet<int> seen;
        while (data.readNextStartElement()) {
            const int col = t.exactColumnIndex(decodeXmlName(data.name().toString()));
            if (col < 0) { data.skipCurrentElement(); continue; }
            if (seen.contains(col)) return false;
            seen.insert(col);
            const auto cellAttributes = data.attributes();
            const auto nil = cellAttributes.value("http://www.w3.org/2001/XMLSchema-instance", "nil");
            const bool isNull = nil == u"true" || nil == u"1";
            const QString value = data.readElementText();
            if (isNull) continue;
            if (t.columns[col].type == DType::Str) row[col] = value;
            else {
                bool ok = false; const qint64 number = value.toLongLong(&ok);
                if (!ok) return false;
                row[col] = clampInt(number, t.columns[col].type);
            }
        }
        t.rows.append(row);
    }
    // Consume trailing tokens as well: a second document root is invalid.
    while (!data.atEnd()) data.readNext();
    if (data.hasError()) return false;
    if (!rowName.isEmpty()) t.name = rowName;
    else if (!schemaTableName.isEmpty()) t.name = schemaTableName;
    return true;
}

} // namespace

// 读档用：把存档扩展段里的 DT（架构 XML + 数据 XML）写回表 store。
// 名字即 ERB 里 DT_* 族的第一参数；解析失败时不动既有表（旧档内容不会半途覆盖）。
QList<EraBinaryData::Extension> capture(const VariableStorage& owner, const QStringList& keys)
{
    QList<EraBinaryData::Extension> out;
    for (const QString& key : keys) {
        const auto it = owner.forkTables().objects.constFind(key);
        if (it == owner.forkTables().objects.cend()) continue;
        EraBinaryData::Extension e; e.tag = quint8(EraSave1808::EmTag::DataTable); e.key = key;
        e.strings = {tableSchemaXml(it.value()), tableDataXml(it.value())}; out.append(std::move(e));
    }
    return out;
}

void clear(VariableStorage& owner, const QStringList& keys)
{
    auto& objects = owner.forkTables().objects;
    for (const QString& key : keys) {
        const auto it = objects.find(key);
        // System.Data.DataTable.Clear removes rows, not columns or options.
        if (it != objects.end()) it->rows.clear();
    }
}

bool validateTable(const QString& key, const QString& schemaXml, const QString& dataXml)
{
    DTable t;
    return parseTableXml(key, schemaXml, dataXml, t);
}

bool restoreTable(VariableStorage& owner, const QString& key, const QString& schemaXml, const QString& dataXml)
{
    DTable t;
    if (!parseTableXml(key, schemaXml, dataXml, t)) return false;
    owner.forkTables().objects[key] = std::move(t);
    return true;
}

bool create(VariableStorage& owner, const QString& name)
{
    auto& objects = owner.forkTables().objects;
    if (objects.contains(name)) return false;
    DTable table;
    table.name = name;
    table.columns.append(DColumn{QStringLiteral("id"), DType::Int64, false, QVariant(), false});
    objects.insert(name, table);
    return true;
}

bool exists(const VariableStorage& owner, const QString& name)
{
    return owner.forkTables().objects.contains(name);
}

void release(VariableStorage& owner, const QString& name)
{
    owner.forkTables().objects.remove(name);
}

int clear(VariableStorage& owner, const QString& name)
{
    auto& objects = owner.forkTables().objects;
    const auto it = objects.find(name);
    if (it == objects.end()) return -1;
    it->rows.clear();
    return 1;
}

int setCase(VariableStorage& owner, const QString& name, bool caseSensitive)
{
    auto& objects = owner.forkTables().objects;
    const auto it = objects.find(name);
    if (it == objects.end()) return -1;
    it->caseSensitive = caseSensitive;
    return 1;
}

int columnCount(const VariableStorage& owner, const QString& name)
{
    const auto& objects = owner.forkTables().objects;
    return objects.contains(name) ? objects.value(name).columns.size() : -1;
}

int rowCount(const VariableStorage& owner, const QString& name)
{
    const auto& objects = owner.forkTables().objects;
    return objects.contains(name) ? objects.value(name).rows.size() : -1;
}

void registerBasicDataTableExtensions(emuera::extension::Registrar& registrar)
{
    using emuera::extension::ValueType;
    registrar.registerExpression(QStringLiteral("DT_CREATE"), ValueType::Int, 1, 1,
        [](const emuera::extension::Call& c, emuera::extension::Runtime& r, QVariant& out) {
            out = QVariant::fromValue<qint64>(r.dataTable.create && r.dataTable.create(c.arguments.at(0).value.toString()) ? 1 : 0); return true;
        });
    registrar.registerExpression(QStringLiteral("DT_EXIST"), ValueType::Int, 1, 1,
        [](const emuera::extension::Call& c, emuera::extension::Runtime& r, QVariant& out) {
            out = QVariant::fromValue<qint64>(r.dataTable.exists && r.dataTable.exists(c.arguments.at(0).value.toString()) ? 1 : 0); return true;
        });
    registrar.registerExpression(QStringLiteral("DT_RELEASE"), ValueType::Int, 1, 1,
        [](const emuera::extension::Call& c, emuera::extension::Runtime& r, QVariant& out) {
            if (r.dataTable.release) r.dataTable.release(c.arguments.at(0).value.toString());
            out = QVariant::fromValue<qint64>(1);
            return true;
        });
    registrar.registerExpression(QStringLiteral("DT_CLEAR"), ValueType::Int, 1, 1,
        [](const emuera::extension::Call& c, emuera::extension::Runtime& r, QVariant& out) {
            out = QVariant::fromValue<qint64>(r.dataTable.clear ? r.dataTable.clear(c.arguments.at(0).value.toString()) : -1); return true;
        });
    registrar.registerExpression(QStringLiteral("DT_NOCASE"), ValueType::Int, 2, 2,
        [](const emuera::extension::Call& c, emuera::extension::Runtime& r, QVariant& out) {
            out = QVariant::fromValue<qint64>(r.dataTable.setCase ? r.dataTable.setCase(c.arguments.at(0).value.toString(), c.arguments.at(1).value.toLongLong() == 0) : -1); return true;
        });
    registrar.registerExpression(QStringLiteral("DT_COLUMN_LENGTH"), ValueType::Int, 1, 1,
        [](const emuera::extension::Call& c, emuera::extension::Runtime& r, QVariant& out) {
            out = QVariant::fromValue<qint64>(r.dataTable.columnCount ? r.dataTable.columnCount(c.arguments.at(0).value.toString()) : -1); return true;
        });
    registrar.registerExpression(QStringLiteral("DT_ROW_LENGTH"), ValueType::Int, 1, 1,
        [](const emuera::extension::Call& c, emuera::extension::Runtime& r, QVariant& out) {
            out = QVariant::fromValue<qint64>(r.dataTable.rowCount ? r.dataTable.rowCount(c.arguments.at(0).value.toString()) : -1); return true;
        });
}

// ---------------------------------------------------------------------------
// 注册
// ---------------------------------------------------------------------------
void registerDataTableExtensions(ExtensionRegistry& ext, ExtensionContext& context)
{
    const ExtensionContext& ctx = context;
    // ---- 生命周期（Creator.Method.cs:1270）----
    ext.regExpr(QStringLiteral("DT_CREATE"), OperandType::Int, 1, 1,
        [&ctx](const QList<QVariant>& a, const QList<const ExpressionNode*>&, QVariant& out) {
            const QString key = stringText(a.value(0));
            auto& store = ctx.storage->forkTables().objects;
            if (store.contains(key)) { out = QVariant::fromValue<qint64>(0); return true; }
            DTable t;
            t.name = key;
            t.columns.append(DColumn{ QStringLiteral("id"), DType::Int64, false, QVariant(), false });
            store.insert(key, t);
            out = QVariant::fromValue<qint64>(1);
            return true;
        });

    ext.regExpr(QStringLiteral("DT_EXIST"), OperandType::Int, 1, 1,
        [&ctx](const QList<QVariant>& a, const QList<const ExpressionNode*>&, QVariant& out) {
            out = QVariant::fromValue<qint64>(ctx.storage->forkTables().objects.contains(stringText(a.value(0))) ? 1 : 0);
            return true;
        });

    ext.regExpr(QStringLiteral("DT_RELEASE"), OperandType::Int, 1, 1,
        [&ctx](const QList<QVariant>& a, const QList<const ExpressionNode*>&, QVariant& out) {
            ctx.storage->forkTables().objects.remove(stringText(a.value(0)));
            out = QVariant::fromValue<qint64>(1);
            return true;
        });

    ext.regExpr(QStringLiteral("DT_CLEAR"), OperandType::Int, 1, 1,
        [&ctx](const QList<QVariant>& a, const QList<const ExpressionNode*>&, QVariant& out) {
            auto& store = ctx.storage->forkTables().objects;
            const QString key = stringText(a.value(0));
            if (!store.contains(key)) { out = QVariant::fromValue<qint64>(-1); return true; }
            store[key].rows.clear();
            out = QVariant::fromValue<qint64>(1);
            return true;
        });

    ext.regExpr(QStringLiteral("DT_NOCASE"), OperandType::Int, 2, 2,
        [&ctx](const QList<QVariant>& a, const QList<const ExpressionNode*>&, QVariant& out) {
            auto& store = ctx.storage->forkTables().objects;
            const QString key = stringText(a.value(0));
            if (!store.contains(key)) { out = QVariant::fromValue<qint64>(-1); return true; }
            store[key].caseSensitive = a.value(1).toLongLong() == 0;   // C#: flag==0 -> CaseSensitive=true
            out = QVariant::fromValue<qint64>(1);
            return true;
        });

    // ---- 列（Creator.Method.cs:1325）----
    ext.regExpr(QStringLiteral("DT_COLUMN_ADD"), OperandType::Int, 2, 4,
        [&ctx](const QList<QVariant>& a, const QList<const ExpressionNode*>&, QVariant& out) {
            auto& store = ctx.storage->forkTables().objects;
            const QString key = stringText(a.value(0));
            if (!store.contains(key)) { out = QVariant::fromValue<qint64>(-1); return true; }
            DTable& t = store[key];
            const QString name = stringText(a.value(1));
            if (t.columnIndex(name) >= 0) { out = QVariant::fromValue<qint64>(0); return true; }

            DType type = DType::Str;                 // 未指定类型：默认字符串（C# Add(name) 语义）
            bool haveType = false;
            if (a.size() >= 3 && !omitted(a.at(2))) {
                if (isStringValue(a.at(2))) haveType = nameToType(stringText(a.at(2)), type);
                else haveType = codeToType(static_cast<int>(a.at(2).toLongLong()), type);
                if (!haveType) { out = QVariant::fromValue<qint64>(0); return true; }
            }
            const bool nullable = a.size() < 4 ? true : a.value(3).toLongLong() != 0;
            t.columns.append(DColumn{ name, type, nullable, QVariant(), !haveType });
            for (QList<QVariant>& row : t.rows) row.append(QVariant());
            out = QVariant::fromValue<qint64>(1);
            return true;
        });

    ext.regExpr(QStringLiteral("DT_COLUMN_EXIST"), OperandType::Int, 2, 2,
        [&ctx](const QList<QVariant>& a, const QList<const ExpressionNode*>&, QVariant& out) {
            const auto& store = ctx.storage->forkTables().objects;
            const auto table = store.constFind(stringText(a.value(0)));
            if (table == store.cend()) { out = QVariant::fromValue<qint64>(-1); return true; }
            const DTable& t = table.value();
            const int idx = t.columnIndex(stringText(a.value(1)));
            out = QVariant::fromValue<qint64>(idx < 0 ? 0 : static_cast<qint64>(t.columns.at(idx).type));
            return true;
        });

    ext.regExpr(QStringLiteral("DT_COLUMN_REMOVE"), OperandType::Int, 2, 2,
        [&ctx](const QList<QVariant>& a, const QList<const ExpressionNode*>&, QVariant& out) {
            auto& store = ctx.storage->forkTables().objects;
            const QString key = stringText(a.value(0));
            if (!store.contains(key)) { out = QVariant::fromValue<qint64>(-1); return true; }
            DTable& t = store[key];
            const int idx = t.columnIndex(stringText(a.value(1)));
            if (idx <= 0) { out = QVariant::fromValue<qint64>(0); return true; }   // id 不可删
            t.columns.removeAt(idx);
            for (QList<QVariant>& row : t.rows) if (row.size() > idx) row.removeAt(idx);
            out = QVariant::fromValue<qint64>(1);
            return true;
        });

    ext.regExpr(QStringLiteral("DT_COLUMN_NAMES"), OperandType::Int, 1, 2,
        [&ctx](const QList<QVariant>& a, const QList<const ExpressionNode*>& nodes,
               QVariant& out) {
            auto& store = ctx.storage->forkTables().objects;
            const QString key = stringText(a.value(0));
            if (!store.contains(key)) { out = QVariant::fromValue<qint64>(-1); return true; }
            const DTable& t = store[key];
            const QString target = nodes.size() >= 2 ? refTargetName(nodes.at(1)) : QString();
            const QString outName = target.isEmpty() ? QStringLiteral("RESULTS") : target;
            for (int i = 0; i < t.columns.size(); ++i)
                writeStr(ctx.storage, outName, i, t.columns.at(i).name);
            out = QVariant::fromValue<qint64>(t.columns.size());
            return true;
        });

    ext.regExpr(QStringLiteral("DT_COLUMN_LENGTH"), OperandType::Int, 1, 1,
        [&ctx](const QList<QVariant>& a, const QList<const ExpressionNode*>&, QVariant& out) {
            auto& store = ctx.storage->forkTables().objects;
            const QString key = stringText(a.value(0));
            out = QVariant::fromValue<qint64>(store.contains(key) ? store[key].columns.size() : -1);
            return true;
        });

    ext.regExpr(QStringLiteral("DT_ROW_LENGTH"), OperandType::Int, 1, 1,
        [&ctx](const QList<QVariant>& a, const QList<const ExpressionNode*>&, QVariant& out) {
            auto& store = ctx.storage->forkTables().objects;
            const QString key = stringText(a.value(0));
            out = QVariant::fromValue<qint64>(store.contains(key) ? store[key].rows.size() : -1);
            return true;
        });

    // ---- 行（emuera.em/.../Creator.Method.cs:1393-1510）----
    // DataTableRowSetMethod 的数组形态按值数组类型读取整数组（忽略实参下标）。
    // FL3.8 CC_ACTOR uses 22 pairs (45 evaluated arguments including the table
    // name), so variadic ADD must not inherit a fixed 32-argument cap.
    ext.regExpr(QStringLiteral("DT_ROW_ADD"), OperandType::Int, 1, -1,
        [&ctx](const QList<QVariant>& a, const QList<const ExpressionNode*>& nodes,
               QVariant& out) {
            auto& store = ctx.storage->forkTables().objects;
            const QString key = stringText(a.value(0));
            if (!store.contains(key)) { out = QVariant::fromValue<qint64>(-1); return true; }
            DTable& t = store[key];
            bool ok = false;
            QList<QVariant> row = newRow(t, ok);
            SetOutcome r;

            if (a.size() == 4) {
                // 数组形态：DT_ROW_ADD(表名, ref 列名数组, ref 值数组, 个数)
                const QString namesVar = arrayNameOf(nodes, 1);
                const QString valsVar = arrayNameOf(nodes, 2);
                const int count = static_cast<int>(a.value(3).toLongLong());
                VariableStorage* st = ctx.storage;
                const int n = qMin(count, qMin(arrayCapacity(st, namesVar), arrayCapacity(st, valsVar)));
                for (int i = 0; i < n; ++i) {
                    const int col = t.columnIndex(st->getGlobalStr1D(namesVar, i, forksupport::currentFrameScope(st)));
                    const QVariant value = nodes.value(2)->valueType() == OperandType::Str
                        ? QVariant(st->getGlobalStr1D(valsVar, i, forksupport::currentFrameScope(st)))
                        : QVariant::fromValue<qint64>(st->getGlobalInt1D(valsVar, i, forksupport::currentFrameScope(st)));
                    applyCell(t, row, col, value, r);
                }
            } else {
                for (int i = 1; i + 1 < a.size(); i += 2) {
                    const int col = t.columnIndex(stringText(a.value(i)));
                    applyCell(t, row, col, a.at(i + 1), r);
                }
            }
            if (r.idColumn || r.unknownColumn || r.typeMismatch) {
                out = QVariant::fromValue<qint64>(r.idColumn || r.unknownColumn ? 0 : -2);
                return true;
            }
            const qint64 id = nextTimePoint();
            row[0] = id;
            t.rows.append(row);
            out = QVariant::fromValue<qint64>(id);
            return true;
        });

    ext.regExpr(QStringLiteral("DT_ROW_SET"), OperandType::Int, 2, 34,
        [&ctx](const QList<QVariant>& a, const QList<const ExpressionNode*>& nodes,
               QVariant& out) {
            auto& store = ctx.storage->forkTables().objects;
            const QString key = stringText(a.value(0));
            if (!store.contains(key)) { out = QVariant::fromValue<qint64>(-1); return true; }
            DTable& t = store[key];
            const qint64 id = a.value(1).toLongLong();
            int rowIndex = -1;
            for (int i = 0; i < t.rows.size(); ++i)
                if (t.rows.at(i).value(0).toLongLong() == id) { rowIndex = i; break; }
            if (rowIndex < 0) { out = QVariant::fromValue<qint64>(-2); return true; }
            SetOutcome r;
            if (a.size() == 5) {
                const QString namesVar = arrayNameOf(nodes, 2);
                const QString valsVar = arrayNameOf(nodes, 3);
                const int count = static_cast<int>(a.value(4).toLongLong());
                VariableStorage* st = ctx.storage;
                const int n = qMin(count, qMin(arrayCapacity(st, namesVar), arrayCapacity(st, valsVar)));
                for (int i = 0; i < n; ++i) {
                    const QVariant value = nodes.value(3)->valueType() == OperandType::Str
                        ? QVariant(st->getGlobalStr1D(valsVar, i, forksupport::currentFrameScope(st)))
                        : QVariant::fromValue<qint64>(st->getGlobalInt1D(valsVar, i, forksupport::currentFrameScope(st)));
                    applyCell(t, t.rows[rowIndex], t.columnIndex(st->getGlobalStr1D(namesVar, i, forksupport::currentFrameScope(st))),
                              value, r);
                }
            } else {
                for (int i = 2; i + 1 < a.size(); i += 2)
                    applyCell(t, t.rows[rowIndex], t.columnIndex(stringText(a.value(i))), a.at(i + 1), r);
            }
            out = QVariant::fromValue<qint64>(r.written);
            return true;
        });

    ext.regExpr(QStringLiteral("DT_ROW_REMOVE"), OperandType::Int, 2, 3,
        [&ctx](const QList<QVariant>& a, const QList<const ExpressionNode*>& nodes,
               QVariant& out) {
            auto& store = ctx.storage->forkTables().objects;
            const QString key = stringText(a.value(0));
            if (!store.contains(key)) { out = QVariant::fromValue<qint64>(-1); return true; }
            DTable& t = store[key];
            QList<qint64> ids;
            if (a.size() == 3) {                       // 批量：id 数组 + 个数
                const QString idsVar = arrayNameOf(nodes, 1);
                VariableStorage* st = ctx.storage;
                const int count = static_cast<int>(a.value(2).toLongLong());
                const int n = qMin(count, arrayCapacity(st, idsVar));
                for (int i = 0; i < n; ++i) ids.append(st->getGlobalInt1D(idsVar, i, forksupport::currentFrameScope(st)));
            } else {
                ids.append(a.value(1).toLongLong());
            }
            int removed = 0;
            for (int i = t.rows.size() - 1; i >= 0; --i) {
                if (ids.contains(t.rows.at(i).value(0).toLongLong())) { t.rows.removeAt(i); ++removed; }
            }
            out = QVariant::fromValue<qint64>(removed);
            return true;
        });

    // ---- 单元格（Creator.Method.cs:1569/1637）----
    auto cellIndex = [](const DTable& t, qint64 idx, bool asId) {
        if (!asId) return idx >= 0 && idx < t.rows.size() ? static_cast<int>(idx) : -1;
        for (int i = 0; i < t.rows.size(); ++i)
            if (t.rows.at(i).value(0).toLongLong() == idx) return i;
        return -1;
    };

    ext.regExpr(QStringLiteral("DT_CELL_GET"), OperandType::Int, 3, 4,
        [cellIndex, &ctx](const QList<QVariant>& a, const QList<const ExpressionNode*>&, QVariant& out) {
            auto& store = ctx.storage->forkTables().objects;
            const QString key = stringText(a.value(0));
            if (!store.contains(key)) { out = QVariant::fromValue<qint64>(0); return true; }
            const DTable& t = store[key];
            const bool asId = a.size() == 4 && a.value(3).toLongLong() != 0;
            const int row = cellIndex(t, a.value(1).toLongLong(), asId);
            const int col = t.columnIndex(stringText(a.value(2)));
            if (row < 0 || col < 0) { out = QVariant::fromValue<qint64>(0); return true; }
            const QVariant& v = t.rows.at(row).value(col);
            bool ok = false;
            const qint64 value = v.toLongLong(&ok);
            out = QVariant::fromValue<qint64>(v.isValid() && ok ? value : 0);
            return true;
        });

    ext.regExpr(QStringLiteral("DT_CELL_GETF"), OperandType::Float, 3, 4,
        [cellIndex, &ctx](const QList<QVariant>& a, const QList<const ExpressionNode*>&, QVariant& out) {
            const auto& store = ctx.storage->forkTables().objects;
            const QString key = stringText(a.value(0));
            const auto table = store.constFind(key);
            if (table == store.cend()) { out = QVariant(0.0); return true; }
            const DTable& t = table.value();
            const bool asId = a.size() == 4 && a.value(3).toLongLong() != 0;
            const int row = cellIndex(t, a.value(1).toLongLong(), asId);
            const int col = t.columnIndex(stringText(a.value(2)));
            if (row < 0 || col < 0) { out = QVariant(0.0); return true; }
            const QVariant& value = t.rows.at(row).value(col);
            bool ok = false;
            const double result = value.toDouble(&ok);
            out = QVariant(value.isValid() && ok ? result : 0.0);
            return true;
        });

    ext.regExpr(QStringLiteral("DT_CELL_ISNULL"), OperandType::Int, 3, 4,
        [cellIndex, &ctx](const QList<QVariant>& a, const QList<const ExpressionNode*>&, QVariant& out) {
            auto& store = ctx.storage->forkTables().objects;
            const QString key = stringText(a.value(0));
            if (!store.contains(key)) { out = QVariant::fromValue<qint64>(-1); return true; }
            const DTable& t = store[key];
            const bool asId = a.size() == 4 && a.value(3).toLongLong() != 0;
            const int row = cellIndex(t, a.value(1).toLongLong(), asId);
            const int col = t.columnIndex(stringText(a.value(2)));
            if (row < 0 || col < 0) { out = QVariant::fromValue<qint64>(-2); return true; }
            out = QVariant::fromValue<qint64>(t.rows.at(row).value(col).isValid() ? 0 : 1);
            return true;
        });

    ext.regExpr(QStringLiteral("DT_CELL_GETS"), OperandType::Str, 3, 4,
        [cellIndex, &ctx](const QList<QVariant>& a, const QList<const ExpressionNode*>&, QVariant& out) {
            auto& store = ctx.storage->forkTables().objects;
            const QString key = stringText(a.value(0));
            if (!store.contains(key)) { out = QString(); return true; }
            const DTable& t = store[key];
            const bool asId = a.size() == 4 && a.value(3).toLongLong() != 0;
            const int row = cellIndex(t, a.value(1).toLongLong(), asId);
            const int col = t.columnIndex(stringText(a.value(2)));
            if (row < 0 || col < 0) { out = QString(); return true; }
            const QVariant& v = t.rows.at(row).value(col);
            out = v.isValid() ? stringText(v) : QString();
            return true;
        });

    ext.regExpr(QStringLiteral("DT_CELL_SET"), OperandType::Int, 3, 5,
        [cellIndex, &ctx](const QList<QVariant>& a, const QList<const ExpressionNode*>&, QVariant& out) {
            auto& store = ctx.storage->forkTables().objects;
            const QString key = stringText(a.value(0));
            if (!store.contains(key)) { out = QVariant::fromValue<qint64>(-1); return true; }
            DTable& t = store[key];
            const bool asId = a.size() == 5 && a.value(4).toLongLong() != 0;
            const int row = cellIndex(t, a.value(1).toLongLong(), asId);
            const QString colName = stringText(a.value(2));
            const int col = t.columnIndex(colName);
            if (colName.compare(QLatin1String("id"), Qt::CaseInsensitive) == 0) {
                out = QVariant::fromValue<qint64>(0);
                return true;
            }
            if (row < 0 || col < 0) { out = QVariant::fromValue<qint64>(-3); return true; }
            const QVariant v = a.size() > 3 ? a.at(3) : QVariant();
            SetOutcome r;
            applyCell(t, t.rows[row], col, v, r);
            if (r.typeMismatch) { out = QVariant::fromValue<qint64>(-2); return true; }
            out = QVariant::fromValue<qint64>(r.written > 0 ? 1 : -3);
            return true;
        });

    // ---- DT_SELECT（Creator.Method.cs:1679）----
    ext.regExpr(QStringLiteral("DT_SELECT"), OperandType::Int, 1, 4,
        [&ctx](const QList<QVariant>& a, const QList<const ExpressionNode*>& nodes,
               QVariant& out) {
            auto& store = ctx.storage->forkTables().objects;
            const QString key = stringText(a.value(0));
            if (!store.contains(key)) { out = QVariant::fromValue<qint64>(-1); return true; }
            const DTable& t = store[key];
            const QString filter = a.size() > 1 ? stringText(a.value(1)) : QString();
            const QString sort = a.size() > 2 ? stringText(a.value(2)) : QString();
            QList<int> ids;
            if (!selectRows(t, filter, sort, ids)) { out = QVariant::fromValue<qint64>(0); return true; }

            const bool toResult = a.size() != 4;
            VariableStorage* st = ctx.storage;
            if (toResult) {
                writeInt(st, QStringLiteral("RESULT"), 0, ids.size());
                const int cap = arrayCapacity(st, QStringLiteral("RESULT"));
                const int n = cap > 1 ? qMin(ids.size(), cap - 1) : 0;
                for (int i = 0; i < n; ++i)
                    writeInt(st, QStringLiteral("RESULT"), i + 1, t.rows.at(ids.at(i)).value(0).toLongLong());
            } else {
                const QString target = refTargetName(nodes.value(3));
                const int cap = arrayCapacity(st, target);
                const int n = cap > 0 ? qMin(ids.size(), cap) : ids.size();
                for (int i = 0; i < n; ++i)
                    writeInt(st, target, i, t.rows.at(ids.at(i)).value(0).toLongLong());
            }
            out = QVariant::fromValue<qint64>(ids.size());
            return true;
        });

    // ---- TOXML / FROMXML（Creator.Method.cs:1715/1745）----
    ext.regExpr(QStringLiteral("DT_TOXML"), OperandType::Str, 1, 2,
        [&ctx](const QList<QVariant>& a, const QList<const ExpressionNode*>& nodes,
               QVariant& out) {
            auto& store = ctx.storage->forkTables().objects;
            const QString key = stringText(a.value(0));
            if (!store.contains(key)) { out = QString(); return true; }
            const DTable& t = store[key];
            const QString schema = tableSchemaXml(t);
            if (nodes.size() >= 2) {
                const QString target = refTargetName(nodes.at(1));
                if (!target.isEmpty()) writeStr(ctx.storage, target, 0, schema);
            } else {
                writeStr(ctx.storage, QStringLiteral("RESULTS"), 1, schema);
            }
            out = tableDataXml(t);
            return true;
        });

    ext.regExpr(QStringLiteral("DT_FROMXML"), OperandType::Int, 3, 3,
        [&ctx](const QList<QVariant>& a, const QList<const ExpressionNode*>&, QVariant& out) {
            const QString key = stringText(a.value(0));
            DTable t;
            if (!parseTableXml(key, stringText(a.value(1)), stringText(a.value(2)), t)) {
                out = QVariant::fromValue<qint64>(0);
                return true;
            }
            ctx.storage->forkTables().objects[key] = std::move(t);
            out = QVariant::fromValue<qint64>(1);
            return true;
        });

    // Ordered DEFAULT nodes are compiled by AstBuilder during loading.
    ext.reg(QStringLiteral("DT_COLUMN_OPTIONS"),
        [&ctx](const LogicalLine& line, const QList<Operand>&) -> bool {
            const auto& sv = ctx;
            const auto evaluate = [&](const QSharedPointer<ExpressionNode>& ast) {
                if (!ast || !sv.evaluateNode) throw std::runtime_error("Missing DT_COLUMN_OPTIONS AST");
                const auto value = sv.evaluateNode(ast.data());
                if (!value.isValid()) throw std::runtime_error("Invalid DT_COLUMN_OPTIONS value");
                return value;
            };
            if (line.isError || line.arguments.size() < 3 || line.columnDefaults().isEmpty())
                throw std::runtime_error("Invalid DT_COLUMN_OPTIONS arguments");
            const auto tableName = evaluate(line.arguments[0].ast);
            const auto columnName = evaluate(line.arguments[1].ast);
            if (!isStringValue(tableName) || !isStringValue(columnName))
                throw std::runtime_error("Data table and column names need strings");
            auto& store = ctx.storage->forkTables().objects;
            const auto table = store.find(stringText(tableName));
            if (table == store.end()) {
                writeInt(ctx.storage, QStringLiteral("RESULT"), 0, -1);
                return true;
            }
            const int col = table->columnIndex(stringText(columnName));
            if (col < 0) {
                writeInt(ctx.storage, QStringLiteral("RESULT"), 0, 0);
                return true;
            }
            DColumn& column = table->columns[col];
            for (const auto& ast : line.columnDefaults()) {
                const auto value = evaluate(ast);
                if ((column.type == DType::Str) != isStringValue(value))
                    throw std::runtime_error("Data table default type mismatch");
                column.defaultValue = column.type == DType::Str ? value : QVariant(clampInt(value.toLongLong(), column.type));
            }
            return true;
        });
}

} // namespace forkdt

const forkdt::Store& VariableStorage::forkTables() const
{
    if (!m_forkTables) m_forkTables = std::make_shared<forkdt::Store>();
    return *m_forkTables;
}

forkdt::Store& VariableStorage::forkTables()
{
    return const_cast<forkdt::Store&>(std::as_const(*this).forkTables());
}
