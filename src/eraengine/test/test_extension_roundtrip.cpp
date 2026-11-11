#include <QCoreApplication>
#include <QDir>
#include "eraengine.h"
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
        "+schema", "@id=T_x0020__x0026__x0020__x0022_界", "@CaseSensitive=false",
        "+element", "@name=T_x0020__x0026__x0020__x0022_界",
        "+complexType", "+sequence", "+element", "@name=id", "@type=xs:long", "@minOccurs=1", "-element",
        "+element", "@name=name", "@type=xs:string", "@minOccurs=0", "-element",
        "+element", "@name=odd_x0020__x0026__x0022_名", "@type=xs:string", "@minOccurs=1", "@default=D&<>\"界", "-element",
        "+element", "@name=count", "@type=xs:int", "@minOccurs=0", "@default=42", "-element",
        "-sequence", "-complexType", "-element", "-schema"};
    const QString rowTag = "T_x0020__x0026__x0020__x0022_界";
    const QString oddTag = "odd_x0020__x0026__x0022_名";
    const QStringList expectedRows{
        "+DocumentElement", "+" + rowTag, "+id", "=7", "-id", "+name", "=A&B<界>\"", "-name",
        "+" + oddTag, "=D&<>\"界", "-" + oddTag, "+count", "=3", "-count", "-" + rowTag,
        "+" + rowTag, "+id", "=2", "-id", "+name", "-name", "-" + rowTag,
        "+" + rowTag, "+id", "=9", "-id", "-" + rowTag,
        "+" + rowTag, "+id", "=11", "-id", "-" + rowTag, "-DocumentElement"};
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
            std::fprintf(stderr, "%s process: payload, live objects and save assertions passed\n", qPrintable(mode));
        }
        return 0;
    }
    if (args.size() != 3 || (args[1] != "write" && args[1] != "read")) return 20;
    // Compile every command/query during the real public game load. expressionAst
    // is a load-time API and intentionally rejects new source after finalization.
    const QStringList commands{"RESULT = MAP_SET(\"M\", \"a\", \"changed\")",
        "SAVEDATA 0, \"extensions\"", "SAVEGLOBAL", "LOADGLOBAL"};
    QStringList queries;
    for (bool global : {false, true}) {
        const QString m = global ? "G" : "M", x = global ? "GX" : "X", t = global ? "GT" : "T";
        queries << QString("MAP_GET(\"%1\", \"a\")").arg(m)
            << QString("XML_TOSTR(\"%1\")").arg(x)
            << QString("DT_COLUMN_LENGTH(\"%1\")").arg(t)
            << QString("DT_ROW_LENGTH(\"%1\")").arg(t)
            << QString("DT_CELL_GET(\"%1\", 0, \"id\")").arg(t)
            << QString("DT_CELL_GET(\"%1\", 1, \"id\")").arg(t)
            << QString("DT_CELL_GETS(\"%1\", 0, \"name\")").arg(t)
            << QString("DT_CELL_GETS(\"%1\", 1, \"name\")").arg(t)
            << QString("DT_CELL_GETS(\"%1\", 2, \"name\")").arg(t)
            << QString("DT_CELL_GETS(\"%1\", 0, \"odd &\\\"名\")").arg(t)
            << QString("DT_SELECT(\"%1\", \"name IS NULL\")").arg(t)
            << QString("DT_SELECT(\"%1\", \"name = 'A&B<界>\\\"'\")").arg(t);
    }
    queries << "MAP_EXIST(\"UNLISTED\")" << "XML_EXIST(\"UNLISTED_XML\")" << "DT_EXIST(\"UNLISTED_DT\")";
    const auto put = [&](const QString& path, const QByteArray& bytes) {
        QFile file(args[2] + "/" + path);
        return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
    };
    if (args[1] == "write") {
        if (!QDir(args[2]).mkpath("CSV/sub/deep") || !QDir(args[2]).mkpath("ERB")
            || !put("ERB/main.ERB", (QStringList{"@SYSTEM_TITLE", "QUIT", "@ROUNDTRIP_PROBE"}
                + commands + [&] {
                    QStringList lines;
                    for (const auto& query : queries) {
                        const bool str = query.startsWith("MAP_GET") || query.startsWith("XML_TOSTR") || query.startsWith("DT_CELL_GETS");
                        lines << (str ? "RESULTS '= " : "RESULT = ") + query;
                    }
                    return lines;
                }() + QStringList{"RETURN"}).join('\n').toUtf8())
            || !put("emuera.config", QStringLiteral("大文字小文字の違いを無視する:YES\nSystemSaveInBinary:YES\nサブディレクトリを検索する:NO\n").toUtf8())
            || !put("CSV/VariableSize.csv", "SAVE_MAPS,WRONG_SOURCE\n")
            || !put("CSV/NotVarExt.csv", "SAVE_MAPS,WRONG_FILE\n")
            || !put("CSV/VarExt.csv", "; lists from the real game load path\nsave_maps,M,missing,m,M\nSAVE_XMLS,X\nSAVE_DTS,T\n")
            || !put("CSV/sub/VarExtOther.csv", "GLOBAL_MAPS,G,G\nglobal_xmls,GX\nGLOBAL_DTS,GT\nSAVE_MAPS,M,tail\n")
            || !put("CSV/sub/deep/VarExtMore.csv", "SAVE_MAPS,last,tail\n")) return 21;
    }
    EraEngine game;
    game.setGameDirectory(args[2]);
    if (game.hasError()) { std::fprintf(stderr, "public game load failed: %s\n", qPrintable(args[2])); return 22; }
    VariableStorage& storage = *game.getVariableStorage();
    const auto& config = storage.variableConfig();
    if (config.extensionKeys(false, "MAPS") != QStringList{"M", "missing", "m", "tail", "last"}
        || config.extensionKeys(false, "XMLS") != QStringList{"X"}
        || config.extensionKeys(false, "DTS") != QStringList{"T"}
        || config.extensionKeys(true, "MAPS") != QStringList{"G"}
        || config.extensionKeys(true, "XMLS") != QStringList{"GX"}
        || config.extensionKeys(true, "DTS") != QStringList{"GT"}) return 23;
    ExecutionEngine& engine = *game.getExecutionEngine();
    ExpressionEvaluator& evaluator = *game.getExpressionEvaluator();
    EraParseTable& table = *game.getParseTable();
    const auto* probe = table.userFunction("ROUNDTRIP_PROBE");
    if (!probe) { std::fprintf(stderr, "public load did not compile ROUNDTRIP_PROBE\n"); return 27; }
    const auto loadedLine = [&](const QString& text) -> const LogicalLine* {
        for (int i = 0; const auto* line = table.lineAt(probe->script, i); ++i)
            if (line->raw.trimmed() == text) return line;
        return nullptr;
    };
    QStringList errors;
    QObject::connect(&engine, &ExecutionEngine::errorOccurred, [&](const QString& error) { errors << error; });
    // SAVEDATA/SAVEGLOBAL preserve RESULT; MAP_SET and LOADGLOBAL return 1.
    const auto run = [&](const QString& text, qint64 expectedResult = -999) {
        errors.clear();
        storage.setSystemVariable("RESULT", 0, -999);
        const auto* line = loadedLine(text);
        if (!line || line->isError || !line->argument.typeOk) {
            std::fprintf(stderr, "command=%s load error=%s RESULT=%lld\n", qPrintable(text),
                line ? qPrintable(line->errMes() + line->argument.typeError) : "missing line",
                static_cast<long long>(storage.getSystemVariable("RESULT", 0)));
            return false;
        }
        engine.executeLogicalLine(*line);
        const bool ok = errors.isEmpty() && storage.getSystemVariable("RESULT", 0) == expectedResult;
        if (!ok) std::fprintf(stderr, "command=%s errors=[%s] RESULT=%lld expected=%lld\n",
            qPrintable(text), qPrintable(errors.join(" | ")),
            static_cast<long long>(storage.getSystemVariable("RESULT", 0)),
            static_cast<long long>(expectedResult));
        return ok;
    };
    if (args.at(1) == "write") {
        // Simulate objects loaded from an old EM save; then mutate through commands.
        EraBinaryData::Extension m; m.tag = 0x20; m.key = "M"; m.pairs = {{"z", "界"}, {"a", "2"}};
        auto g = m; g.key = "G";
        EraBinaryData::Extension x; x.tag = 0x21; x.key = "X"; x.strings = {"<root><b k=\"v\">界</b><a /></root>"};
        EraBinaryData::Extension t; t.tag = 0x22; t.key = "T";
        t.strings = {
            "<xs:schema id=\"T_x0020__x0026__x0020__x0022_界\" xmlns:xs=\"http://www.w3.org/2001/XMLSchema\" xmlns:msdata=\"urn:schemas-microsoft-com:xml-msdata\" msdata:CaseSensitive=\"false\"><xs:element name=\"T_x0020__x0026__x0020__x0022_界\"><xs:complexType><xs:sequence><xs:element name=\"id\" type=\"xs:long\" minOccurs=\"1\"/><xs:element name=\"name\" type=\"xs:string\" minOccurs=\"0\"/><xs:element name=\"odd_x0020__x0026__x0022_名\" type=\"xs:string\" minOccurs=\"1\" default=\"D&amp;&lt;&gt;&quot;界\"/><xs:element name=\"count\" type=\"xs:int\" minOccurs=\"0\" default=\"42\"/></xs:sequence></xs:complexType></xs:element></xs:schema>",
            "<DocumentElement xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\"><T_x0020__x0026__x0020__x0022_界><id>7</id><name>A&amp;B&lt;界&gt;&quot;</name><odd_x0020__x0026__x0022_名>D&amp;&lt;&gt;&quot;界</odd_x0020__x0026__x0022_名><count>3</count></T_x0020__x0026__x0020__x0022_界><T_x0020__x0026__x0020__x0022_界><id>2</id><name/></T_x0020__x0026__x0020__x0022_界><T_x0020__x0026__x0020__x0022_界><id>9</id></T_x0020__x0026__x0020__x0022_界><T_x0020__x0026__x0020__x0022_界><id>11</id><name xsi:nil=\"true\"/></T_x0020__x0026__x0020__x0022_界></DocumentElement>"};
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
        const bool str = expr.startsWith("MAP_GET") || expr.startsWith("XML_TOSTR") || expr.startsWith("DT_CELL_GETS");
        const auto* line = loadedLine((str ? "RESULTS '= " : "RESULT = ") + expr);
        const auto ast = line && line->arguments.size() > 1 ? line->arguments[1].ast : QSharedPointer<ExpressionNode>();
        const QVariant actual = ast ? evaluator.evaluate(*ast, &storage, nullptr) : QVariant();
        if (!errors.isEmpty() || !actual.isValid() || actual != expected) {
            std::fprintf(stderr, "query=%s actual=%s (%s) expected=%s (%s) errors=[%s]\n",
                qPrintable(expr), qPrintable(actual.toString()), actual.typeName() ? actual.typeName() : "invalid",
                qPrintable(expected.toString()), expected.typeName(), qPrintable(errors.join(" | ")));
            return false;
        }
        return true;
    };
    for (bool global : {false, true}) {
        const QString m = global ? "G" : "M", x = global ? "GX" : "X", t = global ? "GT" : "T";
        if (!valueIs(QString("MAP_GET(\"%1\", \"a\")").arg(m), global ? "2" : "changed")
            || !valueIs(QString("XML_TOSTR(\"%1\")").arg(x), "<root><b k=\"v\">界</b><a /></root>")
            || !valueIs(QString("DT_COLUMN_LENGTH(\"%1\")").arg(t), qint64(4))
            || !valueIs(QString("DT_ROW_LENGTH(\"%1\")").arg(t), qint64(4))
            || !valueIs(QString("DT_CELL_GET(\"%1\", 0, \"id\")").arg(t), qint64(7))
            || !valueIs(QString("DT_CELL_GET(\"%1\", 1, \"id\")").arg(t), qint64(2))
            || !valueIs(QString("DT_CELL_GETS(\"%1\", 0, \"name\")").arg(t), "A&B<界>\"")
            || !valueIs(QString("DT_CELL_GETS(\"%1\", 1, \"name\")").arg(t), "")
            || !valueIs(QString("DT_CELL_GETS(\"%1\", 2, \"name\")").arg(t), "")
            || !valueIs(QString("DT_CELL_GETS(\"%1\", 0, \"odd &\\\"名\")").arg(t), "D&<>\"界")
            || !valueIs(QString("DT_SELECT(\"%1\", \"name IS NULL\")").arg(t), qint64(2))
            || !valueIs(QString("DT_SELECT(\"%1\", \"name = 'A&B<界>\\\"'\")").arg(t), qint64(1))) return 7;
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
    if (!put("emuera.config", QStringLiteral("大文字小文字の違いを無視する:NO\nSystemSaveInBinary:YES\n").toUtf8())) return 24;
    game.reload();
    if (game.hasError() || storage.variableConfig().extensionKeys(false, "MAPS") != QStringList{"M", "tail", "last"}
        || !storage.variableConfig().extensionKeys(true, "XMLS").isEmpty()) return 25;
    // Restore the default for the next independent process.
    if (!put("emuera.config", QStringLiteral("大文字小文字の違いを無視する:YES\nSystemSaveInBinary:YES\n").toUtf8())) return 26;
    return 0;
}
