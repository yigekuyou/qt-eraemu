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
// test_erb_preprocessor.cpp
//
// 验证 ERB 行读入与预处理（对齐 C# Sub/EraStreamReader.ReadEnabledLine
// + GameProc/ErbLoader.PPState）：
//   1. '{' ... '}' 行连接（逻辑行取 '{' 所在物理行号，被吞并行留空）
//   2. [SKIPSTART]/[SKIPEND] 区域禁用
//   3. [IF]/[ELSEIF]/[ELSE]/[ENDIF] 宏开关（宏来自 .ERH 的 #DEFINE）
//   4. [IF_DEBUG]/[IF_NDEBUG]
//   5. _Rename.csv 替换（[[X]] -> 值）
//   6. 告警：'{' 未闭合 / [ENDIF] 不对应 / 括号后有多余内容
// ---------------------------------------------------------------------------

#include <QCoreApplication>
#include <QDebug>
#include <QSet>

#include "erb_preprocessor.h"

static int g_failures = 0;

static void check(bool cond, const QString& what) {
    if (cond) qDebug().noquote() << "  [ok ]" << what;
    else { qDebug().noquote() << "  [FAIL]" << what; ++g_failures; }
}

// 把处理结果拼成 "行号:文本" 便于断言
static QStringList dump(const QList<ErbSourceLine>& lines) {
    QStringList out;
    for (const ErbSourceLine& l : lines) {
        out << QStringLiteral("%1:%2").arg(l.physicalLine).arg(l.text);
    }
    return out;
}

int main(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);

    qDebug() << "ErbPreprocessor test";
    qDebug() << "====================";

    qDebug() << "\n1) '{' ... '}' 行连接";
    {
        ErbPreprocessor pp;
        QStringList warns;
        const QString src =
            "@F(ARG)\n"
            "{\n"
            "#DIM A, 1, 2\n"
            "}\n"
            "#DIM B\n"
            "A = 1\n";
        const QList<ErbSourceLine> out = pp.process(src, &warns, "t.ERB").materialize();
        check(out.size() == 6, QString("物理行数 == 6（得到 %1）").arg(out.size()));
        check(out.size() > 1 && out[1].text == QStringLiteral("#DIM A, 1, 2"),
              QString("{ 行合并为 #DIM A, 1, 2（得到 %1）")
                  .arg(out.size() > 1 ? out[1].text : QString()));
        check(out.size() > 2 && out[2].text.isEmpty(), "被吞并行（#DIM A,1,2）为空");
        check(out.size() > 3 && out[3].text.isEmpty(), "'} ' 行本身为空");
        check(out.size() > 4 && out[4].text == QStringLiteral("#DIM B"), "合并结束后行号继续对齐");
        check(warns.isEmpty(), QString("无告警（得到 %1 条）").arg(warns.size()));
        check(dump(out).value(1).startsWith(QStringLiteral("2:")), "合并行取 '{' 所在的物理行号 2");
    }

    qDebug() << "\n1b) CRLF 续行不把 '\\r' 带进逻辑行";
    {
        ErbPreprocessor pp;
        QStringList warns;
        const QString src = "@F(ARG)\r\n{\r\n    PRINTFORML %ARG%\r\n}\r\n";
        const QList<ErbSourceLine> out = pp.process(src, &warns, "t.ERB").materialize();
        const QString joined = out.value(1).text;
        check(!joined.contains(QLatin1Char('\r')),
              QString("续行不含 CR（得到 %1）").arg(joined.toHtmlEscaped()));
        check(joined.contains(QStringLiteral("PRINTFORML %ARG%")),
              "续行正文保留（缩进是否保留由 FORM 语义决定）");
        check(warns.isEmpty(), "CRLF 续行无告警");
    }

    qDebug() << "\n2) [SKIPSTART] / [SKIPEND]";
    {
        ErbPreprocessor pp;
        QStringList warns;
        const QString src =
            "A = 1\n"
            "[SKIPSTART]\n"
            "CASE\n"
            "BROKEN EXPRESSION ###\n"
            "[SKIPEND]\n"
            "B = 2\n";
        const QList<ErbSourceLine> out = pp.process(src, &warns, "t.ERB").materialize();
        check(out.size() == 6, "行数保持（6）");
        check(out[0].text == QStringLiteral("A = 1"), "SKIPSTART 之前正常");
        check(out[2].text.isEmpty(), "SKIPSTART 区域内容被禁用");
        check(out[3].text.isEmpty(), "SKIPSTART 区域内容被禁用(2)");
        check(out[5].text == QStringLiteral("B = 2"), "SKIPEND 之后恢复");
    }

    qDebug() << "\n3) [IF 宏] / [ELSE] / [ENDIF]";
    {
        const QString src =
            "[IF DEBUG]\n"
            "PRINTDEBUG\n"
            "[ELSE]\n"
            "PRINTNORMAL\n"
            "[ENDIF]\n";
        {
            ErbPreprocessor pp;   // DEBUG 未定义
            QStringList warns;
            const QList<ErbSourceLine> out = pp.process(src, &warns, "t.ERB").materialize();
            check(out[1].text.isEmpty(), "未定义宏 -> 第一分支禁用");
            check(out[3].text == QStringLiteral("PRINTNORMAL"), "某分支启用");
        }
        {
            ErbPreprocessor pp;
            QStringList warns;
            pp.setMacros(QSet<QString>{QStringLiteral("DEBUG")});
            const QList<ErbSourceLine> out = pp.process(src, &warns, "t.ERB").materialize();
            check(out[1].text == QStringLiteral("PRINTDEBUG"), "定义了宏 -> 第一分支启用");
            check(out[3].text.isEmpty(), "ELSE 分支禁用");
        }
    }

    qDebug() << "\n4) [IF_DEBUG]";
    {
        const QString src = "[IF_DEBUG]\nA = 1\n[ELSE]\nB = 2\n[ENDIF]\n";
        ErbPreprocessor on;
        on.setDebugMode(true);
        QStringList w1;
        const QList<ErbSourceLine> r1 = on.process(src, &w1, "t.ERB").materialize();
        check(r1[1].text == QStringLiteral("A = 1"), "调试模式 -> IF_DEBUG 分支启用");

        ErbPreprocessor off;
        QStringList w2;
        const QList<ErbSourceLine> r2 = off.process(src, &w2, "t.ERB").materialize();
        check(r2[3].text == QStringLiteral("B = 2"), "非调试模式 -> ELSE 分支启用");
    }

    qDebug() << "\n5) _Rename.csv（[[X]] -> 值）";
    {
        const QString csv =
            ";comment\n"
            "0 , 你\n"
            "4 , 魅魔\n"
            "126 , 紫苑\n"
            "A\\,B , 带逗号\n"
            "noComma\n";
        const ErbPreprocessor::RenameMap map = ErbPreprocessor::parseRenameCsv(csv);
        check(map.value(QStringLiteral("[[你]]")) == QStringLiteral("0"), "[[你]] -> 0");
        check(map.value(QStringLiteral("[[魅魔]]")) == QStringLiteral("4"), "[[魅魔]] -> 4");
        check(map.value(QStringLiteral("[[带逗号]]")) == QStringLiteral("A,B"),
              QString("转义逗号：[[带逗号]] -> A,B（得到 %1）")
                  .arg(map.value(QStringLiteral("[[带逗号]]"))));
        check(!map.contains(QStringLiteral("[[noComma]]")), "无逗号的行被忽略");

        ErbPreprocessor pp;
        pp.setRenameMap(map);
        QStringList warns;
        const QList<ErbSourceLine> out =
            pp.process(QStringLiteral("FLAG:[[魅魔]] = [[你]]\n"), &warns, "t.ERB").materialize();
        check(out.value(0).text == QStringLiteral("FLAG:4 = 0"),
              QString("行内替换（得到 %1）").arg(out.value(0).text));
    }

    qDebug() << "\n6) #DEFINE 收集";
    {
        const QString erh =
            "#DEFINE 時間帯 TIME:2\n"
            "#DIM CONST X = 1\n"
            "#DEFINE GO_OUT_MAX_NO 10\n"
            ";#DEFINE IGNORED 1\n";
        const QSet<QString> macros = ErbPreprocessor::collectDefines(erh);
        check(macros.contains(QStringLiteral("時間帯")), "收集到 時間帯");
        check(macros.contains(QStringLiteral("GO_OUT_MAX_NO")), "收集到 GO_OUT_MAX_NO");
        check(!macros.contains(QStringLiteral("IGNORED")), "注释行不算");
        check(macros.size() == 2, QString("宏数 == 2（得到 %1）").arg(macros.size()));
    }

    qDebug() << "\n7) 告警";
    {
        ErbPreprocessor pp;
        QStringList warns;
        (void)pp.process(QStringLiteral("{\nA = 1\n"), &warns, "t.ERB");
        check(!warns.isEmpty() && warns.first().contains(QStringLiteral("缺少对应的 '}'")),
              "未闭合的 '{' 告警");

        warns.clear();
        (void)pp.process(QStringLiteral("[ENDIF]\n"), &warns, "t.ERB");
        check(!warns.isEmpty(), "[ENDIF] 不对应时告警");

        warns.clear();
        (void)pp.process(QStringLiteral("[SKIPSTART extra]\n"), &warns, "t.ERB");
        check(!warns.isEmpty(), "[SKIPSTART] 多余参数时告警");
    }

    qDebug() << "\n8) 宏自引用膨胀防护（fuel）";
    {
        // 头文件 `#DEFINE A A A`：每轮翻倍 —— 仅限 32 轮的旧实现会让装载期卡死
        // （实测 15s 不返回）。现在按体积上限截断：process 必须**返回**、给出告警、
        // 且该行按原文保留。
        ErbPreprocessor pp;
        ErbPreprocessor::MacroTable t;
        ErbPreprocessor::MacroDef def;
        def.body = QStringLiteral("A A");       // 替换体含宏名自身
        t.insert(QStringLiteral("A"), def);
        pp.setMacroTable(t);

        QStringList warns;
        const QList<ErbSourceLine> out = pp.process(QStringLiteral("PRINTL A\n"), &warns, "t.ERB").materialize();
        check(out.size() == 1, "自引用宏：process 正常返回（未卡死）");
        if (out.size() == 1) {
            check(out.first().text == QStringLiteral("PRINTL A"),
                  "超限后本行按原文保留（不产出膨胀文本）");
        }
        bool warned = false;
        for (const QString& w : warns) {
            if (w.contains(QStringLiteral("自我引用")) || w.contains(QStringLiteral("宏展开超过"))) {
                warned = true;
                break;
            }
        }
        check(warned, "宏展开触顶时给出告警（对齐 C# 疑似自我引用/循环引用宏）");
    }

    qDebug() << "\n9) #DEFINE 替换体不得吞掉行尾 ';' 注释";
    {
        // 回归：_SYSTEM_RPG.ERH 的宏体后带 `;注释`，收集时若不剥离，展开到
        // 语句中间会把本行剩余部分整段注释掉 —— 报「未识别的指令」且赋值被丢弃。
        const QString erh =
            "#DEFINE DG_フィルタ1\t\t 0250\t;フィルタ\n"
            "#DEFINE DEFRPG_EVENT_DB\t\tTRPG_FLAG_EVENT:(FLAG:RPG_進行中イベント)\t\t;イベント\n"
            "#DEFINE DEFRPG_CHARA_ALL_NUM (7000 + 100)\t;総キャラ数\n"
            "#DEFINE QUOTED \"a;b\"\t;字符串里的分号要保留\n";
        const ErbPreprocessor::MacroTable t = ErbPreprocessor::collectMacroTable(erh);

        check(t.value(QStringLiteral("DG_フィルタ1")).body == QStringLiteral("0250"),
              QString("对象宏体剥掉注释（得到 '%1'）")
                  .arg(t.value(QStringLiteral("DG_フィルタ1")).body));
        check(t.value(QStringLiteral("DEFRPG_EVENT_DB")).body
                  == QStringLiteral("TRPG_FLAG_EVENT:(FLAG:RPG_進行中イベント)"),
              QString("含下标/括号的宏体剥掉注释（得到 '%1'）")
                  .arg(t.value(QStringLiteral("DEFRPG_EVENT_DB")).body));
        check(t.value(QStringLiteral("DEFRPG_CHARA_ALL_NUM")).body
                  == QStringLiteral("(7000 + 100)"),
              QString("括号表达式宏体不被截断（得到 '%1'）")
                  .arg(t.value(QStringLiteral("DEFRPG_CHARA_ALL_NUM")).body));
        check(t.value(QStringLiteral("QUOTED")).body == QStringLiteral("\"a;b\""),
              QString("字符串字面量内的 ';' 保留（得到 '%1'）")
                  .arg(t.value(QStringLiteral("QUOTED")).body));

        // 端到端：`DEFRPG_EVENT_DB:0 = 0001` 展开后必须仍是完整赋值语句
        ErbPreprocessor pp;
        pp.setMacroTable(t);
        QStringList warns;
        const QList<ErbSourceLine> out =
            pp.process(QStringLiteral("DEFRPG_EVENT_DB:0 = 0001\n"), &warns, "t.ERB").materialize();
        check(out.value(0).text
                  == QStringLiteral("TRPG_FLAG_EVENT:(FLAG:RPG_進行中イベント):0 = 0001"),
              QString("展开后赋值语句完整（得到 '%1'）").arg(out.value(0).text));

        // 宏体里的 ';' 若属于注释，展开到表达式中同样不得截断后续代码
        QStringList w2;
        const QList<ErbSourceLine> out2 =
            pp.process(QStringLiteral("FOR L_I, 0, DEFRPG_CHARA_ALL_NUM\n"), &w2, "t.ERB").materialize();
        check(out2.value(0).text == QStringLiteral("FOR L_I, 0, (7000 + 100)"),
              QString("表达式位置展开不被截断（得到 '%1'）").arg(out2.value(0).text));
    }

    {
        const QString literal = QString::fromUtf8(R"ERB("<button title='say \"hello\"; &amp; tail'>START</button><br>")ERB");
        const auto macros = ErbPreprocessor::collectMacroTable(
            QStringLiteral("#DEFINE HTML_TEXT ") + literal + QStringLiteral(" ; comment\n"));
        check(macros.value(QStringLiteral("HTML_TEXT")).body == literal,
              "HTML macro escaped quotes do not expose entity semicolons to comments");
    }

    // C8: LexicalAnalyzer.cs:1198-1204 recursively lexes FORM expressions;
    // :1028-1029 expands their macros, but never the literal text segments.
    {
        ErbPreprocessor pp;
        pp.setMacroTable(ErbPreprocessor::collectMacroTable(QStringLiteral(
            "#DEFINE FIX_MACRO 42\n"
            "#DEFINE FIX_ADD(a,b) (a+b)\n"
            "#DEFINE FIX_TEXT \"x,(y)\"\n"
            "#DEFINE FIX_ID(a) a\n"
            "#DEFINE FIX_SELF FIX_SELF FIX_SELF\n")));
        const QList<QPair<QString, QString>> cases = {
            {R"ERB(@"{FIX_MACRO}")ERB", R"ERB(@"{42}")ERB"},
            {R"ERB(@"%FIX_MACRO%")ERB", R"ERB(@"%42%")ERB"},
            {R"ERB(@"{FIX_ADD(1,2)}")ERB", R"ERB(@"{(1+2)}")ERB"},
            {R"ERB(@"{FIX_ADD(FIX_MACRO,1)}")ERB", R"ERB(@"{(42+1)}")ERB"},
            {R"ERB(@"{FIX_ADD(1,{FIX_MACRO})}")ERB", R"ERB(@"{(1+{42})}")ERB"},
            {R"ERB("FIX_MACRO")ERB", R"ERB("FIX_MACRO")ERB"},
            {R"ERB("a{FIX_MACRO}b")ERB", R"ERB("a{FIX_MACRO}b")ERB"},
            {R"ERB(@"FIX_MACRO {FIX_MACRO} FIX_MACRO")ERB", R"ERB(@"FIX_MACRO {42} FIX_MACRO")ERB"},
            {R"ERBX(@"%FIX_TEXT% {FIX_MACRO}")ERBX", R"ERBX(@"%"x,(y)"% {42}")ERBX"},
            {R"ERBX(@"%FIX_ID("x,(y)")% {FIX_MACRO}")ERBX", R"ERBX(@"%"x,(y)"% {42}")ERBX"},
            {R"ERB(@"%FIX_ID(@"{FIX_MACRO}")%")ERB", R"ERB(@"%@"{42}"%")ERB"},
            {R"ERB(\@ FIX_MACRO ? FIX_MACRO {FIX_MACRO} # %FIX_MACRO% \@)ERB",
             R"ERB(\@ 42 ? FIX_MACRO {42} # %42% \@)ERB"},
            {R"ERB(@"\{FIX_MACRO\} \%FIX_MACRO")ERB", R"ERB(@"\{FIX_MACRO\} \%FIX_MACRO")ERB"},
        };
        for (const auto& [source, expected] : cases)
            check(pp.expandMacros(source) == expected, "C8 FORM macro boundaries: " + source);
        ErbPreprocessor::MacroAbort abort = ErbPreprocessor::MacroAbort::None;
        const QString self = QStringLiteral("@\"{FIX_SELF}\"");
        check(pp.expandMacros(self, &abort) == self && abort == ErbPreprocessor::MacroAbort::Count,
              "C8 FORM recursive macro retains per-line expansion fuel");
        auto large = pp.macroTable();
        large.insert("FIX_HUGE", { QString(ErbPreprocessor::kMaxExpandedLineLength + 1, 'x'), {} });
        pp.setMacroTable(large);
        abort = ErbPreprocessor::MacroAbort::None;
        const QString huge = QStringLiteral("@\"{FIX_HUGE}\"");
        check(pp.expandMacros(huge, &abort) == huge && abort == ErbPreprocessor::MacroAbort::Size,
              "C8 FORM macro retains expanded size fuel");
    }

    qDebug() << "\n====================";
    if (g_failures == 0) {
        qDebug() << "[SUCCESS] preprocessor tests passed";
        return 0;
    }
    qDebug() << "[FAILURE]" << g_failures << "check(s) failed";
    return 1;
}
