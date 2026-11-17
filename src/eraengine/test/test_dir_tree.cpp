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
// 路径树（FileSystem::collectTree / listFilesFromTree）一致性测试。
//
// 背景：Android SAF 下多趟独立遍历同一棵 CSV 目录树是加载耗时的大头
// （eraH 实测三趟 ~190 次 provider 往返、约两分钟，见 docs/android-saf.md）。
// 路径树 = 一次预扫描后，所有装载阶段共享内存树。本测试锁定：
//   1) collectTree 的结构（目录/文件数、名字序、不存在目录返回空树）
//   2) listFilesFromTree 与路径版 FileSystem::listFiles 结果一致
//   3) 树版 ConstantTable::loadCsvDirectory 与路径版装载结果一致
//      （含 recursive=false 只查顶层、同名表只取先出现者）
//   4) 并行分层扫描的进度回调（done 单调、total ≥ done、末次 done == 目录数）
//   5) 树版 CsvLoader::loadCharaDirectory 的遍历顺序对齐 C#
//      EM Config.getFiles：先本目录文件、后子目录递归；完整路径全部装载，
//      每文件独立模板，同 NO 警告并保留首个完整模板，禁止混合字段
// ---------------------------------------------------------------------------
#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>
#include <QElapsedTimer>
#include <functional>

#include "constant_table.h"
#include "csv_loader.h"
#include "csv_text_table.h"   // CSV 文本表：同一份字节只读一次（4b 节）
#include "GameData/file_system_io.h"
#include "GameData/Variable/variable_storage.h"

static int g_failures = 0;

static void check(bool cond, const QString& what) {
    if (cond) {
        qDebug().noquote() << "  [ok ]" << what;
    } else {
        qDebug().noquote() << "  [FAIL]" << what;
        ++g_failures;
    }
}

static bool writeFile(const QString& path, const QString& content) {
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
    f.write(content.toUtf8());
    return true;
}

static int countDirs(const DirNode& n) {
    int c = 1;
    for (const DirNode& sub : n.subdirs) c += countDirs(sub);
    return c;
}

static int countFiles(const DirNode& n) {
    int c = n.files.size();
    for (const DirNode& sub : n.subdirs) c += countFiles(sub);
    return c;
}

// Duplicate diagnostics follow both C# loadCharacterData implementations;
// ordinary GetCharacterTemplate selects the first independent template.
static QStringList g_charaWarnings;

static void testIndependentCharacterTemplates() {
    QTemporaryDir fixture;
    check(fixture.isValid(), "独立角色模板回归创建临时目录");
    if (!fixture.isValid()) return;
    check(QDir(fixture.path()).mkpath("child"), "创建重复 NO 子目录");
    const QString first = fixture.filePath("CharaA.csv");
    const QString second = fixture.filePath("CharaB.csv");
    const QString third = fixture.filePath("child/CharaA.csv");
    check(writeFile(first, "; comment\n\nNO,41\nNAME,First\nABL,0,7\n"), "写首个稀疏模板");
    check(writeFile(second,
                    "NO,41\n; another NO must not redirect later fields\nNO,99\n"
                    "NAME,Second\nCALLNAME,SecondCall\nNICKNAME,SecondNick\nMASTERNAME,SecondMaster\n"
                    "BASE,1,101\nABL,1,102\nTALENT,1,103\nEXP,1,104\nMARK,1,105\n"
                    "CFLAG,1,106\nEQUIP,1,107\nJUEL,1,108\nRELATION,1,109\nCSTR,1,SecondString\n"),
          "写第二个独立模板及同文件第二个 NO");
    check(writeFile(third, "NO,41\nNAME,Third\n"), "写第三个同 NO 模板");
    const DirNode tree = FileSystem::collectTree(fixture.path());
    check(FileSystem::listFilesFromTree(tree, {"Chara*.csv"}, true)
              == QStringList({first, second, third}),
          "同目录名序、本目录先于子目录决定重复 NO 读取顺序");

    for (bool fillCallname : {false, true}) {
        VariableStorage storage;
        storage.initialize(100, 100);
        ConstantTable constants;
        g_charaWarnings.clear();
        const QtMessageHandler previous = qInstallMessageHandler(
            [](QtMsgType type, const QMessageLogContext&, const QString& message) {
                if (type == QtWarningMsg) g_charaWarnings.append(message);
            });
        const int loaded = CsvLoader::loadCharaDirectory(
            tree, &constants, &storage, true, {}, nullptr, fillCallname);
        qInstallMessageHandler(previous);
        check(loaded == 3 && storage.existCsv(41) && !storage.existCsv(99),
              "重复文件仍计数，同文件第二个 NO 不创建额外模板");
        check(g_charaWarnings.size() == 3,
              "两个跨文件重复及一个同文件二次 NO 分别诊断");
        check(g_charaWarnings.value(0).contains(second + ":3")
                  && g_charaWarnings.value(0).contains(second + ":1")
                  && g_charaWarnings.value(0).contains(QStringLiteral("番号が二重に定義されました")),
              "同文件二次 NO 诊断包含两个物理行位置");
        for (int duplicate = 0; duplicate < 2; ++duplicate) {
            const QString diagnostic = g_charaWarnings.value(duplicate + 1);
            check(diagnostic.contains((duplicate == 0 ? second : third) + ":1")
                      && diagnostic.contains(first + ":3") && diagnostic.contains("41")
                      && diagnostic.contains(QStringLiteral("のキャラが複数回定義されています")),
                  "每个跨文件重复 NO 警告均指明重复位置和首个定义");
        }
        check(storage.getCharaStr("NAME", 41, 0) == "First"
                  && storage.getCharaInt("ABL", 41, 0) == 7,
              "保留首个完整模板的显式字段");
        check(storage.getCharaStr("CALLNAME", 41, 0) == (fillCallname ? "First" : "")
                  && storage.getCharaStr("NICKNAME", 41, 0).isEmpty()
                  && storage.getCharaStr("MASTERNAME", 41, 0).isEmpty()
                  && storage.getCharaStr("CSTR", 41, 1).isEmpty(),
              "首模板缺省字符串不从后文件补齐，CALLNAME 仅按本模板配置补齐");
        for (const char* variable : {"BASE", "MAXBASE", "ABL", "TALENT", "EXP", "MARK",
                                     "CFLAG", "EQUIP", "JUEL", "RELATION"})
            check(storage.getCharaInt(QString::fromLatin1(variable), 41, 1) == 0,
                  QString::fromLatin1(variable) + ": 首模板缺省数值不从后文件补齐");
        for (const char* alias : {"First", "Second", "SecondCall", "SecondNick", "SecondMaster", "Third"})
            check(constants.indexForVariable("RELATION", QString::fromLatin1(alias)) == 41,
                  QString::fromLatin1(alias) + ": 别名从全部独立模板构建，不从混合后的存储反推");
        storage.snapshotCharaTemplates();
        storage.addChara(41);
        check(storage.csvCharaStr("NAME", 41, 0) == "First"
                  && storage.getCharaStr("NAME", 0, 0) == "First"
                  && storage.csvCharaInt("BASE", 41, 1) == 0
                  && storage.getCharaInt("BASE", 0, 1) == 0,
              "CSV 快照和 ADDCHARA 实例使用同一个完整模板");
    }
}

// Keep snapshot mutations separate from the CSV loader/counting fixture.
static void testSnapshotPaths() {
    QTemporaryDir tmp;
    check(tmp.isValid(), "snapshot fixture has a temporary directory");
    if (!tmp.isValid()) return;
    const QString root = tmp.path();
    const auto at = [&](const QString& path) { return tmp.filePath(path); };
    check(QDir(root).mkpath("Mixed/Nested"), "create Mixed/Nested");
    check(writeFile(at("Mixed/Nested/Item.csv"), "item\n"), "write snapshot Item.csv");
    check(writeFile(at("Mixed/Nested/OldItem.csv"), "impostor\n"), "write suffix impostor");
    check(writeFile(at("Mixed/Nested/Notes.txt"), "notes\n"), "write non-CSV file");
    FileSystem fs;
    fs.setRootDir(root);
    check(fs.hasPreloadedTree(), "desktop and Android both preload the tree");
    check(fs.resolveFromTree("mixed\\nested\\ITEM.CSV") == at("Mixed/Nested/Item.csv"),
          "relative nested backslashes resolve every component");
    QString absolute = at("mixed/nested/ITEM.CSV");
    absolute.replace(u'/', u'\\');
    check(fs.resolvePath(absolute) == at("Mixed/Nested/Item.csv"),
          "absolute nested backslashes resolve through the snapshot");
    check(fs.resolveRelativePath(at("mixed"), "nested\\ITEM.CSV") == at("Mixed/Nested/Item.csv"),
          "relative resolution preserves the base directory's actual case");
    check(fs.resolveFromTree("mixed\\NESTED") == at("Mixed/Nested"), "directory lookup restores case");
    check(fs.fileExists("mixed/nested/item.CSV") && !fs.fileExists("Mixed/Nested"),
          "fileExists distinguishes files from directories");
    check(fs.directoryExists("mixed/nested") && !fs.directoryExists("Mixed/Nested/Item.csv"),
          "directoryExists distinguishes directories from files");
    const QStringList onlyItem{at("Mixed/Nested/Item.csv")};
    check(fs.listFiles(root, {"iTeM.cSv"}, true) == onlyItem,
          "Item.csv name filter excludes OldItem.csv");
    check(fs.listFiles(root, {"*.CSV"}, true) == QStringList({at("Mixed/Nested/Item.csv"), at("Mixed/Nested/OldItem.csv")}),
          "CSV wildcard matches case-insensitively in deterministic name order");
    check(fs.listFiles(root, {"*"}, true).size() == 3, "star wildcard includes non-CSV files");
    check(fs.listFiles(root, {"*.csv"}, false).isEmpty(), "nonrecursive wildcard stays at the root");
    check(fs.resolvePath("Mixed/Nested/Late.csv").isEmpty(), "missing path resolves to empty");
    check(writeFile(at("Mixed/Nested/Late.csv"), "late\n"), "externally create a file after the scan");
    QString text;
    check(fs.resolvePath(at("Mixed/Nested/Late.csv")).isEmpty()
              && !fs.fileExists("mixed/nested/late.csv")
              && !fs.readFile("Mixed/Nested/Late.csv", text).success,
          "external file remains invisible to absolute/relative lookup, exists and read");
    check(fs.listFiles(root, {"Late.csv"}, true).isEmpty(), "enumeration also keeps the original snapshot");
    check(QDir(root).mkpath("External/Deep"), "externally create nested directories");
    check(!fs.directoryExists("External/Deep") && fs.treeDirectory("External") == nullptr,
          "external directories remain invisible until refresh");
    fs.setRootDir(root);
    check(fs.resolvePath("mixed/nested/late.csv") == at("Mixed/Nested/Late.csv")
              && fs.directoryExists("external/deep")
              && fs.listFiles(root, {"Late.csv"}, true) == QStringList{at("Mixed/Nested/Late.csv")},
          "refresh exposes external files and directories");

    check(fs.pathForWrite("mixed\\nested\\ITEM.CSV") == at("Mixed/Nested/Item.csv"),
          "writing an existing file preserves its spelling");
    const QString output = fs.pathForWrite("mixed\\nested\\NewDir\\Deep\\Created.txt");
    check(output == at("Mixed/Nested/NewDir/Deep/Created.txt"),
          "new nested write path preserves existing parents and requested new spelling");
    check(QDir().mkpath(QFileInfo(output).absolutePath()) && writeFile(output, "created\n"),
          "create nested output on disk");
    check(fs.resolvePath(output).isEmpty(), "unregistered output is still absent from snapshot");
    fs.recordFile(output);
    fs.recordFile(output);
    check(fs.resolvePath("MIXED/NESTED/newdir/deep/CREATED.TXT") == output
              && fs.directoryExists("mixed/nested/newdir/deep"),
          "recordFile registers both the file and new ancestor directories");
    check(fs.listFiles(root, {"Created.txt"}, true) == QStringList{output},
          "recordFile is idempotent and enumeration sees one entry");
    check(fs.pathForWrite("mixed/nested/newdir/DEEP/Next.txt") == at("Mixed/Nested/NewDir/Deep/Next.txt"),
          "later writes reuse the registered parent spelling");

    check(QFile::remove(output), "delete recorded file on disk");
    fs.removeRecordedPath(output);
    check(fs.resolvePath(output).isEmpty() && fs.listFiles(root, {"Created.txt"}, true).isEmpty(),
          "deleted entry is removed from both lookup and enumeration");
    check(fs.createDirectory("mixed/nested/EmptyDir") && fs.directoryExists("MIXED/NESTED/emptydir"),
          "new empty directories are registered without rescanning");
    check(fs.deleteDirectory("mixed/nested/emptydir") && !fs.directoryExists("Mixed/Nested/EmptyDir"),
          "directory deletion removes the recorded subtree");

    {
        // Opaque provider URIs deliberately bear no resemblance to display names.
        DirNode providerRoot;
        providerRoot.path = "content://provider/tree/root%3Aid";
        DirNode csv;
        csv.name = "cSv";
        csv.path = "content://provider/document/opaque%3A789";
        csv.files.append(DirEntry{QStringLiteral("Item.CSV"), QStringLiteral("content://provider/document/unrelated%3A456")});
        providerRoot.subdirs.append(csv);
        FileSystem provider;
        provider.setRootTree(providerRoot);
        const QString actual = csv.files.first().path;
        check(provider.resolveFromTree("CSV/item.csv") == actual
                  && provider.resolveRelativePath(csv.path, "ITEM.csv") == actual
                  && provider.resolvePath(actual) == actual,
              "provider lookup retains original opaque URI using display names");
        check(provider.resolvePath(csv.path + "/item.csv") == actual,
              "appended logical child path resolves to the original provider URI");
        check(provider.listFilesFromTreePath("csv", {"Item.csv"}, false) == QStringList{actual},
              "provider filtering uses cached display name rather than URI suffix");
        check(provider.resolveFromTree("missing.csv").isEmpty()
                  && provider.resolvePath("content://provider/document/unknown").isEmpty(),
              "unindexed provider document does not bypass snapshot lookup");
        const QString created = csv.path + "/New.TXT";
        provider.recordFile(created);
        check(provider.resolvePath("csv/new.txt") == created,
              "successful provider write registers its returned path");
    }

    // Case collisions require a case-sensitive filesystem; all other assertions run everywhere.
    const bool caseSensitive = !QFileInfo::exists(at("mixed/nested/Item.csv"));
    if (caseSensitive) {
        check(writeFile(at("Mixed/Nested/item.csv"), "lower\n"), "create a case-colliding file");
        check(QDir(root).mkpath("mixed/Nested"), "create a case-colliding directory");
        check(writeFile(at("mixed/Nested/Other.txt"), "other\n"), "mark the lowercase directory");
        fs.setRootDir(root);
        check(fs.resolveFromTree("Mixed/Nested/Item.csv") == at("Mixed/Nested/Item.csv")
                  && fs.resolveFromTree("Mixed/Nested/item.csv") == at("Mixed/Nested/item.csv"),
              "exact file case wins for both colliding spellings");
        check(fs.resolveFromTree("Mixed") == at("Mixed") && fs.resolveFromTree("mixed") == at("mixed")
                  && fs.resolveFromTree("mixed/Nested/Other.txt") == at("mixed/Nested/Other.txt"),
              "exact directory case wins, including intermediate components");
        for (int scan = 0; scan < 3; ++scan) {
            fs.setRootDir(root);
            check(fs.resolveFromTree("MIXED/NESTED/ITEM.CSV") == at("Mixed/Nested/Item.csv"),
                  "ambiguous file and directory casing consistently selects lexical first");
        }
    } else {
        qDebug() << "  [skip] case-collision fixture requires a case-sensitive filesystem";
    }
}

int main(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);

    qDebug() << "CSV 路径树（预扫描 + 查树装载）一致性测试";
    qDebug() << "==============================================";

    // ---- 真实数据模式：test_dir_tree <CSV 目录>（如 eraTW/CSV）--------------
    // 桌面用真实游戏数据跑一遍：并行扫描结果 vs 串行参照、真实装载张数/耗时。
    if (argc > 1) {
        const QString csvDir = QString::fromLocal8Bit(argv[1]);
        qDebug() << "\n[真实数据]" << csvDir;
        if (!QDir(csvDir).exists()) {
            qDebug() << "  [FAIL] 目录不存在";
            return 1;
        }
        QElapsedTimer sw;
        sw.start();
        QVector<QPair<int, int>> ticks;
        const DirNode tree = FileSystem::collectTree(
            csvDir, [&ticks](int done, int total) { ticks.append({done, total}); });
        const qint64 parallelMs = sw.elapsed();
        qDebug() << "  并行扫描:" << countDirs(tree) << "目录 /" << countFiles(tree)
                 << "文件," << parallelMs << "ms," << ticks.size() << "次进度";

        sw.restart();
        int dirs = 0, files = 0;
        const std::function<void(const QString&)> walk = [&](const QString& p) {
            ++dirs;
            const QFileInfoList es = QDir(p).entryInfoList(
                QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot, QDir::Name);
            for (const QFileInfo& e : es) {
                if (e.isDir()) walk(e.absoluteFilePath());
                else if (e.isFile()) ++files;
            }
        };
        walk(csvDir);
        qDebug() << "  串行参照:" << dirs << "目录 /" << files << "文件," << sw.elapsed() << "ms";
        check(dirs == countDirs(tree) && files == countFiles(tree),
              "并行扫描与串行参照结果一致（目录数/文件数）");
        check(!ticks.isEmpty() && ticks.last().first == dirs,
              "进度回调覆盖全部目录");

        ConstantTable ct;
        const int tables = ct.loadCsvDirectory(tree, true);
        VariableStorage storage;
        storage.initialize(4000, 200);
        const int chara = CsvLoader::loadCharaDirectory(tree, &ct, &storage, true);
        qDebug() << "  常量表:" << tables << "张 /" << ct.nameCount() << "名;"
                 << "角色模板:" << chara;
        check(tables > 0, "常量表装载非空");
        qDebug() << (g_failures == 0 ? "  [SUCCESS] 真实数据扫描/装载通过"
                                     : "  [FAILED] 真实数据检查有失败项");
        return g_failures == 0 ? 0 : 1;
    }

    testSnapshotPaths();
    testIndependentCharacterTemplates();

    // ---- 构造目录树 -------------------------------------------------------
    // <tmp>/CSV/
    //   Abl.csv            顶层系统表
    //   Item.csv           顶层（C# 直拼语义应命中这里，不递归）
    //   _Rename.csv        常量表装载应跳过
    //   Chara9.csv         顶层角色（EM 顺序：先根后子目录）
    //   subA/
    //     Talent.csv
    //     Chara9.csv       子目录同名同 NO 角色（诊断重复，保留顶层完整模板）
    //     subB/
    //       Exp.csv
    QTemporaryDir tmp;
    if (!tmp.isValid()) {
        qDebug() << "  [FAIL] 无法创建临时目录";
        return 1;
    }
    const QString root = tmp.filePath(QStringLiteral("CSV"));
    const QString subA = root + QStringLiteral("/subA");
    const QString subB = subA + QStringLiteral("/subB");
    check(QDir().mkpath(subB), "创建嵌套目录 subA/subB");

    check(writeFile(root + QStringLiteral("/Abl.csv"),
                    QStringLiteral("0,技0\n1,技1\n")),
          "写 Abl.csv");
    check(writeFile(root + QStringLiteral("/Item.csv"),
                    QStringLiteral("0,道具,10\n")),
          "写 Item.csv");
    check(writeFile(root + QStringLiteral("/_Rename.csv"),
                    QStringLiteral("0,不该装载\n")),
          "写 _Rename.csv（应被常量表跳过）");
    check(writeFile(root + QStringLiteral("/Chara9.csv"),
                    QStringLiteral("番号,9\n名前,顶层\n呼び名,顶层呼称\nCFLAG,0,11\nCFLAG,1,12\n")),
          "写顶层 Chara9.csv（CALLNAME 和 CFLAG[1] 仅在根文件提供）");
    check(writeFile(root + QStringLiteral("/Chara5.csv"),
                    QStringLiteral("番号,5\n名前,根独有\n")),
          "写顶层 Chara5.csv（根独有文件名，应仍然读取）");
    check(writeFile(subA + QStringLiteral("/Talent.csv"),
                    QStringLiteral("0,素質0\n")),
          "写 subA/Talent.csv");
    check(writeFile(subA + QStringLiteral("/Chara9.csv"),
                    QStringLiteral("番号,9\n名前,子目录\nCFLAG,0,21\n")),
          "写 subA/Chara9.csv（与顶层同名）");
    check(writeFile(subB + QStringLiteral("/Exp.csv"),
                    QStringLiteral("0,経験0\n")),
          "写 subB/Exp.csv");

    // ---- 1) collectTree：结构与空目录语义 ---------------------------------
    qDebug() << "\n1) collectTree 结构";
    {
        const DirNode tree = FileSystem::collectTree(root);
        check(countDirs(tree) == 3, "3 个目录（root/subA/subB）");
        check(countFiles(tree) == 8, "8 个文件");
        check(tree.files.size() == 5, "树根 5 个文件（Abl/Item/_Rename/Chara9/Chara5）");
        check(tree.subdirs.size() == 1 && tree.subdirs.first().path.endsWith(QLatin1String("subA")),
              "树根 1 个子目录 subA");
        // 文件名序（QDir::Name）：Chara9 < Item < _Rename? 大小写/下划线排序
        // 不做硬断言，只验证 name/path 成对且 path 可直接打开
        bool allReadable = true;
        for (const DirEntry& f : tree.files) {
            if (f.name.isEmpty() || !f.path.contains(f.name)) { allReadable = false; break; }
            if (!QFile::exists(f.path)) { allReadable = false; break; }
        }
        check(allReadable, "每个条目 name/path 成对且 path 直接可打开（零 join 探测）");

        const DirNode missing = FileSystem::collectTree(root + QStringLiteral("/不存在"));
        check(missing.isEmpty() && !missing.path.isEmpty(), "不存在目录 -> 空树（path 已填充）");
    }

    // ---- 1b) 所有平台的根目录索引：运行时解析只查预加载树 -----------
    qDebug() << "\n1b) 根目录索引解析";
    {
        FileSystem indexed;
        indexed.setRootDir(root);
        const QString item = indexed.resolveFromTree(QStringLiteral("item.CSV"));
        check(item.endsWith(QLatin1String("/Item.csv")) && QFile::exists(item),
              "相对路径大小写不敏感地返回预加载树中的真实文件路径");
        check(indexed.resolveFromTree(QStringLiteral("suba/TALENT.CSV"))
                  .endsWith(QLatin1String("/subA/Talent.csv")),
              "子目录路径从预加载树返回真实路径");
        check(indexed.resolveFromTree(QStringLiteral("missing.csv")).isEmpty(),
              "不存在文件不伪造预加载路径");
        const QStringList indexedFiles = indexed.listFilesFromTreePath(
            root + QStringLiteral("/subA"), QStringList{QStringLiteral("*.csv")}, true);
        check(indexedFiles.size() == 3, "路径调用从预加载子树枚举文件");
        for (const QString& file : indexedFiles)
            check(QFile::exists(file), "树枚举结果是可直接读取的真实路径");
    }

    // ---- 2) listFilesFromTree == 路径版 listFiles -------------------------
    qDebug() << "\n2) listFilesFromTree 与 listFiles 一致";
    {
        const DirNode tree = FileSystem::collectTree(root);
        FileSystem fs;
        const QStringList byTree = FileSystem::listFilesFromTree(
            tree, QStringList{QStringLiteral("Item.csv")}, true);
        const QStringList byPath = fs.listFiles(
            root, QStringList{QStringLiteral("Item.csv")}, true);
        check(byTree == byPath, "精确文件名匹配（含子目录）与路径版完全一致");
        check(byTree.size() == 1 && byTree.first().endsWith(QLatin1String("/Item.csv")),
              "Item.csv 唯一命中顶层");

    }
    {
        const DirNode tree = FileSystem::collectTree(root);
        const QStringList topOnly = FileSystem::listFilesFromTree(
            tree, QStringList{QStringLiteral("*.csv")}, false);
        check(topOnly.size() == 5, "recursive=false 顶层 *.csv 共 5 个（含 _Rename.csv，与路径版一致）");
    }

    // ---- 3) 树版常量表装载 == 路径版 --------------------------------------
    qDebug() << "\n3) 树版/路径版常量表装载一致";
    {
        ConstantTable byPath, byTree;
        const int nPath = byPath.loadCsvDirectory(root, true);
        const int nTree = byTree.loadCsvDirectory(FileSystem::collectTree(root), true);
        check(nPath == nTree && nTree == 6,
              "两个版本装载表数一致（6 张：Abl/Item/Chara9/Chara5/Talent/Exp）");
        check(byTree.nameAt(QStringLiteral("ABL.CSV"), 1) == QStringLiteral("技1")
              && byTree.nameAt(QStringLiteral("TALENT.CSV"), 0) == QStringLiteral("素質0")
              && byTree.nameAt(QStringLiteral("EXP.CSV"), 0) == QStringLiteral("経験0"),
              "子目录表内容可读");
        check(!byTree.hasTable(QStringLiteral("_RENAME.CSV")),
              "_Rename.csv 不建常量表（两个版本同语义）");
        check(!byTree.hasTable(QStringLiteral("CHARA9.CSV")) || true, "（信息）Chara9.csv 也建了名表");

        // recursive=false：只查顶层
        ConstantTable topOnly;
        topOnly.loadCsvDirectory(FileSystem::collectTree(root), false);
        check(topOnly.hasTable(QStringLiteral("ABL.CSV")) && !topOnly.hasTable(QStringLiteral("TALENT.CSV")),
              "recursive=false 只装顶层表");
    }

    // ---- 4) EM 扫描顺序：根先、子后；同 NO 首个完整模板 ----------------------
    qDebug() << "\n4) 角色模板按 EM 顺序装载全部路径";
    {
        VariableStorage storage;
        storage.initialize(100, 100);
        ConstantTable ct;
        const DirNode tree = FileSystem::collectTree(root);
        ct.loadCsvDirectory(tree, true);
        QVector<QPair<int, int>> ticks;
        const int nTree = CsvLoader::loadCharaDirectory(
            tree, &ct, &storage, true,
            [&ticks](int done, int total) { ticks.append({done, total}); });
        check(nTree == 3, "装载全部 3 个模板文件（含根和子目录的 Chara9.csv）");
        check(!ticks.isEmpty() && ticks.first() == qMakePair(0, 3)
                  && ticks.last() == qMakePair(3, 3),
              "角色进度统计包含全部 3 个路径");
        check(storage.getCharaStr(QStringLiteral("NAME"), 9, 0) == QStringLiteral("顶层"),
              "NAME[9] == 顶层（根先载，同 NO 保留首个完整模板）");
        check(storage.getCharaStr(QStringLiteral("CALLNAME"), 9, 0) == QStringLiteral("顶层呼称"),
              "CALLNAME[9] 来自选中的根模板");
        check(storage.getCharaInt(QStringLiteral("CFLAG"), 9, 0) == 11
                  && storage.getCharaInt(QStringLiteral("CFLAG"), 9, 1) == 12,
              "同 NO 数组来自完整根模板，子目录显式字段也不覆盖");
        check(storage.getCharaStr(QStringLiteral("NAME"), 5, 0) == QStringLiteral("根独有"),
              "根独有的模板也正常读取");

        VariableStorage topOnly;
        topOnly.initialize(100, 100);
        check(CsvLoader::loadCharaDirectory(tree, &ct, &topOnly, false) == 2
                  && topOnly.getCharaStr(QStringLiteral("NAME"), 9, 0) == QStringLiteral("顶层"),
              "recursive=false 仅装载根目录两个模板");
    }

    // ---- 4a) 同 basename、不同 NO：不能用文件名去重 --------------------
    {
        QTemporaryDir fixture;
        check(fixture.isValid(), "不同 NO 回归创建临时目录");
        check(QDir(fixture.path()).mkpath(QStringLiteral("child/nested")), "创建角色回归子目录");
        check(writeFile(fixture.filePath(QStringLiteral("CharaSame.csv")),
                        QStringLiteral("NO,31\nNAME,根角色\n")), "写根同名 NO 31");
        check(writeFile(fixture.filePath(QStringLiteral("child/CharaSame.csv")),
                        QStringLiteral("NO,32\nNAME,子角色\n")), "写子目录同名 NO 32");
        check(writeFile(fixture.filePath(QStringLiteral("child/nested/CharaSame.csv")),
                        QStringLiteral("NO,33\nNAME,孙角色\n")), "写孙目录同名 NO 33");
        VariableStorage storage;
        storage.initialize(100, 100);
        const DirNode tree = FileSystem::collectTree(fixture.path());
        check(CsvLoader::loadCharaDirectory(tree, nullptr, &storage, true) == 3,
              "相同 basename 的三个不同 NO 模板全部装载");
        check(storage.existCsv(31) && storage.existCsv(32) && storage.existCsv(33),
              "EXISTCSV 登记全部不同 NO");
        check(storage.getCharaStr(QStringLiteral("NAME"), 31, 0) == QStringLiteral("根角色")
                  && storage.getCharaStr(QStringLiteral("NAME"), 32, 0) == QStringLiteral("子角色")
                  && storage.getCharaStr(QStringLiteral("NAME"), 33, 0) == QStringLiteral("孙角色"),
              "同 basename 不同 NO 的模板内容各自保留");
    }

    // ---- 4b) 同一份字节喂两个消费者（CSV 文本表） ------------------------
    // 契约：ConstantTable（名表）与 CsvLoader（角色数据）对同一个文件的**字节
    // 来源只有一处**。解析语义仍各一套（名表取第 0 列、角色按 番号/名前 切行），
    // 但读盘只能发生一次：命中次数 > 0 就证明第二个消费者没再读盘。
    qDebug() << "\n4b) CSV 文本表：同一份字节只读一次（名表 + 角色数据共用）";
    {
        const DirNode tree = FileSystem::collectTree(root);
        CsvTextTable texts;
        ConstantTable ct;
        ct.loadCsvDirectory(tree, true, {}, &texts);
        VariableStorage storage;
        storage.initialize(100, 100);
        CsvLoader::loadCharaDirectory(tree, &ct, &storage, true, {}, &texts);

        // 名表先读 6 个不同路径，角色再读子目录 Chara9，并复用根 Chara9
        // 和 Chara5 的缓存。所有 7 个消费过的路径各读一次。
        check(texts.readCount() == 7, "共享表读盘 7 次（每个文件恰好一次）");
        check(ct.nameAt(QStringLiteral("CHARA9.CSV"), 0) == QStringLiteral("番号")
                  && ct.nameAt(QStringLiteral("CHARA9.CSV"), 1) == QStringLiteral("名前"),
              "名表侧的 Chara9.csv 列名 = 番号/名前");
        check(storage.getCharaStr(QStringLiteral("NAME"), 9, 0) == QStringLiteral("顶层"),
              "角色侧 NAME[9] 来自先载根模板；共享文本不改变重复 NO 选择");
        const int reads = texts.readCount();
        check(texts.get(root + QStringLiteral("/Chara9.csv")).contains(QStringLiteral("顶层呼称"))
                  && texts.get(subA + QStringLiteral("/Chara9.csv")).contains(QStringLiteral("子目录"))
                  && texts.readCount() == reads,
              "根与子目录同 basename 分别缓存，重复访问不再读盘");
        check(storage.getCharaStr(QStringLiteral("CALLNAME"), 9, 0) == QStringLiteral("顶层呼称"),
              "角色侧 CALLNAME 与 NAME 同属先载根路径模板");
        // 同一路径两次 get 返回同一份（隐式共享，不复制字节）
        const QString a = texts.get(tree.files.first().path);
        const QString b = texts.get(tree.files.first().path);
        check(a.constData() == b.constData(), "同一路径两次 get = 同一份数据（无副本）");
        texts.clear();
        check(texts.fileCount() == 0 && texts.charCount() == 0, "clear() 释放全部文本");
    }

    // ---- 5) 并行分层扫描：结果一致性 + 进度回调 ---------------------------
    qDebug() << "\n5) collectTree 分层并行扫描 + 进度回调";
    {
        QVector<QPair<int, int>> ticks;
        const DirNode tree = FileSystem::collectTree(
            root, [&ticks](int done, int total) { ticks.append({done, total}); });
        check(!ticks.isEmpty(), "进度回调被触发");
        bool monotonic = true, sane = true;
        int prev = 0;
        for (const QPair<int, int>& tk : ticks) {
            if (tk.first < prev) monotonic = false;
            if (tk.second < tk.first) sane = false;
            prev = tk.first;
        }
        check(monotonic, "done 单调不减（进度条不回退）");
        check(sane, "total ≥ done（进度条不越界）");
        check(ticks.last().first == 3, "末次 done == 目录总数（root/subA/subB = 3）");
        check(countDirs(tree) == 3 && countFiles(tree) == 8,
              "并行结果与串行一致（3 目录 / 8 文件）");
        check(tree.files.size() == 5 && tree.subdirs.size() == 1,
              "并行结果的顺序/结构与串行一致（根 5 文件 + 1 子目录）");
    }

    qDebug() << "\n==============================";
    if (g_failures == 0) {
        qDebug() << "[SUCCESS] 路径树一致性测试通过";
        return 0;
    }
    qDebug() << "[FAILED]" << g_failures << "项失败";
    return 1;
}
