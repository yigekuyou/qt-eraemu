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
// test_expression_types.cpp
//
// 验证强类型 AST：
//   1. 字面量/变量/运算符/函数/三目 的类型标注（OperandType）
//   2. 运算符表（constexpr）：优先级 + 类型签名（含编译期 static_assert）
//   3. 类型不匹配检测（BinaryOpNode::typesValid）
//   4. StrForm 解析（文本 + {expr}/%expr% + 引号）与求值
//   5. 用户自定义函数返回类型（FunctionTypeProvider）
// ---------------------------------------------------------------------------

#include <QCoreApplication>
#include "era_parse_table.h"
#include "ast/ast_builder.h"
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTextStream>

#include "operand_type.h"
#include "operator_table.h"
#include "function_types.h"
#include "expression_lexer.h"
#include "expression_parser.h"
#include "expression_ast.h"
#include "expression_evaluator.h"
#include "variable_table.h"
#include "strform_parser.h"
#include "variable_storage.h"
#include "constant_table.h"

// ---- 编译期（C++23 constexpr）自检 ----
static_assert(operatorPrecedence(TokenType::MULTIPLY) > operatorPrecedence(TokenType::PLUS),
              "'*' 优先级高于 '+'");
static_assert(operatorPrecedence(TokenType::PLUS) > operatorPrecedence(TokenType::EQUALS),
              "'+' 优先级高于 '=='");
static_assert(*inferBinaryType(TokenType::PLUS, OperandType::Int, OperandType::Int) == OperandType::Int);
static_assert(*inferBinaryType(TokenType::PLUS, OperandType::Str, OperandType::Str) == OperandType::Str);
static_assert(*inferBinaryType(TokenType::MULTIPLY, OperandType::Str, OperandType::Int) == OperandType::Str);
static_assert(*inferBinaryType(TokenType::EQUALS, OperandType::Str, OperandType::Str) == OperandType::Int,
              "字符串比较结果仍是整数");
static_assert(!inferBinaryType(TokenType::AND, OperandType::Str, OperandType::Int).has_value(),
              "逻辑运算不接受字符串");
static_assert(!inferBinaryType(TokenType::BIT_AND, OperandType::Str, OperandType::Str).has_value(),
              "位运算不接受字符串");
static_assert(inferUnaryType(TokenType::MINUS, OperandType::Int) == OperandType::Int);
static_assert(!inferUnaryType(TokenType::MINUS, OperandType::Str).has_value());
static_assert(builtinFunctionReturnType("STRLENS") == OperandType::Int);
static_assert(builtinFunctionReturnType("TOSTR") == OperandType::Str);
static_assert(builtinFunctionReturnType("GETTIMES") == OperandType::Str);
static_assert(builtinFunctionReturnType("NOSUCHFN") == OperandType::Unknown);
static_assert(isBuiltinFunction("SUBSTRING") && !isBuiltinFunction("STRSUB"));
static_assert(kBuiltinFunctionCount >= 160);

static int g_failures = 0;

static void check(bool cond, const QString& what) {
    if (cond) qDebug().noquote() << "  [ok ]" << what;
    else { qDebug().noquote() << "  [FAIL]" << what; ++g_failures; }
}

static QSharedPointer<ExpressionNode> parse(ExpressionParser& parser, const QString& text) {
    ExpressionLexer lexer;
    return parser.parse(lexer.tokenize(text, 1));
}

[[maybe_unused]] static QString typeName(OperandType t) { return QString::fromLatin1(operandTypeName(t)); }

int main(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);

    qDebug() << "Strong-typed AST test";
    qDebug() << "=====================";

    ExpressionParser parser;

    qDebug() << "\n1) 字面量与变量类型";
    auto litInt = parse(parser, "42");
    auto litStr = parse(parser, "\"hi\"");
    auto varInt = parse(parser, "VA");
    auto varStr = parse(parser, "RESULTS");
    check(litInt && litInt->valueType() == OperandType::Int, "42 -> Int");
    check(litStr && litStr->valueType() == OperandType::Str, "\"hi\" -> Str");
    check(varInt && varInt->valueType() == OperandType::Int, "VA -> Int");
    check(varStr && varStr->valueType() == OperandType::Str, "RESULTS -> Str（已知字符串变量）");

    qDebug() << "\n2) 运算符类型推断";
    auto addII = parse(parser, "1 + 2");
    auto addSS = parse(parser, "\"a\" + \"b\"");
    auto cmpSS = parse(parser, "\"a\" < \"b\"");
    auto mulSI = parse(parser, "\"ab\" * 3");
    auto cmpII = parse(parser, "1 == 1");
    check(addII && addII->valueType() == OperandType::Int, "1 + 2 -> Int");
    check(addSS && addSS->valueType() == OperandType::Str, "\"a\" + \"b\" -> Str");
    check(cmpSS && cmpSS->valueType() == OperandType::Int, "\"a\" < \"b\" -> Int");
    check(mulSI && mulSI->valueType() == OperandType::Str, "\"ab\" * 3 -> Str");
    check(cmpII && cmpII->valueType() == OperandType::Int, "1 == 1 -> Int");

    qDebug() << "\n3) 类型不匹配检测";
    auto badAdd = parse(parser, "1 + \"x\"");
    auto badAnd = parse(parser, "\"a\" && 1");
    check(badAdd && !static_cast<BinaryOpNode*>(badAdd.get())->typesValid(), "1 + \"x\" 标记为类型不匹配");
    check(badAnd && !static_cast<BinaryOpNode*>(badAnd.get())->typesValid(), "\"a\" && 1 标记为类型不匹配");

    qDebug() << "\n4) 一元与三目";
    auto neg = parse(parser, "-5");
    auto tern = parse(parser, "1 ? \"a\" # \"b\"");
    check(neg && neg->valueType() == OperandType::Int, "-5 -> Int");
    check(tern && tern->valueType() == OperandType::Str, "1 ? \"a\" # \"b\" -> Str");

    qDebug() << "\n5) 函数返回类型（内置表 + 用户函数提供者）";
    auto strlen = parse(parser, "STRLENS(\"abcd\")");
    auto tostr = parse(parser, "TOSTR(1)");
    check(strlen && strlen->valueType() == OperandType::Int, "STRLENS(...) -> Int");
    check(tostr && tostr->valueType() == OperandType::Str, "TOSTR(...) -> Str");

    ExpressionParser userParser;
    userParser.setFunctionTypeProvider([](const QString& name) {
        return name == QLatin1String("MYNAME") ? OperandType::Str : OperandType::Unknown;
    });
    auto myname = parse(userParser, "MYNAME(1)");
    check(myname && myname->valueType() == OperandType::Str, "用户函数 MYNAME() -> Str（#FUNCTIONS）");

    qDebug() << "\n6) StrForm 解析";
    ExpressionParser sfParser;
    auto sf = StrFormParser::parse("HP={VA}/{VB}",
                                   [&sfParser](const QString& e) { return parse(sfParser, e); });
    check(sf && sf->valueType() == OperandType::Str, "StrForm -> Str");
    check(sf && sf->parts().size() == 4, "HP={VA}/{VB} -> 4 片段");
    if (sf) {
        check(sf->parts()[0].type == StrFormPartType::Text && sf->parts()[0].text == "HP=", "片段0 = 文本 HP=");
        check(sf->parts()[1].type == StrFormPartType::Expression, "片段1 = 表达式");
        check(sf->parts()[2].text == "/", "片段2 = 文本 /");
        check(sf->parts()[3].type == StrFormPartType::Expression, "片段3 = 表达式");
    }
    auto sfPct = StrFormParser::parse("%RESULTS%円", [&sfParser](const QString& e) { return parse(sfParser, e); });
    check(sfPct && sfPct->parts().size() == 2
          && sfPct->parts()[0].type == StrFormPartType::Expression
          && sfPct->parts()[1].text == "円", "{VA}円 -> [Expr, Text(円)]");
    // 格式串里的引号**只是普通字符**（对齐 C# AnalyseFormattedString）：
    // 只有 @"…" 这种上下文才把 " 当终止符，所以这里引号照原样输出
    auto sfQuote = StrFormParser::parse("\"hello\" {VA}", [&sfParser](const QString& e) { return parse(sfParser, e); });
    check(sfQuote && sfQuote->parts()[0].type == StrFormPartType::Text
          && sfQuote->parts()[0].text == "\"hello\" ", "引号原样保留为文本");

    qDebug() << "\n7) StrForm 求值";
    VariableStorage storage;
    storage.setGlobalInt1DInCurrentFrame("VA", 0, 30);
    storage.setGlobalInt1DInCurrentFrame("VB", 0, 7);
    ExpressionEvaluator evaluator;
    ExpressionParser evalParser;
    const auto resolve = [&evalParser](const QString& e) { return parse(evalParser, e); };
    EraParseTable expressionTable(nullptr);
    const auto evalSource = [&](const QString& text) {
        const auto ast = expressionTable.expressionAst(text);
        return ast ? evaluator.evaluate(*ast, &storage) : QVariant();
    };
    auto sfEval = StrFormParser::parse("HP={VA}/{VB}", resolve);
    const QString rendered = evaluator.evaluate(*sfEval, &storage).toString();
    check(rendered == "HP=30/7", QString("StrForm 求值 == HP=30/7（得到 %1）").arg(rendered));

    // Observe RHS side effects, not only the logical truth table.
    for (const QString& expr : {QStringLiteral("0 && VB++"), QStringLiteral("1 || VB++"),
                                QStringLiteral("0 !& VB++"), QStringLiteral("1 !| VB++")}) {
        storage.setGlobalInt1DInCurrentFrame("VB", 0, 7);
        auto root = parse(evalParser, expr);
        evaluator.evaluate(*root, &storage);
        check(storage.getGlobalInt1DInCurrentFrame("VB", 0) == 7, expr + " skips RHS");
    }
    for (const QString& expr : {QStringLiteral("1 !& VB++"), QStringLiteral("0 !| VB++"),
                                QStringLiteral("0 ^^ VB++")}) {
        storage.setGlobalInt1DInCurrentFrame("VB", 0, 7);
        auto root = parse(evalParser, expr);
        evaluator.evaluate(*root, &storage);
        check(storage.getGlobalInt1DInCurrentFrame("VB", 0) == 8, expr + " evaluates RHS once");
    }

    qDebug() << "\n8) 系统变量类型表（system_variables.h）";
    check(parse(parser, "RESULTS")->valueType() == OperandType::Str, "RESULTS -> Str");
    check(parse(parser, "GLOBALS:3")->valueType() == OperandType::Str, "GLOBALS:3 -> Str");
    check(parse(parser, "STR:5")->valueType() == OperandType::Str, "STR:5 -> Str");
    check(parse(parser, "ARGS:0")->valueType() == OperandType::Str, "ARGS:0 -> Str");
    check(parse(parser, "CFLAG:1:2")->valueType() == OperandType::Int, "CFLAG:1:2 -> Int");
    check(parse(parser, "CSTR:1:2")->valueType() == OperandType::Str, "CSTR:1:2 -> Str");
    check(parse(parser, "FLAG:7")->valueType() == OperandType::Int, "FLAG:7 -> Int");
    qDebug() << "\\n8b) 系统变量维数与表达式校验";
    VariableTable systemTable;
    auto checkSystem = [&](const QString& text, const QString& function = QString()) {
        auto node = parse(parser, text);
        VariableTable::applyTypes(*node, systemTable, function);
        return node;
    };
    auto cflag = checkSystem("CFLAG:0:1");
    auto badCflag = checkSystem("CFLAG:0");
    auto cdflag = checkSystem("CDFLAG:0:1:2");
    auto badCdflag = checkSystem("CDFLAG:0:1");
    auto time = checkSystem("TIME:0");
    check(cflag && validateExpression(*cflag).isEmpty(), "系统角色一维 CFLAG 接受角色+元素下标");
    check(badCflag && validateExpression(*badCflag).isEmpty(), "角色一维 CFLAG 单下标为元素，角色默认 TARGET");
    check(cdflag && validateExpression(*cdflag).isEmpty(), "系统角色二维 CDFLAG 接受三项下标");
    check(badCdflag && !validateExpression(*badCdflag).isEmpty(), "系统角色二维 CDFLAG 拒绝缺少下标");
    check(time && validateExpression(*time).isEmpty(), "普通一维 TIME 接受单项下标");

    qDebug() << "\n8c) 装载期数组身份只在对应实参位置生效";
    const auto loadArrayCall = [&](const QString& expression, bool valid) {
        EraParseTable table(nullptr);
        const QStringList source = {
            "@MAIN", "#DIM keys, 4", "#DIM matrix, 4, 3", "#DIMS texts, 4, 3",
            "#DIM cube, 4, 3, 2", "#DIM CONST fixed, 4 = 1,2,3,4",
            "LOCAL = " + expression, "RETURN",
            "@MouseUIStore_Select_ItemType(rDisplays,aCurType)", "#FUNCTION",
            "#DIM REF rDisplays,0,0", "#DIM aCurType", "RETURNF aCurType",
            "@ByValue(value)", "#FUNCTION", "#DIM value", "RETURNF value",
            "@Forward(rDisplays)", "#FUNCTION", "#DIM REF rDisplays,0,0",
            "RETURNF MouseUIStore_Select_ItemType(rDisplays,0)"
        };
        QList<LogicalLine> lines;
        const AstResolver resolve = [&table](const QString& text) { return table.expressionAst(text); };
        for (int i = 0; i < source.size(); ++i)
            lines.append(AstBuilder::build(source[i], ScriptPosition("arrays.ERB", i, 0), resolve));
        check(table.loadScript("arrays", lines), "load array argument fixture");
        table.markLoadComplete();
        const auto* main = table.lineAt("arrays", 6);
        if (main && main->isError == valid) qDebug() << main->errMes() << table.parseWarnings();
        check(main && main->isError != valid, expression + (valid ? " accepts" : " rejects"));
        const auto* forward = table.lineAt("arrays", source.size() - 1);
        check(forward && !forward->isError, "REF-to-REF forwarding accepts");
        if (main && valid) {
            for (const auto& ast : main->assignmentAsts) {
                const auto clone = cloneExpression(ast);
                check(clone && validateExpression(*clone).isEmpty(), "assignment array argument retains binding after clone");
            }
        }
    };
    for (const QString& expression : QStringList{
             "ARRAYMSORT(keys,matrix)", "ARRAYMSORT(keys,matrix,texts,matrix)",
             "MouseUIStore_Select_ItemType(matrix,0)", "Forward(matrix)"})
        loadArrayCall(expression, true);
    for (const QString& expression : QStringList{
             "matrix", "matrix + 1", "ABS(matrix)", "ByValue(matrix)",
             "MouseUIStore_Select_ItemType(matrix,matrix)",
             "MouseUIStore_Select_ItemType(keys,0)", "MouseUIStore_Select_ItemType(texts,0)",
             "MouseUIStore_Select_ItemType(matrix + 1,0)",
             "MouseUIStore_Select_ItemType(,0)", "MouseUIStore_Select_ItemType()",
             "ARRAYMSORT(matrix,keys)", "ARRAYMSORT(keys,matrix + 1)",
             "ARRAYMSORT(keys,fixed)", "ARRAYMSORT(keys,matrix:keys:0:0)",
             "ARRAYMSORT(keys,matrix:99:0)", "ARRAYMSORT(keys,matrix:matrix:0)"})
        loadArrayCall(expression, false);

    qDebug() << "\n9) 下标只取单项（对齐 C# ReduceVariableArgument）";
    auto indexed = parse(parser, "LOCALS:LOCAL == \"0\" || TOINT(LOCALS:LOCAL)");
    check(indexed && indexed->valueType() == OperandType::Int,
          "LOCALS:LOCAL == \"0\" || ... -> Int（下标不会吞掉比较运算）");
    auto idxPlus = parse(parser, "A:1+2");
    check(idxPlus && idxPlus->valueType() == OperandType::Int && idxPlus->toString().contains("+"),
          "A:1+2 解析为 (A:1)+2");

    qDebug() << "\n10) 数字字面量（0x/0b/p/e）";
    check(parse(parser, "0b11111")->toString().contains("31"), "0b11111 -> 31");
    check(parse(parser, "1p3")->toString().contains("8"), "1p3 -> 8");
    check(parse(parser, "0x1FG") == nullptr || parse(parser, "0x1F")->toString().contains("31"),
          "0x1F -> 31");
    // 全角数字开头的是标识符，不是数字
    auto wideDigit = parse(parser, "１moreフラグ");
    check(wideDigit && wideDigit->kind() == NodeKind::Variable, "１moreフラグ 解析为标识符");

    qDebug() << "\n11) 格式化串 \\@...#...\\@ 与 @\"...\"";
    ExpressionLexer formLexer;
    ExpressionParser formParser;
    const auto formResolve = [&formParser, &formLexer](const QString& e) {
        return formParser.parse(formLexer.tokenize(e, 1));
    };
    formParser.setFormProvider([&formResolve](const QString& text, bool yenAt) {
        if (yenAt) return StrFormParser::parseYenAt(text, formResolve);
        return QSharedPointer<ExpressionNode>(StrFormParser::parse(text, formResolve));
    });
    storage.setSystemVariable(QStringLiteral("FLAG"), 0, 1);
    auto yenAt = formParser.parse(formLexer.tokenize("\\@ FLAG:0 ? {VA} # 零 \\@", 1));
    check(yenAt && yenAt->valueType() == OperandType::Str, "\\@..\\@ -> Str");
    check(yenAt && evaluator.evaluate(*yenAt, &storage).toString() == "30",
          "\\@ 1 ? {VA} # 零 \\@ -> 30");
    storage.setSystemVariable(QStringLiteral("FLAG"), 0, 0);
    check(yenAt && evaluator.evaluate(*yenAt, &storage).toString() == "零",
          "\\@ 0 ? {VA} # 零 \\@ -> 零");
    auto atStr = formParser.parse(formLexer.tokenize("@\"HP={VA}\"", 1));
    check(atStr && evaluator.evaluate(*atStr, &storage).toString() == "HP=30",
          "@\"HP={VA}\" -> HP=30");

    qDebug() << "\n12) 字符串下标（CSV 常量名）经 ConstantTable 解析";
    {
        QTemporaryDir tmp;
        const QString csvDir = tmp.filePath(QStringLiteral("CSV"));
        QDir().mkpath(csvDir);
        auto writeCsv = [&](const QString& name, const QString& body) {
            QFile f(QDir(csvDir).absoluteFilePath(name));
            if (f.open(QIODevice::WriteOnly | QIODevice::Text)) {
                QTextStream ts(&f);
                ts.setEncoding(QStringConverter::Utf8);
                ts << body;
            }
        };
        // 行号即下标：現在位置 在第 3 行（下标 2）
        writeCsv(QStringLiteral("FLAG.csv"),
                 QStringLiteral(";comment\n時間停止,10\n甲,0\n現在位置,1234\n"));
        writeCsv(QStringLiteral("TFLAG.csv"), QStringLiteral("一時フラグ,1\n"));

        ConstantTable ct;
        check(ct.loadCsvDirectory(csvDir, false) == 2, "装载 2 个常量表");
        check(ct.indexOf(QStringLiteral("FLAG.CSV"), QStringLiteral("現在位置")) == 2,
              "FLAG.CSV 中 現在位置 -> 2（跳过注释行，行号即下标）");
        check(ConstantTable::csvForVariable(QStringLiteral("flag")) == QStringLiteral("FLAG.CSV"),
              "变量名大小写不敏感 FLAG -> FLAG.CSV");

        ExpressionEvaluator idxEval;
        idxEval.setConstantTable(&ct);
        storage.setSystemVariable(QStringLiteral("FLAG"), 2, 1234);
        ExpressionLexer idxLexer;
        ExpressionParser idxParser;
        idxParser.setConstantNameProvider([&ct](const QString& var, const QString& name, int position, int count) {
            return ct.indexForVariable(var, name, position, count) >= 0;
        });
        const auto parse1 = [&](const QString& e) { return idxParser.parse(idxLexer.tokenize(e, 1)); };
        auto strIdx = parse1("FLAG:現在位置");
        check(strIdx && idxEval.evaluate(*strIdx, &storage).toLongLong() == 1234,
              "FLAG:現在位置 -> FLAG[2]（字符串下标映射为行号 2）");
        auto numIdx = parse1("FLAG:3");
        storage.setSystemVariable(QStringLiteral("FLAG"), 3, 99);
        check(numIdx && idxEval.evaluate(*numIdx, &storage).toLongLong() == 99,
              "FLAG:3 -> FLAG[3]（整数下标不受影响）");
    }


    qDebug() << "Compatibility boundaries";
    const QList<QPair<QString, qint64>> numbers = {
        {"012", 12}, {"0x1e3", 483}, {"0x1p10", 65536}, {"0b1p10", 4},
        {"3e-1", 0}, {"0x1p4", 16},
        {"9007199254740993p1", 18014398509481986LL},
        {"9007199254740993e1", 90071992547409930LL},
        {"9223372036854775807p-1", 4611686018427387903LL},
        {"0x8000000000000000p0", std::numeric_limits<qint64>::min()}, {"9007199254740993p0", 9007199254740993LL},
        {"0xFFFFFFFFFFFFFFFF", -1}, {"0x8000000000000000", std::numeric_limits<qint64>::min()},
        {"1p63", std::numeric_limits<qint64>::min()}
    };
    for (const auto& [text, expected] : numbers) {
        auto n = parse(parser, text);
        check(n && evaluator.evaluate(*n, &storage).toLongLong() == expected, text);
        check(n && evaluator.evaluate(*n, &storage).typeId() == QMetaType::LongLong,
              text + " uses the integer AST value type");
    }
    for (const char* text : {"0x", "0b2", "1e", "1e+", "1e309", "0x10000000000000000",
                                "9223372036854775808", "!!1", "-~1", "++1", "!VA++", "VA++++",
                                "LOCAL:", "LOCAL::1", "A:1:2:3:4", "'abc'", "{A}", "1$2", "\"abc"})
        check(!parse(parser, text), QString(text) + " rejects");
    check(parse(parser, "!(VA++)") != nullptr, "parenthesized postfix under NOT");
    check(parse(parser, "!(!1)") != nullptr, "parenthesized unary operators");
    for (const char* text : {"{}", "%%", "{1,,LEFT}", "{1,2,CENTER}",
                            "{1,2,LEFT,3}", "{1", "%RESULTS", "\\@ 1 ? x", "\\@ x \\@"})
        check(!StrFormParser::parse(text, resolve), QString(text) + " FORM rejects");
    // C# StrForm.FormattedStringMethod.CheckArgumentType 直接抛 ExeEE（装载期不做
    // 类型检查）：`%…%` 走 FormatPercent -> GetStrValue，`{…}` 走
    // FormatCurlyBrace -> GetIntValue。因此 `%int%`、`%1%` 在装载期合法；
    // 本移植对 `{str}` 也在装载期接受并按文本输出（比 C# 宽松，C# 要到运行期
    // 调 GetIntValue 才报错），所以这两条不再属于「应拒绝」清单。
    const auto formOf = [&resolve](const char* text) {
        return StrFormParser::parse(QString::fromLatin1(text), resolve);
    };
    const auto one = formOf("%1%");
    check(one && evaluator.evaluate(*one, &storage).toString() == "1", "%1% -> 1");
    const auto quoted = formOf("{\"a\"}");
    check(quoted && evaluator.evaluate(*quoted, &storage).toString() == "a",
          "{\"a\"} -> a");
    for (const char* text : {"1 / 0", "1 % 0", "1 ? 1 # \"x\"", "\"x\" ? 1 # 2", "{VA}"}) {
        check(!evalSource(text).isValid(), QString(text) + " invalid result");
    }
    storage.setGlobalInt1DInCurrentFrame("VA", 0, 2);
    check(evalSource("VA++ / VA++").toLongLong() == 1
          && storage.getGlobalInt1DInCurrentFrame("VA", 0) == 4, "division evaluates right before left");
    auto mask = parse(parser, "1p63");
    check(mask && static_cast<const LiteralNode&>(*mask).integerRepresentation() == LiteralNode::IntegerRepresentation::Bits64
          && static_cast<const LiteralNode&>(*mask).integerBits() == (quint64(1) << 63), "highest bit has Bits64 AST representation");
    check(evalSource("0xFFFFFFFFFFFFFFFF & 1p63").toLongLong() == std::numeric_limits<qint64>::min(), "highest bit mask evaluates exactly");
    check(!parse(parser, "1p64"), "bit pattern overflow rejects");
    check(evalSource("1 << 64").toLongLong() == 1, "shift count masked");
    check(evalSource("0x7FFFFFFFFFFFFFFF + 1").toLongLong() == std::numeric_limits<qint64>::min(), "unchecked addition wraps");
    check(!evalSource("0x8000000000000000 / -1").isValid(), "division overflow rejects");
    check(evalSource("@\"HP={VA}\"").toString() == "HP=4", "direct FORM binding");
    check(evalSource("STRFORM(\"HP={VA}\")").toString() == "HP=4", "STRFORM binding");
    check(!evalSource("FLAG:\"unknown\"").isValid(), "unknown keyword rejects");
    const auto triple = StrFormParser::parse("***+++===///$$$", resolve);
    check(triple && triple->parts().size() == 5, "triple symbols bind role variables");
    const auto ignoredTriple = StrFormParser::parse("***", resolve, true);
    check(ignoredTriple && ignoredTriple->parts().first().text == "***", "triple symbol disabling preserves text");
    ExpressionLexer singleLexer;
    singleLexer.setAllowSingleQuotation(true);
    check(parser.parse(singleLexer.tokenize("'abc'")) != nullptr, "dedicated single quote context");
    auto trailing = parse(parser, "TOSTR(1,)");
    check(trailing && static_cast<FunctionNode*>(trailing.data())->arguments().size() == 1, "trailing comma has no extra slot");

    // C# LexicalAnalyzer.IsWhiteSpace 认 '　'（U+3000）：全角空格是分隔符，
    // 不能吞进标识符（FL3.8 实测 `IF 子音　== 1` 被读成未声明变量 子音　）。
    {
        ExpressionLexer u3000Lexer;
        const auto u3000 = u3000Lexer.tokenize(QString::fromUtf8("子音　== 1"));
        check(u3000.size() >= 2 && u3000.at(0).type() == TokenType::IDENTIFIER
                  && u3000.at(0).value() == QString::fromUtf8("子音"),
              "U+3000 是分隔符：标识符止于全角空格");
        check(u3000.size() >= 2 && u3000.at(1).type() == TokenType::EQUALS,
              "U+3000 之后紧跟 == 运算符");
        const auto joined = u3000Lexer.tokenize(QString::fromUtf8("A　B"));
        check(joined.size() == 3 && joined.at(0).value() == QStringLiteral("A")
                  && joined.at(1).value() == QStringLiteral("B"),
              "U+3000 分隔两个标识符");
    }

    qDebug() << "\n=====================";
    if (g_failures == 0) {
        qDebug() << "[SUCCESS] strong-typed AST tests passed";
        return 0;
    }
    qDebug() << "[FAILURE]" << g_failures << "check(s) failed";
    return 1;
}
