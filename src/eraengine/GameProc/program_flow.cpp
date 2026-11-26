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
#include "program_analysis.h"

#include "jump_markings.h"
#include "position_state.h"

#include <QVarLengthArray>
#include <algorithm>
#include <limits>

namespace astanalysis {
namespace {

using Op = RunnerInstruction;

bool opensLoop(Op op) {
    return op == Op::REPEAT || op == Op::FOR || op == Op::WHILE || op == Op::DO;
}

bool closesLoop(Op op) {
    return op == Op::REND || op == Op::NEXT || op == Op::WEND || op == Op::LOOP;
}

bool canClose(Op closer, Op opener) {
    switch (closer) {
    case Op::REND: return opener == Op::REPEAT;
    case Op::NEXT: return opener == Op::FOR;
    case Op::WEND: return opener == Op::WHILE;
    case Op::LOOP: return opener == Op::DO || opener == Op::REPEAT;
    default: return false;
    }
}

} // namespace

QList<LoopCandidate> findLoopCandidates(const ScriptData& script) {
    QList<LoopCandidate> candidates;
    for (int pc = 0; pc < script.lines.size(); ++pc) {
        const auto& line = script.lines.at(pc);
        if (!line.isInstruction() || !opensLoop(line.runnerInstruction)) continue;
        const int tail = jumpmark::loopEndTarget(&script, pc);
        const bool paired = tail > pc && tail < script.lines.size()
            && canClose(script.lines.at(tail).runnerInstruction, line.runnerInstruction)
            && script.lines.at(tail).jumpTo == pc;
        candidates.append({pc, paired});
    }
    return candidates;
}

namespace detail {
namespace {

bool branchMarker(Op op) {
    return op == Op::ElseIf || op == Op::Else || op == Op::Case || op == Op::CaseElse;
}

const LiteralNode* literal(const ExpressionNode* expr) {
    return expr && !expr->markupTemplate && expr->kind() == NodeKind::Literal
        ? static_cast<const LiteralNode*>(expr) : nullptr;
}

std::optional<qint64> intLiteral(const ExpressionNode* expr) {
    const auto* value = literal(expr);
    if (value && value->isInteger()) return value->intValue();
    if (expr && !expr->markupTemplate && expr->kind() == NodeKind::UnaryOp) {
        const auto& unary = static_cast<const UnaryOpNode&>(*expr);
        const auto* operand = literal(unary.operand().data());
        if (operand && operand->isInteger()) {
            if (unary.op().type() == TokenType::PLUS) return operand->intValue();
            if (unary.op().type() == TokenType::MINUS
                && operand->intValue() != std::numeric_limits<qint64>::min())
                return -operand->intValue();
        }
    }
    return std::nullopt;
}

std::optional<QString> stringLiteral(const ExpressionNode* expr) {
    if (const auto* value = literal(expr); value && value->isString()) return value->strValue();
    if (expr && !expr->markupTemplate && expr->kind() == NodeKind::StrForm) {
        QString text;
        for (const auto& part : static_cast<const StrFormNode&>(*expr).parts()) {
            if (part.type != StrFormPartType::Text) return std::nullopt;
            text += part.text;
        }
        return text;
    }
    return std::nullopt;
}

const ExpressionNode* firstOperand(const LogicalLine& line) {
    return line.arguments.isEmpty() ? nullptr : line.arguments.first().ast.data();
}

std::optional<bool> literalCondition(const LogicalLine& line) {
    if (const auto value = intLiteral(line.condition.data())) return *value != 0;
    return std::nullopt;
}

std::optional<bool> literalForEntry(const LogicalLine& line) {
    const bool typed = line.argument.kind == ArgKind::ForNext && line.argument.params.size() >= 3;
    const auto& args = typed ? line.argument.params : line.arguments;
    const Operand* ops[4] = {};
    int count = 0;
    for (const auto& operand : args) {
        if (!typed && operand.raw == QLatin1String(",")) continue;
        ops[count++] = &operand;
        if (count == 4) break;
    }
    if (count < 3) return std::nullopt;
    const auto start = intLiteral(ops[1]->ast.data());
    const auto end = intLiteral(ops[2]->ast.data());
    const auto step = count == 4 ? intLiteral(ops[3]->ast.data()) : std::optional<qint64>(1);
    if (!start || !end || !step) return std::nullopt;
    return (*step > 0 && *start < *end) || (*step < 0 && *start > *end);
}

std::optional<int> compareLiteral(const LiteralNode& selector, const ExpressionNode* expr) {
    if (selector.isString()) {
        if (const auto value = stringLiteral(expr))
            return QString::compare(selector.strValue(), *value, Qt::CaseSensitive);
    } else if (selector.isInteger()) {
        if (const auto value = intLiteral(expr)) {
            const qint64 lhs = selector.intValue();
            return lhs < *value ? -1 : lhs > *value ? 1 : 0;
        }
    }
    return std::nullopt;
}

std::optional<bool> literalClause(const LiteralNode& selector, const CaseClause& clause) {
    if (selector.isString() && clause.kind == CaseClause::Kind::Equal && clause.isSimpleStr)
        return selector.strValue() == clause.strLiteral;
    const auto cmp = compareLiteral(selector, clause.astA.data());
    if (!cmp) return std::nullopt;
    switch (clause.kind) {
    case CaseClause::Kind::Equal: return *cmp == 0;
    case CaseClause::Kind::Range:
        if (*cmp < 0) return false;
        if (const auto hi = compareLiteral(selector, clause.astB.data())) return *hi <= 0;
        return std::nullopt;
    case CaseClause::Kind::IsOp:
        switch (clause.op) {
        case TokenType::EQUALS: return *cmp == 0;
        case TokenType::NOT_EQUALS: return *cmp != 0;
        case TokenType::LESS_THAN: return *cmp < 0;
        case TokenType::LESS_EQUAL: return *cmp <= 0;
        case TokenType::GREATER_THAN: return *cmp > 0;
        case TokenType::GREATER_EQUAL: return *cmp >= 0;
        default: return std::nullopt;
        }
    }
    return std::nullopt;
}

std::optional<bool> literalCase(const LiteralNode* selector, const LogicalLine& arm) {
    if (!selector || !arm.caseCacheReady) return std::nullopt;
    bool unknown = false;
    for (const auto& clause : arm.caseCache) {
        const auto match = literalClause(*selector, clause);
        if (match.value_or(false)) return true;
        unknown |= !match.has_value();
    }
    return unknown ? std::nullopt : std::optional<bool>(false);
}

class FlowBuilder {
public:
    FlowBuilder(const ScriptData& script, SegmentFlow& flow)
        : script(script), ir(script.flow()), flow(flow), begin(flow.begin), end(begin + int(flow.lines.size())),
          loopAt(flow.lines.size(), -1), ordinaryEntry(flow.lines.size()),
          inlineMember(flow.lines.size(), false) {}

    void build() {
        indexLines();
        for (int pc = begin; pc < end; ++pc) addInstruction(pc);
        // Non-loop edges can bypass frame pushes or pops. Establish that
        // uncertainty before using lexical pairs for loop-control edges.
        for (int pc : loopControls) addLoopControl(pc);
        for (auto& node : flow.lines) {
            std::sort(node.next.begin(), node.next.end());
            node.next.erase(std::unique(node.next.begin(), node.next.end()), node.next.end());
        }
        QList<int> work{0};
        flow.lines[0].reachable = true;
        while (!work.isEmpty()) {
            const int pc = work.takeLast();
            for (int next : std::as_const(flow.lines).at(pc).next) {
                if (!flow.lines.at(next).reachable) {
                    flow.lines[next].reachable = true;
                    work.append(next);
                }
            }
        }
    }

private:
    bool contains(int pc) const { return pc >= begin && pc < end; }
    const LogicalLine& line(int pc) const { return script.lines.at(pc); }
    int context(int pc) const { return contains(pc) ? loopAt.at(pc - begin) : -1; }
    int loopEnd(int pc) const { return ir.exit(pc).secondary; }
    bool stopsOnError(int pc) const { return line(pc).isError || !line(pc).argument.typeOk; }

    void indexLines() {
        QList<int> stack;
        for (int pc = begin; pc < end; ++pc) {
            const auto& current = line(pc);
            const Op op = current.runnerInstruction;
            loopAt[pc - begin] = stack.isEmpty() ? -1 : stack.last();
            if (current.kind == LineKind::GotoLabel) {
                const QString name = current.labelName.toUpper();
                if (!name.isEmpty() && !labels.contains(name)) {
                    labels.insert(name, pc);
                    labelTargets.append(pc);
                }
            }
            if (opensLoop(op)) {
                loopOpeners.append(pc);
                const int close = loopEnd(pc);
                if (close <= pc || !contains(close) || line(close).jumpTo != pc
                    || !canClose(line(close).runnerInstruction, op)) {
                    flagLoopUncertainty();
                } else {
                    stack.append(pc);
                }
            } else if (closesLoop(op)) {
                if (!stack.isEmpty() && loopEnd(stack.last()) == pc) stack.removeLast();
                else flagLoopUncertainty();
            } else if ((op == Op::BREAK || op == Op::CONTINUE) && stack.isEmpty()) {
                flagLoopUncertainty();
            }
            if (op == Op::FUNC) inlineMember[pc - begin] = true;
            if (op == Op::PrintData || op == Op::StrData) {
                for (const auto& group : current.printDataGroups()) {
                    for (int member : group) {
                        if (contains(member)) inlineMember[member - begin] = true;
                    }
                }
            }
        }
        // Markers with a valid forward jump do no work when reached in ordinary execution.
        // FUNC and DATA members likewise only evaluate as part of their owning instruction.
        for (int pc = end - 1; pc >= begin; --pc) {
            int target = pc;
            if (!stopsOnError(pc)) {
                const auto& current = line(pc);
                const int jump = ir.exit(pc).target;
                if (branchMarker(current.runnerInstruction) && jump > pc && jump <= end) {
                    target = jump;
                } else if (inlineMember.at(pc - begin)) {
                    target = pc + 1;
                }
            }
            ordinaryEntry[pc - begin] = target == pc || target == end
                ? target : ordinaryEntry.at(target - begin);
        }
    }

    void flagLoopUncertainty() {
        nonlexicalLoops = true;
        flow.uncertain = true;
    }

    int edge(int source, int target, int expectedLoop, bool evaluateMember = false) {
        // PositionState clamps the missing jump target (-1) to the script's first line.
        if (target < 0 || target > end || target < begin) {
            flagLoopUncertainty();
            if (target < 0) target = 0;
        }
        if (!evaluateMember && contains(target)) target = ordinaryEntry.at(target - begin);
        if (context(target) != expectedLoop) flagLoopUncertainty();
        if (!contains(target)) return -1;
        flow.lines[source - begin].next.append(target - begin);
        return target - begin;
    }

    int next(int source, int target) { return edge(source, target, context(source)); }
    int next(int source) { return next(source, source + 1); }
    int evaluate(int source, int target) { return edge(source, target, context(source), true); }

    void branches(int pc, bool isIf) {
        // The runner probes ELSEIF/CASE inside the opener. Give each probe a
        // node so its reads and calls are visible on both match and miss paths.
        const auto& opener = line(pc);
        const auto* selector = isIf ? nullptr
            : literal(opener.condition ? opener.condition.data() : firstOperand(opener));
        const auto& exit = ir.exit(pc);
        int probe = pc;
        if (isIf) {
            const auto cond = conditionTest(pc);
            if (cond.value_or(true)) flow.lines[pc - begin].whenTrue = next(pc);
            if (cond.value_or(false)) return;
        }
        for (const auto& branch : ir.arms(exit)) {
            const int marker = branch.source;
            if (!contains(marker) || marker <= probe) {
                flagLoopUncertainty();
                continue;
            }
            const auto& arm = line(marker);
            const Op op = arm.runnerInstruction;
            const bool rightKind = isIf ? op == Op::ElseIf : op == Op::Case;
            if (!rightKind) {
                flagLoopUncertainty();
                continue;
            }
            const int evaluated = evaluate(probe, marker);
            if (isIf) flow.lines[probe - begin].whenFalse = evaluated;
            const auto match = isIf ? conditionTest(marker) : literalCase(selector, arm);
            if (match.value_or(true)) {
                const int matched = next(marker, branch.target);
                if (op == Op::ElseIf) flow.lines[marker - begin].whenTrue = matched;
            }
            if (match.value_or(false)) return;
            probe = marker;
        }
        const int noMatch = next(probe, exit.target);
        if (isIf) flow.lines[probe - begin].whenFalse = noMatch;
    }

    // Returns whether the target can be missing. A dynamic GOTO can target any first
    // $ label in this segment and can also fail its lookup.
    bool gotoTargets(int pc, const std::optional<QString>& name, int boundTarget) {
        if (boundTarget != LogicalLine::kUnboundGoto) {
            if (boundTarget < 0) return true;
            if (!contains(boundTarget) || line(boundTarget).kind != LineKind::GotoLabel)
                flagLoopUncertainty();
            next(pc, boundTarget);
            return false;
        }
        if (name) {
            const int target = labels.value(name->toUpper(), -1);
            if (target < 0) return true;
            next(pc, target);
            return false;
        }
        for (int target : labelTargets) next(pc, target);
        return true;
    }

    void tryFailure(int pc) {
        const int target = ir.exit(pc).missingTarget;
        next(pc, target < 0 ? pc + 1 : target);
    }

    std::optional<bool> conditionTest(int pc) const {
        switch (ir.exit(pc).test) {
        case execution::Test::Always: return true;
        case execution::Test::Never: return false;
        case execution::Test::Evaluate: return std::nullopt;
        }
        return std::nullopt;
    }

    void gotoInstruction(int pc, Op op) {
        const auto& jump = line(pc);
        const bool form = op == Op::GOTOFORM || op == Op::TRYGOTOFORM || op == Op::TRYCGOTOFORM;
        std::optional<QString> name;
        if (form) name = stringLiteral(firstOperand(jump));
        else name = jump.arguments.isEmpty() ? QString() : jump.arguments.first().raw;
        if (name) *name = position::normalizeGotoLabel(*name);
        if (!gotoTargets(pc, name, form ? LogicalLine::kUnboundGoto : ir.exit(pc).secondary)) return;
        if (op != Op::GOTO && (op != Op::GOTOFORM || ir.exit(pc).missingTarget >= 0))
            tryFailure(pc);
    }

    void tryList(int pc, Op op) {
        const auto& exit = ir.exit(pc);
        const int after = exit.target;
        int probe = pc;
        for (const auto& arm : ir.arms(exit)) {
            const int entry = arm.source;
            if (!contains(entry) || entry <= probe || line(entry).runnerInstruction != Op::FUNC) {
                flagLoopUncertainty();
                continue;
            }
            if (line(entry).arguments.isEmpty()) continue;
            evaluate(probe, entry);
            probe = entry;
            if (op == Op::TRYGOTOLIST || op == Op::GOTOLIST) {
                auto name = stringLiteral(firstOperand(line(entry)));
                if (name) {
                    *name = name->trimmed();
                    if (name->startsWith(u'@') || name->startsWith(u'$')) name->remove(0, 1);
                }
                if (!gotoTargets(entry, name, LogicalLine::kUnboundGoto)) return;
            } else if (op == Op::TRYCALLLIST) {
                // A matching CALL returns after ENDFUNC. A miss tries the next FUNC.
                next(entry, after);
            }
        }
        next(probe, after);
    }

    void printData(int pc) {
        // Model evaluation order within each random group. The owner still
        // owns the optional result write (before PRINTDATA, after STRDATA).
        const auto& host = line(pc);
        const int after = ir.exit(pc).target;
        if (host.printDataGroups().isEmpty()
            || (host.runnerInstruction == Op::StrData && host.arguments.isEmpty())) {
            next(pc, after);
            return;
        }
        // Display suppression can skip evaluation of every selected DATAFORM.
        if (host.runnerInstruction == Op::PrintData) next(pc, after);
        for (const auto& group : host.printDataGroups()) {
            int member = pc;
            for (int entry : group) {
                if (!contains(entry) || entry <= member) {
                    flagLoopUncertainty();
                    continue;
                }
                evaluate(member, entry);
                member = entry;
            }
            next(member, after);
        }
    }

    void addInstruction(int pc) {
        const auto& current = line(pc);
        if (stopsOnError(pc)) return;
        if (current.kind != LineKind::Instruction) {
            if (current.kind != LineKind::FunctionLabel || pc == begin) next(pc);
            return;
        }
        if (current.skipDebugExecution || inlineMember.at(pc - begin)) {
            // The owner adds edges for evaluation of inline members.
            if (!inlineMember.at(pc - begin)) next(pc);
            return;
        }
        const Op op = current.runnerInstruction;
        switch (op) {
        case Op::THROW: case Op::RETURN: case Op::RETURNF: case Op::RETURNFORM:
        case Op::QUIT: case Op::QUIT_AND_RESTART: case Op::FORCE_QUIT:
        case Op::FORCE_QUIT_AND_RESTART: case Op::BEGIN: case Op::FORCE_BEGIN: case Op::LOADDATA:
        case Op::JUMP: case Op::JUMPFORM:
            return;
        case Op::RESTART:
            if (line(begin).kind == LineKind::FunctionLabel) {
                next(pc, begin + 1);
            } else if (ir.exit(pc).target >= 0) {
                next(pc, ir.exit(pc).target);
            }
            return;
        case Op::Assert: {
            const auto value = intLiteral(firstOperand(current));
            if (!value || *value != 0) next(pc);
            return;
        }
        case Op::SIF: {
            const auto cond = conditionTest(pc);
            if (cond.value_or(true)) flow.lines[pc - begin].whenTrue = next(pc);
            if (!cond.value_or(false)) flow.lines[pc - begin].whenFalse = next(pc, ir.exit(pc).target);
            return;
        }
        case Op::If: case Op::SelectCase:
            branches(pc, op == Op::If);
            return;
        case Op::ElseIf: case Op::Else: case Op::Case: case Op::CaseElse:
            // Valid markers are reached only through the owner's inline edges.
            if (ordinaryEntry.at(pc - begin) == pc) next(pc, ir.exit(pc).target);
            return;
        case Op::REPEAT: case Op::WHILE: case Op::FOR: case Op::DO: {
            std::optional<bool> enters;
            if (op == Op::DO) enters = true;
            else if (op == Op::WHILE) enters = conditionTest(pc);
            else if (op == Op::FOR) enters = literalForEntry(current);
            else if (const auto count = intLiteral(current.condition.data())) enters = *count > 0;
            if (enters.value_or(true)) edge(pc, pc + 1, pc);
            if (!enters.value_or(false)) next(pc, ir.exit(pc).target);
            return;
        }
        case Op::LOOP: case Op::REND: case Op::WEND: case Op::NEXT:
        case Op::BREAK: case Op::CONTINUE:
            loopControls.append(pc);
            return;
        case Op::GOTO: case Op::GOTOFORM: case Op::TRYGOTO: case Op::TRYGOTOFORM:
        case Op::TRYCGOTO: case Op::TRYCGOTOFORM:
            gotoInstruction(pc, op);
            return;
        case Op::TRYCCALL: case Op::TRYCCALLFORM:
            if (!current.staticCallBound || current.staticCallee()) next(pc);
            if (!current.staticCallBound || !current.staticCallee()) tryFailure(pc);
            return;
        case Op::TRYJUMP: case Op::TRYJUMPFORM: case Op::TRYCJUMP: case Op::TRYCJUMPFORM:
            if (!current.staticCallBound || !current.staticCallee()) tryFailure(pc);
            return;
        case Op::Catch: {
            const int target = ir.exit(pc).target;
            next(pc, target < 0 ? pc + 1 : target);
            return;
        }
        case Op::TRYCALLLIST: case Op::TRYJUMPLIST: case Op::TRYGOTOLIST: case Op::GOTOLIST:
            tryList(pc, op);
            return;
        case Op::PrintData: case Op::StrData:
            printData(pc);
            return;
        default:
            next(pc);
            return;
        }
    }

    void addLoopControl(int pc) {
        const Op op = line(pc).runnerInstruction;
        const bool transfer = op == Op::BREAK || op == Op::CONTINUE;
        const auto from = [&](int opener) {
            const Op kind = line(opener).runnerInstruction;
            const int close = loopEnd(opener);
            if (op == Op::BREAK) {
                if (kind == Op::FOR || kind == Op::REPEAT)
                    flow.lines[pc - begin].advancesCounterOnBreak = true;
                edge(pc, close < 0 ? pc + 1 : close + 1, context(opener));
            } else if (op == Op::CONTINUE) {
                edge(pc, close < 0 ? opener + 1 : close, opener);
            } else if (canClose(op, kind)) {
                if (op == Op::WEND) {
                    edge(pc, opener, context(opener));
                    return;
                }
                const auto cond = kind == Op::DO ? literalCondition(line(pc)) : std::nullopt;
                if (cond.value_or(true)) edge(pc, opener + 1, opener);
                if (!cond.value_or(false)) edge(pc, pc + 1, context(opener));
            }
        };
        if (nonlexicalLoops) {
            // Runtime GOTO/RESTART preserve the stack. A closer tests the frame kind,
            // not its lexical opener. Include all compatible frames and the no-frame path.
            next(pc);
            for (int opener : loopOpeners) from(opener);
            return;
        }
        const int opener = context(pc);
        if (opener >= 0 && (transfer || canClose(op, line(opener).runnerInstruction))) from(opener);
        else next(pc);
    }

    const ScriptData& script;
    const execution::Flow& ir;
    SegmentFlow& flow;
    const int begin;
    const int end;
    QList<int> loopAt;
    QList<int> ordinaryEntry;
    QList<bool> inlineMember;
    QList<int> loopOpeners;
    QList<int> loopControls;
    QHash<QString, int> labels;
    QList<int> labelTargets;
    bool nonlexicalLoops = false;
};

} // namespace

void buildFlow(const ScriptData& script, SegmentFlow& flow) {
    flow.uncertain = false;
    for (auto& node : flow.lines) node = {};
    if (flow.lines.isEmpty()) return;
    if (flow.begin < 0 || flow.begin > script.lines.size()
        || flow.lines.size() > script.lines.size() - flow.begin) {
        flow.uncertain = true;
        return;
    }
    FlowBuilder(script, flow).build();
}

void forEachExpression(const LogicalLine& line,
                       const std::function<void(const ExpressionNode&)>& visitor) {
    // The same root can appear in the runner's operands, typed argument and template.
    // A small flat set avoids allocating a hash table for ordinary statements.
    QVarLengthArray<const ExpressionNode*, 8> seen;
    const auto visit = [&](const QSharedPointer<ExpressionNode>& expr) {
        if (!expr || std::find(seen.cbegin(), seen.cend(), expr.data()) != seen.cend()) return;
        seen.append(expr.data());
        visitor(*expr);
    };
    const auto operands = [&](const QList<Operand>& ops) {
        for (const auto& op : ops) visit(op.ast);
    };
    operands(line.arguments);
    visit(line.condition);
    for (const auto& expr : line.assignmentAsts) visit(expr);
    operands(line.argument.operands);
    operands(line.argument.params);
    for (const auto& expr : line.argument.exprs) visit(expr);
    operands(line.argument.cases);
    for (const auto& clause : line.caseCache) {
        visit(clause.astA);
        visit(clause.astB);
    }
    for (const auto& expr : line.columnDefaults()) visit(expr);
    if (line.printTemplate) {
        for (const auto& part : line.printTemplate->rawParts) {
            visit(part.expression);
            visit(part.width);
        }
        for (const auto& part : line.printTemplate->parts) {
            visit(part.expression);
            auto keys = part.attributes.keys();
            std::sort(keys.begin(), keys.end());
            for (const auto& key : keys) visit(part.attributes.value(key));
            for (const auto& expr : part.tagHoles) visit(expr);
        }
    }
}

} // namespace detail
} // namespace astanalysis
