/*
 * emuera - Qt SQL provider for the SK SQL extension family.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "sql_provider.h"

#include <QRegularExpression>
#include <QSqlError>
#include <QSqlRecord>

namespace {
QString connectionError(const QSqlDatabase& database)
{
    return database.lastError().text().isEmpty()
        ? QStringLiteral("SQLite connection failed") : database.lastError().text();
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
    m_lastError = message;
    if (error) *error = message;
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
    if (name.trimmed().isEmpty()) return fail(error, QStringLiteral("SQL connection name is empty"));
    if (m_connectionNames.contains(name)) return true;

    const QString qtName = qtConnectionName(name);
    QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), qtName);
    db.setConnectOptions(QString());
    db.setDatabaseName(sqliteDatabaseName(connectionString.isEmpty()
        ? QStringLiteral(":memory:") : connectionString));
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
    if (m_connectionNames.contains(name)) {
        if (!disconnect(name, error)) return false;
    }
    return connect(name, filePath, error);
}

bool SqlProvider::disconnect(const QString& name, QString* error)
{
    const auto it = m_connectionNames.find(name);
    if (it == m_connectionNames.end())
        return fail(error, QStringLiteral("SQL connection is not open: %1").arg(name));
    m_lastError.clear();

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
    return query.numRowsAffected();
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

bool SqlProvider::readerRead(int readerId, QString* error)
{
    auto it = m_readers.find(readerId);
    if (it == m_readers.end()) return fail(error, QStringLiteral("Unknown SQL reader: %1").arg(readerId));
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
    if (!m_readers.contains(readerId))
        return fail(error, QStringLiteral("Unknown SQL reader: %1").arg(readerId));
    m_readers.remove(readerId);
    return true;
}
