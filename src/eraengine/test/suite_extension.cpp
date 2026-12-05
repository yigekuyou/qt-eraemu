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
// suite_extension.cpp —— 「扩展」测试组（由 test/extension 各用例合并而来）
//
// 为什么是组而不是一文件一可执行：每个小用例都自带 QCoreApplication 与 main，
// 90 多个可执行文件既是注册表的噪声，也让 `ctest -R` 的粒度细到没有意义。
// 合并规则很窄，只为可机械核对而设：
//   * 每个用例原样保留自己的注释头与函数体，包进 `namespace suite_extension`；
//   * 原 `main` 改名 `run_<用例名>`，仍然各自创建/销毁 QCoreApplication
//     （Qt 允许顺序创建：未销毁前才禁止第二个实例）；
//   * 生成的 main 顺序调用，失败数相加后统一返回。
// 因此断言文本、夹具、失败信息与合并前逐字一致，只少了 90 多次进程启动。
//
// 成员：
//   test_extension_registry.cpp
//   test_extension_roundtrip.cpp
//   test_ecd_command_coverage.cpp
// ---------------------------------------------------------------------------
#include <QCoreApplication>
#include <QDebug>
#include <QEventLoop>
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
#include "fork_extension.h"
#include "extension_registry.h"
#include "extension_api_adapter.h"
#include "print_template.h"
#include "console_backend.h"
#include "eraengine.h"
#include <QProcess>
#include <QXmlStreamReader>
#include <cstdio>
#include "extension_save_adapter.h"
#include "expression_evaluator.h"
#include "ast_builder.h"
#include <QSet>
#include <QLoggingCategory>

namespace suite_extension {

// ===========================================================================
// 原 test_extension_registry.cpp
// ===========================================================================
namespace extension_registry {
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

int run_extension_registry(int argc, char* argv[]) {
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
                [](const execution::Instruction&, const QList<execution::Argument>&) { return true; });
        check(!host.dispatcher.runStatement(QStringLiteral("FIND_CHARADATA"), LogicalLine()),
              "核心名 FIND_CHARADATA 不登记（带实现同样拒）");

        host.ast.setGroup(ExtensionGroup::SK);
        ext.reg(QStringLiteral("printl"));
        ext.reg(QStringLiteral("PRINTFORMNF"),
                [](const execution::Instruction&, const QList<execution::Argument>&) { return true; });
        ext.regOpaque(QStringLiteral("HTML_PRINTC"));
        ext.regExpr(QStringLiteral("TINPUTNF"), OperandType::Int, 0, 0,
                    [](const QList<QVariant>&, const QList<const execution::Expr*>&, QVariant&) { return true; });
        check(ext.statementNames().isEmpty() && ext.expressionNames().isEmpty()
                  && !AstBuilder::isExtensionStatement(QStringLiteral("PRINTL"))
                  && !AstBuilder::isOpaqueStatement(QStringLiteral("HTML_PRINTC")),
              "不可用桩、回调或不透明声明占用核心词头，也不可将其登记为式中函数");
    }

    // ---- 2) first-wins：同名重复注册拒绝 ----
    qDebug() << "\n2) first-wins";
    {
        ExtHost host;
        ExtensionRegistry& ext = host.registry;
        int calls = 0;
        ext.reg(QStringLiteral("MYEXT"),
                [&calls](const execution::Instruction&, const QList<execution::Argument>&) { ++calls; return true; });
        ext.reg(QStringLiteral("MYEXT"));   // 重复 -> 拒绝（first-wins）
        LogicalLine line;
        line.functionName = "MYEXT";
        check(host.dispatcher.runStatement("MYEXT", line), "runStatement 命中实现");
        check(calls == 1, "重复注册不覆盖（calls == 1）");
        check(!host.dispatcher.runStatement("UNKNOWN", line), "未命中返回 false（调用方落通用路径）");
    }

    {
        using namespace emuera::extension;
        check(AstBuilder::tokenizeInstruction(u"TRYCALLSTR").keyword == InstructionKeyword::Other
                  && AstBuilder::tokenizeInstruction(u"ARRAYMSORTEX").keyword == InstructionKeyword::Other,
              "扩展词头在安装前不可用");
        ExtHost host(true);
        ExtensionApiRegistrar registrar(host.registry, host.ctx);
        const CompoundHead stringTarget{"CALL", "TRY", "STR"};
        const auto strLine = AstBuilder::build(QStringLiteral("TRYCALLSTR \"TARGET\""), {}, parseExpr);
        check(AstBuilder::extensionCompound(stringTarget.spelling()) == stringTarget
                  && strLine.runnerInstruction == RunnerInstruction::StringCall
                  && !host.registry.isStub(strLine.functionName)
                  && !registrar.registerCompoundStub(stringTarget)
                  && !registrar.registerEngineCompound({"CALLSTR", "TRY", ""})
                  && !registrar.registerEngineCompound({"VAR", "SAVE", ""}),
              "SK 字符串目标按规范词缀启用，由 runner 执行");
        check(AstBuilder::extensionCompound("SETSOUNDVOLUME") == CompoundHead{"SOUND", "SET", "VOLUME"}
                  && host.registry.findStatement("SETSOUNDVOLUME"),
              "EE 音量命令通过复合声明登记实现");
        const CompoundHead compound{QStringLiteral("OP"), QStringLiteral("TEST_"), QStringLiteral("_S")};
        int calls = 0;
        check(registrar.registerCompoundStatement({"op", "test_", "_s"},
            [&](const Call& call, Runtime&) {
                ++calls;
                check(call.head == compound && call.name == compound.spelling()
                          && call.arguments.size() == 1 && call.arguments.first().value.toString() == u"text",
                      "复合扩展回调保留前缀、基本名、后缀和实参");
                return true;
            }), "注册扩展复合语句");
        const auto line = AstBuilder::build(QStringLiteral("test_op_s \"text\""), {}, parseExpr);
        check(line.instructionToken.keyword == InstructionKeyword::Extension && line.argument.typeOk
                  && host.dispatcher.runStatement(line.functionName, line) && calls == 1,
              "从 ERB 命令 AST 分派复合扩展");
        check(!registrar.registerCompoundStub(compound)
                  && !registrar.registerCompoundStub({"DATA", "PRINT", "W"})
                  && !registrar.registerCompoundStub({"OP", "BAD-", "_S"})
                  && !AstBuilder::isKnownInstructionName("TEST_OP_SS"),
              "复合注册拒绝重复、核心指令、非法词段，识别仅限登记组合");
        for (const QString& suffix : QStringList{"", "L", "W"}) {
            const QString name = "COLUMNPRINT" + suffix;
            check(host.registry.isStub(name) && AstBuilder::extensionCompound(name)
                    == CompoundHead{"PRINT", "COLUMN", suffix}, name + " 共享 COLUMN 前缀");
        }
        check(tokenizeSlot(u"locals").keyword == SlotKeyword::Local
                  && tokenizeSlot(u"locals").type == OperandType::Str
                  && typeFromSuffix(u"s") == ValueType::Str && typeSuffix(ValueType::Str) == u'S'
                  && tokenizeSlot(u"localss").keyword == SlotKeyword::Other,
              "LOCAL + S 使用扩展可用的类型后缀规则");
    }

    {
        using namespace emuera::extension;
        ExtHost host(true);
        ExtensionApiRegistrar registrar(host.registry, host.ctx);
        const CompoundHead head{"READ", "TEST_", "S"};
        int calls = 0;
        const auto read = [&](const Call& call, Runtime&, QVariant& out) {
            ++calls;
            check(call.name == head.spelling() && call.head == head && call.arguments.size() == 1,
                  "复合表达式回调收到规范拼写、词缀和实参");
            out = call.arguments.at(0).value;
            return true;
        };
        check(registrar.registerCompoundExpression({"read", "test_", "s"}, ValueType::Str, 1, 1, read,
                                                  {"s", {}})
                  && !registrar.registerCompoundExpression(head, ValueType::Str, 1, 1, read)
                  && !registrar.registerCompoundExpression({"READ", "TEST-", "S"}, ValueType::Str, 1, 1, read)
                  && !registrar.registerCompoundExpression({"LEN", "STR", {}}, ValueType::Str, 1, 1, read),
              "复合表达式仅登记明确拼写，拒绝重复、非法拼写和核心名");
        const auto* spec = findExtensionFunction("TEST_READS");
        QVariant out;
        check(spec && spec->ret == OperandType::Str && spec->minArgs == 1 && spec->maxArgs == 1
                  && spec->argPattern == "s"
                  && host.dispatcher.runExpression(head.spelling(), {QStringLiteral("text")}, {}, out)
                  && out.toString() == u"text" && calls == 1,
              "复合表达式保留签名，正常求值");
        ExpressionEvaluator evaluator;
        evaluator.setExtensionFunctionInvoker([&](const QString& name, const QList<QVariant>& args,
                                                   const QList<const execution::Expr*>& nodes, QVariant& value) {
            return host.dispatcher.runExpression(name, args, nodes, value);
        });
        VariableStorage storage;
        host.ctx.storage = &storage;
        host.ctx.evaluateNode = [&](const execution::Expr* node) {
            return evaluator.evaluate(*node, &storage, nullptr, eravar::kGlobalScope);
        };
        const auto line = AstBuilder::build(QStringLiteral("TEST_READS \"text\""), {}, parseExpr);
        check(line.isFunctionCall && host.dispatcher.runStatement(line.functionName, line) && calls == 2
                  && storage.getGlobalStr1DInCurrentFrame("RESULTS", 0) == u"text",
              "复合表达式的命令形式使用相同回调");
        for (const CompoundHead& registered : {
                 CompoundHead{"GET", "MAP_", {}}, {"GET", "XML_", "_BYNAME"}, {"CELL_GET", "DT_", "F"},
                 {"VAR", "ENUM", "ENDSWITH"}, {"MATCH", {}, "ALLEX"}, {"EVAL", {}, "S"},
                 {"IMAGELAYER", "EXISTS", {}}, {"STRINGLEN", "HTML_", {}}, {"BUS_QUERY", "AUDIO_", {}},
                 {"CREATE", "SPRITE", "FROMFILE"}, {"SET", "BIT", {}}}) {
            const QString name = registered.spelling();
            check(AstBuilder::extensionCompound(name) == registered && host.registry.findExpression(name), name);
        }
        check(AstBuilder::extensionCompound("SETIMAGELAYERL") == CompoundHead{"IMAGELAYER", "SET", "L"}
                  && host.registry.findStatement("SETIMAGELAYERL")
                  && !AstBuilder::isKnownInstructionName("MAP_GET_BYNAME")
                  && !findExtensionFunction("ENUMFILESENDSWITH"),
              "目录保留图层命令与各扩展族明确登记的组合");
    }

    // ---- 3) 语句扩展异常：实现异常与缺失 AST 都必须回到 runtimeError ----
    qDebug() << "\n3) 语句扩展异常边界";
    {
        ExtHost host;
        QStringList errors;
        host.ctx.runtimeError = [&errors](const QString& message) { errors.append(message); };
        host.registry.reg(QStringLiteral("THROW_STMT"),
            [](const execution::Instruction&, const QList<execution::Argument>&) -> bool {
                throw std::runtime_error("statement failure");
            });
        LogicalLine line;
        line.functionName = QStringLiteral("THROW_STMT");
        check(host.dispatcher.runStatement(QStringLiteral("THROW_STMT"), line), "语句扩展异常被消费");
        check(errors == QStringList{QStringLiteral("statement failure")},
              "语句实现异常经 runtimeError 回传");

        host.registry.regExpr(QStringLiteral("NEEDS_AST"), OperandType::Int, 1, 1,
            [](const QList<QVariant>&, const QList<const execution::Expr*>&, QVariant&) -> bool {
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
            [](const QList<QVariant>&, const QList<const execution::Expr*>&, QVariant& out) {
                out = QVariant::fromValue<qint64>(1); return true;
            });

        ExtHost second;
        second.ast.declareVariable(QStringLiteral("LOCAL_EXT_VAR"), OperandType::Str, 99);
        second.ast.declareNameTable(QStringLiteral("LOCAL_BASE"), QStringLiteral("SECOND.CSV"));
        second.ast.widenCoreArgs(QStringLiteral("GCLEAR"), 2, 8);
        second.registry.regExpr(QStringLiteral("LOCAL_EXT_FN"), OperandType::Str, 0, 0,
            [](const QList<QVariant>&, const QList<const execution::Expr*>&, QVariant& out) {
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
                [](const execution::Instruction&, const QList<execution::Argument>&) { return true; });
        for (const QString& name : QStringList{"OVL1", "OVL2"}) {
            const auto token = AstBuilder::tokenizeInstruction(name);
            check(AstBuilder::isKnownInstructionName(name) && token.keyword == InstructionKeyword::Bare
                      && token.prefix == InstructionPrefix::None && token.has(InstructionSuffix::None),
                  name + " 登记为无词缀的裸命令");
        }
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

        const auto sinInt = parseExpr(QStringLiteral("SIN(1)"));
        const auto sinFloat = parseExpr(QStringLiteral("SIN(1.25)"));
        const auto sinMixed = parseExpr(QStringLiteral("SIN(1 + 0.25)"));
        const auto sinResultF = parseExpr(QStringLiteral("SIN(RESULTF)"));
        const auto sinNested = parseExpr(QStringLiteral("SIN(SIN(1.25))"));
        check(sinInt && sinInt->valueType() == OperandType::Int,
              "SK 同名数学函数整数实参返回 Int");
        check(sinFloat && sinFloat->valueType() == OperandType::Float,
              "SK 同名数学函数浮点实参返回 Float");
        check(sinMixed && sinMixed->valueType() == OperandType::Float,
              "SK 同名数学函数混合数值表达式返回 Float");
        check(sinResultF && sinResultF->valueType() == OperandType::Float,
              "SK 同名数学函数浮点变量实参返回 Float");
        check(sinNested && sinNested->valueType() == OperandType::Float,
              "SK 同名数学函数嵌套调用保持 Float");

        VariableStorage storage;
        ExecutionEngine engine(&storage, nullptr);   // 构造 -> 注册类装入 EE 扩展 + 填服务
        ExpressionEvaluator evaluator;
        engine.setExpressionEvaluator(&evaluator);
        evaluator.setExtensionFunctionInvoker(
            [&](const QString& name, const QList<QVariant>& args,
                const QList<const execution::Expr*>& nodes, QVariant& out) {
                return engine.extensionDispatcher().runExpression(name, args, nodes, out);
            });
        const auto load = [](const QString& text) {
            return AstBuilder::build(text, {}, parseExpr);
        };
        const auto execute = [&](const QString& text) {
            return engine.executeInstruction(load(text));
        };
        const auto evaluate = [&](const QString& text) {
            const auto ast = parseExpr(text);
            return ast ? evaluator.evaluate(*ast, &storage) : QVariant{};
        };
        check(execute(QStringLiteral("SQL_CONNECT \"parameter-bridge\", \"Data Source=:memory:\"")),
              "SQL parameter bridge opens a database");
        check(execute(QStringLiteral("SQL_EXECUTE_NONQUERY \"parameter-bridge\", \"CREATE TABLE t (k TEXT, v TEXT, n INTEGER)\"")),
              "SQL parameter bridge creates a table");
        check(execute(QStringLiteral("SQL_P_EXECUTE_NONQUERY \"parameter-bridge\", \"INSERT INTO t VALUES (@0, @1, @2)\", \"keyA\", \"valueA\", 7")),
              "SQL statement bridge keeps all bound parameters after comma operands");
        const QVariant boundString = evaluate(QStringLiteral("SQL_P_EXECUTE_SCALAR_STRING(\"parameter-bridge\", \"SELECT v FROM t WHERE k = @0 AND v = @1 AND n = @2\", \"keyA\", \"valueA\", 7)"));
        check(boundString.toString() == QStringLiteral("valueA"),
              "SQL expression bridge skips only connection and SQL arguments");
        const QVariant unboundCount = evaluate(QStringLiteral("SQL_P_EXECUTE_SCALAR_LONG(\"parameter-bridge\", \"SELECT COUNT(*) FROM t\")"));
        check(unboundCount.toLongLong() == 1,
              "SQL expression bridge preserves zero bound parameters");
        engine.extensionContext().variadicArgumentCount = [] { return 7; };
        storage.setResult(0, 51);
        check(evaluate("ARGLEN()").toLongLong() == 7 && storage.getResult(0) == 51,
              "zero-argument extension expression leaves RESULT alone");
        check(execute("ARGLEN") && storage.getResult(0) == 7,
              "bare zero-argument extension writes RESULT");
        check(execute("ARGLEN()") && storage.getResult(0) == 7,
              "parenthesized zero-argument extension statement writes RESULT");
        QString mathError;
        const auto mathDiagnostic = QObject::connect(&evaluator, &ExpressionEvaluator::evaluationError,
            [&](const QString&, const QString& message) { mathError = message; });
        for (const QString& name : QStringList{"ASIN", "ACOS"}) {
            for (const QString& input : QStringList{"2", "-1.25"}) {
                mathError.clear();
                check(!evaluate(name + "(" + input + ")").isValid()
                          && mathError.contains(name + ": argument must be in [-1, 1]"),
                      name + " rejects an out-of-range argument " + input);
            }
        }
        QObject::disconnect(mathDiagnostic);
        check(evaluate(R"(TOSTRF(3.14, "0.00"))").toString() == "3.14"
                  && evaluate(R"(TOSTRF(3.125, "0.00"))").toString() == "3.13"
                  && evaluate(R"(TOSTRF(-3.5, "000.00"))").toString() == "-003.50",
              "TOSTRF custom zero masks round and pad fixed-point values");
        check(execute(R"(TOSTRF 3.5, "0.00")") && storage.getGlobalStr1DInCurrentFrame("RESULTS", 0) == "3.50",
              "TOSTRF command writes the formatted string to RESULTS");
        check(evaluate(R"(TOSTRF(3.5, "F2"))").toString() == "3.50"
                  && evaluate(R"(TOSTRF(3.5, "E"))").toString() == "3.500000E+000"
                  && evaluate(R"(TOSTRF(3.5, "G4"))").toString() == "3.5",
              "TOSTRF retains the standard F/E/G formats");

        check(evaluate(R"(MAP_CREATE("sk_modes"))").toLongLong() == 1,
              "create empty MAP for mode validation");
        check(evaluate(R"(MAP_REMOVEIF("sk_modes", "v", "INVALID"))").toLongLong() == -1,
              "MAP_REMOVEIF validates its mode even on an empty MAP");
        check(evaluate(R"(MAP_SET("sk_modes", "key", "v"))").toLongLong() == 1,
              "populate MAP for mode validation");
        check(execute(R"(MAP_REMOVEIF "sk_modes", "v", "INVALID")") && storage.getResult(0) == -1,
              "invalid MAP_REMOVEIF command writes -1 to RESULT");
        for (const QString& mode : QStringList{"INVALID", "VAL_NE"}) {
            storage.setResult(0, 42);
            const auto result = evaluate(QStringLiteral(R"(MAP_FINDKEY("sk_modes", "v", "%1"))").arg(mode));
            check(result.typeId() == QMetaType::QString && result.toString().isEmpty() && storage.getResult(0) == 0,
                  "MAP_FINDKEY returns an empty string and clears RESULT for " + mode);
        }
        check(evaluate(R"(MAP_GET("sk_modes", "key"))").toString() == "v"
                  && evaluate(R"(MAP_REMOVEIF("sk_modes", "other", "VAL_NE"))").toLongLong() == 1,
              "invalid modes leave entries intact and MAP_REMOVEIF still supports VAL_NE");

        check(!validateExpression(*parseExpr("ARGLEN(,)")).isEmpty()
                  && !validateExpression(*parseExpr("ARGLEN(0)")).isEmpty(),
              "zero-argument extension rejects an omitted slot and an explicit zero");

        for (const QString& name : QStringList{"BINPUT", "BINPUTS",
                 "BREAKBUTTON", "CALLSHARP", "INPUTANY", "QUIT_AND_RESTART", "UPDATECHECK"}) {
            check(AstBuilder::isKnownInstructionName(name)
                      && !validateExpression(*parseExpr(name + "()")).isEmpty(),
                  name + " is available only as a command");
        }
        for (const QString& name : QStringList{"BREAKBUTTON", "INPUTANY", "QUIT_AND_RESTART", "UPDATECHECK"}) {
            const auto bare = load(name);
            check(bare.arguments.isEmpty() && bare.argument.typeOk && !bare.isFunctionCall,
                  name + " bare command produces no argument slot");
        }
        for (const QString& name : QStringList{"INPUTANY", "QUIT_AND_RESTART", "UPDATECHECK"})
            check(!load(name + " 1").argument.typeOk, name + " rejects an extra argument");
        ConsoleBackend bitmapConsole;
        check(!bitmapConsole.bitmapCacheEnabled(), "IMG retention is opt-in");
        engine.extensionContext().rendering.setBitmapCacheEnabled = [&](bool on) {
            bitmapConsole.setBitmapCacheEnabled(on);
        };
        storage.setResult(0, 51);
        const auto command = load("BITMAP_CACHE_ENABLE 2 - 1");
        check(!command.isFunctionCall && engine.executeInstruction(command)
                  && bitmapConsole.bitmapCacheEnabled() && storage.getResult(0) == 51
                  && !load("BITMAP_CACHE_ENABLE").argument.typeOk
                  && !load("BITMAP_CACHE_ENABLE \"off\"").argument.typeOk,
              "SK bitmap cache command requires one integer and leaves RESULT alone");
        const QVariant emResult = evaluate("BITMAP_CACHE_ENABLE(0)");
        check(emResult.isValid() && emResult.toLongLong() == 0 && !bitmapConsole.bitmapCacheEnabled(),
              "EM bitmap cache expression toggles the same setting and returns zero");
        check(!validateExpression(*parseExpr("BITMAP_CACHE_ENABLE()")).isEmpty()
                  && !validateExpression(*parseExpr("BITMAP_CACHE_ENABLE(\"on\")")).isEmpty()
                  && !validateExpression(*parseExpr("BITMAP_CACHE_ENABLE(0, 1)")).isEmpty(),
              "EM bitmap cache expression requires exactly one integer");
        {
            const QString configKey = QStringLiteral("UPDATECHECKを許可しない");
            const QString urlKey = QStringLiteral("バージョン情報URL");
            const QString versionNameKey = QStringLiteral("バージョン名");
            const QString url = QStringLiteral("https://example.invalid/version.txt");
            const QString versionName = QStringLiteral("v1.2 preview");
            QStringList requestArgs;
            int requests = 0;
            qint64 resultAtSignal = -1;
            EraEngine game;
            auto& gameStorage = *game.getVariableStorage();
            QObject::connect(&game, &EraEngine::updateCheckRequested, &game,
                [&](const QString& requestedUrl, const QString& requestedVersionName) {
                    ++requests;
                    requestArgs = QStringList{requestedUrl, requestedVersionName};
                    resultAtSignal = gameStorage.getResult(0);
                });
            const auto runUpdateCheck = [&] {
                gameStorage.setResult(0, -1);
                return game.getExecutionEngine()->executeInstruction(load("UPDATECHECK"));
            };
            game.setConfigValue(configKey, QStringLiteral("NO"));
            check(runUpdateCheck() && gameStorage.getResult(0) == 3 && requests == 0,
                  "UPDATECHECK with no URL writes RESULT=3 without a request");
            game.gameBaseData()->set(urlKey, url);
            game.gameBaseData()->set(versionNameKey, versionName);
            game.setConfigValue(configKey, QStringLiteral("YES"));
            check(runUpdateCheck() && gameStorage.getResult(0) == 4 && requests == 0,
                  "disabled UPDATECHECK writes RESULT=4 without a request even with a URL");
            game.setConfigValue(configKey, QStringLiteral("NO"));
            check(runUpdateCheck() && gameStorage.getResult(0) == 3 && requests == 1
                      && requestArgs == QStringList{url, versionName} && resultAtSignal == 3,
                  "enabled UPDATECHECK writes RESULT=3 and emits the URL and version name once");
            game.gameBaseData()->set(versionNameKey, QString());
            check(runUpdateCheck() && gameStorage.getResult(0) == 3 && requests == 2
                      && requestArgs == QStringList{url, QString()},
                  "enabled UPDATECHECK with a URL still emits when the version name is empty");
        }

        auto& extensionContext = engine.extensionContext();
        extensionContext.assignVariable = [&](const execution::Expr& target, const QVariant& value) {
            return evaluator.assignNodeValue(target, &storage, nullptr, value);
        };
        QStringList callSharpErrors;
        extensionContext.runtimeError = [&](const QString& error) { callSharpErrors.append(error); };
        int callSharpCalls = 0;
        check(registerCallSharpMethod(extensionContext, "HostProbe", [&](const auto& call, auto& runtime) {
            ++callSharpCalls;
            if (call.arguments.isEmpty()) {
                runtime.setResult(61, false);
                return true;
            }
            return call.arguments.size() == 3 && call.arguments[1].omitted
                && call.arguments[2].value.toString() == ","
                && runtime.assign(call.arguments[0], 62);
        }), "CALLSHARP registers a host callback");
        check(!registerCallSharpMethod(extensionContext, "hostprobe", [](const auto&, auto&) { return true; }),
              "CALLSHARP host method names are case-insensitive and first-wins");
        check(execute("CALLSHARP hostprobe()") && storage.getResult(0) == 61 && callSharpCalls == 1,
              "CALLSHARP calls a registered host method with zero arguments");
        check(execute("CALLSHARP HostProbe(RESULT, , \",\")") && storage.getResult(0) == 62
                  && callSharpCalls == 2 && callSharpErrors.isEmpty(),
              "CALLSHARP preserves argument positions and supports variable writeback");
        const auto missing = AstBuilder::build("CALLSHARP Missing(RESULT++)", ScriptPosition("forms.ERB", 9, 1), parseExpr);
        check(engine.executeInstruction(missing) && callSharpErrors.size() == 1
                  && callSharpErrors.first().contains("No native method Missing found")
                  && callSharpErrors.first().contains("forms.ERB:9:1") && storage.getResult(0) == 62,
              "CALLSHARP reports unresolved methods before evaluating arguments");
        check(load("CALLSHARP").isError && load("CALLSHARP HostProbe(").isError,
              "CALLSHARP diagnoses a missing target and an unclosed argument list");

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
        const struct { const char* variable; const char* csv; } coreNameTables[] = {
            {"up", "PALAM.CSV"}, {"down", "PALAM.CSV"},
            {"losebase", "BASE.CSV"}, {"itemprice", "ITEM.CSV"},
        };
        for (const auto& entry : coreNameTables) {
            const QString variable = QString::fromLatin1(entry.variable);
            check(ConstantTable::coreCsvForVariable(variable) == QLatin1String(entry.csv)
                      && sysvar::extensionNameTableCsvOf(entry.variable).empty(),
                  QStringLiteral("%1 的 CSV 映射属于核心").arg(variable));
        }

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
        ast.declareNameTable(QStringLiteral("CFLAG"), QStringLiteral("OVERRIDE.CSV"));
        ast.declareNameTable(QStringLiteral("day"), QStringLiteral("OVERRIDE.CSV"));
        check(ConstantTable::csvForVariable(QStringLiteral("CFLAG")) == QStringLiteral("CFLAG.CSV"),
              "核心已映射名表拒绝注册（CFLAG 仍是核心映射）");
        check(sysvar::extensionNameTableCsvOf("CFLAG").empty(),
              "核心名表未写入扩展表");
        check(ConstantTable::csvForVariable(QStringLiteral("DAY")) == QStringLiteral("DAY.CSV"),
              "扩展名表拒绝重复注册（first-wins）");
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

    qDebug() << "\n10) 扩展函数规格地址在后续注册后保持稳定";
    {
        ExtHost host;
        host.registry.regExpr(QStringLiteral("STABLE_EXT_FN"), OperandType::Int, 2, 5,
            [](const QList<QVariant>&, const QList<const execution::Expr*>&, QVariant& out) {
                out = QVariant::fromValue<qint64>(0);
                return true;
            }, {"saiiw", "saiiw"});
        const auto parsed = parseExpr(QStringLiteral("STABLE_EXT_FN(\"ARR\", 1, 0, 4)"));
        const auto* function = parsed && parsed->kind() == NodeKind::Function
            ? static_cast<const FunctionNode*>(parsed.data()) : nullptr;
        check(function && function->builtinSpec()
                  && validateBuiltinCall(*function->builtinSpec(), function->arguments(), function).isEmpty(),
              "扩展函数初次解析的多参形态通过");
        for (int i = 0; i < 64; ++i) {
            const QString name = QStringLiteral("STABLE_EXT_FILL_%1").arg(i);
            host.registry.regExpr(name, OperandType::Int, 0, 0,
                [](const QList<QVariant>&, const QList<const execution::Expr*>&, QVariant& out) {
                    out = QVariant::fromValue<qint64>(0);
                    return true;
                });
        }
        check(function && function->builtinSpec()
                  && validateBuiltinCall(*function->builtinSpec(), function->arguments(), function).isEmpty(),
              "后续注册扩展函数后原多参规格仍有效");
    }


    {
        VariableStorage storage;
        ExpressionEvaluator evaluator;
        ExecutionEngine engine(&storage);
        engine.setExpressionEvaluator(&evaluator);
        evaluator.setExtensionFunctionInvoker([&](const QString& name, const QList<QVariant>& args, const QList<const execution::Expr*>& nodes, QVariant& out) {
            return engine.extensionDispatcher().runExpression(name, args, nodes, out);
        });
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
        storage.setGlobalStr1DInCurrentFrame("RESULTS", 0, "ast-table");
        storage.setGlobalStr1DInCurrentFrame("RESULTS", 1, "value");
        auto options = load("DT_COLUMN_OPTIONS RESULTS:0, RESULTS:1, DEFAULT = \"first,=value\", default, \"last,=value\"");
        check(!options.argument.hasError() && options.columnDefaults().size() == 2, "ordered repeated DEFAULT ASTs");
        options.raw = "DT_COLUMN_OPTIONS raw-is-never-read";
        for (auto& operand : options.arguments) operand.raw = "invalid raw";
        check(engine.executeInstruction(options) && execute("DT_ROW_ADD \"ast-table\""), "DT options consume AST despite poisoned raw");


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
        QVariant actorFloat;
        check(engine.extensionDispatcher().runExpression(
                  QStringLiteral("DT_CELL_GETF"),
                  {actorTable, attackerDid, QStringLiteral("MAX_HP"), 1}, {}, actorFloat)
                  && actorFloat.typeId() == QMetaType::Double
                  && qFuzzyCompare(actorFloat.toDouble() + 1.0, 4.0),
              "DT_CELL_GETF returns a floating-point DataTable value");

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
        check(execute("DT_COLUMN_OPTIONS \"ast-table\", \"number\", DEFAULT, MAX(1, 2), DEFAULT = LOCAL++"),
              "DEFAULT nested comma expression compiles during loading");
        check(storage.getLocalInt(0) == 4 && execute("DT_ROW_ADD \"ast-table\""), "DEFAULT index-free expression side effect occurs once");
        QVariant numeric;
        check(engine.extensionDispatcher().runExpression("DT_CELL_ISNULL", {QString("ast-table"), 0, QString("number")}, {}, numeric)
                  && numeric.toLongLong() == 1, "Changing DEFAULT leaves existing rows unchanged");
        check(engine.extensionDispatcher().runExpression("DT_CELL_GET", {QString("ast-table"), 1, QString("number")}, {}, numeric)
                  && numeric.toLongLong() == 3, "ordered numeric DEFAULT value retained");
        QString extensionError;
        engine.extensionContext().runtimeError = [&extensionError](const QString& message) {
            extensionError = message;
        };
        check(execute("DT_COLUMN_OPTIONS \"no-table\", \"number\", DEFAULT = LOCAL++")
                  && storage.getSystemVariable(QStringLiteral("RESULT"), 0) == -1
                  && storage.getLocalInt(0) == 4 && extensionError.isEmpty(),
              "missing table sets RESULT to -1 and skips DEFAULT expressions");
        check(execute("DT_COLUMN_OPTIONS \"ast-table\", \"no-column\", DEFAULT = LOCAL++")
                  && storage.getSystemVariable(QStringLiteral("RESULT"), 0) == 0
                  && storage.getLocalInt(0) == 4 && extensionError.isEmpty(),
              "missing column sets RESULT to 0 and skips DEFAULT expressions");
        check(execute("DT_COLUMN_OPTIONS \"ast-table\", \"number\", DEFAULT = \"string\"")
                  && extensionError.contains(QStringLiteral("type mismatch")),
              "DEFAULT type mismatch reports execution error");
        for (const QString& text : QStringList{
            "DT_COLUMN_OPTIONS \"t\", \"c\", OTHER = 1",
            "DT_COLUMN_OPTIONS \"t\", \"c\", DEFAULT =",
            "DT_COLUMN_OPTIONS \"t\", \"c\", DEFAULT,",
            "DT_COLUMN_OPTIONS \"t\", \"c\", DEFAULT, , DEFAULT, 1",
            "DT_COLUMN_OPTIONS \"t\", \"c\", OTHER, 1",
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
        engine.extensionContext().assignVariable = [&](const execution::Expr& target, const QVariant& value) {
            return evaluator.assignNodeValue(target, &storage, nullptr, value);
        };
        evaluator.setExtensionFunctionInvoker(
            [&](const QString& name, const QList<QVariant>& args,
                const QList<const execution::Expr*>& nodes, QVariant& out) {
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

    // XML_REPLACE 重载与多节点替换后的子树所有权。
    {
        VariableStorage storage;
        ExpressionEvaluator evaluator;
        ExecutionEngine engine(&storage);
        engine.setExpressionEvaluator(&evaluator);
        evaluator.setExtensionFunctionInvoker(
            [&](const QString& name, const QList<QVariant>& args,
                const QList<const execution::Expr*>& nodes, QVariant& out) {
                return engine.extensionDispatcher().runExpression(name, args, nodes, out);
            });
        const auto eval = [&](const QString& text) -> QVariant {
            const auto ast = parseExpr(text);
            return ast ? evaluator.evaluate(*ast, &storage) : QVariant{};
        };
        const auto intIs = [&](const QString& text, qint64 expected) {
            bool ok = false;
            const qint64 result = eval(text).toLongLong(&ok);
            return ok && result == expected;
        };
        check(intIs(R"(XML_DOCUMENT(41, "<old/>"))", 1)
                  && intIs(R"(XML_REPLACE(41, "<!--kept--><new/>"))", 1)
                  && eval(R"(XML_TOSTR(41))").toString() == "<!--kept--><new />",
              "XML_REPLACE with an integer key replaces the whole document");
        storage.setLocalStr(2, "replace-fixture");
        check(intIs(R"(XML_DOCUMENT("replace-fixture", "<old/>"))", 1)
                  && intIs(R"(XML_REPLACE(LOCALS:2, "<named/>"))", 1)
                  && eval(R"(XML_TOSTR("replace-fixture"))").toString() == "<named />"
                  && storage.getLocalStr(2) == "replace-fixture",
              "two-argument XML_REPLACE treats string values as keys without writeback");
        check(intIs(R"(XML_REPLACE(49, "<new/>"))", -1)
                  && intIs(R"(XML_REPLACE("missing", "<new/>"))", -1)
                  && intIs(R"(XML_EXIST(49))", 0) && intIs(R"(XML_EXIST("missing"))", 0),
              "whole-document XML_REPLACE does not create missing keys");

        const auto tooFew = parseExpr(R"(XML_REPLACE_BYNAME("replace-fixture", "<ignored/>"))");
        const auto* call = dynamic_cast<const FunctionNode*>(tooFew.data());
        QStringList errors;
        engine.extensionContext().runtimeError = [&](const QString& message) { errors.append(message); };
        const auto statement = AstBuilder::build(
            R"(XML_REPLACE_BYNAME "replace-fixture", "<ignored/>")", {}, parseExpr);
        check(call && !call->arityError().isEmpty() && engine.executeInstruction(statement)
                  && !errors.isEmpty() && eval(R"(XML_TOSTR("replace-fixture"))").toString() == "<named />",
              "XML_REPLACE_BYNAME rejects the two-argument form without modifying the document");
        check(intIs(R"(XML_REPLACE_BYNAME("missing", "/root", "<new/>"))", -1)
                  && intIs(R"(XML_REPLACE_BYNAME("replace-fixture", "/missing", "<new/>"))", 0)
                  && intIs(R"(XML_REPLACE_BYNAME("replace-fixture", "/", "<new/>"))", 0)
                  && eval(R"(XML_TOSTR("replace-fixture"))").toString() == "<named />",
              "XPath XML_REPLACE distinguishes a missing key, no matches, and a parentless match");

        check(intIs(R"(XML_REPLACE("replace-fixture", "<root><left><a/></left><right><a/></right></root>"))", 1)
                  && intIs(R"(XML_REPLACE_BYNAME("replace-fixture", "//a", "<b/>"))", 2)
                  && intIs(R"(XML_REPLACE_BYNAME("replace-fixture", "//a", "<b/>", 0))", 2)
                  && eval(R"(XML_TOSTR("replace-fixture"))").toString()
                      == "<root><left><a /></left><right><a /></right></root>",
              "multiple XPath matches return the match count without replacing when setall is omitted or zero");
        check(intIs(R"(XML_REPLACE_BYNAME("replace-fixture", "//a", "<!--skip--><b k='v'><leaf>original</leaf></b>", -1))", 2)
                  && eval(R"(XML_TOSTR("replace-fixture"))").toString()
                      == "<root><left /><right><b k=\"v\"><leaf>original</leaf></b></right></root>",
              "setall moves the same replacement element between matches and returns the match count");
        check(intIs(R"(XML_REPLACE_BYNAME("replace-fixture", "/root/right/b/leaf/..", "<c/>"))", 1)
                  && eval(R"(XML_TOSTR("replace-fixture"))").toString()
                      == "<root><left /><right><c /></right></root>",
              "XML_REPLACE keeps descendant parent links when moving the replacement");
        check(!eval(R"(XML_REPLACE("replace-fixture", "<bad"))").isValid()
                  && !eval(R"(XML_REPLACE("<bad", "/root", "<new/>"))").isValid()
                  && !eval(R"(XML_REPLACE_BYNAME("replace-fixture", "/root[", "<new/>"))").isValid()
                  && eval(R"(XML_TOSTR("replace-fixture"))").toString()
                      == "<root><left /><right><c /></right></root>",
              "XML_REPLACE reports parse errors and preserves the stored document");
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
        QList<const execution::Expr*> nodes;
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
} // namespace

// ===========================================================================
// 原 test_extension_roundtrip.cpp
// ===========================================================================
namespace extension_roundtrip {

// Full ordinary saves visit every configured element. Keep these extension
// fixtures small while retaining the system variables' 2D and 3D shapes.
static const QByteArray compactVariableSizes =
    "DITEMTYPE,2,3\nTA,2,3,4\nTB,2,3,4\n"
    "DA,2,3\nDB,2,3\nDC,2,3\nDD,2,3\nDE,2,3\n";

// Independent XML event expectations ignore formatting, but retain node/attribute
// order, structure, types and values. Never derive the oracle from captured data.
static QStringList xmlEvents(const QString& xml) {
    QXmlStreamReader reader(xml);
    QStringList events;
    while (!reader.atEnd()) {
        reader.readNext();
        if (reader.isStartElement()) {
            events << "+" + reader.name().toString();
            for (const auto& attr : reader.attributes())
                events << "@" + attr.name().toString() + "=" + attr.value().toString();
        } else if (reader.isEndElement()) {
            events << "-" + reader.name().toString();
        } else if (reader.isCharacters() && !reader.isWhitespace()) {
            events << "=" + reader.text().toString();
        }
    }
    return reader.hasError() ? QStringList{"INVALID XML", reader.errorString()} : events;
}

static bool expectedExtensions(const QList<EraBinaryData::Extension>& entries, bool global) {
    const QString map = global ? "G" : "M", xml = global ? "GX" : "X", table = global ? "GT" : "T";
    if (entries.size() != 3 || entries[0].tag != 0x20 || entries[0].key != map
        || entries[1].tag != 0x21 || entries[1].key != xml
        || entries[2].tag != 0x22 || entries[2].key != table
        || entries[0].pairs != QList<QPair<QString, QString>>{{"z", "界"}, {"a", global ? "2" : "changed"}}
        || entries[1].strings.size() != 1 || entries[2].strings.size() != 2) return false;
    const QStringList expectedXml{"+root", "+b", "@k=v", "=界", "-b", "+a", "-a", "-root"};
    const QStringList expectedSchema{
        "+schema", "@id=T_x0020__x0026__x0020__x0022_界", "@CaseSensitive=false",
        "+element", "@name=T_x0020__x0026__x0020__x0022_界",
        "+complexType", "+sequence", "+element", "@name=id", "@type=xs:long", "@minOccurs=1", "-element",
        "+element", "@name=name", "@type=xs:string", "@minOccurs=0", "-element",
        "+element", "@name=odd_x0020__x0026__x0022_名", "@type=xs:string", "@minOccurs=1", "@default=D&<>\"界", "-element",
        "+element", "@name=count", "@type=xs:int", "@minOccurs=0", "@default=42", "-element",
        "-sequence", "-complexType", "-element", "-schema"};
    const QString rowTag = "T_x0020__x0026__x0020__x0022_界";
    const QString oddTag = "odd_x0020__x0026__x0022_名";
    const QStringList expectedRows{
        "+DocumentElement", "+" + rowTag, "+id", "=7", "-id", "+name", "=A&B<界>\"", "-name",
        "+" + oddTag, "=D&<>\"界", "-" + oddTag, "+count", "=3", "-count", "-" + rowTag,
        "+" + rowTag, "+id", "=2", "-id", "+name", "-name", "-" + rowTag,
        "+" + rowTag, "+id", "=9", "-id", "-" + rowTag,
        "+" + rowTag, "+id", "=11", "-id", "-" + rowTag, "-DocumentElement"};
    return xmlEvents(entries[1].strings[0]) == expectedXml
        && xmlEvents(entries[2].strings[0]) == expectedSchema
        && xmlEvents(entries[2].strings[1]) == expectedRows;
}

// AUDIT #6: two public game loads and real save loading must have separate owners.
static bool extensionObjectsBelongToGameInstance() {
    QTemporaryDir firstDir, secondDir;
    bool passed = true;
    const auto check = [&](bool ok, const QString& message) {
        if (!ok) {
            std::fprintf(stderr, "[FAIL] extensionObjectsBelongToGameInstance: %s\n", qPrintable(message));
            passed = false;
        }
    };
    const auto payload = [](const QString& value) {
        EraBinaryData::Document doc;
        doc.type = EraBinaryData::FileType::Normal;
        EraBinaryData::Extension map;
        map.tag = 0x20; map.key = "AUDIT_M"; map.pairs = {{"K", value}};
        EraBinaryData::Extension xml;
        xml.tag = 0x21; xml.key = "AUDIT_X";
        xml.strings = {"<root>" + value + "</root>"};
        EraBinaryData::Extension table;
        table.tag = 0x22; table.key = "AUDIT_T";
        table.strings = {
            "<xs:schema id=\"AUDIT_T\" xmlns:msdata=\"urn:schemas-microsoft-com:xml-msdata\" msdata:CaseSensitive=\"false\" xmlns:xs=\"http://www.w3.org/2001/XMLSchema\"><xs:element name=\"AUDIT_T\"><xs:complexType><xs:sequence><xs:element name=\"id\" type=\"xs:long\" minOccurs=\"1\"/><xs:element name=\"value\" type=\"xs:string\" minOccurs=\"0\"/></xs:sequence></xs:complexType></xs:element></xs:schema>",
            "<DocumentElement><AUDIT_T><id>1</id><value>" + value + "</value></AUDIT_T></DocumentElement>"};
        doc.extensions = {map, xml, table};
        return doc;
    };
    const auto prepare = [&](const QString& path, const QString& value) {
        const auto put = [&](const QString& name, const QByteArray& bytes) {
            QFile file(path + "/" + name);
            return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
        };
        QByteArray saved;
        return QDir(path).mkpath("ERB") && QDir(path).mkpath("CSV") && QDir(path).mkpath("sav")
            && put("ERB/main.ERB", "@SYSTEM_TITLE\nQUIT\n")
            && put("CSV/VariableSize.csv", compactVariableSizes)
            && put("CSV/VarExt.csv", "SAVE_MAPS,AUDIT_M\nSAVE_XMLS,AUDIT_X\nSAVE_DTS,AUDIT_T\n")
            && EraBinaryData::encode(payload(value), saved)
            && put("sav/save00.sav", saved);
    };
    if (!firstDir.isValid() || !secondDir.isValid()
        || !prepare(firstDir.path(), "first-game") || !prepare(secondDir.path(), "second-game")) {
        check(false, "fixture files written through the binary save format");
        return false;
    }
    EraEngine first;
    first.setGameDirectory(firstDir.path());
    check(!first.hasError(), "first public game load succeeds");
    check(first.getExecutionEngine()->loadSaveSnapshot(0), "first public restore succeeds");
    EraEngine second;
    second.setGameDirectory(secondDir.path());
    check(!second.hasError(), "second public game load succeeds");
    const auto capture = [](EraEngine& game) {
        return game.getVariableStorage()->captureBinarySave(EraBinaryData::FileType::Normal).extensions;
    };
    const auto hasPayload = [&](EraEngine& game, const QString& value, const QString& phase) {
        const auto entries = capture(game);
        check(entries.size() == 3, phase + ": all three extension families captured");
        for (const auto& expected : payload(value).extensions) {
            bool matches = false;
            for (const auto& actual : entries) {
                if (actual.tag != expected.tag || actual.key != expected.key) continue;
                matches = actual.pairs == expected.pairs && actual.strings.size() == expected.strings.size();
                for (int i = 0; matches && i < expected.strings.size(); ++i)
                    matches = xmlEvents(actual.strings[i]) == xmlEvents(expected.strings[i]);
            }
            check(matches, phase + ": owner retains " + expected.key);
        }
    };
    hasPayload(first, "first-game", "after creating second instance");
    const auto untouched = capture(second);
    for (const QString& key : {QString("AUDIT_M"), QString("AUDIT_X"), QString("AUDIT_T")}) {
        bool visible = false;
        for (const auto& entry : untouched) if (entry.key == key) visible = true;
        check(!visible, "second instance cannot capture first instance " + key);
    }
    check(second.getExecutionEngine()->loadSaveSnapshot(0), "second public restore succeeds");
    hasPayload(first, "first-game", "second restore does not overwrite first");
    hasPayload(second, "second-game", "second owner after restore");
    first.getVariableStorage()->clearForReload();
    // clearForReload also resets configuration; select the same keys explicitly
    // so an empty capture proves objects were removed rather than keys forgotten.
    first.getVariableStorage()->loadExtensionSettings(
        {"SAVE_MAPS,AUDIT_M\nSAVE_XMLS,AUDIT_X\nSAVE_DTS,AUDIT_T\n"}, true);
    check(capture(first).isEmpty(), "clearForReload removes this owner's MAP/XML/DT objects");
    hasPayload(second, "second-game", "other owner's objects survive clearForReload");
    return passed;
}

// C3: production reset/load entry points, three independent lists and unlisted objects.
static bool extensionResetLists() {
    QTemporaryDir dir;
    bool passed = true;
    const auto check = [&](bool ok, const QString& message) {
        if (!ok) { std::fprintf(stderr, "[FAIL] C3 reset lists: %s\n", qPrintable(message)); passed = false; }
    };
    EraEngine game;
    const auto put = [&](const QString& name, const QByteArray& bytes) {
        QFile file(dir.filePath(name));
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size()) return false;
        file.close();
        if (game.getFileSystem()->hasPreloadedTree())
            game.getFileSystem()->recordFile(file.fileName());
        return true;
    };
    EraBinaryData::Document empty;
    empty.type = EraBinaryData::FileType::Normal;
    QByteArray normal, global;
    check(EraBinaryData::encode(empty, normal), "encode normal fixture");
    empty.type = EraBinaryData::FileType::Global;
    check(EraBinaryData::encode(empty, global), "encode global fixture");
    check(QDir(dir.path()).mkpath("ERB") && QDir(dir.path()).mkpath("CSV") && QDir(dir.path()).mkpath("sav")
          && put("ERB/main.ERB", "@SYSTEM_TITLE\nQUIT\n@RESET_PROBE\nLOADGLOBAL\nRETURN\n")
          && put("CSV/VariableSize.csv", compactVariableSizes)
          && put("CSV/VarExt.csv", "SAVE_MAPS,SM\nSAVE_XMLS,SX\nSAVE_DTS,SD\nGLOBAL_MAPS,GM\nGLOBAL_XMLS,GX\nGLOBAL_DTS,GD\nSTATIC_MAPS,TM\nSTATIC_XMLS,TX\nSTATIC_DTS,TD\n")
          && put("sav/save00.sav", normal) && put("sav/global.sav", global), "write production fixture");
    if (!passed) return false;
    game.setGameDirectory(dir.path());
    check(!game.hasError(), "public game load");
    auto& owner = *game.getVariableStorage();
    auto& engine = *game.getExecutionEngine();
    auto& table = *game.getParseTable();
    const auto* probe = table.userFunction("RESET_PROBE");
    const auto* loadGlobal = probe ? table.instructionAt(probe->script, probe->labelLine + 1) : nullptr;
    check(loadGlobal && loadGlobal->is("LOADGLOBAL") && !loadGlobal->isError && loadGlobal->argument.typeOk,
          "LOADGLOBAL is present in published IR");
    if (!passed) return false;
    const auto runLoadGlobal = [&] { engine.executeLogicalLine(*loadGlobal); };
    QList<EraBinaryData::Extension> seed;
    for (const QString& group : {QString("S"), QString("G"), QString("T"), QString("U")}) {
        EraBinaryData::Extension map, xml, dt;
        map.tag = 0x20; map.key = group + "M"; map.pairs = {{"z", "first"}, {"a", "second"}};
        xml.tag = 0x21; xml.key = group + "X"; xml.strings = {"<root>value</root>"};
        dt.tag = 0x22; dt.key = group + "D";
        dt.strings = {"<xs:schema id=\"Data\" xmlns:xs=\"http://www.w3.org/2001/XMLSchema\"><xs:element name=\"Data\"><xs:complexType><xs:sequence><xs:element name=\"id\" type=\"xs:long\" minOccurs=\"1\"/></xs:sequence></xs:complexType></xs:element></xs:schema>",
                      "<DocumentElement><Data><id>7</id></Data></DocumentElement>"};
        seed << map << xml << dt;
    }
    VariableConfig all;
    all.loadExtensionSettings({"SAVE_MAPS,SM,GM,TM,UM\nSAVE_XMLS,SX,GX,TX,UX\nSAVE_DTS,SD,GD,TD,UD\n"}, true);
    const auto verify = [&](const QString& clearedGroups, const QString& phase) {
        const auto entries = ExtensionSaveAdapter::capture(owner, all, EraBinaryData::FileType::Normal);
        for (const QString& group : {QString("S"), QString("G"), QString("T"), QString("U")}) {
            const bool cleared = clearedGroups.contains(group);
            for (const QString& family : {QString("M"), QString("X"), QString("D")}) {
                const QString key = group + family;
                const EraBinaryData::Extension* found = nullptr;
                for (const auto& entry : entries) if (entry.key == key) found = &entry;
                if (family == "X" && cleared) { check(!found, phase + ": XML removed " + key); continue; }
                check(found != nullptr, phase + ": object retained " + key);
                if (!found) continue;
                if (family == "M")
                    check(cleared ? found->pairs.isEmpty() : found->pairs == seed[(group == "S" ? 0 : group == "G" ? 3 : group == "T" ? 6 : 9)].pairs,
                          phase + ": MAP contents/order " + key);
                if (family == "D") {
                    check(found->strings[0].contains("id"), phase + ": DT schema retained " + key);
                    check(found->strings[1].contains("<id>7</id>") == !cleared, phase + ": DT rows " + key);
                }
            }
        }
    };
    const auto reseed = [&] { check(ExtensionSaveAdapter::restore(owner, seed), "seed all families"); };
    // Successful RESETDATA/RESETGLOBAL/LOADDATA/LOADGLOBAL values are
    // asserted in real ERB by run_extension_lifetimes.py; retain failure paths.
    // C# VariableEvaluator.cs:2296 clears after existence, before type/code/version.
    // The cache deliberately retains its existing semantics: reload it to model
    // each file on disk, including a present file that cannot be decoded.
    const auto globalFailure = [&](const QByteArray& bytes, bool exists, const QString& phase) {
        if (exists) check(put("sav/global.sav", bytes), phase + ": fixture written");
        else {
            const QString path = dir.filePath("sav/global.sav");
            const bool removed = QFile::remove(path);
            check(removed, phase + ": fixture removed");
            if (removed) game.getFileSystem()->removeRecordedPath(path);
        }
        engine.reloadSaveSnapshots();
        reseed(); runLoadGlobal();
        check(owner.getSystemVariable("RESULT", 0) == 0, phase + ": RESULT=0");
        verify(exists ? "G" : "", phase);
    };
    globalFailure(normal, true, "LOADGLOBAL wrong type");
    EraBinaryData::Document wrongVersion;
    wrongVersion.type = EraBinaryData::FileType::Global;
    wrongVersion.uniqueCode = 987654321; // different game, rejected by acceptsSave
    QByteArray rejected;
    check(EraBinaryData::encode(wrongVersion, rejected), "encode incompatible global");
    globalFailure(rejected, true, "LOADGLOBAL wrong game");
    engine.gameBaseData()->set("バージョン", "2000");
    engine.gameBaseData()->set("バージョン違い認める", "1900");
    wrongVersion.uniqueCode = 0; wrongVersion.scriptVersion = 1800;
    check(EraBinaryData::encode(wrongVersion, rejected), "encode wrong global version");
    globalFailure(rejected, true, "LOADGLOBAL wrong version");
    engine.gameBaseData()->set("バージョン", "");
    engine.gameBaseData()->set("バージョン違い認める", "");
    globalFailure("corrupt", true, "LOADGLOBAL corrupt");
    globalFailure({}, false, "LOADGLOBAL missing");
    // Process.ScriptProc.cs:819-823 checks ordinary saves BEFORE calling LoadFrom.
    // Wrong type/corruption is rejected there without clearing SAVE objects.
    check(put("sav/save01.sav", global), "ordinary wrong-type fixture");
    engine.reloadSaveSnapshots(); reseed();
    check(!engine.loadSaveSnapshot(1), "ordinary wrong type rejected");
    verify("", "LOADDATA wrong type");
    check(put("sav/save02.sav", "corrupt"), "ordinary corrupt fixture");
    engine.reloadSaveSnapshots(); reseed();
    check(!engine.loadSaveSnapshot(2), "ordinary corrupt rejected");
    verify("", "LOADDATA corrupt");
    reseed(); check(!engine.loadSaveSnapshot(99), "ordinary missing rejected");
    verify("", "LOADDATA missing");
    EraBinaryData::Document badPayload;
    badPayload.type = EraBinaryData::FileType::Normal;
    EraBinaryData::Extension badXml;
    badXml.tag = 0x21; badXml.key = "SX"; badXml.strings = {"<broken>"};
    badPayload.extensions = {badXml};
    QByteArray badPayloadBytes;
    check(EraBinaryData::encode(badPayload, badPayloadBytes)
          && put("sav/save03.sav", badPayloadBytes), "ordinary invalid XML fixture");
    engine.reloadSaveSnapshots(); reseed();
    check(engine.checkSaveSnapshot(3) == 0 && !engine.loadSaveSnapshot(3),
          "accepted ordinary header reaches failing payload reader");
    verify("S", "LOADDATA bad payload after accepted header");
    // Restore the phase expected by the remaining adapter-only checks.
    check(put("sav/global.sav", global), "restore global fixture");
    engine.reloadSaveSnapshots(); reseed(); runLoadGlobal();
    // C# EraBinaryDataReader.cs:240 Dictionary.Add rejects duplicate map keys.
    auto duplicate = seed.first(); duplicate.pairs.append(QPair<QString, QString>{"z", "last"});
    check(!ExtensionSaveAdapter::restore(owner, {duplicate}), "duplicate MAP payload rejected");
    verify("G", "duplicate rejection leaves all stores intact");
    EraBinaryData::Document duplicateDoc, decoded;
    duplicateDoc.type = EraBinaryData::FileType::Normal;
    duplicateDoc.extensions = {duplicate};
    QByteArray duplicateBytes;
    check(EraBinaryData::encode(duplicateDoc, duplicateBytes)
          && !EraBinaryData::decode(duplicateBytes, decoded), "binary reader rejects duplicate MAP keys");
    // CheckDataByFilename reads only type/code/version/description (private
    // VariableEvaluator.cs:1873-1940); LoadFrom:2448 clears SAVE before payload.
    // Exercise decoder failures, not just adapter XML validation failures.
    const auto ordinaryPayloadFailure = [&](int slot, const QByteArray& bytes, const QString& phase) {
        check(put(QString("sav/save%1.sav").arg(slot, 2, 10, QLatin1Char('0')), bytes), phase + ": fixture");
        engine.reloadSaveSnapshots(); reseed();
        owner.setSystemVariable("DAY", 0, 417);
        owner.setSystemVariable("LASTLOAD_NO", 0, 42);
        check(engine.checkSaveSnapshot(slot) == 0, phase + ": header accepted");
        check(!engine.loadSaveSnapshot(slot), phase + ": payload rejected");
        check(owner.getSystemVariable("DAY", 0) == 417 && owner.getSystemVariable("LASTLOAD_NO", 0) == 42,
              phase + ": variables and load metadata unchanged");
        verify("S", phase);
    };
    ordinaryPayloadFailure(4, duplicateBytes, "LOADDATA duplicate MAP key");
    auto truncatedExtension = badPayloadBytes;
    truncatedExtension.chop(5);
    ordinaryPayloadFailure(5, truncatedExtension, "LOADDATA truncated extension");
    EraBinaryData::Document truncatedDoc;
    EraBinaryData::Variable value;
    value.name = "DAY"; value.dimensions = {1}; value.integers = {7};
    truncatedDoc.variables = {value};
    QByteArray truncatedVariable;
    check(EraBinaryData::encode(truncatedDoc, truncatedVariable), "encode variable truncation fixture");
    truncatedVariable.chop(4);
    ordinaryPayloadFailure(6, truncatedVariable, "LOADDATA truncated variable");
    QByteArray truncatedText;
    check(EraBinaryData::encodeText(truncatedDoc, truncatedText), "encode text truncation fixture");
    truncatedText = truncatedText.left(truncatedText.indexOf("__FINISHED"));
    ordinaryPayloadFailure(7, truncatedText, "LOADDATA truncated text payload");
    auto gzipDoc = truncatedDoc;
    gzipDoc.description = QString(128, QChar(u'界'));
    gzipDoc.extensions = {seed[0], seed[1], seed[2]};
    QByteArray gzip;
    if (EraBinaryData::encode(gzipDoc, gzip, nullptr, true)) {
        auto badCrc = gzip;
        // The gzip footer is CRC32 then ISIZE (both little-endian uint32).
        badCrc[badCrc.size() - 8] = char(quint8(badCrc.at(badCrc.size() - 8)) ^ 1);
        EraBinaryData::Document metadata;
        check(EraBinaryData::decodeNormalHeader(badCrc, metadata) && metadata.description == gzipDoc.description,
              "gzip precheck recovers the full description with a damaged CRC");
        ordinaryPayloadFailure(8, badCrc, "LOADDATA bad gzip CRC");
        ordinaryPayloadFailure(9, gzip.chopped(8), "LOADDATA missing gzip footer");
        check(put("sav/save10.sav", gzip.left(16)), "gzip fixture without compressed metadata");
        engine.reloadSaveSnapshots(); reseed();
        check(engine.checkSaveSnapshot(10) == 1 && !engine.loadSaveSnapshot(10),
              "gzip without readable metadata is not an accepted slot");
        verify("", "LOADDATA missing gzip metadata");
    } else {
        check(false, "encode gzip corruption fixture");
    }
    // Restore the adapter-only phase after the ordinary failure probes.
    reseed(); runLoadGlobal();
    // Raw adapter is still an overlay; list cleanup belongs to lifecycle entry points.
    check(ExtensionSaveAdapter::restore(owner, {}), "raw empty adapter succeeds");
    verify("G", "raw empty overlay");
    owner.clearForReload();
    check(ExtensionSaveAdapter::capture(owner, all, EraBinaryData::FileType::Normal).isEmpty(),
          "full owner teardown clears all lists and unlisted objects");
    return passed;
}

// C3: Dictionary v10.0.0 reuses removed entry slots in LIFO order, then
// enumerates live entries by slot index (Dictionary.cs:600-605,1344-1346,
// 1795-1803,2035-2043). Exercise compiled ERB, public saves and public reload.
static bool mapDictionarySlotOrder() {
    QTemporaryDir dir;
    bool passed = true;
    const auto check = [&](bool ok, const QString& message) {
        if (!ok) { std::fprintf(stderr, "[FAIL] C3 MAP slot order: %s\n", qPrintable(message)); passed = false; }
    };
    struct Step {
        QString label;
        QStringList expressions;
        QList<QPair<QString, QString>> pairs;
    };
    const QList<Step> steps{
        {"insert", {"MAP_CREATE(\"ORDER\")", "MAP_SET(\"ORDER\", \"a\", \"1\")",
            "MAP_SET(\"ORDER\", \"b\", \"2\")", "MAP_SET(\"ORDER\", \"c\", \"3\")",
            "MAP_SET(\"ORDER\", \"d\", \"4\")"}, {{"a", "1"}, {"b", "2"}, {"c", "3"}, {"d", "4"}}},
        {"remove then different key", {"MAP_REMOVE(\"ORDER\", \"b\")", "MAP_SET(\"ORDER\", \"x\", \"5\")"},
            {{"a", "1"}, {"x", "5"}, {"c", "3"}, {"d", "4"}}},
        {"remove then same key", {"MAP_REMOVE(\"ORDER\", \"c\")", "MAP_SET(\"ORDER\", \"c\", \"6\")"},
            {{"a", "1"}, {"x", "5"}, {"c", "6"}, {"d", "4"}}},
        {"multiple free slots LIFO", {"MAP_REMOVE(\"ORDER\", \"a\")", "MAP_REMOVE(\"ORDER\", \"c\")",
            "MAP_REMOVE(\"ORDER\", \"c\")", "MAP_REMOVE(\"ORDER\", \"missing\")",
            "MAP_SET(\"ORDER\", \"y\", \"7\")", "MAP_SET(\"ORDER\", \"z\", \"8\")"},
            {{"z", "8"}, {"x", "5"}, {"y", "7"}, {"d", "4"}}},
        {"update existing key", {"MAP_SET(\"ORDER\", \"x\", \"updated\")"},
            {{"z", "8"}, {"x", "updated"}, {"y", "7"}, {"d", "4"}}},
        {"enumeration skips holes", {"MAP_REMOVE(\"ORDER\", \"x\")", "MAP_REMOVE(\"ORDER\", \"d\")"},
            {{"z", "8"}, {"y", "7"}}},
        {"empty key reuses slot", {"MAP_SET(\"ORDER\", \"\", \"empty\")"},
            {{"z", "8"}, {"y", "7"}, {"", "empty"}}},
        {"clear discards free slots", {"MAP_CLEAR(\"ORDER\")", "MAP_SET(\"ORDER\", \"n\", \"9\")",
            "MAP_SET(\"ORDER\", \"m\", \"10\")"}, {{"n", "9"}, {"m", "10"}}}
    };
    const QString saveCommand = QStringLiteral("SAVEDATA 0, \"slot order\"");
    QStringList source{"@SYSTEM_TITLE", "QUIT", "@MAP_ORDER_PROBE"};
    for (const auto& step : steps) {
        for (const auto& expression : step.expressions) source << "RESULT = " + expression;
        source << saveCommand;
    }
    source << "RETURN";
    const auto put = [&](const QString& name, const QByteArray& bytes) {
        QFile file(dir.filePath(name));
        return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
    };
    check(dir.isValid() && QDir(dir.path()).mkpath("ERB") && QDir(dir.path()).mkpath("CSV")
          && QDir(dir.path()).mkpath("sav")
          && put("ERB/main.ERB", source.join('\n').toUtf8())
          // Exercise the production format provider: EM extensions require binary saves.
          && put("emuera.config", "SystemSaveInBinary:YES\n")
          && put("CSV/VariableSize.csv", compactVariableSizes)
          && put("CSV/VarExt.csv", "SAVE_MAPS,ORDER\n"), "write public game fixture");
    if (!passed) return false;
    EraEngine game;
    game.setGameDirectory(dir.path());
    check(!game.hasError(), "public game load");
    if (!passed) return false;
    auto& engine = *game.getExecutionEngine();
    auto& table = *game.getParseTable();
    const auto* probe = table.userFunction("MAP_ORDER_PROBE");
    check(probe != nullptr, "compiled MAP_ORDER_PROBE exists");
    if (!probe) return false;
    int pc = probe->labelLine + 1;
    QStringList errors;
    QObject::connect(&engine, &ExecutionEngine::errorOccurred, [&](const QString& error) { errors << error; });
    const auto run = [&](const QString& command, const char* opcode) {
        const auto* instruction = table.instructionAt(probe->script, pc++);
        const bool valid = instruction && instruction->is(opcode) && !instruction->isError
            && instruction->argument.typeOk;
        check(valid, "valid published instruction: " + command);
        if (!valid) return false;
        errors.clear();
        const bool executed = engine.executeInstruction(*instruction, probe->scopeId);
        check(executed && errors.isEmpty(), command + ": " + errors.join(" | "));
        return executed && errors.isEmpty();
    };
    // G39_MAP_SLOT_ORDER asserts MAP_GETKEYS/MAP_TOXML at every stage.
    for (const auto& step : steps) {
        for (const auto& expression : step.expressions)
            if (!run("RESULT = " + expression, "=")) return false;
        if (!run(saveCommand, "SAVEDATA")) return false;
        QFile file(dir.filePath("sav/save00.sav"));
        EraBinaryData::Document document;
        const bool decoded = file.open(QIODevice::ReadOnly) && EraBinaryData::decode(file.readAll(), document);
        check(decoded && document.extensions.size() == 1 && document.extensions[0].key == "ORDER"
              && document.extensions[0].pairs == step.pairs, step.label + ": serialized Dictionary order");
        // Use a second owner: loading between steps would compact the holes and
        // change the free-list history that the next step deliberately exercises.
        EraEngine restored;
        restored.setGameDirectory(dir.path());
        check(!restored.hasError() && restored.getExecutionEngine()->loadSaveSnapshot(0), step.label + ": public reload");
        const auto captured = restored.getVariableStorage()->captureBinarySave(EraBinaryData::FileType::Normal);
        check(captured.extensions.size() == 1 && captured.extensions[0].pairs == step.pairs,
              step.label + ": reloaded order");
    }
    return passed;
}

static bool compoundSuffixTokens() {
    using Keyword = InstructionKeyword;
    using Suffix = InstructionSuffix;
    const auto local = tokenizeSharp(u"#localfsize 6 * 2");
    const auto size = AstBuilder::tokenizeInstruction(u"VARSIZE");
    const auto form = AstBuilder::tokenizeInstruction(u"STRFORM");
    const auto formLen = AstBuilder::tokenizeInstruction(u"STRLENFORMU");
    const auto strLen = AstBuilder::tokenizeInstruction(u"STRLENSU");
    const auto substring = AstBuilder::tokenizeInstruction(u"SUBSTRINGU");
    const auto find = AstBuilder::tokenizeInstruction(u"STRFINDU");
    const auto charAt = AstBuilder::tokenizeInstruction(u"CHARATU");
    const bool ok = local.keyword == SharpKeyword::Local && local.type == OperandType::Float
        && local.suffix == Suffix::Size && local.arguments == u"6 * 2"
        && size.keyword == Keyword::Var && size.has(Suffix::Size)
        && form.keyword == Keyword::Str && form.has(Suffix::Form)
        && formLen.keyword == Keyword::StrLen && formLen.has(Suffix::Form) && formLen.has(Suffix::Unicode)
        && strLen.keyword == Keyword::StrLen && strLen.has(Suffix::String) && strLen.has(Suffix::Unicode)
        && substring.keyword == Keyword::Substring && substring.has(Suffix::Unicode)
        && find.keyword == Keyword::StrFind && find.has(Suffix::Unicode)
        && charAt.keyword == Keyword::CharAt && charAt.has(Suffix::Unicode)
        && tokenizeSharp(u"#LOCALSIZEF 12").keyword == SharpKeyword::Other
        && AstBuilder::tokenizeInstruction(u"STRLENUFORM").keyword == Keyword::Other
        && AstBuilder::tokenizeInstruction(u"VARSIZEOF").keyword == Keyword::Other;
    if (!ok) qCritical() << "[FAIL] compound SIZE/FORM/U tokens";
    return ok;
}

static bool compoundFamilyTokens() {
    using Key = InstructionKeyword;
    using Prefix = InstructionPrefix;
    using Suffix = InstructionSuffix;
    using Op = RunnerInstruction;
    struct Example { const char16_t* name; Key key; Prefix prefix; Suffix suffix = Suffix::None; };
    constexpr Example examples[] = {
        {u"PRINT_ABL", Key::PrintStatus, Prefix::Print},
        {u"PRINT_SHOPITEM", Key::PrintStatus, Prefix::Print},
        {u"PRINT_IMG", Key::PrintGraphic, Prefix::Print},
        {u"PRINT_RECT", Key::PrintGraphic, Prefix::Print},
        {u"PRINT_SPACE", Key::PrintGraphic, Prefix::Print},
        {u"SETCOLORBYNAME", Key::Color, Prefix::Set, Suffix::ByName},
        {u"SETBGCOLORBYNAME", Key::Color, Prefix::Set, Suffix::ByName},
        {u"RESETBGCOLOR", Key::Color, Prefix::Reset},
        {u"PLAYBGM", Key::Audio, Prefix::Play},
        {u"STOPSOUND", Key::Audio, Prefix::Stop},
        {u"EXISTSOUND", Key::Audio, Prefix::Exist},
        {u"SETSOUNDVOLUME", Key::Audio, Prefix::Set, Suffix::Volume},
        {u"SETBGIMAGE", Key::BgImage, Prefix::Set},
        {u"REMOVEBGIMAGE", Key::BgImage, Prefix::Remove},
        {u"CLEARBGIMAGE", Key::BgImage, Prefix::Clear},
        {u"HTML_PRINTLC", Key::Html, Prefix::Html, Suffix::PadRight},
        {u"HTML_TAGSPLIT", Key::Html, Prefix::Html},
        {u"CUSTOMDRAWLINE", Key::DrawLine, Prefix::Custom},
        {u"BREAKBUTTON", Key::Button, Prefix::None},
        {u"PRINTBUTTON", Key::PrintButton, Prefix::None},
        {u"SETFONT", Key::Font, Prefix::Set},
        {u"INVERTBIT", Key::Bit, Prefix::Invert},
        {u"RESET_STAIN", Key::Stain, Prefix::Reset},
        {u"CLEARMEMORY", Key::Memory, Prefix::Clear},
        {u"COPYCHARA", Key::Chara, Prefix::Copy},
        {u"DELALLCHARA", Key::Chara, Prefix::Del},
        {u"COLUMNPRINTW", Key::Column, Prefix::Column, Suffix::WaitInput},
        {u"TOOLTIP_SETFONTSIZE", Key::Tooltip, Prefix::Tooltip},
        {u"DT_COLUMN_OPTIONS", Key::DataTable, Prefix::DataTable},
        {u"SAVEDATA", Key::Data, Prefix::Save}, {u"LOADDATA", Key::Data, Prefix::Load},
        {u"SAVEGAME", Key::Game, Prefix::Save}, {u"LOADGAME", Key::Game, Prefix::Load},
        {u"SAVEGLOBAL", Key::Global, Prefix::Save}, {u"LOADGLOBAL", Key::Global, Prefix::Load},
        {u"RESETGLOBAL", Key::Global, Prefix::Reset},
        {u"SAVEVAR", Key::Var, Prefix::Save}, {u"LOADVAR", Key::Var, Prefix::Load},
        {u"SAVECHARA", Key::Chara, Prefix::Save}, {u"LOADCHARA", Key::Chara, Prefix::Load},
        {u"ARRAYCOPY", Key::Array, Prefix::Array}, {u"ARRAYMSORT", Key::Array, Prefix::Array},
        {u"ARRAYMSORTEX", Key::Array, Prefix::Array, Suffix::Ex},
    };
    for (const auto& example : examples) {
        const auto token = AstBuilder::tokenizeInstruction(QStringView(example.name));
        if (token.keyword != example.key || token.prefix != example.prefix
            || !token.has(example.suffix) || token.has(Suffix::None) != (example.suffix == Suffix::None)) {
            qCritical() << "[FAIL] compound family of" << QStringView(example.name);
            return false;
        }
    }

    for (const auto& [name, op] : {std::pair{u"TRYCALL", Op::TRYCALL}, {u"TRYCCALL", Op::TRYCCALL},
            {u"TRYCALLFORMF", Op::TRYCALLFORMF}, {u"WAIT", Op::WaitForKey}, {u"WAITANYKEY", Op::WaitForKey}, {u"FORCEWAIT", Op::WaitForKey},
            {u"AWAIT", Op::WaitForDuration}, {u"TWAIT", Op::WaitForDuration},
            {u"INPUTS", Op::ReadValue}, {u"ONEINPUT", Op::ReadValue},
            {u"BINPUT", Op::ReadButton}, {u"ONEBINPUTS", Op::ReadButton},
            {u"TINPUT", Op::ReadTimedValue}, {u"TONEINPUTSNF", Op::ReadTimedValue},
            {u"FORCE_BEGIN", Op::FORCE_BEGIN}, {u"FORCE_QUIT_AND_RESTART", Op::FORCE_QUIT_AND_RESTART},
            {u"STOPCALLTRAIN", Op::STOPCALLTRAIN}, {u"ENDIF", Op::EndIf},
            {u"LOADDATA", Op::LOADDATA}, {u"SAVEGAME", Op::SAVEGAME}, {u"LOADGAME", Op::LOADGAME},
            {u"ARRAYCOPY", Op::ARRAYCOPY}, {u"ARRAYSHIFT", Op::ARRAYSHIFT},
            {u"ARRAYREMOVE", Op::ARRAYREMOVE}, {u"ARRAYSORT", Op::ARRAYSORT}, {u"ARRAYMSORTEX", Op::Other}}) {
        if (classifyRunnerInstruction(QString::fromUtf16(name), AstBuilder::tokenizeInstruction(QStringView(name))) != op) {
            qCritical() << "[FAIL] compound control command" << QStringView(name);
            return false;
        }
    }
    const auto timed = AstBuilder::tokenizeInstruction(u"TONEINPUTSNF");
    if (!timed.has(Suffix::OneInput) || !timed.has(Suffix::String) || !timed.has(Suffix::NoFocus)
        || timed.has(Suffix::Ex) || AstBuilder::tokenizeInstruction(u"WAIT") != AstBuilder::tokenizeInstruction(u"WAITANYKEY")) {
        qCritical() << "[FAIL] packed input modifiers and wait synonyms";
        return false;
    }
    for (const QString& name : QStringList{"TRYCALLSHARP", "TRYCCALLF", "CALLLIST", "GOTOEVENT", "JUMPF",
             "DEBUGWAIT", "FORCEWAITW", "FORCEQUIT", "ENDIFF", "CALLNF", "INPUTNF", "TONEINPUTNFS", "ONEBINPUTNF", "PRINTWK", "PRINTKD",
             "PRINTSLCK", "PRINT_RECTW", "HTML_TAGSPLITC", "CUSTOMDRAWLINEFORM", "BREAKBUTTONL", "EXISTBGM",
             "STOPCALLTRAINVOLUME", "RESETCOLORBYNAME", "COLUMNRESIZEW", "SAVENOSL", "LOADNOS",
             "SAVEGAMEEX", "RESETGAME", "ARRAYCOPYEX", "ARRAYSORTEX", "ARRAYEXMSORT"}) {
        if (AstBuilder::tokenizeInstruction(name).keyword != Key::Other || AstBuilder::isKnownInstructionName(name)) {
            qCritical() << "[FAIL] illegal affix combination accepted" << name;
            return false;
        }
    }
    for (const QString& name : QStringList{"IF", "ELSEIF", "SKIPLOG", "NEWLINE", "BARL", "TIMES", "SAVENOS"}) {
        const auto token = AstBuilder::tokenizeInstruction(name);
        if (token.keyword != Key::Bare || token.prefix != Prefix::None || !token.has(Suffix::None)
            || !AstBuilder::isKnownInstructionName(name)) {
            qCritical() << "[FAIL] standalone command token" << name;
            return false;
        }
    }
    const auto ifLine = AstBuilder::build(QStringLiteral("if LOCAL == 1"), {}, extension_registry::parseExpr);
    if (ifLine.instructionToken.keyword != Key::Bare || ifLine.runnerInstruction != Op::If
        || !ifLine.condition || !ifLine.assignOperator.isEmpty()) {
        qCritical() << "[FAIL] IF command classification";
        return false;
    }
    const auto resolve = extension_registry::parseExpr;
    const auto saveSlot = AstBuilder::build(QStringLiteral("SAVEDATA 1, \"slot\""), {}, resolve);
    const auto loadSlot = AstBuilder::build(QStringLiteral("LOADDATA 1 + 2"), {}, resolve);
    if (!saveSlot.argument.typeOk || saveSlot.argument.kind != ArgKind::SaveData
        || !loadSlot.argument.typeOk || loadSlot.argument.kind != ArgKind::IntExpression
        || AstBuilder::build(QStringLiteral("LOADDATA"), {}, resolve).argument.typeOk
        || AstBuilder::build(QStringLiteral("LOADGLOBAL 1"), {}, resolve).argument.typeOk
        || AstBuilder::build(QStringLiteral("RESETGLOBAL 1"), {}, resolve).argument.typeOk
        || !AstBuilder::build(QStringLiteral("SAVECHARA \"slot\", \"summary\""), {}, resolve).isFunctionCall
        || !AstBuilder::build(QStringLiteral("LOADCHARA \"slot\""), {}, resolve).isFunctionCall
        || !AstBuilder::build(QStringLiteral("ARRAYMSORTEX LOCAL, LOCALS"), {}, resolve).isFunctionCall) {
        qCritical() << "[FAIL] save/load and array argument shape";
        return false;
    }
    const auto resize = AstBuilder::tokenizeInstruction(u"COLUMNRESIZE");
    const auto call = AstBuilder::tokenizeInstruction(u"CALL");
    const auto isOther = [](QStringView name) { return AstBuilder::tokenizeInstruction(name).keyword == Key::Other; };
    const bool ok = resize.keyword == Key::Column && resize.mode<ColumnKind>() == ColumnKind::Resize
        && resize.has(Suffix::None) && call.keyword == Key::Call && call.prefix == Prefix::None
        && call.has(Suffix::None) && isOther(u"GETMILLISECOND") && isOther(u"END") && isOther(u"IFL")
        && AstBuilder::build(QStringLiteral("END = 1"), {}, {}).assignOperator == u"="
        && AstBuilder::build(QStringLiteral("COPYCHARA 0, 1"), {}, {}).isFunctionCall
        && AstBuilder::build(QStringLiteral("EXISTFUNCTION \"TARGET\""), {}, {}).isFunctionCall;
    if (!ok) qCritical() << "[FAIL] compound family collision or assignment behavior";
    return ok;
}

static bool skInputAndAnimeTimer() {
    using Suffix = InstructionSuffix;
    const auto debug = AstBuilder::tokenizeInstruction(u"DEBUGPRINTFORMLNF");
    const auto invalid = AstBuilder::tokenizeInstruction(u"PRINTDATANF");
    if (debug.keyword != InstructionKeyword::Print || debug.prefix != InstructionPrefix::Debug
        || !debug.has(Suffix::Form) || !debug.has(Suffix::Newline) || !debug.has(Suffix::NoFocus)
        || invalid.keyword != InstructionKeyword::Other) return false;

    QTemporaryDir dir;
    const auto write = [&](const QString& name, const QByteArray& data) {
        QFile file(dir.filePath(name));
        return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
    };
    if (!dir.isValid() || !QDir(dir.path()).mkpath("ERB") || !QDir(dir.path()).mkpath("CSV")
        || !write("CSV/VariableSize.csv", compactVariableSizes)
        || !write("ERB/main.ERB", R"ERB(@SYSTEM_TITLE
SETANIMETIMER 3
ASSERT GETANIMETIMER() == 10
GETANIMETIMER
ASSERT RESULT == 10
SETANIMETIMER 0
ASSERT GETANIMETIMER() == 0
TINPUTNF 10, 4, 0, ""
ASSERT RESULT == 4
TINPUTSNF 10, "timeout", 0, ""
ASSERT RESULTS == "timeout"
TONEINPUTNF 10, 42, 0, ""
ASSERT RESULT == 42
TONEINPUTSNF 10, "timeout", 0, ""
ASSERT RESULTS == "timeout"
TONEINPUTNF 1000, -1, 0, ""
ASSERT RESULT == 7
TONEINPUTSNF 1000, "wrong", 0, ""
ASSERT RESULTS == "w"
SEQUENCEINPUT @"\e\n42\nword"
ASSERT RESULT == 0
PRINTWNF ready
WAIT
TINPUTNF 1000, 5, 0, ""
ASSERT RESULT == 42
TINPUTSNF 1000, "wrong", 0, ""
ASSERT RESULTS == "word"
RESULT = SEQUENCEINPUT("(7\n)*2(8)")
ASSERT RESULT == 0
INPUT
ASSERT RESULT == 7
INPUT
ASSERT RESULT == 7
INPUT
ASSERT RESULT == 8
SEQUENCEINPUT "(literal)*2\\n\\eend\nlast"
RESULT = 9
DISABLE_INPUT_MACRO
ASSERT RESULT == 0
INPUTS
ASSERT RESULTS == "(literal)*2\\n\\eend\nlast"
INPUTS
ASSERT RESULTS == "\\e(textbox)*2\\nnext"
RESULT = 9
ENABLE_INPUT_MACRO
ASSERT RESULT == 0
INPUTS
ASSERT RESULTS == "textbox"
INPUTS
ASSERT RESULTS == "textbox"
FORCEWAIT
)ERB")) return false;
    EraEngine game;
    game.setGameDirectory(dir.path());
    auto* console = game.getConsole();
    QEventLoop loop;
    QStringList requests;
    int stringRequests = 0;
    int oneIntRequests = 0;
    int oneStringRequests = 0;
    int skipStarts = 0;
    QObject::connect(console, &ConsoleBackend::sequenceSkipChanged, &loop, [&](bool skipping) {
        if (skipping) ++skipStarts;
    });
    QObject::connect(console, &ConsoleBackend::inputRequested, &loop, [&](const QString& kind) {
        requests.append(kind + (console->inputNoFocus() ? QStringLiteral("+NF") : QString()));
        if (kind == QLatin1String("INPUTS")) {
            ++stringRequests;
            if (stringRequests == 2) {
                QTimer::singleShot(0, console, [console] {
                    console->submitTextboxText(QStringLiteral(R"(\e(textbox)*2\nnext)"));
                });
            } else if (stringRequests == 3) {
                QTimer::singleShot(0, console, [console] {
                    console->submitTextboxText(QStringLiteral(R"((textbox\n)*2)"));
                });
            }
        } else if (kind == QLatin1String("TONEINPUT") && ++oneIntRequests == 2) {
            QTimer::singleShot(0, console, [console] { console->submitTextboxText(QStringLiteral("78")); });
        } else if (kind == QLatin1String("TONEINPUTS") && ++oneStringRequests == 2) {
            QTimer::singleShot(0, console, [console] { console->submitTextboxText(QStringLiteral("word")); });
        } else if (kind == QLatin1String("FORCEWAIT")) {
            loop.quit();
        }
    });
    game.runSystem();
    QTimer::singleShot(2500, &loop, &QEventLoop::quit);
    loop.exec();
    const QStringList expected{"TINPUT+NF", "TINPUTS+NF", "TONEINPUT+NF", "TONEINPUTS+NF",
                               "TONEINPUT+NF", "TONEINPUTS+NF", "ANYKEY+NF", "TINPUT+NF",
                               "TINPUTS+NF", "INPUT", "INPUT", "INPUT", "INPUTS", "INPUTS",
                               "INPUTS", "INPUTS", "FORCEWAIT"};
    if (!game.hasError() && requests == expected && skipStarts == 1) return true;
    qCritical() << "[FAIL] Skia input and animation timer" << requests << "expected" << expected
                << "MesSkip starts:" << skipStarts;
    return false;
}

static bool skStringCalls() {
    QTemporaryDir dir;
    const auto write = [&](const QString& name, const QByteArray& data) {
        QFile file(dir.filePath(name));
        return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
    };
    if (!dir.isValid() || !QDir(dir.path()).mkpath("ERB") || !QDir(dir.path()).mkpath("CSV")
        || !write("CSV/VariableSize.csv", compactVariableSizes)
        || !write("ERB/main.ERB", R"ERB(@SYSTEM_TITLE
#DIMS SK_CALL_TARGET
#DIM DYNAMIC LOCAL_VALUE
LOCAL_VALUE = 6
SK_CALL_TARGET '= "SK_TAKE(LOCAL_VALUE + 1, , \"a,b)c\")"
callstr SK_CALL_TARGET
ASSERT RESULT == 17
TRYCALLSTR "SK_TAKE, (LOCAL_VALUE + 1), , \"abc\""
ASSERT RESULT == 15
TRYCALLSTR "MISSING(1)"
TRYJUMPSTR "MISSING"
ASSERT RESULT == 15
TRYCCALLSTR "SK_TAKE, 9"
CATCH
    ASSERT 0
ENDCATCH
ASSERT RESULT == 15
TRYCCALLSTR "MISSING"
CATCH
    FLAG:0 += 1
ENDCATCH
TRYCCALLSTR "SK_TAKE(1) trailing text"
CATCH
    FLAG:0 += 1
ENDCATCH
CALL SK_JUMP_WRAPPER
ASSERT RESULT == 18
CALL SK_TRY_JUMP_WRAPPER
ASSERT RESULT == 7
ASSERT FLAG:0 == 3
QUIT

@SK_TAKE(ARG:0, ARG:1 = 5, ARGS:0 = "x")
RETURN ARG:0 + ARG:1 + STRLENS(ARGS:0)

@SK_JUMP_WRAPPER
JUMPSTR "SK_TAKE(12)"
ASSERT 0

@SK_TRY_JUMP_WRAPPER
TRYCJUMPSTR "MISSING"
CATCH
    FLAG:0 += 1
ENDCATCH
TRYCJUMPSTR "SK_TAKE(1)"
CATCH
    ASSERT 0
ENDCATCH
ASSERT 0
)ERB")) return false;

    EraEngine game;
    game.setGameDirectory(dir.path());
    using Key = InstructionKeyword;
    using Prefix = InstructionPrefix;
    const struct {
        const char* name;
        Key key;
        Prefix prefix;
    } variants[] = {{"CALLSTR", Key::Call, Prefix::None}, {"JUMPSTR", Key::Jump, Prefix::None},
                    {"TRYCALLSTR", Key::Call, Prefix::Try}, {"TRYJUMPSTR", Key::Jump, Prefix::Try},
                    {"TRYCCALLSTR", Key::Call, Prefix::TryCatch}, {"TRYCJUMPSTR", Key::Jump, Prefix::TryCatch}};
    for (const auto& variant : variants) {
        const QString name = QString::fromLatin1(variant.name);
        const auto token = AstBuilder::tokenizeInstruction(name);
        if (token.keyword != variant.key || token.prefix != variant.prefix
            || !token.has(InstructionSuffix::StringTarget)
            || !AstBuilder::isExtensionStatement(name) || AstBuilder::isCallFamilyInstruction(token)) {
            qCritical() << "[FAIL] SK string call token" << name;
            return false;
        }
    }
    auto& table = *game.getParseTable();
    auto& runner = *game.getScriptRunner();
    table.setEntryPoint(QStringLiteral("SYSTEM_TITLE"));
    runner.setStepLimit(1000);
    if (runner.runToCompletion() == ExecState::Halt && !game.hasError()
        && game.getVariableStorage()->getSystemVariable(QStringLiteral("FLAG"), 0) == 3)
        return true;
    qCritical() << "[FAIL] SK string call semantics" << game.parseDiagnosticTexts();
    return false;
}

static bool skGetMethF() {
    QTemporaryDir dir;
    const auto write = [&](const QString& name, const QByteArray& data) {
        QFile file(dir.filePath(name));
        return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
    };
    if (!dir.isValid() || !QDir(dir.path()).mkpath("ERB") || !QDir(dir.path()).mkpath("CSV")
        || !write("CSV/VariableSize.csv", compactVariableSizes)
        || !write("ERB/main.ERB", R"ERB(@SYSTEM_TITLE
#DIMS SK_METHOD_TARGET
#DIM FALLBACK
SK_METHOD_TARGET '= "sk_method_scale"
FALLBACK = 2
RESULT = 27
FLAG:0 = 0
GETMETHF SK_METHOD_TARGET, SK_METHOD_TOUCH(), , 1 + 2, "xy"
ASSERT RESULTF == 8.5
ASSERT RESULT == 27
ASSERT FLAG:0 == 0
ASSERT GETMETHF(SK_METHOD_TARGET, , 1 + 3, 2, "x") == 5.0
GETMETHF("SK_METHOD_SCALE")
ASSERT RESULTF == 7.5
ASSERT GETMETHF("SK_METHOD_MISSING", FALLBACK + 0.75, SK_METHOD_TOUCH()) == 2.75
ASSERT FLAG:0 == 0
ASSERT GETMETHF("SK_METHOD_MISSING", SK_METHOD_TOUCH()) == 99.0
ASSERT FLAG:0 == 1
QUIT

@SK_METHOD_SCALE(ARG:0 = 7, ARG:1 = 3, ARGS:0 = "x")
#FUNCTIONF
RETURNF ARG:0 * 0.5 + ARG:1 + STRLENS(ARGS:0)

@SK_METHOD_TOUCH
#FUNCTIONF
FLAG:0 += 1
RETURNF 99.0

@SK_METHOD_INT(ARG)
#FUNCTION
FLAG:0 += 1
RETURNF ARG

@SK_METHOD_LABEL
FLAG:0 += 1
RETURN
)ERB")) return false;

    EraEngine game;
    game.setGameDirectory(dir.path());
    auto& table = *game.getParseTable();
    auto& runner = *game.getScriptRunner();
    auto& storage = *game.getVariableStorage();
    const auto* method = table.userFunction(QStringLiteral("SK_METHOD_SCALE"));
    if (game.hasError() || !method || !method->isMethod || method->returnType != OperandType::Float) {
        qCritical() << "[FAIL] GETMETHF fixture load" << game.parseDiagnosticTexts();
        return false;
    }

    table.setEntryPoint(QStringLiteral("SYSTEM_TITLE"));
    runner.setStepLimit(1000);
    if (runner.runToCompletion() != ExecState::Halt || game.hasError()
        || storage.getSystemVariable(QStringLiteral("FLAG"), 0) != 1) {
        qCritical() << "[FAIL] GETMETHF command and expression semantics" << game.parseDiagnosticTexts();
        return false;
    }

    const auto rejects = [&](const QString& text, const QString& expectedName) {
        ParseDiagnostics parse;
        const auto expression = table.runtimeExpression(text, parse);
        if (!expression) {
            qCritical() << "[FAIL] GETMETHF diagnostic fixture" << text << parse.texts();
            return false;
        }
        QStringList errors;
        const QVariant value = runner.runDiagnostic([&] {
            return game.getExpressionEvaluator()->evaluate(*expression, &storage);
        }, errors);
        if (!value.isValid() && errors.join(u' ').contains(expectedName)) return true;
        qCritical() << "[FAIL] GETMETHF expected a runtime error" << text << value << errors;
        return false;
    };
    return rejects(QStringLiteral("GETMETHF(\"SK_METHOD_MISSING\")"), QStringLiteral("SK_METHOD_MISSING"))
        && rejects(QStringLiteral("GETMETHF(\"SK_METHOD_INT\", SK_METHOD_TOUCH(), 5)"), QStringLiteral("SK_METHOD_INT"))
        && rejects(QStringLiteral("GETMETHF(\"SK_METHOD_LABEL\", SK_METHOD_TOUCH())"), QStringLiteral("SK_METHOD_LABEL"))
        && rejects(QStringLiteral("GETMETHF(\"SK_METHOD_SCALE\", 0.0, \"wrong\")"), QStringLiteral("SK_METHOD_SCALE"))
        && storage.getSystemVariable(QStringLiteral("FLAG"), 0) == 1;
}

int run_extension_roundtrip(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    const QStringList args = app.arguments();
    if (args.size() == 1) {
        if (!compoundSuffixTokens() || !compoundFamilyTokens()) return 34;
        if (!skStringCalls()) return 33;
        if (!skGetMethF()) return 32;
        if (!skInputAndAnimeTimer()) return 31;
        if (!mapDictionarySlotOrder()) return 30;
        if (!extensionResetLists()) return 29;
        if (!extensionObjectsBelongToGameInstance()) return 28;
        QTemporaryDir dir;
        for (const QString& mode : {QString("write"), QString("read")}) {
            QProcess child;
            child.start(app.applicationFilePath(), {mode, dir.path()});
            if (!child.waitForFinished(30000) || child.exitStatus() != QProcess::NormalExit || child.exitCode()) {
                child.kill(); child.waitForFinished();
                dir.setAutoRemove(false);
                const QByteArray diagnostics = child.readAllStandardError();
                std::fprintf(stderr, "extension roundtrip mode=%s exit=%d status=%d error=%s artifacts=%s\n%s\n",
                             qPrintable(mode), child.exitCode(), int(child.exitStatus()),
                             qPrintable(child.errorString()), qPrintable(dir.path()), diagnostics.constData());
                return 1;
            }
            std::fprintf(stderr, "%s process: payload, live objects and save assertions passed\n", qPrintable(mode));
        }
        return 0;
    }
    if (args.size() != 3 || (args[1] != "write" && args[1] != "read")) return 20;
    // Compile every command/query during the real public game load. expressionAst
    // is a load-time API and intentionally rejects new source after finalization.
    const QStringList commands{"RESULT = MAP_SET(\"M\", \"a\", \"changed\")",
        "SAVEDATA 0, \"extensions\"", "SAVEGLOBAL", "LOADGLOBAL"};
    QStringList queries;
    for (bool global : {false, true}) {
        const QString x = global ? "GX" : "X", t = global ? "GT" : "T";
        queries << QString("XML_TOSTR(\"%1\")").arg(x)
            << QString("DT_CELL_GET(\"%1\", 0, \"id\")").arg(t)
            << QString("DT_CELL_GET(\"%1\", 1, \"id\")").arg(t)
            << QString("DT_CELL_GETS(\"%1\", 0, \"name\")").arg(t)
            << QString("DT_CELL_GETS(\"%1\", 1, \"name\")").arg(t)
            << QString("DT_CELL_GETS(\"%1\", 2, \"name\")").arg(t)
            << QString("DT_CELL_GETS(\"%1\", 0, \"odd &\\\"名\")").arg(t)
            << QString("DT_SELECT(\"%1\", \"name IS NULL\")").arg(t)
            << QString("DT_SELECT(\"%1\", \"name = 'A&B<界>\\\"'\")").arg(t);
    }
    queries << "MAP_EXIST(\"UNLISTED\")" << "XML_EXIST(\"UNLISTED_XML\")" << "DT_EXIST(\"UNLISTED_DT\")";
    EraEngine game;
    const auto put = [&](const QString& path, const QByteArray& bytes) {
        QFile file(args[2] + "/" + path);
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size()) return false;
        file.close();
        if (game.getFileSystem()->hasPreloadedTree())
            game.getFileSystem()->recordFile(file.fileName());
        return true;
    };
    if (args[1] == "write") {
        if (!QDir(args[2]).mkpath("CSV/sub/deep") || !QDir(args[2]).mkpath("ERB")
            || !put("ERB/main.ERB", (QStringList{"@SYSTEM_TITLE", "QUIT", "@ROUNDTRIP_PROBE"}
                + commands + [&] {
                    QStringList lines;
                    for (const auto& query : queries) {
                        const bool str = query.startsWith("MAP_GET") || query.startsWith("XML_TOSTR") || query.startsWith("DT_CELL_GETS");
                        lines << (str ? "RESULTS '= " : "RESULT = ") + query;
                    }
                    return lines;
                }() + QStringList{"RETURN"}).join('\n').toUtf8())
            || !put("emuera.config", QStringLiteral("大文字小文字の違いを無視する:YES\nSystemSaveInBinary:YES\nサブディレクトリを検索する:NO\n").toUtf8())
            || !put("CSV/VariableSize.csv", compactVariableSizes + "SAVE_MAPS,WRONG_SOURCE\n")
            || !put("CSV/NotVarExt.csv", "SAVE_MAPS,WRONG_FILE\n")
            || !put("CSV/VarExt.csv", "; lists from the real game load path\nsave_maps,M,missing,m,M\nSAVE_XMLS,X\nSAVE_DTS,T\n")
            || !put("CSV/sub/VarExtOther.csv", "GLOBAL_MAPS,G,G\nglobal_xmls,GX\nGLOBAL_DTS,GT\nSAVE_MAPS,M,tail\n")
            || !put("CSV/sub/deep/VarExtMore.csv", "SAVE_MAPS,last,tail\n")) return 21;
    }
    game.setGameDirectory(args[2]);
    if (game.hasError()) { std::fprintf(stderr, "public game load failed: %s\n", qPrintable(args[2])); return 22; }
    VariableStorage& storage = *game.getVariableStorage();
    const auto& config = storage.variableConfig();
    if (config.extensionKeys(false, "MAPS") != QStringList{"M", "missing", "m", "tail", "last"}
        || config.extensionKeys(false, "XMLS") != QStringList{"X"}
        || config.extensionKeys(false, "DTS") != QStringList{"T"}
        || config.extensionKeys(true, "MAPS") != QStringList{"G"}
        || config.extensionKeys(true, "XMLS") != QStringList{"GX"}
        || config.extensionKeys(true, "DTS") != QStringList{"GT"}) return 23;
    ExecutionEngine& engine = *game.getExecutionEngine();
    ExpressionEvaluator& evaluator = *game.getExpressionEvaluator();
    EraParseTable& table = *game.getParseTable();
    const auto* probe = table.userFunction("ROUNDTRIP_PROBE");
    if (!probe) { std::fprintf(stderr, "public load did not compile ROUNDTRIP_PROBE\n"); return 27; }
    const int firstCommand = probe->labelLine + 1;
    const auto instructionAt = [&](qsizetype index) -> const execution::Instruction* {
        return index < 0 ? nullptr : table.instructionAt(probe->script, firstCommand + int(index));
    };
    QStringList errors;
    QObject::connect(&engine, &ExecutionEngine::errorOccurred, [&](const QString& error) { errors << error; });
    // SAVEDATA/SAVEGLOBAL preserve RESULT; MAP_SET and LOADGLOBAL return 1.
    const auto run = [&](const QString& text, qint64 expectedResult = -999) {
        errors.clear();
        storage.setSystemVariable("RESULT", 0, -999);
        const auto* line = instructionAt(commands.indexOf(text));
        if (!line || line->isError || !line->argument.typeOk) {
            std::fprintf(stderr, "command=%s load error=%s RESULT=%lld\n", qPrintable(text),
                line ? qPrintable(line->errMes() + line->argument.typeError) : "missing line",
                static_cast<long long>(storage.getSystemVariable("RESULT", 0)));
            return false;
        }
        const bool executed = engine.executeInstruction(*line, probe->scopeId);
        const bool ok = executed && errors.isEmpty() && storage.getSystemVariable("RESULT", 0) == expectedResult;
        if (!ok) std::fprintf(stderr, "command=%s errors=[%s] RESULT=%lld expected=%lld\n",
            qPrintable(text), qPrintable(errors.join(" | ")),
            static_cast<long long>(storage.getSystemVariable("RESULT", 0)),
            static_cast<long long>(expectedResult));
        return ok;
    };
    if (args.at(1) == "write") {
        // Simulate objects loaded from an old EM save; then mutate through commands.
        EraBinaryData::Extension m; m.tag = 0x20; m.key = "M"; m.pairs = {{"z", "界"}, {"a", "2"}};
        auto g = m; g.key = "G";
        EraBinaryData::Extension x; x.tag = 0x21; x.key = "X"; x.strings = {"<root><b k=\"v\">界</b><a /></root>"};
        EraBinaryData::Extension t; t.tag = 0x22; t.key = "T";
        t.strings = {
            "<xs:schema id=\"T_x0020__x0026__x0020__x0022_界\" xmlns:xs=\"http://www.w3.org/2001/XMLSchema\" xmlns:msdata=\"urn:schemas-microsoft-com:xml-msdata\" msdata:CaseSensitive=\"false\"><xs:element name=\"T_x0020__x0026__x0020__x0022_界\"><xs:complexType><xs:sequence><xs:element name=\"id\" type=\"xs:long\" minOccurs=\"1\"/><xs:element name=\"name\" type=\"xs:string\" minOccurs=\"0\"/><xs:element name=\"odd_x0020__x0026__x0022_名\" type=\"xs:string\" minOccurs=\"1\" default=\"D&amp;&lt;&gt;&quot;界\"/><xs:element name=\"count\" type=\"xs:int\" minOccurs=\"0\" default=\"42\"/></xs:sequence></xs:complexType></xs:element></xs:schema>",
            "<DocumentElement xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\"><T_x0020__x0026__x0020__x0022_界><id>7</id><name>A&amp;B&lt;界&gt;&quot;</name><odd_x0020__x0026__x0022_名>D&amp;&lt;&gt;&quot;界</odd_x0020__x0026__x0022_名><count>3</count></T_x0020__x0026__x0020__x0022_界><T_x0020__x0026__x0020__x0022_界><id>2</id><name/></T_x0020__x0026__x0020__x0022_界><T_x0020__x0026__x0020__x0022_界><id>9</id></T_x0020__x0026__x0020__x0022_界><T_x0020__x0026__x0020__x0022_界><id>11</id><name xsi:nil=\"true\"/></T_x0020__x0026__x0020__x0022_界></DocumentElement>"};
        auto gx = x; gx.key = "GX";
        auto gt = t; gt.key = "GT";
        auto unlisted = m; unlisted.key = "UNLISTED";
        auto ux = x; ux.key = "UNLISTED_XML";
        auto ut = t; ut.key = "UNLISTED_DT";
        if (!ExtensionSaveAdapter::restore(storage, {m, g, x, gx, t, gt, unlisted, ux, ut})) return 2;
        if (!run("RESULT = MAP_SET(\"M\", \"a\", \"changed\")", 1)
            || !run("SAVEDATA 0, \"extensions\"") || !run("SAVEGLOBAL")) return 3;
    } else {
        if (!engine.loadSaveSnapshot(0) || !errors.isEmpty()) return 4;
        if (!run("LOADGLOBAL", 1)) return 5;
    }
    const auto checkFiles = [&] {
        for (bool global : {false, true}) {
            QFile file(args.at(2) + (global ? "/sav/global.sav" : "/sav/save00.sav"));
            EraBinaryData::Document doc;
            if (!file.open(QIODevice::ReadOnly) || !EraBinaryData::decode(file.readAll(), doc)
                || !expectedExtensions(doc.extensions, global)) {
                std::fprintf(stderr, "unexpected wire values/structure/order: %s extensions=%lld\n",
                             qPrintable(file.fileName()), static_cast<long long>(doc.extensions.size()));
                return false;
            }
        }
        return true;
    };
    // Inspect actual files in both processes, including the first serialization.
    if (!checkFiles()) return 6;
    // Query restored objects through the same evaluator used by ERB commands.
    const auto valueIs = [&](const QString& expr, const QVariant& expected) {
        errors.clear();
        const auto queryIndex = queries.indexOf(expr);
        const auto* line = queryIndex < 0 ? nullptr : instructionAt(commands.size() + queryIndex);
        const auto value = line && !line->isError && line->argument.typeOk && line->arguments.size() > 1
            ? line->arguments[1].value : execution::ExprPtr{};
        const QVariant actual = value ? evaluator.evaluate(*value, &storage, nullptr, probe->scopeId) : QVariant();
        if (!errors.isEmpty() || !actual.isValid() || actual != expected) {
            std::fprintf(stderr, "query=%s actual=%s (%s) expected=%s (%s) errors=[%s]\n",
                qPrintable(expr), qPrintable(actual.toString()), actual.typeName() ? actual.typeName() : "invalid",
                qPrintable(expected.toString()), expected.typeName(), qPrintable(errors.join(" | ")));
            return false;
        }
        return true;
    };
    for (bool global : {false, true}) {
        const QString x = global ? "GX" : "X", t = global ? "GT" : "T";
        // Retain imported XML structure, DT row identity, null/default and escaping cases.
        if (!valueIs(QString("XML_TOSTR(\"%1\")").arg(x), "<root><b k=\"v\">界</b><a /></root>")
            || !valueIs(QString("DT_CELL_GET(\"%1\", 0, \"id\")").arg(t), qint64(7))
            || !valueIs(QString("DT_CELL_GET(\"%1\", 1, \"id\")").arg(t), qint64(2))
            || !valueIs(QString("DT_CELL_GETS(\"%1\", 0, \"name\")").arg(t), "A&B<界>\"")
            || !valueIs(QString("DT_CELL_GETS(\"%1\", 1, \"name\")").arg(t), "")
            || !valueIs(QString("DT_CELL_GETS(\"%1\", 2, \"name\")").arg(t), "")
            || !valueIs(QString("DT_CELL_GETS(\"%1\", 0, \"odd &\\\"名\")").arg(t), "D&<>\"界")
            || !valueIs(QString("DT_SELECT(\"%1\", \"name IS NULL\")").arg(t), qint64(2))
            || !valueIs(QString("DT_SELECT(\"%1\", \"name = 'A&B<界>\\\"'\")").arg(t), qint64(1))) return 7;
    }
    const qint64 unlistedExists = args[1] == "write" ? 1 : 0;
    if (!valueIs("MAP_EXIST(\"UNLISTED\")", unlistedExists)
        || !valueIs("XML_EXIST(\"UNLISTED_XML\")", unlistedExists)
        || !valueIs("DT_EXIST(\"UNLISTED_DT\")", unlistedExists)) return 8;
    if (args.at(1) == "read") {
        QFile before(args.at(2) + "/sav/save00.sav"), globalBefore(args.at(2) + "/sav/global.sav");
        if (!before.open(QIODevice::ReadOnly) || !globalBefore.open(QIODevice::ReadOnly)) return 10;
        const QByteArray expected = before.readAll(), globalExpected = globalBefore.readAll();
        before.close(); globalBefore.close();
        if (!run("SAVEDATA 0, \"extensions\"") || !run("SAVEGLOBAL") || !checkFiles()) return 11;
        QFile after(args.at(2) + "/sav/save00.sav"), globalAfter(args.at(2) + "/sav/global.sav");
        if (!after.open(QIODevice::ReadOnly) || !globalAfter.open(QIODevice::ReadOnly)) return 12;
        EraBinaryData::Document saved, restored;
        if (!EraBinaryData::decode(expected, saved) || !EraBinaryData::decode(after.readAll(), restored)) return 13;
        // LASTLOAD metadata may change; extension structure and order must not.
        saved.variables.clear(); saved.characters.clear();
        restored.variables.clear(); restored.characters.clear();
        QByteArray a, b;
        if (!EraBinaryData::encode(saved, a) || !EraBinaryData::encode(restored, b) || a != b
            || globalExpected != globalAfter.readAll()) return 14;
    }
    if (!put("emuera.config", QStringLiteral("大文字小文字の違いを無視する:NO\nSystemSaveInBinary:YES\n").toUtf8())) return 24;
    game.reload();
    if (game.hasError() || storage.variableConfig().extensionKeys(false, "MAPS") != QStringList{"M", "tail", "last"}
        || !storage.variableConfig().extensionKeys(true, "XMLS").isEmpty()) return 25;
    // Restore the default for the next independent process.
    if (!put("emuera.config", QStringLiteral("大文字小文字の違いを無視する:YES\nSystemSaveInBinary:YES\n").toUtf8())) return 26;
    return 0;
}
} // namespace

// ===========================================================================
// 原 test_ecd_command_coverage.cpp
// ===========================================================================
namespace ecd_command_coverage {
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
// test_ecd_command_coverage.cpp —— ecd/docs 命令表覆盖（识别层）
//
// 命令名取自仓库内 ecd/docs（reference/ERB_Commands.html、
// translation/Command.html、ERB_Statements.html）。本测试断言引擎的
// **解析层**认识这些名字（AstBuilder::isKnownInstructionName）——
// 不认识 = 脚本里会被当成「未识别指令 / 未定义函数」静默跳过。
//
// 文档里混入的关键字/变量名/实参说明（如 IF/ELSE/ENDIF/WEND/DAY/FLAG/XXX）
// 不是指令，列入下面的 kNotCommands 白名单。
// ---------------------------------------------------------------------------


static int g_failures = 0;

int run_ecd_command_coverage(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);
    qDebug() << "ecd/docs 命令表覆盖（识别层）";
    qDebug() << "==================================";

    const QStringList kDocNames = {
    QStringLiteral("ABS"),
    QStringLiteral("ADDCHARA"),
    QStringLiteral("ADDCOPYCHARA"),
    QStringLiteral("ADDDEFCHARA"),
    QStringLiteral("ADDSPCHARA"),
    QStringLiteral("ADDVOIDCHARA"),
    QStringLiteral("ALIGNMENT"),
    QStringLiteral("ARRAYCOPY"),
    QStringLiteral("ARRAYREMOVE"),
    QStringLiteral("ARRAYSHIFT"),
    QStringLiteral("ARRAYSORT"),
    QStringLiteral("ASSERT"),
    QStringLiteral("ASSI"),
    QStringLiteral("AWAIT"),
    QStringLiteral("BACK"),
    QStringLiteral("BAR"),
    QStringLiteral("BARSTR"),
    QStringLiteral("BEGIN"),
    QStringLiteral("BOLD"),
    QStringLiteral("BREAK"),
    QStringLiteral("CALL"),
    QStringLiteral("CALLF"),
    QStringLiteral("CALLFORM"),
    QStringLiteral("CALLFORMF"),
    QStringLiteral("CALLNAME"),
    QStringLiteral("CALLTRAIN"),
    QStringLiteral("CASE"),
    QStringLiteral("CASEELSE"),
    QStringLiteral("CATCH"),
    QStringLiteral("CBG"),
    QStringLiteral("CBGCLEAR"),
    QStringLiteral("CBGCLEARBUTTON"),
    QStringLiteral("CBGREMOVEBMAP"),
    QStringLiteral("CBGREMOVERANGE"),
    QStringLiteral("CBGSETBMAPG"),
    QStringLiteral("CBGSETBUTTONSPRITE"),
    QStringLiteral("CBGSETG"),
    QStringLiteral("CBGSETSPRITE"),
    QStringLiteral("CDOWN"),
    QStringLiteral("CENTER"),
    QStringLiteral("CFLAG"),
    QStringLiteral("CHARANUM"),
    QStringLiteral("CHARATU"),
    QStringLiteral("CHKDATA"),
    QStringLiteral("CHKFONT"),
    QStringLiteral("CLEARBIT"),
    QStringLiteral("CLEARLINE"),
    QStringLiteral("CLEARTEXTBOX"),
    QStringLiteral("CLIENTHEIGHT"),
    QStringLiteral("CLIENTWIDTH"),
    QStringLiteral("COLOR"),
    QStringLiteral("COLOR_FROMNAME"),
    QStringLiteral("COLOR_FROMRGB"),
    QStringLiteral("COM_ABLE"),
    QStringLiteral("CONTINUE"),
    QStringLiteral("COPYCHARA"),
    QStringLiteral("COUNT"),
    QStringLiteral("CSTR"),
    QStringLiteral("CSVABL"),
    QStringLiteral("CSVBASE"),
    QStringLiteral("CSVCALLNAME"),
    QStringLiteral("CSVCFLAG"),
    QStringLiteral("CSVCSTR"),
    QStringLiteral("CSVEQUIP"),
    QStringLiteral("CSVEXP"),
    QStringLiteral("CSVJULE"),
    QStringLiteral("CSVMARK"),
    QStringLiteral("CSVMASTERNAME"),
    QStringLiteral("CSVNAME"),
    QStringLiteral("CSVNICKNAME"),
    QStringLiteral("CSVRELATION"),
    QStringLiteral("CSVTALENT"),
    QStringLiteral("CUP"),
    QStringLiteral("CUPCHECK"),
    QStringLiteral("CURRENTALIGN"),
    QStringLiteral("CURRENTREDRAW"),
    QStringLiteral("CUSTOMDRAWLINE"),
    QStringLiteral("CVARSET"),
    QStringLiteral("DATA"),
    QStringLiteral("DATALIST"),
    QStringLiteral("DAY"),
    QStringLiteral("DEBUG"),
    QStringLiteral("DEBUGPRINT"),
    QStringLiteral("DEBUGPRINTFORM"),
    QStringLiteral("DEBUGPRINTFORML"),
    QStringLiteral("DEBUGPRINTL"),
    QStringLiteral("DELALLCHARA"),
    QStringLiteral("DELCHARA"),
    QStringLiteral("DELDATA"),
    QStringLiteral("DIM"),
    QStringLiteral("DIMS"),
    QStringLiteral("DITEMTYPE"),
    QStringLiteral("DO"),
    QStringLiteral("DOTRAIN"),
    QStringLiteral("DOWN"),
    QStringLiteral("DRAWLINE"),
    QStringLiteral("DRAWLINEFORM"),
    QStringLiteral("DUMPRAND"),
    QStringLiteral("ELSE"),
    QStringLiteral("ELSEIF"),
    QStringLiteral("ENCODETOUNI"),
    QStringLiteral("ENDCATCH"),
    QStringLiteral("ENDDATA"),
    QStringLiteral("ENDFUNC"),
    QStringLiteral("ENDIF"),
    QStringLiteral("ENDLIST"),
    QStringLiteral("ENDNOSKIP"),
    QStringLiteral("ENDSELECT"),
    QStringLiteral("ERH"),
    QStringLiteral("ESCAPE"),
    QStringLiteral("EXISTCSV"),
    QStringLiteral("EXPLV"),
    QStringLiteral("FINDCHARA"),
    QStringLiteral("FINDELEMENT"),
    QStringLiteral("FINDLASTCHARA"),
    QStringLiteral("FINDLASTELEMENT"),
    QStringLiteral("FIRST"),
    QStringLiteral("FLAG"),
    QStringLiteral("FONTBOLD"),
    QStringLiteral("FONTITALIC"),
    QStringLiteral("FONTREGULAR"),
    QStringLiteral("FONTSTYLE"),
    QStringLiteral("FOR"),
    QStringLiteral("FORCEKANA"),
    QStringLiteral("FORCEWAIT"),
    QStringLiteral("FORM"),
    QStringLiteral("FORMS"),
    QStringLiteral("FORWARD"),
    QStringLiteral("FUNC"),
    QStringLiteral("GCLEAR"),
    QStringLiteral("GCREATE"),
    QStringLiteral("GCREATED"),
    QStringLiteral("GCREATEFROMFILE"),
    QStringLiteral("GDISPOSE"),
    QStringLiteral("GDRAWG"),
    QStringLiteral("GDRAWGWITHMASK"),
    QStringLiteral("GDRAWSPRITE"),
    QStringLiteral("GETBGCOLOR"),
    QStringLiteral("GETBIT"),
    QStringLiteral("GETCHARA"),
    QStringLiteral("GETCOLOR"),
    QStringLiteral("GETDEFBGCOLOR"),
    QStringLiteral("GETDEFCOLOR"),
    QStringLiteral("GETEXPLV"),
    QStringLiteral("GETFOCUSCOLOR"),
    QStringLiteral("GETFONT"),
    QStringLiteral("GETKEY"),
    QStringLiteral("GETKEYTRIGGERED"),
    QStringLiteral("GETMILLISECOND"),
    QStringLiteral("GETNUM"),
    QStringLiteral("GETPALAMLV"),
    QStringLiteral("GETSECOND"),
    QStringLiteral("GETSPCHARA"),
    QStringLiteral("GETSTYLE"),
    QStringLiteral("GETTIME"),
    QStringLiteral("GFILLRECTANGLE"),
    QStringLiteral("GGETCOLOR"),
    QStringLiteral("GHEIGHT"),
    QStringLiteral("GLOAD"),
    QStringLiteral("GLOBAL"),
    QStringLiteral("GLOBALS"),
    QStringLiteral("GOTO"),
    QStringLiteral("GOTOFORM"),
    QStringLiteral("GRAPHICS"),
    QStringLiteral("GSAVE"),
    QStringLiteral("GSETBRUSH"),
    QStringLiteral("GSETCOLOR"),
    QStringLiteral("GSETFONT"),
    QStringLiteral("GSETPEN"),
    QStringLiteral("GWIDTH"),
    QStringLiteral("HTML"),
    QStringLiteral("HTML_PRINT"),
    QStringLiteral("HTML_TAGSPLIT"),
    QStringLiteral("ID"),
    QStringLiteral("IF"),
    QStringLiteral("INITRAND"),
    QStringLiteral("INPUT"),
    QStringLiteral("INPUTMOUSEKEY"),
    QStringLiteral("INPUTS"),
    QStringLiteral("INRANGE"),
    QStringLiteral("INVERTBIT"),
    QStringLiteral("IS"),
    QStringLiteral("ISACTIVE"),
    QStringLiteral("ISASSI"),
    QStringLiteral("ISNUMERIC"),
    QStringLiteral("ISSKIP"),
    QStringLiteral("ITALIC"),
    QStringLiteral("JUMP"),
    QStringLiteral("JUMPFORM"),
    QStringLiteral("KOJO_"),
    QStringLiteral("LC"),
    QStringLiteral("LCNT"),
    QStringLiteral("LEFT"),
    QStringLiteral("LIMIT"),
    QStringLiteral("LINECOUNT"),
    QStringLiteral("LINEISEMPTY"),
    QStringLiteral("LOADDATA"),
    QStringLiteral("LOADGAME"),
    QStringLiteral("LOADGLOBAL"),
    QStringLiteral("LOCALS"),
    QStringLiteral("LOOP"),
    QStringLiteral("MASTER"),
    QStringLiteral("MASTERNAME"),
    QStringLiteral("MAX"),
    QStringLiteral("MIN"),
    QStringLiteral("MONEYSTR"),
    QStringLiteral("MOUSESKIP"),
    QStringLiteral("MOUSEX"),
    QStringLiteral("MOUSEY"),
    QStringLiteral("NAME"),
    QStringLiteral("NEXT"),
    QStringLiteral("NICKNAME"),
    QStringLiteral("NO"),
    QStringLiteral("NOSKIP"),
    QStringLiteral("ONEINPUT"),
    QStringLiteral("ONEINPUTS"),
    QStringLiteral("OUTPUTLOG"),
    QStringLiteral("PALAMLV"),
    QStringLiteral("PICKUPCHARA"),
    QStringLiteral("POWER"),
    QStringLiteral("PRINT"),
    QStringLiteral("PRINTBUTTON"),
    QStringLiteral("PRINTC"),
    QStringLiteral("PRINTCPERLINE"),
    QStringLiteral("PRINTDATA"),
    QStringLiteral("PRINTFORM"),
    QStringLiteral("PRINTFORML"),
    QStringLiteral("PRINTFORMW"),
    QStringLiteral("PRINTL"),
    QStringLiteral("PRINTPLAIN"),
    QStringLiteral("PRINTS"),
    QStringLiteral("PRINTSDW"),
    QStringLiteral("PRINTSINGLE"),
    QStringLiteral("PRINTSL"),
    QStringLiteral("PRINTV"),
    QStringLiteral("PRINT_IMG"),
    QStringLiteral("PRINT_RECT"),
    QStringLiteral("PRINT_SPACE"),
    QStringLiteral("PUTFORM"),
    QStringLiteral("QUIT"),
    QStringLiteral("RAND"),
    QStringLiteral("RANDDATA"),
    QStringLiteral("RANDOMIZE"),
    QStringLiteral("REDRAW"),
    QStringLiteral("REGULAR"),
    QStringLiteral("REND"),
    QStringLiteral("REPEAT"),
    QStringLiteral("REPLACE"),
    QStringLiteral("RESETBGCOLOR"),
    QStringLiteral("RESETCOLOR"),
    QStringLiteral("RESETDATA"),
    QStringLiteral("RESETGLOBAL"),
    QStringLiteral("RESET_STAIN"),
    QStringLiteral("RESULT"),
    QStringLiteral("RESULTS"),
    QStringLiteral("RETURN"),
    QStringLiteral("RETURNF"),
    QStringLiteral("RETURNFORM"),
    QStringLiteral("REUSELASTLINE"),
    QStringLiteral("RIGHT"),
    QStringLiteral("SAVEDATA"),
    QStringLiteral("SAVEGAME"),
    QStringLiteral("SAVEGLOBAL"),
    QStringLiteral("SAVENOS"),
    QStringLiteral("SELECTCASE"),
    QStringLiteral("SELECTCOM"),
    QStringLiteral("SETANIMETIMER"),
    QStringLiteral("SETBGCOLOR"),
    QStringLiteral("SETBGCOLORBYNAME"),
    QStringLiteral("SETBIT"),
    QStringLiteral("SETCOLOR"),
    QStringLiteral("SETCOLORBYNAME"),
    QStringLiteral("SETFONT"),
    QStringLiteral("SETSTYLE"),
    QStringLiteral("SHOW_STATUS"),
    QStringLiteral("SHOW_USERCOM"),
    QStringLiteral("SIF"),
    QStringLiteral("SIGN"),
    QStringLiteral("SKIPDISP"),
    QStringLiteral("SORTCHARA"),
    QStringLiteral("SPLIT"),
    QStringLiteral("SPRITE"),
    QStringLiteral("SPRITEANIMEADDFRAME"),
    QStringLiteral("SPRITEANIMECREATE"),
    QStringLiteral("SPRITECREATE"),
    QStringLiteral("SPRITECREATED"),
    QStringLiteral("SPRITEDISPOSE"),
    QStringLiteral("SPRITEGETCOLOR"),
    QStringLiteral("SPRITEHEIGHT"),
    QStringLiteral("SPRITEMOVE"),
    QStringLiteral("SPRITEPOSX"),
    QStringLiteral("SPRITEPOSY"),
    QStringLiteral("SPRITESETPOS"),
    QStringLiteral("SPRITEWIDTH"),
    QStringLiteral("SQRT"),
    QStringLiteral("STAIN"),
    QStringLiteral("STOPCALLTRAIN"),
    QStringLiteral("STR"),
    QStringLiteral("STRCOUNT"),
    QStringLiteral("STRDATA"),
    QStringLiteral("STRFIND"),
    QStringLiteral("STRFINDU"),
    QStringLiteral("STRLEN"),
    QStringLiteral("STRLENFORM"),
    QStringLiteral("STRLENFORMU"),
    QStringLiteral("STRLENS"),
    QStringLiteral("STRLENSU"),
    QStringLiteral("STRLENU"),
    QStringLiteral("SUBSTRING"),
    QStringLiteral("SUBSTRINGU"),
    QStringLiteral("SWAP"),
    QStringLiteral("SWAPCHARA"),
    QStringLiteral("TA"),
    QStringLiteral("TARGET"),
    QStringLiteral("TEST"),
    QStringLiteral("TEXTRENDERER"),
    QStringLiteral("THROW"),
    QStringLiteral("TINPUT"),
    QStringLiteral("TINPUTS"),
    QStringLiteral("TITLE"),
    QStringLiteral("TO"),
    QStringLiteral("TOFULL"),
    QStringLiteral("TOHALF"),
    QStringLiteral("TOINT"),
    QStringLiteral("TOLOWER"),
    QStringLiteral("TONEINPUT"),
    QStringLiteral("TONEINPUTS"),
    QStringLiteral("TOOLTIP_SETCOLOR"),
    QStringLiteral("TOOLTIP_SETDELAY"),
    QStringLiteral("TOOLTIP_SETDURATION"),
    QStringLiteral("TOSTR"),
    QStringLiteral("TOUPPER"),
    QStringLiteral("TRAIN"),
    QStringLiteral("TRAINNAME"),
    QStringLiteral("TRYC"),
    QStringLiteral("TRYCALL"),
    QStringLiteral("TRYCALLFORM"),
    QStringLiteral("TRYCALLLIST"),
    QStringLiteral("TRYCCALL"),
    QStringLiteral("TRYCCALLFORM"),
    QStringLiteral("TRYCGOTO"),
    QStringLiteral("TRYCGOTOFORM"),
    QStringLiteral("TRYCJUMP"),
    QStringLiteral("TRYCJUMPFORM"),
    QStringLiteral("TRYGOTO"),
    QStringLiteral("TRYGOTOFORM"),
    QStringLiteral("TRYGOTOLIST"),
    QStringLiteral("TRYJUMP"),
    QStringLiteral("TRYJUMPFORM"),
    QStringLiteral("TRYJUMPLIST"),
    QStringLiteral("TRYLIST"),
    QStringLiteral("TWAIT"),
    QStringLiteral("UNICODE"),
    QStringLiteral("UNKNOWN_FUNC"),
    QStringLiteral("UP"),
    QStringLiteral("UPCHECK"),
    QStringLiteral("VARSET"),
    QStringLiteral("VARSIZE"),
    QStringLiteral("WAIT"),
    QStringLiteral("WAITANYKEY"),
    QStringLiteral("WEND"),
    QStringLiteral("WHILE"),
    QStringLiteral("WINAPI"),
    QStringLiteral("XXX"),
    QStringLiteral("YYY"),
    QStringLiteral("ZZZ")
    };

    // 文档中出现的「非指令」记号：控制流关键字 / 变量名 / 实参占位 / 示例噪声
    static const QSet<QString> kNotCommands = {
        // 控制流关键字（由解析层结构处理，不走指令表）
        QStringLiteral("IF"), QStringLiteral("ELSE"), QStringLiteral("ELSEIF"),
        QStringLiteral("ENDIF"), QStringLiteral("WHILE"), QStringLiteral("WEND"),
        QStringLiteral("FOR"), QStringLiteral("NEXT"), QStringLiteral("REPEAT"),
        QStringLiteral("LOOP"), QStringLiteral("BREAK"), QStringLiteral("CONTINUE"),
        QStringLiteral("SELECTCASE"), QStringLiteral("CASE"), QStringLiteral("CASEELSE"),
        QStringLiteral("ENDSELECT"), QStringLiteral("CATCH"), QStringLiteral("ENDCATCH"),
        QStringLiteral("DO"), QStringLiteral("TO"), QStringLiteral("IS"), QStringLiteral("TRYC"),
        QStringLiteral("DIM"), QStringLiteral("DIMS"), QStringLiteral("ERH"),
        QStringLiteral("FUNC"), QStringLiteral("ENDFUNC"), QStringLiteral("DITEMTYPE"),
        // 变量名（非指令）
        QStringLiteral("DAY"), QStringLiteral("MONEY"), QStringLiteral("FLAG"),
        QStringLiteral("TFLAG"), QStringLiteral("CFLAG"), QStringLiteral("CSTR"),
        QStringLiteral("UP"), QStringLiteral("DOWN"), QStringLiteral("CUP"),
        QStringLiteral("CDOWN"), QStringLiteral("EXPLV"), QStringLiteral("PALAMLV"),
        QStringLiteral("STAIN"), QStringLiteral("TARGET"), QStringLiteral("ASSI"),
        QStringLiteral("MASTER"), QStringLiteral("NO"), QStringLiteral("NAME"),
        QStringLiteral("CALLNAME"), QStringLiteral("NICKNAME"), QStringLiteral("MASTERNAME"),
        QStringLiteral("CSVNAME"), QStringLiteral("CSVCALLNAME"), QStringLiteral("CSVNICKNAME"),
        QStringLiteral("CSVMASTERNAME"), QStringLiteral("CSVABL"), QStringLiteral("CSVBASE"),
        QStringLiteral("CSVCFLAG"), QStringLiteral("CSVCSTR"), QStringLiteral("CSVEQUIP"),
        QStringLiteral("CSVEXP"), QStringLiteral("CSVJULE"), QStringLiteral("CSVMARK"),
        QStringLiteral("CSVRELATION"), QStringLiteral("CSVTALENT"), QStringLiteral("GLOBAL"),
        QStringLiteral("GLOBALS"), QStringLiteral("LOCALS"), QStringLiteral("RESULT"),
        QStringLiteral("RESULTS"), QStringLiteral("RANDDATA"), QStringLiteral("SELECTCOM"),
        QStringLiteral("TRAINNAME"), QStringLiteral("CHARANUM"), QStringLiteral("LINECOUNT"),
        QStringLiteral("MONEYSTR"), QStringLiteral("BARSTR"), QStringLiteral("STR"),
        QStringLiteral("FIRST"), QStringLiteral("NEXT"), QStringLiteral("TEST"),
        QStringLiteral("XXX"), QStringLiteral("YYY"), QStringLiteral("ZZZ"),
        QStringLiteral("UNKNOWN_FUNC"), QStringLiteral("WINAPI"), QStringLiteral("REND"),
        QStringLiteral("LCNT"), QStringLiteral("KOJO_"), QStringLiteral("ID"),
        QStringLiteral("COM_ABLE"), QStringLiteral("SHOW_STATUS"), QStringLiteral("SHOW_USERCOM"),
        QStringLiteral("TRAIN"), QStringLiteral("GRAPHICS"), QStringLiteral("HTML"),
        QStringLiteral("CBG"), QStringLiteral("SPRITE"),
        // 排序方向 / 配置值 / 调试模式 / 变量 —— 都不是指令
        QStringLiteral("BACK"), QStringLiteral("FORWARD"), QStringLiteral("DEBUG"),
        QStringLiteral("TEXTRENDERER"), QStringLiteral("TA"), QStringLiteral("COUNT"),
        QStringLiteral("ISASSI"),
    };

    // 实参/对齐/字体样式等「值记号」（出现在命令实参里，不是指令）
    static const QSet<QString> kValueTokens = {
        QStringLiteral("LEFT"), QStringLiteral("CENTER"), QStringLiteral("RIGHT"),
        QStringLiteral("BOLD"), QStringLiteral("ITALIC"), QStringLiteral("REGULAR"),
        QStringLiteral("RGB"), QStringLiteral("FORM"), QStringLiteral("FORMS"),
        QStringLiteral("LC"), QStringLiteral("CLIENTWIDTH"), QStringLiteral("CLIENTHEIGHT"),
        QStringLiteral("COLOR"), QStringLiteral("COLOR_FROMNAME"), QStringLiteral("COLOR_FROMRGB"),
        QStringLiteral("TITLE"), QStringLiteral("SPRITE"),
    };

    QStringList unknown;
    for (const QString& n : kDocNames) {
        if (kNotCommands.contains(n) || kValueTokens.contains(n)) continue;
        if (!AstBuilder::isKnownInstructionName(n) && !isBuiltinFunction(n.toStdString()))
            unknown.append(n);
    }
    qDebug().noquote() << "\n文档命令总数" << kDocNames.size()
                       << "，其中未识别" << unknown.size();
    if (!unknown.isEmpty()) {
        qDebug().noquote() << "未识别（需补指令表/白名单）:";
        for (const QString& n : unknown) {
            qDebug().noquote() << "  [MISS]" << n;
            ++g_failures;
        }
    }

    qDebug() << "\n==============================";
    if (g_failures == 0) {
        qDebug() << "[SUCCESS] ecd 命令表全部被解析层认识";
        return 0;
    }
    qDebug() << "[FAILURE]" << g_failures << "个命令未被识别";
    return 1;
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
    failures += suite_extension::extension_registry::run_extension_registry(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_extension::extension_roundtrip::run_extension_roundtrip(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_extension::ecd_command_coverage::run_ecd_command_coverage(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    return failures == 0 ? 0 : 1;
}
