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
// test_extension_registry.cpp —— 扩展注册类（ExtensionRegistry）单测
//
// 对应扩展机制重构（复杂度由注册类承担，扩展只调注册类的简单函数）：
//   1. fail-fast：核心名（kBuiltinFunctions）拒绝注册 —— 扩展不得覆盖核心
//   2. first-wins：同名重复注册拒绝（后注册者不生效）
//   3. 桩：只登记名字 -> 「留痕一次 + 跳过」（对齐 EE 的容错语义）
//   4. C++ 重载：reg(name) / reg(name, 实现) 同名不同参数
//   5. AST 适配器插入 AST：declareFormArg 声明 -> AstBuilder 按格式串解析实参
//      （PUTFORM 声明由注册类构造时登记；ast_builder 零函数名）
//   6. 引擎集成：EE 扩展默认全启用（注册类构造时装入，EE 头只在注册类里
//      被实现 —— 本测试不直接放置 ee_extension.h），扩展语句（普通语句形态）
//      在 executeInstruction 尾部真正分发
//   7. PUTFORM 执行语义：StrForm 实参 -> SAVEDATA_TEXT 累加
// ---------------------------------------------------------------------------

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QString>
#include <QStringList>

#include <algorithm>

#include "ast/logical_line.h"
#include "ast/expression_lexer.h"
#include "ast/expression_parser.h"
#include "ast/expression_evaluator.h"
#include "ast/function_types.h"
#include "ast/ast_builder.h"
#include "ast/system_variables.h"
#include "constant_table.h"
#include "variable_config.h"
#include "process_state.h"
#include "era_parse_table.h"
#include "variable_storage.h"
#include "execution_engine.h"
#include "script_runner.h"
#include "extension_ast_adapter.h"
#include "extension_catalog.h"
#include "extension_context.h"
#include "extension_dispatcher.h"
#include "extension_registry.h"
#include "print_template.h"
#include "console_backend.h"

static int g_failed = 0;

static void check(bool ok, const QString& what) {
    if (ok) qDebug() << "  [PASS]" << what;
    else { ++g_failed; qDebug() << "  [FAIL]" << what; }
}

// ---------------------------------------------------------------------------
// 测试夹具：扩展体系的组件（生产顺序 = Context -> Ast -> Registry -> Dispatcher）
//   installCatalog=true 等价于引擎装配（ExtensionCatalog::install）。
//   裸构造 = 空注册表（不含任何内置扩展），用于 fail-fast / first-wins 单测。
// ---------------------------------------------------------------------------
struct ExtHost {
    ExtensionContext ctx;
    ExtensionAstAdapter ast;
    ExtensionRegistry registry{ast};
    ExtensionDispatcher dispatcher{registry, ctx};
    explicit ExtHost(bool installCatalog = false) {
        if (installCatalog) ExtensionCatalog::install(registry, ast, ctx);
    }
};

// 表达式 -> AST（供 validateBuiltinCall 的参数构造）
static QSharedPointer<ExpressionNode> parseExpr(const QString& text) {
    ExpressionLexer lexer;
    ExpressionParser parser;
    return parser.parse(lexer.tokenize(text, 1));
}

static const BuiltinFunctionSpec& builtinSpec(const char* name) {
    const BuiltinFunctionSpec* s = findBuiltinFunction(name);
    Q_ASSERT(s != nullptr);
    return *s;
}

int main(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);

    qDebug() << "ExtensionRegistry test";
    qDebug() << "======================";

    // ---- 1) fail-fast：核心名拒绝注册（Xorg: 核心段保留）----
    // 注：SPLIT 的实参形态特殊（第3引数是裸数组变量），分发已放回注册类
    // （构造函数 reg 带实现）；kBuiltinFunctions 表里的名字由 fail-fast
    // 保护 —— 扩展不得覆盖。
    qDebug() << "\n1) fail-fast 拒绝核心名";
    {
        ExtHost host;
        ExtensionRegistry& ext = host.registry;
        ext.reg(QStringLiteral("PUTFORM"));
        check(!host.dispatcher.runStatement(QStringLiteral("PUTFORM"), LogicalLine()),
              "核心名 PUTFORM 不登记为扩展语句（否则会遮蔽核心实现）");
        ext.reg(QStringLiteral("FIND_CHARADATA"),
                [](const LogicalLine&, const QList<Operand>&) { return true; });
        check(!host.dispatcher.runStatement(QStringLiteral("FIND_CHARADATA"), LogicalLine()),
              "核心名 FIND_CHARADATA 不登记（带实现同样拒）");
    }

    // ---- 2) first-wins：同名重复注册拒绝 ----
    qDebug() << "\n2) first-wins";
    {
        ExtHost host;
        ExtensionRegistry& ext = host.registry;
        int calls = 0;
        ext.reg(QStringLiteral("MYEXT"),
                [&calls](const LogicalLine&, const QList<Operand>&) { ++calls; return true; });
        ext.reg(QStringLiteral("MYEXT"));   // 重复 -> 拒绝（first-wins）
        LogicalLine line;
        line.functionName = "MYEXT";
        check(host.dispatcher.runStatement("MYEXT", line), "runStatement 命中实现");
        check(calls == 1, "重复注册不覆盖（calls == 1）");
        check(!host.dispatcher.runStatement("UNKNOWN", line), "未命中返回 false（调用方落通用路径）");
    }

    // ---- 3) 语句扩展异常：实现异常与缺失 AST 都必须回到 runtimeError ----
    qDebug() << "\n3) 语句扩展异常边界";
    {
        ExtHost host;
        QStringList errors;
        host.ctx.runtimeError = [&errors](const QString& message) { errors.append(message); };
        host.registry.reg(QStringLiteral("THROW_STMT"),
            [](const LogicalLine&, const QList<Operand>&) -> bool {
                throw std::runtime_error("statement failure");
            });
        LogicalLine line;
        line.functionName = QStringLiteral("THROW_STMT");
        check(host.dispatcher.runStatement(QStringLiteral("THROW_STMT"), line), "语句扩展异常被消费");
        check(errors == QStringList{QStringLiteral("statement failure")},
              "语句实现异常经 runtimeError 回传");

        host.registry.regExpr(QStringLiteral("NEEDS_AST"), OperandType::Int, 1, 1,
            [](const QList<QVariant>&, const QList<const ExpressionNode*>&, QVariant&) -> bool {
                return true;
            });
        LogicalLine missingAst;
        missingAst.functionName = QStringLiteral("NEEDS_AST");
        missingAst.arguments.append(Operand(QStringLiteral("1")));
        check(host.dispatcher.runStatement(QStringLiteral("NEEDS_AST"), missingAst),
              "缺失 AST 的扩展语句被消费");
        check(errors.size() == 2 && errors.last().contains(QStringLiteral("load-time AST")),
              "缺失 AST 经 runtimeError 回传");
    }

    // ---- 4) 桩：只登记名字 -> 留痕一次 + 跳过 ----
    qDebug() << "\n4) 桩（reg 只登记名字）";
    {
        ExtHost host;
        ExtensionRegistry& ext = host.registry;
        ext.reg(QStringLiteral("MYSTUB"));
        LogicalLine line;
        line.functionName = "MYSTUB";
        line.position = ScriptPosition("t.ERB", 1, 1);
        check(host.dispatcher.runStatement("MYSTUB", line), "桩：跳过并 return true");
        check(host.dispatcher.runStatement("MYSTUB", line), "桩：第二次同样跳过（留痕去重）");
    }

    // ---- 5) 全局声明目录：重复装配只能幂等，不能覆盖 ----
    qDebug() << "\n5) 全局声明目录 first-wins";
    {
        ExtHost first;
        first.ast.declareVariable(QStringLiteral("LOCAL_EXT_VAR"), OperandType::Int, 7);
        first.ast.declareNameTable(QStringLiteral("LOCAL_BASE"), QStringLiteral("FIRST.CSV"));
        first.ast.widenCoreArgs(QStringLiteral("GCLEAR"), 2, 6);
        first.registry.regExpr(QStringLiteral("LOCAL_EXT_FN"), OperandType::Int, 1, 1,
            [](const QList<QVariant>&, const QList<const ExpressionNode*>&, QVariant& out) {
                out = QVariant::fromValue<qint64>(1); return true;
            });

        ExtHost second;
        second.ast.declareVariable(QStringLiteral("LOCAL_EXT_VAR"), OperandType::Str, 99);
        second.ast.declareNameTable(QStringLiteral("LOCAL_BASE"), QStringLiteral("SECOND.CSV"));
        second.ast.widenCoreArgs(QStringLiteral("GCLEAR"), 2, 8);
        second.registry.regExpr(QStringLiteral("LOCAL_EXT_FN"), OperandType::Str, 0, 0,
            [](const QList<QVariant>&, const QList<const ExpressionNode*>&, QVariant& out) {
                out = QStringLiteral("overwritten"); return true;
            });
        check(sysvar::findExtensionSystemVariable("LOCAL_EXT_VAR")->type == OperandType::Int,
              "扩展变量重复声明保持 first-wins");
        check(sysvar::extensionNameTableCsvOf("LOCAL_BASE") == "FIRST.CSV",
              "扩展名表重复声明保持 first-wins");
        check(findExtensionFunction("LOCAL_EXT_FN")->ret == OperandType::Int,
              "扩展函数签名重复声明保持 first-wins");
        int minArgs = 2, maxArgs = 2;
        mergeCoreArgWiden("GCLEAR", minArgs, maxArgs);
        check(minArgs == 2 && maxArgs == 6,
              "核心参数放宽重复声明保持 first-wins");
    }

    // ---- 6) C++ 重载：reg(name) / reg(name, fn) ----
    qDebug() << "\n6) 函数重载（同名不同参数）";
    {
        ExtHost host;
        ExtensionRegistry& ext = host.registry;
        ext.reg(QStringLiteral("OVL1"));
        ext.reg(QStringLiteral("OVL2"),
                [](const LogicalLine&, const QList<Operand>&) { return true; });
        check(AstBuilder::isKnownInstructionName(QStringLiteral("OVL1"))
                  && AstBuilder::isKnownInstructionName(QStringLiteral("OVL2")),
              "reg(name) 与 reg(name, fn) 两个重载都能登记");
        host.ast.declareFormArg(QStringLiteral("OVLFORM"));
        check(AstBuilder::isFormArgFunction("OVLFORM"), "declareFormArg 插入 AST（isFormArgFunction）");
    }

    // ---- 5) 注册类插入 AST：PUTFORM 声明 + AstBuilder 按格式串解析 ----
    qDebug() << "\n5) AST 适配器插入 AST（declareFormArg 声明）";
    {
        check(AstBuilder::isFormArgFunction("PUTFORM"),
              "PUTFORM 的 StrForm 实参形态由核心表 kCoreFormArgFunctions 登记");
        ProcessState state;
        EraParseTable table(&state);
        VariableStorage storage;
        table.setVariableStorage(&storage);
        const AstResolver resolve = [&table](const QString& e) {
            return table.expressionAst(e);
        };
        const LogicalLine line = AstBuilder::build(QStringLiteral("PUTFORM {1 + 2}日目"),
                                                   ScriptPosition("t.ERB", 1, 1), resolve);
        check(line.isFunctionCall, "PUTFORM 被定型为函数调用（形态声明来自注册类）");
        check(!line.arguments.isEmpty() && !line.arguments.first().ast.isNull(),
              "PUTFORM 实参按 StrForm 解析成 AST");
    }

    // ---- 6) 引擎集成：EE 扩展默认全启用 + 扩展语句真分发 ----
    qDebug() << "\n6) 引擎集成（默认全启用，无清单文件）";
    {
        // 目录装配（ExtensionCatalog）是唯一知道「有哪些扩展」的地方
        // （本测试不 include ee_extension.h —— 验证的正是这个性质）
        ExtHost freshHost(true);   // 装配副作用：EE 名字进入解析期声明
        check(AstBuilder::isKnownInstructionName(QStringLiteral("GETMEMORYUSAGE"))
                  && AstBuilder::isKnownInstructionName(QStringLiteral("EXISTSOUND"))
                  && AstBuilder::isKnownInstructionName(QStringLiteral("UPDATECHECK")),
              "目录装配登记 EE 扩展（测试不依赖 EE 实现头）");
        check(findBuiltinFunction("CHKVARDATA") && findBuiltinFunction("CHKGLOBALDATA")
                  && findBuiltinFunction("FIND_VARDATA"),
              "存档查询函数由核心函数表提供");

        VariableStorage storage;
        ExecutionEngine engine(&storage, nullptr);   // 构造 -> 注册类装入 EE 扩展 + 填服务
        ExpressionEvaluator evaluator;
        QTemporaryDir saves;
        check(saves.isValid(), "存档测试临时目录创建成功");
        evaluator.setSaveDirectory(saves.path());
        // setSaveDirectory 会把数据目录重置为 ../dat，夹具的显式目录须最后设置。
        evaluator.setCharacterDirectory(saves.path());
        const auto checkSave = [&](const QString& expression) {
            ExpressionLexer lexer;
            ExpressionParser parser;
            const auto call = parser.parse(lexer.tokenize(expression, 1));
            return evaluator.evaluate(*call, &storage).toLongLong();
        };
        const QString path = saves.filePath(QStringLiteral("var_probe.dat"));
        {
            QFile file(path);
            const bool opened = file.open(QIODevice::WriteOnly);
            check(opened, "损坏存档夹具打开成功");
            if (opened)
                check(file.write("corrupt") == 7, "损坏存档夹具完整写入");
        }
        check(checkSave(QStringLiteral("CHKVARDATA(\"probe\")")) == 4,
              "CHKVARDATA 损坏文件返回 ETC_ERROR，不能仅凭存在返回成功");
        QFile::remove(path);
        check(checkSave(QStringLiteral("CHKVARDATA(\"probe\")")) == 1,
              "CHKVARDATA 缺失返回 FILENOTFOUND");
        check(storage.getGlobalStr1DInCurrentFrame(QStringLiteral("RESULTS"), 0) == QStringLiteral("----"),
              "CHKVARDATA 缺失文件说明对齐 C#");
        check(checkSave(QStringLiteral("FIND_VARDATA()")) == 0,
              "FIND_VARDATA 空目录返回 0");

        // SPLIT（核心实现，引擎专用分支分发）：第3引数是裸数组变量，
        // 指令分发处命中核心分支 -> handleSplit
        // 实参在装载期归约，执行消费变量节点。
        const LogicalLine splitLine = AstBuilder::build(
            QStringLiteral("SPLIT \"a,b,c\", \",\", PARTS"),
            ScriptPosition("t.ERB", 3, 1), parseExpr);
        check(engine.executeInstruction(splitLine), "引擎：SPLIT 语句分发（核心分支命中）");
        check(storage.getGlobalStr1DInCurrentFrame(QStringLiteral("PARTS"), 0) == QStringLiteral("a"),
              "SPLIT 第 1 段写入 PARTS:0");
        check(storage.getSystemVariable(QStringLiteral("RESULT"), 0) == 3,
              "SPLIT 段数写 RESULT == 3");
    }

    // ---- 7) PUTFORM 执行语义：StrForm 实参 -> SAVEDATA_TEXT 累加 ----
    qDebug() << "\n7) PUTFORM 累加（StrForm 展开）";
    {
        VariableStorage storage;
        ExecutionEngine engine(&storage, nullptr);
        ProcessState state;
        EraParseTable table(&state);
        table.setVariableStorage(&storage);
        const AstResolver resolve = [&table](const QString& e) {
            return table.expressionAst(e);
        };
        const LogicalLine line1 = AstBuilder::build(QStringLiteral("PUTFORM {1 + 2}日目"),
                                                    ScriptPosition("t.ERB", 1, 1), resolve);
        const LogicalLine line2 = AstBuilder::build(QStringLiteral("PUTFORM 终"),
                                                    ScriptPosition("t.ERB", 2, 1), resolve);
        check(engine.executeInstruction(line1), "PUTFORM 第 1 次执行");
        check(engine.executeInstruction(line2), "PUTFORM 第 2 次执行");
        check(storage.getSystemStr(QStringLiteral("SAVEDATA_TEXT"), 0)
                  == QStringLiteral("3日目终"),
              "SAVEDATA_TEXT 累加 == 3日目终");
    }

    // ---- 8) 扩展系统变量：fork 专有 CSV 变量（EE：DAYNAME/TIMENAME/MONEYNAME）----
    // 对齐 EmueraEM+EE readme「DAY、TIME、MONEY に CSV を適用可能に … DAYNAME、
    // TIMENAME、MONEYNAME も実装」。这些变量原版 Emuera 没有，此前被写死进核心
    // （system_variables.h / variable_config.cpp / constant_table.cpp），现移到扩展。
    qDebug() << "\n8) 扩展系统变量（declareVariable / declareNameTable）";
    {
        // 原生表不再含 DAYNAME（解析期经 systemVariableTypeDyn 合并扩展表）。
        check(sysvar::systemVariableType("DAYNAME") == OperandType::Unknown,
              "原生系统变量表不含 DAYNAME（已移出核心）");

        ExtHost host(true);
        ExtensionAstAdapter& ast = host.ast;
        check(sysvar::findExtensionSystemVariable("DAYNAME") != nullptr
                  && sysvar::findExtensionSystemVariable("TIMENAME") != nullptr
                  && sysvar::findExtensionSystemVariable("MONEYNAME") != nullptr,
              "注册类构造即登记 EE 的 DAYNAME/TIMENAME/MONEYNAME");
        check(sysvar::systemVariableTypeDyn("DAYNAME") == OperandType::Str,
              "systemVariableTypeDyn(DAYNAME) == Str（扩展表合并）");
        check(sysvar::systemVariableTypeDyn("dayname") == OperandType::Str,
              "扩展变量名大小写不敏感");

        // 名表映射：基础变量（原生）-> fork 专有 CSV（DAY -> DAY.CSV）。
        check(ConstantTable::coreCsvForVariable(QStringLiteral("DAY")).isEmpty(),
              "原生名表不含 DAY（已移出核心）");
        check(ConstantTable::csvForVariable(QStringLiteral("DAY")) == QStringLiteral("DAY.CSV"),
              "csvForVariable(DAY) == DAY.CSV（扩展名表）");
        check(ConstantTable::csvForVariable(QStringLiteral("day")) == QStringLiteral("DAY.CSV"),
              "扩展名表大小写不敏感");
        check(ConstantTable::csvForVariable(QStringLiteral("CFLAG")) == QStringLiteral("CFLAG.CSV"),
              "原生名表优先（CFLAG 不被扩展覆盖）");
        check(ConstantTable::csvForVariable(QStringLiteral("DAY")) == QStringLiteral("DAY.CSV")
                  && ConstantTable::csvForVariable(QStringLiteral("TIME")) == QStringLiteral("TIME.CSV")
                  && ConstantTable::csvForVariable(QStringLiteral("MONEY")) == QStringLiteral("MONEY.CSV"),
              "注册类登记 DAY/TIME/MONEY 名表映射");

        // 默认长度：VariableConfig 兜底查扩展表（DAYNAME 一维长度 1000）。
        VariableConfig cfg;
        check(cfg.getSize1D(QStringLiteral("DAYNAME")) == 1000,
              "VariableConfig::getSize1D(DAYNAME) == 1000（扩展兜底）");
        check(cfg.getSize1D(QStringLiteral("FLAG")) == 10000,
              "原生尺寸不受影响（FLAG == 10000）");

        // fail-fast：原生系统变量 / 已映射名表拒绝注册。
        ast.declareVariable(QStringLiteral("FLAG"), OperandType::Int);
        check(sysvar::findExtensionSystemVariable("FLAG") == nullptr,
              "原生变量 FLAG 拒绝注册（fail-fast：不进扩展表）");
        ast.declareNameTable(QStringLiteral("CFLAG"), QStringLiteral("CFLAG.CSV"));
        check(ConstantTable::csvForVariable(QStringLiteral("CFLAG")) == QStringLiteral("CFLAG.CSV"),
              "核心已映射名表拒绝注册（CFLAG 仍是核心映射）");
        // first-wins：同名扩展变量拒绝重复注册。
        ast.declareVariable(QStringLiteral("DAYNAME"), OperandType::Str, 1000);
        check(sysvar::findExtensionSystemVariable("DAYNAME") != nullptr,
              "DAYNAME 首次注册生效（first-wins 不覆盖）");
    }

    // =====================================================================
    qDebug() << "\n9) 放宽核心命令的实参个数（EM 私家版拡張：GCLEAR 2/6 参）";
    {
        // 目录装配时已登记 EE 的 GCLEAR 2/6 参（argumentTypeArrayEx 第二形态）。
        ExtHost host(true);

        const auto args2 = QList<QSharedPointer<ExpressionNode>>{
            parseExpr(QStringLiteral("1")), parseExpr(QStringLiteral("2"))};
        const auto args6 = QList<QSharedPointer<ExpressionNode>>{
            parseExpr(QStringLiteral("1")), parseExpr(QStringLiteral("2")),
            parseExpr(QStringLiteral("3")), parseExpr(QStringLiteral("4")),
            parseExpr(QStringLiteral("5")), parseExpr(QStringLiteral("6"))};
        const auto args7 = QList<QSharedPointer<ExpressionNode>>{
            parseExpr(QStringLiteral("1")), parseExpr(QStringLiteral("2")),
            parseExpr(QStringLiteral("3")), parseExpr(QStringLiteral("4")),
            parseExpr(QStringLiteral("5")), parseExpr(QStringLiteral("6")),
            parseExpr(QStringLiteral("7"))};
        check(validateBuiltinCall(builtinSpec("GCLEAR"), args2).isEmpty(), "GCLEAR(2) 仍通过");
        check(validateBuiltinCall(builtinSpec("GCLEAR"), args6).isEmpty(), "GCLEAR(6) 通过（新形态）");
        check(!validateBuiltinCall(builtinSpec("GCLEAR"), args7).isEmpty(), "GCLEAR(7) 参数过多");

        // fail-fast：非核心命令拒绝放宽（判据 = 不在核心函数表里）。
        host.ast.widenCoreArgs(QStringLiteral("PLAYBGM"), 1, 2);
        check(findBuiltinFunction("PLAYBGM") == nullptr,
              "非核心命令 PLAYBGM 不在核心函数表（故拒绝放宽）");
        // first-wins：同名拒绝重复登记（区间不被改写）-> 7 参仍报「过多」。
        host.ast.widenCoreArgs(QStringLiteral("GCLEAR"), 2, 8);
        check(!validateBuiltinCall(builtinSpec("GCLEAR"), args7).isEmpty(),
              "GCLEAR 重复登记被拒（first-wins 不覆盖：7 参仍报过多）");
    }


    {
        VariableStorage storage;
        ExpressionEvaluator evaluator;
        ExecutionEngine engine(&storage);
        engine.setExpressionEvaluator(&evaluator);
        const auto load = [](const QString& text) { return AstBuilder::build(text, {}, parseExpr); };
        const auto execute = [&](const QString& text) { return engine.executeInstruction(load(text)); };
        QVariant extensionResult;
        const auto flatKey = toVariant(FlatStringValue(QStringLiteral("<b>opaque-table</b>")));
        check(engine.extensionDispatcher().runExpression("DT_CREATE", {flatKey}, {}, extensionResult)
              && extensionResult.toLongLong() == 1, "DT_CREATE accepts explicit flat text");
        check(engine.extensionDispatcher().runExpression("DT_EXIST", {flatKey}, {}, extensionResult)
              && extensionResult.toLongLong() == 1, "DT keys preserve opaque markup spelling");
        const auto flatName = toVariant(FlatStringValue(QStringLiteral("<i>column</i>")));
        check(engine.extensionDispatcher().runExpression("DT_COLUMN_ADD", {flatKey, flatName, QString("string")}, {}, extensionResult)
              && extensionResult.toLongLong() == 1, "DT column names accept flat text without rendering");
        check(execute("DT_CREATE \"ast-table\""), "DT create through AST statement path");
        check(execute("DT_COLUMN_ADD \"ast-table\", \"value\", \"string\""), "DT string column");
        storage.setLocalStr(0, "ast-table"); storage.setArgStr(0, "value");
        auto options = load("DT_COLUMN_OPTIONS LOCALS, ARGS, DEFAULT = \"first,=value\", default = \"last,=value\"");
        check(!options.argument.hasError() && options.columnDefaults().size() == 2, "ordered repeated DEFAULT ASTs");
        options.raw = "DT_COLUMN_OPTIONS raw-is-never-read";
        for (auto& operand : options.arguments) operand.raw = "invalid raw";
        check(engine.executeInstruction(options) && execute("DT_ROW_ADD \"ast-table\""), "DT options consume AST despite poisoned raw");
        evaluator.setExtensionFunctionInvoker([&](const QString& name, const QList<QVariant>& args, const QList<const ExpressionNode*>& nodes, QVariant& out) {
            return engine.extensionDispatcher().runExpression(name, args, nodes, out);
        });

        // CLOSE_COMBAT's CC_ACTOR row is the real boundary under investigation:
        // DT_* is a移植侧 extension and has no C# DataTableRowSetMethod counterpart
        // (the C# Creator.Method.cs tree contains no DT_* implementation).  The
        // C# parser/execution comparison is instead Process.ScriptProc.cs:38-43
        // and Function/ArgumentParser.cs:14-58.  This row has 22 pairs = 45
        // evaluated arguments.  Prove that the
        // complete row is accepted, then read CHARA_NAME by its generated id.
        const QString actorTable = QStringLiteral("cc-actor-regression");
        check(execute(QStringLiteral("DT_CREATE \"%1\"").arg(actorTable)),
              "CC_ACTOR regression table created");
        const QStringList actorColumns{
            QStringLiteral("CHARA_NAME"), QStringLiteral("ENEMY_TYPE"), QStringLiteral("SIDE"),
            QStringLiteral("MAX_HP"), QStringLiteral("HP"), QStringLiteral("STR"),
            QStringLiteral("MAG"), QStringLiteral("FACTION"), QStringLiteral("ATTACK"),
            QStringLiteral("DEFENCE"), QStringLiteral("ARMOR"), QStringLiteral("AGILITY"),
            QStringLiteral("CRITICAL_RATE"), QStringLiteral("CRITICAL_DAMAGE_RATE"),
            QStringLiteral("HATE_RATE"), QStringLiteral("TARGETING"), QStringLiteral("REGIST_POISON"),
            QStringLiteral("REGIST_STUN"), QStringLiteral("REGIST_BURN"), QStringLiteral("REGIST_CHARM"),
            QStringLiteral("REGIST_PANIC"), QStringLiteral("STATE")};
        check(std::all_of(actorColumns.cbegin(), actorColumns.cend(), [&](const QString& column) {
                  return execute(QStringLiteral("DT_COLUMN_ADD \"%1\", \"%2\", \"%3\"")
                                      .arg(actorTable, column, column == QStringLiteral("CHARA_NAME")
                                           ? QStringLiteral("string") : QStringLiteral("int32")));
              }),
              "CC_ACTOR regression columns created");
        QString actorRow = QStringLiteral("DT_ROW_ADD \"%1\", \"CHARA_NAME\", \"艾露\"").arg(actorTable);
        for (int i = 1; i < actorColumns.size(); ++i)
            actorRow += QStringLiteral(", \"%1\", %2").arg(actorColumns.at(i)).arg(i);
        check(execute(actorRow), "45-argument CC_ACTOR row accepted without truncation");
        const qint64 attackerDid = storage.getSystemVariable(QStringLiteral("RESULT"), 0);
        QVariant actorName;
        check(attackerDid != 0
                  && engine.extensionDispatcher().runExpression(
                         QStringLiteral("DT_CELL_GETS"),
                         {actorTable, attackerDid, QStringLiteral("CHARA_NAME"), 1}, {}, actorName)
                  && actorName.toString() == QStringLiteral("艾露"),
              "ATTACKER_DID resolves the CC_ACTOR CHARA_NAME by id");

        // Match CLOSE_COMBAT's production path: CALL CC_PRINT(TEXT) receives a FORM
        // whose DT_CELL_GETS lookup supplies the actor name, then CC_PRINT sends TEXT
        // through HTML_PRINT.  This must cross the user-function argument transporter,
        // not only evaluate the same expression directly at the print instruction.
        // C# CALL setup is Instraction.Child.cs:2237-2333; Process.State.cs:503-515
        // invokes CalledFunction.SetTransporter (Process.CalledFunction.cs:32-55).
        QList<PrintTemplate> actorPrinted;
        QObject::connect(&engine, &ExecutionEngine::consolePrintTemplate,
                         [&](const PrintTemplate& output) { actorPrinted.append(output); });
        ProcessState titleState;
        EraParseTable titleTable(&titleState);
        titleTable.setVariableStorage(&storage);
        titleTable.setExpressionEvaluator(&evaluator);
        engine.setParseTable(&titleTable);
        ScriptRunner titleRunner(&titleTable, &engine, &titleState, &storage);
        titleRunner.setExpressionEvaluator(&evaluator);
        titleRunner.setStepLimit(1000);
        QStringList titleErrors;
        QObject::connect(&titleRunner, &ScriptRunner::errorOccurred,
                         [&](const QString& message) { titleErrors.append(message); });

        const QStringList titleScript{
            QStringLiteral("@MAIN"),
            QStringLiteral("#DIM ATTACKER_DID"),
            QStringLiteral("#DIM MODE"),
            QStringLiteral("#DIMS ACTOR_TABLE"),
            QStringLiteral("#DIMS ACTOR_COLUMN"),
            QStringLiteral("#DIMS TITLE"),
            QStringLiteral("#DIMS WHOLE"),
            QStringLiteral("#DIMS EMPTY"),
            QStringLiteral("#DIMS ATTACK"),
            QStringLiteral("#DIMS FOLLOWUP"),
            QStringLiteral("ATTACKER_DID = %1").arg(attackerDid),
            QStringLiteral("MODE = 0"),
            QStringLiteral("ACTOR_TABLE '= \"cc-actor-regression\""),
            QStringLiteral("ACTOR_COLUMN '= \"CHARA_NAME\""),
            QStringLiteral("WHOLE '= \"全体\""),
            QStringLiteral("EMPTY '= \"\""),
            QStringLiteral("ATTACK '= \"攻撃\""),
            QStringLiteral("FOLLOWUP '= \"追撃\""),
            QStringLiteral("TITLE '= @\"@S:1@<%DT_CELL_GETS(\"cc-actor-regression\", ATTACKER_DID, \"CHARA_NAME\", 1)%の%EMPTY%%ATTACK%>@/S@\""),
            QStringLiteral("CALL CC_PRINT(TITLE)"),
            QStringLiteral("RETURN"),
            // Match CLOSE_COMBAT_MAIN.ERB exactly: CC_PRINT receives TEXT and
            // immediately routes it through HTML_PRINT TEXT.
            QStringLiteral("@CC_PRINT(TEXT)"),
            QStringLiteral("#DIMS TEXT"),
            QStringLiteral("#FUNCTIONS"),
            QStringLiteral("HTML_PRINT TEXT"),
            QStringLiteral("RETURN")};
        const auto titleBuilt = titleTable.buildScriptAst("cc-title", titleScript, "cc-title.ERB");
        titleTable.loadScript("cc-title", titleBuilt);
        titleTable.markLoadComplete();
        titleTable.setEntryPoint("MAIN");
        const auto titleResult = titleRunner.runToCompletion();
        QString actorText;
        if (actorPrinted.size() == 1)
            for (const auto& part : actorPrinted.at(0).parts)
                if (part.kind == PrintTemplatePart::Kind::Text) actorText += part.text;
        const bool titleOk = titleResult == ExecState::Halt
                  && actorPrinted.size() == 1
                  && actorText == QString::fromUtf8("@S:1@<艾露の攻撃>@/S@");
        if (!titleOk) {
            const LogicalLine* titleLine = titleTable.lineAt("cc-title", 18);
            const LogicalLine* printLine = titleTable.lineAt("cc-title", 24);
            qCritical() << "CC_PRINT title integration failed" << int(titleResult)
                        << actorPrinted.size() << actorText
                        << "errors=" << titleErrors
                        << "title=" << (titleLine ? titleLine->errMes() : QStringLiteral("missing"))
                        << "print=" << (printLine ? printLine->errMes() : QStringLiteral("missing"));
        }
        check(titleOk, "CC_PRINT user-function path keeps actor name through HTML_PRINT");

        const auto result = parseExpr("DT_CELL_GETS(\"ast-table\", 0, \"value\")");
        check(result && evaluator.evaluate(*result, &storage).toString() == "last,=value", "last repeated DEFAULT wins and punctuation stays string data");
        check(execute("DT_COLUMN_ADD \"ast-table\", \"number\", \"int8\""), "DT numeric column");

        // 省略实参必须**占位**（回归：FL3.8 战斗界面属性全 0）。
        // 语句形态 `DT_SELECT "T", 过滤, , 目标` 是 4 参（写目标数组）形态；
        // 拍平时连续逗号之间没有操作数，旧实现把这些空位并掉 → 变成 3 参形态
        // （写 RESULT），目标变量恒为 0。FL3.8 的
        // `DT_SELECT "CHARA_STATUS", @"CHARA_ID = {CHARA_ID}",, IDX` 因此让
        // 随后的 `DT_CELL_GET("CHARA_STATUS", IDX, "ATTACK", 1)` 按 id=0 取到空行。
        check(execute("DT_CREATE \"ref-table\""), "DT create for omitted-arg regression");
        check(execute("DT_COLUMN_ADD \"ref-table\", \"key\", \"int32\""), "int column for omitted-arg regression");
        check(execute("DT_ROW_ADD \"ref-table\", \"key\", 7"), "row for omitted-arg regression");
        storage.setLocalInt(0, 0);
        check(execute("DT_SELECT \"ref-table\", \"key = 7\", , LOCAL") && storage.getLocalInt(0) != 0,
              "省略第 3 实参的语句形态仍按 4 参写目标变量（旧实现退化成写 RESULT）");
        storage.setLocalInt(0, 0);
        check(execute("DT_SELECT \"ref-table\", \"key = 7\", \"key ASC\", LOCAL")
                  && storage.getLocalInt(0) != 0,
              "显式排序串的语句形态写目标变量（对照）");
        storage.setLocalInt(0, 0);
        check(execute("DT_SELECT \"ref-table\", , , LOCAL") && storage.getLocalInt(0) != 0,
              "首两个实参都省略（过滤/排序为空）仍写目标变量");
        storage.setLocalInt(0, 0);
        check(execute("DT_SELECT \"ref-table\", , \"key ASC\", LOCAL")
                  && storage.getLocalInt(0) != 0,
              "只省略过滤实参时排序和目标仍按原位置解析");
        storage.setLocalInt(0, 0);
        check(execute("DT_SELECT \"ref-table\", \"key = 7\",,LOCAL")
                  && storage.getLocalInt(0) != 0,
              "无空格连续逗号仍保留省略实参位置");
        check(execute("DT_SELECT \"ref-table\", \"key = 7\",")
                  && storage.getSystemVariable(QStringLiteral("RESULT"), 0) == 1,
              "行尾多余逗号不制造额外省略实参");

        check(execute("DT_CREATE \"comma,table\"")
                  && execute("DT_COLUMN_ADD \"comma,table\", \"key\", \"int32\"")
                  && execute("DT_ROW_ADD \"comma,table\", \"key\", 7")
                  && execute("DT_SELECT \"comma,table\", , , LOCAL")
                  && storage.getLocalInt(0) != 0,
              "引号内逗号不被当作参数分隔符");

        storage.setLocalInt(0, 3);
        check(execute("DT_COLUMN_OPTIONS \"ast-table\", \"number\", DEFAULT = MAX(1, 2), DEFAULT = LOCAL++"),
              "DEFAULT nested comma expression compiles during loading");
        check(storage.getLocalInt(0) == 4 && execute("DT_ROW_ADD \"ast-table\""), "DEFAULT index-free expression side effect occurs once");
        QVariant numeric;
        engine.extensionDispatcher().runExpression("DT_CELL_GET", {QString("ast-table"), 1, QString("number")}, {}, numeric);
        check(numeric.toLongLong() == 3, "ordered numeric DEFAULT value retained");
        QString extensionError;
        engine.extensionContext().runtimeError = [&extensionError](const QString& message) {
            extensionError = message;
        };
        check(execute("DT_COLUMN_OPTIONS \"ast-table\", \"number\", DEFAULT = \"string\"")
                  && extensionError.contains(QStringLiteral("type mismatch")),
              "DEFAULT type mismatch reports execution error");
        for (const QString& text : QStringList{
            "DT_COLUMN_OPTIONS \"t\", \"c\", OTHER = 1",
            "DT_COLUMN_OPTIONS \"t\", \"c\", DEFAULT =",
            "DT_COLUMN_OPTIONS 1, \"c\", DEFAULT = 1",
            "DT_COLUMN_OPTIONS \"t\", \"c\""}) {
            const auto bad = load(text);
            check(bad.isError || bad.argument.hasError(), "bad DEFAULT syntax diagnosed at load time: " + text);
        }
        extensionError.clear();
        auto missing = load("DT_COLUMN_OPTIONS \"ast-table\", \"value\", DEFAULT = 1");
        missing.mutableColumnDefaults()[0].clear();
        check(engine.executeInstruction(missing)
                  && extensionError.contains(QStringLiteral("Missing DT_COLUMN_OPTIONS AST")),
              "missing DEFAULT AST reports execution error");


    }

    // XML 的 RefString 是单个数组元素引用；所有修改命令都应回写同一元素。
    {
        VariableStorage storage;
        ExpressionEvaluator evaluator;
        ExecutionEngine engine(&storage);
        engine.setExpressionEvaluator(&evaluator);
        engine.extensionContext().assignVariable = [&](const ExpressionNode& target, const QVariant& value) {
            return evaluator.assignNodeValue(target, &storage, nullptr, value);
        };
        evaluator.setExtensionFunctionInvoker(
            [&](const QString& name, const QList<QVariant>& args,
                const QList<const ExpressionNode*>& nodes, QVariant& out) {
                return engine.extensionDispatcher().runExpression(name, args, nodes, out);
            });
        struct XmlEdit {
            QString name;
            QString args;
            QString expected;
        };
        const QList<XmlEdit> edits{
            {"XML_SET", "\"/root/div\", \"changed\", 0, 1",
             "<root><div k=\"v\">changed</div><keep>safe</keep></root>"},
            {"XML_ADDATTRIBUTE", "\"/root/div\", \"width\", \"7000\"",
             "<root><div k=\"v\" width=\"7000\">one</div><keep>safe</keep></root>"},
            {"XML_ADDNODE", "\"/root\", \"<added>new</added>\"",
             "<root><div k=\"v\">one</div><keep>safe</keep><added>new</added></root>"},
            {"XML_REMOVENODE", "\"/root/div\"", "<root><keep>safe</keep></root>"},
            {"XML_REMOVEATTRIBUTE", "\"/root/div/@k\"",
             "<root><div>one</div><keep>safe</keep></root>"},
            {"XML_REPLACE", "\"/root/div\", \"<new>replaced</new>\"",
             "<root><new>replaced</new><keep>safe</keep></root>"},
        };
        for (const auto& edit : edits) {
            for (bool asExpression : {false, true}) {
                storage.setLocalInt(0, 1);
                storage.setLocalStr(0, "zero");
                storage.setLocalStr(1, "neighbor");
                storage.setLocalStr(2, "<root><div k='v'>one</div><keep>safe</keep></root>");
                storage.setLocalStr(3, "after");
                const QString args = "LOCALS:(LOCAL + 1), " + edit.args;
                qint64 result = 0;
                if (asExpression) {
                    const auto ast = parseExpr(edit.name + "(" + args + ")");
                    if (ast) result = evaluator.evaluate(*ast, &storage).toLongLong();
                } else {
                    const auto line = AstBuilder::build(edit.name + " " + args, {}, parseExpr);
                    if (engine.executeInstruction(line))
                        result = storage.getSystemVariable("RESULT", 0);
                }
                const QString label = edit.name + (asExpression ? " expression" : " statement");
                check(result == 1 && storage.getLocalStr(2) == edit.expected,
                      label + " writes back the element selected by an index expression");
                check(storage.getLocalStr(0) == "zero" && storage.getLocalStr(1) == "neighbor"
                          && storage.getLocalStr(3) == "after",
                      label + " preserves element zero and neighbors");
            }
        }
    }

    // ---- 8) EM/Emuera.NET fork 族（MAP_/ENUM*/XML_/DT_/CALLSHARP）----
    // 「仿照语义」自研：这些名字经 regExpr/reg 登记，**不是桩**；
    // 且式中函数的「裸写」形态（`MAP_SET "m", "k", "v"`）必须真执行 ——
    // C# 里方法与函数同表，语句位置调用=调用并丢弃返回值。
    qDebug() << "\n8) EM/Emuera.NET fork 族（MAP/ENUM/XML/DT）";
    {
        ExtHost freshHost(true);   // 装配副作用：.NET 族名字进入解析期声明
        for (const char* n : { "MAP_CREATE", "MAP_SET", "MAP_GET", "ENUMFUNCBEGINSWITH",
                               "ENUMFILES", "XML_DOCUMENT", "XML_GET", "DT_CREATE",
                               "DT_ROW_ADD", "DT_SELECT", "DT_COLUMN_OPTIONS", "CALLSHARP" }) {
            check(AstBuilder::isKnownInstructionName(QLatin1String(n)),
                  QStringLiteral("注册类认识 %1（.NET 族）").arg(QLatin1String(n)));
        }
        // 含 `=` 的扩展语句必须被当成「指令」而不是赋值（否则到不了扩展分派）
        check(AstBuilder::isKnownInstructionName(QStringLiteral("DT_COLUMN_OPTIONS")),
              "DT_COLUMN_OPTIONS 被认作指令（`DEFAULT = 值` 不被误判为赋值）");

        VariableStorage storage;
        ExecutionEngine engine(&storage, nullptr);
        // 直接验扩展求值入口（表达式路径）与语句路径的**同一实现**
        QVariant out;
        QList<QVariant> args{ QStringLiteral("m") };
        QList<const ExpressionNode*> nodes;
        check(engine.extensionDispatcher().runExpression(QStringLiteral("MAP_CREATE"), args, nodes, out)
                  && out.toLongLong() == 1,
              "MAP_CREATE 新建返回 1（表达式求值入口）");
        check(engine.extensionDispatcher().runExpression(QStringLiteral("MAP_EXIST"), args, nodes, out)
                  && out.toLongLong() == 1,
              "MAP_EXIST 存在返回 1");
        QList<QVariant> setArgs{ QStringLiteral("m"), QStringLiteral("k"), QStringLiteral("v") };
        check(engine.extensionDispatcher().runExpression(QStringLiteral("MAP_SET"), setArgs, nodes, out),
              "MAP_SET 命中扩展实现");
        QList<QVariant> getArgs{ QStringLiteral("m"), QStringLiteral("k") };
        check(engine.extensionDispatcher().runExpression(QStringLiteral("MAP_GET"), getArgs, nodes, out)
                  && out.toString() == QStringLiteral("v"),
              "MAP_GET 读回值 v（写读两路径一致）");
        check(!engine.extensionDispatcher().runExpression(QStringLiteral("NOT_A_FORK_FUNC"), args, nodes, out),
              "未登记的名字返回 false（未命中）");
    }

    // fork_qt: 注册隔离、ARGB 信号、校验失败不得污染颜色或 RESULT。
    {
        VariableStorage storage;
        ExpressionEvaluator evaluator;
        ExecutionEngine engine(&storage);
        engine.setExpressionEvaluator(&evaluator);
        QStringList errors;
        engine.extensionContext().runtimeError = [&](const QString& message) { errors.append(message); };
        QString foreground, background;
        QObject::connect(&engine, &ExecutionEngine::consoleColor,
            [&](const QString& color) { foreground = color; });
        QObject::connect(&engine, &ExecutionEngine::consoleBgColor,
            [&](const QString& color) { background = color; });
        const auto execute = [&](const QString& text) {
            return engine.executeInstruction(AstBuilder::build(text, ScriptPosition("qt-color.ERB", 7, 1), parseExpr));
        };
        check(!findBuiltinFunction("GETCOLORARGB") && findExtensionFunction("GETCOLORARGB")
                  && engine.extensions().findStatement("SETCOLORARGB"),
              "fork_qt colors are registered as extensions, not core functions");
        qint64 defaultColor = 0x123456;
        engine.setDefaultColorProvider([&] { return defaultColor; });
        QVariant initialColor;
        engine.extensionDispatcher().runExpression("GETCOLORARGB", {}, {}, initialColor);
        check(initialColor.toLongLong() == 0xff123456LL && engine.currentColorValue() == defaultColor,
              "initial ARGB follows configured foreground before any setter");
        defaultColor = 0x654321;
        engine.extensionDispatcher().runExpression("GETCOLORARGB", {}, {}, initialColor);
        check(initialColor.toLongLong() == 0xff654321LL,
              "default color remains lazy when configuration loads after engine construction");
        storage.setResult(0, 718);
        execute("SETCOLORARGB 128, 17, 34, 51");
        execute("SETBGCOLORARGB 0x00445566");
        check(foreground == "#80112233" && background == "#00445566"
                  && storage.getResult(0) == 718 && engine.currentColorValue() == 0x112233,
              "ARGB host signals preserve alpha while RGB getter and RESULT remain compatible");
        for (const QString& command : QStringList{"SETCOLORARGB", "SETBGCOLORARGB"}) {
            const QString original = command == "SETCOLORARGB" ? foreground : background;
            for (const QString& args : QStringList{"", "1, 2", "1, 2, 3", "1, 2, 3, 4, 5",
                    "-1", "0x100000000", "-1, 1, 2, 3", "128, 256, 2, 3",
                    "128, 1, -1, 3", "128, 1, 2, 256", "\"red\"", "128, 1, 2, \"3\"",
                    ",128, 1, 2, 3", "128,,1,2,3", "128,1,2,3,"}) {
                errors.clear();
                execute(command + " " + args);
                check(errors.size() == 1 && errors.first().contains("qt-color.ERB:7:1")
                          && (command == "SETCOLORARGB" ? foreground : background) == original
                          && storage.getResult(0) == 718,
                      command + " rejects invalid ARGB atomically: " + args);
            }
        }
        execute("SETCOLOR 0xabcdef");
        QVariant value;
        engine.extensionDispatcher().runExpression("GETCOLORARGB", {}, {}, value);
        check(value.toLongLong() == 0xffabcdefLL, "legacy SETCOLOR restores opaque alpha");
        execute("RESETBGCOLOR");
        engine.extensionDispatcher().runExpression("GETBGCOLORARGB", {}, {}, value);
        check(value.toLongLong() == 0, "reset text background is transparent, distinct from explicit ARGB RGB bytes");
    }

    qDebug();
    if (g_failed == 0) { qDebug() << "ALL PASS"; return 0; }
    qDebug() << g_failed << "check(s) failed";
    return 1;
}
