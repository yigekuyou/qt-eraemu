/*
 * emuera —— Emuera（ERB 脚本引擎）的 Qt6 + QML/C++ 移植
 * Copyright (C) 2026  yigekuyou
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "dbus_debug.h"

#include "constant_table.h"
#include "eraengine.h"
#include "variable_storage.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

namespace {

QString csvJson(const QJsonObject& object) {
    return QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact));
}

QString csvError(QJsonObject context, const QString& error, const QString& message) {
    context.insert(QStringLiteral("ok"), false);
    context.insert(QStringLiteral("error"), error);
    context.insert(QStringLiteral("message"), message);
    return csvJson(context);
}

} // namespace

QString EraDBusDebug::csvTables() {
    if (const QString error = inspectionError(); !error.isEmpty()) return error;
    const ConstantTable& constants = m_engine->constantTable();
    QStringList names = constants.tableNames();
    names.sort();
    QJsonArray tables;
    for (const QString& name : names) {
        tables.append(QJsonObject{{QStringLiteral("name"), name},
                                  {QStringLiteral("slots"), constants.count(name)}});
    }
    return csvJson({{QStringLiteral("ok"), true},
                    {QStringLiteral("tables"), tables},
                    {QStringLiteral("nameCount"), constants.nameCount()},
                    {QStringLiteral("loadedFiles"), QJsonArray::fromStringList(constants.loadedFiles())}});
}

QString EraDBusDebug::csvIndex(const QString& table, const QString& name) {
    if (const QString error = inspectionError(); !error.isEmpty()) return error;
    QJsonObject result{{QStringLiteral("table"), table}, {QStringLiteral("name"), name}};
    // ConstantTable::indexOf intentionally permits empty slots; a keyword query must not.
    if (name.isEmpty())
        return csvError(result, QStringLiteral("invalid_name"), QStringLiteral("Name must not be empty."));
    const ConstantTable& constants = m_engine->constantTable();
    if (!constants.hasTable(table))
        return csvError(result, QStringLiteral("table_not_found"), QStringLiteral("CSV name table is not loaded."));
    const int index = constants.indexOf(table, name);
    if (index < 0)
        return csvError(result, QStringLiteral("name_not_found"), QStringLiteral("Name is not present in the CSV table."));
    result.insert(QStringLiteral("ok"), true);
    result.insert(QStringLiteral("index"), index);
    return csvJson(result);
}

QString EraDBusDebug::csvName(const QString& table, int index) {
    if (const QString error = inspectionError(); !error.isEmpty()) return error;
    QJsonObject result{{QStringLiteral("table"), table}, {QStringLiteral("index"), index}};
    const ConstantTable& constants = m_engine->constantTable();
    if (!constants.hasTable(table))
        return csvError(result, QStringLiteral("table_not_found"), QStringLiteral("CSV name table is not loaded."));
    const int slotCount = constants.count(table);
    result.insert(QStringLiteral("slots"), slotCount);
    if (index < 0 || index >= slotCount)
        return csvError(result, QStringLiteral("index_out_of_range"), QStringLiteral("Index is outside the CSV table slots."));
    // An empty name inside the table is a valid sparse slot.
    result.insert(QStringLiteral("ok"), true);
    result.insert(QStringLiteral("name"), constants.nameAt(table, index));
    return csvJson(result);
}

QString EraDBusDebug::csvResolve(const QString& variable, const QString& name,
                                 int argumentPosition, int argumentCount) {
    if (const QString error = inspectionError(); !error.isEmpty()) return error;
    QJsonObject result{{QStringLiteral("variable"), variable},
                       {QStringLiteral("name"), name},
                       {QStringLiteral("argumentPosition"), argumentPosition},
                       {QStringLiteral("argumentCount"), argumentCount}};
    if (variable.isEmpty() || name.isEmpty())
        return csvError(result, QStringLiteral("invalid_name"), QStringLiteral("Variable and name must not be empty."));
    // Up to three element dimensions plus an explicit character number; -1 is
    // the ConstantTable API's direct-lookup / unspecified-count sentinel.
    if (argumentPosition < -1 || argumentPosition > 3
        || argumentCount < -1 || argumentCount > 4
        || (argumentPosition >= 0 && argumentCount >= 0 && argumentPosition >= argumentCount))
        return csvError(result, QStringLiteral("invalid_arguments"), QStringLiteral("Invalid argument position or argument count."));
    const int index = m_engine->constantTable().indexForVariable(variable, name,
                                                               argumentPosition, argumentCount);
    if (index < 0)
        return csvError(result, QStringLiteral("name_not_found"), QStringLiteral("Name cannot be resolved for this variable and argument position."));
    result.insert(QStringLiteral("ok"), true);
    result.insert(QStringLiteral("index"), index);
    return csvJson(result);
}

QString EraDBusDebug::csvChara(int csvNo, const QString& field, int index) {
    if (const QString error = inspectionError(); !error.isEmpty()) return error;
    const QString name = field.toUpper();
    QJsonObject result{{QStringLiteral("csvNo"), csvNo},
                       {QStringLiteral("field"), name},
                       {QStringLiteral("index"), index}};
    // Fields populated by CsvLoader::loadCharaDirectory, including MAXBASE
    // derived from BASE. Do not expose arbitrary runtime character variables.
    const bool scalar = name == QLatin1String("NAME") || name == QLatin1String("CALLNAME")
        || name == QLatin1String("NICKNAME") || name == QLatin1String("MASTERNAME");
    const bool stringArray = name == QLatin1String("CSTR");
    const bool integerArray = name == QLatin1String("BASE") || name == QLatin1String("MAXBASE")
        || name == QLatin1String("ABL") || name == QLatin1String("TALENT")
        || name == QLatin1String("EXP") || name == QLatin1String("MARK")
        || name == QLatin1String("CFLAG") || name == QLatin1String("EQUIP")
        || name == QLatin1String("JUEL") || name == QLatin1String("RELATION");
    if (!scalar && !stringArray && !integerArray)
        return csvError(result, QStringLiteral("invalid_field"), QStringLiteral("Field is not a supported character CSV field."));
    const VariableStorage& storage = *m_engine->getVariableStorage();
    if (csvNo < 0 || !storage.existCsv(csvNo))
        return csvError(result, QStringLiteral("csv_not_found"), QStringLiteral("Character CSV number is not loaded."));
    const auto shape = storage.shapeOfKey(name);
    const int slotCount = scalar ? 1 : (shape.dimension() == 1 ? shape.lengthOf(0) : 0);
    result.insert(QStringLiteral("slots"), slotCount);
    if (index < 0 || index >= slotCount)
        return csvError(result, QStringLiteral("index_out_of_range"), QStringLiteral("Index is outside the character CSV field capacity."));
    result.insert(QStringLiteral("ok"), true);
    result.insert(QStringLiteral("type"), scalar || stringArray ? QStringLiteral("string") : QStringLiteral("integer"));
    if (scalar || stringArray)
        result.insert(QStringLiteral("value"), storage.csvCharaStr(name, csvNo, index));
    else
        result.insert(QStringLiteral("value"), QString::number(storage.csvCharaInt(name, csvNo, index)));
    return csvJson(result);
}

QString EraDBusDebug::csvItemPrice(int index) {
    if (const QString error = inspectionError(); !error.isEmpty()) return error;
    const VariableStorage& storage = *m_engine->getVariableStorage();
    const int slotCount = storage.variableConfig().getSize1D(QStringLiteral("ITEMPRICE"));
    QJsonObject result{{QStringLiteral("index"), index}, {QStringLiteral("slots"), slotCount}};
    if (index < 0 || index >= slotCount)
        return csvError(result, QStringLiteral("index_out_of_range"), QStringLiteral("Index is outside the ITEMPRICE capacity."));
    result.insert(QStringLiteral("ok"), true);
    result.insert(QStringLiteral("value"), QString::number(storage.getItemprice(index)));
    return csvJson(result);
}
