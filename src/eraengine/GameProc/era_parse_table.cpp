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
#include "era_parse_table.h"
#include <QCoreApplication>
#include "parse_checks.h"   // 收尾步骤 4/5/6 的自由函数实现（只读 IR 视图）
#include "load_passes.h"    // 收尾步骤 1/2/3 的自由函数实现（可写 IR 视图 = LoadContext）
#include "declaration_scan.h"   // 声明扫描（唯一判据）/ 登记的唯一实现
#include "jump_markings.h"  // 标记区：跳转表的构建（输入只有 ScriptData）
#include "position_state.h" // 位置区：执行位置 + 调用栈的状态转移（自由函数）
#include "process_state.h"
#include "eraengine_log.h"   // eraTrace（逐文件高频日志）
#include "variable_storage.h"
#include "execution_engine.h"
#include "ast/expression_lexer.h"
#include "ast/expression_parser.h"
#include "ast/function_types.h"
#include "ast/index_bounds.h"
#include "ast/system_variables.h"
#include "ast/strform_parser.h"
#include "ast/print_template.h"
#include "constant_table.h"
#include "user_defined_variable_data.h"
#include <exception>
#include <limits>
#include <optional>
#include "ast/name_interner.h"
#include "ast/expression_ast.h"
#include "ast/argument_parser.h"
#include "ast/ast_builder.h"
#include "ast/expression_evaluator.h"
#include <QDebug>
#include <QElapsedTimer>
#include <QSet>
#include <algorithm>
#include <utility>
#include <QtConcurrent/QtConcurrent>
#include <QThreadPool>


EraParseTable::EraParseTable(ProcessState* state, ExecutionEngine* execEngine, QObject* parent)
    : QObject(parent)
    // 表的初始化顺序必须跟声明顺序一致（-Werror=reorder）：m_loadPasses 在
    // 私有段里声明在 m_state / m_executionEngine 之前。建表只捕获 this，
    // 不读任何成员，因此此时构造未完成也安全。
    , m_loadPasses(makeLoadPasses(*this))
    , m_state(state)
    , m_executionEngine(execEngine)
{
}

EraParseTable::EraParseTable(ProcessState* state, QObject* parent)
    : EraParseTable(state, nullptr, parent)
{
}

EraParseTable::~EraParseTable() = default;

bool EraParseTable::ignoreTripleSymbols() const {
    return m_evaluator && m_evaluator->ignoreTripleSymbols();
}

void EraParseTable::setVariableStorage(VariableStorage* storage) {
    m_variableStorage = storage;
}

void EraParseTable::setExpressionEvaluator(ExpressionEvaluator* evaluator) {
    m_evaluator = evaluator;
    // 失效点⑤：ignoreTripleSymbols() 由求值器提供，是 StrForm 解析的输入。
    invalidateRuntimeRefCache();
    if (!evaluator) return;
    evaluator->setVariableDimProvider([this](const QString& name) {
        const auto* line = lineAt(m_position.script, m_position.line);
        const auto* decl = m_variables.find(name, line ? line->scopeKey : QString());
        return decl ? decl->dimension : 1;
    });
}

// EXISTVAR 的查询：对齐 C# ExistVarMethod ->
// `IdentifierDictionary.GetVariableToken(name, null, allowPrivate=true)`。
// 位掩码与 C# 的 5 个判定一一对应：
//     1 = IsInteger   2 = IsString   4 = IsConst   8 = IsArray2D   16 = IsArray3D
// 查询顺序也与 C# 相同：
//   ① allowPrivate 的**当前函数私有变量/常量**（函数外的同名广域声明优先于它，
//      与 VariableTable::find 的顺序一致：局部 -> 广域）；
//   ② 系统变量（含 fork 专有扩展变量），类型/维数取自 systemVariables.h 的元数据
//      （元数据的 dimension 是**元素维数**：CFLAG = 1、CDFLAG = 2）。
// 名字**带下标**时 C# 查不到（字典键是裸名），这里同样返回 0。
int EraParseTable::variableFlags(const QString& name) const {
    if (name.isEmpty()) return 0;
    // ① 用户变量 / 常量
    if (const VariableDecl* decl = m_variables.find(name, executionScopeKey())) {
        int flags = (decl->type == OperandType::Str) ? 2 : 1;
        if (decl->isConst) flags |= 4;
        // C# 的 IsArray2D/IsArray3D 看的是 VariableCode 的**元素维数**标志：
        // 角色变量并不因此升维（CFLAG = `__ARRAY_1D__ | __CHARACTER_DATA__`，
        // IsArray2D 为 false；CDFLAG 才是 `__ARRAY_2D__`）。声明里的 dimension
        // 正是元素维数（`#DIMS CHARADATA X, 3` -> 1）。
        if (decl->dimension == 2) flags |= 8;
        else if (decl->dimension >= 3) flags |= 16;
        return flags;
    }
    // ② 系统变量（原生 + 扩展）
    const sysvar::SystemVariableMetadata meta =
        sysvar::systemVariableMetadata(name.toStdString());
    if (meta.type == OperandType::Unknown) {
        const auto* ext = sysvar::findExtensionSystemVariable(name.toStdString());
        if (ext == nullptr) return 0;
        return ext->type == OperandType::Str ? 2 : 1;
    }
    int flags = (meta.type == OperandType::Str) ? 2 : 1;
    if (meta.dimension == 2) flags |= 8;
    else if (meta.dimension >= 3) flags |= 16;
    return flags;
}

// ---------------------------------------------------------------------------
// 只读区：表达式 AST 缓存（唯一解析流水线）
// ---------------------------------------------------------------------------

QSharedPointer<ExpressionNode> EraParseTable::expressionAst(const QString& expr, bool quiet) {
    // 作用域来自「当前执行位置」。finalize 阶段这个位置是陈旧的（装载线程的
    // 位置停在别处），所以 finalize 内部的调用必须走 expressionAstInScope 显式
    // 传 ownerFunction，否则会按「无作用域」解析。
    QString scope;
    if (isFinalized()) {
        if (const auto* line = lineAt(m_position.script, m_position.line)) scope = line->scopeKey;
    }
    return expressionAstInScope(expr, scope, quiet);
}

QSharedPointer<ExpressionNode> EraParseTable::expressionAstInScope(const QString& expr,
                                                                  const QString& scope,
                                                                  bool quiet) {
    return parseScopedExpression(expr, scope, quiet, /*foldConstants=*/true,
                                 /*allowAfterFinalize=*/false);
}

QSharedPointer<ExpressionNode> EraParseTable::runtimeVariableReference(const QString& text) {
    // 唯一实现：查缓存 → 未命中才走 parseScopedExpression。
    //
    // 缓存键的**决定输入**清单（parseScopedExpression 读到的每一样东西）：
    //   ① 文本（trimmed —— 解析入口自己也只 trim 一次，空白差异不构成不同输入）；
    //   ② 作用域文本 = executionScopeKey()：变量表 typeOf、私有 #DIM CONST、
    //      形参名集合（paramNamesOf）全部按它分，换段就是换答案；
    //   ③ 装载期数据：变量声明/常数/CSV 常量名/用户函数类型/形参表 —— 它们只在
    //      装载期与装配期变化，由 m_runtimeRefEpoch 代表（见 invalidateRuntimeRefCache）；
    //   ④ PrintTemplateCompiler::prepare 本身**没有**外部输入（只读节点自身的
    //      kind / op / isString），所以不进键；StrForm 的**解析**依赖
    //      ExpressionEvaluator::ignoreTripleSymbols()，它在**世代边界**重新快照
    //      （见 syncRuntimeRefCache）。GETVAR 族合法输入必须是单个变量项，
    //      StrForm 文本一律判「不是变量」—— 这个开关对缓存的结论无可观察影响。
    // 三个 GETVAR/GETVARS/SETVAR 调用点共用这一处 —— 都不写缓存逻辑。
    //
    // 取证开关（微基准「缓存前 / 后」用；语义完全相同）：设了就不读也不写缓存。
    static const bool cacheDisabled = qEnvironmentVariableIsSet("EMUERA_NO_RUNTIME_REF_CACHE");
    const QString scope = executionScopeKey();
    if (cacheDisabled) {
        return parseScopedExpression(text, scope, /*quiet=*/true,
                                     /*foldConstants=*/false, /*allowAfterFinalize=*/true);
    }

    syncRuntimeRefCache();
    const QPair<QString, QString> key(text.trimmed(), scope);
    ++m_runtimeRefStamp;
    if (auto it = m_runtimeRefCache.find(key); it != m_runtimeRefCache.end()) {
        it->stamp = m_runtimeRefStamp;
        // AST 在 prepare 之后只被读（求值器全 const 路径），constCast 只是把
        // 缓存的 const 视图换回既有签名要的非 const 指针 —— 不拷贝。
        return it->ast.constCast<ExpressionNode>();
    }

    QSharedPointer<ExpressionNode> ast = parseScopedExpression(
        text, scope, /*quiet=*/true, /*foldConstants=*/false, /*allowAfterFinalize=*/true);
    if (!ast) return ast;   // 空文本/空 token：失败是冷路径，缓存它只会挤掉命中
    if (m_runtimeRefCache.size() >= kRuntimeRefCacheCapacity) evictRuntimeRefCache();
    m_runtimeRefCache.insert(key, RuntimeRefEntry{ast, m_runtimeRefStamp});
    return ast;
}

QSharedPointer<ExpressionNode> EraParseTable::runtimeExpression(const QString& text,
                                                               ParseDiagnostics& diagnostics,
                                                               bool foldConstants) {
    // Parse the complete expression first: script comment stripping must not
    // silently truncate a diagnostic expression or function call.
    const QString scope = executionScopeKey();
    auto ast = parseScopedExpression(text, scope, true, foldConstants, true);
    if (ast) validateRuntimeExpression(ast, text, scope, diagnostics);
    return ast;
}

QSharedPointer<ExpressionNode> EraParseTable::runtimeForm(const QString& text,
                                                         ParseDiagnostics& diagnostics,
                                                         QString* error) {
    const QString scope = executionScopeKey();
    const AstResolver resolve = [this, &scope](const QString& expression) {
        return parseScopedExpression(expression, scope, true, false, true);
    };
    const auto ast = StrFormParser::parse(text, resolve, ignoreTripleSymbols(), error);
    if (ast) validateRuntimeExpression(ast, text, scope, diagnostics);
    return ast;
}

void EraParseTable::validateRuntimeExpression(const QSharedPointer<ExpressionNode>& ast,
                                              const QString& text, const QString& scope,
                                              ParseDiagnostics& diagnostics) {
    auto line = AstBuilder::build(QStringLiteral("RETURNF 0"),
        ScriptPosition(QStringLiteral("<runtime>"), 1, 1),
        [&ast](const QString&) { return ast; });
    line.raw = text;
    line.scopeKey = scope;
    line.lineIndex = 0;
    if (const auto* current = lineAt(currentScript(), currentLine())) {
        line.ownerFunction = current->ownerFunction;
        line.segmentStart = current->segmentStart;
    }
    QList<LogicalLine> lines{std::move(line)};
    loadpass::validateLines(makeLoadContext(), lines, diagnostics);
}

LogicalLine EraParseTable::runtimeCommand(const QString& text, ParseDiagnostics& diagnostics) {
    const QString scope = executionScopeKey();
    const AstResolver resolve = [this, scope](const QString& expression) {
        return parseScopedExpression(expression, scope, true, true, true);
    };
    LogicalLine line = AstBuilder::build(text, ScriptPosition(QStringLiteral("<runtime>"), 1, 1),
        resolve, resolve, &diagnostics,
        [this, scope](const QString& lhs) {
            return m_variables.typeOf(VariableTable::baseName(lhs), scope);
        }, resolve, ignoreTripleSymbols());
    line.scopeKey = scope;
    line.lineIndex = 0; // A real compiled line, including strict identifier validation.
    if (const auto* current = lineAt(currentScript(), currentLine())) {
        line.ownerFunction = current->ownerFunction;
        line.segmentStart = current->segmentStart;
    }
    QList<LogicalLine> lines{std::move(line)};
    loadpass::validateLines(makeLoadContext(), lines, diagnostics);
    parsecheck::reportStaticCallSurplus(makeIrView(), lines.first(), diagnostics);
    return std::move(lines.first());
}

void EraParseTable::syncRuntimeRefCache() {
    // 热路径只有**一次整数比较**：世代没变就直接返回。
    if (m_runtimeRefCacheEpoch == m_runtimeRefEpoch) return;
    m_runtimeRefCache.clear();
    m_runtimeRefCacheEpoch = m_runtimeRefEpoch;
    // ignoreTripleSymbols 只在**世代边界**读一次（每次装载一次），原因是实测代价：
    // EraEngine 的 provider（eraengine.cpp:250）每次调用要查 ConfigLoader 两个键
    // （两次 QString 构造 + 哈希查找），实测 ~10 µs/次 —— 放进每条 GETVAR 的热
    // 路径等于把缓存收益全部吃回去。它能影响的东西只有 StrForm 文本的解析结果，
    // 而 GETVAR/GETVARS/SETVAR 的合法输入必须是**单个变量项**：StrForm 文本一律
    // 在 resolveVariableReference 里被判「不是变量」，所以「按调用重读」对缓存的
    // 可观察结论零收益。开关真正变化时，装载世代边界会重新读取它。
    m_runtimeRefCacheTriple = ignoreTripleSymbols();
}

// 满了淘汰**最久未被用到**的那一条（近似 LRU：命中只写一个 stamp，不搬容器）。
// 调用点只有一处 —— 插入前；命中路径不碰它。代价 = 一次 512 条的线性扫描，
// 而它换来的是一次完整解析（词法 + 归约 + applyTypes + prepare）—— 值得。
// 容量 512 的来历：五语料里 GETVAR 族的**静态**名字文本共 57 处（FL3.8），
// 其余四语料 0；512 足以装下一个标题的全部静态名字。溢出只可能来自
// 运行期拼出来的名字（如 "CFLAG:" + 索引），那种流量命中率本来就低，
// 让其把静态条目挤出去是唯一可接受的方向。
void EraParseTable::evictRuntimeRefCache() {
    if (m_runtimeRefCache.isEmpty()) return;
    auto oldest = m_runtimeRefCache.begin();
    for (auto it = m_runtimeRefCache.begin(); it != m_runtimeRefCache.end(); ++it) {
        if (it->stamp < oldest->stamp) oldest = it;
    }
    m_runtimeRefCache.erase(oldest);
}

QSharedPointer<ExpressionNode> EraParseTable::parseScopedExpression(const QString& expr,
                                                                   const QString& scope,
                                                                   bool quiet, bool foldConstants,
                                                                   bool allowAfterFinalize) {
    // 阶段机留在 EraParseTable（阶段是它的状态）；解析本身是 load_passes.cpp 的
    // 自由函数，数据由一次性的 LoadContext 视图给出。
    if (isFinalized() && !allowAfterFinalize) return nullptr; // Source compilation is restricted to loading.
    return loadpass::parseScopedExpression(makeLoadContext(), expr, scope, quiet, foldConstants);
}

const ScriptData* EraParseTable::script(const QString& scriptName) const {
    auto it = m_scripts.constFind(scriptName);
    return it == m_scripts.constEnd() ? nullptr : &it.value();
}

QString EraParseTable::scriptPath(const QString& scriptName) const {
    if (const ScriptData* data = script(scriptName)) {
        return data->path;
    }
    return QString();
}

bool EraParseTable::hasLabel(const QString& label) const {
    // @ 与 $ 通吃 = 「索引里有没有这个键」。唯一索引建成后不再需要
    // m_hasLabelCache（旧实现是 for(m_scripts) 全量扫描 + 逐名缓存）。
    return m_labelIndex.contains(label.toUpper());
}

// 「可作为 CALL/JUMP 目标」的存在性判定：与 resolveCallableLabel 完全同源
//（只查全局 @标签索引，不按调用者脚本限定）——O(1)。
//
// 为什么要它：TRY 系（TRYCALL/TRYCCALLFORM/TRYJUMPLIST…）的探针用动态
// FORM 名逐个试，eraTW 的 @SETLIST_EXIST 对每个对象类逐 ID 探测
// `EXIST_%CLASS%{O_ID}`（实测一轮 2435 次探针、830ms —— 每次都是
// hasLabel 缓存 miss 后的 for(m_scripts) 全量扫描）。标签表装载后不变，
// 存在性本来就是静态的 —— 直接查全局索引。
//
// 与旧 hasLabel（@/$ 通吃 + 缓存）的行为差异：名字只命中 $GOTO 标签时
// 旧路径是「通过探针 -> enterCall -> callLabel 失败 -> TRY 静默跳过」，
// 现在直接静默跳过 —— 结果相同，还省掉了 enterCall 副作用（setPrivateScope
// 会为每个失败名字在 m_privateScopeCache 里留一个空作用域条目）。
bool EraParseTable::hasCallableLabel(const QString& label) const {
    QString targetScript;
    int targetLine = -1;
    return resolveCallableLabel(label, targetScript, targetLine);
}

// 每函数的形参名集合（大写）。**装载期唯一写入点**是 loadScript 注册 @label 的
// 地方（era_parse_table.cpp，与 decl.params 同点构建）；此后只查不插 —— 装载期
// 逐行解析（parseScopedExpression）与收尾定型（applyVariableTypes）共用同一张表，
// 两者都可能并行，任何按需插入都是共享 QHash 上的竞态。
// 键 = 段身份文本（eravar::segmentKeyText(script, @label 行)），不是函数名：
// 同名函数被重复声明时第二段（first-wins 不保留它的 decl）也要查得到自己的形参。
// 失效点 = clear()（整表）与 loadScript 替换同名脚本（按旧段身份键逐个删）。
const QSet<QString>* EraParseTable::paramNamesOf(const QString& scopeKey) const
{
    return loadpass::paramNamesOf(m_paramNamesBySegment, scopeKey);
}

const LogicalLine* EraParseTable::lineAt(const QString& scriptName, int line) const {
    const ScriptData* data = script(scriptName);
    if (!data || line < 0 || line >= data->lines.size()) {
        return nullptr;
    }
    return &data->lines.at(line);
}

const UserFunctionInfo* EraParseTable::userFunction(const QString& name) const {
    auto it = m_functions.constFind(name.toUpper());
    return it == m_functions.constEnd() ? nullptr : &it.value();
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
OperandType EraParseTable::userCallReturnType(const QString& name) const {
    return loadpass::userCallReturnType(m_functions, name);
}

int EraParseTable::functionExistsKind(const QString& name, bool caseInsensitive) const {
    Q_UNUSED(caseInsensitive);
    const auto kindOf = [](const UserFunctionInfo& fn) -> int {
        if (!fn.isMethod) return 1;                       // 通常関数
        return fn.returnType == OperandType::Str ? 3 : 2; // #FUNCTIONS / #FUNCTION
    };
    // C# ExistFunctionMethod（Creator.Method.cs:7216）两条路：
    //   第 2 引数省略或 = 0 -> GlobalStatic.LabelDictionary.GetNonEventLabel()，
    //                         比较方式取 Config.StringComparison（默认 OrdinalIgnoreCase）
    //   第 2 引数 != 0     -> 遍历 NoneventKeys，两边 ToUpper() 后比较
    // 两条路的结果集合**相同**（都是大小写无关 + 只认非事件函数），C# 里第二条只是 O(n)。
    //
    // 本移植此前把「第 2 引数不写」当成大小写敏感，退化成逐个比对 originalName 的线性
    // 扫描 —— FL3.8 的 @FL_INIT_LOADER 用 `FOR LOCAL, 0, 6000` 调 EXISTFUNCTION 扫
    // 6000 次 × 11000 个函数 ≈ 6600 万次字符串比较，选「重新開始」后要几十秒才走到下一步，
    // 看上去就是「状态机直接死」。函数表以大写为键（ICVariable 语义），直接散列查。
    const auto it = m_functions.constFind(name.toUpper());
    if (it == m_functions.constEnd()) return 0;
    if (it.value().isEvent) return 0;   // GetNonEventLabel：事件函数不算（C# 同）
    return kindOf(it.value());
}

QList<LabelRef> EraParseTable::labels(const QString& name) const {
    // 事件导航（callFunction / CALLEVENT）要的是**某个名字的全部 @声明**
    //（#SINGLE/#PRI/#LATER/#ONLY 分组）—— 同一张索引的一个投影：滤掉 $ 标签。
    // 顺序在 finalizeLabelIndex 固化；装载期（LSP 增删脚本）尚未定型，
    // 这时按同一个全序（labelRefLess）惰性排一次。
    const auto it = m_labelIndex.constFind(name.toUpper());
    if (it == m_labelIndex.constEnd()) return {};
    QList<LabelRef> out;
    out.reserve(it.value().size());
    for (const LabelRef& ref : it.value()) {
        if (ref.isFunction) out.append(ref);
    }
    if (!isFinalized() && out.size() > 1) {
        std::sort(out.begin(), out.end(), labelRefLess);
    }
    return out;
}

int EraParseTable::scriptLineCount(const QString& scriptName) const {
    const ScriptData* data = script(scriptName);
    return data ? data->lines.size() : 0;
}

QString EraParseTable::labelNameAt(const QString& scriptName, int line) const {
    const ScriptData* data = script(scriptName);
    if (!data || line < 0 || line >= data->lines.size()) return QString();
    return data->lines.at(line).labelName;
}

bool EraParseTable::callLabelAt(const QString& scriptName, int line, int returnLine) {
    return callLabelAt(scriptName, line, m_position.script, returnLine);
}

bool EraParseTable::callLabelAt(const QString& scriptName, int line,
                                const QString& returnScript, int returnLine, bool returnsToSystem) {
    // 压帧（callLabel/entryLine 取自目标行）+ 跨脚本切空间 + 强制定位，
    // 三处直接写状态全部在 position::callLabelAt 里（越界 -> false 且不动状态）。
    PositionEffects fx;
    const bool ok = position::callLabelAt(m_position, makeScriptView(), scriptName, line,
                                          returnScript, returnLine, fx, returnsToSystem);
    emitEffects(fx);
    return ok;
}

// ---------------------------------------------------------------------------
// 只读区：条件求值（优先使用缓存 AST）
// ---------------------------------------------------------------------------

bool EraParseTable::evaluateAst(const QSharedPointer<ExpressionNode>& ast, bool& out,
                                eravar::ScopeId scope) {
    if (!ast) {
        if (m_state) m_state->setErrorState();
        return false;
    }
    ExpressionEvaluator local;
    ExpressionEvaluator* ev = m_evaluator ? m_evaluator : &local;
    const QVariant v = ev->evaluate(*ast, m_variableStorage, m_gameBaseData, scope);
    if (!v.isValid()) {
        if (m_state) m_state->setErrorState();
        return false;
    }
    out = v.toLongLong() != 0;
    return true;
}

bool EraParseTable::evaluateCondition(const QString& scriptName, int line, bool& out, int argIndex) {
    const LogicalLine* ll = lineAt(scriptName, line);
    if (!ll) {
        return false;
    }
    if (ll->condition) {
        // 装载期已定：这条条件是否消费执行位置（Param/Chara/Const/Dynamic 才要）。
        // false 时直接 kGlobalScope —— 不取位置、不查段身份；那些 kind 忽略它。
        return evaluateAst(ll->condition, out,
                           ll->conditionNeedsScope ? executionScopeId() : eravar::kGlobalScope);
    }
    if (argIndex >= 0 && argIndex < ll->arguments.size() && ll->arguments.at(argIndex).ast) {
        // 实参条件（非 condition 字段）没有装载期 datum，保持旧行为。
        return evaluateAst(ll->arguments.at(argIndex).ast, out, executionScopeId());
    }
    if (m_state) m_state->setErrorState();
    return false;
}

// ---------------------------------------------------------------------------
// 只读区：装载（AST 由 ErbLoader/AstBuilder 预先构建）
// ---------------------------------------------------------------------------

void EraParseTable::clear() {
    // QUIT 关闭游戏：释放全部解析期数据（AST/标记区/函数表/标签/告警/变量声明）
    invalidateRuntimeRefCache();   // 失效点①（整表作废，见 syncRuntimeRefCache）
    m_scripts.clear();
    m_functions.clear();
    m_functionDeclsByScript.clear();
    m_functionScriptsByName.clear();
    m_labelIndex.clear();
    m_privateDefaultPlans.clear();   // 私有初值调用计划随函数表一起作废
    m_paramNamesBySegment.clear();  // 形参名集合随函数表一起作废
    m_diagnostics.clear();
    m_orphanDeclarationSites.clear();
    m_variables.clear();
    m_entryPoint.clear();
    // 执行位置一并复位：脚本已不存在，任何残留帧/位置都悬空。
    // 转移本身交给 position::reset（清栈 + PC=0）；它**不清 script** ——
    // 「装到空表」这个语义只属于装载期，所以单独把 script 清掉。
    (void)position::reset(m_position);
    m_position.script.clear();
    m_phase = LoadPhase::Empty;
    // 每次装载都是独立会话：下一次必须由装载器重新预登记声明，
    // 常量/维数求值器也必须随新的变量表重新装配（clearLoadedGame 已把
    // 求值器上的提供者清空，标志不复位就会带着空提供者进入下一局）。
    m_declarationsPreRegistered = false;
    m_declarationScripts.clear();
    m_preparedDeclarationScripts.clear();
    m_constProvidersReady = false;
    m_declarationsResolved = false;
    // 信号位置与旧实现相同（在全部字段复位之后）：装载期 clear 不按 Effects
    // 发信号 —— 旧顺序是 positionChanged 先、callStackChanged 后（与
    // resetPosition 相反）。这一处逐字保留，不许改成规范顺序。
    emit positionChanged(QString(), 0);
    emit callStackChanged(m_position.callStack.size());   // 栈深唯一来源（此刻 = 0）
}

// ---------------------------------------------------------------------------
// 用户函数表：装载期的唯一维护点（查询端只读 m_functions）
//
// m_functionDeclsByScript = 每个脚本「当前 AST」贡献的函数声明；
// m_functions            = 它的投影，每个名字取全序第一条。
// 全序 = labelRefLess/functionDeclLess（装载序号优先，脚本名回退）：
//   目录装载按实际 FileIndex -> 同一脚本内按行号；直接装载才按脚本名回退。
// C# 的原始规则是 (FileIndex, LineNo) —— FileIndex 是装载序号，first-wins。
// 目录装载显式保存 FileIndex，因此并行解析也不会改变裁决；这是全表唯一的
// 并列裁决，不存在「另一处按装载顺序先到先得」。
// ---------------------------------------------------------------------------

// 删掉某个脚本的全部函数声明贡献，返回被删的函数名（大写）。
// 只由 loadScript 的同名替换分支调用 —— 旧版本的行事实已经不在了，
// 这份贡献也必须一起消失（函数签名 / 形参 / functionExistsKind 同源）。
QSet<QString> EraParseTable::dropScriptFunctionContribution(const QString& scriptName)
{
    QSet<QString> names;
    auto scriptIt = m_functionDeclsByScript.find(scriptName);
    if (scriptIt == m_functionDeclsByScript.end()) return names;
    for (auto it = scriptIt->cbegin(); it != scriptIt->cend(); ++it)
        names.insert(it.key());
    m_functionDeclsByScript.erase(scriptIt);
    for (const QString& name : names) {
        auto revIt = m_functionScriptsByName.find(name);
        if (revIt == m_functionScriptsByName.end()) continue;
        revIt->remove(scriptName);
        if (revIt->isEmpty()) m_functionScriptsByName.erase(revIt);
    }
    return names;
}

// 重算一个函数名的获胜声明（只在装载期调用，不在查询路径上）。
void EraParseTable::refreshUserFunction(const QString& upperName)
{
    const auto revIt = m_functionScriptsByName.constFind(upperName);
    if (revIt == m_functionScriptsByName.constEnd() || revIt->isEmpty()) {
        m_functionScriptsByName.remove(upperName);
        m_functions.remove(upperName);
        return;
    }
    const UserFunctionInfo* best = nullptr;
    for (const QString& script : *revIt) {
        const auto byScript = m_functionDeclsByScript.constFind(script);
        if (byScript == m_functionDeclsByScript.constEnd()) continue;
        const auto declIt = byScript->constFind(upperName);
        if (declIt == byScript->constEnd()) continue;
        if (!best || functionDeclLess(*declIt, *best)) best = &declIt.value();
    }
    if (!best) {
        m_functions.remove(upperName);
        return;
    }
    m_functions.insert(upperName, *best);
}

// 收尾步骤 1 的 resolveUserFunctionTypes 回填的是 m_functions（唯一查询口径）。
// 把回填结果同步回「按脚本贡献」的副本 —— 否则同名脚本替换/删除后，另一脚本
// 的副本重新成为获胜者时会带着未回填的形参类型（要等下一次收尾才修）。
void EraParseTable::syncFunctionContributionsFromWinners()
{
    for (auto it = m_functions.cbegin(); it != m_functions.cend(); ++it) {
        auto scriptIt = m_functionDeclsByScript.find(it.value().script);
        if (scriptIt == m_functionDeclsByScript.end()) continue;
        auto declIt = scriptIt->find(it.key());
        if (declIt == scriptIt->end()) continue;
        if (declIt->labelLine != it.value().labelLine) continue;   // 不同声明，不覆盖
        *declIt = it.value();
    }
}

bool EraParseTable::loadScript(const QString& scriptName, const QList<LogicalLine>& lines,
                              bool isHeaderFile, const QString& path,
                              const declscan::Scan* declScan, qint64 loadIndex) {
    // 增量装载协议（显式）：Finalized 之后必须先 beginIncrementalLoad()。
    // loadScript 不再兼职「重置状态机」—— 隐含的重开会让调用方以为装载一行
    // 就能继续用，实际是「只读区已经定型、新脚本还没被重绑」的半成品状态。
    if (m_phase == LoadPhase::Finalized) {
        qWarning().noquote()
            << QCoreApplication::translate("LoadWarnings", "[parse] loadScript 在定型（Finalized）之后调用：先 beginIncrementalLoad()，忽略")
            << scriptName;
        return false;
    }
    // C# emuera.em/Emuera/Runtime/Script/Loader/ErbLoader.cs:343 calls
    // IfFileLoadClearLabelWithPath(filename) before reading: an empty replacement
    // must also withdraw the old file's labels, parameters and functions.
    if (scriptName.isEmpty()) {
        return false;
    }
    // 失效点③：本脚本声明/常数/形参表/函数表即将改变。即使调用方漏了
    // beginIncrementalLoad，这里也拦住「替换脚本后旧 AST 复用」。
    invalidateRuntimeRefCache();
    m_phase = LoadPhase::Loading;
    // 重复装载同名脚本 = 用新 AST **替换** m_scripts 里的旧条目。索引是「名字 ->
    // 行号」的唯一来源，必须同步替换：否则旧版本的声明会留在全序里，firstLabel
    // 可能答出一个在当前 ScriptData 里根本不存在的行。初次装载时 m_scripts
    // 不含该名字，这一趟不发生（不引入每脚本一次的全索引扫描）。
    // 被替换掉的旧版本贡献的函数名（大写）；装载收尾时与本次新贡献的并集
    // 一起重算 m_functions。
    prepareScriptDeclarations(scriptName);
    QSet<QString> replacedFunctionNames;
    if (m_scripts.contains(scriptName)) {
        const ScriptData& old = *m_scripts.constFind(scriptName);
        // 旧 Load 诊断已在 prepareScriptDeclarations 中随版本撤销；
        // 安装阶段不得再删，否则会连同新版本的声明诊断一起删除。

        // 形参名表与函数表也必须**只剩新版本的那一份**。行是权威来源，换了就是
        // 换了：旧段身份键（脚本 + 旧行号）逐个删除 —— 如果新版本把标签挪了行，
        // 只覆盖同键的 insert 会留下一份永远不该再被查到的旧集合。
        for (int i = 0; i < old.lines.size(); ++i) {
            if (old.lines.at(i).kind != LineKind::FunctionLabel) continue;
            const QString scopeKey = eravar::segmentKeyText(scriptName, i);
            m_paramNamesBySegment.remove(scopeKey);
            replacedFunctionNames.insert(old.lines.at(i).labelName.toUpper());
        }
        // 函数声明贡献随 ScriptData 安装替换；变量声明已在 AST 构建前准备，
        // 此处不能再撤销，否则会删除新 AST 所使用的那一版声明。
        replacedFunctionNames.unite(dropScriptFunctionContribution(scriptName));

        for (auto it = m_labelIndex.begin(); it != m_labelIndex.end();) {
            QList<LabelRef>& list = it.value();
            list.erase(std::remove_if(list.begin(), list.end(),
                                      [&scriptName](const LabelRef& ref) {
                                          return ref.script == scriptName;
                                      }),
                       list.end());
            if (list.isEmpty()) it = m_labelIndex.erase(it);
            else ++it;
        }
    }

    ScriptData data;
    data.lines = lines;
    data.path = path;

    // PRINTDATA/STRDATA 段结构属于脚本静态索引，装载时一次构建，运行期只读。
    for (int i = 0; i < data.lines.size(); ++i) {
        LogicalLine& line = data.lines[i];
        // Also bind callers that supply LogicalLine directly rather than AstBuilder.
        AstBuilder::bindInstructionToken(line);
        line.runnerInstruction = classifyRunnerInstruction(line.functionName, line.instructionToken);
        if (!line.instructionToken.isDataConsumer()) continue;
        // 先收集到**局部**容器，最后只对真正有段的行写进 LineExtras：
        // 直接 `line.mutablePrintDataGroups().clear()` 会给每一个数据消费行
        // 都懒建 extras（那是白占，见 logical_line.h 的冷字段说明）。
        QList<QList<int>> groups;
        int endLine = -1;
        bool inList = false;
        for (int j = i + 1; j < data.lines.size(); ++j) {
            const QString& name = data.lines.at(j).functionName;
            if (name == QLatin1String("ENDDATA")) {
                endLine = j;
                break;
            }
            if (name == QLatin1String("DATALIST")) {
                inList = true;
                groups.append(QList<int>());
            } else if (name == QLatin1String("ENDLIST")) {
                inList = false;
            } else if (name == QLatin1String("DATA") || name == QLatin1String("DATAFORM")) {
                if (inList) {
                    if (groups.isEmpty()) groups.append(QList<int>());
                    groups.last().append(j);
                } else {
                    groups.append(QList<int>{j});
                }
            } else {
                break;
            }
        }
        if (!groups.isEmpty() || endLine >= 0) {
            line.mutablePrintDataGroups() = groups;
            line.mutablePrintDataEndLine() = endLine;
        } else {
            // 重复装载同一脚本时清掉旧索引；没有 extras 时本来就是空的。
            line.clearPrintDataIndex();
        }
    }

    // ---- 声明：**先登记，后使用**（不是事后补）----
    // 判据只有一份（declscan::scanScript）。这里优先**消费**调用方随行数据带来的
    // 那份扫描（declscan::BuiltScript / ErbLoader 的预扫描）：同一份行只扫一次。
    // 只有「手里只有行、没有扫描」的调用方才自扫一次 —— 那是**另一份数据**的
    // 扫描（外部构造的 LogicalLine），不是对同一份行的重复扫描。
    declscan::Scan localScan;
    const declscan::Scan* scan = declScan;
    if (!scan || !scan->covers(data.lines.size())) {
        Q_ASSERT_X(!declScan, "EraParseTable::loadScript",
                   "传入的 Scan 与行数组行数不符（不是同一份数据）");
        localScan = declscan::scanScript(data.lines, scriptName, isHeaderFile);
        scan = &localScan;
    }
    registerScriptDeclarations(scriptName, *scan);
    applyDeclarationErrors(data.lines);

    QString currentFunction;   // **函数名**事实（形参/事件/RETURNF/展示）
    int currentFunctionLine = -1;   // 段起点（预处理后行序里的 @ 标签下标；文件头 = -1）
    QString segmentKey;
    eravar::ScopeId segmentScopeId = eravar::kGlobalScope;
    QSet<QString> labelNames;  // 仅用于装载日志的「本脚本标签名个数」，不保留
    // 本脚本的函数声明贡献（大写名 -> 第一份声明）。装载收尾把整份表按脚本名
    // 换进 m_functionDeclsByScript —— 替换脚本时旧表随之整份消失。
    QHash<QString, UserFunctionInfo> scriptFunctions;

    for (int i = 0; i < data.lines.size(); ++i) {
        LogicalLine& line = data.lines[i];
        // ---- 段身份（私有作用域的唯一键）----
        // 预处理后行序里的 @ 下标；本行自身就是 @ 时，它就是本段的起点（与
        // LabelRef::functionLine 同一事实）。写入是**唯一**的：这里的值来自
        // currentFunctionLine，不来自任何名字回查。
        const int segmentForLine = (line.kind == LineKind::FunctionLabel) ? i : currentFunctionLine;
        if (i == 0 || line.kind == LineKind::FunctionLabel) {
            segmentKey = eravar::segmentKeyText(scriptName, segmentForLine);
            segmentScopeId = eravar::internName(segmentKey);
        }
        // 自检：解析线程（parseOneFileReadOnly）已写过同一字段 —— 两路必须同值。
        // 只在非空时比较（单测手工构造的 LogicalLine 不带这个字段）。
        if (!line.scopeKey.isEmpty() && line.scopeKey != segmentKey) {
            ++m_segmentIdentityMismatches;
            if (m_segmentIdentityMismatches <= 5) {
                qWarning().noquote() << QCoreApplication::translate("LoadWarnings", "[parse] 段身份两侧不一致:") << scriptName
                                     << "line" << i << "parse=" << line.scopeKey
                                     << "load=" << segmentKey;
            }
        }
        line.scopeKey = segmentKey;
        line.scopeId = segmentScopeId;
        line.staticCallBound = false;
        line.conditionValidated = false;
        if (line.literalSelect()) {
            line.ensureExtras().literalSelectTargets.clear();
            line.ensureExtras().literalSelectDefault = -1;
        }
        line.staticGotoLine = LogicalLine::kUnboundGoto;
        line.segmentStart = segmentForLine;
        line.ownerFunction = currentFunction;   // 函数名事实（不是作用域键）

        // 变量声明（#DIM/#DIMS/#GLOBAL/#GLOBALS/#PRIVATE）
        // 注：Emuera 的函数形参是「引用私有变量」（@F(VAR:0)），类型来自 #DIM，
        //     因此这里只跟踪当前函数名用于作用域判定，不把形参登记为新变量。
        if (line.kind == LineKind::FunctionLabel) {
            currentFunction = line.labelName;
            currentFunctionLine = i;   // 段起点（LabelRef::functionLine 的来源）
        } else if (line.kind == LineKind::Preprocessor) {
            // 声明已在上面按 declscan 的扫描结果登记（唯一判据）。这里只剩一条
            // 诊断：声明区之外的 # 行（.ERB 的 # 行必须紧跟函数标签，对齐 C# ErbLoader）。
            // 行序遍历保证诊断插入顺序与逐行判定时完全一致。
            if (scan->orphanSharpLines.contains(i)) {
                const QString orphanName = declscan::declarationName(line.raw);
                if (!orphanName.isEmpty()) {
                    m_orphanDeclarationSites.insert(orphanName.toUpper(),
                        line.position.filename + QLatin1Char(':')
                        + QString::number(line.position.lineNumber));
                }
                m_diagnostics.add(DiagSeverity::Warning, DiagCode::kSharpLine,
                                  line.position.filename, line.position.lineNumber, line.position.column, 0,
                                  QCoreApplication::translate("ParseDiagnostics",
                                      "函数声明之外使用了 # 行 (%1)：变量 %2 的声明被忽略；全局变量请写在 .ERH 中，函数私有变量请将声明紧跟 @函数标签")
                                      .arg(line.raw.trimmed())
                                      .arg(orphanName));
            }
        } else if (line.kind == LineKind::Instruction && isScopedVariableLine(line.raw)) {
            // VARI / VARS：语句位置的私有变量声明（是否已登记由预扫描决定）。
            applyScopedVariableLine(line, currentFunction, line.scopeKey);
        }
        if (line.kind == LineKind::FunctionLabel) {
            line.ownerFunction = currentFunction;   // 函数标签行自身（函数名事实）
        }

        if (line.isLabel()) {
            // 标签名大小写不敏感（对齐 C# ErbLoader.LabelDic 以 ToUpper 为键）：
            // 存储与查找统一折叠为大写。否则会出现「声明 @ForagePlaceName、
            // 表达式调用把名字 toUpper 成 FORAGEPLACENAME 后查不到标签」的错配
            // —— eraTW @SHOW_GATHERING_LIST 的 %ForagePlaceName(...)% 恒返回 0
            // （「採集場所一覧」选项显示成数字 0、输入 99 无法返回）正是此例。
            labelNames.insert(line.labelName.toUpper());

            // 唯一标签索引的**唯一追加点**：@函数标签与 $GOTO 标签都收
            //（键 = 大写折叠；同脚本内按行号升序追加，跨脚本的全序在
            //  finalizeLabelIndex 里按 (脚本名, 行号) 固化）。isFunction 区分
            //  CALL 能不能用它。这是「名字 -> 行号」**唯一**的一张表：
            //  ScriptData 不再另存 labelPositions（旧表是 last-wins，与本索引的
            //  first-wins 会是两个答案）。
            // 同一次登记顺手记下段起点（functionLine）—— GOTO 的「$ 只在
            //  本函数内」这条规则于是变成索引上的一个字段比较，运行期不再扫行。
            LabelRef ref;
            ref.script = scriptName;
            ref.line = i;
            ref.loadIndex = loadIndex;
            ref.functionLine = currentFunctionLine;   // 段身份（同段所有标签共享）
            ref.isFunction = line.kind == LineKind::FunctionLabel;

            // 注册用户自定义函数（@label 即函数入口）—— 构建完整的声明节点
            if (line.kind == LineKind::FunctionLabel) {
                UserFunctionDecl decl;
                decl.name = line.labelName.toUpper();
                decl.originalName = line.labelName;
                decl.script = scriptName;
                decl.scopeKey = line.scopeKey;
                decl.scopeId = line.scopeId;
                decl.loadIndex = loadIndex;
                decl.labelLine = i;

                // 形参表：把标签里写的名字归类为 ARG / ARGS / 私有变量
                for (const QString& argName : line.labelArgs()) {
                    UserParamDecl p = classifyUserParam(argName);
                    const int paramIndex = decl.params.size();
                    if (line.labelVariadic().value(paramIndex, false)) {
                        decl.variadicIndex = paramIndex;
                    }
                    const QString defaultValue = line.labelDefaults().value(paramIndex);
                    p.hasDefault = !defaultValue.isEmpty();
                    if (p.hasDefault) {
                        bool ok = false;
                        p.defaultInt = defaultValue.toLongLong(&ok);
                        if (p.target == UserParamTarget::Argf) {
                            p.defaultFloat = ok ? double(p.defaultInt) : defaultValue.toDouble();
                        }
                        if (!ok) {
                            p.defaultStr = defaultValue;
                            if (p.defaultStr.size() >= 2 && p.defaultStr.startsWith(QLatin1Char('"'))
                                && p.defaultStr.endsWith(QLatin1Char('"')))
                                p.defaultStr = p.defaultStr.mid(1, p.defaultStr.size() - 2);
                        }
                    }
                    if (p.target == UserParamTarget::Arg
                        && p.index > decl.maxArgIndex) decl.maxArgIndex = p.index;
                    if (p.target == UserParamTarget::Args
                        && p.index > decl.maxArgsIndex) decl.maxArgsIndex = p.index;
                    if (p.target == UserParamTarget::Argf)
                        decl.maxArgFloatIndex = qMax(decl.maxArgFloatIndex, p.index);
                    decl.params.append(p);
                }

                // 紧随其后的 # 行：是否可作表达式函数 + 事件分组/私有局部尺寸。
                // **空行/注释行不结束声明区**（LineKind::Null）：eraTW 大量写成
                //   @MOA_K28
                //   ;説明
                //   (空行)
                //   #FUNCTIONS
                // 以前在注释/空行处 break -> isMethod 丢失 -> 该 @label 在式子里
                // 不被当作用户函数（%MOA_K28()% 报「FORM插值类型错误」、调用恒返回 0）。
                for (int j = i + 1; j < lines.size()
                     && (lines.at(j).kind == LineKind::Preprocessor || lines.at(j).kind == LineKind::Null); ++j) {
                    const auto token = tokenizeSharp(lines.at(j).raw);
                    switch (token.keyword) {
                    case SharpKeyword::Function:
                        if (!decl.isMethod || token.type != OperandType::Int) decl.returnType = token.type;
                        decl.isMethod = true;
                        break;
                    case SharpKeyword::Single: decl.isSingle = true; break;
                    case SharpKeyword::Pri: decl.isPri = true; break;
                    case SharpKeyword::Later: decl.isLater = true; break;
                    case SharpKeyword::Only: decl.isOnly = true; break;
                    case SharpKeyword::Local: {
                        if (token.suffix != InstructionSuffix::Size) break;
                        const qsizetype comment = token.arguments.indexOf(u';');
                        const QStringView payload = token.arguments.first(
                            comment < 0 ? token.arguments.size() : comment).trimmed();
                        if (token.type == OperandType::Float) {
                            const auto expression = expressionAstInScope(payload.toString(), decl.scopeKey, true);
                            if (expression && expression->valueType() == OperandType::Int
                                && indexbounds::isConstantIndexExpression(*expression, [this, &decl](const QString& name) -> std::optional<qint64> {
                                    qint64 value = 0;
                                    if (m_variables.constInt(name, value, decl.scopeKey)) return value;
                                    return std::nullopt;
                                })) {
                                QVariant size;
                                if (expression->kind() == NodeKind::Literal) {
                                    size = static_cast<const LiteralNode&>(*expression).intValue();
                                } else if (m_variableStorage) {
                                    ExpressionEvaluator evaluator;
                                    size = evaluator.evaluate(*expression, m_variableStorage, nullptr, decl.scopeId);
                                }
                                const qint64 count = size.toLongLong();
                                if (count > 0 && count <= erasave::kMaxVariableElements)
                                    decl.localFloatSize = int(count);
                            }
                        } else if (token.type == OperandType::Str) {
                            decl.localsSize = payload.toInt();
                        } else {
                            decl.localSize = payload.toInt();
                        }
                        break;
                    }
                    default: break;
                    }
                }

                // 事件 / 系统标签（对齐 C# IdentifierDictionary.IsEventLabelName/IsSystemLabelName）
                static const QSet<QString> kEventLabels = {
                    QStringLiteral("EVENTFIRST"), QStringLiteral("EVENTTRAIN"),
                    QStringLiteral("EVENTSHOP"), QStringLiteral("EVENTBUY"),
                    QStringLiteral("EVENTCOM"), QStringLiteral("EVENTTURNEND"),
                    QStringLiteral("EVENTCOMEND"), QStringLiteral("EVENTEND"),
                    QStringLiteral("EVENTLOAD"),
                };
                if (kEventLabels.contains(decl.name)) decl.isEvent = true;
                if (decl.isEvent || decl.name.startsWith(QLatin1String("SYSTEM"))
                    || decl.name.startsWith(QLatin1String("SHOW_"))
                    || decl.name.startsWith(QLatin1String("USER"))
                    || decl.name.startsWith(QLatin1String("COM"))
                    || decl.name.startsWith(QLatin1String("ABLUP"))) {
                    decl.isSystem = true;
                }

                // 函数体结束 = 下一个函数标签前一行（扁平行号区间，供诊断/遍历）
                decl.endLine = lines.size() - 1;
                for (int j = i + 1; j < lines.size(); ++j) {
                    if (lines.at(j).kind == LineKind::FunctionLabel) { decl.endLine = j - 1; break; }
                }

                // 「变量分词」的形参名集合与段身份同点构建；查找端 paramNamesOf
                // 只读不插 —— 并行装载/收尾趟安全。键 = 段身份文本：与私有域、
                // AST 定型用的是**同一个**身份；每个 @ 段登记自己的一份（同名函数
                // 的第二段也拿得到形参表 —— 它的 decl 会被下面的 first-wins 丢弃，
                // 但**行**仍按自己的形参名定型，所以这张索引不是 params 的投影）。
                //
                // 权威：@label 行（line.labelArgs()）-> decl.params（原始大小写 +
                // 绑定目标 + 类型 + 缺省值）-> 这里的名集（大写折叠，只留名字）。
                // 两步都在**本函数这一处**完成且不可分叉：名集只从 decl.params 取，
                // 不另解析一遍标签文本。多一条 / 少一条 / 大小写不同都会让
                // test_load_contracts 第 11 段红（该段按 @ 行重算期望值）。
                QSet<QString> paramNames;
                paramNames.reserve(decl.params.size());
                for (const UserParamDecl& p : decl.params)
                    paramNames.insert(p.name.toUpper());
                m_paramNamesBySegment.insert(
                    decl.scopeKey, std::move(paramNames));
                // 同一个脚本内重复定义同名函数：真实游戏（eraTW 的各个「口上」）普遍
                // 存在，C# 也是 first-wins（按 (FileIndex, LineNo) 排序后取第一条），
                // 所以这里的局部表也留行号最小的一份、静默忽略后者。跨脚本的并列
                // 在装载点统一重算，裁决谓词与标签索引共用装载序号全序 —— 见
                // refreshUserFunction()。
                if (!scriptFunctions.contains(decl.name)) {
                    scriptFunctions.insert(decl.name, decl);
                }

                // 保留全部声明（事件函数的 4 组导航需要；同名多份）
                ref.isEvent = decl.isEvent;
                ref.isSingle = decl.isSingle;
                ref.isPri = decl.isPri;
                ref.isLater = decl.isLater;
                ref.isOnly = decl.isOnly;
            }
            // 追加点只有一个：到这里 ref 已经带全了 isFunction / 事件分组位。
            m_labelIndex[line.labelName.toUpper()].append(ref);
        }
    }

    // 用户函数表：本脚本的整份贡献按脚本名换入（替换分支已经把旧贡献删掉），
    // 再对「旧 ∪ 新」的函数名重算获胜者。m_functions 只是 m_functionDeclsByScript
    // 的投影，查询端（userFunction / functionExistsKind / 收尾 pass）只读它。
    QSet<QString> touchedFunctions = replacedFunctionNames;
    for (auto it = scriptFunctions.cbegin(); it != scriptFunctions.cend(); ++it) {
        m_functionScriptsByName[it.key()].insert(scriptName);
        touchedFunctions.insert(it.key());
    }
    if (!scriptFunctions.isEmpty())
        m_functionDeclsByScript.insert(scriptName, scriptFunctions);
    for (const QString& name : touchedFunctions) refreshUserFunction(name);

    m_scripts.insert(scriptName, data);
    m_preparedDeclarationScripts.remove(scriptName);
    m_privateDefaultPlans.clear();   // 新脚本可能带来新的私有声明 -> 计划重建
    // 注意：m_paramNamesBySegment 是「段身份 -> 形参名」的装载期表，不是按函数名
    // 的 append-only 表：本脚本的条目已在扫描时写入，替换脚本时旧段身份键已逐个
    // 删除（见上方替换分支）。这里不能整表清空 —— 多脚本装载会抹掉别的脚本。
    // 整表清空只发生在 clear()。

    // 标记区：跳转标记 + 控制转移预绑定。
    // 注意构建的是 **m_scripts 里的那一份**（进表的是上面 insert 的拷贝，局部
    // `data` 已经不是运行期读的那份）—— 顺序与语义和搬出去之前逐字一致。
    if (auto markingIt = m_scripts.find(scriptName); markingIt != m_scripts.end()) {
        jumpmark::buildJumpMarkings(markingIt.value());
    }

    // 绑定/校验统一在 markLoadComplete 里单趟完成（全局定稿 → 重绑 → 诊断）：
    // 跨文件前向引用需要「全部声明就绪」，且避免了每脚本一次全局扫描
    // 在 eraTW（2200+ 脚本）上退化成 O(n²)。

    if (m_position.script.isEmpty()) {
        m_position.script = scriptName;   // 装载期的「默认脚本」，不是位置转移
    }

    qCDebug(eraTrace) << "[parse] 脚本" << scriptName << (isHeaderFile ? "(头文件)" : "")
             << "逻辑行" << data.lines.size() << "标签" << labelNames.size();
    emit parseCompleted(scriptName);
    return true;
}

// ---------------------------------------------------------------------------
// 一段源码 -> 一段 AST（脚本级构建的唯一入口）
//
// 声明是**前置步骤**：先 declscan 扫出本脚本的声明、**登记进本表唯一的变量表**
//（registerScriptDeclarations —— 与 loadScript 同一个函数），再逐行
// AstBuilder::build。构建期的类型/常量查询因此就是收尾时的那张表：
//   · 左值类型总有答案（本脚本声明 + 跨文件声明 + 系统变量回落）；
//   · 常量折叠看到本脚本的可写私有变量（同名广域常量被遮蔽，不折）；
//   · 没有第二张「构建期表」—— AST 在 loadScript/markLoadComplete 前后逐节点相同。
// ---------------------------------------------------------------------------
declscan::BuiltScript EraParseTable::buildScriptAst(const QString& scriptName,
                                                    const QList<declscan::SourceLine>& lines,
                                                    bool isHeaderFile,
                                                    ParseDiagnostics* diagnostics,
                                                    const declscan::Scan* providedScan) {
    declscan::BuiltScript built;
    if (scriptName.isEmpty() || lines.isEmpty()) return built;
    if (m_phase == LoadPhase::Finalized) {
        // 与 loadScript 同一协议：定型之后不再编译源码。
        qWarning().noquote() << QCoreApplication::translate("LoadWarnings", "[parse] buildScriptAst 在定型（Finalized）之后调用，忽略")
                             << scriptName;
        return built;
    }
    // ① 声明先登记（唯一判据 + 唯一登记入口；已预登记/已登记则跳过）。
    //    扫描只做一次：调用方（ErbLoader 的预扫描）已经随源码带来同源的 Scan
    //    就直接用；没有才扫。返回的 BuiltScript 带着这份 Scan，loadScript 因此
    //    不再重扫。
    if (providedScan && providedScan->covers(lines.size())) {
        built.scan = *providedScan;   // 隐式共享：不复制行索引
    } else {
        Q_ASSERT_X(!providedScan, "EraParseTable::buildScriptAst",
                   "传入的 Scan 与源码行数不符（不是同一份数据）");
        built.scan = declscan::scanScript(lines, scriptName, isHeaderFile);
    }
    const declscan::Scan& scan = built.scan;
    prepareScriptDeclarations(scriptName);
    registerScriptDeclarations(scriptName, scan);

    // ② 逐行构建。作用域随段切换（与 loadScript 的 currentFunctionLine 同一事实，
    //    这里直接读扫描结果 —— 两条路径是同一个数）。
    QList<LogicalLine>& out = built.lines;
    QString currentScope;   // 当前行的段身份文本（空 = 广域）
    const auto declaredType = [this, &currentScope](const QString& lvalue) -> OperandType {
        const QString baseName = VariableTable::baseName(lvalue);
        if (baseName.isEmpty()) return OperandType::Unknown;
        // 唯一来源：本表（声明优先于系统变量回落，见 VariableTable::typeOf）。
        return m_variables.typeOf(baseName, currentScope);
    };
    // 归约器按**本行所属段**解析：字符串 FORM 里的 `%私有变量%`、赋值右值清单的
    // 常量折叠都要看到与收尾同一份作用域。
    const auto resolve = [this, &currentScope](const QString& e, bool quiet) {
        return expressionAstInScope(e, currentScope, quiet);
    };

    const bool ignoreTriples = ignoreTripleSymbols();
    out.reserve(lines.size());
    for (int i = 0; i < lines.size(); ++i) {
        currentScope = eravar::segmentKeyText(scriptName, scan.segmentStartOfLine.at(i));
        const ScriptPosition& pos = lines.at(i).position;
        const AstResolver plain = [&resolve](const QString& e) { return resolve(e, false); };
        const AstResolver quiet = [&resolve](const QString& e) { return resolve(e, true); };
        const auto& source = lines.at(i);
        LogicalLine line;
        if (!source.skippedDebugInstruction.isEmpty()) {
            line.kind = LineKind::Instruction;
            line.functionName = source.skippedDebugInstruction;
            line.raw = source.text;
            line.position = pos;
            line.skipDebugExecution = true;
        } else {
            line = AstBuilder::build(source.text, pos, plain, quiet, diagnostics,
                                     declaredType, quiet, ignoreTriples);
        }
        line.lineIndex = i;
        line.segmentStart = scan.segmentStartOfLine.at(i);
        line.scopeKey = currentScope;
        out.append(line);
    }
    applyDeclarationErrors(out);
    return built;
}

declscan::BuiltScript EraParseTable::buildScriptAst(const QString& scriptName,
                                                    const QStringList& rawLines,
                                                    const QString& sourceName, bool isHeaderFile,
                                                    ParseDiagnostics* diagnostics,
                                                    const declscan::Scan* scan) {
    const QString fileName = sourceName.isEmpty() ? scriptName : sourceName;
    QList<declscan::SourceLine> lines;
    lines.reserve(rawLines.size());
    for (int i = 0; i < rawLines.size(); ++i)
        lines.append({rawLines.at(i), ScriptPosition(fileName, i + 1, 1)});
    return buildScriptAst(scriptName, lines, isHeaderFile, diagnostics, scan);
}

bool EraParseTable::beginIncrementalLoad() {
    if (m_phase != LoadPhase::Finalized) {
        qWarning().noquote() << QCoreApplication::translate("LoadWarnings", "[parse] beginIncrementalLoad 要求已定型（当前阶段")
                             << loadPhaseName(m_phase) << QCoreApplication::translate("LoadWarnings", "），忽略");
        return false;
    }
    // 失效点②：新的装载会话开始 —— 下面可能替换脚本、新增声明、改常数，
    // 旧缓存条目一律不可再用（含「同一段身份文本、不同脚本内容」的情形）。
    invalidateRuntimeRefCache();
    m_phase = LoadPhase::Loading;
    m_declarationsPreRegistered = false;
    return true;
}

void EraParseTable::setEntryPoint(const QString& label) {
    m_entryPoint = label;

    // 入口脚本的选择属于**装载期**（在一堆脚本里挑一个），不是位置转移：
    // 按旧实现逐字写字段，不发 memorySpaceChanged。
    //
    // 候选与 CALL/GOTO 同源：唯一标签索引 + 唯一的择一规则 position::firstLabel
    //（全序第一条 = 脚本名 QString::compare 最小，同脚本取行号最小）。
    // 此前这里是 for(m_scripts)（QHash 遍历序）——同一台机器不同进程会挑到
    // 不同的入口脚本（Qt 每进程随机播种 QHash）。
    const ScriptView view = makeScriptView();
    const LabelRef* entry = position::firstLabel(view, label, /*callableOnly=*/false);
    if (entry) {
        m_position.script = entry->script;
    }

    if (m_position.script.isEmpty()) {
        const QStringList commonLabels = {"MAIN_LOOP", "SYSTEM_TITLE", "MAIN", "TITLE"};
        for (const QString& labelToTry : commonLabels) {
            entry = position::firstLabel(view, labelToTry, /*callableOnly=*/false);
            if (entry) {
                m_position.script = entry->script;
                m_entryPoint = labelToTry;
                break;
            }
        }
    }

    if (!m_position.script.isEmpty()) {
        // 入口行同样取自索引（同一条目），不再回头查 labelPositions
        //（那张表对同名多份记的是最后一条，和这里的「第一条」会是两个答案）。
        const int entryLine = entry ? entry->line : -1;
        // 信号仍是 3 条，顺序仍是旧顺序：
        //   resetPosition()   -> callStackChanged(0)、positionChanged(script, 0)
        //   setPosition(...)  -> positionChanged(script, entryLine)
        resetPosition();
        // 入口是「跳转」落点：标签行应被跳过。
        PositionEffects fx;
        position::setPosition(m_position, makeScriptView(), m_position.script,
                              entryLine >= 0 ? entryLine : 0, /*jumped=*/true, fx);
        emitEffects(fx);
    }

    emit entryPointReached(label);
}

QString EraParseTable::getEntryPoint() const {
    return m_entryPoint;
}

int EraParseTable::getLabelPosition(const QString& scriptName, const QString& labelName) const {
    // 「某脚本内某名字在哪一行」与 CALL 目标 / 函数体起点是**同一个**答案：
    // 唯一索引 + 唯一择一规则（该脚本内全序第一条 = 行号最小的一条）。
    // @ 与 $ 都收（callableOnly=false）：本函数既用于函数体起点（ownerFunction，
    // 必然是 @），也用于 findGotoLabelInFunction 找 $ 标签的扫描起点。
    // 脚本必须真实存在 —— 空 onlyScript 在 firstLabel 里表示「不筛选」，
    // 不先挡掉就会退化成跨脚本查询。
    if (!script(scriptName)) return -1;
    const LabelRef* ref = position::firstLabel(makeScriptView(), labelName,
                                               /*callableOnly=*/false, scriptName);
    return ref ? ref->line : -1;
}

QString EraParseTable::segmentKeyOfLabel(const QString& scriptName,
                                        const QString& labelName) const {
    const int line = getLabelPosition(scriptName, labelName);
    if (line < 0) return QString();
    const LogicalLine* l = lineAt(scriptName, line);
    return l ? l->scopeKey : QString();
}

int EraParseTable::firstGotoLabelPosition(const QString& scriptName, int functionSegmentLine,
                                          const QString& labelName) const {
    // 一次索引查询 + 声明数次字段比较：名字折叠与「属于哪一段」都在装载期写进
    // 索引（LabelRef::functionLine），运行期不再碰 ScriptData::lines。
    if (!script(scriptName)) return -1;   // 脚本不存在 -> 段行号没有意义
    const LabelRef* ref = position::firstGotoLabel(makeScriptView(), labelName, scriptName,
                                                  functionSegmentLine);
    return ref ? ref->line : -1;
}

int EraParseTable::currentFunctionSegment() const {
    // 有帧：帧里记的就是「进入的是哪个 @声明」（callLabelAt 可以指定同名函数的
    // 非首份声明），这正是段的身份。
    if (!m_position.callStack.isEmpty()) return m_position.callStack.last().entryLine;
    // 没有帧（系统入口的直接执行）：直接读行的 segmentStart —— 装载期写入的
    // 段起点下标；**不再按函数名回查**（同名 @F 的两段会回查到错误的那一份）。
    const LogicalLine* line = lineAt(m_position.script, m_position.line);
    return line ? line->segmentStart : -1;
}

bool EraParseTable::resolveJumpTarget(const QString& label, int& position) {
    PositionEffects fx;
    const bool ok = position::resolveJumpTarget(m_position, makeScriptView(), label, position, fx);
    emitEffects(fx);   // 跨脚本命中时会亮 memorySpaceChanged（旧实现同样发）
    return ok;
}

bool EraParseTable::resolveJumpToScript(const QString& scriptName, const QString& label, int& position) {
    PositionEffects fx;
    const bool ok =
        position::resolveJumpToScript(m_position, makeScriptView(), scriptName, label, position, fx);
    emitEffects(fx);
    return ok;
}

QString EraParseTable::getCurrentScript() const {
    return m_position.script;
}

// ===========================================================================
// 位置区 (Position region)
//
// 全部算法在 position_state.cpp（namespace position：PositionState + ScriptView
// -> PositionEffects 的纯函数）。这里每个方法只做三件事：
//   ① 打包视图（两个指针）  ② 调自由函数  ③ 按 Effects 发信号
// —— 类里不再有任何一行位置算术。信号顺序写死在 emitEffects（见
// position_state.h 的契约；唯一例外是 clear()，它按旧顺序自己发两条）。
// ===========================================================================

ScriptView EraParseTable::makeScriptView() const {
    // 只打包指针，不读取内容（与 makeIrView 同形）。
    ScriptView view;
    view.scripts = &m_scripts;
    view.labelIndex = &m_labelIndex;
    return view;
}

void EraParseTable::emitEffects(const PositionEffects& fx, const QString& jumpLabel) {
    // 规范顺序（逐方法与旧实现核对过）：
    //   callStackChanged -> memorySpaceChanged -> positionChanged -> jumpRequested
    // 载荷取自转移**之后**的状态：旧实现 emit 时读的正是同一批值
    //（jumpRequested 的 targetPosition 就是刚设好的 PC）。
    // 实参 = 发信号这一刻的栈深（emit 同步；栈深只有 callStack.size() 一个来源）。
    if (fx.callStackChanged)   emit callStackChanged(m_position.callStack.size());
    if (fx.memorySpaceChanged) emit memorySpaceChanged(m_position.script);
    if (fx.positionChanged)    emit positionChanged(m_position.script, m_position.line);
    if (fx.jumpRequested)      emit jumpRequested(m_position.script, jumpLabel, m_position.line);
}

const QString& EraParseTable::currentScript() const {
    return m_position.script;
}

int EraParseTable::currentLine() const {
    return m_position.line;
}

int EraParseTable::depth() const {
    return m_position.callStack.size();   // 栈深的唯一来源
}

const QList<Frame>& EraParseTable::callStack() const {
    return m_position.callStack;
}

Frame EraParseTable::currentFrame() const {
    if (m_position.callStack.isEmpty()) {
        return Frame();
    }
    return m_position.callStack.last();
}

void EraParseTable::restorePosition(const PositionState& saved) {
    const bool switched = m_position.script != saved.script;
    m_position = saved;
    PositionEffects fx;
    fx.callStackChanged = true;
    fx.memorySpaceChanged = switched;
    fx.positionChanged = true;
    emitEffects(fx);
}

bool EraParseTable::hasPosition() const {
    return !m_position.script.isEmpty();
}

QString EraParseTable::executionScopeKey() const {
    // 段身份文本 = 装载期写进行里的 scopeKey（不是函数名）。空 = 尚未装载/手工行。
    const LogicalLine* line = lineAt(m_position.script, m_position.line);
    return line ? line->scopeKey : QString();
}

eravar::ScopeId EraParseTable::executionScopeId() const {
    return position::executionScopeId(m_position, makeScriptView());
}

void EraParseTable::resetPosition() {
    // 亮 callStackChanged -> positionChanged（规范顺序）。
    emitEffects(position::reset(m_position));
}

void EraParseTable::setPosition(const QString& script, int line, bool jumped) {
    PositionEffects fx;
    position::setPosition(m_position, makeScriptView(), script, line, jumped, fx);
    emitEffects(fx);
}

void EraParseTable::advance() {
    PositionEffects fx;
    position::advance(m_position, fx);
    emitEffects(fx);
}

bool EraParseTable::jumpToLine(int line) {
    PositionEffects fx;
    const bool ok = position::jumpToLine(m_position, makeScriptView(), line, fx);
    emitEffects(fx);
    return ok;
}

bool EraParseTable::jumpToLabel(const QString& label) {
    PositionEffects fx;
    const bool ok = position::jumpToLabel(m_position, makeScriptView(), label, fx);
    emitEffects(fx, label);   // jumpRequested 的载荷：label + 刚设好的 PC
    return ok;
}

// @函数标签解析的具体判据（全局 first-wins / $ 标签不可调用 /
// 全局索引 O(1) 而非 1500 脚本扫描 / eraMegaten 的同名 $PRINT_TITLE）见
// position_state.h 的 resolveCallableLabel 契约；这里只做转发。
bool EraParseTable::resolveCallableLabel(const QString& label, QString& targetScript,
                                         int& targetLine) const {
    return position::resolveCallableLabel(m_position, makeScriptView(), label,
                                          targetScript, targetLine);
}

bool EraParseTable::callLabel(const QString& label, bool advanceWasCalled) {
    PositionEffects fx;
    const bool ok =
        position::callLabel(m_position, makeScriptView(), label, advanceWasCalled, fx);
    emitEffects(fx);
    return ok;
}

bool EraParseTable::callLabelWithReturn(const QString& label, int returnLine) {
    PositionEffects fx;
    const bool ok =
        position::callLabelWithReturn(m_position, makeScriptView(), label, returnLine, fx);
    emitEffects(fx);
    return ok;
}

bool EraParseTable::jumpLabel(const QString& label) {
    // 空栈退化 / 非空栈压 isJump 帧（继承当前帧返回地址）的完整契约见
    // position_state.h 的 jumpLabel 注释（C# IsJump + Return 的递归语义）。
    PositionEffects fx;
    const bool ok = position::jumpLabel(m_position, makeScriptView(), label, fx);
    emitEffects(fx);
    return ok;
}

void EraParseTable::transferToCallable(const QString& label, const QString& script, int line,
                                       bool jump, int returnLine) {
    PositionEffects fx;
    if (jump) {
        position::jumpToCallable(m_position, makeScriptView(), label, script, line, fx);
    } else {
        position::callCallable(m_position, label, script, line,
                               returnLine >= 0 ? returnLine : m_position.line + 1, fx);
    }
    // The name-based jumpLabel API emits an empty label for a top-level JUMP.
    emitEffects(fx);
}

bool EraParseTable::returnFromCall() {
    PositionEffects fx;
    const bool ok = position::returnFromCall(m_position, makeScriptView(), fx);
    emitEffects(fx);
    return ok;
}

void EraParseTable::switchToMemorySpace(const QString& scriptName) {
    PositionEffects fx;
    position::switchToMemorySpace(m_position, scriptName, fx);
    emitEffects(fx);
}

// ---------------------------------------------------------------------------
// 变量表：解析 #DIM/#DIMS/#GLOBAL/#GLOBALS/#PRIVATE，并把类型回填到 AST
//
// 实现已整体搬到 declaration_scan.cpp（declscan::registerDeclarationText）：
// 它是**唯一**的声明登记实现，「先登记再构造 AST」的预登记、未预登记路径的
// loadScript、以及脚本级构建的前置步骤（buildScriptAst）都用它。
// ---------------------------------------------------------------------------

void EraParseTable::beginDeclarationPreRegistration() {
    m_declarationsPreRegistered = true;
    // 预登记 = 一次装载的开始：并行解析线程从这里起只允许查声明（见
    // ErbLoader::parseOneFileReadOnly 的前置断言），不允许再插入新声明。
    if (m_phase == LoadPhase::Empty) m_phase = LoadPhase::Loading;
}

void EraParseTable::preRegisterHeaderDeclarations(const QList<const declscan::Scan*>& headers) {
    QList<const declscan::DeclarationSite*> sites;
    for (const auto* scan : headers) {
        // Withdraw all replaced header versions before folding any dependencies.
        prepareScriptDeclarations(scan->scriptName);
        m_declarationScripts.insert(scan->scriptName);
        for (const auto& site : scan->declarations) sites.append(&site);
        declscan::reportScanDiagnostics(m_diagnostics, *scan);
    }
    declscan::registerHeaderDeclarations(m_variables, m_diagnostics, m_variableStorage, sites,
                                         m_constantTable);
}

void EraParseTable::preRegisterDeclaration(const declscan::DeclarationSite& site) {
    prepareScriptDeclarations(site.scriptName);
    m_declarationScripts.insert(site.scriptName);
    // 段身份/私有-广域判定由扫描器给出（declaration_scan.cpp 的 scopeKeyOf），
    // 这里只按声明种类选登记入口 —— 不重算、也不再判一次「哪行算声明」。
    if (site.kind == declscan::DeclarationKind::ScopedVariable) {
        // VARI/VARS：走带告警的登记入口（函数外的声明无法绑定到标签）。
        registerScopedVariableLine(site.rawLine, site.position, site.function, site.scriptName,
                                   site.segmentStart);
        return;
    }
    // 预登记必须消费与单文件/工具路径相同的 DeclarationSite，尤其是普通数组
    // 初值中的常量名；直接走旧入口会绕过统一的初值解析，令 FL3.8 的部件顺序表
    // 只得到一串 0。
    declscan::registerDeclaration(m_variables, m_diagnostics, m_variableStorage, site, m_constantTable);
}

void EraParseTable::finishDeclarationPreRegistration() {
    // 声明全部就绪：结算常量求值器 / 维数 / 全局初值 / 用户函数类型。
    resolveGlobalDeclarations();
}

// 每个脚本版本先准备声明，再构建 AST，最后安装 ScriptData。
// prepared 状态由安装消费；预登记的多个站点以及随后的 build/load 共用一次准备。
void EraParseTable::prepareScriptDeclarations(const QString& scriptName) {
    if (m_preparedDeclarationScripts.contains(scriptName)) return;
    m_preparedDeclarationScripts.insert(scriptName);
    const auto old = m_scripts.constFind(scriptName);
    if (old == m_scripts.constEnd()) return;
    // C# ErbLoader.cs:343 calls IfFileLoadClearLabelWithPath(filename) before
    // reading the replacement. Under I3 the port also withdraws version-owned
    // declarations/diagnostics here, before pre-registration or AST construction.
    // The prepared marker makes this once-only: loadScript must preserve the
    // incoming diagnostics, even when it follows preRegister/buildScriptAst.
    QSet<QString> staleFiles;
    for (const LogicalLine& line : old->lines) staleFiles.insert(line.position.filename);
    if (!old->path.isEmpty()) staleFiles.insert(old->path);
    m_diagnostics.removeOriginFiles(DiagOrigin::Load, staleFiles);
    for (int i = 0; i < old->lines.size(); ++i) {
        if (old->lines.at(i).kind == LineKind::FunctionLabel)
            m_variables.removeLocalScope(eravar::segmentKeyText(scriptName, i));
    }
    m_variables.removeGlobalDeclarationsFrom(scriptName);
    if (m_variableStorage) m_variableStorage->removeCharaDataDeclarationsFrom(scriptName);
    m_declarationScripts.remove(scriptName);
}

// Bind explicit RejectLine facts to the matching source position on every AST path.
// A report-only #DIM warning leaves an inert Preprocessor node for source indexing.
void EraParseTable::applyDeclarationErrors(QList<LogicalLine>& lines) const {
    QHash<QString, QHash<int, QString>> errors;
    for (const auto& diagnostic : m_diagnostics.all()) {
        const bool declarationError = diagnostic.code == QLatin1String(DiagCode::kDeclError);
        const bool unknownDeclarationInstruction =
            diagnostic.code == QLatin1String(DiagCode::kSharpLine)
            && diagnostic.message.startsWith(QStringLiteral("未识别的变量声明指令 #"));
        if ((declarationError || unknownDeclarationInstruction)
            && diagnostic.effect == DiagEffect::RejectLine)
            errors[diagnostic.file].insert(diagnostic.line, diagnostic.message);
    }
    for (LogicalLine& line : lines) {
        const auto file = errors.constFind(line.position.filename);
        if (file == errors.cend()) continue;
        const auto error = file->constFind(line.position.lineNumber);
        if (error == file->cend()) continue;
        line.isError = true;
        line.mutableErrMes() = *error;
    }
}

void EraParseTable::registerScriptDeclarations(const QString& scriptName,
                                              const declscan::Scan& scan) {
    // 预登记和 buildScriptAst 都标记本脚本；不能按会话布尔值跳过，
    // 因为同一会话中也可能替换一个已经安装的脚本版本。
    if (m_declarationScripts.contains(scriptName)) return;
    m_declarationScripts.insert(scriptName);
    // 独立 ERH 也跑同一批处理（批次仅含本文件）。ERB 的 SharpDirective 与
    // VARI/VARS 都走 registerDeclaration 按 kind 分流（函数外的 VARI/VARS 不登记，
    // 告警只由预登记路径给出）。
    declscan::registerScannedDeclarations(m_variables, m_diagnostics, m_variableStorage, scan, m_constantTable);
}

void EraParseTable::parseVariableDeclarationText(const QString& rawLine, const ScriptPosition& position,
                                                const QString& currentFunction, const QString& scopeKey,
                                                bool isHeaderFile) {

    // 唯一实现：declaration_scan.cpp（预登记 / loadScript / 构建期视图共用）。
    declscan::registerDeclarationText(m_variables, m_diagnostics, m_variableStorage, rawLine,
                                      position, currentFunction, scopeKey, isHeaderFile, {}, m_constantTable);

}

// ---------------------------------------------------------------------------
// VARI / VARS（emuera.em 的**作用域变量声明**）--------------------------------
//
//   `VARI NAME`                  → 整数标量私有变量（初值 0）
//   `VARI NAME = <整数表达式>`     → 声明 + 初值
//   `VARI NAME, l1{, l2{, l3}}`  → 1/2/3 维整数数组（**不写初值**）
//   `VARS ...`                   → 同上的字符串版（初值须用双引号包围）
//
// VARI/VARS 直接登记动态私有变量，不走 #DIM/#DIMS 的名字冲突检查；
// 初值在**运行期**写到元素 0（且仅当长度恰为 1）。是 emuera.net 系
// 的私有扩展，受 setting.json 的 UseScopedVariableInstruction 门控
//（默认关闭；FL3.8 的 setting.json 显式开了）。依据见
// test/data/commands/VARI.md / VARS.md（emuera.em 源码逐行推定）。
//
// 本移植此前把 VARI/VARS 登记为**静默跳过桩**：声明被丢掉 → 同函数的
// `TEXT = "…"` 被当成「未声明变量」（全局槽），并且收尾的作用域检查会把
// 每一处使用报成「变量 TEXT 在本函数中未定义」（FL3.8 有 2469 处噪声）。
// 这里补上「登记私有变量」这一步；运行期初值见 ExecutionEngine。
// ---------------------------------------------------------------------------

bool EraParseTable::isScopedVariableLine(const QString& rawLine) {
    return loadpass::isScopedVariableLine(rawLine);
}

void EraParseTable::registerScopedVariableLine(const QString& rawLine, const ScriptPosition& position,
                                               const QString& function, const QString& scriptName,
                                               int segmentStart) {
    const loadpass::ScopedVarSpec spec = loadpass::parseScopedVarSpec(rawLine);
    if (!spec.ok) return;
    if (function.isEmpty()) {
        // C# 把 VARI/VARS 绑到「当前函数标签」（ParentLabelLine）；函数外没有
        // 可绑的标签。这里按「不登记」处理并留一条告警，避免造出一个假的广域变量。
        m_diagnostics.add(DiagSeverity::Warning, DiagCode::kSharpLine, position.filename,
                          position.lineNumber, position.column, 0,
                          QCoreApplication::translate("ParseDiagnostics",
                              "%1 只能用在函数内（函数声明之外的声明会被忽略）")
                              .arg(spec.isStr ? QStringLiteral("VARS") : QStringLiteral("VARI")));
        return;
    }
    declscan::DeclarationSite site;
    site.kind = declscan::DeclarationKind::ScopedVariable;
    site.rawLine = rawLine;
    site.position = position;
    site.function = function;
    site.scriptName = scriptName;
    site.segmentStart = segmentStart;
    site.scopeKey = segmentStart < 0 ? QString() : eravar::segmentKeyText(scriptName, segmentStart);
    declscan::registerDeclaration(m_variables, m_diagnostics, m_variableStorage, site, m_constantTable);
}

void EraParseTable::applyScopedVariableLine(LogicalLine& line, const QString& function,
                                            const QString& scopeKey) {
    const loadpass::ScopedVarSpec spec = loadpass::parseScopedVarSpec(line.raw);
    if (!spec.ok) return;
    // 声明本身**已在 loadScript 开头**按 declscan 的扫描结果登记（先登记后使用）；
    // 这里只重建运行期交接用的操作数，不再登记。
    if (function.isEmpty()) { line.arguments.clear(); return; }

    // 运行期交接用两个操作数：
    //   [0] 目标变量（AST = VariableNode，供既有赋值路径复用）
    //   [1] 初值（若有；VARS 是字面量字符串 —— 按 C# 不走 FORM 解析）
    // 无初值时只留 [0]，ExecutionEngine 什么都不写（对齐 C# 的「空 else」）。
    // 表达式按**段身份**解析（与私有域/形参名表同一个键；function 只是函数名事实）。
    Operand target(spec.name);
    target.ast = expressionAstInScope(spec.name, scopeKey, /*quiet=*/true);
    line.arguments = { target };
    if (spec.hasInit) {
        Operand init(spec.init);
        if (spec.isStr) {
            init.ast = QSharedPointer<LiteralNode>::create(spec.init);
        } else {
            init.ast = expressionAstInScope(spec.init, scopeKey, /*quiet=*/true);
            if (!init.ast) return;   // 初值无法解析：声明仍在，只是这次不写初值
        }
        line.arguments.append(init);
    }
}


// ---------------------------------------------------------------------------
// 收尾步骤 4/5/6 + CALL 实参校验：实现已搬到 parse_checks.cpp（自由函数，输入是
// 只读的 ParseIrView）。这里只留同名 forwarder —— 保住 public API（LSP / 测试 /
// CLI 在用）与收尾 pass 表里的 lambda（转调这些 run*），行为与诊断逐条不变。
//
// 三个步骤**只读**：不写 m_scripts / 不改 AST / 不改装载状态。因此它们可以脱离
// EraParseTable 单独调用（见 test_parse_checks.cpp）。
//
// 重跑幂等由**数据**表达，不靠调用方纪律：每个 pass 每次运行先把诊断收进一个
// 全新 sink，再按 origin 整体替换自己的切片（ParseDiagnostics::replaceOrigin）。
// 于是「跑 N 次」与「跑 1 次」逐字节相同；调用方不需要数次数，也没有「整表清空」
// 这一步可以忘（clearDiagnostics 已随该纪律一起删除）。
// 切片身份是 **pass 编号**（Pass1..Pass7），不是「谁先跑」：markLoadComplete 的
// 驱动对 1..7 一视同仁（独立 sink -> 跑或跳过 -> replaceOrigin）。
// ---------------------------------------------------------------------------
loadpass::LoadContext EraParseTable::makeLoadContext() {
    // 只打包引用/指针，不读取内容；表本身仍由 EraParseTable 持有。
    // 诊断**不在视图里**：每次 pass 运行的 sink 是显式参数（见 load_passes.h）。
    return loadpass::LoadContext{
        m_scripts, m_variables, m_functions, m_constantTable, m_variableStorage,
        m_evaluator, m_gameBaseData, m_labelIndex, m_paramNamesBySegment,
        m_declarationsResolved, m_constProvidersReady, m_strictLoadDiagnostics,
        &m_orphanDeclarationSites};
}

parsecheck::ParseIrView EraParseTable::makeIrView() const {
    parsecheck::ParseIrView view;
    view.scripts = &m_scripts;
    view.labelIndex = &m_labelIndex;
    view.variables = &m_variables;
    view.constantTable = m_constantTable;
    view.storage = m_variableStorage;
    view.functions = &m_functions;
    return view;
}

void EraParseTable::runResolveStaticTargets(ParseDiagnostics& sink) const {
    parsecheck::resolveStaticTargets(makeIrView(), sink);
}

void EraParseTable::resolveStaticTargets() {
    if (!readOnlyPassAllowed("resolveStaticTargets")) return;
    // 本次运行独占一个 sink：不读旧诊断、不受旧切片影响。
    ParseDiagnostics sink;
    runResolveStaticTargets(sink);
    m_diagnostics.replaceOrigin(DiagOrigin::Pass4, sink.all());
}

void EraParseTable::checkCallStatementArgs(const LogicalLine& line, const QString& target) {
    // 不是 pass 表的独立步骤（由 resolveStaticTargets 内部同款逻辑调用）：
    // 只要求同一个阶段，不单独计数。诊断直接进容器、origin 保持 Load ——
    // 这是公开的单条校验入口，不属于任何可重跑切片（见报告「未改的隐患」）。
    if (!isBoundOrLater()) {
        qWarning().noquote() << QCoreApplication::translate("LoadWarnings", "[parse] checkCallStatementArgs 在装载完成绑定之前调用，忽略（当前阶段")
                             << loadPhaseName(m_phase) << "）";
        return;
    }
    parsecheck::checkCallStatementArgs(makeIrView(), line, target, m_diagnostics);
}

void EraParseTable::runCheckStructures(ParseDiagnostics& sink) const {
    parsecheck::checkStructures(makeIrView(), sink);
}

void EraParseTable::checkStructures() {
    if (!readOnlyPassAllowed("checkStructures")) return;
    ParseDiagnostics sink;
    runCheckStructures(sink);
    m_diagnostics.replaceOrigin(DiagOrigin::Pass5, sink.all());
}

void EraParseTable::runCheckStaticValues(ParseDiagnostics& sink) const {
    parsecheck::checkStaticValues(makeIrView(), sink);
}

void EraParseTable::checkStaticValues() {
    if (!readOnlyPassAllowed("checkStaticValues")) return;
    ParseDiagnostics sink;
    runCheckStaticValues(sink);
    m_diagnostics.replaceOrigin(DiagOrigin::Pass6, sink.all());
}


// ---------------------------------------------------------------------------
// 收尾步骤 7（可选）：定义了但从未被调用的函数（对齐 C# 的 FunctionNotCalledWarning）
//
// C# 的做法（ErbLoader.checkScript 后半段）：
//   * 「根」= 事件/系统标签（@EVENT…/@SYSTEM_…，Depth=0）+ 带 #FUNCTION(S) 的标签；
//   * setJumpTo 每解析出一个 CALL/JUMP 的**静态**目标，就把该标签的 Depth 记为
//     根深度 +1，于是从根出发做广度遍历就能得到「可达 = 被调用」的集合；
//   * 只要出现过 CALLFORM 系（名字运行期求值）或 TRYCALLLIST/TRYJUMPLIST，
//     就**整体放弃**这个判定（useCallForm）——名字在运行期才知道，静态没有依据；
//   * 剩下 Depth 仍为 -1 的标签就是「定义了但没被调用」。
//
// 本实现同判据（含 useCallForm 的整体放弃）。默认**关闭**：C#
// `関数が呼び出されなかった警告の扱い` 的默认值就是 IGNORE，eraTW 也显式写了 IGNORE，
// 而且它用了大量 CALLFORM —— 两条都命中，开着也不会有什么输出。
// ---------------------------------------------------------------------------
void EraParseTable::runCheckNotCalledFunctions(ParseDiagnostics& sink) const {
    // 是否运行由驱动端的 gate 决定（数据）；这里再守一道，防止直接调用绕过
    // gate —— 不产诊断时调用方会把 Pass7 切片替换为空，正是期望语义。
    if (!m_functionNotCalledWarning) return;

    // 1) 收集全部函数标签（含同名重复声明）与「是否是根」
    struct LabelInfo { QList<const LogicalLine*> declLines; bool root = false; bool called = false; };
    QHash<QString, LabelInfo> labels;
    QList<QString> order;
    for (auto script = m_scripts.constBegin(); script != m_scripts.constEnd(); ++script) {
        for (const LogicalLine& line : script.value().lines) {
            if (line.kind != LineKind::FunctionLabel) continue;
            const QString key = line.labelName.toUpper();
            auto it = labels.find(key);
            if (it == labels.end()) {
                it = labels.insert(key, LabelInfo{});
                order.append(key);
            }
            it->declLines.append(&line);
            if (const UserFunctionDecl* decl = userFunction(key)) {
                if (decl->isEvent || decl->isSystem || decl->isMethod) it->root = true;
            }
        }
    }

    // 2) useCallForm：CALLFORM 系 / TRYCALLLIST 系一旦出现，名字就是运行期求值的，
    //    静态无从判定「没被调用」—— 整体放弃（与 C# 一致）。
    for (auto script = m_scripts.constBegin(); script != m_scripts.constEnd(); ++script) {
        for (const LogicalLine& line : script.value().lines) {
            switch (line.runnerInstruction) {
            case RunnerInstruction::StringCall:
            case RunnerInstruction::CALLFORM:
            case RunnerInstruction::CALLFORMF:
            case RunnerInstruction::JUMPFORM:
            case RunnerInstruction::GOTOFORM:
            case RunnerInstruction::TRYCALLLIST:
            case RunnerInstruction::TRYJUMPLIST:
            case RunnerInstruction::GOTOLIST:
                return;
            default:
                break;
            }
        }
    }

    // 3) 调用图：函数体 -> 静态目标（statement 的 CALL/JUMP 与表达式里的用户函数）
    QHash<QString, QSet<QString>> edges;
    QList<QString> pending;
    for (auto script = m_scripts.constBegin(); script != m_scripts.constEnd(); ++script) {
        QString current;
        for (const LogicalLine& line : script.value().lines) {
            if (line.kind == LineKind::FunctionLabel) {
                current = line.labelName.toUpper();
                continue;
            }
            if (current.isEmpty()) continue;
            const auto mark = [&](const QString& target) {
                if (target.isEmpty()) return;
                edges[current].insert(target.toUpper());
            };
            switch (line.runnerInstruction) {
            case RunnerInstruction::CALL:
            case RunnerInstruction::CALLF:
            case RunnerInstruction::JUMP:
                if (!line.arguments.isEmpty()) {
                    QString name = line.arguments.first().raw.trimmed();
                    if (name.startsWith(QLatin1Char('@'))) name.remove(0, 1);
                    if (!name.contains(QLatin1Char('%')) && !name.contains(QLatin1Char('{'))
                        && !name.contains(QLatin1String("[[")))
                        mark(name);
                }
                break;
            default:
                break;
            }
            // 表达式里的用户函数调用（`X = USERFUNC(…)`）同样算「被调用」
            const auto scanAst = [&](const QSharedPointer<ExpressionNode>& ast) {
                if (!ast) return;
                walkExpression(*ast, [&](ExpressionNode& node) {
                    if (node.kind() != NodeKind::Function) return;
                    const auto& fn = static_cast<const FunctionNode&>(node);
                    if (fn.isUserFunction()) mark(fn.name());
                });
            };
            for (const Operand& op : line.arguments) scanAst(op.ast);
            scanAst(line.condition);
            for (const auto& ast : line.assignmentAsts) scanAst(ast);
        }
    }

    // 4) 从根出发做广度遍历
    QList<QString> queue;
    for (auto it = labels.constBegin(); it != labels.constEnd(); ++it) {
        if (it->root) queue.append(it.key());
    }
    for (int i = 0; i < queue.size(); ++i) {
        const QString key = queue.at(i);
        auto lit = labels.find(key);
        if (lit != labels.end()) {
            if (lit->called) continue;
            lit->called = true;
        }
        for (const QString& next : edges.value(key)) {
            const auto nit = labels.constFind(next);
            if (nit == labels.constEnd() || nit->called) continue;
            queue.append(next);
        }
    }

    // 5) 报「定义了但没被调用」
    for (const QString& key : order) {
        const LabelInfo& info = labels.value(key);
        if (info.called || info.root) continue;
        for (const LogicalLine* line : info.declLines) {
            sink.add(DiagSeverity::Warning, DiagCode::kNotCalled,
                line->position.filename, line->position.lineNumber, line->position.column, 0,
                QCoreApplication::translate("ParseDiagnostics",
                    "函数 @%1 已定义但从未被调用").arg(line->labelName));
        }
    }
}

void EraParseTable::resolveGlobalDeclarations() {
    // 实现已搬到 load_passes.cpp（自由函数，输入是可写的 LoadContext）。
    loadpass::LoadContext ctx = makeLoadContext();
    loadpass::resolveGlobalDeclarations(ctx);
    // 预登记结算也会跑 resolveUserFunctionTypes：把回填结果同步回贡献副本。
    syncFunctionContributionsFromWinners();
}

// 收尾 pass 表：顺序 = 执行顺序（markLoadComplete 只负责按表驱动）。
//   run        —— 本步唯一的可调用体（1/2/3 = loadpass 自由函数指针；
//                 4/5/6/7 = 只捕获 self 的 lambda，转调私有 run*）；
//   origin     —— 该步诊断切片的身份（数据；驱动端用 replaceOrigin 整体替换，
//                 gate 关闭时替换为空）；
//   gate       —— 该步受哪个开关门控（数据；驱动逻辑只有一处求值）；
//   phaseAfter —— 该步完成后允许进入的阶段（数据；只读步骤 4-7 要求 Bound）。
std::array<EraParseTable::LoadPass, 7> EraParseTable::makeLoadPasses(EraParseTable& self) {
    // 4/5/6/7 的 lambda 第一个参数**无名**：lambda 体内根本提不到可写的
    // LoadContext，只能 self.runXxx(sink)；那些成员是 const，内部 makeIrView()
    // 也只给出 const 指针 —— 「只读步骤不能写 IR」在编译期仍然成立，
    // 且不依赖「驱动记得别传 ctx」这种纪律。
    return {{
        {"1/6 全局声明定稿(resolveGlobalDeclarations)", &loadpass::resolveGlobalDeclarationsStep,
         DiagOrigin::Pass1, LoadPassGate::Always, LoadPhase::Loading},
        {"2/6 就地定型(finalizeBindings)", &loadpass::finalizeBindings,
         DiagOrigin::Pass2, LoadPassGate::Always, LoadPhase::Loading},
        {"3/6 参数校验(finalizeValidation)", &loadpass::finalizeValidation,
         DiagOrigin::Pass3, LoadPassGate::Always, LoadPhase::Bound},
        {"4/6 跳转目标解析(resolveStaticTargets)",
         [&self](loadpass::LoadContext&, ParseDiagnostics& sink) {
             self.runResolveStaticTargets(sink);
         },
         DiagOrigin::Pass4, LoadPassGate::Always, LoadPhase::Bound},
        {"5/6 结构配对检查(checkStructures)",
         [&self](loadpass::LoadContext&, ParseDiagnostics& sink) {
             self.runCheckStructures(sink);
         },
         DiagOrigin::Pass5, LoadPassGate::Always, LoadPhase::Bound},
        {"6/6 静态值检查(checkStaticValues)",
         [&self](loadpass::LoadContext&, ParseDiagnostics& sink) {
             self.runCheckStaticValues(sink);
         },
         DiagOrigin::Pass6, LoadPassGate::Always, LoadPhase::Bound},
        {"7(可选) 未被调用函数检查(checkNotCalledFunctions)",
         [&self](loadpass::LoadContext&, ParseDiagnostics& sink) {
             self.runCheckNotCalledFunctions(sink);
         },
         DiagOrigin::Pass7, LoadPassGate::NotCalledWarning, LoadPhase::Finalized},
    }};
}

const char* EraParseTable::loadPhaseName(LoadPhase phase) {
    switch (phase) {
    case LoadPhase::Empty:     return "Empty";
    case LoadPhase::Loading:   return "Loading";
    case LoadPhase::Bound:     return "Bound";
    case LoadPhase::Finalized: return "Finalized";
    }
    return "?";
}

bool EraParseTable::isGateOpen(LoadPassGate gate) const {
    switch (gate) {
    case LoadPassGate::Always:            return true;
    case LoadPassGate::NotCalledWarning:  return m_functionNotCalledWarning;
    }
    return true;
}

bool EraParseTable::readOnlyPassAllowed(const char* entryName) const {
    if (!isBoundOrLater()) {
        qWarning().noquote() << "[parse]" << entryName
                             << QCoreApplication::translate("LoadWarnings", "在装载完成绑定之前调用，忽略（当前阶段")
                             << loadPhaseName(m_phase) << "）";
        return false;
    }
    return true;
}

void EraParseTable::markLoadComplete() {
    // 装载收尾（唯一入口）：全局声明定稿 → 全体脚本就地定型/重绑 → 统一出诊断。
    // 必须在**全部**声明就绪后进行：跨文件前向引用（先装载的文件调用后装载文件的
    // 函数）此刻才可解析；诊断随后统一产生，不重复。各步串行（eraTW 桌面 13s+，
    // Android 更久），逐步留痕以便真机上定位「卡在收尾的哪一步」。
    if (m_phase == LoadPhase::Finalized) {
        // 定义好的越界行为：no-op（不重复产出诊断）。
        qWarning().noquote() << QCoreApplication::translate("LoadWarnings", "[parse] markLoadComplete 重复调用：已定型，忽略");
        return;
    }
    QElapsedTimer completeTimer;
    completeTimer.start();
    for (const LoadPass& pass : m_loadPasses) {
        // 本次运行的诊断切片：独立 sink（不读旧诊断、不受旧切片影响）。
        ParseDiagnostics sink;
        // 先拿到「本次是否运行」的事实 —— gate 关闭的步骤也要走到下面的
        // replaceOrigin，把上一次开启时留下的切片替换成**空**（否则残留）。
        const bool run = isGateOpen(pass.gate);
        if (run) {
            const qint64 stepMs = completeTimer.elapsed();   // 每步重置 = 单步耗时口径
            qInfo().noquote() << "[parse] 收尾步骤" << pass.label << "开始";
            // 唯一的调用写法：7 条表项形态相同。LoadContext 只是引用/指针打包
            // （无 I/O、无分配），4/5/6/7 的 lambda 参数无名、用不到它；
            // 为「用不到」再分一次派就又把形态差异放回驱动了。
            loadpass::LoadContext ctx = makeLoadContext();
            pass.run(ctx, sink);
            m_phase = pass.phaseAfter;
            qInfo().noquote() << "[parse] 收尾步骤" << pass.label << "完成:"
                              << (completeTimer.elapsed() - stepMs) << "ms";
        } else {
            qInfo().noquote() << "[parse] 收尾步骤" << pass.label << "被门控跳过（切片置空）";
        }
        // 盖章点唯一（ParseDiagnostics::replaceOrigin 内）：切片身份 = pass 编号，
        // 本次产出整体替换上一次的；跳过时 sink 为空 -> 清空该切片。
        m_diagnostics.replaceOrigin(pass.origin, sink.all());
    }
    // 步骤 1 回填的用户函数类型（脚本/形参）同步回按脚本的贡献副本：
    // 下一次同名脚本替换后，另一脚本的声明重新成为获胜者时不会丢掉类型信息。
    syncFunctionContributionsFromWinners();
    // 诊断定序：装载并行 + QHash 随机化哈希种子会让产生顺序在进程间漂移。
    // 排序只在收尾做一次（运行期不排序），让 dump_warnings/UI/MCP 输出可复现。
    m_diagnostics.sortForOutput();
    // 可选步骤被门控跳过时，循环里不会走到它的 phaseAfter。
    if (m_phase != LoadPhase::Finalized) m_phase = LoadPhase::Finalized;
    // 失效点④：收尾重绑（类型回填 / 赋值 AST 重建 / 常数定稿 / 函数类型）之后，
    // 任何在装载中途解析出的名字 AST 都可能带旧类型 —— 一律作废。
    invalidateRuntimeRefCache();
    qInfo().noquote() << "[parse] markLoadComplete：" << m_scripts.size() << "脚本"
                      << completeTimer.elapsed() << "ms";
}


// ---------------------------------------------------------------------------
// 字符串赋值 / #DIM 初值 / 用户函数类型：实现已搬到 load_passes.cpp（收尾步骤 2）。
// ---------------------------------------------------------------------------

void EraParseTable::applyPrivateVariableDefaults(const QString& scopeKey) {
    if (scopeKey.isEmpty()) return;
    // 「怎么写私有初值」是装载期静态（存储键 FUNC\x1fNAME、声明尺寸、初值表），
    // 每函数首调时构建一次计划，此后每次 CALL 只按计划直写存储 ——
    // 旧路径每次 CALL 都按裸名走 storageName（eraUpperKey 扫描 + 两次哈希）
    // + ensureArraySize（再解析一次）+ 逐项 setGlobal*D（每项再解析一次）。
    // applyPrivateVariableDefaults 恒在 enterCall 之后（被调函数作用域已就位），
    // 复合键解析与作用域无关（恒等），计划与旧路径结果一致。
    if (!m_variableStorage) return;
    for (const PrivateDefaultEntry& e : privateDefaultPlan(scopeKey))
        m_variableStorage->applyDeclaredDefault(e.storageKey, e.type, e.ensureSize,
                                                e.defaultInt, e.defaultFloat, e.defaultStr);
}

const QList<EraParseTable::PrivateDefaultEntry>&
EraParseTable::privateDefaultPlan(const QString& scopeKey) {
    const auto cached = m_privateDefaultPlans.constFind(scopeKey);
    if (cached != m_privateDefaultPlans.constEnd()) return cached.value();
    QList<PrivateDefaultEntry> plan;
    for (const VariableDecl& d : m_variables.localsOfRef(scopeKey)) {
        if (d.isConst || !d.isPrivate || d.isReference || d.isCharaData) continue;
        PrivateDefaultEntry e;
        e.storageKey = eravar::makePrivateStorageKey(scopeKey, d.name);
        e.type = d.type;
        e.ensureSize = d.lengths.isEmpty() ? 0 : d.lengths.first();
        e.defaultInt = d.defaultInt;
        e.defaultFloat = d.defaultFloat;
        e.defaultStr = d.defaultStr;
        plan.append(std::move(e));
    }
    return *m_privateDefaultPlans.insert(scopeKey, std::move(plan));
}

// ---------------------------------------------------------------------------
// HTML 字符串的**反向追踪**（装载器在装载期调用一次）
//
// 消费者驱动：从 `HTML_PRINT X` 出发向前回溯 X 的写链 ——
//
//     X = f1                 ← 基（最近的整赋值）
//     X += f2                ← 追加片段
//     X += f3
//     HTML_PRINT X           ← 消费者（本行）
//
// 只跟踪可证明的字面字符串写链，使用运行期 HTML 解析器检查拼接值。
// 诊断模板与运行期实参独立。HTML_PRINT 执行时仍读取当前变量值。
// ---------------------------------------------------------------------------
void EraParseTable::traceHtmlStringArguments() {
    // The trace contributes load diagnostics only. The consumer still reads the
    // assigned value, and HTML_PRINT still decides how to parse it at runtime.
    const auto simpleStringName = [this](const QSharedPointer<ExpressionNode>& ast,
                                         const QString& scope) -> QString {
        if (!ast || ast->kind() != NodeKind::Variable || !ast->isString()) return {};
        const auto& var = static_cast<const VariableNode&>(*ast);
        if (var.isArray() || var.characterData || var.readOnly) return {};
        const auto* decl = m_variables.find(var.name(), scope);
        if (decl && (decl->isReference || decl->isReferenceByName || decl->isCharaData
                     || decl->isConst)) return {};
        return eraUpperKey(var.name());
    };
    const auto fragmentWrite = [&](const LogicalLine& line, QString& name, bool& append)
        -> QSharedPointer<ExpressionNode> {
        if (line.kind != LineKind::Instruction || line.isError || !line.argument.typeOk
            || line.arguments.size() != 2) return {};
        const QString& op = line.assignOperator;
        if (op != QLatin1String("=") && op != QLatin1String("+=") && op != QLatin1String("'="))
            return {};
        name = simpleStringName(line.arguments[0].ast, line.scopeKey);
        if (name.isEmpty()) return {};
        append = op == QLatin1String("+=");
        // Mirror execution: = and += use the second operand (a FORM for string =).
        // '= uses the RHS list when present. A multi-cell write is outside this trace.
        if (op == QLatin1String("'=") && !line.assignmentAsts.isEmpty()) {
            if (line.assignmentAsts.size() != 1) return {};
            return line.assignmentAsts.first();
        }
        return line.arguments[1].ast;
    };
    const auto htmlPrintTarget = [&](const LogicalLine& line) -> QString {
        if (line.kind != LineKind::Instruction || line.isError || !line.argument.typeOk
            || AstBuilder::htmlPrintInfo(line.instructionToken).mode != AstBuilder::HtmlPrintMode::Default
            || line.arguments.size() != 1)
            return {};
        return simpleStringName(line.arguments[0].ast, line.scopeKey);
    };

    // Read only AST shapes whose text is fixed. Interpolations, including their
    // widths, stay with the assignment that evaluates them.
    const auto appendLiteral = [](const auto& self, const ExpressionNode& node, QString& text) -> bool {
        if (!node.isString()) return false;
        switch (node.kind()) {
        case NodeKind::Literal:
            text += static_cast<const LiteralNode&>(node).strValue();
            return true;
        case NodeKind::BinaryOp: {
            const auto& sum = static_cast<const BinaryOpNode&>(node);
            return sum.op().type() == TokenType::PLUS && sum.left() && sum.right()
                && self(self, *sum.left(), text) && self(self, *sum.right(), text);
        }
        case NodeKind::StrForm:
            for (const auto& part : static_cast<const StrFormNode&>(node).parts()) {
                if (part.type == StrFormPartType::Text) {
                    text += part.text;
                } else if (!part.expression || part.width || isKnown(part.expectedType)
                           || part.expression->kind() != NodeKind::StrForm
                           || !self(self, *part.expression, text)) {
                    return false;
                }
            }
            return true;
        default:
            return false;
        }
    };
    const auto literalText = [&](const ExpressionNode& node) -> std::optional<QString> {
        QString text;
        if (!appendLiteral(appendLiteral, node, text)) return std::nullopt;
        return text;
    };

    enum class Stop { Dynamic, ControlFlow, ScopeBreak, NoBase };
    Stop chainStop = Stop::Dynamic;
    int stoppedAtControl = 0;
    int stoppedAtScope = 0;
    int stoppedAtBase = 0;
    int singlePiece = 0;
    QString firstStop;

    const auto ignorable = [](const LogicalLine& line) {
        return line.kind == LineKind::Null || line.kind == LineKind::Preprocessor;
    };
    // Accept a two-arm IF only when both paths establish the same literal chain.
    const auto sameIfWriteChain = [&](const ScriptData& script, int endIf, const QString& var,
                                      QStringList& merged) -> bool {
        const auto& lines = script.lines;
        int opener = -1;
        for (auto it = script.ifBranches.constBegin(); it != script.ifBranches.constEnd(); ++it) {
            if (it.key() >= 0 && it.key() < lines.size() && lines.at(it.key()).jumpTo == endIf + 1) {
                opener = it.key();
                break;
            }
        }
        if (opener < 0 || lines.at(opener).scopeKey != lines.at(endIf).scopeKey) return false;
        const auto branchMarks = script.ifBranches.value(opener);
        if (branchMarks.size() != 1) return false;
        const int elseLine = branchMarks.first();
        if (elseLine <= opener || elseLine >= endIf
            || lines.at(elseLine).functionName != QLatin1String("ELSE")) return false;

        const auto collect = [&](int begin, int end, QStringList& path) {
            bool hasBase = false;
            for (int k = begin; k < end; ++k) {
                const auto& candidate = lines.at(k);
                if (ignorable(candidate)) continue;
                QString name;
                bool append = false;
                const auto value = fragmentWrite(candidate, name, append);
                if (!value || candidate.scopeKey != lines.at(endIf).scopeKey) return false;
                const auto text = literalText(*value);
                if (!text) return false;
                if (name != var) continue;
                if (!append) {
                    path.clear();
                    hasBase = true;
                }
                path.append(*text);
            }
            return hasBase;
        };
        QStringList other;
        return collect(opener + 1, elseLine, merged) && collect(elseLine + 1, endIf, other)
            && merged == other;
    };

    const auto traceChain = [&](const auto& self, const ScriptData& script, const QString& scope,
                                const QString& var, int before, bool allowTransfer,
                                QStringList& out) -> bool {
        const auto& lines = script.lines;
        QStringList tail;
        for (int j = before - 1; j >= 0; --j) {
            const auto& line = lines.at(j);
            if (ignorable(line)) continue;
            if (line.scopeKey != scope) {
                chainStop = Stop::ScopeBreak;
                return false;
            }
            if (line.functionName == QLatin1String("ENDIF")) {
                if (!sameIfWriteChain(script, j, var, out)) {
                    chainStop = Stop::ControlFlow;
                    return false;
                }
                out += tail;
                return true;
            }
            QString name;
            bool append = false;
            const auto value = fragmentWrite(line, name, append);
            if (!value) {
                chainStop = Stop::ControlFlow;
                return false;
            }
            if (name != var) {
                // Even an assignment to a different variable can call a method.
                if (literalText(*value)) continue;
                chainStop = Stop::ControlFlow;
                return false;
            }
            if (!append) {
                // A SIF immediately before this base can skip the write.
                int previous = j - 1;
                while (previous >= 0 && lines.at(previous).kind == LineKind::Null) --previous;
                if (previous >= 0 && lines.at(previous).runnerInstruction == RunnerInstruction::SIF
                    && lines.at(previous).jumpTo == j + 1) {
                    chainStop = Stop::ControlFlow;
                    return false;
                }
                const QString via = allowTransfer ? simpleStringName(value, scope) : QString();
                if (!via.isEmpty()) {
                    if (!self(self, script, scope, via, j, false, out)) return false;
                    out += tail;
                    return true;
                }
            }
            const auto text = literalText(*value);
            if (!text) return false;
            if (append) {
                tail.prepend(*text);
                continue;
            }
            out.append(*text);
            out += tail;
            return true;
        }
        chainStop = Stop::NoBase;
        return false;
    };

    int traced = 0;
    QStringList tracedAt;
    for (auto it = m_scripts.begin(); it != m_scripts.end(); ++it) {
        const QString& scriptName = it.key();
        ScriptData& script = it.value();
        for (int i = 0; i < script.lines.size(); ++i) {
            const auto& line = script.lines.at(i);
            const QString var = htmlPrintTarget(line);
            if (var.isEmpty()) continue;
            QStringList fragments;
            chainStop = Stop::Dynamic;
            if (!traceChain(traceChain, script, line.scopeKey, var, i, true, fragments)) {
                switch (chainStop) {
                case Stop::Dynamic: continue;
                case Stop::ControlFlow: ++stoppedAtControl; break;
                case Stop::ScopeBreak: ++stoppedAtScope; break;
                case Stop::NoBase: ++stoppedAtBase; break;
                }
                if (firstStop.isEmpty())
                    firstStop = QStringLiteral("%1:%2 %3").arg(scriptName).arg(line.position.lineNumber).arg(var);
                continue;
            }
            if (fragments.size() < 2) { ++singlePiece; continue; }
            const QString text = fragments.join(QString());
            auto markup = PrintTemplateCompiler::parseRuntimeMarkup(text);
            // Store the complete static IR for the load diagnostic pass. It has
            // no expression occurrences and is never attached to the consumer AST.
            auto compiled = QSharedPointer<CompiledPrintTemplate>::create();
            compiled->rawParts.append(StrFormPart::makeText(text));
            compiled->alignment = markup.alignment;
            compiled->noWrap = markup.noWrap;
            compiled->problems = std::move(markup.problems);
            compiled->parts.reserve(markup.parts.size());
            for (auto& part : markup.parts) {
                CompiledPrintTemplatePart templatePart;
                static_cast<PrintTemplatePart&>(templatePart) = std::move(part);
                compiled->parts.append(std::move(templatePart));
            }
            const auto sourceLine = line.position.lineNumber;
            script.lines[i].printTemplate = std::move(compiled);
            ++traced;
            if (tracedAt.size() < 8)
                tracedAt.append(QStringLiteral("%1:%2 %3(%4段)")
                                    .arg(scriptName).arg(sourceLine).arg(var).arg(fragments.size()));
        }
    }
    const int stopped = stoppedAtControl + stoppedAtScope + stoppedAtBase;
    if (traced > 0 || stopped > 0) {
        QString message = QStringLiteral("[parse] HTML_PRINT 字符串反向追踪： %1 条写链在装载期确认，"
                                         "%2 条停下（控制流/调用 %3，跨作用域 %4，无基 %5，"
                                         "单片段 %6）→ 打印时使用实际字符串")
                              .arg(traced).arg(stopped)
                              .arg(stoppedAtControl).arg(stoppedAtScope).arg(stoppedAtBase)
                              .arg(singlePiece);
        if (!firstStop.isEmpty())
            message += QStringLiteral("；首个停在 %1").arg(firstStop);
        if (traced > 0) message += QStringLiteral("\n    ") + tracedAt.join(QStringLiteral(", "));
        qInfo().noquote() << message;
    }
}


// 式中调用的强类型校验（复刻 C# Process.CalledFunction.ConvertArg）：
//
//   * 实参个数超过形参个数      -> 错误（C#「引数の数が…超えています」）
//   * 字符串实参 -> 整型形参    -> 错误（C#「文字列型から整数型に変換できません」，
//                                  任何配置下都不允许）
//   * 整型实参 -> 字符串形参    -> 允许（C# CompatiFuncArgAutoConvert /
//                                  「ユーザー関数の引数に自動的にTOSTRを補完する」；
//                                  eraTW 等实际游戏普遍设为 YES）
//
//   仅当形参类型来自真实声明（typeKnown：ARG/ARGS，或私有变量有 #DIM/#DIMS）才判定。

// ---------------------------------------------------------------------------
// 函数调用重绑 + 校验（对齐 C# IdentifierDictionary.GetFunctionMethod）
//
// 把每个 FunctionNode 重新解析为 内置函数 / 用户自定义函数 / 未定义函数，
// 并用最终（就地定型后）的实参 AST 复刻 C# FunctionMethod.CheckArgumentType()。
// 必须在**全部**脚本的变量类型定稿之后进行（跨文件前向引用此刻才可解析）。
// ---------------------------------------------------------------------------

// 收集一个 AST 里的函数调用告警（内置函数参数不符 / 未定义的函数）。
// 同一位置的重复 AST 引用去重；其它行/文件保留各自的诊断。
// 纯函数：只读 AST，结果写入 out —— 可在线程池上按脚本并行调用。
