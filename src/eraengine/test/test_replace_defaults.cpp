#include <QCoreApplication>
#include <QFile>
#include <QTemporaryDir>
#include <cstdio>
#include <limits>

#include "config_loader.h"
#include "csv_loader.h"
#include "variable_storage.h"

namespace {
int failures = 0;
constexpr qint64 large = Q_INT64_C(5000000001);
constexpr qint64 relationDefault = Q_INT64_C(-6000000002);

void check(bool ok, const char* label) {
    std::fprintf(stderr, "[%s] %s\n", ok ? "ok" : "FAIL", label);
    if (!ok) ++failures;
}

bool writeText(const QString& path, const QString& text) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
    const QByteArray bytes = text.toUtf8();
    return file.write(bytes) == bytes.size();
}

void loadSizes(VariableStorage& storage, const QString& text) {
    check(storage.loadVariableSizesFromText(text, QStringLiteral("replace-defaults-test")),
          "load test dimensions");
}

void builtInDefaults() {
    VariableStorage storage;
    check(storage.getPband(0) == 4 && storage.getPband(1) == 0,
          "construction initializes only PBAND:0 to 4");
    check(storage.getExplv(5) == 200 && storage.getPalamlv(9) == 250000,
          "construction initializes built-in threshold tables");
    loadSizes(storage, QStringLiteral("PALAMLV,2\nEXPLV,1\nPBAND,1\nSTAIN,3\nRELATION,3\n"));
    ConfigLoader config;
    storage.loadReplaceDefaults(config);
    check(storage.getPalamlv(1) == 100 && storage.getPalamlv(2) == 0
              && storage.getExplv(0) == 0 && storage.getExplv(1) == 0,
          "built-in tables truncate safely to small configured arrays");
    storage.resetForNewGame();
    check(storage.getPalamlv(1) == 100 && storage.getPband(0) == 4,
          "RESETDATA safely restores small built-in arrays");
    storage.snapshotCharaTemplates();
    storage.addChara(17);
    check(storage.charaNum() == 1 && storage.getCharaInt("RELATION", 0, 1) == 0,
          "character creation without CSV uses built-in relation default");
    check(storage.getCharaInt("STAIN", 0, 2) == 0,
          "new character STAIN starts at zero as in C# CharacterData");
    storage.updateInBeginTrain();
    check(storage.getCharaInt("STAIN", 0, 2) == 2
              && storage.getCharaInt("STAIN", 0, 3) == 0,
          "BEGIN TRAIN truncates built-in STAIN defaults");
}

void configuredDefaultsAndTemplates() {
    QTemporaryDir temp;
    check(temp.isValid(), "create replacement fixture directory");
    const QString replace = temp.filePath("_Replace.csv");
    check(writeText(replace, QStringLiteral(
        "汚れの初期値,5000000001/-3\n"
        "EXPLVの初期値,0/9223372036854775807/42/43/44\n"
        "PALAMLVの初期値,0/-9223372036854775808\n"
        "PBANDの初期値,9223372036854775807\n"
        "RELATIONの初期値,-6000000002\n")), "write 64-bit replacement defaults");
    ConfigLoader config;
    check(config.loadReplaceFile(replace), "parse replacement defaults");
    VariableStorage storage;
    loadSizes(storage, QStringLiteral("PALAMLV,4\nEXPLV,3\nPBAND,2\nSTAIN,4\nRELATION,4\n"));
    storage.loadReplaceDefaults(config);
    const auto checkGlobals = [&] {
        check(storage.getExplv(1) == std::numeric_limits<qint64>::max()
                  && storage.getExplv(2) == 42 && storage.getExplv(3) == 0,
              "EXPLV keeps Int64 and truncates long configuration lists");
        check(storage.getPalamlv(1) == std::numeric_limits<qint64>::min()
                  && storage.getPalamlv(2) == 0 && storage.getPalamlv(3) == 0,
              "PALAMLV keeps Int64 and zero-fills short configuration lists");
        check(storage.getPband(0) == std::numeric_limits<qint64>::max()
                  && storage.getPband(1) == 0,
              "PBAND default is Int64 and applies to index zero only");
    };
    checkGlobals();

    check(writeText(temp.filePath("Chara7.csv"), QStringLiteral(
        "番号,7\n名前,Seven\n相性,1,0\n相性,2,7000000003\n"))
              && writeText(temp.filePath("Chara9.csv"), QStringLiteral("番号,9\n名前,Nine\n"))
              && writeText(temp.filePath("Chara0.csv"), QStringLiteral("番号,0\n相性,0,123\n")),
          "write sparse, absent and template-zero RELATION fixtures");
    check(CsvLoader::loadCharaDirectory(temp.path(), nullptr, &storage, false) == 3,
          "load actual character CSV templates");
    storage.snapshotCharaTemplates();
    check(storage.csvCharaInt("RELATION", 7, 0) == 0
              && storage.csvCharaInt("RELATION", 7, 1) == 0
              && storage.csvCharaInt("RELATION", 7, 2) == Q_INT64_C(7000000003),
          "CSVRELATION retains sparse template values, including omitted zero");
    storage.addChara(7);
    storage.addChara(7);
    storage.addSpChara(9);
    storage.addVoidChara();
    check(storage.charaNum() == 4 && storage.isSpChara(2), "create duplicate, special and void characters");
    for (int character : {0, 1}) {
        check(storage.getCharaInt("RELATION", character, 0) == relationDefault
                  && storage.getCharaInt("RELATION", character, 1) == 0
                  && storage.getCharaInt("RELATION", character, 2) == Q_INT64_C(7000000003)
                  && storage.getCharaInt("RELATION", character, 3) == relationDefault
                  && storage.getCharaInt("RELATION", character, 4) == 0,
              "ADDCHARA fills absent entries and preserves explicit zero and Int64 overrides");
    }
    check(storage.getCharaInt("RELATION", 2, 1) == relationDefault
              && storage.getCharaInt("RELATION", 3, 0) == relationDefault,
          "missing RELATION template and void character use default without CSV-zero leakage");
    storage.setCharaInt("RELATION", 0, 0, 55);
    check(storage.getCharaInt("RELATION", 1, 0) == relationDefault
              && storage.csvCharaInt("RELATION", 7, 0) == 0,
          "runtime instances and template snapshot remain independent");

    storage.resetStain(0);
    check(storage.getCharaInt("STAIN", 0, 0) == large
              && storage.getCharaInt("STAIN", 0, 1) == -3
              && storage.getCharaInt("STAIN", 0, 2) == 0,
          "RESET_STAIN consumes Int64 defaults and zero-fills remainder");
    for (int character = 0; character < storage.charaNum(); ++character) {
        storage.setCharaInt("STAIN", character, 0, 99);
        storage.setCharaInt("STAIN", character, 3, 99);
        storage.setCharaInt("EX", character, 0, 99);
    }
    storage.setPband(0, 123);
    storage.setPalamlv(1, 456);
    storage.updateInBeginTrain();
    for (int character = 0; character < storage.charaNum(); ++character) {
        check(storage.getCharaInt("STAIN", character, 0) == large
                  && storage.getCharaInt("STAIN", character, 1) == -3
                  && storage.getCharaInt("STAIN", character, 3) == 0
                  && storage.getCharaInt("EX", character, 0) == 0,
              "BEGIN TRAIN resets every character with the shared STAIN defaults");
    }
    check(storage.getPband(0) == 123 && storage.getPalamlv(1) == 456
              && storage.getCharaInt("RELATION", 0, 0) == 55,
          "BEGIN TRAIN leaves PBAND, thresholds and RELATION untouched");
    check(storage.getNextcom(0) == -1 && storage.getPrevcom(0) == -1,
          "BEGIN TRAIN retains command reset semantics");
    storage.setExplv(1, 0);
    storage.setPband(1, 77);
    storage.resetGlobals();
    check(storage.getPband(0) == 123 && storage.getPalamlv(1) == 456,
          "RESETGLOBAL does not restore ordinary replacement variables");
    storage.resetForNewGame();
    check(storage.charaNum() == 0 && storage.existCsv(7),
          "RESETDATA clears runtime characters but retains template metadata");
    checkGlobals();
    storage.addChara(7);
    check(storage.getCharaInt("RELATION", 0, 0) == relationDefault
              && storage.getCharaInt("RELATION", 0, 1) == 0
              && storage.getCharaInt("RELATION", 0, 2) == Q_INT64_C(7000000003),
          "ADDCHARA after RESETDATA retains defaults and sparse overrides");
    check(storage.getCharaInt("STAIN", 0, 0) == 0,
          "ADDCHARA after RESETDATA still starts STAIN at zero");
    storage.resetStain(0);
    check(storage.getCharaInt("STAIN", 0, 0) == large, "RESETDATA preserves configured STAIN metadata");

    storage.clearForReload();
    check(storage.charaNum() == 0 && !storage.existCsv(7) && storage.getPband(0) == 4
              && storage.getExplv(1) == 1 && storage.getPalamlv(1) == 100,
          "reload discards previous defaults and template metadata");
    loadSizes(storage, QStringLiteral("PALAMLV,2\nEXPLV,2\nPBAND,2\nSTAIN,3\nRELATION,4\n"));
    storage.addVoidChara();
    check(storage.getCharaInt("RELATION", 0, 0) == 0,
          "old relation default is gone before the next injection");
    storage.clearCharaList();
    ConfigLoader nextConfig;
    nextConfig.setConfig(QStringLiteral("RELATIONの初期値"), QStringLiteral("12"));
    storage.loadReplaceDefaults(nextConfig);
    storage.setCharaInt("RELATION", 7, 2, 8);
    storage.markCsvExists(7);
    storage.snapshotCharaTemplates();
    storage.addChara(7);
    check(storage.getCharaInt("RELATION", 0, 1) == 12
              && storage.getCharaInt("RELATION", 0, 2) == 8,
          "reload clears both relation defaults and old explicit-zero presence");
    storage.resetStain(0);
    check(storage.getCharaInt("STAIN", 0, 0) == 0 && storage.getCharaInt("STAIN", 0, 2) == 2,
          "reload restores built-in STAIN defaults");
}

void noCsvAndReinjection() {
    ConfigLoader config;
    config.setConfig(QStringLiteral("RELATIONの初期値"), QString::number(relationDefault));
    config.setConfig(QStringLiteral("汚れの初期値"), QStringLiteral("11/12/13/14"));
    config.setConfig(QStringLiteral("EXPLVの初期値"), QStringLiteral("9"));
    VariableStorage storage;
    loadSizes(storage, QStringLiteral("EXPLV,3\nPALAMLV,2\nPBAND,1\nSTAIN,1\nRELATION,2\n"));
    storage.loadReplaceDefaults(config);
    storage.snapshotCharaTemplates();
    storage.addChara(42);
    storage.addVoidChara();
    for (int character : {0, 1}) {
        check(storage.getCharaInt("RELATION", character, 0) == relationDefault
                  && storage.getCharaInt("RELATION", character, 1) == relationDefault,
              "no-CSV character receives relation defaults");
    }
    storage.updateInBeginTrain();
    check(storage.getCharaInt("STAIN", 0, 0) == 11 && storage.getCharaInt("STAIN", 0, 1) == 0,
          "configured STAIN longer than the array truncates safely");
    check(storage.getExplv(0) == 9 && storage.getExplv(1) == 0 && storage.getExplv(2) == 0,
          "short EXPLV list replaces rather than overlays built-in defaults");
    config.clearFiles();
    storage.loadReplaceDefaults(config);
    storage.addVoidChara();
    check(storage.getPband(0) == 4 && storage.getExplv(0) == 0 && storage.getExplv(1) == 1
              && storage.getCharaInt("RELATION", 2, 1) == 0,
          "reinjection with omitted configuration discards previous game defaults");
    storage.resetStain(0);
    check(storage.getCharaInt("STAIN", 0, 0) == 0, "reinjection also resets STAIN configuration");
}

void snapshotCreation() {
    ConfigLoader config;
    config.setConfig(QStringLiteral("RELATIONの初期値"), QStringLiteral("21"));
    VariableStorage storage;
    loadSizes(storage, QStringLiteral("RELATION,3\n"));
    storage.loadReplaceDefaults(config);
    storage.setCharaInt("RELATION", 9, 1, 0);
    storage.markCsvExists(9);
    // Legacy pre-list import uses raw CSV blocks, before snapshotCharaTemplates.
    storage.appendCharacterSnapshot({{9, false}});
    check(storage.getCharaInt("RELATION", 0, 0) == 21
              && storage.getCharaInt("RELATION", 0, 1) == 0
              && storage.getCharaInt("RELATION", 0, 2) == 21,
          "snapshot character import uses defaults and sparse pre-list overrides");
    storage.setCharaInt("RELATION", 0, 2, 0);
    storage.snapshotCharaTemplates();
    storage.clearCharaList();
    storage.addChara(9);
    check(storage.getCharaInt("RELATION", 0, 0) == 21
              && storage.getCharaInt("RELATION", 0, 1) == 0
              && storage.getCharaInt("RELATION", 0, 2) == 0,
          "snapshot of runtime instances preserves all current values including zero");
    storage.resetForNewGame();
    storage.appendCharacterSnapshot({{9, false}});
    check(storage.getCharaInt("RELATION", 0, 0) == 21
              && storage.getCharaInt("RELATION", 0, 2) == 0,
          "snapshot import after RESETDATA retains the stored template");
}
} // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    builtInDefaults();
    configuredDefaultsAndTemplates();
    noCsvAndReinjection();
    snapshotCreation();
    return failures ? 1 : 0;
}
