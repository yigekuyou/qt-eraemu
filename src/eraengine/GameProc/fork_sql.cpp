/*
 * emuera - SQL extension registration on the public extension ABI.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "fork_sql.h"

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

bool isSeparator(const emuera::extension::Argument& argument)
{
    return !argument.omitted && !argument.stringLiteral && argument.raw == QLatin1String(",");
}

int argumentCount(const Call& call)
{
    int count = 0;
    for (const auto& argument : call.arguments)
        if (!isSeparator(argument)) ++count;
    return count;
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
    int logicalIndex = 0;
    bool slotEmpty = true;
    constexpr int firstParameter = 2; // Skip connection name and SQL text.
    for (const auto& argument : call.arguments) {
        // Statement separators terminate a slot, including an empty one.
        // Expression calls already contain an entry for every omitted slot.
        if (isSeparator(argument)) {
            if (slotEmpty && logicalIndex++ >= firstParameter)
                parameters.append(QVariant());
            slotEmpty = true;
            continue;
        }
        if (logicalIndex++ >= firstParameter)
            parameters.append(argument.omitted ? QVariant() : argument.value);
        slotEmpty = false;
    }
    return parameters;
}

[[noreturn]] void requireSql(const Runtime& runtime, const QString& error)
{
    const QString message = !error.isEmpty() ? error
        : (runtime.sql.lastError ? runtime.sql.lastError() : QString());
    throw std::runtime_error((message.isEmpty() ? QStringLiteral("SQL operation failed") : message)
                                 .toUtf8().constData());
}

void registerConnection(Registrar& registrar)
{
    registrar.registerStatement(QStringLiteral("SQL_CONNECT"),
        [](const Call& call, Runtime& runtime) {
            const QString name = stringArgument(call, 0);
            const QString connection = argumentCount(call) > 1
                ? stringArgument(call, 1) : QStringLiteral(":memory:");
            if (!runtime.sql.connect || !runtime.sql.connect(name, connection))
                requireSql(runtime, {});
            if (runtime.setResult) runtime.setResult(integer(1), false);
            return true;
        });

    registrar.registerStatement(QStringLiteral("SQL_CONNECTION_OPEN"),
        [](const Call& call, Runtime& runtime) {
            const QString name = stringArgument(call, 0);
            if (!runtime.sql.openFileConnection || !runtime.sql.openFileConnection(name, name))
                requireSql(runtime, {});
            if (runtime.setResult) runtime.setResult(integer(1), false);
            return true;
        });

    registrar.registerStatement(QStringLiteral("SQL_DISCONNECT"),
        [](const Call& call, Runtime& runtime) {
            if (!runtime.sql.disconnect || !runtime.sql.disconnect(stringArgument(call, 0)))
                requireSql(runtime, {});
            if (runtime.setResult) runtime.setResult(integer(1), false);
            return true;
        });

    const auto registerSqlCommand = [&registrar](const QString& name, int arity,
                                                  auto operation) {
        registrar.registerStatement(name,
            [arity, operation = std::move(operation)](const Call& call, Runtime& runtime) {
                if (!operation(runtime, call)) requireSql(runtime, {});
                if (runtime.setResult) runtime.setResult(integer(1), false);
                Q_UNUSED(arity);
                return true;
            });
    };
    registerSqlCommand(QStringLiteral("SQL_IMPORT_MAP_XML"), 3,
        [](Runtime& runtime, const Call& call) {
            return runtime.sql.importMapXml && runtime.sql.importMapXml(
                stringArgument(call, 0), stringArgument(call, 1), stringArgument(call, 2));
        });
    registerSqlCommand(QStringLiteral("SQL_IMPORT_DT_XML"), 4,
        [](Runtime& runtime, const Call& call) {
            return runtime.sql.importDataTableXml && runtime.sql.importDataTableXml(
                stringArgument(call, 0), stringArgument(call, 1), stringArgument(call, 2),
                stringArgument(call, 3));
        });
    registerSqlCommand(QStringLiteral("SQL_EXPORT_MAP_XML"), 3,
        [](Runtime& runtime, const Call& call) {
            return runtime.sql.exportMapXml && runtime.sql.exportMapXml(
                stringArgument(call, 0), stringArgument(call, 1), stringArgument(call, 2));
        });
    registerSqlCommand(QStringLiteral("SQL_EXPORT_DT_XML"), 4,
        [](Runtime& runtime, const Call& call) {
            return runtime.sql.exportDataTableXml && runtime.sql.exportDataTableXml(
                stringArgument(call, 0), stringArgument(call, 1), stringArgument(call, 2),
                stringArgument(call, 3));
        });
    registerSqlCommand(QStringLiteral("SQL_IMPORT_XML_CUSTOM"), 5,
        [](Runtime& runtime, const Call& call) {
            return runtime.sql.importXmlCustom && runtime.sql.importXmlCustom(
                stringArgument(call, 0), stringArgument(call, 1), stringArgument(call, 2),
                stringArgument(call, 3), stringArgument(call, 4));
        });
}

void registerExecution(Registrar& registrar)
{
    registrar.registerStatement(QStringLiteral("SQL_EXECUTE_NONQUERY"),
        [](const Call& call, Runtime& runtime) {
            if (!runtime.sql.executeNonQuery)
                throw std::runtime_error("SQL provider is unavailable");
            const qint64 result = runtime.sql.executeNonQuery(
                stringArgument(call, 0), stringArgument(call, 1));
            if (result < 0) requireSql(runtime, {});
            if (runtime.setResult) runtime.setResult(integer(result), false);
            return true;
        });

    const auto scalarInt = [](const Call& call, Runtime& runtime, QVariant& out) {
        if (!runtime.sql.executeScalar)
            throw std::runtime_error("SQL provider is unavailable");
        const QVariant value = runtime.sql.executeScalar(stringArgument(call, 0), stringArgument(call, 1));
        if (!value.isValid() && runtime.sql.lastError && !runtime.sql.lastError().isEmpty())
            requireSql(runtime, {});
        out = value.isValid() && !value.isNull() ? integer(value.toLongLong()) : integer(0);
        return true;
    };
    registrar.registerExpression(QStringLiteral("SQL_EXECUTE_SCALAR_LONG"), ValueType::Int, 2, 2, scalarInt);

    const auto scalarFloat = [](const Call& call, Runtime& runtime, QVariant& out) {
        if (!runtime.sql.executeScalar)
            throw std::runtime_error("SQL provider is unavailable");
        const QVariant value = runtime.sql.executeScalar(stringArgument(call, 0), stringArgument(call, 1));
        if (!value.isValid() && runtime.sql.lastError && !runtime.sql.lastError().isEmpty())
            requireSql(runtime, {});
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
            if (!value.isValid() && runtime.sql.lastError && !runtime.sql.lastError().isEmpty())
                requireSql(runtime, {});
            out = value.isValid() && !value.isNull() ? value.toString() : QString();
            return true;
        });

    registrar.registerExpression(QStringLiteral("SQL_EXECUTE_READER"), ValueType::Int, 2, 2,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            if (!runtime.sql.executeReader)
                throw std::runtime_error("SQL provider is unavailable");
            const int reader = runtime.sql.executeReader(stringArgument(call, 0), stringArgument(call, 1));
            if (reader < 0) requireSql(runtime, {});
            out = integer(reader);
            return true;
        });

    registrar.registerStatement(QStringLiteral("SQL_P_EXECUTE_NONQUERY"),
        [](const Call& call, Runtime& runtime) {
            if (!runtime.sql.executeParamNonQuery)
                throw std::runtime_error("SQL provider is unavailable");
            const qint64 result = runtime.sql.executeParamNonQuery(
                stringArgument(call, 0), stringArgument(call, 1), parameterArguments(call));
            if (result < 0) requireSql(runtime, {});
            if (runtime.setResult) runtime.setResult(integer(result), false);
            return true;
        });
    registrar.registerExpression(QStringLiteral("SQL_P_EXECUTE_READER"), ValueType::Int, 2, -1,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            if (!runtime.sql.executeParamReader)
                throw std::runtime_error("SQL provider is unavailable");
            const int reader = runtime.sql.executeParamReader(
                stringArgument(call, 0), stringArgument(call, 1), parameterArguments(call));
            if (reader < 0) requireSql(runtime, {});
            out = integer(reader);
            return true;
        });
    registrar.registerExpression(QStringLiteral("SQL_P_EXECUTE_SCALAR_LONG"), ValueType::Int, 2, -1,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            if (!runtime.sql.executeParamScalar)
                throw std::runtime_error("SQL provider is unavailable");
            const QVariant value = runtime.sql.executeParamScalar(
                stringArgument(call, 0), stringArgument(call, 1), parameterArguments(call));
            if (!value.isValid() && runtime.sql.lastError && !runtime.sql.lastError().isEmpty())
                requireSql(runtime, {});
            out = value.isValid() && !value.isNull() ? integer(value.toLongLong()) : integer(0);
            return true;
        });
    registrar.registerExpression(QStringLiteral("SQL_P_EXECUTE_SCALAR_STRING"), ValueType::Str, 2, -1,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            if (!runtime.sql.executeParamScalar)
                throw std::runtime_error("SQL provider is unavailable");
            const QVariant value = runtime.sql.executeParamScalar(
                stringArgument(call, 0), stringArgument(call, 1), parameterArguments(call));
            if (!value.isValid() && runtime.sql.lastError && !runtime.sql.lastError().isEmpty())
                requireSql(runtime, {});
            out = value.isValid() && !value.isNull() ? value.toString() : QString();
            return true;
        });
    registrar.registerExpression(QStringLiteral("SQL_P_EXECUTE_SCALAR_FLOAT"), ValueType::Float, 2, -1,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            if (!runtime.sql.executeParamScalar)
                throw std::runtime_error("SQL provider is unavailable");
            const QVariant value = runtime.sql.executeParamScalar(
                stringArgument(call, 0), stringArgument(call, 1), parameterArguments(call));
            if (!value.isValid() && runtime.sql.lastError && !runtime.sql.lastError().isEmpty())
                requireSql(runtime, {});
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
            out = integer(runtime.sql.readerRead(int(integerArgument(call, 0))) ? 1 : 0);
            return true;
        });

    registrar.registerExpression(QStringLiteral("SQL_READER_ISNULL"), ValueType::Int, 2, 2,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            if (!runtime.sql.readerIsNull)
                throw std::runtime_error("SQL provider is unavailable");
            out = integer(runtime.sql.readerIsNull(int(integerArgument(call, 0)),
                                                   int(integerArgument(call, 1))) ? 1 : 0);
            return true;
        });

    registrar.registerExpression(QStringLiteral("SQL_READER_GET_LONG"), ValueType::Int, 2, 2,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            if (!runtime.sql.readerValue)
                throw std::runtime_error("SQL provider is unavailable");
            const QVariant value = runtime.sql.readerValue(int(integerArgument(call, 0)),
                                                            int(integerArgument(call, 1)));
            out = value.isValid() && !value.isNull() ? integer(value.toLongLong()) : integer(0);
            return true;
        });

    registrar.registerExpression(QStringLiteral("SQL_READER_GET_STRING"), ValueType::Str, 2, 2,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            if (!runtime.sql.readerValue)
                throw std::runtime_error("SQL provider is unavailable");
            const QVariant value = runtime.sql.readerValue(int(integerArgument(call, 0)),
                                                            int(integerArgument(call, 1)));
            out = value.isValid() && !value.isNull() ? value.toString() : QString();
            return true;
        });

    registrar.registerExpression(QStringLiteral("SQL_READER_GET_FLOAT"), ValueType::Float, 2, 2,
        [](const Call& call, Runtime& runtime, QVariant& out) {
            if (!runtime.sql.readerValue)
                throw std::runtime_error("SQL provider is unavailable");
            const QVariant value = runtime.sql.readerValue(int(integerArgument(call, 0)),
                                                            int(integerArgument(call, 1)));
            out = value.isValid() && !value.isNull() ? QVariant(value.toDouble()) : QVariant(0.0);
            return true;
        });

    registrar.registerStatement(QStringLiteral("SQL_READER_CLOSE"),
        [](const Call& call, Runtime& runtime) {
            if (!runtime.sql.readerClose || !runtime.sql.readerClose(int(integerArgument(call, 0))))
                requireSql(runtime, {});
            if (runtime.setResult) runtime.setResult(integer(1), false);
            return true;
        });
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
