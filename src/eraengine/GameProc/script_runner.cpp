#include "ast/print_template.h"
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
#include "script_runner.h"
#include "GameView/image_operation_queue.h"
#include "eraengine_log.h"
#include <algorithm>
#include <atomic>
#include <limits>
#include <optional>
#include <utility>
#include "era_parse_table.h"
#include "position_state.h"
#include "program_analysis.h"
#include "execution_engine.h"
#include "variable_storage.h"
#include "system_state_machine.h"
#include "ast/expression_evaluator.h"
#include "ast/string_compare.h"
#include "ast/ast_builder.h"
#include "ast/strform_parser.h"
#include <QDebug>
#include <QElapsedTimer>
#include <QMetaMethod>
#include <QHash>
#include <QScopeGuard>
#include <QSignalBlocker>
#include <QThread>
#include <QThreadPool>
#include <QScopedValueRollback>
#include <bit>
#include "system_variables.h"
#include <QCoreApplication>

namespace {
QVariant evaluateLoadedOperand(ExpressionEvaluator& evaluator, const execution::Argument& operand,
                               VariableStorage* storage, GameBaseData* baseData,
                               eravar::ScopeId scope) {
    if (operand.isString) return QVariant(operand.raw);
    if (!operand.value) throw std::runtime_error("Missing load-time operand AST");
    const auto value = evaluator.evaluate(*operand.value, storage, baseData, scope);
    if (!value.isValid()) throw std::runtime_error("Invalid operand expression");
    return value;
}
qint64 advanceLoopValue(qint64 value, qint64 step) {
    if (step > 0 && value > std::numeric_limits<qint64>::max() - step)
        return std::numeric_limits<qint64>::max();
    if (step < 0) {
        // INT_MIN is only an underflow when the current value is negative;
        // for a non-negative value, value + INT_MIN is representable.
        if (step == std::numeric_limits<qint64>::min())
            return value < 0 ? std::numeric_limits<qint64>::min() : value + step;
        if (value < std::numeric_limits<qint64>::min() - step)
            return std::numeric_limits<qint64>::min();
    }
    return value + step;
}

// Keep positional omissions, and unwrap a call only when it is the command
// itself. An expression such as MAX(1, 2) is one argument, not the envelope.
QList<execution::Argument> inputArgs(const execution::Instruction& line) {
    QList<execution::Argument> out;
    if (line.arguments.size() == 1 && line.arguments.first().value
        && line.arguments.first().value->kind() == NodeKind::Function) {
        const auto& call = static_cast<const execution::Call&>(*line.arguments.first().value);
        if (call.name() == line.functionName) {
            for (const auto& ast : call.arguments()) {
                execution::Argument field;
                field.value = ast;
                field.omitted = !ast;
                out.append(std::move(field));
            }
            return out;
        }
    }
    bool fieldHasValue = false;
    for (const execution::Argument& operand : line.arguments) {
        if (!operand.isString && operand.raw == QLatin1String(",")) {
            if (!fieldHasValue) {
                execution::Argument omitted;
                omitted.omitted = true;
                out.append(std::move(omitted));
            }
            fieldHasValue = false;
            continue;
        }
        out.append(operand);
        fieldHasValue = true;
    }
    return out;
}

// 「这个形参的缺省值是字符串」的唯一判据（两条绑定路径共用同一句）。
//
// C# 在装载期就把缺省值项解析成与形参**同型**的项（ErbLoader.parseLabel：
// `vTerm.GetOperandType() != def.GetOperandType()` 直接报「引数の型と初期値の型が
// 一致していません」），所以「Str 形参 + 声明了缺省值」就是字符串缺省值 ——
// 空串 `""` 也是缺省值，不能因为它「看起来是空的」就退化成整数零值。
// 旧判据多了一个 `&& !defaultStr.isEmpty()`：`@F(SS:0 = "")` 于是被当成
// 「没有字符串缺省值」，语句路径写进 "0"、式子路径写进空串（两份实现各错一半）。
bool hasStringDefault(const UserParamDecl& p) {
    return p.hasDefault && p.type == OperandType::Str;
}

void initializeFloatFrame(VariableStorage& storage, const UserFunctionDecl* decl, int variadicCount = 0)
{
    qint64 argSize = decl ? qint64(decl->maxArgFloatIndex) + 1 : 0;
    if (decl && decl->variadicIndex >= 0 && decl->variadicIndex < decl->paramCount()) {
        const auto& param = decl->params.at(decl->variadicIndex);
        if (param.target == UserParamTarget::Argf)
            argSize = qMax(argSize, qint64(param.index) + variadicCount);
    }
    storage.initializeFloatFrame(decl ? decl->localFloatSize : 0, argSize);
}

void bindArgFloat(VariableStorage& storage, const UserParamDecl& param, const QVariant& value)
{
    double number = param.hasDefault ? param.defaultFloat : 0.0;
    if (value.isValid()) {
        bool ok = false;
        number = value.toDouble(&ok);
        if (!ok || isStringValue(value)) throw std::runtime_error("ARGF requires a numeric argument");
    }
    if (!storage.setArgFloat(param.index, number))
        throw std::runtime_error("ARGF argument index out of range");
}

// TRY 缺目标在 C# 中静默跳过；这里保留可定位的有限观测，避免 O(n^2)
// 初始化循环淹没日志。计数器是进程级的，因此多个 ScriptRunner 也共享 30 行上限。
struct TryFailureDiagnostics {
    QHash<QString, bool> reportedKeys;
    qint64 attempts = 0;
    int detailLines = 0;
    bool summaryReported = false;
};

TryFailureDiagnostics& tryFailureDiagnostics() {
    static TryFailureDiagnostics diagnostics;
    return diagnostics;
}

void flushTryFailureSummary() {
    auto& diagnostics = tryFailureDiagnostics();
    if (diagnostics.attempts == 0 || diagnostics.summaryReported) return;
    diagnostics.summaryReported = true;
    qWarning().noquote() << QCoreApplication::translate("ExecutionWarnings", "[TRYC] 缺目标告警汇总：共 %1 次、%2 个不同目标")
                                .arg(diagnostics.attempts)
                                .arg(diagnostics.reportedKeys.size());
}

bool reportTryFailureOnce(const QString& key, const QString& label,
                          const QString& source, bool entersCatch) {
    auto& diagnostics = tryFailureDiagnostics();
    ++diagnostics.attempts;
    if (diagnostics.reportedKeys.contains(key)) return false;
    diagnostics.reportedKeys.insert(key, true);
    // Keep one slot for the aggregate line, so the process-wide cap is 30.
    if (diagnostics.detailLines >= 29) return false;
    ++diagnostics.detailLines;
    qWarning().noquote() << (entersCatch ? QCoreApplication::translate("ExecutionWarnings", "[TRYC] 目标不存在，进入 CATCH：")
                                         : QCoreApplication::translate("ExecutionWarnings", "[TRYC] 目标不存在，跳过："))
                         << label << QStringLiteral("（") << source << QStringLiteral("）");
    return true;
}

} // namespace

struct ScriptRunner::IfLookaheadJob {
    enum class Result { Pending, Failed, False, True };
    std::shared_ptr<const execution::SsaIr::IfLookahead::Program> program;
    execution::SsaIr::IfLookahead::Snapshot inputs;
    int target;
    std::atomic<Result> result{Result::Pending};
};

ScriptRunner::~ScriptRunner() {
    flushTryFailureSummary();
}

ScriptRunner::ScriptRunner(EraParseTable* table,
                           ExecutionEngine* engine,
                           ProcessState* state,
                           VariableStorage* storage,
                           QObject* parent)
    : QObject(parent)
    , m_table(table)
    , m_engine(engine)
    , m_state(state)
    , m_storage(storage)
    , m_ifLookaheadEnabled(qEnvironmentVariableIntValue("EMUERA_IF_LOOKAHEAD") == 1)
{
    if (m_engine) {
        connect(m_engine, &ExecutionEngine::diagnosticReported, this, &ScriptRunner::reportDiagnostic);
        connect(m_engine, &ExecutionEngine::unsupportedInstruction, this, [this](const QString& message) {
            captureDiagnosticError(message);
        });
        // 读档成功 = 旧执行帧全部作废（C# LoadFrom 后 state.ClearFunctionList()）。
        // **唯一副本**：LOADDATA 指令（executeLine）与系统菜单读档（LOADGAME）都经
        // loadSaveSnapshot -> gameStateLoaded 走到这里，调用点不再各清一遍。
        connect(m_engine, &ExecutionEngine::gameStateLoaded, this, [this] {
            m_ifLaunch = -1;
            m_loops.clear();
            unwindCallContexts();
            m_functionLocals.clear();
            m_eventChain.active=false;
        });
        connect(m_engine, &ExecutionEngine::consolePrint, this, [this] { m_printed = true; });
        connect(m_engine, &ExecutionEngine::consolePrintPlain, this, [this] { m_printed = true; });
        connect(m_engine, &ExecutionEngine::consolePrintDefaultColor, this, [this] { m_printed = true; });
        connect(m_engine, &ExecutionEngine::consolePrintC, this, [this] { m_printed = true; });
        connect(m_engine, &ExecutionEngine::consolePrintSingleLine, this, [this] { m_printed = true; });
        connect(m_engine, &ExecutionEngine::consolePrintButton, this, [this] { m_printed = true; });
        connect(m_engine, &ExecutionEngine::consolePrintTemplate, this, [this] { m_printed = true; });
        connect(m_engine, &ExecutionEngine::consolePrintTemplateBuffered, this, [this] { m_printed = true; });
        connect(m_engine, &ExecutionEngine::consolePrintTemplateCell, this, [this] { m_printed = true; });
    }
    if (m_table) connect(m_table, &EraParseTable::entryPointReached, this, [this](const QString&) {
        unwindCallContexts();
        m_loops.clear();
        m_lastReturnValue = QVariant::fromValue<qint64>(0);
    });
}

void ScriptRunner::setExpressionEvaluator(ExpressionEvaluator* evaluator) {
    if (m_evaluator) {
        disconnect(m_evaluator, &ExpressionEvaluator::evaluationError,
                   this, &ScriptRunner::reportEvaluationError);
        disconnect(m_evaluator, &ExpressionEvaluator::userCallSurplus,
                   this, &ScriptRunner::reportExpressionSurplus);
    }
    m_evaluator = evaluator;
    if (m_evaluator) {
        connect(m_evaluator, &ExpressionEvaluator::evaluationError,
                this, &ScriptRunner::reportEvaluationError, Qt::UniqueConnection);
        connect(m_evaluator, &ExpressionEvaluator::userCallSurplus,
                this, &ScriptRunner::reportExpressionSurplus, Qt::UniqueConnection);
        // 节点级整数分派（readIntNode/writeIntNode）需要存储：作用域守卫与
        // 名字级原语都在 VariableStorage 上（顺带注册维数 provider）。
        m_evaluator->setVariableStorage(m_storage);
        m_evaluator->setUserMethodLookup([this](const QString& name) {
            return m_table->userFunction(name);
        });
        // 表达式中的用户自定义函数经本执行链回调
        m_evaluator->setUserFunctionInvoker(
            [this](const QString& name, const QList<QVariant>& args,
                   const QList<const execution::Expr*>& argNodes, QVariant& out) {
                return invokeUserFunction(name, args, argNodes, out);
            });
    }
}

// ---------------------------------------------------------------------------
// 信号与槽入口
// ---------------------------------------------------------------------------

void ScriptRunner::onContinueExecution() {
    if (m_running) {
        return;   // 重入保护
    }
    m_running = true;
    m_steps = 0;
    m_backwardJumps.clear();
    while (m_state->isRunning()) {
        if (!stepOnce()) {
            break;   // 挂起 / 结束 / 错误
        }
    }
    m_running = false;
    if (!m_state->isRunning()) flushTryFailureSummary();
}

// 求值器统一入口：注入的优先，否则惰性创建 fallback（只服务未接线的裸测环境）
ExpressionEvaluator& ScriptRunner::getEvaluator() {
    if (!m_evaluator && !m_fallbackEvaluator) {
        m_fallbackEvaluator = std::make_unique<ExpressionEvaluator>();
        connect(m_fallbackEvaluator.get(), &ExpressionEvaluator::evaluationError,
                this, &ScriptRunner::reportEvaluationError);
    }
    ExpressionEvaluator& ev = m_evaluator ? *m_evaluator : *m_fallbackEvaluator;
    ev.setVariableStorage(m_storage);   // 幂等：供节点级整数分派使用
    return ev;
}

// 订阅者计数：Qt 对每条连接/断开各回调一次（含接收者析构引发的自动断开）。
// **不要**在这里调 isSignalConnected()：disconnectNotify 是在发送者的信号连接锁
// 内部被调用的，再取同一把锁会自死锁（实测会把 test_ast_analysis 挂住）。
void ScriptRunner::connectNotify(const QMetaMethod& signal)
{
    if (signal == QMetaMethod::fromSignal(&ScriptRunner::instructionExecuted))
        ++m_instructionConnections;
}

void ScriptRunner::disconnectNotify(const QMetaMethod& signal)
{
    if (signal == QMetaMethod::fromSignal(&ScriptRunner::instructionExecuted)
        && m_instructionConnections > 0)
        --m_instructionConnections;
}

ExecState ScriptRunner::runSlice(int instructionBudget, int timeBudgetMs) {
    if (m_running || !m_state->isRunning()) return m_state->getExecState();
    m_running = true;
    m_printed = false;
    if (!m_continuingSlice) {
        m_steps = 0;
        m_backwardJumps.clear();
    }
    // 非正预算表示本周期不执行任何指令；调用方可在下一次调度时提供预算。
    if (instructionBudget <= 0 || timeBudgetMs <= 0) {
        m_continuingSlice = true;
        m_running = false;
        return m_state->getExecState();
    }
    QElapsedTimer elapsed;
    elapsed.start();
    const imageops::Batch imageBatch;
    // 打印只标记本周期有输出；不能把每条 PRINT 当作一次执行暂停，
    // 否则大量菜单文本会把泵浦速度降到一条指令/帧。
    for (int remaining = instructionBudget; remaining > 0; --remaining) {
        if (!stepOnce(&remaining) || elapsed.elapsed() >= timeBudgetMs) break;
    }
    imageops::complete();
    m_continuingSlice = m_state->isRunning();
    m_running = false;
    return m_state->getExecState();
}

ExecState ScriptRunner::runToCompletion() {
    if (m_running) return m_state->getExecState();
    m_continuingSlice = false;
    // 直接置为 Continue 并手动驱动一次（不依赖信号接线，便于测试/CLI）
    m_state->setExecState(ExecState::Continue);
    onContinueExecution();
    return m_state->getExecState();
}

void ScriptRunner::onInputProvided(qint64 value) {
    if (m_state->getExecState() == ExecState::WaitInput
        || m_state->getExecState() == ExecState::WaitSystemInput) {
        m_storage->setSystemVariable(QStringLiteral("RESULT"), 0, value);
        m_storage->setGlobalInt1D(QStringLiteral("RESULT"), 0, value, eravar::kGlobalScope);
        m_state->requestResume();   // 发 continueExecution -> onContinueExecution
    }
}

void ScriptRunner::onSystemStateChanged(SystemStateCode state) {
    Q_UNUSED(state);
    // 系统状态变化由控制器决定是否恢复；此处保留挂钩。
}

bool ScriptRunner::restoreLastCallContext() {
    if (m_callContexts.isEmpty()) return false;
    const CallContext context = m_callContexts.takeLast();
    if (context.dynamicScope)
        m_storage->leaveDynamicPrivateScope(context.scope);
    m_storage->setLocalContext(context.locals);
    m_lastScopeId = eravar::kInvalidScope;
    m_currentScopeId = eravar::kGlobalScope;
    return true;
}

void ScriptRunner::unwindCallContexts() {
    while (restoreLastCallContext()) {}
}

bool ScriptRunner::captureDiagnosticError(const QString& message) {
    if (!m_diagnosticErrors) return false;
    if (!message.isEmpty() && !m_diagnosticErrors->contains(message))
        m_diagnosticErrors->append(message);
    m_state->setErrorState();
    return true;
}

QVariant ScriptRunner::runDiagnostic(const std::function<QVariant()>& probe, QStringList& errors,
                                      QList<ScriptDiagnostic>* reported) {
    if (m_running || m_diagnosticErrors) {
        errors.append(QStringLiteral("Interpreter is executing another operation"));
        return {};
    }
    const auto saved = m_state->snapshot(m_table);
    const ExecState execState = m_state->getExecState();
    const auto loops = m_loops;
    const auto contexts = m_callContexts;
    const auto event = m_eventChain;
    m_eventChain = {};
    const QSignalBlocker stateSignals(m_state);
    const QSignalBlocker tableSignals(m_table);
    QScopedValueRollback<QStringList*> diagnostics(m_diagnosticErrors, &errors);
    QScopedValueRollback<QList<ScriptDiagnostic>*> reportedDiagnostics(m_probeDiagnostics, reported);
    QScopedValueRollback<bool> running(m_running, true);
    QScopedValueRollback<qint64> steps(m_steps, 0);
    QScopedValueRollback jumps(m_backwardJumps, decltype(m_backwardJumps){});
    QScopedValueRollback<qint64> limit(m_stepLimit, 100000);
    QScopedValueRollback<eravar::ScopeId> lastScope(m_lastScopeId);
    QScopedValueRollback<eravar::ScopeId> scope(m_currentScopeId, m_table->executionScopeId());
    QScopedValueRollback<QVariant> lastReturn(m_lastReturnValue);
    QScopedValueRollback<bool> printWait(m_printWait);
    QScopedValueRollback<QVariant> waitDefault(m_waitDefault);
    QScopedValueRollback<ScriptPosition> waitPosition(m_waitPosition);
    QScopedValueRollback<bool> waitMouse(m_waitMouseInput);
    QScopedValueRollback<bool> waitNoFocus(m_waitNoFocus);
    QScopedValueRollback<bool> waitNotify(m_waitNotifiesUser);
    QScopedValueRollback<bool> printed(m_printed);
    const auto restore = qScopeGuard([&] {
        while (m_callContexts.size() > contexts.size()) restoreLastCallContext();
        m_callContexts = contexts;
        m_loops = loops;
        m_eventChain = event;
        m_state->restore(saved, m_table);
        m_state->setExecState(execState);
    });
    try {
        return m_engine->runDiagnostic(probe);
    } catch (const std::exception& error) {
        reportError(QString::fromUtf8(error.what()));
    } catch (...) {
        reportError(QStringLiteral("Unknown diagnostic execution exception"));
    }
    return {};
}

ScriptRunner::DiagnosticRestriction ScriptRunner::diagnosticExecutionRestriction(const execution::Instruction& line) const {
    if (AstBuilder::isOpaqueStatement(line.functionName))
        return {QStringLiteral("Declarations cannot be introduced after loading")};
    if (line.runnerInstruction == RunnerInstruction::Other && m_engine
        && m_engine->extensions().isStub(line.functionName))
        return {QStringLiteral("Instruction is registered as an unimplemented stub"), true};
    if (AstBuilder::printInfo(line.instructionToken).waitInput)
        return {QStringLiteral("Input-waiting print commands require normal script execution")};

    // These commands replace storage/frames or execution lifecycle. A saved PC
    // cannot restore their discarded live bindings. Other side effects persist.
    static const QSet<QString> lifecycle{
        QStringLiteral("RESETDATA"), QStringLiteral("LOADGLOBAL"),
        QStringLiteral("LOADVAR"), QStringLiteral("REF"), QStringLiteral("REFBYNAME")};
    if (lifecycle.contains(line.functionName))
        return {QStringLiteral("Command replaces live runtime storage or bindings")};
    const auto op = line.runnerInstruction;
    if ((op >= RunnerInstruction::QUIT && op <= RunnerInstruction::FORCE_QUIT_AND_RESTART)
        || (op >= RunnerInstruction::WaitForKey && op <= RunnerInstruction::PrintData))
        return {QStringLiteral("Diagnostic method cannot wait or replace execution: ") + line.functionName};
    return {};
}

QString ScriptRunner::diagnosticCommandRestriction(const execution::Instruction& line) const {
    if (!line.isInstruction()) return QStringLiteral("Expected one instruction or assignment");
    const auto policy = diagnosticExecutionRestriction(line);
    if (!policy.reason.isEmpty()) return policy.reason;
    switch (line.runnerInstruction) {
    case RunnerInstruction::Other:
    case RunnerInstruction::SWAP:
    case RunnerInstruction::SWAPVAR:
    case RunnerInstruction::ARRAYCOPY:
    case RunnerInstruction::ARRAYSHIFT:
    case RunnerInstruction::ARRAYREMOVE:
    case RunnerInstruction::ARRAYSORT:
    case RunnerInstruction::Assert:
    case RunnerInstruction::SkipLog:
    case RunnerInstruction::THROW:
    case RunnerInstruction::CALLF:
    case RunnerInstruction::CALLFORMF:
    case RunnerInstruction::TRYCALLF:
    case RunnerInstruction::TRYCALLFORMF:
        return {};
    default:
        return QStringLiteral("Control flow, input and system transitions require a script context");
    }
}

ScriptRunner::DiagnosticRestriction ScriptRunner::diagnosticExecutionRestriction(const LogicalLine& line) const {
    return diagnosticExecutionRestriction(execution::Instruction::lower(line));
}

QString ScriptRunner::diagnosticCommandRestriction(const LogicalLine& line) const {
    return diagnosticCommandRestriction(execution::Instruction::lower(line));
}

bool ScriptRunner::executeDiagnosticCommand(const LogicalLine& source) {
    const auto line = execution::Instruction::lower(source);
    const QString restriction = diagnosticCommandRestriction(line);
    if (!restriction.isEmpty()) {
        captureDiagnosticError(restriction);
        return false;
    }
    if (line.runnerInstruction == RunnerInstruction::Other)
        return m_engine->executeInstruction(line, m_table->executionScopeId());
    const execution::SsaIr* sd = m_table->currentIr();
    if (!sd) {
        captureDiagnosticError(QStringLiteral("Runner instruction requires a loaded current script"));
        return false;
    }
    return executeLine(line, sd) == ExecState::Continue;
}

void ScriptRunner::saveCurrentState() {
    m_prevExecutions.append({m_loops, m_callContexts, m_eventChain,
                             m_storage->localContext(), m_lastReturnValue});
    m_loops.clear();
    m_callContexts.clear();
    m_eventChain = {};
    m_storage->setLocalContext(VariableStorage::LocalContext{});
    m_lastScopeId = eravar::kInvalidScope;
    m_currentScopeId = eravar::kGlobalScope;
}

void ScriptRunner::loadPrevState() {
    if (m_prevExecutions.isEmpty()) return;
    unwindCallContexts();
    const SavedExecution saved = m_prevExecutions.takeLast();
    m_loops = saved.loops;
    m_callContexts = saved.callContexts;
    m_eventChain = saved.eventChain;
    m_storage->setLocalContext(saved.locals);
    m_lastReturnValue = saved.lastReturnValue;
    m_lastScopeId = eravar::kInvalidScope;
    m_currentScopeId = eravar::kGlobalScope;
}

void ScriptRunner::deletePrevState() {
    if (m_prevExecutions.isEmpty()) return;
    // 丢弃备份帧时，动态私有域仍需按调用逆序释放。
    const SavedExecution saved = m_prevExecutions.takeLast();
    for (auto it = saved.callContexts.crbegin(); it != saved.callContexts.crend(); ++it)
        if (it->dynamicScope) m_storage->leaveDynamicPrivateScope(it->scope);
}

void ScriptRunner::clearForReload() {
    onHaltRequested();
    m_reportedSurplus.clear();
    while (!m_prevExecutions.isEmpty()) deletePrevState();
    m_eventChain = {};
    m_loops.clear();
    unwindCallContexts();
    // 终止于 Halt/Error 时 runner 上下文与解析表位置帧都保留给调试接口；
    // 重载/读档才是回收点，两者必须一起清，否则 table.depth() 残留会让
    // 下一次装载被当成嵌套调用。
    while (m_table && m_table->depth() > 0)
        m_table->returnFromCall();
    m_functionLocals.clear();
    m_lastScopeId = eravar::kInvalidScope; m_currentScopeId = eravar::kGlobalScope;
    m_printWait = false;
    m_waitDefault = {};
    m_lastReturnValue = {};
    m_steps = 0;
    m_backwardJumps.clear();
    m_running = false;
    m_continuingSlice = false;
}

void ScriptRunner::onHaltRequested() {
    m_ifLaunch = -1;
    m_eventChain.active = false;   // 停止时放弃未完成的 CALLEVENT 事件链
    m_state->requestHalt();
}

// ---------------------------------------------------------------------------
// 主步进
// ---------------------------------------------------------------------------

QList<ScriptRunner::StackFrame> ScriptRunner::callStack() const {
    QList<StackFrame> frames;
    frames.reserve(m_callContexts.size());
    for (const auto& ctx : m_callContexts)
        frames.append({ctx.label, ctx.script, ctx.line});
    return frames;
}

void ScriptRunner::enterCall(const QString& function, const QString& scopeKey,
                             eravar::ScopeId scope, const UserFunctionDecl* decl,
                             int variadicArgumentCount) {
    // `#DIM DYNAMIC`：C# 在进入函数时重建这些私有变量（LogicalLine.ScopeIn）。
    // 必须在**取 LocalContext 之前**做，因为它只动私有存储槽，不动 ARG/LOCAL。
    const bool dynamicScope = m_storage->hasDynamicPrivateVars(scope);
    if (dynamicScope) m_storage->enterDynamicPrivateScope(scope);
    // 调用点：进段之前的位置就是「谁调用了它」，供调试接口的 stack() 用。
    m_callContexts.append({m_table->depth(), int(m_loops.size()), scope,
                           m_storage->localContext(), dynamicScope,
                           m_variadicArgumentCount,
                           function, m_table->currentScript(),
                           m_table->currentLine()});
    // Only the legacy integer and string slots are retained per function.
    const auto lit = m_functionLocals.constFind(scope);
    if (lit == m_functionLocals.constEnd()) {
        m_storage->setLocalContext(VariableStorage::LocalContext{});
    } else {
        VariableStorage::LocalContext locals = lit.value();
        locals.parameters.clear();
        locals.aliases.clear();
        m_storage->setLocalContext(locals);
    }
    if (decl && decl->localSize > 0) m_storage->ensureLocalSize(decl->localSize);
    initializeFloatFrame(*m_storage, decl, variadicArgumentCount);
    m_storage->setPrivateScope(scope, m_storage->privateScopeTableInstalled()
        ? QStringList{} : m_table->variableTable().localNamesOfRef(scopeKey));
    m_variadicArgumentCount = variadicArgumentCount;
    m_lastScopeId = scope;   // 与 stepOnce 的缓存 guard 同步
    m_currentScopeId = scope;    // 求值入口的显式作用域
}

void ScriptRunner::rememberFunctionLocals(eravar::ScopeId scope)
{
    auto locals = m_storage->localContext();
    locals.floats.clear();
    locals.argFloats.clear();
    m_functionLocals.insert(scope, std::move(locals));
}

bool ScriptRunner::returnFromCall() {
    // C# ProcessState.Return：JUMP 帧弹出后**立刻递归 Return** —— JUMP 不产生
    // 新的返回层，被跳转函数 RETURN 时连同「被替换」的当前帧一起弹出。
    // 此前只弹一层，被 JUMP 替换的帧残留在栈上，后续 $ 标签/返回地址全部错位。
    while (m_table->depth() > 0 && m_table->currentFrame().isJump) {
        if (!m_callContexts.isEmpty()
            && m_callContexts.last().depth == m_table->depth() - 1) {
            const auto context = m_callContexts.takeLast();
            if (context.dynamicScope) m_storage->leaveDynamicPrivateScope(context.scope);
            rememberFunctionLocals(context.scope);
            m_storage->setLocalContext(context.locals);
            m_lastScopeId = eravar::kInvalidScope; m_currentScopeId = eravar::kGlobalScope;   // 上下文被恢复 -> 强制重算私有作用域
            m_variadicArgumentCount = context.previousVariadicArgumentCount;
            m_loops.resize(context.loops);
        }
        m_table->returnFromCall();
    }
    const bool returnsToSystem = m_table->currentFrame().returnsToSystem;
    if (!m_table->returnFromCall()) return false;
    if (!m_callContexts.isEmpty() && m_callContexts.last().depth == m_table->depth()) {
        const auto context = m_callContexts.takeLast();
        if (context.dynamicScope) m_storage->leaveDynamicPrivateScope(context.scope);
        rememberFunctionLocals(context.scope);
        m_storage->setLocalContext(context.locals);
        m_lastScopeId = eravar::kInvalidScope; m_currentScopeId = eravar::kGlobalScope;   // 上下文被恢复 -> 强制重算私有作用域
        m_variadicArgumentCount = context.previousVariadicArgumentCount;
        m_loops.resize(context.loops);
    }
    // A system entry has no script continuation. Running its synthetic EOF
    // would apply a second implicit RETURN 0 and erase an explicit RETURN 1.
    return !returnsToSystem;
}

void ScriptRunner::reportEvaluationError(const QString& expression, const QString& message) {
    if (m_state) m_state->setErrorState();
    reportError(QStringLiteral("表达式 %1：%2").arg(expression, message), nullptr, DiagCode::kEvaluation);
}

void ScriptRunner::reportExpressionSurplus(const QString& message) {
    reportUserCallSurplus(message, m_activeLine);
}

void ScriptRunner::reportUserCallSurplus(const QString& message, const execution::Instruction* source) {
    if (message.isEmpty()) return;
    auto diagnostic = makeRuntimeDiagnostic(DiagSeverity::Info, DiagCode::kArgCheck, message, source ? &source->position : nullptr,
        source ? source->raw : QString{});
    if (!m_diagnosticErrors && diagnostic.hasPosition() && diagnostic.file != QLatin1String("<runtime>")) {
        const auto key = qMakePair(diagnostic.position, diagnostic.message);
        if (m_reportedSurplus.contains(key)) return;
        // Bound repeated runtime reports while still reporting new targets at the same site.
        if (m_reportedSurplus.size() >= 4096) m_reportedSurplus.erase(m_reportedSurplus.begin());
        m_reportedSurplus.insert(key);
        if (m_table && m_table->parseDiagnostics().hasInfo(diagnostic)) return;
    }
    reportDiagnostic(std::move(diagnostic));
}

void ScriptRunner::reportError(const QString& message, const execution::Instruction* source, const QString& code) {
    if (!source) source = m_activeLine;
    reportDiagnostic(makeRuntimeDiagnostic(DiagSeverity::Error, code, message,
        source ? &source->position : nullptr, source ? source->raw : QString{}));
}

void ScriptRunner::reportDiagnostic(ScriptDiagnostic diagnostic) {
    if (m_probeDiagnostics) m_probeDiagnostics->append(diagnostic);
    if (diagnostic.severity != DiagSeverity::Error) {
        if (!m_diagnosticErrors) emit diagnosticReported(diagnostic);
        return;
    }
    ++m_errorEpoch;
    const QString text = diagnostic.toDisplayString();
    if (captureDiagnosticError(text)) return;
    // 把函数栈一起写进日志：错误消息只带最终位置（THROW 的那一行），
    // 「这个坏参数是谁传进来的」只能靠跨 CALL 的调用链看出来。
    // 例：WindowDrawer.ERB 的 `THROW ... ウィンドウ（nWndId=-1）は未生成です`
    // 实际是 WndMgr_DisplayAll 里的 arrDisplayPriority 传下来的。
    if (m_state) {
        const QList<CalledFunction> stack = m_state->functionStack();
        QStringList frames;
        frames.reserve(stack.size());
        for (int i = 0; i < stack.size(); ++i) {
            frames << QStringLiteral("#%1 %2 (%3)")
                          .arg(i)
                          .arg(stack.at(i).getLabelName(),
                               stack.at(i).getPosition().toString());
        }
        qWarning().noquote() << "[era.error]" << text
                             << "\n  stack:\n         "
                                + frames.join(QStringLiteral("\n         "));
    }
    emit diagnosticReported(diagnostic);
    emit errorOccurred(text);
}

bool ScriptRunner::stepOnce(int* sliceRemaining) {
    // ---- CALLEVENT 事件链推进：前一个事件函数返回到续点（对齐 C# Return 后的
    //      事件函数序列）。链未空 -> 调下一个事件函数；链跑完 -> 续点行照常执行。
    if (maybeContinueEventChain()) {
        return true;
    }
    if (!m_table || !m_table->hasPosition()) {
        imageops::complete();
        m_state->requestHalt();
        emit finished();
        return false;
    }

    if (m_stepLimit > 0 && ++m_steps > m_stepLimit) {
        reportError(QStringLiteral("脚本可能陷入死循环：连续执行超过 %1 步（第 %2 行）")
                               .arg(m_stepLimit).arg(m_table->currentLine()));
        m_state->setErrorState();
        return false;
    }
    // perf：只有存在订阅者时才复制入口脚本名（每条指令省一次 QString 原子引用计数），
    // 同时保持「信号报告本步入口脚本」的原有语义。
    QString stepScript;
    if (instructionObserved()) stepScript = m_table->currentScript();
    if (!m_table->currentScriptData()) {
        m_state->setErrorState();
        reportError(QStringLiteral("script not found: %1").arg(m_table->currentScript()));
        return false;
    }

    const int pc = m_table->currentLine();
    const execution::SsaIr* sd = m_table->currentIr();
    if (!sd) {
        // 函数体自然结束（无 RETURN/RETURNF）：#FUNCTIONS 缺省返回**空字符串**
        // （eraTW 大量依赖 `STRLENS(GET_TALENTNAME(...))` 过滤无值素질 ——
        //   若缺省成整数 0，字符串化后是 "0"，会把所有无值素質显示成 [0]）。
        // 其余情况缺省 0。对齐 C# Process.ScriptProc.cs:67 state.Return(0)：
        // 自然结束**不写 RESULT**（Return/ReturnF 本身不落 RESULT，eraTW 依赖
        // `SIF 用户函数(RESULT)` 后继续读 RESULT —— NOUMIN 选地主的
        // `FLAG:地主 = RESULT` 在此被清 0 导致地主无法选择）。
        const UserFunctionDecl* finfo =
            m_table->userFunction(m_table->currentFrame().callLabel);
        if (finfo && finfo->isMethod && finfo->returnsString())
            m_lastReturnValue = QVariant(QString());
        else
            m_lastReturnValue = QVariant::fromValue<qint64>(0);
        // C# Process.ScriptProc.cs:65-66: ordinary CALL frames clear only
        // RESULT:0 on natural return; #FUNCTION/#FUNCTIONS preserve RESULT.
        if (!finfo || !finfo->isMethod)
            m_storage->setSystemVariable(QStringLiteral("RESULT"), 0, 0);
        // 脚本结束：能返回就返回调用者，否则停止
        if (returnFromCall()) {
            return true;
        }
        imageops::complete();
        m_state->requestHalt();
        emit finished();
        return false;
    }

    const execution::Instruction& line = *sd->instructionAt(pc);
    // [qdbug] 逐行执行跟踪（保留的调试桩）：高频率输出，仅在
    // EMUERA_QDBUG_TRACE=1 时启用；可用 EMUERA_QDBUG_TRACE_FILE 过滤脚本名
    // （如 COMMON.ERB）把开销降到可控 —— 追查「CHOICE 体内 INPUT 未等待、
    // 执行穿透到下一条指令」这类控制流缺陷时打开。
    if (m_qdbugTrace
        && (m_qdbugTraceFile.isEmpty() || line.position.filename.contains(m_qdbugTraceFile))) {
        qCDebug(eraTrace) << "[qdbug] line" << line.position.toString()
                          << "|" << line.raw.trimmed().left(60)
                          << "| depth" << m_table->depth();
    }
    // 函数体边界（C# FunctionLabelLine 终止上一个函数体）：
    // 落入的不是本帧入口的 @label = 上一函数已自然结束、无 RETURN/RETURNF。
    // #FUNCTIONS 缺省返回空字符串，其余缺省 0；普通 CALL 清 RESULT:0，
    // 方法函数保留 RESULT。
    if (line.kind == LineKind::FunctionLabel && m_table->depth() > 0
        && m_table->currentFrame().entryLine != pc) {
        const UserFunctionDecl* finfo = m_table->userFunction(m_table->currentFrame().callLabel);
        if (finfo && finfo->isMethod && finfo->returnsString())
            m_lastReturnValue = QVariant(QString());
        else
            m_lastReturnValue = QVariant::fromValue<qint64>(0);
        // Same boundary as C# FunctionLabelLine natural return: write only
        // RESULT:0 for ordinary CALL, leaving RESULT:1+ untouched.
        if (!finfo || !finfo->isMethod)
            m_storage->setSystemVariable(QStringLiteral("RESULT"), 0, 0);
        if (returnFromCall()) {
            return true;
        }
        imageops::complete();
        m_state->requestHalt();
        emit finished();
        return false;
    }
    // System entry points are not entered through CALL. Resolve private storage
    // from the executing owner as well, including resumed SHOW_SHOP frames.
    // perf：本函数每条指令都会进来 —— 私有作用域只在**换函数**时才需要重算
    // （声明表装载后不可变；enterCall/returnFromCall 换上下文时 owner 必然变化）。
    // 段身份直接来自行（装载期写入），不按函数名回查。
    if (line.scopeId != m_lastScopeId) {
        m_storage->setPrivateScope(line.scopeId, m_storage->privateScopeTableInstalled()
            ? QStringList{} : m_table->variableTable().localNamesOfRef(line.scopeKey));
        m_lastScopeId = line.scopeId;
        m_currentScopeId = line.scopeId;
    }
    const quint64 errorEpochBefore = m_errorEpoch;
    ExecState r = ExecState::Continue;
    try {
        // System calls and direct script entries reach the label without enterCall().
        if (line.kind == LineKind::FunctionLabel && m_table->jumpedToCurrent()
            && (m_callContexts.isEmpty()
            || m_callContexts.last().depth != m_table->depth() - 1))
            initializeFloatFrame(*m_storage, m_table->userFunction(line.labelName));
        if (m_ifLookaheadEnabled && (sd->hasIfLookaheads() || m_ifLaunch >= 0))
            advanceIfLookahead(*sd, pc);
        r = line.imageEffect == execution::ImageEffect::Ordered
            ? imageops::invoke([&] { return executeLine(line, sd, sliceRemaining); })
            : executeLine(line, sd, sliceRemaining);
    } catch (const std::exception& error) {
        // 对齐 C# DoScript 的 CodeEE 出口：TRY 只捕获「目标不存在」，其余运行期
        // 异常不能静默吞掉。这里补上脚本位置和原始异常，便于定位 REF/FORM 等
        // 运行期契约破坏；此前异常直接越过执行循环，宿主只看到立绘停在 dummy。
        m_state->setErrorState();
        reportError(QStringLiteral("脚本执行异常：%1").arg(QString::fromUtf8(error.what())), &line);
        r = ExecState::Error;
    } catch (...) {
        m_state->setErrorState();
        reportError(QStringLiteral("脚本执行异常：未知异常"), &line);
        r = ExecState::Error;
    }
    if (m_state->getExecState() == ExecState::Error) r = ExecState::Error;

    if (r == ExecState::Continue) {
        if (instructionObserved()) emit instructionExecuted(stepScript, pc);
        return true;
    }

    // Complete pixels before input/halt notifications can publish a frame.
    imageops::complete();
    // 挂起 / 结束
    m_ifLaunch = -1;
    m_state->setExecState(r);
    if ((r == ExecState::WaitInput || r == ExecState::WaitSystemInput)
        && m_waitNotifiesUser) {
        m_waitPosition = line.position;
        m_waitNoFocus = line.instructionToken.has(InstructionSuffix::NoFocus);
        // 脚本等待只在这里发布：计时器/anykey helper 不再初始化输入 UI。
        const auto token = m_printWait ? InstructionToken::keyWait() : line.instructionToken;
        QString kind = m_printWait ? QStringLiteral("ANYKEY") : line.functionName;
        // Keep the legacy display name; the IR token still carries all suffixes.
        if (m_waitNoFocus && token.keyword == InstructionKeyword::Input) kind.chop(2);
        emit inputRequested(kind, m_waitDefault, token);
    } else if (r == ExecState::Halt) {
        emit finished();
    } else if (r == ExecState::Error) {
        // 兜底：只有「状态变成 Error 却没人报过具体消息」才发这条泛化文本。
        // 具体失败点（GOTO/ASSERT/THROW/参数检查/...）已经发过 message，重复发
        // 只会让宿主 UI 的最后一条变成没有信息量的 "execution error"。
        if (m_errorEpoch == errorEpochBefore)
            reportError(QStringLiteral("execution error"), &line);
    }
    emit suspended(r);
    return false;
}

// ---------------------------------------------------------------------------
// 单行执行（控制流 + 指令）
// ---------------------------------------------------------------------------

ScriptRunner::LoopFrame* ScriptRunner::topLoop(LoopFrame::Kind kind) {
    if (m_loops.isEmpty()) return nullptr;
    if (m_loops.last().depth != m_table->depth()
        || m_loops.last().script != m_table->currentScript()) return nullptr;
    return m_loops.last().kind == kind ? &m_loops.last() : nullptr;
}

void ScriptRunner::applyLoopPolicy(LoopFrame& frame, const execution::LoopPolicy* loop) const {
    frame.limit = m_loopIterationLimit;
    if (!loop) return;
    if (loop->stableCounter) {
        // The opener already evaluated these operands exactly once in normal script order.
        const auto tripCount = astanalysis::countedIterations(frame.value, frame.end, frame.step);
        frame.limit = loop->maxIterations && tripCount <= *loop->maxIterations
            ? tripCount : std::min(frame.limit, tripCount);
    } else if (loop->maxIterations && frame.kind != LoopFrame::Kind::While) {
        frame.limit = *loop->maxIterations;
    }
}

bool ScriptRunner::enterLoopBody(LoopFrame& frame) {
    if (frame.iterations < frame.limit) {
        ++frame.iterations;
        return true;
    }
    const auto* opener = m_table->instructionAt(frame.script, frame.startLine);
    m_state->setErrorState();
    reportError(QStringLiteral("循环超过迭代上限（%1 次）").arg(frame.limit), opener);
    return false;
}

bool ScriptRunner::allowJump(const execution::Instruction& source, int target) {
    const int current = m_table->currentLine();
    if (target > current) return true;
    // Backward GOTO/RESTART can bypass every structured loop latch. Bound
    // each jump site across slices, resetting when the script genuinely yields.
    auto& visits = m_backwardJumps[{m_table->currentScript(), current}];
    if (visits < m_loopIterationLimit) {
        ++visits;
        return true;
    }
    m_state->setErrorState();
    reportError(QStringLiteral("向后跳转超过迭代上限（%1 次）").arg(m_loopIterationLimit), &source);
    return false;
}

int ScriptRunner::labelLine(const QString& label) const {
    return m_table->getLabelPosition(m_table->currentScript(), label);
}

GameBaseData* ScriptRunner::baseData() const {
    return m_engine ? m_engine->gameBaseData() : nullptr;
}

bool ScriptRunner::evalInt(const QSharedPointer<execution::Expr>& ast, const QString& raw, qint64& out) {
    ExpressionEvaluator* ev = &getEvaluator();
    QVariant value;
    if (ast) {
        value = ev->evaluate(*ast, m_storage, baseData(), m_currentScopeId);
    } else if (raw.trimmed().isEmpty()) {
        out = 0;
        return true;
    } else {
        m_state->setErrorState();
        reportError(QStringLiteral("表达式缺少装载期 AST：%1").arg(raw.trimmed()));
        return false;
    }
    if (!value.isValid() || isStringValue(value) || !value.canConvert<qint64>()) {
        m_state->setErrorState();
        reportError(QStringLiteral("表达式求值失败：%1").arg(raw.trimmed()));
        return false;
    }
    out = value.toLongLong();
    return true;
}

void ScriptRunner::advanceIfLookahead(const execution::SsaIr& ir, int pc) noexcept {
    if (m_ifLaunch >= 0) {
        if (!m_diagnosticErrors && pc == m_ifNext && pc <= m_ifLookahead->target
            && m_ifDepth == m_table->depth()) {
            ++m_ifNext;
            return;
        }
        m_ifLaunch = -1;
    }
    const auto* plan = ir.ifLookahead(pc);
    if (!plan || m_diagnosticErrors || !m_table->isFinalized() || !m_storage
        || (m_ifLookahead && m_ifLookahead->result.load(std::memory_order_acquire) == IfLookaheadJob::Result::Pending)
        || m_table->thread() != QThread::currentThread() || m_storage->thread() != m_table->thread()) return;
    try {
        const auto snapshot = plan->snapshot(*m_storage, getEvaluator());
        if (!snapshot) return;
        auto job = std::make_shared<IfLookaheadJob>();
        job->program = plan->program;
        job->inputs = *snapshot;
        job->target = plan->target;
        // No queuing. A saturated pool would only duplicate work on arrival.
        if (!QThreadPool::globalInstance()->tryStart([job] {
            auto result = IfLookaheadJob::Result::Failed;
            try {
                if (const auto value = job->program->evaluate(job->inputs))
                    result = *value ? IfLookaheadJob::Result::True : IfLookaheadJob::Result::False;
            } catch (...) {
                // Diagnostics belong to serial execution at the IF.
            }
            job->result.store(result, std::memory_order_release);
        })) return;
        m_ifLookahead = std::move(job);
        m_ifLaunch = pc;
        m_ifNext = pc + 1;
        m_ifDepth = m_table->depth();
    } catch (...) {
        // An unavailable snapshot or task leaves the original IF path intact.
    }
}

std::optional<bool> ScriptRunner::takeIfLookahead(const execution::SsaIr& ir, int pc) noexcept {
    if (m_ifLaunch < 0 || pc != m_ifLookahead->target || pc + 1 != m_ifNext || m_diagnosticErrors) return {};
    const int launch = std::exchange(m_ifLaunch, -1);
    const auto result = m_ifLookahead->result.load(std::memory_order_acquire);
    if (result != IfLookaheadJob::Result::True && result != IfLookaheadJob::Result::False) return {};
    const auto* plan = ir.ifLookahead(launch);
    if (!plan || plan->program != m_ifLookahead->program || !m_table->isFinalized()) return {};
    try {
        if (plan->snapshot(*m_storage, getEvaluator()) == m_ifLookahead->inputs)
            return result == IfLookaheadJob::Result::True;
    } catch (...) {
        // Revalidation is optional. An invalid snapshot falls back at this PC.
    }
    return {};
}

const execution::Instruction& ScriptRunner::fragmentInstructionAt(const execution::SsaIr& ir,
                                                                 const QString& script, int pc) const {
    if (const auto* line = ir.instructionAt(pc)) return *line;
    // A malformed cross-segment structure can still leave a source reference.
    return *m_table->instructionAt(script, pc);
}

bool ScriptRunner::evalCondition(const execution::SsaIr& current, int pc, bool& out) {
    const auto* lineAtPc = current.instructionAt(pc);
    const auto* data = m_table->currentScriptData();
    const auto* operandIr = lineAtPc ? &current : data->executableIrAt(pc);
    Q_ASSERT(operandIr);
    const auto& ir = *operandIr;
    const auto& exit = ir.exit(pc);
    if (exit.test != execution::Test::Evaluate) {
        out = exit.test == execution::Test::Always;
        return true;
    }
    const auto& line = *ir.instructionAt(pc);
    if (!line.condition) {
        m_state->setErrorState();
        reportError(QStringLiteral("条件表达式缺少装载期 AST：%1").arg(line.raw.trimmed()));
        return false;
    }
    // 条件行在 stepOnce() 中已经按本行 scopeKey 同步了 m_currentScopeId。
    // 不再让 EraParseTable 从独立的 PositionState 重新取 scope：系统入口、GOTO
    // 和恢复调用帧时两者可能暂时不同步，私有 CONST 数组（例如 VARSIZE）会
    // 错误地按全局域查询。
    const eravar::ScopeId scope = line.conditionNeedsScope
        ? m_currentScopeId : eravar::kGlobalScope;
    auto& evaluator = getEvaluator();
    const QVariant value = exit.expression >= 0
        ? ir.evaluate(exit.expression, *line.condition, evaluator, m_storage, baseData(), scope)
        : line.conditionValidated && m_table->isBoundOrLater()
        ? evaluator.evaluateValidated(*line.condition, m_storage, baseData(), scope)
        : evaluator.evaluate(*line.condition, m_storage, baseData(), scope);
    if (!value.isValid()) {
        m_state->setErrorState();
        reportError(QStringLiteral("条件表达式求值失败：%1").arg(line.raw.trimmed()));
        return false;
    }
    out = value.toLongLong() != 0;
    return true;
}

// ---------------------------------------------------------------------------
// PRINTDATA 段（C# PRINT_DATA_Instruction / ErbLoader.cs 的 dataList 构建）
//   * PRINTDATA(|K)(|D)(|L)(|W)：语句形式，从随机的「段」里选一段打印；可选整型
//     变量实参写入选中下标；…L/…W 额外换行（W 再等一次按键）。
//   * 每个 DATAFORM/DATA 行自成一个段；DATALIST..ENDLIST 之间的 DATA 并成一段。
//   * ENDDATA 之后继续（跳转目标 = ENDDATA 下一行）。
// ---------------------------------------------------------------------------


ExecState ScriptRunner::executeLine(const execution::Instruction& line, const execution::SsaIr* sd,
                                    int* sliceRemaining) {
    const QString script = m_table->currentScript();
    const int pc = m_table->currentLine();
    const QScopedValueRollback<const execution::Instruction*> activeLine(m_activeLine, &line);
    if (line.isError || !line.argument.typeOk) {
        m_state->setErrorState();
        reportError(line.errMes().isEmpty() ? line.argument.typeError : line.errMes());
        return ExecState::Error;
    }
    if (m_diagnosticErrors) {
        const auto policy = diagnosticExecutionRestriction(line);
        if (!policy.reason.isEmpty()) {
            reportError(policy.reason, &line);
            return ExecState::Error;
        }
    }
    // 每行初始化完整请求：AWAIT / TWAIT skip!=0 不发布用户输入请求。
    m_waitNotifiesUser = true;
    m_printWait = false;
    m_waitDefault = QVariant();
    m_waitMouseInput = false;

    const auto gotoLine = [&](int npc) {
        m_table->setPosition(script, npc, false);   // 允许 npc == lines.size()（越过末尾 -> 结束）
    };
    const auto advance = [&]() { m_table->advance(); };

    if (line.kind != LineKind::Instruction) {
        // 函数标签 = 当前函数体结束（对齐 C# runScriptProc：顺序落入 FunctionLabelLine → Return(0)）。
        // 但若当前位置是「跳转/调用/入口」落点，则标签只是跳转目标，跳过即可。
        if (line.kind == LineKind::FunctionLabel) {
            if (m_table->jumpedToCurrent()) {
                advance();
                return ExecState::Continue;
            }
            m_lastReturnValue = QVariant::fromValue<qint64>(0);
            // #FUNCTIONS defaults to an empty string; ordinary CALL natural
            // return clears only RESULT:0, while methods preserve RESULT.
            const UserFunctionDecl* finfo =
                m_table->userFunction(m_table->currentFrame().callLabel);
            if (finfo && finfo->isMethod && finfo->returnsString())
                m_lastReturnValue = QVariant(QString());
            if (!finfo || !finfo->isMethod)
                m_storage->setSystemVariable(QStringLiteral("RESULT"), 0, 0);
            if (returnFromCall()) {
                return ExecState::Continue;
            }
            return ExecState::Halt;
        }
        advance();   // 空行 / 注释 / 预处理指令
        return ExecState::Continue;
    }

    const QString& name = line.functionName;

    // ---- 条件 / SELECTCASE / 异常标记 ----
    // 指令名在装载期已经分类；执行期只消费 enum，避免重复字符串比较。
    switch (line.runnerInstruction) {
    case RunnerInstruction::If: {
        const auto& ir = *sd;
        const auto& exit = ir.exit(pc);
        const auto prepared = takeIfLookahead(ir, pc);
        bool condition = prepared.value_or(false);
        const bool evaluated = prepared.has_value() || evalCondition(ir, pc, condition);
        if (const auto* conversion = ir.ifConversion(exit); conversion && evaluated && m_state->isRunning()) {
            const int extraSteps = conversion->hasStore() ? 2
                : int(conversion->continuation != pc + 2 || condition);
            // A method in the condition can invalidate the caller's scope cache.
            // Keep the original steps for scope restoration, tracing and event continuations.
            if (m_lastScopeId == line.scopeId && (!sliceRemaining || *sliceRemaining > extraSteps)
                && !m_stepLimit && !m_qdbugTrace && !m_diagnosticErrors && !m_eventChain.active
                && (!m_engine || !m_engine->hasPrintWaitKey())
                && !instructionObserved()
                && !m_table->hasPositionObservers()) {
                if (conversion->hasStore() && m_engine) {
                    const int source = conversion->source[condition];
                    const auto& assignment = *ir.instructionAt(source);
                    gotoLine(source);
                    const QScopedValueRollback<const execution::Instruction*> activeAssignment(m_activeLine, &assignment);
                    m_engine->setCurrentScript(script);
                    m_engine->setExecutionPosition(source);
                    try {
                        m_engine->executePredicatedAssignment(assignment, conversion->values[condition], m_currentScopeId);
                    } catch (const std::exception& error) {
                        m_state->setErrorState();
                        reportError(QStringLiteral("脚本执行异常：%1").arg(QString::fromUtf8(error.what())));
                        return ExecState::Error;
                    } catch (...) {
                        m_state->setErrorState();
                        reportError(QStringLiteral("脚本执行异常：未知异常"));
                        return ExecState::Error;
                    }
                    if (m_state->getExecState() == ExecState::Error) {
                        advance();
                        return ExecState::Error;
                    }
                }
                if (sliceRemaining) *sliceRemaining -= extraSteps;
                gotoLine(conversion->continuation);
                return ExecState::Continue;
            }
        }
        if (evaluated && condition) {
            advance();
            return ExecState::Continue;
        }
        for (const auto& arm : ir.arms(exit)) {
            bool matched = false;
            if (evalCondition(*sd, arm.source, matched) && matched) {
                gotoLine(arm.target);
                return ExecState::Continue;
            }
        }
        gotoLine(exit.target);
        return ExecState::Continue;
    }
    case RunnerInstruction::ElseIf:
    case RunnerInstruction::Else:
        gotoLine(sd->exit(pc).target);
        return ExecState::Continue;
    case RunnerInstruction::EndIf:
        advance();
        return ExecState::Continue;
    case RunnerInstruction::SelectCase: {
        auto& evaluator = getEvaluator();
        const auto* ast = line.condition ? line.condition.data()
            : (!line.arguments.isEmpty() ? line.arguments.first().value.data() : nullptr);
        if (!ast) throw std::runtime_error("SELECTCASE operand has no load-time AST");
        const bool bound = m_table->isBoundOrLater();
        const auto& ir = *sd;
        const auto& exit = ir.exit(pc);
        const QVariant value = exit.expression >= 0
            ? ir.evaluate(exit.expression, *ast, evaluator, m_storage, baseData(), m_currentScopeId)
            : line.conditionValidated && bound
                ? evaluator.evaluateValidated(*ast, m_storage, baseData(), m_currentScopeId)
                : evaluator.evaluate(*ast, m_storage, baseData(), m_currentScopeId);
        const bool stringValue = isStringValue(value);
        const QString text = stringValue ? stringText(value) : QString();
        const qint64 number = stringValue ? 0 : value.toLongLong();
        if (bound) {
            if (stringValue) {
                if (const auto* lookup = ir.stringCases(exit)) {
                    gotoLine(lookup->value(text, exit.target));
                    return ExecState::Continue;
                }
            } else if (const auto target = ir.integerCaseTarget(exit, number)) {
                gotoLine(*target);
                return ExecState::Continue;
            }
        }
        for (const auto& arm : ir.arms(exit)) {
            if (caseMatches(fragmentInstructionAt(*sd, script, arm.source), stringValue, text, number)) {
                gotoLine(arm.target);
                return ExecState::Continue;
            }
        }
        gotoLine(exit.target);
        return ExecState::Continue;
    }
    case RunnerInstruction::Case:
    case RunnerInstruction::CaseElse:
        gotoLine(sd->exit(pc).target);
        return ExecState::Continue;
    case RunnerInstruction::EndSelect:
        advance();
        return ExecState::Continue;
    case RunnerInstruction::Catch: {
        const int target = sd->exit(pc).target;
        if (target >= 0) gotoLine(target); else advance();
        return ExecState::Continue;
    }
    case RunnerInstruction::EndCatch:
        advance();
        return ExecState::Continue;
    case RunnerInstruction::Assert: {
        qint64 value = 0;
        if (!line.arguments.isEmpty()) evalInt(line.arguments.first().value, line.arguments.first().raw, value);
        if (value == 0) {
            m_state->setErrorState();
            reportError(QStringLiteral("ASSERT 的条件不成立"));
            return ExecState::Error;
        }
        advance();
        return ExecState::Continue;
    }
    case RunnerInstruction::SkipLog: {
        qint64 value = 0;
        if (!line.arguments.isEmpty()) evalInt(line.arguments.first().value, line.arguments.first().raw, value);
        if (m_engine) m_engine->setMesSkip(value != 0);
        qCDebug(eraTrace) << "[skiplog]" << value << "行" << line.position.toString();
        advance();
        return ExecState::Continue;
    }
    // ---- THROW（C# THROW_Instruction -> throw new CodeEE）----
    // 语义要点一：Emuera 的 CATCH **不是**通用异常捕获 ——
    //   文档《异常分支：TRYC / CATCH / ENDCATCH》：「用于捕获『函数不存在』的情况」。
    //   所以 THROW 不会被 CATCH 接住（C# 里 JumpToEndCatch 只在「找不到函数」时用）。
    // 语义要点二：THROW 中断本次执行（C# 抛 CodeEE -> 进 Error 状态）。
    //   曾经这里「只告警不中断」以便观察上游求值缺陷；CALLF 字符串实参丢引号、
    //   省略实参整数化 "0"、缺省形参未绑定、ARRAYREMOVE 未实现、CALLF 返回值
    //   覆盖 LOCALS[0] 这一串上游缺陷修复后，eraTW 冒烟已无 THROW，恢复中断语义。
    case RunnerInstruction::THROW: {
        QString message;
        if (!line.arguments.isEmpty()) {
            ExpressionEvaluator& ev = getEvaluator();
            const execution::Argument& op = line.arguments.first();
            message = op.value ? stringText(ev.evaluate(*op.value, m_storage, baseData(), m_currentScopeId)) : op.raw;
        }
        m_state->setErrorState();
        reportError(QStringLiteral("THROW: %1").arg(message));
        return ExecState::Error;
    }

    // ---- RESTART：回到当前函数的第一行（Emuera 的 RESTART 指令）----
    // eraTW 的各类菜单（角色自定义、服装选择、商店…）靠它重绘并重新等待输入；
    // 此前未实现，导致「改完一项后菜单不再刷新」。
    case RunnerInstruction::RESTART: {
        const QString fn = line.ownerFunction;
        // RESTART 回到**本段**的 @ 行：段起点是装载期写入的事实，同名 @F 的
        // 第二段不会被误跳回第一段。
        int entry = sd->exit(pc).target;
        if (entry < 0 && !fn.isEmpty()) {
            const int labelLine = m_table->getLabelPosition(script, fn);
            if (labelLine >= 0) entry = labelLine + 1;
        }
        if (entry < 0) {
            m_state->setErrorState();
            reportError(QStringLiteral("RESTART 找不到当前函数的入口标签（%1）").arg(fn));
            return ExecState::Error;
        }
        qCDebug(eraTrace) << "[exec] RESTART" << fn << "->" << entry;
        if (!allowJump(line, entry)) return ExecState::Error;
        gotoLine(entry);       // 跳过标签行，从函数体第一行重新开始
        return ExecState::Continue;
    }

    case RunnerInstruction::SIF: {
        const auto& exit = sd->exit(pc);
        bool cond = false;
        evalCondition(*sd, pc, cond);
        if (cond) advance();
        else gotoLine(exit.target);
        return ExecState::Continue;
    }

    // ---- 循环 ----
    case RunnerInstruction::REPEAT: {
        qint64 count = 0;
        if (m_storage->usesBuiltinCount(m_currentScopeId)) m_storage->setCount(0, 0);
        else writeIntVar(VariableStorage::countName(), QList<int>{}, 0);
        if (!evalInt(line.condition, line.raw, count)) return ExecState::Error;
        const auto& exit = sd->exit(pc);
        if (count <= 0) {
            gotoLine(exit.target);
            return ExecState::Continue;
        }
        LoopFrame f;
        f.kind = LoopFrame::Kind::Repeat;
        f.depth = m_table->depth();
        f.script = script;
        f.end = count;
        f.startLine = pc;
        f.endLine = exit.secondary;
        applyLoopPolicy(f, sd->loopPolicy(exit));
        if (!enterLoopBody(f)) return ExecState::Error;
        m_loops.append(f);
        advance();
        return ExecState::Continue;
    }
    case RunnerInstruction::DO: {
        LoopFrame f;
        f.kind = LoopFrame::Kind::Do;
        f.depth = m_table->depth();
        f.script = script;
        f.startLine = pc;
        const auto& exit = sd->exit(pc);
        f.endLine = exit.secondary;
        applyLoopPolicy(f, sd->loopPolicy(exit));
        if (!enterLoopBody(f)) return ExecState::Error;
        m_loops.append(f);
        advance();
        return ExecState::Continue;
    }
    case RunnerInstruction::LOOP:
    case RunnerInstruction::REND: {
        if (const auto* loop = line.runnerInstruction == RunnerInstruction::LOOP
                ? topLoop(LoopFrame::Kind::Do) : nullptr) {
            const int startLine = loop->startLine;
            bool condition = false;
            if (!evalCondition(*sd, pc, condition)) return ExecState::Error;
            if (condition) {
                auto* frame = topLoop(LoopFrame::Kind::Do);
                if (!frame || !enterLoopBody(*frame)) return ExecState::Error;
                gotoLine(startLine + 1);
            } else {
                m_loops.removeLast();
                advance();
            }
            return ExecState::Continue;
        }
        LoopFrame* f = topLoop(LoopFrame::Kind::Repeat);
        if (f) {
            if (m_storage->usesBuiltinCount(m_currentScopeId)) {
                f->value = std::bit_cast<qint64>(quint64(m_storage->getCount(0)) + 1);
                m_storage->setCount(0, f->value);
            } else {
                const auto& count = VariableStorage::countName();
                f->value = std::bit_cast<qint64>(quint64(readIntVar(count, {0})) + 1);
                writeIntVar(count, QList<int>{}, f->value);
            }
            if (f->value < f->end) {
                if (!enterLoopBody(*f)) return ExecState::Error;
                gotoLine(f->startLine + 1);   // 回到循环体开头
            } else {
                m_loops.removeLast();
                advance();
            }
        } else {
            advance();
        }
        return ExecState::Continue;
    }
    case RunnerInstruction::WHILE: {
        const auto& exit = sd->exit(pc);
        LoopFrame* existing = topLoop(LoopFrame::Kind::While);
        if (existing && existing->startLine == pc) {
            // 由 WEND 回跳而来：重新判断，不重复压栈
            const int endLine = existing->endLine;
            bool cond = false;
            if (!evalCondition(*sd, pc, cond)) return ExecState::Error;
            if (cond) {
                auto* frame = topLoop(LoopFrame::Kind::While);
                if (!frame || !enterLoopBody(*frame)) return ExecState::Error;
                advance();
            } else {
                m_loops.removeLast();
                gotoLine(endLine >= 0 ? endLine + 1 : pc + 1);
            }
            return ExecState::Continue;
        }
        bool cond = false;
        if (!evalCondition(*sd, pc, cond)) return ExecState::Error;
        if (cond) {
            LoopFrame f;
            f.kind = LoopFrame::Kind::While;
            f.depth = m_table->depth();
            f.script = script;
            f.startLine = pc;
            f.endLine = exit.secondary;
            applyLoopPolicy(f, sd->loopPolicy(exit));
            if (!enterLoopBody(f)) return ExecState::Error;
            m_loops.append(f);
            advance();
        } else {
            gotoLine(exit.target);
        }
        return ExecState::Continue;
    }
    case RunnerInstruction::WEND: {
        LoopFrame* f = topLoop(LoopFrame::Kind::While);
        if (f) {
            gotoLine(f->startLine);   // 回到 WHILE 重新判断
        } else {
            advance();
        }
        return ExecState::Continue;
    }
    case RunnerInstruction::FOR: {
        // FOR var, start, end[, step]
        // 优先使用 AST 已归约的类型化参数（TypedArgument::params / exprs）
        QList<const execution::Argument*> ops;
        if (line.argument.kind == ArgKind::ForNext && line.argument.params.size() >= 3) {
            for (const execution::Argument& a : line.argument.params) ops.append(&a);
        } else {
            for (const execution::Argument& a : line.arguments) {
                if (a.raw != QLatin1String(",")) ops.append(&a);
            }
        }
        const auto& exit = sd->exit(pc);
        if (ops.size() >= 3) {
            LoopFrame f;
            f.kind = LoopFrame::Kind::For;
            f.depth = m_table->depth();
            f.script = script;
            f.startLine = pc;
            f.endLine = exit.secondary;
            f.counter = *ops[0];
            if (!evalInt(ops[1]->value, ops[1]->raw, f.value)) return ExecState::Error;
            writeLoopCounter(f.counter, f.value);
            if (!evalInt(ops[2]->value, ops[2]->raw, f.end)) return ExecState::Error;
            f.step = 1;
            if (ops.size() >= 4 && !evalInt(ops[3]->value, ops[3]->raw, f.step)) return ExecState::Error;

            const bool enters = (f.step > 0 && f.value < f.end) || (f.step < 0 && f.value > f.end);
            if (!enters) {
                gotoLine(exit.target);
            } else {
                applyLoopPolicy(f, sd->loopPolicy(exit));
                if (!enterLoopBody(f)) return ExecState::Error;
                m_loops.append(f);
                advance();
            }
        } else {
            advance();
        }
        return ExecState::Continue;
    }
    case RunnerInstruction::NEXT: {
        LoopFrame* f = topLoop(LoopFrame::Kind::For);
        if (f) {
            // The body may change the counter (e.g. recheck a shifted Tetris row).
            const execution::Argument& counter = f->counter;
            if (counter.value && counter.value->kind() == NodeKind::Variable) {
                // 装载期分词的快路径：FOR 计数器（LOCAL / 用户私有/全局数组）的
                // 访问方式在收尾期已解析成 kind + 静态键，NEXT 每次迭代直取，
                // 不再按名字走 eraUpperKey + hasParameter + 角色/系统变量表。
                const auto& variable = static_cast<const execution::Variable&>(*counter.value);
                const QList<int> counterIndices =
                    getEvaluator().resolveIndices(variable, m_storage, baseData(), m_currentScopeId);
                f->value = advanceLoopValue(readIntVarAccess(variable, counterIndices), f->step);
                writeIntVarAccess(variable, counterIndices, f->value);
            } else {
                QString counterName;
                QList<int> counterIndices;
                extractVarRef(counter, counterName, counterIndices);
                f->value = advanceLoopValue(readIntVar(counterName, counterIndices), f->step);
                writeLoopCounter(f->counter, f->value);
            }
            const bool more = (f->step > 0 && f->value < f->end) || (f->step < 0 && f->value > f->end);
            if (more) {
                if (!enterLoopBody(*f)) return ExecState::Error;
                gotoLine(f->startLine + 1);
            } else {
                m_loops.removeLast();
                advance();
            }
        } else {
            advance();
        }
        return ExecState::Continue;
    }
    case RunnerInstruction::BREAK: {
        if (!m_loops.isEmpty() && m_loops.last().depth == m_table->depth()
            && m_loops.last().script == script) {
            const LoopFrame f = m_loops.takeLast();
            if (f.kind == LoopFrame::Kind::Repeat) {
                if (m_storage->usesBuiltinCount(m_currentScopeId)) {
                    m_storage->setCount(0, advanceLoopValue(m_storage->getCount(0), f.step));
                } else {
                    const auto& count = VariableStorage::countName();
                    const QList<int> implicitIndex;
                    writeIntVar(count, implicitIndex, advanceLoopValue(readIntVar(count, implicitIndex), f.step));
                }
            } else if (f.kind == LoopFrame::Kind::For) {
                const execution::Argument& counter = f.counter;
                if (counter.value && counter.value->kind() == NodeKind::Variable) {
                    // 分词快路径（与 NEXT 同款）
                    const auto& variable = static_cast<const execution::Variable&>(*counter.value);
                    const QList<int> indices =
                        getEvaluator().resolveIndices(variable, m_storage, baseData(), m_currentScopeId);
                    writeIntVarAccess(variable, indices,
                        advanceLoopValue(readIntVarAccess(variable, indices), f.step));
                } else {
                    QString counterName;
                    QList<int> indices;
                    extractVarRef(counter, counterName, indices);
                    writeIntVar(counterName, indices,
                        advanceLoopValue(readIntVar(counterName, indices), f.step));
                }
            }
            gotoLine(f.endLine >= 0 ? f.endLine + 1 : pc + 1);
        } else {
            advance();
        }
        return ExecState::Continue;
    }
    case RunnerInstruction::CONTINUE: {
        if (!m_loops.isEmpty() && m_loops.last().depth == m_table->depth()
            && m_loops.last().script == script) {
            // 跳到**循环末尾行**（NEXT / LOOP / WEND），让「自增 + 条件」正常执行。
            // 对齐 C#：CONTINUE 的目标是循环的 continue 点，而不是循环体开头。
            const LoopFrame& f = m_loops.last();
            gotoLine(f.endLine >= 0 ? f.endLine : f.startLine + 1);
        } else {
            advance();
        }
        return ExecState::Continue;
    }

    // ---- QUIT（对齐 C# FunctionCode.QUIT：结束本次执行）
    // 此前 QUIT 只被识别为指令名、没有任何执行分支 —— 脚本里的 QUIT
    // 被静默忽略，程序不会退出（自动化跑测试时表现为「菜单被反复重跑」）。
    case RunnerInstruction::QUIT: {
        m_state->requestQuit();   // 结束程序（Halt 会被系统层当成「回到底层」）
        emit finished();
        return ExecState::Halt;
    }

    // ---- EE QUIT 族（v11）：QUIT_AND_RESTART / FORCE_QUIT / FORCE_QUIT_AND_RESTART ----
    //   QUIT_AND_RESTART       = QUIT + 重启标志（C# Program.rebootFlag；
    //                            退出流程收到回车后 Reboot() 重载本目录）
    //   FORCE_QUIT             = 不等待输入立即退出（C# Console.ForceQuit()）
    //   FORCE_QUIT_AND_RESTART = 不等待输入立即退出 + 重启标志
    // 与 C# 的差别（有意为之，注释存档）：C# 的 QUIT 会先停在一个「按回车继续」
    // 的等待上，FORCE_* 跳过该等待。本移植的 QUIT 本就是同步结束（不插等待），
    // 因此 QUIT 与 FORCE_QUIT 在此等价；重启请求由 restartRequested 标志区分，
    // EraEngine 收到 restartRequestedByScript 后异步重载（等价 C# Reboot）。
    case RunnerInstruction::QUIT_AND_RESTART:
    case RunnerInstruction::FORCE_QUIT:
    case RunnerInstruction::FORCE_QUIT_AND_RESTART: {
        if (line.instructionToken.mode<QuitKind>() == QuitKind::Restart) {
            m_state->requestRestart();   // = requestQuit() + 重启标志
        } else {
            m_state->requestQuit();
        }
        qCDebug(eraTrace) << "[quit]" << name << "重启标志" << m_state->restartRequested()
                          << "行" << line.position.toString();
        emit finished();
        return ExecState::Halt;
    }

    // ---- 跳转 / 调用 ----
    case RunnerInstruction::GOTO:
    case RunnerInstruction::GOTOFORM:
    case RunnerInstruction::TRYGOTO:
    case RunnerInstruction::TRYGOTOFORM:
    case RunnerInstruction::TRYCGOTO:
    case RunnerInstruction::TRYCGOTOFORM:
        return doGotoLine(line, sd,
            line.runnerInstruction == RunnerInstruction::GOTOFORM
                || line.runnerInstruction == RunnerInstruction::TRYGOTOFORM
                || line.runnerInstruction == RunnerInstruction::TRYCGOTOFORM,
            line.runnerInstruction != RunnerInstruction::GOTO
                && line.runnerInstruction != RunnerInstruction::GOTOFORM);
    // ---- CALLEVENT / TRYCALLEVENT（对齐 C# CALLEVENT_Instruction）----
    // 依次调用同名事件函数（#PRI -> 普通 -> #LATER；#SINGLE 且 RETURN 1 跳过
    // 剩余；#ONLY 返回后终止），全部返回后回到 CALLEVENT 的下一行。
    // 目标不存在 -> 静默跳过；目标是普通函数 -> 报错（C# CodeEE）。
    case RunnerInstruction::CALLEVENT:
    case RunnerInstruction::TRYCALLEVENT: {
        const QString label = line.arguments.isEmpty()
                                  ? QString() : line.arguments.first().raw.trimmed();
        if (startEventCallChain(label)) {
            return ExecState::Continue;
        }
        advance();
        return ExecState::Continue;
    }

    case RunnerInstruction::StringCall: {
        const auto token = line.instructionToken;
        const bool isTry = token.prefix != InstructionPrefix::None;
        const bool isJump = token.keyword == InstructionKeyword::Jump;
        if (line.arguments.size() != 1 || !line.arguments.first().value)
            throw std::runtime_error("CALLSTR requires one string expression");
        QString text;
        if (!getEvaluator().evaluateStr(*line.arguments.first().value, m_storage, text, m_currentScopeId))
            throw std::runtime_error("CALLSTR requires a string expression");
        text = text.trimmed();
        if (text.isEmpty()) {
            advance();
            return ExecState::Continue;
        }

        // Only a label and argument list are accepted here. Compile that list
        // using the regular CALL grammar with the current caller scope.
        const auto fail = [&](const QString& error) -> ExecState {
            if (isTry) return doCallLine(execution::Instruction{}, false, true, isJump);
            throw std::runtime_error(QStringLiteral("%1: %2").arg(name, error).toStdString());
        };
        const int comment = StrFormParser::findTopLevel(text, u';', 0, -1);
        if (comment >= 0) text = text.left(comment).trimmed();
        int targetEnd = 0;
        while (targetEnd < text.size() && !text[targetEnd].isSpace()
               && text[targetEnd] != u',' && text[targetEnd] != u'(') ++targetEnd;
        const QString target = text.left(targetEnd);
        if (target.isEmpty() || target.contains(u'=') || target.contains(u')'))
            return fail(QStringLiteral("invalid call target"));
        const QString args = text.mid(targetEnd).trimmed();
        if (args.startsWith(u'(')) {
            const int close = StrFormParser::findTopLevel(args, u')', 1, -1);
            if (close != args.size() - 1)
                return fail(QStringLiteral("invalid parenthesized argument list"));
        } else if (!args.isEmpty() && !args.startsWith(u',')) {
            return fail(QStringLiteral("expected '(' or ',' after the call target"));
        }
        ParseDiagnostics diagnostics;
        auto call = execution::Instruction::lower(m_table->runtimeCommand(QStringLiteral("CALL ") + text, diagnostics));
        if (call.isError || call.kind != LineKind::Instruction || call.runnerInstruction != RunnerInstruction::CALL
            || call.arguments.isEmpty() || call.arguments.first().raw.isEmpty())
            return fail(QStringLiteral("invalid call syntax"));
        for (const auto& diagnostic : diagnostics.all()) {
            if (diagnostic.effect == DiagEffect::RejectLine) return fail(diagnostic.message);
        }
        for (qsizetype i = 1; i < call.arguments.size(); ++i) {
            if (!call.arguments.at(i).value)
                return fail(QStringLiteral("invalid call argument"));
        }
        return doCallLine(call, false, isTry, isJump);
    }

    case RunnerInstruction::CALL:          return doCallLine(line, false, false);
    case RunnerInstruction::CALLFORM:      return doCallLine(line, true,  false);
    case RunnerInstruction::TRYCALL:
    case RunnerInstruction::TRYCCALL:      return doCallLine(line, false, true);
    case RunnerInstruction::TRYCALLFORM:
    case RunnerInstruction::TRYCCALLFORM:  return doCallLine(line, true,  true);
    case RunnerInstruction::JUMP:          return doCallLine(line, false, false, true);
    case RunnerInstruction::JUMPFORM:      return doCallLine(line, true,  false, true);
    case RunnerInstruction::TRYJUMP:
    case RunnerInstruction::TRYCJUMP:      return doCallLine(line, false, true,  true);
    case RunnerInstruction::TRYJUMPFORM:
    case RunnerInstruction::TRYCJUMPFORM:  return doCallLine(line, true,  true,  true);

    // ---- TRYCALLLIST / TRYJUMPLIST / TRYGOTOLIST（GOTOLIST 为宽松别名）----
    // 依次尝试体内 FUNC 条目，命中即去；全部失败 -> ENDFUNC 之后
    // （对齐 C# doFlowControlFunction 的 callList 遍历 + state.JumpTo(func.JumpTo)）。
    case RunnerInstruction::TRYCALLLIST:
    case RunnerInstruction::TRYJUMPLIST:
    case RunnerInstruction::TRYGOTOLIST:
    case RunnerInstruction::GOTOLIST: {
        return doTryListLine(line, *sd);
    }

    // ---- FUNC / ENDFUNC ----
    // 只允许出现在 TRY*LIST 体内（C# ErbLoader 装载期校验）；正常执行流经
    // TRY*LIST 分派不会顺序落入这两行。顺序落入 = 装载期结构异常或 ENDFUNC
    // 落点，一律空过（不报错，保持与三游戏数据兼容）。
    case RunnerInstruction::FUNC:
    case RunnerInstruction::ENDFUNC: {
        advance();
        return ExecState::Continue;
    }

    // ---- CALLF / CALLFORMF：调用「式中関数」并把返回值写进 RESULT / RESULTS:0 ----
    //   CALLF MAKE_EXIST(CLASS_NAME)        （eraTW 的 EXISTOBJ 系全靠它）
    //   CALLFORMF FUNC_%X%(A, B)
    // 对齐 C# CALLF_Instruction：目标是 function-method（不是 CALL 的标签），
    // 实参照旧求值；**返回值直接丢弃**（C# DoInstruction 只有 mToken.GetValue(exm)）。
    // 此前把字符串返回值写进 LOCALS[0]、整数写进 RESULT —— LOCALS[0] 是局部槽，
    // 会把调用者刚写入的 LOCALS 覆盖掉（eraTW 的 TEMP_RE_STR 因此恒返回空串，
    // GET_STR/OBJ 系全链失效）。
    // 以前这条完全没有实现 -> EXIST 系列函数形同虚设。
    // ---- TRYCALLF / TRYCALLFORMF（EE，C# TRYCALLF_Instruction）----
    // CALLF 的 TRY 版：目标是**式中関数**（#FUNCTION/#FUNCTIONS）时正常调用并
    // **丢弃返回值**；目标不存在（未定义 / 不是函数而是普通标签）时**静默跳过**，
    // 不报错、不触发 CATCH（EE readme：想捕获请改用 EXISTFUNCTION 判断）。
    // C#：GetFunctionMethod(..., try=true) 返回 null 则直接 return。
    case RunnerInstruction::TRYCALLF:
    case RunnerInstruction::TRYCALLFORMF:
    case RunnerInstruction::CALLF:
    case RunnerInstruction::CALLFORMF: {
        const bool isTry = line.instructionToken.prefix != InstructionPrefix::None;
        const bool isForm = line.instructionToken.has(InstructionSuffix::Form);
        QString funcName = line.arguments.isEmpty() ? QString() : line.arguments.first().raw;
        if (isForm && !line.arguments.isEmpty() && line.arguments.first().value) {
            funcName = stringText(getEvaluator().evaluate(*line.arguments.first().value, m_storage, baseData(), m_currentScopeId));
        } else if (isForm) {
            throw std::runtime_error("FORM function name has no load-time AST");
        }
        // TRY：先做存在性判定（0=未定义 1=普通関数(标签) 2=#FUNCTION 3=#FUNCTIONS）。
        // 只有 2/3 才是 CALLF 系列的目标 —— 与 C# 的 null 判定等价。
        if (isTry && (!m_table || m_table->functionExistsKind(funcName, true) < 2)) {
            qCDebug(eraTrace) << "[trycallf]" << funcName << "不存在（TRYCALLF 静默跳过）行"
                              << line.position.toString();
            advance();
            return ExecState::Continue;
        }
        const auto resolution = resolveFunctionCall(funcName, [this](const QString& name) {
            return m_table ? m_table->userCallReturnType(name) : OperandType::Unknown;
        }, m_table ? m_table->variableTable().extensionSelection() : ExtensionSelection{});
        const auto* decl = resolution.isUserFunction ? m_table->userFunction(funcName) : nullptr;
        const qsizetype supplied = qMax(qsizetype(0), line.arguments.size() - 1);
        const qsizetype consumed = decl ? decl->consumedActualCount(supplied) : supplied;
        if (consumed < supplied) reportUserCallSurplus(userCallSurplusMessage(*decl, supplied), &line);
        QList<QSharedPointer<execution::Expr>> arguments;
        QList<int> omittedArgs;
        for (qsizetype i = 1; i < line.arguments.size() && arguments.size() < consumed; ++i) {
            const execution::Argument& operand = line.arguments.at(i);
            if (!operand.isString && operand.raw == QLatin1String(",")) continue;
            // 省略实参位（`CALLF F(, "x", y)`）：占位但**不求值**，形参取声明缺省
            // 值或零值/空串（对齐 C# 的实参 null）。此前这里直接丢弃空片段，
            // 后续实参整体左移 —— eraTW 的 `CALLF OBJNAME_TO_ID(, "RESET",
            // CLASS_NAME)` 把 "RESET" 传给了 ARG，RESET 初始化永不执行，
            // 角色列表 ID 恒为 -1，CHECK_CHARA 收到列表名后 THROW。
            if (operand.omitted) {
                omittedArgs.append(arguments.size());
                arguments.append(QSharedPointer<execution::Literal>::create(0));
                continue;
            }
            if (!operand.value) {
                reportError(QStringLiteral("CALLF 参数缺少装载期 AST at %1 raw[%2]=<%3> line=<%4>")
                    .arg(line.position.toString()).arg(i).arg(operand.raw, line.raw));
                return ExecState::Error;
            }
            arguments.append(operand.value);
        }
        // Function dispatch may depend on a FORM label, but its arguments are
        // already compiled nodes. Do not rebuild or tokenize a call string.
        execution::Call call(funcName, arguments);
        for (int oi : omittedArgs) call.markArgOmitted(oi);
        if (resolution.isUserFunction) { call.setUserFunction(true); call.setValueType(resolution.returnType); }
        else if (resolution.isBuiltin) {
            call.setValueType(resolvedFunctionReturnType(resolution, arguments));
            if (resolution.extensionSpec) call.setExtensionSpec(resolution.extensionSpec);
            else call.setBuiltinIndex(resolution.builtinIndex);
        }
        const QVariant value = getEvaluator().evaluate(call, m_storage, baseData(), m_currentScopeId);
        Q_UNUSED(value);
        advance();
        return ExecState::Continue;
    }

    // ---- RETURNFORM（对齐 C# FunctionCode.RETURNFORM：字符串 FORM 返回）----
    //   RETURNFORM <格式串> -> RESULTS:0 = 展开结果（RESULTS 全局，跨函数共享）
    //   然后与 RETURN 相同地弹栈返回。此前未实现 -> 落「其它指令」静默跳过，
    //   函数返回值丢失。eraTW 基础版枚举（BuiltInFunctionCode.cs）含 RETURNFORM。
    case RunnerInstruction::RETURNFORM: {
        ExpressionEvaluator* ev = &getEvaluator();
        m_lastReturnValue = QVariant::fromValue<qint64>(0);
        if (!line.arguments.isEmpty()) {
            const execution::Argument& op = line.arguments.first();
            QString text;
            if (op.isString) text = op.raw;
            else if (op.value) {
                text = stringText(ev->evaluate(*op.value, m_storage, baseData(), m_currentScopeId));
            } else {
                text = op.raw;
            }
            // RESULTS 全局（C# VariableData.cs:202，跨函数共享）
            m_storage->setGlobalStr1D(QStringLiteral("RESULTS"), 0, text, eravar::kGlobalScope);
            m_storage->setLocalStr(0, text);
            // 返回值：字符串型函数的调用方读的是 m_lastReturnValue（与 RETURNF 同路径）
            m_lastReturnValue = QVariant(text);
        }
        if (!returnFromCall()) return ExecState::Halt;
        return ExecState::Continue;
    }
    case RunnerInstruction::RETURN:
    case RunnerInstruction::RETURNF: {
        m_lastReturnValue = QVariant::fromValue<qint64>(0);
        ExpressionEvaluator* ev = &getEvaluator();
        if (line.instructionToken.has(InstructionSuffix::Method)) {
            if (!line.arguments.isEmpty()) {
                const execution::Argument& op = line.arguments.first();
                m_lastReturnValue = op.isString ? QVariant(op.raw)
                    : op.value ? ev->evaluate(*op.value, m_storage, baseData(), m_currentScopeId)
                             : evaluateLoadedOperand(*ev, op, m_storage, baseData(), m_currentScopeId);
            } else {
                // 裸 RETURNF：对齐 C# ReturnF(null) —— MethodReturnValue=null，
                // 调用方按函数类型读缺省值。#FUNCTIONS 必须取**空串**而非把整数
                // 0 字符串化成 "0"（eraTW GET_OBJ 的 `SIF TEMP_GET(...)==\"0\"`
                // 拦截后 RETURNF 缺省值成了 "0"，无農民数据的角色全显示 0）。
                const UserFunctionDecl* finfo =
                    m_table->userFunction(m_table->currentFrame().callLabel);
                if (finfo && finfo->isMethod && finfo->returnsString())
                    m_lastReturnValue = QVariant(QString());
            }
        } else {
            // Evaluate all return expressions before changing RESULT; later
            // expressions may read the previous RESULT values.
            QList<qint64> values;
            for (const execution::Argument& op : line.arguments) {
                if (op.raw == QLatin1String(",")) continue;
                qint64 value = 0;
                evalInt(op.value, op.raw, value);
                values.append(value);
            }
            if (values.isEmpty()) values.append(0);
            for (int i = 0; i < values.size(); ++i) {
                m_storage->setSystemVariable("RESULT", i, values[i]);
                m_storage->setGlobalInt1D("RESULT", i, values[i], eravar::kGlobalScope);
            }
            m_lastReturnValue = QVariant::fromValue<qint64>(values.first());
        }
        // [qdbug] RETURN 跟踪（保留的调试桩）：追查 eraTW「KOJO_MULTIPLE 返回 2 后
        // ADD_ALL_CHARACTERS 的 FOR 循环未继续」类返回/弹栈异常；
        // QT_LOGGING_RULES="era.trace.debug=true" 打开。
        qCDebug(eraTrace) << "[qdbug] RETURN from" << line.position.toString()
                          << "ret =" << m_lastReturnValue;
        if (!returnFromCall()) {
            // 顶层 RETURN：脚本结束
            return ExecState::Halt;
        }
        return ExecState::Continue;
    }

    // ---- SWAP / SWAPVAR：交换两个变量的值（对齐 C# SP_SWAP_Instruction）----
    case RunnerInstruction::SWAP:
    case RunnerInstruction::SWAPVAR: {
        QList<const execution::Argument*> ops;
        if (line.argument.kind == ArgKind::Swap && line.argument.params.size() >= 2) {
            for (const execution::Argument& a : line.argument.params) ops.append(&a);
        } else {
            for (const execution::Argument& a : line.arguments) {
                if (a.raw != QLatin1String(",")) ops.append(&a);
            }
        }
        if (ops.size() >= 2) {
            QString na, nb;
            QList<int> ia, ib;
            if (extractVarRef(*ops[0], na, ia) && extractVarRef(*ops[1], nb, ib)) {
                const qint64 va = readIntVar(na, ia);
                const qint64 vb = readIntVar(nb, ib);
                writeIntVar(na, ia, vb);
                writeIntVar(nb, ib, va);
            }
        }
        advance();
        return ExecState::Continue;
    }

    // ---- ARRAYCOPY / ARRAYSHIFT / ARRAYREMOVE / ARRAYSORT（对齐 C# ArrayControl 系）----
    // 此前完全没实现：解析通过但执行期静默跳过。eraTW 的 TEMPVAR.OBJ 系靠
    // ARRAYREMOVE 从临时变量数组里删除元素 —— 空操作导致元素残留、VAR_CNT
    // 涨到上限后 THROW「保持変数が上限に達しています」。
    // COPY 支持 1–3 维；SHIFT/REMOVE/SORT 支持一维，角色数组不支持。
    case RunnerInstruction::ARRAYCOPY:
    case RunnerInstruction::ARRAYSHIFT:
    case RunnerInstruction::ARRAYREMOVE:
    case RunnerInstruction::ARRAYSORT: {
        advance();
        QList<execution::Argument> ops;
        for (const execution::Argument& a : line.arguments) {
            if (a.raw != QLatin1String(",")) ops.append(a);
        }
        // 本行的段身份：数组名 -> 存储键的解析位置（与 find(var, line.scopeKey)
        // 和 shapeOf(...) 用的是同一个作用域）。只 intern 一次。
        const eravar::ScopeId arrayScope = eravar::internName(line.scopeKey);
        auto evalOp = [&](int i, qint64 def) -> qint64 {
            if (i >= ops.size()) return def;
            qint64 v = def;
            evalInt(ops.at(i).value, ops.at(i).raw, v);
            return v;
        };
        // 数组逻辑长度：优先声明长度，其次实际存储长度
        auto length1D = [&](const QString& var) -> int {
            if (m_table) {
                const VariableDecl* decl =
                    m_table->variableTable().find(var, line.scopeKey);
                if (decl && decl->dimension == 1 && !decl->lengths.isEmpty()
                    && decl->lengths.first() > 0)
                    return decl->lengths.first();
            }
            return qMax(0, m_storage->arraySize(var, arrayScope));
        };
        // 是否字符串数组（按声明类型；系统数组按装载期元数据 —— 与 ARRAYCOPY 同口径，
        // 否则 `ARRAYSHIFT RESULTS, …` 会被当成整型数组，写进看不到的通道）
        auto isStrArray = [&](const QString& var) -> bool {
            // LOCAL/ARG 是**整型**槽位，LOCALS/ARGS 是**字符串**槽位；这四个名字
            // 既没有声明表项、也不在系统变量元数据里（装载期分成独立的
            // LocalSlot/ArgSlot/LocalStr/ArgStr 类别），必须在这里显式点名，
            // 否则 `ARRAYSHIFT ARGS, -1, ""` 会被当成整型数组处理（写进影子容器）。
            const QString upper = var.trimmed().toUpper();
            if (upper == QLatin1String("LOCALS") || upper == QLatin1String("ARGS"))
                return true;
            if (upper == QLatin1String("LOCAL") || upper == QLatin1String("ARG"))
                return false;
            if (m_table) {
                const VariableDecl* decl =
                    m_table->variableTable().find(var, line.scopeKey);
                if (decl) return decl->type == OperandType::Str;
            }
            return sysvar::systemVariableMetadataDyn(var.toStdString()).type
                   == OperandType::Str;
        };

        if (line.runnerInstruction == RunnerInstruction::ARRAYREMOVE) {
            // ARRAYREMOVE var, start, num：左移 num 个元素，尾部补 0/""（长度不变）。
            // eraTW 私家改造版 v39：num <= 0 时从 start 删到末尾。
            if (ops.isEmpty()) return ExecState::Continue;
            const QString var = ops.first().raw.trimmed();
            const int len = length1D(var);
            const qint64 startN = evalOp(1, 0);
            if (startN < 0 || startN > std::numeric_limits<int>::max()) return ExecState::Continue;
            const int start = static_cast<int>(startN);
            qint64 numN = evalOp(2, 0);
            if (len <= 0 || start < 0 || start >= len) return ExecState::Continue;
            const int num = (numN <= 0) ? (len - start) : static_cast<int>(qMin<qint64>(numN, len - start));
            if (isStrArray(var)) {
                QStringList vals;
                for (int i = 0; i < len; ++i) vals << m_storage->getStrElement1D(var, i, arrayScope);
                for (int i = start; i < len; ++i)
                    m_storage->setStrElement1D(var, i, (i + num < len) ? vals.at(i + num) : QString(), arrayScope);
            } else {
                QList<qint64> vals;
                for (int i = 0; i < len; ++i) vals << m_storage->getIntElement1D(var, i, arrayScope);
                for (int i = start; i < len; ++i)
                    m_storage->setIntElement1D(var, i, (i + num < len) ? vals.at(i + num) : 0, arrayScope);
            }
            return ExecState::Continue;
        }
        if (line.runnerInstruction == RunnerInstruction::ARRAYSHIFT) {
            // ARRAYSHIFT var, shift, def[, start, num]：区间内元素平移，空出的格子填 def
            if (ops.isEmpty()) return ExecState::Continue;
            const QString var = ops.first().raw.trimmed();
            const int len = length1D(var);
            const qint64 shiftN = evalOp(1, 0);
            if (shiftN < std::numeric_limits<int>::min()
                || shiftN > std::numeric_limits<int>::max()) return ExecState::Continue;
            const int shift = static_cast<int>(shiftN);
            if (len <= 0 || shift == 0) return ExecState::Continue;
            const qint64 startN = evalOp(3, 0);
            if (startN < 0 || startN > std::numeric_limits<int>::max()) return ExecState::Continue;
            const int start = static_cast<int>(startN);
            if (start < 0 || start >= len) return ExecState::Continue;
            const bool hasNum = ops.size() > 4;
            qint64 numN = evalOp(4, -1);
            // 负数仅表示省略参数时的内部 sentinel；显式负数是非法范围，
            // 必须拒绝执行，不能误当成“移动到末尾”。
            if (hasNum && numN < 0) return ExecState::Continue;
            int num = hasNum ? static_cast<int>(qMin<qint64>(numN, len - start))
                             : (len - start);
            if (num <= 0) return ExecState::Continue;
            const bool strArr = isStrArray(var);
            // 字符串数组的默认值只按字符串取（raw 已去引号）；**不要**再按整数求值 ——
            // `ARRAYSHIFT RESULTS, 1, ""` 的 `""` 当整数求值会抛
            // 「表达式求值失败：」（实测：整条指令变 Error 停住）。
            const QString defS = ops.size() > 2 ? (ops.at(2).isString ? ops.at(2).raw : QString())
                                                : QString();
            const qint64 defI = strArr ? 0 : evalOp(2, 0);
            if (strArr) {
                QStringList vals;
                for (int i = 0; i < len; ++i) vals << m_storage->getStrElement1D(var, i, arrayScope);
                for (int i = start; i < start + num; ++i) {
                    const qint64 src = qint64(i) - qint64(shift);
                    m_storage->setStrElement1D(var, i,
                        (src >= start && src < start + num) ? vals.at(int(src)) : defS, arrayScope);
                }
            } else {
                QList<qint64> vals;
                for (int i = 0; i < len; ++i) vals << m_storage->getIntElement1D(var, i, arrayScope);
                for (int i = start; i < start + num; ++i) {
                    const qint64 src = qint64(i) - qint64(shift);
                    m_storage->setIntElement1D(var, i,
                        (src >= start && src < start + num) ? vals.at(int(src)) : defI, arrayScope);
                }
            }
            return ExecState::Continue;
        }
        if (line.runnerInstruction == RunnerInstruction::ARRAYSORT) {
            // ARRAYSORT var[, FORWARD|BACK[, start[, num]]]
            if (ops.isEmpty()) return ExecState::Continue;
            const QString var = ops.first().raw.trimmed();
            const int len = length1D(var);
            if (len <= 0) return ExecState::Continue;
            const bool back = (ops.size() > 1
                               && ops.at(1).raw.trimmed().toUpper() == QLatin1String("BACK"));
            const qint64 startN = evalOp(2, 0);
            if (startN < 0 || startN > std::numeric_limits<int>::max()) return ExecState::Continue;
            const int start = static_cast<int>(startN);
            const bool hasNum = ops.size() > 3;
            qint64 numN = evalOp(3, -1);
            if (start < 0 || start >= len) return ExecState::Continue;
            // 负数仅表示省略参数时的内部 sentinel；显式负数是非法范围。
            if (hasNum && numN < 0) return ExecState::Continue;
            const int num = hasNum ? static_cast<int>(qMin<qint64>(numN, len - start))
                                   : (len - start);
            if (num <= 1) return ExecState::Continue;
            if (isStrArray(var)) {
                QStringList vals;
                for (int i = 0; i < len; ++i) vals << m_storage->getStrElement1D(var, i, arrayScope);
                std::sort(vals.begin() + start, vals.begin() + start + num,
                          [&](const QString& a, const QString& b) {
                              return back ? (a > b) : (a < b);
                          });
                for (int i = 0; i < len; ++i) m_storage->setStrElement1D(var, i, vals.at(i), arrayScope);
            } else {
                QList<qint64> vals;
                for (int i = 0; i < len; ++i) vals << m_storage->getIntElement1D(var, i, arrayScope);
                std::sort(vals.begin() + start, vals.begin() + start + num,
                          [&](qint64 a, qint64 b) { return back ? (a > b) : (a < b); });
                for (int i = 0; i < len; ++i) m_storage->setIntElement1D(var, i, vals.at(i), arrayScope);
            }
            return ExecState::Continue;
        }
        // C# CopyArray: evaluate string names once, copy source to destination
        // over the per-axis intersection without resizing either declaration.
        const auto failCopy = [&](const QString& reason) {
            m_state->setErrorState();
            reportError(QStringLiteral("ARRAYCOPY: %1").arg(reason));
            return ExecState::Error;
        };
        if (ops.size() != 2) return failCopy(QStringLiteral("需要两个字符串参数"));
        QStringList names;
        const eravar::ScopeId expressionScope = eravar::internName(line.scopeKey);
        for (const execution::Argument& operand : ops) {
            if (!operand.value || operand.value->valueType() != OperandType::Str)
                return failCopy(QStringLiteral("数组名需要装载期字符串表达式 AST"));
            QString evaluatedName;
            if (!getEvaluator().evaluateStr(*operand.value, m_storage, evaluatedName, expressionScope))
                return failCopy(QStringLiteral("数组名表达式求值失败：%1").arg(operand.raw));
            names.append(evaluatedName.toUpper());
        }
        struct CopyArrayInfo {
            QString name;
            OperandType type;
            QList<int> shape;
        };
        QList<CopyArrayInfo> arrays;
        for (int i = 0; i < 2; ++i) {
            const QString& var = names[i];
            const auto* decl = m_table->variableTable().find(var, line.scopeKey);
            const auto meta = sysvar::systemVariableMetadataDyn(var.toStdString());
            const int rank = decl ? decl->dimension : meta.dimension;
            const auto type = decl ? decl->type : meta.type;
            if (type == OperandType::Unknown || rank < 1 || rank > 3)
                return failCopy(QStringLiteral("第%1参数\"%2\"指定的变量名不存在")
                                    .arg(i + 1).arg(var));
            if (decl ? decl->isCharaData : meta.characterData)
                return failCopy(QStringLiteral("第%1参数\"%2\"是一个角色变量(不支持)").arg(i + 1).arg(var));
            if (i == 1 && (decl ? decl->isConst : meta.readOnly))
                return failCopy(QStringLiteral("第2参数\"%1\"是一个只读变量").arg(var));
            // 形状的唯一入口（声明 -> 装载期尺寸表 -> 多维容器几何）；REF 的键
            // 已在 storageName 里解析成目标数组，所以拿到的是目标的形状。
            auto shape = m_storage->shapeOf(var, arrayScope).lengths;
            if (shape.size() != rank && decl && decl->isConst) {
                shape = decl->lengths;
                if (rank == 1 && shape.value(0) <= 0)
                    shape = {m_table->variableTable().resolveNamedArraySize(var, line.scopeKey)};
            }
            if (shape.size() != rank) return failCopy(QStringLiteral("数组尺寸不可用：%1").arg(var));
            arrays.append({var, type, shape});
        }
        const auto& src = arrays[0];
        const auto& dest = arrays[1];
        if (src.type != dest.type)
            return failCopy(QStringLiteral("源数组 %1 和目标数组 %2 的类型不一致")
                                .arg(src.name, dest.name));
        if (src.shape.size() != dest.shape.size())
            return failCopy(QStringLiteral("源数组 %1 和目标数组 %2 的维度不一致")
                                .arg(src.name, dest.name));
        const int rank = src.shape.size();
        QList<int> extent;
        for (int axis = 0; axis < rank; ++axis) extent.append(qMin(src.shape[axis], dest.shape[axis]));
        const auto flatIndex = [&](const CopyArrayInfo& array, int x, int y, int z) {
            return rank == 1 ? x : (rank == 2 ? x * array.shape[1] + y
                                                : (x * array.shape[1] + y) * array.shape[2] + z);
        };
        const auto readInt = [&](const CopyArrayInfo& array, int x, int y, int z) {
            QVariant constant;
            if (m_table->variableTable().resolveNamedElement(array.name, flatIndex(array, x, y, z),
                                                              OperandType::Int, constant, line.scopeKey))
                return constant.toLongLong();
            QList<int> indices{x};
            if (rank >= 2) indices.append(y);
            if (rank == 3) indices.append(z);
            return m_storage->readIntByName(array.name, indices, arrayScope);
        };
        const auto readStr = [&](const CopyArrayInfo& array, int x, int y, int z) {
            QVariant constant;
            if (m_table->variableTable().resolveNamedElement(array.name, flatIndex(array, x, y, z),
                                                              OperandType::Str, constant, line.scopeKey))
                return constant.toString();
            QList<int> indices{x};
            if (rank >= 2) indices.append(y);
            if (rank == 3) indices.append(z);
            return m_storage->getStringSlot(array.name, indices, arrayScope).text;
        };
        for (int x = 0; x < extent[0]; ++x)
            for (int y = 0; y < (rank >= 2 ? extent[1] : 1); ++y)
                for (int z = 0; z < (rank == 3 ? extent[2] : 1); ++z) {
                    QList<int> indices{x};
                    if (rank >= 2) indices.append(y);
                    if (rank == 3) indices.append(z);
                    if (src.type == OperandType::Str) {
                        m_storage->setStringSlot(dest.name, indices,
                                                 FlatStringValue(readStr(src, x, y, z)), arrayScope);
                    } else {
                        const qint64 value = readInt(src, x, y, z);
                        m_storage->writeIntByName(dest.name, indices, value, arrayScope);
                    }
                }
        return ExecState::Continue;
    }

    // ---- WAIT / WAITANYKEY / FORCEWAIT（对齐 C# WAIT_Instruction）----
    //   WAIT       -> Console.ReadAnyKey()        等任意键（可被跳过功能略过）
    //   WAITANYKEY -> Console.ReadAnyKey(true,false)
    //   FORCEWAIT  -> Console.ReadAnyKey(false,true) 跳过功能不能略过的 WAIT
    // 三者都挂起等输入；「跳过模式下的差异」属于输入层能力，此处统一等任意键。
    case RunnerInstruction::WaitForKey: {
        // SKIPLOG 跳过中（C# MesSkip）：
        //   WAIT / WAITANYKEY（ReadAnyKey 可跳过）-> 直接放行，保持跳过状态；
        //   FORCEWAIT（ReadAnyKey(false,true) 的 StopMesskip）-> 不可跳过，
        //   但会把跳过状态清掉（C# 循环 break 后 MesSkip = false）。
        if (m_engine && m_engine->mesSkip()) {
            if (line.instructionToken.prefix == InstructionPrefix::Force) {
                m_engine->setMesSkip(false);
            } else {
                qCDebug(eraTrace) << "[skiplog]" << name << "跳过中自动放行，行"
                                  << line.position.toString();
                advance();
                return ExecState::Continue;
            }
        }
        advance();
        if (m_machine) {
            m_machine->waitAnyKey();
            return m_state->getExecState();
        }
        return ExecState::WaitInput;
    }

    // ---- 输入等待（由中心执行状态挂起）----
    // 非分支数不在这里拦：C# 语义是任何输入都写 RESULT 继续执行，
    // 落空分支由脚本自己的流程兜底（SELECTCASE 落空 -> RESTART/GOTO
    // 重画菜单再等输入），引擎只负责把 RESTART/GOTO 跑对。
    case RunnerInstruction::ReadValue: {
        const bool isStr = line.instructionToken.has(InstructionSuffix::String);
        // C# INPUT_Instruction：**给了实参**才 HasDefValue=true（DefIntValue=实参）。
        // 这个缺省值决定「空回车」的语义 —— 有缺省交缺省、没有则忽略输入继续等
        //（C# doInputToEmueraProgram）。eraTW 的外出列表用的是无参 `INPUT`：
        // 空回车必须**什么都不发生**；以前 QML 把空输入当 0 交出去，恰好命中
        // `ELSEIF RESULT == MAIN_MAP` -> 「从外面回家」，表现就是「没操作就自动返回」。
        m_waitDefault = QVariant();
        // C# SP_INPUT / SP_INPUTS_ArgumentBuilder：实参按**逗号位**归位 ——
        // 第 1 位 = 缺省值，第 2 位 = 鼠标输入开关，第 3 位 = CanSkip。
        // 整数族的第 4 位只在装载期检查，不求值。
        // 词法把 "," 留成独立的分隔符操作数（Operand::raw == ","），所以这里
        // 不能简单跳过逗号：`INPUTS , 1`（缺省值留空、允许鼠标）跳过逗号后
        // 会把 1 误当缺省值；按分隔符推进字段号才能还原位置。
        const execution::Argument* def = nullptr;
        const execution::Argument* mouse = nullptr;
        bool canSkip = false;
        // Keep the field map local to this instruction. Do not compact operands:
        // the empty first field is meaningful and the second field must stay field 2.
        int field = 0;
        for (const execution::Argument& a : line.arguments) {
            const QString r = a.raw.trimmed();
            if (!a.isString && (r == QLatin1String(",") || r == QLatin1String(":"))) {
                ++field;
                continue;
            }
            if (a.omitted) continue;
            if (field == 0 && !def) def = &a;
            if (field == 1 && !mouse) mouse = &a;
            if (field == 2) canSkip = true;
        }
        if (!isStr && def) {
            qint64 value = 0;
            if (!evalInt(def->value, def->raw, value)) return ExecState::Error;
            m_waitDefault = value;
        }
        // C# SpInputsArgument.Mouse / InputRequest.MouseInput：第 2 实参是
        // **鼠标输入开关**（默认 false，给了才置位）。开启后点击按钮除了提交
        // 按钮值，还会把按键号写进 RESULT:1（1=左 2=右 3=中）—— FL3.8
        // TRAIN/USERCOM_INPUT.ERB:8 `INPUTS , 1` 之后 `MOUSE_BTN = RESULT:1`
        // 就是靠它区分左右键。以前只解析不生效，RESULT:1 永远是 0。
        m_waitMouseInput = false;
        if (mouse) {
            qint64 v = 0;
            if (!isStr) {
                if (!evalInt(mouse->value, mouse->raw, v)) return ExecState::Error;
            } else if (mouse->value) {
                v = getEvaluator().evaluate(*mouse->value, m_storage, baseData(),
                                            m_currentScopeId).toLongLong();
            } else if (mouse->isString) {
                v = mouse->raw.toLongLong();
            }
            m_waitMouseInput = (v != 0);
        }
        if (isStr && def) {
            // INPUTS 族使用装载期表达式，未归约为 AST 的裸文本按字面量处理。
            m_waitDefault = def->value
                ? stringText(getEvaluator().evaluate(*def->value, m_storage, baseData(), m_currentScopeId))
                : def->raw;
        }
        advance();                       // 指令已消费
        // Skia treats CanSkip as a presence flag, even for literal 0.
        // This is a direct result write and leaves MesSkip active.
        if (canSkip && def && m_engine && m_engine->mesSkip()) {
            const int resultIndex = m_waitMouseInput ? 1 : 0;
            if (isStr) {
                m_storage->setGlobalStr1D(QStringLiteral("RESULTS"), resultIndex,
                                          m_waitDefault.toString(), eravar::kGlobalScope);
            } else {
                m_storage->setResult(resultIndex, m_waitDefault.toLongLong());
            }
            return ExecState::Continue;
        }
        // 需要输入值的等待（NeedValue）会把 SKIPLOG 跳过状态清掉
        // （C# MesSkip 循环：`if (inputReq.NeedValue) break;` 后 MesSkip = false）
        if (m_engine) m_engine->setMesSkip(false);
        return ExecState::WaitInput;     // 挂起等待用户操作
    }
    // ---- INPUTANY（EE v22）----
    //   同时接受整数与字符串的 INPUT（C# INPUTANY_Instruction -> InputType.AnyValue）：
    //   整数输入写 RESULT，字符串输入写 RESULTS（另一者**保持原值**，C# 语义）。
    //   无缺省值（与 INPUT 一样必须等玩家输入；空回车由输入层忽略）。
    //   画面上 PRINTBUTTON 生成的整数/字符串按钮都可以点。
    case RunnerInstruction::ReadAnyValue: {
        m_waitDefault = QVariant();
        m_waitMouseInput = false;
        if (m_engine) m_engine->setMesSkip(false);
        advance();
        return ExecState::WaitInput;
    }
    // BINPUT(S) waits for values on eligible buttons. With no eligible button,
    // it returns the supplied default immediately or reports a script error.
    case RunnerInstruction::ReadButton: {
        const bool isStr = line.instructionToken.has(InstructionSuffix::String);
        const auto args = inputArgs(line);
        const auto hasArg = [&args](qsizetype index) {
            return index < args.size() && !args.at(index).omitted;
        };
        QVariant defaultValue;
        if (hasArg(0)) {
            const auto& operand = args.at(0);
            if (isStr) {
                defaultValue = operand.value
                    ? stringText(evaluateLoadedOperand(getEvaluator(), operand, m_storage,
                                                       baseData(), m_currentScopeId))
                    : operand.raw;
                if (m_state->getExecState() == ExecState::Error) return ExecState::Error;
            } else {
                qint64 value = 0;
                if (!evalInt(operand.value, operand.raw, value)) return ExecState::Error;
                defaultValue = value;
            }
        }
        qint64 mouse = 0;
        if (hasArg(1)) {
            const auto& operand = args.at(1);
            if (!evalInt(operand.value, operand.raw, mouse)) return ExecState::Error;
        }
        // As with INPUT(S), the third argument enables skip by its presence.
        const bool skipping = hasArg(2) && defaultValue.isValid() && m_engine && m_engine->mesSkip();
        // The provider commits the pending print line before testing availability.
        const bool anyButton = m_buttonAvailable && m_buttonAvailable(!isStr);
        if (!skipping && anyButton) {
            m_waitDefault = defaultValue;
            m_waitMouseInput = mouse != 0;
            if (m_engine) m_engine->setMesSkip(false);
            advance();
            return ExecState::WaitInput;
        }
        if (!defaultValue.isValid()) {
            m_state->setErrorState();
            reportError(QStringLiteral("%1 has no selectable buttons and no default value").arg(name));
            return ExecState::Error;
        }
        const int resultIndex = skipping && mouse != 0 ? 1 : 0;
        if (isStr) {
            m_storage->setGlobalStr1D(QStringLiteral("RESULTS"), resultIndex,
                                      defaultValue.toString(), eravar::kGlobalScope);
        } else {
            m_storage->setResult(resultIndex, defaultValue.toLongLong());
        }
        advance();
        return ExecState::Continue;
    }
    // ---- 实时 / 限时输入（对齐 C# INPUTMOUSEKEY / TONEINPUT）----
    case RunnerInstruction::ReadMouseKey: {
        qint64 timeout = 0;
        if (!line.arguments.isEmpty()) evalInt(line.arguments.first().value, line.arguments.first().raw, timeout);
        advance();
        // 需要输入值 -> 清掉 SKIPLOG 跳过状态（C# NeedValue）
        if (m_engine) m_engine->setMesSkip(false);
        if (m_machine) {
            m_machine->waitMouseKey(static_cast<int>(timeout));
            return m_state->getExecState();
        }
        return ExecState::WaitInput;
    }
    case RunnerInstruction::ReadTimedValue: {
        const auto args = inputArgs(line);
        const auto hasArg = [&](qsizetype index) {
            return index < args.size() && !args.at(index).omitted;
        };
        const auto readInt = [&](qsizetype index, qint64& value) {
            return !hasArg(index) || evalInt(args.at(index).value, args.at(index).raw, value);
        };
        const auto readString = [&](qsizetype index) {
            return stringText(evaluateLoadedOperand(getEvaluator(), args.at(index), m_storage,
                                                    baseData(), m_currentScopeId));
        };
        const auto token = line.instructionToken;
        const bool isString = token.has(InstructionSuffix::String);
        const bool oneInput = token.has(InstructionSuffix::OneInput);
        qint64 timeout = 0;
        qint64 mouse = 0;
        qint64 defaultInt = 0;
        // Field 5 is a mouse flag (only 1 enables it). Field 4 may be omitted
        // independently of the legacy display-time field before it.
        if (!readInt(4, mouse) || !readInt(0, timeout)
            || (!isString && !readInt(1, defaultInt))) return ExecState::Error;
        const QString defaultString = isString && hasArg(1) ? readString(1) : QString();
        const QString timeupMessage = hasArg(3) ? readString(3) : getEvaluator().timeupLabel();
        timeout = qMax<qint64>(0, timeout);
        m_waitMouseInput = mouse == 1;
        m_waitDefault = isString ? QVariant(defaultString) : QVariant(defaultInt);
        qCDebug(eraTrace) << "[tinput]" << name << "超时" << timeout << "ms 行"
                          << line.position.toString();
        advance();
        if (m_engine) m_engine->setMesSkip(false);
        if (!m_machine) return ExecState::WaitInput;
        if (isString)
            m_machine->waitTimedStringInput(static_cast<int>(timeout), defaultString, oneInput, timeupMessage);
        else
            m_machine->waitTimedInput(static_cast<int>(timeout), defaultInt, oneInput, timeupMessage);
        return m_state->getExecState();
    }

    // AWAIT and TWAIT with a nonzero second field are pure delays. Only the
    // key-interruptible form of TWAIT participates in MesSkip and notifies the UI.
    case RunnerInstruction::WaitForDuration: {
        const auto args = inputArgs(line);
        qint64 timeout = 0;
        qint64 skip = 0;
        if ((!args.isEmpty() && !evalInt(args.at(0).value, args.at(0).raw, timeout))
            || (args.size() > 1 && !evalInt(args.at(1).value, args.at(1).raw, skip)))
            return ExecState::Error;
        const bool acceptsKey = line.instructionToken.mode<WaitKind>() == WaitKind::Timed && skip == 0;
        m_waitNotifiesUser = acceptsKey;
        advance();
        if (acceptsKey && m_engine && m_engine->mesSkip()) {
            qCDebug(eraTrace) << "[skiplog] TWAIT 跳过中自动放行，行" << line.position.toString();
            return ExecState::Continue;
        }
        if (!m_machine || timeout <= 0) return ExecState::Continue;
        if (acceptsKey)
            m_machine->waitTimedAnyKey(static_cast<int>(timeout));
        else
            m_machine->awaitDelay(static_cast<int>(timeout));
        return m_state->getExecState();
    }

    // ---- BEGIN：设置 BEGIN 类型并返回当前函数（对齐 C# BEGIN_Instruction）----
    // FORCE_BEGIN（EE v12）走同一条分支，只是 force=true —— 跳过 __CAN_BEGIN__
    // 状态检查（强制切换流程，C# SetBegin(keyword, true)）。
    // 非法关键字两者都报错（关键字校验先于 force 检查）。
    case RunnerInstruction::BEGIN:
    case RunnerInstruction::FORCE_BEGIN: {
        const bool force = line.instructionToken.prefix == InstructionPrefix::Force;
        const QString keyword = line.arguments.isEmpty() ? QString() : line.arguments.first().raw;
        QString error;
        const bool ok = m_machine ? m_machine->beginWithKeyword(keyword, &error, force)
                                  : m_state->setBeginKeyword(keyword, &error, QString(), force);
        if (!ok) {
            m_state->setErrorState();
            reportError(error);
            return ExecState::Error;
        }
        // 对齐 C# BEGIN_Instruction：state.SetBegin() 会清空函数列表（忘记 CALL
        // 调用方），随后 state.Return(0) 直接回到系统层 —— BEGIN **不返回调用方**。
        // 此前只 processBegin 清了 ProcessState 的列表，却仍 returnFromCall() 回到
        // 调用函数（菜单继续执行到 ONEINPUT），导致 BEGIN FIRST 不触发 @EVENTFIRST
        // 而是停在标题菜单（组29 回归）。
        if (m_table) m_table->resetPosition();
        m_state->clearFunctionList();
        return ExecState::Halt;
    }

    case RunnerInstruction::LOADDATA: {
        if (!m_engine) {
            m_state->setErrorState();
            return ExecState::Error;
        }
        m_engine->executeLogicalLine(line);
        if (m_state->getExecState() == ExecState::Error) return ExecState::Error;
        // 执行帧（循环/调用上下文/函数私有域/事件链/私有作用域）的清理**只有一份**：
        // ExecutionEngine::loadSaveSnapshot 成功时发 gameStateLoaded，本类构造函数
        // 里的槽负责清。这里再抄一遍就是第二个副本 —— 之前两处各清一次，改一处
        // 漏一处时（读档后 scope 或事件链残留）行为取决于调用路径，很难对上 C#。
        m_table->resetPosition();
        m_state->clearFunctionList();
        if (m_machine) m_machine->dataLoaded();
        return ExecState::WaitEvent;
    }

    // ---- SAVEGAME / LOADGAME：记录返回状态并切换（对齐 C# SAVELOADGAME_Instruction）----
    case RunnerInstruction::SAVEGAME:
    case RunnerInstruction::LOADGAME: {
        if (!m_state->canSave()) {
            m_state->setErrorState();
            reportError(QStringLiteral("@%1 中不能执行 SAVEGAME/LOADGAME 命令")
                                   .arg(m_table->currentFrame().callLabel));
            return ExecState::Error;
        }
        advance();
        if (m_machine) {
            m_machine->requestSaveLoad(line.runnerInstruction == RunnerInstruction::SAVEGAME);
            // 对齐 C# SaveLoadData：进程状态切换后由**系统层**接管（存/读档画面）。
            // 脚本不能继续跑当前函数的剩余部分 —— 否则（eraTW 标题「[1] 存檔再開」）
            // 标题循环回到 INPUT 再挂起一次，用户再次输入时又执行 LOADGAME，
            // 而状态已切到 LoadGame_Begin（无 __CAN_SAVE__）→ 误报
            // 「@SYSTEM_TITLE 中不能执行 SAVEGAME/LOADGAME 命令」。
            // WaitEvent：让 pump 交还系统层（区别于 Halt 的「脚本终结」）。
            return ExecState::WaitEvent;
        }
        return ExecState::WaitInput;
    }

    // ---- STRDATA 系（C# STRDATA_Instruction：PRINTDATA 的不显示版）----
    // 段结构与 PRINTDATA 完全相同，区别：**不显示**，把被选中段的文本写进
    // `STRDATA <字符串变量>` 的变量里。之前没有这个分支，整段被逐行当普通
    // 指令执行，于是 `DATA`/`ENDDATA` 报 [未完成]（02_PRINT 的回归）。
    case RunnerInstruction::StrData: {
        const int next = sd->exit(pc).target;
        if (sd && !line.printDataGroups().isEmpty() && !line.arguments.isEmpty() && m_engine) {
            const int count = line.printDataGroups().size();
            const int choice = static_cast<int>(getEvaluator().random().nextInt(count));
            const QList<int>& grp = line.printDataGroups().at(choice);
            QString value;
            for (int k = 0; k < grp.size(); ++k) {
                if (k > 0) value += QLatin1Char('\n');
                value += m_engine->printDataFormText(fragmentInstructionAt(*sd, script, grp.at(k)));
            }
            m_engine->assignPrintDataString(line.arguments.first(), value, m_currentScopeId);
        }
        m_table->setPosition(script, next, false);
        return ExecState::Continue;
    }

    // ---- PRINTDATA 系（C# PRINT_DATA_Instruction）----
    case RunnerInstruction::PrintData: {
        const int next = sd->exit(pc).target;
        if (sd && !line.printDataGroups().isEmpty()) {
            const int count = line.printDataGroups().size();
            const int choice = static_cast<int>(getEvaluator().random().nextInt(count));
            // 后缀（C# PRINT_DATA_Instruction 的构造：PRINTDATA(|K)(|D)(|L)(|W)）。
            const auto token = line.instructionToken;
            using Suffix = InstructionSuffix;
            // 可选整型变量实参（如 `PRINTDATAW LOCAL:0`）：写入被选中的段下标
            if (!line.arguments.isEmpty() && m_engine) {
                m_engine->assignPrintDataIndex(line.arguments.first(), choice, m_currentScopeId);
            }
            const QList<int>& grp = line.printDataGroups().at(choice);
            for (int k = 0; k < grp.size(); ++k) {
                if (m_engine) m_engine->printDataFormLine(fragmentInstructionAt(*sd, script, grp.at(k)), token.has(Suffix::DefaultColor), token.has(Suffix::Kana));
                if (k + 1 < grp.size() && m_engine) m_engine->printDataNewline();
            }
            if (token.has(Suffix::Newline) && m_engine) m_engine->printDataNewline();
            if (token.has(Suffix::WaitInput) && m_engine) m_engine->requestPrintDataWaitKey();
        }
        m_table->setPosition(script, next, false);   // 跳过整段（endLine 可能是 lines.size()）
        // PRINTDATAW：打印后等任意键（C# PRINT_DATA_Instruction 的 W 后缀 ->
        // Console.ReadAnyKey）；此前 requestAnyKey 无人接线，等待被忽略。
        // SKIPLOG 跳过中：ReadAnyKey 可跳过 -> 不等待（保持跳过状态）。
        if (m_engine && m_engine->consumePrintWaitKey()) {
            m_printWait = true;
            if (m_engine->mesSkip()) {
                return ExecState::Continue;
            }
            if (m_machine) {
                m_machine->waitAnyKey();
                return m_state->getExecState();
            }
            return ExecState::WaitInput;
        }
        return ExecState::Continue;
    }

    // ---- CALLTRAIN / STOPCALLTRAIN / DOTRAIN ----
    case RunnerInstruction::CALLTRAIN: {
        if (!m_machine) break;

        qint64 count = 0;
        evalInt(line.arguments.isEmpty() ? QSharedPointer<execution::Expr>()
                                         : line.arguments.first().value,
                line.arguments.isEmpty() ? QString() : line.arguments.first().raw, count);
        m_machine->setCommands(count);
        advance();
        return ExecState::Continue;
    }
    case RunnerInstruction::STOPCALLTRAIN: {
        if (!m_machine) break;

        if (m_machine->isContinuousTrain()) {
            m_machine->clearCommands();
        }
        advance();
        return ExecState::Continue;
    }
    case RunnerInstruction::DOTRAIN: {
        if (!m_machine) break;

        // 位置守卫（对齐 C# DOTRAIN_Instruction）：仅 @EVENTTRAIN / @SHOW_STATUS /
        // @SHOW_USERCOM / @USERCOM / @EVENTCOMEND 上下文合法，其余位置报错。
        // 文档 Command.html：「只能在 @EVENTTRAIN、@SHOW_STATUS、@SHOW_USERCOM、
        // @USERCOM、@EVENTCOMEND 及从这些函数中调用的函数内使用」。
        const SystemStateCode sst = m_state->getSystemState();
        const bool inTrainFlow = sst == SystemStateCode::Train_CallEventTrain
                                 || sst == SystemStateCode::Train_CallShowStatus
                                 || sst == SystemStateCode::Train_CallShowUserCom
                                 || sst == SystemStateCode::Train_CallEventComEnd;
        if (!inTrainFlow) {
            m_state->setErrorState();
            reportError(QStringLiteral("DOTRAIN 命令不能在此位置执行"));
            return ExecState::Error;
        }
        qint64 train = 0;
        evalInt(line.arguments.isEmpty() ? QSharedPointer<execution::Expr>()
                                         : line.arguments.first().value,
                line.arguments.isEmpty() ? QString() : line.arguments.first().raw, train);
        if (train < 0 || train >= m_machine->trainCount()) {
            m_state->setErrorState();
            reportError(QStringLiteral("DOTRAIN 的值超出 TRAINNAME 范围"));
            return ExecState::Error;
        }
        // CALLTRAIN 处理途中执行 DOTRAIN -> CALLTRAIN 剩余部分作废（文档/C# 明确）
        m_machine->abortCallTrain();
        m_machine->setDoTrainSelectCom(train);
        m_state->setSystemState(SystemStateCode::Train_DoTrain);
        // C# doFlowControlFunction returns false here: discard the current
        // script chain and hand control to the Train_DoTrain system handler.
        unwindCallContexts();
        m_loops.clear();
        m_eventChain = {};
        m_table->resetPosition();
        m_state->clearFunctionList();
        return ExecState::Halt;
    }

    case RunnerInstruction::Other:
        break;
    }

    // ---- 其它指令：交给 ExecutionEngine 执行（赋值 / PRINT / …）----
    if (m_engine) {
        m_engine->setCurrentScript(script);
        m_engine->setExecutionPosition(pc);
        // C# throws CodeEE for VARSIZE without a variable token and for an
        // out-of-range FORCEKANA mode. Stop the script on either error.
        const quint64 errorEpochBefore = m_errorEpoch;
        const auto* ir = line.assignOperator == u"=" ? sd : nullptr;
        const bool accepted = m_engine->executeInstruction(line, m_currentScopeId, ir, pc);
        if (!accepted && line.functionName == QLatin1String("ENCODETOUNI"))
            return ExecState::Error; // executeInstruction already emitted the diagnostic.
        if (!accepted && (line.functionName == QLatin1String("VARSIZE")
                          || line.functionName == QLatin1String("FORCEKANA"))) {
            m_state->setErrorState();
            if (m_errorEpoch == errorEpochBefore)
                reportError(QStringLiteral("指令执行失败：%1").arg(line.functionName));
            return ExecState::Error;
        }
        // PRINTW / PRINTFORMW / PRINTFORMLW…（W 后缀）：打印后等任意键。
        // C# PRINT_WAITINPUT -> Console.ReadAnyKey（阻塞）—— 此前 requestAnyKey
        // 信号无人接线，等待被完全忽略（eraTW 教学的段落不会停顿）。
        // SKIPLOG 跳过中：可跳过 -> 不等待（保持跳过状态）。
        if (m_engine->consumePrintWaitKey()) {
            m_printWait = true;
            advance();
            if (m_engine->mesSkip()) {
                return ExecState::Continue;
            }
            if (m_machine) {
                m_machine->waitAnyKey();
                return m_state->getExecState();
            }
            return ExecState::WaitInput;
        }
    }
    advance();
    return ExecState::Continue;
}

// ---------------------------------------------------------------------------
// CALLEVENT 事件链（对齐 C# CalledFunction.CallEventFunction + Process.Return）
//
// 事件函数 = 带 #PRI/#SINGLE/#LATER/#ONLY 标记（或事件名表登记）的 @函数，
// 同名可有多份。CALLEVENT <名> 依次调用：#PRI 组 -> 普通组 -> #LATER 组；
// 全部返回后回到 CALLEVENT 的下一行（续点）。
// ---------------------------------------------------------------------------
bool ScriptRunner::startEventCallChain(const QString& label)
{
    if (label.isEmpty() || !m_table) return false;
    const QList<LabelRef> refs = m_table->labels(label);
    QList<LabelRef> events;
    bool anyNonEvent = false;
    for (const LabelRef& r : refs) {
        if (r.isEvent) events.append(r);
        else anyNonEvent = true;
    }
    if (events.isEmpty()) {
        if (anyNonEvent) {
            // C#：对普通函数做 EVENT 调用是错误（CompatiCallEvent 兼容项）
            m_state->setErrorState();
            reportError(QStringLiteral("对非事件函数 @%1 执行了 EVENT 调用").arg(label));
        }
        return false;
    }
    EventChainCall chain;
    chain.active = true;
    chain.label = label;
    chain.groups = QList<QList<LabelRef>>(3);
    for (const LabelRef& r : events) {
        if (r.isPri) chain.groups[0].append(r);
        else if (r.isLater) chain.groups[2].append(r);
        else chain.groups[1].append(r);
    }
    chain.group = 0;
    chain.counter = -1;
    chain.returnScript = m_table->currentScript();
    chain.returnLine = m_table->currentLine() + 1;
    chain.depth = m_table->depth();
    m_eventChain = chain;
    return advanceEventChain();
}

bool ScriptRunner::advanceEventChain()
{
    if (!m_eventChain.active || !m_table) return false;
    if (m_eventChain.counter >= 0) {
        // 前一个事件函数已返回：按 C# Process.Return 的分组规则推进
        const LabelRef done = m_eventChain.groups.at(m_eventChain.group).at(m_eventChain.counter);
        if (done.isOnly) {
            m_eventChain.active = false;
            return false;
        }
        if (done.isSingle && m_storage->getResult(0) == 1) {
            // #SINGLE 且 RETURN 1：跳过剩余（C# ShiftNext 跳到下一组）
            m_eventChain.group++;
            m_eventChain.counter = -1;
        } else {
            m_eventChain.counter++;
        }
    } else {
        m_eventChain.counter = 0;   // 首次：组内第一个
    }
    // 组耗尽则推进组；全部耗尽 -> 链结束
    while (true) {
        if (m_eventChain.group >= m_eventChain.groups.size()) {
            m_eventChain.active = false;
            return false;
        }
        if (m_eventChain.counter < m_eventChain.groups.at(m_eventChain.group).size()) break;
        m_eventChain.group++;
        m_eventChain.counter = 0;
    }
    const LabelRef ref = m_eventChain.groups.at(m_eventChain.group).at(m_eventChain.counter);
    qCDebug(eraTrace) << "[exec] CALLEVENT @" << m_eventChain.label
                      << "组" << m_eventChain.group << "条目" << m_eventChain.counter
                      << ref.script << ref.line;
    const execution::Instruction* entry = m_table->instructionAt(ref.script, ref.line);
    if (!entry) {
        m_eventChain.active = false;
        return false;
    }
    const QString& scopeKey = entry->scopeKey;
    enterCall(m_eventChain.label, scopeKey, entry->scopeId,
              m_table->userFunction(m_eventChain.label));
    m_table->applyPrivateVariableDefaults(scopeKey);
    // 每个事件函数的返回地址都是续点：返回后 maybeContinueEventChain 在续点接手
    if (!m_table->callLabelAt(ref.script, ref.line,
                              m_eventChain.returnScript, m_eventChain.returnLine)) {
        m_eventChain.active = false;
        restoreLastCallContext();
        return false;
    }
    return true;
}

bool ScriptRunner::maybeContinueEventChain()
{
    if (!m_eventChain.active || !m_table) return false;
    if (m_table->depth() != m_eventChain.depth) return false;
    if (m_table->currentScript() != m_eventChain.returnScript) return false;
    if (m_table->currentLine() != m_eventChain.returnLine) return false;
    return advanceEventChain();
}

// ---------------------------------------------------------------------------
// 调用族的统一实现（CALL / TRYCALL / CALLFORM / TRYCALLFORM）
//
// 对齐 C# CALL_Instruction.DoInstruction：
//   * isForm：标签名由格式化串求值（`CUSTOM_%ARGS%_MENU` -> `CUSTOM_ABL_MENU`）
//   * isTry ：找不到函数时静默跳过（不回退、不报错）
// 其余（实参求值、引用形参、固定下标数组展开、私有变量初值）与旧 CALL 一致。
// ---------------------------------------------------------------------------
ExecState ScriptRunner::doCallLine(const execution::Instruction& line, bool isForm, bool isTry,
                                   bool isJump, int returnLine)
{
    QString label = line.arguments.isEmpty() ? QString() : line.arguments.first().raw;
    if (isForm && !line.arguments.isEmpty() && line.arguments.first().value)
        label = stringText(getEvaluator().evaluate(*line.arguments.first().value, m_storage, baseData(), m_currentScopeId));
    else if (isForm) throw std::runtime_error("FORM label has no load-time AST");
    // [qdbug]（保留的调试桩）：CALL 增加脚本名与源码位置。currentLine() 是
    // 0 基内部行号（比 ERB 源码行号小 1），line.position 才是源码位置；
    // 两者并列便于对照 eraTW 原始代码。
    // 注意用 eraTrace 而不是 qDebug()：这条是**每条 CALL** 都走的（eraTW 一帧
    // 几万次），无条件 qDebug 会把 GUI 日志刷成 70%（每次还要走 Qt Creator 的
    // QML/调试连接），既看不见重点也拖慢执行。要看时用
    //   QT_LOGGING_RULES="era.trace.debug=true"
    // 或运行期 D-Bus：setLoggingRules("era.trace.debug=true")。
    qCDebug(eraTrace) << "[exec] CALL" << (isForm ? "(form)" : "") << label
             << (isTry ? "(try)" : "") << "line" << m_table->currentLine()
             << "src" << line.position.toString()
             << "script" << m_table->currentScript();

    // TRY 系：目标不存在就静默跳过（对齐 C# isTry）。
    // 存在性按全局 @函数索引判断；没有 #FUNCTION 的普通 @label 也可 CALL。
    // TRYC 系失败的落地：有配对的 CATCH 就从「CATCH 的下一行」开始跑异常体，
    // 没有 CATCH 的话就是普通的 TRY（静默跳过）。
    // 对齐 C# ProcessState 的语义：主循环先 ShiftNextLine 再执行，所以
    // JumpTo(CATCH) 真正的落点是 CATCH 的下一行。
    const auto tryFail = [&]() -> ExecState {
        const QString sc = m_table->currentScript();
        const auto* sd = m_table->currentIr();
        const int pc = m_table->currentLine();
        const int handler = sd ? sd->exit(pc).missingTarget : -1;
        const execution::Instruction* current = sd ? sd->instructionAt(pc) : nullptr;
        const QString source = current
            ? current->position.toString()
            : QStringLiteral("%1:%2").arg(sc).arg(m_table->currentLine() + 1);
        const QString key = sc.toUpper() + QLatin1Char('\x1f') + label.toUpper();
        reportTryFailureOnce(key, label, source, handler >= 0);
        if (handler >= 0) {
            m_table->setPosition(sc, handler, false);
        } else {
            m_table->advance();
        }
        return ExecState::Continue;
    };
    if (label.isEmpty()) {
        // 空目标名也要按 **TRY 语义**处理：C# CALL_Instruction.DoInstruction 走的是
        //   `call = CalledFunction.CallFunction(…, labelName, …); if (call == null)
        //    { if (!isTry) throw …; return; }`
        // —— 空名字在 LabelDictionary 里同样查不到标签，`isTry` 就**静默跳过**。
        // 此前这里不分 TRY/CALL 一律报「CALL label not found: (空)」并停机，
        // 于是 FL3.8 开局时 `TRYCALLFORM %KOJO:I%`（KOJO:I 未填）直接中断整个
        // 系统初始化（_FUNCTION_KOJO_DAILY.ERB:149，KOJO 是 ENUMFUNCBEGINSWITH
        // + ARRAYCOPY 填出来的名单，尾部空位是正常现象）。
        if (isTry) return tryFail();
        m_state->setErrorState();
        reportError(QStringLiteral("CALL label not found: (空)"));
        return ExecState::Error;
    }
    // TRY 系探针：hasCallableLabel（O(1) 全局 @标签索引，与下方 callLabel 的
    // 判定完全同源）。此前的 hasLabel 是「@/$ 通吃 + 按名字缓存」—— 动态
    // FORM 名（TRYCALLFORM 逐个试）每次都缓存 miss，退回 for(m_scripts) 全量
    // 扫描：eraTW 的 @SETLIST_EXIST 一轮 2435 次失败探针实测 830ms。
    // 行为差异：只命中 $ 标签的名字，旧路径走到 callLabel 才失败（还在
    // m_privateScopeCache 里留下每个失败名字的空作用域条目），现在直接
    // 静默跳过 —— 净结果相同（TRY 的 CATCH/跳过语义不变）。
    const bool bound = !isForm && line.staticCallBound && m_table->isBoundOrLater();
    const UserFunctionDecl* info = bound ? line.staticCallee() : m_table->userFunction(label);
    if (isTry && (bound ? !info : !m_table->hasCallableLabel(label))) return tryFail();
    const qsizetype supplied = qMax(qsizetype(0), line.arguments.size() - 1);
    const qsizetype consumed = info ? info->consumedActualCount(supplied) : supplied;
    if (consumed < supplied) {
        const auto* source = line.position.filename == QLatin1String("<runtime>") ? m_activeLine : &line;
        reportUserCallSurplus(userCallSurplusMessage(*info, supplied), source);
    }
    QList<execution::Argument> evaluated;
    // 与 evaluated 对齐的 transport 值（下标 0 = 调用目标名，恒无效）。
    QList<QVariant> evaluatedValues;
    QHash<QString, QString> references;
    evaluated.reserve(consumed + 1);
    evaluatedValues.reserve(consumed + 1);
    evaluated.append(line.arguments.value(0));
    evaluatedValues.append(QVariant());
    for (qsizetype i = 1; i <= consumed; ++i) {
        const execution::Argument source = line.arguments.at(i);
        const UserParamDecl* param = info && i - 1 < info->params.size()
                                         ? &info->params.at(i - 1) : nullptr;
        // 省略实参位（`CALL F(a,,b)`）：不取值，只占位；形参取声明缺省值或零值。
        // 位置必须保留 —— 丢弃会让后面的实参整体左移（与 C# 的 null 实参一致）。
        if (source.omitted) {
            execution::Argument slot;
            slot.omitted = true;
            evaluated.append(slot);
            evaluatedValues.append(QVariant());
            continue;
        }
        if (param && param->isReference) {
            const auto failArgument = [&](UserArgumentIssue issue) {
                m_state->setErrorState();
                reportError(userArgumentMessage(*info, i, issue), nullptr, DiagCode::kArgCheck);
                return ExecState::Error;
            };
            QString actualName;
            if (param->isReferenceByName) {
                if (!source.value
                    || !getEvaluator().evaluateStr(*source.value, m_storage, actualName, m_currentScopeId))
                    return failArgument(UserArgumentIssue::ReferenceByName);
            } else {
                if (!source.value || source.value->kind() != NodeKind::Variable)
                    return failArgument(UserArgumentIssue::ReferenceArray);
                const auto& actual = static_cast<const execution::Variable&>(*source.value);
                // C# CalledFunction.ConvertArg -> ReferenceToken.MatchType rejects
                // CONST before the callee frame is initialized or the reference bound.
                if (actual.readOnly) return failArgument(UserArgumentIssue::ReferenceArray);
                actualName = actual.name();
            }
            if (!actualName.trimmed().isEmpty()) {
                references.insert(param->name.toUpper(),
                                  m_storage->resolvedStorageName(actualName.trimmed(), m_currentScopeId));
            }
            evaluated.append(source);
            evaluatedValues.append(QVariant());
            continue;
        }
        // C# Process.ScriptProc.cs:38-43 calls ArgumentParser.SetArgumentTo
        // before execution; Function/ArgumentParser.cs:14-58 builds the typed
        // expression argument, and Process.ScriptProc.cs:746-749 evaluates a
        // selected FORM before consuming it.  The old source.isString fast path
        // copied raw spelling instead, so CC_PRINT's @"..." argument lost its
        // DT_CELL_GETS interpolation at the function boundary.
        // Only an operand without an AST is already raw text; all parsed operands must
        // take the evaluator path, including quoted literals and StrForm values.
        const QVariant value = source.value
            ? getEvaluator().evaluate(*source.value, m_storage, baseData(), m_currentScopeId)
            : source.isString ? QVariant(source.raw)
                              : evaluateLoadedOperand(getEvaluator(), source, m_storage, baseData(), m_currentScopeId);
        if (param && param->typeKnown && param->type == OperandType::Int
            && source.value && source.value->valueType() == OperandType::Str) {
            m_state->setErrorState();
            reportError(userArgumentMessage(*info, i, UserArgumentIssue::StringToInteger), nullptr, DiagCode::kArgCheck);
            return ExecState::Error;
        }
        execution::Argument arg(stringText(value));
        arg.isString = isStringValue(value);
        evaluated.append(arg);
        evaluatedValues.append(value);
    }
    // Emuera 允许 CALL F(array) 对应 F(array:0, array:1, ...)。
    // 在绑定前按固定下标形参展开，避免数组被错误求值为单个标量。
    if (supplied == 1 && evaluated.size() == 2 && info && !info->params.isEmpty()) {
        const auto actual = line.arguments.value(1).value;
        QString actualName = actual && actual->kind() == NodeKind::Variable
            ? static_cast<const execution::Variable&>(*actual).name() : QString();
        bool expandable = !actualName.isEmpty();
        for (const UserParamDecl& p : info->params)
            expandable = expandable && p.fixedIndex >= 0 && p.varName.compare(actualName, Qt::CaseInsensitive) == 0;
        if (expandable) {
            QList<execution::Argument> expanded;
            // storageName 已是**解析后的存储键**（上一行 resolvedStorageName）：
            // 键语义入口，不再按名解析一次（否则键会被当前帧私有名表改道）。
            const QString storageName = m_storage->resolvedStorageName(actualName, m_currentScopeId);
            expanded.append(evaluated.first());
            for (const UserParamDecl& p : info->params) {
                execution::Argument item;
                item.isString = p.type == OperandType::Str;
                item.raw = item.isString
                    ? m_storage->getGlobalStr1DRaw(storageName, p.fixedIndex)
                    : QString::number(m_storage->getGlobalInt1DRaw(storageName, p.fixedIndex));
                expanded.append(item);
            }
            evaluated = expanded;
            evaluatedValues = QList<QVariant>(expanded.size());
        }
    }
    const QString scopeKey = info ? info->scopeKey : QString();
    const eravar::ScopeId scope = info ? info->scopeId : eravar::kGlobalScope;
    const int variadicCount = info && info->variadicIndex >= 0
        ? qMax(0, evaluated.size() - 1 - info->variadicIndex) : 0;
    if (m_testBindBeforeEnter && (!info || info->maxArgFloatIndex < 0)) {
        // 测试专用（默认关）：私有初值 + 实参绑定都在**进入被调帧之前**完成。
        // applyPrivateDefault 与绑定都吃显式段身份，不读「谁是当前帧」；若这条
        // 路径红，说明某处又退回了隐式作用域。
        m_table->applyPrivateVariableDefaults(scopeKey);
        bindArguments(info, scope, evaluated, references, &evaluatedValues);
        enterCall(label, scopeKey, scope, info, variadicCount);
    } else {
        enterCall(label, scopeKey, scope, info, variadicCount);
        // 顺序对齐 C#：先初始化函数私有变量的初值（#DIM X = 7），再写实参
        m_table->applyPrivateVariableDefaults(scopeKey);
        bindArguments(info, scope, evaluated, references, &evaluatedValues);
    }
    bool entered = false;
    if (bound) {
        if (info) {
            m_table->transferToCallable(label, info->script, info->labelLine, isJump, returnLine);
            entered = true;
        }
    } else if (isJump) {
        entered = m_table->jumpLabel(label);            // JUMP 系：继承当前帧返回地址
    } else if (returnLine >= 0) {
        entered = m_table->callLabelWithReturn(label, returnLine);   // TRY*LIST：ENDFUNC 之后
    } else {
        entered = m_table->callLabel(label);
    }
    if (!entered) {
        restoreLastCallContext();
        if (returnLine >= 0) {
            // TRY*LIST 候选（前面已确认 hasLabel，正常不会走到）：
            // 不能走 tryFail 的 advance() —— 那会顺序落入 FUNC 条目；回到 ENDFUNC 之后
            m_table->setPosition(m_table->currentScript(), returnLine, false);
            return ExecState::Continue;
        }
        if (isTry) {
            return tryFail();
        }
        m_state->setErrorState();
        reportError(QStringLiteral("CALL label not found: %1").arg(label));
        return ExecState::Error;
    }
    return ExecState::Continue;
}

// ---------------------------------------------------------------------------
// TRYCALLLIST / TRYJUMPLIST / TRYGOTOLIST（GOTOLIST 为宽松别名）
//
// 对齐 C# doFlowControlFunction（Process.ScriptProc.cs:782）：
//   * 体内只有 `FUNC <名称式>(<实参>)` 单行条目（装载期已配好 funcEntries）；
//   * 逐个求值名称，第一个存在的目标即被采用：
//       - TRYCALLLIST -> CALL（带实参，返回地址 = ENDFUNC 之后）
//       - TRYJUMPLIST -> JUMP（带实参，不产生新的返回地址）
//       - TRYGOTOLIST -> GOTO $标签（无实参，只在本函数体内找）
//   * 全部失败 -> 跳到配对 ENDFUNC 之后（C# state.JumpTo(func.JumpTo)）。
// ---------------------------------------------------------------------------
ExecState ScriptRunner::doTryListLine(const execution::Instruction& line, const execution::SsaIr& ir) {
    const auto key = line.instructionToken.keyword;
    const bool isGotoList = key == InstructionKeyword::Goto;
    const bool isJumpList = key == InstructionKeyword::Jump;

    const QString script = m_table->currentScript();
    const auto& exit = ir.exit(m_table->currentLine());
    const int afterEnd = exit.target;

    for (const auto& arm : ir.arms(exit)) {
        const auto* entry = &fragmentInstructionAt(ir, script, arm.source);
        if (entry->arguments.isEmpty()) continue;
        QString target = entry->arguments.first().raw;
        if (!entry->arguments.first().value)
            throw std::runtime_error("FORM list entry has no load-time AST");
        else
            target = stringText(getEvaluator().evaluate(*entry->arguments.first().value, m_storage, baseData(), m_currentScopeId));
        target = target.trimmed();
        if (target.startsWith(QLatin1Char('@')) || target.startsWith(QLatin1Char('$')))
            target.remove(0, 1);
        if (target.isEmpty()) continue;

        if (isGotoList) {
            const int labelPos = findGotoLabelInFunction(target);
            if (labelPos < 0) continue;             // 候选不存在 -> 下一个
            if (!allowJump(line, labelPos)) return ExecState::Error;
            m_table->setPosition(script, labelPos, true);
            return ExecState::Continue;
        }
        // CALL/JUMP 候选：目标不存在就静默试下一个（对齐 C# callto == null -> continue）
        //（hasCallableLabel 与 doCallLine 的 callLabel 同源判定；FUNC 条目按 C#
        //  语义只能指向 @函数标签）
        if (!m_table->hasCallableLabel(target)) continue;
        auto call = *entry;
        call.arguments[0].raw = target;
        return doCallLine(call, false, /*isTry=*/true, isJumpList, afterEnd);
    }
    // 没有候选命中（或体内无 FUNC 条目）-> ENDFUNC 之后
    m_table->setPosition(script, afterEnd, false);
    return ExecState::Continue;
}

ExecState ScriptRunner::doGotoLine(const execution::Instruction& line, const execution::SsaIr* ir,
                                  bool isForm, bool isTry) {
    const QString script = m_table->currentScript();
    QString label;
    const auto& exit = ir->exit(m_table->currentLine());
    int target = exit.secondary;
    if (isForm || !m_table->isBoundOrLater() || target == LogicalLine::kUnboundGoto
        || (m_table->depth() > 0 && m_table->currentFunctionSegment() != line.segmentStart)) {
        label = line.arguments.isEmpty() ? QString() : line.arguments.first().raw;
        if (isForm) {
            if (line.arguments.isEmpty() || !line.arguments.first().value)
                throw std::runtime_error("FORM label has no load-time AST");
            label = stringText(getEvaluator().evaluate(*line.arguments.first().value,
                                                       m_storage, baseData(), m_currentScopeId));
        }
        label = position::normalizeGotoLabel(label);
        target = label.isEmpty() ? -1 : m_table->firstGotoLabelPosition(
            m_table->currentScript(), m_table->currentFunctionSegment(), label);
    }
    if (target >= 0) {
        if (!allowJump(line, target)) return ExecState::Error;
        m_table->setPosition(script, target, true);
        qCDebug(eraTrace) << "[qdbug] GOTO" << script << target << "from" << line.position.toString();
        return ExecState::Continue;
    }
    if (line.runnerInstruction != RunnerInstruction::GOTO) {
        if (exit.missingTarget >= 0) {
            m_table->setPosition(script, exit.missingTarget, false);
            return ExecState::Continue;
        }
    }
    if (isTry) {
        m_table->advance();
        return ExecState::Continue;
    }
    if (!isForm && label.isEmpty() && !line.arguments.isEmpty())
        label = position::normalizeGotoLabel(line.arguments.first().raw);
    m_state->setErrorState();
    reportError(QStringLiteral("GOTO label not found: %1").arg(label));
    return ExecState::Error;
}

// $ 标签只在本函数体内有效（对齐 C# state.CurrentCalled.CallLabel 的查找范围）。
// 一次查表：本脚本 + 本函数段（LabelRef::functionLine）+ 名字（装载期已大写折叠），
// 取全序第一条。旧实现是「从函数入口行逐行往下扫，遇到下一个 @ 停」—— 每次
// GOTO 都在运行期扫行、逐行做大小写折叠比较，与本仓「装载期定型、运行期查表」
// 的边界相反。段身份由调用方给出（有帧 = 帧的 entryLine），因此同名函数重复
// 声明时也只会命中**正在执行的那一份**。
int ScriptRunner::findGotoLabelInFunction(const QString& label) const {
    const QString script = m_table->currentScript();
    if (!m_table->script(script)) return -1;
    const int segment = m_table->currentFunctionSegment();
    return m_table->firstGotoLabelPosition(script, segment, label);
}

// ---------------------------------------------------------------------------
// 用户自定义函数
// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// 形参绑定（对齐 C# Process.callFunction / VariableLocal）
//
//   声明的形参表把「第 i 个实参」映射到局部槽：
//     ARG[:k]   -> LOCAL[k]  （整数）
//     ARGS[:k]  -> LOCALS[k] （字符串）
//     其它名字   -> 函数私有变量：本移植把它登记为「名字 -> LOCAL[i]」别名
//   （Emuera 里 ARG 就是 LOCAL 的整数数组、ARGS 是字符串数组，因此语义等价）
// ---------------------------------------------------------------------------
// ---------------------------------------------------------------------------
// SELECTCASE 的 CASE 匹配（对齐 C# CASE_ArgumentBuilder / SelectCaseExpression）
//   CASE v1, v2        -> 任一相等即命中
//   CASE IS <op> expr  -> 用 value <op> expr 判定（op ∈ == != < > <= >=）
//   CASE a TO b        -> a <= value <= b
//   CASEELSE           -> 由调用方处理（默认分支）
// 字符串 SELECTCASE 走字符串比较；数值走整数比较。
// ---------------------------------------------------------------------------

bool ScriptRunner::caseMatches(const execution::Instruction& caseLine, bool valueIsStr,
                               const QString& valueStr, qint64 valueInt)
{
    if (!caseLine.caseCacheReady) throw std::runtime_error("CASE has no load-time clauses");

    ExpressionEvaluator& ev = getEvaluator();
    const auto evalClause = [&](const execution::CaseTest& clause, bool right) -> QVariant {
        const auto& ast = right ? clause.valueB : clause.valueA;
        if (!ast) throw std::runtime_error("CASE clause has no load-time AST");
        const auto value = ev.evaluate(*ast, m_storage, baseData(), m_currentScopeId);
        if (!value.isValid()) throw std::runtime_error("Invalid CASE expression");
        return value;
    };

    const auto compare = [&](const QVariant& rhs) {
        if (valueIsStr) {
            QString scratch;
            return erastring::compare(valueStr, stringTextView(rhs, scratch));
        }
        const qint64 number = rhs.toLongLong();
        return valueInt < number ? -1 : valueInt > number ? 1 : 0;
    };
    for (const execution::CaseTest& clause : caseLine.cases) {
        switch (clause.kind) {
        case CaseClause::Kind::IsOp: {
            const int cmp = compare(evalClause(clause, false));
            switch (clause.op) {
            case TokenType::LESS_EQUAL:    if (cmp <= 0) return true; break;
            case TokenType::GREATER_EQUAL: if (cmp >= 0) return true; break;
            case TokenType::EQUALS:        if (cmp == 0) return true; break;
            case TokenType::NOT_EQUALS:    if (cmp != 0) return true; break;
            case TokenType::LESS_THAN:     if (cmp < 0) return true; break;
            case TokenType::GREATER_THAN:  if (cmp > 0) return true; break;
            default: break;
            }
            break;
        }
        case CaseClause::Kind::Range:
            if (compare(evalClause(clause, false)) >= 0
                && compare(evalClause(clause, true)) <= 0) return true;
            break;
        case CaseClause::Kind::Equal:
            if (valueIsStr) {
                // 纯字符串字面量臂：不经 AST/ QVariant，直接比较（eraTW 地图热点）
                if (clause.isSimpleStr) {
                    if (erastring::equal(valueStr, clause.strLiteral)) return true;
                } else {
                    const QVariant rhs = evalClause(clause, false);
                    QString scratch;
                    if (erastring::equal(valueStr, stringTextView(rhs, scratch))) return true;
                }
            } else if (compare(evalClause(clause, false)) == 0) {
                return true;
            }
            break;
        }
    }
    return false;
}

// ---------------------------------------------------------------------------
// INPUT 分支候选的静态分析（AST）
//
// 【已移除】此前在数值 INPUT/ONEINPUT 等待点前方小窗口里做 AST 静态分析，
// 收集前方 SELECTCASE 的 CASE 字面常量并在交付时拒绝「非分支值」。
// 该方案错误判断了分支结构（eraTW NEWGAME_CUSTOM.ERB 的 `CASE 0 TO 999`
// 是 TO 区间，字面常量收集不到 -> 合法输入 0 被引擎误杀）。
// C# 语义本就不拦输入：任何输入都写 RESULT 继续执行，落空分支由脚本
// 自己的流程兜底（SELECTCASE 落空 -> RESTART/GOTO 重画菜单再等输入）。
// 引擎只需把 RESTART / GOTO 跑对，不需要静态分析。
// ---------------------------------------------------------------------------

qint64 ScriptRunner::readIntVar(const QString& name, const QList<int>& indices) const {
    // 唯一实现：VariableStorage::readIntByName（参数/角色/ARG/LOCAL/系统/1D；
    // 维数 >= 2 且给了 >= 2 个下标时走 2D/3D）。
    return m_storage->readIntByName(name, indices, m_currentScopeId);
}

void ScriptRunner::writeIntVar(const QString& name, int index, qint64 value) {
    writeIntVar(name, QList<int>{index}, value);
}

// 按装载期分词的访问描述符读写整型变量（FOR/NEXT 计数器路径）。
// kind == Dynamic 时回退按名解析（readIntVar/writeIntVar 的旧路）。
qint64 ScriptRunner::readIntVarAccess(const execution::Variable& node, const QList<int>& indices) const
{
    // 唯一分派在 ExpressionEvaluator::readIntNode（含作用域守卫）。
    // fallback 求值器惰性创建：const 方法仅做一次构造，不改变可观察状态。
    ExpressionEvaluator* ev = m_evaluator ? m_evaluator
        : &const_cast<ScriptRunner*>(this)->getEvaluator();
    return ev->readIntNode(node, indices, m_currentScopeId);
}

void ScriptRunner::writeIntVarAccess(const execution::Variable& node, const QList<int>& indices, qint64 value)
{
    // 唯一分派在 ExpressionEvaluator::writeIntNode（含作用域守卫）。
    // writeLoopCounter 语义不变：在计数器自身的固定下标上写循环值，无越界检查。
    getEvaluator().writeIntNode(node, indices, value, m_currentScopeId);
}

void ScriptRunner::writeIntVar(const QString& name, const QList<int>& indices, qint64 value) {
    m_storage->writeIntByName(name, indices, value, m_currentScopeId);
}

bool ScriptRunner::extractVarRef(const execution::Argument& op, QString& name, QList<int>& indices) {
    if (!op.value || op.value->kind() != NodeKind::Variable)
        throw std::runtime_error("Variable reference has no load-time VariableNode");
    const auto& variable = static_cast<const execution::Variable&>(*op.value);
    name = variable.name();
    // 复用注入的求值器（getEvaluator 惰性建 fallback）—— 旧实现每次调用都
    // 构造一个临时 ExpressionEvaluator（QObject），FOR/NEXT 每循环迭代 2 次。
    indices = getEvaluator().resolveIndices(variable, m_storage, baseData(), m_currentScopeId);
    return true;
}

bool ScriptRunner::extractVarRef(const execution::Argument& op, QString& name, int& index) {
    QList<int> indices;
    const bool ok = extractVarRef(op, name, indices);
    index = indices.value(0);
    return ok;
}

void ScriptRunner::writeLoopCounter(const execution::Argument& counter, qint64 value) {
    if (!counter.value || counter.value->kind() != NodeKind::Variable) return;
    const auto& variable = static_cast<const execution::Variable&>(*counter.value);
    const QList<int> indices = getEvaluator().resolveIndices(variable, m_storage, baseData(), m_currentScopeId);
    writeIntVarAccess(variable, indices, value);
}

void ScriptRunner::bindArguments(const UserFunctionDecl* info, eravar::ScopeId bindScope,
                                 const QList<execution::Argument>& callArgs,
                                 const QHash<QString, QString>& references,
                                 const QList<QVariant>* snapshots) {
    // 元素形参按被调段写入，与 enterCall 的执行顺序无关。
    const auto bindOne = [this, &references, bindScope](const UserParamDecl* p, int position,
                                bool argIsString, const QString& strValue, qint64 intValue, const QVariant& snapshot = {}) {
        switch (p ? p->target : UserParamTarget::Unknown) {
        case UserParamTarget::Argf:
            bindArgFloat(*m_storage, *p, snapshot);
            break;
        case UserParamTarget::Arg:
            m_storage->setArgInt(p->index, intValue);
            // ARG:0 也可以写成裸 ARG（求值器已知），同时登记别名便于形参名解析
            m_storage->setLocalAlias(p->name, p->index);
            break;
        case UserParamTarget::Args:
            m_storage->setStringSlot("ARGS", {p->index}, flatString(snapshot.isValid() ? snapshot : QVariant(argIsString ? strValue : QString::number(intValue))), eravar::kGlobalScope);
            m_storage->setLocalAlias(p->name, p->index);
            break;
        case UserParamTarget::LocalVar:
            if (p && p->isReference && references.contains(p->name.toUpper())) {
                m_storage->setReference(p->varName, references.value(p->name.toUpper()));
                break;
            }
            if (p && p->fixedIndex >= 0) {
                // 固定元素始终携带完整坐标和被调段身份；存储统一解析维度。
                const QList<int> indices = p->fixedIndices.isEmpty()
                    ? QList<int>{p->fixedIndex} : p->fixedIndices;
                if (p->type == OperandType::Str) {
                    m_storage->setStringSlot(p->varName, indices,
                        flatString(snapshot.isValid() ? snapshot : QVariant(argIsString ? strValue : QString::number(intValue))),
                        bindScope);
                } else {
                    m_storage->writeIntByName(p->varName, indices, intValue, bindScope);
                }
                break;
            }
            m_storage->setParameter(p->varName.isEmpty() ? p->name : p->varName,
                p->type == OperandType::Str ? (snapshot.isValid() ? snapshot : QVariant(argIsString ? strValue : QString::number(intValue)))
                                            : QVariant(intValue));
            break;
        case UserParamTarget::Unknown:
        default:
            // 未归类（或无声明）：退化为按位置绑定到 ARG/ARGS
            if (argIsString) m_storage->setStringSlot("ARGS", {position}, flatString(snapshot.isValid() ? snapshot : QVariant(strValue)), eravar::kGlobalScope);
            else             m_storage->setArgInt(position, intValue);
            break;
        }
    };

    m_storage->clearLocalAliases();
    const int supplied = qMax(0, callArgs.size() - 1);
    for (int position = 0; position < supplied; ++position) {
        const execution::Argument& a = callArgs.at(position + 1);
        // 运输值：调用者上下文已求出的值（仅 doCallLine 的临时实参列表带）。
        const QVariant snap = (snapshots && position + 1 < snapshots->size())
                                  ? snapshots->at(position + 1) : QVariant();
        qint64 intValue = 0;
        UserParamDecl variadicParam;
        const UserParamDecl* param = nullptr;
        if (info && info->variadicIndex >= 0 && position >= info->variadicIndex) {
            variadicParam = info->params.at(info->variadicIndex);
            variadicParam.index += position - info->variadicIndex;
            param = &variadicParam;
        } else if (info && position < info->params.size()) {
            param = &info->params.at(position);
        }
        // 省略实参（`CALL F(a,,b)` 中间那位）：对齐 C# —— 声明了缺省值就取缺省值，
        // 否则取零值/空串；**不能**把空文本当表达式求值（那会落成字面量 0 或报错）。
        if (a.omitted) {
            if (param && param->hasDefault) {
                // 字符串缺省值的判据见 hasStringDefault()：空串 `""` 也算。
                const bool stringDefault = hasStringDefault(*param);
                bindOne(param, position, stringDefault, param->defaultStr, param->defaultInt);
            } else if (param) {
                const bool wantStr = param->type == OperandType::Str;
                bindOne(param, position, wantStr, QString(), 0);
            } else {
                m_storage->setArgInt(position, 0);
            }
            continue;
        }
        // REF arguments are lvalue names, not values.  In particular a string
        // array passed by REF must survive binding unchanged; evaluating its
        // bare name as an integer turns the reference into an invalid value.
        if (!param || !param->isReference) {
            if (!a.isString && (!param || param->target != UserParamTarget::Argf)) {
                // doCallLine 已在调用者上下文求值；没有 AST 的 transport 数值
                // 是值而非原始表达式，包含 long.MinValue 时不能再按字面量解析。
                bool transported = false;
                if (snap.isValid()) { intValue = snap.toLongLong(); transported = true; }
                else if (!a.value) intValue = a.raw.toLongLong(&transported);
                if (!transported) evalInt(a.value, a.raw, intValue);
            }
        }
        bindOne(param, position, a.isString, a.raw, intValue, snap);
    }
    if (!info) return;
    for (int position = supplied; position < info->params.size(); ++position) {
        const UserParamDecl& param = info->params.at(position);
        if (param.target == UserParamTarget::Argf && position == info->variadicIndex) continue;
        if (param.hasDefault) {
            const bool stringDefault = hasStringDefault(param);
            const QString& text = param.defaultStr;
            bindOne(&param, position, stringDefault, text, param.defaultInt);
            continue;
        }
        // 省略且无缺省值：按类型绑 0 / 空串（C# 在函数入口把私有形参初始化为
        // 零值；不写回的话形参名会解析到同名的**全局**变量 —— eraTW 的
        // PARAM_DEF 组测试里 A 读到了系统变量 A:0 的残值）
        switch (param.target) {
        case UserParamTarget::Argf:
            bindArgFloat(*m_storage, param, {});
            break;
        case UserParamTarget::Arg:
            m_storage->setArgInt(param.index, 0);
            m_storage->setLocalAlias(param.name, param.index);
            break;
        case UserParamTarget::Args:
            m_storage->setArgStr(param.index, QString());
            m_storage->setLocalAlias(param.name, param.index);
            break;
        case UserParamTarget::LocalVar:
            if (param.fixedIndex >= 0) {
                const QList<int> indices = param.fixedIndices.isEmpty()
                    ? QList<int>{param.fixedIndex} : param.fixedIndices;
                if (param.type == OperandType::Str)
                    m_storage->setStringSlot(param.varName, indices, flatString(QVariant(QString())), bindScope);
                else
                    m_storage->writeIntByName(param.varName, indices, 0, bindScope);
                break;
            }
            m_storage->setParameter(param.varName.isEmpty() ? param.name : param.varName,
                param.type == OperandType::Str ? QVariant(QString())
                                               : QVariant::fromValue<qint64>(0));
            break;
        case UserParamTarget::Unknown:
        default:
            m_storage->setArgInt(position, 0);
            break;
        }
    }
}

bool ScriptRunner::invokeUserFunction(const QString& name, const QList<QVariant>& args,
                                      const QList<const execution::Expr*>& argNodes, QVariant& out) {
    const UserFunctionDecl* info = m_table->userFunction(name);
    if (!info || !info->isMethod) {
        return false;   // 非用户函数（交给内置函数）
    }

    // 暂停期间的同步求值：调用方（如调试命令 `:e`）在状态机停下时要求一个表达式的值。
    // 此时 ExecState 不是 Continue，下面的驱动循环会一行都不执行而直接返回 0
    // —— 表现为「用户函数恒为 0」。临时置回 Continue，跑完函数体后恢复现场。
    const bool wasSuspended = !m_state->isRunning();
    const ExecState savedExecState = m_state->getExecState();
    // 同步求值不代表游戏恢复执行：Continue 信号会让控制台结束原来的输入等待。
    // 屏蔽临时状态信号，并在恢复状态之后解除；提前返回/异常也必须恢复。
    std::optional<QSignalBlocker> suspendedStateSignals;
    if (wasSuspended) suspendedStateSignals.emplace(m_state);
    const auto restoreExecState = qScopeGuard([this, wasSuspended, savedExecState] {
        if (wasSuspended) m_state->setExecState(savedExecState);
    });
    if (wasSuspended) m_state->setExecState(ExecState::Continue);

    // 保存当前位置 / 别名快照
    const QString savedScript = m_table->currentScript();
    const int savedPc = m_table->currentLine();
    const int savedDepth = m_table->depth();
    const int savedLoops = m_loops.size();
    const int savedContextDepth = m_callContexts.size();

    // 在切换到被调函数作用域前解析 REF 目标；否则同名私有数组会被
    // 新作用域的 privateNames 重新映射成 INSPECT 自身的槽位。
    QHash<QString, QString> refTargets;
    for (int i = 0; i < args.size() && i < info->params.size(); ++i) {
        const UserParamDecl& p = info->params.at(i);
        if (!p.isReference || p.target != UserParamTarget::LocalVar || !argNodes.value(i)) continue;
        if (p.isReferenceByName) {
            QString targetName;
            if (getEvaluator().evaluateStr(*argNodes.at(i), m_storage, targetName, m_currentScopeId)
                && !targetName.trimmed().isEmpty()) {
                refTargets.insert(p.varName.toUpper(),
                                  m_storage->resolvedStorageName(targetName.trimmed(), m_currentScopeId));
            }
            continue;
        }
        const auto* v = dynamic_cast<const execution::Variable*>(argNodes.at(i));
        if (v && v->indices().isEmpty())
            refTargets.insert(p.varName.toUpper(),
                              m_storage->resolvedStorageName(v->name(), m_currentScopeId));
    }
    // 绑定实参（按声明的形参表：ARG/ARGS/私有变量）
    const eravar::ScopeId callScope = info->scopeId;
    const int variadicCount = info->variadicIndex >= 0
        ? qMax(0, args.size() - info->variadicIndex) : 0;
    enterCall(name, info->scopeKey, callScope, info, variadicCount);
    m_table->applyPrivateVariableDefaults(info->scopeKey);
    m_storage->clearLocalAliases();
    for (auto it = refTargets.constBegin(); it != refTargets.constEnd(); ++it)
        m_storage->setReference(it.key(), it.value());
    // 形参缺省值绑定（`@F(A, OP = "NORMAL")`）：实参没给到、或写成了空位
    //（省略实参）时使用。对齐 C#：实参为 null 时取 func.Def[i]。
    const auto bindDefault = [this, callScope](const UserParamDecl& param, int position) {
        // 与 bindArguments::bindOne 同一句判据（同一份声明只有一种缺省值语义）。
        const bool stringDefault = hasStringDefault(param);
        const QString& text = param.defaultStr;
        switch (param.target) {
        case UserParamTarget::Argf:
            bindArgFloat(*m_storage, param, {});
            break;
        case UserParamTarget::Arg:
            m_storage->setArgInt(param.index, param.defaultInt);
            m_storage->setLocalAlias(param.name, param.index);
            break;
        case UserParamTarget::Args:
            m_storage->setArgStr(param.index, stringDefault ? text : QString());
            m_storage->setLocalAlias(param.name, param.index);
            break;
        case UserParamTarget::LocalVar:
            if (param.fixedIndex >= 0) {
                // 与实参绑定同形：默认值也按完整坐标写入被调段的元素。
                const QList<int> indices = param.fixedIndices.isEmpty()
                    ? QList<int>{param.fixedIndex} : param.fixedIndices;
                if (stringDefault) {
                    m_storage->setStringSlot(param.varName, indices,
                        flatString(QVariant(text)), callScope);
                } else {
                    m_storage->writeIntByName(param.varName, indices, param.defaultInt, callScope);
                }
                break;
            }
            m_storage->setParameter(param.varName.isEmpty() ? param.name : param.varName,
                stringDefault ? QVariant(text) : QVariant::fromValue<qint64>(param.defaultInt));
            break;
        case UserParamTarget::Unknown:
        default:
            m_storage->setArgInt(position, param.defaultInt);
            if (stringDefault) m_storage->setArgStr(position, text);
            break;
        }
    };
    for (int i = 0; i < args.size(); ++i) {
        const QVariant& v = args.at(i);
        const bool isStr = (isStringValue(v));
        const bool omitted = !v.isValid();   // 省略实参（evaluateFunction 记为无效 QVariant）
        UserParamDecl variadicParam;
        const UserParamDecl* param = nullptr;
        if (info->variadicIndex >= 0 && i >= info->variadicIndex) {
            variadicParam = info->params.at(info->variadicIndex);
            variadicParam.index += i - info->variadicIndex;
            param = &variadicParam;
        } else if (i < info->params.size()) {
            param = &info->params.at(i);
        }
        // 省略实参（`F(a, , c)` / `F(a,)`）：声明了缺省值就取缺省值，
        // 否则零值/空串（下面的 switch 会把 omitted 记成 0 / 空串）。
        if (omitted && param && param->hasDefault) {
            bindDefault(*param, i);
            continue;
        }
        // `#DIM REF` 引用形参：实参必须是裸变量名（对齐语句 CALL 路径的
        // references 机制）—— 把形参名别名到调用方变量的存储键，函数体内
        // 对形参的读写直接落到调用方变量。eraTW 的 画像合成(グラフィックID
        // 为 REF) 全靠这个把分配到的 G 编号写回调用者。
        if (param && param->isReference && param->target == UserParamTarget::LocalVar
            && !refTargets.contains(param->varName.toUpper()) && argNodes.value(i)) {
            QString actualName;
            if (param->isReferenceByName) {
                actualName = isStr ? v.toString() : QString();
            } else {
                const auto* argVarNode = dynamic_cast<const execution::Variable*>(argNodes.at(i));
                if (argVarNode && argVarNode->indices().isEmpty())
                    actualName = argVarNode->name();
            }
            if (!actualName.trimmed().isEmpty()) {
                m_storage->setReference(param->varName,
                                        m_storage->resolvedStorageName(actualName.trimmed(), m_currentScopeId));
                continue;
            }
        }
        switch (param ? param->target : UserParamTarget::Unknown) {
        case UserParamTarget::Argf:
            bindArgFloat(*m_storage, *param, v);
            break;
        case UserParamTarget::Arg:
            m_storage->setArgInt(param->index, omitted ? 0 : v.toLongLong());
            m_storage->setLocalAlias(param->name, param->index);
            break;
        case UserParamTarget::Args:
            // 省略 -> 空串（对齐 C# 缺省值）；此前整数化成 "0" 污染字符串形参
            m_storage->setStringSlot("ARGS", {param->index}, flatString(omitted ? QVariant(QString()) : v), eravar::kGlobalScope);
            m_storage->setLocalAlias(param->name, param->index);
            break;
        case UserParamTarget::LocalVar:
            // `#DIM REF` / `#DIMS REF` 形参**已经**在 enterCall 之后被
            // setReference 绑定到实参的存储键（上面的 refTargets）。
            // 若继续走到下面的 setParameter，存储里会同时存在
            //   m_references["OUT"] -> "O"     （读：求值器先查别名）
            //   m_parameters["OUT"] -> 0       （写：writeStringValue/writeLhs 先查 parameter）
            // 于是「读得到、写不进去」：FL3.8 的
            //   `arrTagInfo:1 '= strTagValue`（Function_TagSetText.ERB:425）
            // 全部写进这个用完即弃的形参槽，调用方的 arrTagInfo 永远是空串，
            // TAG_PRINT 走 ELSE → PRINTPLAINFORM → 颜色屏的出口按钮
            // （TAG_PRINT(@"@B:999999999@…@/B@", 5)）根本出不来，ONEINPUTS 卡死。
            if (param->isReference && refTargets.contains(param->varName.toUpper()))
                break;
            if (param->fixedIndex >= 0) {
                const QList<int> indices = param->fixedIndices.isEmpty()
                    ? QList<int>{param->fixedIndex} : param->fixedIndices;
                if (param->type == OperandType::Str) {
                    m_storage->setStringSlot(param->varName, indices,
                        flatString(omitted ? QVariant(QString()) : v), callScope);
                } else {
                    m_storage->writeIntByName(param->varName, indices,
                                              omitted ? 0 : v.toLongLong(), callScope);
                }
                break;
            }
            m_storage->setParameter(param->varName.isEmpty() ? param->name : param->varName,
                omitted ? QVariant(param->type == OperandType::Str ? QString() : QVariant::fromValue<qint64>(0))
                        : v);
            break;
        case UserParamTarget::Unknown:
        default:
            m_storage->setArgInt(i, omitted ? 0 : v.toLongLong());
            if (omitted || isStr) m_storage->setStringSlot("ARGS", {i}, flatString(omitted ? QVariant(QString()) : v), eravar::kGlobalScope);
            break;
        }
    }
    // 缺省形参（`@F(A, OP = "NORMAL")`）：实参没给到的位置按声明缺省值绑定。
    // 此前只在语句 CALL 路径（bindArguments）处理，表达式调用（CALLF/式中调用）
    // 漏掉了 —— eraTW 的 TEMP_VARCLEAR(ARGS:0, OP = "NORMAL") 的 OP 恒为空串，
    // SELECTCASE 一个 CASE 都不命中，TEMPVAR 清除链整体失效。
    for (int position = args.size(); position < info->params.size(); ++position) {
        const UserParamDecl& param = info->params.at(position);
        // 引用形参没有「缺省值绑定」这回事：它必须指向实参的存储键，
        // 登记成标量形参只会把之后的写入吞掉（同上）。
        if (param.isReference) continue;
        if (param.target == UserParamTarget::Argf && position == info->variadicIndex) continue;
        if (param.hasDefault) {
            bindDefault(param, position);
            continue;
        }
        // 省略且无缺省值：按类型绑 0 / 空串（同 bindArguments 的省略语义）
        switch (param.target) {
        case UserParamTarget::Argf:
            bindArgFloat(*m_storage, param, {});
            break;
        case UserParamTarget::Arg:
            m_storage->setArgInt(param.index, 0);
            m_storage->setLocalAlias(param.name, param.index);
            break;
        case UserParamTarget::Args:
            m_storage->setArgStr(param.index, QString());
            m_storage->setLocalAlias(param.name, param.index);
            break;
        case UserParamTarget::LocalVar:
            if (param.fixedIndex >= 0) {
                const QList<int> indices = param.fixedIndices.isEmpty()
                    ? QList<int>{param.fixedIndex} : param.fixedIndices;
                if (param.type == OperandType::Str)
                    m_storage->setStringSlot(param.varName, indices, flatString(QVariant(QString())), callScope);
                else
                    m_storage->writeIntByName(param.varName, indices, 0, callScope);
                break;
            }
            m_storage->setParameter(param.varName.isEmpty() ? param.name : param.varName,
                param.type == OperandType::Str ? QVariant(QString())
                                               : QVariant::fromValue<qint64>(0));
            break;
        case UserParamTarget::Unknown:
        default:
            m_storage->setArgInt(position, 0);
            break;
        }
    }

    // 以 savedPc 为返回地址压帧并进入函数体
    if (!m_table->callLabelWithReturn(info->name, savedPc)) {
        restoreLastCallContext();
        return false;
    }

    // 同步跑完该函数（直到返回帧被弹出）
    const bool wasRunning = m_running;
    m_running = true;
    if (!wasRunning) {
        m_steps = 0;
        m_backwardJumps.clear();
    }
    while (m_state->isRunning() && m_table->depth() > savedDepth) {
        if (!stepOnce()) {
            break;   // 函数内挂起（如 INPUT）：无法同步返回
        }
    }
    m_running = wasRunning;

    m_loops.resize(savedLoops);
    // 恢复别名快照（正常 RETURN 已弹出一层；这里兜底）
    while (m_callContexts.size() > savedContextDepth) {
        const CallContext context = m_callContexts.takeLast();
        if (context.dynamicScope)
            m_storage->leaveDynamicPrivateScope(context.scope);
        m_storage->setLocalContext(context.locals);
    }

    const bool completed = (m_table->depth() == savedDepth);
    if (!completed) {
        while (m_table->depth() > savedDepth) m_table->returnFromCall();
        m_table->setPosition(savedScript, savedPc, false);
        return false;
    }

    out = m_lastReturnValue;
    return true;
}
