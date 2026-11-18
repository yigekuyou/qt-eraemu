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

static void builtinCsvIndices()
{
    for (const bool configured : {false, true}) {
        VariableStorage storage;
        if (configured)
            check(storage.loadVariableSizesFromText(
                      "DITEMTYPE,2,5\nDA,2,3\nDB,2,4\nDC,2,3\nDD,2,3\nDE,2,3\nTA,2,3,4\nTB,2,4,3\n",
                      QStringLiteral("index regression")), QStringLiteral("load CSV index shapes"));
        // The evaluator's provider reports one for builtins without #DIM.
        // Reproduce that wiring even when testing the storage directly.
        storage.setIntDimProvider([](const QString&) { return 1; });
        storage.installPrivateScopeTable({});
        const auto global = eravar::kGlobalScope;
        for (const QString& name : {QStringLiteral("DITEMTYPE"), QStringLiteral("DA"),
                                   QStringLiteral("DB"), QStringLiteral("DC"),
                                   QStringLiteral("DD"), QStringLiteral("DE"),
                                   QStringLiteral("TA"), QStringLiteral("TB")}) {
            const bool cube = name == "TA" || name == "TB";
            const int rank = cube ? 3 : 2;
            const QList<int> expected = cube
                ? (configured ? (name == "TA" ? QList<int>{2, 3, 4} : QList<int>{2, 4, 3})
                              : QList<int>{100, 100, 100})
                : (configured ? (name == "DITEMTYPE" ? QList<int>{2, 5}
                                  : name == "DB" ? QList<int>{2, 4} : QList<int>{2, 3})
                              : name == "DITEMTYPE" ? QList<int>{1000, 1000} : QList<int>{100, 100});
            const QString label = QStringLiteral("%1 %2").arg(configured ? "CSV" : "default", name);
            check(storage.intDimension(name) == rank
                      && storage.shapeOf(name, global).lengths == expected
                      && storage.allocatedSlots(name) == 0,
                  label + " retains rank/shape before allocation with a 1D provider");
            const QList<QList<int>> coordinates = cube
                ? QList<QList<int>>{{0, 0, 0}, {0, 1, 0}, {0, 0, 1}, {1, 0, 0}}
                : QList<QList<int>>{{0, 0}, {0, 1}, {1, 0}};
            for (int i = 0; i < coordinates.size(); ++i)
                storage.writeIntByName(name, coordinates[i], 11 + i, global);
            VariableTable variables;
            VariableNode node(name, OperandType::Int);
            VariableTable::applyTypes(node, variables);
            for (int i = 0; i < coordinates.size(); ++i) {
                const auto named = storage.resolveSlot(name, coordinates[i], global, OperandType::Int);
                const auto ast = storage.resolveSlot(node, coordinates[i], global, OperandType::Int);
                check(storage.readInt(named) == 11 + i && storage.readInt(ast) == 11 + i
                          && named.integers.data() == ast.integers.data()
                          && named.offset == ast.offset && ast.shape.lengths == expected,
                      label + QStringLiteral(" independent coordinate %1").arg(i));
            }
            const auto untouched = cube ? QList<int>{0, 1, 1} : QList<int>{1, 1};
            check(storage.readIntByName(name, untouched, global) == 0,
                  label + " unwritten neighbor remains zero");
            QList<int> edge = expected;
            for (int& index : edge) --index;
            storage.writeIntByName(name, edge, 97, global);
            const qint64 raw = cube ? storage.getGlobalInt3DRaw(name, edge[0], edge[1], edge[2])
                                    : storage.getGlobalInt2DRaw(name, edge[0], edge[1]);
            check(raw == 97 && storage.readIntByName(name, edge, global) == 97,
                  label + " last legal cell agrees with raw multidimensional access");
            storage.setReference(QStringLiteral("CSV_ALIAS"), name);
            check(storage.readIntByName(QStringLiteral("CSV_ALIAS"), coordinates[1], global) == 12,
                  label + " REF uses target builtin rank");
            QList<int> outside = edge;
            outside[1] = expected[1];
            storage.writeIntByName(name, outside, 99, global);
            check(storage.readIntByName(name, outside, global) == 0
                      && storage.readIntByName(name, edge, global) == 97
                      && storage.shapeOf(name, global).lengths == expected,
                  label + " bounds and shape survive writes");
        }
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
    evaluator.setExtensionFunctionInvoker(
        [&engine](const QString& name, const QList<QVariant>& args,
                  const QList<const ExpressionNode*>& nodes, QVariant& out) {
            return engine.extensionDispatcher().runExpression(name, args, nodes, out);
        });
    engine.extensionContext().parseVariableReference = [&table](const QString& text) {
        return table.runtimeVariableReference(text);
    };
    engine.extensionContext().variableFlags = [&table](const QString& name) {
        return table.variableFlags(name);
    };
    engine.extensionContext().assignVariable = [&evaluator, &storage](const ExpressionNode& target, const QVariant& value) {
        return evaluator.assignNodeValue(target, &storage, nullptr, value);
    };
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
        QStringLiteral("#DIM OBS, 8"),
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
        QStringLiteral("CALL PRIVATE_INT"),
        QStringLiteral("OBS:5 = RESULT == 35 && A:0 == 0 && EXISTVAR(\"A\") == 1"),
        QStringLiteral("CALL PRIVATE_STR"),
        QStringLiteral("OBS:6 = RESULT == 8 && A:0 == 0 && EXISTVAR(\"A\") == 1"),
        QStringLiteral("OBS:7 = VARSIZE(\"A\") == 1000"),
        QStringLiteral("RETURN"),
        QStringLiteral("@PRIVATE_INT"),
        QStringLiteral("VARI A, 3"),
        QStringLiteral("SETVAR \"A:0\", 17"),
        QStringLiteral("RETURN A:0 + GETVAR(\"A:0\") + EXISTVAR(\"A\")"),
        QStringLiteral("@PRIVATE_STR"),
        QStringLiteral("VARS A, 3"),
        QStringLiteral("SETVAR \"A:0\", \"abc\""),
        QStringLiteral("RETURN STRLENS(A:0) + STRLENS(GETVARS(\"A:0\")) + EXISTVAR(\"A\")")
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
    for (int i = 0; i < 8; ++i)
        ok &= storage.getGlobalInt1DInCurrentFrame(QStringLiteral("OBS"), i) == 1;
    if (!ok) {
        qCritical().noquote() << "matrix ran=" << ran
                              << "literal=" << values(QStringLiteral("DST_LITERAL"))
                              << "name=" << values(QStringLiteral("DST_NAME"))
                              << "format=" << values(QStringLiteral("DST_FORMAT"))
                              << "dynamic=" << values(QStringLiteral("DST_DYNAMIC"));
        for (int i = 0; i < 8; ++i)
            qCritical() << "OBS" << i << storage.getGlobalInt1DInCurrentFrame(QStringLiteral("OBS"), i);
    }
    check(ok, QStringLiteral("script matrix: global/private, nested path, CONST/ordinary/DYNAMIC targets, literal/variable/FORM names"));
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    builtinCsvIndices();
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
    // Bypass ERB name validation intentionally: every private token, including
    // host-installed declarations, must use the same classification policy.
    for (const QString& name : {QStringLiteral("A"), QStringLiteral("B"),
                               QStringLiteral("DAY"), QStringLiteral("MONEY"),
                               QStringLiteral("I"), QStringLiteral("J")}) {
        VariableTable privateTable;
        check(privateTable.add(arrayDecl(name, OperandType::Int, VarScope::Local,
                                         QStringLiteral("PRIVATE"), false)),
              QStringLiteral("container private declaration %1").arg(name));
        VariableStorage storage;
        storage.setSaveVariableTable(&privateTable);
        storage.installPrivateScopeTable(privateTable.buildPrivateNameTable());
        const auto scope = eravar::internName(QStringLiteral("PRIVATE"));
        VariableNode node(name, OperandType::Int);
        VariableTable::applyTypes(node, privateTable, QStringLiteral("PRIVATE"));
        const auto access = VariableStorage::resolveVariableAccess(
            name, privateTable.find(name, QStringLiteral("PRIVATE")), false, false, false);
        check(node.accessKind == access.kind && node.accessKey == access.key
                  && eravar::storageKeyOf(access.key)
                      == eravar::makePrivateStorageKey(QStringLiteral("PRIVATE"), name)
                  && access.kind == VariableNode::AccessKind::GlobalInt1,
              QStringLiteral("load/runtime classifier invariant %1").arg(name));
        storage.writeIntByName(name, {0}, 42, scope);
        storage.setIntElement1D(name, 1, 7, scope);
        const auto namedSlot = storage.resolveSlot(name, {1}, scope, OperandType::Int);
        const auto astSlot = storage.resolveSlot(node, {1}, scope, OperandType::Int);
        const auto systemSlot = storage.resolveSlot(name, {1}, eravar::kGlobalScope, OperandType::Int);
        check(namedSlot.integers.data() == astSlot.integers.data()
                  && namedSlot.integers.data() != systemSlot.integers.data()
                  && namedSlot.offset == astSlot.offset && namedSlot.offset == 1
                  && namedSlot.elementType == OperandType::Int
                  && namedSlot.shape.lengths == QList<int>{3}
                  && storage.readInt(astSlot) == 7,
              QStringLiteral("actual handle load/name pointer offset shape agreement %1").arg(name));
        storage.writeInt(astSlot, 11);
        check(storage.readIntByName(name, {1}, scope) == 11,
              QStringLiteral("AST handle write targets private data %1").arg(name));
        storage.setIntElement1D(name, 1, 7, scope);
        check(storage.readIntByName(name, {0}, scope) == 42
                  && storage.getIntElement1D(name, 1, scope) == 7
                  && storage.readIntByName(name, {0}, eravar::kGlobalScope) == 0
                  && storage.shapeOf(name, scope).lengthOf(0) == 3,
              QStringLiteral("private target and shape isolation %1").arg(name));
    }
    // ReferenceToken addresses the target array, including its shape, even
    // when the evaluator's current-function provider only knows a 1D default.
    for (const QList<int>& lengths : {QList<int>{2, 3}, QList<int>{2, 3, 4}}) {
        VariableTable referenceTable;
        auto target = arrayDecl(QStringLiteral("TARGET_ARRAY"), OperandType::Int,
                                VarScope::Local, QStringLiteral("CALLER"), false, true);
        target.dimension = int(lengths.size());
        target.lengths = lengths;
        check(referenceTable.add(target), QStringLiteral("declare multidimensional REF target"));
        VariableStorage storage;
        storage.setSaveVariableTable(&referenceTable);
        storage.installPrivateScopeTable(referenceTable.buildPrivateNameTable());
        const auto caller = eravar::internName(QStringLiteral("CALLER"));
        const auto callee = eravar::internName(QStringLiteral("CALLEE"));
        const QString targetKey = eravar::makePrivateStorageKey(
            QStringLiteral("CALLER"), QStringLiteral("TARGET_ARRAY"));
        storage.setReference(QStringLiteral("REF_ARRAY"), targetKey);
        storage.setIntDimProvider([](const QString&) { return 1; });
        QList<int> indices = lengths;
        for (int& index : indices) --index;
        storage.writeIntByName(QStringLiteral("TARGET_ARRAY"), indices, 7, caller);
        check(storage.readIntByName(QStringLiteral("REF_ARRAY"), indices, callee) == 7
                  && storage.readIntByName(targetKey, indices, eravar::kGlobalScope) == 7
                  && storage.intDimension(targetKey) == target.dimension
                  && storage.shapeOf(QStringLiteral("REF_ARRAY"), callee).lengths == lengths,
              QStringLiteral("REF %1D reads resolved target shape across functions").arg(lengths.size()));
        const auto direct = storage.resolveSlot(QStringLiteral("TARGET_ARRAY"), indices, caller, OperandType::Int);
        const auto reference = storage.resolveSlot(QStringLiteral("REF_ARRAY"), indices, callee, OperandType::Int);
        check(direct.integers.data() == reference.integers.data()
                  && direct.offset == reference.offset && direct.offset > 0
                  && reference.shape.lengths == lengths,
              QStringLiteral("REF %1D handle aliases target pointer and offset").arg(lengths.size()));
        storage.writeIntByName(QStringLiteral("REF_ARRAY"), indices, 9, callee);
        check(storage.readIntByName(QStringLiteral("TARGET_ARRAY"), indices, caller) == 9
                  && storage.readIntByName(QStringLiteral("TARGET_ARRAY"), indices,
                                           eravar::kGlobalScope) == 0,
              QStringLiteral("REF %1D writes only the resolved private target").arg(lengths.size()));
        indices[0] = -1;
        storage.writeIntByName(QStringLiteral("REF_ARRAY"), indices, 99, callee);
        check(storage.readIntByName(QStringLiteral("REF_ARRAY"), indices, callee) == 0,
              QStringLiteral("REF %1D retains negative-index behavior").arg(lengths.size()));
    }
    // A private CHARADATA token keeps its element dimension after name -> key
    // resolution. Omitted character indexes use TARGET; explicit ones do not.
    for (const OperandType type : {OperandType::Int, OperandType::Str}) {
        VariableTable characters;
        const QString owner = QStringLiteral("CHARACTER_OWNER");
        const QString name = QStringLiteral("PRIVATE_CD");
        const auto scope = eravar::internName(owner);
        auto declaration = arrayDecl(name, type, VarScope::Local, owner, false);
        declaration.isCharaData = true;
        check(characters.add(declaration), QStringLiteral("declare private CHARADATA"));
        auto otherDeclaration = declaration;
        otherDeclaration.scopeKey = QStringLiteral("OTHER_CHARACTER_OWNER");
        otherDeclaration.function = otherDeclaration.scopeKey;
        otherDeclaration.dimension = 2;
        otherDeclaration.lengths = {2, 3};
        otherDeclaration.type = type == OperandType::Int ? OperandType::Str : OperandType::Int;
        check(characters.add(otherDeclaration), QStringLiteral("same CHARADATA name, different owner/type/shape"));
        VariableStorage storage;
        storage.setSaveVariableTable(&characters);
        storage.registerCharaDataVariable(name, type == OperandType::Str, 1);
        storage.registerCharaDataVariable(name, otherDeclaration.type == OperandType::Str, 2,
                                         QStringLiteral("other-owner.ERB"));
        storage.installPrivateScopeTable(characters.buildPrivateNameTable());
        storage.addChara(100);
        storage.addChara(200);
        VariableNode node(name, type);
        VariableTable::applyTypes(node, characters, owner);
        const QString key = eravar::makePrivateStorageKey(owner, name);
        check(storage.isCharaDataVariable(key)
                  && storage.isCharaDataString(key) == (type == OperandType::Str)
                  && storage.charaDataDimension(key) == 1,
              QStringLiteral("private CHARADATA metadata follows resolved key"));
        for (int character = 0; character < 2; ++character) {
            const auto slot = storage.resolveSlot(node, {character, 1}, scope, type);
            if (type == OperandType::Int) storage.writeInt(slot, character == 0 ? 111 : 222);
            else storage.writeString(slot, FlatStringValue(character == 0
                ? QStringLiteral("first") : QStringLiteral("second")));
        }
        for (int character = 0; character < 2; ++character) {
            storage.setSystemVariable(QStringLiteral("TARGET"), 0, character);
            const auto named = storage.resolveSlot(name, {1}, scope, type);
            const auto ast = storage.resolveSlot(node, {1}, scope, type);
            const auto explicitCharacter = storage.resolveSlot(node, {character, 1}, scope, type);
            const auto other = storage.resolveSlot(node, {1 - character, 1}, scope, type);
            const bool values = type == OperandType::Int
                ? storage.readInt(ast) == (character == 0 ? 111 : 222)
                    && storage.readInt(other) == (character == 0 ? 222 : 111)
                : storage.readString(ast).text == (character == 0
                    ? QStringLiteral("first") : QStringLiteral("second"))
                    && storage.readString(other).text == (character == 0
                    ? QStringLiteral("second") : QStringLiteral("first"));
            const bool pointer = type == OperandType::Int
                ? named.integers.data() == ast.integers.data()
                    && ast.integers.data() == explicitCharacter.integers.data()
                : named.strings.data() == ast.strings.data()
                    && ast.strings.data() == explicitCharacter.strings.data();
            VariableNode indexed(name, type);
            indexed.addIndex(QSharedPointer<LiteralNode>::create(qint64(1)));
            VariableTable::applyTypes(indexed, characters, owner);
            ExpressionEvaluator evaluator;
            const QVariant evaluated = evaluator.evaluate(indexed, &storage, nullptr, scope);
            const bool astValue = type == OperandType::Int
                ? evaluated.toLongLong() == storage.readInt(ast)
                : stringText(evaluated) == storage.readString(ast).text;
            check(values && pointer && astValue && named.offset == ast.offset
                      && ast.offset == explicitCharacter.offset && ast.offset != other.offset
                      && ast.shape.lengths == QList<int>{3},
                  QStringLiteral("private CHARADATA AST/name implicit/explicit TARGET=%1 type=%2")
                      .arg(character).arg(int(type)));
        }
    }
    // Handles borrow frame storage; reacquire after recursive entry/exit and
    // REF rebinding rather than retaining pointers across those boundaries.
    {
        VariableTable frames;
        const QString owner = QStringLiteral("RECURSIVE");
        const auto scope = eravar::internName(owner);
        const auto global = eravar::kGlobalScope;
        const auto integer = arrayDecl(QStringLiteral("VALUE"), OperandType::Int,
                                       VarScope::Local, owner, false, true);
        const auto string = arrayDecl(QStringLiteral("TEXT"), OperandType::Str,
                                      VarScope::Local, owner, false, true);
        check(frames.add(integer) && frames.add(string), QStringLiteral("declare recursive frame tokens"));
        VariableStorage storage;
        storage.setSaveVariableTable(&frames);
        storage.installPrivateScopeTable(frames.buildPrivateNameTable());
        storage.installDynamicPrivateVars(frames.declarationsRef());
        VariableNode stringNode(QStringLiteral("TEXT"), OperandType::Str);
        VariableTable::applyTypes(stringNode, frames, owner);
        storage.enterDynamicPrivateScope(scope);
        storage.writeInt(storage.resolveSlot(QStringLiteral("VALUE"), {1}, scope, OperandType::Int), 17);
        storage.writeString(storage.resolveSlot(stringNode, {1}, scope, OperandType::Str),
                            FlatStringValue(QStringLiteral("parent")));
        const auto named = storage.resolveSlot(QStringLiteral("TEXT"), {1}, scope, OperandType::Str);
        const auto ast = storage.resolveSlot(stringNode, {1}, scope, OperandType::Str);
        check(!named.strings.empty() && named.strings.data() == ast.strings.data()
                  && named.offset == ast.offset && ast.offset == 1
                  && named.shape.lengths == QList<int>{3}
                  && storage.readString(ast).text == QStringLiteral("parent"),
              QStringLiteral("string AST/name handles share frame pointer offset and shape"));
        const auto wrongString = storage.resolveSlot(QStringLiteral("VALUE"), {1}, scope, OperandType::Str);
        const auto wrongInteger = storage.resolveSlot(QStringLiteral("TEXT"), {1}, scope, OperandType::Int);
        check(wrongString.elementType == OperandType::Int
                  && wrongInteger.elementType == OperandType::Str
                  && !storage.writeString(wrongString, FlatStringValue(QStringLiteral("wrong")))
                  && storage.readString(wrongString).text.isEmpty()
                  && storage.readInt(wrongInteger) == 0,
              QStringLiteral("mismatched requests retain token type and reject wrong storage view"));
        storage.writeInt(wrongInteger, 99);
        check(storage.readString(storage.resolveSlot(stringNode, {1}, scope, OperandType::Str)).text
                  == QStringLiteral("parent"), QStringLiteral("wrong-type integer write leaves string target intact"));
        storage.enterDynamicPrivateScope(scope);
        check(storage.readInt(storage.resolveSlot(QStringLiteral("VALUE"), {1}, scope, OperandType::Int)) == 0
                  && storage.readString(storage.resolveSlot(stringNode, {1}, scope, OperandType::Str)).text.isEmpty(),
              QStringLiteral("recursive entry reacquires fresh integer and string cells"));
        storage.writeInt(storage.resolveSlot(QStringLiteral("VALUE"), {1}, scope, OperandType::Int), 23);
        storage.writeString(storage.resolveSlot(stringNode, {1}, scope, OperandType::Str),
                            FlatStringValue(QStringLiteral("child")));
        storage.leaveDynamicPrivateScope(scope);
        check(storage.readInt(storage.resolveSlot(QStringLiteral("VALUE"), {1}, scope, OperandType::Int)) == 17
                  && storage.readString(storage.resolveSlot(stringNode, {1}, scope, OperandType::Str)).text
                      == QStringLiteral("parent"),
              QStringLiteral("recursive return reacquires unmodified parent cells"));
        const QString textKey = eravar::makePrivateStorageKey(owner, QStringLiteral("TEXT"));
        const QString valueKey = eravar::makePrivateStorageKey(owner, QStringLiteral("VALUE"));
        storage.setReference(QStringLiteral("ALIAS"), textKey);
        check(storage.readString(storage.resolveSlot(QStringLiteral("ALIAS"), {1}, global, OperandType::Str)).text
                  == QStringLiteral("parent"), QStringLiteral("REF binds parent string handle"));
        storage.setReference(QStringLiteral("ALIAS"), valueKey);
        storage.writeInt(storage.resolveSlot(QStringLiteral("ALIAS"), {1}, global, OperandType::Int), 31);
        check(storage.readInt(storage.resolveSlot(QStringLiteral("VALUE"), {1}, scope, OperandType::Int)) == 31
                  && storage.readString(storage.resolveSlot(stringNode, {1}, scope, OperandType::Str)).text
                      == QStringLiteral("parent"),
              QStringLiteral("REF rebind reacquires new target without modifying previous string target"));
        storage.leaveDynamicPrivateScope(scope);
        check(storage.resolveSlot(stringNode, {1}, scope, OperandType::Str).strings.empty()
                  && storage.resolveSlot(QStringLiteral("VALUE"), {1}, scope, OperandType::Int).integers.empty(),
              QStringLiteral("outer return releases dynamic cells; reacquired handles have no span"));
    }
    scriptMatrix();
    QVariant ignored;
    check(!table.resolveNamedElement(QStringLiteral("MUTABLE"), 0, OperandType::Str, ignored)
              && !table.resolveNamedElement(QStringLiteral("DYNAMIC"), 0, OperandType::Str, ignored),
          QStringLiteral("mutable and dynamic values remain runtime-storage owned"));

    qInfo() << "matrix failures:" << failures;
    return failures == 0 ? 0 : 1;
}
