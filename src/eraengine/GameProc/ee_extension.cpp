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
// ee_extension.cpp —— EE 扩展实现
//
// 全部经 ExtensionRegistry 的简单函数（reg / services()）——实现不直接
// 依赖引擎：变量写入走 services().storage，存档目录走 services().savDirectory
// （惰性 provider，setGameDirectory 之后才可知）。
//
// 本轮真实现：EE 存档系（对齐 C# Creator.Method.cs）：
//   · CHKVARDATA "<文件名>"     CheckdataStrMethod(EraSaveFileType.Var)
//   · CHKGLOBALDATA <编号>      CheckdataMethod(EraSaveFileType.Global)
//   · FIND_VARDATA ["<通配符>"] FindFilesMethod(EraSaveFileType.Var)
// 其余 EE 扩展命令（test/data/emuera_ee_cmds.txt）保持「留痕跳过」桩。
// ---------------------------------------------------------------------------

#include "print_template.h"
#include <QDir>
#include <QFile>
#include <QStringList>
#include <QCoreApplication>
#include <QEvent>

#include "ee_extension.h"
#include "extension_ast_adapter.h"
#include "eraengine_log.h"   // eraTrace（EE 留痕）
#include "variable_storage.h"
#include "audio_pipeline_pool.h"

namespace {

// ---- 内存用量 / 回收（EE GETMEMORYUSAGE / CLEARMEMORY）------------------------
// C# 用 Process.WorkingSet64 与 GC.Collect()。Qt 侧核实（qt_documentation_search /
// qcoreapplication.html，Qt 6.12）：
//   · **QtCore 没有进程内存用量的可移植 API** —— QCoreApplication 只有
//     applicationPid()，QSysInfo 只有 CPU/系统标识，QStorageInfo 是磁盘；
//     即「用量」这一半 Qt 给不了，必须落到操作系统。
//   · 「回收」这一半 Qt 有原语：QCoreApplication::sendPostedEvents(nullptr,
//     QEvent::DeferredDelete) —— 文档明说 DeferredDelete 事件「只由事件循环或
//     sendPostedEvents 分派」（aboutToQuit 一节）：正在排队的 deleteLater()
//     对象只有冲刷了才真正析构、内存才归还。这是 Qt 里最接近 GC.Collect() 的动作。
// 因此实现：用量 = OS 探针（Linux /proc/self/statm 的 RSS，语义最接近工作集）；
// 回收 = 冲刷 DeferredDelete（Qt 原生） + glibc malloc_trim（把空闲堆还给 OS）。
#ifdef Q_OS_LINUX
#  include <cstdio>
#  include <unistd.h>
#  ifdef __GLIBC__
#    include <malloc.h>
#  endif
#endif

// 当前进程内存用量（字节）。
//   Linux：/proc/self/statm 的驻留页数 × 页大小（RSS）—— 真实值。
//   其他平台：Qt 没有探针，直接「假装」返回一个固定数（64MB）。
qint64 eeCurrentMemoryUsage() {
#if defined(Q_OS_LINUX)
    FILE* f = std::fopen("/proc/self/statm", "r");
    if (!f) return 0;
    long total = 0, resident = 0;
    const int n = std::fscanf(f, "%ld %ld", &total, &resident);
    std::fclose(f);
    if (n < 2 || resident <= 0) return 0;
    const long pageSize = ::sysconf(_SC_PAGESIZE);
    if (pageSize <= 0) return 0;
    return static_cast<qint64>(resident) * static_cast<qint64>(pageSize);
#else
    qCDebug(eraTrace) << "[ee-ext] GETMEMORYUSAGE：本平台无内存探针，返回固定值";
    return 64LL * 1024 * 1024;
#endif
}

// 强制回收（C# GC.Collect 的 Qt 对应物）：
//   ① 冲刷 DeferredDelete 队列 —— 让 deleteLater() 排队的 QObject 真正析构
//      （QCoreApplication 文档：这类事件只由事件循环/sendPostedEvents 分派）；
//   ② glibc：malloc_trim(0) 把空闲堆归还 OS。
void eeTrimHeap() {
    if (QCoreApplication* app = QCoreApplication::instance()) {
        Q_UNUSED(app);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }
#ifdef __GLIBC__
    malloc_trim(0);
#endif
}

// ---- UPDATECHECK（EE v11；C# UPDATECHECK_Instruction，Instraction.Child.cs:2833）--
// 检查游戏是否有新版本，结果写 RESULT：
//   0 已是最新版 / 1 玩家选「否」 / 2 玩家选「是」（已开链接）
//   3 各种失败（URL 未配置、读不到版本名/链接、打开失败） / 4 配置禁止 / 5 无网络
// C# 用的环境：GameBase.csv 的「バージョン名」「バージョン情報URL」+ 网络 WebClient
// + MessageBox + 浏览器。本移植的确定性部分全部落地：
//   · 配置「UPDATECHECKを許可しない」-> 4（C# Config.ForbidUpdateCheck 先行判断）；
//   · URL 未配置 -> 3（C# url == null || url == "" 分支）；
//   · URL 有配置 -> 本移植**未接入网络栈**，无法取版本文件，按 C# 的失败路径
//     记 3（C# 里这对应 catch 块）——并把原因留痕，便于将来接网络后替换。
// ---------------------------------------------------------------------------
// EE 音频（C# 原版没有音频，整块能力住在扩展）------------------------------
//
// 权威来源：emuera.em（EE）`Runtime/Script/Statements/Instraction.Child.cs`
//     public static Sound[] sound = new Sound[10];   // 10 条音效(SE)管线
//     public static Sound bgm = new();               // 1 条独立 BGM 管线
//   命令：PLAYSOUND(SP_HTML_PRINT: 字符串式 + 可选重复次数) / STOPSOUND /
//         PLAYBGM(STR_EXPRESSION) / STOPBGM / SETSOUNDVOLUME / SETBGMVOLUME(INT)；
//   音量 Math.Clamp(vol,0,100)；文件路径 `Program.SoundDir + 名`（<游戏目录>/sound/）。
//
// 分工（对齐 prd）：
//   * **C++ 控制**：本扩展把命令变成对 AudioPipelinePool 的控制调用
//     （第几条管线播什么、音量、循环次数）；
//   * **QML 维护播放**：池把「音效管线数」（4 字节无符号，扩展登记）交给 QML，
//     由 QML 维护对应数量的 SE 播放器 + 1 条 BGM 播放器真正出声。
//
// 数量**不硬编码在核心** —— 核心只搬这个 quint32 常量，改这里即可调整。
// ---------------------------------------------------------------------------
constexpr quint32 kEeAudioPipelines = 10;   // 对齐 EE `Sound[10]`（4 字节无符号）

bool isPublicString(const QVariant& value)
{
    return value.isValid() && value.typeId() == QMetaType::QString;
}

const emuera::extension::Argument& publicArgumentAt(
    const emuera::extension::Call& call, int index)
{
    int actual = 0;
    for (const auto& argument : call.arguments) {
        if (!argument.stringLiteral && argument.raw == QLatin1String(",")) continue;
        if (actual++ == index) return argument;
    }
    throw std::runtime_error("Missing extension operand");
}

QVariant publicArgument(const emuera::extension::Call& call,
                        emuera::extension::Runtime& runtime, int index)
{
    const auto& argument = publicArgumentAt(call, index);
    if (argument.omitted)
        throw std::runtime_error("Missing extension operand");
    if (argument.evaluate) return runtime.evaluate(argument);
    if (argument.value.isValid()) return argument.value;
    throw std::runtime_error("Extension operand has no load-time AST");
}

// ---------------------------------------------------------------------------
// EE 音频 --------------------------------------------------------------------
void registerEeAudio(emuera::extension::Registrar& registrar,
                     emuera::extension::Runtime& runtime)
{
    runtime.audio.soundPipelines = kEeAudioPipelines;

    registrar.registerStatement(QStringLiteral("PLAYBGM"),
        [](const emuera::extension::Call& call, emuera::extension::Runtime& runtime) {
            const QVariant source = publicArgument(call, runtime, 0);
            if (!isPublicString(source)) throw std::runtime_error("PLAYBGM needs a string");
            if (runtime.audio.playBgm) runtime.audio.playBgm(source.toString());
            return true;
        });
    registrar.registerStatement(QStringLiteral("PLAYSOUND"),
        [](const emuera::extension::Call& call, emuera::extension::Runtime& runtime) {
            const QVariant source = publicArgument(call, runtime, 0);
            if (!isPublicString(source)) throw std::runtime_error("PLAYSOUND needs a string");
            const QVariant repeat = call.arguments.size() > 1
                ? publicArgument(call, runtime, 1) : QVariant::fromValue<qint64>(1);
            if (isPublicString(repeat)) throw std::runtime_error("PLAYSOUND repeat needs an integer");
            if (runtime.audio.playSound)
                runtime.audio.playSound(source.toString(), static_cast<int>(repeat.toLongLong()));
            return true;
        });
    registrar.registerStatement(QStringLiteral("STOPBGM"),
        [](const emuera::extension::Call&, emuera::extension::Runtime& runtime) {
            if (runtime.audio.stopBgm) runtime.audio.stopBgm();
            return true;
        });
    registrar.registerStatement(QStringLiteral("STOPSOUND"),
        [](const emuera::extension::Call&, emuera::extension::Runtime& runtime) {
            if (runtime.audio.stopSounds) runtime.audio.stopSounds();
            return true;
        });
    registrar.registerStatement(QStringLiteral("SETBGMVOLUME"),
        [](const emuera::extension::Call& call, emuera::extension::Runtime& runtime) {
            const QVariant value = publicArgument(call, runtime, 0);
            if (isPublicString(value)) throw std::runtime_error("Audio volume needs an integer");
            if (runtime.audio.setBgmVolume) runtime.audio.setBgmVolume(static_cast<int>(value.toLongLong()));
            return true;
        });
    registrar.registerStatement(QStringLiteral("SETSOUNDVOLUME"),
        [](const emuera::extension::Call& call, emuera::extension::Runtime& runtime) {
            const QVariant value = publicArgument(call, runtime, 0);
            if (isPublicString(value)) throw std::runtime_error("Audio volume needs an integer");
            if (runtime.audio.setSoundVolume) runtime.audio.setSoundVolume(static_cast<int>(value.toLongLong()));
            return true;
        });

    registrar.registerExpression(QStringLiteral("EXISTSOUND"), emuera::extension::ValueType::Int, 1, 1,
        [](const emuera::extension::Call& call, emuera::extension::Runtime& runtime, QVariant& out) {
            const QVariant value = publicArgument(call, runtime, 0);
            const QString source = value.toString();
            out = QVariant::fromValue<qint64>(runtime.audio.sourceExists && runtime.audio.sourceExists(source) ? 1 : 0);
            return true;
        });
}

// ---------------------------------------------------------------------------
// EM 私家版拡張（グラフィック系）------------------------------------------
//
// 权威来源：emuera.em（EE）`Runtime/Script/Statements/Function/Creator.Method.cs`
//     GraphicsClearMethod: argumentTypeArrayEx = [ {Int,Int}, {Int ×6} ]
//   即 GCLEAR 有两个形态（同一方法）：
//     GCLEAR id, cARGB                     -> 全图清除（核心 BuiltinOp::GClear）
//     GCLEAR id, cARGB, x, y, w, h         -> 只清除该矩形（SetClip + Clear + ResetClip）
//
//   核心命令本身不能被扩展覆盖（注册类 fail-fast 拒绝），所以这里用
//   ast.widenCoreArgs 只**放宽核心命令的实参个数区间** —— 对齐 C# 给同一个
//   方法补第二个 argumentTypeArrayEx 形态；求值仍在核心的 GClear 分派处。
// ---------------------------------------------------------------------------
void registerEeGraphics(ExtensionAstAdapter& ast) {
    ast.widenCoreArgs(QStringLiteral("GCLEAR"), 2, 6);
}

}  // namespace

// ---------------------------------------------------------------------------
// EE 式中函数（ee readme）—— 实现住扩展侧；引擎只提供 services()
//
//   EXISTFUNCTION("関数名"{, 大文字小文字無視})
//       通常関数=1 / #FUNCTION=2 / #FUNCTIONS=3 / 未定義・システム組み込み=0
//   GETDOINGFUNCTION()  -> 現在実行中の関数名（__FUNCTION__ と同義）
//   GETDISPLAYLINE(<行番号>) -> 表示済み行の内容（0 起算、LINECOUNT は空）
//
// 三者都经注册类 regExpr() 登记：声明（返回类型/参数个数）注入运行期扩展函数表，
// 求值经 ExpressionEvaluator 的扩展回调转回 ExtensionRegistry::runExpression。
// ---------------------------------------------------------------------------
static void registerEeExpressionFunctions(emuera::extension::Registrar& registrar)
{
    registrar.registerExpression(QStringLiteral("EXISTFUNCTION"), emuera::extension::ValueType::Int, 1, 2,
        [](const emuera::extension::Call& call, emuera::extension::Runtime& runtime, QVariant& out) {
            const QString name = publicArgument(call, runtime, 0).toString();
            const bool insensitive = call.arguments.size() >= 2
                && publicArgument(call, runtime, 1).toLongLong() != 0;
            const int kind = runtime.functionExists ? runtime.functionExists(name, insensitive) : 0;
            out = QVariant::fromValue<qint64>(kind);
            return true;
        });
    registrar.registerExpression(QStringLiteral("GETDOINGFUNCTION"), emuera::extension::ValueType::Str, 0, 0,
        [](const emuera::extension::Call&, emuera::extension::Runtime& runtime, QVariant& out) {
            out = runtime.currentFunction ? runtime.currentFunction() : QString();
            return true;
        });
    registrar.registerExpression(QStringLiteral("GETDISPLAYLINE"), emuera::extension::ValueType::Str, 1, 1,
        [](const emuera::extension::Call& call, emuera::extension::Runtime& runtime, QVariant& out) {
            const int line = static_cast<int>(publicArgument(call, runtime, 0).toLongLong());
            out = runtime.displayLine ? runtime.displayLine(line) : QString();
            return true;
        });
    registrar.registerExpression(QStringLiteral("GETMEMORYUSAGE"), emuera::extension::ValueType::Int, 0, 0,
        [](const emuera::extension::Call&, emuera::extension::Runtime&, QVariant& out) {
            out = QVariant::fromValue<qint64>(eeCurrentMemoryUsage());
            return true;
        });
    registrar.registerExpression(QStringLiteral("CLEARMEMORY"), emuera::extension::ValueType::Int, 0, 0,
        [](const emuera::extension::Call&, emuera::extension::Runtime&, QVariant& out) {
            const qint64 before = eeCurrentMemoryUsage();
            eeTrimHeap();
            const qint64 after = eeCurrentMemoryUsage();
            out = QVariant::fromValue<qint64>(qMax<qint64>(0, before - after));
            return true;
        });
    registrar.registerExpression(QStringLiteral("GETTEXTBOX"), emuera::extension::ValueType::Str, 0, 0,
        [](const emuera::extension::Call&, emuera::extension::Runtime& runtime, QVariant& out) {
            out = runtime.textBox ? runtime.textBox() : QString();
            return true;
        });
    registrar.registerExpression(QStringLiteral("SETTEXTBOX"), emuera::extension::ValueType::Int, 1, 1,
        [](const emuera::extension::Call& call, emuera::extension::Runtime& runtime, QVariant& out) {
            if (runtime.setTextBox) runtime.setTextBox(publicArgument(call, runtime, 0).toString());
            out = QVariant::fromValue<qint64>(1);
            return true;
        }, {QStringLiteral("s"), {}});
    registrar.registerExpression(QStringLiteral("FLOWINPUT"), emuera::extension::ValueType::Int, 1, 4,
        [](const emuera::extension::Call& call, emuera::extension::Runtime& runtime, QVariant& out) {
            const qint64 def = publicArgument(call, runtime, 0).toLongLong();
            const bool enable = call.arguments.size() > 1 && publicArgument(call, runtime, 1).toLongLong() != 0;
            const bool canSkip = call.arguments.size() > 2 && publicArgument(call, runtime, 2).toLongLong() != 0;
            const bool forceSkip = call.arguments.size() > 3 && publicArgument(call, runtime, 3).toLongLong() != 0;
            if (runtime.setFlowInput) runtime.setFlowInput(def, enable, canSkip, forceSkip);
            out = QVariant::fromValue<qint64>(0);
            return true;
        });
    registrar.registerExpression(QStringLiteral("FLOWINPUTS"), emuera::extension::ValueType::Int, 1, 2,
        [](const emuera::extension::Call& call, emuera::extension::Runtime& runtime, QVariant& out) {
            const bool stringMode = publicArgument(call, runtime, 0).toLongLong() != 0;
            const QString value = call.arguments.size() > 1
                ? publicArgument(call, runtime, 1).toString() : QString();
            if (runtime.setFlowInputString) runtime.setFlowInputString(stringMode, value);
            out = QVariant::fromValue<qint64>(0);
            return true;
        });
}

// ---------------------------------------------------------------------------
// EE 扩展系统变量（fork 专有 CSV 变量）—— 实现住扩展侧；经注册类登记
//
// EmueraEM+EE readme：「・DAY、TIME、MONEYにCSVを適用可能に。各『DAY.csv』
// 『TIME.csv』『MONEY.csv』に対応しています。DAYNAME、TIMENAME、MONEYNAMEも実装」。
// 原版 Emuera 无 DAY/TIME/MONEY 的名表，也無 DAYNAME/TIMENAME/MONEYNAME ——
// 这些 CSV 变量专属于 fork（本移植此前把 DAYNAME / DAY→DAY.CSV 写死进核心：
// system_variables.h / variable_config.cpp / constant_table.cpp）。现移到扩展：
//   · declareVariable —— 登记变量本身（类型 + 默认一维长度）；
//   · declareNameTable —— 为原生基础变量补名表（`DAY:天気` -> DAY.CSV）。
// 解析期经 systemVariableTypeDyn、名表经 ConstantTable::csvForVariable、
// 尺寸经 VariableConfig::getSize1D 分别兜底查这张扩展表。
// ---------------------------------------------------------------------------
static void registerEeVariables(ExtensionAstAdapter& ast)
{
    // DAY/TIME/MONEY 的 NAME 名表（EE readme；默认长度与 VariableSize.csv 惯例一致）。
    ast.declareVariable(QStringLiteral("DAYNAME"), OperandType::Str, 1000);
    ast.declareVariable(QStringLiteral("TIMENAME"), OperandType::Str, 1000);
    ast.declareVariable(QStringLiteral("MONEYNAME"), OperandType::Str, 1000);
    // 基础变量补名表：`DAY:天気` / `TIME:…` / `MONEY:…` 的「名字 -> 下标」。
    ast.declareNameTable(QStringLiteral("DAY"), QStringLiteral("DAY.CSV"));
    ast.declareNameTable(QStringLiteral("TIME"), QStringLiteral("TIME.CSV"));
    ast.declareNameTable(QStringLiteral("MONEY"), QStringLiteral("MONEY.CSV"));
}

// ---------------------------------------------------------------------------
// EE 扩展登记（注册类构造时一次调用；默认全启用）
// ---------------------------------------------------------------------------
void registerEeExtensions(emuera::extension::Registrar& registrar,
                          emuera::extension::Runtime& runtime,
                          ExtensionAstAdapter& ast)
{
    registerEeVariables(ast);
    registerEeExpressionFunctions(registrar);
    registerEeAudio(registrar, runtime);
    registerEeGraphics(ast);

    registrar.registerStatement(QStringLiteral("UPDATECHECK"),
        [](const emuera::extension::Call&, emuera::extension::Runtime& runtime) {
            int result = 3;
            if (runtime.forbidUpdateCheck && runtime.forbidUpdateCheck()) {
                result = 4;
            } else if (runtime.gameBaseValue
                       && runtime.gameBaseValue(QStringLiteral("バージョン情報URL")).isEmpty()) {
                qCDebug(eraTrace) << "[ee-ext] UPDATECHECK: URL 未配置 -> RESULT=3";
            }
            if (runtime.setResult) runtime.setResult(QVariant::fromValue<qint64>(result), false);
            return true;
        });

    static const QStringList kRunnerImplemented = {
        QStringLiteral("BINPUT"), QStringLiteral("BINPUTS"), QStringLiteral("ONEBINPUT"),
        QStringLiteral("ONEBINPUTS"), QStringLiteral("FORCE_BEGIN"), QStringLiteral("FORCE_QUIT"),
        QStringLiteral("FORCE_QUIT_AND_RESTART"), QStringLiteral("QUIT_AND_RESTART"),
        QStringLiteral("INPUTANY"), QStringLiteral("SKIPLOG"), QStringLiteral("TRYCALLF"),
        QStringLiteral("TRYCALLFORMF"),
    };
    for (const QString& name : kRunnerImplemented) registrar.registerStub(name);

    static const QStringList kStubs = {
        QStringLiteral("COLUMNBGCOLOR"), QStringLiteral("COLUMNCLEAR"),
        QStringLiteral("COLUMNCOLOR"), QStringLiteral("COLUMNCREATE"),
        QStringLiteral("COLUMNDIRECTION"), QStringLiteral("COLUMNMOVE"),
        QStringLiteral("COLUMNPRINT"), QStringLiteral("COLUMNPRINTL"),
        QStringLiteral("COLUMNPRINTW"), QStringLiteral("COLUMNRESIZE"),
        QStringLiteral("COLUMNWAIT"),
    };
    for (const QString& name : kStubs) registrar.registerStub(name);
    registrar.registerOpaque(QStringLiteral("VARI"));
    registrar.registerOpaque(QStringLiteral("VARS"));
}
