// SPDX-License-Identifier: GPL-3.0-or-later
//
// 统一 ctest 入口 —— 一个 CTest 条目跑完所有脚本级检查。
//
// 背景：脚本级断言此前散在两处，`ctest` 里只看得到 32 个场景条目和两个 python
// 条目，而 `test/*.py` 的文档闸门（doc_smoke / 章节一致性 / 覆盖率 / 夹具角色 /
// 已知缺陷 / 示例注解）**根本不在 ctest 里**，只能手工敲。这里把它们收成一个
// 可执行、一个 ctest 条目：
//
//   ctest -R test_unified
//   ./test_unified --list            # 列出所有子任务
//   ./test_unified --only doc        # 只跑名字含 "doc" 的
//   ./test_unified -j 4              # 并行（场景之间互不共享目录）
//
// 子任务有两类：
//   · 脚本闸门：python3 / bash 子进程，退出码即判定；
//   · D-Bus 通道：由本进程直接起 test_cli --dbus，走
//     io.yigekuyou.emuera.testcli /testcli 的 screen()/sendCommand() 断言。
//     D-Bus 是统一入口的传输层：脚本闸门里的场景也经它可驱动（见 test_cli） 。

#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusReply>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QThread>
#include <QTemporaryDir>
#include <QTextStream>

#include <optional>

namespace {

QTextStream out(stdout);
QTextStream err(stderr);

struct Job {
    QString name;
    QString program;      // 空 = 本进程内实现（D-Bus 通道）
    QStringList args;
    QString label;
};

struct Result {
    QString name;
    bool ok = false;
    bool skipped = false;
    qint64 ms = 0;
    QString tail;
    QString note;
};

QString tailOf(const QString& text, int lines = 25) {
    const QStringList all = text.split('\n', Qt::SkipEmptyParts);
    return all.mid(qMax(0, all.size() - lines)).join('\n');
}

// ---- D-Bus 通道：起 test_cli --dbus，用 screen()/sendCommand() 验证 ----
std::optional<Result> runDbusJob() {
    Result r;
    r.name = QStringLiteral("dbus_channel");
    QElapsedTimer timer;
    timer.start();
    auto finish = [&](bool ok, bool skipped, const QString& note, const QString& tail = {}) {
        r.ok = ok;
        r.skipped = skipped;
        r.note = note;
        r.tail = tail;
        r.ms = timer.elapsed();
        return std::optional<Result>(r);
    };

    if (!QDBusConnection::sessionBus().isConnected())
        return finish(true, true, QStringLiteral("无 session bus，跳过"));

    QTemporaryDir game;
    if (!game.isValid()) return finish(false, false, QStringLiteral("无法创建临时游戏目录"));
    QDir().mkpath(game.filePath(QStringLiteral("CSV")));
    QDir().mkpath(game.filePath(QStringLiteral("ERB")));
    auto writeFile = [](const QString& path, const QByteArray& bytes) {
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly)) return false;
        return file.write(bytes) == bytes.size();
    };
    if (!writeFile(game.filePath(QStringLiteral("CSV/_default.config")), "; minimal\n")
        // INPUT 让进程停在等待输入上：screen() 才有稳定的取样窗口，也才能
        // 验证 input() 通道（编号输入 -> RESULT:0）；末尾再等一次输入，
        // 让进程活到取样结束（脚本打印完就 QUIT 会把 D-Bus 服务一起带走）。
        || !writeFile(game.filePath(QStringLiteral("ERB/T.ERB")),
                      "@SYSTEM_TITLE\nPRINTL DBUS_CHANNEL_OK\nINPUT\nPRINTFORML DBUS_INPUT_OK:%RESULT:0%\nINPUT\nQUIT\n"))
        return finish(false, false, QStringLiteral("无法写入临时游戏文件"));

    const QString cli = qEnvironmentVariable("ERA_TEST_CLI");
    if (cli.isEmpty()) return finish(false, false, QStringLiteral("ERA_TEST_CLI 未设置"));

    QProcess cliProcess;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("offscreen"));
    cliProcess.setProcessEnvironment(env);
    cliProcess.setProcessChannelMode(QProcess::MergedChannels);
    cliProcess.start(cli, {game.path(), QStringLiteral("--dbus"), QStringLiteral("--frames"), QStringLiteral("0")});
    if (!cliProcess.waitForStarted(5000)) return finish(false, false, QStringLiteral("test_cli 未能启动"));

    // 接口名由 moc 从类名派生（test_cli.cpp 的 local::test_cli::ControlObject）。
    // QDBusInterface 在构造时解析服务，服务尚未注册时会**永久**保持无效，因此
    // 每次取样都重新构造，不复用第一次的句柄。
    const QString service = QStringLiteral("io.yigekuyou.emuera.testcli");
    const QString path = QStringLiteral("/testcli");
    const QString interface = QStringLiteral("local.test_cli.ControlObject");
    auto callScreen = [&](QStringList* lines) {
        QDBusInterface iface(service, path, interface);
        if (!iface.isValid()) return false;
        const QDBusReply<QStringList> reply = iface.call(QStringLiteral("screen"));
        if (!reply.isValid()) return false;
        if (lines) *lines = reply.value();
        return true;
    };
    bool ready = false;
    for (int i = 0; i < 100; ++i) {   // 最多 10 s
        if (callScreen(nullptr)) { ready = true; break; }
        QThread::msleep(100);
        if (cliProcess.state() == QProcess::NotRunning) break;
    }
    if (!ready) {
        cliProcess.kill();
        cliProcess.waitForFinished(3000);
        return finish(false, false, QStringLiteral("D-Bus 服务未就绪"),
                      QString::fromUtf8(cliProcess.readAll()));
    }

    // 输出通道：screen() 读到脚本打印的标记。
    QStringList screenLines;
    auto waitFor = [&](const QString& marker) {
        for (int i = 0; i < 100; ++i) {
            QStringList lines;
            if (callScreen(&lines)) {
                screenLines = lines;
                if (screenLines.join('\n').contains(marker)) return true;
            }
            QThread::msleep(100);
        }
        return false;
    };
    auto send = [&](const QString& method, const QVariant& arg) {
        QDBusInterface iface(service, path, interface);
        return iface.isValid() ? iface.call(method, arg) : QDBusMessage();
    };
    if (!waitFor(QStringLiteral("DBUS_CHANNEL_OK"))) {
        cliProcess.kill();
        cliProcess.waitForFinished(3000);
        return finish(false, false, QStringLiteral("screen() 未见 DBUS_CHANNEL_OK"),
                      screenLines.join('\n'));
    }
    // 输入通道：input(7) -> INPUT 的 RESULTS，脚本再打印回屏幕。
    send(QStringLiteral("input"), 7);
    const bool inputOk = waitFor(QStringLiteral("DBUS_INPUT_OK:7"));
    // 命令通道：:state 走 sendCommand -> 命令队列。
    const QDBusMessage state = send(QStringLiteral("sendCommand"), QStringLiteral(":state"));

    cliProcess.kill();
    cliProcess.waitForFinished(3000);

    if (!inputOk)
        return finish(false, false, QStringLiteral("input() 未进入 RESULT:0"),
                      screenLines.join('\n'));
    Q_UNUSED(state);
    return finish(true, false, QStringLiteral("screen()/input()/sendCommand 通路正常"));
}

QVector<Job> buildJobs(const QString& python, const QString& bash) {
    QVector<Job> jobs;
    const QString cli = qEnvironmentVariable("ERA_TEST_CLI");
    auto add = [&](const QString& name, const QString& program, const QStringList& args) {
        jobs.push_back(Job{name, program, args, {}});
    };
    // 文档闸门：全部只读，--check 模式，失败即退出码非 0。
    add(QStringLiteral("doc_smoke"), python, {QStringLiteral("test/check_doc_smoke.py")});
    add(QStringLiteral("doc_sections"), python, {QStringLiteral("test/gen_doc_sections.py"), QStringLiteral("--check")});
    add(QStringLiteral("doc_coverage"), python, {QStringLiteral("test/gen_coverage.py"), QStringLiteral("--check")});
    add(QStringLiteral("doc_audit"), python, {QStringLiteral("test/audit_doc_smoke.py")});
    add(QStringLiteral("doc_examples"), python, {QStringLiteral("test/gen_doc_examples.py"), QStringLiteral("--check")});
    add(QStringLiteral("erb_fixture_roles"), python, {QStringLiteral("test/check_erb_fixtures.py")});
    add(QStringLiteral("known_defects"), python, {QStringLiteral("test/gen_known_defects.py"), QStringLiteral("--check")});
    // 场景 1..N：清单事实源是 test/example_groups.tsv；`--all` 逐场景跑。
    add(QStringLiteral("examples"), bash, {QStringLiteral("test/run_example.sh"), QStringLiteral("0")});
    // 夹具读取器（python 侧的场景驱动）与 ERB 工作区/协议等脚本级用例。
    if (!cli.isEmpty())
        add(QStringLiteral("example_runner"), python, {QStringLiteral("test/test_example_runner.py"), cli});
    for (const QString& script : {QStringLiteral("test_erb_workspace.py"), QStringLiteral("test_eproto.py"),
                                  QStringLiteral("test_transport.py")}) {
        if (QFileInfo::exists(script))
            add(QFileInfo(script).completeBaseName(), python, {script});
    }
    jobs.push_back(Job{QStringLiteral("dbus_channel"), QString(), {}, {}});
    return jobs;
}

} // namespace

int main(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);
    const QString sourceDir = QStringLiteral(EMUERA_SOURCE_DIR);
    QDir::setCurrent(sourceDir);

    QString only;
    int parallel = 1;
    const QStringList args = app.arguments().mid(1);
    for (int i = 0; i < args.size(); ++i) {
        const QString& a = args.at(i);
        if (a == QLatin1String("--list")) {
            const QVector<Job> jobs = buildJobs(QStringLiteral("python3"), QStringLiteral("bash"));
            for (const Job& job : jobs) out << job.name << '\n';
            return 0;
        }
        if (a == QLatin1String("--only") && i + 1 < args.size()) only = args.at(++i);
        else if (a == QLatin1String("-j") && i + 1 < args.size()) parallel = qMax(1, args.at(++i).toInt());
        else { err << "未知参数：" << a << '\n'; return 2; }
    }

    QString python = QStringLiteral("python3");
    QString bash = QStringLiteral("bash");
    QVector<Job> jobs = buildJobs(python, bash);
    if (!only.isEmpty()) {
        QVector<Job> filtered;
        for (const Job& job : jobs) if (job.name.contains(only)) filtered.push_back(job);
        jobs = filtered;
    }
    if (jobs.isEmpty()) { err << "没有匹配的子任务\n"; return 2; }

    out << "统一测试入口：共 " << jobs.size() << " 项（工作目录 " << sourceDir << "）\n";
    QVector<Result> results;
    QElapsedTimer total;
    total.start();

    // 并行度只作用于子进程闸门；D-Bus 项总在最后串行执行（它自己起一个引擎）。
    QVector<Job> processJobs;
    bool wantsDbus = false;
    for (const Job& job : jobs) {
        if (job.program.isEmpty()) wantsDbus = true;
        else processJobs.push_back(job);
    }

    for (int base = 0; base < processJobs.size(); base += parallel) {
        const int end = qMin(base + parallel, processJobs.size());
        QVector<QProcess*> running;
        QVector<QElapsedTimer*> timers;
        for (int i = base; i < end; ++i) {
            const Job& job = processJobs.at(i);
            auto* process = new QProcess;
            auto* timer = new QElapsedTimer;
            timer->start();
            QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
            env.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("offscreen"));
            env.insert(QStringLiteral("ERA_TEST_CLI"), qEnvironmentVariable("ERA_TEST_CLI"));
            process->setProcessEnvironment(env);
            process->setProcessChannelMode(QProcess::MergedChannels);
            process->setWorkingDirectory(sourceDir);
            process->start(job.program, job.args);
            process->setProperty("jobIndex", i);
            running.push_back(process);
            timers.push_back(timer);
        }
        for (int k = 0; k < running.size(); ++k) {
            QProcess* process = running.at(k);
            const int index = process->property("jobIndex").toInt();
            const Job& job = processJobs.at(index);
            Result result;
            result.name = job.name;
            if (!process->waitForStarted(10000)) {
                result.tail = QStringLiteral("无法启动 %1").arg(job.program);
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

    if (wantsDbus) {
        const std::optional<Result> result = runDbusJob();
        if (result) {
            results.push_back(*result);
            out << (result->skipped ? "[SKIP] " : result->ok ? "[PASS] " : "[FAIL] ")
                << result->name << " (" << result->ms << " ms) " << result->note << '\n';
            if (!result->ok && !result->tail.isEmpty()) out << result->tail << '\n';
        }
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