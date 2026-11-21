/*
 * emuera - SqlProvider unit tests.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <QCoreApplication>
#include <QTemporaryDir>
#include <QFile>
#include <QFileInfo>
#include <QDebug>

#include "sql_provider.h"
#include "execution_engine.h"
#include "variable_storage.h"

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
    const qint64 parameterRows = provider.executeParamNonQuery(QStringLiteral("memory"),
          QStringLiteral("INSERT INTO items VALUES (@0, @1, @2)"),
          {QStringLiteral("b"), QStringLiteral("11"), QStringLiteral("4.25")});
    if (parameterRows < 0) qCritical() << "parameter error:" << provider.lastError();
    check(parameterRows == 1, QStringLiteral("binds positional string parameters"));
    const auto parameterScalar = provider.executeParamScalar(QStringLiteral("memory"),
        QStringLiteral("SELECT ratio FROM items WHERE name = @0"), {QStringLiteral("b")});
    check(parameterScalar.hasValue && qFuzzyCompare(parameterScalar.value.toDouble(), 4.25),
          QStringLiteral("reads a parameterized scalar"));
    const int parameterReader = provider.executeParamReader(QStringLiteral("memory"),
        QStringLiteral("SELECT value FROM items WHERE name = @0"), {QStringLiteral("b")});
    check(parameterReader >= 0 && provider.readerRead(parameterReader)
          && provider.readerValue(parameterReader, 0).toLongLong() == 11,
          QStringLiteral("reads a parameterized reader"));
    check(provider.readerClose(parameterReader), QStringLiteral("closes a parameterized reader"));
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
    check(provider.readerRead(reader), QStringLiteral("advances to the second reader row"));
    check(!provider.readerRead(reader), QStringLiteral("reaches the end of a reader"));
    check(provider.readerClose(reader), QStringLiteral("closes a reader"));

    check(provider.disconnect(QStringLiteral("memory")),
          QStringLiteral("disconnects the database"));
    check(provider.executeScalar(QStringLiteral("memory"), QStringLiteral("SELECT 1")).hasValue == false,
          QStringLiteral("rejects queries after disconnect"));

    QTemporaryDir directory;
    const QString databasePath = directory.filePath(QStringLiteral("nested/sql/persistent.db"));
    check(!QFileInfo::exists(databasePath),
          QStringLiteral("file database does not exist before opening"));
    check(provider.openFileConnection(QStringLiteral("file"), databasePath),
          QStringLiteral("creates parent directories and opens a file database"));
    check(QFileInfo::exists(databasePath),
          QStringLiteral("creates a missing SQLite database file"));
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
    check(provider.connect(QStringLiteral("xml"), QStringLiteral(":memory:")),
          QStringLiteral("opens the XML database"));

    QTemporaryDir gameDirectory;
    VariableStorage storage;
    ExecutionEngine engine(&storage);
    engine.setSqlBaseDirectory(gameDirectory.path());
    const QString pluginDatabasePath = gameDirectory.filePath(QStringLiteral("plugins/qol_data.db"));
    check(!QFileInfo::exists(pluginDatabasePath),
          QStringLiteral("relative SQL_CONNECT database does not exist before opening"));
    check(engine.extensionContext().sql.connect
              && engine.extensionContext().sql.connect(
                  QStringLiteral("QOL_DISH_DB"),
                  QStringLiteral("Data Source=plugins/qol_data.db")),
          QStringLiteral("SQL_CONNECT resolves Data Source relative to the game root"));
    check(QFileInfo::exists(pluginDatabasePath),
          QStringLiteral("SQL_CONNECT creates the database below the game root"));
    check(engine.extensionContext().sql.executeNonQuery
              && engine.extensionContext().sql.executeNonQuery(
                  QStringLiteral("QOL_DISH_DB"), QStringLiteral("CREATE TABLE t (value INTEGER)")) == 0,
          QStringLiteral("SQL_CONNECT opens the resolved plugin database"));
    engine.extensionContext().sql.closeAll();

    QTemporaryDir xmlDirectory;
    const QString mapInput = xmlDirectory.filePath(QStringLiteral("map.xml"));
    const QString mapOutput = xmlDirectory.filePath(QStringLiteral("map-out.xml"));
    QFile mapFile(mapInput);
    check(mapFile.open(QIODevice::WriteOnly) && mapFile.write(
        QByteArray("<map><p><k>a</k><v>one</v></p><p><k>b</k><v>two</v></p></map>")) > 0,
        QStringLiteral("writes MAP XML input"));
    mapFile.close();
    const bool mapImported = provider.importMapXml(QStringLiteral("xml"), QStringLiteral("settings"), mapInput);
    if (!mapImported) qCritical() << "MAP import error:" << provider.lastError();
    check(mapImported, QStringLiteral("imports MAP XML"));
    const auto mapValue = provider.executeScalar(QStringLiteral("xml"),
        QStringLiteral("SELECT v FROM settings WHERE k = 'b'"));
    check(mapValue.hasValue && mapValue.value.toString() == QStringLiteral("two"),
          QStringLiteral("reads imported MAP value"));
    check(provider.exportMapXml(QStringLiteral("xml"), QStringLiteral("settings"), mapOutput),
          QStringLiteral("exports MAP XML"));

    const QString schemaInput = xmlDirectory.filePath(QStringLiteral("schema.xml"));
    const QString dataInput = xmlDirectory.filePath(QStringLiteral("data.xml"));
    QFile schemaFile(schemaInput);
    QFile dataFile(dataInput);
    check(schemaFile.open(QIODevice::WriteOnly) && schemaFile.write(
        QByteArray("<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\"><xs:element name=\"item\" type=\"xs:string\"/><xs:element name=\"count\" type=\"xs:int\"/></xs:schema>")) > 0,
        QStringLiteral("writes DataTable schema XML"));
    schemaFile.close();
    check(dataFile.open(QIODevice::WriteOnly) && dataFile.write(
        QByteArray("<DocumentElement><item><item>apple</item><count>3</count></item></DocumentElement>")) > 0,
        QStringLiteral("writes DataTable data XML"));
    dataFile.close();
    check(provider.importDataTableXml(QStringLiteral("xml"), QStringLiteral("items"), schemaInput, dataInput),
          QStringLiteral("imports DataTable XML"));
    const auto itemValue = provider.executeScalar(QStringLiteral("xml"),
        QStringLiteral("SELECT count FROM items WHERE item = 'apple'"));
    check(itemValue.hasValue && itemValue.value.toLongLong() == 3,
          QStringLiteral("reads imported DataTable row"));
    check(provider.exportDataTableXml(QStringLiteral("xml"), QStringLiteral("items"),
                                      xmlDirectory.filePath(QStringLiteral("schema-out.xml")),
                                      xmlDirectory.filePath(QStringLiteral("data-out.xml"))),
          QStringLiteral("exports DataTable XML"));

    const QString customInput = xmlDirectory.filePath(QStringLiteral("custom.xml"));
    QFile customFile(customInput);
    check(customFile.open(QIODevice::WriteOnly) && customFile.write(
        QByteArray("<root><row id=\"x\"><child>value</child></row></root>")) > 0,
        QStringLiteral("writes custom XML input"));
    customFile.close();
    check(provider.importXmlCustom(QStringLiteral("xml"), QStringLiteral("custom"), customInput,
                                   QStringLiteral("//row"), QStringLiteral("key=@id,value=child")),
          QStringLiteral("imports custom XML"));
    const auto customValue = provider.executeScalar(QStringLiteral("xml"),
        QStringLiteral("SELECT value FROM custom WHERE key = 'x'"));
    check(customValue.hasValue && customValue.value.toString() == QStringLiteral("value"),
          QStringLiteral("reads imported custom XML row"));
    provider.closeAll();

    return failures == 0 ? 0 : 1;
}
