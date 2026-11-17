/*
 * emuera —— Emuera（ERB 脚本引擎）的 Qt6 + QML/C++ 移植
 * Copyright (C) 2026 yigekuyou
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
// Standalone coverage for the shared directory modes. Register this source with
// eraengine_add_test; it exercises loaders directly without EraEngine defaults.
#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QTimer>
#include <algorithm>
#include <type_traits>
#include <utility>

#include "constant_table.h"
#include "csv_loader.h"
#include "csv_text_table.h"
#include "erb_loader.h"
#include "era_parse_table.h"
#include "process_state.h"
#include "GameData/file_system_io.h"
#include "GameData/Variable/variable_storage.h"

static_assert(std::is_same_v<ErbLoader::DirectoryLoadOrder, DirectoryLoadMode>);

namespace {
int failures = 0;

void check(bool ok, const QString& description)
{
    if (!ok) {
        ++failures;
        qCritical().noquote() << "[FAIL]" << description;
    }
}

bool writeFile(const QString& path, const QByteArray& content)
{
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) return false;
    QFile file(path);
    return file.open(QIODevice::WriteOnly | QIODevice::Truncate)
           && file.write(content) == content.size();
}

QString modeName(DirectoryLoadMode mode)
{
    switch (mode) {
    case DirectoryLoadMode::DeepFirst: return QStringLiteral("DeepFirst");
    case DirectoryLoadMode::ShallowFirst: return QStringLiteral("ShallowFirst");
    case DirectoryLoadMode::Configured: return QStringLiteral("Configured");
    }
    return {};
}

QStringList relativePaths(const QString& root, const QStringList& paths)
{
    QStringList result;
    for (const QString& path : paths) result.append(QDir(root).relativeFilePath(path));
    return result;
}

bool loadErb(ErbLoader& loader, const QString& root, bool async)
{
    if (!async) return loader.loadDirectory(root);
    QEventLoop loop;
    QTimer guard;
    guard.setSingleShot(true);
    bool completed = false;
    bool success = false;
    const auto connection = QObject::connect(&loader, &ErbLoader::loadCompleted, &loop,
        [&](bool ok) { completed = true; success = ok; loop.quit(); });
    QObject::connect(&guard, &QTimer::timeout, &loop, &QEventLoop::quit);
    guard.start(20000);
    loader.loadDirectoryAsync(root);
    if (!completed) loop.exec();
    QObject::disconnect(connection);
    if (!completed) loader.cancelAndWait();
    return completed && success;
}

void testErbModes()
{
    QTemporaryDir fixture;
    check(fixture.isValid(), "ERB fixture directory");
    if (!fixture.isValid()) return;
    const QStringList scripts = {
        "Z.ERB", "a.ERB", "!NORMAL/X.ERB", "!NORMAL/deep/X.ERB",
        "!NORMAL/#MOD/X.ERB", "!NORMAL/!EARLY/X.ERB"
    };
    for (const QString& script : scripts)
        if (!writeFile(fixture.filePath(script), "@ORDER_WIN\nRETURN 1\n")) {
            check(false, "write ERB fixture: " + script);
            return;
        }
    FileSystem fileSystem;
    fileSystem.setRootTree(FileSystem::collectTree(fixture.path()));
    const QStringList deepOrder = {
        "!NORMAL/!EARLY/X.ERB", "!NORMAL/#MOD/X.ERB", "!NORMAL/deep/X.ERB",
        "!NORMAL/X.ERB", "a.ERB", "Z.ERB"
    };
    const QStringList shallowOrder = {
        "!NORMAL/#MOD/X.ERB", "Z.ERB", "a.ERB", "!NORMAL/X.ERB",
        "!NORMAL/!EARLY/X.ERB", "!NORMAL/deep/X.ERB"
    };
    const QStringList rootOrder = {"Z.ERB", "a.ERB"};
    for (const auto mode : {DirectoryLoadMode::DeepFirst, DirectoryLoadMode::ShallowFirst,
                            DirectoryLoadMode::Configured}) {
        for (const bool recursive : {false, true}) {
            for (const bool sharedTree : {false, true}) {
                // 0: synchronous serial, 1: synchronous parallel, 2: asynchronous.
                for (const int execution : {0, 1, 2}) {
                    const QString context = QStringLiteral("ERB %1 recursive=%2 tree=%3 execution=%4")
                        .arg(modeName(mode)).arg(recursive).arg(sharedTree).arg(execution);
                    ProcessState state;
                    VariableStorage storage;
                    EraParseTable table(&state);
                    table.setVariableStorage(&storage);
                    ErbLoader loader;
                    loader.setParseTable(&table);
                    loader.setDirectoryLoadOrder(mode);
                    loader.setSearchSubdirectory(recursive);
                    loader.setParallelLoad(execution != 0);
                    if (sharedTree) loader.setFileSystem(&fileSystem);
                    if (!loadErb(loader, fixture.path(), execution == 2)) {
                        check(false, context + ": completes successfully");
                        continue;
                    }
                    table.markLoadComplete();
                    const QStringList expected = mode == DirectoryLoadMode::DeepFirst ? deepOrder
                        : mode == DirectoryLoadMode::Configured && !recursive ? rootOrder
                        : shallowOrder;
                    QStringList observed;
                    for (const auto& ref : table.labelIndex().value("ORDER_WIN"))
                        observed.append(ref.script);
                    check(observed == expected,
                          context + ": complete first-wins order: " + observed.join(", "));
                    check(loader.loadedFileCount() == expected.size(),
                          context + ": # priority does not load the same file twice");
                    const auto* winner = table.userFunction("ORDER_WIN");
                    check(winner && winner->script == expected.first(),
                          context + ": winning function follows enumeration order");
                }
            }
        }
    }

    // Configured defaults to nonrecursive even when a tree contains descendants.
    // Unsorted loading must still use the provider order for root files.
    DirNode providerTree = FileSystem::collectTree(fixture.path());
    std::sort(providerTree.files.begin(), providerTree.files.end(),
              [](const auto& a, const auto& b) { return a.name > b.name; });
    fileSystem.setRootTree(std::move(providerTree));
    ProcessState state;
    EraParseTable table(&state);
    ErbLoader loader;
    check(!loader.searchSubdirectory(), "ERB recursion switch defaults to false");
    loader.setParseTable(&table);
    loader.setFileSystem(&fileSystem);
    loader.setDirectoryLoadOrder(ErbLoader::DirectoryLoadOrder::Configured);
    loader.setSortWithFilename(false);
    loader.setParallelLoad(false);
    check(loader.loadDirectory(fixture.path()), "Configured default loads root provider files");
    table.markLoadComplete();
    const auto refs = table.labelIndex().value("ORDER_WIN");
    check(refs.size() == 2 && refs.first().script == "a.ERB",
          "Configured default excludes children and retains unsorted provider order");
}

void testCsvModes()
{
    QTemporaryDir fixture;
    check(fixture.isValid(), "CSV fixture directory");
    if (!fixture.isValid()) return;
    // !EARLY sorts before #MOD: CSV must not apply the ERB hash-priority pass.
    const auto put = [&](const QString& path, const QByteArray& content) {
        check(writeFile(fixture.filePath(path), content), "write CSV fixture: " + path);
    };
    put("Abl.csv", "0,Root\n");
    put("!EARLY/Abl.csv", "0,Child\n");
    put("!EARLY/deep/Abl.csv", "0,Grandchild\n");
    put("#MOD/Abl.csv", "0,Hash\n");
    put("!EARLY/OnlyChild.csv", "0,OnlyChild\n");
    put("_Rename.csv", "ignored,alias\n");
    put("CharaSame.csv", "NO,41\nNAME,Root\nABL,0,7\n");
    put("!EARLY/CharaSame.csv", "NO,41\nNAME,Child\nBASE,1,101\n");
    put("!EARLY/deep/CharaSame.csv", "NO,41\nNAME,Grandchild\nCFLAG,1,103\n");
    put("#MOD/CharaSame.csv", "NO,41\nNAME,Hash\nCSTR,1,HashField\n");
    put("!EARLY/CharaOnly.csv", "NO,42\nNAME,OnlyChild\n");
    const DirNode tree = FileSystem::collectTree(fixture.path());
    const QStringList shallowFiles = {
        "Abl.csv", "CharaSame.csv", "_Rename.csv", "!EARLY/Abl.csv",
        "!EARLY/CharaOnly.csv", "!EARLY/CharaSame.csv", "!EARLY/OnlyChild.csv",
        "!EARLY/deep/Abl.csv", "!EARLY/deep/CharaSame.csv", "#MOD/Abl.csv", "#MOD/CharaSame.csv"
    };
    const QStringList deepFiles = {
        "!EARLY/deep/Abl.csv", "!EARLY/deep/CharaSame.csv", "!EARLY/Abl.csv",
        "!EARLY/CharaOnly.csv", "!EARLY/CharaSame.csv", "!EARLY/OnlyChild.csv",
        "#MOD/Abl.csv", "#MOD/CharaSame.csv", "Abl.csv", "CharaSame.csv", "_Rename.csv"
    };
    const QStringList rootFiles = {"Abl.csv", "CharaSame.csv", "_Rename.csv"};
    check(relativePaths(fixture.path(), FileSystem::listFilesFromTree(tree, {".csv"}, true))
              == shallowFiles, "CSV tree enumeration default remains shallow-first");
    for (const auto mode : {DirectoryLoadMode::DeepFirst, DirectoryLoadMode::ShallowFirst,
                            DirectoryLoadMode::Configured}) {
        for (const bool recursive : {false, true}) {
            const QString context = QStringLiteral("CSV %1 recursive=%2").arg(modeName(mode)).arg(recursive);
            const QStringList expectedFiles = !recursive ? rootFiles
                : mode == DirectoryLoadMode::DeepFirst ? deepFiles : shallowFiles;
            check(relativePaths(fixture.path(), FileSystem::listFilesFromTree(tree, {"*.CSV"}, recursive, mode))
                      == expectedFiles, context + ": full traversal order and case-insensitive filtering");
            for (const bool sharedTree : {false, true}) {
                const QString invocation = context + QStringLiteral(" tree=%1").arg(sharedTree);
                ConstantTable constants;
                CsvTextTable texts;
                int progressDone = 0;
                bool validProgress = true;
                const auto progress = [&](int done, int total) {
                    validProgress = validProgress && done >= progressDone && done <= total;
                    progressDone = done;
                };
                const int tables = sharedTree
                    ? constants.loadCsvDirectory(tree, recursive, progress, &texts, mode)
                    : constants.loadCsvDirectory(fixture.path(), recursive, mode);
                const QString winner = recursive && mode == DirectoryLoadMode::DeepFirst
                    ? QStringLiteral("Grandchild") : QStringLiteral("Root");
                check(tables == (recursive ? 4 : 2), invocation + ": unique tables counted; config CSV excluded");
                check(constants.nameAt("ABL", 0) == winner,
                      invocation + ": first same-name table wins without hash priority");
                check(constants.hasTable("OnlyChild") == recursive,
                      invocation + ": table recursion follows explicit switch in all modes");
                if (sharedTree)
                    check(validProgress && progressDone == (recursive ? 10 : 2),
                          invocation + ": progress covers all candidates including duplicate tables");

                VariableStorage storage;
                storage.initialize(100, 100);
                const int characters = sharedTree
                    ? CsvLoader::loadCharaDirectory(tree, &constants, &storage, recursive,
                                                   {}, &texts, false, mode)
                    : CsvLoader::loadCharaDirectory(fixture.path(), &constants, &storage, recursive, mode);
                check(characters == (recursive ? 5 : 1), invocation + ": all duplicate character files read");
                check(storage.getCharaStr("NAME", 41, 0) == winner,
                      invocation + ": first complete character template wins");
                check(storage.getCharaInt("ABL", 41, 0) == (winner == "Root" ? 7 : 0)
                          && storage.getCharaInt("BASE", 41, 1) == 0
                          && storage.getCharaInt("CFLAG", 41, 1) == (winner == "Grandchild" ? 103 : 0)
                          && storage.getCharaStr("CSTR", 41, 1).isEmpty(),
                      invocation + ": losing files cannot fill sparse winner fields");
                check(storage.existCsv(42) == recursive,
                      invocation + ": character recursion follows explicit switch in all modes");
                storage.snapshotCharaTemplates();
                check(storage.csvCharaStr("NAME", 41, 0) == winner,
                      invocation + ": CSV snapshot preserves selected character");
            }
        }
    }

    // Existing callers omit mode; their root-first selection must remain intact.
    ConstantTable defaults;
    check(defaults.loadCsvDirectory(tree, true) == 4 && defaults.nameAt("ABL", 0) == "Root",
          "legacy constant-table call retains shallow-first mode");
    VariableStorage storage;
    storage.initialize(100, 100);
    check(CsvLoader::loadCharaDirectory(tree, &defaults, &storage, true) == 5
              && storage.getCharaStr("NAME", 41, 0) == "Root",
          "legacy character-loader call retains shallow-first mode");
}

void testCsvDisplayNames()
{
    QTemporaryDir fixture;
    check(fixture.isValid(), "opaque path fixture directory");
    if (!fixture.isValid()) return;
    const QString rootPath = fixture.filePath("provider-root-document");
    const QString childPath = fixture.filePath("provider-child-document");
    check(writeFile(rootPath, "0,Root\n") && writeFile(childPath, "0,Child\n"),
          "write files whose paths do not contain their display names");
    DirNode root;
    root.path = fixture.path();
    root.files.append({"Abl.csv", rootPath});
    DirNode child;
    child.name = "child";
    child.path = fixture.filePath("provider-directory");
    child.files.append({"ABL.CSV", childPath});
    root.subdirs.append(child);
    for (const auto mode : {DirectoryLoadMode::DeepFirst, DirectoryLoadMode::ShallowFirst,
                            DirectoryLoadMode::Configured}) {
        ConstantTable constants;
        check(constants.loadCsvDirectory(root, true, {}, nullptr, mode) == 1
                  && constants.nameAt("ABL", 0)
                     == (mode == DirectoryLoadMode::DeepFirst ? "Child" : "Root"),
              modeName(mode) + ": table identity comes from display name, path opens original document");
    }
}
} // namespace

int main(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
    testErbModes();
    testCsvModes();
    testCsvDisplayNames();
    if (failures == 0) qInfo() << "Directory load mode tests passed";
    return failures == 0 ? 0 : 1;
}
