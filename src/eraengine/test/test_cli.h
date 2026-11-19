// SPDX-License-Identifier: GPL-3.0-or-later
//
// local::test_cli —— 控制台会话：引擎 + 输入通道 + 屏幕/调试快照。
//
// 流程与 `appemuera` 完全一致：
//     setGameDirectory(dir) → 装载配置/CSV/ERB → runSystem()
//     → 系统状态机与脚本交替推进，直到「等待输入」/ 结束 / 出错
// 区别只在呈现与交互：把 ConsoleBackend 的行缓冲打印到 stdout，输入来自
// stdin / --script / D-Bus / socket 或**同进程调用者**。
//
// 两种宿主：
//   · test_cli.cpp 的 main —— 命令行工具（解析 argv → run()）；
//   · test_unified   —— 直接持有本类，在同一进程里逐场景驱动（无子进程、无 D-Bus）。
//
// 因此外部通道协议进了本类的槽：input/inputString/mouseKey/sendCommand 把命令
// 压进同一个队列，screen/debugInfo/suspects 读同一份快照。D-Bus 只是该队列的
// 一个入口，不再是唯一入口。
#pragma once

#include <QObject>
#include <QString>
#include <QStringList>

#include <optional>

#include "eraengine.h"

class ConsoleBackend;
class ProcessState;
class SystemStateMachine;

namespace local {

class test_cli : public QObject {
    Q_OBJECT
public:
    // 原 main 的选项集合。进程内调用者直接填字段；CLI 由 parseArguments 填。
    struct Config {
        QString directory;      // 游戏目录（必须直接包含 CSV 和 ERB）
        QStringList scripted;   // --script：按序列自动输入
        bool interactive = true;// 交互（stdin）模式
        bool openStdin = true;  // 是否挂 QSocketNotifier(STDIN)；进程内宿主须关闭
        bool appendLog = false;
        bool withModel = false;
        bool withPlane = false;
        bool withDebug = false;
        bool withColor = false;
        bool withAnsi = false;
        bool stderrDebug = true;
        bool checkMode = false; // 渲染自检：可疑即返回 2
        int frameLimit = 30;    // 屏幕快照上限（0 = 不限）
        bool useDBus = false;
        QString socketPath;
        int tcpPort = 0;
        bool paced = false;
        int frameMs = 16;
        int runMs = 0;
        quint32 seed = 0;
        bool hasSeed = false;
        bool autoBranch = false;
        int branchSeed = 0;
        bool hasBranchSeed = false;
    };

    explicit test_cli(QObject* parent = nullptr);

    // argv → Config。返回 std::nullopt 表示继续运行；有值即进程退出码
    // （--help 为 0，未知参数为 2）。
    static std::optional<int> parseArguments(int argc, char* argv[], Config& config);

    Config config;

    // ---- 外部通道协议（原 ControlObject；D-Bus / socket / 同进程共用）----
    Q_SCRIPTABLE void input(int value);
    Q_SCRIPTABLE void inputString(const QString& value);
    Q_SCRIPTABLE void mouseKey(int type, int r1, int r2, int r3, int r4);
    Q_SCRIPTABLE void sendCommand(const QString& command);
    Q_SCRIPTABLE QStringList screen();
    Q_SCRIPTABLE QStringList debugInfo();
    Q_SCRIPTABLE QStringList suspects();
    Q_SCRIPTABLE void quit();

    // 跑完一局，返回退出码：0 = 正常收尾，2 = --check 自检可疑。
    int run();

    // 末帧 / 自检累计（run() 返回后可读）
    QStringList lastScreen() const { return m_lastScreen; }
    QStringList checkedSuspects() const { return m_suspects; }

signals:
    Q_SCRIPTABLE void screenChanged(const QStringList& lines);
    Q_SCRIPTABLE void debugMessage(const QString& message);

private:
    void debug(const QString& message);

    EraEngine m_engine;
    ConsoleBackend* m_console = nullptr;
    ProcessState* m_state = nullptr;
    bool m_withModel = false;
    bool m_withPlane = false;
    bool m_stderrDebug = true;
    QList<QString> m_pending;      // 外部命令队列（D-Bus / socket / 同进程）
    QStringList m_lastScreen;
    QStringList m_suspects;
};

} // namespace local