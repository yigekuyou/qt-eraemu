#include <QCoreApplication>
#include <QDebug>
#include <QVariant>
#include <cstdio>

#include "ast/ast_builder.h"
#include "ast/expression_evaluator.h"
#include "era_parse_table.h"
#include "execution_engine.h"
#include "process_state.h"
#include "script_runner.h"
#include "variable_storage.h"
#include "ast/variable_table.h"

namespace {
int failures = 0;

void check(bool ok, const QString& label)
{
    const QByteArray message = (ok ? QStringLiteral("PASS ") : QStringLiteral("FAIL "))
                                   .append(label).toUtf8();
    std::fprintf(ok ? stdout : stderr, "%s\n", message.constData());
    if (!ok) ++failures;
}

VariableDecl arrayDecl(const QString& name, OperandType type, VarScope scope,
                       const QString& owner, bool isConst, bool isDynamic = false)
{
    VariableDecl decl;
    decl.name = name;
    decl.type = type;
    decl.scope = scope;
    decl.scopeKey = owner;
    decl.function = owner;
    decl.dimension = 1;
    decl.lengths = {3};
    decl.isConst = isConst;
    decl.isDynamic = isDynamic;
    return decl;
}
}

static void scriptMatrix()
{
    VariableStorage storage;
    ProcessState state;
    EraParseTable table(&state);
    ExecutionEngine engine(&storage, nullptr);
    ExpressionEvaluator evaluator;
    engine.setParseTable(&table);
    engine.setExpressionEvaluator(&evaluator);
    table.setExpressionEvaluator(&evaluator);
    table.setVariableStorage(&storage);
    auto& variables = table.variableTable();
    evaluator.setConstProvider([&variables](const QString& name, eravar::ScopeId scope, QVariant& out) {
        const QString& owner = eravar::nameOf(scope);
        qint64 integer = 0;
        if (variables.constInt(name, integer, owner)) {
            out = QVariant::fromValue(integer);
            return true;
        }
        QString string;
        if (variables.constStr(name, string, owner)) {
            out = string;
            return true;
        }
        return false;
    });
    evaluator.setConstArrayChecker([&variables](const QString& name, eravar::ScopeId scope) {
        return variables.resolveNamedArraySize(name, eravar::nameOf(scope)) > 0;
    });
    evaluator.setConstArraySizeProvider([&variables](const QString& name, eravar::ScopeId scope) {
        return variables.resolveNamedArraySize(name, eravar::nameOf(scope));
    });
    evaluator.setConstArrayProvider([&variables](const QString& name, int index,
                                                 eravar::ScopeId scope, QVariant& out) {
        return variables.resolveNamedElement(name, index, variables.typeOf(name, eravar::nameOf(scope)),
                                             out, eravar::nameOf(scope));
    });
    ScriptRunner runner(&table, &engine, &state, &storage);
    runner.setExpressionEvaluator(&evaluator);
    runner.setStepLimit(1000);
    QObject::connect(&runner, &ScriptRunner::errorOccurred, [](const QString& message) {
        std::fprintf(stderr, "matrix runtime error: %s\n", qPrintable(message));
    });

    table.loadScript(QStringLiteral("global"), table.buildScriptAst(QStringLiteral("global"), {
        QStringLiteral("#DIMS CONST GLOBAL_SRC = \"g0\", \"g1\", \"g2\""),
    }, QStringLiteral("ERB/GLOBAL.ERH"), true), true);
    const auto built = table.buildScriptAst(QStringLiteral("nested"), {
        QStringLiteral("@MAIN"),
        QStringLiteral("#DIMS CONST LOCAL_SRC = \"l0\", \"l1\", \"l2\""),
        QStringLiteral("#DIMS DST_LITERAL, 3"),
        QStringLiteral("#DIMS DST_NAME, 3"),
        QStringLiteral("#DIMS DST_FORMAT, 3"),
        QStringLiteral("#DIMS DYNAMIC DST_DYNAMIC, 3"),
        QStringLiteral("#DIMS COPY_NAME"),
        QStringLiteral("#DIMS CONST PART = \"LOCAL\""),
        QStringLiteral("#DIM OBS, 5"),
        QStringLiteral("ARRAYCOPY \"GLOBAL_SRC\", \"DST_LITERAL\""),
        QStringLiteral("COPY_NAME '= \"GLOBAL_SRC\""),
        QStringLiteral("ARRAYCOPY COPY_NAME, \"DST_NAME\""),
        QStringLiteral("ARRAYCOPY @\"%PART%_SRC\", \"DST_FORMAT\""),
        QStringLiteral("ARRAYCOPY \"LOCAL_SRC\", \"DST_DYNAMIC\""),
        QStringLiteral("OBS:0 = LOCAL_SRC:1 == \"l1\""),
        QStringLiteral("OBS:1 = VARSIZE(\"LOCAL_SRC\") == 3"),
        QStringLiteral("OBS:2 = GLOBAL_SRC:2 == \"g2\""),
        QStringLiteral("OBS:3 = COPY_NAME == \"GLOBAL_SRC\""),
        QStringLiteral("OBS:4 = PART == \"LOCAL\""),
        QStringLiteral("RETURN")
    }, QStringLiteral("ERB/A/B/C.ERB"));
    table.loadScript(QStringLiteral("nested"), built);
    table.markLoadComplete();
    storage.installPrivateScopeTable(table.variableTable().buildPrivateNameTable());
    const QString scope = built.lines.first().scopeKey;
    storage.setPrivateScope(eravar::internName(scope), table.variableTable().localNamesOfRef(scope));
    table.setEntryPoint(QStringLiteral("MAIN"));
    const bool ran = runner.runToCompletion() == ExecState::Halt;
    const eravar::ScopeId privateScope = eravar::internName(scope);
    const auto values = [&storage, privateScope](const QString& name) {
        return QStringList{storage.getStrElement1D(name, 0, privateScope),
                           storage.getStrElement1D(name, 1, privateScope),
                           storage.getStrElement1D(name, 2, privateScope)};
    };
    const QStringList global = {QStringLiteral("g0"), QStringLiteral("g1"), QStringLiteral("g2")};
    const QStringList local = {QStringLiteral("l0"), QStringLiteral("l1"), QStringLiteral("l2")};
    bool ok = ran && values(QStringLiteral("DST_LITERAL")) == global
        && values(QStringLiteral("DST_NAME")) == global
        && values(QStringLiteral("DST_FORMAT")) == local
        && values(QStringLiteral("DST_DYNAMIC")) == local;
    for (int i = 0; i < 5; ++i)
        ok &= storage.getGlobalInt1DInCurrentFrame(QStringLiteral("OBS"), i) == 1;
    if (!ok) {
        qCritical().noquote() << "matrix ran=" << ran
                              << "literal=" << values(QStringLiteral("DST_LITERAL"))
                              << "name=" << values(QStringLiteral("DST_NAME"))
                              << "format=" << values(QStringLiteral("DST_FORMAT"))
                              << "dynamic=" << values(QStringLiteral("DST_DYNAMIC"));
        for (int i = 0; i < 5; ++i)
            qCritical() << "OBS" << i << storage.getGlobalInt1DInCurrentFrame(QStringLiteral("OBS"), i);
    }
    check(ok, QStringLiteral("script matrix: global/private, nested path, CONST/ordinary/DYNAMIC targets, literal/variable/FORM names"));
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    VariableTable table;

    const auto addConstStrings = [&](const QString& name, VarScope scope, const QString& owner,
                                     const QStringList& values) {
        check(table.add(arrayDecl(name, OperandType::Str, scope, owner, true)),
              QStringLiteral("declare string const %1/%2").arg(owner, name));
        table.setConstStrArray(name, values, owner);
    };
    addConstStrings(QStringLiteral("WORDS"), VarScope::Global, {}, {"global-0", "global-1", "global-2"});
    addConstStrings(QStringLiteral("WORDS"), VarScope::Local, QStringLiteral("A"), {"A-0", "A-1", "A-2"});
    addConstStrings(QStringLiteral("WORDS"), VarScope::Local, QStringLiteral("B"), {"B-0", "B-1", "B-2"});

    check(table.add(arrayDecl(QStringLiteral("NUMBERS"), OperandType::Int,
                              VarScope::Global, {}, true)), QStringLiteral("declare int const"));
    table.setConstArray(QStringLiteral("NUMBERS"), {10, 20, 30});

    const struct { QString scope; QString expected; } scopeCases[] = {
        {QStringLiteral("A"), QStringLiteral("A-1")},
        {QStringLiteral("B"), QStringLiteral("B-1")},
        {QStringLiteral("UNKNOWN"), QStringLiteral("global-1")},
    };
    for (const auto& c : scopeCases) {
        QVariant value;
        const bool ok = table.resolveNamedArraySize(QStringLiteral("WORDS"), c.scope) == 3
            && table.resolveNamedElement(QStringLiteral("WORDS"), 1, OperandType::Str, value, c.scope)
            && value.toString() == c.expected;
        check(ok, QStringLiteral("scoped const resolution %1").arg(c.scope));
    }

    QVariant intValue;
    check(table.resolveNamedArraySize(QStringLiteral("NUMBERS")) == 3
              && table.resolveNamedElement(QStringLiteral("NUMBERS"), 1, OperandType::Int, intValue)
              && intValue.toLongLong() == 20,
          QStringLiteral("integer const element and size"));
    QVariant wrongType;
    check(!table.resolveNamedElement(QStringLiteral("NUMBERS"), 1, OperandType::Str, wrongType),
          QStringLiteral("wrong-type dynamic read rejected"));
    check(table.resolveNamedArraySize(QStringLiteral("MISSING")) == 0
              && !table.resolveNamedElement(QStringLiteral("MISSING"), 0, OperandType::Int, wrongType),
          QStringLiteral("undeclared dynamic name has no declaration"));

    check(table.add(arrayDecl(QStringLiteral("MUTABLE"), OperandType::Str,
                              VarScope::Global, {}, false)), QStringLiteral("declare mutable array"));
    check(table.add(arrayDecl(QStringLiteral("DYNAMIC"), OperandType::Str,
                              VarScope::Global, {}, false, true)), QStringLiteral("declare dynamic array"));
    scriptMatrix();
    QVariant ignored;
    check(!table.resolveNamedElement(QStringLiteral("MUTABLE"), 0, OperandType::Str, ignored)
              && !table.resolveNamedElement(QStringLiteral("DYNAMIC"), 0, OperandType::Str, ignored),
          QStringLiteral("mutable and dynamic values remain runtime-storage owned"));

    qInfo() << "matrix failures:" << failures;
    return failures == 0 ? 0 : 1;
}
