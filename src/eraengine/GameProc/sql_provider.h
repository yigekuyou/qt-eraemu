/*
 * emuera - Qt SQL provider for the SK SQL extension family.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include <QHash>
#include <QSharedPointer>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QVariant>

class FileSystem;

class SqlProvider {
public:
    struct ScalarResult {
        QVariant value;
        bool hasValue = false;
    };

    SqlProvider() = default;
    ~SqlProvider();

    SqlProvider(const SqlProvider&) = delete;
    SqlProvider& operator=(const SqlProvider&) = delete;

    bool connect(const QString& name, const QString& connectionString, QString* error = nullptr);
    bool openFileConnection(const QString& name, const QString& filePath, QString* error = nullptr);
    bool disconnect(const QString& name, QString* error = nullptr);
    void closeAll();

    qint64 executeNonQuery(const QString& name, const QString& sql, QString* error = nullptr);
    int executeReader(const QString& name, const QString& sql, QString* error = nullptr);
    ScalarResult executeScalar(const QString& name, const QString& sql, QString* error = nullptr);
    qint64 executeParamNonQuery(const QString& name, const QString& sql,
                                const QList<QVariant>& parameters, QString* error = nullptr);
    int executeParamReader(const QString& name, const QString& sql,
                           const QList<QVariant>& parameters, QString* error = nullptr);
    ScalarResult executeParamScalar(const QString& name, const QString& sql,
                                    const QList<QVariant>& parameters, QString* error = nullptr);
    // Borrow the game tree for XML path resolution and publishing exports.
    void setXmlFileSystem(FileSystem* fileSystem) { m_xmlFileSystem = fileSystem; }
    // As in SK, the XML helpers return false without an error for an
    // unopened connection (also for a missing custom XML input file).
    bool importMapXml(const QString& name, const QString& table, const QString& path,
                      QString* error = nullptr);
    bool importDataTableXml(const QString& name, const QString& table,
                            const QString& schemaPath, const QString& dataPath,
                            QString* error = nullptr);
    bool exportMapXml(const QString& name, const QString& table, const QString& path,
                      QString* error = nullptr);
    bool exportDataTableXml(const QString& name, const QString& table,
                            const QString& schemaPath, const QString& dataPath,
                            QString* error = nullptr);
    bool importXmlCustom(const QString& name, const QString& table, const QString& path,
                         const QString& rowPath, const QString& mappings,
                         QString* error = nullptr);

    bool readerRead(int readerId, QString* error = nullptr);
    bool readerIsNull(int readerId, int column, QString* error = nullptr);
    QVariant readerValue(int readerId, int column, QString* error = nullptr);
    bool readerClose(int readerId, QString* error = nullptr);
    QString lastError() const { return m_lastError; }
    bool hasConnection(const QString& name) const { return m_connectionNames.contains(name); }

private:
    struct Reader {
        QString connectionName;
        QSharedPointer<QSqlQuery> query;
        bool hasCurrentRow = false;
    };

    static QString qtConnectionName(const QString& name);
    QSqlDatabase database(const QString& name, QString* error);
    bool fail(QString* error, const QString& message);
    bool failQuery(QString* error, const QSqlQuery& query);

    QString resolveXmlInput(const QString& path) const;
    bool writeXmlFile(const QString& path, const QString& text, QString* error);

    FileSystem* m_xmlFileSystem = nullptr;
    QHash<QString, QString> m_connectionNames;
    QHash<int, Reader> m_readers;
    QString m_lastError;
    int m_nextReaderId = 0;
};
