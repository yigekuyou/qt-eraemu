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
#ifndef PROCESS_STATE_H
#define PROCESS_STATE_H

#include <QObject>
#include <QString>
#include <QList>
#include <QMap>
#include <QMetaType>
#include "ast/logical_line.h"
#include "era_parse_table.h"

// Forward declarations
class LogicalLine;

// System state codes matching C# SystemStateCode
// These states track the current phase of the Emuera game execution
enum class SystemStateCode {
    // Can save flag
    __CAN_SAVE__ = 0x10000,
    
    // Can begin flag  
    __CAN_BEGIN__ = 0x20000,
    
    // Initial state
    Title_Begin = 0,
    
    // Opening phase
    Openning = 1,
    
    // Normal game flow
    Normal = 0xFFFF | __CAN_BEGIN__ | __CAN_SAVE__,
    
    // TRAIN system states
    Train_Begin = 0x10,
    Train_CallEventTrain = 0x11,
    Train_CallShowStatus = 0x12,
    Train_CallComAbleXX = 0x13,
    Train_CallShowUserCom = 0x14,
    Train_WaitInput = 0x15,
    Train_CallEventCom = 0x16 | __CAN_BEGIN__,
    Train_CallComXX = 0x17 | __CAN_BEGIN__,
    Train_CallSourceCheck = 0x18 | __CAN_BEGIN__,
    Train_CallEventComEnd = 0x19 | __CAN_BEGIN__,
    Train_DoTrain = 0x1A,
    
    // AFTERTRAIN system states
    AfterTrain_Begin = 0x20 | __CAN_BEGIN__,
    
    // ABLUP system states
    Ablup_Begin = 0x30,
    Ablup_CallShowJuel = 0x31,
    Ablup_CallShowAblupSelect = 0x32,
    Ablup_WaitInput = 0x33,
    Ablup_CallAblupXX = 0x34 | __CAN_BEGIN__,
    
    // TURNEND system states
    Turnend_Begin = 0x40 | __CAN_BEGIN__,
    
    // SHOP system states
    Shop_Begin = 0x50 | __CAN_SAVE__,
    Shop_CallEventShop = 0x51 | __CAN_BEGIN__ | __CAN_SAVE__,
    Shop_CallShowShop = 0x52 | __CAN_SAVE__,
    Shop_WaitInput = 0x53 | __CAN_SAVE__,
    Shop_CallEventBuy = 0x54 | __CAN_BEGIN__ | __CAN_SAVE__,
    
    // SAVE/LOAD system states
    SaveGame_Begin = 0x100,
    SaveGame_WaitInput = 0x101,
    SaveGame_WaitInputOverwrite = 0x102,
    SaveGame_CallSaveInfo = 0x103,
    LoadGame_Begin = 0x110,
    LoadGame_WaitInput = 0x111,
    LoadGameOpenning_Begin = 0x120,
    LoadGameOpenning_WaitInput = 0x121,
    
    // AUTO system states
    AutoSave_CallSaveInfo = 0x201,
    AutoSave_CallUniqueAutosave = 0x202,
    AutoSave_Skipped = 0x203,
    
    // LOAD data states
    LoadData_DataLoaded = 0x210,
    LoadData_CallSystemLoad = 0x211 | __CAN_BEGIN__,
    LoadData_CallEventLoad = 0x212 | __CAN_BEGIN__,
    
    // System states
    Openning_TitleLoadgame = 0x220,
    System_Reloaderb = 0x230,
    First_Begin = 0x240,
};

// Begin types
enum class BeginType {
    NONE = 0,
    SHOP = 2,
    TRAIN = 3,
    AFTERTRAIN = 4,
    ABLUP = 5,
    TURNEND = 6,
    FIRST = 7,
    TITLE = 8,
};

// State codes for backward compatibility
// (using SystemStateCode as the primary state code)
using StateCode = SystemStateCode;

// ---------------------------------------------------------------------------
// 中心执行状态 (Execution state)
//
// 执行链每执行一步都会查询它；由“程序状态控制器”（ProcessState，配合
// SystemProcessor）统一设置。对应 C# Emuera 的 console.IsRunning / ConsoleState
// 与 Process 的 DoScript 门控：一旦不再是 Continue，执行链立即挂起并返回。
//
//   Continue        —— 继续执行（C# Running）
//   WaitInput       —— 等待用户操作（普通 INPUT/ONEINPUT/…，C# WaitInput）
//   WaitSystemInput —— 等待系统输入（状态机驱动，如 TRAIN/SHOP 的输入）
//   WaitEvent       —— 等待事件（C# 事件导航）
//   Halt            —— 脚本结束，停止
//   Error           —— 出错停止
// ---------------------------------------------------------------------------
enum class ExecState {
    Continue = 0,
    WaitInput,
    WaitSystemInput,
    WaitEvent,
    Halt,
    Error
};
Q_DECLARE_METATYPE(ExecState)

// Called function information
struct CalledFunction {
    QString labelName;
    ScriptPosition position;
    
    CalledFunction(const QString& label = "", const ScriptPosition& pos = ScriptPosition())
        : labelName(label), position(pos) {}
    
    // Get position for this function
    ScriptPosition getPosition() const { return position; }
    
    // Get label name
    QString getLabelName() const { return labelName; }
};

Q_DECLARE_METATYPE(CalledFunction)

// Process state management
class ProcessState : public QObject {
    Q_OBJECT

public:
    explicit ProcessState(QObject* parent = nullptr);
    
    // C# ProcessState 备份：变量不回滚，执行现场按值保存。
    struct Snapshot {
        SystemStateCode systemState;
        BeginType beginType;
        bool calledWhenNormal;
        LogicalLine* currentLine;
        LogicalLine* errorLine;
        int lineCount;
        int currentMin;
        QList<CalledFunction> functionList;
        QString entryPointScript;
        PositionState position;
    };
    [[nodiscard]] Snapshot snapshot(const EraParseTable* table) const;
    void restore(const Snapshot& saved, EraParseTable* table);

    // State management
    StateCode getState() const;
    void setState(StateCode state);
    
    // Begin type management
    BeginType getBeginType() const;
    void setBegin(BeginType type);
    void setBegin(const QString& keyword);
    
    // System state management
    SystemStateCode getSystemState() const;
    void setSystemState(SystemStateCode state);
    
    // Check if system state allows saving
    bool canSave() const;
    
    // Check if system state allows BEGIN command
    bool canBegin() const;
    
    // Process state management (BEGIN command handling)
    // SetBegin(BeginType) + Begin()：校验 __CAN_BEGIN__ 后立即切换状态。
    // force=true 即 EE FORCE_BEGIN：跳过 __CAN_BEGIN__ 检查（C# SetBegin(BeginType, force)）
    bool processBegin(BeginType type, QString* error = nullptr,
                      const QString& funcName = QString(), bool force = false);
    
    // Line management
    LogicalLine* getCurrentLine() const;
    void setCurrentLine(LogicalLine* line);
    
    LogicalLine* getErrorLine() const;
    void setErrorLine(LogicalLine* line);
    
    // Function call stack
    void pushFunction(const QString& label, const ScriptPosition& pos);
    void popFunction();
    int getFunctionCount() const;

    // 函数栈快照（诊断用）：自底向上，每帧 = 标签名 + 返回位置。
    // 错误消息只带最终位置（`WndMgr_SetPropertyNum` 里 THROW 的那一行），
    // 「谁把 -1 传进来的」只能靠这条链看出来 —— 见 ScriptRunner::reportError
    // 与 D-Bus 的 stack()。
    QList<CalledFunction> functionStack() const { return m_functionList; }
    
    // Into function and return (for CALL/GOTO/RETURN flow control)
    // IntoFunction: Push function to stack and set current line
    void intoFunction(const QString& label, const ScriptPosition& pos);
    // ReturnF: Pop function from stack and return to caller
    void returnF();
    
    // Line counting
    int getLineCount() const;
    void setLineCount(int count);
    
    // Function stack getters
    ScriptPosition getCurrentFunctionPosition() const;
    QString getCurrentFunctionLabel() const;
    
    // State queries
    //
    // 对齐 C# ProcessState.ScriptEnd = (functionList.Count == currentMin)。
    // currentMin 是「帧底」：0 表示系统层可以调用脚本函数，函数返回后
    // functionList 缩回 currentMin 即视为「脚本执行结束」，由系统状态机接管。
    bool isScriptEnd() const;
    bool isBegun() const;

    // 帧底（C# currentMin）与函数栈规模（C# functionCount）
    int currentMin() const;
    void setCurrentMin(int value);
    int functionCount() const;

    // 清空函数栈并复位 begintype（C# ClearFunctionList）
    void clearFunctionList();

    // C# Process.SetBegin(string)：把关键字解析为 BeginType，未定义则失败
    // funcName：发起 BEGIN 的函数名（用于错误消息，对齐 C# functionList[0].FunctionName）
    // force=true 即 EE 的 FORCE_BEGIN：跳过 __CAN_BEGIN__ 状态检查
    // （C# SetBegin(keyword, bool force) / SetBegin(BeginType, bool force)，
    //   Process.State.cs:181/207 —— 关键字合法性仍先校验，非法关键字照样报错）
    bool setBeginKeyword(const QString& keyword, QString* error = nullptr,
                         const QString& funcName = QString(), bool force = false);

    // C# ProcessState.Begin()：按已设置的 begintype 切换系统状态、清空函数栈、
    // 复位 begintype。由系统状态机在脚本执行到帧底时调用。
    void beginFromType();

    // C# Process.calledWhenNormal：本次 BEGIN 是否从 Normal 状态发起
    // （自动存档只在 Normal 发起 SHOP 时才做）
    bool calledWhenNormal() const;
    void setCalledWhenNormal(bool value);
    
    // =======================================================================
    // 中心执行状态 (Execution state) —— 由状态控制器设置，执行链查询
    // =======================================================================
    ExecState getExecState() const;
    void setExecState(ExecState state);

    // 是否允许执行链继续推进（等价 C# console.IsRunning）
    bool isRunning() const;

    // 请求挂起等待用户输入 / 恢复 / 停止
    void requestWaitInput();
    void requestWaitSystemInput();
    void requestHalt();
    // QUIT：结束整个程序（区别于 Halt —— Halt 只是「脚本回到底层」，
    // 系统状态机随后会重新驱动标题/主循环；QUIT 要求彻底停止）。
    void requestQuit() { m_quitRequested = true; setExecState(ExecState::Halt); }
    [[nodiscard]] bool quitRequested() const { return m_quitRequested; }
    // 重新装载新游戏目录时清掉上一局的 QUIT 请求（m_quitRequested 只在此复位）
    void clearQuitRequest() { m_quitRequested = false; }
    void requestResume();      // 置回 Continue
    void setErrorState();

    // QUIT_AND_RESTART / FORCE_QUIT_AND_RESTART（EE v11）：QUIT 之上再置
    // 「重启」标志（C# Program.rebootFlag —— 退出流程收到回车后 Reboot()
    // 重新装载本目录）。本引擎单实例常驻：标志由系统状态机转成
    // restartRequestedByScript 信号，宿主收到后 reload()（GUI）/
    // reload+runSystem（test_cli），语义等价 C# Reboot。
    void requestRestart() { m_restartRequested = true; m_quitRequested = true;
                            setExecState(ExecState::Halt); }
    [[nodiscard]] bool restartRequested() const { return m_restartRequested; }
    // reload() / closeGame() 消费重启请求时复位（与 clearQuitRequest 同一现场）
    void clearRestartRequest() { m_restartRequested = false; }

    // ---- FLOWINPUT / FLOWINPUTS（EE「システム入力拡張」）------------------
    // C# FlowInputMethod（Creator.Method.cs:7423）把选项写进 Process 的
    // flowinput* 字段，**不自动复位**；消费点是系统层输入
    // （Process.SystemProc.cs:108 setWaitInput —— 下一次（以及之后每一次）
    // 系统流程输入都套用这些选项）。本引擎同样由系统状态机的 setWaitInput()
    // 读取；普通 INPUT/INPUTS 不受影响。
    void setFlowInput(qint64 def, bool enable, bool canSkip, bool forceSkip) {
        m_flowInputDef = def;                // arguments[0]
        m_flowInput = enable;                // arguments[1]（左键当 Enter / 启用缺省）
        m_flowInputCanSkip = canSkip;         // arguments[2]（MesSkip 时可跳过）
        m_flowInputForceSkip = forceSkip;     // arguments[3]（源码扩展：直接交缺省）
    }
    // FLOWINPUTS(isString, defStr)（Creator.Method.cs:7446 FlowInputsMethod）
    void setFlowInputString(bool isString, const QString& defStr) {
        m_flowInputString = isString;
        m_flowInputDefString = defStr;
    }
    [[nodiscard]] bool flowInput() const { return m_flowInput; }
    [[nodiscard]] qint64 flowInputDef() const { return m_flowInputDef; }
    [[nodiscard]] bool flowInputCanSkip() const { return m_flowInputCanSkip; }
    [[nodiscard]] bool flowInputForceSkip() const { return m_flowInputForceSkip; }
    [[nodiscard]] bool flowInputString() const { return m_flowInputString; }
    [[nodiscard]] QString flowInputDefString() const { return m_flowInputDefString; }

    // Set the entry point script name for state tracking
    void setEntryPointScript(const QString& scriptName);
    
    bool m_quitRequested = false;
    bool m_restartRequested = false;   // EE QUIT_AND_RESTART 系的重启标志

    // EE flowinput*（Process.SystemProc.cs:107-114 的六个字段，一名一义）
    qint64 m_flowInputDef = 0;
    bool m_flowInput = false;
    bool m_flowInputCanSkip = false;
    QString m_flowInputDefString;
    bool m_flowInputString = false;
    bool m_flowInputForceSkip = false;

signals:
    // State changed signal - emitted when state changes
    void stateChanged();

    // 中心执行状态变化（执行/等待输入/停止…）
    void execStateChanged(ExecState state);

    // 请求执行链继续（由状态控制器发出，执行链的 onContinueExecution() 槽响应）
    void continueExecution();
    
private:
    SystemStateCode m_systemState;
    ExecState m_execState;
    BeginType m_beginType;
    bool m_calledWhenNormal = true;
    LogicalLine* m_currentLine;
    LogicalLine* m_errorLine;
    int m_lineCount;
    int m_currentMin = 0;
    QList<CalledFunction> m_functionList;
    
    // Entry point script name
    QString m_entryPointScript;
};

#endif // PROCESS_STATE_H
