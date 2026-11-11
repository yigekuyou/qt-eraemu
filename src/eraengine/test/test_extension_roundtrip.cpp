#include <QCoreApplication>
#include <QProcess>
#include <QTemporaryDir>
#include <QFile>
#include <QDebug>
#include <cstdio>
#include "execution_engine.h"
#include "extension_save_adapter.h"
#include "expression_evaluator.h"
#include "era_parse_table.h"
#include "ast_builder.h"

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
        }
        return 0;
    }
    VariableStorage storage; storage.initialize(10, 10);
    storage.loadVariableSizesFromText("SAVE_MAPS,M\nSAVE_XMLS,X\nSAVE_DTS,T\nGLOBAL_MAPS,G\nGLOBAL_XMLS,GX\nGLOBAL_DTS,GT\n", "roundtrip");
    ExecutionEngine engine(&storage);
    ExpressionEvaluator evaluator; ProcessState state; EraParseTable table(&state);
    table.setVariableStorage(&storage); table.setExpressionEvaluator(&evaluator);
    engine.setParseTable(&table); engine.setExpressionEvaluator(&evaluator);
    engine.setGameDataDir(args.at(2));
    const auto run = [&](const QString& text) {
        engine.executeLogicalLine(AstBuilder::build(text, ScriptPosition("roundtrip.ERB", 1, 1),
            [&](const QString& expr) { return table.expressionAst(expr); }));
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
        if (!ExtensionSaveAdapter::restore({m, g, x, gx, t, gt, unlisted})) return 2;
        run("RESULT = MAP_SET(\"M\", \"a\", \"changed\")");
        run("SAVEDATA 0, \"extensions\"");
        run("SAVEGLOBAL");
    } else {
        if (!engine.loadSaveSnapshot(0)) return 4;
        run("LOADGLOBAL");
        if (storage.getSystemVariable("RESULT", 0) != 1) return 5;
    }
    // Inspect actual files in both processes; a capture-only assertion cannot pass.
    for (const auto& spec : {qMakePair(QString("save00.sav"), 3), qMakePair(QString("global.sav"), 3)}) {
        QFile file(args.at(2) + "/sav/" + spec.first);
        EraBinaryData::Document doc;
        if (!file.open(QIODevice::ReadOnly) || !EraBinaryData::decode(file.readAll(), doc)
            || doc.extensions.size() != spec.second) { qCritical() << "missing extension wire payload" << spec.first; return 6; }
        if (spec.first == "save00.sav" && (doc.extensions[0].key != "M" || doc.extensions[1].key != "X" || doc.extensions[2].key != "T"
            || doc.extensions[0].pairs != QList<QPair<QString,QString>>{{"z","界"},{"a","changed"}})) return 7;
        if (spec.first == "global.sav" && (doc.extensions[0].key != "G"
            || doc.extensions[1].key != "GX" || doc.extensions[2].key != "GT")) return 12;
    }
    if (args.at(1) == "read") {
        // Re-save from the newly restored process, then require identical serialized objects.
        QFile before(args.at(2) + "/sav/save00.sav"); if (!before.open(QIODevice::ReadOnly)) return 10;
        const QByteArray expected = before.readAll(); before.close();
        if (!engine.writeSaveSnapshot(0, "extensions")) return 8;
        QFile after(args.at(2) + "/sav/save00.sav"); if (!after.open(QIODevice::ReadOnly)) return 11;
        EraBinaryData::Document saved, restored;
        if (!EraBinaryData::decode(expected, saved) || !EraBinaryData::decode(after.readAll(), restored)) return 9;
        // Compare extension-only documents: LASTLOAD metadata may legitimately change.
        saved.variables.clear(); saved.characters.clear();
        restored.variables.clear(); restored.characters.clear();
        QByteArray a, b;
        if (!EraBinaryData::encode(saved, a) || !EraBinaryData::encode(restored, b) || a != b) {
            qCritical() << "restored structure/order changed"; return 9;
        }
        QFile globalBefore(args.at(2) + "/sav/global.sav");
        if (!globalBefore.open(QIODevice::ReadOnly)) return 13;
        const QByteArray globalExpected = globalBefore.readAll(); globalBefore.close();
        run("SAVEGLOBAL");
        QFile globalAfter(args.at(2) + "/sav/global.sav");
        if (!globalAfter.open(QIODevice::ReadOnly)) return 14;
        if (globalExpected != globalAfter.readAll()) return 15;
    }
    return 0;
}
