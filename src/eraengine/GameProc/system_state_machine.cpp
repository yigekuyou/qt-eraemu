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
#include "system_state_machine.h"

#include "script_runner.h"
#include "variable_storage.h"
#include "eraengine_log.h"

#include <QDateTime>
#include <QDebug>
#include <QTimer>
#include <chrono>
#include <QCoreApplication>

namespace {

// C# Process.AutoSaveIndex：自动存档的固定编号
constexpr int kAutoSaveIndex = 99;
// 驱动循环的安全阀（正常游戏不可能达到；用于避免处理器停滞时死循环）
constexpr int kMaxPumpIterations = 100000;
constexpr int kSliceMs = 4;
constexpr int kSliceInstructions = 16384;
constexpr qint64 kNsPerMs = 1'000'000;
constexpr qint64 kWorkPercent = 45;

} // namespace

// ---------------------------------------------------------------------------
// 状态名 / 描述 / 权限（对齐 C# SystemStateCode 的注释）
// ---------------------------------------------------------------------------

namespace {

struct StateInfo {
    SystemStateCode code;
    const char*     name;
    const char*     description;
};

const StateInfo kStateInfos[] = {
    {SystemStateCode::Title_Begin,               "Title_Begin",               "标题画面（初始状态）"},
    {SystemStateCode::Openning,                  "Openning",                  "开场选择等待输入"},
    {SystemStateCode::Train_Begin,               "Train_Begin",               "BEGIN TRAIN 入口"},
    {SystemStateCode::Train_CallEventTrain,      "Train_CallEventTrain",      "调用 @EVENTTRAIN"},
    {SystemStateCode::Train_CallShowStatus,      "Train_CallShowStatus",      "调用 @SHOW_STATUS"},
    {SystemStateCode::Train_CallComAbleXX,       "Train_CallComAbleXX",       "调用 @COM_ABLExx"},
    {SystemStateCode::Train_CallShowUserCom,     "Train_CallShowUserCom",     "调用 @SHOW_USERCOM"},
    {SystemStateCode::Train_WaitInput,           "Train_WaitInput",           "调教指令等待输入"},
    {SystemStateCode::Train_CallEventCom,        "Train_CallEventCom",        "调用 @EVENTCOM"},
    {SystemStateCode::Train_CallComXX,           "Train_CallComXX",           "调用 @COMxx"},
    {SystemStateCode::Train_CallSourceCheck,     "Train_CallSourceCheck",     "调用 @SOURCE_CHECK"},
    {SystemStateCode::Train_CallEventComEnd,     "Train_CallEventComEnd",     "调用 @EVENTCOMEND"},
    {SystemStateCode::Train_DoTrain,             "Train_DoTrain",             "DOTRAIN 指定指令"},
    {SystemStateCode::AfterTrain_Begin,          "AfterTrain_Begin",          "BEGIN AFTERTRAIN 入口"},
    {SystemStateCode::Ablup_Begin,               "Ablup_Begin",               "BEGIN ABLUP 入口"},
    {SystemStateCode::Ablup_CallShowJuel,        "Ablup_CallShowJuel",        "调用 @SHOW_JUEL"},
    {SystemStateCode::Ablup_CallShowAblupSelect, "Ablup_CallShowAblupSelect", "调用 @SHOW_ABLUP_SELECT"},
    {SystemStateCode::Ablup_WaitInput,           "Ablup_WaitInput",           "能力上升等待输入"},
    {SystemStateCode::Ablup_CallAblupXX,         "Ablup_CallAblupXX",         "调用 @ABLUPxx / @USERABLUP"},
    {SystemStateCode::Turnend_Begin,             "Turnend_Begin",             "BEGIN TURNEND 入口"},
    {SystemStateCode::Shop_Begin,                "Shop_Begin",                "BEGIN SHOP 入口"},
    {SystemStateCode::Shop_CallEventShop,        "Shop_CallEventShop",        "调用 @EVENTSHOP"},
    {SystemStateCode::Shop_CallShowShop,         "Shop_CallShowShop",         "调用 @SHOW_SHOP"},
    {SystemStateCode::Shop_WaitInput,            "Shop_WaitInput",            "商店等待输入"},
    {SystemStateCode::Shop_CallEventBuy,         "Shop_CallEventBuy",         "调用 @USERSHOP / @EVENTBUY"},
    {SystemStateCode::SaveGame_Begin,            "SaveGame_Begin",            "SAVEGAME 入口"},
    {SystemStateCode::SaveGame_WaitInput,        "SaveGame_WaitInput",        "存档编号等待输入"},
    {SystemStateCode::SaveGame_WaitInputOverwrite, "SaveGame_WaitInputOverwrite", "覆盖确认等待输入"},
    {SystemStateCode::SaveGame_CallSaveInfo,     "SaveGame_CallSaveInfo",     "调用 @SAVEINFO"},
    {SystemStateCode::LoadGame_Begin,            "LoadGame_Begin",            "LOADGAME 入口"},
    {SystemStateCode::LoadGame_WaitInput,        "LoadGame_WaitInput",        "读档编号等待输入"},
    {SystemStateCode::LoadGameOpenning_Begin,    "LoadGameOpenning_Begin",    "开场读档入口"},
    {SystemStateCode::LoadGameOpenning_WaitInput, "LoadGameOpenning_WaitInput", "开场读档编号等待输入"},
    {SystemStateCode::AutoSave_CallSaveInfo,     "AutoSave_CallSaveInfo",     "自动存档：调用 @SAVEINFO"},
    {SystemStateCode::AutoSave_CallUniqueAutosave, "AutoSave_CallUniqueAutosave", "自动存档：调用 @SYSTEM_AUTOSAVE"},
    {SystemStateCode::AutoSave_Skipped,          "AutoSave_Skipped",          "自动存档被跳过"},
    {SystemStateCode::LoadData_DataLoaded,       "LoadData_DataLoaded",       "数据读取完成"},
    {SystemStateCode::LoadData_CallSystemLoad,   "LoadData_CallSystemLoad",   "调用 @SYSTEM_LOADEND"},
    {SystemStateCode::LoadData_CallEventLoad,    "LoadData_CallEventLoad",    "调用 @EVENTLOAD"},
    {SystemStateCode::Openning_TitleLoadgame,    "Openning_TitleLoadgame",    "标题读档（@TITLE_LOADGAME）"},
    {SystemStateCode::System_Reloaderb,          "System_Reloaderb",          "重新装载 ERB"},
    {SystemStateCode::First_Begin,               "First_Begin",               "BEGIN FIRST 入口"},
    {SystemStateCode::Normal,                    "Normal",                    "普通状态"},
};

} // namespace

QString SystemStateMachine::stateName(SystemStateCode state) {
    for (const StateInfo& info : kStateInfos) {
        if (info.code == state) return QString::fromLatin1(info.name);
    }
    return QStringLiteral("Unknown(%1)").arg(static_cast<int>(state));
}

QString SystemStateMachine::stateDescription(SystemStateCode state) {
    for (const StateInfo& info : kStateInfos) {
        if (info.code == state) return QString::fromUtf8(info.description);
    }
    return QString();
}

bool SystemStateMachine::isSavePermitted(SystemStateCode state) {
    return (static_cast<int>(state) & static_cast<int>(SystemStateCode::__CAN_SAVE__)) != 0;
}

bool SystemStateMachine::isBeginPermitted(SystemStateCode state) {
    return (static_cast<int>(state) & static_cast<int>(SystemStateCode::__CAN_BEGIN__)) != 0;
}

// ---------------------------------------------------------------------------
// 构造 / 初始化
// ---------------------------------------------------------------------------

SystemStateMachine::SystemStateMachine(ProcessState* state, EraParseTable* table, QObject* parent)
    : QObject(parent)
    , m_state(state)
    , m_table(table)
{
}

SystemStateMachine::~SystemStateMachine() = default;

void SystemStateMachine::initialize() {
    if (m_initialized) {
        return;
    }
    m_initialized = true;

    // 对齐 C# Process.initSystemProcess()：42 条状态 -> 处理函数
    m_handlers = {
        {SystemStateCode::Title_Begin,               [this] { beginTitle(); }},
        {SystemStateCode::Openning,                  [this] { endOpenning(); }},

        {SystemStateCode::Train_Begin,               [this] { beginTrain(); }},
        {SystemStateCode::Train_CallEventTrain,      [this] { endCallEventTrain(); }},
        {SystemStateCode::Train_CallShowStatus,      [this] { endCallShowStatus(); }},
        {SystemStateCode::Train_CallComAbleXX,       [this] { endCallComAbleXX(); }},
        {SystemStateCode::Train_CallShowUserCom,     [this] { endCallShowUserCom(); }},
        {SystemStateCode::Train_WaitInput,           [this] { trainWaitInput(); }},
        {SystemStateCode::Train_CallEventCom,        [this] { endEventCom(); }},
        {SystemStateCode::Train_CallComXX,           [this] { endCallComXX(); }},
        {SystemStateCode::Train_CallSourceCheck,     [this] { endCallSourceCheck(); }},
        {SystemStateCode::Train_CallEventComEnd,     [this] { endCallEventComEnd(); }},
        {SystemStateCode::Train_DoTrain,             [this] { doTrain(); }},

        {SystemStateCode::AfterTrain_Begin,          [this] { beginAfterTrain(); }},

        {SystemStateCode::Ablup_Begin,               [this] { beginAblup(); }},
        {SystemStateCode::Ablup_CallShowJuel,        [this] { endCallShowJuel(); }},
        {SystemStateCode::Ablup_CallShowAblupSelect, [this] { endCallShowAblupSelect(); }},
        {SystemStateCode::Ablup_WaitInput,           [this] { ablupWaitInput(); }},
        {SystemStateCode::Ablup_CallAblupXX,         [this] { endCallAblupXX(); }},

        {SystemStateCode::Turnend_Begin,             [this] { beginTurnend(); }},

        {SystemStateCode::Shop_Begin,                [this] { beginShop(); }},
        {SystemStateCode::Shop_CallEventShop,        [this] { endCallEventShop(); }},
        {SystemStateCode::Shop_CallShowShop,         [this] { endCallShowShop(); }},
        {SystemStateCode::Shop_WaitInput,            [this] { shopWaitInput(); }},
        {SystemStateCode::Shop_CallEventBuy,         [this] { endCallEventBuy(); }},

        {SystemStateCode::SaveGame_Begin,            [this] { beginSaveGame(); }},
        {SystemStateCode::SaveGame_WaitInput,        [this] { saveGameWaitInput(); }},
        {SystemStateCode::SaveGame_WaitInputOverwrite, [this] { saveGameWaitInputOverwrite(); }},
        {SystemStateCode::SaveGame_CallSaveInfo,     [this] { endCallSaveInfo(); }},
        {SystemStateCode::LoadGame_Begin,            [this] { beginLoadGame(); }},
        {SystemStateCode::LoadGame_WaitInput,        [this] { loadGameWaitInput(); }},
        {SystemStateCode::LoadGameOpenning_Begin,    [this] { beginLoadGameOpening(); }},
        {SystemStateCode::LoadGameOpenning_WaitInput, [this] { loadGameWaitInput(); }},

        {SystemStateCode::AutoSave_CallSaveInfo,     [this] { endAutoSaveCallSaveInfo(); }},
        {SystemStateCode::AutoSave_CallUniqueAutosave, [this] { endAutoSave(); }},
        {SystemStateCode::AutoSave_Skipped,          [this] { endAutoSaveCallSaveInfo(); }},

        {SystemStateCode::LoadData_DataLoaded,       [this] { beginDataLoaded(); }},
        {SystemStateCode::LoadData_CallSystemLoad,   [this] { endSystemLoad(); }},
        {SystemStateCode::LoadData_CallEventLoad,    [this] { endEventLoad(); }},

        {SystemStateCode::Openning_TitleLoadgame,    [this] { endTitleLoadgame(); }},

        {SystemStateCode::System_Reloaderb,          [this] { endReloaderb(); }},
        {SystemStateCode::First_Begin,               [this] { beginFirst(); }},

        {SystemStateCode::Normal,                    [this] { endNormal(); }},
    };

    reloadTrainNames();
}

void SystemStateMachine::reloadTrainNames() {
    m_trainNames = m_host.trainNames ? m_host.trainNames() : QStringList();
    m_comAble = QList<int>(m_trainNames.size(), -1);
}

// ---------------------------------------------------------------------------
// 小工具
// ---------------------------------------------------------------------------

bool SystemStateMachine::boolConfig(const std::function<bool()>& fn, bool fallback) const {
    return fn ? fn() : fallback;
}

int SystemStateMachine::intConfig(const std::function<int()>& fn, int fallback) const {
    return fn ? fn() : fallback;
}

void SystemStateMachine::printLine(const QString& text) {
    if (m_host.printSingleLine) m_host.printSingleLine(text);
}

void SystemStateMachine::printCn(const QString& text, bool alignmentRight) {
    if (m_host.printC) m_host.printC(text, alignmentRight);
    else if (m_host.print) m_host.print(text);
}

void SystemStateMachine::printTemporary(const QString& text) {
    if (m_host.printTemporaryLine) m_host.printTemporaryLine(text);
    else printLine(text);
}

void SystemStateMachine::printErrorLine(const QString& text) {
    if (m_host.printError) m_host.printError(text);
}

void SystemStateMachine::deleteLines(int count) {
    if (m_host.deleteLine) m_host.deleteLine(count);
}

void SystemStateMachine::refresh() {
    if (m_host.refreshStrings) m_host.refreshStrings();
}

void SystemStateMachine::flushOut() {
    if (m_host.printFlush) m_host.printFlush();
}

int SystemStateMachine::saveDataNos() const {
    const int n = m_host.saveDataNos ? m_host.saveDataNos() : 20;
    return n > 0 ? n : 20;
}

QString SystemStateMachine::startDateText() const {
    return QDateTime::currentDateTime().toString(QStringLiteral("yyyy/MM/dd HH:mm:ss")) + QLatin1Char(' ');
}

QString SystemStateMachine::comString(int trainCode, int comNo) const {
    const QString name = (trainCode >= 0 && trainCode < m_trainNames.size())
                             ? m_trainNames.at(trainCode) : QString();
    return QStringLiteral("%1[%2]").arg(name).arg(comNo, 3);
}

void SystemStateMachine::setState(SystemStateCode state) {
    const SystemStateCode old = m_state->getSystemState();
    if (old == state) return;
    qDebug() << "[state]" << stateName(old) << "->" << stateName(state);
    m_state->setSystemState(state);
    emit stateChanged(old, state);
}

void SystemStateMachine::setWaitInput() {
    m_waitPreservesResult = false;
    m_atFloor = true;
    // ---- EE FLOWINPUT / FLOWINPUTS（C# Process.SystemProc.cs:108 setWaitInput）----
    //   flowinput                    -> 本次（及之后每次）系统输入带缺省值
    //   flowinputString              -> 输入按字符串型（StrValue，写 RESULTS）
    //   flowinputForceSkip           -> **不等待**，直接交缺省值继续（源码扩展）
    //   flowinputCanSkip && MesSkip  -> 同上（SKIPLOG 跳过中，系统输入自动放行）
    // C# 在这两种情况下写 systemResult = req.DefIntValue（字符串模式另写 RESULTS）
    // 后仍调 console.WaitInput(req) —— 由输入层「跳过/缺省即返回」实现不等；
    // 本引擎同步执行，直接把值交付给状态处理器（m_inputDeliveredImmediately
    // 让 pump 重跑本状态处理器，等价输入已到达）。
    const bool strMode = m_state->flowInputString();
    const bool mesSkip = m_host.mesSkip ? m_host.mesSkip() : false;
    const bool skipNow = m_state->flowInputForceSkip()
                         || (m_state->flowInputCanSkip() && mesSkip);
    if (skipNow) {
        m_systemResult = m_state->flowInputDef();
        if (strMode && m_storage) {
            m_storage->setGlobalStr1D(QStringLiteral("RESULTS"), 0,
                                      m_state->flowInputDefString(), eravar::kGlobalScope);
        }
        m_inputDeliveredImmediately = true;
        return;                       // 不请求 UI 输入、不挂起
    }
    // C6: emuera.em/Emuera/Runtime/Script/Process.SystemProc.cs:116-146
    // calls console.WaitInput(req); callers THEN set state.SystemState
    // (:234-237 openingInput, :895-901 printSaveDataText). Original tree:
    // Emuera/GameProc/Process.SystemProc.cs:103-109,190-194, same order.
    // Keep that business-state order below in the callers. Only ExecState is
    // committed before notifying: protection for synchronous hosts, absent in
    // C#. Deferred replies still arrive after the caller sets SystemState;
    // neither a result nor a continuation is delivered by this early wait.
    m_state->requestWaitSystemInput();
    emit inputRequested(m_state->getSystemState());
    if (m_state->flowInput()) {
        // 缺省值随请求交给 UI：空回车交缺省（对齐 InputRequest.HasDefValue）
        emit inputKindRequested(strMode ? QStringLiteral("INPUTS") : QStringLiteral("INPUT"),
                                strMode ? QVariant(m_state->flowInputDefString())
                                        : QVariant(m_state->flowInputDef()),
                                InstructionToken::input(InputKind::Normal, strMode));
    } else {
        emit inputKindRequested(QStringLiteral("INPUT"), {}, InstructionToken::input());
    }
}

void SystemStateMachine::setWait() {
    m_waitPreservesResult = true;
    m_atFloor = true;
    if (m_host.readAnyKey) m_host.readAnyKey();
    emit inputRequested(m_state->getSystemState());
    emit inputKindRequested(QStringLiteral("ANYKEY"), {}, InstructionToken::keyWait());
    m_state->requestWaitSystemInput();
}

// ---------------------------------------------------------------------------
// 事件调用（C# CalledFunction 的 4 组导航）
// ---------------------------------------------------------------------------

void SystemStateMachine::eventShiftNext() {
    while (true) {
        m_event.counter++;
        if (m_event.group >= 0 && m_event.group < m_event.groups.size()
            && m_event.counter < m_event.groups.at(m_event.group).size()) {
            m_event.current = m_event.groups.at(m_event.group).at(m_event.counter);
            m_event.hasCurrent = true;
            return;
        }
        m_event.group++;
        m_event.counter = -1;
        if (m_event.group >= 3) {
            m_event.hasCurrent = false;
            return;
        }
    }
}

void SystemStateMachine::eventShiftNextGroup() {
    m_event.counter = -1;
    m_event.group++;
    if (m_event.group >= 3) {
        m_event.hasCurrent = false;
        return;
    }
    eventShiftNext();
}

void SystemStateMachine::refreshEventCurrentFlags() {
    m_event.isOnly = m_event.hasCurrent && m_event.current.isOnly;
    m_event.hasSingleFlag = m_event.hasCurrent && m_event.current.isSingle;
}

void SystemStateMachine::clearEventCall() {
    m_event = EventCall();
}

bool SystemStateMachine::advanceEventCall() {
    if (!m_event.active) {
        return false;
    }
    // 当前事件函数已返回：按 C# Process.Return 的分组规则推进
    const qint64 ret = m_storage ? m_storage->getResult(0) : 0;
    if (m_event.isOnly) {
        clearEventCall();
    } else if (m_event.hasSingleFlag && ret == 1) {
        eventShiftNextGroup();
    } else {
        eventShiftNext();
    }

    if (m_event.active && m_event.hasCurrent) {
        if (callLabelRef(m_event.current)) {
            refreshEventCurrentFlags();
            return true;
        }
    }
    clearEventCall();
    return false;
}

// ---------------------------------------------------------------------------
// 函数调用（对齐 C# Process.callFunction / CalledFunction.CallFunction）
// ---------------------------------------------------------------------------

bool SystemStateMachine::callFunction(const QString& name, bool force, bool isEvent) {
    if (!m_table) {
        return false;
    }
    const QList<LabelRef> refs = m_table->labels(name);
    // 每条（含事件的）函数调用都走这里 —— 用 eraTrace，默认关
    qCDebug(eraTrace) << "[exec] callFunction @" << name << "force =" << force << "isEvent =" << isEvent;

    if (isEvent) {
        QList<LabelRef> events;
        for (const LabelRef& r : refs) {
            if (r.isEvent) events.append(r);
        }
        if (events.isEmpty()) {
            if (force) {
                m_state->setErrorState();
                emit errorOccurred(QCoreApplication::translate("ExecutionWarnings", "找不到函数\"@%1\"").arg(name));
            }
            return false;
        }
        // 组顺序（ecd/docs 规范 + eraTW 兼容）：#PRI → 普通 → #LATER。
        // #ONLY 不是独立的一组，而是「该函数返回后终止整个事件调用」的标记
        //（见 advanceEventCall）。同时带 #PRI 与 #LATER 的函数会被调用两次。
        EventCall ec;
        ec.active = true;
        ec.name = name;
        ec.groups = QList<QList<LabelRef>>(3);
        for (const LabelRef& r : events) {
            if (r.isPri) ec.groups[0].append(r);
            if (!r.isPri && !r.isLater) ec.groups[1].append(r);
            if (r.isLater) ec.groups[2].append(r);
        }
        ec.group = -1;
        ec.counter = -1;
        m_event = ec;
        eventShiftNext();
        if (!m_event.hasCurrent) {
            clearEventCall();
            return false;
        }
        refreshEventCurrentFlags();
        if (!callLabelRef(m_event.current)) {
            clearEventCall();
            return false;
        }
        return true;
    }

    // 非事件：优先取非事件声明（C# GetNonEventLabel）
    LabelRef chosen;
    bool found = false;
    bool onlyEvent = false;
    for (const LabelRef& r : refs) {
        if (!r.isEvent) { chosen = r; found = true; break; }
        onlyEvent = true;
    }
    if (!found) {
        if (onlyEvent && !boolConfig(m_host.compatiCallEvent, false)) {
            emit errorOccurred(QCoreApplication::translate("ExecutionWarnings", "事件函数@%1不能作为普通函数调用").arg(name));
            return false;
        }
        if (force) {
            m_state->setErrorState();
            emit errorOccurred(QCoreApplication::translate("ExecutionWarnings", "找不到函数\"@%1\"").arg(name));
        }
        return false;
    }
    return callLabelRef(chosen);
}

// 系统层入口帧显式标记 returnsToSystem；弹帧即交回状态机，保留显式
// RETURN 的结果。文件末尾只是位置占位，不能再执行一次隐式 RETURN 0。
bool SystemStateMachine::callLabelRef(const LabelRef& ref) {
    if (!m_table || ref.line < 0 || ref.script.isEmpty()) {
        return false;
    }
    // 函数私有变量初值（#DIM X = 7）。
    // 参数是**段身份**（脚本, 段起点行）——不是函数名：同名 @F 的两份各有
    // 自己的私有域；函数名文本在这里查不到任何声明（会静默丢掉全部初值）。
    m_table->applyPrivateVariableDefaults(eravar::segmentKeyText(ref.script, ref.line));
    const int retLine = m_table->scriptLineCount(ref.script);
    return m_table->callLabelAt(ref.script, ref.line, ref.script, retLine, true);
}

// ---------------------------------------------------------------------------
// BEGIN / 指令钩子
// ---------------------------------------------------------------------------

bool SystemStateMachine::beginWithKeyword(const QString& keyword, QString* error, bool force) {
    // 错误消息里带上发起 BEGIN 的函数名（对齐 C# functionList[0].FunctionName）
    const QString funcName = m_table ? m_table->currentFrame().callLabel : QString();
    return m_state->setBeginKeyword(keyword, error, funcName, force);
}

bool SystemStateMachine::beginWithType(BeginType type, QString* error) {
    const QString funcName = m_table ? m_table->currentFrame().callLabel : QString();
    return m_state->processBegin(type, error, funcName);
}

void SystemStateMachine::setCommands(qint64 count) {
    m_coms.clear();
    m_isCTrain = true;
    for (int i = 0; i < count; ++i) {
        m_coms.append(m_storage ? static_cast<int>(m_storage->getSelectcom(i + 1)) : 0);
    }
}

bool SystemStateMachine::clearCommands() {
    m_coms.clear();
    m_count = 0;
    m_isCTrain = false;
    m_skipPrint = true;
    return callFunction(QStringLiteral("CALLTRAINEND"), false, false);
}

void SystemStateMachine::abortCallTrain() {
    // 对齐 C# DOTRAIN_Instruction：coms.Clear(); isCTrain = false; count = 0;
    // 目的：CALLTRAIN 处理途中执行 DOTRAIN 时，CALLTRAIN 的剩余部分作废
    // （文档 Command.html「DOTRAIN」条目）。**不**调用 @CALLTRAINEND。
    m_coms.clear();
    m_count = 0;
    m_isCTrain = false;
    // DOTRAIN replaces the current flow, including any remaining EVENTTRAIN /
    // EVENTCOMEND handlers. Do not let advanceEventCall run the old event first.
    clearEventCall();
}

void SystemStateMachine::requestSaveLoad(bool save) {
    qDebug() << "[state] requestSaveLoad" << (save ? "SAVE" : "LOAD");
    m_prevStates.append({m_state->snapshot(m_table), m_event, m_atFloor});
    if (m_runner) m_runner->saveCurrentState();
    // 存读档系统流程使用独立执行栈；备份的事件导航也必须暂停。
    m_state->clearFunctionList();
    m_state->setCurrentMin(0);
    if (m_table) m_table->restorePosition(PositionState{});
    clearEventCall();
    setState(save ? SystemStateCode::SaveGame_Begin : SystemStateCode::LoadGame_Begin);
}

void SystemStateMachine::loadPrevState() {
    if (m_prevStates.isEmpty()) {
        beginTitle();
        return;
    }
    const SavedState saved = m_prevStates.takeLast();
    const SystemStateCode old = m_state->getSystemState();
    if (m_runner) m_runner->loadPrevState();
    m_state->restore(saved.process, m_table);
    m_event = saved.event;
    m_atFloor = saved.atFloor;
    m_state->setExecState(ExecState::Continue);
    emit stateChanged(old, m_state->getSystemState());
}

void SystemStateMachine::deletePrevState() {
    if (!m_prevStates.isEmpty()) {
        if (m_runner) m_runner->deletePrevState();
        m_prevStates.removeLast();
    }
}

// ---------------------------------------------------------------------------
// 驱动循环（C# Process.DoScript 的门控循环）
// ---------------------------------------------------------------------------

void SystemStateMachine::stopForReload() {
    cancelTimedWait();
    ++m_runGeneration;
    m_pumpScheduled = false;
    m_workClock.invalidate();
    m_nextWorkNs = 0;
    m_state->requestHalt();
}

void SystemStateMachine::clearForReload() {
    clearEventCall();
    m_prevStates.clear();
    m_atFloor = false;
    m_waitPreservesResult = false;
    m_inputDeliveredImmediately = false;
    m_systemResult = 0;
    m_comAble.clear();
    m_coms.clear();
    m_lastCalledComable = -1;
    m_lastAddCom = -1;
    m_printComCount = 0;
    m_isCTrain = false;
    m_count = 0;
    m_skipPrint = false;
    m_needWaitToEventComEnd = false;
    m_defaultTitleShown = false;
    m_needCheck = true;
    m_doTrainSelectCom = -1;
    m_saveTarget = -1;
    m_isFirstTime = true;
    m_page = 0;
    m_dataIsAvailable.clear();
    m_trainNames.clear();
}

ExecState SystemStateMachine::run() {
    m_waitPreservesResult = false;
    cancelTimedWait();
    ++m_runGeneration;
    m_pumpScheduled = false;
    m_workClock.invalidate();
    m_nextWorkNs = 0;
    initialize();
    // C# DoScript：从**系统层**起步（Title_Begin -> beginTitle -> @SYSTEM_TITLE）。
    // 清掉装载期可能残留的位置，避免把首个函数标签当入口执行。
    if (m_table) {
        m_table->resetPosition();
    }
    m_atFloor = true;
    return pump();
}

ExecState SystemStateMachine::resume(qint64 value) {
    // Halt/Error are terminal. Late UI/timer callbacks must not re-enter the
    // system handler loop after script termination.
    if (m_state->getExecState() == ExecState::Halt
        || m_state->getExecState() == ExecState::Error) {
        return m_state->getExecState();
    }
    cancelTimedWait();
    // C# ReadAnyKey / InputType.Void 没有返回值。UI 与计时器仍可用 0
    // 通知恢复，但不能把这个占位值写入 RESULT 或 systemResult。
    if (!std::exchange(m_waitPreservesResult, false)) {
        m_systemResult = value;
        if (m_storage) {
            m_storage->setResult(0, value);
            m_storage->setSystemVariable(QStringLiteral("RESULT"), 0, value);
        }
    }
    m_state->setExecState(ExecState::Continue);
    return continueAfterInput();
}

ExecState SystemStateMachine::resumeString(const QString& value) {
    if (m_state->getExecState() == ExecState::Halt
        || m_state->getExecState() == ExecState::Error) {
        return m_state->getExecState();
    }
    if (m_storage) {
        // [qdbug] 修复：RESULTS 全局（C# VariableData.cs:202，跨函数共享；
        //   INPUTS 写入的 RESULTS 在任何函数里都应读到）
        m_storage->setGlobalStr1D(QStringLiteral("RESULTS"), 0, value, eravar::kGlobalScope);
    }
    // 字符串输入**不写 RESULT**（C#：INPUTS/INPUTANY 的字符串分支只写 RESULTS，
    // 「另一者保持原值」）。此前这里复用 resume(0)，会把 RESULT 清成 0 ——
    // INPUTANY 的测试因此看不到「整数输入后 RESULT 保留」的语义。
    if (m_state->getExecState() == ExecState::Error) {
        return ExecState::Error;
    }
    cancelTimedWait();
    m_waitPreservesResult = false;
    m_systemResult = 0;
    m_state->setExecState(ExecState::Continue);
    return continueAfterInput();
}

ExecState SystemStateMachine::deliverInputValues(const QList<qint64>& values) {
    if (m_state->getExecState() == ExecState::Halt
        || m_state->getExecState() == ExecState::Error) {
        return m_state->getExecState();
    }
    cancelTimedWait();
    m_waitPreservesResult = false;
    if (m_storage) {
        for (int i = 0; i < values.size(); ++i) {
            m_storage->setSystemVariable(QStringLiteral("RESULT"), i, values.at(i));
            m_storage->setResult(i, values.at(i));
        }
    }
    m_systemResult = values.isEmpty() ? 0 : values.first();
    m_state->setExecState(ExecState::Continue);
    return continueAfterInput();
}

ExecState SystemStateMachine::continueAfterInput() {
    ++m_inputDeliveryCount;
    if (!m_pacingEnabled) return pump();
    schedulePump();
    return m_state->getExecState();
}

// ---------------------------------------------------------------------------
// 实时/限时输入（AWAIT / INPUTMOUSEKEY / TONEINPUT）
//
// 这三者都是**脚本层**的挂起（挂起时脚本停在当前行，恢复后继续跑脚本），
// 因此不动 m_atFloor（区别于系统层的 setWaitInput）。
// 输入 UI 的唯一发布者是 runner：这些 helper 只管理状态、结果通道和计时器。
// ---------------------------------------------------------------------------

void SystemStateMachine::awaitDelay(int ms) {
    if (ms <= 0) {
        return;   // 不挂起，继续执行
    }
    m_waitPreservesResult = true;
    m_state->requestWaitSystemInput();   // 只挂起，不请求输入 UI（AWAIT 不是输入）
    if (!m_timer) {
        return;   // 未注入计时器：由外部负责恢复（引擎侧始终注入 QTimer）
    }
    const auto wait = ++m_waitGeneration;
    m_timer(ms, [this, wait]() { if (wait == m_waitGeneration) resume(0); });
}

void SystemStateMachine::waitMouseKey(int timeoutMs) {
    m_waitPreservesResult = false;
    const auto wait = ++m_waitGeneration;
    m_state->setExecState(ExecState::WaitInput);
    if (timeoutMs > 0) {
        armTimedWait(timeoutMs, [this, wait]() {
            if (wait != m_waitGeneration) return;
            // C#：INPUTMOUSEKEY 超时 -> InputMouseKey(4,0,0,0,0)
            deliverInputValues({4, 0, 0, 0, 0});
        });
    }
}

void SystemStateMachine::waitAnyKey() {
    m_waitPreservesResult = true;
    // C# Console.ReadAnyKey()：挂起等待「任意键」（Enter/点击），无超时
    m_state->setExecState(ExecState::WaitInput);
}

void SystemStateMachine::armTimedWait(int ms, std::function<void()> callback) {
    if (!m_timer) return;
    m_hasTimedWait = true;
    if (m_presentationGate && m_presentationGate()) {
        m_pendingTimedWait = {ms, std::move(callback)};
    } else {
        m_timer(ms, std::move(callback));
    }
}

void SystemStateMachine::startPresentedTimedWait(quint64 generation) {
    if (generation == 0 || generation != pendingTimedWait()) return;
    auto pending = std::exchange(m_pendingTimedWait, {});
    if (m_timer) m_timer(pending.ms, std::move(pending.callback));
}

void SystemStateMachine::cancelTimedWait() {
    m_hasTimedWait = false;
    m_pendingTimedWait = {};
    ++m_waitGeneration;
}

void SystemStateMachine::waitTimedInput(int timeoutMs, qint64 defaultValue, bool /*oneInput*/,
                                        const QString& timeupMessage) {
    m_waitPreservesResult = false;
    const auto wait = ++m_waitGeneration;
    m_state->setExecState(ExecState::WaitInput);
    if (timeoutMs > 0) {
        // [qdbug] C# 原版全量：TINPUT 超时交付**缺省值**（此前恒为 0）
        armTimedWait(timeoutMs, [this, wait, defaultValue, timeupMessage]() {
            if (wait != m_waitGeneration) return;
            // C# endTimer prints the request's message before echoing its default.
            if (m_host.printSingleLine)
                m_host.printSingleLine(timeupMessage);
            // C# endTimer -> RunEmueraProgram("") -> Print(default), before DoScript.
            emit timedInputCommitted(QString::number(defaultValue));
            deliverInputValues({defaultValue});
        });
    }
}

// TWAIT 时间[, 0]：限时任意键等待（C# InputType.EnterKey + Timelimit）；
//   到点自动继续；点击/回车可提前结束（skip!=0 的纯计时路径走 awaitDelay）
void SystemStateMachine::waitTimedAnyKey(int timeoutMs) {
    m_waitPreservesResult = true;
    const auto wait = ++m_waitGeneration;
    m_state->setExecState(ExecState::WaitInput);
    if (timeoutMs > 0) {
        armTimedWait(timeoutMs, [this, wait]() {
            if (wait == m_waitGeneration) resume(0);
        });
    }
}

// TINPUTS：限时字符串输入；超时没输入则 RESULTS = 缺省字符串并继续
//（RESULTS 全局，C# VariableData.cs:202）
void SystemStateMachine::waitTimedStringInput(int timeoutMs, const QString& defaultValue,
                                             bool /*oneInput*/, const QString& timeupMessage) {
    m_waitPreservesResult = false;
    const auto wait = ++m_waitGeneration;
    m_state->setExecState(ExecState::WaitInput);
    if (timeoutMs > 0) {
        armTimedWait(timeoutMs, [this, wait, defaultValue, timeupMessage]() {
            if (wait != m_waitGeneration) return;
            // C# endTimer prints the request's message before echoing its default.
            if (m_host.printSingleLine)
                m_host.printSingleLine(timeupMessage);
            emit timedInputCommitted(defaultValue);
            resumeString(defaultValue);
        });
    }
}

void SystemStateMachine::prioritizeInputContinuation() {
    // Accepted user input gets one bounded slice without waiting for display
    // backpressure or a previously queued duty-quota timer. Never run inline.
    m_interactiveSlice = true;
    m_pumpScheduled = false;
    schedulePump();
}

void SystemStateMachine::schedulePump() {
    if (m_pumpScheduled) return;
    m_pumpScheduled = true;
    const auto generation = m_runGeneration;
    const auto ticket = ++m_pumpTicket;
    const qint64 remaining = m_pacingEnabled && m_workClock.isValid()
        ? qMax(qint64{0}, m_nextWorkNs - m_workClock.nsecsElapsed()) : 0;
    using namespace std::chrono;
    const auto delay = m_interactiveSlice ? milliseconds{0} : ceil<milliseconds>(nanoseconds(qMax(remaining,
        m_outputBackpressure && m_outputBackpressure() ? 2 * kNsPerMs : qint64{0})));
    QTimer::singleShot(delay, Qt::PreciseTimer, this, [this, generation, ticket] {
        if (generation != m_runGeneration || ticket != m_pumpTicket) return;
        m_pumpScheduled = false;
        if (m_state->isRunning()) pump();
    });
}

ExecState SystemStateMachine::pump() {
    initialize();
    if (m_pumpActive) {
        // Resume callbacks can arrive while the current pump is emitting input
        // signals. Defer one continuation until the owner pump has unwound.
        schedulePump();
        return m_state->getExecState();
    }
    const bool interactive = std::exchange(m_interactiveSlice, false);
    if (!interactive && m_outputBackpressure && m_outputBackpressure()) {
        schedulePump();
        return m_state->getExecState();
    }
    if (m_pacingEnabled) {
        if (!m_workClock.isValid()) m_workClock.start();
        if (!interactive && m_workClock.nsecsElapsed() < m_nextWorkNs) {
            schedulePump();
            return m_state->getExecState();
        }
    }
    m_pumpActive = true;
    int guard = 0;
    const qint64 sliceStart = m_pacingEnabled ? m_workClock.nsecsElapsed() : 0;
    const auto elapsedNs = [this, sliceStart] { return m_workClock.nsecsElapsed() - sliceStart; };
    const auto completeSlice = [this, sliceStart, elapsedNs, interactive] {
        if (m_pacingEnabled && m_workClock.isValid()) {
            m_sliceTiming.observe(elapsedNs());
            // 45 ms of execution per 100 ms of wall clock, spread over short
            // slices. Idle time cannot accumulate an arbitrarily long burst.
            m_nextWorkNs = sliceStart + elapsedNs() * 100 / kWorkPercent;
        }
        m_pumpActive = false;
        if (interactive && m_interactiveSliceFinished) m_interactiveSliceFinished();
    };
    for (;;) {
        if (!m_state->isRunning()) break;
        if (m_pacingEnabled && elapsedNs() >= kSliceMs * kNsPerMs) break;
        if (++guard > kMaxPumpIterations) {
            emit errorOccurred(QCoreApplication::translate("ExecutionWarnings", "系统状态机似乎进入了无限循环"));
            m_state->setErrorState();
            break;
        }

        if (!m_atFloor) {
            // ---- 脚本层：跑到挂起或回到帧底 ----
            if (!m_runner) {
                m_atFloor = true;
            } else {
                if (m_pacingEnabled) {
                    const int remainingMs = static_cast<int>(kSliceMs - elapsedNs() / kNsPerMs);
                    m_runner->runSlice(kSliceInstructions, remainingMs);
                } else {
                    m_runner->runToCompletion();
                }
                if (m_pacingEnabled && m_state->isRunning()) break;
                // QUIT：彻底结束（不能被当成「脚本回到底层」而重启标题）
                if (m_state->quitRequested()) {
                    completeSlice();
                    // QUIT_AND_RESTART / FORCE_QUIT_AND_RESTART（EE v11）：
                    // 重启标志在 → 通知 EraEngine 重载（等价 C# Reboot）
                    if (m_state->restartRequested())
                        emit restartRequestedByScript();
                    else
                        emit quitRequestedByScript();
                    return m_state->getExecState();
                }
                const ExecState st = m_state->getExecState();
                if (st == ExecState::WaitInput || st == ExecState::WaitSystemInput
                    || st == ExecState::Error) {
                    break;
                }
                // Halt = 脚本函数返回 / 脚本执行到帧底 → 回到系统层继续驱动
                m_atFloor = true;
                m_state->setExecState(ExecState::Continue);
            }
        }

        if (m_state->quitRequested()) {
            completeSlice();
            if (m_state->restartRequested())
                emit restartRequestedByScript();
            else
                emit quitRequestedByScript();
            return m_state->getExecState();
        }
        if (!m_state->isRunning()) {
            break;
        }

        if (m_pacingEnabled && elapsedNs() >= kSliceMs * kNsPerMs) break;

        // ---- 系统层 ----
        // 1) BEGIN 已请求：切换状态（C# Return() 里 functionList 见底时调用 Begin()）
        if (m_state->getBeginType() != BeginType::NONE) {
            m_state->beginFromType();
        }

        // 2) 事件函数返回后：若还有同名函数就继续跑，不进入状态处理器
        if (advanceEventCall()) {
            m_atFloor = false;
            continue;
        }

        // 3) 运行当前状态的处理函数
        const SystemStateCode before = m_state->getSystemState();
        const int depthBefore = m_table ? m_table->depth() : 0;
        const auto inputBefore = m_inputDeliveryCount;
        runSystemProc();
        emit stateAdvanced(m_state->getSystemState());

        // 3b) EE FLOWINPUT forceSkip/canSkip：setWaitInput 已把缺省值交付给内部
        // systemResult（未挂起）。重跑本状态处理器一次，让它像「输入已到达」
        // 那样推进 —— 对齐 C# 输入层「缺省即返回」后系统层继续跑的行为。
        // （状态处理器多数会在 setWaitInput 之后 setState，下一圈自然处理；
        //   少数「非法值重来」路径原地重试，靠这一支避免被当成停滞。）
        if (m_inputDeliveredImmediately) {
            m_inputDeliveredImmediately = false;
            m_state->setExecState(ExecState::Continue);
            continue;
        }

        if (!m_state->isRunning()) {
            break;   // 处理函数请求了系统输入
        }
        // 恢复备份现场后先继续脚本，不能再进入旧系统状态处理器。
        if (!m_atFloor) {
            continue;
        }
        if (m_table && m_table->depth() > depthBefore) {
            m_atFloor = false;   // 处理函数调用了脚本函数
            continue;
        }
        if (m_state->getSystemState() != before) {
            continue;   // 状态推进：继续处理下一个状态
        }
        // A synchronous reply to a retry is progress even in the same state.
        if (m_inputDeliveryCount != inputBefore) continue;
        // 既没调用脚本、也没切换状态、也没挂起 —— 视为停滞（C# 会死循环）
        emit errorOccurred(QCoreApplication::translate("ExecutionWarnings", "系统状态 %1 没有产生任何进展").arg(stateName(before)));
        m_state->setErrorState();
        break;
    }

    completeSlice();
    if (m_pacingEnabled && m_state->isRunning()) schedulePump();
    return m_state->getExecState();
}

void SystemStateMachine::runSystemProc() {
    initialize();
    const SystemStateCode state = m_state->getSystemState();
    const auto it = m_handlers.constFind(state);
    if (it == m_handlers.constEnd()) {
        emit errorOccurred(QCoreApplication::translate("ExecutionWarnings", "未定义的系统状态 %1").arg(stateName(state)));
        m_state->setErrorState();
        return;
    }
    it.value()();
}

// ---------------------------------------------------------------------------
// 状态处理器（逐条对齐 C# Process.SystemProc.cs）
// ---------------------------------------------------------------------------

void SystemStateMachine::beginTitle() {
    // 连续调教命令处理中的状态若被带到这里，先清掉
    if (m_isCTrain && clearCommands()) {
        return;
    }
    m_skipPrint = false;

    // 标准标题画面由 QML 渲染：先无条件收掉（自定义 @SYSTEM_TITLE / 重新进标题
    // 都会先关，再由下面的分支决定是否重新翻开）。
    if (m_host.setDefaultTitleVisible) m_host.setDefaultTitleVisible(false);
    m_defaultTitleShown = false;

    // @SYSTEM_TITLE 存在则用自定义标题画面（对齐 C# callFunction("SYSTEM_TITLE", false, false)）
    if (callFunction(QStringLiteral("SYSTEM_TITLE"), false, false)) {
        setState(SystemStateCode::Normal);
        return;
    }

    // 标准标题画面：不再由 C++ 往控制台打印，而是翻开开关交给 QML 画
    // （标题/版本/作者/年份/说明 + [0]/[1] 菜单）。输入仍走同一套 openingInput()，
    // QML 点菜单 -> EraEngine::chooseTitle -> provideInput。无 GUI 的宿主
    // （setDefaultTitleVisible 为空）行为与旧版一致：只进入等待输入。
    if (m_host.setDefaultTitleVisible) m_host.setDefaultTitleVisible(true);
    m_defaultTitleShown = true;
    openingInput();
}

void SystemStateMachine::openingInput() {
    setWaitInput();
    setState(SystemStateCode::Openning);
}

void SystemStateMachine::endOpenning() {
    if (m_systemResult == 0) {
        // [0] 从头开始
        if (m_host.resetData) m_host.resetData();
        if (m_host.addCharacterFromCsvNo) m_host.addCharacterFromCsvNo(0);
        const int def = m_host.defaultCharacter ? m_host.defaultCharacter() : 0;
        if (def > 0 && m_host.addCharacterFromCsvNo) m_host.addCharacterFromCsvNo(def);
        if (m_host.printBar) m_host.printBar();
        if (m_host.newLine) m_host.newLine();
        beginFirst();
    } else if (m_systemResult == 1) {
        if (callFunction(QStringLiteral("TITLE_LOADGAME"), false, false)) {
            setState(SystemStateCode::Openning_TitleLoadgame);
        } else {
            beginLoadGameOpening();
        }
    } else {
        // 输入非法：重画选项，要求重新选择
        deleteLines(1);
        printTemporary(QStringLiteral("无效的值"));
        // 标准标题由 QML 画：非法输入后把标题界面再翻开（用户重新点菜单）。
        if (m_defaultTitleShown && m_host.setDefaultTitleVisible)
            m_host.setDefaultTitleVisible(true);
        openingInput();
    }
}

void SystemStateMachine::beginFirst() {
    setState(SystemStateCode::Normal);
    if (m_isCTrain && clearCommands()) {
        return;
    }
    m_skipPrint = false;
    callFunction(QStringLiteral("EVENTFIRST"), true, true);
}

void SystemStateMachine::endTitleLoadgame() {
    beginTitle();
}

void SystemStateMachine::beginTrain() {
    // C# beginTrain() 的第一件事：vEvaluator.UpdateInBeginTrain()。
    // 复位 ASSIPLAY/PREVCOM/**NEXTCOM**/TFLAG/TSTR + 全角色 GOTJUEL/TEQUIP/
    // EX/STAIN/PALAM/SOURCE/TCVAR。少了它 NEXTCOM 会保持容器初值 0，
    // endCallEventTrain 的「NEXTCOM >= 0 → 自动执行该调教指令」恒真，
    // 起床会直接跳进 COM0（跳过 @SHOW_STATUS/@SHOW_USERCOM 行动菜单）。
    if (m_storage) m_storage->updateInBeginTrain();
    setState(SystemStateCode::Train_CallEventTrain);
    if (!callFunction(QStringLiteral("EVENTTRAIN"), false, true)) {
        endCallEventTrain();
    }
}

void SystemStateMachine::endCallEventTrain() {
    const qint64 next = m_storage ? m_storage->getNextcom(0) : 0;
    if (next >= 0) {
        setState(SystemStateCode::Train_CallEventCom);
        if (m_storage) {
            m_storage->setSelectcom(0, next);
            m_storage->setNextcom(0, 0);
        }
        callEventCom();
        return;
    }

    if (m_isCTrain) {
        m_skipPrint = true;
    }
    callFunction(QStringLiteral("SHOW_STATUS"), true, false);
    setState(SystemStateCode::Train_CallShowStatus);
}

void SystemStateMachine::endCallShowStatus() {
    setState(SystemStateCode::Train_CallComAbleXX);
    m_lastCalledComable = -1;
    m_lastAddCom = -1;
    m_printComCount = 0;
    for (int& v : m_comAble) v = -1;
    endCallComAbleXX();
}

void SystemStateMachine::endCallComAbleXX() {
    // 上一轮 @COM_ABLExx 返回：RESULT != 0 才追加为可选项
    if (m_lastCalledComable >= 0 && m_lastCalledComable < m_trainNames.size()
        && !m_trainNames.at(m_lastCalledComable).isEmpty()) {
        m_lastAddCom++;
        const qint64 result = m_storage ? m_storage->getResult(0) : 0;
        if (result != 0) {
            if (m_lastAddCom >= 0 && m_lastAddCom < m_comAble.size()) {
                m_comAble[m_lastAddCom] = m_lastCalledComable;
            }
            if (!m_isCTrain) {
                printCn(comString(m_lastCalledComable, m_lastAddCom), true);
                m_printComCount++;
                const int per = intConfig(m_host.printCPerLine, 0);
                if (per > 0 && m_printComCount % per == 0) flushOut();
            }
            refresh();
        }
    }

    // 继续查找下一个有定义的 @COM_ABLExx
    while (++m_lastCalledComable < m_trainNames.size()) {
        if (m_trainNames.at(m_lastCalledComable).isEmpty()) {
            continue;
        }
        const QString comName = QStringLiteral("COM_ABLE%1").arg(m_lastCalledComable);
        if (!callFunction(comName, false, false)) {
            m_lastAddCom++;
            if (intConfig(m_host.comAbleDefault, 0) == 0) {
                continue;
            }
            if (m_lastAddCom >= 0 && m_lastAddCom < m_comAble.size()) {
                m_comAble[m_lastAddCom] = m_lastCalledComable;
            }
            if (!m_isCTrain) {
                printCn(comString(m_lastCalledComable, m_lastAddCom), true);
                m_printComCount++;
                const int per = intConfig(m_host.printCPerLine, 0);
                if (per > 0 && m_printComCount % per == 0) flushOut();
            }
            continue;
        }
        refresh();
        return;
    }

    if (m_lastCalledComable >= m_trainNames.size()) {
        // 诊断（默认关，QT_LOGGING_RULES="era.trace.debug=true" 打开）：
        // 本次扫描判定的「可用指令」数量 + 显示号/原始号的错位情况。
        if (eraTrace().isDebugEnabled()) {
            int able = 0;
            QStringList shown;
            for (int i = 0; i < m_comAble.size(); ++i) {
                if (m_comAble.at(i) < 0) continue;
                ++able;
                if (m_comAble.at(i) != i) shown << QStringLiteral("%1->%2").arg(i).arg(m_comAble.at(i));
            }
            qCDebug(eraTrace).noquote() << "[comable] 可用" << able
                                        << "显示号!=原始号" << shown.join(QLatin1Char(' '));
        }
        setState(SystemStateCode::Train_CallShowUserCom);
        flushOut();
        refresh();
        callFunction(QStringLiteral("SHOW_USERCOM"), true, false);
    }
}

void SystemStateMachine::endCallShowUserCom() {
    if (m_skipPrint) {
        m_skipPrint = false;
    }
    // C# vEvaluator.UpdateAfterShowUsercom()：UP/DOWN/LOSEBASE + 角色 DOWNBASE/CUP/CDOWN 归零
    if (m_storage) m_storage->updateAfterShowUsercom();
    if (!m_isCTrain) {
        setWaitInput();
        setState(SystemStateCode::Train_WaitInput);
    } else if (m_count < m_coms.size()) {
        m_systemResult = m_coms.at(m_count);
        m_count++;
        trainWaitInput();
    }
}

void SystemStateMachine::trainWaitInput() {
    int selectCom = -1;
    if (!m_isCTrain) {
        if (m_systemResult >= 0 && m_systemResult < m_comAble.size()) {
            selectCom = m_comAble.at(m_systemResult);
        }
        // ---- 「显示号未命中」时不在这里兜底执行 @COM{原始号} ----
        //
        // 曾有一版在这里「按原始号补一次 @COM_ABLE 探测，命中就直接 callEventCom()」，
        // 用来救 eraTW 的原始号菜单（`%TRAINNAME:LOCAL%[{LOCAL,3}]`）。但那条路会
        // **绕过 eraTW 自己的 @USERCOM**，而 @USERCOM 才是它做「指令号备档」的地方：
        //     SELECTCOM = RESULT ; TFLAG:3 = SELECTCOM ; DOTRAIN 999
        // eraTW 紧接着在 @SOURCE_CHECK 里 `SELECTCOM = TFLAG:3` 把指令号复原，再由
        // SOURCE_CALLCOM（SOURCE.ERB:93 CALL CALL_COM → TRYCALLFORM COM{SELECTCOM}）
        // 真正调用 @COM{号}。绕过后 TFLAG:3 还是 0，@SOURCE_CHECK 就把 SELECTCOM
        // 清成 0，于是 CALL_COM 跑的是 @COM0（愛撫）、口上也是 MESSAGE_COM0 ——
        // 表现成「点休憩[403]，结果弹出愛撫的文本」（且命令被二次执行）。
        //
        // C# 的口径就是：comAble 未命中 -> RESULT = systemResult，转
        // Train_CallEventComEnd 调 @USERCOM（见下面 else 分支）。eraTW 依赖这条
        // 链完成选号/复原/执行，所以这里不再插手。
    } else {
        for (int i = 0; i < m_comAble.size(); ++i) {
            if (m_comAble.at(i) == m_systemResult) {
                selectCom = static_cast<int>(m_systemResult);
            }
        }
        printLine(QStringLiteral("<连续执行指令：%1/%2>").arg(m_count).arg(m_coms.size()));
    }

    if (selectCom >= 0) {
        if (m_storage) m_storage->setSelectcom(0, selectCom);
        callEventCom();
    } else {
        // 落到 @USERCOM 兜底（eraTW 用它做「指令不可用」的提示/重画）
        qCDebug(eraTrace).noquote()
            << "[trainwait] 显示号未命中 -> @USERCOM, systemResult" << m_systemResult
            << "comAble[in]=" << (m_systemResult >= 0 && m_systemResult < m_comAble.size()
                                      ? m_comAble.at(static_cast<int>(m_systemResult)) : -999)
            << "comAbleSize" << m_comAble.size();
        if (m_isCTrain) {
            printLine(QStringLiteral("无法执行指令"));
        }
        if (m_storage) {
            m_storage->setResult(0, m_systemResult);
            m_storage->setSystemVariable(QStringLiteral("RESULT"), 0, m_systemResult);
        }
        setState(SystemStateCode::Train_CallEventComEnd);
        callFunction(QStringLiteral("USERCOM"), true, false);
    }
}

void SystemStateMachine::callEventCom() {
    // C# vEvaluator.UpdateAfterInputCom()：各角色 NOWEX 归零（选定指令即将执行前）
    if (m_storage) m_storage->updateAfterInputCom();
    setState(SystemStateCode::Train_CallEventCom);
    if (!callFunction(QStringLiteral("EVENTCOM"), false, true)) {
        endEventCom();
    }
}

void SystemStateMachine::doTrain() {
    // C# Process.SystemProc.cs doTrain()：
    //   UpdateAfterShowUsercom(); SELECTCOM = doTrainSelectCom; callEventCom();
    if (m_storage) m_storage->updateAfterShowUsercom();
    if (m_storage) m_storage->setSelectcom(0, m_doTrainSelectCom);
    callEventCom();
}

void SystemStateMachine::endEventCom() {
    const qint64 selectCom = m_storage ? m_storage->getSelectcom(0) : 0;
    const QString comName = QStringLiteral("COM%1").arg(selectCom);
    setState(SystemStateCode::Train_CallComXX);
    callFunction(comName, true, false);
}

void SystemStateMachine::endCallComXX() {
    const qint64 result = m_storage ? m_storage->getResult(0) : 0;
    if (result == 0) {
        endCallEventComEnd();
    } else {
        setState(SystemStateCode::Train_CallSourceCheck);
        callFunction(QStringLiteral("SOURCE_CHECK"), true, false);
    }
}

void SystemStateMachine::endCallSourceCheck() {
    // C# resets every character SOURCE before EVENTCOMEND, not before SOURCE_CHECK.
    if (m_storage) m_storage->updateAfterSourceCheck();
    setState(SystemStateCode::Train_CallEventComEnd);
    m_needWaitToEventComEnd = true;
    if (!callFunction(QStringLiteral("EVENTCOMEND"), false, true)) {
        endCallEventComEnd();
    }
}

void SystemStateMachine::endCallEventComEnd() {
    if (boolConfig(m_host.lastLineIsTemporary, false) && !m_isCTrain && m_needCheck) {
        if (boolConfig(m_host.lastLineIsEmpty, false)) {
            deleteLines(2);
            printTemporary(QStringLiteral("无效的值"));
        }
        endCallShowUserCom();
        return;
    }

    if (m_isCTrain && m_count == m_coms.size()) {
        m_isCTrain = false;
        m_skipPrint = false;
        m_coms.clear();
        m_count = 0;
        if (callFunction(QStringLiteral("CALLTRAINEND"), false, false)) {
            m_needCheck = false;
            return;
        }
    }
    m_needCheck = true;
    if (m_needWaitToEventComEnd) {
        setWait();
    }
    m_needWaitToEventComEnd = false;
    endCallEventTrain();
}

void SystemStateMachine::beginAfterTrain() {
    if (m_isCTrain && clearCommands()) {
        return;
    }
    m_skipPrint = false;
    setState(SystemStateCode::Normal);
    callFunction(QStringLiteral("EVENTEND"), true, true);
}

void SystemStateMachine::beginAblup() {
    if (m_isCTrain && clearCommands()) {
        return;
    }
    m_skipPrint = false;
    setState(SystemStateCode::Ablup_CallShowJuel);
    callFunction(QStringLiteral("SHOW_JUEL"), true, false);
}

void SystemStateMachine::endCallShowJuel() {
    setState(SystemStateCode::Ablup_CallShowAblupSelect);
    callFunction(QStringLiteral("SHOW_ABLUP_SELECT"), true, false);
}

void SystemStateMachine::endCallShowAblupSelect() {
    setWaitInput();
    setState(SystemStateCode::Ablup_WaitInput);
}

void SystemStateMachine::ablupWaitInput() {
    // 未定义 @ABLUPxx 也允许 ABLUP（否则 [99] 反发刻印之类做不了）
    if (m_systemResult >= 0 && m_systemResult < 100) {
        setState(SystemStateCode::Ablup_CallAblupXX);
        const QString ablName = QStringLiteral("ABLUP%1").arg(m_systemResult);
        if (!callFunction(ablName, false, false)) {
            deleteLines(1);
            printTemporary(QStringLiteral("无效的值"));
            endCallShowAblupSelect();
        }
    } else {
        if (m_storage) {
            m_storage->setResult(0, m_systemResult);
            m_storage->setSystemVariable(QStringLiteral("RESULT"), 0, m_systemResult);
        }
        setState(SystemStateCode::Ablup_CallAblupXX);
        callFunction(QStringLiteral("USERABLUP"), true, false);
    }
}

void SystemStateMachine::endCallAblupXX() {
    if (boolConfig(m_host.lastLineIsTemporary, false)) {
        if (boolConfig(m_host.lastLineIsEmpty, false)) {
            deleteLines(2);
            printTemporary(QStringLiteral("无效的值"));
        }
        endCallShowAblupSelect();
    } else {
        beginAblup();
    }
}

void SystemStateMachine::beginTurnend() {
    if (m_isCTrain && clearCommands()) {
        return;
    }
    m_skipPrint = false;
    callFunction(QStringLiteral("EVENTTURNEND"), true, true);
    setState(SystemStateCode::Normal);
}

void SystemStateMachine::beginShop() {
    if (m_isCTrain && clearCommands()) {
        return;
    }
    m_skipPrint = false;
    setState(SystemStateCode::Shop_CallEventShop);
    if (!callFunction(QStringLiteral("EVENTSHOP"), false, true)) {
        endCallEventShop();
    }
}

void SystemStateMachine::endCallEventShop() {
    m_saveTarget = -1;
    if (boolConfig(m_host.autoSave, false) && m_state->calledWhenNormal()) {
        beginAutoSave();
    } else {
        setState(SystemStateCode::AutoSave_Skipped);
        endAutoSaveCallSaveInfo();
    }
}

void SystemStateMachine::beginAutoSave() {
    if (callFunction(QStringLiteral("SYSTEM_AUTOSAVE"), false, false)) {
        setState(SystemStateCode::AutoSave_CallUniqueAutosave);
        return;
    }
    m_saveTarget = kAutoSaveIndex;
    setState(SystemStateCode::AutoSave_CallSaveInfo);
    if (!callFunction(QStringLiteral("SAVEINFO"), false, false)) {
        endAutoSaveCallSaveInfo();
    }
}

void SystemStateMachine::endAutoSaveCallSaveInfo() {
    if (m_saveTarget == kAutoSaveIndex) {
        const QString text = startDateText();
        if (!(m_host.saveTo && m_host.saveTo(m_saveTarget, text))) {
            printErrorLine(QStringLiteral("自动存档时发生意外错误"));
            printErrorLine(QStringLiteral("跳过自动存档"));
            if (m_host.readAnyKey) m_host.readAnyKey();
        }
    }
    endAutoSave();
}

void SystemStateMachine::endAutoSave() {
    if (m_state->isBegun()) {
        m_state->beginFromType();
        return;
    }
    setState(SystemStateCode::Shop_CallShowShop);
    callFunction(QStringLiteral("SHOW_SHOP"), true, false);
}

void SystemStateMachine::endCallShowShop() {
    setWaitInput();
    setState(SystemStateCode::Shop_WaitInput);
}

void SystemStateMachine::shopWaitInput() {
    const int maxItem = intConfig(m_host.maxShopItem, 0);
    if (m_systemResult >= 0 && m_systemResult < maxItem) {
        if (m_host.itemSales && m_host.itemSales(static_cast<int>(m_systemResult))) {
            if (m_host.buyItem && m_host.buyItem(static_cast<int>(m_systemResult))) {
                setState(SystemStateCode::Shop_CallEventBuy);
                if (!callFunction(QStringLiteral("EVENTBUY"), false, true)) {
                    endCallEventBuy();
                }
                return;
            }
            deleteLines(1);
            printTemporary(QStringLiteral("钱不够。"));
        } else {
            deleteLines(1);
            printTemporary(QStringLiteral("没有卖。"));
        }
        endCallShowShop();
        return;
    }
    if (m_storage) {
        m_storage->setResult(0, m_systemResult);
        m_storage->setSystemVariable(QStringLiteral("RESULT"), 0, m_systemResult);
    }
    callFunction(QStringLiteral("USERSHOP"), true, false);
    setState(SystemStateCode::Shop_CallEventBuy);
}

void SystemStateMachine::endCallEventBuy() {
    if (boolConfig(m_host.lastLineIsTemporary, false)) {
        if (boolConfig(m_host.lastLineIsEmpty, false)) {
            deleteLines(2);
            printTemporary(QStringLiteral("无效的值"));
        }
        endCallShowShop();
    } else {
        endAutoSave();
    }
}

void SystemStateMachine::beginDataLoaded() {
    setState(SystemStateCode::LoadData_CallSystemLoad);
    if (!callFunction(QStringLiteral("SYSTEM_LOADEND"), false, false)) {
        endSystemLoad();
    }
}

void SystemStateMachine::endSystemLoad() {
    setState(SystemStateCode::LoadData_CallEventLoad);
    if (!callFunction(QStringLiteral("EVENTLOAD"), false, true)) {
        endAutoSave();
    }
}

void SystemStateMachine::endEventLoad() {
    endAutoSave();
}

void SystemStateMachine::beginSaveGame() {
    printLine(QStringLiteral("要保存到第几号？"));
    setState(SystemStateCode::SaveGame_Begin);
    printSaveDataText();
}

void SystemStateMachine::beginLoadGame() {
    printLine(QStringLiteral("要读取第几号？"));
    setState(SystemStateCode::LoadGame_Begin);
    printSaveDataText();
}

void SystemStateMachine::beginLoadGameOpening() {
    printLine(QStringLiteral("要读取第几号？"));
    setState(SystemStateCode::LoadGameOpenning_Begin);
    printSaveDataText();
}

bool SystemStateMachine::writeSavedataTextFrom(int index) {
    if (!m_host.checkData) {
        return false;
    }
    QString message;
    const bool ok = m_host.checkData(index, &message);
    if (!message.isEmpty()) {
        if (m_host.print) m_host.print(message);
        if (m_host.newLine) m_host.newLine();
    }
    return ok;
}

void SystemStateMachine::printSaveDataText() {
    if (m_isFirstTime) {
        m_isFirstTime = false;
        m_dataIsAvailable = QList<bool>(saveDataNos() + 1, false);
    }
    if (m_dataIsAvailable.isEmpty()) {
        m_dataIsAvailable = QList<bool>(saveDataNos() + 1, false);
    }

    const int total = m_dataIsAvailable.size();
    for (int i = 0; i < m_page; ++i) {
        flushOut();
        printLine(QStringLiteral("[%1] 显示存档数据%2～%3")
                      .arg(i * 20, 2).arg(i * 20, 2).arg(i * 20 + 19, 2));
    }
    for (int i = 0; i < 20; ++i) {
        const int dataNo = m_page * 20 + i;
        if (dataNo == total - 1) break;
        m_dataIsAvailable[dataNo] = false;
        flushOut();
        printCn(QStringLiteral("[%1] ").arg(dataNo, 2), false);
        if (!writeSavedataTextFrom(dataNo)) continue;
        m_dataIsAvailable[dataNo] = true;
    }
    for (int i = m_page; i < (total - 2) / 20; ++i) {
        flushOut();
        printLine(QStringLiteral("[%1] 显示存档数据%2～%3")
                      .arg((i + 1) * 20, 2).arg((i + 1) * 20, 2).arg((i + 1) * 20 + 19, 2));
    }

    // 自动存档单独处理（显示顺序）
    m_dataIsAvailable[total - 1] = false;
    if (m_state->getSystemState() != SystemStateCode::SaveGame_Begin) {
        flushOut();
        printCn(QStringLiteral("[%1] ").arg(kAutoSaveIndex, 2), false);
        if (writeSavedataTextFrom(kAutoSaveIndex)) {
            m_dataIsAvailable[total - 1] = true;
        }
    }
    refresh();
    printLine(QStringLiteral("[100] 返回"));

    setWaitInput();
    if (m_state->getSystemState() == SystemStateCode::SaveGame_Begin) {
        setState(SystemStateCode::SaveGame_WaitInput);
    } else if (m_state->getSystemState() == SystemStateCode::LoadGame_Begin) {
        setState(SystemStateCode::LoadGame_WaitInput);
    } else {
        setState(SystemStateCode::LoadGameOpenning_WaitInput);
    }
}

void SystemStateMachine::saveGameWaitInput() {
    const int total = m_dataIsAvailable.size();
    if (m_systemResult == 100) {
        // 取消：回到上一个状态
        loadPrevState();
        return;
    }
    if ((m_systemResult / 20) != m_page && m_systemResult != kAutoSaveIndex
        && m_systemResult >= 0 && m_systemResult < total - 1) {
        m_page = static_cast<int>(m_systemResult / 20);
        setState(SystemStateCode::SaveGame_Begin);
        printSaveDataText();
        return;
    }

    bool available = false;
    if (m_systemResult >= 0 && m_systemResult < total - 1) {
        available = m_dataIsAvailable.at(m_systemResult);
    } else {
        deleteLines(1);
        printTemporary(QStringLiteral("无效的值"));
        setWaitInput();
        return;
    }
    m_saveTarget = static_cast<int>(m_systemResult);
    if (available) {
        printLine(QStringLiteral("已存在数据，是否覆盖？"));
        printCn(QStringLiteral("[0] 是"), false);
        printCn(QStringLiteral("[1] 否"), false);
        setWaitInput();
        setState(SystemStateCode::SaveGame_WaitInputOverwrite);
        return;
    }
    m_systemResult = 0;
    saveGameWaitInputOverwrite();
}

void SystemStateMachine::saveGameWaitInputOverwrite() {
    if (m_systemResult == 1) {          // 否
        beginSaveGame();
        return;
    }
    if (m_systemResult != 0) {          // 非法输入
        deleteLines(1);
        printTemporary(QStringLiteral("无效的值"));
        setWaitInput();
        return;
    }
    setState(SystemStateCode::SaveGame_CallSaveInfo);
    if (!callFunction(QStringLiteral("SAVEINFO"), false, false)) {
        endCallSaveInfo();
    }
}

void SystemStateMachine::endCallSaveInfo() {
    const QString text = startDateText();
    if (!(m_host.saveTo && m_host.saveTo(m_saveTarget, text))) {
        printErrorLine(QStringLiteral("保存时发生意外错误"));
        if (m_host.readAnyKey) m_host.readAnyKey();
    }
    loadPrevState();
}

void SystemStateMachine::loadGameWaitInput() {
    const int total = m_dataIsAvailable.size();
    if (m_systemResult == 100) {
        if (m_state->getSystemState() == SystemStateCode::LoadGameOpenning_WaitInput) {
            beginTitle();
        } else {
            loadPrevState();
        }
        return;
    }
    if ((m_systemResult / 20) != m_page && m_systemResult != kAutoSaveIndex
        && m_systemResult >= 0 && m_systemResult < total - 1) {
        m_page = static_cast<int>(m_systemResult / 20);
        setState(m_state->getSystemState() == SystemStateCode::LoadGameOpenning_WaitInput
                     ? SystemStateCode::LoadGameOpenning_Begin
                     : SystemStateCode::LoadGame_Begin);
        printSaveDataText();
        return;
    }

    bool available = false;
    if (m_systemResult >= 0 && m_systemResult < total - 1) {
        available = m_dataIsAvailable.at(m_systemResult);
    } else if (m_systemResult == kAutoSaveIndex) {
        available = m_dataIsAvailable.value(total - 1, false);
    } else {
        deleteLines(1);
        printTemporary(QStringLiteral("无效的值"));
        setWaitInput();
        return;
    }

    if (!available) {
        printLine(QString::number(m_systemResult));
        printErrorLine(QStringLiteral("没有数据"));
        if (m_state->getSystemState() == SystemStateCode::LoadGameOpenning_WaitInput) {
            beginLoadGameOpening();
        } else {
            beginLoadGame();
        }
        return;
    }

    if (!(m_host.loadFrom && m_host.loadFrom(static_cast<int>(m_systemResult)))) {
        emit errorOccurred(QCoreApplication::translate("ExecutionWarnings", "读取文件时发生意外错误"));
        m_state->setErrorState();
        return;
    }
    // 载入成功：读档前的旧调用栈一并废弃 —— C# 里备份进程被 deletePrevState
    // 丢弃，载入后的游戏从 EVENTLOAD 起走全新流程；残留旧帧（如标题循环）
    // 若不清掉，会在 SHOW_SHOP 返回后复活（标题重画进载入后的游戏）。
    if (m_table) m_table->resetPosition();
    deletePrevState();
    // LOADGAME 与 LOADDATA 共用异步读档收尾；直接调用 beginDataLoaded()
    // 会在当前 LOADGAME 状态处理器内启动 SYSTEM_LOADEND，导致 pump
    // 跳过事件函数的首行。先排队状态，交还给下一轮系统层处理。
    dataLoaded();
}

void SystemStateMachine::endNormal() {
    emit errorOccurred(QCoreApplication::translate("ExecutionWarnings", "意外的脚本终结点"));
    m_state->setErrorState();
}

void SystemStateMachine::endReloaderb() {
    loadPrevState();
}
