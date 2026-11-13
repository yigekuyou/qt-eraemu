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
// test_load_contracts.cpp
//
// 装载/存档流程里「以前只靠注释与调用顺序」维持的条件，现在是可观察的状态。
// 本测试锁定**越界调用是定义好的行为**：
//
//   1. 阶段机：Empty -> Loading -> Bound -> Finalized；越界入口 qWarning + no-op。
//   2. 未装载就调只读收尾步骤：不产出诊断（而不是拿空表乱报）。
//   3. 只读步骤重复调用：诊断按 origin 切片**原地替换**，跑 N 次与跑 1 次
//      逐字节相同（幂等由数据表达，不靠调用方数次数/去重）。
//   4. markLoadComplete 调两次：第二次 no-op（诊断、阶段都不变）。
//   5. 收尾后 loadScript：返回 false / 增量 append 的显式契约。
//   6. 私有名表安装前后各调一次 setPrivateScope：安装后 names 参数被忽略。
//   7. 存档前置条件 SaveReadiness 的三态可查询；新增声明会把
//     「已定稿」退回「未定稿」。
//   8. 装载入口的「脚本清单」（文件数 / 路径 / 行数）只从 ScriptData 派生：
//     同名脚本替换、同一脚本装两次、装载中途查询、cancelAndWait 之后，
//     清单与 ScriptData 逐项一致（此前是 m_scriptPaths/m_scriptLineCounts
//     两份副本，写入早于 loadScript，拒收时就会不同步）。
// ---------------------------------------------------------------------------

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QHash>
#include <QRegularExpression>
#include <QStringList>
#include <QTemporaryDir>
#include <QThreadPool>

#include <algorithm>
#include <cstdio>

#include "ast/ast_builder.h"
#include "ast/string_literal.h"
#include "ast/expression_ast.h"
#include "Content/constant_table.h"
#include "Content/erb_preprocessor.h"
#include "ast/expression_evaluator.h"
#include "ast/name_interner.h"
#include "ast/variable_table.h"
#include "erb_loader.h"
#include "game_paths.h"
#include "era_parse_table.h"
#include "load_passes.h"
#include "process_state.h"
#include "variable_storage.h"

[[maybe_unused]] static QString scopeKeyOfFunction(const VariableTable& vt, const QString& function) {
    for (const VariableDecl& d : vt.declarations()) {
        if (!d.scopeKey.isEmpty() && d.function.compare(function, Qt::CaseInsensitive) == 0)
            return d.scopeKey;
    }
    return QString();
}

static int g_failures = 0;

// 测试侧：函数名 -> 段身份文本（声明表是唯一事实来源；同名第二份取第一份）。
// 生产代码不做这种映射：运行期一律读行上的 scopeKey。

static void check(bool cond, const QString& what) {
    if (cond) qDebug().noquote() << "  [ok ]" << what;
    else { qDebug().noquote() << "  [FAIL]" << what;
        std::fprintf(stderr, "[FAIL] %s\n", qPrintable(what)); ++g_failures; }
}

static QList<LogicalLine> buildLines(EraParseTable& table, const QStringList& source) {
    QList<LogicalLine> out;
    for (int i = 0; i < source.size(); ++i) {
        out.append(AstBuilder::build(source.at(i), ScriptPosition("contracts.ERB", i + 1, 1),
            [&table](const QString& text) { return table.expressionAst(text); }));
    }
    return out;
}

// 同上，但显式给出「文件身份」（ScriptPosition::filename）：
// 同名脚本替换时，Load 切片按文件身份精确移除旧行级诊断 —— 测试要能钉住它。
static QList<LogicalLine> buildLinesAs(EraParseTable& table, const QString& file,
                                       const QStringList& source) {
    QList<LogicalLine> out;
    for (int i = 0; i < source.size(); ++i) {
        out.append(AstBuilder::build(source.at(i), ScriptPosition(file, i + 1, 1),
            [&table](const QString& text) { return table.expressionAst(text); }));
    }
    return out;
}

static QStringList g_capturedMessages;

static void captureMessage(QtMsgType, const QMessageLogContext&, const QString& msg) {
    g_capturedMessages.append(msg);
}

static bool writeUtf8(const QString& path, const QString& text) {
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly)) return false;
    f.write(text.toUtf8());
    return true;
}

// 「脚本清单」的每一条都来自 ScriptData：逐项比对（不只看总数）。
static bool manifestMatchesScriptData(const ErbLoader& loader, const EraParseTable& table) {
    if (loader.loadedFileCount() != table.scriptCount()) return false;
    for (const QString& name : table.scriptNames()) {
        const ScriptData* sd = table.script(name);
        if (!sd) return false;
        if (loader.getScriptPath(name) != sd->path) return false;
        if (loader.getScriptLineCount(name) != sd->lines.size()) return false;
    }
    return true;
}

static int countCode(const ParseDiagnostics& d, const char* code) {
    int n = 0;
    for (const ParseDiagnostic& x : d.all())
        if (x.code == QLatin1String(code)) ++n;
    return n;
}

static int countCodeInFile(const ParseDiagnostics& d, const char* code, const QString& file) {
    int n = 0;
    for (const ParseDiagnostic& x : d.all())
        if (x.code == QLatin1String(code) && x.file == file) ++n;
    return n;
}

static int diagnosticCount(const EraParseTable& table) {
    return table.parseDiagnostics().size();
}

static QList<ParseDiagnostic> withOrigin(const ParseDiagnostics& d, DiagOrigin origin) {
    QList<ParseDiagnostic> out;
    for (const ParseDiagnostic& x : d.all())
        if (x.origin == origin) out.append(x);
    return out;
}

// 把整份诊断序列化成字符串：**所有字段**（含 origin）与产生顺序都在里面。
// 幂等断言用它做逐字节比对。
static QString serializeDiagnostics(const ParseDiagnostics& d) {
    QString out;
    for (const ParseDiagnostic& x : d.all()) {
        const QStringList fields = {
            QString::number(static_cast<int>(x.origin)),
            QString::fromLatin1(diagSeverityName(x.severity)),
            QString::number(static_cast<int>(x.effect)),
            x.code, x.file, QString::number(x.line), QString::number(x.column),
            QString::number(x.length), x.position, x.message, x.snippet,
        };
        out += fields.join(QLatin1Char('\t')) + QLatin1Char('\n');
    }
    return out;
}

// texts() 是派生视图：条数一一对应，且每条 == 结构化条目的 toString()。
static bool textsConsistent(const ParseDiagnostics& d) {
    if (d.texts().size() != d.size()) return false;
    for (int i = 0; i < d.size(); ++i)
        if (d.texts().at(i) != d.all().at(i).toString()) return false;
    return true;
}

// ---------------------------------------------------------------------------
// 函数表取证（护栏测试用）
//
// 「函数名 -> 定义/形参」在运行期只有一份可查的事实：EraParseTable 的
// m_functions（userFunction / functionExistsKind / userFunctions 同一个口径）。
// 这里把一条声明的**全部字段**序列化，既用于断言具体值，也用于「重跑收尾
// 逐字段相同」的幂等比对。形参名表按段身份查（paramNamesOf 的键）。
// ---------------------------------------------------------------------------
static QSet<QString> paramNamesAt(const EraParseTable& table, const QString& script, int labelLine) {
    const QSet<QString>* names = table.paramNamesOf(eravar::segmentKeyText(script, labelLine));
    return names ? *names : QSet<QString>();
}

static QString serializeFunction(const EraParseTable& table, const QString& name) {
    const UserFunctionInfo* fn = table.userFunction(name);
    if (!fn) return QStringLiteral("<null>");
    QStringList fields;
    fields << QStringLiteral("name=%1").arg(fn->name)
           << QStringLiteral("original=%1").arg(fn->originalName)
           << QStringLiteral("script=%1").arg(fn->script)
           << QStringLiteral("labelLine=%1").arg(fn->labelLine)
           << QStringLiteral("endLine=%1").arg(fn->endLine)
           << QStringLiteral("maxArgIndex=%1").arg(fn->maxArgIndex)
           << QStringLiteral("maxArgsIndex=%1").arg(fn->maxArgsIndex)
           << QStringLiteral("isMethod=%1").arg(int(fn->isMethod))
           << QStringLiteral("returnType=%1").arg(int(fn->returnType))
           << QStringLiteral("isEvent=%1").arg(int(fn->isEvent))
           << QStringLiteral("isSystem=%1").arg(int(fn->isSystem))
           << QStringLiteral("isSingle=%1").arg(int(fn->isSingle))
           << QStringLiteral("isPri=%1").arg(int(fn->isPri))
           << QStringLiteral("isLater=%1").arg(int(fn->isLater))
           << QStringLiteral("isOnly=%1").arg(int(fn->isOnly))
           << QStringLiteral("localSize=%1").arg(fn->localSize)
           << QStringLiteral("localsSize=%1").arg(fn->localsSize)
           << QStringLiteral("paramCount=%1").arg(fn->params.size());
    for (int i = 0; i < fn->params.size(); ++i) {
        const UserParamDecl& p = fn->params.at(i);
        fields << QStringLiteral("p%1[name=%2,target=%3,index=%4,var=%5,fixed=%6,type=%7,"
                                 "typeKnown=%8,ref=%9,hasDefault=%10,defInt=%11,defStr=%12]")
                      .arg(i).arg(p.name).arg(int(p.target)).arg(p.index).arg(p.varName)
                      .arg(p.fixedIndex).arg(int(p.type)).arg(int(p.typeKnown))
                      .arg(int(p.isReference)).arg(int(p.hasDefault)).arg(p.defaultInt)
                      .arg(p.defaultStr);
    }
    return fields.join(QLatin1Char('|'));
}

// ---------------------------------------------------------------------------
// 收尾步骤 3（finalizeValidation）的夹具
//
// finalizeValidation 收一个 loadpass::LoadContext —— 那是一个**视图**（引用/
// 指针），不是拥有者。这里给一份「全部字段都是本地对象」的最小视图：不需要
// EraParseTable，也就能脱离真实装载直接驱动这一步。
//
// 表达式由固定的 resolver 顶替（这不是偷懒：本步只消费**已经建好**的 AST，
// 不再自己解析源码）：
//   * `F…` 回 nullptr —— 造出「FUNC 的操作数没有装载期 AST」这条 kArgCheck 错误；
//   * 其余回整数 0 字面量 —— 赋值右值因此有 AST，走「可解析」路径。
// 求值器/存储/常量表留空（LoadContext 的三个可空指针）。
// ---------------------------------------------------------------------------
namespace {

struct ValidationFixture {
    QHash<QString, ScriptData> scripts;
    VariableTable variables;
    QHash<QString, UserFunctionInfo> functions;
    ParseDiagnostics diags;
    QHash<QString, QList<LabelRef>> labelIndex;
    QHash<QString, QSet<QString>> paramNames;
    bool declarationsResolved = true;
    bool constProvidersReady = true;

    ValidationFixture() {
        // 一个全局常量：`K ++` 在逐行校验里被折成字面量 -> 报「变量参数无法装载」，
        // 于是同一个脚本既有**逐行校验**的错误，也有 validateArguments 的告警。
        variables.setConstInt(QStringLiteral("K"), 5);
    }

    loadpass::LoadContext context() {
        return loadpass::LoadContext{scripts, variables, functions,
                                     /*constantTable=*/nullptr, /*storage=*/nullptr,
                                     /*evaluator=*/nullptr, /*gameBaseData=*/nullptr,
                                     labelIndex, paramNames,
                                     declarationsResolved, constProvidersReady,
                                     /*strictLoadDiagnostics=*/false};
    }

    // 按给定顺序登记脚本。QHash 的遍历序与装载序无关 —— 归并键是**脚本名**。
    void addScript(const QString& name, const QStringList& source) {
        const AstResolver resolve = [](const QString& text) -> QSharedPointer<ExpressionNode> {
            if (text.startsWith(QLatin1Char('F'))) return {};
            return QSharedPointer<LiteralNode>::create(qint64(0));
        };
        ScriptData sd;
        for (int i = 0; i < source.size(); ++i)
            sd.lines.append(AstBuilder::build(source.at(i), ScriptPosition(name, i + 1, 1), resolve));
        scripts.insert(name, sd);
    }
};

// 一个脚本的夹具源：三条指令 -> 诊断（顺序：逐行校验的错误、validateArguments
// 的告警、数字字面量）。
//   `1 ++`                    -> kArgCheck 错误（逐行校验：变量参数无法装载）
//                                + kArgCheck 告警（validateArguments 读到 typeOk=false）
//   `X = 999…`                -> kNumericConversion（逐行校验的赋值分支）
QStringList validationSource(int index) {
    return {QStringLiteral("@MAIN"),
            QStringLiteral("K ++"),
            QStringLiteral("X = %1").arg(QStringLiteral("9").repeated(22) + QString::number(index % 10))};
}

QList<ParseDiagnostic> runFinalizeValidation(ValidationFixture& fixture) {
    loadpass::LoadContext ctx = fixture.context();
    // 诊断 sink 是每次运行的显式参数（3/6 的切片由驱动端 replaceOrigin 负责）。
    loadpass::finalizeValidation(ctx, fixture.diags);
    return fixture.diags.all();
}

bool sameFields(const ParseDiagnostic& x, const ParseDiagnostic& y) {
    return x.file == y.file && x.line == y.line && x.column == y.column && x.code == y.code
        && x.severity == y.severity && x.effect == y.effect && x.message == y.message
        && x.snippet == y.snippet;
}

bool sameList(const QList<ParseDiagnostic>& a, const QList<ParseDiagnostic>& b) {
    if (a.size() != b.size()) return false;
    for (int i = 0; i < a.size(); ++i)
        if (!sameFields(a.at(i), b.at(i))) return false;
    return true;
}

QList<ParseDiagnostic> withCode(const QList<ParseDiagnostic>& in, const QString& code) {
    QList<ParseDiagnostic> out;
    for (const ParseDiagnostic& d : in)
        if (d.code == code) out.append(d);
    return out;
}

}  // namespace

// AUDIT #3: declarations, built AST and installed ScriptData describe one version.
static void incrementalReplacementUsesCurrentDeclarations(bool preRegister = false) {
    const QString file = QStringLiteral("VERSION.ERB");
    const QStringList oldSource{QStringLiteral("@F"), QStringLiteral("#DIM VALUE, 3"),
                                QStringLiteral("VALUE = 123")};
    const QStringList finalSource{QStringLiteral("@F"), QStringLiteral("#DIMS VALUE, 2"),
                                  QStringLiteral("VALUE = hello")};
    ProcessState cleanState;
    EraParseTable clean(&cleanState);
    const auto expected = clean.buildScriptAst(file, finalSource);
    check(clean.loadScript(file, expected), "audit3: clean load accepted");
    clean.markLoadComplete();

    ProcessState changedState;
    EraParseTable changed(&changedState);
    if (preRegister) {
        changed.beginDeclarationPreRegistration();
        const auto scan = declscan::scanScript(oldSource, file, file, false);
        for (const auto& site : scan.declarations) changed.preRegisterDeclaration(site);
        changed.finishDeclarationPreRegistration();
    }
    check(changed.loadScript(file, changed.buildScriptAst(file, oldSource)),
          "audit3: original load accepted");
    changed.markLoadComplete();
    check(changed.beginIncrementalLoad(), "audit3: incremental session accepted");
    if (preRegister) {
        changed.beginDeclarationPreRegistration();
        const auto scan = declscan::scanScript(finalSource, file, file, false);
        for (const auto& site : scan.declarations) changed.preRegisterDeclaration(site);
        changed.finishDeclarationPreRegistration();
    }
    const auto replacement = changed.buildScriptAst(file, finalSource);
    const auto& actualRhs = replacement.lines.at(2).arguments.at(1).ast;
    const auto& expectedRhs = expected.lines.at(2).arguments.at(1).ast;
    check(actualRhs && expectedRhs && actualRhs->kind() == expectedRhs->kind(),
          "audit3: replacement RHS kind equals clean load");
    check(actualRhs && expectedRhs && actualRhs->valueType() == expectedRhs->valueType(),
          "audit3: replacement RHS valueType equals clean load");
    check(changed.loadScript(file, replacement), "audit3: replacement load accepted");
    changed.markLoadComplete();
    const LogicalLine* actualLine = changed.lineAt(file, 2);
    const LogicalLine* expectedLine = clean.lineAt(file, 2);
    check(actualLine && expectedLine && actualLine->isError == expectedLine->isError
              && !actualLine->isError,
          "audit3: replacement ScriptData isError equals clean load");
    check(actualLine && actualLine->arguments.at(1).ast == actualRhs,
          "audit3: load and finalization preserve the built RHS");
    const QString scope = eravar::segmentKeyText(file, 0);
    const VariableDecl* actualDecl = changed.variableTable().find(QStringLiteral("VALUE"), scope);
    const VariableDecl* expectedDecl = clean.variableTable().find(QStringLiteral("VALUE"), scope);
    check(actualDecl && expectedDecl && actualDecl->type == expectedDecl->type
              && actualDecl->type == OperandType::Str && actualDecl->lengths == expectedDecl->lengths
              && actualDecl->lengths == QList<int>{2},
          "audit3: replacement declaration type and lengths equal clean load");


    // 预登记会话之后允许普通入口再替换；移走标签时旧段也必须消失。
    check(changed.beginIncrementalLoad(), "audit3: second incremental session accepted");
    const QStringList movedSource{QStringLiteral("; moved label"), QStringLiteral("@F"),
                                  QStringLiteral("#DIM VALUE, 4"), QStringLiteral("VALUE = 7")};
    const auto moved = changed.buildScriptAst(file, movedSource);
    check(changed.variableTable().localsOf(scope).isEmpty(),
          "audit3: AST build removes the obsolete segment declaration");
    check(changed.loadScript(file, moved), "audit3: moved segment load accepted");
    changed.markLoadComplete();
    const auto* movedDecl = changed.variableTable().find(
        QStringLiteral("VALUE"), eravar::segmentKeyText(file, 1));
    check(movedDecl && movedDecl->type == OperandType::Int && movedDecl->lengths == QList<int>{4},
          "audit3: next version after pre-registration uses its own declaration");
}

// C5 I3: replacement diagnostics must describe the incoming version, like a clean load.
// C# ErbLoader.cs:343 withdraws the old file before reading its replacement.
static void replacementDeclarationDiagnostics(bool preRegister) {
    const QString file = "REVIEW.ERH";
    const QString other = "OTHER.ERH";
    ProcessState state;
    EraParseTable table(&state);
    const auto install = [&](const QString& target, const QString& name) {
        const QStringList source{"#DIM " + name + ", 2"};
        if (preRegister) {
            table.beginDeclarationPreRegistration();
            const auto scan = declscan::scanScript(source, target, target, true);
            for (const auto& site : scan.declarations) table.preRegisterDeclaration(site);
            table.finishDeclarationPreRegistration();
        }
        const auto built = table.buildScriptAst(target, source, target, true);
        const bool invalid = name == "DAY" || name == "MONEY" || name == "RESULT";
        check(built.lines.last().isError == invalid,
              "C5: built AST error belongs to incoming declaration: " + name);
        check(table.loadScript(target, built, true), "C5: replacement diagnostic file installs");
    };
    install(other, "RESULT");
    // invalid->valid, valid->invalid, invalid->different-invalid on one Process/table.
    const QStringList versions{"DAY", "REVIEW_LEGAL", "DAY", "MONEY"};
    for (int i = 0; i < versions.size(); ++i) {
        if (i) check(table.beginIncrementalLoad(), "C5: diagnostic replacement begins");
        install(file, versions.at(i));
        table.markLoadComplete();
        ProcessState cleanState;
        EraParseTable clean(&cleanState);
        const auto expected = clean.buildScriptAst(file, QStringList{"#DIM " + versions.at(i) + ", 2"}, file, true);
        check(clean.loadScript(file, expected, true), "C5: clean diagnostic version installs");
        clean.markLoadComplete();
        const auto& actualLine = table.script(file)->lines.last();
        const auto& expectedLine = clean.script(file)->lines.last();
        check(actualLine.isError == expectedLine.isError && actualLine.errMes() == expectedLine.errMes(),
              "C5: installed declaration error equals clean load: " + versions.at(i));
        QStringList actualMessages, expectedMessages;
        bool otherPreserved = false;
        for (const auto& d : table.parseDiagnostics().all()) {
            if (d.origin != DiagOrigin::Load || d.code != QLatin1String(DiagCode::kDeclError)) continue;
            if (d.file == file) actualMessages << d.message;
            if (d.file == other && d.message.contains("RESULT")) otherPreserved = true;
        }
        for (const auto& d : clean.parseDiagnostics().all())
            if (d.origin == DiagOrigin::Load && d.code == QLatin1String(DiagCode::kDeclError) && d.file == file)
                expectedMessages << d.message;
        check(actualMessages == expectedMessages, "C5: diagnostic slice equals clean load: " + versions.at(i));
        check(otherPreserved, "C5: replacement preserves other file diagnostics");
    }
}

// AUDIT #4: a header version owns its global declaration contributions.
static void headerReplacementWithdrawsOwnedGlobals(bool preRegister = false) {
    const auto auditCheck = [](bool condition, const char* message) {
        // Keep red/green evidence visible even when Qt debug logging is disabled.
        if (!condition) std::fprintf(stderr, "[FAIL] %s\n", message);
        check(condition, QString::fromLatin1(message));
    };
    const QString file = QStringLiteral("H.ERH");
    const QStringList finalSource{QStringLiteral("#DIMS FOO, 2"),
                                  QStringLiteral("#DIMS CONST TOKEN = \"new\"")};
    ProcessState cleanState;
    EraParseTable clean(&cleanState);
    auditCheck(clean.loadScript(file, clean.buildScriptAst(file, finalSource, file, true), true),
          "audit4: clean header accepted");
    clean.markLoadComplete();

    ProcessState state;
    EraParseTable table(&state);
    const QStringList oldSource{QStringLiteral("#DIM FOO, 3"),
                                QStringLiteral("#DIM CONST TOKEN = 7"),
                                QStringLiteral("#DIM CONST REMOVED = 8"),
                                QStringLiteral("#DIM CHARADATA OLDCHARA, 3")};
    auditCheck(table.loadScript(file, table.buildScriptAst(file, oldSource, file, true), true),
          "audit4: original header accepted");
    table.markLoadComplete();
    auditCheck(table.beginIncrementalLoad(), "audit4: incremental header session accepted");
    // Identity is the logical script name, even when diagnostics use a full path.
    if (preRegister) {
        table.beginDeclarationPreRegistration();
        const auto scan = declscan::scanScript(finalSource, file, QStringLiteral("/game/H.ERH"), true);
        for (const auto& site : scan.declarations) table.preRegisterDeclaration(site);
        table.finishDeclarationPreRegistration();
    }
    const auto replacement = table.buildScriptAst(file, finalSource, file, true);
    const auto* prepared = table.variableTable().find(QStringLiteral("FOO"));
    auditCheck(prepared && prepared->type == OperandType::Str && prepared->lengths == QList<int>{2},
          "audit4: new header owns declaration before AST construction");
    auditCheck(table.loadScript(file, replacement, true), "audit4: replacement header accepted");
    table.markLoadComplete();
    const auto* actual = table.variableTable().find(QStringLiteral("FOO"));
    const auto* expected = clean.variableTable().find(QStringLiteral("FOO"));
    auditCheck(actual && expected && actual->type == expected->type
              && actual->lengths == expected->lengths,
          "audit4: replacement global type and lengths equal clean load");
    auditCheck(table.lineAt(file, 0) && !table.lineAt(file, 0)->isError,
          "audit4: replacement ScriptData has no stale declaration conflict");

    qint64 obsolete = 0;
    QString token;
    auditCheck(!table.variableTable().find(QStringLiteral("REMOVED"))
                   && !table.variableTable().constInt(QStringLiteral("REMOVED"), obsolete)
                   && !table.variableTable().constInt(QStringLiteral("TOKEN"), obsolete)
                   && table.variableTable().constStr(QStringLiteral("TOKEN"), token)
                   && token == QStringLiteral("new"),
               "audit4: replaced globals withdraw old names and old constant representations");
    auditCheck(!table.variableTable().findCharaData(QStringLiteral("OLDCHARA")),
               "audit4: withdrawn global also leaves the CHARADATA index");

    // A different source cannot withdraw or overwrite the current winner.
    auditCheck(table.beginIncrementalLoad(), "audit4: competing header session accepted");
    const QString other = QStringLiteral("OTHER.ERH");
    auditCheck(table.loadScript(other, table.buildScriptAst(other,
              {QStringLiteral("#DIM FOO, 9"), QStringLiteral("#DIMS CONST TOKEN = \"other\""),
               QStringLiteral("#DIM KEEPER, 5")}, other, true), true),
          "audit4: competing header installed for diagnostics");
    table.markLoadComplete();
    actual = table.variableTable().find(QStringLiteral("FOO"));
    auditCheck(actual && actual->type == OperandType::Str && actual->lengths == QList<int>{2},
          "audit4: distinct sources retain first-wins");
    auditCheck(countCodeInFile(table.parseDiagnostics(), DiagCode::kDeclError, other) > 0,
          "audit4: distinct source receives Conflict diagnostic");
    token.clear();
    auditCheck(table.variableTable().constStr(QStringLiteral("TOKEN"), token)
                   && token == QStringLiteral("new"),
               "audit4: conflicting constant cannot overwrite the winning source's value");
    // Replacing the losing source must not remove the winner it once conflicted with.
    auditCheck(table.beginIncrementalLoad(), "audit4: losing source replacement session accepted");
    auditCheck(table.loadScript(other, table.buildScriptAst(other,
                   {QStringLiteral("; no declarations")}, other, true), true),
               "audit4: losing source replacement accepted");
    table.markLoadComplete();
    actual = table.variableTable().find(QStringLiteral("FOO"));
    auditCheck(actual && actual->type == OperandType::Str && actual->lengths == QList<int>{2}
                   && !table.variableTable().find(QStringLiteral("KEEPER")),
               "audit4: replacing source withdraws only declarations it owns");
}

// AUDIT #4: runtime classification belongs to the same script version as its declaration.
static void headerReplacementWithdrawsRuntimeCharaData(bool preRegister = false) {
    const auto auditCheck = [](bool condition, const char* message) {
        if (!condition) std::fprintf(stderr, "[FAIL] %s\n", message);
        check(condition, QString::fromLatin1(message));
    };
    const QString file = QStringLiteral("CLASSIFICATION.ERH");
    const QStringList finalSource{QStringLiteral("#DIM FOO, 2")};
    ProcessState cleanState;
    VariableStorage cleanStorage;
    EraParseTable clean(&cleanState);
    clean.setVariableStorage(&cleanStorage);
    auditCheck(clean.loadScript(file, clean.buildScriptAst(file, finalSource, file, true), true),
               "audit4-runtime: clean header accepted");
    clean.markLoadComplete();

    ProcessState state;
    VariableStorage storage;
    EraParseTable table(&state);
    table.setVariableStorage(&storage);
    // Ownerless registrations (including built-ins) must survive script withdrawal.
    storage.registerCharaDataVariable(QStringLiteral("HOSTCHARA"), true, 0);
    auditCheck(table.loadScript(file, table.buildScriptAst(file,
                   {QStringLiteral("#DIM CHARADATA FOO, 3"),
                    QStringLiteral("#DIMS CHARADATA REMOVEDCHARA, 4"),
                    QStringLiteral("#DIM CHARADATA CFLAG, 2"),
                    QStringLiteral("#DIM CHARADATA HOSTCHARA, 2")}, file, true), true),
               "audit4-runtime: original header accepted");
    const QString other = QStringLiteral("PERSISTENT.ERH");
    auditCheck(table.loadScript(other, table.buildScriptAst(other,
                   {QStringLiteral("#DIMS CHARADATA OTHERCHARA, 5")}, other, true), true),
               "audit4-runtime: unrelated owner accepted");
    table.markLoadComplete();
    auditCheck(storage.isCharaDataVariable(QStringLiteral("FOO"))
                   && storage.isCharaDataVariable(QStringLiteral("REMOVEDCHARA")),
               "audit4-runtime: original runtime classifications installed");
    auditCheck(table.beginIncrementalLoad(), "audit4-runtime: replacement session accepted");
    if (preRegister) {
        table.beginDeclarationPreRegistration();
        const auto scan = declscan::scanScript(finalSource, file,
                                               QStringLiteral("/game/CLASSIFICATION.ERH"), true);
        for (const auto& site : scan.declarations) table.preRegisterDeclaration(site);
        table.finishDeclarationPreRegistration();
    }
    const auto replacement = table.buildScriptAst(file, finalSource, file, true);
    auditCheck(!storage.isCharaDataVariable(QStringLiteral("FOO"))
                   && !storage.isCharaDataVariable(QStringLiteral("REMOVEDCHARA")),
               "audit4-runtime: AST construction withdraws replaced and deleted classification");
    auditCheck(table.loadScript(file, replacement, true),
               "audit4-runtime: replacement header accepted");
    table.markLoadComplete();
    const auto* actual = table.variableTable().find(QStringLiteral("FOO"));
    const auto* expected = clean.variableTable().find(QStringLiteral("FOO"));
    auditCheck(actual && expected && actual->isCharaData == expected->isCharaData
                   && actual->lengths == expected->lengths
                   && storage.isCharaDataVariable(QStringLiteral("FOO"))
                          == cleanStorage.isCharaDataVariable(QStringLiteral("FOO")),
               "audit4-runtime: replacement declaration and storage equal clean load");
    auditCheck(!table.variableTable().find(QStringLiteral("REMOVEDCHARA"))
                   && !storage.isCharaDataVariable(QStringLiteral("REMOVEDCHARA")),
               "audit4-runtime: deleted declaration leaves no runtime classification");
    auditCheck(storage.isCharaDataVariable(QStringLiteral("OTHERCHARA"))
                   && storage.isCharaDataString(QStringLiteral("OTHERCHARA"))
                   && storage.charaDataDimension(QStringLiteral("OTHERCHARA")) == 1,
               "audit4-runtime: unrelated script classification survives");
    auditCheck(storage.isCharaDataVariable(QStringLiteral("CFLAG"))
                   && !storage.isCharaDataString(QStringLiteral("CFLAG"))
                   && storage.charaDataDimension(QStringLiteral("CFLAG")) == 1
                   && storage.isCharaDataVariable(QStringLiteral("HOSTCHARA"))
                   && storage.isCharaDataString(QStringLiteral("HOSTCHARA"))
                   && storage.charaDataDimension(QStringLiteral("HOSTCHARA")) == 0,
               "audit4-runtime: built-in and ownerless classifications survive");
}

// AUDIT #5: reject ambiguous global SAVEDATA identities at declaration time.
static void savedataBuiltinCollisionIsRejected(bool preRegister = false) {
    const auto auditCheck = [](bool condition, const char* message) {
        if (!condition) std::fprintf(stderr, "[FAIL] savedataBuiltinCollisionIsRejected: %s\n", message);
        check(condition, QString::fromLatin1(message));
    };
    ProcessState state;
    VariableStorage storage;
    EraParseTable table(&state);
    table.setVariableStorage(&storage);
    const QString file = QStringLiteral("COLLISION.ERH");
    const QStringList source{QStringLiteral("#DIM SAVEDATA DAY, 1")};
    if (preRegister) {
        table.beginDeclarationPreRegistration();
        const auto scan = declscan::scanScript(source, file, file, true);
        for (const auto& site : scan.declarations) table.preRegisterDeclaration(site);
        table.finishDeclarationPreRegistration();
    }
    const auto built = table.buildScriptAst(file, source, file, true);
    auditCheck(table.loadScript(file, built, true), "header installed for diagnostics");
    table.markLoadComplete();
    auditCheck(!table.variableTable().find(QStringLiteral("DAY")),
               "ambiguous DAY declaration is rejected");
    bool hasConflictDiagnostic = false;
    for (const auto& diagnostic : table.parseDiagnostics().all())
        if (diagnostic.file == file && diagnostic.code == QLatin1String(DiagCode::kDeclError)
            && diagnostic.severity == DiagSeverity::Error
                        && diagnostic.message.contains(QStringLiteral("DAY"))
            && diagnostic.message.contains(QStringLiteral("Emuera 的变量名")))
            hasConflictDiagnostic = true;
    auditCheck(hasConflictDiagnostic, "rejected declaration has an explicit Emuera variable-name error");
    storage.setSaveVariableTable(&table.variableTable());
    storage.setSystemVariable(QStringLiteral("DAY"), 0, 123);
    const auto saved = storage.captureBinarySave(EraBinaryData::FileType::Normal);
    int dayEntries = 0;
    for (const auto& entry : saved.variables)
        if (entry.name == QStringLiteral("DAY")) ++dayEntries;
    auditCheck(dayEntries == 1, "capture has one unambiguous DAY identity");
    storage.setSystemVariable(QStringLiteral("DAY"), 0, 456);
    storage.applyBinarySave(saved);
    auditCheck(storage.getSystemVariable(QStringLiteral("DAY"), 0) == 123,
               "capture/apply preserves system DAY=123");
}

static void declarationNameCollisions(bool preRegister) {
    struct Case { QString name; QString declaration; QString category; };
    const QList<Case> cases{
        {"I", "#DIM I", "Emuera 的变量名"},
        {"DAY", "#DIM DAY, 2", "Emuera 的变量名"},
        {"RESULT", "#DIMS RESULT", "Emuera 的变量名"},
        {"MONEY", "#DIM SAVEDATA MONEY", "Emuera 的变量名"},
        {"IS", "#DIM IS", "保留字"},
        {"PRINTL", "#DIM PRINTL", "命令名"},
        {"PRINTFORML", "#DIM PRINTFORML, 2", "命令名"},
        {"PRINTVL", "#DIM PRINTVL, 2", "命令名"},
        {"TRYCCALL", "#DIM TRYCCALL, 2", "命令名"},
        {"HOTKEY_STATE_INIT", "#DIM HOTKEY_STATE_INIT, 2", "命令名"},
        {"ABS", "#DIM ABS", "命令名"},
        {"GAMEBASE_URL", "#DIMS GAMEBASE_URL", "Emuera 的变量名"},
        {"GAMEBASE_VERSIONNAME", "#DIMS GAMEBASE_VERSIONNAME", "Emuera 的变量名"},
        {"DAYNAME", "#DIMS DAYNAME", "Emuera 的变量名"},
        {"TIMENAME", "#DIMS TIMENAME", "Emuera 的变量名"},
        {"MONEYNAME", "#DIMS MONEYNAME", "Emuera 的变量名"},
        {"LOCALS", "#DIMS LOCALS", "Emuera 的变量名"},
    };
    for (const auto& c : cases) for (const bool privateScope : {false, true}) {
        ProcessState state;
        VariableStorage storage;
        EraParseTable table(&state);
        table.setVariableStorage(&storage);
        const QString file = privateScope ? "C1.ERB" : "C1.ERH";
        QStringList source;
        if (privateScope) source << "@C1_TEST";
        source << c.declaration;
        if (preRegister) {
            table.beginDeclarationPreRegistration();
            const auto scan = declscan::scanScript(source, file, file, !privateScope);
            for (const auto& site : scan.declarations) table.preRegisterDeclaration(site);
            table.finishDeclarationPreRegistration();
        }
        auto built = table.buildScriptAst(file, source, file, !privateScope);
        check(table.loadScript(file, built, !privateScope), "C1: diagnostic file loads");
        const auto good = table.buildScriptAst("GOOD.ERB", QStringList{"@UNRELATED", "RETURN 7"}, "GOOD.ERB");
        check(table.loadScript("GOOD.ERB", good), "C1: unrelated script still loads");
        table.markLoadComplete();
        const auto* script = table.script(file);
        check(script && script->lines.last().isError,
              "C1: declaration isError for " + c.name);
        int errors = 0;
        for (const auto& d : table.parseDiagnostics().all())
            if (d.code == QLatin1String(DiagCode::kDeclError) && d.severity == DiagSeverity::Error
                && d.file == file && d.message.contains(c.name) && d.message.contains(c.category))
                ++errors;
        check(errors == 1, "C1: one declaration error names variable and category: " + c.name);
        check(table.variableTable().count() == 0, "C1: invalid declaration not registered: " + c.name);
    }
    for (const bool privateScope : {false, true}) {
        ProcessState state;
        EraParseTable table(&state);
        const auto header = table.buildScriptAst("GLOBAL.ERH", QStringList{"#DIM USER_VALUE, 3"}, "GLOBAL.ERH", true);
        check(table.loadScript("GLOBAL.ERH", header, true), "C1: initial global loads");
        const QString file = privateScope ? "PRIVATE.ERB" : "DUPLICATE.ERH";
        QStringList source;
        if (privateScope) source << "@PRIVATE_TEST";
        source << "#DIM USER_VALUE, 4";
        if (preRegister) {
            table.beginDeclarationPreRegistration();
            const auto scan = declscan::scanScript(source, file, file, !privateScope);
            for (const auto& site : scan.declarations) table.preRegisterDeclaration(site);
            table.finishDeclarationPreRegistration();
        }
        const auto built = table.buildScriptAst(file, source, file, !privateScope);
        check(table.loadScript(file, built, !privateScope), "C1: global collision diagnostic loads");
        bool error = false;
        for (const auto& d : table.parseDiagnostics().all())
            if (d.code == QLatin1String(DiagCode::kDeclError) && d.severity == DiagSeverity::Error
                && d.file == file && d.message.contains("USER_VALUE") && d.message.contains("广域变量"))
                error = true;
        check(error, "C1: global duplicate/private shadow is fatal");
        check(table.script(file)->lines.last().isError, "C1: global collision declaration isError");
        check(table.variableTable().count() == 1, "C1: global winner remains unchanged");
    }
}

// C7: the production AST entry must keep statement declarations separate from #DIM.
static void scopedVariableDeclarations(bool preRegister) {
    ProcessState state;
    VariableStorage storage;
    EraParseTable table(&state);
    table.setVariableStorage(&storage);
    const QString file = "C7.ERB";
    const QStringList source{
        "@CREATE_KOJO_DAILY_MAP()", "#DIMS KOJO, 1000", "VARI I",
        "FOR I, 0, CHARANUM", "NEXT", "RETURN",
        "@C7_NAMES", "VARS J", "VARI IS", "VARI PRINTL", "VARI ABS",
        "VARI DAY", "VARI FIX_D, 2", "VARS FIX_D, 3", "RETURN"};
    if (preRegister) {
        table.beginDeclarationPreRegistration();
        const auto scan = declscan::scanScript(source, file, file, false);
        for (const auto& site : scan.declarations) table.preRegisterDeclaration(site);
        table.finishDeclarationPreRegistration();
    }
    const auto built = table.buildScriptAst(file, source, file);
    check(table.parseDiagnostics().size() == 0, "C7: build has no declaration diagnostics");
    check(!built.lines.at(2).isError, "C7: crash-shaped VARI I is not rejected");
    const auto& variables = table.variableTable();
    const auto* i = variables.find("I", scopeKeyOfFunction(variables, "CREATE_KOJO_DAILY_MAP"));
    check(i && i->isPrivate && i->scope == VarScope::Local && i->isDynamic,
          "C7: I registered as dynamic private on the parent function");
    const QString scope = scopeKeyOfFunction(variables, "C7_NAMES");
    for (const QString& name : {QString("J"), QString("IS"), QString("PRINTL"), QString("ABS"), QString("DAY")})
        check(variables.find(name, scope) != nullptr, "C7: scoped declaration bypasses name conflict: " + name);
    const auto* first = variables.find("FIX_D", scope);
    check(first && first->type == OperandType::Int && first->lengths == QList<int>{2},
          "C7: duplicate silently preserves the first declaration including type and dimensions");
    check(table.loadScript(file, built), "C7: scoped declarations load");
    table.markLoadComplete();
    check(table.parseDiagnostics().size() == 0, "C7: loaded declarations have no diagnostics");
    check(!table.script(file)->lines.at(2).isError, "C7: loaded crash-shaped VARI I stays executable");
}

// A function-like macro survives a bare declaration name through preprocessing.
static void macroNameCollision() {
    for (const bool parallel : {false, true}) {
        QTemporaryDir dir;
        check(dir.isValid(), "C1: macro fixture directory");
        check(writeUtf8(dir.filePath("MACRO.ERH"), "#DEFINE C1_MACRO(x) x\n"), "C1: macro header");
        check(writeUtf8(dir.filePath("BAD.ERB"), "@BAD\n#DIM C1_MACRO\n#DIM I\nRETURN\n"), "C1: macro collision script");
        check(writeUtf8(dir.filePath("GOOD.ERB"), "@GOOD\nRETURN 7\n"), "C1: unrelated macro script");
        ProcessState state;
        EraParseTable table(&state);
        ErbLoader loader;
        loader.setParseTable(&table);
        loader.setParallelLoad(parallel);
        check(loader.loadDirectory(dir.path()), "C1: real macro load accepts diagnostic files");
        bool error = false;
        for (const auto& d : table.parseDiagnostics().all())
            error |= d.severity == DiagSeverity::Error && d.message.contains("C1_MACRO") && d.message.contains("宏名");
        check(error, "C1: real preprocessor macro identity produces declaration error");
        const auto* bad = table.script("BAD.ERB");
        check(bad && bad->lines.value(1).isError, "C1: macro declaration isError");
        check(!table.variableTable().find("C1_MACRO"), "C1: macro collision not registered");
        int iErrors = 0;
        for (const auto& d : table.parseDiagnostics().all())
            if (d.severity == DiagSeverity::Error && d.message.contains("变量名 I 已被用作"))
                ++iErrors;
        check(iErrors == 1 && bad && bad->lines.value(2).isError,
              "C7: serial/parallel macro loader keeps #DIM I fatal exactly once");
        check(table.script("GOOD.ERB") != nullptr, "C1: macro collision preserves unrelated script");
    }
    for (const QString& name : {QString("PRINTFORML_USER"), QString("TRYCCALL_USER"), QString("SET")}) {
        ProcessState state;
        EraParseTable table(&state);
        const QString file = "LEGAL.ERH";
        const auto built = table.buildScriptAst(file, QStringList{"#DIM " + name + ", 2"}, file, true);
        check(table.loadScript(file, built, true), "C1: instruction-like user name loads");
        table.markLoadComplete();
        check(table.variableTable().find(name) && !table.script(file)->lines.last().isError,
              "C1: exact instruction identity preserves legal name: " + name);
    }
    VariableTable identities;
    identities.registerRefMethodName("REF_ONLY");
    check(identities.userNameConflict("ref_only") == VariableTable::NameConflict::UserRefMethod,
          "C1: reference method identity classification (private ERH syntax unimplemented)");
    check(identities.userNameConflict("NOTUSE_38") == VariableTable::NameConflict::None,
          "C1: enum-only NOTUSE_38 is not a C# token name");
}

int main(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);

    replacementDeclarationDiagnostics(false);
    replacementDeclarationDiagnostics(true);
    scopedVariableDeclarations(false);
    scopedVariableDeclarations(true);
    macroNameCollision();
    declarationNameCollisions(false);
    declarationNameCollisions(true);
    qDebug() << "Load/save contracts: out-of-phase calls are defined behaviour";

    savedataBuiltinCollisionIsRejected();
    savedataBuiltinCollisionIsRejected(true);
    headerReplacementWithdrawsRuntimeCharaData();
    headerReplacementWithdrawsRuntimeCharaData(true);
    headerReplacementWithdrawsOwnedGlobals();
    headerReplacementWithdrawsOwnedGlobals(true);
    incrementalReplacementUsesCurrentDeclarations();
    incrementalReplacementUsesCurrentDeclarations(true);

    ProcessState state;
    VariableStorage storage;
    EraParseTable table(&state);
    table.setVariableStorage(&storage);

    // C# LexicalAnalyzer.cs:505-512: escaped physical LF is continuation,
    // while EOF immediately after a backslash is a load-time CodeEE.
    {
        QString value;
        check(decodeStringLiteral(QStringView(u"a\\\nb"), value) && value == QStringLiteral("ab"),
              "65) backslash + physical LF is skipped");
        check(!decodeStringLiteral(QStringView(u"a\\"), value),
              "65) decoder rejects dangling escape");
        const auto tokens = ExpressionLexer().tokenize(QStringLiteral("\"a\\\nb\""));
        check(tokens.first().type() == TokenType::STRING && tokens.first().value() == QStringLiteral("ab"),
              "65) expression lexer shares physical LF continuation semantics");
        ProcessState st;
        VariableStorage vars;
        EraParseTable t(&st);
        t.setVariableStorage(&vars);
        const QStringList source{
            QStringLiteral("@MAIN"),
            QStringLiteral("#DIMS FIX_R, 4"),
            QStringLiteral("SPLIT \"FIX_A\", \"\\"),
            QStringLiteral("PRINTS \"\\"),
            QStringLiteral("PRINTS @\"abc\\"),
            QStringLiteral("PRINTFORM abc\\"),
            QStringLiteral("PRINTFORM abc\\\\"),
            QStringLiteral("PRINTS @\"abc\\\\\""),
            QStringLiteral("RETURN"),
        };
        const auto built = t.buildScriptAst(QStringLiteral("escape.ERB"), source, QStringLiteral("escape.ERB"));
        check(t.loadScript(QStringLiteral("escape.ERB"), built, false, QStringLiteral("escape.ERB")),
              "65) dangling escape fixture reaches loader");
        t.markLoadComplete();
        const auto* split = t.lineAt(QStringLiteral("escape.ERB"), 2);
        const auto* print = t.lineAt(QStringLiteral("escape.ERB"), 3);
        check(split && split->isError && split->errMes().contains(QStringLiteral("字符逃逸缺失"))
                  && print && print->isError && print->errMes().contains(QStringLiteral("字符逃逸缺失")),
              "65) dangling statement and single-expression literals rejected at load time");
        for (int index : {4, 5}) {
            const auto* form = t.lineAt(QStringLiteral("escape.ERB"), index);
            check(form && form->isError && form->errMes() == QStringLiteral("字符逃逸缺失"),
                  QStringLiteral("65) FORM dangling escape rejected at load time: %1").arg(index));
        }
        for (int index : {6, 7}) {
            const auto* form = t.lineAt(QStringLiteral("escape.ERB"), index);
            check(form && !form->isError && !form->arguments.isEmpty() && form->arguments.first().ast,
                  QStringLiteral("65) escaped FORM backslash remains valid: %1").arg(index));
        }
    }

    // ------------------------------------------------------------------
    // 1) 未装载（Empty）：只读步骤 qWarning + no-op，不产出诊断。
    // ------------------------------------------------------------------
    qDebug() << "\n1) Empty 阶段调用只读收尾步骤";
    check(table.loadPhase() == EraParseTable::LoadPhase::Empty, "fresh table: phase == Empty");
    check(diagnosticCount(table) == 0, "fresh table: no diagnostics");
    table.resolveStaticTargets();
    table.checkStructures();
    table.checkStaticValues();
    check(diagnosticCount(table) == 0, "read-only passes before load: no diagnostics (no-op)");

    // ------------------------------------------------------------------
    // 2) Empty -> Loading -> Finalized（脚本故意缺 ENDIF，让结构检查有诊断）。
    // ------------------------------------------------------------------
    qDebug() << "\n2) 阶段迁移与只读步骤的重复调用契约";
    const QStringList source = {
        QStringLiteral("@MAIN"),
        QStringLiteral("IF 1"),
        QStringLiteral("PRINT 1"),
    };
    check(table.loadScript(QStringLiteral("contracts"), buildLines(table, source)),
          "loadScript in Empty -> accepted");
    check(table.loadPhase() == EraParseTable::LoadPhase::Loading,
          "after loadScript: phase == Loading");

    // 绑定完成前只读步骤仍应 no-op（Loading 不是 Bound）。
    const int beforeBind = diagnosticCount(table);
    table.checkStructures();
    check(diagnosticCount(table) == beforeBind,
          "Loading (bindings not complete): checkStructures is a no-op");

    table.markLoadComplete();
    check(table.loadPhase() == EraParseTable::LoadPhase::Finalized,
          "after markLoadComplete: phase == Finalized");

    // 重跑同一个 pass：诊断条数不增，整份诊断（含 origin/顺序）逐字节相同。
    const int afterLoad = diagnosticCount(table);
    check(afterLoad > 0, "missing ENDIF produced at least one diagnostic");
    {
        const QString once = serializeDiagnostics(table.parseDiagnostics());
        table.checkStructures();
        check(diagnosticCount(table) == afterLoad,
              "re-running checkStructures: diagnostic count unchanged");
        check(serializeDiagnostics(table.parseDiagnostics()) == once,
              "re-running checkStructures: 与跑一次逐字段/逐顺序相同");
        table.checkStructures();
        check(diagnosticCount(table) == afterLoad
                  && serializeDiagnostics(table.parseDiagnostics()) == once,
              "re-running checkStructures a third time: still byte-identical to one run");
    }

    // ------------------------------------------------------------------
    // 3) markLoadComplete 调两次：第二次 qWarning + no-op。
    // ------------------------------------------------------------------
    qDebug() << "\n3) markLoadComplete 重复调用";
    const int diagnosticsBeforeSecond = diagnosticCount(table);
    const QString serializedBeforeSecond = serializeDiagnostics(table.parseDiagnostics());
    table.markLoadComplete();
    check(table.loadPhase() == EraParseTable::LoadPhase::Finalized,
          "second markLoadComplete: phase stays Finalized");
    check(diagnosticCount(table) == diagnosticsBeforeSecond,
          "second markLoadComplete: diagnostics unchanged (no-op)");
    check(serializeDiagnostics(table.parseDiagnostics()) == serializedBeforeSecond,
          "second markLoadComplete: 诊断逐字段/逐顺序不变（no-op）");

    // ------------------------------------------------------------------
    // 3b) origin 切片：每个只读 pass 的诊断归自己的 origin；重跑/交替重跑
    //     只替换自己的切片，互不覆盖；3/6 的 RejectLine 不受影响。
    //
    // 夹具同时造出四类：
    //   `FIX_A$ ++`          -> 3/6 finalizeValidation 的 RejectLine（origin=Pass3）
    //   `ELSE` / `IF 1`  -> 5/6 checkStructures 的 kStructure（origin=Pass5）
    //   `CALL MISSING_FN`-> 4/6 resolveStaticTargets 的 kLabelNotFound（Pass4）
    //   `PRINTV FIX_A / 0`   -> 6/6 checkStaticValues 的 kStaticValue（Pass6；被除数含变量）
    // ------------------------------------------------------------------
    qDebug() << "\n3b) origin 切片：重跑幂等 / 交替重跑 / 跨步骤不覆盖";
    {
        ProcessState originState;
        VariableStorage originStorage;
        EraParseTable originTable(&originState);
        originTable.setVariableStorage(&originStorage);
        const QStringList originSource = {
            QStringLiteral("@MAIN"),          // 1
            QStringLiteral("FIX_A$ ++"),          // 2 -> 3/6 RejectLine
            QStringLiteral("ELSE"),           // 3 -> 5/6 kStructure
            QStringLiteral("CALL MISSING_FN"),// 4 -> 4/6 kLabelNotFound
            QStringLiteral("PRINTV FIX_A / 0"),   // 5 -> 6/6 kStaticValue（常量 10/0 归 3/6）
            QStringLiteral("IF 1"),           // 6 -> 5/6 kStructure（未闭合）
            QStringLiteral("PRINTV 2"),       // 7
        };
        check(originTable.loadScript(QStringLiteral("origin.ERB"),
                                     buildLines(originTable, originSource)),
              "origin 夹具装载成功");
        originTable.markLoadComplete();

        const ParseDiagnostics& diags = originTable.parseDiagnostics();
        const QList<ParseDiagnostic> pass4 = withOrigin(diags, DiagOrigin::Pass4);
        const QList<ParseDiagnostic> pass5 = withOrigin(diags, DiagOrigin::Pass5);
        const QList<ParseDiagnostic> pass6 = withOrigin(diags, DiagOrigin::Pass6);
        const auto rejectLines = [](const ParseDiagnostics& d) {
            QList<ParseDiagnostic> out;
            for (const ParseDiagnostic& x : d.all())
                if (x.effect == DiagEffect::RejectLine) out.append(x);
            return out;
        };
        const QList<ParseDiagnostic> rejectsBefore = rejectLines(diags);

        // d) 首次运行（markLoadComplete）的 origin 分布：code -> origin。
        auto allWithCodeHaveOrigin = [&diags](const char* code, DiagOrigin origin) {
            bool any = false;
            for (const ParseDiagnostic& x : diags.all()) {
                if (x.code != QLatin1String(code)) continue;
                any = true;
                if (x.origin != origin) return false;
            }
            return any;
        };
        check(pass4.size() == 1
                  && allWithCodeHaveOrigin(DiagCode::kLabelNotFound, DiagOrigin::Pass4),
              "4/6 首次运行：1 条 kLabelNotFound，全部归 origin=Pass4");
        check(pass5.size() == 2
                  && allWithCodeHaveOrigin(DiagCode::kStructure, DiagOrigin::Pass5),
              "5/6 首次运行：2 条 kStructure，全部归 origin=Pass5");
        check(pass6.size() == 1
                  && allWithCodeHaveOrigin(DiagCode::kStaticValue, DiagOrigin::Pass6),
              "6/6 首次运行：1 条 kStaticValue，全部归 origin=Pass6");
        check(!rejectsBefore.isEmpty()
                  && std::all_of(rejectsBefore.cbegin(), rejectsBefore.cend(),
                                 [](const ParseDiagnostic& x) {
                                     return x.origin == DiagOrigin::Pass3;
                                 }),
              "3/6 的 RejectLine 归 origin=Pass3（写步骤也切片，不再是 Load）");
        check(!withOrigin(diags, DiagOrigin::Pass3).isEmpty(),
              "3/6 的切片存在（Pass3 可被独立替换）");
        check(!pass4.isEmpty() && !pass5.isEmpty() && !pass6.isEmpty(),
              QString("首次运行的切片都非空（Pass4=%1 / Pass5=%2 / Pass6=%3）")
                  .arg(pass4.size()).arg(pass5.size()).arg(pass6.size()));

        // a) 同一只读 pass 连跑两次/三次：整份诊断逐字段逐顺序不变。
        const QString once = serializeDiagnostics(diags);
        for (int i = 0; i < 2; ++i) originTable.resolveStaticTargets();
        check(serializeDiagnostics(originTable.parseDiagnostics()) == once,
              "resolveStaticTargets 连跑两次 -> 整份诊断与跑一次逐字节相同");
        for (int i = 0; i < 2; ++i) originTable.checkStructures();
        check(serializeDiagnostics(originTable.parseDiagnostics()) == once,
              "checkStructures 连跑两次 -> 整份诊断与跑一次逐字节相同");
        for (int i = 0; i < 2; ++i) originTable.checkStaticValues();
        check(serializeDiagnostics(originTable.parseDiagnostics()) == once,
              "checkStaticValues 连跑两次 -> 整份诊断与跑一次逐字节相同");

        // b) 交替重跑 4→5→4→6→5：每个 origin 切片仍等于各自跑一次，
        //    且互不覆盖（切片按 origin 过滤后逐字段相同）。
        originTable.resolveStaticTargets();
        originTable.checkStructures();
        originTable.resolveStaticTargets();
        originTable.checkStaticValues();
        originTable.checkStructures();
        check(!withOrigin(originTable.parseDiagnostics(), DiagOrigin::Pass4).isEmpty(),
              "交替重跑后 Pass4 切片仍在（未被其它 pass 覆盖）");
        auto sameSlice = [](const QList<ParseDiagnostic>& a, const QList<ParseDiagnostic>& b) {
            if (a.size() != b.size()) return false;
            for (int i = 0; i < a.size(); ++i) {
                if (!sameFields(a.at(i), b.at(i)) || a.at(i).origin != b.at(i).origin)
                    return false;
            }
            return true;
        };
        check(sameSlice(pass4, withOrigin(originTable.parseDiagnostics(),
                                          DiagOrigin::Pass4)),
              "4→5→4→6→5 后 Pass4 切片 == 首次运行切片");
        check(sameSlice(pass5, withOrigin(originTable.parseDiagnostics(),
                                          DiagOrigin::Pass5)),
              "4→5→4→6→5 后 Pass5 切片 == 首次运行切片");
        check(sameSlice(pass6, withOrigin(originTable.parseDiagnostics(),
                                          DiagOrigin::Pass6)),
              "4→5→4→6→5 后 Pass6 切片 == 首次运行切片");

        // c) 3/6 的 RejectLine 在重跑 4/5/6 后仍在（替换按 origin 切片，不是整体清空）。
        check(sameList(rejectsBefore, rejectLines(originTable.parseDiagnostics())),
              "重跑 4/5/6 后 3/6 的 RejectLine 仍逐字段存在");

        // 整份诊断也应与「首次运行」逐字节相同（replaceOrigin 原位替换）。
        check(serializeDiagnostics(originTable.parseDiagnostics()) == once,
              "交替重跑 4→5→4→6→5 后整份诊断与首次运行逐字节相同");
        check(textsConsistent(originTable.parseDiagnostics()),
              "replaceOrigin 重建后 texts()/all()/count() 一一对应");
    }

    // ------------------------------------------------------------------
    // 4) 收尾之后 loadScript：显式增量协议（Finalized 不接受隐式重开）。
    // ------------------------------------------------------------------
    qDebug() << "\n4) 收尾之后 loadScript：显式增量协议";
    const int scriptsBefore = table.scriptNames().size();
    check(!table.loadScript(QStringLiteral("late"), buildLines(table, source)),
          "loadScript after Finalized（未 beginIncrementalLoad）: rejected");
    check(table.loadPhase() == EraParseTable::LoadPhase::Finalized,
          "rejected loadScript leaves phase == Finalized");
    check(table.scriptNames().size() == scriptsBefore,
          "rejected loadScript does not touch the script table");
    check(table.beginIncrementalLoad(), "beginIncrementalLoad: Finalized -> Loading");
    check(!table.beginIncrementalLoad(), "beginIncrementalLoad twice: rejected（当前不是 Finalized）");
    check(table.loadScript(QStringLiteral("late"), buildLines(table, source)),
          "loadScript after beginIncrementalLoad: accepted");
    check(table.scriptNames().size() == scriptsBefore + 1,
          "incremental load: script table gained the new script");
    check(table.loadPhase() == EraParseTable::LoadPhase::Loading,
          "incremental load keeps phase == Loading until markLoadComplete");
    table.markLoadComplete();
    check(table.loadPhase() == EraParseTable::LoadPhase::Finalized,
          "re-finalizing after incremental append: phase == Finalized again");

    // ------------------------------------------------------------------
    // 4b) 增量重收尾 == 同样输入一次性装载（逐字段/逐顺序）。
    //     旧脚本的诊断条数不翻倍（1/2/3 的切片必须替换，不是追加）。
    // ------------------------------------------------------------------
    qDebug() << "\n4b) 增量重收尾：诊断集合 == 一次性装载";
    {
        const QStringList firstSrc = {QStringLiteral("@MAIN"),
                                      QStringLiteral("IF 1"),
                                      QStringLiteral("PRINT 1")};      // 未闭合 -> Pass5
        const QStringList secondSrc = {QStringLiteral("@SUB"),
                                       QStringLiteral("ELSE"),
                                       QStringLiteral("PRINT 2")};     // ELSE 无 IF -> Pass5

        ProcessState oneState;
        VariableStorage oneStorage;
        EraParseTable oneShot(&oneState);
        oneShot.setVariableStorage(&oneStorage);
        check(oneShot.loadScript(QStringLiteral("inc-a.ERB"),
                                 buildLinesAs(oneShot, QStringLiteral("inc-a.ERB"), firstSrc),
                                 false, QStringLiteral("inc-a.ERB")),
              "一次性装载：inc-a.ERB");
        check(oneShot.loadScript(QStringLiteral("inc-b.ERB"),
                                 buildLinesAs(oneShot, QStringLiteral("inc-b.ERB"), secondSrc),
                                 false, QStringLiteral("inc-b.ERB")),
              "一次性装载：inc-b.ERB");
        oneShot.markLoadComplete();
        const QString expected = serializeDiagnostics(oneShot.parseDiagnostics());

        ProcessState incState;
        VariableStorage incStorage;
        EraParseTable incremental(&incState);
        incremental.setVariableStorage(&incStorage);
        check(incremental.loadScript(QStringLiteral("inc-a.ERB"),
                                     buildLinesAs(incremental, QStringLiteral("inc-a.ERB"), firstSrc),
                                     false, QStringLiteral("inc-a.ERB")),
              "增量装载：先装 inc-a.ERB");
        incremental.markLoadComplete();
        const int firstPass5 = countCodeInFile(incremental.parseDiagnostics(),
                                               DiagCode::kStructure, QStringLiteral("inc-a.ERB"));
        check(firstPass5 > 0, "首次收尾：inc-a.ERB 有结构诊断");

        check(incremental.beginIncrementalLoad(), "增量装载：beginIncrementalLoad");
        check(incremental.loadScript(QStringLiteral("inc-b.ERB"),
                                     buildLinesAs(incremental, QStringLiteral("inc-b.ERB"), secondSrc),
                                     false, QStringLiteral("inc-b.ERB")),
              "增量装载：追加 inc-b.ERB");
        incremental.markLoadComplete();
        check(serializeDiagnostics(incremental.parseDiagnostics()) == expected,
              "增量重收尾后的整份诊断 == 一次性装载（逐字段/逐顺序）");
        check(countCodeInFile(incremental.parseDiagnostics(), DiagCode::kStructure,
                              QStringLiteral("inc-a.ERB")) == firstPass5,
              QStringLiteral("旧脚本的 Pass5 诊断条数不翻倍（%1）").arg(firstPass5));
        check(withOrigin(incremental.parseDiagnostics(), DiagOrigin::Pass5).size() >= 2,
              "Pass5 切片含两个脚本的诊断（切片身份是 pass 编号，互不覆盖）");
    }

    // ------------------------------------------------------------------
    // 4c) 同名脚本替换：旧 AST 的行级装载期诊断（Load）随之消失。
    //     这是「替换语义」的第二个 bug —— 只替换 ScriptData 而留下旧行级诊断，
    //     同一行会同时挂新旧两版事实。
    // ------------------------------------------------------------------
    qDebug() << "\n4c) 同名脚本替换：旧行级诊断不残留";
    {
        const QStringList oldSrc = {QStringLiteral("#DIM GLOBAL_X"),   // 函数声明之外 -> kSharpLine
                                    QStringLiteral("@MAIN"),
                                    QStringLiteral("ELSE"),            // Pass5
                                    QStringLiteral("RETURN")};
        const QStringList fixedSrc = {QStringLiteral("@MAIN"),
                                      QStringLiteral("RETURN")};

        ProcessState oneState;
        EraParseTable oneShot(&oneState);
        check(oneShot.loadScript(QStringLiteral("replace.ERB"),
                                 buildLinesAs(oneShot, QStringLiteral("replace.ERB"), fixedSrc),
                                 false, QStringLiteral("replace.ERB")),
              "一次性装载：替换后的版本");
        oneShot.markLoadComplete();
        const QString expected = serializeDiagnostics(oneShot.parseDiagnostics());

        ProcessState replaceState;
        EraParseTable replaceTable(&replaceState);
        check(replaceTable.loadScript(QStringLiteral("replace.ERB"),
                                      buildLinesAs(replaceTable, QStringLiteral("replace.ERB"), oldSrc),
                                      false, QStringLiteral("replace.ERB")),
              "先装载旧版本");
        replaceTable.markLoadComplete();
        check(countCodeInFile(replaceTable.parseDiagnostics(), DiagCode::kSharpLine,
                              QStringLiteral("replace.ERB")) == 1,
              "旧版本的 kSharpLine 是 Load 切片的一部分");
        check(countCodeInFile(replaceTable.parseDiagnostics(), DiagCode::kStructure,
                              QStringLiteral("replace.ERB")) > 0,
              "旧版本有结构诊断");

        check(replaceTable.beginIncrementalLoad(), "替换装载：beginIncrementalLoad");
        check(replaceTable.loadScript(QStringLiteral("replace.ERB"),
                                      buildLinesAs(replaceTable, QStringLiteral("replace.ERB"), fixedSrc),
                                      false, QStringLiteral("replace.ERB")),
              "替换装载同名脚本");
        replaceTable.markLoadComplete();
        check(countCodeInFile(replaceTable.parseDiagnostics(), DiagCode::kSharpLine,
                              QStringLiteral("replace.ERB")) == 0,
              "旧版本的行级 Load 诊断随旧 AST 消失");
        check(countCodeInFile(replaceTable.parseDiagnostics(), DiagCode::kStructure,
                              QStringLiteral("replace.ERB")) == 0,
              "旧版本的结构诊断被 Pass5 新切片替换掉");
        check(serializeDiagnostics(replaceTable.parseDiagnostics()) == expected,
              "替换装载后的诊断 == 直接装载当前版本（逐字段/逐顺序）");
    }

    // ------------------------------------------------------------------
    // 4d) Pass7（可选 gate）：开启收尾 -> 关闭 gate 再增量收尾，kNotCalled 不残留。
    // ------------------------------------------------------------------
    qDebug() << "\n4d) Pass7 gate 关闭：旧切片置空";
    {
        ProcessState ncState;
        EraParseTable nc(&ncState);
        nc.setFunctionNotCalledWarning(true);
        check(nc.loadScript(QStringLiteral("nc.ERB"),
                            buildLinesAs(nc, QStringLiteral("nc.ERB"),
                                         {QStringLiteral("@MAIN"), QStringLiteral("RETURN"),
                                          QStringLiteral("@UNUSED"), QStringLiteral("RETURN")}),
                            false, QStringLiteral("nc.ERB")),
              "装载未调用函数夹具");
        nc.markLoadComplete();
        check(countCode(nc.parseDiagnostics(), DiagCode::kNotCalled) > 0,
              "gate 开启：产生 kNotCalled");
        check(withOrigin(nc.parseDiagnostics(), DiagOrigin::Pass7).size()
                  == countCode(nc.parseDiagnostics(), DiagCode::kNotCalled),
              "kNotCalled 全部归 origin=Pass7");

        nc.setFunctionNotCalledWarning(false);
        check(nc.beginIncrementalLoad(), "关闭 gate 后 beginIncrementalLoad");
        check(nc.loadScript(QStringLiteral("nc2.ERB"),
                            buildLinesAs(nc, QStringLiteral("nc2.ERB"),
                                         {QStringLiteral("@EXTRA"), QStringLiteral("RETURN")}),
                            false, QStringLiteral("nc2.ERB")),
              "增量装载第二个脚本");
        nc.markLoadComplete();
        check(withOrigin(nc.parseDiagnostics(), DiagOrigin::Pass7).isEmpty(),
              "gate 关闭的增量收尾把 Pass7 切片替换为空（不残留）");
        check(countCode(nc.parseDiagnostics(), DiagCode::kNotCalled) == 0,
              "整份诊断里没有 kNotCalled");
    }

    // ------------------------------------------------------------------
    // 4e) 数字字面量去重 = 本次运行的局部键集合：首跑 1 条，重跑仍 1 条。
    //     （fixture 版断言见 7c；这里钉住「重跑 pass 3」不会因共享容器/累加而变 0/2。）
    // ------------------------------------------------------------------
    qDebug() << "\n4e) 数字字面量去重：重跑仍 1 条";
    {
        ProcessState numState;
        EraParseTable num(&numState);
        check(num.loadScript(QStringLiteral("num.ERB"),
                             buildLinesAs(num, QStringLiteral("num.ERB"),
                                          {QStringLiteral("@MAIN"),
                                           QStringLiteral("X = 9999999999999999999999, 9999999999999999999999")}),
                             false, QStringLiteral("num.ERB")),
              "装载同一行两处非法字面量");
        num.markLoadComplete();
        check(countCode(num.parseDiagnostics(), DiagCode::kNumericConversion) == 1,
              "首跑：同一行同一位置只报 1 条（局部键集合去重）");

        check(num.beginIncrementalLoad(), "重跑前 beginIncrementalLoad");
        check(num.loadScript(QStringLiteral("num2.ERB"),
                             buildLinesAs(num, QStringLiteral("num2.ERB"),
                                          {QStringLiteral("@OTHER"), QStringLiteral("RETURN")}),
                             false, QStringLiteral("num2.ERB")),
              "增量装载一个无关脚本");
        num.markLoadComplete();
        check(countCode(num.parseDiagnostics(), DiagCode::kNumericConversion) == 1,
              "重跑 pass 3 后仍为 1 条（切片替换 + 本次运行独立的去重键集合）");
    }

    // ------------------------------------------------------------------
    // 5) 私有名表：安装前后各调一次 setPrivateScope。
    // ------------------------------------------------------------------
    qDebug() << "\n5) setPrivateScope 安装前 / 安装后";
    {
        ProcessState privateState;
        VariableStorage privateStorage;
        EraParseTable privateTable(&privateState);
        privateTable.setVariableStorage(&privateStorage);
        check(!privateStorage.privateScopeTableInstalled(),
              "before load: private table not installed");
        // 合成作用域 id（文本 "F"，不是任何段）：只验证安装前的旧建表路径。
        privateStorage.setPrivateScope(eravar::internName(QStringLiteral("F")), {QStringLiteral("FIX_A")});
        check(privateStorage.storageName(QStringLiteral("FIX_A"),
                                         eravar::internName(QStringLiteral("F")))
                  == eravar::makePrivateStorageKey(QStringLiteral("F"), QStringLiteral("FIX_A")),
              "before install: setPrivateScope builds the legacy table");

        const QStringList privateSource = {
            QStringLiteral("@MAIN"),
            QStringLiteral("RETURN"),
            QStringLiteral("@F"),
            QStringLiteral("#DIM FIX_A"),
            QStringLiteral("RETURN"),
        };
        check(privateTable.loadScript(QStringLiteral("private"),
                                      buildLines(privateTable, privateSource)),
              "private script loadScript");
        privateTable.markLoadComplete();
        check(privateStorage.privateScopeTableInstalled(),
              "markLoadComplete installs the load-time private table");
        // 安装后名表按**段身份**常驻：查询也用同一个身份（不是函数名 "F"）。
        const QString scopeKey = privateTable.segmentKeyOfLabel(QStringLiteral("private"),
                                                               QStringLiteral("F"));
        privateStorage.setPrivateScope(eravar::internName(scopeKey), {});   // names 被忽略
        check(privateStorage.storageName(QStringLiteral("FIX_A"), eravar::internName(scopeKey))
                  == eravar::makePrivateStorageKey(scopeKey, QStringLiteral("FIX_A")),
              "after install: empty names list still resolves the declared private");
    }

    // ------------------------------------------------------------------
    // 6) 存档前置条件：三态可查；新增声明会退回“未定稿”。
    // ------------------------------------------------------------------
    qDebug() << "\n6) 存档前置条件 SaveReadiness";
    {
        VariableStorage saveStorage;
        check(saveStorage.saveReadiness() == VariableStorage::SaveReadiness::NoDeclarationTable,
              "no declaration table -> NoDeclarationTable");
        VariableTable saveTable;
        VariableDecl decl;
        decl.name = QStringLiteral("S");
        decl.isSavedata = true;
        decl.lengths = {2};
        saveTable.add(decl);
        saveStorage.setSaveVariableTable(&saveTable);
        check(saveStorage.saveReadiness()
                  == VariableStorage::SaveReadiness::DeclarationsNotResolved,
              "table attached but dimensions unresolved -> DeclarationsNotResolved");
        saveTable.resolveDimensions();
        check(saveStorage.saveReadiness() == VariableStorage::SaveReadiness::Ready,
              "after resolveDimensions -> Ready");
        check(saveStorage.checkSaveReadiness("TEST"), "checkSaveReadiness returns true when Ready");

        VariableDecl later;
        later.name = QStringLiteral("LATER");
        later.isSavedata = true;
        later.lengths = {1};
        saveTable.add(later);
        check(saveStorage.saveReadiness()
                  == VariableStorage::SaveReadiness::DeclarationsNotResolved,
              "a new declaration invalidates 'resolved' (must re-run resolveDimensions)");
    }

    // ------------------------------------------------------------------
    // 7) 收尾步骤 3（finalizeValidation）逐脚本并行
    //
    // 这一步以前是「逐脚本外层循环 + 之后 validateArguments 全库再跑一趟」，
    // 现在拆成「串行序幕（排序 + 预取指针）→ 每脚本一个任务（两步按原顺序跑
    // 同一个脚本）→ 按脚本名序归并」。下面三条钉住这次改动的契约：
    //   7a) 并行分支与串行分支在同一份输入上逐字段且逐位置一致；并行连跑两次也一致
    //       —— 归并顺序不依赖线程调度；
    //   7b) 归并顺序 = 脚本名序（QString 序），不是装载序；
    //   7c) diagnoseIntegerLiterals 的去重（code+file+line+column）不因「每任务
    //       独占 sink」而退化，也不会跨脚本误合并（键里带文件名）。
    // ------------------------------------------------------------------
    qDebug() << "\n7) 收尾步骤 3（finalizeValidation）逐脚本并行";
    {
        // 4 个脚本（== kMinScriptsForParallel）+ 装载序 D,C,B,FIX_A（与名字序相反）。
        const QStringList loadOrder = {QStringLiteral("D.ERB"), QStringLiteral("C.ERB"),
                                       QStringLiteral("B.ERB"), QStringLiteral("A.ERB")};
        const auto buildFixture = [&loadOrder]() {
            ValidationFixture f;
            for (int i = 0; i < loadOrder.size(); ++i)
                f.addScript(loadOrder.at(i), validationSource(i));
            return f;
        };

        // 7a) 并行分支（本机线程池 > 1，故 4 个脚本真的走 blockingMapped）。
        ValidationFixture parallelA = buildFixture();
        const QList<ParseDiagnostic> parallelRun1 = runFinalizeValidation(parallelA);
        ValidationFixture parallelB = buildFixture();
        const QList<ParseDiagnostic> parallelRun2 = runFinalizeValidation(parallelB);
        // 串行分支：脚本数仍是 4，只把线程池压到 1（驱动里看的就是这两个条件）。
        ValidationFixture serial = buildFixture();
        const int savedMaxThreads = QThreadPool::globalInstance()->maxThreadCount();
        QThreadPool::globalInstance()->setMaxThreadCount(1);
        const QList<ParseDiagnostic> serialRun = runFinalizeValidation(serial);
        QThreadPool::globalInstance()->setMaxThreadCount(savedMaxThreads);

        check(parallelRun1.size() == 8,
              QStringLiteral("4 个脚本各 2 条（逐行校验错误 + 数字字面量；validateArguments 的"
                             "同文本镜像被「同一行同一事实只报一次」抑制）"
                             " -> 共 %1 条").arg(parallelRun1.size()));

        // 同一脚本内的顺序也钉住：逐行校验（arg-check 错误）在前、数字字面量在后。
        // validateArguments 的通用出口曾在同一行再追加一条「同文本 + 原文后缀」的
        // 镜像；现在它查拒绝事实登记表，命中即抑制 —— 每个脚本因此从 3 条变 2 条，
        // 与旧的「全库两趟」相比，两趟仍是**逐脚本交替**（这正是「两步同处一个任务」
        // 的直接后果），只是不再重复同一条事实。
        QStringList codeOrder;
        for (int i = 0; i < 2 && i < parallelRun1.size(); ++i)
            codeOrder.append(parallelRun1.at(i).code);
        check(codeOrder == QStringList({QString::fromLatin1(DiagCode::kArgCheck),
                                        QString::fromLatin1(DiagCode::kNumericConversion)}),
              QStringLiteral("脚本内顺序 = 逐行校验(错误) / 数字字面量（得到 %1）")
                  .arg(codeOrder.join(QLatin1Char(','))));
        bool mirrorGone = true;
        for (const ParseDiagnostic& d : parallelRun1)
            if (d.message.endsWith(QStringLiteral(" (K ++)"))) mirrorGone = false;
        check(mirrorGone, "同一行的镜像告警（\"… (K ++)\"）不再出现");
        check(sameList(parallelRun1, parallelRun2),
              "并行分支连跑两次 -> 逐字段（file/line/column/code/severity/effect/message/"
              "snippet）且逐位置相同");
        check(sameList(parallelRun1, serialRun),
              "并行分支 == 串行分支（maxThreadCount=1）-> 逐字段且逐位置相同");

        // 7b) 归并顺序 = 脚本名序（装载序是 D,C,B,FIX_A）。
        QStringList fileOrder;
        for (const ParseDiagnostic& d : parallelRun1)
            if (fileOrder.isEmpty() || fileOrder.last() != d.file) fileOrder.append(d.file);
        check(fileOrder == QStringList({QStringLiteral("A.ERB"), QStringLiteral("B.ERB"),
                                        QStringLiteral("C.ERB"), QStringLiteral("D.ERB")}),
              QStringLiteral("归并顺序 = 脚本名序 FIX_A,B,C,D（得到 %1；装载序是 D,C,B,FIX_A）")
                  .arg(fileOrder.join(QLatin1Char(','))));

        // 最小复现：B.ERB **先**装载、A.ERB 后装载（2 个脚本 -> 串行分支）。
        ValidationFixture reversed;
        reversed.addScript(QStringLiteral("B.ERB"), validationSource(1));
        reversed.addScript(QStringLiteral("A.ERB"), validationSource(0));
        const QList<ParseDiagnostic> reversedRun = runFinalizeValidation(reversed);
        check(reversedRun.size() >= 2
                  && reversedRun.first().file == QStringLiteral("A.ERB")
                  && reversedRun.last().file == QStringLiteral("B.ERB"),
              QStringLiteral("B.ERB 先装载、A.ERB 后装载 -> A.ERB 的诊断排在 B.ERB 之前"));

        // 7c) 数字字面量去重（diagnoseIntegerLiterals 的键 = code+file+line+column）。
        //     **这条钉住 diagnoseIntegerLiterals 的 file+line+column 去重**：
        //     同一行两处同一个超范围字面量算出的列号相同（列号由
        //     `line.raw.indexOf(text)` 取首个出现）-> 仍然只报一条。
        ValidationFixture dupSameLine;
        dupSameLine.addScript(QStringLiteral("dup.ERB"),
                              {QStringLiteral("@MAIN"),
                               QStringLiteral("X = 9999999999999999999999, 9999999999999999999999")});
        const auto dupSameLineHits =
            withCode(runFinalizeValidation(dupSameLine), DiagCode::kNumericConversion);
        check(dupSameLineHits.size() == 1,
              QStringLiteral("同一行两处同一个非法数字字面量 -> 1 条（去重；得到 %1）")
                  .arg(dupSameLineHits.size()));

        // 两行各一处：行号不同 -> 两条（去重按位置，不是按值）。
        ValidationFixture dupTwoLines;
        dupTwoLines.addScript(QStringLiteral("dup2.ERB"),
                              {QStringLiteral("@MAIN"),
                               QStringLiteral("X = 9999999999999999999999"),
                               QStringLiteral("Y = 9999999999999999999999")});
        const auto dupTwoLineHits =
            withCode(runFinalizeValidation(dupTwoLines), DiagCode::kNumericConversion);
        check(dupTwoLineHits.size() == 2,
              QStringLiteral("两行各一处 -> 2 条（位置不同；得到 %1）").arg(dupTwoLineHits.size()));

        // 同一位置的字面量出现在**不同脚本**：键里的文件名不同 -> 各自保留 4 条。
        ValidationFixture dupCrossScript;
        for (const QString& n : loadOrder)
            dupCrossScript.addScript(n, {QStringLiteral("@MAIN"),
                                         QStringLiteral("X = 9999999999999999999999")});
        const auto dupCrossHits =
            withCode(runFinalizeValidation(dupCrossScript), DiagCode::kNumericConversion);
        check(dupCrossHits.size() == 4,
              QStringLiteral("4 个脚本各有一处同一位置的字面量 -> 4 条（键含文件名，不跨脚本去重；得到 %1）")
                  .arg(dupCrossHits.size()));
    }

    // ------------------------------------------------------------------
    // 8) 装载期常数求值的作用域 = **行所属函数**（求值参数），不是
    //    「解析表当前停在哪一行」。
    //
    // 旧实现里四个常数回调都用「解析表当前的脚本 + 行号」现算作用域。装载期
    // 那个位置只是「第一个装载的脚本、行 0」（从未执行过），与「这一行属于
    // 哪个函数」无关：这里 line 0 是 @FIX_A，于是 @B 的维数表达式会被按 @FIX_A 的
    // 私有常量求值。
    //
    // 常数写成表达式（`11 + 0`）而不是整数字面量：字面量在**解析期**就按
    // 显式 scope 折成 Literal（那条路径本来就带作用域参数），不会经过回调；
    // 表达式常量是惰性求值，1/6 解析维数时才会经 provider 查表 —— 正是
    // 旧实现用错作用域的那条路径。
    // ------------------------------------------------------------------
    qDebug() << "\n8) 装载期常数求值的作用域 = 行所属函数（不是当前位置）";
    {
        ProcessState scopeState;
        VariableStorage scopeStorage;
        EraParseTable scopeTable(&scopeState);
        ExpressionEvaluator scopeEvaluator;
        scopeTable.setExpressionEvaluator(&scopeEvaluator);
        scopeTable.setVariableStorage(&scopeStorage);

        const QStringList scopeSource = {
            QStringLiteral("@FIX_A"),                       // 0：旧实现装载期看到的「位置」
            QStringLiteral("#DIM CONST FIX_N = 11 + 0"),    // 1：@FIX_A 的表达式常量
            QStringLiteral("#DIM ARR_A, FIX_N + 1"),        // 2：维数 = 12
            QStringLiteral("RETURN"),                   // 3
            QStringLiteral("@B"),                       // 4
            QStringLiteral("#DIM CONST FIX_N = 22 + 0"),    // 5：@B 同名、不同值
            QStringLiteral("#DIM ARR_B, FIX_N + 1"),        // 6：维数必须是 23
            QStringLiteral("RETURN"),                   // 7
        };
        check(scopeTable.loadScript(QStringLiteral("scope.ERB"),
                                    buildLines(scopeTable, scopeSource)),
              "作用域夹具装载成功");
        // loadScript 只把 m_position.script 指向本脚本；line 仍是 0（@FIX_A 行）。
        scopeTable.markLoadComplete();

        const auto* declA =
            scopeTable.variableTable().find(QStringLiteral("ARR_A"),
                scopeTable.segmentKeyOfLabel(QStringLiteral("scope.ERB"), QStringLiteral("FIX_A")));
        const auto* declB =
            scopeTable.variableTable().find(QStringLiteral("ARR_B"),
                scopeTable.segmentKeyOfLabel(QStringLiteral("scope.ERB"), QStringLiteral("B")));
        check(declA && declA->lengths == QList<int>{12},
              QStringLiteral("@FIX_A 的 ARR_A 维数 = 12（FIX_N=11；得到 %1）")
                  .arg(declA ? declA->lengths.value(0) : -1));
        check(declB && declB->lengths == QList<int>{23},
              QStringLiteral("@B 的 ARR_B 维数 = 23（@B 的 FIX_N=22，不是 @FIX_A 的 11；得到 %1）")
                  .arg(declB ? declB->lengths.value(0) : -1));
        // 广域常量（scope 0）不受影响：文件级声明 + 维数引用。
        // （同一夹具里没有广域常量；用 provider 的直接断言见 test_statements 17。）
    }

    // ------------------------------------------------------------------
    // 9) 同名脚本替换后的「函数表」等价性
    //
    // 行事实的唯一权威是 ScriptData::lines。函数名 -> 定义/形参 曾经是
    // **first-wins append-only** 的另一份副本：同名脚本被替换、同名函数跨脚本
    // 重定义、函数随脚本消失这三条路径上它会继续答旧版本（旧签名/旧形参/
    // 旧的存在性）。现在 m_functions 只是「按脚本贡献」的投影，贡献在
    // loadScript 时按脚本名精确替换；并列裁决与 m_labelIndex / firstLabel
    // 共用 scriptLineLess（脚本名升序 -> 行号升序）。
    //
    // 三条路径的「旧值 -> 目标值」（探针实测）：
    //   a) 替换前 @F(ARG)  + #FUNCTION  -> 替换后 @F(ARG, ARGS) + #FUNCTIONS
    //      userFunction(F).params      1 -> 2
    //      functionExistsKind(F)       2 -> 3
    //      paramNamesOf(A.ERB@0)     {ARG} -> {ARG, ARGS}
    //   b) B.ERB 先装 @G(ARG)，A.ERB 后装 @G(ARG, ARGS)
    //      userFunction(G).script   B.ERB（装载序先到先得）-> A.ERB（与索引首条同序）
    //   c) A.ERB 替换成不再定义 @H 的版本
    //      userFunction(H)          <旧声明> -> nullptr
    //      functionExistsKind(H)    1 -> 0
    //      paramNamesOf(A.ERB@0)  {ARG} -> nullptr（旧段身份键删除，不是空集残留）
    // ------------------------------------------------------------------
    qDebug() << "\n9) 同名脚本替换 / 跨脚本同名 / 函数随脚本消失（函数表等价性）";
    {
        // ---- a) 同名脚本替换 ----
        ProcessState fnState;
        VariableStorage fnStorage;
        EraParseTable aTable(&fnState);
        aTable.setVariableStorage(&fnStorage);
        const QStringList fOld = {QStringLiteral("@F(ARG)"), QStringLiteral("#FUNCTION"),
                                  QStringLiteral("RETURN 1")};
        const QStringList fNew = {QStringLiteral("@F(ARG, ARGS)"), QStringLiteral("#FUNCTIONS"),
                                  QStringLiteral("RETURN \"\"")};
        check(aTable.loadScript(QStringLiteral("A.ERB"),
                                buildLinesAs(aTable, QStringLiteral("A.ERB"), fOld)),
              "(a) 旧版 A.ERB 装载成功");
        aTable.markLoadComplete();
        check(aTable.userFunction(QStringLiteral("F"))
                  && aTable.userFunction(QStringLiteral("F"))->params.size() == 1
                  && aTable.functionExistsKind(QStringLiteral("F"), true) == 2
                  && paramNamesAt(aTable, QStringLiteral("A.ERB"), 0)
                         == QSet<QString>{QStringLiteral("ARG")},
              "(a) 替换前：@F(ARG) + #FUNCTION（1 形参 / kind=2）");
        check(aTable.beginIncrementalLoad(), "(a) 替换前先 beginIncrementalLoad");
        check(aTable.loadScript(QStringLiteral("A.ERB"),
                                buildLinesAs(aTable, QStringLiteral("A.ERB"), fNew)),
              "(a) 新版 A.ERB 装载成功（同名脚本替换）");
        // 替换后、收尾前：函数表已经只反映新版本（不是等 markLoadComplete 才修）。
        check(aTable.userFunction(QStringLiteral("F"))
                  && aTable.userFunction(QStringLiteral("F"))->params.size() == 2,
              "(a) 替换后立即：userFunction(F) 是 2 个形参（旧声明已消失）");
        check(paramNamesAt(aTable, QStringLiteral("A.ERB"), 0)
                  == QSet<QString>{QStringLiteral("ARG"), QStringLiteral("ARGS")},
              "(a) 替换后立即：paramNamesOf(A.ERB@0) == {ARG, ARGS}");
        aTable.markLoadComplete();
        check(aTable.userFunction(QStringLiteral("F"))
                  && aTable.userFunction(QStringLiteral("F"))->isMethod
                  && aTable.userFunction(QStringLiteral("F"))->returnType == OperandType::Str,
              "(a) 替换后收尾：签名换成 #FUNCTIONS / Str");
        check(aTable.functionExistsKind(QStringLiteral("F"), true) == 3,
              "(a) 替换后收尾：functionExistsKind(F) == 3（#FUNCTIONS）");
        check(aTable.userFunctions().size() == 1 && aTable.userFunctions().contains(QStringLiteral("F")),
              "(a) userFunctions() 里同名只有一份");

        // 幂等：替换后重跑装载收尾（第二次是定义好的 no-op），逐字段相同。
        const QString fOnce = serializeFunction(aTable, QStringLiteral("F"));
        aTable.markLoadComplete();
        check(serializeFunction(aTable, QStringLiteral("F")) == fOnce,
              "(a) 收尾再跑一次：userFunction(F) 逐字段相同（幂等）");
        check(paramNamesAt(aTable, QStringLiteral("A.ERB"), 0)
                  == QSet<QString>{QStringLiteral("ARG"), QStringLiteral("ARGS")},
              "(a) 收尾再跑一次：paramNamesOf(A.ERB@0) 相同（幂等）");

        // ---- b) 两个不同脚本定义同名 @G ----
        // 装载顺序故意「B 先、FIX_A 后」：若还按装载序 append，答案会是 B.ERB。
        ProcessState crossState;
        VariableStorage crossStorage;
        EraParseTable crossTable(&crossState);
        crossTable.setVariableStorage(&crossStorage);
        check(crossTable.loadScript(QStringLiteral("B.ERB"),
                                    buildLinesAs(crossTable, QStringLiteral("B.ERB"),
                                                 {QStringLiteral("@G(ARG)"),
                                                  QStringLiteral("#FUNCTION"),
                                                  QStringLiteral("RETURN 1")})),
              "(b) B.ERB 先装载（@G 1 形参）");
        check(crossTable.loadScript(QStringLiteral("A.ERB"),
                                    buildLinesAs(crossTable, QStringLiteral("A.ERB"),
                                                 {QStringLiteral("@G(ARG, ARGS)"),
                                                  QStringLiteral("#FUNCTION"),
                                                  QStringLiteral("RETURN 1")})),
              "(b) A.ERB 后装载（@G 2 形参）");
        crossTable.markLoadComplete();
        const UserFunctionInfo* g = crossTable.userFunction(QStringLiteral("G"));
        check(g && g->script == QStringLiteral("A.ERB") && g->params.size() == 2,
              QString("(b) userFunction(G) -> A.ERB/2 形参（实际 %1/%2）")
                  .arg(g ? g->script : QStringLiteral("<null>"))
                  .arg(g ? g->params.size() : -1));
        const auto gIndex = crossTable.labelIndex().value(QStringLiteral("G"));
        check(!gIndex.isEmpty() && g && gIndex.first().script == QStringLiteral("A.ERB")
                  && gIndex.first().line == g->labelLine,
              "(b) 与 labelIndex(G) 首条同一口径（脚本名升序 -> 行号升序）");
        check(crossTable.functionExistsKind(QStringLiteral("G"), true) == 2,
              "(b) functionExistsKind(G) == 2（来自获胜的那一份声明）");
        // 再把 A.ERB 换成不再定义 @G 的版本：B.ERB 的那一份接任（唯一且确定）。
        check(crossTable.beginIncrementalLoad(), "(b) 替换 A.ERB 前 beginIncrementalLoad");
        check(crossTable.loadScript(QStringLiteral("A.ERB"),
                                    buildLinesAs(crossTable, QStringLiteral("A.ERB"),
                                                 {QStringLiteral("PRINT 1"),
                                                  QStringLiteral("@OTHER"),
                                                  QStringLiteral("RETURN")})),
              "(b) A.ERB 换成不再定义 @G 的版本");
        const UserFunctionInfo* gFallback = crossTable.userFunction(QStringLiteral("G"));
        check(gFallback && gFallback->script == QStringLiteral("B.ERB")
                  && gFallback->params.size() == 1,
              QString("(b) B.ERB 的 @G 接任（实际 %1/%2 形参）")
                  .arg(gFallback ? gFallback->script : QStringLiteral("<null>"))
                  .arg(gFallback ? gFallback->params.size() : -1));

        // ---- c) @H 随脚本替换消失 ----
        ProcessState goneState;
        VariableStorage goneStorage;
        EraParseTable goneTable(&goneState);
        goneTable.setVariableStorage(&goneStorage);
        check(goneTable.loadScript(QStringLiteral("A.ERB"),
                                   buildLinesAs(goneTable, QStringLiteral("A.ERB"),
                                                {QStringLiteral("@H(ARG)"),
                                                 QStringLiteral("RETURN")})),
              "(c) 旧版 A.ERB 定义 @H");
        goneTable.markLoadComplete();
        check(goneTable.userFunction(QStringLiteral("H")) != nullptr
                  && goneTable.functionExistsKind(QStringLiteral("H"), true) == 1,
              "(c) 替换前：userFunction(H) 存在 / kind=1");
        check(goneTable.beginIncrementalLoad(), "(c) 替换前先 beginIncrementalLoad");
        // 新版本在**别的行**定义 @OTHER：旧的段身份键（A.ERB, 0）没有任何
        // 新条目来覆盖它 —— 只有按脚本精确删除才能让它彻底消失。
        check(goneTable.loadScript(QStringLiteral("A.ERB"),
                                   buildLinesAs(goneTable, QStringLiteral("A.ERB"),
                                                {QStringLiteral("PRINT 1"),
                                                 QStringLiteral("@OTHER"),
                                                 QStringLiteral("RETURN")})),
              "(c) 新版 A.ERB 不再定义 @H");
        check(goneTable.userFunction(QStringLiteral("H")) == nullptr,
              "(c) 替换后：userFunction(H) == nullptr");
        check(goneTable.functionExistsKind(QStringLiteral("H"), true) == 0,
              "(c) 替换后：functionExistsKind(H) == 0");
        check(goneTable.paramNamesOf(eravar::segmentKeyText(QStringLiteral("A.ERB"), 0)) == nullptr,
              "(c) 替换后：paramNamesOf(A.ERB@0) == nullptr（旧段身份键已删除）");
        check(goneTable.userFunction(QStringLiteral("OTHER")) != nullptr
                  && goneTable.userFunction(QStringLiteral("OTHER"))->labelLine == 1,
              "(c) 新版本的 @OTHER 正常登记（行 1）");

        // ---- d) 替换脚本必须同时替换 VariableTable 的私有声明 ----
        // 旧实现只删除标签/函数/形参索引；同一段的旧 #DIM 仍留在变量表，
        // first-wins 会把新版本的同名 #DIMS 遮蔽成旧的 Int 数组。
        ProcessState declState;
        VariableStorage declStorage;
        EraParseTable declTable(&declState);
        declTable.setVariableStorage(&declStorage);
        const QString declScope = eravar::segmentKeyText(QStringLiteral("DECL.ERB"), 0);
        check(declTable.loadScript(QStringLiteral("DECL.ERB"),
                                   buildLinesAs(declTable, QStringLiteral("DECL.ERB"),
                                                {QStringLiteral("@F"),
                                                 QStringLiteral("#DIM VALUE, 3"),
                                                 QStringLiteral("RETURN VALUE")})),
              "(d) 旧版带私有 #DIM 的脚本装载成功");
        declTable.markLoadComplete();
        const VariableDecl* oldDecl = declTable.variableTable().find(QStringLiteral("VALUE"), declScope);
        check(oldDecl && oldDecl->type == OperandType::Int && oldDecl->lengths == QList<int>{3},
              "(d) 替换前：VALUE 是 Int[3]");
        check(declTable.beginIncrementalLoad(), "(d) 替换声明前 beginIncrementalLoad");
        check(declTable.loadScript(QStringLiteral("DECL.ERB"),
                                   buildLinesAs(declTable, QStringLiteral("DECL.ERB"),
                                                {QStringLiteral("@F"),
                                                 QStringLiteral("#DIMS VALUE, 2"),
                                                 QStringLiteral("RETURN VALUE")})),
              "(d) 新版带私有 #DIMS 的脚本装载成功");
        const VariableDecl* newDecl = declTable.variableTable().find(QStringLiteral("VALUE"), declScope);
        check(newDecl && newDecl->type == OperandType::Str && newDecl->lengths == QList<int>{2},
              "(d) 替换后：旧 #DIM 不残留，新 VALUE 是 Str[2]");
        check(declTable.variableTable().localsOf(declScope).size() == 1,
              "(d) 替换后该段只有当前版本的一条声明");
        declTable.markLoadComplete();
        const ScriptData* declScript = declTable.script(QStringLiteral("DECL.ERB"));
        const LogicalLine* declReturn = declScript && declScript->lines.size() > 2
            ? &declScript->lines.at(2) : nullptr;
        check(declReturn && !declReturn->isError && declReturn->arguments.first().ast
                  && declReturn->arguments.first().ast->valueType() == OperandType::Str,
              "(d) 收尾绑定使用当前版本的字符串声明");
    }

    // C5: use the disk loader, not hand-built ASTs. C# ErbLoader.cs:343
    // clears this file's labels before reading even an empty replacement.
    {
        QTemporaryDir tmp;
        const QString fileA = tmp.filePath("A.ERB");
        const QString fileB = tmp.filePath("B.ERB");
        check(tmp.isValid(), "C5: temporary disk fixture");
        check(writeUtf8(fileA, "@REPLACED(ARG)\n#FUNCTION\nRETURN 1\n"
                               "@REMOVED\n$OLD_GOTO\nRETURN\n"), "C5: write old file");
        check(writeUtf8(fileB, "@UNCHANGED(ARG)\n#FUNCTION\nRETURN 2\n"
                               "@REPLACED(ARG)\n#FUNCTION\nRETURN 3\n"), "C5: write untouched file");
        ProcessState state;
        VariableStorage storage;
        EraParseTable table(&state);
        table.setVariableStorage(&storage);
        ErbLoader loader;
        loader.setParseTable(&table);
        check(loader.loadFile(fileA, tmp.path()) && loader.loadFile(fileB, tmp.path()),
              "C5: initial disk load");
        table.markLoadComplete();
        const QString untouched = serializeFunction(table, "UNCHANGED");
        const QSet<QString> untouchedParams = paramNamesAt(table, "B.ERB", 0);
        const auto untouchedLabels = table.labelIndex().value("UNCHANGED");
        const auto checkUntouched = [&] {
            const auto labels = table.labelIndex().value("UNCHANGED");
            check(serializeFunction(table, "UNCHANGED") == untouched
                      && paramNamesAt(table, "B.ERB", 0) == untouchedParams
                      && labels.size() == untouchedLabels.size() && labels.size() == 1
                      && labels.first().script == "B.ERB" && labels.first().line == 0,
                  "C5: untouched file keeps signature, params and label contribution");
        };
        check(table.beginIncrementalLoad(), "C5: begin partial reload");
        check(writeUtf8(fileA, "; move the function to a new segment identity\n"
                               "@REPLACED(ARG, ARGS)\n#FUNCTIONS\nRETURN \"new\"\n"),
              "C5: rewrite only FIX_A");
        check(loader.loadFile(fileA, tmp.path()), "C5: partial disk reload");
        table.markLoadComplete();
        const UserFunctionInfo* changed = table.userFunction("REPLACED");
        check(changed && changed->script == "A.ERB" && changed->params.size() == 2
                  && changed->returnType == OperandType::Str && changed->isMethod,
              "C5: replaced file updates signature and function kind");
        check(!table.labelIndex().contains("REMOVED") && !table.labelIndex().contains("OLD_GOTO")
                  && !table.userFunction("REMOVED"),
              "C5: replaced file withdraws removed @ and $ labels and function");
        check(changed && paramNamesAt(table, "A.ERB", changed->labelLine)
                            == QSet<QString>{"ARG", "ARGS"},
              "C5: replaced file updates segment params");
        checkUntouched();

        check(table.beginIncrementalLoad(), "C5: begin zero-byte partial reload");
        check(writeUtf8(fileA, QString()), "C5: truncate FIX_A to zero bytes");
        check(loader.loadFile(fileA, tmp.path()), "C5: zero-byte replacement is accepted");
        table.markLoadComplete();
        check(table.script("A.ERB") && table.script("A.ERB")->lines.isEmpty(),
              "C5: zero-byte replacement installs empty ScriptData");
        check(!table.paramNamesOf(eravar::segmentKeyText("A.ERB", 0))
                  && !table.paramNamesOf(eravar::segmentKeyText("A.ERB", 1)),
              "C5: zero-byte replacement withdraws old segment params");
        const auto refs = table.labelIndex().value("REPLACED");
        const UserFunctionInfo* fallback = table.userFunction("REPLACED");
        check(refs.size() == 1 && refs.first().script == "B.ERB"
                  && fallback && fallback->script == "B.ERB" && fallback->params.size() == 1
                  && fallback->returnType == OperandType::Int,
              "C5: empty file withdraws its labels/functions; untouched duplicate takes over");
        checkUntouched();
        check(manifestMatchesScriptData(loader, table), "C5: empty replacement preserves manifest identity");
    }

    // Opaque SAF IDs cannot be split to find parents; caller supplies provider URIs.
    {
        for (const QString& uri : QStringList{
                 "content://provider/tree/primary%3Agame/document/opaque%3A42",
                 "content://provider/tree/id/document/primary%3Agame%2FERB",
                 "content://provider/document/no-parent"}) {
            QString error;
            check(GamePaths::renameDirectories(uri, {}, &error).isEmpty() && !error.isEmpty(),
                  "SAF missing CSV yields diagnostic without guessed URI");
            const QString csv = "content://provider/tree/id/document/completely-unrelated-7";
            check(GamePaths::renameDirectories(uri, csv, &error) == QStringList{csv} && error.isEmpty(),
                  "SAF explicit provider CSV URI is preserved verbatim");
        }
    }
    // Default port order is case-sensitive UTF-16 order for shallow loading.
    // Lock the winning duplicate, independently of file creation/parse completion order.
    {
        QTemporaryDir tmp;
        for (const QString& name : QStringList{"ä.ERB", "a.ERB", "Z.ERB"})
            check(writeUtf8(tmp.filePath(name), "@SORT_WIN\nRETURN 1\n"), "write collation fixture");
        for (bool parallel : {false, true}) {
            ProcessState state; VariableStorage storage; EraParseTable table(&state);
            table.setVariableStorage(&storage);
            ErbLoader loader; loader.setParseTable(&table); loader.setParallelLoad(parallel);
            loader.setDirectoryLoadOrder(ErbLoader::DirectoryLoadOrder::ShallowFirst);
            check(loader.sortWithFilename(), "port default keeps deterministic sorting");
            check(loader.loadDirectory(tmp.path()), "load collation fixture"); table.markLoadComplete();
            const auto* winner = table.userFunction("SORT_WIN");
            check(winner && winner->script.endsWith("Z.ERB"), "UTF-16 shallow ordering: Z wins before a and ä");
        }
        const QFileInfoList listed = QDir(tmp.path()).entryInfoList(QDir::Files, QDir::Unsorted);
        for (auto order : {ErbLoader::DirectoryLoadOrder::ShallowFirst,
                           ErbLoader::DirectoryLoadOrder::DeepFirst}) {
            for (bool parallel : {false, true}) {
                ProcessState state; VariableStorage storage; EraParseTable table(&state);
                table.setVariableStorage(&storage);
                ErbLoader loader; loader.setParseTable(&table); loader.setParallelLoad(parallel);
                loader.setDirectoryLoadOrder(order); loader.setSortWithFilename(false);
                check(loader.loadDirectory(tmp.path()), "explicit NO loads provider order"); table.markLoadComplete();
                const auto* winner = table.userFunction("SORT_WIN");
                check(winner && !listed.isEmpty() && winner->script.endsWith(listed.first().fileName()),
                      "SortWithFilename=NO preserves unsorted provider first declaration, both strategies/parse modes");
            }
        }
    }

    // ------------------------------------------------------------------
    // 10) 目录加载策略：深层优先（原版）与浅层优先（EE/FL3.8）
    //     必须同时作用于串行/并行解析，并把最终函数裁决保持在同一顺序。
    // ------------------------------------------------------------------
    qDebug() << "\n10) 目录加载策略与函数优先级";
    {
        QTemporaryDir tmp;
        const QString erbDir = tmp.filePath(QStringLiteral("ERB"));
        const QString deepDir = QDir(erbDir).filePath(QStringLiteral("A_DEEP"));
        check(tmp.isValid() && QDir().mkpath(deepDir), "建策略测试目录");
        check(writeUtf8(QDir(erbDir).filePath(QStringLiteral("Z_SHALLOW.ERB")),
                        QStringLiteral("@ORDER_WIN\nRETURN 1\n")),
              "写浅层重复函数");
        check(writeUtf8(QDir(deepDir).filePath(QStringLiteral("A_DEEP.ERB")),
                        QStringLiteral("@ORDER_WIN\nRETURN 2\n")),
              "写深层重复函数");

        const auto winnerFor = [&](ErbLoader::DirectoryLoadOrder order, bool parallel) {
            ProcessState state;
            VariableStorage storage;
            EraParseTable table(&state);
            table.setVariableStorage(&storage);
            ErbLoader loader;
            loader.setParseTable(&table);
            loader.setDirectoryLoadOrder(order);
            loader.setParallelLoad(parallel);
            const bool ok = loader.loadDirectory(erbDir);
            table.markLoadComplete();
            const UserFunctionInfo* winner = table.userFunction(QStringLiteral("ORDER_WIN"));
            return qMakePair(ok && winner ? winner->script : QString(),
                             ok && winner ? winner->returnType : OperandType::Unknown);
        };
        const auto deepSerial = winnerFor(ErbLoader::DirectoryLoadOrder::DeepFirst, false);
        const auto deepParallel = winnerFor(ErbLoader::DirectoryLoadOrder::DeepFirst, true);
        const auto shallowSerial = winnerFor(ErbLoader::DirectoryLoadOrder::ShallowFirst, false);
        const auto shallowParallel = winnerFor(ErbLoader::DirectoryLoadOrder::ShallowFirst, true);
        check(deepSerial.first.endsWith(QStringLiteral("A_DEEP.ERB"))
                  && deepSerial.second == OperandType::Int,
              "深层优先/串行：深层定义胜出");
        check(deepParallel == deepSerial, "深层优先/并行：与串行裁决一致");
        check(shallowSerial.first.endsWith(QStringLiteral("Z_SHALLOW.ERB"))
                  && shallowSerial.second == OperandType::Int,
              "浅层优先/串行：浅层定义胜出");
        check(shallowParallel == shallowSerial, "浅层优先/并行：与串行裁决一致");
    }

    // ee 专有的 # 目录优先：仅浅层策略预加载路径含 # 的目录；深层策略
    // 保持原版的普通目录优先，不受该 ee 扩展影响。
    {
        QTemporaryDir tmp;
        const QString erbDir = tmp.filePath(QStringLiteral("ERB"));
        const QString hashDir = QDir(erbDir).filePath(QStringLiteral("#MOD"));
        const QString ordinaryDeepDir = QDir(erbDir).filePath(QStringLiteral("!NORMAL"));
        check(tmp.isValid() && QDir().mkpath(hashDir)
                  && QDir().mkpath(ordinaryDeepDir),
              "建 # 目录策略测试目录");
        check(writeUtf8(QDir(erbDir).filePath(QStringLiteral("X.ERB")),
                        QStringLiteral("@HASH_ORDER_WIN\nRETURN 1\n")),
              "写普通目录重复函数");
        check(writeUtf8(QDir(hashDir).filePath(QStringLiteral("X.ERB")),
                        QStringLiteral("@HASH_ORDER_WIN\nRETURN 2\n")),
              "写 # 目录重复函数");
        check(writeUtf8(QDir(ordinaryDeepDir).filePath(QStringLiteral("X.ERB")),
                        QStringLiteral("@HASH_ORDER_WIN\nRETURN 3\n")),
              "写普通深层目录重复函数");

        const auto hashWinnerFor = [&](ErbLoader::DirectoryLoadOrder order) {
            ProcessState state;
            VariableStorage storage;
            EraParseTable table(&state);
            table.setVariableStorage(&storage);
            ErbLoader loader;
            loader.setParseTable(&table);
            loader.setDirectoryLoadOrder(order);
            loader.setParallelLoad(false);
            const bool ok = loader.loadDirectory(erbDir);
            table.markLoadComplete();
            const UserFunctionInfo* winner = table.userFunction(QStringLiteral("HASH_ORDER_WIN"));
            return qMakePair(ok && winner ? winner->script : QString(),
                             ok && winner ? winner->returnType : OperandType::Unknown);
        };
        const auto hashDeep = hashWinnerFor(ErbLoader::DirectoryLoadOrder::DeepFirst);
        const auto hashShallow = hashWinnerFor(ErbLoader::DirectoryLoadOrder::ShallowFirst);
        check(hashShallow.first.endsWith(QStringLiteral("#MOD/X.ERB"))
                  && hashShallow.second == OperandType::Int,
              "浅层优先：# 目录函数胜出");
        check(hashDeep.first.endsWith(QStringLiteral("!NORMAL/X.ERB"))
                  && hashDeep.second == OperandType::Int,
              "深层优先：不应用 # 目录扩展，普通深层顺序胜出");
    }

    // ------------------------------------------------------------------
    // 11) 装载入口的「脚本清单」= ScriptData 的投影（不是第二份副本）
    //
    // ErbLoader 曾经自己维护 m_scriptPaths / m_scriptLineCounts，并在调用
    // loadScript **之前**写入：loadScript 拒收（定型后）时副本仍宣称
    // 「已装」，日志的文件数与解析表的脚本数从此不同步；同名脚本替换时行数也
    // 各自演化。现在只有 ScriptData（path + lines）这一份，四个时点逐项对比：
    //   ① 装载中途（两文件之间）  ② 同名脚本替换后  ③ 同一脚本再装一次
    //   ④ cancelAndWait 之后（loader 释放自己的行存储，但清单仍等于表）
    // 另核对「日志里的文件计数」用的就是同一个加载计数（不是另算一遍）。
    // ------------------------------------------------------------------
    qDebug() << "\n10) 装载入口脚本清单（文件数/路径/行数/诊断行号）以 ScriptData 为准";
    {
        QTemporaryDir tmp;
        const QString erbDir = tmp.filePath(QStringLiteral("ERB"));
        const QString fileA = erbDir + QStringLiteral("/A.ERB");
        const QString fileB = erbDir + QStringLiteral("/B.ERB");
        check(tmp.isValid() && QDir().mkpath(erbDir), "建临时 ERB 目录");
        // FIX_A 第 6 行是未识别指令 -> 一条带行号的装载期诊断。
        check(writeUtf8(fileA, QStringLiteral("@FIX_A\nPRINT 1\nPRINT 2\nPRINT 3\nPRINT 4\n"
                                             "NOSUCHCOMMAND_V1\n")),
              "写 A.ERB v1（6 行，第 6 行是未识别指令）");
        check(writeUtf8(fileB, QStringLiteral("@B\nPRINT 9\n")), "写 B.ERB（2 行）");

        ProcessState manifestState;
        EraParseTable mTable(&manifestState);
        ErbLoader loader;
        loader.setParseTable(&mTable);

        // ① 装载中途：只装了 FIX_A，清单就必须只答 FIX_A（不是等全部装完才对）。
        check(loader.loadFile(fileA), "装载 A.ERB v1");
        check(mTable.scriptCount() == 1 && loader.loadedFileCount() == 1,
              QStringLiteral("① 中途查询：文件数 1（表 %1 / loader %2）")
                  .arg(mTable.scriptCount()).arg(loader.loadedFileCount()));
        check(manifestMatchesScriptData(loader, mTable),
              "① 中途查询：路径/行数逐项等于 ScriptData");
        check(loader.loadFile(fileB), "装载 B.ERB");
        check(loader.loadedFileCount() == mTable.scriptCount() && mTable.scriptCount() == 2,
              "① 两个文件：文件数 = ScriptData 条目数 = 2");
        check(manifestMatchesScriptData(loader, mTable),
              "① 两个文件：路径/行数逐项等于 ScriptData");

        // 诊断行号必须落在**当前** ScriptData 的行范围内。
        const QString diagFile = fileA;
        const auto diagsLine6 = [&mTable, &diagFile](int line) {
            int n = 0;
            for (const ParseDiagnostic& d : mTable.parseDiagnostics().all())
                if (d.file == diagFile && d.line == line) ++n;
            return n;
        };
        check(diagsLine6(6) == 1, "① 诊断行号 6 与 FIX_A v1 的第 6 行对应");
        check(loader.getScriptLineCount(QStringLiteral("A.ERB")) >= 6,
              "① FIX_A 的行数覆盖诊断行号（6 行）");

        // ② 同名脚本替换：v2 只有 3 行，第 3 行仍是未识别指令。
        check(writeUtf8(fileA, QStringLiteral("@FIX_A\nPRINT 1\nNOSUCHCOMMAND_V2\n")),
              "改写 A.ERB v2（3 行，第 3 行是未识别指令）");
        check(loader.loadFile(fileA), "装载 A.ERB v2（同名替换）");
        const ScriptData* aData = mTable.script(QStringLiteral("A.ERB"));
        check(aData && aData->lines.size() == 3, "② ScriptData(FIX_A) 只有 3 行");
        check(loader.getScriptLineCount(QStringLiteral("A.ERB")) == (aData ? aData->lines.size() : -1),
              QStringLiteral("② 行数 = ScriptData::lines.size()（loader %1 / 表 %2）")
                  .arg(loader.getScriptLineCount(QStringLiteral("A.ERB")))
                  .arg(aData ? aData->lines.size() : -1));
        check(loader.getScriptPath(QStringLiteral("A.ERB")) == (aData ? aData->path : QString()),
              "② 路径 = ScriptData::path");
        check(loader.loadedFileCount() == mTable.scriptCount() && mTable.scriptCount() == 2,
              "② 替换不增加文件数（仍为 2）");
        check(manifestMatchesScriptData(loader, mTable), "② 清单与 ScriptData 逐项一致");
        check(diagsLine6(6) == 0, "② 旧版本第 6 行的诊断已随替换作废（清单/行号同源）");
        check(diagsLine6(3) == 1, "② 新版本第 3 行的诊断在（行号落在 3 行范围内）");
        {
            bool inRange = true;
            for (const ParseDiagnostic& d : mTable.parseDiagnostics().all()) {
                if (d.file != diagFile || d.line < 1) continue;
                if (aData && d.line > aData->lines.size()) inRange = false;
            }
            check(inRange, "② 该文件的全部诊断行号都在现行 ScriptData 行范围内");
        }

        // ③ 同一脚本再装一次（同内容）：条目数不重复、行数不叠、诊断不重。
        const int diagCountV2 = countCodeInFile(mTable.parseDiagnostics(), DiagCode::kUnknownInstruction, diagFile);
        check(loader.loadFile(fileA), "③ 同一脚本装第二次（同内容）");
        check(mTable.scriptCount() == 2 && loader.loadedFileCount() == 2,
              "③ 装两次不产生第二个条目");
        check(loader.getScriptLineCount(QStringLiteral("A.ERB")) == 3,
              "③ 装两次行数仍是 3（不是追加/叠加）");
        check(countCodeInFile(mTable.parseDiagnostics(), DiagCode::kUnknownInstruction, diagFile) == diagCountV2,
              "③ 装两次诊断条数不变（旧的那一份被替换，不是并存）");
        check(manifestMatchesScriptData(loader, mTable), "③ 清单与 ScriptData 逐项一致");

        // ④ 串行 loadDirectory 的日志计数：日志里的「脚本 FIX_N 个」= loadedFileCount()。
        loader.setParallelLoad(false);
        g_capturedMessages.clear();
        QtMessageHandler prevHandler = qInstallMessageHandler(captureMessage);
        const bool dirOk = loader.loadDirectory(erbDir);
        qInstallMessageHandler(prevHandler);
        check(dirOk, "④ 串行重新装载整个目录");
        QString countLog;
        for (const QString& m : g_capturedMessages) {
            // 必须用 QStringLiteral：QLatin1String 按字节解释，会把其中的 UTF-8 中文弄错。
            if (m.contains(QStringLiteral("[load] ERB（串行）"))) { countLog = m; break; }
        }
        const QRegularExpression re(QStringLiteral("脚本 (\\d+) 个"));
        const QRegularExpressionMatch match = re.match(countLog);
        check(match.hasMatch(), QStringLiteral("④ 日志含「脚本 FIX_N 个」（捕获 %1 条消息）：%2")
                  .arg(g_capturedMessages.size()).arg(countLog));
        check(match.hasMatch() && match.captured(1).toInt() == mTable.scriptCount()
                  && mTable.scriptCount() == 2,
              QStringLiteral("④ 日志计数 %1 = ScriptData 条目数 %2")
                  .arg(match.hasMatch() ? match.captured(1) : QStringLiteral("<无>"))
                  .arg(mTable.scriptCount()));
        check(manifestMatchesScriptData(loader, mTable), "④ 目录装载后清单与 ScriptData 逐项一致");

        // ⑤ cancelAndWait 只释放 loader 自己的行存储，不留下第二份会归零的计数。
        loader.cancelAndWait();
        check(loader.loadedFileCount() == mTable.scriptCount() && mTable.scriptCount() == 2,
              QStringLiteral("⑤ cancelAndWait 之后文件数仍等于 ScriptData 条目数（%1/%2）")
                  .arg(loader.loadedFileCount()).arg(mTable.scriptCount()));
        check(manifestMatchesScriptData(loader, mTable), "⑤ 取消后清单与 ScriptData 逐项一致");
    }

    // ------------------------------------------------------------------
    // 12) 形参名索引（m_paramNamesBySegment）与 UserFunctionDecl::params
    //
    // 同一张形参表有三种物化，各自回答不同的问题，**谁都不是谁的可选副本**：
    //   * @label 行的 labelArgs()/labelDefaults()：权威（原文，含缺省值文本）；
    //   * UserFunctionDecl::params：拥有模型（原始大小写 + 绑定目标 + 类型 +
    //     缺省值），但只存在于**胜出的那一份声明**上（脚本内 first-wins）；
    //   * 段身份 -> 大写名集（本段）：装载期「变量分词」与收尾定型的**唯一**
    //     按段查找入口，键与私有域 / AST 定型同一个身份。
    // 为什么名集不能收敛成 params 的投影：同名 @ 在一个脚本里重复声明时
    // （eraTW 的「口上」常态）decl 表只留行号最小的一份，**第二段的 params
    // 根本不存在**，而第二段的每一行仍按自己的形参名定型 —— 少了这条索引，
    // 那些形参读会被描述成私有数组/未知变量。
    // 本段钉住四条：① 每个 @ 行恰好一条、内容 = 该行 labelArgs 的大写折叠；
    //              ② 每个保留 decl 的条目 = 它的 params 名集；
    //              ③ 重复同名的第二段：params 说第一段，索引两段都给；
    //              ④ 不是 @ 行的段身份 = nullptr（没有凭空多出来的条目）。
    // ------------------------------------------------------------------
    qDebug() << "\n11) 形参名索引 == @label 行的投影（不是 params 的副本）";
    {
        ProcessState pState;
        VariableStorage pStorage;
        EraParseTable pTable(&pState);
        pTable.setVariableStorage(&pStorage);
        const QList<LogicalLine> pLines = buildLinesAs(pTable, QStringLiteral("P.ERB"), {
            QStringLiteral("@DUP(ARG, ARGS:1)"), QStringLiteral("#FUNCTION"),
            QStringLiteral("RETURN 1"),
            QStringLiteral("@DUP(FIX_A, B, C)"), QStringLiteral("#FUNCTION"),
            QStringLiteral("RETURN 2"),
            QStringLiteral("@ONLY(X)"), QStringLiteral("RETURN"),
        });
        check(pTable.loadScript(QStringLiteral("P.ERB"), pLines),
              "11) 装载含重复同名 @ 的脚本");
        pTable.markLoadComplete();

        // ① 全表扫描：@ 行 -> 条目；内容按**行上的 labelArgs**重算（不读 params）。
        int labelLines = 0, missing = 0, wrong = 0;
        for (const QString& scriptName : pTable.scriptNames()) {
            const ScriptData* sd = pTable.script(scriptName);
            if (!sd) continue;
            for (int i = 0; i < sd->lines.size(); ++i) {
                const LogicalLine& ll = sd->lines.at(i);
                if (ll.kind != LineKind::FunctionLabel) continue;
                ++labelLines;
                QSet<QString> expected;
                for (const QString& argName : ll.labelArgs()) expected.insert(argName.toUpper());
                const QSet<QString>* got =
                    pTable.paramNamesOf(eravar::segmentKeyText(scriptName, i));
                if (!got) { ++missing; continue; }
                if (*got != expected) ++wrong;
            }
        }
        check(labelLines == 3, QStringLiteral("11) 脚本里的 @ 行数 = %1（期望 3）").arg(labelLines));
        check(missing == 0 && wrong == 0,
              QStringLiteral("11) ① 每个 @ 行恰好一条、内容 = labelArgs 大写折叠（缺 %1 / 内容不符 %2）")
                  .arg(missing).arg(wrong));

        // ② 保留 decl 的条目 == 它的 params 名集（全表遍历 userFunctions）。
        const int declTotal = int(pTable.userFunctions().size());
        int declWrong = 0;
        for (auto it = pTable.userFunctions().constBegin();
             it != pTable.userFunctions().constEnd(); ++it) {
            const UserFunctionInfo& fn = it.value();
            QSet<QString> expected;
            for (const UserParamDecl& p : fn.params) expected.insert(p.name.toUpper());
            if (paramNamesAt(pTable, fn.script, fn.labelLine) != expected) ++declWrong;
        }
        check(declTotal > 0 && declWrong == 0,
              QStringLiteral("11) ② %1 个 decl 的条目 == params 名集（不符 %2）")
                  .arg(declTotal).arg(declWrong));

        // ③ 重复同名：params 只见第一段，索引两段各自正确。
        const UserFunctionInfo* dup = pTable.userFunction(QStringLiteral("DUP"));
        check(dup && dup->labelLine == 0 && dup->params.size() == 2,
              QStringLiteral("11) ③ userFunction(DUP) = 第一段（行 %1 / %2 形参）")
                  .arg(dup ? dup->labelLine : -1).arg(dup ? dup->params.size() : -1));
        check(paramNamesAt(pTable, QStringLiteral("P.ERB"), 0)
                  == QSet<QString>({QStringLiteral("ARG"), QStringLiteral("ARGS:1")}),
              "11) ③ 第一段条目 = {ARG, ARGS:1}");
        check(paramNamesAt(pTable, QStringLiteral("P.ERB"), 3)
                  == QSet<QString>({QStringLiteral("FIX_A"), QStringLiteral("B"), QStringLiteral("C")}),
              "11) ③ 第二段（decl 已被 first-wins 丢弃）条目 = {FIX_A, B, C} —— 这条信息 params 里没有");
        check(pTable.userFunction(QStringLiteral("DUP"))->params.size() == 2
                  && paramNamesAt(pTable, QStringLiteral("P.ERB"), 3).size() == 3,
              "11) ③ 两段各答各的：params 2 个 / 第二段索引 3 个（不是同一份数据的两次读取）");

        // ④ 段身份只属于 @ 行：指令行（第 2 行 RETURN 1）没有条目；顶层是空集不是 miss。
        check(pTable.paramNamesOf(eravar::segmentKeyText(QStringLiteral("P.ERB"), 2)) == nullptr,
              "11) ④ 非 @ 行的段身份 -> nullptr（没有凭空多出来的条目）");
        check(pTable.paramNamesOf(QString()) && pTable.paramNamesOf(QString())->isEmpty(),
              "11) 顶层空作用域 = 空集（与 miss 的 nullptr 区分）");
    }

    // ------------------------------------------------------------------
    // 13) 装载期预处理告警：同一份文本在一趟装载里只预处理一次 → 告警报告一次
    //
    // 串行装载（loadFile -> buildAst）曾经把同一份文本预处理两遍：一遍建 AST
    //（告警被丢掉），紧跟一遍**只为取告警**。现在 buildAst 把那一份告警随行
    // 一起交回（BuiltAst::warnings），于是「丢了」（0 条）与「重了一份」（2 倍）
    // 都会让这里的逐条断言变红。
    {
        QTemporaryDir warnDir;
        check(warnDir.isValid(), "12) 建立临时游戏目录");
        QDir(warnDir.path()).mkpath(QStringLiteral("ERB"));
        const QString erbDir = QDir(warnDir.path()).filePath(QStringLiteral("ERB"));
        const QString erbFile = QDir(erbDir).filePath(QStringLiteral("W.ERB"));
        // 每行触发一类预处理告警（与 dump_warnings 的夹具同一份文本；纯 ASCII，
        // 不受编码嗅探影响）。第 2..8 行各出一条。
        check(writeUtf8(erbFile, QStringLiteral("; directives\n"
                                                "[SKIPSTART extra]\n"
                                                "[SKIPEND]\n"
                                                "[IF]\n"
                                                "[ELSEIF]\n"
                                                "[ELSE extra]\n"
                                                "[ENDIF extra]\n"
                                                "[BADTOKEN]\n")),
              "12) 写入触发 7 类预处理告警的 W.ERB");
        const QStringList texts{
            QStringLiteral("[SKIPSTART] 有多余参数"),
            QStringLiteral("[SKIPEND] 与 [SKIPSTART] 不对应"),
            QStringLiteral("[IF] 缺少参数"),
            QStringLiteral("[ELSEIF] 缺少参数"),
            QStringLiteral("[ELSE] 有多余参数"),
            QStringLiteral("[ENDIF] 有多余参数"),
            QStringLiteral("无法识别的预处理器 [BADTOKEN]"),
        };
        // 位置前缀 = (装载时传给预处理的文件路径, 物理行号)：逐字固定下来。
        QStringList want;
        for (int i = 0; i < texts.size(); ++i)
            want << erbFile + QStringLiteral(":%1: ").arg(i + 2) + texts.at(i);

        const auto warningsOfDir = [&](bool parallel) {
            ProcessState st;
            EraParseTable table(&st);
            ErbLoader ld;
            ld.setParseTable(&table);
            ld.setParallelLoad(parallel);
            const bool ok = ld.loadDirectory(erbDir);
            return ok ? table.parseWarnings() : QStringList{QStringLiteral("<装载失败>")};
        };
        // ① 串行（单文件目录即走串行分支 -> loadFile -> buildAst）
        const QStringList serialWarns = warningsOfDir(false);
        check(serialWarns == want,
              QStringLiteral("12) ① 串行装载的预处理告警逐条相同（%1 条，期望 %2 条）")
                  .arg(serialWarns.size()).arg(want.size()));
        // ② 并行（parseOneFileReadOnly）：必须真的走并行分支 —— 单文件目录会
        // 退化成串行，所以这里再放一个不产告警的脚本凑够 2 个文件。
        check(writeUtf8(QDir(erbDir).filePath(QStringLiteral("W2.ERB")),
                        QStringLiteral("@W2\nRETURN\n")),
              "12) ② 写入第二个脚本（无告警）以走真正的并行分支");
        const QStringList parallelWarns = warningsOfDir(true);
        check(parallelWarns == want,
              QStringLiteral("12) ② 并行装载与串行逐条相同（%1 条）").arg(parallelWarns.size()));
        // ③ 单文件 loadFile（content 为空的入口，同一份 buildAst）
        ProcessState st3;
        EraParseTable table3(&st3);
        ErbLoader single;
        single.setParseTable(&table3);
        const bool singleOk = single.loadFile(erbFile);
        check(singleOk && table3.parseWarnings() == want,
              QStringLiteral("12) ③ 单文件 loadFile 的预处理告警逐条相同（%1 条）")
                  .arg(table3.parseWarnings().size()));
    }

    // ------------------------------------------------------------------
    // 14) C# 对齐：函数外声明与未声明标识符在加载期都有位置诊断。
    //     合法的 ERH/函数内声明、CONST 和系统变量不误报。
    // ------------------------------------------------------------------
    qDebug() << "\n13) 加载期声明/标识符诊断";
    {
        ProcessState st;
        VariableStorage vars;
        EraParseTable t(&st);
        t.setVariableStorage(&vars);
        t.setStrictLoadDiagnostics(true);
        const QStringList source{
            QStringLiteral("#DIMS ORPHAN, 4"),
            QStringLiteral("@MAIN"),
            QStringLiteral("$AFTER_FUNCTION"),
            QStringLiteral("#DIM AFTER_GOTO, 2"),
            QStringLiteral("MISSING_A = MISSING_B"),
            QStringLiteral("IF MISSING_C"),
            QStringLiteral("ORPHAN:0 = 1"),
            QStringLiteral("IF TA:0:0:0"),
            QStringLiteral("RETURN"),
        };
        const auto diagnosticsBuilt = t.buildScriptAst(QStringLiteral("diagnostics.ERB"), source,
                                                        QStringLiteral("diagnostics.ERB"));
        check(t.loadScript(QStringLiteral("diagnostics.ERB"), diagnosticsBuilt, false,
                           QStringLiteral("diagnostics.ERB")),
              "13) 函数外 #DIMS 与未声明变量脚本可装载");
        t.markLoadComplete();
        const auto orphan = withCode(t.parseDiagnostics().all(), DiagCode::kSharpLine);
        const auto unknown = withCode(t.parseDiagnostics().all(), DiagCode::kIdentifierUndefined);
        check(orphan.size() == 2 && orphan.first().line == 1
                  && orphan.first().message.contains(QStringLiteral("ORPHAN"))
                  && orphan.first().message.contains(QStringLiteral(".ERH"))
                  && orphan.first().message.contains(QStringLiteral("@函数"))
                  && orphan.at(1).line == 4
                  && orphan.at(1).message.contains(QStringLiteral("AFTER_GOTO")),
              "13) 函数外/$标签后声明：报告文件行、变量名、忽略原因和正确写法");
        check(unknown.size() == 4,
              QStringLiteral("13) 未声明 FIX_A/B/C 且重复行分别报告（得到 %1）").arg(unknown.size()));
        check(unknown.size() == 4 && unknown.at(0).file == QStringLiteral("diagnostics.ERB")
                  && unknown.at(0).line > 0
                  && unknown.at(0).message.contains(QStringLiteral("MISSING")),
              "13) 未声明诊断带文件名、行号和变量名");
        bool orphanUseExplained = false;
        for (const auto& diagnostic : unknown) {
            if (diagnostic.message.contains(QStringLiteral("ORPHAN"))
                && diagnostic.message.contains(QStringLiteral("diagnostics.ERB:1"))) {
                orphanUseExplained = true;
                break;
            }
        }
        check(orphanUseExplained,
              "13) 使用顶层声明过的名字提示其声明行和忽略原因");
        // lineAt uses zero-based ScriptData indices; diagnostic positions are one-based.
        const auto* missingAssign = t.lineAt(QStringLiteral("diagnostics.ERB"), 4);
        const auto* missingCondition = t.lineAt(QStringLiteral("diagnostics.ERB"), 5);
        const auto* repeatedAssign = t.lineAt(QStringLiteral("diagnostics.ERB"), 6);
        check(missingAssign && missingAssign->isError && !missingAssign->argument.typeOk
                  && missingCondition && missingCondition->isError
                  && repeatedAssign && repeatedAssign->isError,
              "13) 未声明变量所在赋值/条件行及重复行在加载期失效");
        check(withCode(t.parseDiagnostics().all(), DiagCode::kIdentifierUndefined).size() == 4,
              "13) 动态 TA 名称留给执行期，不产生静态未声明诊断");
    }
    {
        ProcessState st;
        VariableStorage vars;
        EraParseTable t(&st);
        t.setVariableStorage(&vars);
        t.setStrictLoadDiagnostics(true);
        const QStringList source{
            QStringLiteral("@MAIN"),
            QStringLiteral("PRINTFORMW [%FORM_MISSING%]"),
            QStringLiteral("PRINTFORMW {FORM_MISSING + 1}"),
            QStringLiteral("PRINTFORMW [%VARSIZE(FORM_MISSING)%]"),
            QStringLiteral("RETURN"),
        };
        const auto built = t.buildScriptAst(QStringLiteral("strform.ERB"), source,
                                             QStringLiteral("strform.ERB"));
        check(t.loadScript(QStringLiteral("strform.ERB"), built, false,
                           QStringLiteral("strform.ERB")),
              "13) StrForm 未声明变量脚本可装载");
        t.markLoadComplete();
        const auto unknown = withCode(t.parseDiagnostics().all(), DiagCode::kIdentifierUndefined);
        check(unknown.size() == 3
                  && unknown.at(0).file == QStringLiteral("strform.ERB")
                  && unknown.at(0).line == 2
                  && unknown.at(0).message.contains(QStringLiteral("FORM_MISSING")),
              "13) %/%、{} 和 VARSIZE 的 StrForm 未声明变量均带文件行号");
        check(t.lineAt(QStringLiteral("strform.ERB"), 1)
                  && t.lineAt(QStringLiteral("strform.ERB"), 1)->isError
                  && t.lineAt(QStringLiteral("strform.ERB"), 2)
                  && t.lineAt(QStringLiteral("strform.ERB"), 2)->isError
                  && t.lineAt(QStringLiteral("strform.ERB"), 3)
                  && t.lineAt(QStringLiteral("strform.ERB"), 3)->isError,
              "13) StrForm 未声明变量所在行被标为失效");
    }
    {
        ProcessState st;
        VariableStorage vars;
        ConstantTable constants;
        QTemporaryDir csvDir;
        check(csvDir.isValid()
                  && writeUtf8(QDir(csvDir.path()).filePath(QStringLiteral("ITEM.csv")),
                                QStringLiteral("0,避孕套\n"))
                  && writeUtf8(QDir(csvDir.path()).filePath(QStringLiteral("TALENT.csv")),
                                QStringLiteral("0,NAME\n"))
                  && constants.loadCsvDirectory(csvDir.path(), false) == 2,
              "13) CSV/ConstantData 名表夹具可用");
        EraParseTable t(&st);
        t.setVariableStorage(&vars);
        t.setConstantTable(&constants);
        t.setStrictLoadDiagnostics(true);
        check(t.loadScript(QStringLiteral("legal.ERH"),
                           buildLinesAs(t, QStringLiteral("legal.ERH"),
                                        {QStringLiteral("#DIMS HEADER_NAME")}), true,
                           QStringLiteral("legal.ERH")),
              "13) .ERH 全局声明装载");
        const QStringList source{
            QStringLiteral("@MAIN"),
            QStringLiteral("#DIMS LOCAL_NAME"),
            QStringLiteral("#DIM SHARED"),
            QStringLiteral("#DIM CONST LEGAL_CONST = 1"),
            QStringLiteral("LOCAL_NAME '= \"ok\""),
            QStringLiteral("SHARED = 1"),
            QStringLiteral("RESULT = LEGAL_CONST + FLAG:0"),
            QStringLiteral("RESULT = ITEM:避孕套 + TALENT:NAME"),
            QStringLiteral("RESULT = VARS(\"ITEM\")"),
            QStringLiteral("RESULT = VARI(\"ITEM\")"),
            QStringLiteral("PRINT_IMG missing-image.png"),
            QStringLiteral("SETBGIMAGE missing-background.png"),
            QStringLiteral("PRINTFORMW [%EMUERA_VERSION%]"),
            QStringLiteral("PRINTFORMW [%FORWARD%]"),
            QStringLiteral("PRINTFORML 转义花括号 \\{与\\}百分号\\%"),
            QStringLiteral("PRINTFORML {123,5,RIGHT}"),
            QStringLiteral("PRINTFORML {LEGAL_CONST,5,LEFT}"),
            QStringLiteral("PRINTFORMW [%TOSTR(LEGAL_CONST + 1)%]"),
            QStringLiteral("PRINTFORMW [%LEGAL_CONST ? \"yes\" # \"no\"%]"),
            QStringLiteral("PRINTFORMW [%\"a\" + \"b\"%]"),
            QStringLiteral("RETURN"),
        };
        check(t.loadScript(QStringLiteral("legal.ERB"), buildLinesAs(t,
                    QStringLiteral("legal.ERB"), source), false,
                    QStringLiteral("legal.ERB")),
              "13) 函数内 #DIMS/#DIM CONST 与系统变量装载");
        t.markLoadComplete();
        check(withCode(t.parseDiagnostics().all(), DiagCode::kIdentifierUndefined).isEmpty(),
              "13) 合法 ERH/函数内声明、CONST、CSV 下标、动态访问、系统名、自由文本和合法 StrForm 不误报");
    }
    {
        ErbPreprocessor preprocessor;
        const QString header = QStringLiteral("#DEFINE CONTRACT_MACRO 7\n");
        preprocessor.setMacroTable(ErbPreprocessor::collectMacroTable(header));
        const ErbPreprocessed expanded = preprocessor.process(
            QStringLiteral("@MAIN\nRESULT = CONTRACT_MACRO + 1\nRETURN\n"),
            nullptr, QStringLiteral("macro.ERB"));
        QStringList lines;
        for (int i = 0; i < expanded.size(); ++i) lines.append(expanded.textAt(i));
        ProcessState st;
        VariableStorage vars;
        EraParseTable t(&st);
        t.setVariableStorage(&vars);
        const auto built = t.buildScriptAst(QStringLiteral("macro.ERB"), lines,
                                             QStringLiteral("macro.ERB"));
        check(t.loadScript(QStringLiteral("macro.ERB"), built, false,
                           QStringLiteral("macro.ERB")),
              "13) #DEFINE 展开后脚本可装载");
        t.markLoadComplete();
        check(withCode(t.parseDiagnostics().all(), DiagCode::kIdentifierUndefined).isEmpty(),
              "13) #DEFINE 宏名不被误报为未声明变量");
    }

    {
        ErbPreprocessor pp;
        pp.setMacroTable(ErbPreprocessor::collectMacroTable("#DEFINE FIX_MACRO 42\n"));
        const auto expanded = pp.process("@MAIN\n#DIMS FIX_OUT\nFIX_OUT '= @\"{C8_UNDEFINED}\"\nRETURN\n",
                                         nullptr, "c8-undefined.ERB");
        QStringList lines;
        for (int i = 0; i < expanded.size(); ++i) lines.append(expanded.textAt(i));
        ProcessState state;
        VariableStorage storage;
        EraParseTable table(&state);
        table.setVariableStorage(&storage);
        table.setStrictLoadDiagnostics(true);
        check(table.loadScript("c8-undefined", table.buildScriptAst("c8-undefined", lines, "c8-undefined.ERB")),
              "C8 undefined FORM fixture loads for diagnostics");
        table.markLoadComplete();
        const auto unknown = withCode(table.parseDiagnostics().all(), DiagCode::kIdentifierUndefined);
        check(unknown.size() == 1 && unknown.first().message.contains("C8_UNDEFINED")
              && unknown.first().message.contains(QStringLiteral("无法解析的标识符")),
              "C8 undefined FORM identifier remains a visible load diagnostic");
        const auto* line = table.lineAt("c8-undefined", 2);
        check(line && line->isError, "C8 undefined FORM assignment remains disabled");
    }

    {
        ProcessState state;
        VariableStorage storage;
        EraParseTable table(&state);
        table.setVariableStorage(&storage);
        const QStringList source{
            QStringLiteral("@MAIN"),
            QStringLiteral("#DIMS SIZE_NAME"),
            QStringLiteral("#DIM SIZE_ARRAY, 4"),
            QStringLiteral("SIZE_NAME '= \"NO_SIZE_ARRAY\""),
            QStringLiteral("RESULT = VARSIZE(\"NO_SIZE_ARRAY\")"),
            QStringLiteral("RESULT = VARSIZE(SIZE_NAME)"),
            QStringLiteral("RESULT = VARSIZE(\"SIZE_ARRAY\")"),
            QStringLiteral("RESULT = VARSIZE(\"ARG\")"),
            QStringLiteral("PRINTL VARSIZE(\"NO_SIZE_ARRAY\")"),
            QStringLiteral("RETURN"),
        };
        check(table.loadScript("varsize.ERB", table.buildScriptAst("varsize.ERB", source,
                                                                  "varsize.ERB")),
              "VARSIZE phase fixture loads");
        table.markLoadComplete();
        const auto* literal = table.lineAt("varsize.ERB", 4);
        check(literal && literal->isError && literal->argument.typeError ==
                  QStringLiteral("VARSIZE函数的第1个参数不是变量名"),
              "VARSIZE unknown literal is rejected at load time");
        bool othersValid = true;
        for (int i : {5, 6, 7, 8}) {
            const auto* line = table.lineAt("varsize.ERB", i);
            othersValid = othersValid && line && !line->isError;
        }
        check(othersValid,
              "VARSIZE variable strings, declared private/system names and PRINTL stay valid");
        int literalDiagnostics = 0;
        for (const auto& diagnostic : table.parseDiagnostics().all()) {
            if (diagnostic.message == QStringLiteral("VARSIZE函数的第1个参数不是变量名")) {
                ++literalDiagnostics;
                check(diagnostic.file == QStringLiteral("varsize.ERB") && diagnostic.line == 5,
                      "VARSIZE literal diagnostic retains file and line");
            }
        }
        check(literalDiagnostics == 1, "VARSIZE literal emits one diagnostic");
    }

    {
        ProcessState state;
        VariableStorage storage;
        EraParseTable table(&state);
        table.setVariableStorage(&storage);
        const QStringList source{
            QStringLiteral("@MAIN"),
            QStringLiteral("#DIM NAMED_TARGET"),
            QStringLiteral("#DIMS REF_SELECTOR"),
            QStringLiteral("REF_SELECTOR '= \"NAMED_TARGET\""),
            QStringLiteral("CALL NAMED_REF, \"NAMED_TARGET\""),
            QStringLiteral("CALL NAMED_REF, REF_SELECTOR"),
            QStringLiteral("CALL NAMED_REF, 1"),
            QStringLiteral("CALL NAMED_REF"),
            QStringLiteral("RETURN"),
            QStringLiteral("@NAMED_REF(REF_VALUE)"),
            QStringLiteral("#DIM REFBYNAME REF_VALUE"),
            QStringLiteral("REF_VALUE += 1"),
            QStringLiteral("RETURN"),
        };
        check(table.loadScript("ref-name.ERB", table.buildScriptAst("ref-name.ERB", source,
                                                                   "ref-name.ERB")),
              "REFBYNAME CALL fixture loads");
        table.markLoadComplete();
        bool validCallsClean = true;
        QSet<int> invalidCalls;
        for (const auto& diagnostic : table.parseDiagnostics().all()) {
            if (diagnostic.line == 5 || diagnostic.line == 6) validCallsClean = false;
            if (diagnostic.message.contains(QStringLiteral("REFBYNAME 实参需要变量名字符串")))
                invalidCalls.insert(diagnostic.line);
        }
        check(validCallsClean, "REFBYNAME CALL accepts literal and variable string selectors");
        check(invalidCalls == QSet<int>{7, 8},
              "REFBYNAME CALL still rejects integer and omitted selectors");
    }

    qDebug() << "\n================================";
    if (g_failures == 0) qDebug() << "ALL PASS";
    else qDebug() << g_failures << "FAILURE(S)";
    return g_failures == 0 ? 0 : 1;
}