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
#pragma once

#include <QObject>
#include <functional>
#ifdef EMUERA_HAS_DBUS
#include <QDBusContext>
#endif
#include <QString>

class EraEngine;
class ConsoleBackend;
class GuiManager;

// ---------------------------------------------------------------------------
// EraDBusDebug —— 运行中的 GUI（appemuera）的 D-Bus 检查/控制入口
//
// 服务名 io.yigekuyou.emuera（main.cpp 的单实例注册），对象路径 /debug，
// 接口名 io.yigekuyou.emuera.Debug（Q_CLASSINFO 导出）。EraEngine 构造时
// 自动注册；无会话总线（test_cli / CI）时静默跳过，不影响功能。
//
// 用法（另一个终端）：
//   qdbus6 io.yigekuyou.emuera /debug io.yigekuyou.emuera.Debug.state
//   qdbus6 io.yigekuyou.emuera /debug io.yigekuyou.emuera.Debug.perf
//   busctl --user call io.yigekuyou.emuera /debug io.yigekuyou.emuera.Debug consoleStats ""
//   busctl --user call io.yigekuyou.emuera /debug io.yigekuyou.emuera.Debug sendInput x 400
//       （像键入数字一样喂输入，等价点击/键盘）
//   busctl --user call io.yigekuyou.emuera /debug io.yigekuyou.emuera.Debug dumpScreen i 40
//       （抓最近 40 行控制台文本）
// ---------------------------------------------------------------------------
class EraDBusDebug : public QObject
#ifdef EMUERA_HAS_DBUS
    , protected QDBusContext
#endif
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "io.yigekuyou.emuera.Debug")

public:
    explicit EraDBusDebug(EraEngine* engine, QObject* parent = nullptr);

    // 注册到会话总线；总线不可用/路径被占用时返回 false（静默降级）
    bool registerOnBus();
    void setGuiHost(QObject* host, ConsoleBackend* console, GuiManager* gui) {
        m_guiHost = host; m_guiConsole = console; m_guiManager = gui;
    }

public Q_SLOTS:  // ---- 检查 ----
    QString ping();                       // 存活探测 -> "pong <epoch-ms>"
    QString state();                      // 状态机/执行状态/等待输入/当前脚本行
    // 脚本函数调用栈（自底向上，每帧 = 标签名 + 位置）。出错的 THROW 只报
    // 最终一行，跨 CALL 的调用链靠这条。halted 状态下仍可读。
    QString stack();
    QString consoleStats();               // 行数/逻辑行/可见窗口/滚动
    QString genState();                   // 按钮世代两个计数器 + 粘滞标志
    QString perf();                       // 区块构建计数与耗时（QML 卡顿定位）
    void resetPerf();                     // 清零性能计数器
    QString loadState();                  // 异步装载状态（loading / 脚本数 / 告警数）
    QString dumpScreen(int lastLines);    // 抓控制台尾部文本
    QString diagBlocks();                 // 诊断：颜色/字体/区块数据（临时）
    // 诊断：只列**某一行**的全部区块（px/col/text/color）。diagBlocks 只打首尾
    // 几行，判断「同一行里两段是否重叠」必须能把整行拉出来。
    QString dumpRow(int row);
    // 诊断：当前音频管线状态（BGM 源/是否在播/音量/SE 通道占用）。
    // 「有没有声音」窗口截图看不出来：必须把**模型状态**和系统侧
    // （pw-top / parec 抓 sink monitor 的 RMS）对起来 —— 模型说在播而
    // RMS=0，就只剩「音量被设成 0」或「解码出来是静音」两种可能。
    QString diagAudio();
    // 兼容文本诊断：变量或完整表达式，适配 evalExpression 的同一份求值结果。
    // 例如 LASTLOAD_VERSION / FLCONFIG:BGMの音量 / FLAG:1 + 2。
    // ERB 函数会同步执行，副作用保留，输入等待与执行位置恢复。
    // flags 仅描述变量声明，不能据其判断完整表达式是否求值成功。
    QString evalVar(const QString& text);
    // Runtime semantic probes. JSON replies distinguish parse/evaluation errors
    // from valid zero/empty values. Integers are decimal strings (full int64).
    // Variable/display side effects persist; script continuation is restored.
    QString evalExpression(const QString& text);
    QString evalFunction(const QString& call); // complete call, e.g. GETNUM("ABL", "skill")
    QString inspectCommand(const QString& text); // parse/type/dispatch without executing
    QString executeCommand(const QString& text); // one non-blocking instruction
    QString inspectHtml(const QString& script, int sourceLine); // loaded script and 1-based ERB line
    QString csvTables();
    QString csvIndex(const QString& table, const QString& name);
    QString csvName(const QString& table, int index);
    QString csvResolve(const QString& variable, const QString& name,
                       int argumentPosition, int argumentCount);
    QString csvChara(int csvNo, const QString& field, int index);
    QString csvItemPrice(int index);
    QString listButtons();                // 当前屏的按钮值（输入候选）
    QString saveScreenshot(const QString& path);  // 保存当前画面，返回结果说明
    // 诊断：把运行期精灵（SPRITECREATE 的图，如 FL3.8 合成像 FACE_*）当前的
    // 像素直接落盘。用来区分「provider 抓到的是透明/纯黑像素」与
    // 「QML 侧没画/被裁掉」——窗口截图两者都会空。
    QString saveSpriteImage(const QString& name, const QString& path);
    // 诊断专用：像用户拖拽一样改变顶层窗口尺寸（不经过 WindowController，
    // 因此可用于验证「任意窗口尺寸下网格/字号自适应」）。返回实际几何。
    QString resizeWindow(int width, int height);
    // 每帧抓取渲染：引擎每产生一次新画面（ConsoleBackend::generationChanged）就抓一张，
    // 存到 <prefix>00000.png …（prefix 不含扩展名）。limit<=0 表示不限（stopFrameCapture 停）。
    QString startFrameCapture(const QString& prefix, int limit);
    QString stopFrameCapture();                   // 停止每帧抓取，返回状态说明
public Q_SLOTS:  // ---- 控制 ----
    QString openDirectory(const QString& path);  // 等价「文件 > 打开目录…」：装载并进入标题画面
    // 等价「点中屏幕上的按钮」。坐标与 listButtons 的输出同一口径（[行,段]，
    // 都是模型行号/段下标），走的是 QML 点击完全相同的入口
    // ConsoleBackend::clickAt —— sendInput 是**键盘输入**，不经过按钮裁决，
    // 所以「字符串输入时整数按钮点不动」这类问题只能靠这条路径复现。
    QString clickButton(int lineIndex, int segmentIndex);
    void sendInput(qint64 value);         // 等价键入整数（INPUT/TINPUT…）
    void sendInputString(const QString& text);
    void sendAnyKey();                    // 等价回车/点击继续（WAIT 系）
    void sendMouseKey(int type, int r1, int r2, int r3, int r4);  // 等价鼠标/原始键（INPUTMOUSEKEY）
    void scroll(int lines);               // 正=向上，负=向下
    void scrollToBottom();
    void setLoggingRules(const QString& rules);  // 运行期调 QLoggingCategory

Q_SIGNALS:
    void inspectionFinished(const QString& result);
    // 转给 QML 层执行（Item.grabToImage -> ItemGrabResult.saveToFile）：
    // 桌面截屏工具截不到 QML 内容，渲染自检必须走 QML 自己的抓取。
    void screenshotRequested(const QString& path);
    // 每帧抓取的启停（QML 侧用 Item.grabToImage 逐帧落盘）
    void frameCaptureRequested(const QString& prefix, int limit);
    void frameCaptureStopRequested();

private:
    bool postGuiInspection(std::function<QString(EraDBusDebug&)> query);
    bool postInspection(std::function<QString()> query);
    QString inspectionError() const;
    QString semanticInspectionError() const;
    QString evaluate(const QString& text, bool functionOnly);
    QString command(const QString& text, bool execute);
    EraEngine* m_engine = nullptr;
    QObject* m_guiHost = nullptr;
    ConsoleBackend* m_guiConsole = nullptr;
    GuiManager* m_guiManager = nullptr;
};
