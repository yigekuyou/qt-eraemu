/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "ast_optimizer.h"

#include "ast/build/ast_builder.h"
#include "ast/tables/variable_table.h"
#include "program_analysis.h"

#include <algorithm>

namespace astanalysis {
namespace {

using Op = RunnerInstruction;
using Access = VariableNode::AccessKind;

bool callInstruction(Op op) {
    switch (op) {
    case Op::CALL: case Op::TRYCALL: case Op::TRYCCALL:
    case Op::JUMP: case Op::TRYJUMP: case Op::TRYCJUMP:
        return true;
    default:
        return false;
    }
}

bool modeledInstruction(const LogicalLine& line) {
    // Opt-in covers host access only. ERB instructions must still have a known
    // effect on arbitrary user variables before we can change any binding.
    if (line.printTemplate || line.isFunctionCall || line.isError || !line.argument.typeOk) return false;
    if (!line.assignOperator.isEmpty()) {
        return line.assignOperator == u"=" || line.assignOperator == u"'="
            || line.assignOperator == u"++" || line.assignOperator == u"--"
            || line.assignOperator == u"+=" || line.assignOperator == u"-="
            || line.assignOperator == u"*=" || line.assignOperator == u"/="
            || line.assignOperator == u"%=" || line.assignOperator == u"&="
            || line.assignOperator == u"|=" || line.assignOperator == u"^="
            || line.assignOperator == u"<<=" || line.assignOperator == u">>=";
    }
    const auto op = line.runnerInstruction;
    if (callInstruction(op)) return line.staticCallBound;
    switch (op) {
    case Op::SIF: case Op::If: case Op::ElseIf: case Op::Else: case Op::EndIf:
    case Op::SelectCase: case Op::Case: case Op::CaseElse: case Op::EndSelect:
    case Op::DO: case Op::LOOP: case Op::WHILE: case Op::WEND:
    case Op::FOR: case Op::NEXT: case Op::REPEAT: case Op::REND:
    case Op::BREAK: case Op::CONTINUE:
    case Op::GOTO: case Op::TRYGOTO: case Op::TRYCGOTO:
    case Op::RESTART: case Op::Catch: case Op::EndCatch:
    case Op::RETURN: case Op::RETURNF: case Op::RETURNFORM: case Op::THROW:
    case Op::Assert: case Op::QUIT: case Op::FORCE_QUIT:
        return true;
    default:
        const auto print = AstBuilder::printInfo(line);
        return print.mode != AstBuilder::PrintArgMode::NotPrint && !print.forms;
    }
}

bool integerValueOnSuccess(const ExpressionNode* node) {
    if (!node || !node->isInteger() || node->markupTemplate || node->constantIndex.isInvalid()) return false;
    // These evaluator paths always produce a valid integer when they return.
    // Throwing from evaluation stops execution. Returning an invalid value can
    // silently skip a store, so only the reviewed paths count as definitions.
    switch (node->kind()) {
    case NodeKind::Literal:
        return true;
    case NodeKind::Variable: {
        const auto& v = static_cast<const VariableNode&>(*node);
        return (v.accessKind == Access::GlobalInt1 || v.accessKind == Access::ArgSlot
                || v.accessKind == Access::LocalSlot) && v.indices().isEmpty();
    }
    case NodeKind::BinaryOp: {
        const auto& b = static_cast<const BinaryOpNode&>(*node);
        const auto op = b.op().type();
        return (op == TokenType::PLUS || op == TokenType::MINUS || op == TokenType::MULTIPLY)
            && integerValueOnSuccess(b.left().data()) && integerValueOnSuccess(b.right().data());
    }
    case NodeKind::UnaryOp: {
        const auto& u = static_cast<const UnaryOpNode&>(*node);
        const auto op = u.op().type();
        return (op == TokenType::PLUS || op == TokenType::MINUS) && integerValueOnSuccess(u.operand().data());
    }
    default:
        return false;
    }
}

const VariableNode* definiteWrite(const LogicalLine& line) {
    if (line.assignOperator != u"=" || line.arguments.size() != 2 || line.assignmentAsts.size() > 1)
        return nullptr;
    const auto* lhs = line.arguments.first().ast.data();
    const auto* rhs = line.assignmentAsts.isEmpty() ? line.arguments.at(1).ast.data()
                                                   : line.assignmentAsts.first().data();
    if (!lhs || lhs->kind() != NodeKind::Variable || !integerValueOnSuccess(rhs)) return nullptr;
    return static_cast<const VariableNode*>(lhs);
}

bool scalarAccess(const VariableNode& variable) {
    if (variable.accessKind != Access::GlobalInt1 || variable.accessKey.isPrivate()
        || variable.readOnly || !variable.isInteger()) return false;
    if (variable.indices().isEmpty()) return true;
    if (variable.indices().size() != 1) return false;
    const auto& index = variable.indices().first();
    return index && index->constantIndex.isValid() && index->constantIndex.value == 0;
}

struct Use {
    bool read = false;
    bool write = false;
};

struct Segment {
    QString script;
    int begin;
    int end;
    QSet<quint32> names;
};

// Trace paths on which the original global value could still be observed.
// A call can overwrite the same name in another activation, so its outgoing
// edges reintroduce an uninitialized state even after a dominating write.
bool initializedBeforeReads(const execution::SsaIr::Segment& segment, const QHash<int, Use>& uses,
                            const QList<int>& calls) {
    QList<int> pending{0};
    for (int call : calls) {
        if (!segment.lines.at(call).reachable) continue;
        for (int next : segment.lines.at(call).next) pending.append(next);
    }
    QList<bool> visited(segment.lines.size(), false);
    while (!pending.isEmpty()) {
        const int pc = pending.takeLast();
        if (visited.at(pc)) continue;
        visited[pc] = true;
        const auto use = uses.value(pc);
        if (use.read) return false;
        if (!use.write)
            for (int next : segment.lines.at(pc).next) pending.append(next);
    }
    return true;
}

} // namespace

QList<VariableDecl> localizeGlobals(const Input& input, QHash<QString, ScriptData>& scripts) {
    QSet<quint32> candidates;
    QSet<quint64> privateKeys;
    for (const auto& decl : input.variables.declarationsRef()) {
        if (decl.isReference || decl.isReferenceByName) return {};
        if (decl.scope == VarScope::Local) {
            privateKeys.insert(eravar::VariableKey{eravar::internName(decl.scopeKey),
                                                   eravar::internName(decl.name)}.packed());
        }
        if (decl.scope == VarScope::Global && decl.type == OperandType::Int && !decl.isConst
            && !decl.isArg && !decl.isCharaData && !decl.isSavedata && !decl.isGlobalSave
            && decl.dimension == 1 && decl.elementCount == 1 && decl.lengths == QList<int>{1}) {
            candidates.insert(eravar::internName(decl.name));
        }
    }
    if (candidates.isEmpty()) return {};

    // The runtime binds label arguments separately from the body's AST.
    const auto directEntry = input.directEntry.toUpper();
    for (const auto& fn : input.functions) {
        for (const auto& param : fn.params) {
            if (param.isReference || param.isReferenceByName) return {};
            if (!param.varName.isEmpty()) candidates.remove(eravar::internName(param.varName));
        }
    }

    QList<Segment> segments;
    auto scriptNames = input.scripts.keys();
    std::sort(scriptNames.begin(), scriptNames.end());
    for (const auto& scriptName : scriptNames) {
        const auto script = input.scripts.constFind(scriptName);
        const auto& data = script.value();
        const int lines = int(data.lines.size());
        for (int begin = 0, end; begin < lines; begin = end) {
            for (end = begin + 1; end < lines && data.lines.at(end).kind != LineKind::FunctionLabel; ++end) {}
            const auto& label = data.lines.at(begin);
            const auto fn = input.functions.constFind(label.labelName.toUpper());
            const bool eligible = label.kind == LineKind::FunctionLabel && fn != input.functions.cend()
                && fn->script == scriptName && fn->labelLine == begin && !fn->isEvent && !fn->isSystem
                && !fn->isMethod && fn->scopeId != eravar::kGlobalScope
                && fn->name != directEntry;
            for (const auto& param : label.labelArgs())
                candidates.remove(eravar::internName(VariableTable::baseName(param)));

            QHash<quint32, QHash<int, Use>> uses;
            QList<int> calls;
            for (int pc = begin; pc < end; ++pc) {
                const auto& line = data.lines.at(pc);
                if (!line.isInstruction() || line.skipDebugExecution) continue;
                if (!modeledInstruction(line)) return {};
                if (callInstruction(line.runnerInstruction)) calls.append(pc - begin);
                const auto* target = definiteWrite(line);
                bool opaque = false;
                detail::forEachExpression(line, [&](const ExpressionNode& root) {
                    walkExpression(root, [&](const ExpressionNode& node) {
                        if (node.markupTemplate || node.kind() == NodeKind::Function
                            || node.constantIndex.isInvalid()) opaque = true;
                        if (node.kind() != NodeKind::Variable) return;
                        const auto& var = static_cast<const VariableNode&>(node);
                        const quint32 name = var.accessKey.name != 0 ? var.accessKey.name : eravar::internName(var.name());
                        if (!candidates.contains(name) || var.accessKey.isPrivate()) return;
                        if (!eligible || !scalarAccess(var) || line.scopeId != fn->scopeId
                            || line.runnerInstruction == Op::FOR
                            || privateKeys.contains(eravar::VariableKey{line.scopeId, name}.packed())) {
                            candidates.remove(name);
                            return;
                        }
                        auto& use = uses[name][pc - begin];
                        if (&node == target && &root == &node) use.write = true;
                        else use.read = true;
                    });
                });
                if (opaque || candidates.isEmpty()) return {};
            }
            if (uses.isEmpty()) continue;
            const auto cfg = data.ir().buildSegment(data, begin, end);
            Segment segment{scriptName, begin, end, {}};
            // Bound worst-case verifier work in large generated functions.
            const bool withinBudget = qint64(uses.size()) * cfg.lines.size() <= 1'000'000;
            for (auto it = uses.cbegin(); it != uses.cend(); ++it) {
                if (!candidates.contains(it.key())) continue;
                if (cfg.uncertain || !withinBudget || !initializedBeforeReads(cfg, it.value(), calls)) {
                    candidates.remove(it.key());
                } else {
                    segment.names.insert(it.key());
                }
            }
            if (!segment.names.isEmpty()) segments.append(std::move(segment));
        }
    }

    QList<VariableDecl> locals;
    for (auto& segment : segments) {
        segment.names.intersect(candidates);
        if (segment.names.isEmpty()) continue;
        auto& script = scripts[segment.script];
        const auto& label = script.lines.at(segment.begin);
        for (const auto name : segment.names) {
            auto decl = *input.variables.find(eravar::nameOf(name));
            decl.scope = VarScope::Local;
            decl.scopeKey = label.scopeKey;
            decl.function = label.labelName;
            decl.isPrivate = true;
            decl.isDynamic = true;
            decl.isGlobal = false;
            decl.defaultInt.clear(); // every observed value comes from an explicit write
            locals.append(std::move(decl));
        }
        rebindGlobalScalars(script, segment.begin, segment.end, label.scopeId, segment.names);
    }
    return locals;
}

} // namespace astanalysis
