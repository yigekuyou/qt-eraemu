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
#ifndef SCRIPT_RUNNER_H
#define SCRIPT_RUNNER_H

#include <QObject>
#include <QString>
#include <QSet>
#include <QList>
#include <QSharedPointer>
#include <functional>
#include <memory>
#include "process_state.h"
#include "variable_storage.h"
#include "ast/logical_line.h"
#include "era_parse_table.h"   // LabelRef（CALLEVENT 事件链）

class EraParseTable;
class ExecutionEngine;
class VariableStorage;
class GameBaseData;
class ExpressionEvaluator;
class SystemStateMachine;
struct UserFunctionDecl;

// ---------------------------------------------------------------------------
// ScriptRunner —— 执行 IR 的解释器
//
// 控制模型（信号与槽，由系统状态控制器主导）：
//   * ProcessState（程序状态控制器）发出 continueExecution() 信号；
//   * ScriptRunner::onContinueExecution() 槽被触发，按 PC 执行 IR 指令与操作数；
//   * 每一步执行后查询中心执行状态 ProcessState::ExecState（Continue/WaitInput/…）；
//     非 Continue 时挂起并发出 suspended()/inputRequested()/finished()；
//   * 用户输入由控制器投递：ProcessState::requestResume() → continueExecution() 再次触发；
//   * 系统状态变化（SystemStateCode）经 onSystemStateChanged() 槽影响执行。
//
// 对应 C# Emuera：Process.DoScript（门控循环）+ EmueraConsole.IsRunning/WaitInput。
// 与旧实现不同：执行链自带循环，不依赖 Qt 事件循环即可推进整段脚本。
// ---------------------------------------------------------------------------
class ScriptRunner : public QObject {
    Q_OBJECT

public:
    ScriptRunner(EraParseTable* table,
                 ExecutionEngine* engine,
                 ProcessState* state,
                 VariableStorage* storage,
                 QObject* parent = nullptr);
    ~ScriptRunner() override;

    // 供测试/无事件循环场景：直接同步跑到挂起或结束。
    ExecState runToCompletion();
    // One event-loop slice. Continue means the caller must schedule another slice.
    ExecState runSlice(int instructionBudget = 256, int timeBudgetMs = 4);
    bool printedInSlice() const { return m_printed; }

    // 是否正在执行
    bool isRunning() const { return m_running; }

    // 调用栈（自底向上）：每层 = 被调段的标签 + 调用点脚本/行号。
    // 深度与 EraParseTable::depth() 一致（两者都由 CALL/RETURN 同步推进）。
    struct StackFrame { QString label; QString script; int line = -1; };
    QList<StackFrame> callStack() const;
    [[nodiscard]] int variadicArgumentCount() const { return m_variadicArgumentCount; }

    // Runtime probes reuse normal execution, restore continuation on every exit,
    // and collect errors without marking the running game as failed.
    QVariant runDiagnostic(const std::function<QVariant()>& probe, QStringList& errors,
                           QList<ScriptDiagnostic>* reported = nullptr);
    void reportDiagnostic(ScriptDiagnostic diagnostic);
    bool captureDiagnosticError(const QString& message);
    struct DiagnosticRestriction {
        QString reason;
        bool invalidForInspection = false;
    };
    // Shared by single-command probes and every line of diagnostic calls.
    DiagnosticRestriction diagnosticExecutionRestriction(const execution::Instruction& line) const;
    DiagnosticRestriction diagnosticExecutionRestriction(const LogicalLine& line) const;
    QString diagnosticCommandRestriction(const execution::Instruction& line) const;
    QString diagnosticCommandRestriction(const LogicalLine& line) const;
    bool executeDiagnosticCommand(const LogicalLine& line);

    // 存读档菜单的临时脚本（SAVEINFO）不能消费调用者的循环/局部帧。
    void saveCurrentState();
    void loadPrevState();
    void deletePrevState();

    // 本次等待是否接受鼠标输入（C# InputRequest.MouseInput）：INPUT/INPUTS 族
    // 的第 2 实参。true 时点击按钮还会把按键号写进 RESULT:1。
    bool waitMouseInput() const { return m_waitMouseInput; }
    bool waitNoFocus() const { return m_waitNoFocus; }
    ScriptPosition waitPosition() const { return m_waitPosition; }

    // 用户函数回调（表达式 `NAME(args)`），由 ExpressionEvaluator 使用。
    // argNodes 与 args 一一对应（省略实参为 nullptr），供 REF 形参识别实参变量。
    bool invokeUserFunction(const QString& name, const QList<QVariant>& args,
                            const QList<const execution::Expr*>& argNodes, QVariant& out);

    // 设置表达式求值器（用于挂用户函数回调 + 条件求值）
    void setExpressionEvaluator(ExpressionEvaluator* evaluator);

    // 单次连续执行的步数上限（0 = 不限）；超限报错，用于把「脚本死循环」变成可定位的错误
    void setStepLimit(qint64 limit) { m_stepLimit = limit; }
    // Maximum body entries per unproven loop, or backward jumps per site in one continuous run.
    void setLoopIterationLimit(quint64 limit) { m_loopIterationLimit = limit; }

    // 系统状态机（BEGIN / CALLTRAIN / DOTRAIN / SAVEGAME 等指令需要它）
    void setSystemStateMachine(SystemStateMachine* machine) { m_machine = machine; }

    // BINPUT uses integer buttons; BINPUTS also accepts string buttons.
    void setButtonAvailableProvider(std::function<bool(bool integersOnly)> provider) {
        m_buttonAvailable = std::move(provider);
    }

    // **测试专用**（默认关）：把 doCallLine 里 enterCall 与 bindArguments 的顺序
    // 颠倒成「先绑定实参（此时当前帧仍是调用者）→ 再 enterCall」。形参绑定一旦
    // 依赖「谁是当前帧」，这个开关就会让元素形参写进调用者帧；顺序无关时结果
    // 不变。生产路径永远走默认顺序（本开关只由 test_scope_plumbing 打开）。
    void setTestBindBeforeEnter(bool on) { m_testBindBeforeEnter = on; }

signals:
    void suspended(ExecState state);          // 挂起（等待输入等）
    void finished();                          // 脚本结束
    void errorOccurred(const QString& message);  // compatibility text view
    void diagnosticReported(const ScriptDiagnostic& diagnostic);
    // 需要用户输入（INPUT/ONEINPUT/…）。defaultValue 是本次等待的**缺省值**
    //（C# InputRequest.HasDefValue/DefIntValue/DefStrValue）：它决定「空回车」的
    // 语义 —— 有缺省就交缺省，没有就忽略输入继续等（见 ConsoleBackend::submitIntegerText）。
    void inputRequested(const QString& kind, const QVariant& defaultValue, InstructionToken token);
    void instructionExecuted(const QString& script, int line);

public slots:
    // 控制器请求继续执行（主循环入口）
    void onContinueExecution();

    // 用户输入已就绪：写入 RESULT 并请求继续
    void onInputProvided(qint64 value);

    // 系统状态发生变化（由系统状态控制器驱动）
    void onSystemStateChanged(SystemStateCode state);

    // 请求停止
    void onHaltRequested();
    void clearForReload();

protected:
    // perf：stepOnce 每条指令都可能发 instructionExecuted。这里用 Qt 的
    // connectNotify/disconnectNotify 维护「是否有人订阅」缓存位，热路径上不再
    // 调 isSignalConnected，且没有订阅者时整条 emit（参数封送 + activate）跳过。
    void connectNotify(const QMetaMethod& signal) override;
    void disconnectNotify(const QMetaMethod& signal) override;

private:
    friend struct ScriptRunnerIfLookaheadTest;

    // perf：求值器统一入口。热路径（每条指令）上不再无条件构造 fallback
    // ExpressionEvaluator（QObject 构造不便宜）—— m_evaluator 为空才惰性创建。
    ExpressionEvaluator& getEvaluator();

    // 运行时循环状态（循环计数是运行期数据，不放进只读 AST）
    struct LoopFrame {
        enum class Kind { Repeat, For, While, Do } kind = Kind::Repeat;
        int    startLine = -1;   // REPEAT / FOR / WHILE 行
        int    endLine   = -1;   // LOOP / NEXT / WEND 行
        int depth = 0;
        QString script;
        execution::Argument counter;
        qint64 value = 0;        // FOR 当前值
        qint64 end = 0;          // FOR 终值
        qint64 step = 1;         // FOR 步长
        quint64 limit = 0;
        quint64 iterations = 0;
    };
    void applyLoopPolicy(LoopFrame&, const execution::LoopPolicy*) const;
    bool enterLoopBody(LoopFrame&);
    bool allowJump(const execution::Instruction& source, int target);

    // 执行一步（取 PC 处的一行）；返回 false 表示已挂起/结束/出错
    bool stepOnce(int* sliceRemaining = nullptr);
    // 报一条**具体**错误：推进 m_errorEpoch，让 stepOnce 不再补发泛化的
    // "execution error"（一次失败只留一条有用消息）。
    void reportError(const QString& message, const execution::Instruction* source = nullptr,
                     const QString& code = QLatin1String(DiagCode::kExecution));
    void reportExpressionSurplus(const QString& message);
    void reportUserCallSurplus(const QString& message, const execution::Instruction* source);
    void reportEvaluationError(const QString& expression, const QString& message);
    void unwindCallContexts();
    bool restoreLastCallContext();
    bool returnFromCall();
    void rememberFunctionLocals(eravar::ScopeId scope);
    void enterCall(const QString& function, const QString& scopeKey,
                   eravar::ScopeId scope, const UserFunctionDecl* decl,
                   int variadicArgumentCount = 0);

    // CALLEVENT 事件链（对齐 C# CALLEVENT_Instruction + CalledFunction.CallEventFunction
    // + Process.Return 的事件函数分组推进）：
    //   * startEventCallChain：按 #PRI -> 普通 -> #LATER 排出事件函数组并调第一个；
    //     目标不是事件函数且不存在 -> false（静默/报错由调用方语义决定）
    //   * advanceEventChain：前一事件函数返回后调下一个；#SINGLE 且 RETURN 1 跳过
    //     剩余，#ONLY 返回后终止整条链；链跑完 / 推进失败 -> false（回到续点）
    //   * maybeContinueEventChain：每次 stepOnce 前检查——位置回到续点且链未空
    //     时推进链。已知限制：链不可嵌套（后一个 CALLEVENT 覆盖前一个）。
    struct EventChainCall {
        bool active = false;
        QString label;                    // 事件组名（CALLEVENT 实参）
        QList<QList<LabelRef>> groups;    // [0]=#PRI [1]=普通 [2]=#LATER
        int group = -1;
        int counter = -1;
        QString returnScript;             // 续点 = CALLEVENT 的下一行
        int returnLine = -1;
        int depth = 0;                    // CALLEVENT 时的调用深度
    };
    [[nodiscard]] bool startEventCallChain(const QString& label);
    bool advanceEventChain();
    [[nodiscard]] bool maybeContinueEventChain();
    EventChainCall m_eventChain;

    // 执行一行；返回中心执行状态（Continue 表示可继续）
    ExecState executeLine(const execution::Instruction& line, const execution::SsaIr* ir,
                          int* sliceRemaining = nullptr);

    // 循环帧辅助
    LoopFrame* topLoop(LoopFrame::Kind kind);

    // 表达式求值（优先缓存 AST）
    bool evalInt(const QSharedPointer<execution::Expr>& ast, const QString& raw, qint64& out);
    const execution::Instruction& fragmentInstructionAt(const execution::SsaIr&, const QString&, int pc) const;
    bool evalCondition(const execution::SsaIr&, int pc, bool& out);
    void advanceIfLookahead(const execution::SsaIr&, int pc) noexcept;
    std::optional<bool> takeIfLookahead(const execution::SsaIr&, int pc) noexcept;

    // 调用族（CALL / TRYCALL / CALLFORM / TRYCALLFORM / TRYCCALLFORM / JUMP 系）
    // 统一实现。
    //   isForm: 标签名是格式化串（`CUSTOM_%ARGS%_MENU`），运行期展开
    //   isTry : 找不到函数不报错（TRY…）
    //   isJump: JUMP/TRYJUMP/TRYJUMPLIST —— 不产生新的返回地址（继承当前帧）
    //   returnLine >= 0：以该行为返回地址压帧（TRYCALLLIST 用 ENDFUNC 之后）
    ExecState doCallLine(const execution::Instruction& line, bool isForm, bool isTry,
                         bool isJump = false, int returnLine = -1);
    // TRYCALLLIST/TRYJUMPLIST/TRYGOTOLIST：依次尝试体内 FUNC 条目（对齐 C#
    // doFlowControlFunction）；全部失败 -> 跳到配对 ENDFUNC 之后。
    ExecState doTryListLine(const execution::Instruction& line, const execution::SsaIr& ir);
    // 在当前函数段内找 $ 标签（对齐 C# LabelDictionary.GetLabelDollar：
    // $ 标签只在本函数作用域内有效），返回行号；找不到返回 -1。
    // 一次索引查表（EraParseTable::firstGotoLabelPosition）：段身份由当前位置
    // 决定（有帧 = 帧的 entryLine，没帧 = 行上 ownerFunction 的第一条声明），
    // 运行期不扫行、不解析、不逐行比较。同一脚本里不同函数的同名 $ 标签
    // （eraTW COMMON.ERB 有 4 个 $INPUT_LOOP）互不干扰。
    [[nodiscard]] int findGotoLabelInFunction(const QString& label) const;
    ExecState doGotoLine(const execution::Instruction& line, const execution::SsaIr* ir,
                         bool isForm, bool isTry);
    // 标签/函数
    int  labelLine(const QString& label) const;
    // GAMEBASE_* 等需要 GameBase 数据（经 ExecutionEngine 取得）
    [[nodiscard]] GameBaseData* baseData() const;
    // 绑定实参到 LOCAL，并把形参名注册为局部别名（供表达式解析）。
    // bindScope 是被调段的 ID，元素形参用它定位私有数组。
    // snapshots：与 callArgs 对齐的「调用者上下文已求值」运输值（可空）。
    // 只由 doCallLine 传入；装载后的 AST 操作数不带值（见 Operand 的说明）。
    void bindArguments(const UserFunctionDecl* info, eravar::ScopeId bindScope,
                       const QList<execution::Argument>& callArgs,
                       const QHash<QString, QString>& references = {},
                       const QList<QVariant>* snapshots = nullptr);
    // FOR/NEXT 的循环变量写入：LOCAL/ARG 写局部槽（脚本读法一致），其余写系统/全局
    void writeLoopCounter(const execution::Argument& counter, qint64 value);

    // 整型变量统一读写（LOCAL/ARG -> 局部槽；系统变量 -> 系统槽；角色数据变量 ->
    // 角色存储；其余 -> 全局）。QList<int> 重载保留全部下标（角色变量需要）。
    [[nodiscard]] qint64 readIntVar(const QString& name, const QList<int>& indices) const;
    void writeIntVar(const QString& name, const QList<int>& indices, qint64 value);
    // 装载期分词的访问描述符版本（FOR/NEXT 计数器路径；Dynamic 回退按名解析）
    [[nodiscard]] qint64 readIntVarAccess(const execution::Variable& node, const QList<int>& indices) const;
    void writeIntVarAccess(const execution::Variable& node, const QList<int>& indices, qint64 value);
    // SELECTCASE 的 CASE 匹配：支持 `v1, v2` / `IS >= n` / `a TO b`
    [[nodiscard]] bool caseMatches(const execution::Instruction& caseLine, bool valueIsStr,
                                   const QString& valueStr, qint64 valueInt);
    void writeIntVar(const QString& name, int index, qint64 value);
    // 从实参取「变量名 + 下标」（SWAP 用；下标可为表达式）
    // 非 const：要复用 getEvaluator() 的注入求值器 —— 旧实现在这里构造临时
    // ExpressionEvaluator（QObject），FOR/NEXT 每次循环迭代 2 次（NEXT +
    // writeLoopCounter）= 6000 次循环 1.2 万个 QObject，纯浪费。
    bool extractVarRef(const execution::Argument& op, QString& name, int& index);
    bool extractVarRef(const execution::Argument& op, QString& name, QList<int>& indices);

    EraParseTable*   m_table;
    ExecutionEngine* m_engine;
    ProcessState*    m_state;
    VariableStorage* m_storage;
    struct IfLookaheadJob;
    std::shared_ptr<IfLookaheadJob> m_ifLookahead;
    int m_ifLaunch = -1, m_ifNext = -1, m_ifDepth = 0;
    bool m_ifLookaheadEnabled = false;
    ExpressionEvaluator* m_evaluator = nullptr;
    std::unique_ptr<ExpressionEvaluator> m_fallbackEvaluator;
    // perf：stepOnce 只在**段身份**变化时重算私有作用域（见 stepOnce）。
    eravar::ScopeId m_lastScopeId = eravar::kInvalidScope;
    // instructionExecuted 的连接计数（connectNotify/disconnectNotify 维护）：
    // 0 = 没人订阅，热路径可以整条 emit 都不做。
    int m_instructionConnections = 0;
    [[nodiscard]] bool instructionObserved() const { return m_instructionConnections > 0; }
    // 求值入口的显式作用域参数。
    // 只在换函数时更新 —— 绝不每步 intern。
    eravar::ScopeId m_currentScopeId = eravar::kGlobalScope;
    qint64 m_steps = 0;
    qint64 m_stepLimit = 0;   // 0 = 不限
    quint64 m_loopIterationLimit = 1000000;
    QHash<QPair<QString, int>, quint64> m_backwardJumps;
    // 已发具体错误消息的累计计数（stepOnce 的泛化兜底据此去重）。
    // 用单调计数而不是「每步清零的 bool」：式中调用会递归进 stepOnce，
    // 清零会把外层的「已报过」抹掉。执行前取快照，执行后未变才发兜底。
    quint64 m_errorEpoch = 0;
    QList<ScriptDiagnostic>* m_probeDiagnostics = nullptr;
    QSet<QPair<QString, QString>> m_reportedSurplus;
    const execution::Instruction* m_activeLine = nullptr;
    QStringList* m_diagnosticErrors = nullptr;
    SystemStateMachine*  m_machine = nullptr;
    std::function<bool(bool integersOnly)> m_buttonAvailable;

    QList<LoopFrame> m_loops;
    // function 字段 → 被调段身份：同名 @F 的两段各自保存自己的 ARG/LOCAL 快照。
    // dynamicScope：本次 CALL 是否压入了一层 `#DIM DYNAMIC` 私有变量快照
    //（C# LogicalLine.ScopeIn/ScopeOut）。RETURN 时必须对同一层调用 leave，否则
    // 递归/多层调用会留下错位的快照栈。
    // label / script / line：**调用点**（C# ProcessState.CalledFunction 的
    // LabelName + Position）。调试接口的 stack() 就靠它报帧；此前
    // ProcessState::m_functionList 从来没被 push 过，frames 恒为 0。
    struct CallContext { int depth; int loops; eravar::ScopeId scope; VariableStorage::LocalContext locals;
                         bool dynamicScope = false;
                         int previousVariadicArgumentCount = 0;
                         QString label; QString script; int line = -1; };
    // 本轮挂起是否为「需要用户输入」的等待（AWAIT / TWAIT skip!=0 的纯计时不算，
    // 不发 inputRequested：C# InputType.Void 不是用户输入请求，UI 不显示）
    bool m_waitNotifiesUser = true;
    bool m_waitNoFocus = false;
    // 本轮挂起的输入种类覆盖（空 = functionName）。任意键系等待（打印系 W 后缀）
    // 统一报 ANYKEY，UI 侧按「点击任意处/回车」裁决（C# IsWaitingEnterKey）
    bool m_printWait = false;
    QVariant m_waitDefault;   // 本次等待的缺省值（无缺省 = 无效 QVariant）
    ScriptPosition m_waitPosition;
    bool m_waitMouseInput = false;   // C# InputRequest.MouseInput（默认 false）
    QHash<eravar::ScopeId, VariableStorage::LocalContext> m_functionLocals;
    QList<CallContext> m_callContexts;   // Caller locals and loop depth, restored on every return
    struct SavedExecution {
        QList<LoopFrame> loops;
        QList<CallContext> callContexts;
        EventChainCall eventChain;
        VariableStorage::LocalContext locals;
        QVariant lastReturnValue;
    };
    QList<SavedExecution> m_prevExecutions;
    bool m_running = false;
    // [qdbug] 逐行跟踪的脚本名过滤器（EMUERA_QDBUG_TRACE_FILE，空=不过滤）
    QString m_qdbugTraceFile = qEnvironmentVariable("EMUERA_QDBUG_TRACE_FILE");
    // perf：EMUERA_QDBUG_TRACE 只在构造时查一次。此前 stepOnce 每条指令都
    // qEnvironmentVariableIsSet -> getenv，perf 显示占热路径 ~6%（见组22剖析）。
    bool m_qdbugTrace = qEnvironmentVariableIsSet("EMUERA_QDBUG_TRACE");
    bool m_printed = false;
    bool m_testBindBeforeEnter = false;   // 测试专用（见 setTestBindBeforeEnter）
    bool m_continuingSlice = false;
    QVariant m_lastReturnValue;
    int m_variadicArgumentCount = 0;
};

#endif // SCRIPT_RUNNER_H
