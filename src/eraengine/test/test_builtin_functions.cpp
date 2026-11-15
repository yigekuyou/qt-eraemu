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
// test_builtin_functions.cpp
//
// 验证 AST 中的「内部命令（内置函数）表达式」实现：
//   1. 内置函数目录（uiltin_functions）完整性 —— 对齐 C# FunctionMethodCreator
//   2. 解析期函数解析：内置 / 用户自定义 / 未定义 三分
//   3. 参数个数 + 逐位类型校验（复刻 FunctionMethod.CheckArgumentType）
//   4. 求值：数学 / 字符串 / 数组 / 位 / 编码相关 / 配置
//   5. EraParseTable 集成：校验告警汇总（markLoadComplete）
// ---------------------------------------------------------------------------

#include <QCoreApplication>
#include <QEventLoop>
#include <QTimer>
#include "eraengine.h"
#include "execution_engine.h"
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTextStream>

#include "ast/function_types.h"
#include "ast/expression_ast.h"
#include "ast/expression_lexer.h"
#include "ast/expression_parser.h"
#include "ast/expression_evaluator.h"
#include "ast/ast_builder.h"
#include "ast/variable_table.h"
#include "constant_table.h"
#include "process_state.h"
#include "era_parse_table.h"
#include "variable_storage.h"
#include "era_binary_data.h"

// ---- 编译期自检 ----
static_assert(findBuiltinFunction("STRLENS") != nullptr);
static_assert(findBuiltinFunction("MAXARRAY") != nullptr);
static_assert(findBuiltinFunction("GCREATE") != nullptr);
static_assert(findBuiltinFunction("NOSUCHFUNCTION") == nullptr);
static_assert(builtinFunctionReturnType("GETTIME") == OperandType::Int);
static_assert(builtinFunctionReturnType("GETTIMES") == OperandType::Str);
// builtinFunctionIndex 已改为运行期 O(1) 哈希索引（不再是 constexpr 线性扫），
// 编译期自检改走 findBuiltinFunction（解析期线性版本，装载期一次性开销）。
static_assert(findBuiltinFunction("STRLENS") != findBuiltinFunction("MAXARRAY"));

static int g_failures = 0;

static void check(bool cond, const QString& what) {
    if (cond) qDebug().noquote() << "  [ok ]" << what;
    else { qDebug().noquote() << "  [FAIL]" << what; ++g_failures; }
}

static QSharedPointer<ExpressionNode> parse(const QString& text, ExpressionParser* outParser = nullptr) {
    static ExpressionLexer lexer;
    static ExpressionParser parser;
    if (outParser) *outParser = parser;
    return parser.parse(lexer.tokenize(text, 1));
}

static QSharedPointer<ExpressionNode> parseWith(ExpressionParser& parser, const QString& text) {
    ExpressionLexer lexer;
    return parser.parse(lexer.tokenize(text, 1));
}

static const BuiltinFunctionSpec& spec(const char* name) {
    const BuiltinFunctionSpec* s = findBuiltinFunction(name);
    Q_ASSERT(s != nullptr);
    return *s;
}

int main(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);

    qDebug() << "Built-in function (internal command) expressions test";
    qDebug() << "====================================================";

    // =====================================================================
    qDebug() << "\n1) 内置函数目录完整性";
    check(kBuiltinFunctionCount >= 160, QString("目录条目 %1 >= 160").arg(kBuiltinFunctionCount));
    {
        bool dup = false;
        for (std::size_t i = 0; i < kBuiltinFunctionCount && !dup; ++i) {
            for (std::size_t j = i + 1; j < kBuiltinFunctionCount; ++j) {
                if (kBuiltinFunctions[i].name == kBuiltinFunctions[j].name) { dup = true; break; }
            }
        }
        check(!dup, "无重名条目");
    }
    {
        bool badRange = false;
        bool badPattern = false;
        for (const auto& s : kBuiltinFunctions) {
            if (s.maxArgs >= 0 && s.maxArgs < s.minArgs) badRange = true;
            for (char c : s.argPattern) {
                if (!(c == 'a' || c == 'i' || c == 's' || c == 'v'
                      || c == 'n' || c == 't' || c == 'A' || c == '1' || c == 'c')) badPattern = true;
            }
        }
        check(!badRange, "参数个数范围合法（min <= max）");
        check(!badPattern, "参数形态模式字符合法");
    }
    // C# methodDic 的代表性条目
    const char* kJsNames[] = {"GETCHARA", "CSVNAME", "CSVCSTR", "FINDCHARA", "VARSIZE",
                              "CHKFONT", "GETTIME", "GETTIMES", "ABS", "SIGN", "RAND",
                              "MIN", "MAX", "LIMIT", "SUMARRAY", "MAXARRAY", "INRANGEARRAY",
                              "GETBIT", "GETNUM", "STRLENS", "STRLENSU", "SUBSTRING",
                              "STRFIND", "STRCOUNT", "TOSTR", "TOINT", "TOHALF", "TOFULL",
                              "REPLACE", "UNICODE", "ENCODETOUNI", "CHARATU", "STRFORM",
                              "STRJOIN", "GETCONFIG", "GETCONFIGS", "MONEYSTR", "BARSTR",
                              "HTML_ESCAPE", "GCREATE", "SPRITECREATE", "CBGSETG"};
    int missing = 0;
    for (const char* n : kJsNames) if (!isBuiltinFunction(n)) { ++missing; qDebug() << "    缺:" << n; }
    check(missing == 0, QString("C# methodDic 代表条目齐全（缺 %1）").arg(missing));

    check(builtinFunctionReturnType("GETTIMES") == OperandType::Str, "GETTIMES -> Str");
    check(builtinFunctionReturnType("CSVCSTR") == OperandType::Str, "CSVCSTR -> Str");
    check(builtinFunctionReturnType("MAXARRAY") == OperandType::Int, "MAXARRAY -> Int");
    {
        // 参数区间直接读核心函数表（与 validateBuiltinCall 同一条生产查询）。
        const BuiltinFunctionSpec* randSpec = findBuiltinFunction("RAND");
        check(randSpec && randSpec->minArgs == 1 && randSpec->maxArgs == 2, "RAND 参数 1..2");
        const BuiltinFunctionSpec* minSpec = findBuiltinFunction("MIN");
        check(minSpec && minSpec->maxArgs == -1, "MIN 参数 1..*");
        const BuiltinFunctionSpec* lensSpec = findBuiltinFunction("STRLENS");
        check(lensSpec && lensSpec->minArgs == 1 && lensSpec->maxArgs == 1, "STRLENS 参数 1..1");
        check(findBuiltinFunction("NOPE") == nullptr, "未登记函数无参数范围");
    }

    // =====================================================================
    qDebug() << "\n2) 解析期函数解析（内置 / 用户 / 未定义）";
    {
        auto f = parse("STRLENS(\"ab\")");
        auto* fn = f ? static_cast<FunctionNode*>(f.get()) : nullptr;
        check(fn && fn->kind() == NodeKind::Function, "STRLENS(...) 解析为函数调用");
        check(fn && fn->isBuiltin(), "STRLENS 识别为内置函数");
        check(fn && fn->arityError().isEmpty(), "STRLENS(\"ab\") 参数校验通过");
        check(f && f->valueType() == OperandType::Int, "STRLENS(...) -> Int");

        auto f2 = parse("GETTIMES()");
        check(f2 && f2->valueType() == OperandType::Str, "GETTIMES() -> Str");

        ExpressionParser userParser;
        userParser.setFunctionTypeProvider([](const QString& name) {
            return name == QLatin1String("MYSTRING") ? OperandType::Str : OperandType::Unknown;
        });
        auto u = parseWith(userParser, "MYSTRING(1)");
        auto* unf = u ? static_cast<FunctionNode*>(u.get()) : nullptr;
        check(unf && unf->isUserFunction(), "MYSTRING 识别为用户自定义函数");
        check(u && u->valueType() == OperandType::Str, "MYSTRING() -> Str（#FUNCTIONS）");

        auto x = parseWith(userParser, "NOSUCHFN(1)");
        auto* xf = x ? static_cast<FunctionNode*>(x.get()) : nullptr;
        check(xf && !xf->isBuiltin() && !xf->isUserFunction(), "NOSUCHFN 既非内置也非用户函数");
        check(xf && !xf->arityError().isEmpty(), "未定义函数带出错消息（对齐 C# ThrowException）");
        check(x && x->valueType() == OperandType::Unknown, "未定义函数类型为 Unknown");
    }

    // =====================================================================
    qDebug() << "\n3) 参数个数 / 类型校验（CheckArgumentType 复刻）";
    {
        const QList<QSharedPointer<ExpressionNode>> none;
        check(!validateBuiltinCall(spec("ABS"), none).isEmpty(), "ABS() -> 参数过少");
        check(!validateBuiltinCall(spec("ABS"), {parse("1"), parse("2")}).isEmpty(), "ABS(1,2) -> 参数过多");
        check(validateBuiltinCall(spec("ABS"), {parse("1")}).isEmpty(), "ABS(1) -> 通过");
        check(!validateBuiltinCall(spec("STRLENS"), {parse("1")}).isEmpty(), "STRLENS(1) -> 需要字符串");
        check(validateBuiltinCall(spec("STRLENS"), {parse("\"s\"")}).isEmpty(), "STRLENS(\"s\") -> 通过");
        check(!validateBuiltinCall(spec("SUMARRAY"), {parse("1")}).isEmpty(), "SUMARRAY(1) -> 需要变量");
        check(validateBuiltinCall(spec("SUMARRAY"), {parse("FLAG")}).isEmpty(), "SUMARRAY(FLAG) -> 通过");
        check(!validateBuiltinCall(spec("MAXARRAY"), {parse("RESULTS")}).isEmpty(),
              "MAXARRAY(RESULTS) -> 需要整型数组变量");
        check(validateBuiltinCall(spec("MIN"), {parse("1"), parse("2"), parse("3")}).isEmpty(),
              "MIN(1,2,3) -> 通过（变长）");
        check(!validateBuiltinCall(spec("RAND"), none).isEmpty(), "RAND() -> 参数过少");
        check(!validateBuiltinCall(spec("RAND"), {parse("1"), parse("2"), parse("3")}).isEmpty(),
              "RAND(1,2,3) -> 参数过多");

        // eraTW CHARA_DIARY.ERB：LOADTEXT (1700+LOCAL)（1 参）/ SAVETEXT SAVESTR:1, (1700+RESULT)（2 参）
        // —— C# LoadTextMethod/SaveTextMethod 的尾参 force_savdir / force_UTF8 可省略。
        // 此前 min 参误写为 3/4，eraTW 的合法写法刷「参数过少」告警。
        check(validateBuiltinCall(spec("LOADTEXT"), {parse("1700")}).isEmpty(),
              "LOADTEXT(1700) -> 通过（1 参合法）");
        check(validateBuiltinCall(spec("LOADTEXT"), {parse("1700"), parse("0"), parse("0")}).isEmpty(),
              "LOADTEXT(1700,0,0) -> 通过（3 参合法）");
        check(!validateBuiltinCall(spec("LOADTEXT"), none).isEmpty(),
              "LOADTEXT() -> 参数过少");
        check(!validateBuiltinCall(spec("LOADTEXT"),
                                   {parse("1"), parse("2"), parse("3"), parse("4")}).isEmpty(),
              "LOADTEXT(1,2,3,4) -> 参数过多");
        check(validateBuiltinCall(spec("SAVETEXT"), {parse("\"s\""), parse("1700")}).isEmpty(),
              "SAVETEXT(\"s\",1700) -> 通过（2 参合法）");
        check(validateBuiltinCall(spec("SAVETEXT"),
                                  {parse("\"s\""), parse("1700"), parse("0"), parse("0")}).isEmpty(),
              "SAVETEXT(\"s\",1700,0,0) -> 通过（4 参合法）");
        check(!validateBuiltinCall(spec("SAVETEXT"), {parse("\"s\"")}).isEmpty(),
              "SAVETEXT(\"s\") -> 参数过少");
        // EM 私家版_LoadText＆SaveText機能拡張：第 1/第 2 实参是**字符串**时走
        // **路径形态**（C# 的实参表是 `ArgType.Any` / `ArgType.Any`）——
        // FL3.8 正是 `LOADTEXT "XML/SKILL_LIFE.xml"` / `SAVETEXT TEXT, @"sav/x.txt"`。
        // 此前实参表写死 "iii"/"siii"，这 57 处合法调用全被判「需要整型表达式」。
        check(validateBuiltinCall(spec("LOADTEXT"), {parse("\"XML/x.xml\"")}).isEmpty(),
              "LOADTEXT(\"XML/x.xml\") -> 通过（路径形态）");
        check(validateBuiltinCall(spec("LOADTEXT"), {parse("DOCS:0")}).isEmpty(),
              "LOADTEXT(DOCS:0) -> 通过（字符串变量实参）");
        check(validateBuiltinCall(spec("SAVETEXT"), {parse("\"s\""), parse("\"sav/a.txt\"")}).isEmpty(),
              "SAVETEXT(\"s\",\"sav/a.txt\") -> 通过（路径形态）");
        check(validateBuiltinCall(spec("SAVETEXT"),
                                  {parse("\"s\""), parse("\"sav/a.txt\""), parse("0")}).isEmpty(),
              "SAVETEXT(\"s\",\"sav/a.txt\",0) -> 通过（路径形态 + force_savdir）");

        // 解析内嵌调用时的校验（"1 + ABS()"）
        auto nested = parse("1 + ABS()");
        bool found = false;
        if (nested) {
            walkExpression(*nested, [&found](ExpressionNode& n) {
                if (n.kind() == NodeKind::Function) {
                    found = !static_cast<const FunctionNode&>(n).arityError().isEmpty();
                }
            });
        }
        check(found, "1 + ABS() 内的 ABS 报参数过少");
    }

    // =====================================================================
    qDebug() << "\n4) 求值：数学 / 位";
    VariableStorage storage;
    storage.setSystemVariable(QStringLiteral("FLAG"), 0, 1);
    storage.setSystemVariable(QStringLiteral("FLAG"), 1, 2);
    storage.setSystemVariable(QStringLiteral("FLAG"), 2, 3);
    storage.setSystemVariable(QStringLiteral("FLAG"), 3, 0);

    ExpressionEvaluator ev;
    ev.setLanguageEncoding(TextEncoding::ShiftJis);
    ev.setMoneyLabel(QStringLiteral("円"), false);
    ev.setBarChars(QLatin1Char('*'), QLatin1Char('.'));

    const auto num = [&](const QString& text) -> qint64 {
        auto n = parse(text);
        return n ? ev.evaluate(*n, &storage).toLongLong() : -999999;
    };
    const auto str = [&](const QString& text) -> QString {
        auto n = parse(text);
        return n ? ev.evaluate(*n, &storage).toString() : QStringLiteral("<null>");
    };

    storage.setGlobalInt1DInCurrentFrame("SIDE", 0, 0);
    check(num("0 && SIDE++") == 0 && num("1 || SIDE++") == 1
              && num("0 !& SIDE++") == 1 && num("1 !| SIDE++") == 0
              && storage.getGlobalInt1DInCurrentFrame("SIDE", 0) == 0,
          "短路逻辑不执行右侧自增");
    check(num("1 && SIDE++") == 0 && num("0 || SIDE++") == 1
              && storage.getGlobalInt1DInCurrentFrame("SIDE", 0) == 2,
          "需要右值时仅执行一次自增");

    check(num("ABS(-5)") == 5, "ABS(-5) == 5");
    check(num("SIGN(-3)") == -1 && num("SIGN(0)") == 0 && num("SIGN(7)") == 1, "SIGN == -1/0/1");
    check(num("LIMIT(10, 0, 5)") == 5 && num("LIMIT(-3, 0, 5)") == 0 && num("LIMIT(2, 0, 5)") == 2,
          "LIMIT(x,0,5) 夹取");
    check(num("MIN(3, 1, 2)") == 1, "MIN(3,1,2) == 1");
    check(num("MAX(3, 1, 2)") == 3, "MAX(3,1,2) == 3");
    check(num("POWER(2, 10)") == 1024, "POWER(2,10) == 1024");
    check(num("SQRT(16)") == 4, "SQRT(16) == 4");
    check(num("CBRT(27)") == 3, "CBRT(27) == 3");
    check(num("LOG10(1000)") == 3, "LOG10(1000) == 3");
    // C# Creator.Method.cs:3094-3108,3121-3127,3170-3190.
    // Invalid math must emit a diagnostic and return no value, never numeric zero.
    {
        QStringList errors;
        const auto connection = QObject::connect(&ev, &ExpressionEvaluator::evaluationError,
            [&errors](const QString&, const QString& message) { errors.append(message); });
        const auto rejects = [&](const QString& expression, const QString& message) {
            errors.clear();
            const auto ast = parse(expression);
            const QVariant value = ast ? ev.evaluate(*ast, &storage) : QVariant();
            check(ast && !value.isValid() && errors.size() == 1 && errors.first().contains(message),
                  expression + " rejects with " + message);
        };
        rejects("LOG(0)", "LOG函数: 第1个参数被是0或0以下的值(0)");
        rejects("LOG(-1)", "0或0以下的值(-1)");
        rejects("LOG10(0)", "LOG10函数: 第1个参数被是0或0以下的值(0)");
        rejects("LOG10(-1)", "0或0以下的值(-1)");
        rejects("SQRT(-1)", "SQRT函数: 第1个参数被是负值(-1)");
        rejects("POWER(0, -1)", "计算结果为无限大");
        rejects("POWER(2, 1024)", "计算结果为无限大");
        rejects("POWER(2, 63)", "超出64位带符号整数的范围");
        rejects("POWER(-2, 63)", "超出64位带符号整数的范围");
        // Largest Int64 rounds to 2^63 as double and is also rejected by C#.
        rejects("POWER(9223372036854775807, 1)", "超出64位带符号整数的范围");
        storage.setGlobalInt1DInCurrentFrame("SIDE", 0, 0);
        rejects("LOG(SIDE++)", "0或0以下的值(0)");
        check(storage.getGlobalInt1DInCurrentFrame("SIDE", 0) == 1, "LOG evaluates its argument once");
        errors.clear();
        check(num("SQRT(0)") == 0 && num("LOG(1)") == 0 && num("LOG10(1)") == 0,
              "valid zero results are preserved");
        check(num("POWER(2, -1)") == 0 && num("POWER(0, 0)") == 1
                  && num("POWER(-2, 3)") == -8
                  && num("POWER(2, 62)") == Q_INT64_C(4611686018427387904),
              "POWER preserves truncation, zero exponent, sign and in-range large values");
        check(errors.isEmpty(), "valid math produces no diagnostic");
        QObject::disconnect(connection);
    }
    check(num("EXPONENT(0)") == 1, "EXPONENT(0) == 1");
    check(num("GETBIT(5, 0)") == 1 && num("GETBIT(5, 1)") == 0 && num("GETBIT(5, 2)") == 1,
          "GETBIT(5,0/1/2)");
    {
        ev.setRandomSeed(12345);
        ev.dumpRandData(&storage);
        const qint64 savedIndex = num("RANDDATA:624");
        const qint64 first = num("RAND:1000000");
        check(num("RANDDATA:624") == savedIndex,
              "RANDDATA is a stable snapshot while RAND advances");
        ev.initRandData(&storage);
        check(num("RAND:1000000") == first, "INITRAND replays the snapshot");
        storage.addVoidChara();
        storage.writeIntByName(QStringLiteral("NO"), {0}, 9731001, eravar::kGlobalScope);
        check(num("NO:0") == 9731001 && num("GETCHARA(9731001)") == 0,
              "NO expression and GETCHARA both use the writable character field");
        storage.delAllChara();
    }
    check(num("INRANGE(3, 1, 5)") == 1 && num("INRANGE(9, 1, 5)") == 0, "INRANGE");

    // =====================================================================
    qDebug() << "\n5) 求值：字符串（含语言字节长度语义）";
    check(num("STRLENS(\"AB\")") == 2, "STRLENS(\"AB\") == 2（ASCII 1 字节/字符）");
    check(num("STRLENS(\"あ\")") == 2, "STRLENS(\"あ\") == 2（Shift-JIS 2 字节）");
    check(num("STRLENSU(\"あ\")") == 1, "STRLENSU(\"あ\") == 1（UTF-16 码元）");
    check(str("SUBSTRING(\"あいう\", 2, 2)") == QStringLiteral("い"),
          "SUBSTRING(\"あいう\",2,2) == い（按语言字节位置）");
    check(str("SUBSTRINGU(\"abcde\", 1, 3)") == QStringLiteral("bcd"), "SUBSTRINGU(\"abcde\",1,3) == bcd");
    check(num("STRFIND(\"あいう\", \"う\")") == 4, "STRFIND(\"あいう\",\"う\") == 4（语言字节位置）");
    check(num("STRFINDU(\"abcde\", \"cd\")") == 2, "STRFINDU(\"abcde\",\"cd\") == 2");
    check(num("STRCOUNT(\"abcabc\", \"abc\")") == 2, "STRCOUNT == 2");
    // SAVENOS()（式中函数）：对齐 C# GetSaveNosMethod —— 返回 Config.SaveDataNos
    // （默认 20），**不碰任何文件**。此前这里被实现成「把 NOS 数组写进
    // sav/nos.dat 并返回 1」，与 C# 语义不符（C# 全库没有 nos.dat）。
    check(num("SAVENOS()") == 20, "SAVENOS() == 20（Config.SaveDataNos 默认值）");
    check(num("PRINTCPERLINE()") == 3, "PRINTCPERLINE() == 3（Config.PrintCPerLine 默认值）");
    check(str("TOSTR(123)") == QStringLiteral("123"), "TOSTR(123) == \"123\"");
    check(num("TOINT(\"123\")") == 123 && num("TOINT(\"abc\")") == 0 && num("TOINT(\"１２３\")") == 0,
          "TOINT：数字/非数字/全角");
    check(num("ISNUMERIC(\"12.5\")") == 1 && num("ISNUMERIC(\"1a\")") == 0, "ISNUMERIC");
    check(str("TOUPPER(\"aB\")") == QStringLiteral("AB"), "TOUPPER");
    check(str("TOLOWER(\"aB\")") == QStringLiteral("ab"), "TOLOWER");
    check(str("TOFULL(\"A1\")") == QString::fromUtf8("Ａ１"), "TOFULL（ASCII -> 全角）");
    check(str("TOHALF(\"Ａ１\")") == QStringLiteral("A1"), "TOHALF（全角 -> ASCII）");
    check(str("TOFULL(\"｡｢｣､･ｦｧｨｩｪｫｬｭｮｯｰｱｲｳｴｵｶｷｸｹｺｻｼｽｾｿﾀﾁﾂﾃﾄﾅﾆﾇﾈﾉﾊﾋﾌﾍﾎﾏﾐﾑﾒﾓﾔﾕﾖﾗﾘﾙﾚﾛﾜﾝ\")")
              == QStringLiteral("。「」、・ヲァィゥェォャュョッーアイウエオカキクケコサシスセソタチツテトナニヌネノハヒフヘホマミムメモヤユヨラリルレロワン"),
          "TOFULL: complete halfwidth punctuation and kana repertoire");
    check(str("TOHALF(\"。「」、・ヲァィゥェォャュョッーアイウエオカキクケコサシスセソタチツテトナニヌネノハヒフヘホマミムメモヤユヨラリルレロワン\")")
              == QStringLiteral("｡｢｣､･ｦｧｨｩｪｫｬｭｮｯｰｱｲｳｴｵｶｷｸｹｺｻｼｽｾｿﾀﾁﾂﾃﾄﾅﾆﾇﾈﾉﾊﾋﾌﾍﾎﾏﾐﾑﾒﾓﾔﾕﾖﾗﾘﾙﾚﾛﾜﾝ"),
          "TOHALF: complete fullwidth punctuation and kana repertoire");
    check(str("TOFULL(\"ｶﾞｷﾞｸﾞｹﾞｺﾞｻﾞｼﾞｽﾞｾﾞｿﾞﾀﾞﾁﾞﾂﾞﾃﾞﾄﾞﾊﾞﾋﾞﾌﾞﾍﾞﾎﾞﾊﾟﾋﾟﾌﾟﾍﾟﾎﾟｳﾞ\")")
              == QStringLiteral("ガギグゲゴザジズゼゾダヂヅデドバビブベボパピプペポヴ"),
          "TOFULL composes voiced and semi-voiced kana");
    check(str("TOHALF(\"ガギグゲゴザジズゼゾダヂヅデドバビブベボパピプペポヴ\")")
              == QStringLiteral("ｶﾞｷﾞｸﾞｹﾞｺﾞｻﾞｼﾞｽﾞｾﾞｿﾞﾀﾞﾁﾞﾂﾞﾃﾞﾄﾞﾊﾞﾋﾞﾌﾞﾍﾞﾎﾞﾊﾟﾋﾟﾌﾟﾍﾟﾎﾟｳﾞ"),
          "TOHALF expands voiced and semi-voiced kana");
    check(str("TOFULL(\"ﾞﾟｱﾞ 漢字が①😀\")") == QStringLiteral("゛゜ア゛　漢字が①😀"),
          "TOFULL preserves uncomposable voice marks and unrelated Unicode");
    check(str("TOHALF(\"゛゜ガパ　漢字が①😀\")") == QStringLiteral("ﾞﾟｶﾞﾊﾟ 漢字が①😀"),
          "TOHALF handles combining marks without normalizing unrelated Unicode");
    check(str("TOFULL(\"\")").isEmpty() && str("TOHALF(\"\")").isEmpty(),
          "width conversion preserves empty strings");
    check(str("REPLACE(\"abcab\", \"ab\", \"X\")") == QStringLiteral("XcX"), "REPLACE");
    check(str("UNICODE(65)") == QStringLiteral("A"), "UNICODE(65) == A");
    check(num("ENCODETOUNI(\"A\")") == 65, "ENCODETOUNI(\"A\") == 65");
    check(str("CONVERT(255, 16)") == QStringLiteral("ff"), "CONVERT(255,16) == ff");
    check(str("CONVERT(5, 2)") == QStringLiteral("101"), "CONVERT(5,2) == 101");
    check(str("CHARATU(\"abc\", 1)") == QStringLiteral("b"), "CHARATU");
    check(!str("ESCAPE(\"a.b\")").isEmpty(), "ESCAPE 非空（正则转义）");
    check(str("MONEYSTR(100)") == QString::fromUtf8("100円"), "MONEYSTR(100) == 100円（单位在后）");
    check(str("BARSTR(5, 10, 10)") == QStringLiteral("[*****.....]"), "BARSTR(5,10,10)");
    check(str("STRFORM(\"HP={FLAG:0}\")") == QStringLiteral("HP=1"), "STRFORM 运行期展开");
    check(str("STRFORM(\"{123,5,RIGHT}\")") == QStringLiteral("  123"),
          "STRFORM numeric width and right alignment");

    // 运行期求值**不处理编码问题**：语言编码表示不了某个字符时，只是拿不到宽度，
    // 不是「编码故障」，不得往 stderr 刷告警（文本编码只在装载/读取期间转换，
    // 之后整条链路只处理 Qt 原生字符）。
    {
        static int g_encWarnings = 0;
        g_encWarnings = 0;
        QtMessageHandler prev = qInstallMessageHandler(
            [](QtMsgType, const QMessageLogContext&, const QString& message) {
                if (message.contains(QLatin1String("TextCodecUtil"))) ++g_encWarnings;
            });
        const qint64 width = num(QStringLiteral("STRLENS(\"%1\")").arg(QString::fromUtf8("你")));
        qInstallMessageHandler(prev);
        check(width >= 1, QString("STRLENS(简体字) 仍有取值（得到 %1）").arg(width));
        check(g_encWarnings == 0, "运行期求值不刷编码告警（LangManager 字节长度）");
    }

    // =====================================================================
    qDebug() << "\n6) 求值：数组 / 变量 / 配置";
    check(num("SUMARRAY(FLAG, 0, 3)") == 6, "SUMARRAY(FLAG,0,3) == 1+2+3");
    check(num("MAXARRAY(FLAG, 0, 4)") == 3, "MAXARRAY(FLAG,0,4) == 3");
    check(num("MINARRAY(FLAG, 0, 3)") == 1, "MINARRAY(FLAG,0,3) == 1");
    check(num("INRANGEARRAY(FLAG, 2, 4, 0, 4)") == 2, "INRANGEARRAY(FLAG,2,4,0,4) == 2（2,3）");
    check(num("MATCH(FLAG, 2, 0, 4)") == 1, "MATCH(FLAG,2,0,4) == 1（出现 1 次）");
    check(num("FINDELEMENT(FLAG, 3, 0, 4)") == 2, "FINDELEMENT(FLAG,3) == 2");
    check(num("FINDLASTELEMENT(FLAG, 3, 0, 4)") == 2, "FINDLASTELEMENT(FLAG,3) == 2");
    check(num("GROUPMATCH(1, 1, 2, 1)") == 2, "GROUPMATCH(1,1,2,1) == 2");
    check(num("NOSAMES(1, 2, 1)") == 0 && num("NOSAMES(1, 2, 3)") == 1, "NOSAMES");
    check(num("ALLSAMES(1, 1, 1)") == 1 && num("ALLSAMES(1, 2, 1)") == 0, "ALLSAMES");
    check(num("VARSIZE(\"FLAG\")") == 10000, "VARSIZE(\"FLAG\") == 10000（默认表）");

    {
        int calls = 0;
        const QString kMoney = QString::fromUtf8("お金の単位");
        const QString kMax   = QString::fromUtf8("最大所持数");
        ev.setConfigProvider([&calls, kMoney, kMax](const QString& key, QString& value) {
            ++calls;
            if (key == kMoney) { value = QString::fromUtf8("円"); return true; }
            if (key == kMax)   { value = QStringLiteral("999"); return true; }
            return false;
        });
        check(str("GETCONFIGS(\"お金の単位\")") == QString::fromUtf8("円"), "GETCONFIGS 命中配置");
        check(num("GETCONFIG(\"最大所持数\")") == 999, "GETCONFIG 解析为整数");
        check(num("GETCONFIG(\"不存在\")") == 0, "GETCONFIG 未命中 -> 0");
        check(calls > 0, "配置回调被调用");
    }

    {
        // GETNUM：CSV 常量名 -> 下标
        QTemporaryDir tmp;
        const QString csvDir = tmp.filePath(QStringLiteral("CSV"));
        QDir().mkpath(csvDir);
        QFile f(QDir(csvDir).absoluteFilePath(QStringLiteral("FLAG.csv")));
        if (f.open(QIODevice::WriteOnly | QIODevice::Text)) {
            QTextStream ts(&f);
            ts.setEncoding(QStringConverter::Utf8);
            ts << "; c\n時間停止,10\n甲,0\n現在位置,1234\n";
        }
        ConstantTable ct;
        ct.loadCsvDirectory(csvDir, false);
        ev.setConstantTable(&ct);
        check(num("GETNUM(FLAG, \"現在位置\")") == 2, "GETNUM(FLAG,\"現在位置\") == 2");
        check(num("GETNUM(FLAG, \"未知\")") == -1, "GETNUM 未命中 -> -1");
        check(num("GETNUMB(\"FLAG\", \"現在位置\")") == 2, "GETNUMB string variable name");
        check(str("ERDNAME(FLAG, 2)").isEmpty(), "ERDNAME does not use built-in CSV tables");
        ev.setConstantTable(nullptr);
    }

    {
        // Real disk -> header declarations -> ERD dictionaries -> expression execution.
        // C# ErhLoader.cs:295-330, ConstantData.cs:721-756,830-874;
        // Creator.Method.cs:3803-3818 (GETNUMB uses the ERD keyword dictionary).
        QTemporaryDir game;
        QDir().mkpath(game.filePath("ERB/names"));
        QDir().mkpath(game.filePath("ERB/z-aliases"));
        QDir().mkpath(game.filePath("CSV"));
        const auto write = [&](const QString& path, const QByteArray& bytes) {
            QFile file(game.filePath(path));
            check(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(), path);
        };
        write("CSV/GameBase.csv", "; ERD contract fixture\n");
        write("CSV/ABL.csv", "2,Skill\n");
        // File order is deliberately opposite to template NO order (review regression).
        // ConstantData.loadCharacterDataFile:1459 / LoadData:702-713: NO 7 owns Ally.
        write("CSV/Chara1.csv", "NO,9\nNAME,Bob\nCALLNAME,Ally\nNICKNAME,Boss\nMASTERNAME,Ali\n");
        write("CSV/Chara2.csv", "NO,7\nNAME,Alice\nCALLNAME,Ally\nNICKNAME,Ali\nMASTERNAME,Boss\n");
        write("ERB/G.ERH", "#DIM FOO,3\n#DIM ERD_BAR,3,3\n#DIM CUBE,3,3,3\n#DIM MISSING,3\n#DIMS WORDS,3,3\n#DIM CHARADATA UC,3\n#DIM CHARADATA UC2,3,3\n");
        write("ERB/MAIN.ERB", R"ERB(@SYSTEM_TITLE
PRINTL ERD fixture
QUIT
@GETNUMB_CONTRACT
#DIM PRIVATE_NUMBER
PRINTVL GETNUMB("CHARANUM", "unknown")
A:0 = GETNUMB("CHARANUM", "unknown")
A:1 = GETNUMB("NO", "unknown")
A:2 = GETNUMB("NAME", "Alice")
A:3 = GETNUMB("CALLNAME", "Ally")
A:4 = GETNUMB("NAME", "Ally")
A:5 = GETNUMB("CALLNAME", "Alice")
A:6 = GETNUMB("NAME", "Ali")
A:7 = GETNUMB("CALLNAME", "Boss")
A:8 = GETNUMB("NAME", "unknown")
A:9 = GETNUMB("CALLNAME", "alice")
A:10 = GETNUMB("ABL", "Skill")
A:11 = GETNUMB("FOO", "One")
A:12 = GETNUMB("FOO", "Uno")
A:13 = GETNUMB("PRIVATE_NUMBER", "unknown")
A:14 = GETNUMB("NAME", "Bob")
A:15 = GETNUMB("RELATION", "Ally")
PRINTVL GETNUMB("NAME", "Ally")
PRINTVL GETNUMB("CALLNAME", "Ally")
PRINTVL GETNUMB("RELATION", "Ally")
A:16 = GETNUMB("RELATION", "Boss")
A:17 = GETNUMB("RELATION", "Ali")
RETURN
@ERD_INDEX_CONTRACT
FOO:0 = 11
FOO:1 = 42
A:20 = FOO:One
FOO:Uno = 43
A:21 = FOO:"One"
ERD_BAR:Row2:Column1 = 51
A:22 = ERD_BAR:2:1
ERD_BAR:"Row2":@"Column1" = 52
A:23 = ERD_BAR:@"Row2":"Column1"
CUBE:Plane1:Row1:Depth2 = 61
A:24 = CUBE:1:1:2
CUBE:@"Plane1":"Row1":@"Depth2" = 62
A:25 = CUBE:"Plane1":@"Row1":"Depth2"
WORDS:Row2:Column1 '= "word"
A:27 = STRLENS(WORDS:@"Row2":"Column1")
ERD_BAR:Shared:Shared = 71
A:26 = ERD_BAR:0:2
UC:One = 81
A:28 = UC:0:"One"
UC:0:@"One" = 82
A:29 = UC:@"One"
UC2:0:Row2:Column1 = 91
A:30 = UC2:0:"Row2":@"Column1"
UC2:0:Row2:Column1 = 92
A:31 = UC2:0:@"Row2":"Column1"
RETURN
@GETNUMB_UNKNOWN
A:0 = GETNUMB("NOT_A_VARIABLE", "unknown")
RETURN
@GETNUMB_OTHER_SCOPE
A:0 = GETNUMB("PRIVATE_NUMBER", "unknown")
RETURN
)ERB");
        write("ERB/names/foo.erd", "0,Zero\n1,One\n2,Two\n3,Outside\n-1,Negative\n");
        // Same index, distinct keyword in a second file: both forward aliases survive.
        write("ERB/z-aliases/FOO.ERD", "1,Uno\n2,Second\n");
        write("ERB/ERD_BAR@1.ERD", "0,Row0\n2,Row2\n");
        write("ERB/names/ERD_BAR@1.ERD", "0,Shared\n");
        write("ERB/names/ERD_BAR@2.ERD", "2,Shared\n");
        write("ERB/UC.ERD", "1,One\n");
        write("ERB/UC2@1.ERD", "2,Row2\n");
        write("ERB/UC2@2.ERD", "1,Column1\n");
        write("ERB/WORDS@1.ERD", "2,Row2\n");
        write("ERB/WORDS@2.ERD", "1,Column1\n");
        write("ERB/ERD_BAR@2.ERD", "1,Column1\n");
        write("ERB/CUBE@1.ERD", "1,Plane1\n");
        write("ERB/CUBE@2.ERD", "1,Row1\n");
        write("ERB/CUBE@3.ERD", "2,Depth2\n");
        // A file alone cannot register a built-in variable as a user ERD table.
        write("ERB/ABL.ERD", "2,NotRegistered\n");
        const auto verify = [&](EraEngine& engine) {
            const auto value = [&](const QString& expression) {
                const auto ast = parse(expression);
                check(bool(ast), expression + " parses");
                return ast ? engine.getExpressionEvaluator()->evaluate(
                    *ast, engine.getVariableStorage()).toString() : QStringLiteral("<null>");
            };
            // Execute loaded ERB, including the review's PRINTVL scalar reproducer.
            auto* runner = engine.getScriptRunner();
            runner->setStepLimit(1000);
            engine.getParseTable()->setEntryPoint("GETNUMB_CONTRACT");
            check(runner->runToCompletion() == ExecState::Halt, "GETNUMB contract script halts normally");
            const QList<qint64> expected = {-1, -1, 7, 7, 7, 7, 7, 7, -1, -1, 2, 1, 1, -1, 9, 7, 7, 7};
            for (int i = 0; i < expected.size(); ++i)
                check(engine.getVariableStorage()->getSystemVariable("A", i) == expected.at(i),
                      QStringLiteral("GETNUMB script A:%1 == %2").arg(i).arg(expected.at(i)));
            for (const QString& entry : {QStringLiteral("GETNUMB_UNKNOWN"), QStringLiteral("GETNUMB_OTHER_SCOPE")}) {
                QString diagnostic;
                const auto connection = QObject::connect(runner, &ScriptRunner::errorOccurred,
                    [&](const QString& message) { diagnostic = message; });
                engine.getParseTable()->setEntryPoint(entry);
                check(runner->runToCompletion() == ExecState::Error, entry + " rejects unknown token");
                check(diagnostic.contains(QStringLiteral("不是变量名")), entry + " variable-name diagnostic");
                QObject::disconnect(connection);
            }
            engine.getVariableStorage()->addChara(7);
            engine.getVariableStorage()->setSystemVariable("TARGET", 0, 0);
            engine.getParseTable()->setEntryPoint("ERD_INDEX_CONTRACT");
            check(runner->runToCompletion() == ExecState::Halt, "loaded ERD keyword reads and writes halt normally");
            const QList<qint64> indexValues = {42, 43, 51, 52, 61, 62, 71};
            for (int i = 0; i < indexValues.size(); ++i)
                check(engine.getVariableStorage()->getSystemVariable("A", 20 + i) == indexValues.at(i),
                      QStringLiteral("ERD keyword script A:%1 == %2").arg(20 + i).arg(indexValues.at(i)));
            check(engine.getVariableStorage()->getSystemVariable("A", 27) == 4,
                  "multidimensional string array uses ERD keywords");
            for (int i = 0; i < 4; ++i)
                check(engine.getVariableStorage()->getSystemVariable("A", 28 + i)
                          == QList<qint64>{81, 82, 91, 92}.at(i),
                      QStringLiteral("CHARADATA ERD with explicit/implicit character A:%1").arg(28 + i));
            for (const ParseDiagnostic& diagnostic : engine.getParseTable()->parseDiagnostics().all())
                check(!diagnostic.message.contains(QStringLiteral("字符串下标")),
                      "valid ERD literal indices have no unknown-keyword diagnostic");
            check(engine.constantTable().indexForVariable("UC2", "Row2", 0, 2) == 2
                      && engine.constantTable().indexForVariable("UC2", "Column1", 1, 2) == 1,
                  "CHARADATA ERD lookup accounts for an omitted character argument");
            check(engine.constantTable().indexForVariable("UC", "One", 0, 2) == -1,
                  "explicit character ID does not use the element ERD dictionary");
            check(engine.constantTable().indexForVariable("ERD_BAR", "Row2", 1, 2) == -1,
                  "ERD keyword is not resolved from another dimension");
            check(engine.constantTable().indexForVariable("ERD_BAR", "Shared", 0, 2) == 0
                      && engine.constantTable().indexForVariable("ERD_BAR", "Shared", 1, 2) == 2,
                  "same ERD keyword can have different indices in each dimension");
            check(value("ERDNAME(FOO,1)") == "One", "ERD 1D from nested lowercase filename");
            check(value("GETNUMB(\"FOO\",\"One\")") == "1", "GETNUMB real ERD keyword");
            check(value("GETNUMB(\"FOO\",\"Uno\")") == "1", "GETNUMB cross-file ERD alias");
            check(value("GETNUM(FOO,\"One\")") == "1", "GETNUM real ERD keyword");
            check(value("GETNUM(FOO,\"Uno\")") == "1", "GETNUM cross-file ERD alias");
            for (const char* keyword : {"Unknown", "one", "Outside", "Negative", ""}) {
                check(value(QStringLiteral("GETNUMB(\"FOO\",\"%1\")").arg(keyword)) == "-1",
                      QStringLiteral("GETNUMB missing/case-sensitive/out-of-bounds keyword: %1").arg(keyword));
                check(value(QStringLiteral("GETNUM(FOO,\"%1\")").arg(keyword)) == "-1",
                      QStringLiteral("GETNUM missing/case-sensitive/out-of-bounds keyword: %1").arg(keyword));
            }
            check(value("ERDNAME(ERD_BAR,2,1)") == "Row2", "ERD 2D @1");
            check(value("ERDNAME(ERD_BAR,1,2)") == "Column1", "ERD 2D @2");
            check(value("ERDNAME(CUBE,1,1)") == "Plane1", "ERD 3D @1");
            check(value("ERDNAME(CUBE,1,2)") == "Row1", "ERD 3D @2");
            check(value("ERDNAME(CUBE,2,3)") == "Depth2", "ERD 3D @3");
            for (const char* expression : {
                     "ERDNAME(ABL,2)", "ERDNAME(MISSING,1)", "ERDNAME(FOO,-1)",
                     "ERDNAME(FOO,3)", "ERDNAME(FOO,2147483648)", "ERDNAME(ERD_BAR,1,1)",
                     "ERDNAME(ERD_BAR,2)", "ERDNAME(ERD_BAR,2,3)", "ERDNAME(FOO,1,1)"})
                check(value(expression).isEmpty(), QString::fromLatin1(expression) + " -> empty");
        };
        const auto verifyCleared = [&](EraEngine& engine) {
            check(engine.constantTable().erdNameAt("FOO", 1).isEmpty(), "stale reverse ERD entry cleared");
            for (const char* expression : {"GETNUMB(\"FOO\",\"One\")", "GETNUMB(\"FOO\",\"Uno\")",
                                          "GETNUM(FOO,\"One\")", "GETNUM(FOO,\"Uno\")"}) {
                const auto ast = parse(QString::fromLatin1(expression));
                check(bool(ast), QString::fromLatin1(expression) + " parses after reload");
                check(ast && engine.getExpressionEvaluator()->evaluate(
                          *ast, engine.getVariableStorage()).toLongLong() == -1,
                      QString::fromLatin1(expression) + " stale forward ERD entry cleared");
            }
        };
        EraEngine engine;
        engine.setGameDirectory(game.path());
        verify(engine);
        engine.getExecutionEngine()->getErbLoader().setParallelLoad(false);
        engine.reload();
        verify(engine);   // The serial loader must publish ERD before AST construction too.
        // Reload must replace tables, including when UseERD is disabled.
        write("emuera.config", QStringLiteral("ERD機能を利用する:NO\n").toUtf8());
        engine.reload();
        verifyCleared(engine);
        write("emuera.config", QStringLiteral("ERD機能を利用する:YES\n").toUtf8());
        QEventLoop loop;
        QTimer timeout;
        timeout.setSingleShot(true);
        bool loaded = false;
        QObject::connect(&engine, &EraEngine::scriptsLoaded, &loop, [&](bool ok) {
            loaded = ok;
            loop.quit();
        });
        QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
        timeout.start(20000);
        engine.reloadAsync();
        loop.exec();
        check(loaded, "async real ERD fixture loaded");
        if (loaded) verify(engine);
        // clear() must discard both maps, independently of directory reload.
        ConstantTable cleared = engine.constantTable();
        cleared.clear();
        check(cleared.erdNameAt("FOO", 1).isEmpty(), "clear removes reverse ERD names");
        check(cleared.indexForVariable("FOO", "One") == -1 &&
              cleared.indexForVariable("FOO", "Uno") == -1, "clear removes all forward ERD aliases");
        QFile::remove(game.filePath("ERB/names/foo.erd"));
        QFile::remove(game.filePath("ERB/z-aliases/FOO.ERD"));
        engine.reload();
        verifyCleared(engine);
        write("ERB/names/foo.erd", "1,Duplicate\n2,Duplicate\n");
        bool syncFailed = false;
        const auto failedConnection = QObject::connect(&engine, &EraEngine::scriptsLoaded,
            [&](bool ok) { syncFailed = !ok; });
        engine.reload();
        QObject::disconnect(failedConnection);
        check(syncFailed && engine.getParseTable()->scripts().isEmpty(),
              "duplicate ERD keyword fails synchronous loading before AST construction");
        loaded = true;
        timeout.start(20000);
        engine.reloadAsync();
        loop.exec();
        check(timeout.isActive() && !loaded && engine.getParseTable()->scripts().isEmpty(),
              "duplicate ERD keyword fails asynchronous loading before AST construction");
        timeout.stop();
    }

    // =====================================================================
    qDebug() << "\n6) 角色数据存档：FIND_CHARADATA / CHKCHARADATA";
    {
        // 语义来源：test/data/functions/FIND_CHARADATA.md（C# FindFilesMethod）
        // 与 CHKCHARADATA.md（C# CheckdataStrMethod）。
        //   FIND_CHARADATA(pattern="*") -> 返回 dat/chara_<pattern>.dat 的命中**个数**，
        //     并把去掉 chara_ 前缀 / .dat 后缀的保存名写进 RESULTS:0..；
        //   CHKCHARADATA(名) -> 0 可读 / 1 不存在 / 2 代码不同 / 3 版本不同 / 4 损坏，
        //     RESULTS:0 = 存档注释串（不存在时 "----"）。
        // eraFL 的自定角色一览靠这一对遍历 1000 个槽位；此前 FIND_CHARADATA 被当成
        // 「检索 CHARADATA 变量」实现，脚本传字符串式时恒 -1（IF 判真），
        // 于是 20 行按钮全打成 RESULTS 的残留值（实际显示成一片「眼鏡」）。
        QTemporaryDir tmp;
        QDir().mkpath(tmp.filePath(QStringLiteral("sav")));
        QDir().mkpath(tmp.filePath(QStringLiteral("dat")));
        const QDir datDir(tmp.filePath(QStringLiteral("dat")));
        const auto writeCharData = [&datDir](const QString& name, const QString& mes) {
            EraBinaryData::Document doc;
            doc.type = EraBinaryData::FileType::Character;
            doc.description = mes;
            QByteArray bytes;
            if (!EraBinaryData::encode(doc, bytes)) return false;
            QFile f(datDir.absoluteFilePath(QStringLiteral("chara_") + name + QStringLiteral(".dat")));
            return f.open(QIODevice::WriteOnly) && f.write(bytes) == bytes.size();
        };
        check(writeCharData(QStringLiteral("0"), QString::fromUtf8("アリス")), "写入 dat/chara_0.dat");
        check(writeCharData(QStringLiteral("-1"), QString::fromUtf8("モブ")), "写入 dat/chara_-1.dat");
        {   // 解码不出角色数据的坏文件：CHKCHARADATA 应报 4，而不是「不存在」
            QFile bad(datDir.absoluteFilePath(QStringLiteral("chara_broken.dat")));
            if (bad.open(QIODevice::WriteOnly)) bad.write("not an era dat", 13);
        }
        {   // 1808 旧容器（C# Emuera 写的那种）：内容完整，只是头里的版本号是 1808。
            // 现在可读 —— CHKCHARADATA 应报 0 并把注释串写进 RESULTS:0。
            EraBinaryData::Document doc;
            doc.type = EraBinaryData::FileType::Character;
            doc.description = QString::fromUtf8("旧档");
            QByteArray bytes;
            if (EraBinaryData::encode(doc, bytes)) {
                qToLittleEndian<quint32>(EraBinaryData::LegacyVersion1808, bytes.data() + 8);
                QFile oldVer(datDir.absoluteFilePath(QStringLiteral("chara_old.dat")));
                if (oldVer.open(QIODevice::WriteOnly)) oldVer.write(bytes);
            }
        }
        {   // 不认识的容器版本（1808/1809 之外）：仍要报 3（版本不同），不是「损坏」。
            // 夹具写成**完整**的档（只改头里的版本字段）：探针与 decode() 共用同一个
            // 16 字节头读法，截断的文件本来就该算「损坏」，不是「版本不同」。
            EraBinaryData::Document doc;
            doc.type = EraBinaryData::FileType::Character;
            doc.description = QString::fromUtf8("未来档");
            QByteArray bytes;
            if (EraBinaryData::encode(doc, bytes)) {
                qToLittleEndian<quint32>(1810, bytes.data() + 8);
                QFile future(datDir.absoluteFilePath(QStringLiteral("chara_future.dat")));
                if (future.open(QIODevice::WriteOnly)) future.write(bytes);
            }
        }

        VariableStorage st;
        ExpressionEvaluator cev;
        cev.setLanguageEncoding(TextEncoding::ShiftJis);
        cev.setSaveDirectory(tmp.filePath(QStringLiteral("sav")));   // 角色数据目录 = <tmp>/dat
        const auto cnum = [&](const QString& text) -> qint64 {
            auto n = parse(text);
            return n ? cev.evaluate(*n, &st).toLongLong() : -999999;
        };
        const auto results = [&st](int i) {
            return st.getGlobalStr1D(QStringLiteral("RESULTS"), i, eravar::kGlobalScope);
        };

        check(cnum("FIND_CHARADATA()") == 5, "FIND_CHARADATA() == 5（含坏文件：C# 只按文件名计数）");
        check(!results(0).contains(QLatin1String("chara_")) && !results(0).endsWith(QLatin1String(".dat")),
              "RESULTS 是保存名，不带 chara_ 前缀 / .dat 后缀");

        check(cnum("FIND_CHARADATA(\"0\")") == 1, "FIND_CHARADATA(0) == 1");
        check(results(0) == QStringLiteral("0"), "FIND_CHARADATA(0) -> RESULTS:0 == 0");
        check(cnum("FIND_CHARADATA(\"9\")") == 0, "FIND_CHARADATA(9) == 0（无此存档）");

        check(cnum("CHKCHARADATA(\"0\")") == 0, "CHKCHARADATA(0) == 0（可读）");
        check(results(0) == QString::fromUtf8("アリス"), "CHKCHARADATA 把注释串写进 RESULTS:0");
        check(cnum("CHKCHARADATA(\"9\")") == 1 && results(0) == QStringLiteral("----"),
              "CHKCHARADATA 不存在 -> 1 / ----");
        check(cnum("CHKCHARADATA(\"broken\")") == 4, "CHKCHARADATA 坏文件 -> 4");
        check(cnum("CHKCHARADATA(\"old\")") == 0 && results(0) == QString::fromUtf8("旧档"),
              "CHKCHARADATA 1808 旧容器 -> 0 可读（读侧兼容，写侧仍是 1809）");
        check(cnum("CHKCHARADATA(\"future\")") == 3 && results(0) == QString::fromUtf8("存档版本不同"),
              "CHKCHARADATA 不认识的容器版本（1810）-> 3（不是「损坏」）");

        // 回归点：FINDCHARA 仍是「检索角色变量」，不受上面改动影响
        check(cnum("FINDCHARA(NAME, \"X\")") == -1, "FINDCHARA 仍按变量检索（无匹配 -> -1）");
    }
    // C# move/resume are functions, both require three integer arguments.
    {
        ExpressionEvaluator input;
        bool resume = false;
        int calls = 0;
        QList<int> rect;
        input.setMouseButtonProvider([] { return QStringLiteral("42"); });
        input.setTextboxPositionHandler([&](bool restore, int x, int y, int width) {
            resume = restore;
            rect = {x, y, width};
            ++calls;
        });
        const auto call = [&](const QString& text) {
            auto ast = parse(text);
            return ast ? input.evaluate(*ast, &storage) : QVariant();
        };
        check(call("MOUSEB()").toString() == "42", "MOUSEB reads backend pointing state");
        check(call("MOVETEXTBOX(12, 34, 120)").toLongLong() == 1
                  && !resume && rect == QList<int>({12, 34, 120}) && calls == 1,
              "MOVETEXTBOX forwards all coordinates and returns 1");
        check(call("RESUMETEXTBOX(1/0, 1/0, 1/0)").toLongLong() == 1 && resume && calls == 2,
              "RESUMETEXTBOX ignores argument values including side effects/errors");
        check(!call("MOVETEXTBOX(0, 0)").isValid(), "MOVETEXTBOX requires all three arguments");
        check(!call("RESUMETEXTBOX(0, 0)").isValid(), "RESUMETEXTBOX requires all three arguments");
        check(!call("MOVETEXTBOX(0, 0, \"120\")").isValid(), "MOVETEXTBOX requires integer width");
        check(!call("MOUSEB(0)").isValid(), "MOUSEB takes no arguments");
    }

    // C# HotkeyState.cs:46-61: initialization, bounds and independent state.
    {
        ExpressionEvaluator hotkeys;
        QString error;
        QObject::connect(&hotkeys, &ExpressionEvaluator::evaluationError,
                         [&error](const QString&, const QString& message) { error = message; });
        const auto call = [&](const QString& text) {
            error.clear();
            auto ast = parse(text);
            return ast ? hotkeys.evaluate(*ast, &storage) : QVariant();
        };
        check(!call("HOTKEY_STATE(0, 1)").isValid()
                  && error == QStringLiteral("use HOTKEY_STATE_INIT before using HOTKEY_STATE"),
              "HOTKEY_STATE 未初始化时报告 C# 原文错误");
        check(call("HOTKEY_STATE_INIT(3)").isValid() && error.isEmpty(),
              "HOTKEY_STATE_INIT 成功分配数组");
        check(call("HOTKEY_STATE(2, 9223372036854775807)").toLongLong() == 0 && error.isEmpty(),
              "HOTKEY_STATE 接受末尾下标与 64 位值，返回 0");
        check(!call("HOTKEY_STATE(3, 1)").isValid() && error.contains("index out of range"),
              "HOTKEY_STATE 拒绝上界外写入");
        check(!call("HOTKEY_STATE(-1, 1)").isValid() && error.contains("index out of range"),
              "HOTKEY_STATE 拒绝负下标");
        check(!call("HOTKEY_STATE_INIT(-1)").isValid() && error.contains("size out of range"),
              "HOTKEY_STATE_INIT 拒绝负长度");
        check(call("HOTKEY_STATE(2, 1)").isValid() && error.isEmpty(),
              "失败的 INIT 保留原状态数组");
        check(call("HOTKEY_STATE_INIT(1)").isValid() && error.isEmpty()
                  && !call("HOTKEY_STATE(1, 1)").isValid(),
              "重新 INIT 替换数组长度");
        check(call("HOTKEY_STATE_INIT(0)").isValid() && error.isEmpty(),
              "HOTKEY_STATE_INIT(0) 创建空数组");
        check(!call("HOTKEY_STATE(0, 1)").isValid() && error.contains("index out of range"),
              "空数组已初始化，写入报告越界而非未初始化");
        ExpressionEvaluator independent;
        auto ast = parse("HOTKEY_STATE(0, 1)");
        check(ast && !independent.evaluate(*ast, &storage).isValid(),
              "另一求值器不共享初始化状态");
        check(!call("HOTKEY_STATE(0)").isValid() && !error.isEmpty(),
              "HOTKEY_STATE 缺少值参数报错");
        check(!call("HOTKEY_STATE_INIT(\"3\")").isValid() && !error.isEmpty(),
              "HOTKEY_STATE_INIT 拒绝字符串参数");
    }

    // =====================================================================
    qDebug() << "\n7) EraParseTable 集成：函数校验告警";
    {
        ProcessState state;
        EraParseTable table(&state);
        VariableStorage st2;
        table.setVariableStorage(&st2);

        const AstResolver resolve = [&table](const QString& e) { return table.expressionAst(e); };
        const QStringList source = {
            QStringLiteral("@MAIN"),
            QStringLiteral("A = STRLENS(1)"),      // 类型错误（需要字符串）
            QStringLiteral("B = ABS()"),           // 参数过少
            QStringLiteral("C = NOSUCHFUNC(1)"),   // 未定义函数
            QStringLiteral("D = ABS(-1)"),         // 正常
            QStringLiteral("E = SUMARRAY(3)"),     // 需要变量
        };
        QList<LogicalLine> script;
        for (int i = 0; i < source.size(); ++i) {
            script.append(AstBuilder::build(source.at(i), ScriptPosition(QStringLiteral("t.ERB"), i, 0), resolve));
        }
        table.loadScript(QStringLiteral("t"), script);
        table.markLoadComplete();

        const QList<QString>& warns = table.parseWarnings();
        const QString joined = warns.join(QLatin1Char('\n'));
        check(table.parseWarningCount() >= 4,
              QString("校验告警 >= 4（实得 %1）").arg(table.parseWarningCount()));
        check(joined.contains(QStringLiteral("STRLENS")), "包含 STRLENS 类型告警");
        check(joined.contains(QStringLiteral("ABS")), "包含 ABS 参数过少告警");
        check(joined.contains(QStringLiteral("NOSUCHFUNC")), "包含未定义函数告警");
        check(joined.contains(QStringLiteral("SUMARRAY")), "包含 SUMARRAY 变量告警");
        check(!joined.contains(QStringLiteral("ABS(-1)")), "正常调用 ABS(-1) 不产生告警");
    }

    qDebug() << "\n====================================================";
    if (g_failures == 0) {
        qDebug() << "[SUCCESS] built-in function tests passed";
        return 0;
    }
    qDebug() << "[FAILURE]" << g_failures << "check(s) failed";
    return 1;
}
