#include "../erbblocks/project.h"
#include "erb_analyzer.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QtTest>
#include <functional>
#include <stdexcept>

using ErbBlocks::Project;

namespace {
Project minimal()
{
    Project project;
    project.data = QJsonObject{{"version", 1}, {"variables", QJsonArray{}},
        {"functions", QJsonArray{QJsonObject{{"id", "main"}, {"name", "EB_MAIN"}, {"entry", "a"}}}},
        {"nodes", QJsonArray{QJsonObject{{"id", "a"}, {"function", "main"}, {"kind", "return"}, {"text", "0"}}}}};
    return project;
}

void update(Project &project, const char *arrayName, const QString &id, const QJsonObject &fields)
{
    auto array = project.data[arrayName].toArray();
    for (qsizetype i = 0; i < array.size(); ++i) {
        auto object = array[i].toObject();
        if (object["id"].toString() != id) continue;
        for (auto it = fields.begin(); it != fields.end(); ++it) object.insert(it.key(), it.value());
        array[i] = object;
        project.data[arrayName] = array;
        return;
    }
    throw std::runtime_error("test fixture ID does not exist");
}

void append(Project &project, const char *arrayName, const QJsonObject &object)
{
    auto array = project.data[arrayName].toArray();
    array.append(object);
    project.data[arrayName] = array;
}

QString rejection(const std::function<void()> &operation)
{
    try { operation(); }
    catch (const std::runtime_error &error) { return QString::fromUtf8(error.what()); }
    return {};
}

QString engineErrors(const QMap<QString, QString> &sources)
{
    QStringList errors;
    const auto documents = eproto::ErbAnalyzer().analyzeWorkspace(sources);
    for (auto doc = documents.begin(); doc != documents.end(); ++doc) {
        errors.append(doc->preprocessWarnings);
        for (const auto &diagnostic : doc->attributed)
            if (diagnostic.severity == QLatin1String("error"))
                errors.append(QStringLiteral("%1:%2 %3").arg(doc.key()).arg(diagnostic.line + 1).arg(diagnostic.message));
    }
    return errors.join('\n');
}
}

class TestErbBlocks : public QObject {
    Q_OBJECT
private slots:
    void exampleGeneratesEngineValidSources();
    void jsonRoundTripPreservesEditableData();
    void invalidJson_data();
    void invalidJson();
    void declarationsAndStringExpression();
    void renamedSymbolsKeepIdBindings();
    void exampleCountRenameKeepsExpressionBinding();
    void expressionBindingsFollowRenames();
    void invalidExpressionBindings_data();
    void invalidExpressionBindings();
    void multilinePrintEmitsSeparateInstructions();
    void invalidGraph_data();
    void invalidGraph();
    void branchesMergeAndCyclesUseGoto();
    void disconnectedNodesCannotFallThrough();
    void engineSemanticErrorsAreRejected();
};

void TestErbBlocks::exampleGeneratesEngineValidSources()
{
    const auto sources = Project::example().generate();
    QCOMPARE(sources.size(), 2);
    QVERIFY(sources.contains("library.erh"));
    QVERIFY(sources.contains("functions.erb"));
    QVERIFY(sources["library.erh"].contains("#DIM EB_COUNT, 1 = 0\n"));
    QVERIFY(sources["functions.erb"].contains("EB_COUNT = EB_COUNT + 1\n"));
    QVERIFY(sources["functions.erb"].contains(QStringLiteral("PRINTL 你好，ERB！\n")));
    QCOMPARE(engineErrors(sources), QString());
}

void TestErbBlocks::jsonRoundTripPreservesEditableData()
{
    auto project = Project::example();
    project.data["editorMetadata"] = QJsonObject{{"note", QStringLiteral("中文与 \"quotes\"\n")}};
    update(project, "nodes", "increment", {{"x", -12.5}, {"y", 123.75}});
    const auto restored = Project::fromJson(project.toJson());
    QCOMPARE(restored.data, project.data);
    QCOMPARE(restored.generate(), project.generate());
    // Dangling references are deliberately allowed while editing, but not at generation.
    update(project, "functions", "main", {{"entry", "not-created-yet"}});
    const auto incomplete = Project::fromJson(project.toJson());
    QCOMPARE(incomplete.data, project.data);
    QVERIFY(!rejection([&] { incomplete.generate(); }).isEmpty());
}

void TestErbBlocks::invalidJson_data()
{
    QTest::addColumn<QByteArray>("bytes");
    QTest::newRow("malformed") << QByteArray("{broken");
    QTest::newRow("array-root") << QByteArray("[]");
    QTest::newRow("null-root") << QByteArray("null");
    for (const auto &version : {QJsonValue(), QJsonValue(0), QJsonValue(2), QJsonValue("1")}) {
        auto project = minimal();
        project.data["version"] = version;
        QTest::newRow(qPrintable(QStringLiteral("version-%1").arg(QString::fromUtf8(QJsonDocument(project.data).toJson(QJsonDocument::Compact))))) << project.toJson();
    }
    for (const char *key : {"variables", "functions", "nodes"}) {
        auto project = minimal();
        project.data.remove(key);
        QTest::newRow(qPrintable(QStringLiteral("missing-%1").arg(key))) << project.toJson();
        project.data[key] = QJsonObject{};
        QTest::newRow(qPrintable(QStringLiteral("nonarray-%1").arg(key))) << project.toJson();
        project.data[key] = QJsonArray{17};
        QTest::newRow(qPrintable(QStringLiteral("nonobject-%1").arg(key))) << project.toJson();
        for (const auto &id : {QJsonValue(), QJsonValue(""), QJsonValue(42)}) {
            project.data[key] = QJsonArray{QJsonObject{{"id", id}}};
            QTest::newRow(qPrintable(QStringLiteral("invalid-id-%1-%2").arg(key).arg(id.type()))) << project.toJson();
        }
        project.data[key] = QJsonArray{QJsonObject{{"id", "duplicate"}}, QJsonObject{{"id", "duplicate"}}};
        QTest::newRow(qPrintable(QStringLiteral("duplicate-id-%1").arg(key))) << project.toJson();
    }
}

void TestErbBlocks::invalidJson()
{
    QFETCH(QByteArray, bytes);
    QVERIFY(!rejection([&] { Project::fromJson(bytes); }).isEmpty());
}

void TestErbBlocks::declarationsAndStringExpression()
{
    auto project = minimal();
    project.data["variables"] = QJsonArray{
        QJsonObject{{"id", "g"}, {"name", "EB_GLOBAL"}, {"scope", "global"}, {"type", "int"}},
        QJsonObject{{"id", "s"}, {"name", "EB_TEXT"}, {"scope", "global"}, {"type", "string"}},
        QJsonObject{{"id", "i"}, {"name", "EB_LOCAL"}, {"scope", "local"}, {"function", "main"}, {"type", "int"}, {"initial", "7"}},
        QJsonObject{{"id", "l"}, {"name", "EB_MESSAGE"}, {"scope", "local"}, {"function", "main"}, {"type", "string"}}};
    update(project, "nodes", "a", {{"kind", "set"}, {"variable", "l"}, {"value", "\"hello\" + \" world\""}});
    const auto sources = project.generate();
    const auto header = sources["library.erh"], body = sources["functions.erb"];
    QVERIFY(header.contains("#DIM EB_GLOBAL, 1 = 0\n"));
    QVERIFY(header.contains("#DIMS EB_TEXT, 1 = \"\"\n"));
    QVERIFY(!header.contains("EB_LOCAL"));
    QVERIFY(!header.contains("EB_MESSAGE"));
    QVERIFY(body.contains("@EB_MAIN\n#DIM DYNAMIC EB_LOCAL, 1 = 7\n#DIMS DYNAMIC EB_MESSAGE, 1 = \"\"\n"));
    QVERIFY(body.contains("EB_MESSAGE '= \"hello\" + \" world\"\nRETURN\n"));
    QVERIFY(!body.contains("#DIM EB_GLOBAL"));
    QCOMPARE(engineErrors(sources), QString());
}

void TestErbBlocks::renamedSymbolsKeepIdBindings()
{
    auto project = minimal();
    append(project, "variables", {{"id", "stable-variable-id"}, {"name", "EB_OLD_VARIABLE"}, {"type", "int"}, {"scope", "global"}});
    append(project, "functions", {{"id", "stable-function-id"}, {"name", "EB_OLD_FUNCTION"}});
    update(project, "nodes", "a", {{"kind", "set"}, {"variable", "stable-variable-id"}, {"value", "42"}, {"next", "b"}});
    append(project, "nodes", {{"id", "b"}, {"function", "main"}, {"kind", "call"}, {"target", "stable-function-id"}});
    const auto before = project.generate();
    QVERIFY(before["functions.erb"].contains("EB_OLD_VARIABLE = 42\n"));
    QVERIFY(before["functions.erb"].contains("CALL EB_OLD_FUNCTION\n"));
    update(project, "variables", "stable-variable-id", {{"name", "EB_NEW_VARIABLE"}});
    update(project, "functions", "stable-function-id", {{"name", "EB_NEW_FUNCTION"}});
    project = Project::fromJson(project.toJson());
    const auto sources = project.generate();
    QVERIFY(sources["library.erh"].contains("#DIM EB_NEW_VARIABLE"));
    QVERIFY(sources["functions.erb"].contains("EB_NEW_VARIABLE = 42\n"));
    QVERIFY(sources["functions.erb"].contains("CALL EB_NEW_FUNCTION\n"));
    QVERIFY(sources["functions.erb"].contains("@EB_NEW_FUNCTION\n"));
    QVERIFY(!sources["functions.erb"].contains("EB_OLD_"));
    QCOMPARE(engineErrors(sources), QString());
}

void TestErbBlocks::exampleCountRenameKeepsExpressionBinding()
{
    auto project = Project::example();
    update(project, "variables", "count", {{"name", "EB_RENAMED_COUNT"}});
    project = Project::fromJson(project.toJson());
    const auto sources = project.generate();
    QVERIFY(sources["library.erh"].contains("#DIM EB_RENAMED_COUNT, 1 = 0\n"));
    QVERIFY(sources["functions.erb"].contains("EB_RENAMED_COUNT = EB_RENAMED_COUNT + 1\n"));
    for (const auto &source : sources) {
        QVERIFY(!source.contains("EB_COUNT"));
        QVERIFY(!source.contains("{{count}}"));
    }
    QCOMPARE(engineErrors(sources), QString());
}

void TestErbBlocks::expressionBindingsFollowRenames()
{
    auto project = minimal();
    project.data["variables"] = QJsonArray{
        QJsonObject{{"id", "global-id"}, {"name", "EB_OLD_GLOBAL"}, {"scope", "global"}, {"type", "int"}, {"initial", "3"}},
        QJsonObject{{"id", "initialized-id"}, {"name", "EB_INITIALIZED"}, {"scope", "global"}, {"type", "int"}, {"initial", "{{global-id}} + 1"}},
        QJsonObject{{"id", "local-id"}, {"name", "EB_OLD_LOCAL"}, {"scope", "local"}, {"function", "main"}, {"type", "int"}, {"initial", "{{global-id}}"}},
        QJsonObject{{"id", "local-copy"}, {"name", "EB_LOCAL_COPY"}, {"scope", "local"}, {"function", "main"}, {"type", "int"}, {"initial", "{{local-id}} + {{global-id}}"}}};
    update(project, "nodes", "a", {{"kind", "set"}, {"variable", "local-id"}, {"value", "{{global-id}} + {{local-id}} + {{global-id}}"}, {"next", "b"}});
    append(project, "nodes", {{"id", "b"}, {"function", "main"}, {"kind", "if"}, {"condition", "{{local-id}} > {{global-id}}"}, {"yes", "c"}, {"no", "d"}});
    append(project, "nodes", {{"id", "c"}, {"function", "main"}, {"kind", "raw"}, {"text", "{{local-id}} = {{global-id}}\n{{global-id}} = {{local-id}}"}, {"next", "d"}});
    append(project, "nodes", {{"id", "d"}, {"function", "main"}, {"kind", "return"}, {"text", "{{local-id}} + {{global-id}}"}});
    update(project, "variables", "global-id", {{"name", "EB_NEW_GLOBAL"}});
    update(project, "variables", "local-id", {{"name", "EB_NEW_LOCAL"}});
    project = Project::fromJson(project.toJson());
    const auto sources = project.generate();
    const auto body = sources["functions.erb"];
    QVERIFY(sources["library.erh"].contains("#DIM EB_INITIALIZED, 1 = EB_NEW_GLOBAL + 1\n"));
    QVERIFY(body.contains("#DIM DYNAMIC EB_NEW_LOCAL, 1 = EB_NEW_GLOBAL\n"));
    QVERIFY(body.contains("#DIM DYNAMIC EB_LOCAL_COPY, 1 = EB_NEW_LOCAL + EB_NEW_GLOBAL\n"));
    QVERIFY(body.contains("EB_NEW_LOCAL = EB_NEW_GLOBAL + EB_NEW_LOCAL + EB_NEW_GLOBAL\n"));
    QVERIFY(body.contains("IF EB_NEW_LOCAL > EB_NEW_GLOBAL\n"));
    QVERIFY(body.contains("EB_NEW_LOCAL = EB_NEW_GLOBAL\nEB_NEW_GLOBAL = EB_NEW_LOCAL\n"));
    QVERIFY(body.contains("RETURN EB_NEW_LOCAL + EB_NEW_GLOBAL\n"));
    for (const auto &source : sources) {
        QVERIFY(!source.contains("EB_OLD_"));
        QVERIFY(!source.contains("{{"));
    }
    QCOMPARE(engineErrors(sources), QString());
}

void TestErbBlocks::invalidExpressionBindings_data()
{
    QTest::addColumn<QString>("location");
    QTest::addColumn<bool>("deleted");
    for (const char *location : {"set", "global-initial", "local-initial", "condition", "return", "raw"}) {
        QTest::newRow(qPrintable(QStringLiteral("%1-deleted").arg(location))) << QString::fromLatin1(location) << true;
        QTest::newRow(qPrintable(QStringLiteral("%1-invisible").arg(location))) << QString::fromLatin1(location) << false;
    }
}

void TestErbBlocks::invalidExpressionBindings()
{
    QFETCH(QString, location);
    QFETCH(bool, deleted);
    auto project = minimal();
    append(project, "functions", {{"id", "other"}, {"name", "EB_OTHER"}});
    append(project, "variables", {{"id", "target"}, {"name", "EB_TARGET"}, {"scope", "global"}, {"type", "int"}});
    append(project, "variables", {{"id", "reference-id"}, {"name", "EB_REFERENCE"}, {"scope", "local"}, {"function", "other"}, {"type", "int"}});
    if (deleted) {
        auto variables = project.data["variables"].toArray();
        variables.removeLast();
        project.data["variables"] = variables;
    }
    if (location == "set")
        update(project, "nodes", "a", {{"kind", "set"}, {"variable", "target"}, {"value", "{{reference-id}} + 1"}});
    else if (location == "global-initial")
        update(project, "variables", "target", {{"initial", "{{reference-id}}"}});
    else if (location == "local-initial")
        append(project, "variables", {{"id", "local"}, {"name", "EB_LOCAL"}, {"scope", "local"}, {"function", "main"}, {"type", "int"}, {"initial", "{{reference-id}}"}});
    else if (location == "condition")
        update(project, "nodes", "a", {{"kind", "if"}, {"condition", "{{reference-id}} > 0"}});
    else if (location == "return")
        update(project, "nodes", "a", {{"text", "{{reference-id}}"}});
    else if (location == "raw")
        update(project, "nodes", "a", {{"kind", "raw"}, {"text", "EB_TARGET = {{reference-id}}"}});
    const auto error = rejection([&] { project.generate(); });
    QVERIFY2(error.contains("reference-id"), qPrintable(error));
    QVERIFY2(error.contains(deleted ? QStringLiteral("表达式变量绑定不存在") : QStringLiteral("表达式不能绑定其他函数的局部变量")), qPrintable(error));
}

void TestErbBlocks::multilinePrintEmitsSeparateInstructions()
{
    auto project = minimal();
    update(project, "nodes", "a", {{"kind", "print"}, {"text", QStringLiteral("第一行\r\n\nlast line\n")}});
    const auto sources = project.generate();
    QCOMPARE(sources["functions.erb"], QStringLiteral(
        "@EB_MAIN\nGOTO EB_NODE_1\n$EB_NODE_1\n"
        "PRINTL 第一行\nPRINTL \nPRINTL last line\nPRINTL \nRETURN\n\n"));
    QCOMPARE(engineErrors(sources), QString());
}

void TestErbBlocks::invalidGraph_data()
{
    QTest::addColumn<QString>("problem");
    for (const char *problem : {"version", "entry-missing", "entry-cross-function", "node-owner", "next-missing", "next-cross-function", "yes-cross-function", "no-cross-function", "local-binding", "local-owner", "variable-binding", "call-binding", "shadowing", "duplicate-local", "duplicate-function", "if-next", "return-next", "print-yes"})
        QTest::newRow(problem) << QString::fromLatin1(problem);
}

void TestErbBlocks::invalidGraph()
{
    QFETCH(QString, problem);
    auto project = minimal();
    append(project, "functions", {{"id", "other"}, {"name", "EB_OTHER"}, {"entry", "z"}});
    append(project, "nodes", {{"id", "z"}, {"function", "other"}, {"kind", "return"}});
    append(project, "variables", {{"id", "local"}, {"name", "EB_LOCAL"}, {"type", "int"}, {"scope", "local"}, {"function", "other"}});
    if (problem == "version") project.data["version"] = 2;
    else if (problem.startsWith("entry-")) update(project, "functions", "main", {{"entry", problem.endsWith("missing") ? "missing" : "z"}});
    else if (problem == "node-owner") update(project, "nodes", "a", {{"function", "missing"}});
    else if (problem.startsWith("next-")) update(project, "nodes", "a", {{"kind", "print"}, {"next", problem.endsWith("missing") ? "missing" : "z"}});
    else if (problem.startsWith("yes-") || problem.startsWith("no-")) update(project, "nodes", "a", {{"kind", "if"}, {"condition", "1"}, {problem.startsWith("yes-") ? "yes" : "no", "z"}});
    else if (problem == "local-binding" || problem == "variable-binding") update(project, "nodes", "a", {{"kind", "set"}, {"variable", problem == "local-binding" ? "local" : "missing"}, {"value", "1"}});
    else if (problem == "local-owner") update(project, "variables", "local", {{"function", "missing"}});
    else if (problem == "call-binding") update(project, "nodes", "a", {{"kind", "call"}, {"target", "missing"}});
    else if (problem == "shadowing") append(project, "variables", {{"id", "global"}, {"name", "eb_local"}, {"type", "int"}, {"scope", "global"}});
    else if (problem == "duplicate-local") append(project, "variables", {{"id", "local2"}, {"name", "eb_local"}, {"type", "int"}, {"scope", "local"}, {"function", "other"}});
    else if (problem == "duplicate-function") update(project, "functions", "other", {{"name", "eb_main"}});
    else if (problem == "if-next") update(project, "nodes", "a", {{"kind", "if"}, {"condition", "1"}, {"next", "a"}});
    else if (problem == "return-next") update(project, "nodes", "a", {{"next", "a"}});
    else if (problem == "print-yes") update(project, "nodes", "a", {{"kind", "print"}, {"yes", "a"}});
    QVERIFY2(!rejection([&] { project.generate(); }).isEmpty(), qPrintable(problem));
}

void TestErbBlocks::branchesMergeAndCyclesUseGoto()
{
    auto project = minimal();
    update(project, "nodes", "a", {{"kind", "if"}, {"condition", "1"}, {"yes", "b"}, {"no", "c"}});
    append(project, "nodes", {{"id", "b"}, {"function", "main"}, {"kind", "print"}, {"text", "left"}, {"next", "d"}});
    append(project, "nodes", {{"id", "c"}, {"function", "main"}, {"kind", "print"}, {"text", "right"}, {"next", "d"}});
    append(project, "nodes", {{"id", "d"}, {"function", "main"}, {"kind", "print"}, {"text", "merged"}, {"next", "a"}});
    const auto sources = project.generate();
    // IDs a/b/c/d define the deterministic label order; both arms share d.
    QCOMPARE(sources["functions.erb"], QStringLiteral(
        "@EB_MAIN\nGOTO EB_NODE_1\n"
        "$EB_NODE_1\nIF 1\nGOTO EB_NODE_2\nELSE\nGOTO EB_NODE_3\nENDIF\n"
        "$EB_NODE_2\nPRINTL left\nGOTO EB_NODE_4\n"
        "$EB_NODE_3\nPRINTL right\nGOTO EB_NODE_4\n"
        "$EB_NODE_4\nPRINTL merged\nGOTO EB_NODE_1\n\n"));
    QCOMPARE(engineErrors(sources), QString());
    update(project, "nodes", "d", {{"next", "d"}});
    QVERIFY(project.generate()["functions.erb"].contains("PRINTL merged\nGOTO EB_NODE_4\n"));
}

void TestErbBlocks::disconnectedNodesCannotFallThrough()
{
    auto project = minimal();
    update(project, "nodes", "a", {{"kind", "print"}, {"text", "entry"}});
    append(project, "nodes", {{"id", "b"}, {"function", "main"}, {"kind", "print"}, {"text", "disconnected"}});
    QCOMPARE(project.generate()["functions.erb"], QStringLiteral(
        "@EB_MAIN\nGOTO EB_NODE_1\n$EB_NODE_1\nPRINTL entry\nRETURN\n"
        "$EB_NODE_2\nPRINTL disconnected\nRETURN\n\n"));
    update(project, "functions", "main", {{"entry", ""}});
    QVERIFY(project.generate()["functions.erb"].startsWith("@EB_MAIN\nRETURN\n$EB_NODE_1\n"));
    update(project, "functions", "main", {{"entry", "b"}});
    QVERIFY(project.generate()["functions.erb"].startsWith("@EB_MAIN\nGOTO EB_NODE_2\n"));
}

void TestErbBlocks::engineSemanticErrorsAreRejected()
{
    auto project = minimal();
    update(project, "nodes", "a", {{"kind", "raw"}, {"text", "PRINTS EB_MISSING_FUNCTION()"}});
    // Valid ERB syntax, but an unresolved string function must fail semantic validation.
    const auto error = rejection([&] { project.generate(); });
    QVERIFY(!error.isEmpty());
    QVERIFY2(error.contains("functions.erb:"), qPrintable(error));
    QVERIFY2(error.contains("EB_MISSING_FUNCTION"), qPrintable(error));
}

QTEST_APPLESS_MAIN(TestErbBlocks)
#include "test_erbblocks.moc"
