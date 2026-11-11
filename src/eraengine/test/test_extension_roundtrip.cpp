#include <QCoreApplication>
#include <QProcess>
#include <QTemporaryDir>
#include <QFile>
#include <QDebug>
#include <QXmlStreamReader>
#include <cstdio>
#include "execution_engine.h"
#include "extension_save_adapter.h"
#include "expression_evaluator.h"
#include "era_parse_table.h"
#include "ast_builder.h"

// Independent XML event expectations ignore formatting, but retain node/attribute
// order, structure, types and values. Never derive the oracle from captured data.
static QStringList xmlEvents(const QString& xml) {
    QXmlStreamReader reader(xml);
    QStringList events;
    while (!reader.atEnd()) {
        reader.readNext();
        if (reader.isStartElement()) {
            events << "+" + reader.name().toString();
            for (const auto& attr : reader.attributes())
                events << "@" + attr.name().toString() + "=" + attr.value().toString();
        } else if (reader.isEndElement()) {
            events << "-" + reader.name().toString();
        } else if (reader.isCharacters() && !reader.isWhitespace()) {
            events << "=" + reader.text().toString();
        }
    }
    return reader.hasError() ? QStringList{"INVALID XML", reader.errorString()} : events;
}

static bool expectedExtensions(const QList<EraBinaryData::Extension>& entries, bool global) {
    const QString map = global ? "G" : "M", xml = global ? "GX" : "X", table = global ? "GT" : "T";
    if (entries.size() != 3 || entries[0].tag != 0x20 || entries[0].key != map
        || entries[1].tag != 0x21 || entries[1].key != xml
        || entries[2].tag != 0x22 || entries[2].key != table
        || entries[0].pairs != QList<QPair<QString, QString>>{{"z", "界"}, {"a", global ? "2" : "changed"}}
        || entries[1].strings.size() != 1 || entries[2].strings.size() != 2) return false;
    const QStringList expectedXml{"+root", "+b", "@k=v", "=界", "-b", "+a", "-a", "-root"};
    const QStringList expectedSchema{
        "+schema", "@id=" + table, "+element", "@name=" + table,
        "+complexType", "+sequence", "+element", "@name=id", "@type=xs:long", "@minOccurs=1", "-element",
        "+element", "@name=name", "@type=xs:string", "-element", "-sequence", "-complexType", "-element", "-schema"};
    const QStringList expectedRows{
        "+DocumentElement", "+" + table, "+id", "=7", "-id", "+name", "=界", "-name", "-" + table,
        "+" + table, "+id", "=2", "-id", "+name", "=second", "-name", "-" + table, "-DocumentElement"};
    return xmlEvents(entries[1].strings[0]) == expectedXml
        && xmlEvents(entries[2].strings[0]) == expectedSchema
        && xmlEvents(entries[2].strings[1]) == expectedRows;
}

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    const QStringList args = app.arguments();
    if (args.size() == 1) {
        QTemporaryDir dir;
        for (const QString& mode : {QString("write"), QString("read")}) {
            QProcess child;
            child.start(app.applicationFilePath(), {mode, dir.path()});
            if (!child.waitForFinished(30000) || child.exitStatus() != QProcess::NormalExit || child.exitCode()) {
                child.kill(); child.waitForFinished();
                dir.setAutoRemove(false);
                const QByteArray diagnostics = child.readAllStandardError();
                std::fprintf(stderr, "extension roundtrip mode=%s exit=%d status=%d error=%s artifacts=%s\n%s\n",
                             qPrintable(mode), child.exitCode(), int(child.exitStatus()),
                             qPrintable(child.errorString()), qPrintable(dir.path()), diagnostics.constData());
                return 1;
            }
            qInfo().noquote() << mode << "process: payload, live objects and save assertions passed";
        }
        return 0;
    }
    if (args.size() != 3 || (args[1] != "write" && args[1] != "read")) return 20;
    VariableStorage storage; storage.initialize(10, 10);
    storage.loadVariableSizesFromText("SAVE_MAPS,M\nSAVE_XMLS,X\nSAVE_DTS,T\nGLOBAL_MAPS,G\nGLOBAL_XMLS,GX\nGLOBAL_DTS,GT\n", "roundtrip");
    ExecutionEngine engine(&storage);
    ExpressionEvaluator evaluator; ProcessState state; EraParseTable table(&state);
    table.setVariableStorage(&storage); table.setExpressionEvaluator(&evaluator);
    engine.setParseTable(&table); engine.setExpressionEvaluator(&evaluator);
    // Match EraEngine's production expression and runtime-error wiring.
    evaluator.setExtensionFunctionInvoker(
        [&](const QString& name, const QList<QVariant>& values,
            const QList<const ExpressionNode*>& nodes, QVariant& out) {
            return engine.extensionDispatcher().runExpression(name, values, nodes, out);
        });
    engine.extensionContext().runtimeError = [&](const QString& message) { engine.reportRuntimeError(message); };
    QStringList errors;
    QObject::connect(&engine, &ExecutionEngine::errorOccurred, [&](const QString& error) { errors << error; });
    engine.setGameDataDir(args.at(2));
    // SAVEDATA/SAVEGLOBAL preserve RESULT; MAP_SET and LOADGLOBAL return 1.
    const auto run = [&](const QString& text, qint64 expectedResult = -999) {
        errors.clear();
        storage.setSystemVariable("RESULT", 0, -999);
        engine.executeLogicalLine(AstBuilder::build(text, ScriptPosition("roundtrip.ERB", 1, 1),
            [&](const QString& expr) { return table.expressionAst(expr); }));
        const bool ok = errors.isEmpty() && storage.getSystemVariable("RESULT", 0) == expectedResult;
        if (!ok) qCritical() << text << "errors:" << errors << "RESULT:" << storage.getSystemVariable("RESULT", 0);
        return ok;
    };
    if (args.at(1) == "write") {
        // Simulate objects loaded from an old EM save; then mutate through commands.
        EraBinaryData::Extension m; m.tag = 0x20; m.key = "M"; m.pairs = {{"z", "界"}, {"a", "2"}};
        auto g = m; g.key = "G";
        EraBinaryData::Extension x; x.tag = 0x21; x.key = "X"; x.strings = {"<root><b k=\"v\">界</b><a /></root>"};
        EraBinaryData::Extension t; t.tag = 0x22; t.key = "T";
        t.strings = {"<xs:schema id=\"T\" xmlns:xs=\"http://www.w3.org/2001/XMLSchema\"><xs:element name=\"T\"><xs:complexType><xs:sequence><xs:element name=\"id\" type=\"xs:long\"/><xs:element name=\"name\" type=\"xs:string\"/></xs:sequence></xs:complexType></xs:element></xs:schema>",
                     "<DocumentElement><T><id>7</id><name>界</name></T><T><id>2</id><name>second</name></T></DocumentElement>"};
        auto gx = x; gx.key = "GX";
        auto gt = t; gt.key = "GT";
        auto unlisted = m; unlisted.key = "UNLISTED";
        auto ux = x; ux.key = "UNLISTED_XML";
        auto ut = t; ut.key = "UNLISTED_DT";
        if (!ExtensionSaveAdapter::restore({m, g, x, gx, t, gt, unlisted, ux, ut})) return 2;
        if (!run("RESULT = MAP_SET(\"M\", \"a\", \"changed\")", 1)
            || !run("SAVEDATA 0, \"extensions\"") || !run("SAVEGLOBAL")) return 3;
    } else {
        if (!engine.loadSaveSnapshot(0) || !errors.isEmpty()) return 4;
        if (!run("LOADGLOBAL", 1)) return 5;
    }
    const auto checkFiles = [&] {
        for (bool global : {false, true}) {
            QFile file(args.at(2) + (global ? "/sav/global.sav" : "/sav/save00.sav"));
            EraBinaryData::Document doc;
            if (!file.open(QIODevice::ReadOnly) || !EraBinaryData::decode(file.readAll(), doc)
                || !expectedExtensions(doc.extensions, global)) {
                std::fprintf(stderr, "unexpected wire values/structure/order: %s extensions=%lld\n",
                             qPrintable(file.fileName()), static_cast<long long>(doc.extensions.size()));
                return false;
            }
        }
        return true;
    };
    // Inspect actual files in both processes, including the first serialization.
    if (!checkFiles()) return 6;
    // Query restored objects through the same evaluator used by ERB commands.
    const auto valueIs = [&](const QString& expr, const QVariant& expected) {
        const auto ast = table.expressionAst(expr);
        const QVariant actual = ast ? evaluator.evaluate(*ast, &storage, nullptr) : QVariant();
        if (!errors.isEmpty() || !actual.isValid() || actual != expected) {
            qCritical() << expr << "actual:" << actual << "expected:" << expected << errors;
            return false;
        }
        return true;
    };
    for (bool global : {false, true}) {
        const QString m = global ? "G" : "M", x = global ? "GX" : "X", t = global ? "GT" : "T";
        if (!valueIs(QString("MAP_GET(\"%1\", \"a\")").arg(m), global ? "2" : "changed")
            || !valueIs(QString("XML_TOSTR(\"%1\")").arg(x), "<root><b k=\"v\">界</b><a /></root>")
            || !valueIs(QString("DT_COLUMN_LENGTH(\"%1\")").arg(t), qint64(2))
            || !valueIs(QString("DT_ROW_LENGTH(\"%1\")").arg(t), qint64(2))
            || !valueIs(QString("DT_CELL_GET(\"%1\", 0, \"id\")").arg(t), qint64(7))
            || !valueIs(QString("DT_CELL_GET(\"%1\", 1, \"id\")").arg(t), qint64(2))
            || !valueIs(QString("DT_CELL_GETS(\"%1\", 0, \"name\")").arg(t), "界")
            || !valueIs(QString("DT_CELL_GETS(\"%1\", 1, \"name\")").arg(t), "second")) return 7;
    }
    const qint64 unlistedExists = args[1] == "write" ? 1 : 0;
    if (!valueIs("MAP_EXIST(\"UNLISTED\")", unlistedExists)
        || !valueIs("XML_EXIST(\"UNLISTED_XML\")", unlistedExists)
        || !valueIs("DT_EXIST(\"UNLISTED_DT\")", unlistedExists)) return 8;
    if (args.at(1) == "read") {
        QFile before(args.at(2) + "/sav/save00.sav"), globalBefore(args.at(2) + "/sav/global.sav");
        if (!before.open(QIODevice::ReadOnly) || !globalBefore.open(QIODevice::ReadOnly)) return 10;
        const QByteArray expected = before.readAll(), globalExpected = globalBefore.readAll();
        before.close(); globalBefore.close();
        if (!run("SAVEDATA 0, \"extensions\"") || !run("SAVEGLOBAL") || !checkFiles()) return 11;
        QFile after(args.at(2) + "/sav/save00.sav"), globalAfter(args.at(2) + "/sav/global.sav");
        if (!after.open(QIODevice::ReadOnly) || !globalAfter.open(QIODevice::ReadOnly)) return 12;
        EraBinaryData::Document saved, restored;
        if (!EraBinaryData::decode(expected, saved) || !EraBinaryData::decode(after.readAll(), restored)) return 13;
        // LASTLOAD metadata may change; extension structure and order must not.
        saved.variables.clear(); saved.characters.clear();
        restored.variables.clear(); restored.characters.clear();
        QByteArray a, b;
        if (!EraBinaryData::encode(saved, a) || !EraBinaryData::encode(restored, b) || a != b
            || globalExpected != globalAfter.readAll()) return 14;
    }
    return 0;
}
