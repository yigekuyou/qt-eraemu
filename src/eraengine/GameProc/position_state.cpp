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
// position_state.cpp —— 位置区的状态转移（逐字搬运解析表里的旧实现）
//
// 这里没有任何 emit、不持有任何 QObject、没有装载阶段：只读写 PositionState、
// 只读 ScriptView、只置 PositionEffects 的位。旧实现每一次 emit 对应这里亮一位，
// 顺序语义由「调本文件的壳子」写死（见 position_state.h 与 era_parse_table.h 的
// emitEffects 契约）。
// ---------------------------------------------------------------------------
#include "position_state.h"

#include "ast/model/name_interner.h"   // eravar::internName / kGlobalScope
#include "ast/model/string_compare.h"

namespace position {

namespace {

// 脚本表查表（旧 script() 的语义：不存在 = nullptr）。
const ScriptData* findScript(const ScriptView& view, const QString& script) {
    if (!view.scripts) return nullptr;
    const auto it = view.scripts->constFind(script);
    return it == view.scripts->constEnd() ? nullptr : &it.value();
}

// Position-only callers also run before lowering, e.g. while registering labels.
template<class Read, class Value = std::invoke_result_t<Read, const execution::Instruction&>>
Value lineValue(const ScriptData* data, int pc, Read read, Value missing = {}) {
    if (!data || pc < 0) return missing;
    if (data->ssaIr && !data->ssaIr->instructions().isEmpty()) {
        const auto& code = data->ssaIr->instructions();
        return pc < code.size() ? read(code.at(pc)) : missing;
    }
    if (pc < data->lines.size()) return read(data->lines.at(pc));
    const auto* ir = data->executableIrAt(pc);
    const auto* row = ir ? ir->instructionAt(pc) : nullptr;
    return row ? read(*row) : missing;
}

}  // namespace

// ---------------------------------------------------------------------------
// 基元
// ---------------------------------------------------------------------------

void setLineInternal(PositionState& state, int line, bool forceEmit, PositionEffects& fx) {
    if (line < 0) {
        line = 0;
    }
    if (line == state.line && !forceEmit) {
        return;   // 旧实现的 early-return：什么都不发
    }
    state.line = line;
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

int lineCount(const ScriptView& view, const QString& script) {
    const ScriptData* data = findScript(view, script);
    return data ? data->rowCount() : 0;
}

void switchToMemorySpace(PositionState& state, const QString& script, PositionEffects& fx) {
    if (state.script == script || script.isEmpty()) {
        return;
    }
    state.script = script;
    fx.memorySpaceChanged = true;
}

PositionEffects reset(PositionState& state) {
    // 与旧 resetPosition() 逐字一致：清栈 + PC=0，**不动 script / jumped /
    // 作用域缓存**。script 由调用方决定（clear() 要清、setEntryPoint 要保留）。
    state.callStack.clear();
    state.line = 0;
    PositionEffects fx;
    fx.callStackChanged = true;
    fx.positionChanged = true;
    return fx;
}

// ---------------------------------------------------------------------------
// 公开操作
// ---------------------------------------------------------------------------

void setPosition(PositionState& state, const ScriptView&, const QString& script,
                 int line, bool jumped, PositionEffects& fx) {
    if (!script.isEmpty() && script != state.script) {
        switchToMemorySpace(state, script, fx);
    }
    state.jumped = jumped;
    setLineInternal(state, line, /*forceEmit=*/true, fx);
}

void advance(PositionState& state, PositionEffects& fx) {
    state.jumped = false;
    setLineInternal(state, state.line + 1, /*forceEmit=*/false, fx);
}

bool jumpToLine(PositionState& state, const ScriptView& view, int line, PositionEffects& fx) {
    const int count = lineCount(view, state.script);
    if (line < 0 || (count > 0 && line >= count)) {
        return false;
    }
    state.jumped = true;
    setLineInternal(state, line, /*forceEmit=*/true, fx);
    return true;
}

bool jumpToLabel(PositionState& state, const ScriptView& view, const QString& label,
                 PositionEffects& fx) {
    int target = -1;
    // 注意：解析本身可能切内存空间（跨脚本标签），旧实现也是这样 ——
    // 那个 memorySpaceChanged 发生在定位之前，与规范 emit 顺序一致。
    if (!resolveJumpTarget(state, view, label, target, fx)) {
        return false;
    }

    state.jumped = true;
    setLineInternal(state, target, /*forceEmit=*/true, fx);

    fx.jumpRequested = true;
    return true;
}

bool callLabel(PositionState& state, const ScriptView& view, const QString& label,
               bool advanceWasCalled, PositionEffects& fx) {
    QString targetScript;
    int target = -1;
    if (!resolveCallableLabel(state, view, label, targetScript, target)) {
        return false;
    }

    const int returnLine = advanceWasCalled ? state.line : state.line + 1;
    callCallable(state, label, targetScript, target, returnLine, fx);
    return true;
}

bool callLabelWithReturn(PositionState& state, const ScriptView& view, const QString& label,
                         int returnLine, PositionEffects& fx) {
    QString targetScript;
    int target = -1;
    if (!resolveCallableLabel(state, view, label, targetScript, target)) {
        return false;
    }

    callCallable(state, label, targetScript, target, returnLine, fx);
    return true;
}

void callCallable(PositionState& state, const QString& label, const QString& targetScript,
                  int target, int returnLine, PositionEffects& fx) {
    pushFrame(state, Frame(state.script, returnLine, label, target), fx);
    if (targetScript != state.script) {
        switchToMemorySpace(state, targetScript, fx);
    }
    state.jumped = true;
    setLineInternal(state, target, /*forceEmit=*/true, fx);
}

bool callLabelAt(PositionState& state, const ScriptView& view, const QString& script, int line,
                 const QString& returnScript, int returnLine, PositionEffects& fx,
                 bool returnsToSystem) {
    if (line < 0 || line >= lineCount(view, script)) return false;
    const QString label = findScript(view, script)->labelNameAt(line);
    Frame frame(returnScript, returnLine, label, line);
    frame.returnsToSystem = returnsToSystem;
    pushFrame(state, frame, fx);
    if (script != state.script) {
        switchToMemorySpace(state, script, fx);
    }
    state.jumped = true;
    setLineInternal(state, line, /*forceEmit=*/true, fx);
    return true;
}

bool jumpLabel(PositionState& state, const ScriptView& view, const QString& label,
               PositionEffects& fx) {
    QString targetScript;
    int target = -1;
    if (!resolveCallableLabel(state, view, label, targetScript, target)) {
        return false;
    }
    jumpToCallable(state, view, label, targetScript, target, fx);
    return true;
}

void jumpToCallable(PositionState& state, const ScriptView& view, const QString& label,
                    const QString& targetScript, int target, PositionEffects& fx) {
    if (state.callStack.isEmpty()) {
        // 顶层没有返回帧，但 JUMP 仍只查全局 @函数，不能退到 @/$ 通吃的入口。
        setPosition(state, view, targetScript, target, /*jumped=*/true, fx);
        fx.jumpRequested = true;
        return;
    }

    // 新帧继承当前帧的返回地址（对齐 C# IsJump + Return 的递归语义）
    const Frame current = state.callStack.last();
    pushFrame(state, Frame(current.script, current.returnLine, label, target, /*jump=*/true), fx);
    if (targetScript != state.script) {
        switchToMemorySpace(state, targetScript, fx);
    }
    state.jumped = true;
    setLineInternal(state, target, /*forceEmit=*/true, fx);
}

bool returnFromCall(PositionState& state, const ScriptView&, PositionEffects& fx) {
    if (state.callStack.isEmpty()) {
        return false;
    }

    const Frame frame = popFrame(state, fx);
    if (!frame.script.isEmpty() && frame.script != state.script) {
        switchToMemorySpace(state, frame.script, fx);
    }
    state.jumped = false;
    setLineInternal(state, frame.returnLine, /*forceEmit=*/true, fx);
    return true;
}

// ---------------------------------------------------------------------------
// 只读查询 / 解析
// ---------------------------------------------------------------------------

const LabelRef* firstLabel(const ScriptView& view, const QString& name, bool callableOnly,
                           const QString& onlyScript) {
    if (!view.labelIndex) return nullptr;
    // 键 = 大写折叠（索引的唯一键形式）。
    const auto it = view.labelIndex->constFind(name.toUpper());
    if (it == view.labelIndex->constEnd()) return nullptr;
    for (const LabelRef& ref : it.value()) {
        if (callableOnly && !ref.isFunction) continue;
        if (!onlyScript.isEmpty() && !erastring::equal(ref.script, onlyScript)) continue;
        return &ref;   // 索引已按全序固化 —— 第一条就是答案（唯一择一规则）
    }
    return nullptr;
}

QString normalizeGotoLabel(QString label) {
    label = label.trimmed();
    if (label.startsWith(QLatin1Char('$'))) label.remove(0, 1);
    return label;
}

const LabelRef* firstGotoLabel(const ScriptView& view, const QString& name,
                               const QString& script, int functionSegmentLine) {
    if (!view.labelIndex) return nullptr;
    const auto it = view.labelIndex->constFind(name.toUpper());
    if (it == view.labelIndex->constEnd()) return nullptr;
    for (const LabelRef& ref : it.value()) {
        if (ref.isFunction) continue;                       // GOTO 只认 $标签
        if (!erastring::equal(ref.script, script)) continue;                  // 段身份是脚本内行号
        if (ref.functionLine != functionSegmentLine) continue;   // 本函数段之外不算
        return &ref;   // 全序第一条 = 同脚本内行号最小的一条
    }
    return nullptr;
}

bool resolveCallableLabel(const PositionState&, const ScriptView& view, const QString& label,
                         QString& targetScript, int& targetLine) {
    // C# GetNonEventLabel：调用者文件不参与择一。与 userFunction 的声明排序
    // 共用全局 first-wins，保证执行位置、形参和私有作用域来自同一份 @声明。
    const LabelRef* ref = firstLabel(view, label, /*callableOnly=*/true);
    if (!ref) return false;
    targetScript = ref->script;
    targetLine = ref->line;
    return true;
}

bool resolveJumpTarget(PositionState& state, const ScriptView& view, const QString& label,
                       int& position, PositionEffects& fx) {
    if (!view.labelIndex) return false;
    const auto it = view.labelIndex->constFind(label.toUpper());
    if (it == view.labelIndex->constEnd() || it->isEmpty()) return false;
    // 优先本脚本，否则取全局索引中的第一条。
    const LabelRef* ref = &it->first();
    if (!state.script.isEmpty()) {
        for (const auto& candidate : *it) {
            if (erastring::equal(candidate.script, state.script)) {
                ref = &candidate;
                break;
            }
        }
    }
    position = ref->line;
    switchToMemorySpace(state, ref->script, fx);   // 同脚本 = no-op，不亮位
    return true;
}

bool resolveJumpToScript(PositionState& state, const ScriptView& view, const QString& script,
                         const QString& label, int& position, PositionEffects& fx) {
    // 仅在指定脚本里解析。
    const LabelRef* ref = firstLabel(view, label, /*callableOnly=*/false, script);
    if (!ref) return false;
    position = ref->line;
    switchToMemorySpace(state, script, fx);
    return true;
}

eravar::ScopeId executionScopeId(const PositionState& state, const ScriptView& view) {
    return lineValue(findScript(view, state.script), state.line,
                     [](const auto& row) { return row.scopeId; }, eravar::kGlobalScope);
}

}  // namespace position