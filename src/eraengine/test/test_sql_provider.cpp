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
#include "file_system_io.h"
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
    check(provider.executeScalar(QStringLiteral("memory"), QStringLiteral("PRAGMA journal_mode"))
              .value.toString() == QStringLiteral("memory"),
          QStringLiteral("leaves SQL_CONNECT in-memory journal mode unchanged"));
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
    check(!provider.executeScalar(QStringLiteral("memory"), QStringLiteral("SELECT 1")).hasValue
              && !provider.lastError().isEmpty(),
          QStringLiteral("reports queries against a disconnected database as errors"));
    check(provider.disconnect(QStringLiteral("memory")) && provider.lastError().isEmpty(),
          QStringLiteral("repeated disconnect succeeds as a no-op and clears the prior error"));
    check(!provider.readerValue(reader, 0).isValid() && !provider.lastError().isEmpty(),
          QStringLiteral("reports access to columns of a closed reader as an error"));
    check(!provider.readerRead(reader) && provider.lastError().isEmpty(),
          QStringLiteral("read on a closed reader returns no row and clears the prior error"));
    check(provider.readerClose(reader) && provider.lastError().isEmpty(),
          QStringLiteral("repeated reader close succeeds as a no-op"));

    QTemporaryDir directory;
    const QString databasePath = directory.filePath(QStringLiteral("nested/sql/persistent.db"));
    check(!QFileInfo::exists(databasePath),
          QStringLiteral("file database does not exist before opening"));
    check(provider.openFileConnection(QStringLiteral("file"), databasePath),
          QStringLiteral("creates parent directories and opens a file database"));
    check(QFileInfo::exists(databasePath),
          QStringLiteral("creates a missing SQLite database file"));
    check(provider.executeScalar(QStringLiteral("file"), QStringLiteral("PRAGMA journal_mode"))
              .value.toString() == QStringLiteral("wal"),
          QStringLiteral("file opener sets WAL journal mode"));
    check(provider.executeScalar(QStringLiteral("file"), QStringLiteral("PRAGMA synchronous"))
              .value.toLongLong() == 1,
          QStringLiteral("file opener sets NORMAL synchronous"));
    provider.executeScalar(QStringLiteral("file"), QStringLiteral("PRAGMA synchronous = FULL"));
    check(provider.openFileConnection(QStringLiteral("file"), databasePath)
              && provider.executeScalar(QStringLiteral("file"), QStringLiteral("PRAGMA synchronous"))
                     .value.toLongLong() == 1,
          QStringLiteral("reopening reapplies NORMAL synchronous to the connection"));
    check(provider.executeNonQuery(QStringLiteral("file"),
          QStringLiteral("CREATE TABLE t (value INTEGER)")) == 0,
          QStringLiteral("creates a file table"));

    const QString invalidDatabasePath = directory.filePath(QStringLiteral("invalid.db"));
    QFile invalidDatabase(invalidDatabasePath);
    const QByteArray invalidContents("not a SQLite database");
    check(invalidDatabase.open(QIODevice::WriteOnly)
              && invalidDatabase.write(invalidContents) == invalidContents.size(),
          QStringLiteral("writes an invalid SQLite file"));
    invalidDatabase.close();
    check(!provider.openFileConnection(QStringLiteral("invalid"), invalidDatabasePath)
              && !provider.hasConnection(QStringLiteral("invalid")) && !provider.lastError().isEmpty(),
          QStringLiteral("file opener reports PRAGMA failure and removes the connection"));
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
    FileSystem fileSystem;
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
    // RESETDATA 不关连接：C# 的 SqlManager.CloseAll 只由 GlobalStatic.Reset()（重启/换目录）
    // 调用，RESETDATA 指令与「最初から」开局只走 VEvaluator.ResetData()（变量 + 角色）。
    // eraTW 的 TR_DB 在标题期 SQL_CONNECT，开局 RESETDATA 之后 CSV.ERB:9 还要查它 ——
    // 这里钉住「连接必须活着」，否则真实目录开局就抛 SQL connection is not open。
    check(engine.extensionContext().sql.executeScalar
              && engine.extensionContext().sql.executeScalar(
                  QStringLiteral("QOL_DISH_DB"), QStringLiteral("SELECT COUNT(*) FROM t"))
                     .toLongLong() == 0,
          QStringLiteral("connection is usable before RESETDATA"));
    check(engine.handleResetData(), QStringLiteral("RESETDATA resets variables"));
    check(engine.extensionContext().sql.executeScalar
              && engine.extensionContext().sql.executeScalar(
                  QStringLiteral("QOL_DISH_DB"), QStringLiteral("SELECT COUNT(*) FROM t"))
                     .isValid(),
          QStringLiteral("RESETDATA keeps SQL connections open (C# ResetData only clears variables)"));
    engine.closeSqlConnections();
    check(!engine.extensionContext().sql.executeScalar(
                  QStringLiteral("QOL_DISH_DB"), QStringLiteral("SELECT COUNT(*) FROM t")).isValid(),
          QStringLiteral("closeSqlConnections closes every connection on unload"));
    engine.extensionContext().sql.closeAll();

    // The game tree is scanned once, before the exported paths exist.
    fileSystem.setRootDir(gameDirectory.path());
    engine.setFileSystem(&fileSystem);
    const auto& sql = engine.extensionContext().sql;
    const QString roundTripDb = QStringLiteral("xml-round-trip");
    check(sql.connect(roundTripDb, QStringLiteral(":memory:")),
          QStringLiteral("opens the XML round-trip database"));
    const QString mapSource = QStringLiteral("map_source");
    const QString mapCopy = QStringLiteral("map_copy");
    check(sql.executeNonQuery(roundTripDb,
              QStringLiteral("CREATE TABLE map_source (k TEXT PRIMARY KEY, v TEXT)")) == 0
              && sql.executeNonQuery(roundTripDb,
                  QStringLiteral("INSERT INTO map_source VALUES ('seed', 'two & <three>')")) == 1,
          QStringLiteral("seeds the MAP round-trip table"));
    const QString relativeMap = QStringLiteral("PLUGINS/Generated/Map.xml");
    const QString actualMap = gameDirectory.filePath(QStringLiteral("plugins/Generated/Map.xml"));
    check(fileSystem.resolveFromTree(relativeMap).isEmpty()
              && sql.exportMapXml(roundTripDb, mapSource, relativeMap)
              && QFileInfo::exists(actualMap)
              && fileSystem.resolveFromTree(relativeMap) == actualMap,
          QStringLiteral("SQL_EXPORT_MAP_XML writes and registers a new game-relative file"));
    check(sql.importMapXml(roundTripDb, mapCopy, QStringLiteral("plugins/generated/map.xml"))
              && sql.executeScalar(roundTripDb, QStringLiteral("SELECT v FROM map_copy WHERE k = 'seed'"))
                  .toString() == QStringLiteral("two & <three>"),
          QStringLiteral("SQL_IMPORT_MAP_XML immediately reads back escaped text through the game tree"));
    const QString missingMap = QStringLiteral("PLUGINS/Generated/Missing.xml");
    check(!sql.importMapXml(roundTripDb, mapCopy, missingMap)
              && sql.lastError() == QStringLiteral("Cannot read XML file: %1").arg(missingMap),
          QStringLiteral("SQL_IMPORT_MAP_XML reports the original path when the tree lookup misses"));

    const QString tableSource = QStringLiteral("items_source");
    const QString tableCopy = QStringLiteral("items_copy");
    check(sql.executeNonQuery(roundTripDb,
              QStringLiteral("CREATE TABLE items_source (item TEXT, count INTEGER, optional TEXT)")) >= 0
              && sql.executeNonQuery(roundTripDb,
                  QStringLiteral("INSERT INTO items_source VALUES ('apple', 4294967297, NULL)")) == 1,
          QStringLiteral("seeds the DataTable round-trip table"));
    const QString relativeSchema = QStringLiteral("PLUGINS/Schema/Items.xsd");
    const QString relativeData = QStringLiteral("PLUGINS/Data/Items.xml");
    check(fileSystem.resolveFromTree(relativeSchema).isEmpty()
              && fileSystem.resolveFromTree(relativeData).isEmpty()
              && sql.exportDataTableXml(roundTripDb, tableSource, relativeSchema, relativeData)
              && fileSystem.resolveFromTree(relativeSchema)
                  == gameDirectory.filePath(QStringLiteral("plugins/Schema/Items.xsd"))
              && fileSystem.resolveFromTree(relativeData)
                  == gameDirectory.filePath(QStringLiteral("plugins/Data/Items.xml")),
          QStringLiteral("SQL_EXPORT_DT_XML registers both the schema and the data files"));
    check(sql.importDataTableXml(roundTripDb, tableCopy, QStringLiteral("plugins/schema/items.xsd"),
                                 QStringLiteral("plugins/data/items.xml"))
              && sql.executeScalar(roundTripDb,
                  QStringLiteral("SELECT item FROM items_copy WHERE count = 4294967297 "
                                 "AND typeof(count) = 'integer' AND optional IS NULL"))
                  .toString() == QStringLiteral("apple"),
          QStringLiteral("SQL_IMPORT_DT_XML immediately reads back text, a 64-bit integer and NULL"));
    const QString partialSchema = QStringLiteral("plugins/Schema/Partial.xsd");
    const QString blockedData = relativeMap + QStringLiteral("/data.xml");
    check(!sql.exportDataTableXml(roundTripDb, tableSource, partialSchema, blockedData)
              && sql.lastError().contains(blockedData)
              && !fileSystem.resolveFromTree(partialSchema).isEmpty()
              && fileSystem.resolveFromTree(blockedData).isEmpty(),
          QStringLiteral("a failed DataTable data write reports its path and only registers the written schema"));
    sql.closeAll();

    QTemporaryDir xmlDirectory;
    const QString mapInput = xmlDirectory.filePath(QStringLiteral("map.xml"));
    const QString mapOutput = xmlDirectory.filePath(QStringLiteral("map-out.xml"));
    check(!provider.importMapXml(QStringLiteral("xml"), QStringLiteral("settings"), mapInput)
              && !provider.lastError().isEmpty(),
          QStringLiteral("MAP import reports a missing file as an error"));
    check(!provider.importMapXml(QStringLiteral("absent"), QStringLiteral("settings"), mapInput)
              && provider.lastError().isEmpty(),
          QStringLiteral("MAP import without a connection returns a sentinel despite the missing file"));
    check(!provider.importXmlCustom(QStringLiteral("xml"), QStringLiteral("settings"), mapInput,
                                    QStringLiteral("//row"), QStringLiteral("k=@id"))
              && provider.lastError().isEmpty(),
          QStringLiteral("custom XML import returns a sentinel for a missing file"));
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
