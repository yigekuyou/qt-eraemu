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
#include "load_passes.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QThreadPool>
#include <QtConcurrent/QtConcurrent>

#include <algorithm>
#include <optional>
#include <utility>

#include "eraengine_log.h"   // eraTrace（2/6 各子步耗时）

#include "ast/argument_parser.h"
#include "ast/ast_builder.h"
#include "ast/expression_ast.h"
#include "ast/expression_evaluator.h"
#include "ast/expression_lexer.h"
#include "ast/expression_parser.h"
#include "ast/function_types.h"
#include "ast/index_bounds.h"
#include "ast/name_interner.h"
#include "ast/print_template.h"
#include "ast/strform_parser.h"
#include "ast/variable_table.h"
#include "constant_table.h"
#include "position_state.h"
#include "variable_storage.h"

// ---------------------------------------------------------------------------
// 装载收尾 1/2/3 号 pass 的实现（从 era_parse_table.cpp 整体搬出）。
//
// 搬家原则：逐字搬运 —— 不改逻辑、不改常量、不改诊断文案、不合并步骤、
// 不重排循环。唯一的变化是数据入口：解析表的成员 -> LoadContext 字段。
// ---------------------------------------------------------------------------
namespace loadpass {
namespace {

// 并行化开关：任务数 >1 且线程池 >1 时启用（==1 时顺序执行，避免自锁 ——
// 绑定/校验在调用方线程（装载收尾）执行，blockingMap 会再切子任务）。
inline bool canParallelize(int n) {
    return n > 1 && QThreadPool::globalInstance()->maxThreadCount() > 1;
}

// 「逐脚本并行」的阈值：与 parse_checks.cpp 的 kMinScriptsForParallel
// **同名同值**（那边有完整理由：脚本少时调度 + 归并开销大于检查本身，
// 调试器还要能一路跟进去）。真实工程远在这条线之上（eraTW 2260 个脚本）；
// 线程池只有 1 个线程时并行也没有意义，同样直跑串行。
constexpr int kMinScriptsForParallel = 4;
}  // namespace

// ---------------------------------------------------------------------------
// 收尾各段的「逐脚本并行」驱动 —— 本文件唯一一份（2/6 的四段与 3/6 共用）
//
// 与 parse_checks.cpp 的 runPerScript 同形（那边驱动 4/5/6 号 pass）：
//   序幕（本线程）：脚本名 -> std::sort（QString::compare 序）-> 预解析
//     ScriptData* —— 任务里只剩纯指针访问，不必各自去查同一个 QHash；
//   任务（线程池）：每个任务**一个**脚本 + 一个**本任务独占**的
//     ParseDiagnostics（不许跨任务共享同一个 sink）；
//   归并（本线程）：blockingMapped 保持输入顺序返回，按**脚本名序**逐条 add 回
//     调用方给的 pass sink；sortForOutput 仍是「同排序键的重复诊断」的最后兜底。
//
// fn 的形参是 const LoadContext& —— 任务里的 ctx 一律收窄成只读视图，写操作
// 只能落到**自己的脚本**与**自己的 sink**；共享只读表（variables / functions /
// constantTable / evaluator / storage）结构上就写不进去。
//
// 排序的用途与那边相同：QHash 迭代序随进程变化，若按完成顺序归并，诊断的
// 可见顺序还会随线程调度抖动 —— 排一次名字让归并顺序只由输入决定。
// ---------------------------------------------------------------------------
template <class Fn>
void runPerScript(LoadContext& ctx, ParseDiagnostics& diagnostics, Fn&& fn) {
    QStringList names = ctx.scripts.keys();
    std::sort(names.begin(), names.end());

    QList<ScriptData*> scripts;
    scripts.reserve(names.size());
    for (const QString& name : names) {
        const auto it = ctx.scripts.find(name);
        if (it != ctx.scripts.end()) scripts.append(&it.value());
    }

    // 串行分支也用同一个签名：只读视图 + 本线程的 sink（就是调用方给的 sink）。
    const LoadContext& view = ctx;
    if (scripts.size() < kMinScriptsForParallel
        || QThreadPool::globalInstance()->maxThreadCount() <= 1) {
        for (ScriptData* sd : scripts) fn(view, *sd, diagnostics);
        return;
    }

    const auto locals = QtConcurrent::blockingMapped(scripts, [&fn, &view](ScriptData* sd) {
        ParseDiagnostics local;   // **本任务独占**，不与任何线程共享
        fn(view, *sd, local);
        return local;
    });
    for (const ParseDiagnostics& local : locals)
        for (const ParseDiagnostic& d : local.all()) diagnostics.add(d);
}

// ---------------------------------------------------------------------------
// 表达式解析（装载期唯一流水线）
// ---------------------------------------------------------------------------

// 装载期常量求值的**唯一**入口（构建期定型与 3/6 校验共用这一个）。
//   * 求值用**运行期同一个** ExpressionEvaluator（装载期只算一次，运行期不再算）；
//   * 作用域是调用方显式给的「这一行所属函数」，不回查装载线程当前位置；
//   * `node.constantIndex.isValid()` = 构建期已用**同一个**求值器、同一作用域算过
//     （唯一写入点 VariableTable::walkApply）。直接读那个值，不再求第二次 ——
//     「一次构建，AST 即终态」：校验趟只读字段，不重新判、不重新算。
// 返回**无效 QVariant** = 求值失败（除零/溢出/未定义常量…）。
QVariant constantValueAt(const LoadContext& ctx, const ExpressionNode& node,
                         const QString& scope) {
    if (node.constantIndex.isValid()) return QVariant(node.constantIndex.value);
    if (!ctx.evaluator || !ctx.storage) return {};
    return ctx.evaluator->evaluate(node, ctx.storage, ctx.gameBaseData,
                                   eravar::internName(scope));
}

// 下标常量求值器：交付给 VariableTable::applyTypes 的那一个回调（只做门控 +
// 作用域绑定 + 取整，求值本身走上一条唯一入口）。
//   * 常量 provider 未安装（scripts 还没登记完 #DIM CONST）时不注入 ——
//     字段保持 Unknown，由收尾定型那趟（constProvidersReady 之后）再写。
VariableTable::ConstantIndexEvaluator constantIndexEvaluator(const LoadContext& ctx,
                                                             const QString& scope) {
    if (!ctx.constProvidersReady || !ctx.evaluator || !ctx.storage) return {};
    return [ctx, scope](const ExpressionNode& node) -> std::optional<qint64> {
        const QVariant v = constantValueAt(ctx, node, scope);
        if (!v.isValid()) return std::nullopt;
        bool ok = false;
        const qint64 iv = v.toLongLong(&ok);
        if (!ok) return std::nullopt;
        return iv;
    };
}

namespace {
// 用户函数表查询（与原成员实现的同一判据：大写键）。
const UserFunctionInfo* userFunction(const QHash<QString, UserFunctionInfo>& functions,
                                     const QString& name) {
    auto it = functions.constFind(name.toUpper());
    return it == functions.constEnd() ? nullptr : &it.value();
}
}  // namespace

// One function-binding contract for finalized scripts and dynamic expressions.
// Call after variable typing; loading repeats it after all declarations settle.
void bindExpressionFunctions(const LoadContext& ctx, ExpressionNode& ast) {
    // 与解析期同一判据（era_parse_table.cpp:userCallReturnType）：
    // 用户函数优先，但无 #FUNCTION 时不覆盖同名内置函数。
    const auto userType = [ctx](const QString& name) -> OperandType {
        return userCallReturnType(ctx.functions, name);
    };

    const auto resolveNode = [ctx, &userType](ExpressionNode& node) {
        if (node.kind() != NodeKind::Function) return;
        auto& fn = static_cast<FunctionNode&>(node);
        fn.literalRegex.reset();
        fn.setReferenceArguments({});
        fn.setUserFunction(false);
        fn.setBuiltinIndex(-1);
        fn.setExtensionSpec(nullptr);

        const FunctionResolution res = resolveFunctionCall(fn.name(), userType);
        if (res.isUserFunction) {
            fn.setUserFunction(true);
            fn.setValueType(res.returnType);
            // 强类型：按声明的形参类型逐个校验实参（复刻 C# UserDefinedMethodTerm.Create）
            const UserFunctionDecl* decl = userFunction(ctx.functions, fn.name().toUpper());
            if (decl) {
                fn.setArityError(checkUserCallArgs(*decl, fn, true));
            } else {
                fn.setArityError(QString());
            }
        } else if (res.isBuiltin) {
            if (res.extensionSpec) fn.setExtensionSpec(res.extensionSpec);
            else fn.setBuiltinIndex(res.builtinIndex);
            fn.setValueType(resolvedFunctionReturnType(res, fn.arguments()));
            if (const BuiltinFunctionSpec* spec = fn.builtinSpec()) {
                fn.setArityError(validateBuiltinCall(*spec, fn.arguments(), &fn));
                if ((spec->op == BuiltinOp::StrCount || spec->op == BuiltinOp::Replace)
                    && fn.arguments().size() > 1 && !fn.isArgOmitted(1)) {
                    const auto& pattern = fn.arguments().at(1);
                    if (pattern && pattern->kind() == NodeKind::Literal && pattern->isString()
                        && !pattern->markupTemplate) {
                        fn.literalRegex = std::make_unique<QRegularExpression>(
                            static_cast<const LiteralNode&>(*pattern).strValue());
                        // Compile before publishing the bound AST. Invalid patterns retain runtime behavior.
                        (void)fn.literalRegex->isValid();
                    }
                }
            }
        } else if (const UserFunctionDecl* decl = userFunction(ctx.functions, fn.name().toUpper())) {
            // 有同名 @label 但既非内置也无 #FUNCTION：按宽容语义当作返回 Int 的用户函数
            // （eraTW 大量如此使用，实际可运行），但仍按声明的形参类型做校验。
            fn.setUserFunction(true);
            fn.setValueType(isKnown(decl->returnType) ? decl->returnType : OperandType::Int);
            fn.setArityError(checkUserCallArgs(*decl, fn, true));
        } else {
            fn.setValueType(OperandType::Unknown);
            fn.setArityError(QCoreApplication::translate("ParseDiagnostics", "未定义的函数 %1").arg(fn.name()));
        }
        if (fn.isUserFunction()) {
            const auto* decl = userFunction(ctx.functions, fn.name().toUpper());
            if (!decl) return;
            QList<bool> refs;
            for (int i = 0; i < decl->params.size(); ++i) {
                const auto& param = decl->params[i];
                refs.append(param.isReference);
            }
            fn.setReferenceArguments(refs);
        }
    };

    // 自底向上解析：`STRLENS(RAND(100))` 里内层 RAND 的返回类型必须先定下来，
    // 外层 STRLENS 才能校验实参类型（否则内层还停留在解析期的内置类型）。
    // walkExpression 是先序（父→子）；把节点收集后逆序应用即得 子→父 的求值顺序。
    // 例：A(B(C,D),E) 先序为 A,B,C,D,E，逆序 E,D,C,B,A —— 任一子节点都在其父之前。
    QList<ExpressionNode*> nodes;
    walkExpression(ast, [&nodes](ExpressionNode& n) { nodes.append(&n); });
    for (auto it = nodes.crbegin(); it != nodes.crend(); ++it) resolveNode(**it);

}

QSharedPointer<ExpressionNode> parseScopedExpression(const LoadContext& ctx, const QString& expr,
                                                     const QString& scope, bool quiet,
                                                     bool foldConstants) {
    const QString key = expr.trimmed();
    if (key.isEmpty()) {
        return nullptr;
    }

    ExpressionLexer lexer;
    const QList<ExpressionToken> tokens = lexer.tokenize(key, 1);
    if (tokens.isEmpty()) {
        return nullptr;
    }

    const bool ignoreTriples = ctx.evaluator && ctx.evaluator->ignoreTripleSymbols();
    ExpressionParser parser;
    parser.setIgnoreTripleSymbols(ignoreTriples);
    parser.setQuiet(quiet);
    parser.setVariableTypeProvider([ctx, scope](const QString& name) { return ctx.variables.typeOf(name, scope); });   // 赋值右值的临时解析：不刷「表达式语法错误」
    // 强类型：仅用户自定义函数由 Provider 决定；内置函数（内部命令）由
    // ExpressionParser 内部的 kBuiltinFunctions 目录解析（对齐 C# methodDic）。
    // 装载期间用户函数可能尚未 merge，markLoadComplete 会再统一重绑一次。
    parser.setFunctionTypeProvider([ctx](const QString& name) -> OperandType {
        // #FUNCTIONS -> Str；#FUNCTION -> Int；无 # 行的 @label 按 Int（宽容语义）。
        // 与内置函数同名的、无 #FUNCTION 的 @label **不覆盖**内置函数（见 userCallReturnType）。
        return userCallReturnType(ctx.functions, name);
    });

    // 格式化串：@"..." / \@...#...\@
    parser.setFormProvider([ctx, scope, ignoreTriples](const QString& text, bool yenAt) -> QSharedPointer<ExpressionNode> {
        const AstResolver resolve = [ctx, scope](const QString& e) {
            // Keep interpolated variable references intact. Folding a private CONST array
            // element here loses its scoped array identity; the runtime evaluator resolves
            // the same reference through the scoped VariableTable provider.
            return parseScopedExpression(ctx, e, scope, false, false);
        };
        if (yenAt) return StrFormParser::parseYenAt(text, resolve, ignoreTriples);
        return StrFormParser::parse(text, resolve, ignoreTriples);
    });
    if (ctx.constantTable) {
        const ConstantTable* ct = ctx.constantTable;
        parser.setConstantNameProvider([ct](const QString& var, const QString& name, int position, int count) {
            return ct->indexForVariable(var, name, position, count) >= 0;
        });
    }
    // `#DIM CONST NAME = value`：解析期折叠为字面量（与 CSV 常数名区分：这里返回**值**）。
    // 按 (名字, 作用域) 查常数表 —— 常数表本身按「归属作用域」分离（见
    // VariableTable），因此：
    //   * 函数内的私有常量只在本函数内折叠（C#：函数内 `#DIM CONST` 是该函数的
    //     私有常量，UserDefinedVariableData.Private）；
    //   * 本作用域的可写私有变量（`#DIM 色_RED7`）遮蔽别处的同名常量 ——
    //     否则会把这个可写变量的**左值**折成字面量（eraTW 的 CASINO 色_* 26 行
    //     就是这么整行报「赋值左值必须为有效变量项」并失效的）。
    // 运行期变量名解析（GETVAR 族）走 foldConstants=false：C# 的 ReduceExpressionTerm
    // 对常量也返回 VariableTerm，GETVAR 要能**识别**常量（见 runtimeVariableReference）。
    if (foldConstants) {
        const VariableTable* vt = &ctx.variables;
        parser.setConstantValueProvider([vt, scope](const QString& name) -> QVariant {
            return vt->constantValue(name, scope);
        });
    }
    QSharedPointer<ExpressionNode> ast = parser.parse(tokens);
    if (ast) {
        // 立即按变量表定型（新解析的 AST 也保持强类型）。**带形参表**：
        // 「变量分词」的描述符在这里就算 —— 收尾定型（applyVariableTypes）之后
        // 还有赋值 AST 重建等再解析路径，那些节点不会再回定型趟，
        // 形参名必须在此处就判成 Dynamic（否则形参读会被标成私有数组）。
        VariableTable::applyTypes(*ast, ctx.variables, scope,
                                  paramNamesOf(ctx.paramNames, scope),
                                  constantIndexEvaluator(ctx, scope));
    }
    if (ast) bindExpressionFunctions(ctx, *ast);
    PrintTemplateCompiler::prepare(ast);
    return ast;
}


QSharedPointer<ExpressionNode> expressionAstInScope(const LoadContext& ctx, const QString& expr,
                                                    const QString& scope, bool quiet) {
    return parseScopedExpression(ctx, expr, scope, quiet, /*foldConstants=*/true);
}



// 每函数的形参名集合（大写）。按需构建并缓存；失效点 = clear()/loadScript
//（新脚本可能带来新的 @label 形参）。「变量分词」的装载期解析与收尾定型共用。
// 收尾定型（applyVariableTypes）的并行趟开始前会先建全 —— 定型期间只读不插。
const QSet<QString>* paramNamesOf(const QHash<QString, QSet<QString>>& paramNames,
                                  const QString& scopeKey)
{
    // **只查不插**：并行装载的 worker（逐行解析表达式）与收尾定型趟
    //（按脚本并行）都会走到这里 —— 任何按需插入都是共享 QHash 上的竞态
    //（eraMegaten 2260 脚本并行装载实测崩溃）。集合只有一个写点：
    //   · loadScript 注册 @label 时（与 decl.params 同点、同线程纪律）。
    // 收尾定型前**不再**重建/补建（旧注释曾声称这里有一个「覆盖一切」的兜底
    // 构建，实际只有 finalizeBindings 给顶层空作用域补一个空集，别的键全靠装载期）。
    // miss（段未知/顶层空作用域）返回 nullptr —— 与「该段没有形参」等价。
    const auto it = paramNames.constFind(scopeKey);
    return it != paramNames.constEnd() ? &it.value() : nullptr;
}


// 用户函数在**表达式调用**里的返回类型；返回 Unknown 表示「按内置函数解析」。
//
// 对齐 C# IdentifierDictionary.GetFunctionMethod（装配顺序**无关**：标签表全局唯一，
// 装载完成后统一解析；重名标签在装载期另有告警）：
//   1) 用户 @label 优先于内置函数（methodDic）——所以同名时执行用户函数；
//   2) 但 1.721 起「#FUNCTION の無い関数は組み込み関数を上書きしない」：
//      没有 #FUNCTION/#FUNCTIONS 的同名 @label 只是普通流程函数，式子里的同名调用
//      仍走内置函数（C# 源码 'PANCTION.ERB 的 RAND とか'）。
//
// 本移植对「非内置名字 + 无 #FUNCTION 的 @label」保留宽容语义（eraTW 大量这样在式子里
// 调用普通标签，返回 Int）。此前该宽容语义也套用到了与内置函数同名的标签上
// （era_parse_table 侧一律返回 Int），而 erb_loader 侧的解析期类型表只收 #FUNCTION 标签
// ——同一个调用在「解析期」被当成内置函数、到 finalize 又被重绑成用户函数，
// 两步结论不一致。现在两处都走本函数。
OperandType userCallReturnType(const QHash<QString, UserFunctionInfo>& functions,
                        const QString& name) {
    const UserFunctionDecl* fn = userFunction(functions, name);
    if (!fn) return OperandType::Unknown;
    if (fn->isMethod) return isKnown(fn->returnType) ? fn->returnType : OperandType::Int;
    // 无 #FUNCTION：#FUNCTION が無い関数は組み込み関数を上書きしない
    // 内置表走 O(1) 索引；toStdString() 的堆分配只在「既非内置、又可能是扩展」
    // 时付（findExtensionFunction 的键类型是 std::string）。
    const QString upper = name.toUpper();
    if (builtinFunctionIndex(upper) >= 0) return OperandType::Unknown;
    if (findExtensionFunction(upper.toStdString()) != nullptr) return OperandType::Unknown;
    return OperandType::Int;
}

// ---------------------------------------------------------------------------
// 行/声明文本工具（装载期解析与收尾共用）
// ---------------------------------------------------------------------------

// 去掉指令行的 ';' 注释（尊重引号）；#DIM CONST X = 0 ;说明 需要它
QString stripDirectiveComment(const QString& text) {
    QChar quote;
    for (int i = 0; i < text.size(); ++i) {
        const QChar c = text.at(i);
        if (!quote.isNull()) {
            if (c == quote) quote = QChar();
            continue;
        }
        if (c == QLatin1Char('"') || c == QLatin1Char('\'')) { quote = c; continue; }
        if (c == QLatin1Char(';')) return text.left(i);
    }
    return text;
}


namespace {

// 变量名：与 #DIM 同一判据 —— 不以数字开头、除 '_' 外不含符号（CJK 亦可用）。
bool isVariableName(const QString& name) {
    if (name.isEmpty() || name.at(0).isDigit()) return false;
    for (const QChar c : name) {
        if (!(c.isLetterOrNumber() || c == QLatin1Char('_'))) return false;
    }
    return true;
}
}  // namespace



ScopedVarSpec parseScopedVarSpec(const QString& rawLine) {
    ScopedVarSpec spec;
    // 快路径：指令头必须是 VARI / VARS（不区分大小写），所以首字符必然是 V。
    // 普通指令行（占绝大多数）在这里就返回，省掉下面的 stripDirectiveComment /
    // trimmed / toUpper 三处按行分配 —— 本函数在装载期**按行**调用（声明扫描
    // 与 loadScript 的行循环各一遍），eraTW 2.1M 行实测这里曾是主要开销。
    // 判据没有第二份：能走到下面的仍由同一段代码判定。
    int lead = 0;
    while (lead < rawLine.size() && rawLine.at(lead).isSpace()) ++lead;
    if (lead >= rawLine.size()) return spec;
    const QChar initial = rawLine.at(lead);
    if (initial != QLatin1Char('v') && initial != QLatin1Char('V')) return spec;

    const QString text = stripDirectiveComment(rawLine).trimmed();
    int i = 0;
    while (i < text.size() && !text.at(i).isSpace()) ++i;
    const QString head = text.left(i).toUpper();
    if (head == QLatin1String("VARI")) spec.isStr = false;
    else if (head == QLatin1String("VARS")) spec.isStr = true;
    else return spec;

    const QString rest = text.mid(i).trimmed();
    if (rest.isEmpty()) return spec;

    // C# 用第一个 '=' 切成 左（名字+长度）/ 右（初值）；引号不参与切分
    //（字符串初值里的 '=' 必然落在最后一个引号之前，故与 C# 同结果）。
    QString left = rest;
    QString right;
    const int eq = rest.indexOf(QLatin1Char('='));
    if (eq >= 0) { left = rest.left(eq); right = rest.mid(eq + 1); }

    const QStringList parts = left.split(QLatin1Char(','));
    if (parts.isEmpty()) return spec;
    const QString name = parts.first().trimmed();
    if (!isVariableName(name)) return spec;
    spec.name = name;

    for (int k = 1; k < parts.size(); ++k) {
        const QString dim = parts.at(k).trimmed();
        bool isNumber = false;
        dim.toLongLong(&isNumber);   // 维度必须是整数字面量（C# int.Parse）
        // 解析失败时 C# 抛未受控的 FormatException（装载中止）。这里不登记
        // 该行（变量按未声明处理）—— 不静默造出一个维度错误的变量。
        if (!isNumber) return ScopedVarSpec();
        spec.lengths.append(dim);
    }

    // 只有「不带长度列表」时才解析初值（C#：leftSplit.Length > 1 走数组分支，
    // 该分支里 `= …` 被忽略）。
    if (parts.size() == 1 && !right.trimmed().isEmpty()) {
        if (spec.isStr) {
            const int a = right.indexOf(QLatin1Char('"'));
            const int b = right.lastIndexOf(QLatin1Char('"'));
            if (a >= 0 && b > a) { spec.init = right.mid(a + 1, b - a - 1); spec.hasInit = true; }
        } else {
            spec.init = right.trimmed();
            spec.hasInit = true;
        }
    }
    spec.ok = true;
    return spec;
}


bool isScopedVariableLine(const QString& rawLine) {
    return parseScopedVarSpec(rawLine).ok;
}

// ---------------------------------------------------------------------------
// 收尾写步骤的辅助（与旧实现逐字一致）
// ---------------------------------------------------------------------------
namespace {



// 把 #DIM/#DIMS 的初值写入存储（对齐 C#：全局变量装载时取初值；
// 函数私有变量每次进入函数时取初值）。ScriptRunner 在进入函数时选择
// 私有名字空间，因此同名数组的初值不会覆盖调用者。
void applyVariableDefaults(LoadContext& ctx, const QList<VariableDecl>& decls) {
    if (!ctx.storage) return;
    for (const VariableDecl& d : decls) {
        if (d.isConst || !d.isPrivate || d.isReference || d.isCharaData) continue;
        // 初值写进**声明自己的段**（私有名 = 该段的 FUNC\x1fNAME 槽），不再落到
        // 装载期「当前帧」这个不存在的概念上（旧写法在装载期 scope 恒为广域，
        // 于是私有声明在裸名下留下一份永远没人读的副本）。
        const eravar::ScopeId scope = d.scope == VarScope::Local ? eravar::internName(d.scopeKey)
                                                                : eravar::kGlobalScope;
        if (!d.lengths.isEmpty())
            ctx.storage->ensureArraySize(d.name, d.lengths.first(), d.type == OperandType::Str, scope);
        if (d.type == OperandType::Str) {
            for (int i = 0; i < d.defaultStr.size(); ++i)
                ctx.storage->setGlobalStr1D(d.name, i, d.defaultStr.at(i), scope);
        } else if (d.type == OperandType::Float) {
            for (int i = 0; i < d.defaultFloat.size(); ++i)
                ctx.storage->writeFloatByName(d.name, {i}, d.defaultFloat.at(i), scope);
        } else {
            for (int i = 0; i < d.defaultInt.size(); ++i) {
                ctx.storage->setGlobalInt1D(d.name, i, d.defaultInt.at(i), scope);
            }
        }
    }
}



// 多维数组（dimension >= 2）在装载期按声明乘积真实分配。
// 单维不经过这里（仍是 m_globalInt1D/m_globalStr1D 的轻量容器）。
// 形状/strides 由 VariableTable::resolveDimensions 一次算好；这里只把声明
// 视图装进存储层并分配。重复调用幂等（同一 storageKey 同形状）。
void installDeclaredMultiDimArrays(LoadContext& ctx) {
    if (!ctx.storage) return;
    const QList<VariableDecl>& decls = ctx.variables.declarationsRef();
    int installed = 0;
    for (const VariableDecl& d : decls) {
        if (d.isConst || d.isReference) continue;
        if (d.dimension < 2 || d.lengths.size() < 2 || d.elementCount <= 0) continue;
        // 与 restoreDeclaredDefaults / computeVariableAccess 同一个键构造点。
        const QString key = d.scope == VarScope::Local
            ? eravar::makePrivateStorageKey(d.scopeKey, d.name)
            : d.name.toUpper();
        // CHARADATA 的元素在角色存储里（每个角色一份），这里只登记形状：
        // VARSIZE / 尺寸口径读的是**同一份**形状，而不是第二个声明视图。
        // key 是存储键（私有名 = 复合键）：键自足，不经作用域解析。
        ctx.storage->installMultiDimArray(ctx.storage->resolvedStorageName(key, eravar::kGlobalScope),
                                         d.lengths, d.strides, d.type == OperandType::Str,
                                         /*allocate=*/!d.isCharaData,
                                         /*floatArray=*/d.type == OperandType::Float);
        ++installed;
    }
    qInfo().noquote() << "[parse] 多维数组安装:" << installed << "个声明，扁平分配"
                      << ctx.storage->multiDimAllocatedElements() << "个元素 /"
                      << (ctx.storage->multiDimAllocatedBytes() / 1024) << "KiB";
}

void applyGlobalVariableDefaults(LoadContext& ctx) {
    for (const VariableDecl& d : ctx.variables.declarations()) {
        if (d.scope != VarScope::Global || d.isConst) continue;
        applyVariableDefaults(ctx, {d});
    }
}



void resolveUserFunctionTypes(LoadContext& ctx) {
    for (auto it = ctx.functions.begin(); it != ctx.functions.end(); ++it) {
        UserFunctionDecl& decl = it.value();
        if (!decl.isMethod || !isKnown(decl.returnType)) {
            decl.returnType = OperandType::Int;
        }
        for (UserParamDecl& p : decl.params) {
            switch (p.target) {
            case UserParamTarget::Arg:
                p.type = OperandType::Int;
                break;
            case UserParamTarget::Args:
                p.type = OperandType::Str;
                break;
            case UserParamTarget::LocalVar: {
                // 形参所属私有变量的声明按**段身份**查（与运行期 bindArguments
                // 同一个键；函数名只是展示/事件事实）。
                const QString& scopeKey = decl.scopeKey;
                const VariableDecl* variable = ctx.variables.find(p.varName, scopeKey);
                const OperandType t = variable ? variable->type
                                               : ctx.variables.typeOf(p.varName, scopeKey);
                if (isKnown(t)) {
                    p.type = t;
                    p.typeKnown = true;   // 私有变量由 #DIM/#DIMS 定类型
                    p.isReference = variable && (variable->isReference || variable->isReferenceByName);
                    p.isReferenceByName = variable && variable->isReferenceByName;
                    p.referenceDimension = variable ? variable->dimension : 0;
                    p.hasImplicitDefault = variable && variable->isPrivate;
                } else {
                    p.type = OperandType::Int;   // 绑定按整数槽处理，但不参与类型校验
                    p.typeKnown = false;
                }
                break;
            }
            case UserParamTarget::Unknown:
            default:
                if (!isKnown(p.type)) p.type = OperandType::Int;
                break;
            }
        }
    }
}



// 收尾 2/6 第 1 段：只补**构建期无法定型**的那几类行的收尾结算
// （FORM 的收尾编译需要本行作用域的私有字符串类型 / CASE 臂）。
// 构建期已定型的行一律不重解（收尾只扫描未定型项，见各分支的门控）。
// **逐脚本**：只写本脚本的行（含 mutable 的 caseCache / extras）与本任务独占的
// sink；ctx 是只读视图（variables 查类型 / evaluator 读配置 / constantTable 折叠）。
void applyStringAssignmentsInScript(const LoadContext& ctx, ScriptData& script,
                                    ParseDiagnostics& sink) {
    const bool ignoreTriples = ctx.evaluator && ctx.evaluator->ignoreTripleSymbols();
    // FORM 里的插值表达式也要用**行的作用域**解析：否则 `%PNAME%`（函数内私有
    // 字符串变量）会按无作用域解析失败，整行报「字符串赋值FORM无效」。
    // 数字字面量去重键属于**本次运行**（这个脚本任务）：跨行重复的位置只报一次，
    // 不读共享容器（见 diagnoseIntegerLiterals）。
    QSet<QString> reportedNumbers;
    // HTML_PRINT 的**静态**实参（整条写链在装载期就是一张 FORM/PLUS 树）在构建期
    // 就已分词：`line.printTemplate` 就是最终字符串的 IR，结构问题
    // （`UnexpectedCloseTag` / `UnclosedTag`）是**静态事实**，可以在装载期报。
    // 动态值（`+=` 拼接、函数返回、读档恢复）不在此列 —— 那时只有打印期拿得到最终
    // 字符串（C# 也正是打印时抛 UnexpectedCloseTag，HtmlManager.cs:906-910），
    // 见 ExecutionEngine::reportMarkupProblems。
    const auto reportMarkupProblems = [&sink](const LogicalLine& l) {
        if (!l.printTemplate || l.printTemplate->problems.isEmpty()) return;
        if (l.functionName != QLatin1String("HTML_PRINT")
            && l.functionName != QLatin1String("HTML_PRINT_ISLAND")) return;
        if (!PrintTemplateCompiler::isFullyLiteral(*l.printTemplate)) return;
        for (const QString& problem : l.printTemplate->problems)
            sink.add(DiagSeverity::Warning, DiagCode::kArgCheck,
                     l.position.filename, l.position.lineNumber, l.position.column, 0, problem, l.raw);
    };
    for (LogicalLine& line : script.lines) {
        // 已定型的模板直接检查，未定型的先重建再检查。每行只检查最终模板一次。
        if (!line.needsCompletion || line.kind != LineKind::Instruction) {
            reportMarkupProblems(line);
            continue;
        }
        const QString owner = line.scopeKey;
        // &line 是每行局部量、&sink 是本任务独占的 sink —— 两者都不会跨任务。
        const AstResolver resolve = [ctx, owner, &line, &sink, &reportedNumbers](const QString& e) {
            diagnoseIntegerLiterals(e, line.position.filename, line.position.lineNumber,
                line.position.column + qMax(0, int(line.raw.indexOf(e))), sink, reportedNumbers);
            return expressionAstInScope(ctx, e, owner);
        };
        // FORM construction may need private string types unavailable in a worker.
        // Recompile the source in its owner scope while compilation is permitted.
        if (line.assignOperator.isEmpty() && (line.raw.contains("@\"")
            || AstBuilder::printInfo(line.functionName).mode == AstBuilder::PrintArgMode::FormStr
            || line.argument.kind == ArgKind::FormStr)) {
            const auto compiled = AstBuilder::build(line.raw, line.position, resolve, resolve,
                                                    nullptr, {}, {}, ignoreTriples);
            line.arguments = compiled.arguments;
            line.condition = compiled.condition;
            line.printTemplate = compiled.printTemplate;
            ArgumentParser::build(line);
        }
        reportMarkupProblems(line);
        if (line.argument.kind == ArgKind::Case) {
            line.caseCache.clear();
            AstBuilder::buildCaseClauses(line, resolve);
        }
        // 字符串赋值（`=` 且左值是字符串）的 FORM **在构建期就已编译**
        // （AstBuilder::build 按 declaredType 判定），这里只补一条诊断：构建期
        // FORM 解析失败的行（AST 为空）—— 不重解、不重建。
        // C# 两个赋值运算符的 RHS 语义不同：
        //   =  : 字符串变量吃整段原文当 StrForm（文本 + {expr}/%expr% 插值）；
        //   '= : 表达式形式，保留普通表达式 AST（不在此分支）。
        if (line.assignOperator != QLatin1String("=")) continue;
        if (line.arguments.size() != 2) continue;
        const Operand& dest = line.arguments[0];
        const Operand& value = line.arguments[1];
        if (value.ast) continue;
        const QString varName = VariableTable::baseName(dest.raw);
        if (varName.isEmpty()) continue;
        if (ctx.variables.typeOf(varName, line.scopeKey) != OperandType::Str) continue;
        const QString error = QCoreApplication::translate("ParseDiagnostics", "字符串赋值FORM无效");
        line.argument.typeOk = false;
        line.argument.typeError = error;
        line.isError = true;
        line.mutableErrMes() = error;
        sink.addRejectLine(DiagSeverity::Error, DiagCode::kArgCheck,
            line.position.filename, line.position.lineNumber, line.position.column, 0, error);
    }
}




void applyVariableTypes(LoadContext& ctx) {
    // 2) 各行实际引用的 AST（并行装载时 worker 的 AST 不在主缓存中）。
    //    **按脚本并行**：函数名全局唯一（一个函数体只在一个脚本里），
    //    VariableTable::applyTypes 取的是 const 变量表（只读），
    //    ArgumentParser::build 只改传入的行 —— 无共享写。
    //    eraTW 实测这一步 ~5s（2.2M 行），是 markLoadComplete 的最大热点。
    //
    //    **就地定型**：不再克隆「定型副本」再换指针。打印模板的分词片段
    //（CompiledPrintTemplatePart::expression / attributes / rawParts）与行实参
    //    指向的是**同一批 AST 节点**，就地改类型即同时生效；因此收尾既不需要
    //    克隆整棵树，也不需要再对模板递归重绑。
    QList<ScriptData*> scripts;
    scripts.reserve(ctx.scripts.size());
    for (auto it = ctx.scripts.begin(); it != ctx.scripts.end(); ++it) {
        scripts.append(&it.value());
    }

    // 形参名集合在 loadScript 注册函数时已同点建好（append-only）；这里只对
    // **顶层空作用域**补一个空集合（函数外没有形参），并行定型趟从此只读。
    ctx.paramNames.insert(QString(), {});

    const auto processScript = [ctx](ScriptData* sd) {
        // 同一节点可能被多行/多片段引用（模板分词、DEFAULT 列表…）：每个作用域
        // 只定型一次（与旧「按 ownerFunction 建缓存」等价）。行按所属函数连续存放，
        // 因此只在作用域切换时查表，避免逐行 toUpper + 哈希。
        QHash<QString, QSet<const ExpressionNode*>> typed;
        QSet<const ExpressionNode*>* seen = nullptr;
        const QSet<QString>* paramNames = nullptr;
        QString scope;
        for (LogicalLine& line : sd->lines) {
            if (!seen || line.scopeKey != scope) {
                scope = line.scopeKey;
                seen = &typed[scope];
                // 形参名表按**段身份**（与私有域、AST 定型同一个键）。
                paramNames = paramNamesOf(ctx.paramNames, line.scopeKey);
            }
            const auto bind = [ctx, seen, &scope, paramNames](QSharedPointer<ExpressionNode>& ast) {
                if (!ast || seen->contains(ast.data())) return;
                seen->insert(ast.data());
                // 定型与「下标常量值」同趟写完（唯一写入点）：常量下标在这里
                // 算一次，3/6 与 6/6 之后只读 ExpressionNode::constantIndex。
                VariableTable::applyTypes(*ast, ctx.variables, scope, paramNames,
                                          constantIndexEvaluator(ctx, scope));
                PrintTemplateCompiler::prepare(ast);
            };
            for (auto& op : line.arguments) bind(op.ast);
            // 条件 AST：needsScope 必须与 accessKind 同趟算出（唯一写入点，
            // 运行期只读）。条件节点按行独立解析，不与实参/模板共享；这里
            // 不走 seen 早退 —— 即便共享，重走一趟也只是幂等重写
            // accessKind/constantIndex，代价是一棵条件树。
            line.conditionNeedsScope = false;
            if (line.condition) {
                seen->insert(line.condition.data());
                VariableTable::applyTypes(*line.condition, ctx.variables, scope, paramNames,
                                          constantIndexEvaluator(ctx, scope),
                                          &line.conditionNeedsScope);
                PrintTemplateCompiler::prepare(line.condition);
            }
            // 先查空再取可写引用：mutableColumnDefaults() 会懒建 extras，
            // 若无条件调用，每行都会分配一份 LineExtras（2.11M 行 ≈ 236 MB），
            // 把这次瘦身全部抵消掉。columnDefaults 在 eraTW 上是 0 行。
            if (!line.columnDefaults().isEmpty()) {
                for (auto& ast : line.mutableColumnDefaults()) bind(ast);
            }
            ArgumentParser::build(line);
            // 赋值右值清单（`X = a, b, c` 的分项 AST，诊断/校验用）也是**成品**：
            // 与实参同一趟定型（此前由已删的「赋值 AST 重建」段各自 parse 时定型；
            // 那段删掉后这里必须补上 —— 否则 dimension/readOnly/characterData
            // 不会写进节点，REF 实参校验会把整数组实参误判成标量）。
            for (auto& ast : line.assignmentAsts) bind(ast);
            // line.printTemplate（PRINT/PRINTFORM/PRINTS 的分词）无需单独处理：
            // 其片段表达式就是上面这批已被就地定型的节点。
        }
    };
    if (canParallelize(scripts.size())) {
        QtConcurrent::blockingMap(scripts, processScript);
    } else {
        for (ScriptData* sd : scripts) processScript(sd);
    }
}



// ---------------------------------------------------------------------------
// 函数调用重绑 + 校验（对齐 C# IdentifierDictionary.GetFunctionMethod）
//
// 把每个 FunctionNode 重新解析为 内置函数 / 用户自定义函数 / 未定义函数，
// 并用最终（就地定型后）的实参 AST 复刻 C# FunctionMethod.CheckArgumentType()。
// 必须在**全部**脚本的变量类型定稿之后进行（跨文件前向引用此刻才可解析）。
// ---------------------------------------------------------------------------
void resolveFunctionNodes(LoadContext& ctx) {
    const auto resolveAst = [&ctx](const QSharedPointer<ExpressionNode>& ast) {
        if (ast) bindExpressionFunctions(ctx, *ast);
    };

    // Each worker binds only its own script against the finalized declarations.
    QList<QPair<QString, ScriptData*>> scripts;
    scripts.reserve(ctx.scripts.size());
    for (auto it = ctx.scripts.begin(); it != ctx.scripts.end(); ++it) {
        scripts.append({it.key(), &it.value()});
    }

    const ScriptView view{&ctx.scripts, &ctx.labelIndex};
    const auto& functions = std::as_const(ctx.functions);
    const auto processScript = [&resolveAst, &view, &functions](const QPair<QString, ScriptData*>& script) {
        const auto& [lineScript, sd] = script;
        for (LogicalLine& line : sd->lines) {
            for (const Operand& op : line.arguments) resolveAst(op.ast);
            for (const auto& ast : line.assignmentAsts) resolveAst(ast);
            for (const auto& e : line.argument.exprs) resolveAst(e);
            for (const Operand& c : line.argument.cases) resolveAst(c.ast);
            resolveAst(line.condition);
            switch (line.runnerInstruction) {
            case RunnerInstruction::CALL:
            case RunnerInstruction::TRYCALL:
            case RunnerInstruction::TRYCCALL:
            case RunnerInstruction::JUMP:
            case RunnerInstruction::TRYJUMP:
            case RunnerInstruction::TRYCJUMP: {
                const QString name = line.arguments.isEmpty() ? QString()
                    : line.arguments.first().raw.toUpper();
                const auto callee = functions.constFind(name);
                if (callee != functions.constEnd() || line.staticCallee()) {
                    line.ensureExtras().staticCallee = callee != functions.constEnd()
                        ? &callee.value() : nullptr;
                }
                line.staticCallBound = true;
                break;
            }
            case RunnerInstruction::GOTO:
            case RunnerInstruction::TRYGOTO:
            case RunnerInstruction::TRYCGOTO: {
                const QString label = position::normalizeGotoLabel(line.arguments.isEmpty() ? QString()
                    : line.arguments.first().raw);
                const LabelRef* target = label.isEmpty() ? nullptr
                    : position::firstGotoLabel(view, label, lineScript, line.segmentStart);
                line.staticGotoLine = target ? target->line : -1;
                break;
            }
            default:
                break;
            }
        }
    };
    if (canParallelize(scripts.size())) {
        QtConcurrent::blockingMap(scripts, processScript);
    } else {
        for (const auto& script : scripts) processScript(script);
    }
}



void installPrivateScopes(LoadContext& ctx) {
    if (!ctx.storage) return;
    // 前置条件（可观察，不只是注释）：声明定稿（resolveGlobalDeclarations 里的
    // resolveDimensions）之后才能安装 —— 未定稿就安装会把错的维数/名字表固化。
    Q_ASSERT_X(ctx.declarationsResolved, "installPrivateScopes",
               "private name table installed before declarations were finalized");
    ctx.storage->installPrivateScopeTable(ctx.variables.buildPrivateNameTable());
    // `#DIM DYNAMIC` 私有变量：装载期把「哪些私有变量每次 CALL 都要重新分配、
    // 各自的声明初值/元素数」固定成表（对齐 C# LogicalLine.AddPrivateVariable
    // 记下的 hasPrivDynamicVar + Private*VariableToken.ScopeIn）。
    // 运行期 enterCall/returnFromCall 只查表，不再重新扫描声明。
    ctx.storage->installDynamicPrivateVars(ctx.variables.declarationsRef());
}



}  // namespace

void resolveGlobalDeclarations(LoadContext& ctx) {
    // ---- 常量/维数求值器（幂等，首次调用时设置） ----
    if (ctx.evaluator && !ctx.constProvidersReady) {
        ctx.constProvidersReady = true;
        const VariableTable* vt = &ctx.variables;
        // 表达式型常量的键 = 「归属作用域 ✕ 名字」：广域常量（owner 空）与同名的
        // 私有常量必须分开存放，否则一个函数里的 `#DIM CONST X = 1` 会盖住另一个
        // 函数里的 `#DIM CONST X = 2`。
        // 唯一复合键构造点（空 owner -> "\x1fNAME"，与旧形态逐字节相同）
        const auto constKey = [](const QString& owner, const QString& name) {
            return eravar::makePrivateStorageKey(owner, name);
        };
        const auto constOwnerOf = [vt](const VariableDecl& d) -> QString {
            return (d.scope == VarScope::Global) ? QString() : d.scopeKey;
        };
        QHash<QString, QList<QSharedPointer<ExpressionNode>>> constantNodes;
        for (const auto& declaration : vt->declarations()) {
            if (!declaration.isConst) continue;
            const QString owner = constOwnerOf(declaration);
            const QString key = constKey(owner, declaration.name);
            if (constantNodes.contains(key)) continue;
            // 表达式按**声明它的函数**作用域解析（私有常量只在该函数内可见）
            for (const auto& source : vt->constExprs(declaration.name, owner))
                constantNodes[key].append(expressionAstInScope(ctx, source, owner));
        }
        // 惰性常量表达式缓存（`#DIM CONST OBJ_ID_LAST = 人物数量上限`）
        //   LazyConst = 逐元素的求值结果（标量常量就是单元素）
        using LazyConst = QList<QVariant>;
        auto lazyConst = QSharedPointer<QHash<QString, LazyConst>>::create();
        auto lazyDepth = QSharedPointer<int>::create(0);
        // 求值并缓存某个常量声明的全部元素；返回 nullptr 表示「不是表达式型常量」。
        // 定位顺序与 VariableTable 的常数查询一致：先 scope 归属，再广域。
        const auto lazyConstValues = [ctx, constantNodes, constKey, lazyConst, lazyDepth](
                                         const QString& name, const QString& scope)
            -> QSharedPointer<LazyConst> {
            QString key = constKey(scope, name);
            if (!constantNodes.contains(key)) key = constKey(QString(), name);
            if (!constantNodes.contains(key)) return QSharedPointer<LazyConst>();
            const auto cached = lazyConst->constFind(key);
            if (cached != lazyConst->constEnd())
                return QSharedPointer<LazyConst>::create(cached.value());
            const auto exprs = constantNodes.value(key);
            if (exprs.isEmpty() || !ctx.evaluator) return QSharedPointer<LazyConst>();
            if (*lazyDepth >= 16) return QSharedPointer<LazyConst>();   // 循环定义保护
            ++*lazyDepth;
            LazyConst values;
            values.reserve(exprs.size());
            const eravar::ScopeId exprScope = eravar::internName(scope);
            for (const auto& ast : exprs) {
                values.append(ast ? ctx.evaluator->evaluate(*ast, ctx.storage, ctx.gameBaseData, exprScope)
                                  : QVariant());
            }
            --*lazyDepth;
            lazyConst->insert(key, values);
            return QSharedPointer<LazyConst>::create(values);
        };
        // 常数求值的作用域 = **求值调用方给出的 scope**（evaluate() 的第四参数）。
        // 回调不再自行推导作用域：装载期求值（#DIM 维数、惰性常量）必须用
        // 「这行所属函数」，运行期必须用「当前活动函数」—— 两者都只由调用方知道，
        // 与解析表此刻停在哪个脚本/行无关（那在装载期是入口点或上一轮运行
        // 留下的位置，会静默取到别的函数的同名私有常量）。
        // 惰性常量的 key 仍按作用域区分（广域 / 各函数私有各自一份）。
        const auto evalLazyConst = [lazyConstValues](const QString& name, const QString& scope,
                                                     int index, QVariant& out) -> bool {
            const QSharedPointer<LazyConst> values = lazyConstValues(name, scope);
            if (!values || values->isEmpty()) return false;
            const int i = (index < 0) ? 0 : index;
            out = values->value(i < values->size() ? i : 0);
            return true;
        };
        // ScopeId -> 作用域名（VariableTable 的常数查询键 = 大写函数名；0 = 广域）。
        // nameOf 在大写登记表里查一次，与本改动前「每次回调查脚本表 + 取行的
        // ownerFunction」相比，热路径上少一次 QString 哈希 + 行访问。
        ctx.evaluator->setConstProvider([vt, evalLazyConst](
                                            const QString& name, eravar::ScopeId scope,
                                            QVariant& out) -> bool {
            const QString& owner = eravar::nameOf(scope);
            qint64 iv = 0;
            if (vt->constInt(name, iv, owner)) { out = QVariant::fromValue<qint64>(iv); return true; }
            QString sv;
            if (vt->constStr(name, sv, owner)) { out = QVariant(sv); return true; }
            return evalLazyConst(name, owner, 0, out);
        });
        // 常数数组（`#DIM CONST X, N = …`）：先判名（避免下标副作用被求两遍）
        ctx.evaluator->setConstArrayChecker([vt](const QString& name,
                                                 eravar::ScopeId scope) -> bool {
            const QString& owner = eravar::nameOf(scope);
            return vt->resolveNamedArraySize(name, owner) > 0;
        });
        ctx.evaluator->setConstArraySizeProvider([vt](const QString& name,
                                                      eravar::ScopeId scope) -> int {
            const QString& owner = eravar::nameOf(scope);
            return vt->resolveNamedArraySize(name, owner);
        });
        ctx.evaluator->setConstArrayProvider([vt, evalLazyConst](
                                                 const QString& name, int index,
                                                 eravar::ScopeId scope, QVariant& out) -> bool {
            const QString& owner = eravar::nameOf(scope);
            if (vt->resolveNamedElement(name, index, vt->typeOf(name, owner), out, owner))
                return true;
            return evalLazyConst(name, owner, index, out);
        });
        ctx.variables.setDimEvaluator([ctx](const QString& expr, const QString& scope) -> qint64 {
            if (!ctx.evaluator) return 0;
            const auto ast = expressionAstInScope(ctx, expr, scope);
            const QVariant v = ast ? ctx.evaluator->evaluate(*ast, ctx.storage, ctx.gameBaseData,
                                                          eravar::internName(scope))
                                   : QVariant();
            return v.isValid() ? v.toLongLong() : 0;
        });
    }

    // ---- 维数/默认值/函数类型（全局：需要全部声明/常量就绪） ----
    ctx.variables.resolveDimensions();
    installDeclaredMultiDimArrays(ctx);
    applyGlobalVariableDefaults(ctx);
    resolveUserFunctionTypes(ctx);
    ctx.declarationsResolved = true;   // 声明定稿：installPrivateScopes 的前置条件
}



namespace {
// 这些指令的**第一个操作数**是「目标名」（@函数名 / $标签名），不是表达式：
// C# 走标签解析路径（ReduceLabelName 之类），不经 GetVariableToken，因此不参与
// 「变量作用域」判定。`GOTO SKIP` 里的 SKIP 是 `$SKIP` 标签 —— 若按变量判定，
// eraTW 会把 67 处 `GOTO <标签>` 全报成「变量未定义」（SKIP/END/FINISH/… 恰好
// 也是别处的私有变量名）。
bool firstArgumentIsTargetName(RunnerInstruction instruction) {
    switch (instruction) {
    case RunnerInstruction::GOTO:
    case RunnerInstruction::GOTOFORM:
    case RunnerInstruction::CALLEVENT:
    case RunnerInstruction::TRYCALLEVENT:
    case RunnerInstruction::CALL:
    case RunnerInstruction::TRYCALL:
    case RunnerInstruction::CALLFORM:
    case RunnerInstruction::TRYCALLFORM:
    case RunnerInstruction::TRYCCALL:
    case RunnerInstruction::TRYCCALLFORM:
    case RunnerInstruction::CALLF:
    case RunnerInstruction::TRYCALLF:
    case RunnerInstruction::CALLFORMF:
    case RunnerInstruction::TRYCALLFORMF:
    case RunnerInstruction::JUMP:
    case RunnerInstruction::TRYJUMP:
    case RunnerInstruction::JUMPFORM:
    case RunnerInstruction::TRYJUMPFORM:
    case RunnerInstruction::TRYGOTO:
    case RunnerInstruction::TRYGOTOFORM:
    case RunnerInstruction::TRYCJUMP:
    case RunnerInstruction::TRYCJUMPFORM:
    case RunnerInstruction::TRYCGOTO:
    case RunnerInstruction::TRYCGOTOFORM:
        return true;
    default:
        return false;
    }
}
}  // namespace



// 校验告警收集器：按脚本并行时每脚本各持一个，随后**按脚本顺序**合并。
//   warnings : 告警文本，保持脚本内产生顺序；
//   keys     : 与 warnings 一一对应；非空 = 该告警的「去重 key」
//              （同一函数表达式跨行共享时只报一次），空串 = 不去重（结构告警）；
//   seen     : 本脚本内去重（跨脚本去重在有序合并阶段再统一做）。
struct WarningCollector {
    QList<QString> warnings;
    QList<QString> keys;
    QList<const LogicalLine*> sources;
    QSet<QString> seen;
};


// 收集一个 AST 里的函数调用告警（内置函数参数不符 / 未定义的函数）。
// 同一位置的重复 AST 引用去重；其它行/文件保留各自的诊断。
// 纯函数：只读 AST，结果写入 out —— 可在线程池上按脚本并行调用。
void collectFunctionWarnings(const QSharedPointer<ExpressionNode>& ast,
                             const ScriptPosition& position, WarningCollector& out,
                             const ParseDiagnostics& sink) {
    if (!ast) return;
    walkExpression(*ast, [&out, &position, &sink](ExpressionNode& node) {
        // 三元分支类型：对齐 C# OperatorMethodManager.ReduceTernaryTerm —— 只允许
        // (long,long,long) 与 (long,string,string)，其余抛 CodeEE
        //「三項演算子の使用法が不正です」（解析期 CodeEE 由 ParserMediator 收成告警）。
        if (node.kind() == NodeKind::If) {
            const auto& ifn = static_cast<const IfNode&>(node);
            const OperandType ct = ifn.condition() ? ifn.condition()->valueType() : OperandType::Unknown;
            const OperandType tt = ifn.thenExpr() ? ifn.thenExpr()->valueType() : OperandType::Unknown;
            const OperandType et = ifn.elseExpr() ? ifn.elseExpr()->valueType() : OperandType::Unknown;
            const bool condBad = isKnown(ct) && ct != OperandType::Int;
            const bool branchBad = isKnown(tt) && isKnown(et)
                                   && (tt != et || (tt != OperandType::Int && tt != OperandType::Str));
            if (condBad || branchBad) {
                const QString err = QCoreApplication::translate("ParseDiagnostics", 
                    "三目运算符用法不正确"
                    "（条件须为整数；真/假分支须同为整数或同为字符串）");
                const QString key = position.toString() + QStringLiteral("\x1fternary\x1f") + err;
                if (!out.seen.contains(key)) {
                    out.seen.insert(key);
                    out.warnings.append(QStringLiteral("%1 [%2]").arg(err, node.toString()));
                    out.keys.append(key);
                }
            }
        }
        if (node.kind() != NodeKind::Function) return;
        const auto& fn = static_cast<const FunctionNode&>(node);
        const QString& err = fn.arityError();
        if (err.isEmpty() || sink.hasRejectFact(position.filename, position.lineNumber, err)) return;
        const QString key = position.toString() + QLatin1Char('\x1f') + fn.name().toUpper() + QLatin1Char('\x1f') + err;
        if (out.seen.contains(key)) return;
        out.seen.insert(key);
        out.warnings.append(QStringLiteral("%1 [%2]").arg(err, fn.toString()));
        out.keys.append(key);
    });
}



// 逐脚本参数校验（收尾步骤 3 的第二半）。
//
// 旧形状是「自建脚本列表 -> 并行 -> 有序归并 + **全局** seen 去重」的一整步；
// 现在驱动归 finalizeValidation（它与逐行校验共处**同一个任务**、按脚本名序
// 归并），这里只剩**一个**脚本的循环，诊断写进调用方给的 sink（本任务独占）。
//
// 去重仍然做，但 `seen` 变成脚本内局部量：键 = position.toString()（含**文件名**）
// + 消息，不同脚本的文件名不同 -> 跨脚本永远撞不上键，因此「脚本内去重」对同一份
// 输入与原来的「全局去重」逐条等价（脚本内仍是首次出现优先）。
void validateArguments(QList<LogicalLine>& lines, ParseDiagnostics& sink) {
    WarningCollector out;
    for (LogicalLine& line : lines) {
        if (line.kind != LineKind::Instruction) continue;
        const qsizetype before = out.warnings.size();
        const QString semanticError = !line.argument.typeOk ? line.argument.typeError : QString();
        // ArgumentParser::build 重算 kind/params/exprs（按最终变量类型）。赋值右值
        // 的 AST 无需再 prepare —— applyVariableTypes（收尾第 3 步）已对全体
        // assignmentAsts 调过一次，finalizeBindings 重建的那些也由
        // expressionAstInScope 在解析时 prepare。
        ArgumentParser::build(line);
        if (!semanticError.isEmpty()) {
            line.argument.typeOk = false;
            line.argument.typeError = semanticError;
            line.isError = true;
            line.mutableErrMes() = semanticError;
        }
        if (line.argument.hasError()
            && (line.functionName == QLatin1String("REF")
                || line.functionName == QLatin1String("REFBYNAME"))) {
            line.isError = true;
            line.mutableErrMes() = line.argument.typeError;
            sink.addRejectLine(DiagSeverity::Error, DiagCode::kArgCheck,
                line.position.filename, line.position.lineNumber, line.position.column, 0,
                line.argument.typeError);
        }
        if (line.argument.hasError()
            // 同一行、同一事实只报一次：本行若已有一条 A 级拒绝诊断（RejectLine），
            // 且其文本与当前 typeError 逐字相同，这条结构告警就只是它的**镜像**
            // ——"%1 (%2)" 多带的只是原文后缀，事实（哪一行、为什么）完全一样，
            // 上游已经说过。判定是查 ParseDiagnostics 的拒绝事实登记表（见
            // hasRejectFact），不是在这里猜文本。
            // 只设 typeError 而不产拒绝诊断的两类（复合赋值不允许列表 /
            // 不能赋值 const）没有登记，因此照常从这里输出。
            && !sink.hasRejectFact(line.position.filename, line.position.lineNumber,
                                   line.argument.typeError)) {
            // 结构告警：不参与去重（与串行版一致，key 留空）
            out.warnings.append(QStringLiteral("%1 (%2)")
                                    .arg(line.argument.typeError, line.raw.trimmed()));
            out.keys.append(QString());
        }
        const ScriptPosition& pos = line.position;

        // 注：CALL 语句**不做**实参类型校验 —— 对齐 C#（SP_CALL_ArgumentBuilder 不调用
        // ConvertArg，实参按「实际类型」装进 Transporter 后由被调函数自行解释）。
        // 强类型校验只发生在「式中调用」NAME(args) 处（见 resolveFunctionNodes）。

        // 函数调用（内部命令/内置函数）参数校验告警
        collectFunctionWarnings(line.condition, pos, out, sink);
        for (const Operand& op : line.arguments) {
            collectFunctionWarnings(op.ast, pos, out, sink);
        }
        for (const auto& e : line.argument.exprs) {
            collectFunctionWarnings(e, pos, out, sink);
        }
        for (const Operand& c : line.argument.cases) {
            collectFunctionWarnings(c.ast, pos, out, sink);
        }
        for (qsizetype i = before; i < out.warnings.size(); ++i)
            out.sources.append(&line);
    }
    // 脚本内有序去重后写 sink：只有第一次出现的 key 会被保留。
    QSet<QString> seen;
    for (int i = 0; i < out.warnings.size(); ++i) {
        const QString& key = out.keys.at(i);
        if (!key.isEmpty()) {
            if (seen.contains(key)) continue;
            seen.insert(key);
        }
        const LogicalLine& line = *out.sources.at(i);
        sink.add(DiagSeverity::Warning, DiagCode::kArgCheck,
                 line.position.filename, line.position.lineNumber, line.position.column, 0,
                 out.warnings.at(i), key.isEmpty() ? QString() : line.raw);
    }
}


void finalizeLabelIndex(LoadContext& ctx) {
    // 全序在这一处、这一刻（装载收尾 1/6）固化，此后运行期只读、不重建：
    //   脚本名 QString::compare 升序 -> 同脚本内行号升序（labelRefLess）。
    // 三个消费者（CALL/JUMP 解析、GOTO 解析、入口点挑选）都取「第一条」，
    // 所以排序完成后重名的答案就唯一了 —— 与装载顺序（并行、不确定）无关。
    // 全部标签（@ + $）一次排序是毫秒级。
    for (auto it = ctx.labelIndex.begin(); it != ctx.labelIndex.end(); ++it) {
        QList<LabelRef>& list = it.value();
        std::sort(list.begin(), list.end(), labelRefLess);
    }
}



void resolveGlobalDeclarationsStep(LoadContext& ctx, ParseDiagnostics& diagnostics) {
    // 本步目前不产诊断（只写变量表/求值器/标签索引）。参数是 pass 契约的一部分：
    // 将来要报错时直接写这里（驱动端负责盖章与切片替换，本函数不碰 origin）。
    (void)diagnostics;
    // 收尾步骤 1：全局声明定稿 + 全局标签索引排序固化（顺序不可交换）。
    resolveGlobalDeclarations(ctx);   // 声明预登记后 #FUNCTION 表才随 loadScript 补齐，此处再结算一次
    finalizeLabelIndex(ctx);          // 全局标签索引排序固化（labels()/resolveCallableLabel 依赖）
}




// 全体脚本绑定（一趟）：字符串赋值诊断 → 变量类型就地定型 → 函数调用解析。
// 要求 resolveGlobalDeclarations() 已就绪（变量维数与函数类型已定）。
//
// 三段之间各有一条 barrier，顺序不可交换（1→2→3），段内**逐脚本并行**
// （runPerScript：排序序幕 + 每脚本一个任务 + 按脚本名序归并）。
//
// 曾经在这里的「FUNC 重编译」与「赋值 AST 重建」两段已删除：它们都是**二次构建**
// ——把构建期已经解过的行（FUNC 实参、赋值右值清单）按最终声明表再解一遍。
// 现在这两类 AST 在构建期就用**带折叠的 resolver**（AstBuilder 的 foldedResolve）
// 解完，与收尾那一趟逐节点相同（五语料逐节点比对 0 差异），所以收尾只判不重建。
// 剩下的 1 号段只做一件事：为「字符串赋值的 FORM 在构建期解析失败」补诊断。
void finalizeBindings(LoadContext& ctx, ParseDiagnostics& diagnostics) {
    QElapsedTimer step;
    step.start();
    runPerScript(ctx, diagnostics, applyStringAssignmentsInScript);
    qCDebug(eraTrace).noquote() << "[parse] 2/6 子步 1/3 字符串赋值诊断:" << step.elapsed() << "ms";

    step.restart();
    applyVariableTypes(ctx);
    qCDebug(eraTrace).noquote() << "[parse] 2/6 子步 2/3 变量类型回填:" << step.elapsed() << "ms";

    step.restart();
    resolveFunctionNodes(ctx);
    qCDebug(eraTrace).noquote() << "[parse] 2/6 子步 3/3 函数调用解析:" << step.elapsed() << "ms";

    // 收尾的最后一步：私有名表（「每个函数有哪些私有变量、存储键是什么」）
    // 由声明一次性建好并装进存储层 —— 此刻声明（resolveGlobalDeclarations）
    // 与类型回填都已完成，名表是静态事实。依赖前四段的结果，故**串行**收尾。
    step.restart();
    installPrivateScopes(ctx);
    qCDebug(eraTrace).noquote() << "[parse] 2/6 末尾 私有名表安装:" << step.elapsed() << "ms";
}



// 收尾步骤 3 的第一半（原 finalizeValidation 的逐行循环体，逐字搬运）：
// 只写 `script` 的行与调用方给的 sink —— 因此可以被线程池按脚本并行调用。
namespace {

void validateScriptLines(const LoadContext& ctx, QList<LogicalLine>& lines, ParseDiagnostics& sink) {
    const bool ignoreTriples = ctx.evaluator && ctx.evaluator->ignoreTripleSymbols();
    // C# IdentifierDictionary.ThrowException reports an unknown variable while the
    // expression is reduced. Static unknown names reject the line at load time;
    // names classified as genuinely dynamic remain on the runtime path.
    const auto isBuiltinRuntimeName = [](const QString& name) {
        const QString upper = name.toUpper();
        // Command-specific enum words are tokenized as identifiers by the shared
        // expression parser (C# ArgumentBuilder handles them before reduction).
        return upper == QLatin1String("FORWARD")
            || upper == QLatin1String("BACK")
            || upper.startsWith(QLatin1String("EMUERA."))
            || upper.startsWith(QLatin1String("EMUERA_"));
    };
    // 命令把实参当「资源名/自由文本」用时，裸词是**字面量**而不是变量：
    // 引擎侧对裸词就是按原文取（PRINT_IMG 见 execution_engine.cpp:1185-1199，
    // SETBGIMAGE 族见 1133-1171 的 argText 回退）。静态诊断要是把这些裸词判成
    // 「未声明变量」，行会在加载期失效 —— 引擎明明能跑，诊断却把行杀掉，
    // 自相矛盾，而且外部游戏里 `SETBGIMAGE bg_room.png` 这种写法会整段失灵。
    // C# 树里没有 SETBGIMAGE 族（移植侧扩展）；PRINT_IMG 在 C# 会报
    // 「标识符未定义」，我们是**有意**改成按字面量的（同上注释），
    // 所以这里必须与引擎口径一致，而不是与 C# 一致。
    const auto isFreeTextArgCommand = [](const QString& cmd) {
        const QString upper = cmd.toUpper();
        return upper == QLatin1String("PRINT_IMG")
            || upper == QLatin1String("SETBGIMAGE")
            || upper == QLatin1String("REMOVEBGIMAGE")
            || upper == QLatin1String("CLEARBGIMAGE");
    };
    const auto reportUnknownIdentifiers = [&](LogicalLine& line,
                                               const QSet<QString>* paramNames) {
        QSet<QString> reportedOnLine;
        // 只有脚本级构建（BuiltScript）带有稳定的 lineIndex；直接手工构造
        // LogicalLine 的 C++ 单测属于 AST/运行期夹具，不代表 ERB 加载语义。
        if (!ctx.strictLoadDiagnostics || line.kind != LineKind::Instruction || line.lineIndex < 0) return;
        if (isFreeTextArgCommand(line.functionName)) return;
        const bool rawTextArgs = line.argument.kind == ArgKind::Raw
                              && line.assignOperator.isEmpty();
        const auto isStrForm = [](const QSharedPointer<ExpressionNode>& ast) {
            bool found = false;
            if (ast) {
                walkExpression(*ast, [&](ExpressionNode& node) {
                    if (node.kind() == NodeKind::StrForm) found = true;
                });
            }
            return found;
        };
        const auto reportUnknownName = [&](const QString& name) {
            const QString key = name.toUpper();
            if (name.isEmpty() || ctx.variables.typeOf(name, line.scopeKey) != OperandType::Unknown
                || ctx.variables.isPrivateOnlyName(name)
                || (paramNames && paramNames->contains(key))
                || isBuiltinRuntimeName(name) || reportedOnLine.contains(key)) return;
            reportedOnLine.insert(key);
            QString message = QCoreApplication::translate("ParseDiagnostics",
                "无法解析的标识符\"%1\"（未定义标识符；该行已失效）").arg(name);
            // Preserve the public FORM diagnostic wording used by group 64
            // and the isolated documentation fixtures, alongside the precise
            // identifier diagnostic and its declaration-site hint.
            if (AstBuilder::printInfo(line.functionName).mode == AstBuilder::PrintArgMode::FormStr
                || line.argument.kind == ArgKind::FormStr) {
                message += QCoreApplication::translate("ParseDiagnostics",
                    "；变量 %1 未声明").arg(name);
            }
            if (ctx.orphanDeclarationSites) {
                const QString site = ctx.orphanDeclarationSites->value(key);
                if (!site.isEmpty()) {
                    message += QCoreApplication::translate("ParseDiagnostics",
                        "；该名字曾在 %1 被顶层 #DIM 声明过，但按 C# 语义已忽略").arg(site);
                }
            }
            line.argument.typeOk = false;
            line.argument.typeError = message;
            line.isError = true;
            line.mutableErrMes() = message;
            sink.addRejectLine(DiagSeverity::Error, DiagCode::kIdentifierUndefined,
                line.position.filename, line.position.lineNumber, line.position.column, 0,
                message, line.raw);
        };
        const auto inspect = [&](const QSharedPointer<ExpressionNode>& ast) {
            if (!ast || (rawTextArgs && !isStrForm(ast))) return;
            // 只跳过变量的下标项：C# ExpressionParser.reduceIdentifier 在
            // ConstantData.isDefined(varCode, idStr) 成立时按字符串名归约
            //（ITEM:避孕套 / TALENT:NAME 之类），名字是否合法取决于 CSV/常量
            // 表在装载完成后的内容，静态诊断没有这张表。
            QSet<const ExpressionNode*> exemptNodes;
            walkExpression(*ast, [&](ExpressionNode& node) {
                if (node.kind() != NodeKind::Variable) return;
                for (const auto& index : static_cast<const VariableNode&>(node).indices()) {
                    if (!index) continue;
                    walkExpression(*index, [&](ExpressionNode& indexNode) {
                        exemptNodes.insert(&indexNode);
                    });
                }
            });
            walkExpression(*ast, [&](ExpressionNode& node) {
                if (exemptNodes.contains(&node) || node.kind() != NodeKind::Variable) return;
                const auto& var = static_cast<const VariableNode&>(node);
                if (var.accessKind == VariableNode::AccessKind::Dynamic) return;
                reportUnknownName(var.name());
            });
        };
        const auto inspectRawStrForm = [&](const QString& text) {
            // The AST may be absent when an unknown name makes a formatted
            // expression ill-typed. Recovery must still follow StrForm syntax:
            // escaped delimiters are text, and `{value,width,alignment}` has only
            // its first two fields as expressions. Scanning every identifier in
            // the source turns prose and RIGHT into false variables.
            ExpressionLexer lexer;
            const auto splitFields = [](const QString& body) {
                QList<QString> fields;
                int begin = 0;
                while (begin <= body.size()) {
                    const int comma = StrFormParser::findTopLevel(body, QLatin1Char(','), begin, -1);
                    if (comma < 0) { fields.append(body.mid(begin)); break; }
                    fields.append(body.mid(begin, comma - begin));
                    begin = comma + 1;
                }
                return fields;
            };
            const auto escapedAt = [](const QString& value, int index) {
                int slashes = 0;
                for (int i = index - 1; i >= 0 && value.at(i) == QLatin1Char('\\'); --i) ++slashes;
                return (slashes % 2) != 0;
            };
            const auto inspectExpression = [&](const QString& source) {
                const QString expression = source.trimmed();
                if (expression.isEmpty()) return;
                const QList<ExpressionToken> tokens = lexer.tokenize(expression, 1);
                for (int i = 0; i < tokens.size(); ++i) {
                    const ExpressionToken& token = tokens.at(i);
                    if (token.type() != TokenType::IDENTIFIER) continue;
                    const QString name = token.value();
                    if (i + 1 < tokens.size() && tokens.at(i + 1).type() == TokenType::LEFT_PAREN)
                        continue; // function name; its arguments are checked below
                    if (isBuiltinFunction(name.toStdString())) continue;
                    if (i > 0 && tokens.at(i - 1).type() == TokenType::COLON) {
                        // Every identifier after ':' is an index term of the
                        // preceding variable (`BASE:MASTER:体力`). The parser
                        // validates these nodes separately; treating them as
                        // top-level variables here falsely rejects dynamic
                        // character selectors and ConstantData names.
                        continue;
                    }
                    reportUnknownName(name);
                }
            };
            const auto inspectBody = [&](const QString& body) {
                const QList<QString> fields = splitFields(body);
                // Alignment is metadata, not an expression. Width is the only
                // optional expression after the value field.
                inspectExpression(fields.value(0));
                if (fields.size() > 1) inspectExpression(fields.at(1));
            };
            for (int i = 0; i < text.size(); ++i) {
                const QChar ch = text.at(i);
                if ((ch == QLatin1Char('%') || ch == QLatin1Char('{')) && !escapedAt(text, i)) {
                    const QChar close = ch == QLatin1Char('%') ? QLatin1Char('%') : QLatin1Char('}');
                    const int end = ch == QLatin1Char('%')
                        ? StrFormParser::findPercentEnd(text, i + 1)
                        : StrFormParser::findTopLevel(text, close, i + 1, -1);
                    if (end > i && !escapedAt(text, end)) {
                        inspectBody(text.mid(i + 1, end - i - 1));
                        i = end;
                    }
                }
            }
        };
        for (const auto& operand : line.arguments) inspect(operand.ast);
        for (const auto& ast : line.argument.exprs) inspect(ast);
        for (const auto& operand : line.argument.cases) inspect(operand.ast);
        if (line.printTemplate) {
            for (const auto& part : line.printTemplate->parts) {
                inspect(part.expression);
                for (const auto& ast : part.attributes) inspect(ast);
                for (const auto& ast : part.tagHoles) inspect(ast);
            }
            for (const auto& part : line.printTemplate->rawParts) {
                inspect(part.expression);
                inspect(part.width);
            }
        }
        inspect(line.condition);
        for (const auto& ast : line.assignmentAsts) inspect(ast);
        // Some loader paths retain the original FORM operand after ArgumentParser
        // rebuilds the typed argument list. Reparse that source with the final
        // scope so strict diagnostics cannot depend on which IR cache won.
        const bool formArgument = AstBuilder::printInfo(line.functionName).mode
                                      == AstBuilder::PrintArgMode::FormStr
                                  || line.argument.kind == ArgKind::FormStr;
        if (formArgument) {
            const auto resolveForm = [&ctx, &line](const QString& text) {
                return expressionAstInScope(ctx, text, line.scopeKey, true);
            };
            QString rawForm;
            if (!line.arguments.isEmpty()) {
                rawForm = line.arguments.first().raw;
            } else {
                int commandEnd = 0;
                while (commandEnd < line.raw.size() && !line.raw.at(commandEnd).isSpace()) ++commandEnd;
                rawForm = commandEnd < line.raw.size() ? line.raw.mid(commandEnd).trimmed() : QString();
            }
            inspect(StrFormParser::parse(rawForm, resolveForm, ignoreTriples));
            inspectRawStrForm(rawForm);
        }
    };
    // 数字字面量去重键属于**本次运行**（这个脚本任务）：见 diagnoseIntegerLiterals。
    QSet<QString> reportedNumbers;
    for (auto& line : lines) {
        line.conditionValidated = false;
        if (line.skipDebugExecution) continue;
        const QSet<QString>* lineParams = nullptr;
        if (!line.scopeKey.isEmpty()) lineParams = paramNamesOf(ctx.paramNames, line.scopeKey);
        reportUnknownIdentifiers(line, lineParams);
        // An undefined identifier is the root cause. Do not reinterpret its
        // placeholder Int node as a declared lvalue and emit a type mismatch.
        if (!line.assignOperator.isEmpty()
            && line.argument.typeError.contains(QStringLiteral("未定义标识符"))) continue;
        // 非指令行（空行/注释/# 预处理/@ 函数标签/$ 跳转标签/无法解析的行）在下面
        // **没有任何会命中的分支**：condition / columnDefaults 只在指令行有值，
        // functionName / assignOperator 只在指令行被赋值，标签行唯一的操作数是
        // Operand(labelName)（不带 AST），而 validate 拿到空 AST 立刻返回。
        // 直接跳过：省掉每行的 isScopedVariableLine（重新扫一遍 `VARI/VARS` 形态）
        // 与 isCallFamilyInstruction —— eraTW 实测 686,665/2.55M 行属于此类。
        if (line.kind != LineKind::Instruction) continue;
        // 指令的「变量槽」实参允许整数组出现（`VARSET 集合`、`CALL F(集合)`）：
        // 这些位置**不该**要求下标，否则 2 维以上数组会被误判「缺少参数或下标维数错误」
        // （eraTW 里 CALL 的 REF 实参 / VARSET 的整数组实参全是这种写法）。
        const ArgKind argKind = line.argument.kind;
        const bool varSlotArgs = argKind == ArgKind::Call || argKind == ArgKind::CallF
            || argKind == ArgKind::Var || argKind == ArgKind::VarSet
            || argKind == ArgKind::Swap || argKind == ArgKind::Bit
            || argKind == ArgKind::Power || argKind == ArgKind::GetInt
            || argKind == ArgKind::VarStr || argKind == ArgKind::ArrayControl
            || argKind == ArgKind::SortChara || argKind == ArgKind::ForNext
            // CALL 族全名单（TRYCALL/TRYCCALLFORM/JUMP/GOTO…）：规范表只登记了
            // 其中几个，其余按名字前缀回落 Raw —— 整数组实参（REF 形参的
            // `CALL F(WPN_MATERIAL_NEEDS)`，2 维声明）会被 requireIndices 误报
            // 「缺少参数或下标维数错误」。C# ConvertArg 对 REF 形参收的就是
            // **整数组变量**（eraTW/FL3.8 都这么写）。
            || AstBuilder::isCallFamilyInstruction(line.functionName)
            // VARI/VARS（声明型语句）：目标操作数是裸名字，维度由声明决定
            //（applyScopedVariableLine 重建后的 [目标, 初值] 同样不该查下标）。
            || isScopedVariableLine(line.raw);
        // 本行已经报过「跨函数引用私有变量」的名字（同一行会对共享 AST 走两遍）
        QSet<QString> reportedScopeNames;
        // 原始文本实参的语句（`ArgKind::Raw`：ALIGNMENT / SETCOLORBYNAME /
        // PRINTL / GOTO 标签 / NEXT …）在 C# 走 `STR_ArgumentBuilder`：
        // 实参整体是**字面字符串**（`st.Substring()` → `SingleTerm(rowStr)`），
        // 裸标识符不会被解析成变量 —— `ALIGNMENT LEFT` 的 LEFT 是关键字，
        // `SETCOLORBYNAME Red` 的 Red 是颜色名。构建期出于「未知裸标识符 =
        // 字符串」的宽容语义仍会把它折成 VariableNode，但那是**装饰**：
        // 运行期读的是 `operand.raw`（见 ExecutionEngine 的 ALIGNMENT 分支）。
        // 因此这类语句不能作为「跨函数引用私有变量」的判据 ——
        // 否则 eraMegaten 会多出 323 条假阳性（LEFT/RIGHT/Red/Blue 恰好在
        // PICTURE.ERB 里各有一条私有的 #DIMS 同名声明）。
        // 赋值语句（`=` 族）也登记成 Raw，但左右值是真表达式：那两条路径
        // 单独调用 validate（左值 / assignmentAsts），不受此开关影响。
        const bool rawTextArgs = argKind == ArgKind::Raw && line.assignOperator.isEmpty();
        const QString assignmentDest = line.arguments.size() == 2 ? line.arguments[0].raw : QString();
        const auto* assignmentDecl = assignmentDest.isEmpty() ? nullptr
            : ctx.variables.find(VariableTable::baseName(assignmentDest), line.scopeKey);
        if (!line.assignOperator.isEmpty() && assignmentDecl && assignmentDecl->isConst) {
            const QString message = QCoreApplication::translate("ParseDiagnostics", "不能赋值const变量");
            line.argument.typeOk = false;
            line.argument.typeError = message;
            line.isError = true;
            line.mutableErrMes() = message;
            sink.addRejectLine(DiagSeverity::Error, DiagCode::kArgCheck,
                line.position.filename, line.position.lineNumber, line.position.column, 0, message);
            continue;
        }
        if (line.functionName == QLatin1String("ARRAYCOPY") && line.arguments.size() >= 2) {
            const auto literalName = [](const Operand& operand) -> QString {
                if (!operand.ast || operand.ast->kind() != NodeKind::Literal
                    || operand.ast->valueType() != OperandType::Str) return {};
                return static_cast<const LiteralNode&>(*operand.ast).strValue().trimmed();
            };
            const QString sourceName = literalName(line.arguments.at(0));
            const QString targetName = literalName(line.arguments.at(1));
            const VariableDecl* sourceDecl = sourceName.isEmpty() ? nullptr
                : ctx.variables.find(sourceName, line.scopeKey);
            const VariableDecl* targetDecl = targetName.isEmpty() ? nullptr
                : ctx.variables.find(targetName, line.scopeKey);
            if (sourceDecl && targetDecl && sourceDecl->type != targetDecl->type) {
                const QString message = QCoreApplication::translate("ParseDiagnostics",
                    "ARRAYCOPY 源数组 %1 和目标数组 %2 的类型不一致").arg(sourceName, targetName);
                line.argument.typeOk = false;
                line.argument.typeError = message;
                line.isError = true;
                line.mutableErrMes() = message;
                sink.addRejectLine(DiagSeverity::Error, DiagCode::kArgCheck,
                    line.position.filename, line.position.lineNumber, line.position.column, 0, message);
                continue;
            }
            if (sourceDecl && targetDecl && sourceDecl->dimension != targetDecl->dimension) {
                const QString message = QCoreApplication::translate("ParseDiagnostics",
                    "ARRAYCOPY 源数组 %1 和目标数组 %2 的维度不一致").arg(sourceName, targetName);
                line.argument.typeOk = false;
                line.argument.typeError = message;
                line.isError = true;
                line.mutableErrMes() = message;
                sink.addRejectLine(DiagSeverity::Error, DiagCode::kArgCheck,
                    line.position.filename, line.position.lineNumber, line.position.column, 0, message);
                continue;
            }
        }
        const auto validate = [&](const QSharedPointer<ExpressionNode>& ast,
                                  bool requireIndices = true, bool* structurallyValid = nullptr) {
            // Keep the precise identifier diagnostic as the executable line error.
            // The same malformed AST may also yield a generic type error; that
            // secondary check must not overwrite the root cause.
            if (line.argument.typeError.contains(QStringLiteral("未定义标识符"))) return;
            if (!ast) return;
            ExpressionIssue issue = validateExpressionIssue(*ast, requireIndices);
            if (structurallyValid) *structurallyValid = issue.ok();
            QString error = issue.message;
            std::optional<indexbounds::Kind> issueKind = issue.indexKind;
            // Current C# VarsizeMethod validates the string argument's variable
            // identity in GetIntValue. Unknown literal names must remain executable
            // (including in uncalled functions), just like dynamic name strings.
            if (error.isEmpty() && ctx.evaluator && ctx.storage) {
                walkExpression(*ast, [&](ExpressionNode& n) {
                    if (!error.isEmpty() || n.kind() == NodeKind::Literal
                        || !indexbounds::isConstantSubtree(n)) return;
                    // 常量子树求值：唯一入口 constantValueAt。构建期已算过
                    // （constantIndex.isValid）的节点直接命中缓存，不再求第二次。
                    const QVariant v = constantValueAt(ctx, n, line.scopeKey);
                    if (v.isValid()) return;
                    // 常量求值失败的**原因**与 6/6 共用一份判定：
                    // 除/模 0 是可命名的运行期事实（index_bounds 的处置表
                    // 把它归 3/6、RejectLine）；其余原因保持原泛化文案。
                    if (indexbounds::hasConstantDivisionByZero(n)) {
                        error = indexbounds::divisionByZeroMessage();
                        issueKind = indexbounds::Kind::ConstantDivisionByZero;
                    } else {
                        error = QCoreApplication::translate("ParseDiagnostics", "装载期常量表达式求值失败");
                        issueKind.reset();
                    }
                });
            }
            // 作用域：名字只是**别的函数的私有变量/常量**时，在本函数里解析不到。
            // 对齐 C# IdentifierDictionary.ThrowException（privateDimList ->
            // IdentifierNotFoundCodeEE「変数"X"はこの関数中では定義されていません」）。
            // 此前这种引用会被「扁平常量表/私有变量泄漏」悄悄取值 —— eraTW 的
            // `@スロット配列_一覧`（CASINO_SLOT_HELP.ERB:732）读别的函数的
            // `#DIM CONST RD7` 就是这一类。
            bool scopeError = false;
            if (error.isEmpty() && !rawTextArgs) {
                walkExpression(*ast, [&](ExpressionNode& n) {
                    if (!error.isEmpty() || scopeError || n.kind() != NodeKind::Variable) return;
                    const auto& var = static_cast<const VariableNode&>(n);
                    if (isKnown(ctx.variables.typeOf(var.name(), line.scopeKey))) return;
                    if (!ctx.variables.isPrivateOnlyName(var.name())) return;
                    // 形参名（`@ASSERT_EQ(GOT, WANT, SNAME)` 的 GOT/WANT 是 ARG
                    // 的**别名**，不在变量表里）在本函数内是合法的。
                    if (const UserFunctionDecl* decl = userFunction(ctx.functions, line.ownerFunction.toUpper())) {
                        for (const UserParamDecl& p : decl->params) {
                            if (p.name.compare(var.name(), Qt::CaseInsensitive) == 0
                                || (!p.varName.isEmpty()
                                    && p.varName.compare(var.name(), Qt::CaseInsensitive) == 0))
                                return;
                        }
                    }
                    // 一行可能对同一棵 AST 走两遍（行实参 + 赋值右值 assignmentAsts
                    // 共享节点）—— 同一个名字只报一次，避免 LSP 出现重复标记。
                    const QString scopeKey = var.name().toUpper();
                    if (reportedScopeNames.contains(scopeKey)) return;
                    reportedScopeNames.insert(scopeKey);
                    error = QCoreApplication::translate("ParseDiagnostics",
                        "变量 %1 在本函数中未定义（它只是别的函数的私有变量；运行到该行会失败）")
                        .arg(var.name());
                    scopeError = true;
                    issueKind.reset();   // 作用域事实不属于下标处置表
                });
            }
            if (!error.isEmpty()) {
                // severity / effect 由 index_bounds 的处置表决定（数据）；非下标
                // 事实（类型/作用域/解析）沿用 Error + RejectLine。effect 在
                // 这里真正控制运行期事实：只有 RejectLine 才置 line.isError。
                DiagSeverity severity = DiagSeverity::Error;
                DiagEffect effect = DiagEffect::RejectLine;
                if (issueKind) {
                    const indexbounds::Policy& policy = indexbounds::issuePolicy(*issueKind);
                    severity = policy.severity;
                    effect = policy.effect;
                }
                if (effect == DiagEffect::RejectLine) {
                    line.argument.typeOk = false;
                    line.argument.typeError = error;
                    line.isError = true;
                    line.mutableErrMes() = error;
                }
                if (effect == DiagEffect::RejectLine
                    && sink.hasRejectFact(line.position.filename, line.position.lineNumber, error))
                    return;
                sink.add(severity,
                    scopeError ? DiagCode::kIdentifierScope : DiagCode::kArgCheck,
                    line.position.filename, line.position.lineNumber, line.position.column, 0, error,
                    line.raw, effect);
            }
        };
        // Increment/decrement statements have one LHS, unlike assignments.
        // 目标 AST 在构建期就用**与赋值左值同一套** resolver（带常量折叠、按本行
        // 所属段解析）解好（AstBuilder::build 的 foldedResolve），因此这里**只判不重解**：
        // 判定（是变量项 / 可写 / 非字符串）与重解那一趟逐节点相同的 AST 上做，
        // 答案不变，但不再有一次「按最终表再解一遍」的二次构建。
        if ((line.functionName == "++" || line.functionName == "--")
            && line.arguments.size() == 1) {
            auto& operand = line.arguments[0];
            // 数据门控：构建期产出的不是变量项（占位 resolver 折成了字面量 / 直接
            // loadScript 的无类型表路径 / 解析失败）⇒ 按最终声明表补解一次。
            // 合法目标在构建期必然是变量项，因此正常行一次也不重解。
            if (!operand.ast || operand.ast->kind() != NodeKind::Variable)
                operand.ast = expressionAstInScope(ctx, operand.raw, line.scopeKey, true);
            const bool ok = operand.ast && operand.ast->kind() == NodeKind::Variable
                && !static_cast<const VariableNode&>(*operand.ast).readOnly
                && operand.ast->valueType() != OperandType::Str;
            // 构建期 AST 已是成品；这里仍要**清掉**可能残留的错误状态
            // （typeOk/errMes），否则语义已判定正确的行会带着旧错误进入
            // validateArguments（此前是因为上面那次重解替换了陈旧 AST，现在
            // 陈旧 AST 本身已不存在，清状态因此只是幂等的收尾）。
            line.argument.typeOk = ok;
            line.argument.typeError.clear();
            line.isError = !ok;
            line.clearErrMes();
            if (!ok) {
                const QString error = QCoreApplication::translate("ParseDiagnostics",
                    "%1 的变量参数无法装载：%2 (%3)")
                    .arg(line.functionName, operand.raw, line.position.toString());
                line.argument.typeError = error;
                line.mutableErrMes() = error;
                sink.addRejectLine(DiagSeverity::Error, DiagCode::kArgCheck,
                    line.position.filename, line.position.lineNumber, line.position.column, 0, error);
            }
        }
        // ArgumentParser treats a FUNC name as a raw CALL identity; list
        // execution requires an AST for it just as for every actual argument.
        if (line.functionName == QLatin1String("FUNC")) {
            for (const auto& operand : line.arguments) {
                if (operand.ast) continue;
                const QString error = QCoreApplication::translate("ParseDiagnostics",
                    "%1 的参数缺少装载期 AST：%2").arg(line.functionName, operand.raw);
                line.argument.typeOk = false;
                line.argument.typeError = error;
                line.isError = true;
                line.mutableErrMes() = error;
                sink.addRejectLine(DiagSeverity::Error, DiagCode::kArgCheck,
                    line.position.filename, line.position.lineNumber, line.position.column, 0, error);
            }
        }
        if (const auto* spec = findExtensionFunction(line.functionName.toStdString());
            spec && !spec->argPattern.empty() && line.assignOperator.isEmpty()
            && !line.isFunctionCall) {
            const QString error = validateBuiltinCall(*spec, extensionStatementArguments(line));
            if (!error.isEmpty()) {
                line.argument.typeOk = false;
                line.argument.typeError = error;
                line.isError = true;
                line.mutableErrMes() = error;
                sink.addRejectLine(DiagSeverity::Error, DiagCode::kArgCheck,
                    line.position.filename, line.position.lineNumber, line.position.column, 0, error);
                continue;
            }
        }
        validate(line.condition, true, &line.conditionValidated);
        // DT_COLUMN_OPTIONS 的 DEFAULT 表达式（columnDefaults）是运行期求值的
        // 普通表达式，此前从不校验 —— 类型/边界问题同样应当装载期就报出来。
        for (const auto& ast : line.columnDefaults()) validate(ast);
        const bool skipTargetOperand = firstArgumentIsTargetName(line.runnerInstruction);
        for (int operandIndex = 0; operandIndex < line.arguments.size(); ++operandIndex) {
            const auto& operand = line.arguments.at(operandIndex);
            // 第一个操作数是跳转/调用目标名（函数名 / $标签）：不是表达式
            if (skipTargetOperand && operandIndex == 0) continue;
            // VARSIZE consumes only array identity; its indices (including
            // out-of-range constants) are ignored by the language command.
            if (line.functionName == QLatin1String("VARSIZE") && operand.ast
                && operand.ast->kind() == NodeKind::Variable) continue;
            validate(operand.ast, !varSlotArgs);
        }
        if (!line.assignOperator.isEmpty() && line.arguments.size() == 2) {
            const auto& dest = line.arguments[0].raw;
            const QString name = VariableTable::baseName(dest);
            const auto* decl = ctx.variables.find(name, line.scopeKey);
            // 左值 AST 在构建期就已完备（常量折叠 + 定型 + 函数解析）：装载器
            // 用声明表解析出的变量左值与收尾重解析逐节点相同（全语料 852,937
            // 行 0 差异），因此直接复用。
            // 兜底只留给「构建期拿到的不是变量项」的行（占位 resolver / 解析
            // 失败 / 常量左值）：这类行的 AST 来自**非声明表**的解析器，不能用
            // 它下最终诊断，仍按最终声明表重解析一次。合法左值必然是变量项，
            // 所以正常行一次也不重解析。
            QSharedPointer<ExpressionNode> target = line.arguments[0].ast;
            if (!target || target->kind() != NodeKind::Variable) {
                target = expressionAstInScope(ctx, dest, line.scopeKey, true);
                line.arguments[0].ast = target;
            }
            // 诊断带上**具体原因**（未定义变量 / 维数不符 / AST 解析失败）：
            // 只报「必须为有效变量项」时，eraTW 这种 10k 变量的工程无从下手。
            QString lvalueError;
            std::optional<indexbounds::Kind> lvalueKind;
            if (!target) {
                lvalueError = QCoreApplication::translate("ParseDiagnostics", "左值表达式解析失败");
            } else if (target->kind() != NodeKind::Variable) {
                lvalueError = QCoreApplication::translate("ParseDiagnostics", "左值不是变量项");
            } else {
                const ExpressionIssue issue = validateExpressionIssue(*target);
                lvalueError = issue.message;
                lvalueKind = issue.indexKind;
            }
            if (!lvalueError.isEmpty()) {
                const QString message = QCoreApplication::translate("ParseDiagnostics",
                    "赋值左值必须为有效变量项（%1：%2）").arg(dest.left(60), lvalueError);
                DiagSeverity severity = DiagSeverity::Error;
                DiagEffect effect = DiagEffect::RejectLine;
                if (lvalueKind) {
                    const indexbounds::Policy& policy = indexbounds::issuePolicy(*lvalueKind);
                    severity = policy.severity;
                    effect = policy.effect;
                }
                if (effect == DiagEffect::RejectLine) {
                    line.argument.typeOk = false;
                    line.argument.typeError = message;
                    line.isError = true;
                    line.mutableErrMes() = message;
                }
                sink.add(severity, DiagCode::kArgCheck,
                    line.position.filename, line.position.lineNumber, line.position.column, 0,
                    message, QString(), effect);
            }
            const bool rawForm = line.assignOperator == "=" && ctx.variables.typeOf(name, line.scopeKey) == OperandType::Str;
            if (!rawForm) {
                const auto values = AstBuilder::assignmentValues(line.arguments[1].raw);
                for (int valueIndex = 0; valueIndex < values.size(); ++valueIndex) {
                    const auto& text = values[valueIndex];
                    diagnoseIntegerLiterals(text, line.position.filename, line.position.lineNumber,
                        line.position.column + qMax(0, int(line.raw.indexOf(text))), sink,
                        reportedNumbers);
                    const auto& ast = line.assignmentAsts[valueIndex];
                    if (ast) {
                        validate(ast);
                        if (target && isNumeric(target->valueType())
                            && ast->valueType() == OperandType::Str) {
                            const QString message = QCoreApplication::translate("ParseDiagnostics",
                                "赋值左值 %1 的类型为 Int，右值为字符串")
                                .arg(dest);
                            line.argument.typeOk = false;
                            line.argument.typeError = message;
                            line.isError = true;
                            line.mutableErrMes() = message;
                            sink.addRejectLine(DiagSeverity::Error, DiagCode::kArgCheck,
                                line.position.filename, line.position.lineNumber,
                                line.position.column, 0, message);
                        }
                    }
                    else {
                        line.argument.typeOk = false;
                        line.argument.typeError = QCoreApplication::translate("ParseDiagnostics", "赋值右值无法解析或包含空项");
                        line.isError = true;
                        line.mutableErrMes() = line.argument.typeError;
                        sink.addRejectLine(DiagSeverity::Error, DiagCode::kArgCheck,
                            line.position.filename, line.position.lineNumber, line.position.column, 0,
                            line.argument.typeError);
                    }
                }
                if (values.size() > 1 && line.assignOperator != "=" && line.assignOperator != "'=") {
                    line.argument.typeOk = false;
                    line.argument.typeError = QCoreApplication::translate("ParseDiagnostics", "复合赋值不允许列表");
                    line.isError = true;
                    line.mutableErrMes() = line.argument.typeError;
                }
            }
            if (decl && decl->isConst) {
                line.argument.typeOk = false;
                line.argument.typeError = QCoreApplication::translate("ParseDiagnostics", "不能赋值const变量");
                line.isError = true;
                line.mutableErrMes() = line.argument.typeError;
            }
        }
    }
}

}  // namespace

// Shared line validation; callers own the lines and the diagnostic sink.
void validateLines(const LoadContext& ctx, QList<LogicalLine>& lines, ParseDiagnostics& diagnostics) {
    validateScriptLines(ctx, lines, diagnostics);
    validateArguments(lines, diagnostics);
}

// 全体脚本校验：产出诊断（错误 + 告警）。必须在全部脚本**绑定**完成后统一执行，
// 否则跨文件前向引用会被误报「未定义的函数」。只在 markLoadComplete 调用一次。
// 参数/类型校验必须在「变量类型已就地定型」之后：否则 LFONTS 之类用户 #DIMS 变量
// 在解析期还是默认的 Int，会误报「需要字符串表达式，实得 Int」。
//
// ---------------------------------------------------------------------------
// 收尾步骤 3：全体脚本参数/类型校验（只产诊断，不改跨脚本状态）
//
// **逐脚本并行**，驱动方式与 parse_checks.cpp 的 runPerScript() 同一套：
//   序幕（本线程）：取脚本名 -> 排序（QString::compare 序）-> 预解析 ScriptData*
//     指针 —— 任务里只剩纯指针访问，不必各自去 constFind 同一个 QHash。
//   任务（线程池）：validateScriptLines + validateArguments **按原顺序**跑完
//     **同一个**脚本。两步之间有脚本内顺序依赖（validateArguments 读刚写的
//     line.argument.typeOk 与 line.arguments[0].ast），因此必须待在同一个任务里。
//     诊断写进本任务独占的 ParseDiagnostics（不与任何线程共享）。
//   归并（本线程）：blockingMapped 保持输入顺序返回，按**脚本名序**逐条 add 回
//     调用方给的 pass sink（本次运行独占）。sortForOutput 仍是「同排序键的
//     重复诊断」的最后兜底。
//
// 跨脚本依赖：**没有** —— 两步只读 ctx.variables / ctx.functions /
// ctx.constantTable / ctx.evaluator / ctx.storage（pass 1/2 已定型的只读表），
// 写的是自己那个 ScriptData 的行。eravar::internName 内部有 std::mutex
//（name_interner.cpp），是唯一的全局串行点。
//
// 并行粒度刻意停在「一个 pass 内」：pass 之间仍顺序执行（pass 表、gate、
// phaseAfter 一个都不动）。
// ---------------------------------------------------------------------------

// 驱动 = 本文件顶部的 runPerScript（阈值 kMinScriptsForParallel 也共用那一份）：
// 一个任务跑完**同一个**脚本的两步 —— 两步之间有脚本内顺序依赖
//（validateArguments 读刚写的 line.argument.typeOk 与 line.arguments[0].ast），
// 因此不能拆成两个任务。
void finalizeValidation(LoadContext& ctx, ParseDiagnostics& diagnostics) {
    runPerScript(ctx, diagnostics, [](const LoadContext& view, ScriptData& sd, ParseDiagnostics& sink) {
        validateLines(view, sd.lines, sink);
        // Only build a lookup if every reachable clause is a literal equality.
        // Dynamic expressions and ranges must still run in their original order.
        for (auto it = sd.ifBranches.cbegin(); it != sd.ifBranches.cend(); ++it) {
            LogicalLine& opener = sd.lines[it.key()];
            if (opener.runnerInstruction != RunnerInstruction::SelectCase) continue;
            if (opener.literalSelect()) {
                opener.ensureExtras().literalSelectTargets.clear();
                opener.ensureExtras().literalSelectDefault = -1;
            }
            if (it.value().size() < 8 || opener.jumpTo < 0) continue;
            QHash<QString, int> targets;
            int defaultLine = opener.jumpTo;
            bool allLiteral = true;
            for (const int branch : it.value()) {
                const LogicalLine& arm = sd.lines.at(branch);
                if (arm.runnerInstruction == RunnerInstruction::CaseElse) {
                    defaultLine = branch + 1;
                    break;
                }
                if (!arm.caseCacheReady) {
                    allLiteral = false;
                    break;
                }
                for (const CaseClause& clause : arm.caseCache) {
                    if (!clause.isSimpleStr) {
                        allLiteral = false;
                        break;
                    }
                    if (!targets.contains(clause.strLiteral))
                        targets.insert(clause.strLiteral, branch + 1);
                }
                if (!allLiteral) break;
            }
            if (allLiteral) {
                auto& select = opener.ensureExtras();
                select.literalSelectTargets = std::move(targets);
                select.literalSelectDefault = defaultLine;
            }
        }
    });
}


}  // namespace loadpass
