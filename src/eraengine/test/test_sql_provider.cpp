/*
 * emuera - SqlProvider unit tests.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <QCoreApplication>
#include <QTemporaryDir>
#include <QDebug>

#include "sql_provider.h"

namespace {
int failures = 0;

void check(bool condition, const QString& message)
{
    if (condition) qDebug() << "[PASS]" << message;
    else { qCritical() << "[FAIL]" << message; ++failures; }
}
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    SqlProvider provider;

    check(provider.connect(QStringLiteral("memory"), QStringLiteral(":memory:")),
          QStringLiteral("connects an in-memory database"));
    check(provider.executeNonQuery(QStringLiteral("memory"),
          QStringLiteral("CREATE TABLE items (name TEXT, value INTEGER, ratio REAL)")) == 0,
          QStringLiteral("creates a table"));
    check(provider.executeNonQuery(QStringLiteral("memory"),
          QStringLiteral("INSERT INTO items VALUES ('a', 7, 3.5)")) == 1,
          QStringLiteral("inserts one row"));
    const auto scalar = provider.executeScalar(QStringLiteral("memory"),
                                                QStringLiteral("SELECT value FROM items"));
    check(scalar.hasValue && scalar.value.toLongLong() == 7,
          QStringLiteral("reads a scalar value"));

    const int reader = provider.executeReader(QStringLiteral("memory"),
        QStringLiteral("SELECT name, value, ratio, NULL FROM items"));
    check(reader >= 0, QStringLiteral("opens a reader"));
    check(provider.readerRead(reader), QStringLiteral("advances the reader"));
    check(provider.readerValue(reader, 0).toString() == QStringLiteral("a"),
          QStringLiteral("reads a string column"));
    check(provider.readerValue(reader, 1).toLongLong() == 7,
          QStringLiteral("reads an integer column"));
    check(provider.readerValue(reader, 2).toDouble() == 3.5,
          QStringLiteral("reads a real column"));
    check(provider.readerIsNull(reader, 3), QStringLiteral("detects NULL"));
    check(!provider.readerRead(reader), QStringLiteral("reaches the end of a reader"));
    check(provider.readerClose(reader), QStringLiteral("closes a reader"));

    check(provider.disconnect(QStringLiteral("memory")),
          QStringLiteral("disconnects the database"));
    check(provider.executeScalar(QStringLiteral("memory"), QStringLiteral("SELECT 1")).hasValue == false,
          QStringLiteral("rejects queries after disconnect"));

    QTemporaryDir directory;
    const QString databasePath = directory.filePath(QStringLiteral("persistent.db"));
    check(provider.openFileConnection(QStringLiteral("file"), databasePath),
          QStringLiteral("opens a file database"));
    check(provider.executeNonQuery(QStringLiteral("file"),
          QStringLiteral("CREATE TABLE t (value INTEGER)")) == 0,
          QStringLiteral("creates a file table"));
    provider.closeAll();
    check(provider.connect(QStringLiteral("file"), databasePath),
          QStringLiteral("reopens the file database"));
    const auto persisted = provider.executeScalar(QStringLiteral("file"),
                                                    QStringLiteral("SELECT COUNT(*) FROM t"));
    check(persisted.hasValue && persisted.value.toLongLong() == 0,
          QStringLiteral("keeps the file database after closeAll"));
    provider.closeAll();

    return failures == 0 ? 0 : 1;
}
