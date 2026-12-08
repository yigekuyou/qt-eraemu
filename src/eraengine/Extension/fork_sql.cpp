/*
 * emuera - SQL extension registration on the public extension ABI.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "Extension/fork_sql.h"

#include <cmath>
#include <limits>
#include <stdexcept>

namespace {
using emuera::extension::Call;
using emuera::extension::Registrar;
using emuera::extension::Runtime;
using emuera::extension::ValueType;

QVariant integer(qint64 value)
{
    return QVariant::fromValue<qint64>(value);
}

constexpr double int64Limit = 0x1p63;

qint64 scalarLong(const QVariant& value)
{
    if (value.isNull()) return 0;
    if (value.metaType().id() == QMetaType::Double) {
        // SqlManager.ExecuteScalarLong uses Convert.ToInt64 (ties to even).
        const double real = value.toDouble();
        const double lower = std::floor(real);
        const double fraction = real - lower;
        const double rounded = fraction > 0.5 || (fraction == 0.5 && std::fmod(lower, 2.0) != 0.0)
            ? lower + 1.0 : lower;
        if (rounded >= -int64Limit && rounded < int64Limit) return static_cast<qint64>(rounded);
    } else {
        bool ok = false;
        const qint64 result = value.toLongLong(&ok);
        if (ok) return result;
    }
    throw std::runtime_error("SQL scalar value cannot be converted to a 64-bit integer");
}

qint64 readerLong(const QVariant& value)
{
    if (value.isNull()) return 0;
    if (value.metaType().id() != QMetaType::Double) return value.toLongLong();
    // SqliteDataReader.GetInt64 uses sqlite3_column_int64 for REAL values.
    const double real = value.toDouble();
    if (real >= int64Limit) return std::numeric_limits<qint64>::max();
    if (real <= -int64Limit) return std::numeric_limits<qint64>::min();
    return static_cast<qint64>(real);
}

bool isSeparator(const emuera::extension::Argument& argument)
{
    return !argument.omitted && !argument.stringLiteral && argument.raw == QLatin1String(",");
}

const emuera::extension::Argument& argumentAt(const Call& call, int index)
{
    int logicalIndex = 0;
    for (const auto& argument : call.arguments) {
        if (isSeparator(argument)) continue;
        if (logicalIndex++ == index) return argument;
    }
    throw std::runtime_error("SQL extension argument is missing");
}

QString stringArgument(const Call& call, int index)
{
    return argumentAt(call, index).value.toString();
}

qint64 integerArgument(const Call& call, int index)
{
    return argumentAt(call, index).value.toLongLong();
}

QList<QVariant> parameterArguments(const Call& call)
{
    QList<QVariant> parameters;
    // Both forms reach the expression handler with one entry per argument slot.
    // Keep omitted slots as invalid variants for SQL NULL and pass supplied
    // values through unchanged so the provider can bind them as text.
    constexpr qsizetype firstParameter = 2;
    for (qsizetype i = firstParameter; i < call.arguments.size(); ++i) {
        const auto& argument = call.arguments.at(i);
        parameters.append(argument.omitted ? QVariant() : argument.value);
    }
    return parameters;
}

[[noreturn]] void requireSql(const Runtime& runtime)
{
    const QString message = runtime.sql.lastError ? runtime.sql.lastError() : QString();
    throw std::runtime_error((message.isEmpty() ? QStringLiteral("SQL operation failed") : message)
                                 .toUtf8().constData());
}

void throwOnSqlError(const Runtime& runtime)
{
    if (runtime.sql.lastError && !runtime.sql.lastError().isEmpty()) requireSql(runtime);
}

void registerConnection(Registrar& registrar)
{
    // Expression registrations also handle bare statements and write RESULT.
    registrar.registerExpression(QStringLiteral("SQL_CONNECT"), ValueType::Int, 1, 2,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            const QString name = stringArgument(call, 0);
            const auto connectionArgument = call.arguments.value(1);
            const QString connection = call.arguments.size() == 1 || connectionArgument.omitted
                ? QStringLiteral(":memory:") : connectionArgument.value.toString();
            if (!runtime.sql.connect || !runtime.sql.connect(name, connection))
                requireSql(runtime);
            out = integer(1);
            return true;
        }, {QStringLiteral("ss"), {}});

    registrar.registerStatement(QStringLiteral("SQL_CONNECTION_OPEN"),
        [](const Call& call, Runtime& runtime) {
            const QString name = stringArgument(call, 0);
            if (!runtime.sql.openFileConnection || !runtime.sql.openFileConnection(name, name))
                requireSql(runtime);
            if (runtime.setResult) runtime.setResult(integer(1), false);
            return true;
        });

    registrar.registerStatement(QStringLiteral("SQL_DISCONNECT"),
        [](const Call& call, Runtime& runtime) {
            if (!runtime.sql.disconnect || !runtime.sql.disconnect(stringArgument(call, 0)))
                requireSql(runtime);
            if (runtime.setResult) runtime.setResult(integer(1), false);
            return true;
        });

    const auto registerXmlCommand = [&registrar](const QString& name, auto operation) {
        registrar.registerStatement(name,
            [operation = std::move(operation)](const Call& call, Runtime& runtime) {
                const bool succeeded = operation(runtime, call);
                if (!succeeded) throwOnSqlError(runtime);
                if (runtime.setResult) runtime.setResult(integer(succeeded ? 1 : 0), false);
                return true;
            });
    };
    registrar.registerExpression(QStringLiteral("SQL_IMPORT_MAP_XML"), ValueType::Int, 3, 3,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            if (!runtime.sql.importMapXml)
                throw std::runtime_error("SQL provider is unavailable");
            const bool succeeded = runtime.sql.importMapXml(
                stringArgument(call, 0), stringArgument(call, 1), stringArgument(call, 2));
            if (!succeeded) throwOnSqlError(runtime);
            out = integer(succeeded ? 1 : 0);
            return true;
        }, {QStringLiteral("sss"), {}});
    registerXmlCommand(QStringLiteral("SQL_IMPORT_DT_XML"),
        [](Runtime& runtime, const Call& call) {
            if (!runtime.sql.importDataTableXml)
                throw std::runtime_error("SQL provider is unavailable");
            return runtime.sql.importDataTableXml(
                stringArgument(call, 0), stringArgument(call, 1), stringArgument(call, 2),
                stringArgument(call, 3));
        });
    registerXmlCommand(QStringLiteral("SQL_EXPORT_MAP_XML"),
        [](Runtime& runtime, const Call& call) {
            if (!runtime.sql.exportMapXml)
                throw std::runtime_error("SQL provider is unavailable");
            return runtime.sql.exportMapXml(
                stringArgument(call, 0), stringArgument(call, 1), stringArgument(call, 2));
        });
    registerXmlCommand(QStringLiteral("SQL_EXPORT_DT_XML"),
        [](Runtime& runtime, const Call& call) {
            if (!runtime.sql.exportDataTableXml)
                throw std::runtime_error("SQL provider is unavailable");
            return runtime.sql.exportDataTableXml(
                stringArgument(call, 0), stringArgument(call, 1), stringArgument(call, 2),
                stringArgument(call, 3));
        });
    registerXmlCommand(QStringLiteral("SQL_IMPORT_XML_CUSTOM"),
        [](Runtime& runtime, const Call& call) {
            if (!runtime.sql.importXmlCustom)
                throw std::runtime_error("SQL provider is unavailable");
            return runtime.sql.importXmlCustom(
                stringArgument(call, 0), stringArgument(call, 1), stringArgument(call, 2),
                stringArgument(call, 3), stringArgument(call, 4));
        });
}

void registerExecution(Registrar& registrar)
{
    registrar.registerExpression(QStringLiteral("SQL_EXECUTE_NONQUERY"), ValueType::Int, 2, 2,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            if (!runtime.sql.executeNonQuery)
                throw std::runtime_error("SQL provider is unavailable");
            const qint64 result = runtime.sql.executeNonQuery(
                stringArgument(call, 0), stringArgument(call, 1));
            if (result < 0) throwOnSqlError(runtime);
            out = integer(result);
            return true;
        }, {QStringLiteral("ss"), {}});

    const auto scalarInt = [](const Call& call, Runtime& runtime, QVariant& out) {
        if (!runtime.sql.executeScalar)
            throw std::runtime_error("SQL provider is unavailable");
        const QVariant value = runtime.sql.executeScalar(stringArgument(call, 0), stringArgument(call, 1));
        if (!value.isValid() && runtime.sql.lastError && !runtime.sql.lastError().isEmpty())
            requireSql(runtime);
        out = integer(scalarLong(value));
        return true;
    };
    registrar.registerExpression(QStringLiteral("SQL_EXECUTE_SCALAR_LONG"), ValueType::Int, 2, 2, scalarInt);

    const auto scalarFloat = [](const Call& call, Runtime& runtime, QVariant& out) {
        if (!runtime.sql.executeScalar)
            throw std::runtime_error("SQL provider is unavailable");
        const QVariant value = runtime.sql.executeScalar(stringArgument(call, 0), stringArgument(call, 1));
        if (!value.isValid() && runtime.sql.lastError && !runtime.sql.lastError().isEmpty())
            requireSql(runtime);
        out = value.isValid() && !value.isNull() ? QVariant(value.toDouble()) : QVariant(0.0);
        return true;
    };

    registrar.registerExpression(QStringLiteral("SQL_EXECUTE_SCALAR_FLOAT"), ValueType::Float, 2, 2,
                                 scalarFloat);
    registrar.registerExpression(QStringLiteral("SQL_EXECUTE_SCALAR_STRING"), ValueType::Str, 2, 2,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            if (!runtime.sql.executeScalar)
                throw std::runtime_error("SQL provider is unavailable");
            const QVariant value = runtime.sql.executeScalar(stringArgument(call, 0), stringArgument(call, 1));
            if (!value.isValid()) throwOnSqlError(runtime);
            out = value.isValid() && !value.isNull() ? value.toString() : QString();
            return true;
        });

    registrar.registerExpression(QStringLiteral("SQL_EXECUTE_READER"), ValueType::Int, 2, 2,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            if (!runtime.sql.executeReader)
                throw std::runtime_error("SQL provider is unavailable");
            const int reader = runtime.sql.executeReader(stringArgument(call, 0), stringArgument(call, 1));
            if (reader < 0) requireSql(runtime);
            out = integer(reader);
            return true;
        });

    registrar.registerExpression(QStringLiteral("SQL_P_EXECUTE_NONQUERY"), ValueType::Int, 2, -1,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            if (!runtime.sql.executeParamNonQuery)
                throw std::runtime_error("SQL provider is unavailable");
            const qint64 result = runtime.sql.executeParamNonQuery(
                stringArgument(call, 0), stringArgument(call, 1), parameterArguments(call));
            if (result < 0) throwOnSqlError(runtime);
            out = integer(result);
            return true;
        }, {QStringLiteral("ss"), {}});
    registrar.registerExpression(QStringLiteral("SQL_P_EXECUTE_READER"), ValueType::Int, 2, -1,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            if (!runtime.sql.executeParamReader)
                throw std::runtime_error("SQL provider is unavailable");
            const int reader = runtime.sql.executeParamReader(
                stringArgument(call, 0), stringArgument(call, 1), parameterArguments(call));
            if (reader < 0) requireSql(runtime);
            out = integer(reader);
            return true;
        });
    registrar.registerExpression(QStringLiteral("SQL_P_EXECUTE_SCALAR_LONG"), ValueType::Int, 2, -1,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            if (!runtime.sql.executeParamScalar)
                throw std::runtime_error("SQL provider is unavailable");
            const QVariant value = runtime.sql.executeParamScalar(
                stringArgument(call, 0), stringArgument(call, 1), parameterArguments(call));
            if (!value.isValid()) throwOnSqlError(runtime);
            out = integer(scalarLong(value));
            return true;
        });
    registrar.registerExpression(QStringLiteral("SQL_P_EXECUTE_SCALAR_STRING"), ValueType::Str, 2, -1,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            if (!runtime.sql.executeParamScalar)
                throw std::runtime_error("SQL provider is unavailable");
            const QVariant value = runtime.sql.executeParamScalar(
                stringArgument(call, 0), stringArgument(call, 1), parameterArguments(call));
            if (!value.isValid()) throwOnSqlError(runtime);
            out = value.isValid() && !value.isNull() ? value.toString() : QString();
            return true;
        });
    registrar.registerExpression(QStringLiteral("SQL_P_EXECUTE_SCALAR_FLOAT"), ValueType::Float, 2, -1,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            if (!runtime.sql.executeParamScalar)
                throw std::runtime_error("SQL provider is unavailable");
            const QVariant value = runtime.sql.executeParamScalar(
                stringArgument(call, 0), stringArgument(call, 1), parameterArguments(call));
            if (!value.isValid()) throwOnSqlError(runtime);
            out = value.isValid() && !value.isNull() ? QVariant(value.toDouble()) : QVariant(0.0);
            return true;
        });
}

void registerReader(Registrar& registrar)
{
    registrar.registerExpression(QStringLiteral("SQL_READER_READ"), ValueType::Int, 1, 1,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            if (!runtime.sql.readerRead)
                throw std::runtime_error("SQL provider is unavailable");
            const bool hasRow = runtime.sql.readerRead(int(integerArgument(call, 0)));
            if (!hasRow) throwOnSqlError(runtime);
            out = integer(hasRow ? 1 : 0);
            return true;
        });

    registrar.registerExpression(QStringLiteral("SQL_READER_ISNULL"), ValueType::Int, 2, 2,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            if (!runtime.sql.readerIsNull)
                throw std::runtime_error("SQL provider is unavailable");
            const bool isNull = runtime.sql.readerIsNull(int(integerArgument(call, 0)),
                                                         int(integerArgument(call, 1)));
            throwOnSqlError(runtime);
            out = integer(isNull ? 1 : 0);
            return true;
        });

    registrar.registerExpression(QStringLiteral("SQL_READER_GET_LONG"), ValueType::Int, 2, 2,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            if (!runtime.sql.readerValue)
                throw std::runtime_error("SQL provider is unavailable");
            const QVariant value = runtime.sql.readerValue(int(integerArgument(call, 0)),
                                                            int(integerArgument(call, 1)));
            if (!value.isValid()) throwOnSqlError(runtime);
            out = integer(readerLong(value));
            return true;
        });

    registrar.registerExpression(QStringLiteral("SQL_READER_GET_STRING"), ValueType::Str, 2, 2,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            if (!runtime.sql.readerValue)
                throw std::runtime_error("SQL provider is unavailable");
            const QVariant value = runtime.sql.readerValue(int(integerArgument(call, 0)),
                                                            int(integerArgument(call, 1)));
            if (!value.isValid()) throwOnSqlError(runtime);
            out = value.isValid() && !value.isNull() ? value.toString() : QString();
            return true;
        });

    registrar.registerExpression(QStringLiteral("SQL_READER_GET_FLOAT"), ValueType::Float, 2, 2,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            if (!runtime.sql.readerValue)
                throw std::runtime_error("SQL provider is unavailable");
            const QVariant value = runtime.sql.readerValue(int(integerArgument(call, 0)),
                                                            int(integerArgument(call, 1)));
            if (!value.isValid()) throwOnSqlError(runtime);
            out = value.isValid() && !value.isNull() ? QVariant(value.toDouble()) : QVariant(0.0);
            return true;
        });

    registrar.registerExpression(QStringLiteral("SQL_READER_CLOSE"), ValueType::Int, 1, 1,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            if (!runtime.sql.readerClose || !runtime.sql.readerClose(int(integerArgument(call, 0))))
                requireSql(runtime);
            out = integer(1);
            return true;
        }, {QStringLiteral("i"), {}});
}
}

void registerSqlExtensions(emuera::extension::Registrar& registrar)
{
    registerConnection(registrar);
    registerExecution(registrar);
    registerReader(registrar);
    registrar.registerExpression(QStringLiteral("SQL_ESCAPE"), ValueType::Str, 1, 1,
        [](const Call& call, Runtime&, QVariant& out) {
            out = stringArgument(call, 0).replace(QLatin1Char('\''), QStringLiteral("''"));
            return true;
        });
}
