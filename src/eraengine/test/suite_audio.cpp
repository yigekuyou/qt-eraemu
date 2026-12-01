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
// suite_audio.cpp —— 「音频」测试组（由 test/audio 各用例合并而来）
//
// 为什么是组而不是一文件一可执行：每个小用例都自带 QCoreApplication 与 main，
// 90 多个可执行文件既是注册表的噪声，也让 `ctest -R` 的粒度细到没有意义。
// 合并规则很窄，只为可机械核对而设：
//   * 每个用例原样保留自己的注释头与函数体，包进 `namespace suite_audio`；
//   * 原 `main` 改名 `run_<用例名>`，仍然各自创建/销毁 QCoreApplication
//     （Qt 允许顺序创建：未销毁前才禁止第二个实例）；
//   * 生成的 main 顺序调用，失败数相加后统一返回。
// 因此断言文本、夹具、失败信息与合并前逐字一致，只少了 90 多次进程启动。
//
// 成员：
//   test_audio_pipeline.cpp
//   test_audio_pipeline_contracts.cpp
// ---------------------------------------------------------------------------
#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QtCore/qtestsupport_core.h>
#include <cmath>
#include <random>
#include "audio_pipeline_pool.h"
#include "fork_sk_audio.h"
#include "extension_ast_adapter.h"
#include "extension_catalog.h"
#include "extension_context.h"
#include "extension_dispatcher.h"
#include "extension_registry.h"
#include "ast/logical_line.h"
#include "ast/ast_builder.h"
#include "ast/expression_lexer.h"
#include "ast/expression_parser.h"
#include "ast/expression_evaluator.h"
#include "variable_storage.h"
#include <QLoggingCategory>

namespace suite_audio {

// ===========================================================================
// 原 test_audio_pipeline.cpp
// ===========================================================================
namespace audio_pipeline {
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
// test_audio_pipeline.cpp
//
// 音频播放「管线池」回归（C# 原版没有音频；整块能力住在 EE 扩展）。
// 语义对齐权威源码 emuera.em `Instraction.Child.cs`：
//     public static Sound[] sound = new Sound[10];   // 10 条音效(SE)管线
//     public static Sound bgm = new();               // 1 条 BGM 管线
//   1. 数量由扩展登记、是 4 字节无符号（quint32），核心不硬编码「10」；
//   2. 管线布局：0 = BGM，1..N = SE（N = soundPipelines）；
//   3. PLAYSOUND：空闲优先，全忙用 0 号（对齐 EE `if (i >= sound.Length) i = 0`）；
//   4. 音量 Math.Clamp(0..100)；资源名解析（<dir>/sound/ + 自动补扩展名）；
//   5. 扩展侧：登记数量 + PLAYBGM/PLAYSOUND/STOPBGM/STOPSOUND/SET*VOLUME + EXISTSOUND。
// ---------------------------------------------------------------------------




static int g_failures = 0;

static void check(bool cond, const QString& what) {
    if (cond) qDebug().noquote() << "  [ok ]" << what;
    else { qDebug().noquote() << "  [FAIL]" << what; ++g_failures; }
}

static LogicalLine stmtLine(const QString& name, const QString& remainder) {
    return AstBuilder::build(name + " " + remainder, {}, [](const QString& text) {
        ExpressionLexer lexer;
        ExpressionParser parser;
        parser.setVariableTypeProvider([](const QString& n) { return n == "STR" ? OperandType::Str : OperandType::Int; });
        return parser.parse(lexer.tokenize(text));
    });
}

int run_audio_pipeline(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);
    qDebug() << "Audio pipeline pool test";
    qDebug() << "========================";

    QTemporaryDir tmp;
    check(tmp.isValid(), "临时音频目录");
    QDir().mkpath(tmp.path() + QStringLiteral("/sound"));
    // 随机合成素材：真实写一段随机 PCM 的 WAV（8kHz 单声道 8bit）——
    // 「随机生成音频」而非空壳文件（名字随机、样本随机）。
    std::mt19937 rng(20261004u);
    const auto synthWav = [&rng](int samples, int freq) {
        QByteArray frames;
        frames.reserve(samples);
        for (int i = 0; i < samples; ++i) {
            const double phase = 2.0 * 3.14159265358979 * freq * i / 8000.0;
            int v = 127 + static_cast<int>(100.0 * std::sin(phase))
                    + static_cast<int>(rng() % 7) - 3;
            frames.append(static_cast<char>(qBound(0, v, 255)));
        }
        QByteArray wav = QByteArrayLiteral("RIFF");
        const quint32 dataLen = static_cast<quint32>(frames.size());
        auto le32 = [](quint32 v) {
            QByteArray b(4, '\0');
            b[0] = char(v & 0xFF); b[1] = char((v >> 8) & 0xFF);
            b[2] = char((v >> 16) & 0xFF); b[3] = char((v >> 24) & 0xFF);
            return b;
        };
        auto le16 = [](quint16 v) { QByteArray b(2, '\0'); b[0] = char(v & 0xFF); b[1] = char((v >> 8) & 0xFF); return b; };
        wav += le32(36 + dataLen) + QByteArrayLiteral("WAVEfmt ")
             + le32(16) + le16(1) + le16(1) + le32(8000) + le32(8000) + le16(1) + le16(8)
             + QByteArrayLiteral("data") + le32(dataLen) + frames;
        return wav;
    };
    int seq = 0;
    for (const QString& f : {QStringLiteral("bgm.ogg"), QStringLiteral("se1.wav"),
                             QStringLiteral("se2.mp3")}) {
        QFile file(tmp.path() + QStringLiteral("/sound/") + f);
        if (!file.open(QIODevice::WriteOnly)) continue;
        file.write(synthWav(200 + static_cast<int>(rng() % 400), 220 + 40 * (seq++)));
    }

    // =====================================================================
    qDebug() << "\n1) 管线布局（uint32 数量；0=BGM，1..N=SE）";
    {
        AudioPipelinePool pool;
        check(pool.soundPipelines() == 0 && pool.totalPipelines() == 1,
              "默认 soundPipelines=0（未登记 = 禁用），仅 BGM 管线骨架");
        pool.setSoundPipelines(10u);
        check(pool.soundPipelines() == 10u, "soundPipelines 为 quint32（4 字节无符号）");
        check(pool.bgmChannel() == 0u, "0 号管线 = BGM");
        check(pool.totalPipelines() == 11u, "总管线 = 1 BGM + 10 SE = 11（EE Sound[10]）");
    }

    // =====================================================================
    qDebug() << "\n2) BGM：循环 (loops=-1) / 同曲重播从头 / 停止";
    {
        AudioPipelinePool pool;
        pool.setSoundPipelines(10u);
        pool.setSoundDirectory(tmp.path());
        int plays = 0, stops = 0;
        quint32 lastChannel = 99; int lastLoops = 0;
        QObject::connect(&pool, &AudioPipelinePool::channelPlay,
                         [&](quint32 ch, const QString&, const QString&, qreal, int loops) {
                             ++plays; lastChannel = ch; lastLoops = loops;
                         });
        QObject::connect(&pool, &AudioPipelinePool::channelStop, [&](quint32) { ++stops; });
        const QString used = pool.playBgm(QStringLiteral("bgm"));
        check(used.endsWith(QStringLiteral("bgm.ogg")) && QFileInfo::exists(used),
              "PLAYBGM bgm -> 在 <dir>/sound/ 解析到 bgm.ogg");
        check(plays == 1 && lastChannel == 0u && lastLoops == -1,
              "BGM 走 0 号管线且无限循环（EE repeat=-1）");
        pool.playBgm(QStringLiteral("bgm"));
        // 对齐 EE `Sound.play()`：每次都先 stop() 再打开文件，同曲再播 = 从头播。
        check(plays == 2 && lastLoops == -1, "同曲再播 -> 重发 channelPlay（从头，loops=-1）");
        pool.stopBgm();
        check(stops == 1 && !pool.bgmPlaying() && pool.activeChannels() == 0, "STOPBGM 回落");
    }

    // =====================================================================
    qDebug() << "\n3) SE：空闲分配 / 全忙用 0 号 / reportFinished 归还 / repeat";
    {
        AudioPipelinePool pool;
        pool.setSoundPipelines(2u);      // 1 BGM + 2 SE
        pool.setSoundDirectory(tmp.path());
        QHash<quint32, int> plays;
        QHash<quint32, int> loops;
        QHash<quint32, QString> tokens;
        QObject::connect(&pool, &AudioPipelinePool::channelPlay,
                         [&](quint32 ch, const QString& token, const QString&, qreal, int l) {
                             ++plays[ch];
                             loops[ch] = l;
                             tokens[ch] = token;
                         });
        pool.playSound(QStringLiteral("se1"));
        pool.playSound(QStringLiteral("se2"));
        check(plays.value(1) == 1 && plays.value(2) == 1, "两条 SE 各占 1、2 号管线");
        check(loops.value(1) == 1, "PLAYSOUND 默认 repeat=1");
        check(pool.activeChannels() == 2, "activeChannels=2");
        pool.playSound(QStringLiteral("se1"), 3);   // 全忙 -> EE 用 0 号（1 号管线）
        check(plays.value(1) == 2 && loops.value(1) == 3,
              "全忙 -> 用 0 号 SE（管线 1）且 repeat=3");
        pool.reportFinished(2u, tokens.value(2), false);
        check(pool.activeChannels() == 1, "reportFinished(2) 归还一条");
        pool.playSound(QStringLiteral("se2"));       // 有空闲（2）-> 复用
        check(plays.value(2) == 2 && pool.activeChannels() == 2, "空闲管线被复用");
    }

    // =====================================================================
    qDebug() << "\n4) 音量夹取 + 探测";
    {
        AudioPipelinePool pool;
        pool.setSoundPipelines(5u);
        pool.setSoundDirectory(tmp.path());
        pool.setBgmVolume(150);
        pool.setSoundVolume(-3);
        check(pool.bgmVolume() == 100 && pool.soundVolume() == 0, "音量夹取到 0..100");
        check(pool.sourceExists(QStringLiteral("bgm")), "EXISTSOUND 命中（sound/ + 补扩展名）");
        check(!pool.sourceExists(QStringLiteral("nope")), "EXISTSOUND 未命中");
    }

    // =====================================================================
    qDebug() << "\n5) 扩展侧：登记数量 + 音频命令";
    {
        AudioPipelinePool pool;
        // 五个组件按生产顺序装配（等价于引擎构造）：Context -> Ast -> Registry -> Dispatcher
        ExtensionContext ctx;
        ExtensionAstAdapter ast;
        ExtensionRegistry ext(ast);
        ExtensionDispatcher dispatcher(ext, ctx);
        ExtensionCatalog::install(ext, ast, ctx);
        VariableStorage storage;
        ctx.storage = &storage;
        // The old fixture treated builtin integer F as a string, contrary to
        // C# VariableCode.cs:63 (F) and :103 (STR). Keep AST evaluation and
        // poisoned-raw coverage with the actual string token.
        storage.setGlobalStr1DInCurrentFrame("F", 0, "invalid");
        const auto integerToken = storage.resolveSlot("F", {0}, eravar::kGlobalScope, OperandType::Str);
        check(integerToken.elementType == OperandType::Int
                  && storage.readString(integerToken).text.isEmpty()
                  && storage.getIntElement1D("F", 0, eravar::kGlobalScope) == 0,
              "builtin F rejects string storage view");
        storage.setGlobalStr1DInCurrentFrame("STR", 0, "bgm");
        ExpressionEvaluator evaluator;
        ctx.evaluateNode = [&](const execution::Expr* node) { return evaluator.evaluate(*node, &storage); };
        check(ctx.audio.soundPipelines == 10u,
              "扩展登记 SE 管线数 = 10（对齐 EE Sound[10]；核心不含此常量）");
        // 生产查询 = 解析期「这一行是不是指令」的唯一入口（AstBuilder 的扩展语句集合）。
        check(AstBuilder::isKnownInstructionName(QStringLiteral("PLAYBGM"))
                  && AstBuilder::isKnownInstructionName(QStringLiteral("PLAYSOUND"))
                  && AstBuilder::isKnownInstructionName(QStringLiteral("STOPBGM"))
                  && AstBuilder::isKnownInstructionName(QStringLiteral("STOPSOUND"))
                  && AstBuilder::isKnownInstructionName(QStringLiteral("SETBGMVOLUME"))
                  && AstBuilder::isKnownInstructionName(QStringLiteral("SETSOUNDVOLUME")),
              "音频命令在扩展注册类中可见（解析期认作指令）");
        ctx.audio.pool = &pool;
        pool.setSoundPipelines(ctx.audio.soundPipelines);
        pool.setSoundDirectory(tmp.path());
        check(pool.soundPipelines() == 10u && pool.totalPipelines() == 11u,
              "引擎按扩展数量装配播放池（1 BGM + 10 SE）");

        check(dispatcher.runStatement(QStringLiteral("PLAYBGM"),
                               stmtLine(QStringLiteral("PLAYBGM"), QStringLiteral("\"bgm\"")))
                  && pool.bgmPlaying(), "PLAYBGM \"bgm\" -> 池开始播 BGM");
        pool.stopBgm();
        check(dispatcher.runStatement(QStringLiteral("PLAYBGM"),
                               stmtLine(QStringLiteral("PLAYBGM"), QStringLiteral("STR")))
                  && pool.bgmPlaying()
                  && pool.bgmSource().endsWith(QStringLiteral("bgm.ogg")),
              "PLAYBGM STR（变量式，经求值服务）-> bgm.ogg");
        dispatcher.runStatement(QStringLiteral("PLAYSOUND"),
                         stmtLine(QStringLiteral("PLAYSOUND"), QStringLiteral("\"se1\", 2")));
        check(pool.activeChannels() == 2, "PLAYSOUND \"se1\", 2 -> 一条 SE 在响");
        dispatcher.runStatement(QStringLiteral("SETBGMVOLUME"),
                         stmtLine(QStringLiteral("SETBGMVOLUME"), QStringLiteral("30 + 12")));
        check(pool.bgmVolume() == 42, "SETBGMVOLUME 30 + 12（整数式经求值服务 -> 42）");
        auto poisoned = stmtLine("PLAYBGM", "STR");
        poisoned.raw = "PLAYBGM invalid-source";
        poisoned.arguments.first().raw = "invalid-source";
        dispatcher.runStatement("PLAYBGM", poisoned);
        check(pool.bgmSource().endsWith("bgm.ogg"), "PLAYBGM ignores poisoned raw");
        storage.setLocalInt(0, 2);
        auto repeat = stmtLine("PLAYSOUND", "\"se1\", LOCAL++");
        repeat.raw = "PLAYSOUND invalid,invalid";
        dispatcher.runStatement("PLAYSOUND", repeat);
        check(storage.getLocalInt(0) == 3, "PLAYSOUND repeat AST evaluates once");
        QString missingAstError;
        ctx.runtimeError = [&missingAstError](const QString& message) { missingAstError = message; };
        auto missing = stmtLine("PLAYBGM", "STR");
        missing.arguments.first().ast.clear();
        check(dispatcher.runStatement("PLAYBGM", missing), "audio missing AST is consumed");
        check(missingAstError.contains(QStringLiteral("load-time AST")),
              "audio missing AST reports through runtimeError");
        check(stmtLine("PLAYSOUND", "1, \"bad\"").argument.hasError(), "audio schema rejects wrong types at load time");
        dispatcher.runStatement(QStringLiteral("STOPBGM"), stmtLine(QStringLiteral("STOPBGM"), {}));
        dispatcher.runStatement(QStringLiteral("STOPSOUND"), stmtLine(QStringLiteral("STOPSOUND"), {}));
        check(pool.activeChannels() == 0, "STOPBGM + STOPSOUND -> 全部停");

        QVariant out;
        check(dispatcher.runExpression(QStringLiteral("EXISTSOUND"),
                                {QVariant(QStringLiteral("bgm"))}, {}, out)
                  && out.toLongLong() == 1, "式中 EXISTSOUND(\"bgm\") -> 1");
        out = QVariant();
        check(dispatcher.runExpression(QStringLiteral("EXISTSOUND"),
                                {QVariant(QStringLiteral("nope"))}, {}, out)
                  && out.toLongLong() == 0, "式中 EXISTSOUND(\"nope\") -> 0");

        check(AstBuilder::isKnownInstructionName(QStringLiteral("SOUNDCONTROL"))
                  && AstBuilder::isKnownInstructionName(QStringLiteral("BGMCONTROL"))
                  && AstBuilder::isKnownInstructionName(QStringLiteral("GETSOUNDORBGMINFO"))
                  && AstBuilder::isKnownInstructionName(QStringLiteral("ISPLAYINGSOUND"))
                  && AstBuilder::isKnownInstructionName(QStringLiteral("ISPLAYINGBGM")),
              "SK 音频控制与查询函数已注册为可解析扩展");
        dispatcher.runStatement(QStringLiteral("PLAYBGM"),
                                stmtLine(QStringLiteral("PLAYBGM"), QStringLiteral("\"bgm\"")));
        out = QVariant();
        check(dispatcher.runExpression(QStringLiteral("ISPLAYINGBGM"), {}, {}, out)
                  && out.toLongLong() == 1, "ISPLAYINGBGM -> 1");
        out = QVariant();
        check(dispatcher.runExpression(QStringLiteral("BGMCONTROL"),
                                       {QVariant::fromValue<qint64>(0)}, {}, out)
                  && out.toLongLong() == 1 && pool.isPlayingBgm() == 0,
              "BGMCONTROL 0 -> 暂停 BGM");
        out = QVariant();
        check(dispatcher.runExpression(QStringLiteral("ISPLAYINGBGM"), {}, {}, out)
                  && out.toLongLong() == 0, "暂停后的 ISPLAYINGBGM -> 0");
        out = QVariant();
        check(dispatcher.runExpression(QStringLiteral("BGMCONTROL"),
                                       {QVariant::fromValue<qint64>(1)}, {}, out)
                  && out.toLongLong() == 1 && pool.isPlayingBgm() == 1,
              "BGMCONTROL 1 -> 恢复 BGM");
        out = QVariant();
        check(dispatcher.runExpression(QStringLiteral("BGMCONTROL"), {QVariant::fromValue<qint64>(3),
                                                                        QVariant::fromValue<qint64>(200),
                                                                        QVariant::fromValue<qint64>(1)}, {}, out)
                  && out.toLongLong() == 1 && pool.channelInfo(-1, 5) == 200,
              "BGMCONTROL 3, 200, 1 -> 设置速度");
        out = QVariant();
        check(dispatcher.runExpression(QStringLiteral("GETSOUNDORBGMINFO"),
                                       {QVariant::fromValue<qint64>(-1)}, {}, out)
                  && out.toLongLong() == 0
                  && storage.getIntElement1D("RESULT", 0, eravar::kGlobalScope) == 0
                  && storage.getIntElement1D("RESULT", 2, eravar::kGlobalScope) == 1
                  && storage.getIntElement1D("RESULT", 4, eravar::kGlobalScope) == 200,
              "GETSOUNDORBGMINFO -1 -> 返回总时长并写 RESULT:0..4");

        out = QVariant();
        check(dispatcher.runExpression(QStringLiteral("ISPLAYINGSOUND"), {}, {}, out)
                  && out.toLongLong() == -1, "无播放中的 SE 时 ISPLAYINGSOUND() -> -1");
        out = QVariant();
        check(dispatcher.runExpression(QStringLiteral("SOUNDCONTROL"),
                                       {QVariant::fromValue<qint64>(99), QVariant::fromValue<qint64>(0)}, {}, out)
                  && out.toLongLong() == -1, "SOUNDCONTROL 无效频道 -> -1");
        out = QVariant();
        check(dispatcher.runExpression(QStringLiteral("BGMCONTROL"),
                                       {QVariant::fromValue<qint64>(9)}, {}, out)
                  && out.toLongLong() == -2, "BGMCONTROL 无效动作 -> -2");
        dispatcher.runExpression(QStringLiteral("BGMCONTROL"),
                                 {QVariant::fromValue<qint64>(2)}, {}, out);
        check(pool.activeChannels() == 0, "BGMCONTROL 2 -> 停止 BGM");
    }

    qDebug() << "\n========================";
    if (g_failures == 0) {
        qDebug() << "[SUCCESS] audio pipeline tests passed";
        return 0;
    }
    qDebug() << "[FAILURE]" << g_failures << "check(s) failed";
    return 1;
}
} // namespace

// ===========================================================================
// 原 test_audio_pipeline_contracts.cpp
// ===========================================================================
namespace audio_pipeline_contracts {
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
// test_audio_pipeline_contracts.cpp
//
// 音频管线池的**播放契约**（不依赖声卡：只断言「池对 QML 发出了什么」）。
// 与 test_audio_pipeline.cpp 的分工：
//   * 那边测「布局 / 分配 / 解析 / 扩展命令接线」；
//   * 这边测「重复播放 / 切换 / 容量收缩 / BGM 与 SE 的归还边界」这些
//     只有真实播放序列才会走到的状态机契约。
//
// 权威语义来自 emuera.em `Runtime/Utils/Sound.NAudio.cs`：
//     public void play(string filename, int repeat = 1)
//     {
//         stop();                 // <- 每次都先停，同一文件再 PLAY 会从头开始
//         ...
//     }
// 以及 `Instraction.Child.cs` 的 PLAYBGM（repeat = -1）/ PLAYSOUND（Opt 次）。
// ---------------------------------------------------------------------------



static int g_failures = 0;

static void check(bool cond, const QString& what) {
    if (cond) qDebug().noquote() << "  [ok ]" << what;
    else { qDebug().noquote() << "  [FAIL]" << what; ++g_failures; }
}

namespace {

QByteArray tinyWav() {
    // 8 kHz 单声道 8bit 的极小 WAV（内容不重要：本测试只走池，不解码）。
    QByteArray frames(80, '\x80');
    QByteArray wav = QByteArrayLiteral("RIFF");
    const quint32 dataLen = static_cast<quint32>(frames.size());
    auto le32 = [](quint32 v) {
        QByteArray b(4, '\0');
        b[0] = char(v & 0xFF); b[1] = char((v >> 8) & 0xFF);
        b[2] = char((v >> 16) & 0xFF); b[3] = char((v >> 24) & 0xFF);
        return b;
    };
    auto le16 = [](quint16 v) { QByteArray b(2, '\0'); b[0] = char(v & 0xFF); b[1] = char((v >> 8) & 0xFF); return b; };
    wav += le32(36 + dataLen) + QByteArrayLiteral("WAVEfmt ")
         + le32(16) + le16(1) + le16(1) + le32(8000) + le32(8000) + le16(1) + le16(8)
         + QByteArrayLiteral("data") + le32(dataLen) + frames;
    return wav;
}

struct Recorder {
    struct Play { quint32 channel; QString token; QString source; qreal gain; int loops; };
    QList<Play> plays;
    QList<quint32> stops;
    QList<QPair<quint32, int>> volumes;
    void attach(AudioPipelinePool& pool) {
        QObject::connect(&pool, &AudioPipelinePool::channelPlay,
                         [this](quint32 c, const QString& token, const QString& s, qreal gain, int l) {
                             plays.append({c, token, s, gain, l});
                         });
        QObject::connect(&pool, &AudioPipelinePool::channelStop,
                         [this](quint32 c) { stops.append(c); });
        QObject::connect(&pool, &AudioPipelinePool::channelVolume,
                         [this](quint32 c, int v) { volumes.append({c, v}); });
    }
    [[nodiscard]] int playsOn(quint32 ch) const {
        int n = 0;
        for (const Play& p : plays) if (p.channel == ch) ++n;
        return n;
    }
};

}  // namespace

int run_audio_pipeline_contracts(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);
    qDebug() << "Audio pipeline contracts test";
    qDebug() << "============================";

    QTemporaryDir tmp;
    check(tmp.isValid(), "临时音频目录");
    QDir().mkpath(tmp.path() + QStringLiteral("/sound"));
    for (const QString& name : {QStringLiteral("a.wav"), QStringLiteral("b.wav"),
                                QStringLiteral("se1.wav"), QStringLiteral("se2.wav"),
                                QStringLiteral("se3.wav")}) {
        QFile f(tmp.path() + QStringLiteral("/sound/") + name);
        if (f.open(QIODevice::WriteOnly)) f.write(tinyWav());
    }

    // =====================================================================
    qDebug() << "\n1) PLAYBGM 同一文件两次：每次都要重新开始（EE Sound.play 先 stop()）";
    {
        AudioPipelinePool pool;
        pool.setSoundPipelines(10u);
        pool.setSoundDirectory(tmp.path());
        Recorder rec;
        rec.attach(pool);

        const QString first = pool.playBgm(QStringLiteral("a"));
        check(first.endsWith(QStringLiteral("a.wav")), "首次 PLAYBGM 解析到 a.wav");
        check(rec.plays.size() == 1 && rec.plays.last().channel == 0u
                  && rec.plays.last().loops == -1,
              "首次：0 号管线、loops=-1");

        // 第二次请求同一资源：EE 会 stop() + 重新打开文件 -> 从头播放。
        const QString second = pool.playBgm(QStringLiteral("a"));
        check(second == first, "第二次解析到同一路径");
        check(rec.playsOn(0u) == 2,
              "同一 BGM 再次 PLAYBGM 必须再发一次 channelPlay（从头发起，而不是忽略）");
        check(pool.bgmPlaying() && pool.activeChannels() == 1,
              "状态仍为「播放中」，且只有一条管线在响");
    }

    // =====================================================================
    qDebug() << "\n2) PLAYBGM 换曲 / STOP 后再播";
    {
        AudioPipelinePool pool;
        pool.setSoundPipelines(10u);
        pool.setSoundDirectory(tmp.path());
        Recorder rec;
        rec.attach(pool);
        pool.playBgm(QStringLiteral("a"));
        pool.playBgm(QStringLiteral("b"));
        check(rec.playsOn(0u) == 2 && pool.bgmSource().endsWith(QStringLiteral("b.wav")),
              "换曲：0 号管线再发一次 channelPlay，源切到 b.wav");
        pool.stopBgm();
        check(rec.stops.count(0u) == 1 && !pool.bgmPlaying(), "STOPBGM：发 channelStop(0)");
        pool.playBgm(QStringLiteral("b"));
        check(rec.playsOn(0u) == 3 && pool.bgmPlaying(), "STOP 后同一首再播：重新发 channelPlay");
    }

    // =====================================================================
    qDebug() << "\n3) 共享管线只接受当前播放的回调";
    {
        AudioPipelinePool pool;
        AudioPipelinePool presenter;
        // Hold GUI feedback until after the worker has assigned a replacement.
        QList<AudioPipelinePool::Command> pending;
        presenter.setCommandSink([&](AudioPipelinePool::Command command) {
            pending.append(std::move(command));
        });
        const auto deliverFeedback = [&] {
            for (const auto& command : std::as_const(pending)) command(pool);
            pending.clear();
        };
        pool.setSoundPipelines(1u);
        pool.setSoundDirectory(tmp.path());
        Recorder rec;
        rec.attach(pool);

        pool.playSound(QStringLiteral("se1"));
        const QString oldSe = rec.plays.last().token;
        presenter.reportFinished(1u, oldSe, false);
        presenter.updateChannelInfo(1u, oldSe, 400, 399, false);
        pool.playSound(QStringLiteral("se2")); // Full pool replaces SE 1.
        const QString newSe = rec.plays.last().token;
        presenter.updateChannelInfo(1u, newSe, 600, 100, true);

        pool.playBgm(QStringLiteral("a"));
        const QString oldBgm = rec.plays.last().token;
        presenter.reportFinished(0u, oldBgm, true);
        pool.playBgm(QStringLiteral("a")); // Same URL still starts a new playback.
        const QString newBgm = rec.plays.last().token;
        deliverFeedback();
        check(newSe != oldSe && newBgm != oldBgm && !newSe.isEmpty() && !newBgm.isEmpty(),
              "替换音效和重播同曲都获得新 token");
        check(pool.activeChannels() == 2 && pool.bgmPlaying() && rec.stops.isEmpty(),
              "过期的 SE 结束和 BGM 错误不影响当前播放");
        check(pool.channelInfo(0, 1) == 600 && pool.channelInfo(0, 2) == 100,
              "只接受当前 SE 的时间信息");
        pool.updateChannelInfo(1u, oldSe, 700, 699, false);
        pool.reportFinished(99u, newSe, true);
        pool.reportFinished(1u, {}, true);
        pool.reportFinished(0u, newBgm, false);
        check(pool.channelInfo(0, 1) == 600 && pool.channelInfo(0, 2) == 100
                  && pool.activeChannels() == 2,
              "播放进度不被旧回调覆盖，越界、空 token 或 BGM 自然结束被忽略");
        pool.reportFinished(1u, newSe, false);
        pool.reportFinished(1u, newSe, true);
        check(pool.activeChannels() == 1 && rec.stops.count(1u) == 1,
              "当前 SE 播放结束归还管线，重复回调被忽略");
        pool.reportFinished(0u, newBgm, true);
        check(!pool.bgmPlaying() && pool.bgmSource().isEmpty() && pool.activeChannels() == 0
                  && rec.stops.count(0u) == 1,
              "当前 BGM 播放失败归还管线");

        pool.playSound(QStringLiteral("se1"));
        const QString removed = rec.plays.last().token;
        pool.setSoundPipelines(0u);
        pool.setSoundPipelines(1u);
        pool.playSound(QStringLiteral("se1"));
        pool.reportFinished(1u, removed, true);
        check(pool.activeChannels() == 1, "缩容后重建的管线不接受旧回调");
    }

    // =====================================================================
    qDebug() << "\n4) 容量收缩：只停被裁掉的 SE，保留仍在容量内的管线";
    {
        AudioPipelinePool pool;
        pool.setSoundPipelines(3u);
        pool.setSoundDirectory(tmp.path());
        Recorder rec;
        rec.attach(pool);
        pool.playSound(QStringLiteral("se1"));   // 1
        pool.playSound(QStringLiteral("se2"));   // 2
        pool.playSound(QStringLiteral("se3"));   // 3
        check(pool.activeChannels() == 3, "3 条 SE 全在响");
        pool.setSoundPipelines(1u);              // 3、2 被裁掉
        check(rec.stops.contains(3u) && rec.stops.contains(2u),
              "被裁掉的 2、3 号管线收到 channelStop");
        check(!rec.stops.contains(1u), "保留的 1 号管线没有被停");
        check(pool.totalPipelines() == 2u && pool.activeChannels() == 1,
              "容量 = 1 SE + 1 BGM；activeChannels 只计保留的那条");
        check(pool.soundPipelines() == 1u, "soundPipelines 已更新");
    }

    // =====================================================================
    qDebug() << "\n5) 0 条 SE 管线（音频禁用）：PLAYSOUND 不产生任何播放";
    {
        AudioPipelinePool pool;
        pool.setSoundPipelines(0u);   // 只剩 BGM
        pool.setSoundDirectory(tmp.path());
        Recorder rec;
        rec.attach(pool);
        const QString used = pool.playSound(QStringLiteral("se1"));
        check(used.endsWith(QStringLiteral("se1.wav")), "资源仍可解析（供 EXISTSOUND 用）");
        check(rec.plays.isEmpty() && pool.activeChannels() == 0,
              "但没有 SE 管线 -> 不发 channelPlay（不假装在播）");
        pool.playBgm(QStringLiteral("a"));
        check(rec.playsOn(0u) == 1 && pool.activeChannels() == 1,
              "BGM 管线独立于 SE 数量，仍然可用");
    }

    // =====================================================================
    qDebug() << "\n6) 音量：BGM/SE 分开，SE 广播到所有管线，0..100 夹取";
    {
        AudioPipelinePool pool;
        pool.setSoundPipelines(3u);
        Recorder rec;
        rec.attach(pool);
        pool.setBgmVolume(40);
        check(rec.volumes.count({0u, 40}) == 1, "SETBGMVOLUME -> 只发给 0 号");
        rec.volumes.clear();
        pool.setSoundVolume(70);
        check(rec.volumes.size() == 3, "SETSOUNDVOLUME -> 发给 1..3 全部 SE 管线");
        bool all = true;
        for (int ch = 1; ch <= 3; ++ch) {
            bool hit = false;
            for (const auto& v : rec.volumes) if (v.first == quint32(ch) && v.second == 70) hit = true;
            all = all && hit;
        }
        check(all, "每条 SE 管线都收到 70");
        rec.volumes.clear();
        pool.setSoundVolume(70);   // 不变 -> 不重复广播
        check(rec.volumes.isEmpty(), "同值不重复广播（避免无谓的属性写入）");
        pool.setBgmVolume(1000);
        check(pool.bgmVolume() == 100, "上限夹取到 100");
    }

    qDebug() << "\n============================";
    if (g_failures == 0) {
        qDebug() << "[SUCCESS] audio pipeline contract tests passed";
        return 0;
    }
    qDebug() << "[FAILURE]" << g_failures << "check(s) failed";
    return 1;
}
} // namespace

namespace sk_audio {

int run_sk_audio(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);
    using SkAudio::Command;
    using audio_pipeline_contracts::check;
    QTemporaryDir tmp;
    QFile wave(tmp.filePath(QStringLiteral("voice clip.wav")));
    if (!wave.open(QIODevice::WriteOnly)) return 1;
    wave.write(audio_pipeline_contracts::tinyWav());
    wave.close();

    AudioPipelinePool pool;
    pool.setSoundPipelines(10);
    pool.setSoundDirectory(tmp.path());
    ExtensionContext context;
    ExtensionAstAdapter ast;
    ExtensionRegistry registry(ast);
    ExtensionCatalog::install(registry, ast, context);
    context.audio.pool = &pool;
    ExtensionDispatcher dispatcher(registry, context);
    VariableStorage storage;
    ExpressionEvaluator evaluator;
    context.storage = &storage;
    evaluator.setExtensionFunctionInvoker([&dispatcher](const QString& name, const QList<QVariant>& values,
        const QList<const execution::Expr*>& nodes, QVariant& out) {
        return dispatcher.runExpression(name, values, nodes, out);
    });
    context.evaluateNode = [&](const execution::Expr* node) { return evaluator.evaluate(*node, &storage, nullptr); };
    auto args = audio_pipeline::stmtLine("AUDIO_PLAY", "\"voice clip.wav\", \"se\", 70, 0, 0, , , AUDIO_FLAG_STEAL_NONE, , , , 1.25");
    check(dispatcher.runStatement("AUDIO_PLAY", args) && storage.getResult(0) > 0,
          "registered AUDIO_PLAY accepts symbolic flags and omitted arguments");
    const auto bridgeHandle = storage.getResult(0);
    args = audio_pipeline::stmtLine("AUDIO_QUERY", QStringLiteral("%1, AUDIO_QF_RATE").arg(bridgeHandle));
    check(dispatcher.runStatement("AUDIO_QUERY", args) && storage.getResult(0) == 125,
          "registered AUDIO_QUERY writes the admitted speed to RESULT");
    pool.resetSkAudio();
    const auto call = [&](Command command, const QList<QVariant>& args) {
        return pool.skCommand(command, args);
    };
    const auto query = [&](qint64 handle, int field) {
        return call(Command::Query, {handle, field});
    };
    const auto busQuery = [&](const QString& bus, int field) {
        return call(Command::BusQuery, {bus, field});
    };
    const auto play = [&](const QString& bus, qint64 priority = 0, qint64 max = 0,
                          qint64 flags = 0, qint64 crossfade = 0, int fade = 0) {
        return call(Command::Play, {wave.fileName(), bus, 80, 0, fade, priority, max, flags, crossfade});
    };

    check(call(Command::Play, {tmp.filePath("missing.wav"), "se", 100, 0, 0}) == 0
              && play("master") == 0, "AUDIO_PLAY rejects missing media and master bus");
    pool.playSound(wave.fileName());
    const auto a = play("voice", 3);
    check(a > 0 && query(a, 0) == 4 && query(a, 10) == 3 && busQuery("master", 4) == 2,
          "v1 handle and deferred state, with legacy slots counted by bus queries");
    check(busQuery("bgm", 3) == 120, "voice triggers the default BGM duck rule");
    check(call(Command::Duck, {"se", "bgm", -18, 0, 0}) == 1 && busQuery("bgm", 3) == 180
              && busQuery("bgm", 1) == 13 && call(Command::Duck, {"se", "bgm", -18, 0, 0}) == 0,
          "strongest duck rule wins and applies its gain");
    check(call(Command::Duck, {"se", "bgm", 0, 0, 0}) == 1 && busQuery("bgm", 3) == 120,
          "zero dB disables an installed rule");
    check(play("voice", 1, 1) == 0 && play("voice", 9, 1, 1) == 0,
          "admission rejects lower priority and STEAL_NONE");
    check(play("voice", 0, 0, 2) == a && play("voice", 0, 0, 2, -1) == 0,
          "IF_CHANGED reuses same asset and cannot be combined with crossfade");
    const auto b = play("voice", 4, 1);
    check(b > a && query(a, 0) == 8 && query(a, 7) == b && pool.isPlayingSound() == 0,
          "new handle steals a lower-priority matching instance and never steals legacy slots");
    check(call(Command::Control, {b, 6, 125.5, 0, 0}) == 1
              && call(Command::Control, {b, 8, 1, 0}) == 1
              && call(Command::Control, {b, 4, 42, 0}) == 1
              && call(Command::Control, {b, 1, 0, 0}) == 1
              && busQuery("bgm", 3) == 0,
          "deferred control updates rate, loop, volume and pause intent");

    QObject transport;
    QString bToken;
    qreal lastGain = -1;
    int playCount = 0;
    QObject::connect(&pool, &AudioPipelinePool::instancePlay, &transport,
        [&](const QString& token, const QUrl& url, qreal gain, int loops, qreal rate,
            bool preservePitch, bool paused, qint64) {
            if (++playCount == 1) {
                bToken = token;
                check(url.toLocalFile() == wave.fileName() && qFuzzyCompare(gain, 0.42) && loops == -1
                          && qFuzzyCompare(rate, 1.255) && !preservePitch && paused,
                      "late QML attach transports deferred intent atomically");
            }
        });
    QObject::connect(&pool, &AudioPipelinePool::instanceGain, &transport,
        [&](const QString& token, qreal gain) {
            if (token == bToken) lastGain = gain;
        });
    pool.attachInstanceTransport(&transport);
    check(query(b, 0) == 3 && query(b, 3) == 126 && query(b, 5) == -1,
          "attached paused voice retains intent and reports unknown effective volume before feedback");
    check(call(Command::Control, {b, 2, 0, 0}) == 1 && query(b, 0) == 1,
          "resume waits for playback feedback");
    pool.updateInstanceInfo(bToken, 1000, 120, true, false, true);
    check(query(b, 0) == 2 && query(b, 1) == 120 && query(b, 2) == 1000
              && query(b, 5) == 42 && query(b, 8) == 0 && query(b, 9) == -1,
          "transport feedback updates state, timeline and pitch");
    check(call(Command::Control, {b, 3, 1020, 0}) == 1 && query(b, 1) == 1000
              && call(Command::Control, {b, 7, 9, 0}) == 1 && query(b, 6) == 9,
          "seek clamps to playback duration and priority is mutable");
    check(call(Command::Bus, {"master", 1, 1, 90}) == 1 && lastGain == 0
              && pool.legacyGain(1) == 0 && busQuery("master", 2) == 1,
          "master mute immediately reaches both transports");
    check(call(Command::Bus, {"master", 1, 0, 0}) == 1
              && call(Command::Bus, {"voice", 0, 50, 0}) == 1 && query(b, 5) == 21,
          "master and voice bus gains compose with instance volume");
    check(call(Command::Control, {b, 5, 60, 40, 0, "sine"}) == 1 && query(b, 4) == 60,
          "fade records target volume and accepts the sine curve");
    check(QTest::qWaitFor([&] { return qFuzzyCompare(lastGain, 0.3); }, 1000),
          "fade reaches target output gain");

    const auto c = play("voice", 0, 0, 0, -1, 35);
    check(c > b && query(b, 0) == 2 && query(c, 0) == 1,
          "crossfade keeps the outgoing instance live during fade-out");
    check(QTest::qWaitFor([&] { return query(b, 0) == 7; }, 1000) && lastGain < 0.3,
          "crossfade stops the outgoing handle after its ramp");
    pool.reportInstanceFinished(bToken, true);
    check(query(b, 0) == 7 && query(c, 0) == 1, "terminal feedback is ignored for retired players");
    pool.detachInstanceTransport(&transport);
    check(query(c, 0) == 4, "detaching transport defers live handles");
    check(call(Command::Control, {c, 1, 0, 0}) == 1
              && call(Command::Bus, {"master", 2, 0, 0}) == 1
              && query(c, 0) == 4 && pool.isPlayingSound() == -1,
          "stop-all with includePaused=0 preserves paused v1 instances");
    check(call(Command::Bus, {"master", 2, 1, 0}) == 1 && query(c, 0) == 7,
          "includePaused=1 stops queued paused instances");
    pool.resetSkAudio();
    const auto ended = play("se");
    check(query(c, 0) == -1 && ended > c, "session reset clears ledger and never aliases a stale handle");
    QString endToken;
    QObject::connect(&pool, &AudioPipelinePool::instancePlay, &transport,
        [&](const QString& token) { endToken = token; });
    pool.attachInstanceTransport(&transport);
    const QString oldToken = endToken;
    pool.detachInstanceTransport(&transport);
    pool.attachInstanceTransport(&transport);
    pool.reportInstanceFinished(oldToken, true);
    check(endToken != oldToken && query(ended, 0) == 1,
          "reattach rejects reports from the previous transport generation");
    pool.reportInstanceFinished(endToken, false);
    check(query(ended, 0) == 5 && call(Command::Control, {ended, 0, 0, 0}) == -1,
          "natural end retains a queryable terminal handle");
    const auto failed = play("se");
    pool.reportInstanceFinished(endToken, true);
    check(query(failed, 0) == 6, "transport error retains a failed terminal handle");
    pool.detachInstanceTransport(&transport);

    pool.setSkCapabilities({.buses = false, .transitions = false, .meta = false});
    const auto limited = play("se");
    check(limited > 0 && play("voice") == 0 && busQuery("master", 0) == -2
              && call(Command::Duck, {"voice", "bgm", -12}) == -2
              && call(Command::Control, {limited, 3, 20, 0}) == -2,
          "negotiated bus and transition restrictions return reference errors");
    pool.setSkCapabilities({.instances = false});
    check(play("se") == 0 && busQuery("se", 0) == -2 && pool.activeChannels() == 0,
          "v0.2 mode fails closed without activating legacy channels");
    return audio_pipeline_contracts::g_failures != 0;
}

} // namespace sk_audio

} // namespace

// 进程级状态是按进程存在的，不按用例存在：有的用例会把日志过滤器改成
// `*.critical=true` 并装一个吞消息的 handler（它自己进程里无所谓，合并后会让
// 后面的用例一句都印不出来），有的会 QDir::setCurrent。每个用例前后复位，
// 合并后的输出才与逐个跑逐字节一致。
static void resetProcessState() {
    qInstallMessageHandler(nullptr);
    QLoggingCategory::setFilterRules(QString());
}

int main(int argc, char** argv) {
    int failures = 0;
    const QString startDir = QDir::currentPath();
    failures += suite_audio::audio_pipeline::run_audio_pipeline(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_audio::audio_pipeline_contracts::run_audio_pipeline_contracts(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_audio::sk_audio::run_sk_audio(argc, argv);
    return failures == 0 ? 0 : 1;
}
