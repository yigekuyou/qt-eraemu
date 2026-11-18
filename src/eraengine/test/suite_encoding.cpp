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
// suite_encoding.cpp —— 「编码」测试组（由 test/encoding 各用例合并而来）
//
// 为什么是组而不是一文件一可执行：每个小用例都自带 QCoreApplication 与 main，
// 90 多个可执行文件既是注册表的噪声，也让 `ctest -R` 的粒度细到没有意义。
// 合并规则很窄，只为可机械核对而设：
//   * 每个用例原样保留自己的注释头与函数体，包进 `namespace suite_encoding`；
//   * 原 `main` 改名 `run_<用例名>`，仍然各自创建/销毁 QCoreApplication
//     （Qt 允许顺序创建：未销毁前才禁止第二个实例）；
//   * 生成的 main 顺序调用，失败数相加后统一返回。
// 因此断言文本、夹具、失败信息与合并前逐字一致，只少了 90 多次进程启动。
//
// 成员：
//   test_text_encoding.cpp
//   test_sjis_game.cpp
//   test_encoding_probe.cpp
//   test_file_case.cpp
// ---------------------------------------------------------------------------
#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include "text_encoding.h"
#include "config_loader.h"
#include <QEventLoop>
#include <QTimer>
#include "eraengine.h"
#include "expression_evaluator.h"
#include "encoding_probe.h"
#include <QFileInfo>
#include <QString>
#include "Content/erb_loader.h"
#include "ast/expression_lexer.h"
#include "ast/expression_parser.h"
#include "ast/ast_builder.h"
#include "Content/csv_loader.h"
#include "GameView/resource_image_provider.h"
#include <QImage>
#include "GameData/file_system_io.h"
#include <QLoggingCategory>

namespace suite_encoding {

// ===========================================================================
// 原 test_text_encoding.cpp
// ===========================================================================
namespace text_encoding {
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
// test_text_encoding.cpp
//
// 验证「跨平台文本编解码 + 配置项解析」：
//   1. 编码嗅探：ASCII / UTF-8 / UTF-8-BOM / UTF-16LE / Shift-JIS / 非法字节
//   2. Shift-JIS <-> Unicode 双向映射（含半角片假名、常用汉字）
//   3. decode/encode 往返（UTF-8 默认；Shift-JIS 兼容 Emuera）
//   4. ConfigLoader：`key:value`（Emuera 原格式）与 `key=value`、';' 注释、
//      Shift-JIS 配置、写回 UTF-8+BOM 再读
// ---------------------------------------------------------------------------



static int g_failures = 0;

static void check(bool cond, const QString& what) {
    if (cond) qDebug().noquote() << "  [ok ]" << what;
    else { qDebug().noquote() << "  [FAIL]" << what; ++g_failures; }
}

static QString encName(TextEncoding e) { return QString::fromLatin1(TextCodecUtil::name(e)); }

int run_text_encoding(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);

    qDebug() << "Text encoding / config test";
    qDebug() << "===========================";

    qDebug() << "\n1) 编码嗅探";
    check(TextCodecUtil::detect("key:value\n") == TextEncoding::Utf8, "纯 ASCII -> UTF-8");
    check(TextCodecUtil::detect(QString::fromUtf8("标题,eraThe World").toUtf8())
              == TextEncoding::Utf8, "UTF-8 含中日文 -> UTF-8");
    {
        QByteArray bom("\xEF\xBB\xBF", 3);
        bom += QString::fromUtf8("标题").toUtf8();
        check(TextCodecUtil::detect(bom) == TextEncoding::Utf8Bom, "UTF-8 BOM -> UTF-8-BOM");
        check(TextCodecUtil::decode(bom) == QString::fromUtf8("标题"), "BOM 被剥离");
    }
    {
        QByteArray u16("\xFF\xFE", 2);
        u16 += QStringEncoder(QStringEncoder::Utf16LE)(QString::fromUtf8("日本語"));
        check(TextCodecUtil::detect(u16) == TextEncoding::Utf16LE, "FF FE -> UTF-16LE");
        check(TextCodecUtil::decode(u16) == QString::fromUtf8("日本語"), "UTF-16LE 解码正确");
    }
    {
        // 「タイトル」的 Shift-JIS 字节
        const QByteArray sjis("\x83\x5E\x83\x43\x83\x67\x83\x8B", 8);
        check(TextCodecUtil::detect(sjis) == TextEncoding::ShiftJis, "Shift-JIS 字节 -> SHIFT-JIS");
        check(TextCodecUtil::decode(sjis) == QString::fromUtf8("タイトル"),
              QString("Shift-JIS 解码 = タイトル（得到 %1）").arg(TextCodecUtil::decode(sjis)));
    }
    {
        // 0xFF 不是合法 UTF-8 也不是合法 SJIS
        const QByteArray junk("\xFF\xFE\xFF\xFF", 4);   // 会被 BOM 规则抢先，换一个
        const QByteArray bad("\x81\x20\x81\x20", 4);    // 0x20 不是合法后继
        check(TextCodecUtil::detect(bad) == TextEncoding::Latin1, "非法 UTF-8/Shift-JIS -> LATIN1");
        check(!TextCodecUtil::decode(bad).isEmpty(), "任意字节都能解出结果（不崩溃）");
    }

    qDebug() << "\n2) Shift-JIS 双向（全部由 Qt/ICU 转换器完成）";
    {
        TextEncoding det = TextEncoding::Auto;
        const QString back = TextCodecUtil::decode(QByteArray("\x83\x5E\x82\xA0", 4),
                                                   TextEncoding::ShiftJis, &det);
        check(back == QString::fromUtf8("タあ"),
              QString("835E 82A0 -> タあ（得到 %1）").arg(back));
        const QByteArray enc = TextCodecUtil::encode(QString::fromUtf8("タあ"),
                                                     TextEncoding::ShiftJis);
        check(enc == QByteArray("\x83\x5E\x82\xA0", 4),
              QString("タあ -> 835E 82A0（得到 %1）").arg(QString::fromLatin1(enc.toHex())));
        // 半角片假名（单字节区）
        check(TextCodecUtil::encode(QString::fromUtf8("ｱ"), TextEncoding::ShiftJis)
                  == QByteArray("\xB1", 1), "ｱ -> B1");
    }

    qDebug() << "\n3) decode/encode 往返";
    {
        // 注意：UTF-8/BOM/UTF-16 能表示任意字符；Shift-JIS 只能表示日文范围内字符，
        // 因此往返测试用「SJIS 可表示」的文本，不可表示的另测（见下）。
        const QString text = QString::fromUtf8("タイトル:eraThe World 日本語 テスト ｱｲｳ");
        for (TextEncoding enc : {TextEncoding::Utf8, TextEncoding::Utf8Bom,
                                 TextEncoding::Utf16LE, TextEncoding::Utf16BE,
                                 TextEncoding::ShiftJis}) {
            const QByteArray bytes = TextCodecUtil::encode(text, enc);
            TextEncoding detected = TextEncoding::Auto;
            const QString back = TextCodecUtil::decode(bytes, TextEncoding::Auto, &detected);
            check(back == text, QString("%1 往返一致（嗅探为 %2）").arg(encName(enc), encName(detected)));
        }
        // SJIS 里无法表示的字符（emoji / 简化字）：ok=false（替换字节由转换器决定），不崩
        bool sjisOk = true;
        const QByteArray sjis = TextCodecUtil::encode(QString::fromUtf8("A😀B标"),
                                                      TextEncoding::ShiftJis, &sjisOk);
        check(!sjisOk && !sjis.isEmpty(),
              QString("不可表示字符 -> ok=false, 替换字节 %1")
                  .arg(QString::fromLatin1(sjis.toHex())));
        bool sjisOk2 = true;
        const QByteArray sjis2 = TextCodecUtil::encode(QString::fromUtf8("A中文B"),
                                                       TextEncoding::ShiftJis, &sjisOk2);
        check(sjisOk2 && sjis2 == QByteArray("A\x92\x86\x95\xB6" "B"),
              QString("常用汉字可表示 -> ok=true（得到 %1）").arg(QString::fromLatin1(sjis2.toHex())));
        // 反斜线必须能往返（ERB 的 \@ / \n 转义依赖它）
        bool bsOk = true;
        const QByteArray bs = TextCodecUtil::encode(QStringLiteral("C:\\bin"), TextEncoding::ShiftJis, &bsOk);
        check(bsOk && bs == QByteArray("C:\\bin"),
              QString("反斜线 0x5C 往返正确（得到 %1）").arg(QString::fromLatin1(bs.toHex())));
        check(TextCodecUtil::decode(QByteArray("\x5C", 1), TextEncoding::ShiftJis) == QStringLiteral("\\"),
              "0x5C 解码为反斜线（不是 ¥）");
    }

    qDebug() << "\n4) ConfigLoader：Emuera 原格式 key:value + Shift-JIS";
    {
        QTemporaryDir tmp;
        const QString path = tmp.filePath(QStringLiteral("emuera.config"));
        // 用 Shift-JIS 写出一个「原版 Emuera 风格」的配置
        const QString body = QString::fromUtf8(
            ";コメント\n"
            "ウィンドウ幅:1400\n"
            "ウィンドウ高さ:750\n"
            "サブディレクトリを検索する:YES\n"
            "表示する最低警告レベル:1\n"
            "テキストエディタ:C:\\bin\\notepad.exe\n"
            "追加情報:\"含引号の値\"\n");
        check(TextCodecUtil::writeFile(path, body, TextEncoding::ShiftJis), "写出 Shift-JIS 配置");

        ConfigLoader loader;
        check(loader.loadConfigFile(path, 1), "装载成功");
        check(loader.encodingOf(path) == TextEncoding::ShiftJis, "嗅探为 Shift-JIS");
        check(loader.getInt(QString::fromUtf8("ウィンドウ幅"), -1) == 1400,
              "ウィンドウ幅 = 1400");
        check(loader.getBool(QString::fromUtf8("サブディレクトリを検索する"), false),
              "サブディレクトリを検索する = YES -> true");
        check(loader.getConfig(QString::fromUtf8("テキストエディタ"))
                  == QString::fromUtf8("C:\\bin\\notepad.exe"),
              QString("值里的 ':' 不被截断（得到 %1）")
                  .arg(loader.getConfig(QString::fromUtf8("テキストエディタ"))));
        check(loader.getConfig(QString::fromUtf8("追加情報")) == QString::fromUtf8("含引号の値"),
              QString("引号被剥离（得到 %1）")
                  .arg(loader.getConfig(QString::fromUtf8("追加情報"))));
        check(!loader.hasConfig(QString::fromUtf8("コメント")), "; 注释行被跳过");

        qDebug() << "\n5) 写回：UTF-8 + BOM（Linux/macOS/Windows 通用）";
        const QString outPath = tmp.filePath(QStringLiteral("emuera.out.config"));
        // 直接以 UTF-8+BOM 写一份（模拟我们保存配置的行为）
        check(TextCodecUtil::writeFile(outPath,
                                       QString::fromUtf8("ウィンドウ幅:1600\n"
                                                         "サブディレクトリを検索する:NO\n"),
                                       TextEncoding::Utf8Bom),
              "写出 UTF-8+BOM 配置");
        ConfigLoader loader2;
        check(loader2.loadConfigFile(outPath, 0), "重新装载成功");
        check(loader2.encodingOf(outPath) == TextEncoding::Utf8Bom, "嗅探为 UTF-8-BOM");
        check(loader2.getInt(QString::fromUtf8("ウィンドウ幅"), -1) == 1600, "值正确（UTF-8 路径）");
        check(!loader2.getBool(QString::fromUtf8("サブディレクトリを検索する"), true),
              "NO -> false");

        qDebug() << "\n6) 兼容 key=value（自写配置）";
        const QString eqPath = tmp.filePath(QStringLiteral("eq.config"));
        TextCodecUtil::writeFile(eqPath, QString::fromUtf8("A=1\nB = two\nC:D\n"), TextEncoding::Utf8);
        ConfigLoader loader3;
        loader3.loadConfigFile(eqPath, 0);
        check(loader3.getInt(QStringLiteral("A"), -1) == 1, "A=1");
        check(loader3.getConfig(QStringLiteral("B")) == QStringLiteral("two"), "B = two（含空格）");
        check(loader3.getConfig(QStringLiteral("C")) == QStringLiteral("D"), "C:D（冒号也认）");

        qDebug() << "\n7) 优先级：_fixed.config > emuera.config > _default.config";
        const QString dPath = tmp.filePath(QStringLiteral("_default.config"));
        const QString fPath = tmp.filePath(QStringLiteral("_fixed.config"));
        TextCodecUtil::writeFile(dPath, QString::fromUtf8("X:1\nY:1\n"), TextEncoding::Utf8);
        TextCodecUtil::writeFile(fPath, QString::fromUtf8("X:3\n"), TextEncoding::Utf8);
        ConfigLoader loader4;
        loader4.loadConfigFile(dPath, 0);
        loader4.loadConfigFile(eqPath, 1);
        loader4.loadConfigFile(fPath, 2);
        loader4.setConfig(QStringLiteral("Z"), QStringLiteral("9"));
        check(loader4.getConfig(QStringLiteral("X")) == QStringLiteral("3"),
              "_fixed 覆盖 _default");
        check(loader4.getConfig(QStringLiteral("Y")) == QStringLiteral("1"), "未覆盖的键保留");
        check(loader4.getConfig(QStringLiteral("Z")) == QStringLiteral("9"), "setConfig 生效");
    }


    qDebug() << "\n8) Qt 6.11 QStringConverter 集成（无自建码表）";
    {
        const QStringList codecs = TextCodecUtil::availableCodecs();
        check(!codecs.isEmpty(), QString("availableCodecs() 非空（%1 项）").arg(codecs.size()));
        check(TextCodecUtil::hasCodec(QStringLiteral("UTF-8")), "内置 UTF-8 可用");
        check(TextCodecUtil::backendFor(TextEncoding::Utf8) == QStringLiteral("Qt"),
              "UTF-8 由 Qt 实现");
        // Shift-JIS 现在也交给 Qt/ICU（优先 ICU 内部名 ibm-943_P130-1999 = CP932 行为）
        qDebug().noquote() << "   [info] SHIFT-JIS backend:" << TextCodecUtil::backendFor(TextEncoding::ShiftJis)
                           << " canDecode:" << TextCodecUtil::canDecode(TextEncoding::ShiftJis)
                           << " canEncode:" << TextCodecUtil::canEncode(TextEncoding::ShiftJis);
        check(TextCodecUtil::canDecode(TextEncoding::Latin1), "Latin-1（兜底）可用");
        qDebug().noquote() << "   [info] ICU 编解码器数量:" << codecs.size()
                           << " GB18030 可用:" << TextCodecUtil::hasCodec(QStringLiteral("GB18030"));
    }

    qDebug() << "\n9) Shift-JIS（CP932）由 Qt/ICU 提供";
    if (TextCodecUtil::canDecode(TextEncoding::ShiftJis)) {
        const QByteArray sjis = TextCodecUtil::encode(QString::fromUtf8("タイトル"),
                                                      TextEncoding::ShiftJis);
        check(sjis == QByteArray("\x83\x5E\x83\x43\x83\x67\x83\x8B", 8),
              QString("编码 タイトル = 835E 8343 8367 838B（得到 %1）")
                  .arg(QString::fromLatin1(sjis.toHex())));
        TextEncoding det = TextEncoding::Auto;
        const QString back = TextCodecUtil::decode(sjis, TextEncoding::Auto, &det);
        check(det == TextEncoding::ShiftJis && back == QString::fromUtf8("タイトル"),
              "解码回 タイトル（嗅探为 SHIFT-JIS）");
        // 半角片假名（0xA1-0xDF 单字节）
        check(TextCodecUtil::encode(QString::fromUtf8("ｱｲ"), TextEncoding::ShiftJis)
                  == QByteArray("\xB1\xB2", 2), "半角片假名 ｱｲ = B1 B2");
        // 波浪线那 7 个字符是 ICU 的 JIS 映射（仅显示层面）：只报告不强断言
        bool waveOk = true;
        const QByteArray wave = TextCodecUtil::encode(QString(QChar(0x301C)), TextEncoding::ShiftJis, &waveOk);
        qDebug().noquote() << QString("   [info] U+301C(〜) -> %1 (ok=%2)；0x8160 解码为 %3")
                                  .arg(QString::fromLatin1(wave.toHex()))
                                  .arg(waveOk ? 1 : 0)
                                  .arg(QString(QChar(TextCodecUtil::decode(QByteArray("\x81\x60", 2),
                                                                           TextEncoding::ShiftJis).at(0).unicode())));
    } else {
        qDebug().noquote() << "   [skip] 本机 Qt 无 Shift-JIS 转换器（无 ICU 且本地代码页为 UTF-8）";
    }

    qDebug() << "\n10) 写 BOM 与严格校验（finalize 而非 hasError）";
    {
        const QByteArray bom = TextCodecUtil::encode(QStringLiteral("A"), TextEncoding::Utf8Bom);
        check(bom == QByteArray("\xEF\xBB\xBF" "A"),
              QString("Utf8Bom 写出 EF BB BF（得到 %1）").arg(QString::fromLatin1(bom.toHex())));
        const QByteArray u16 = TextCodecUtil::encode(QStringLiteral("A"), TextEncoding::Utf16LE);
        check(u16.startsWith(QByteArray("\xFF\xFE", 2)),
              QString("Utf16LE 写出 FF FE（得到 %1）").arg(QString::fromLatin1(u16.toHex())));
        check(!TextCodecUtil::isValidInEncoding(QByteArray("\x83\x5E", 2), TextEncoding::Utf8),
              "非法 UTF-8 判定为不合法");
        const QString sysText = TextCodecUtil::decode(QByteArray("abc"), TextEncoding::System);
        check(sysText == QStringLiteral("abc"), "System(Locale) 编码解码 ASCII 正确");
    }

    qDebug() << "\n11) 偏离声明编码（唯一需要上报的编码类问题）";
    {
        QTemporaryDir tmp;
        const QString utf8 = tmp.filePath(QStringLiteral("utf8.ERB"));
        check(TextCodecUtil::writeFile(utf8, QString::fromUtf8("@MAIN\nPRINTL 你好\n"),
                                      TextEncoding::Utf8Bom),
              "写出 UTF-8+BOM 的 ERB");
        // 读文件层不绑定声明编码：它保证「读得进来」，并告诉你**实际按哪个编码读的**。
        TextEncoding detected = TextEncoding::Auto;
        bool ok = false;
        (void)TextCodecUtil::readFile(utf8, TextEncoding::Auto, &detected, &ok);
        check(ok && detected == TextEncoding::Utf8Bom,
              QString("detected = UTF-8-BOM（得到 %1）")
                  .arg(QString::fromLatin1(TextCodecUtil::name(detected))));
        // BOM 自证的检测结果不报「编码不符」：文件自带无歧义的编码声明，按 BOM
        // 读出没有误读风险（eraTW/eraH 整体 UTF-8+BOM 而配置语言仍是 JAPANESE，
        // 若不豁免，每个文件都会告警）。真正要报的是**无 BOM** 的探测偏差。
        check(TextCodecUtil::describeEncodingMismatch(detected, TextEncoding::ShiftJis).isEmpty(),
              "UTF-8+BOM 自证 != 声明 SHIFT-JIS -> 不报（读法无歧义）");
        check(!TextCodecUtil::describeEncodingMismatch(TextEncoding::ShiftJis, TextEncoding::Utf8).isEmpty(),
              "无 BOM 探测(SHIFT-JIS) != 声明 UTF-8 -> 报「编码不符」");
        check(!TextCodecUtil::describeEncodingMismatch(TextEncoding::Utf8, TextEncoding::ShiftJis).isEmpty(),
              "无 BOM 探测(UTF-8) != 声明 SHIFT-JIS -> 报「编码不符」");
        check(TextCodecUtil::describeEncodingMismatch(detected, detected).isEmpty(),
              "与声明一致 -> 不报");
        check(TextCodecUtil::describeEncodingMismatch(detected, TextEncoding::Auto).isEmpty(),
              "未声明编码 -> 不判定");
        // 读不到：ok=false（调用方自己决定怎么办，不得静默当成空文件）
        ok = true;
        (void)TextCodecUtil::readFile(tmp.filePath(QStringLiteral("nope.ERB")), TextEncoding::Auto,
                                      &detected, &ok);
        check(!ok, "读不到 -> ok=false");
    }

    qDebug() << "\n12) encode(report=false) 静默（运行期求值路径不得刷编码告警）";
    {
        static int g_warned = 0;
        g_warned = 0;
        QtMessageHandler prev = qInstallMessageHandler(
            [](QtMsgType, const QMessageLogContext&, const QString& message) {
                if (message.contains(QLatin1String("无法表示"))) ++g_warned;
            });
        bool ok = true;
        (void)TextCodecUtil::encode(QString::fromUtf8("你"), TextEncoding::ShiftJis, &ok,
                                    /*report=*/false);
        qInstallMessageHandler(prev);
        check(!ok, "SHIFT-JIS 无法表示简体字 -> ok=false");
        check(g_warned == 0, "report=false 时不打告警（LangManager 拿不到宽度不是编码故障）");
    }

    qDebug() << "\n===========================";
    if (g_failures == 0) {
        qDebug() << "[SUCCESS] text encoding tests passed";
        return 0;
    }
    qDebug() << "[FAILURE]" << g_failures << "check(s) failed";
    return 1;
}
} // namespace

// ===========================================================================
// 原 test_sjis_game.cpp
// ===========================================================================
namespace sjis_game {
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
// test_sjis_game.cpp
//
// 端到端验证「非 UTF-8（Shift-JIS）游戏目录」：
//   1. Shift-JIS 的 emuera.config / GameBase.csv / *_ERB 都能被正确读出
//   2. 游戏内部（UTF-8）看到的日文标识符/标签/变量名正确（无乱码）
//   3. 常量名表（SJIS CSV）里的日文名可以映射为下标
//   4. 写回：UTF-8+BOM 保真；写成 Shift-JIS 时不可表示字符退化为 '?'
//
// 用法: test_sjis_game   （自建临时游戏目录，无外部依赖）
// ---------------------------------------------------------------------------



static int g_failures = 0;

static void check(bool cond, const QString& what) {
    if (cond) qDebug().noquote() << "  [ok ]" << what;
    else { qDebug().noquote() << "  [FAIL]" << what; ++g_failures; }
}

static bool writeSjis(const QString& path, const QString& text) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    return TextCodecUtil::writeFile(path, text, TextEncoding::ShiftJis);
}

int run_sjis_game(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);

    qDebug() << "Shift-JIS game directory test";
    qDebug() << "=============================";

    QTemporaryDir tmp;
    const QString gameDir = tmp.filePath(QStringLiteral("game"));
    const QString csvDir = gameDir + QStringLiteral("/CSV");
    const QString erbDir = gameDir + QStringLiteral("/ERB");
    QDir().mkpath(csvDir);
    QDir().mkpath(erbDir);

    qDebug() << "\n1) 造一个 Shift-JIS 的小游戏";
    // emuera.config（Shift-JIS，key:value）
    check(writeSjis(gameDir + QStringLiteral("/emuera.config"),
                    QString::fromUtf8(";コメント\n"
                                      "ウィンドウ幅:1400\n"
                                      "サブディレクトリを検索する:YES\n"
                                      "TextEncoding:AUTO\n")),
          "写出 Shift-JIS emuera.config");
    // GameBase.csv（Shift-JIS）
    check(writeSjis(csvDir + QStringLiteral("/GameBase.csv"),
                    QString::fromUtf8("コード,7153\n"
                                      "バージョン,1\n"
                                      "タイトル,日本語のゲーム\n"
                                      "作者,テスト\n")),
          "写出 Shift-JIS GameBase.csv");
    // 常量名表（Shift-JIS）：名前 -> 行号
    check(writeSjis(csvDir + QStringLiteral("/FLAG.csv"),
                    QString::fromUtf8(";フラグ定義\n"
                                      "時間停止,0\n"
                                      "現在位置,0\n"
                                      "ようこそ,0\n")),
          "写出 Shift-JIS FLAG.csv");
    check(writeSjis(csvDir + QStringLiteral("/VariableSize.csv"),
                    QString::fromUtf8("FLAG,10000\n")),
          "写出 Shift-JIS VariableSize.csv");
    // ERB（Shift-JIS）：日文标签 + 日文变量 + 日文常量名下标
    check(writeSjis(erbDir + QStringLiteral("/MAIN.ERB"),
                    QString::fromUtf8("@SYSTEM_TITLE\n"
                                      "#DIM 個数\n"
                                      "#DIMS 挨拶\n"
                                      "個数 = 3\n"
                                      "挨拶 = \"こんにちは\"\n"
                                      "FLAG:現在位置 = 個数\n"
                                      "PRINTFORML %挨拶% 世界\n"
                                      "RETURN\n")),
          "写出 Shift-JIS MAIN.ERB");

    qDebug() << "\n2) 装载（Sync）";
    EraEngine engine;
    engine.setGameDirectory(gameDir);

    check(engine.getParseTable()->scriptNames().size() > 0, "脚本已装载");
    check(engine.getParseTable()->parseWarningCount() == 0,
          QString("告警 0（得到 %1）%2")
              .arg(engine.getParseTable()->parseWarningCount())
              .arg(engine.getParseTable()->parseWarningCount() > 0
                       ? engine.getParseTable()->parseWarnings().first() : QString()));
    check(engine.erbDir().endsWith(QLatin1String("ERB")), "ERB 目录解析正确");
    check(engine.csvDir().endsWith(QLatin1String("CSV")), "CSV 目录解析正确");
    // 语言编码（LangManager / Config.Encode）：日文游戏 = Shift-JIS。
    // 配置里没写 内部で使用する東アジア言語，故取 C# 默认值；它**不**受
    // 「引擎内部统一 UTF-8」影响（UTF-8 只是内部表示，不参与字节语义）。
    check(engine.getExpressionEvaluator()->languageEncoding() == TextEncoding::ShiftJis,
          QString("语言编码 = SHIFT-JIS（得到 %1）")
              .arg(QString::fromLatin1(TextCodecUtil::name(
                  engine.getExpressionEvaluator()->languageEncoding()))));

    qDebug() << "\n3) 日文内容无乱码";
    check(engine.getConfig(QString::fromUtf8("ウィンドウ幅")) == QStringLiteral("1400"),
          QString("SJIS 配置项读入正确（ウィンドウ幅=%1）")
              .arg(engine.getConfig(QString::fromUtf8("ウィンドウ幅"))));
    check(engine.searchSubdirectory(), "サブディレクトリを検索する=YES -> true");
    {
        // 变量表里应能看到日文变量名
        bool hasKosuu = false, hasAisatsu = false;
        for (const VariableDecl& d : engine.getParseTable()->variableTable().declarations()) {
            if (d.name == QString::fromUtf8("個数")) hasKosuu = true;
            if (d.name == QString::fromUtf8("挨拶") && d.type == OperandType::Str) hasAisatsu = true;
        }
        check(hasKosuu, "#DIM 個数 解析成功（日文变量名）");
        check(hasAisatsu, "#DIMS 挨拶 解析成功且为字符串型");
    }
    {
        // @SYSTEM_TITLE 标签（日文游戏里常有日文函数名，此处验英文标签 + SJIS 文本）
        // 脚本名 = **相对游戏目录的路径（含扩展名）**，对齐 C# Config.GetFiles 的
        // KeyValuePair<相対パス, 完全パス>；不再是 basename（否则同名 .ERB 会互相覆盖）。
        QString mainName;
        for (const QString& n : engine.getParseTable()->scriptNames()) {
            if (n.endsWith(QLatin1String("MAIN.ERB"))) { mainName = n; break; }
        }
        check(!mainName.isEmpty(),
              QStringLiteral("脚本名是相对路径且含扩展名（实得 %1）").arg(mainName));
        const ScriptData* sd = engine.getParseTable()->script(mainName);
        bool found = false;
        if (sd) {
            for (const LogicalLine& l : sd->lines) {
                if (l.kind == LineKind::FunctionLabel && l.labelName == QStringLiteral("SYSTEM_TITLE")) {
                    found = true;
                }
            }
        }
        check(found, "@SYSTEM_TITLE 标签存在");
    }
    check(engine.constantTable().indexOf(QStringLiteral("FLAG.csv"),
                                            QString::fromUtf8("現在位置")) == 1,
          "SJIS CSV 常量名 現在位置 -> 1");

    qDebug() << "\n4) 写回编码";
    {
        const QString utf8Path = tmp.filePath(QStringLiteral("out_utf8.config"));
        TextCodecUtil::writeFile(utf8Path,
                                 QString::fromUtf8("タイトル:日本語と中文混在\n"),
                                 TextEncoding::Utf8Bom);
        TextEncoding det = TextEncoding::Auto;
        const QString back = TextCodecUtil::readFile(utf8Path, TextEncoding::Auto, &det);
        check(det == TextEncoding::Utf8Bom && back == QString::fromUtf8("タイトル:日本語と中文混在\n"),
              "UTF-8+BOM 完整保真（中日文都不丢）");

        // 注意：JIS X 0208 收录了大量汉字（中文/混在 都能表示），
        // 真正不可表示的是简体专用字（标/题/你…）与 emoji。
        const QString sjisOk = QString::fromUtf8("タイトル:日本語と中文混在\n");
        const QString sjisPath = tmp.filePath(QStringLiteral("out_sjis.config"));
        check(TextCodecUtil::writeFile(sjisPath, sjisOk, TextEncoding::ShiftJis),
              "SJIS 可完整表示 -> 写入成功");
        const QString back2 = TextCodecUtil::readFile(sjisPath, TextEncoding::Auto, &det);
        check(det == TextEncoding::ShiftJis, "SJIS 写回被正确嗅探");
        check(back2 == sjisOk, QString("SJIS 写回往返一致（得到 %1）").arg(back2.trimmed()));

        // 不可表示 => 拒绝写入（而不是写出被悄悄改坏的文件）
        const QString sjisBad = QString::fromUtf8("タイトル:日本語と标题\n");
        const QString badPath = tmp.filePath(QStringLiteral("out_sjis_bad.config"));
        check(!TextCodecUtil::writeFile(badPath, sjisBad, TextEncoding::ShiftJis),
              "含简体专用字 -> writeFile 拒绝写入");
        check(!QFile::exists(badPath), "拒绝时不留半成品文件");

        // encode 仍可拿到「尽力而为」的字节（替换字节由 ICU 决定），但 ok=false
        bool encOk = true;
        const QByteArray replaced = TextCodecUtil::encode(QString::fromUtf8("A标题B"),
                                                          TextEncoding::ShiftJis, &encOk);
        check(!encOk && !replaced.isEmpty() && replaced.startsWith('A') && replaced.endsWith('B'),
              QString("不可表示 -> ok=false 且给出替换字节（得到 %1）")
                  .arg(QString::fromLatin1(replaced.toHex())));
    }

    qDebug() << "\n5) GBK（简中）游戏目录：靠 ROM 探测决定回退编码";
    if (!TextCodecUtil::hasCodec(QStringLiteral("GB18030"))) {
        qDebug().noquote() << "   [skip] 本机 Qt 未编入 ICU（无 GB18030 转换器）";
    } else {
        QTemporaryDir tmp2;
        const QString g = tmp2.filePath(QStringLiteral("gbkGame"));
        const QString gCsv = g + QStringLiteral("/CSV");
        const QString gErb = g + QStringLiteral("/ERB");
        QDir().mkpath(gCsv);
        QDir().mkpath(gErb);
        // 注意：这里**故意不写** 内部で使用する東アジア言語 —— 让 ROM 探测自己判断
        TextCodecUtil::writeFile(g + QStringLiteral("/emuera.config"),
                                 QString::fromUtf8("; 中文游戏的配置（键用 ASCII，值用中文）\n"
                                                   "WindowWidth:1024\n"
                                                   "追加信息:中文游戏的标题\n"),
                                 TextEncoding::Gbk);
        TextCodecUtil::writeFile(gCsv + QStringLiteral("/GameBase.csv"),
                                 QString::fromUtf8("コード,1\nタイトル,中文游戏\n"), TextEncoding::Gbk);
        for (int i = 0; i < 6; ++i) {
            TextCodecUtil::writeFile(QStringLiteral("%1/ERB/S%2.ERB").arg(g).arg(i),
                                     QString::fromUtf8("@函数%1\nPRINTFORML 你好，欢迎来到这个世界。请开始冒险吧。\n")
                                         .arg(i),
                                     TextEncoding::Gbk);
        }
        TextCodecUtil::writeFile(gErb + QStringLiteral("/MAIN.ERB"),
                                 QString::fromUtf8("@SYSTEM_TITLE\n"
                                                   "#DIM 数量\n"
                                                   "#DIMS 问候\n"
                                                   "数量 = 3\n"
                                                   "问候 = \"你好，世界\"\n"
                                                   "PRINTFORML %问候%\n"
                                                   "RETURN\n"),
                                 TextEncoding::Gbk);

        EraEngine gbkEngine;
        gbkEngine.setGameDirectory(g);

        check(gbkEngine.probedEncodingName() == QStringLiteral("GB18030")
                  || !gbkEngine.probedEncoding().ran,
              QString("ROM 探测结论（落在 GB18030 或未探测）: %1")
                  .arg(gbkEngine.probedEncodingName()));
        check(gbkEngine.getParseTable()->parseWarningCount() == 0,
              QString("告警 0（得到 %1）%2")
                  .arg(gbkEngine.getParseTable()->parseWarningCount())
                  .arg(gbkEngine.getParseTable()->parseWarningCount() > 0
                           ? gbkEngine.getParseTable()->parseWarnings().first() : QString()));
        bool hasShuliang = false, hasWenhou = false;
        for (const VariableDecl& d : gbkEngine.getParseTable()->variableTable().declarations()) {
            if (d.name == QString::fromUtf8("数量")) hasShuliang = true;
            if (d.name == QString::fromUtf8("问候") && d.type == OperandType::Str) hasWenhou = true;
        }
        check(hasShuliang, "#DIM 数量 解析成功（GBK 中文变量名）");
        check(hasWenhou, "#DIMS 问候 解析成功且为字符串型");
        // 这个游戏的配置**没有**声明 内部で使用する東アジア言語，所以语言编码取
        // C# 默认值 SHIFT-JIS —— 探测结论（GB18030）**不得**泄漏到运行期语义：
        // 探测/嗅探只负责把文件读进来（内部统一 UTF-8）。
        check(gbkEngine.getExpressionEvaluator()->languageEncoding() == TextEncoding::ShiftJis,
              QString("探测不影响语言编码（仍为 SHIFT-JIS，得到 %1）")
                  .arg(QString::fromLatin1(TextCodecUtil::name(
                      gbkEngine.getExpressionEvaluator()->languageEncoding()))));
    }

    qDebug() << "\n6) 内部で使用する東アジア言語 显式声明 -> 语言编码";
    if (!TextCodecUtil::hasCodec(QStringLiteral("GB18030"))) {
        qDebug().noquote() << "   [skip] 本机 Qt 未编入 ICU（无 GB18030 转换器）";
    } else {
        QTemporaryDir tmp3;
        const QString g = tmp3.filePath(QStringLiteral("langGame"));
        QDir().mkpath(g + QStringLiteral("/CSV"));
        QDir().mkpath(g + QStringLiteral("/ERB"));
        // 配置用 UTF-8+BOM：ROM 探测**永远不会**得出 GB18030（探测只接受东亚代码页的
        // 结论，UTF-8 被排除），所以 GB18030 只可能来自这条配置项本身。
        TextCodecUtil::writeFile(g + QStringLiteral("/emuera.config"),
                                 QString::fromUtf8("内部で使用する東アジア言語:CHINESE_HANS\n"),
                                 TextEncoding::Utf8Bom);
        TextCodecUtil::writeFile(g + QStringLiteral("/CSV/GameBase.csv"),
                                 QString::fromUtf8("タイトル,t\n"), TextEncoding::Utf8Bom);
        TextCodecUtil::writeFile(g + QStringLiteral("/ERB/MAIN.ERB"),
                                 QString::fromUtf8("@SYSTEM_TITLE\nRETURN\n"), TextEncoding::Utf8Bom);

        EraEngine langEngine;
        langEngine.setGameDirectory(g);
        check(langEngine.getExpressionEvaluator()->languageEncoding() == TextEncoding::Gbk,
              QString("CHINESE_HANS -> 语言编码 GB18030（得到 %1）")
                  .arg(QString::fromLatin1(TextCodecUtil::name(
                      langEngine.getExpressionEvaluator()->languageEncoding()))));
    }

    qDebug() << "\n=============================";
    if (g_failures == 0) {
        qDebug() << "[SUCCESS] sjis game tests passed";
        return 0;
    }
    qDebug() << "[FAILURE]" << g_failures << "check(s) failed";
    return 1;
}
} // namespace

// ===========================================================================
// 原 test_encoding_probe.cpp
// ===========================================================================
namespace encoding_probe {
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
// test_encoding_probe.cpp
//
// 验证两件事：
//   1. 「ROM（游戏）编码探测」：EncodingProbe::probe / voteForSample
//      —— 中文 GBK 与日文 CP932 字节范围重叠时的评分消解、纯 ASCII 不投票、
//         采样上限、置信度;
//   2. 「显式设置」的落盘：ConfigLoader::setConfigValueInFile
//      —— 只改/追加一个键，保留注释与其它行。
// ---------------------------------------------------------------------------



static int g_failures = 0;

static void check(bool cond, const QString& what) {
    if (cond) qDebug().noquote() << "  [ok ]" << what;
    else { qDebug().noquote() << "  [FAIL]" << what; ++g_failures; }
}

static QString encName(TextEncoding e) { return QString::fromLatin1(TextCodecUtil::name(e)); }

static void writeEnc(const QString& path, const QString& text, TextEncoding enc) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    TextCodecUtil::writeFile(path, text, enc);
}

int run_encoding_probe(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);

    qDebug() << "Encoding probe (ROM) test";
    qDebug() << "=========================";

    const QString ja = QString::fromUtf8("勇者よ、魔王を倒しに行くのじゃ。"
                                         "今日は天気がとても良いですね。");
    const QString zh = QString::fromUtf8("你好，欢迎来到这个世界。"
                                         "请选择你的角色并开始冒险吧。");

    qDebug() << "\n1) 单样本判定（严格解码 + 固定优先级，无评分）";
    {
        const QByteArray sjis = TextCodecUtil::encode(ja, TextEncoding::ShiftJis);
        check(EncodingProbe::classify(sjis) == TextEncoding::ShiftJis,
              QString("日文 SJIS 样本 -> SHIFT-JIS（得到 %1）")
                  .arg(encName(EncodingProbe::classify(sjis))));

        const QByteArray utf8 = zh.toUtf8();
        check(EncodingProbe::classify(utf8) == TextEncoding::Utf8, "UTF-8 样本 -> UTF-8");
        QByteArray bom("\xEF\xBB\xBF", 3);
        bom += utf8;
        check(EncodingProbe::classify(bom) == TextEncoding::Utf8Bom,
              "UTF-8 BOM 样本 -> UTF-8-BOM");
        check(EncodingProbe::classify(QByteArray("plain ascii only")) == TextEncoding::Utf8,
              "纯 ASCII 样本 -> UTF-8（调用方按 hasNonAscii 跳过）");
        check(!EncodingProbe::hasNonAscii(QByteArray("ascii")), "hasNonAscii(ascii) == false");
        check(EncodingProbe::hasNonAscii(sjis), "hasNonAscii(SJIS) == true");
    }

    qDebug() << "\n2) 目录探测：Shift-JIS 游戏";
    {
        QTemporaryDir tmp;
        const QString dir = tmp.filePath(QStringLiteral("sjisGame"));
        for (int i = 0; i < 6; ++i) {
            writeEnc(QStringLiteral("%1/ERB/SCRIPT%2.ERB").arg(dir).arg(i),
                     QStringLiteral("@FUNC%1\nPRINTFORML %2\n").arg(i).arg(ja), TextEncoding::ShiftJis);
        }
        writeEnc(dir + QStringLiteral("/CSV/GameBase.csv"),
                 QStringLiteral("タイトル,日本語のゲーム\n"), TextEncoding::ShiftJis);
        writeEnc(dir + QStringLiteral("/ERB/ASCII.ERB"), QStringLiteral("A = 1\n"), TextEncoding::Utf8);

        const EncodingProbeResult r = EncodingProbe::probe({dir}, EncodingProbe::defaultSuffixes(),
                                                           true);
        qDebug().noquote() << r.summary().split(QLatin1Char('\n')).join(QStringLiteral("\n   "));
        check(r.dominant == TextEncoding::ShiftJis,
              QString("主导编码 = SHIFT-JIS（得到 %1）").arg(r.dominantName()));
        check(r.filesInformative == 7, QString("含非 ASCII 文件 7 个（得到 %1）").arg(r.filesInformative));
        check(r.filesScanned == 8, QString("扫描 8 个文件（含纯 ASCII，得到 %1）").arg(r.filesScanned));
        check(!r.counts.isEmpty() && r.counts.first().files == 7, "得票数 = 7 文件");
    }

    qDebug() << "\n3) 目录探测：UTF-8 汉化版 + 采样上限";
    {
        QTemporaryDir tmp;
        const QString dir = tmp.filePath(QStringLiteral("utf8Game"));
        for (int i = 0; i < 12; ++i) {
            writeEnc(QStringLiteral("%1/ERB/S%2.ERB").arg(dir).arg(i),
                     QStringLiteral("@F%1\n%2\n").arg(i).arg(zh), TextEncoding::Utf8Bom);
        }
        const EncodingProbeResult all = EncodingProbe::probe({dir}, EncodingProbe::defaultSuffixes(),
                                                            true, 100);
        check(all.dominant == TextEncoding::Utf8Bom, "主导编码 = UTF-8-BOM");
        const EncodingProbeResult capped = EncodingProbe::probe({dir}, EncodingProbe::defaultSuffixes(),
                                                                true, 5);
        check(capped.filesScanned == 5,
              QString("采样上限生效（得到 %1）").arg(capped.filesScanned));
        check(capped.dominant == TextEncoding::Utf8Bom, "截断后结论仍正确");
    }

    qDebug() << "\n4) 目录探测：中文游戏（GBK）";
    if (TextCodecUtil::hasCodec(QStringLiteral("GB18030"))) {
        QTemporaryDir tmp;
        const QString dir = tmp.filePath(QStringLiteral("gbkGame"));
        for (int i = 0; i < 5; ++i) {
            writeEnc(QStringLiteral("%1/ERB/S%2.ERB").arg(dir).arg(i),
                     QStringLiteral("@F%1\n%2\n").arg(i).arg(zh), TextEncoding::Gbk);
        }
        const EncodingProbeResult r = EncodingProbe::probe({dir}, EncodingProbe::defaultSuffixes(),
                                                           true);
        qDebug().noquote() << r.summary().split(QLatin1Char('\n')).join(QStringLiteral("\n   "));
        // 注意：GBK 字节在 CP932 下往往**也能**解码（0xA1-0xDF 是半角片假名），
        // 所以固定优先级会让这类样本判成 SHIFT-JIS —— 这是已知的固有歧义，
        // 靠 `内部で使用する東アジア言語`/`TextEncoding` 显式声明解决（与 C# 一致）。
        check(r.dominant == TextEncoding::ShiftJis || r.dominant == TextEncoding::Gbk,
              QString("中文样本判为 SHIFT-JIS 或 GB18030（得到 %1）").arg(r.dominantName()));
    } else {
        qDebug().noquote() << "   [skip] 无 ICU";
    }

    qDebug() << "\n5) 声明的回退编码参与嗅探";
    if (TextCodecUtil::hasCodec(QStringLiteral("GB18030"))) {
        const QByteArray gbk = TextCodecUtil::encode(zh, TextEncoding::Gbk);
        TextCodecUtil::setFallbackEncoding(TextEncoding::Gbk);
        TextEncoding det = TextEncoding::Auto;
        (void)TextCodecUtil::decode(gbk, TextEncoding::Auto, &det);
        check(det == TextEncoding::Gbk, QString("回退=GB18030 时 GBK 样本判为 GB18030（得到 %1）")
                                            .arg(encName(det)));
        TextCodecUtil::setFallbackEncoding(TextEncoding::Latin1);
        (void)TextCodecUtil::decode(gbk, TextEncoding::Auto, &det);
        // ICU 的 Shift-JIS 校验比「字节范围」严格：这段 GBK 字节通不过，
        // 因此没有声明语言时会落到 LATIN1（而不是被静默当成 CP932 乱码）
        check(det == TextEncoding::Latin1,
              QString("回退复位后 GBK 样本落到 LATIN1（得到 %1）").arg(encName(det)));
    } else {
        qDebug().noquote() << "   [skip] 无 ICU";
    }

    qDebug() << "\n6) 显式设置落盘：只改一个键，保留其它行";
    {
        QTemporaryDir tmp;
        const QString path = tmp.filePath(QStringLiteral("CSV/_fixed.config"));
        writeEnc(path,
                 QString::fromUtf8("; 自分のメモ\n"
                                   "ウィンドウ幅:1600\n"
                                   "TextEncoding:AUTO\n"
                                   "表示する最低警告レベル:1\n"),
                 TextEncoding::ShiftJis);

        ConfigLoader loader;
        loader.loadConfigFile(path, 2);
        check(loader.getConfig(QStringLiteral("TextEncoding")) == QStringLiteral("AUTO"),
              "原始值 AUT0 读出");

        check(loader.setConfigValueInFile(path, QStringLiteral("TextEncoding"),
                                          QStringLiteral("SHIFT-JIS")),
              "写入 TextEncoding");
        TextEncoding det = TextEncoding::Auto;
        const QString after = TextCodecUtil::readFile(path, TextEncoding::Auto, &det);
        qDebug().noquote() << "   [info] 写入后编码:" << encName(det);
        check(after.contains(QString::fromUtf8("; 自分のメモ")), "注释保留");
        check(after.contains(QString::fromUtf8("ウィンドウ幅:1600")), "其它键保留");
        check(after.contains(QStringLiteral("TextEncoding:SHIFT-JIS")), "目标键被更新");
        check(!after.contains(QStringLiteral("TextEncoding:AUTO")), "旧值不再存在");

        // 追加一个不存在的键
        check(loader.setConfigValueInFile(path, QStringLiteral("MyKey"), QStringLiteral("v")),
              "追加新键");
        const QString after2 = TextCodecUtil::readFile(path);
        check(after2.contains(QStringLiteral("MyKey:v")), "新键已追加");
        ConfigLoader l2;
        l2.loadConfigFile(path, 2);
        check(l2.getConfig(QStringLiteral("MyKey")) == QStringLiteral("v"), "重读包含新键");
        check(l2.getConfig(QString::fromUtf8("ウィンドウ幅")) == QStringLiteral("1600"),
              "重读其它键仍正确");
    }

    qDebug() << "\n7) 转换器缺失的防护（Qt 无效 decoder/encoder 会静默返回空）";
    {
        // 内置/标准编码永远可用
        check(TextCodecUtil::canDecode(TextEncoding::ShiftJis)
                  == TextCodecUtil::canEncode(TextEncoding::ShiftJis),
              "SHIFT-JIS 读/写能力一致（都来自 Qt/ICU）");
        check(TextCodecUtil::canDecode(TextEncoding::Utf8)
                  && TextCodecUtil::canEncode(TextEncoding::Utf8), "UTF-8 读写都可用");
        check(TextCodecUtil::canDecode(TextEncoding::System), "System(Locale) 可用");
        check(!TextCodecUtil::canDecode(TextEncoding::Auto), "AUTO 不是一种具体编码");

        // ICU 可用性一致：hasCodec 与 canDecode/canEncode 应一致
        const bool icu = TextCodecUtil::hasCodec(QStringLiteral("GB18030"));
        check(TextCodecUtil::canDecode(TextEncoding::Gbk) == icu
                  && TextCodecUtil::canEncode(TextEncoding::Gbk) == icu,
              QString("GB18030 能力与 hasCodec 一致（ICU=%1）").arg(icu ? 1 : 0));

        // encode 用 ok 报告「字节流能否忠实表示原文本」
        bool ok = true;
        if (TextCodecUtil::canEncode(TextEncoding::Big5)) {
            // 繁体可表示 -> ok；简体专用字不可表示 -> ok=false（但仍给出尽力而为的字节）
            QStringEncoder probe{QStringLiteral("Big5")};
            const QByteArray trad = probe(QString::fromUtf8("測試"));
            check(!probe.hasError() || probe.finalize().error
                      == QStringConverter::FinalizeResultError::NoError,
                  "Big5 编码器可用（繁体测试）");
            const QByteArray enc1 = TextCodecUtil::encode(QString::fromUtf8("測試"),
                                                          TextEncoding::Big5, &ok);
            check(ok && !enc1.isEmpty() && enc1 == trad, "Big5 可表示时 ok=true");
            ok = true;
            const QByteArray enc2 = TextCodecUtil::encode(QString::fromUtf8("测试"),
                                                          TextEncoding::Big5, &ok);
            check(!ok, "Big5 无法表示简体字时 ok=false");
            Q_UNUSED(enc2);
        } else {
            const QByteArray enc = TextCodecUtil::encode(QString::fromUtf8("測試"),
                                                         TextEncoding::Big5, &ok);
            check(!ok && !enc.isEmpty(), "Big5 不可用时 ok=false 且退化为 UTF-8（不丢内容）");
        }

        // writeFile 在目标编码不可用时必须拒绝，而不是写出与声明不符的文件
        QTemporaryDir tmp;
        const QString p = tmp.filePath(QStringLiteral("out.bin"));
        if (TextCodecUtil::canEncode(TextEncoding::EucKr)) {
            check(TextCodecUtil::writeFile(p, QString::fromUtf8("테스트"), TextEncoding::EucKr),
                  "EUC-KR 可用时正常写入");
        } else {
            check(!TextCodecUtil::writeFile(p, QString::fromUtf8("테스트"), TextEncoding::EucKr),
                  "目标编码不可用时 writeFile 拒绝写入");
            check(!QFile::exists(p), "拒绝时不留半成品文件");
        }
        // 无法表示 -> 也拒绝（不写出被悄悄改坏的文件）
        if (TextCodecUtil::canEncode(TextEncoding::Big5)) {
            check(!TextCodecUtil::writeFile(p, QString::fromUtf8("测试简体"), TextEncoding::Big5),
                  "目标编码无法表示文本时 writeFile 拒绝写入");
        } else {
            qDebug().noquote() << "   [skip] 无 Big5 转换器";
        }
    }

    qDebug() << "\n=========================";
    if (g_failures == 0) {
        qDebug() << "[SUCCESS] encoding probe tests passed";
        return 0;
    }
    qDebug() << "[FAILURE]" << g_failures << "check(s) failed";
    return 1;
}
} // namespace

// ===========================================================================
// 原 test_file_case.cpp
// ===========================================================================
namespace file_case {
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

int run_file_case(int argc, char* argv[]) {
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
} // namespace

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
    failures += suite_encoding::text_encoding::run_text_encoding(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_encoding::sjis_game::run_sjis_game(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_encoding::encoding_probe::run_encoding_probe(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_encoding::file_case::run_file_case(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    return failures == 0 ? 0 : 1;
}
