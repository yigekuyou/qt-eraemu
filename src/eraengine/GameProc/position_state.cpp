/* SPDX-License-Identifier: GPL-3.0-or-later */
// ---------------------------------------------------------------------------
// position_state.cpp —— 位置区（IR 地址 + 调用栈）的状态转移
//
// 这里没有任何 emit、不持有任何 QObject、没有装载阶段：只读写 PositionState、
// 只读 ScriptView。位置是 Address（script + fragment + NodeId），
// 「顺序前进」只读 SsaIr 里当前节点的 fallthrough 边 —— 没有行号算术。
// ---------------------------------------------------------------------------
#include "position_state.h"

#include "ast/model/name_interner.h"   // eravar::internName / kGlobalScope
#include "ast/model/string_compare.h"

namespace position {

namespace {

void setNodeInternal(PositionState& state, int node, bool forceEmit, PositionEffects& fx) {
	if (node < 0) return;
	if (state.node.index() == node && !forceEmit) return;
	state.node = execution::NodeId(node);
	fx.positionChanged = true;
}

const ScriptData* findScript(const ScriptView& view, const QString& script) {
	if (!view.scripts) return nullptr;
	const auto it = view.scripts->constFind(script);
	return it == view.scripts->constEnd() ? nullptr : &it.value();
}

}  // namespace

// ---------------------------------------------------------------------------
// 基元
// ---------------------------------------------------------------------------

void setAddressInternal(PositionState& state, const Address& address, bool forceEmit, PositionEffects& fx) {
	if (!address.valid()) return;
	if (address == Address{state.script, state.fragment, state.node} && !forceEmit) return;
	state.script = address.script;
	state.fragment = address.fragment;
	state.node = address.node;
	fx.positionChanged = true;
}

void pushFrame(PositionState& state, const Frame& frame, PositionEffects& fx) {
	state.callStack.append(frame);
	fx.callStackChanged = true;
}

Frame popFrame(PositionState& state, PositionEffects& fx) {
	if (state.callStack.isEmpty()) {
		return Frame();
	}
	const Frame frame = state.callStack.takeLast();
	fx.callStackChanged = true;
	return frame;
}

void switchToMemorySpace(PositionState& state, const QString& script, PositionEffects& fx) {
	if (state.script == script || script.isEmpty()) {
		return;
	}
	state.script = script;
	fx.memorySpaceChanged = true;
}

PositionEffects reset(PositionState& state) {
	state.callStack.clear();
	state.fragment = -1;
	state.node = execution::NodeId();
	PositionEffects fx;
	fx.callStackChanged = true;
	fx.positionChanged = true;
	return fx;
}

// ---------------------------------------------------------------------------
// 公开操作
// ---------------------------------------------------------------------------

void setPosition(PositionState& state, const Address& address, bool jumped, PositionEffects& fx) {
	if (!address.valid()) return;
	if (address.script != state.script && !address.script.isEmpty()) {
		switchToMemorySpace(state, address.script, fx);
	}
	state.jumped = jumped;
	setAddressInternal(state, address, /*forceEmit=*/true, fx);
}

void advance(PositionState& state, const ScriptView& view, PositionEffects& fx) {
	// 热路径：只算节点下标，不碰 script / fragment，也不构造 Address。
	const ScriptData* data = findScript(view, state.script);
	if (!data) return;
	const int next = data->nextNode(state.fragment, state.node.index());
	if (next < 0) {
		// 当前节点没有顺序后继 = 段尾：地址停在 exitNode，由解释器自然返回。
		if (const auto* ir = data->fragmentAt(state.fragment)) {
			state.jumped = false;
			setNodeInternal(state, ir->exitNode().index(), /*forceEmit=*/false, fx);
		}
		return;
	}
	state.jumped = false;
	setNodeInternal(state, next, /*forceEmit=*/false, fx);
}

void jumpTo(PositionState& state, const Address& target, PositionEffects& fx) {
	if (!target.valid()) return;
	if (target.script != state.script) switchToMemorySpace(state, target.script, fx);
	state.jumped = true;
	setAddressInternal(state, target, /*forceEmit=*/true, fx);
	fx.jumpRequested = true;
}

void callAddress(PositionState& state, const QString& label, const Address& target,
				 const Address& returnAddress, PositionEffects& fx) {
	if (!target.valid() || !returnAddress.valid()) return;
	Frame frame(returnAddress, label, target);
	pushFrame(state, frame, fx);
	if (target.script != state.script) switchToMemorySpace(state, target.script, fx);
	state.jumped = true;
	setAddressInternal(state, target, /*forceEmit=*/true, fx);
}

void callAddressWithReturn(PositionState& state, const QString& label, const Address& target,
						   const Address& returnAddress, PositionEffects& fx) {
	callAddress(state, label, target, returnAddress, fx);
}

void jumpToAddress(PositionState& state, const QString& label, const Address& target,
				   PositionEffects& fx) {
	if (!target.valid()) return;
	if (state.callStack.isEmpty()) {
		// 顶层没有返回帧，但 JUMP 仍只查全局 @函数，不能退到 @/$ 通吃的入口。
		jumpTo(state, target, fx);
		return;
	}
	// 新帧继承当前帧的返回地址（对齐 C# IsJump + Return 的递归语义）
	const Frame current = state.callStack.last();
	pushFrame(state, Frame(current.returnAddress, label, target, /*jump=*/true), fx);
	if (target.script != state.script) switchToMemorySpace(state, target.script, fx);
	state.jumped = true;
	setAddressInternal(state, target, /*forceEmit=*/true, fx);
}

bool returnFromCall(PositionState& state, const ScriptView&, PositionEffects& fx) {
	if (state.callStack.isEmpty()) {
		return false;
	}
	const Frame frame = popFrame(state, fx);
	if (!frame.returnAddress.valid()) return false;
	if (frame.returnAddress.script != state.script)
		switchToMemorySpace(state, frame.returnAddress.script, fx);
	state.jumped = false;
	setAddressInternal(state, frame.returnAddress, /*forceEmit=*/true, fx);
	return true;
}

// ---------------------------------------------------------------------------
// 只读查询 / 解析
// ---------------------------------------------------------------------------

const LabelRef* firstLabel(const ScriptView& view, const QString& name, bool callableOnly,
						   const QString& onlyScript) {
	if (!view.labelIndex) return nullptr;
	const bool ignoreFunctions = !view.variables || view.variables->ignoreFunctionCase();
	const bool ignoreGoto = !view.variables || view.variables->ignoreIdentifierCase();
	const QString functionKey = ignoreFunctions ? name.toUpper() : name;
	const QString gotoKey = ignoreGoto == ignoreFunctions ? functionKey : (ignoreGoto ? name.toUpper() : name);
	const auto find = [&](const QString& key, bool functions, bool jumps) -> const LabelRef* {
		const auto it = view.labelIndex->constFind(key);
		if (it == view.labelIndex->constEnd()) return nullptr;
		for (const LabelRef& ref : it.value()) {
			if (ref.isFunction ? !functions : !jumps) continue;
			if (!onlyScript.isEmpty() && !erastring::equal(ref.script, onlyScript)) continue;
			return &ref;
		}
		return nullptr;
	};
	if (callableOnly || functionKey == gotoKey) return find(functionKey, true, !callableOnly);
	const LabelRef* function = find(functionKey, true, false);
	const LabelRef* jump = find(gotoKey, false, true);
	return jump && (!function || labelRefLess(*jump, *function)) ? jump : function;
}

QString normalizeGotoLabel(QString label) {
	label = label.trimmed();
	if (label.startsWith(QLatin1Char('$'))) label.remove(0, 1);
	return label;
}

const LabelRef* firstGotoLabel(const ScriptView& view, const QString& name,
							   const QString& script, int functionSegmentLine) {
	if (!view.labelIndex) return nullptr;
	const auto it = view.labelIndex->constFind(
		!view.variables || view.variables->ignoreIdentifierCase() ? name.toUpper() : name);
	if (it == view.labelIndex->constEnd()) return nullptr;
	for (const LabelRef& ref : it.value()) {
		if (ref.isFunction) continue;
		if (!erastring::equal(ref.script, script)) continue;
		if (ref.functionLine != functionSegmentLine) continue;
		return &ref;
	}
	return nullptr;
}

eravar::ScopeId executionScopeId(const PositionState& state, const ScriptView& view) {
	const ScriptData* data = findScript(view, state.script);
	const auto* instruction = data
		? data->instructionAt({state.script, state.fragment, state.node}) : nullptr;
	return instruction ? instruction->scopeId : eravar::kGlobalScope;
}

}  // namespace position