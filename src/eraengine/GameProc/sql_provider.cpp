/*
 * emuera - Qt SQL provider for the SK SQL extension family.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "sql_provider.h"
#include "file_system_io.h"
#include "game_paths.h"

#include <QRegularExpression>
#include <QSqlError>
#include <QSqlRecord>
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>

namespace {
QString connectionError(const QSqlDatabase& database)
{
    return database.lastError().text().isEmpty()
        ? QStringLiteral("SQLite connection failed") : database.lastError().text();
}

qint64 nonQueryRowsAffected(const QSqlQuery& query)
{
    // QSQLITE reports sqlite3_changes() even for SELECT. Limit the override
    // to SELECT statements because isSelect() also matches DML with RETURNING.
    static const QRegularExpression selectHead(
        QStringLiteral(R"(\A(?:\s+|;|--[^\n]*(?:\n|\z)|/\*[\s\S]*?\*/)*SELECT\b)"),
        QRegularExpression::CaseInsensitiveOption);
    if (query.isSelect() && selectHead.match(query.lastQuery()).hasMatch()) return -1;
    return query.numRowsAffected();
}

QString sqliteDatabaseName(const QString& connectionString)
{
    const QString prefix = QStringLiteral("Data Source=");
    if (connectionString.startsWith(prefix, Qt::CaseInsensitive))
        return connectionString.mid(prefix.size()).trimmed();
    return connectionString;
}
}

SqlProvider::~SqlProvider()
{
    closeAll();
}

QString SqlProvider::qtConnectionName(const QString& name)
{
    QString result = name;
    result.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9_]")), QStringLiteral("_"));
    return QStringLiteral("emuera_sql_%1").arg(result);
}

bool SqlProvider::fail(QString* error, const QString& message)
{
    m_lastError = message.isEmpty() ? QStringLiteral("SQL operation failed") : message;
    if (error) *error = m_lastError;
    return false;
}

bool SqlProvider::failQuery(QString* error, const QSqlQuery& query)
{
    return fail(error, query.lastError().text().isEmpty()
        ? QStringLiteral("SQLite query failed") : query.lastError().text());
}

QSqlDatabase SqlProvider::database(const QString& name, QString* error)
{
    const auto it = m_connectionNames.constFind(name);
    if (it == m_connectionNames.constEnd()) {
        fail(error, QStringLiteral("SQL connection is not open: %1").arg(name));
        return {};
    }
    const QSqlDatabase db = QSqlDatabase::database(it.value(), false);
    if (!db.isValid() || !db.isOpen()) {
        fail(error, connectionError(db));
        return {};
    }
    return db;
}

bool SqlProvider::connect(const QString& name, const QString& connectionString, QString* error)
{
    m_lastError.clear();
    if (error) error->clear();
    if (name.trimmed().isEmpty()) return fail(error, QStringLiteral("SQL connection name is empty"));
    if (m_connectionNames.contains(name)) return true;

    const QString databasePath = sqliteDatabaseName(connectionString.isEmpty()
        ? QStringLiteral(":memory:") : connectionString).trimmed();
    if (databasePath.isEmpty()) return fail(error, QStringLiteral("SQL database path is empty"));
    if (databasePath != QLatin1String(":memory:")) {
        const QFileInfo databaseInfo(databasePath);
        QDir parentDirectory = databaseInfo.absoluteDir();
        if (!parentDirectory.exists() && !parentDirectory.mkpath(QStringLiteral(".")))
            return fail(error, QStringLiteral("Cannot create SQL database directory: %1")
                .arg(parentDirectory.absolutePath()));
    }

    const QString qtName = qtConnectionName(name);
    QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), qtName);
    db.setConnectOptions(QString());
    db.setDatabaseName(databasePath);
    if (!db.open()) {
        const QString message = connectionError(db);
        db = {};
        QSqlDatabase::removeDatabase(qtName);
        return fail(error, message);
    }
    m_connectionNames.insert(name, qtName);
    return true;
}

bool SqlProvider::openFileConnection(const QString& name, const QString& filePath, QString* error)
{
    m_lastError.clear();
    if (error) error->clear();
    const QString databasePath = sqliteDatabaseName(filePath).trimmed();
    if (databasePath.isEmpty() || databasePath == QLatin1String(":memory:"))
        return fail(error, QStringLiteral("SQL file database path is empty"));

    // QSQLITE creates the database file on open, but it does not create missing
    // parent directories. SQL_CONNECTION_OPEN owns a directory below the game
    // storage root, so make that directory part of the connection contract.
    const QFileInfo databaseInfo(databasePath);
    QDir parentDirectory = databaseInfo.absoluteDir();
    if (!parentDirectory.exists() && !parentDirectory.mkpath(QStringLiteral(".")))
        return fail(error, QStringLiteral("Cannot create SQL database directory: %1")
            .arg(parentDirectory.absolutePath()));

    disconnect(name);
    if (!connect(name, databasePath, error)) return false;

    // Opening a SQLite file creates it. Keep the explicit check here so a
    // successful extension connection cannot silently point at a non-file
    // backend or a path that was not materialized by the driver.
    if (!QFileInfo::exists(databasePath)) {
        disconnect(name);
        return fail(error, QStringLiteral("SQLite database file was not created: %1").arg(databasePath));
    }
    // Match SK's file opener. The synchronous setting is per connection,
    // so apply it even when reopening an existing WAL database.
    QString pragmaError;
    {
        QSqlQuery query(database(name, nullptr));
        if (!query.exec(QStringLiteral("PRAGMA journal_mode = WAL")) ||
            !query.exec(QStringLiteral("PRAGMA synchronous = NORMAL"))) {
            failQuery(&pragmaError, query);
        }
    }
    if (!pragmaError.isEmpty()) {
        disconnect(name);
        return fail(error, pragmaError);
    }
    return true;
}

bool SqlProvider::disconnect(const QString& name, QString* error)
{
    m_lastError.clear();
    if (error) error->clear();
    const auto it = m_connectionNames.find(name);
    if (it == m_connectionNames.end()) return true;

    const QString qtName = it.value();
    QList<int> readerIds;
    for (auto reader = m_readers.cbegin(); reader != m_readers.cend(); ++reader) {
        if (reader.value().connectionName == qtName) readerIds.append(reader.key());
    }
    for (const int readerId : readerIds) m_readers.remove(readerId);
    m_connectionNames.erase(it);
    {
        QSqlDatabase db = QSqlDatabase::database(qtName, false);
        if (db.isValid()) db.close();
    }
    QSqlDatabase::removeDatabase(qtName);
    return true;
}

void SqlProvider::closeAll()
{
    m_readers.clear();
    m_lastError.clear();
    const QStringList names = m_connectionNames.values();
    m_connectionNames.clear();
    for (const QString& name : names) {
        {
            QSqlDatabase db = QSqlDatabase::database(name, false);
            if (db.isValid()) db.close();
        }
        QSqlDatabase::removeDatabase(name);
    }
}

qint64 SqlProvider::executeNonQuery(const QString& name, const QString& sql, QString* error)
{
    m_lastError.clear();
    QSqlDatabase db = database(name, error);
    if (!db.isValid()) return -1;
    QSqlQuery query(db);
    if (!query.exec(sql)) {
        failQuery(error, query);
        return -1;
    }
    return nonQueryRowsAffected(query);
}

namespace {
QString rewriteParameterPlaceholders(const QString& sql)
{
    QString rewritten;
    rewritten.reserve(sql.size());
    bool inString = false;
    for (int i = 0; i < sql.size(); ++i) {
        const QChar c = sql.at(i);
        if (c == QLatin1Char('\'')) {
            rewritten += c;
            if (inString && i + 1 < sql.size() && sql.at(i + 1) == c) {
                rewritten += sql.at(++i);
            } else {
                inString = !inString;
            }
            continue;
        }
        if (!inString && c == QLatin1Char('@')) {
            int end = i + 1;
            while (end < sql.size() && sql.at(end).isDigit()) ++end;
            if (end > i + 1) {
                rewritten += QStringLiteral(":p") + sql.mid(i + 1, end - i - 1);
                i = end - 1;
                continue;
            }
        }
        rewritten += c;
    }
    return rewritten;
}

void bindStringParameters(QSqlQuery& query, const QList<QVariant>& parameters)
{
    for (int i = 0; i < parameters.size(); ++i) {
        const QString placeholder = QStringLiteral(":p%1").arg(i);
        const QVariant& value = parameters.at(i);
        // emuera.sk binds omitted slots as SQL NULL and supplied values as text.
        if (!value.isValid()) {
            query.bindValue(placeholder, QVariant());
        } else {
            const QString text = value.toString();
            query.bindValue(placeholder, text.isNull() ? QStringLiteral("") : text);
        }
    }
}

QString quotedIdentifier(const QString& name)
{
    QString escaped = name;
    escaped.replace(QLatin1Char('\"'), QStringLiteral("\"\""));
    return QStringLiteral("\"") + escaped + QStringLiteral("\"");
}

QString quotedIdentifiers(const QStringList& names)
{
    QStringList quoted;
    for (const QString& name : names) quoted.append(quotedIdentifier(name));
    return quoted.join(QStringLiteral(", "));
}

bool readXmlFile(const QString& resolved, const QString& requested, QString& text, QString& error)
{
    if (!resolved.isEmpty()) {
        QFile file(resolved);
        if (file.open(QIODevice::ReadOnly)) {
            const QByteArray bytes = file.readAll();
            if (file.error() == QFileDevice::NoError) {
                text = QString::fromUtf8(bytes);
                return true;
            }
        }
    }
    error = QStringLiteral("Cannot read XML file: %1").arg(requested);
    return false;
}

QString xmlElementText(QXmlStreamReader& reader)
{
    const QString text = reader.readElementText();
    return text.isNull() ? QStringLiteral("") : text;
}

QString xmlParseError(const QString& path, const QString& reason)
{
    return QStringLiteral("Invalid XML file %1: %2").arg(path, reason);
}

} // namespace

QString SqlProvider::resolveXmlInput(const QString& path) const
{
    if (m_xmlFileSystem) return m_xmlFileSystem->resolvePath(path);
    return FileSystem::resolvePathCase(GamePaths::normalize(path));
}

bool SqlProvider::writeXmlFile(const QString& path, const QString& text, QString* error)
{
    const QString resolved = m_xmlFileSystem ? m_xmlFileSystem->pathForWrite(path)
        : FileSystem::resolvePathCase(GamePaths::normalize(path));
    if (resolved.isEmpty()) return fail(error, QStringLiteral("Cannot write XML file: %1").arg(path));

    const QString directory = QFileInfo(resolved).absolutePath();
    if (!QDir().mkpath(directory)) {
        return fail(error, QStringLiteral("Cannot create XML directory %1 for %2").arg(directory, path));
    }
    QFile file(resolved);
    const QByteArray bytes = text.toUtf8();
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)
        || file.write(bytes) != bytes.size() || !file.flush()) {
        return fail(error, QStringLiteral("Cannot write XML file: %1 (%2)").arg(path, file.errorString()));
    }
    file.close();
    // Register each file as soon as it is written. A DataTable's second write
    // can fail after its schema file has already been created.
    if (m_xmlFileSystem) m_xmlFileSystem->recordFile(resolved);
    return true;
}

qint64 SqlProvider::executeParamNonQuery(const QString& name, const QString& sql,
                                         const QList<QVariant>& parameters, QString* error)
{
    m_lastError.clear();
    QSqlDatabase db = database(name, error);
    if (!db.isValid()) return -1;
    QSqlQuery query(db);
    const QString rewritten = rewriteParameterPlaceholders(sql);
    if (!query.prepare(rewritten)) {
        failQuery(error, query);
        return -1;
    }
    bindStringParameters(query, parameters);
    if (!query.exec()) {
        failQuery(error, query);
        return -1;
    }
    return nonQueryRowsAffected(query);
}

int SqlProvider::executeReader(const QString& name, const QString& sql, QString* error)
{
    m_lastError.clear();
    QSqlDatabase db = database(name, error);
    if (!db.isValid()) return -1;
    auto query = QSharedPointer<QSqlQuery>::create(db);
    if (!query->exec(sql)) {
        failQuery(error, *query);
        return -1;
    }
    const int readerId = m_nextReaderId++;
    m_readers.insert(readerId, Reader{qtConnectionName(name), query, false});
    return readerId;
}

int SqlProvider::executeParamReader(const QString& name, const QString& sql,
                                    const QList<QVariant>& parameters, QString* error)
{
    m_lastError.clear();
    QSqlDatabase db = database(name, error);
    if (!db.isValid()) return -1;
    auto query = QSharedPointer<QSqlQuery>::create(db);
    const QString rewritten = rewriteParameterPlaceholders(sql);
    if (!query->prepare(rewritten)) {
        failQuery(error, *query);
        return -1;
    }
    bindStringParameters(*query, parameters);
    if (!query->exec()) {
        failQuery(error, *query);
        return -1;
    }
    const int readerId = m_nextReaderId++;
    const auto connection = m_connectionNames.value(name);
    m_readers.insert(readerId, Reader{connection, query, false});
    return readerId;
}

SqlProvider::ScalarResult SqlProvider::executeParamScalar(const QString& name, const QString& sql,
                                                          const QList<QVariant>& parameters,
                                                          QString* error)
{
    m_lastError.clear();
    QSqlDatabase db = database(name, error);
    if (!db.isValid()) return {};
    QSqlQuery query(db);
    const QString rewritten = rewriteParameterPlaceholders(sql);
    if (!query.prepare(rewritten)) {
        failQuery(error, query);
        return {};
    }
    bindStringParameters(query, parameters);
    if (!query.exec()) {
        failQuery(error, query);
        return {};
    }
    if (!query.next()) {
        if (query.lastError().isValid()) failQuery(error, query);
        return {};
    }
    return {query.value(0), true};
}

SqlProvider::ScalarResult SqlProvider::executeScalar(const QString& name, const QString& sql,
                                                     QString* error)
{
    m_lastError.clear();
    QSqlDatabase db = database(name, error);
    if (!db.isValid()) return {};
    QSqlQuery query(db);
    if (!query.exec(sql)) {
        failQuery(error, query);
        return {};
    }
    if (!query.next()) {
        if (query.lastError().isValid()) failQuery(error, query);
        return {};
    }
    return {query.value(0), true};
}

bool SqlProvider::importMapXml(const QString& name, const QString& table, const QString& path,
                               QString* error)
{
    m_lastError.clear();
    if (error) error->clear();
    if (!hasConnection(name)) return false;
    QSqlDatabase db = database(name, error);
    if (!db.isValid()) return false;
    QString xml;
    QString fileError;
    if (!readXmlFile(resolveXmlInput(path), path, xml, fileError)) return fail(error, fileError);
    QSqlQuery query(db);
    if (!query.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS %1 (k TEXT PRIMARY KEY, v TEXT)")
                    .arg(quotedIdentifier(table))))
        return failQuery(error, query);
    if (!db.transaction()) return fail(error, db.lastError().text());
    QXmlStreamReader reader(xml);
    QSqlQuery insert(db);
    const QString sql = QStringLiteral("INSERT OR REPLACE INTO %1 (k, v) VALUES (:k, :v)")
        .arg(quotedIdentifier(table));
    if (!insert.prepare(sql)) { db.rollback(); return failQuery(error, insert); }
    while (!reader.atEnd()) {
        reader.readNext();
        if (!reader.isStartElement() || reader.name() != QLatin1String("p")) continue;
        QString key;
        QString value;
        while (reader.readNextStartElement()) {
            if (reader.name() == QLatin1String("k")) {
                key = xmlElementText(reader);
            } else if (reader.name() == QLatin1String("v")) {
                value = xmlElementText(reader);
            } else {
                reader.skipCurrentElement();
            }
        }
        // The C# importer requires both elements. An explicit <v/> means empty text.
        if (key.isNull() || value.isNull()) continue;
        insert.bindValue(QStringLiteral(":k"), key);
        insert.bindValue(QStringLiteral(":v"), value);
        if (!insert.exec()) { db.rollback(); return failQuery(error, insert); }
    }
    if (reader.hasError()) {
        db.rollback();
        return fail(error, xmlParseError(path, reader.errorString()));
    }
    if (!db.commit()) {
        db.rollback();
        return fail(error, db.lastError().text());
    }
    return true;
}

bool SqlProvider::exportMapXml(const QString& name, const QString& table, const QString& path,
                               QString* error)
{
    m_lastError.clear();
    if (error) error->clear();
    if (!hasConnection(name)) return false;
    QSqlDatabase db = database(name, error);
    if (!db.isValid()) return false;
    QSqlQuery query(db);
    if (!query.exec(QStringLiteral("SELECT k, v FROM %1").arg(quotedIdentifier(table))))
        return failQuery(error, query);
    QString xml;
    QXmlStreamWriter writer(&xml);
    writer.writeStartDocument();
    writer.writeStartElement(QStringLiteral("map"));
    while (query.next()) {
        writer.writeStartElement(QStringLiteral("p"));
        writer.writeTextElement(QStringLiteral("k"), query.value(0).toString());
        writer.writeTextElement(QStringLiteral("v"), query.value(1).toString());
        writer.writeEndElement();
    }
    if (query.lastError().isValid()) return failQuery(error, query);
    writer.writeEndElement();
    writer.writeEndDocument();
    return writeXmlFile(path, xml, error);
}

bool SqlProvider::importDataTableXml(const QString& name, const QString& table,
                                     const QString& schemaPath, const QString& dataPath,
                                     QString* error)
{
    m_lastError.clear();
    if (error) error->clear();
    if (!hasConnection(name)) return false;
    QSqlDatabase db = database(name, error);
    if (!db.isValid()) return false;
    QString schemaXml;
    QString dataXml;
    QString fileError;
    if (!readXmlFile(resolveXmlInput(schemaPath), schemaPath, schemaXml, fileError)
        || !readXmlFile(resolveXmlInput(dataPath), dataPath, dataXml, fileError))
        return fail(error, fileError);
    struct Column { QString name; QString type; };
    QList<Column> columns;
    QXmlStreamReader schema(schemaXml);
    while (!schema.atEnd()) {
        schema.readNext();
        if (!schema.isStartElement() || schema.name() != QLatin1String("element")) continue;
        const auto attrs = schema.attributes();
        if (!attrs.hasAttribute(QStringLiteral("type"))) continue;
        columns.append({attrs.value(QStringLiteral("name")).toString(), attrs.value(QStringLiteral("type")).toString()});
    }
    if (schema.hasError()) return fail(error, xmlParseError(schemaPath, schema.errorString()));
    if (columns.isEmpty())
        return fail(error, QStringLiteral("Invalid DataTable schema XML: %1").arg(schemaPath));
    QStringList definitions;
    for (const Column& column : columns) {
        const QString type = column.type.endsWith(QLatin1String("string"), Qt::CaseInsensitive)
            ? QStringLiteral("TEXT") : QStringLiteral("INTEGER");
        definitions.append(QStringLiteral("%1 %2").arg(quotedIdentifier(column.name), type));
    }
    QSqlQuery query(db);
    if (!query.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS %1 (%2)")
                    .arg(quotedIdentifier(table), definitions.join(QStringLiteral(", ")))))
        return failQuery(error, query);
    if (!db.transaction()) return fail(error, db.lastError().text());
    const QStringList placeholders = [&columns] {
        QStringList result;
        for (int i = 0; i < columns.size(); ++i) result.append(QStringLiteral(":p%1").arg(i));
        return result;
    }();
    QSqlQuery insert(db);
    const QString insertSql = QStringLiteral("INSERT INTO %1 (%2) VALUES (%3)")
        .arg(quotedIdentifier(table), [&columns] { QStringList v; for (const Column& c : columns) v.append(quotedIdentifier(c.name)); return v.join(QStringLiteral(", ")); }(), placeholders.join(QStringLiteral(", ")));
    if (!insert.prepare(insertSql)) { db.rollback(); return failQuery(error, insert); }
    QXmlStreamReader data(dataXml);
    while (!data.atEnd()) {
        data.readNext();
        if (!data.isStartElement() || data.name() == QLatin1String("DocumentElement")) continue;
        QHash<QString, QString> values;
        while (data.readNextStartElement()) {
            const QString columnName = data.name().toString();
            values.insert(columnName, xmlElementText(data));
        }
        for (int i = 0; i < columns.size(); ++i) {
            const QString key = columns.at(i).name;
            insert.bindValue(placeholders.at(i), values.contains(key) ? QVariant(values.value(key)) : QVariant());
        }
        if (!insert.exec()) { db.rollback(); return failQuery(error, insert); }
    }
    if (data.hasError() || !db.commit()) {
        db.rollback();
        return fail(error, data.hasError() ? xmlParseError(dataPath, data.errorString()) : db.lastError().text());
    }
    return true;
}

bool SqlProvider::exportDataTableXml(const QString& name, const QString& table,
                                     const QString& schemaPath, const QString& dataPath,
                                     QString* error)
{
    m_lastError.clear();
    if (error) error->clear();
    if (!hasConnection(name)) return false;
    QSqlDatabase db = database(name, error);
    if (!db.isValid()) return false;
    QSqlQuery info(db);
    if (!info.exec(QStringLiteral("PRAGMA table_info(%1)").arg(quotedIdentifier(table)))) return failQuery(error, info);
    struct Column { QString name; QString type; };
    QList<Column> columns;
    while (info.next()) columns.append({info.value(1).toString(), info.value(2).toString()});
    if (columns.isEmpty()) return fail(error, QStringLiteral("SQL table does not exist: %1").arg(table));
    QString schema;
    QXmlStreamWriter sw(&schema);
    sw.writeStartDocument(); sw.writeStartElement(QStringLiteral("xs:schema"));
    sw.writeNamespace(QStringLiteral("http://www.w3.org/2001/XMLSchema"), QStringLiteral("xs"));
    sw.writeAttribute(QStringLiteral("id"), table);
    sw.writeStartElement(QStringLiteral("xs:element")); sw.writeAttribute(QStringLiteral("name"), table);
    sw.writeStartElement(QStringLiteral("xs:complexType")); sw.writeStartElement(QStringLiteral("xs:sequence"));
    for (const Column& column : columns) {
        sw.writeStartElement(QStringLiteral("xs:element"));
        sw.writeAttribute(QStringLiteral("name"), column.name);
        sw.writeAttribute(QStringLiteral("type"), column.type.contains(QLatin1String("INT"), Qt::CaseInsensitive) ? QStringLiteral("xs:long") : QStringLiteral("xs:string"));
        sw.writeEndElement();
    }
    sw.writeEndElement(); sw.writeEndElement(); sw.writeEndElement(); sw.writeEndElement(); sw.writeEndDocument();
    if (!writeXmlFile(schemaPath, schema, error)) return false;
    QSqlQuery query(db);
    if (!query.exec(QStringLiteral("SELECT * FROM %1").arg(quotedIdentifier(table)))) return failQuery(error, query);
    QString data;
    QXmlStreamWriter dw(&data);
    dw.writeStartDocument(); dw.writeStartElement(QStringLiteral("DocumentElement"));
    while (query.next()) {
        dw.writeStartElement(table);
        for (int i = 0; i < columns.size(); ++i)
            if (!query.value(i).isNull()) dw.writeTextElement(columns.at(i).name, query.value(i).toString());
        dw.writeEndElement();
    }
    if (query.lastError().isValid()) return failQuery(error, query);
    dw.writeEndElement(); dw.writeEndDocument();
    return writeXmlFile(dataPath, data, error);
}

bool SqlProvider::importXmlCustom(const QString& name, const QString& table, const QString& path,
                                  const QString& rowPath, const QString& mappings,
                                  QString* error)
{
    m_lastError.clear();
    if (error) error->clear();
    if (!hasConnection(name)) return false;
    QSqlDatabase db = database(name, error);
    if (!db.isValid()) return false;
    const QString resolved = resolveXmlInput(path);
    if (!QFileInfo(resolved).isFile()) return false;
    QString xml;
    QString fileError;
    if (!readXmlFile(resolved, path, xml, fileError)) return fail(error, fileError);
    QStringList columns;
    QStringList sources;
    for (const QString& mapping : mappings.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        const int equals = mapping.indexOf(QLatin1Char('='));
        if (equals <= 0) return fail(error, QStringLiteral("Invalid XML column mapping: %1").arg(mapping));
        columns.append(mapping.left(equals).trimmed());
        sources.append(mapping.mid(equals + 1).trimmed());
    }
    if (columns.isEmpty()) return fail(error, QStringLiteral("XML column mappings are empty"));
    // SK uses the final nonempty segment as an element name, ignoring ancestry.
    const auto rowParts = rowPath.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    if (rowParts.isEmpty()) return fail(error, QStringLiteral("XML row XPath is empty"));
    const QString& rowName = rowParts.constLast();
    QStringList defs;
    for (const QString& column : columns) defs.append(QStringLiteral("%1 TEXT").arg(quotedIdentifier(column)));
    QSqlQuery query(db);
    if (!query.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS %1 (%2)")
                    .arg(quotedIdentifier(table), defs.join(QStringLiteral(", ")))))
        return failQuery(error, query);
    QStringList placeholders;
    for (int i = 0; i < columns.size(); ++i) placeholders.append(QStringLiteral(":p%1").arg(i));
    QSqlQuery insert(db);
    if (!insert.prepare(QStringLiteral("INSERT INTO %1 (%2) VALUES (%3)")
                       .arg(quotedIdentifier(table), quotedIdentifiers(columns),
                            placeholders.join(QStringLiteral(", ")))))
        return failQuery(error, insert);
    QXmlStreamReader reader(xml);
    while (!reader.atEnd()) {
        reader.readNext();
        if (!reader.isStartElement() || reader.qualifiedName() != rowName) continue;
        const auto attrs = reader.attributes();
        QHash<QString, QString> childValues;
        while (reader.readNextStartElement()) {
            const QString childName = reader.qualifiedName().toString();
            childValues.insert(childName, xmlElementText(reader));
        }
        for (int i = 0; i < sources.size(); ++i) {
            const QString& source = sources.at(i);
            QVariant value;
            if (source.startsWith(QLatin1Char('@'))) {
                const QString attrName = source.mid(1);
                if (attrs.hasAttribute(attrName)) value = attrs.value(attrName).toString();
            } else {
                const auto child = childValues.constFind(source);
                if (child != childValues.constEnd()) value = *child;
            }
            insert.bindValue(placeholders.at(i), value);
        }
        if (!insert.exec()) return failQuery(error, insert);
    }
    return reader.hasError() ? fail(error, xmlParseError(path, reader.errorString())) : true;
}

bool SqlProvider::readerRead(int readerId, QString* error)
{
    m_lastError.clear();
    if (error) error->clear();
    auto it = m_readers.find(readerId);
    if (it == m_readers.end()) return false;
    it->hasCurrentRow = it->query->next();
    if (!it->hasCurrentRow && it->query->lastError().isValid()) return failQuery(error, *it->query);
    return it->hasCurrentRow;
}

bool SqlProvider::readerIsNull(int readerId, int column, QString* error)
{
    const QVariant value = readerValue(readerId, column, error);
    return !value.isValid() || value.isNull();
}

QVariant SqlProvider::readerValue(int readerId, int column, QString* error)
{
    m_lastError.clear();
    if (error) error->clear();
    const auto it = m_readers.constFind(readerId);
    if (it == m_readers.constEnd()) {
        fail(error, QStringLiteral("Unknown SQL reader: %1").arg(readerId));
        return {};
    }
    if (!it->hasCurrentRow) {
        fail(error, QStringLiteral("SQL reader has no current row: %1").arg(readerId));
        return {};
    }
    if (column < 0 || column >= it->query->record().count()) {
        fail(error, QStringLiteral("SQL reader column is out of range: %1").arg(column));
        return {};
    }
    return it->query->value(column);
}

bool SqlProvider::readerClose(int readerId, QString* error)
{
    m_lastError.clear();
    if (error) error->clear();
    m_readers.remove(readerId);
    return true;
}
