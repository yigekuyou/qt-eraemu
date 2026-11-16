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

// Full ordinary saves visit every configured element. Keep these extension
// fixtures small while retaining the system variables' 2D and 3D shapes.
static const QByteArray compactVariableSizes =
    "DITEMTYPE,2,3\nTA,2,3,4\nTB,2,3,4\n"
    "DA,2,3\nDB,2,3\nDC,2,3\nDD,2,3\nDE,2,3\n";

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

// AUDIT #6: two public game loads and real save loading must have separate owners.
static bool extensionObjectsBelongToGameInstance() {
    QTemporaryDir firstDir, secondDir;
    bool passed = true;
    const auto check = [&](bool ok, const QString& message) {
        if (!ok) {
            std::fprintf(stderr, "[FAIL] extensionObjectsBelongToGameInstance: %s\n", qPrintable(message));
            passed = false;
        }
    };
    const auto payload = [](const QString& value) {
        EraBinaryData::Document doc;
        doc.type = EraBinaryData::FileType::Normal;
        EraBinaryData::Extension map;
        map.tag = 0x20; map.key = "AUDIT_M"; map.pairs = {{"K", value}};
        EraBinaryData::Extension xml;
        xml.tag = 0x21; xml.key = "AUDIT_X";
        xml.strings = {"<root>" + value + "</root>"};
        EraBinaryData::Extension table;
        table.tag = 0x22; table.key = "AUDIT_T";
        table.strings = {
            "<xs:schema id=\"AUDIT_T\" xmlns:msdata=\"urn:schemas-microsoft-com:xml-msdata\" msdata:CaseSensitive=\"false\" xmlns:xs=\"http://www.w3.org/2001/XMLSchema\"><xs:element name=\"AUDIT_T\"><xs:complexType><xs:sequence><xs:element name=\"id\" type=\"xs:long\" minOccurs=\"1\"/><xs:element name=\"value\" type=\"xs:string\" minOccurs=\"0\"/></xs:sequence></xs:complexType></xs:element></xs:schema>",
            "<DocumentElement><AUDIT_T><id>1</id><value>" + value + "</value></AUDIT_T></DocumentElement>"};
        doc.extensions = {map, xml, table};
        return doc;
    };
    const auto prepare = [&](const QString& path, const QString& value) {
        const auto put = [&](const QString& name, const QByteArray& bytes) {
            QFile file(path + "/" + name);
            return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
        };
        QByteArray saved, empty;
        EraBinaryData::Document overlay;
        overlay.type = EraBinaryData::FileType::Normal;
        return QDir(path).mkpath("ERB") && QDir(path).mkpath("CSV") && QDir(path).mkpath("sav")
            && put("ERB/main.ERB", "@SYSTEM_TITLE\nQUIT\n")
            && put("CSV/VariableSize.csv", compactVariableSizes)
            && put("CSV/VarExt.csv", "SAVE_MAPS,AUDIT_M\nSAVE_XMLS,AUDIT_X\nSAVE_DTS,AUDIT_T\n")
            && EraBinaryData::encode(payload(value), saved) && EraBinaryData::encode(overlay, empty)
            && put("sav/save00.sav", saved) && put("sav/save01.sav", empty);
    };
    if (!firstDir.isValid() || !secondDir.isValid()
        || !prepare(firstDir.path(), "first-game") || !prepare(secondDir.path(), "second-game")) {
        check(false, "fixture files written through the binary save format");
        return false;
    }
    EraEngine first;
    first.setGameDirectory(firstDir.path());
    check(!first.hasError(), "first public game load succeeds");
    check(first.getExecutionEngine()->loadSaveSnapshot(0), "first public restore succeeds");
    EraEngine second;
    second.setGameDirectory(secondDir.path());
    check(!second.hasError(), "second public game load succeeds");
    const auto capture = [](EraEngine& game) {
        return game.getVariableStorage()->captureBinarySave(EraBinaryData::FileType::Normal).extensions;
    };
    const auto hasPayload = [&](EraEngine& game, const QString& value, const QString& phase) {
        const auto entries = capture(game);
        check(entries.size() == 3, phase + ": all three extension families captured");
        for (const auto& expected : payload(value).extensions) {
            bool matches = false;
            for (const auto& actual : entries) {
                if (actual.tag != expected.tag || actual.key != expected.key) continue;
                matches = actual.pairs == expected.pairs && actual.strings.size() == expected.strings.size();
                for (int i = 0; matches && i < expected.strings.size(); ++i)
                    matches = xmlEvents(actual.strings[i]) == xmlEvents(expected.strings[i]);
            }
            check(matches, phase + ": owner retains " + expected.key);
        }
    };
    hasPayload(first, "first-game", "after creating second instance");
    const auto untouched = capture(second);
    for (const QString& key : {QString("AUDIT_M"), QString("AUDIT_X"), QString("AUDIT_T")}) {
        bool visible = false;
        for (const auto& entry : untouched) if (entry.key == key) visible = true;
        check(!visible, "second instance cannot capture first instance " + key);
    }
    check(first.getExecutionEngine()->loadSaveSnapshot(1), "empty overlay restore succeeds");
    // C# VariableEvaluator.cs:2448 RemoveEMSaveData: absent SAVE payloads
    // clear MAP/DT contents and remove XML, rather than retaining an overlay.
    const auto cleared = capture(first);
    check(cleared.size() == 2 && cleared[0].key == "AUDIT_M" && cleared[0].pairs.isEmpty()
          && cleared[1].key == "AUDIT_T"
          && !cleared[1].strings[1].contains("<value>"),
          "empty ordinary load clears listed MAP/DT and removes XML");
    check(first.getExecutionEngine()->loadSaveSnapshot(0), "reseed first owner after empty load");
    check(second.getExecutionEngine()->loadSaveSnapshot(0), "second public restore succeeds");
    hasPayload(first, "first-game", "second restore does not overwrite first");
    hasPayload(second, "second-game", "second owner after restore");
    first.getVariableStorage()->clearForReload();
    // clearForReload also resets configuration; select the same keys explicitly
    // so an empty capture proves objects were removed rather than keys forgotten.
    first.getVariableStorage()->loadExtensionSettings(
        {"SAVE_MAPS,AUDIT_M\nSAVE_XMLS,AUDIT_X\nSAVE_DTS,AUDIT_T\n"}, true);
    check(capture(first).isEmpty(), "clearForReload removes this owner's MAP/XML/DT objects");
    hasPayload(second, "second-game", "other owner's objects survive clearForReload");
    return passed;
}

// C3: production reset/load entry points, three independent lists and unlisted objects.
static bool extensionResetLists() {
    QTemporaryDir dir;
    bool passed = true;
    const auto check = [&](bool ok, const QString& message) {
        if (!ok) { std::fprintf(stderr, "[FAIL] C3 reset lists: %s\n", qPrintable(message)); passed = false; }
    };
    EraEngine game;
    const auto put = [&](const QString& name, const QByteArray& bytes) {
        QFile file(dir.filePath(name));
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size()) return false;
        file.close();
        if (game.getFileSystem()->hasPreloadedTree())
            game.getFileSystem()->recordFile(file.fileName());
        return true;
    };
    EraBinaryData::Document empty;
    empty.type = EraBinaryData::FileType::Normal;
    QByteArray normal, global;
    check(EraBinaryData::encode(empty, normal), "encode normal fixture");
    empty.type = EraBinaryData::FileType::Global;
    check(EraBinaryData::encode(empty, global), "encode global fixture");
    check(QDir(dir.path()).mkpath("ERB") && QDir(dir.path()).mkpath("CSV") && QDir(dir.path()).mkpath("sav")
          && put("ERB/main.ERB", "@SYSTEM_TITLE\nQUIT\n@RESET_PROBE\nRESETDATA\nRESETGLOBAL\nLOADGLOBAL\nRETURN\n")
          && put("CSV/VariableSize.csv", compactVariableSizes)
          && put("CSV/VarExt.csv", "SAVE_MAPS,SM\nSAVE_XMLS,SX\nSAVE_DTS,SD\nGLOBAL_MAPS,GM\nGLOBAL_XMLS,GX\nGLOBAL_DTS,GD\nSTATIC_MAPS,TM\nSTATIC_XMLS,TX\nSTATIC_DTS,TD\n")
          && put("sav/save00.sav", normal) && put("sav/global.sav", global), "write production fixture");
    if (!passed) return false;
    game.setGameDirectory(dir.path());
    check(!game.hasError(), "public game load");
    auto& owner = *game.getVariableStorage();
    auto& engine = *game.getExecutionEngine();
    auto& table = *game.getParseTable();
    const auto* probe = table.userFunction("RESET_PROBE");
    const auto run = [&](const QString& command) {
        if (probe) for (int i = 0; const auto* line = table.lineAt(probe->script, i); ++i)
            if (line->raw.trimmed() == command) { engine.executeLogicalLine(*line); return; }
        check(false, "compiled command missing: " + command);
    };
    QList<EraBinaryData::Extension> seed;
    for (const QString& group : {QString("S"), QString("G"), QString("T"), QString("U")}) {
        EraBinaryData::Extension map, xml, dt;
        map.tag = 0x20; map.key = group + "M"; map.pairs = {{"z", "first"}, {"a", "second"}};
        xml.tag = 0x21; xml.key = group + "X"; xml.strings = {"<root>value</root>"};
        dt.tag = 0x22; dt.key = group + "D";
        dt.strings = {"<xs:schema id=\"Data\" xmlns:xs=\"http://www.w3.org/2001/XMLSchema\"><xs:element name=\"Data\"><xs:complexType><xs:sequence><xs:element name=\"id\" type=\"xs:long\" minOccurs=\"1\"/></xs:sequence></xs:complexType></xs:element></xs:schema>",
                      "<DocumentElement><Data><id>7</id></Data></DocumentElement>"};
        seed << map << xml << dt;
    }
    VariableConfig all;
    all.loadExtensionSettings({"SAVE_MAPS,SM,GM,TM,UM\nSAVE_XMLS,SX,GX,TX,UX\nSAVE_DTS,SD,GD,TD,UD\n"}, true);
    const auto verify = [&](const QString& clearedGroups, const QString& phase) {
        const auto entries = ExtensionSaveAdapter::capture(owner, all, EraBinaryData::FileType::Normal);
        for (const QString& group : {QString("S"), QString("G"), QString("T"), QString("U")}) {
            const bool cleared = clearedGroups.contains(group);
            for (const QString& family : {QString("M"), QString("X"), QString("D")}) {
                const QString key = group + family;
                const EraBinaryData::Extension* found = nullptr;
                for (const auto& entry : entries) if (entry.key == key) found = &entry;
                if (family == "X" && cleared) { check(!found, phase + ": XML removed " + key); continue; }
                check(found != nullptr, phase + ": object retained " + key);
                if (!found) continue;
                if (family == "M")
                    check(cleared ? found->pairs.isEmpty() : found->pairs == seed[(group == "S" ? 0 : group == "G" ? 3 : group == "T" ? 6 : 9)].pairs,
                          phase + ": MAP contents/order " + key);
                if (family == "D") {
                    check(found->strings[0].contains("id"), phase + ": DT schema retained " + key);
                    check(found->strings[1].contains("<id>7</id>") == !cleared, phase + ": DT rows " + key);
                }
            }
        }
    };
    const auto reseed = [&] { check(ExtensionSaveAdapter::restore(owner, seed), "seed all families"); };
    reseed(); run("RESETDATA"); verify("S", "RESETDATA");
    reseed(); run("RESETGLOBAL"); verify("GT", "RESETGLOBAL");
    reseed(); check(engine.loadSaveSnapshot(0), "ordinary load succeeds"); verify("S", "LOADDATA");
    reseed(); run("LOADGLOBAL"); verify("G", "LOADGLOBAL");
    // C# VariableEvaluator.cs:2296 clears after existence, before type/code/version.
    // The cache deliberately retains its existing semantics: reload it to model
    // each file on disk, including a present file that cannot be decoded.
    const auto globalFailure = [&](const QByteArray& bytes, bool exists, const QString& phase) {
        if (exists) check(put("sav/global.sav", bytes), phase + ": fixture written");
        else {
            const QString path = dir.filePath("sav/global.sav");
            const bool removed = QFile::remove(path);
            check(removed, phase + ": fixture removed");
            if (removed) game.getFileSystem()->removeRecordedPath(path);
        }
        engine.reloadSaveSnapshots();
        reseed(); run("LOADGLOBAL");
        check(owner.getSystemVariable("RESULT", 0) == 0, phase + ": RESULT=0");
        verify(exists ? "G" : "", phase);
    };
    globalFailure(normal, true, "LOADGLOBAL wrong type");
    EraBinaryData::Document wrongVersion;
    wrongVersion.type = EraBinaryData::FileType::Global;
    wrongVersion.uniqueCode = 987654321; // different game, rejected by acceptsSave
    QByteArray rejected;
    check(EraBinaryData::encode(wrongVersion, rejected), "encode incompatible global");
    globalFailure(rejected, true, "LOADGLOBAL wrong game");
    engine.gameBaseData()->set("バージョン", "2000");
    engine.gameBaseData()->set("バージョン違い認める", "1900");
    wrongVersion.uniqueCode = 0; wrongVersion.scriptVersion = 1800;
    check(EraBinaryData::encode(wrongVersion, rejected), "encode wrong global version");
    globalFailure(rejected, true, "LOADGLOBAL wrong version");
    engine.gameBaseData()->set("バージョン", "");
    engine.gameBaseData()->set("バージョン違い認める", "");
    globalFailure("corrupt", true, "LOADGLOBAL corrupt");
    globalFailure({}, false, "LOADGLOBAL missing");
    // Process.ScriptProc.cs:819-823 checks ordinary saves BEFORE calling LoadFrom.
    // Wrong type/corruption is rejected there without clearing SAVE objects.
    check(put("sav/save01.sav", global), "ordinary wrong-type fixture");
    engine.reloadSaveSnapshots(); reseed();
    check(!engine.loadSaveSnapshot(1), "ordinary wrong type rejected");
    verify("", "LOADDATA wrong type");
    check(put("sav/save02.sav", "corrupt"), "ordinary corrupt fixture");
    engine.reloadSaveSnapshots(); reseed();
    check(!engine.loadSaveSnapshot(2), "ordinary corrupt rejected");
    verify("", "LOADDATA corrupt");
    reseed(); check(!engine.loadSaveSnapshot(99), "ordinary missing rejected");
    verify("", "LOADDATA missing");
    EraBinaryData::Document badPayload;
    badPayload.type = EraBinaryData::FileType::Normal;
    EraBinaryData::Extension badXml;
    badXml.tag = 0x21; badXml.key = "SX"; badXml.strings = {"<broken>"};
    badPayload.extensions = {badXml};
    QByteArray badPayloadBytes;
    check(EraBinaryData::encode(badPayload, badPayloadBytes)
          && put("sav/save03.sav", badPayloadBytes), "ordinary invalid XML fixture");
    engine.reloadSaveSnapshots(); reseed();
    check(engine.checkSaveSnapshot(3) == 0 && !engine.loadSaveSnapshot(3),
          "accepted ordinary header reaches failing payload reader");
    verify("S", "LOADDATA bad payload after accepted header");
    // Restore the phase expected by the remaining adapter-only checks.
    check(put("sav/global.sav", global), "restore global fixture");
    engine.reloadSaveSnapshots(); reseed(); run("LOADGLOBAL"); verify("G", "LOADGLOBAL reseed");
    // C# EraBinaryDataReader.cs:240 Dictionary.Add rejects duplicate map keys.
    auto duplicate = seed.first(); duplicate.pairs.append(QPair<QString, QString>{"z", "last"});
    check(!ExtensionSaveAdapter::restore(owner, {duplicate}), "duplicate MAP payload rejected");
    verify("G", "duplicate rejection leaves all stores intact");
    EraBinaryData::Document duplicateDoc, decoded;
    duplicateDoc.type = EraBinaryData::FileType::Normal;
    duplicateDoc.extensions = {duplicate};
    QByteArray duplicateBytes;
    check(EraBinaryData::encode(duplicateDoc, duplicateBytes)
          && !EraBinaryData::decode(duplicateBytes, decoded), "binary reader rejects duplicate MAP keys");
    // CheckDataByFilename reads only type/code/version/description (private
    // VariableEvaluator.cs:1873-1940); LoadFrom:2448 clears SAVE before payload.
    // Exercise decoder failures, not just adapter XML validation failures.
    const auto ordinaryPayloadFailure = [&](int slot, const QByteArray& bytes, const QString& phase) {
        check(put(QString("sav/save%1.sav").arg(slot, 2, 10, QLatin1Char('0')), bytes), phase + ": fixture");
        engine.reloadSaveSnapshots(); reseed();
        check(engine.checkSaveSnapshot(slot) == 0, phase + ": header accepted");
        check(!engine.loadSaveSnapshot(slot), phase + ": payload rejected");
        verify("S", phase);
    };
    ordinaryPayloadFailure(4, duplicateBytes, "LOADDATA duplicate MAP key");
    auto truncatedExtension = badPayloadBytes;
    truncatedExtension.chop(5);
    ordinaryPayloadFailure(5, truncatedExtension, "LOADDATA truncated extension");
    EraBinaryData::Document truncatedDoc;
    EraBinaryData::Variable value;
    value.name = "DAY"; value.dimensions = {1}; value.integers = {7};
    truncatedDoc.variables = {value};
    QByteArray truncatedVariable;
    check(EraBinaryData::encode(truncatedDoc, truncatedVariable), "encode variable truncation fixture");
    truncatedVariable.chop(4);
    ordinaryPayloadFailure(6, truncatedVariable, "LOADDATA truncated variable");
    QByteArray truncatedText;
    check(EraBinaryData::encodeText(truncatedDoc, truncatedText), "encode text truncation fixture");
    truncatedText = truncatedText.left(truncatedText.indexOf("__FINISHED"));
    ordinaryPayloadFailure(7, truncatedText, "LOADDATA truncated text payload");
    // Restore the adapter-only phase after the ordinary failure probes.
    reseed(); run("LOADGLOBAL");
    // Raw adapter is still an overlay; list cleanup belongs to lifecycle entry points.
    check(ExtensionSaveAdapter::restore(owner, {}), "raw empty adapter succeeds");
    verify("G", "raw empty overlay");
    owner.clearForReload();
    check(ExtensionSaveAdapter::capture(owner, all, EraBinaryData::FileType::Normal).isEmpty(),
          "full owner teardown clears all lists and unlisted objects");
    return passed;
}

// C3: Dictionary v10.0.0 reuses removed entry slots in LIFO order, then
// enumerates live entries by slot index (Dictionary.cs:600-605,1344-1346,
// 1795-1803,2035-2043). Exercise compiled ERB, public saves and public reload.
static bool mapDictionarySlotOrder() {
    QTemporaryDir dir;
    bool passed = true;
    const auto check = [&](bool ok, const QString& message) {
        if (!ok) { std::fprintf(stderr, "[FAIL] C3 MAP slot order: %s\n", qPrintable(message)); passed = false; }
    };
    struct Step {
        QString label;
        QStringList expressions;
        QList<QPair<QString, QString>> pairs;
    };
    const QList<Step> steps{
        {"insert", {"MAP_CREATE(\"ORDER\")", "MAP_SET(\"ORDER\", \"a\", \"1\")",
            "MAP_SET(\"ORDER\", \"b\", \"2\")", "MAP_SET(\"ORDER\", \"c\", \"3\")",
            "MAP_SET(\"ORDER\", \"d\", \"4\")"}, {{"a", "1"}, {"b", "2"}, {"c", "3"}, {"d", "4"}}},
        {"remove then different key", {"MAP_REMOVE(\"ORDER\", \"b\")", "MAP_SET(\"ORDER\", \"x\", \"5\")"},
            {{"a", "1"}, {"x", "5"}, {"c", "3"}, {"d", "4"}}},
        {"remove then same key", {"MAP_REMOVE(\"ORDER\", \"c\")", "MAP_SET(\"ORDER\", \"c\", \"6\")"},
            {{"a", "1"}, {"x", "5"}, {"c", "6"}, {"d", "4"}}},
        {"multiple free slots LIFO", {"MAP_REMOVE(\"ORDER\", \"a\")", "MAP_REMOVE(\"ORDER\", \"c\")",
            "MAP_REMOVE(\"ORDER\", \"c\")", "MAP_REMOVE(\"ORDER\", \"missing\")",
            "MAP_SET(\"ORDER\", \"y\", \"7\")", "MAP_SET(\"ORDER\", \"z\", \"8\")"},
            {{"z", "8"}, {"x", "5"}, {"y", "7"}, {"d", "4"}}},
        {"update existing key", {"MAP_SET(\"ORDER\", \"x\", \"updated\")"},
            {{"z", "8"}, {"x", "updated"}, {"y", "7"}, {"d", "4"}}},
        {"enumeration skips holes", {"MAP_REMOVE(\"ORDER\", \"x\")", "MAP_REMOVE(\"ORDER\", \"d\")"},
            {{"z", "8"}, {"y", "7"}}},
        {"empty key reuses slot", {"MAP_SET(\"ORDER\", \"\", \"empty\")"},
            {{"z", "8"}, {"y", "7"}, {"", "empty"}}},
        {"clear discards free slots", {"MAP_CLEAR(\"ORDER\")", "MAP_SET(\"ORDER\", \"n\", \"9\")",
            "MAP_SET(\"ORDER\", \"m\", \"10\")"}, {{"n", "9"}, {"m", "10"}}}
    };
    QStringList source{"@SYSTEM_TITLE", "QUIT", "@MAP_ORDER_PROBE"};
    for (const auto& step : steps) for (const auto& expression : step.expressions)
        source << "RESULT = " + expression;
    source << "RESULTS '= MAP_GETKEYS(\"ORDER\")" << "RESULTS '= MAP_TOXML(\"ORDER\")"
           << "SAVEDATA 0, \"slot order\"" << "RETURN";
    const auto put = [&](const QString& name, const QByteArray& bytes) {
        QFile file(dir.filePath(name));
        return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
    };
    check(dir.isValid() && QDir(dir.path()).mkpath("ERB") && QDir(dir.path()).mkpath("CSV")
          && QDir(dir.path()).mkpath("sav")
          && put("ERB/main.ERB", source.join('\n').toUtf8())
          // Exercise the production format provider: EM extensions require binary saves.
          && put("emuera.config", "SystemSaveInBinary:YES\n")
          && put("CSV/VariableSize.csv", compactVariableSizes)
          && put("CSV/VarExt.csv", "SAVE_MAPS,ORDER\n"), "write public game fixture");
    if (!passed) return false;
    EraEngine game;
    game.setGameDirectory(dir.path());
    check(!game.hasError(), "public game load");
    if (!passed) return false;
    auto& engine = *game.getExecutionEngine();
    auto& table = *game.getParseTable();
    auto& storage = *game.getVariableStorage();
    const auto* probe = table.userFunction("MAP_ORDER_PROBE");
    const auto loadedLine = [&](const QString& command) -> const LogicalLine* {
        if (probe) for (int i = 0; const auto* line = table.lineAt(probe->script, i); ++i)
            if (line->raw.trimmed() == command) return line;
        check(false, "compiled command missing: " + command);
        return nullptr;
    };
    QStringList errors;
    QObject::connect(&engine, &ExecutionEngine::errorOccurred, [&](const QString& error) { errors << error; });
    const auto run = [&](const QString& command) {
        errors.clear();
        if (const auto* line = loadedLine(command)) {
            check(!line->isError && line->argument.typeOk, "valid compiled command: " + command);
            engine.executeLogicalLine(*line);
            check(errors.isEmpty(), command + ": " + errors.join(" | "));
        }
    };
    auto& evaluator = *game.getExpressionEvaluator();
    const auto query = [&](const QString& expression) {
        const auto* line = loadedLine("RESULTS '= " + expression);
        return line && line->arguments.size() > 1 && line->arguments[1].ast
            ? evaluator.evaluate(*line->arguments[1].ast, &storage, nullptr).toString() : QString();
    };
    const auto verifyQueries = [&](const Step& step, const QString& phase) {
        QStringList keys;
        QString xml = "<map>";
        for (const auto& pair : step.pairs) {
            keys << pair.first;
            xml += "<p><k>" + pair.first + "</k><v>" + pair.second + "</v></p>";
        }
        xml += "</map>";
        check(query("MAP_GETKEYS(\"ORDER\")") == keys.join(','), step.label + phase + ": MAP_GETKEYS");
        check(query("MAP_TOXML(\"ORDER\")") == xml, step.label + phase + ": MAP_TOXML");
    };
    for (const auto& step : steps) {
        for (const auto& expression : step.expressions) run("RESULT = " + expression);
        verifyQueries(step, " live");
        run("SAVEDATA 0, \"slot order\"");
        QFile file(dir.filePath("sav/save00.sav"));
        EraBinaryData::Document document;
        const bool decoded = file.open(QIODevice::ReadOnly) && EraBinaryData::decode(file.readAll(), document);
        check(decoded && document.extensions.size() == 1 && document.extensions[0].key == "ORDER"
              && document.extensions[0].pairs == step.pairs, step.label + ": serialized Dictionary order");
        // Use a second owner: loading between steps would compact the holes and
        // change the free-list history that the next step deliberately exercises.
        EraEngine restored;
        restored.setGameDirectory(dir.path());
        check(!restored.hasError() && restored.getExecutionEngine()->loadSaveSnapshot(0), step.label + ": public reload");
        const auto captured = restored.getVariableStorage()->captureBinarySave(EraBinaryData::FileType::Normal);
        check(captured.extensions.size() == 1 && captured.extensions[0].pairs == step.pairs,
              step.label + ": reloaded order");
    }
    return passed;
}

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    const QStringList args = app.arguments();
    if (args.size() == 1) {
        if (!mapDictionarySlotOrder()) return 30;
        if (!extensionResetLists()) return 29;
        if (!extensionObjectsBelongToGameInstance()) return 28;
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
    EraEngine game;
    const auto put = [&](const QString& path, const QByteArray& bytes) {
        QFile file(args[2] + "/" + path);
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size()) return false;
        file.close();
        if (game.getFileSystem()->hasPreloadedTree())
            game.getFileSystem()->recordFile(file.fileName());
        return true;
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
            || !put("CSV/VariableSize.csv", compactVariableSizes + "SAVE_MAPS,WRONG_SOURCE\n")
            || !put("CSV/NotVarExt.csv", "SAVE_MAPS,WRONG_FILE\n")
            || !put("CSV/VarExt.csv", "; lists from the real game load path\nsave_maps,M,missing,m,M\nSAVE_XMLS,X\nSAVE_DTS,T\n")
            || !put("CSV/sub/VarExtOther.csv", "GLOBAL_MAPS,G,G\nglobal_xmls,GX\nGLOBAL_DTS,GT\nSAVE_MAPS,M,tail\n")
            || !put("CSV/sub/deep/VarExtMore.csv", "SAVE_MAPS,last,tail\n")) return 21;
    }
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
        if (!ExtensionSaveAdapter::restore(storage, {m, g, x, gx, t, gt, unlisted, ux, ut})) return 2;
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
