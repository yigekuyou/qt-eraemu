/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef ERAENGINE_GAMEPROC_POSITION_STATE_H
#define ERAENGINE_GAMEPROC_POSITION_STATE_H

#include <QList>
#include <QString>

#include "era_parse_table.h"   // PositionState / PositionEffects / ScriptView / Frame

// ---------------------------------------------------------------------------
// 位置区：执行位置（内存空间 + IR 地址）与调用栈的**状态转移**
//
// 位置不是行号。Address = {脚本, 片段序号, NodeId}：
//   * 片段 = 一段函数的 SsaIr；序号在装载期固定（ScriptData::irFragmentKeys）。
//   * NodeId = 该 IR 的节点地址；直线前进只走节点显式的 fallthrough 边。
//
// 本文件不认识 EraParseTable、不 emit 任何信号、不认识装载阶段：
//   * 状态  = PositionState（纯数据，见 era_parse_table.h）
//   * 输入  = ScriptView（脚本表 + 标签索引）
//   * 输出  = PositionEffects（「对外要广播哪几位」的布尔集）
// 于是「跳转/调用/返回」的语义可以用无 QObject 的单元测试直接钉死。
//
// ---- 契约：失败 = 完全不动状态 ----
// 所有返回 bool 的操作在返回 false 时**不改 PositionState、不亮任何 Effects 位**。
//
// ---- 契约：emit 顺序（壳子按 Effects 逐位发，顺序写死）----
//   规范顺序：callStackChanged -> memorySpaceChanged -> positionChanged -> jumpRequested
// ---------------------------------------------------------------------------
namespace position {

// ---- 基元 ----

// 写地址。forceEmit=true 时即使地址没变也亮 positionChanged。
void setAddressInternal(PositionState& state, const Address& address, bool forceEmit, PositionEffects& fx);

void pushFrame(PositionState& state, const Frame& frame, PositionEffects& fx);
Frame popFrame(PositionState& state, PositionEffects& fx);

void switchToMemorySpace(PositionState& state, const QString& script, PositionEffects& fx);

PositionEffects reset(PositionState& state);

// ---- 公开操作 ----

void setPosition(PositionState& state, const Address& address, bool jumped, PositionEffects& fx);

// 顺序推进：读当前节点在 IR 里的显式 fallthrough 边。没有这条边 = 走到段尾
// （地址停在 ir.exitNode()，由解释器决定自然返回还是结束）。
void advance(PositionState& state, const ScriptView& view, PositionEffects& fx);

// 跳到已解析好的地址（jumpToLine 的替代：目标来自标签/结构，不是行号）。
void jumpTo(PositionState& state, const Address& target, PositionEffects& fx);

void callAddress(PositionState& state, const QString& label, const Address& target,
				 const Address& returnAddress, PositionEffects& fx);
void jumpToAddress(PositionState& state, const QString& label, const Address& target,
				   PositionEffects& fx);

// 以显式返回地址压帧（执行链同步调用用户函数时使用）。
void callAddressWithReturn(PositionState& state, const QString& label, const Address& target,
						   const Address& returnAddress, PositionEffects& fx);

// RETURN：空栈 -> false 且不动状态。
bool returnFromCall(PositionState& state, const ScriptView& view, PositionEffects& fx);

// ---- 只读查询 / 解析 ----

QString normalizeGotoLabel(QString label);

const LabelRef* firstLabel(const ScriptView& view, const QString& name, bool callableOnly,
						   const QString& onlyScript = QString());

// GOTO 的 $ 标签解析（C# LabelDictionary.GetLabelDollar(func.ParentLabelLine)）：
// 只认 $标签、只认同一函数段、只认本脚本；全序第一条 = 行号最小的一条。
// 装载期（静态绑定）与阶段检查共用；运行期走 IR 的段内符号表。
const LabelRef* firstGotoLabel(const ScriptView& view, const QString& name,
							   const QString& script, int functionSegmentLine);

// 当前执行节点的段身份（eravar::ScopeId；kGlobalScope = 顶层）。
eravar::ScopeId executionScopeId(const PositionState& state, const ScriptView& view);

}  // namespace position

#endif  // ERAENGINE_GAMEPROC_POSITION_STATE_H