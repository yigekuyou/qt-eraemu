// SPDX-License-Identifier: GPL-3.0-or-later
//
// 统一 ctest 入口 —— 一个 CTest 条目跑完所有脚本级检查。
//
// 背景：脚本级断言此前散在两处，`ctest` 里只看得到 32 个场景条目和两个 python
// 条目，而 `test/*.py` 的文档闸门（doc_smoke / 章节一致性 / 覆盖率 / 夹具角色 /
// 已知缺陷 / 示例注解 / 扩展清单 example_ext）**根本不在 ctest 里**，只能手工敲。这里把它们收成一个
// 可执行、一个 ctest 条目：
//
//   ctest -R test_unified
//   ./test_unified --list            # 列出所有子任务
//   ./test_unified --only doc        # 只跑名字含 "doc" 的
//   ./test_unified --scene 27        # 只跑一个场景（进程内）
//   ./test_unified --check-groups    # 只做清单/菜单/分派一致性
//   ./test_unified --emit-scene 21   # 单跑并打印原始输出（文档实测通路）
//   ./test_unified -j 4              # 并行（脚本闸门之间互不共享目录）
//
// 两类子任务：
//   · 场景：**本进程**直接持有 local::test_cli（test_cli.cpp 的会话类）逐场景
//     驱动引擎，断言按 run_example.sh 的原口径逐条判（渲染自检、完成记录、
//     负向夹具、xfail 登记）。不起 bash、不起子进程。
//   · 脚本闸门：python3 子进程（文档闸门、夹具角色、已知缺陷）。它们只读仓库
//     文本，没有引擎状态，留在 python 里更省事。
//
// 历史：场景此前由 test/run_example.sh + test/example_groups.py 驱动，
// 一个场景一个 test_cli 子进程。会话类进本进程后：
//   · 屏幕/输入/命令三条通道不再需要 D-Bus 中转（原来靠 --dbus + QDBusInterface）；
//   · 场景清单与分派一致性检查（--check-groups）并入 --check-groups 子任务；
//   · 运行器协议（场景号合法性与终态闸门）并入 runner_contract 子任务。

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHash>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QSet>
#include <QStringList>
#include <QTemporaryDir>
#include <QTextStream>
#include <QVector>

#include <functional>
#include <iostream>
#include <optional>
#include <sstream>

#include "test_cli.h"

namespace {

QTextStream out(stdout);
QTextStream err(stderr);

// ---------------------------------------------------------------------------
// 子任务模型
// ---------------------------------------------------------------------------

struct Result {
    QString name;
    bool ok = false;
    bool skipped = false;
    qint64 ms = 0;
    QString note;
    QString tail;          // 失败时回显的尾部
};

using Job = std::function<Result()>;

struct NamedJob {
    QString name;
    Job run;
};

QString tailOf(const QString& text, int lines = 25) {
    const QStringList all = text.split('\n', Qt::SkipEmptyParts);
    return all.mid(qMax(0, all.size() - lines)).join('\n');
}

// ---------------------------------------------------------------------------
// 输出捕获：引擎把屏幕帧写 std::cout；场景断言按行读它。
// ---------------------------------------------------------------------------
class StdoutCapture {
public:
    StdoutCapture() : m_old(std::cout.rdbuf(m_buffer.rdbuf())) {}
    ~StdoutCapture() { std::cout.rdbuf(m_old); }
    StdoutCapture(const StdoutCapture&) = delete;
    StdoutCapture& operator=(const StdoutCapture&) = delete;
    QString text() const { return QString::fromStdString(m_buffer.str()); }

private:
    std::ostringstream m_buffer;
    std::streambuf* m_old;
};

// ---------------------------------------------------------------------------
// 行级断言工具（原 run_example.sh 用 grep/awk，口径保持一致）
// ---------------------------------------------------------------------------

QStringList lines(const QString& text) {
    return text.split(QLatin1Char('\n'));
}

bool hasSubstring(const QString& text, const QString& needle) {
    return text.contains(needle);
}

bool hasLine(const QString& text, const QString& exact) {
    for (const QString& line : lines(text))
        if (line == exact) return true;
    return false;
}

int countLine(const QString& text, const QString& exact) {
    int n = 0;
    for (const QString& line : lines(text))
        if (line == exact) ++n;
    return n;
}

bool matchesAnywhere(const QString& text, const QString& pattern) {
    return text.contains(QRegularExpression(pattern));
}

// 具名断言计数：awk 原逻辑要求同名 PASS 行**只出现一次**（重复即可疑）。
struct NamedCounts {
    QHash<QString, int> counts;
    bool duplicate = false;
    void add(const QString& name) {
        if (++counts[name] > 1) duplicate = true;
    }
    int size() const { return counts.size(); }
};

// 屏幕帧：renderScreen 以 "──── " 开头的分隔行分帧；组70/组74 的断言按帧清零。
QVector<QStringList> frames(const QString& text) {
    QVector<QStringList> result;
    for (const QString& line : lines(text)) {
        if (line.startsWith(QStringLiteral("──── "))) result.append(QStringList());
        else if (!result.isEmpty()) result.last().append(line);
    }
    return result;
}

// 断言收集器：所有检查都记下来，失败时一次回显。
struct Verdict {
    bool ok = true;
    QStringList failures;

    void require(bool condition, const QString& message) {
        if (condition) return;
        ok = false;
        failures.append(message);
    }
    QString summary() const { return failures.join(QStringLiteral("; ")); }
};

// ---------------------------------------------------------------------------
// 场景注册表：test/example_groups.tsv 是唯一事实来源
// ---------------------------------------------------------------------------

struct Scene {
    int number = 0;
    QString name;
    QString file;
};

struct Registry {
    QVector<Scene> scenes;
    QString error;

    bool ok() const { return error.isEmpty(); }
};

Registry loadRegistry(const QString& root) {
    Registry registry;
    QFile file(QDir(root).filePath(QStringLiteral("test/example_groups.tsv")));
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        registry.error = QStringLiteral("无法读取 test/example_groups.tsv");
        return registry;
    }
    QTextStream in(&file);
    in.setEncoding(QStringConverter::Utf8);
    while (!in.atEnd()) {
        const QString line = in.readLine();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#'))) continue;
        const QStringList cols = line.split(QLatin1Char('\t'));
        if (cols.size() != 3) {
            registry.error = QStringLiteral("注册表行格式应为 编号\\t名称\\t文件：%1").arg(line);
            return registry;
        }
        Scene scene;
        scene.number = cols.at(0).toInt();
        scene.name = cols.at(1);
        scene.file = cols.at(2);
        if (scene.number != registry.scenes.size() + 1) {
            registry.error = QStringLiteral("场景编号必须是 1..N 连续：%1").arg(line);
            return registry;
        }
        registry.scenes.append(scene);
    }
    if (registry.scenes.isEmpty()) registry.error = QStringLiteral("注册表为空");
    return registry;
}

// 原 example_groups.check_groups：文件集合、MAIN 菜单、直接分派、唯一入口。
QString checkGroups(const QString& root, const Registry& registry) {
    const QDir erb(QDir(root).filePath(QStringLiteral("test/example/ERB")));

    // 1. 编号 ERB 文件集合 == 注册表
    QStringList actual;
    const QFileInfoList entries = erb.entryInfoList({QStringLiteral("*.ERB")}, QDir::Files);
    const QRegularExpression numbered(QStringLiteral("^\\d+_"));
    for (const QFileInfo& info : entries)
        if (numbered.match(info.fileName()).hasMatch()) actual.append(info.fileName());
    actual.sort();
    QStringList expected;
    for (const Scene& scene : registry.scenes) expected.append(scene.file);
    expected.sort();
    if (actual != expected)
        return QStringLiteral("编号 ERB 文件必须恰好是注册表的 %1 个场景文件").arg(registry.scenes.size());

    QFile mainFile(erb.filePath(QStringLiteral("MAIN.ERB")));
    if (!mainFile.open(QIODevice::ReadOnly | QIODevice::Text))
        return QStringLiteral("无法读取 ERB/MAIN.ERB");
    QString main = QString::fromUtf8(mainFile.readAll());
    main.remove(QChar(0xFEFF));

    // 2. 菜单行与注册表一致
    const QRegularExpression menu(QStringLiteral("^PRINTL  \\[(\\d+)\\] (.+)$"),
                                  QRegularExpression::MultilineOption);
    auto it = menu.globalMatch(main);
    QVector<int> menuNumbers;
    QStringList menuNames;
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        const int number = m.captured(1).toInt();
        if (!number) continue;
        menuNumbers.append(number);
        menuNames.append(m.captured(2));
    }
    if (menuNumbers.size() != registry.scenes.size())
        return QStringLiteral("MAIN 菜单条目数 %1 与注册表 %2 不一致")
            .arg(menuNumbers.size()).arg(registry.scenes.size());
    for (int i = 0; i < registry.scenes.size(); ++i) {
        if (menuNumbers.at(i) != registry.scenes.at(i).number
            || menuNames.at(i) != registry.scenes.at(i).name)
            return QStringLiteral("MAIN 菜单与注册表不一致：第 %1 项").arg(i + 1);
    }

    // 3. 直接分派：\tCASE n\n\t\tCALL EXAMPLE_SCENE_nn
    const QRegularExpression dispatch(
        QStringLiteral("^\\tCASE (\\d+)\\n\\t\\tCALL (EXAMPLE_SCENE_\\d+)$"),
        QRegularExpression::MultilineOption);
    auto dit = dispatch.globalMatch(main);
    QVector<int> dispatchNumbers;
    while (dit.hasNext()) {
        const QRegularExpressionMatch m = dit.next();
        const int number = m.captured(1).toInt();
        const QString expectedCall = QStringLiteral("EXAMPLE_SCENE_%1").arg(number, 2, 10, QLatin1Char('0'));
        if (m.captured(2) != expectedCall)
            return QStringLiteral("CASE %1 必须直接 CALL %2").arg(number).arg(expectedCall);
        dispatchNumbers.append(number);
    }
    if (dispatchNumbers.size() != registry.scenes.size())
        return QStringLiteral("MAIN 分派条目数 %1 与注册表不一致").arg(dispatchNumbers.size());
    for (int i = 0; i < registry.scenes.size(); ++i) {
        if (dispatchNumbers.at(i) != registry.scenes.at(i).number)
            return QStringLiteral("MAIN 分派顺序与注册表不一致：%1").arg(dispatchNumbers.at(i));
    }

    // 4. 每个场景文件恰好一个同号入口，且文件名前缀同号
    QStringList entryFunctions;
    for (const Scene& scene : registry.scenes) {
        if (!scene.file.startsWith(QStringLiteral("%1_").arg(scene.number, 2, 10, QLatin1Char('0'))))
            return QStringLiteral("场景 %1 的文件名编号不匹配：%2").arg(scene.number).arg(scene.file);
        QFile file(erb.filePath(scene.file));
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
            return QStringLiteral("无法读取场景文件 %1").arg(scene.file);
        QString text = QString::fromUtf8(file.readAll());
        text.remove(QChar(0xFEFF));
        const QRegularExpression entry(QStringLiteral("^@(EXAMPLE_SCENE_\\d+)$"),
                                       QRegularExpression::MultilineOption);
        auto eit = entry.globalMatch(text);
        while (eit.hasNext()) entryFunctions.append(eit.next().captured(1));
    }
    QStringList expectedEntries;
    for (const Scene& scene : registry.scenes)
        expectedEntries.append(QStringLiteral("EXAMPLE_SCENE_%1").arg(scene.number, 2, 10, QLatin1Char('0')));
    entryFunctions.sort();
    expectedEntries.sort();
    if (entryFunctions != expectedEntries)
        return QStringLiteral("每个场景必须恰好有一个同号入口函数");

    // 5. 废弃分派不得残留
    for (const QString& stale : {QStringLiteral("EXAMPLE_LEGACY_CASE"),
                                 QStringLiteral("EXAMPLE_THEME"),
                                 QStringLiteral("RESULT == -2")}) {
        if (main.contains(stale)) return QStringLiteral("残留旧分派：%1").arg(stale);
    }
    return QString();
}

// ---------------------------------------------------------------------------
// 场景输入表（原 run_example.sh 的 INPUTS，逐场景固定注入序列）
// ---------------------------------------------------------------------------

QStringList sceneInputs(int number) {
    switch (number) {
    case 5:  return {QStringLiteral("3"), QStringLiteral("i 1")};
    case 11: return {};
    case 12: return {QStringLiteral("0"), QStringLiteral("0"), QStringLiteral("0"), QStringLiteral("0"),
                     QStringLiteral("0"), QStringLiteral("0"), QStringLiteral("0"), QStringLiteral("0")};
    case 13: return {QStringLiteral("42"), QStringLiteral("s INPUT_TEXT"), QStringLiteral("7"),
                     QStringLiteral("s A"), QStringLiteral("43"), QStringLiteral("s TIMED_TEXT"),
                     QStringLiteral("8"), QStringLiteral("s B"), QStringLiteral("0"), QStringLiteral("0"),
                     QStringLiteral("0"), QStringLiteral("b"), QStringLiteral("k 1 10 10 1 0"),
                     QStringLiteral("i 1"), QStringLiteral("s 任意文本"), QStringLiteral("b"),
                     QStringLiteral("b")};
    case 14: return {QStringLiteral("b"), QStringLiteral("b 2"), QStringLiteral("b 3 ctrl"),
                     QStringLiteral("b 3"), QStringLiteral("b 3 shift"), QStringLiteral("b 1 shift"),
                     QStringLiteral("s 151000"), QStringLiteral("s 4000"), QStringLiteral("s _"),
                     QStringLiteral("b 3 ctrl"), QStringLiteral("b 1"), QStringLiteral("c 1"),
                     QStringLiteral("b 1"), QStringLiteral("b 1"), QStringLiteral("b 1"),
                     QStringLiteral("c 1")};
    case 17: return {QStringLiteral("0"), QStringLiteral("s TW名字"), QStringLiteral("2000"),
                     QStringLiteral("9999"), QStringLiteral("9999")};
    case 18: return {QStringLiteral("0")};
    case 21: return {QStringLiteral("0"), QStringLiteral("0"), QStringLiteral("0")};
    case 27: return {QStringLiteral("b"), QStringLiteral("b"), QStringLiteral("b"),
                     QStringLiteral("9999")};
    case 28: return {QStringLiteral("b"), QStringLiteral("b"), QStringLiteral("b"),
                     QStringLiteral("166"), QStringLiteral("440")};
    case 29: return {QStringLiteral("b"), QStringLiteral("b"), QStringLiteral("c"),
                     QStringLiteral("b")};
    default: return {};
    }
}

// 场景专属配置追加（原 run_example.sh 的 emuera.config 补丁）
QString sceneConfigExtra(int number) {
    switch (number) {
    case 11:
        return QStringLiteral("\nSystemSaveInBinary:YES\nセーブデータをバイナリ形式で保存する:YES\n");
    case 29:
        return QStringLiteral("\nPRINTCの文字数:28\nPRINTCを並べる数:4\nウィンドウ幅:1100\n");
    default:
        return {};
    }
}

// ---------------------------------------------------------------------------
// 目录复制（原 run_example.sh 的 cp -a "$GAME/." "$ISOLATED_GAME/"）
// ---------------------------------------------------------------------------

bool copyTree(const QString& from, const QString& to) {
    QDir source(from);
    if (!source.exists()) return false;
    if (!QDir().mkpath(to)) return false;
    const QFileInfoList entries = source.entryInfoList(
        QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden);
    for (const QFileInfo& info : entries) {
        const QString target = QDir(to).filePath(info.fileName());
        if (info.isDir()) {
            if (!copyTree(info.absoluteFilePath(), target)) return false;
        } else {
            if (QFile::exists(target) && !QFile::remove(target)) return false;
            if (!QFile::copy(info.absoluteFilePath(), target)) return false;
        }
    }
    return true;
}

bool writeFile(const QString& path, const QString& text) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
    return file.write(text.toUtf8()) == text.toUtf8().size();
}

bool appendFile(const QString& path, const QString& text) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Append)) return false;
    return file.write(text.toUtf8()) == text.toUtf8().size();
}

// ---------------------------------------------------------------------------
// 跑一局：进程内持有 local::test_cli（无子进程、无 D-Bus）
//
// qInfo/qWarning 走 stderr；run_example.sh 当时用 2>&1 合并后再断言。这里把
// Qt 消息收进同一份文本：既保住「装载/解析诊断也在输出里」的口径，也不让
// ctest 日志被引擎的进度输出淹没。
// ---------------------------------------------------------------------------

QString g_qtMessages;
void collectQtMessage(QtMsgType, const QMessageLogContext&, const QString& message) {
    g_qtMessages += message + QLatin1Char('\n');
}

// run_example.sh 在断言前统一 `sed 's/^[[:space:]]*//'`：引擎按对齐补的前导空格
// 不属于断言内容（甲[300] 这种整行左对齐后才好判断）。
QString leftTrimLines(const QString& text) {
    QStringList result;
    const QStringList all = text.split(QLatin1Char('\n'));
    result.reserve(all.size());
    for (const QString& line : all) result.append(line.trimmed().isEmpty() ? QString() : line.trimmed());
    return result.join(QLatin1Char('\n'));
}

struct RunOutcome {
    int exitCode = -1;
    QString output;          // 原样（含对齐空格），用于回显
    QString assertText;      // 左对齐归一，用于断言
    QStringList screen;      // 末帧（session.screen()）
    QStringList suspects;    // --check 累计可疑项
};

RunOutcome runGame(const QString& directory, const QStringList& scripted, bool checkMode) {
    local::test_cli session;
    session.config.directory = directory;
    session.config.scripted = scripted;
    session.config.interactive = false;
    session.config.openStdin = false;   // 不许抢走本进程的 stdin
    session.config.stderrDebug = false; // 场景断言只看 stdout
    session.config.checkMode = checkMode;
    session.config.frameLimit = 0;   // 不截断：断言要看完整帧序列

    RunOutcome outcome;
    {
        g_qtMessages.clear();
        QtMessageHandler previous = qInstallMessageHandler(collectQtMessage);
        StdoutCapture capture;
        outcome.exitCode = session.run();
        outcome.output = capture.text();
        qInstallMessageHandler(previous);
        outcome.output += g_qtMessages;
    }
    outcome.assertText = leftTrimLines(outcome.output);
    outcome.screen = session.lastScreen();
    outcome.suspects = session.checkedSuspects();
    return outcome;
}

// 脚本驱动的封装：夹具生成类断言（文档隔离契约 / 负向契约）仍留在 python 里，
// 由本进程按场景调用，并把它们的输出并入断言文本。
struct DriverRun {
    bool ok = false;
    QString output;
};

DriverRun runPython(const QStringList& arguments) {
    DriverRun run;
    QProcess process;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("offscreen"));
    // 下游脚本（文档实测通路）可能反过来再跑本程序：把路径递下去。
    env.insert(QStringLiteral("ERA_TEST_UNIFIED"), QCoreApplication::applicationFilePath());
    process.setProcessEnvironment(env);
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.setWorkingDirectory(QStringLiteral(EMUERA_SOURCE_DIR));
    process.start(QStringLiteral("python3"), arguments);
    if (!process.waitForStarted(10000)) return run;
    process.waitForFinished(-1);
    run.ok = process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
    run.output = QString::fromUtf8(process.readAll());
    return run;
}

// 一局场景的完整流水线：临时游戏副本 → （组35 先跑隔离/负向驱动）→ 引擎。
// 场景子任务与 --emit-scene 走同一条路径，免得两边漂移。
struct SceneRun {
    bool prepared = false;
    RunOutcome outcome;
    QString isolated;      // run_doc_isolated.py 的输出（组35）
    QString negative;      // run_doc_negative.py 的输出（组35）
    QString emitText;      // 供 --emit-scene：场景输出 + 隔离 + 负向（[XFAIL] 归一为 [FAIL]）
};

// 临时游戏副本：拷 test/example 并把该场景的配置补丁追加进 emuera.config。
// 副本由调用方持有（场景内还有别的驱动要指向同一目录）。
bool prepareGame(int number, QTemporaryDir& game) {
    if (!game.isValid()
        || !copyTree(QDir(QStringLiteral(EMUERA_SOURCE_DIR)).filePath(QStringLiteral("test/example")),
                     game.path()))
        return false;
    const QString extra = sceneConfigExtra(number);
    if (!extra.isEmpty())
        appendFile(game.filePath(QStringLiteral("emuera.config")), extra);
    return true;
}

SceneRun runScene(int number, const QString& gamePath) {
    SceneRun run;
    run.prepared = true;

    QStringList scripted{QStringLiteral("i %1").arg(number)};
    scripted += sceneInputs(number);

    // 组35：两个驱动都针对**这份临时副本**工作。run_doc_isolated.py 会把
    // 「隔离契约」块从副本的 21_DOC_SMOKE.ERB 里摘掉，剩下的主套件才交给
    // 引擎跑 —— 顺序不能反（原 run_example.sh 也是先驱动后跑引擎）。
    if (number == 21) {
        const QString cli = qEnvironmentVariable("ERA_TEST_CLI");
        if (!cli.isEmpty()) {
            run.isolated = runPython({QStringLiteral("test/run_doc_isolated.py"), cli, gamePath}).output;
            run.negative = runPython({QStringLiteral("test/run_doc_negative.py"), cli, gamePath}).output;
        }
    }

    run.outcome = runGame(gamePath, scripted, /*checkMode*/ true);

    QString negative = run.negative;
    negative.replace(QRegularExpression(QStringLiteral("^\\[XFAIL\\] ([^:]+): "),
                                        QRegularExpression::MultilineOption),
                     QStringLiteral("[FAIL] \\1: "));
    QString text = run.outcome.assertText;
    if (!run.isolated.isEmpty()) text += QLatin1Char('\n') + leftTrimLines(run.isolated);
    if (!negative.isEmpty()) text += QLatin1Char('\n') + leftTrimLines(negative);
    run.emitText = text;
    return run;
}

// ---------------------------------------------------------------------------
// 通用闸门（原 run_example.sh 的末尾三段：解析白名单 / 运行期错误 / 终态）
// ---------------------------------------------------------------------------

// docScene：组35（文档语义冒烟）的口径不同 —— 它登记了 xfail，因此不要求
// 「全部断言通过」、也不禁止具名 [FAIL]（由 doc_smoke.tsv 的登记逐条裁决）。
Verdict sceneGate(const RunOutcome& outcome, bool docScene = false) {
    Verdict verdict;
    const QString& text = outcome.assertText;

    // 渲染自检必须干净（--check 的退出码即此判定）
    verdict.require(outcome.exitCode == 0,
                    QStringLiteral("渲染自检/退出码 %1").arg(outcome.exitCode));
    if (!outcome.suspects.isEmpty())
        verdict.require(false, QStringLiteral("渲染可疑项：%1").arg(outcome.suspects.join(QStringLiteral(", "))));

    if (!docScene) {
        verdict.require(hasSubstring(text, QStringLiteral("全部断言通过")),
                        QStringLiteral("缺少「全部断言通过」"));
        for (const QString& line : lines(text)) {
            if (line.startsWith(QStringLiteral("[FAIL]")) || line.startsWith(QStringLiteral("[XPASS]")))
                verdict.require(false, QStringLiteral("具名失败行：%1").arg(line));
        }
    }

    // 共享夹具自带的 3 条装载诊断是登记在案的；其他装载错误一律失败。
    const QRegularExpression allowed(
        QStringLiteral("(06_FUNCTION\\.ERB:\\d+:1: 找不到与 TRYCJUMP 对应的 CATCH"
                       "|18_ENVIRONMENT\\.ERB:\\d+:1: 找不到与 TRYCJUMPFORM 对应的 CATCH"
                       "|05_CONTROL\\.ERB:\\d+:1: 无法解析的行: CLEAR)$"));
    for (const QString& line : lines(text)) {
        if (!line.contains(QStringLiteral("[parse error]"))) continue;
        if (allowed.match(line).hasMatch()) continue;
        verdict.require(false, QStringLiteral("未登记的装载错误：%1").arg(line.trimmed()));
    }
    verdict.require(!text.contains(QStringLiteral("[era.error]")),
                    QStringLiteral("场景开始后出现运行期错误"));
    verdict.require(!hasSubstring(text, QStringLiteral("== 执行出错（Error）")),
                    QStringLiteral("场景开始后执行出错"));
    verdict.require(hasSubstring(text, QStringLiteral("== 脚本结束（Halt）")),
                    QStringLiteral("场景未到达终态（Halt）"));
    return verdict;
}

// 具名完成记录：整段输出里恰好出现一次，且逐项计数符合登记值。
void checkCompletion(Verdict& verdict, const QString& text, const QString& record,
                     const QString& label) {
    const int n = countLine(text, record);
    verdict.require(n == 1, QStringLiteral("%1 完成记录出现 %2 次（应为 1）：%3").arg(label).arg(n).arg(record));
}

// 原 awk 的「逐帧清零 + 结算」：以**含 marker 的帧**为判定单位，逐帧都要成立。
void checkFrameWith(Verdict& verdict, const QString& text, const QString& marker,
                    const QString& label,
                    const std::function<bool(const QStringList&, QString*)>& check) {
    const QVector<QStringList> all = frames(text);
    bool seen = false, ok = true;
    QString why;
    for (const QStringList& frame : all) {
        if (!frame.join(QLatin1Char('\n')).contains(marker)) continue;
        seen = true;
        QString frameWhy;
        if (!check(frame, &frameWhy)) { ok = false; why = frameWhy; }
    }
    verdict.require(seen, QStringLiteral("%1：没有含 %2 的帧").arg(label, marker));
    if (seen) verdict.require(ok, QStringLiteral("%1：%2").arg(label, why));
}

} // namespace

int main(int argc, char* argv[]) {
    // 引擎的脚本图形含字体绘制/测量：进程内跑场景需要 QGuiApplication。
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);
    const QString sourceDir = QStringLiteral(EMUERA_SOURCE_DIR);
    QDir::setCurrent(sourceDir);

    // 组35的隔离/负向驱动、文档实测通路都要 test_cli；未显式指定时取同目录的那份。
    if (qEnvironmentVariableIsEmpty("ERA_TEST_CLI")) {
        const QString sibling =
            QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("test_cli"));
        if (QFileInfo::exists(sibling)) qputenv("ERA_TEST_CLI", sibling.toUtf8());
    }

    QString only;
    int parallel = 1;
    int sceneOnly = 0;
    bool groupsOnly = false;
    bool emitScene = false;
    bool listOnly = false;
    const QStringList args = app.arguments().mid(1);
    for (int i = 0; i < args.size(); ++i) {
        const QString& a = args.at(i);
        if (a == QLatin1String("--only") && i + 1 < args.size()) only = args.at(++i);
        else if (a == QLatin1String("-j") && i + 1 < args.size()) parallel = qMax(1, args.at(++i).toInt());
        else if (a == QLatin1String("--scene") && i + 1 < args.size()) {
            const QString value = args.at(++i);
            // 只接受 1..N 的十进制原样写法：历史别名（--case / -2 / 01）一律拒绝。
            bool ok = false;
            const int number = value.toInt(&ok);
            if (!ok || number <= 0 || QString::number(number) != value) {
                err << "场景号必须是正整数（不带前导零）：" << value << '\n';
                return 2;
            }
            sceneOnly = number;
        } else if (a == QLatin1String("--emit-scene")) {
            emitScene = true;
            // 允许 `--emit-scene N`（等价于 `--emit-scene --scene N`）。
            if (i + 1 < args.size()) {
                bool ok = false;
                const QString next = args.at(i + 1);
                const int number = next.toInt(&ok);
                if (ok && number > 0 && QString::number(number) == next) {
                    sceneOnly = number;
                    ++i;
                }
            }
        }
        else if (a == QLatin1String("--list")) listOnly = true;
        else if (a == QLatin1String("--check-groups")) groupsOnly = true;
        else { err << "未知参数：" << a << '\n'; return 2; }
    }

    const Registry registry = loadRegistry(sourceDir);
    if (!registry.ok()) {
        err << "场景注册表错误：" << registry.error << '\n';
        return 2;
    }
    if (sceneOnly > registry.scenes.size()) {
        err << "场景号超出范围 1.." << registry.scenes.size() << "：" << sceneOnly << '\n';
        return 2;
    }

    // ---- --check-groups：清单/菜单/分派一致性（原 example_groups.py --check-groups）
    if (groupsOnly) {
        const QString problem = checkGroups(sourceDir, registry);
        if (!problem.isEmpty()) {
            err << "[FAIL] 场景清单：" << problem << '\n';
            return 1;
        }
        out << "[OK] 恰好 " << registry.scenes.size() << " 个场景文件与同号入口\n";
        return 0;
    }

    // ---- --emit-scene N：只跑一个场景并打印原始输出（供 gen_doc_examples.py 测量）
    if (emitScene) {
        if (sceneOnly == 0) {
            err << "--emit-scene 需要 --scene N\n";
            return 2;
        }
        const Scene& scene = registry.scenes.at(sceneOnly - 1);
        QTemporaryDir game;
        if (!prepareGame(scene.number, game)) {
            err << "无法准备临时游戏目录\n";
            return 2;
        }
        const SceneRun run = runScene(scene.number, game.path());
        // 与 run_example.sh 的输出口径一致：场景输出 + 隔离契约 + 负向契约。
        out << run.emitText << '\n';
        out.flush();
        const Verdict verdict = sceneGate(run.outcome, scene.number == 21);
        return verdict.ok ? 0 : 1;
    }

    // ---- 场景登记（1..N）----
    QVector<NamedJob> jobs;

    if (sceneOnly == 0) {
        // 文档闸门：全部只读，失败即退出码非 0。
        // 名字即子任务名；命令行映射在下方的脚本闸门循环里（它们在自己的进程里跑）。
        for (const QString& name : {QStringLiteral("doc_smoke"), QStringLiteral("doc_sections"),
                                    QStringLiteral("doc_coverage"), QStringLiteral("doc_audit"),
                                    QStringLiteral("doc_examples"), QStringLiteral("erb_fixture_roles"),
                                    QStringLiteral("known_defects"), QStringLiteral("example_ext"),
                                    QStringLiteral("check_example_negatives")}) {
            jobs.append(NamedJob{name, []() { return Result{}; }});
        }
    }

    // ---- 场景：本进程内逐场景驱动（原 run_example.sh 的全部逻辑）----
    QVector<int> sceneNumbers;
    if (sceneOnly > 0) sceneNumbers.append(sceneOnly);
    else for (int i = 1; i <= registry.scenes.size(); ++i) sceneNumbers.append(i);

    jobs.append(NamedJob{QStringLiteral("scenes"), [sceneNumbers, &registry]() {
        Result result;
        result.name = QStringLiteral("scenes");
        QElapsedTimer timer;
        timer.start();
        QStringList failed;
        for (const int number : sceneNumbers) {
            const Scene& entry = registry.scenes.at(number - 1);
            out << "\n== scene " << number << ": " << entry.name << " ==\n";
            out.flush();

            QTemporaryDir game;
            if (!prepareGame(number, game)) {
                out << "[FAIL] 场景 " << number << "：无法准备临时游戏目录\n";
                failed.append(QString::number(number));
                continue;
            }
            const SceneRun run = runScene(number, game.path());
            const RunOutcome& outcome = run.outcome;
            const QString& isolatedText = run.isolated;
            const QString& negativeText = run.negative;
            out << outcome.output;
            out.flush();

            Verdict verdict = sceneGate(outcome, number == 21);
            switch (number) {
            case 19: {
                checkCompletion(verdict, outcome.assertText,
                                QStringLiteral("[IMAGE32] completed assertions=308 expected=308 failures=0"),
                                QStringLiteral("IMAGE32"));
                checkCompletion(verdict, outcome.assertText,
                                QStringLiteral("[IMAGE_LOOP] completed rounds=16 failures=0"),
                                QStringLiteral("IMAGE_LOOP"));
                break;
            }
            case 11: {
                checkCompletion(verdict, outcome.assertText,
                                QStringLiteral("[LOAD40] completed assertions=22 expected=22 failures=0"),
                                QStringLiteral("LOAD40"));
                break;
            }
            case 30: {
                checkCompletion(verdict, outcome.assertText,
                                QStringLiteral("[CSV75] completed failures=0"),
                                QStringLiteral("CSV75"));
                break;
            }
            case 32: {
                checkCompletion(verdict, outcome.assertText,
                                QStringLiteral("[FINDCHARA32] completed assertions=24 failures=0"),
                                QStringLiteral("FINDCHARA32"));
                break;
            }
            case 26: {
                checkCompletion(verdict, outcome.assertText,
                                QStringLiteral("[SEMANTICS] group=67 assertions=226 expected=226 failures=0"),
                                QStringLiteral("GAME_SEMANTICS"));
                break;
            }
            case 27: {
                // TRAIN68：74 条具名断言各一次 + 唯一完成记录（与原 awk 一致，按帧清零）。
                checkFrameWith(verdict, outcome.assertText,
                               QStringLiteral("[TRAIN68] completed stage=12 failures=0"),
                               QStringLiteral("TRAIN68"),
                               [](const QStringList& frame, QString* why) {
                                   NamedCounts counts;
                                   for (const QString& line : frame)
                                       if (line.startsWith(QStringLiteral("[PASS] TRAIN68_"))) counts.add(line);
                                   const bool ok = counts.size() == 74 && !counts.duplicate;
                                   if (!ok && why)
                                       *why = QStringLiteral("具名断言 %1 条%2（应为 74 条且不重复）")
                                                  .arg(counts.size())
                                                  .arg(counts.duplicate ? QStringLiteral("，且有重复") : QString());
                                   return ok;
                               });
                // USERCOM69：4 段菜单，逐段核对渲染按钮与固有标签。
                // 原 awk 不按帧清零：一直累加到**第一条**完成记录就 exit。
                {
                    int menu = 0, buttons = 0, labels = 0, completed69 = 0;
                    bool bad69 = false;
                    for (const QString& line : lines(outcome.assertText)) {
                        if (line.startsWith(QStringLiteral("U69_MENU_"))
                            && line.endsWith(QStringLiteral("_BEGIN"))) {
                            ++menu;
                            buttons = 0;
                            const QString expected[] = {QStringLiteral("U69_MENU_TARGET2_BEGIN"),
                                                        QStringLiteral("U69_MENU_TARGET1_BEGIN"),
                                                        QStringLiteral("U69_MENU_POSE_BEGIN"),
                                                        QStringLiteral("U69_MENU_CHANGED_BEGIN")};
                            if (menu >= 1 && menu <= 4 && line != expected[menu - 1]) bad69 = true;
                            continue;
                        }
                        if (line.contains(QStringLiteral("[btn:")) && menu > 0) {
                            ++buttons;
                            const QString pattern =
                                menu == 1 ? QStringLiteral("^TrainAlpha\\[  2\\] +\\[btn:2\\]$")
                                : menu == 2 ? QStringLiteral("^TrainBeta\\[ 17\\] +\\[btn:17\\]$")
                                : menu == 3 && buttons == 1 ? QStringLiteral("^深度授精位\\[ 73\\] +\\[btn:73\\]$")
                                : menu == 3 && buttons == 2 ? QStringLiteral("^打屁股\\[100\\] +\\[btn:100\\]$")
                                : menu == 4 && buttons == 1 ? QStringLiteral("^授種交尾\\[ 73\\] +\\[btn:73\\]$")
                                : menu == 4 && buttons == 2 ? QStringLiteral("^通常指令\\[100\\] +\\[btn:100\\]$")
                                : QString();
                            if (!pattern.isEmpty() && !QRegularExpression(pattern).match(line).hasMatch())
                                bad69 = true;
                            continue;
                        }
                        if (line.startsWith(QStringLiteral("U69_LABEL="))) {
                            ++labels;
                            if (buttons != (menu <= 2 ? 1 : 2)) bad69 = true;
                            const QString expected = menu == 2 ? QStringLiteral("U69_LABEL=固有乙")
                                                               : QStringLiteral("U69_LABEL=固有甲");
                            if (line != expected) bad69 = true;
                            continue;
                        }
                        if (line == QStringLiteral("[USERCOM69] completed assertions=23 failures=0")) {
                            ++completed69;
                            break;   // 原 awk 在这里 exit
                        }
                    }
                    verdict.require(!bad69, QStringLiteral("USERCOM69 按钮/标签与登记不符"));
                    verdict.require(menu == 4 && labels == 4,
                                    QStringLiteral("USERCOM69 菜单 %1 段 / 标签 %2 条（应为 4/4）")
                                        .arg(menu).arg(labels));
                    verdict.require(completed69 == 1,
                                    QStringLiteral("USERCOM69 完成记录 %1 次（应为 1）").arg(completed69));
                }
                break;
            }
            case 28: {
                // TRAIN70：每帧整屏重印；末帧须含五轮完整断言、独立菜单行和唯一完成记录。
                checkFrameWith(verdict, outcome.assertText, QStringLiteral("[TRAIN70] completed"),
                               QStringLiteral("TRAIN70"),
                               [](const QStringList& frame, QString* why) {
                                   int count = 0, native = 0, user = 0, look = 0, columns = 0,
                                       known = 0, control = 0, completed = 0;
                                   QSet<QString> seen;
                                   bool bad = false;
                                   const QRegularExpression nativeRe(QStringLiteral("^等待\\[166\\] +\\[btn:166\\]$"));
                                   const QRegularExpression userRe(QStringLiteral("^等待\\[440\\] +\\[btn:440\\]$"));
                                   const QRegularExpression columnsRe(QStringLiteral("^愛撫\\[  0\\] +TrainAlpha\\[  2\\] +TrainBeta\\[ 17\\] +\\[btn:0,2,17\\]$"));
                                   const QRegularExpression lookRe(QStringLiteral("^▼\\[－\\]\\[Look\\]----------\\[画像表示\\]\\[表示設定\\] +\\[btn:3003,816,3100\\]$"));
                                   for (const QString& line : frame) {
                                       if (line.startsWith(QStringLiteral("[PASS] TRAIN70_"))) {
                                           ++count;
                                           if (seen.contains(line)) bad = true;
                                           seen.insert(line);
                                       } else if (nativeRe.match(line).hasMatch()) ++native;
                                       else if (columnsRe.match(line).hasMatch()) ++columns;
                                       else if (lookRe.match(line).hasMatch()) ++look;
                                       else if (userRe.match(line).hasMatch()) ++user;
                                       else if (line == QStringLiteral("[KNOWN BUG] TRAIN70 input=166 native=440 backup=0 printed=愛撫 final=0")) ++known;
                                       else if (line == QStringLiteral("[TRAIN70] control input=440 dummy=999 backup=440 printed=等待 final=440")) ++control;
                                       else if (line.startsWith(QStringLiteral("[TRAIN70] completed"))) {
                                           ++completed;
                                           if (line != QStringLiteral("[TRAIN70] completed rounds=5 assertions=70 failures=0")) bad = true;
                                       }
                                   }
                                   const bool ok = !bad && completed == 1 && count == 70 && native == 5
                                                   && user == 4 && look == 1 && columns == 1
                                                   && known == 1 && control == 1;
                                   if (!ok && why)
                                       *why = QStringLiteral("PASS=%1 native=%2 user=%3 look=%4 columns=%5 known=%6 control=%7 completed=%8")
                                                  .arg(count).arg(native).arg(user).arg(look).arg(columns)
                                                  .arg(known).arg(control).arg(completed);
                                   return ok;
                               });
                break;
            }
            case 14: {
                // INPUT60：纯文本点击探针；重绘可重复输出，但每条完成记录都必须正确。
                checkFrameWith(verdict, outcome.assertText, QStringLiteral("[INPUT60] completed"),
                               QStringLiteral("INPUT60"),
                               [](const QStringList& frame, QString* why) {
                                   int completed = 0;
                                   bool bad = false;
                                   for (const QString& line : frame) {
                                       if (line.startsWith(QStringLiteral("[INPUT60] completed"))) {
                                           ++completed;
                                           if (line != QStringLiteral("[INPUT60] completed plain-mixed=4 plain-only-empty=1 failures=0"))
                                               bad = true;
                                       }
                                       if (line.startsWith(QStringLiteral("[KNOWN BUG]"))
                                           || line.startsWith(QStringLiteral("[XPASS]")))
                                           bad = true;
                                   }
                                   if (!bad && completed >= 1) return true;
                                   if (why) *why = QStringLiteral("completed=%1").arg(completed);
                                   return false;
                               });
                break;
            }
            case 29: {
                // PRINTC74：换行的按钮行必须带上完整编号，完成记录唯一。
                checkFrameWith(verdict, outcome.assertText, QStringLiteral("[PRINTC74] completed"),
                               QStringLiteral("PRINTC74"),
                               [](const QStringList& frame, QString* why) {
                                   int first = 0, second = 0, done = 0;
                                   bool bad = false;
                                   for (const QString& line : frame) {
                                       if (line.startsWith(QStringLiteral("甲[300]"))) {
                                           ++first;
                                           if (!line.endsWith(QStringLiteral("[btn:300,301,302,303]"))) bad = true;
                                       } else if (line.startsWith(QStringLiteral("戊[304]"))) {
                                           ++second;
                                           if (!line.endsWith(QStringLiteral("[btn:304,305,306,307]"))) bad = true;
                                       } else if (line == QStringLiteral("[PRINTC74] completed failures=0")) ++done;
                                   }
                                   if (!bad && first == 1 && second == 1 && done == 1) return true;
                                   if (why) *why = QStringLiteral("甲=%1 戊=%2 completed=%3").arg(first).arg(second).arg(done);
                                   return false;
                               });
                break;
            }
            case 21: {
                // 组35：文档语义冒烟。逐条登记在 doc_smoke.tsv；xfail 必须命中同名失败。
                // [XFAIL] 归一为 [FAIL]：分类循环以「具名 [FAIL]」表示应当出现的失败。
                QString normalized = negativeText;
                normalized.replace(QRegularExpression(QStringLiteral("^\\[XFAIL\\] ([^:]+): "),
                                                      QRegularExpression::MultilineOption),
                                   QStringLiteral("[FAIL] \\1: "));
                // OUT = 场景输出 + 隔离契约输出（run_example.sh 当时也是先并入 OUT 再分类）。
                const QString merged = isolatedText.isEmpty()
                                           ? outcome.assertText
                                           : outcome.assertText + QLatin1Char('\n') + leftTrimLines(isolatedText);

                // 逐行核对 doc_smoke.tsv 的期望与实际 PASS/FAIL。
                QFile manifest(QStringLiteral("test/data/doc_smoke.tsv"));
                if (!manifest.open(QIODevice::ReadOnly | QIODevice::Text)) {
                    verdict.require(false, QStringLiteral("无法读取 test/data/doc_smoke.tsv"));
                } else {
                    QTextStream in(&manifest);
                    in.setEncoding(QStringConverter::Utf8);
                    const QRegularExpression passPattern(QStringLiteral("\\[PASS\\] "));
                    const QRegularExpression failPattern(QStringLiteral("^\\[(FAIL|DIFF)\\] "));
                    while (!in.atEnd()) {
                        const QString line = in.readLine();
                        if (line.isEmpty() || line.startsWith(QLatin1Char('#'))) continue;
                        const QStringList cols = line.split(QLatin1Char('\t'));
                        if (cols.size() < 8) continue;
                        const QString name = cols.at(0);
                        const QString kind = cols.at(1);
                        const QString expected = cols.at(6);
                        const QString xfail = cols.at(7);
                        if (!(expected.startsWith(QStringLiteral("int:"))
                              || expected.startsWith(QStringLiteral("str:"))
                              || expected.startsWith(QStringLiteral("err:"))
                              || expected.startsWith(QStringLiteral("warn:"))))
                            continue;   // 没有逐项断言的条目只参与组级完成断言
                        const bool errorLike = kind == QStringLiteral("error")
                                               || kind == QStringLiteral("warning");
                        const QString& scope = errorLike ? normalized : merged;

                        // 具名 PASS/FAIL：名字后面必须紧跟分隔符，避免前缀误命中。
                        bool passed = false, failed = false;
                        for (const QString& outLine : lines(scope)) {
                            const QRegularExpression passLine(
                                QStringLiteral("\\[PASS\\] %1($|[^\\w])").arg(QRegularExpression::escape(name)));
                            const QRegularExpression failLine(
                                QStringLiteral("^\\[(FAIL|DIFF)\\] %1(:|\\s|$)").arg(QRegularExpression::escape(name)));
                            const QString trimmed = outLine.trimmed();
                            if (passLine.match(trimmed).hasMatch()) passed = true;
                            if (failLine.match(trimmed).hasMatch()) failed = true;
                        }
                        const QString outcomeName = passed ? QStringLiteral("PASS")
                                                   : failed ? QStringLiteral("FAIL")
                                                            : QStringLiteral("MISSING");
                        if (xfail.startsWith(QStringLiteral("xfail: "))) {
                            if (outcomeName == QStringLiteral("PASS")) {
                                verdict.require(false, QStringLiteral("%1：xfail 登记已过期（XPASS）").arg(name));
                            } else if (outcomeName != QStringLiteral("FAIL")) {
                                verdict.require(false, QStringLiteral("%1：期望具名失败，实际 %2").arg(name, outcomeName));
                            }
                        } else if (outcomeName != QStringLiteral("PASS")) {
                            verdict.require(false, QStringLiteral("%1：%2").arg(name, outcomeName));
                        }
                    }
                }
                // 组级收尾：完整跑完 + 无 XPASS + 无未登记的 [FAIL]。
                verdict.require(hasLine(merged, QStringLiteral("[PASS] 组35 文档语义冒烟执行完毕（无异常中断）")),
                                QStringLiteral("缺少组35 完成断言"));
                verdict.require(!merged.contains(QStringLiteral("[XPASS]")),
                                QStringLiteral("出现 XPASS"));
                for (const QString& line : lines(merged)) {
                    if (!line.startsWith(QStringLiteral("[FAIL] "))) continue;
                    const QString name = line.mid(7).section(QLatin1Char(':'), 0, 0).section(QLatin1Char(' '), 0, 0);
                    bool registered = false;
                    QFile manifest(QStringLiteral("test/data/doc_smoke.tsv"));
                    if (manifest.open(QIODevice::ReadOnly | QIODevice::Text)) {
                        QTextStream in(&manifest);
                        in.setEncoding(QStringConverter::Utf8);
                        while (!in.atEnd()) {
                            const QStringList cols = in.readLine().split(QLatin1Char('\t'));
                            if (cols.size() >= 8 && cols.at(0) == name
                                && cols.at(7).startsWith(QStringLiteral("xfail: ")))
                                registered = true;
                        }
                    }
                    verdict.require(registered, QStringLiteral("未登记的具名失败：%1").arg(name));
                }
                break;
            }
            case 4: {
                // 负向夹具：顶层声明诊断 + 未声明名的 11 种用法。
                QTemporaryDir negative;
                if (!negative.isValid()
                    || !QDir().mkpath(negative.filePath(QStringLiteral("CSV")))
                    || !QDir().mkpath(negative.filePath(QStringLiteral("ERB")))) {
                    verdict.require(false, QStringLiteral("无法准备负向夹具目录"));
                    break;
                }
                writeFile(negative.filePath(QStringLiteral("CSV/_default.config")),
                          QStringLiteral("; minimal CSV directory for declaration diagnostics\n"));
                writeFile(negative.filePath(QStringLiteral("ERB/T.ERB")),
                          QStringLiteral("#DIMS ROOTSTR, 5\n@SYSTEM_TITLE\n"
                                         "PRINTFORMW [%ROOTSTR + \"x\"%]\nQUIT\n"));
                {
                    const RunOutcome neg = runGame(negative.path(), {QStringLiteral("0")}, false);
                    verdict.require(matchesAnywhere(neg.output,
                                                    QStringLiteral("T\\.ERB:1:1.*ROOTSTR.*\\.ERH.*@函数")),
                                    QStringLiteral("顶层 #DIMS 提示缺失"));
                    verdict.require(matchesAnywhere(neg.output,
                                                    QStringLiteral("\\[parse error\\].*T\\.ERB:3:1.*变量 ROOTSTR 未声明")),
                                    QStringLiteral("ROOTSTR 未声明诊断缺失"));
                }

                // expectPhase 是诊断行前缀，judge 时与 expectText 同一条正则：
                //   · 装载期：[parse error] <文件>:<行>:<列>: <文本>
                //   · 运行期：[era.error] <文件>:<行>:<列>: 表达式 <AST>：<文本>
                // 运行期行首不止「表达式」——1e3502b 起报告先带位置前缀（便于和
                // 装载期同形排错），所以前缀只锚到 [era.error]。
                struct Undeclared {
                    const char* kind;
                    QString line;
                    int expectLine = 5;
                    QString expectText = QStringLiteral("未定义标识符");
                    QString expectPhase = QStringLiteral("[parse error]");
                    bool runtime = false;   // 运行期诊断：额外要求位置前缀
                };
                const QVector<Undeclared> kinds{
                    {Undeclared{.kind = "INT", .line = QStringLiteral("UDECL66 = 1")}},
                    {Undeclared{.kind = "STR", .line = QStringLiteral("UDECL66 = \"ab\"")}},
                    {Undeclared{.kind = "INDEX", .line = QStringLiteral("PRINTV UDECL66:0")}},
                    {Undeclared{.kind = "TOPLEVEL", .line = QStringLiteral("UDECL66 = 1"), .expectLine = 6}},
                    {Undeclared{.kind = "SYSTEM_STR", .line = QStringLiteral("S = \"ab\""),
                     .expectText = QStringLiteral("类型为 Int")}},
                    {Undeclared{.kind = "VARSIZE_LITERAL", .line = QStringLiteral("PRINTV VARSIZE(\"UDECL66\")"),
                     .expectLine = 6,
                     .expectText = QStringLiteral("VARSIZE：第1个参数(\"UDECL66\")不是变量名"),
                     .expectPhase = QStringLiteral("[era.error]"), .runtime = true}},
                    {Undeclared{.kind = "VARSIZE_DYNAMIC", .line = QStringLiteral("PRINTV VARSIZE(UNDECL_NAME66)"),
                     .expectLine = 8,
                     .expectText = QStringLiteral("VARSIZE：第1个参数(\"UDECL66\")不是变量名"),
                     .expectPhase = QStringLiteral("[era.error]"), .runtime = true}},
                    {Undeclared{.kind = "VARSIZE_FOR", .line = QStringLiteral("FOR LOCAL, 0, VARSIZE(\"UDECL66\")"),
                     .expectLine = 6,
                     .expectText = QStringLiteral("VARSIZE：第1个参数(\"UDECL66\")不是变量名"),
                     .expectPhase = QStringLiteral("[era.error]"), .runtime = true}},
                    {Undeclared{.kind = "VARSIZE_PRIVATE_OTHER", .line = QStringLiteral("FOR LOCAL, 0, VARSIZE(\"UDECL66\")"),
                     .expectLine = 6,
                     .expectText = QStringLiteral("VARSIZE：第1个参数(\"UDECL66\")不是变量名"),
                     .expectPhase = QStringLiteral("[era.error]"), .runtime = true}},
                    {Undeclared{.kind = "GETVAR", .line = QStringLiteral("PRINTV GETVAR(\"UDECL66:0\")"),
                     .expectText = QStringLiteral("未声明的变量名\"UDECL66\""),
                     .expectPhase = QStringLiteral("[era.error]"), .runtime = true}},
                    {Undeclared{.kind = "GETVARS", .line = QStringLiteral("PRINTS GETVARS(\"UDECL66:0\")"),
                     .expectText = QStringLiteral("未声明的变量名\"UDECL66\""),
                     .expectPhase = QStringLiteral("[era.error]"), .runtime = true}},
                    {Undeclared{.kind = "LITERAL", .line = QStringLiteral("PRINTL VARSIZE(\"UDECL66\")")}},
                };
                for (const Undeclared& kind : kinds) {
                    const QString k = QString::fromLatin1(kind.kind);
                    QStringList source;
                    if (k == QStringLiteral("TOPLEVEL")) source.append(QStringLiteral("#DIM UDECL66"));
                    source << QStringLiteral("@SYSTEM_TITLE") << QStringLiteral("CALL F66")
                           << QStringLiteral("QUIT") << QStringLiteral("@F66");
                    if (k == QStringLiteral("VARSIZE_DYNAMIC")) {
                        source << QStringLiteral("#DIMS UNDECL_NAME66")
                               << QStringLiteral("UNDECL_NAME66 '= \"UDECL66\"");
                    }
                    if (k.startsWith(QStringLiteral("VARSIZE_")))
                        source << QStringLiteral("PRINTL 66_VARSIZE_ENTERED");
                    source << kind.line;
                    if (k == QStringLiteral("VARSIZE_FOR") || k == QStringLiteral("VARSIZE_PRIVATE_OTHER"))
                        source << QStringLiteral("NEXT");
                    if (k.startsWith(QStringLiteral("VARSIZE_")))
                        source << QStringLiteral("PRINTL 66_VARSIZE_RETURNED");
                    if (k == QStringLiteral("LITERAL"))
                        source << QStringLiteral("PRINTL UDECL66:0") << QStringLiteral("X = 1")
                               << QStringLiteral("PRINTL X") << QStringLiteral("PRINTV X")
                               << QStringLiteral("PRINTL");
                    source << QStringLiteral("RETURN");
                    if (k == QStringLiteral("VARSIZE_PRIVATE_OTHER"))
                        source << QStringLiteral("@OTHER66") << QStringLiteral("#DIM UDECL66, 3")
                               << QStringLiteral("RETURN");
                    writeFile(negative.filePath(QStringLiteral("ERB/T.ERB")),
                              source.join(QLatin1Char('\n')) + QLatin1Char('\n'));

                    const RunOutcome neg = runGame(negative.path(), {QStringLiteral("0")}, false);
                    const QString& text = neg.output;
                    if (k == QStringLiteral("LITERAL")) {
                        bool ok = true;
                        for (const QString& literal : {QStringLiteral("VARSIZE(\"UDECL66\")"),
                                                       QStringLiteral("UDECL66:0"),
                                                       QStringLiteral("X"),
                                                       QStringLiteral("1")})
                            ok = ok && hasLine(text, literal);
                        ok = ok && !text.contains(QStringLiteral("[parse error]"))
                             && !text.contains(QStringLiteral("[era.error]"));
                        verdict.require(ok, QStringLiteral("66_LITERAL：未声明名被当成原文"));
                    } else {
                        const QString phasePattern =
                            QRegularExpression::escape(kind.expectPhase) + QStringLiteral(".*")
                            + QRegularExpression::escape(kind.expectText);
                        verdict.require(matchesAnywhere(text, phasePattern),
                                        QStringLiteral("66_%1：缺少 %2").arg(k, kind.expectText));
                        if (!kind.runtime) {
                            verdict.require(matchesAnywhere(
                                                text, QStringLiteral("\\[parse error\\].*T\\.ERB:%1:1.*%2")
                                                          .arg(kind.expectLine)
                                                          .arg(QRegularExpression::escape(kind.expectText))),
                                            QStringLiteral("66_%1：缺少行 %2 的装载诊断").arg(k).arg(kind.expectLine));
                        } else {
                            verdict.require(!text.contains(QStringLiteral("[parse error]")),
                                            QStringLiteral("66_%1：不应出现装载错误").arg(k));
                            verdict.require(text.contains(QStringLiteral("执行出错（Error）")),
                                            QStringLiteral("66_%1：缺少执行出错").arg(k));
                            // 运行期诊断也要指到出错那一行：只锚「表达式」会漏掉位置
                            // 前缀，出错行号就没人核对了。
                            verdict.require(
                                matchesAnywhere(
                                    text, QStringLiteral("\\[era\\.error\\] [^\\n]*T\\.ERB:%1:1: .*%2")
                                              .arg(kind.expectLine)
                                              .arg(QRegularExpression::escape(kind.expectText))),
                                QStringLiteral("66_%1：运行期诊断缺少 T.ERB:%2:1 位置")
                                    .arg(k).arg(kind.expectLine));
                        }
                        if (k.startsWith(QStringLiteral("VARSIZE_"))) {
                            verdict.require(hasLine(text, QStringLiteral("66_VARSIZE_ENTERED")),
                                            QStringLiteral("66_%1：应进入 VARSIZE 表达式").arg(k));
                            verdict.require(!hasLine(text, QStringLiteral("66_VARSIZE_RETURNED")),
                                            QStringLiteral("66_%1：不应执行到 RETURN 之后").arg(k));
                        }
                        if (k == QStringLiteral("INT") || k == QStringLiteral("STR"))
                            verdict.require(!text.contains(QStringLiteral("类型为 Int")),
                                            QStringLiteral("66_%1：未声明名不应被判为 Int").arg(k));
                        if (k == QStringLiteral("TOPLEVEL")) {
                            verdict.require(matchesAnywhere(text, QStringLiteral("T\\.ERB:1:1.*UDECL66.*\\.ERH.*@函数")),
                                            QStringLiteral("66_TOPLEVEL：缺少顶层 #DIM 提示"));
                            verdict.require(matchesAnywhere(text, QStringLiteral("曾在.*:1.*顶层 #DIM")),
                                            QStringLiteral("66_TOPLEVEL：缺少顶层声明回溯"));
                        }
                    }
                }
                // 未被调用的 VARSIZE 不应在装载期报错（惰性检查）。
                writeFile(negative.filePath(QStringLiteral("ERB/T.ERB")),
                          QStringLiteral("@SYSTEM_TITLE\nPRINTL 66_VARSIZE_UNCALLED_OK\nQUIT\n"
                                         "@UNUSED66\nFOR LOCAL, 0, VARSIZE(\"UDECL66\")\nNEXT\nRETURN\n"
                                         "@OTHER66\n#DIM UDECL66, 3\nRETURN\n"));
                {
                    const RunOutcome neg = runGame(negative.path(), {QStringLiteral("0")}, false);
                    bool ok = hasLine(neg.output, QStringLiteral("66_VARSIZE_UNCALLED_OK"));
                    ok = ok && !neg.output.contains(QStringLiteral("[parse error]"))
                         && !neg.output.contains(QStringLiteral("[era.error]"))
                         && !neg.output.contains(QStringLiteral("执行出错"));
                    verdict.require(ok, QStringLiteral("66_VARSIZE_UNCALLED：未调用的 VARSIZE 不应报错"));
                    out << neg.output;
                }
                break;
            }
            case 3: {
                // 负向夹具：孤立反斜杠在装载期就是 CodeEE。
                QTemporaryDir negative;
                if (!negative.isValid()
                    || !QDir().mkpath(negative.filePath(QStringLiteral("CSV")))
                    || !QDir().mkpath(negative.filePath(QStringLiteral("ERB")))) {
                    verdict.require(false, QStringLiteral("无法准备负向夹具目录"));
                    break;
                }
                writeFile(negative.filePath(QStringLiteral("CSV/_default.config")),
                          QStringLiteral("; minimal CSV directory for literal escape diagnostics\n"));
                const QVector<QPair<QString, QString>> escapes{
                    {QStringLiteral("LITERAL"), QStringLiteral("SPLIT \"A\", \"\\")},
                    {QStringLiteral("FORM_LITERAL"), QStringLiteral("PRINTS @\"abc\\")},
                    {QStringLiteral("PRINTFORM"), QStringLiteral("PRINTFORM abc\\")},
                };
                for (const auto& escape : escapes) {
                    writeFile(negative.filePath(QStringLiteral("ERB/T.ERB")),
                              QStringLiteral("@SYSTEM_TITLE\n#DIMS R, 4\n%1\nQUIT\n").arg(escape.second));
                    const RunOutcome neg = runGame(negative.path(), {QStringLiteral("0")}, false);
                    verdict.require(
                        matchesAnywhere(neg.output,
                                        QStringLiteral("\\[parse error\\].*T\\.ERB:3:1.*字符逃逸缺失")),
                        QStringLiteral("%1_DANGLING_ESCAPE_LOAD_ERROR：缺少装载期诊断").arg(escape.first));
                    out << neg.output;
                }
                break;
            }
            default:
                break;
            }

            if (number == 22) {
                // VarExt 生命周期需要独立 CSV 与独立存/读进程。
                const QString cli = qEnvironmentVariable("ERA_TEST_CLI");
                if (!cli.isEmpty()) {
                    QProcess process;
                    process.setProcessChannelMode(QProcess::MergedChannels);
                    process.start(QStringLiteral("python3"),
                                  {QStringLiteral("test/run_extension_lifetimes.py"), cli,
                                   QDir(QStringLiteral(EMUERA_SOURCE_DIR)).filePath(QStringLiteral("test/example"))});
                    const bool finished = process.waitForStarted(10000) && process.waitForFinished(-1);
                    out << QString::fromUtf8(process.readAll());
                    verdict.require(finished && process.exitCode() == 0,
                                    QStringLiteral("VarExt 生命周期契约失败"));
                }
            }

            // 场景内的宿主契约（终止/重启、C# 交互、缺失 API）：按场景选择。
            {
                const QString cli = qEnvironmentVariable("ERA_TEST_CLI");
                if (!cli.isEmpty()) {
                    for (const QString& script : {QStringLiteral("test/run_example_contracts.py"),
                                                  QStringLiteral("test/run_interaction_contracts.py")}) {
                        QProcess process;
                        process.setProcessChannelMode(QProcess::MergedChannels);
                        process.start(QStringLiteral("python3"),
                                      {script, cli, game.path(), QString::number(number)});
                        const bool finished = process.waitForStarted(10000) && process.waitForFinished(-1);
                        const QString text = QString::fromUtf8(process.readAll());
                        out << text;
                        verdict.require(finished && process.exitCode() == 0,
                                        QStringLiteral("%1（场景 %2）失败").arg(script).arg(number));
                    }
                }
            }

            if (verdict.ok) {
                out << "[PASS] 场景 " << number << ": " << entry.name << '\n';
            } else {
                out << "[FAIL] 场景 " << number << ": " << entry.name << " —— " << verdict.summary() << '\n';
                failed.append(QString::number(number));
            }
            out.flush();
        }
        result.ok = failed.isEmpty();
        result.ms = timer.elapsed();
        if (!failed.isEmpty())
            result.tail = QStringLiteral("失败场景：%1").arg(failed.join(QStringLiteral(",")));
        if (result.ok)
            out << "\n[PASS] 全部 " << sceneNumbers.size() << " 个场景完成\n";
        return result;
    }});

    // ---- 输入/屏幕/命令三条通道（原 dbus_channel：不再经 D-Bus 中转）----
    jobs.append(NamedJob{QStringLiteral("input_channel"), []() {
        Result result;
        result.name = QStringLiteral("input_channel");
        QElapsedTimer timer;
        timer.start();

        QTemporaryDir game;
        if (!game.isValid()) {
            result.tail = QStringLiteral("无法创建临时游戏目录");
            return result;
        }
        QDir().mkpath(game.filePath(QStringLiteral("CSV")));
        QDir().mkpath(game.filePath(QStringLiteral("ERB")));
        // INPUT 让引擎停在等待输入上，input() 才能把编号交付给 RESULT:0。
        writeFile(game.filePath(QStringLiteral("CSV/_default.config")), QStringLiteral("; minimal\n"));
        writeFile(game.filePath(QStringLiteral("ERB/T.ERB")),
                  QStringLiteral("@SYSTEM_TITLE\nPRINTL CHANNEL_OK\nINPUT\n"
                                 "PRINTFORML CHANNEL_INPUT_OK:%RESULT:0%\nINPUT\nQUIT\n"));

        // 三条通道都经同一入口：input() 压入数值输入，sendCommand() 压入调试命令
        // （:state 由主循环执行并打印状态），quit() 收尾。命令在 run() 之前入队。
        local::test_cli session;
        session.config.directory = game.path();
        session.config.openStdin = false;
        session.config.interactive = false;
        session.config.stderrDebug = false;
        session.config.frameLimit = 0;
        const QStringList idleDebug = session.debugInfo();
        session.input(7);
        session.sendCommand(QStringLiteral(":state"));

        int exitCode = -1;
        QString output;
        {
            StdoutCapture capture;
            exitCode = session.run();
            output = capture.text();
        }
        const QStringList screen = session.lastScreen();

        const bool screenOk = !screen.isEmpty()
                              && screen.join(QLatin1Char('\n')).contains(QStringLiteral("CHANNEL_INPUT_OK:7"));
        const bool inputOk = output.contains(QStringLiteral("CHANNEL_INPUT_OK:7"));
        const bool stateOk = output.contains(QStringLiteral("systemState="));
        const bool debugOk = !idleDebug.isEmpty();
        result.ok = exitCode == 0 && inputOk && stateOk && screenOk && debugOk;
        result.note = QStringLiteral("input()/sendCommand()/screen()/debugInfo() 通路正常");
        if (!result.ok) {
            result.tail = QStringLiteral("exit=%1 input=%2 state=%3 screen=%4 debug=%5\n%6")
                              .arg(exitCode).arg(inputOk).arg(stateOk).arg(screenOk).arg(debugOk)
                              .arg(tailOf(output));
        }
        result.ms = timer.elapsed();
        return result;
    }});

    // ---- 运行器协议（原 test_example_runner.py）----
    jobs.append(NamedJob{QStringLiteral("runner_contract"), []() {
        Result result;
        result.name = QStringLiteral("runner_contract");
        QElapsedTimer timer;
        timer.start();

        // 1. 场景号协议：历史别名与越界编号必须在启动引擎前被拒绝。
        const QStringList badArguments{
            QStringLiteral("--case 1"), QString(), QStringLiteral("-2"), QStringLiteral("01"),
            QStringLiteral("1 2"),
        };
        bool ok = true;
        QStringList notes;
        const QString self = QCoreApplication::applicationFilePath();
        for (const QString& bad : badArguments) {
            QProcess process;
            process.setProcessChannelMode(QProcess::MergedChannels);
            QStringList arguments;
            if (bad.isEmpty()) arguments << QStringLiteral("--scene") << QStringLiteral("999");
            else if (bad.contains(QLatin1Char(' '))) arguments = bad.split(QLatin1Char(' '));
            else arguments << bad;
            process.start(self, arguments);
            const bool finished = process.waitForStarted(10000) && process.waitForFinished(20000);
            if (!finished || process.exitCode() != 2) {
                ok = false;
                notes << QStringLiteral("未拒绝协议 %1（退出码 %2）").arg(bad).arg(process.exitCode());
            }
        }

        // 2. 终态闸门：只有「全部断言通过 + Halt」才算通过。
        struct GateCase { const char* name; QString body; bool expected; };
        const QVector<GateCase> cases{
            {.name = "completed", .body = QStringLiteral("QUIT\n"), .expected = true},
            {.name = "error_after_summary",
             .body = QStringLiteral("THROW runner_after_summary\n"), .expected = false},
            {.name = "unfinished_after_summary",
             .body = QStringLiteral("INPUT\nINPUT\nINPUT\nINPUT\n"), .expected = false},
            {.name = "invalid_after_summary",
             .body = QStringLiteral("NO_SUCH_RUNNER_COMMAND\n"), .expected = false},
        };
        QTemporaryDir game;
        if (!game.isValid()
            || !QDir().mkpath(game.filePath(QStringLiteral("CSV")))
            || !QDir().mkpath(game.filePath(QStringLiteral("ERB")))) {
            result.tail = QStringLiteral("无法准备运行器契约目录");
            return result;
        }
        writeFile(game.filePath(QStringLiteral("CSV/_default.config")),
                  QStringLiteral("; minimal runner contract\n"));
        for (const GateCase& gate : cases) {
            writeFile(game.filePath(QStringLiteral("ERB/T.ERB")),
                      QStringLiteral("@SYSTEM_TITLE\nPRINTL ★ 全部断言通过（ALL PASS）★\n") + gate.body);
            const RunOutcome outcome = runGame(game.path(), {}, /*checkMode*/ true);
            const Verdict verdict = sceneGate(outcome);
            if (verdict.ok != gate.expected) {
                ok = false;
                notes << QStringLiteral("%1：闸门 %2（应为 %3）")
                             .arg(QString::fromLatin1(gate.name))
                             .arg(verdict.ok ? QStringLiteral("通过") : QStringLiteral("失败"))
                             .arg(gate.expected ? QStringLiteral("通过") : QStringLiteral("失败"));
            }
        }
        result.ok = ok;
        if (!ok) result.tail = notes.join(QLatin1Char('\n'));
        result.ms = timer.elapsed();
        return result;
    }});

    // ---- 其余脚本级闸门（工作区/协议/传输）----
    for (const QString& script : {QStringLiteral("test_erb_workspace.py"), QStringLiteral("test_eproto.py"),
                                  QStringLiteral("test_transport.py")}) {
        if (!QFileInfo::exists(script)) continue;
        const QString name = QFileInfo(script).completeBaseName();
        jobs.append(NamedJob{name, [script, name]() {
            Result result;
            result.name = name;
            QElapsedTimer timer;
            timer.start();
            QProcess process;
            process.setProcessChannelMode(QProcess::MergedChannels);
            process.setWorkingDirectory(QStringLiteral(EMUERA_SOURCE_DIR));
            process.start(QStringLiteral("python3"), {script});
            if (!process.waitForStarted(10000)) {
                result.tail = QStringLiteral("无法启动 python3");
            } else {
                process.waitForFinished(-1);
                result.ok = process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
                result.tail = tailOf(QString::fromUtf8(process.readAll()));
            }
            result.ms = timer.elapsed();
            return result;
        }});
    }

    // `--scene N` 就只跑那一局：通道/协议子任务在全量运行时才有意义。
    if (sceneOnly > 0) {
        QVector<NamedJob> filtered;
        for (const NamedJob& job : jobs)
            if (job.name == QLatin1String("scenes")) filtered.append(job);
        jobs = filtered;
    }

    if (listOnly) {
        out << "统一测试入口：共 " << jobs.size() << " 项（工作目录 " << sourceDir << "）\n";
        for (const NamedJob& job : jobs)
            out << "  " << job.name << '\n';
        out << "  场景 1.." << registry.scenes.size() << " 包含在 scenes 内（--scene N 单跑）\n";
        out.flush();
        return 0;
    }

    if (!only.isEmpty()) {
        QVector<NamedJob> filtered;
        for (const NamedJob& job : jobs)
            if (job.name.contains(only)) filtered.append(job);
        jobs = filtered;
    }
    if (jobs.isEmpty()) { err << "没有匹配的子任务\n"; return 2; }

    out << "统一测试入口：共 " << jobs.size() << " 项（工作目录 " << sourceDir << "）\n";
    QVector<Result> results;
    QElapsedTimer total;
    total.start();

    // 并行度只作用于脚本闸门：场景/通道在本进程内串行（同一份引擎状态）。
    QVector<int> processJobs;
    QVector<int> inProcessJobs;
    for (int i = 0; i < jobs.size(); ++i) {
        if (jobs.at(i).name == QLatin1String("scenes")
            || jobs.at(i).name == QLatin1String("input_channel")
            || jobs.at(i).name == QLatin1String("runner_contract"))
            inProcessJobs.append(i);
        else
            processJobs.append(i);
    }

    for (int base = 0; base < processJobs.size(); base += parallel) {
        const int end = qMin(base + parallel, processJobs.size());
        QVector<QProcess*> running;
        QVector<QElapsedTimer*> timers;
        for (int i = base; i < end; ++i) {
            // 脚本闸门：以独立进程跑（python3），与场景无关。
            const QString script = jobs.at(processJobs.at(i)).name;
            QString program = QStringLiteral("python3");
            QStringList arguments;
            if (script == QLatin1String("doc_smoke")) arguments << QStringLiteral("test/check_doc_smoke.py");
            else if (script == QLatin1String("doc_sections")) arguments << QStringLiteral("test/gen_doc_sections.py") << QStringLiteral("--check");
            else if (script == QLatin1String("doc_coverage")) arguments << QStringLiteral("test/gen_coverage.py") << QStringLiteral("--check");
            else if (script == QLatin1String("doc_audit")) arguments << QStringLiteral("test/audit_doc_smoke.py");
            else if (script == QLatin1String("doc_examples")) arguments << QStringLiteral("test/gen_doc_examples.py") << QStringLiteral("--check");
            else if (script == QLatin1String("erb_fixture_roles")) arguments << QStringLiteral("test/check_erb_fixtures.py");
            else if (script == QLatin1String("known_defects")) arguments << QStringLiteral("test/gen_known_defects.py") << QStringLiteral("--check");
            else if (script == QLatin1String("example_ext")) {
                // 扩展场景：一局 test/example_ext（场景 0）。
                // 运行期测试不读取失败收集表 ext_commands.tsv。
                // 自己解析 test_cli：ctest 会给 ERA_TEST_CLI，手工跑时退到同目录。
                QString cli = qEnvironmentVariable("ERA_TEST_CLI");
                if (cli.isEmpty())
                    cli = QCoreApplication::applicationDirPath() + QStringLiteral("/test_cli");
                arguments << QStringLiteral("test/example_ext/check_ext_commands.py")
                          << QStringLiteral("--cli") << cli;
            }
            else if (QFileInfo::exists(QStringLiteral("test/%1.py").arg(script)))
                arguments << QStringLiteral("test/%1.py").arg(script);
            else continue;
            auto* process = new QProcess;
            auto* timer = new QElapsedTimer;
            timer->start();
            QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
            env.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("offscreen"));
            env.insert(QStringLiteral("ERA_TEST_CLI"), qEnvironmentVariable("ERA_TEST_CLI"));
            env.insert(QStringLiteral("ERA_TEST_UNIFIED"), QCoreApplication::applicationFilePath());
            process->setProcessEnvironment(env);
            process->setProcessChannelMode(QProcess::MergedChannels);
            process->setWorkingDirectory(sourceDir);
            process->start(program, arguments);
            process->setProperty("jobName", script);
            running.push_back(process);
            timers.push_back(timer);
        }
        for (int k = 0; k < running.size(); ++k) {
            QProcess* process = running.at(k);
            Result result;
            result.name = process->property("jobName").toString();
            if (!process->waitForStarted(10000)) {
                result.tail = QStringLiteral("无法启动进程");
            } else {
                process->waitForFinished(-1);
                result.ok = process->exitStatus() == QProcess::NormalExit && process->exitCode() == 0;
                result.tail = tailOf(QString::fromUtf8(process->readAll()));
            }
            result.ms = timers.at(k)->elapsed();
            results.push_back(result);
            out << (result.ok ? "[PASS] " : "[FAIL] ") << result.name
                << " (" << result.ms << " ms)\n";
            if (!result.ok && !result.tail.isEmpty()) out << result.tail << "\n";
            out.flush();
            delete process;
            delete timers.at(k);
        }
    }

    for (const int index : inProcessJobs) {
        const NamedJob& job = jobs.at(index);
        const Result result = job.run();
        results.push_back(result);
        out << (result.ok ? "[PASS] " : "[FAIL] ") << result.name
            << " (" << result.ms << " ms)";
        if (!result.note.isEmpty()) out << " " << result.note;
        out << "\n";
        if (!result.ok && !result.tail.isEmpty()) out << result.tail << "\n";
        out.flush();
    }

    int failed = 0, skipped = 0;
    for (const Result& result : results) {
        if (result.skipped) ++skipped;
        else if (!result.ok) ++failed;
    }
    out << "\n合计 " << results.size() << " 项："
        << (results.size() - failed - skipped) << " 通过，"
        << failed << " 失败，" << skipped << " 跳过；用时 " << total.elapsed() << " ms\n";
    return failed == 0 ? 0 : 1;
}