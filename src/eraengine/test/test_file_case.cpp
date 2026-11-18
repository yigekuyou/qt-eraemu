/*
 * emuera —— Emuera（ERB 脚本引擎）的 Qt6 + QML/C++ 移植
 * Copyright (C) 2026  yigekuyou
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */
// ---------------------------------------------------------------------------
// test_file_case.cpp
//
// 「加载文件必须走引擎自带的大小写还原」的回归。
//
// 背景：Windows 的文件系统大小写不敏感，AUTHOR 在 Windows 上跑起来的游戏，
// 脚本/头文件/_Rename/配置里写的路径大小写**不必**与磁盘一致；搬到 Linux 上就
// 变成 file not found。引擎自带的 `FileSystem::findActualDir` /
// `getPathWithActualCase`（扫目录、大小写不敏感地还原真实名字）此前是**死代码**
// （零调用），加载路径全都在直接 `TextCodecUtil::readFile(path)`。
//
// 本测试锁住修复：`FileSystem::resolvePathCase()` + 各加载入口（这里是
// ErbLoader::loadFile 作为代表）在**大小写不一致**的路径上必须能读到文件。
//
// 不依赖 Qt Test；失败返回非零退出码。
// ---------------------------------------------------------------------------

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QString>
#include <QTemporaryDir>

#include "Content/erb_loader.h"
#include "ast/expression_lexer.h"
#include "ast/expression_parser.h"
#include "ast/ast_builder.h"
#include "eraengine.h"
#include "Content/csv_loader.h"
#include "GameView/resource_image_provider.h"
#include <QImage>
#include "GameData/file_system_io.h"

static int g_failures = 0;

static void check(bool cond, const QString& what) {
    if (cond) {
        qDebug().noquote() << "  [ok ]" << what;
    } else {
        qDebug().noquote() << "  [FAIL]" << what;
        ++g_failures;
    }
}

static bool writeFileAt(const QString& path, const QString& text) {
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly)) return false;
    f.write(text.toUtf8());
    return true;
}

static void testEnginePathServices() {
    QTemporaryDir tmp;
    check(tmp.isValid(), "engine path fixture has a temporary directory");
    if (!tmp.isValid()) return;
    check(QDir(tmp.path()).mkpath("cSv/Sub") && QDir(tmp.path()).mkpath("eRb")
              && QDir(tmp.path()).mkpath("Assets/Nested")
              && QDir(tmp.path()).mkpath("Assets/Empty")
              && QDir(tmp.path()).mkpath("ReSoUrCeS/a") && QDir(tmp.path()).mkpath("SoUnD/Nested"), "create mixed-case game directories");
    const auto put = [&](const QString& path, const QString& text) {
        check(writeFileAt(tmp.filePath(path), text), "write engine fixture " + path);
    };
    put("eRb/Main.ERB", "@SYSTEM_TITLE\nINPUT\n");
    // Distinct keys show that each file was found; one shared key checks precedence.
    put("cSv/_DeFaUlT.CoNfIg", "CaseDefault:default\nCasePriority:default\n");
    put("EmUeRa.CoNfIg", "CaseMain:main\nCasePriority:main\nサブディレクトリを検索する:NO\nValidExtension:txt,log\n");
    put("cSv/_FiXeD.CoNfIg", "CaseFixed:fixed\nCasePriority:fixed\n");
    put("cSv/vArExT.CsV", "SAVE_MAPS,ROOT_MAP\n");
    put("cSv/Sub/vaReXtMore.cSv", "GLOBAL_MAPS,NESTED_MAP\n");
    put("cSv/NotVarExt.csv", "SAVE_MAPS,IMPOSTOR\n");
    put("cSv/OldGameBase.csv", "タイトル,wrong suffix file\n");
    put("Assets/Nested/Data.TXT", "snapshot payload\n");
    put("Assets/Nested/Other.txt", "other\n");
    put("Assets/Nested/Ignore.bin", "binary\n");
    put("SoUnD/Nested/Theme.OGG", "audio fixture\n");
    QImage pixel(2, 2, QImage::Format_ARGB32);
    pixel.fill(Qt::red);
    check(pixel.save(tmp.filePath("ReSoUrCeS/Sheet.PNG")), "write mixed-case resource image");
    put("ReSoUrCeS/a/list.CSV", "DUP,..\\sHeEt.png,0,0,1,1,1,2\n");
    put("ReSoUrCeS/z.CSV", "DUP,sHeEt.png,0,0,1,1,7,8\n");
    EraEngine engine;
    engine.setGameDirectory(tmp.path());
    check(engine.getAudio()->resolveSource("nested\\theme.ogg") == tmp.filePath("SoUnD/Nested/Theme.OGG"),
          "audio resolves names and separators through the shared root tree");
    int offsetX = 0, offsetY = 0;
    check(ResourceImageProvider::spriteOffset("DUP", offsetX, offsetY) && offsetX == 1 && offsetY == 2,
          "resource CSV duplicates preserve the first definition in merged file/directory name traversal");
    ResourceImageProvider imageProvider;
    check(!imageProvider.requestImage("DUP", nullptr, {}).isNull(),
          "resource CSV image source resolves actual-case filename from the shared tree");
    check(!engine.hasError(), "engine loads game with mixed-case CSV/ERB directories");
    check(engine.getConfig("CaseDefault") == "default" && engine.getConfig("CaseMain") == "main"
              && engine.getConfig("CaseFixed") == "fixed" && engine.getConfig("CasePriority") == "fixed",
          "mixed-case default/main/fixed config filenames load with correct precedence");
    check(!engine.searchSubdirectory(), "mixed-case main config controls engine settings");
    const auto& vars = engine.getVariableStorage()->variableConfig();
    check(vars.extensionKeys(false, "MAPS") == QStringList{"ROOT_MAP"}
              && vars.extensionKeys(true, "MAPS") == QStringList{"NESTED_MAP"},
          "mixed-case VarExt loads recursively despite SearchSubdirectory=NO and excludes impostors");
    check(engine.gameBaseData()->title().isEmpty(), "OldGameBase.csv cannot impersonate missing GameBase.csv");
    put("cSv/gAmEbAsE.CsV", "タイトル,real metadata\n");
    engine.reload();
    check(!engine.hasError() && engine.gameBaseData()->title() == "real metadata",
          "mixed-case GameBase.csv loads the real metadata");

    const auto eval = [&](const QString& expression) {
        ExpressionLexer lexer;
        ExpressionParser parser;
        const auto ast = parser.parse(lexer.tokenize(expression, 1));
        check(bool(ast), "parse script expression " + expression);
        return ast ? engine.getExpressionEvaluator()->evaluate(*ast, engine.getVariableStorage()) : QVariant();
    };
    check(eval("LOADTEXT(\"assets/nested/data.txt\")").toString() == "snapshot payload\n",
          "script LOADTEXT reads through case-insensitive tree service");
    check(eval("EXISTFILE(\"assets/nested/DATA.txt\")").toLongLong() == 1
              && eval("EXISTFILE(\"assets/nested\")").toLongLong() == 0
              && eval("EXISTFILE(\"assets/nested/missing.txt\")").toLongLong() == 0,
          "script EXISTFILE restores case and rejects directories/missing files");
    // OUTPUTLOG writes through ConsoleBackend rather than the script file APIs.
    // Its new file must join the same snapshot immediately, without a reload.
    const auto checkOutputLog = [&] {
        check(QFileInfo::exists(tmp.filePath("emuera.log")), "OUTPUTLOG creates the physical log file");
        check(eval("EXISTFILE(\"EMUERA.LOG\")").toLongLong() == 1
                  && stringText(eval("LOADTEXT(\"emuera.log\")")).contains("OUTPUTLOG_TREE_FIXTURE")
                  && eval("ENUMFILES(\".\", \"*.log\")").toLongLong() == 1,
              "OUTPUTLOG file is immediately visible to script exists/read/enumeration");
    };
    engine.getConsole()->printPlain("OUTPUTLOG_TREE_FIXTURE");
    engine.getConsole()->newline();
    engine.getExecutionEngine()->executeLogicalLine(AstBuilder::build(
        "OUTPUTLOG", ScriptPosition("outputlog.ERB", 0, 0), {}));
    checkOutputLog();
    check(QFile::remove(tmp.filePath("emuera.log")), "remove log before testing console command path");
    engine.reload();
    engine.getConsole()->printPlain("OUTPUTLOG_TREE_FIXTURE");
    engine.getConsole()->newline();
    check(engine.executeConsoleCommand("OUTPUTLOG"), "console OUTPUTLOG succeeds");
    checkOutputLog();
    check(eval("ENUMFILES(\"assets/nested\", \"*.txt\")").toLongLong() == 2,
          "script ENUMFILES restores directory case and matches mixed-case extensions");
    QStringList enumerated;
    for (int i = 0; i < 2; ++i)
        enumerated << stringText(eval(QStringLiteral("RESULTS:%1").arg(i)));
    check(enumerated == QStringList({"Assets/Nested/Data.TXT", "Assets/Nested/Other.txt"}),
          "script enumeration returns deterministic game-relative paths with actual spelling");
    check(eval("ENUMFILES(\"assets/missing\")").toLongLong() == -1
              && eval("ENUMFILES(\"assets/nested/data.txt\")").toLongLong() == -1,
          "script ENUMFILES rejects missing directories and file paths with -1");
    check(eval("ENUMFILES(\"assets/empty\")").toLongLong() == 0
              && eval("ENUMFILES(\"assets/nested\", \"*.absent\")").toLongLong() == 0,
          "script ENUMFILES returns zero for an existing empty directory or unmatched pattern");
    check(stringText(eval("RESULTS:0")) == enumerated.at(0)
              && stringText(eval("RESULTS:1")) == enumerated.at(1),
          "failed and empty enumerations preserve previous output slots");
    check(eval("SAVETEXT(\"written\", \"assets/nested/NewDir/Created.txt\")").toLongLong() == 1,
          "script write permits a new nested path under actual-case parents");
    check(eval("LOADTEXT(\"ASSETS/NESTED/newdir/created.TXT\")").toString() == "written"
              && eval("EXISTFILE(\"assets/nested/NEWDIR/CREATED.txt\")").toLongLong() == 1,
          "new script file is immediately readable and discoverable through the tree");
    check(eval("SAVETEXT(\"updated\", \"assets/nested/DATA.txt\")").toLongLong() == 1
              && eval("LOADTEXT(\"Assets/Nested/Data.TXT\")").toString() == "updated"
              && !QFile::exists(tmp.filePath("Assets/Nested/DATA.txt")),
          "script overwrite preserves the original filename case");
    put("Assets/Nested/Late.txt", "external\n");
    check(eval("EXISTFILE(\"Assets/Nested/Late.txt\")").toLongLong() == 0
              && eval("LOADTEXT(\"Assets/Nested/Late.txt\")").toString().isEmpty(),
          "script read and exists keep external file invisible until reload");
    check(eval("ENUMFILES(\"Assets/Nested\", \"*.txt\")").toLongLong() == 2,
          "script enumeration keeps external file invisible until reload");
    engine.reload();
    check(eval("EXISTFILE(\"assets/nested/late.TXT\")").toLongLong() == 1
              && eval("LOADTEXT(\"assets/nested/late.TXT\")").toString() == "external\n",
          "engine reload refreshes script read and exists services");
    check(eval("ENUMFILES(\"assets/nested\", \"*.txt\")").toLongLong() == 3,
          "engine reload refreshes case-insensitive script enumeration");
}

int main(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);

    CsvLoader tables;
    tables.loadContent("iTeM.CsV", "0,first,20\n");
    check(tables.getRowCount("ITEM") == 1 && tables.getString("item", 0, 1) == "first"
              && tables.getValue("ItEm", 0, 2).toInt() == 20,
          "CSV table identity is case-insensitive across every accessor");
    tables.loadContent("ITEM.csv", "0,updated,30\n");
    check(tables.getTableNames() == QStringList{"ITEM"} && tables.getString("item", 0, 1) == "updated",
          "CSV casing variants address one table rather than creating duplicates");
    qDebug() << "FileSystem::resolvePathCase / ErbLoader 大小写回归";
    qDebug() << "=================================================";

    QTemporaryDir tmp;
    if (!tmp.isValid()) {
        qDebug() << "  [FAIL] 无法创建临时目录";
        return 1;
    }

    // 磁盘上真实的大小写：Sub/Foo.ERB
    const QString realDir = tmp.filePath(QStringLiteral("Sub"));
    const QString realFile = tmp.filePath(QStringLiteral("Sub/Foo.ERB"));
    check(QDir(tmp.path()).mkpath(QStringLiteral("Sub")), QStringLiteral("建目录 Sub/"));
    check(writeFileAt(realFile, QStringLiteral("PRINT hello\n")), QStringLiteral("写 Sub/Foo.ERB"));

    const QString wrongDir = tmp.filePath(QStringLiteral("sub"));
    const QString wrongFile = tmp.filePath(QStringLiteral("sub/foo.erb"));

    if (QFileInfo::exists(wrongFile)) {
        qDebug() << "  [info] case-insensitive filesystem: collision-specific checks run separately";
    }

    // ---- 1. 逐段还原：目录名与文件名都要还原 ----
    const QString fixedDir = FileSystem::resolvePathCase(wrongDir);
    check(fixedDir == realDir, QStringLiteral("resolvePathCase 还原目录名 sub -> Sub"));

    const QString fixedFile = FileSystem::resolvePathCase(wrongFile);
    check(fixedFile == realFile, QStringLiteral("resolvePathCase 还原整条路径 sub/foo.erb -> Sub/Foo.ERB"));
    check(QFileInfo::exists(fixedFile), QStringLiteral("还原后的路径确实存在"));

    // ---- 2. 快路径：已经正确时原样返回 ----
    check(FileSystem::resolvePathCase(realFile) == realFile,
          QStringLiteral("已存在的路径原样返回（快路径，不扫目录）"));

    // ---- 3. 不存在的路径：原样返回，交给调用方报「找不到」 ----
    const QString ghost = tmp.filePath(QStringLiteral("nope/Nothing.ERB"));
    check(FileSystem::resolvePathCase(ghost) == ghost,
          QStringLiteral("不存在的路径原样返回（不伪造）"));

    check(FileSystem::getPathWithActualCase(tmp.path(), QStringLiteral("sub/foo.erb")) == realFile,
          QStringLiteral("相对路径包含文件名时返回完整文件路径"));
    check(FileSystem::getPathWithActualCase(tmp.path(), QStringLiteral("sub/missing.erb"))
              == QDir(realDir).filePath(QStringLiteral("missing.erb")),
          QStringLiteral("缺失文件不返回父目录冒充文件"));
    check(writeFileAt(tmp.filePath(QStringLiteral("Sub/foo.erb")), QStringLiteral("PRINT other\n")),
          QStringLiteral("创建仅大小写不同的文件"));
    check(FileSystem::resolvePathCase(realFile) == realFile,
          QStringLiteral("同名异大小写文件存在时精确匹配优先"));

    // ---- 4. 加载入口真的用上了它 ----
    //   ErbLoader::readFileContent 先 resolvePathCase 再读；
    //   修复前这一步在 Linux 上必然读不到 -> loadFile 返回 false。
    ErbLoader loader;
    check(loader.loadFile(wrongFile), QStringLiteral("ErbLoader::loadFile 能用小写路径读到 Sub/Foo.ERB"));

    ErbLoader loader2;
    check(loader2.loadFile(wrongDir + QStringLiteral("/FOO.erb")),
          QStringLiteral("ErbLoader::loadFile 混大小写路径也读得到"));

    // 空路径不能被 QDir 当作工作目录；包装目录不探测其 data 子目录。
    const QString oldCwd = QDir::currentPath();
    check(QDir::setCurrent(tmp.path()), "设置含 ERB 文件的工作目录");
    ErbLoader invalid;
    check(!invalid.loadDirectory(QString()), "同步加载拒绝空路径");
    check(invalid.getLoadedScripts().isEmpty(), "空路径不扫描工作目录");
    int completed = 0;
    QObject::connect(&invalid, &ErbLoader::loadCompleted, [&](bool ok) {
        ++completed;
        check(!ok, "异步无效路径报告失败");
    });
    invalid.loadDirectoryAsync(QString());
    invalid.loadDirectoryAsync(tmp.filePath("missing"));
    check(completed == 2 && !invalid.isLoading(), "异步无效路径立即返回且未启动任务");
    check(invalid.getLoadedScripts().isEmpty(), "异步无效路径不扫描工作目录");

    check(QDir(tmp.path()).mkpath("wrapped/data/CSV"), "创建包装目录 CSV");
    check(QDir(tmp.path()).mkpath("wrapped/data/ERB"), "创建包装目录 ERB");
    check(writeFileAt(tmp.filePath("wrapped/data/ERB/MAIN.ERB"),
                      "@SYSTEM_TITLE\nPRINTL loaded\nINPUT\n"), "写入合法子目录脚本");
    const QString wrapper = tmp.filePath("wrapped");
    for (bool async : {false, true}) {
        EraEngine engine;
        int resultCount = 0;
        QObject::connect(&engine, &EraEngine::scriptsLoaded, [&](bool ok) {
            ++resultCount;
            check(!ok, "游戏路径错误发出 scriptsLoaded(false)");
        });
        if (async) engine.loadAsync(wrapper);
        else engine.setGameDirectory(wrapper);
        // 契约（刀 56 起）：异步装载的完成信号**绝不在发起调用内部同步发出**，
        // 而是投递到下一轮事件循环 —— 否则 `connect(); loadAsync(); loop.exec()`
        // 的调用方会错过信号、永久挂起（目录里没有 ERB 时会真的挂住）。
        // 同步路径（setGameDirectory -> reload）仍是「立即」。这条断言随契约一起改：
        // 旧断言 `路径错误立即报告失败` 钉的正是会挂住调用方的同步发布。
        if (async) {
            check(resultCount == 0 && engine.isLoadingScripts(),
                  "异步错误路径：完成推迟到事件循环（loadAsync 内不同步发出）");
            QCoreApplication::processEvents();   // 处理 singleShot(0)：投递完成
        }
        check(resultCount == 1 && engine.hasError(), "路径错误报告失败（恰好一次）");
        check(engine.getGameDirectory() == wrapper, "不探测或重定向到 data");
        check(engine.getParseTable()->scriptNames().isEmpty(), "错误游戏路径未载入脚本");
        check(!engine.isLoadingScripts(), "错误路径未启动后台装载");
    }
    // 只有直接选择正确的目录才加载；缺少任一必需目录仍失败。
    EraEngine valid;
    valid.setGameDirectory(tmp.filePath("wrapped/data"));
    check(!valid.hasError() && valid.getParseTable()->scriptNames().size() == 1,
          "直接选择 CSV/ERB 所在目录正常装载");
    check(QDir(tmp.path()).mkpath("incomplete/CSV"), "创建缺 ERB 的目录");
    valid.setGameDirectory(tmp.filePath("incomplete"));
    check(valid.hasError() && valid.getParseTable()->scriptNames().isEmpty(),
          "缺 ERB 时失败并清除前一次解析表");
    check(QDir(tmp.path()).mkpath("no-csv/ERB"), "创建缺 CSV 的目录");
    valid.setGameDirectory(tmp.filePath("no-csv"));
    check(valid.hasError() && valid.getParseTable()->scriptNames().isEmpty(),
          "缺 CSV 时失败且不加载 ERB");
    check(QDir::setCurrent(oldCwd), "还原工作目录");

    testEnginePathServices();

    qDebug() << (g_failures == 0 ? "\n全部通过" : "\n有失败");
    return g_failures == 0 ? 0 : 1;
}
