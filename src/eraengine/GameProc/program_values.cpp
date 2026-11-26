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

#include <QtNumeric>
#include <algorithm>
#include <bit>
#include <iterator>
#include <limits>
#include <numeric>
#include <span>
#include <vector>

#include "ast/ast_builder.h"
#include "ast/system_variables.h"
#include "variable_config.h"
#include "ast/variable_table.h"

namespace astanalysis::detail {
namespace {
using Interval = indexbounds::IntInterval;
using Range = std::optional<Interval>;
using Op = RunnerInstruction;
using Access = VariableNode::AccessKind;
constexpr auto minimum = std::numeric_limits<qint64>::min();
constexpr auto maximum = std::numeric_limits<qint64>::max();

// Unknown is the top element. Reachability is kept separately from the values.
Interval hull(Interval a, Interval b) {
    return {std::min(a.min, b.min), std::max(a.max, b.max)};
}

bool scalar(const VariableDecl& decl) {
    return !decl.isReference && !decl.isReferenceByName && !decl.isCharaData
        && decl.dimension == 1 && decl.lengths.size() == 1 && decl.lengths.first() == 1;
}

QVariant scalarDefault(const VariableTable& table, const VariableDecl& decl) {
    if (!scalar(decl) || decl.isArg) return {};
    if (decl.isConst) return table.constantValue(decl.name, decl.scopeKey);
    switch (decl.type) {
    case OperandType::Int: return QVariant::fromValue(decl.defaultInt.value(0));
    case OperandType::Float: return QVariant(decl.defaultFloat.value(0));
    case OperandType::Str: return QVariant(decl.defaultStr.value(0));
    default: return {};
    }
}

const VariableNode* variable(const ExpressionNode* node) {
    return node && node->kind() == NodeKind::Variable ? static_cast<const VariableNode*>(node) : nullptr;
}

const ExpressionNode* arg(const QList<Operand>& operands, qsizetype n) {
    return n < operands.size() && !operands.at(n).omitted ? operands.at(n).ast.data() : nullptr;
}

bool zeroCell(const VariableNode& node) {
    if (node.indices().isEmpty()) return true;
    if (node.indices().size() != 1) return false;
    const auto* sub = node.indices().first().data();
    return sub && sub->kind() == NodeKind::Literal && sub->isInteger()
        && static_cast<const LiteralNode&>(*sub).intValue() == 0;
}

// FOR I uses element zero of a mutable builtin A-Z array. This slot is not a
// frame local, and its entry value is never inferred from the declaration default.
bool registerCell(const VariableNode& node) {
    return (node.accessKind == Access::System || node.accessKind == Access::Dynamic)
        && node.isInteger() && node.name().size() == 1
        && node.name().front().toUpper() >= u'A' && node.name().front().toUpper() <= u'Z';
}

int indexSize(const VariableNode& node, int dim, const VariableConfig* config) {
    if (!node.lengths.isEmpty()) return node.lengths.value(dim);
    if (!config || node.accessKind == Access::Param) return 0;
    const auto name = node.name().toUpper();
    if (name.endsWith(u"NAME") || name == u"CDFLAGNAME1" || name == u"CDFLAGNAME2"
        || name == u"LOCAL" || name == u"LOCALS" || name == u"LOCALF"
        || name == u"ARG" || name == u"ARGS" || name == u"ARGF") return 0;
    const auto meta = sysvar::systemVariableMetadataDyn(name.toStdString());
    if (!isKnown(meta.type) || node.indices().size() != meta.dimension + int(meta.characterData))
        return 0;
    if (meta.characterData || meta.dimension == 1) return config->getSize1D(name);
    if (meta.dimension == 2) {
        const auto [rows, columns] = config->getSize2D(name);
        return dim == 0 ? rows : columns;
    }
    return meta.dimension == 3 ? config->getSize3D(name).value(dim) : 0;
}

Range binary(TokenType op, Range a, Range b) {
    if (!a || !b) return {};
    qint64 lo = 0, hi = 0;
    switch (op) {
    case TokenType::PLUS:
        if (qAddOverflow(a->min, b->min, &lo) || qAddOverflow(a->max, b->max, &hi)) return {};
        return Interval{lo, hi};
    case TokenType::MINUS:
        if (qSubOverflow(a->min, b->max, &lo) || qSubOverflow(a->max, b->min, &hi)) return {};
        return Interval{lo, hi};
    case TokenType::MULTIPLY: {
        qint64 products[4];
        if (qMulOverflow(a->min, b->min, &products[0]) || qMulOverflow(a->min, b->max, &products[1])
            || qMulOverflow(a->max, b->min, &products[2]) || qMulOverflow(a->max, b->max, &products[3]))
            return {};
        const auto [first, last] = std::minmax_element(std::begin(products), std::end(products));
        return Interval{*first, *last};
    }
    case TokenType::DIVIDE:
    case TokenType::MODULO:
        if (a->min != a->max || b->min != b->max || b->min == 0
            || (a->min == minimum && b->min == -1)) return {};
        lo = op == TokenType::DIVIDE ? a->min / b->min : a->min % b->min;
        return Interval{lo, lo};
    case TokenType::EQUALS:
    case TokenType::NOT_EQUALS: {
        const bool equal = a->min == a->max && b->min == b->max && a->min == b->min;
        const bool disjoint = a->max < b->min || b->max < a->min;
        if (!equal && !disjoint) return Interval{0, 1};
        const qint64 result = equal == (op == TokenType::EQUALS);
        return Interval{result, result};
    }
    case TokenType::LESS_THAN: return Interval{a->max < b->min, a->min < b->max};
    case TokenType::LESS_EQUAL: return Interval{a->max <= b->min, a->min <= b->max};
    case TokenType::GREATER_THAN: return Interval{a->min > b->max, a->max > b->min};
    case TokenType::GREATER_EQUAL: return Interval{a->min >= b->max, a->max >= b->min};
    case TokenType::AND:
    case TokenType::OR:
    case TokenType::LOGICAL_XOR:
    case TokenType::LOGICAL_NAND:
    case TokenType::LOGICAL_NOR:
        return Interval{0, 1};
    default:
        return {};
    }
}

// Only these instructions are known to leave arbitrary user storage alone.
// Everything else is a barrier unless a write is explicitly modeled below.
bool readOnlyInstruction(const LogicalLine& line) {
    if (line.isFunctionCall) return false;
    switch (line.runnerInstruction) {
    case Op::SIF: case Op::If: case Op::ElseIf: case Op::Else: case Op::EndIf:
    case Op::SelectCase: case Op::Case: case Op::CaseElse: case Op::EndSelect:
    case Op::DO: case Op::LOOP: case Op::WHILE: case Op::WEND:
    case Op::REPEAT: case Op::REND: case Op::CONTINUE: case Op::BREAK:
    case Op::GOTO: case Op::TRYGOTO: case Op::TRYCGOTO:
    case Op::RESTART: case Op::Catch: case Op::EndCatch:
    case Op::RETURN: case Op::RETURNFORM: case Op::RETURNF: case Op::THROW:
    case Op::Assert: case Op::QUIT: case Op::FORCE_QUIT:
        return true;
    default:
        break;
    }
    const auto print = AstBuilder::printInfo(line);
    // PRINTFORMS reparses/evaluates arbitrary text as an expression at runtime.
    return !print.forms && !print.waitInput && print.mode != AstBuilder::PrintArgMode::NotPrint;
}

bool safeLoopControl(Op op) {
    switch (op) {
    case Op::GOTO: case Op::TRYGOTO: case Op::TRYCGOTO:
    case Op::RESTART: case Op::BREAK: case Op::CONTINUE:
        return false;
    default:
        return true;
    }
}

bool simpleBuiltin(const FunctionNode& fn) {
    // Explicitly reviewed scalar operations. In particular, an extension with a
    // builtin signature is not a proof of purity.
    if (fn.isUserFunction() || !fn.builtinSpec()) return false;
    const auto name = fn.name().toUpper();
    return name == u"ABS" || name == u"MIN" || name == u"MAX" || name == u"LIMIT"
        || name == u"INRANGE" || name == u"STRLEN" || name == u"STRLENS";
}

// A direct call may change globals while leaving its caller's dynamic private
// storage intact. Whitelist leaf bodies so resets, host callbacks, and aliases
// remain barriers until they have their own effect model.
bool preservesCallerFrame(const Input& input, const UserFunctionDecl& fn) {
    if (fn.isEvent || fn.isSystem) return false;
    for (const auto& param : fn.params)
        if (param.isReference || param.isReferenceByName) return false;
    const auto script = input.scripts.constFind(fn.script);
    if (script == input.scripts.cend() || fn.labelLine < 0 || fn.labelLine >= script->lines.size()) return false;
    for (int i = fn.labelLine + 1; i < script->lines.size(); ++i) {
        const auto& line = script->lines.at(i);
        if (line.kind == LineKind::FunctionLabel) break;
        if (!line.isInstruction() || line.skipDebugExecution) continue;
        if (line.isError || !line.argument.typeOk) return false;
        if (!line.assignOperator.isEmpty()) {
            const auto* target = variable(arg(line.arguments, 0));
            if (!target || !VariableNode::usesKey(target->accessKind)
                || (target->accessKey.isPrivate() && target->accessKey.scope != fn.scopeId)) return false;
        } else if (!readOnlyInstruction(line) || !safeLoopControl(line.runnerInstruction)) {
            return false;
        }
        bool safe = true;
        forEachExpression(line, [&](const ExpressionNode& root) {
            walkExpression(root, [&](const ExpressionNode& node) {
                if (node.markupTemplate || (node.kind() == NodeKind::Function
                    && !simpleBuiltin(static_cast<const FunctionNode&>(node)))) safe = false;
                if (node.kind() == NodeKind::UnaryOp) {
                    const auto op = static_cast<const UnaryOpNode&>(node).op().type();
                    if (op == TokenType::INCREMENT || op == TokenType::DECREMENT) safe = false;
                }
            });
        });
        if (!safe) return false;
    }
    return true;
}

// The name parser uses the expression lexer. Check token kinds rather than
// applying an ASCII identifier regexp to ERB names (e.g. 全角 and Japanese names).
QString literalName(const ExpressionNode* node, bool indexed) {
    if (!node || node->kind() != NodeKind::Literal || !node->isString()) return {};
    const auto& text = static_cast<const LiteralNode&>(*node).strValue();
    auto tokens = ExpressionLexer{}.tokenize(text);
    if (tokens.size() < 2 || tokens.first().type() != TokenType::IDENTIFIER) return {};
    if (tokens.at(1).type() != TokenType::END_OF_FILE
        && (!indexed || tokens.at(1).type() != TokenType::COLON)) return {};
    return tokens.first().value().toUpper();
}

bool nameFunction(QStringView name) {
    return name == u"GETVAR" || name == u"GETVARS" || name == u"SETVAR" || name == u"EXISTVAR";
}

struct VariableInfo {
    VariableFacts facts;
    const VariableDecl* decl = nullptr;
    int slot = -1;
    bool frameLocal = false;
    bool bounded = false;
};

bool countedOp(Op op) { return op == Op::FOR || op == Op::REPEAT; }

bool globalAccess(const VariableNode& node, const VariableDecl* decl) {
    switch (node.accessKind) {
    case Access::LocalSlot: case Access::LocalStr: case Access::ArgSlot: case Access::ArgStr:
    case Access::Param:
        return false;
    case Access::GlobalInt1: case Access::GlobalInt2: case Access::GlobalInt3:
    case Access::GlobalStr1: case Access::GlobalStr2: case Access::GlobalStr3:
        return !node.accessKey.isPrivate();
    case Access::System: case Access::Pseudo: case Access::Chara:
        return true;
    default:
        return !decl || decl->scope == VarScope::Global;
    }
}

struct Statement {
    const VariableNode* target = nullptr;
    const ExpressionNode* source = nullptr;
    // Slots read by the AST, excluding the root of an overwrite target.
    quint64 reads = 0;
    int targetId = -1;
    int slot = -1;
    int loop = -1;
    bool active = false;
    bool overwrite = false;
    bool exactTarget = false;
    bool barrier = false;
    bool frameBarrier = false;
};

struct Loop {
    int head;
    int latch;
    int slot;
    qint64 step;
    Range body;
    Range finished;
    bool known = false;
    bool canSkip = true;
};

struct AffineIndex {
    qint64 scale = 0;
    qint64 offset = 0;
    Interval range{0, 0};
};

quint64 magnitudeDifference(qint64 a, qint64 b) {
    return quint64(std::max(a, b)) - quint64(std::min(a, b));
}

bool disjointIterations(const AffineIndex& a, const AffineIndex& b, qint64 step,
                        std::optional<quint64> maxIterations) {
    if (a.range.max < b.range.min || b.range.max < a.range.min) return true;
    const auto delta = magnitudeDifference(a.offset, b.offset);
    const auto scale = magnitudeDifference(a.scale, 0);
    const auto divisor = std::gcd(scale, magnitudeDifference(b.scale, 0));
    if (divisor && delta % divisor != 0) return true;
    if (!step || !a.scale || a.scale != b.scale) return false;
    // Equal coefficients reduce equality to one iteration distance. Divide in
    // stages to avoid overflowing the product of the coefficient and the step.
    const auto stride = magnitudeDifference(step, 0);
    if (!delta || (delta / scale) % stride != 0) return true;
    return maxIterations && delta / scale / stride >= *maxIterations;
}

class SegmentValues {
public:
    SegmentValues(const Input& input, const QString& script, const ScriptData& data,
                  SegmentFlow& flow, FunctionFacts* function, QHash<const UserFunctionDecl*, bool>& frameSafe,
                  ProgramFacts& output)
        : m_input(input), m_script(script), m_data(data), m_flow(flow), m_output(output),
          m_function(function), m_frameSafe(frameSafe), m_scope(line(0).scopeKey), m_lines(flow.lines.size()),
          m_statements(size_t(m_lines)), m_freshFrame(function && function->normalCallFrame) {}

    void run();

private:
    const LogicalLine& line(int i) const { return m_data.lines.at(m_flow.begin + i); }
    LineId id(int i) const { return {m_script, m_flow.begin + i}; }
    int addVariable(const QString&, const VariableDecl*, OperandType);
    int track(const VariableNode&, int);
    int findSlot(const VariableNode&, bool exact = true) const;
    void scan(int i);
    void collectLoops();
    void publishLoops();
    void analyzeLoopAccesses(int head, LoopFact&, eravar::VariableKey counter, Range counterRange,
                             qint64 step) const;
    eravar::VariableKey storageKey(const VariableNode&) const;
    std::optional<AffineIndex> affineIndex(const ExpressionNode&, eravar::VariableKey counter,
                                          Range counterRange) const;
    void noteAccess(const VariableNode&, bool write);
    const VariableDecl* boundDecl(const VariableNode&) const;
    Range evaluate(const ExpressionNode*, std::span<const Range>) const;
    Range writeValue(int, std::span<const Range>) const;
    void solve();
    void liveness();
    void publish();
    void recordType(int, OperandType);
    void recordRange(int, Range);
    std::span<Range> row(int i) {
        return std::span(m_states).subspan(size_t(i * m_width), size_t(m_width));
    }
    std::span<const Range> row(int i) const {
        return std::span(m_states).subspan(size_t(i * m_width), size_t(m_width));
    }

    const Input& m_input;
    const QString& m_script;
    const ScriptData& m_data;
    SegmentFlow& m_flow;
    ProgramFacts& m_output;
    FunctionFacts* m_function;
    QHash<const UserFunctionDecl*, bool>& m_frameSafe;
    const QString& m_scope;
    const int m_lines;
    QHash<QPair<QString, QString>, int> m_byName;
    std::vector<VariableInfo> m_variables;
    std::vector<Statement> m_statements;
    std::vector<Loop> m_loops;
    QHash<int, LoopFact> m_loopFacts;
    std::vector<int> m_slotIds;
    std::vector<Range> m_states;
    std::vector<bool> m_seen;
    int m_width = 0;
    bool m_freshFrame = false;
    bool m_frameEscapes = false;
};

int SegmentValues::addVariable(const QString& name, const VariableDecl* decl, OperandType type) {
    const QString scope = decl && decl->scope == VarScope::Local ? decl->scopeKey : QString();
    const auto key = qMakePair(scope, name);
    const auto it = m_byName.constFind(key);
    if (it != m_byName.cend()) return it.value();
    const int result = int(m_variables.size());
    VariableInfo info;
    info.decl = decl;
    info.facts.scope = scope;
    info.facts.name = name;
    info.facts.declaredType = decl ? decl->type : type;
    if (decl) {
        info.facts.defaultValue = scalarDefault(m_input.variables, *decl);
        info.frameLocal = m_freshFrame && decl->isDynamic && scalar(*decl)
            && decl->scope == VarScope::Local && !decl->isConst && !decl->isArg && !decl->isSavedata;
        if (info.frameLocal && line(0).kind == LineKind::FunctionLabel) {
            for (const auto& param : line(0).labelArgs())
                if (VariableTable::baseName(param).toUpper() == name) info.frameLocal = false;
        }
        if ((info.frameLocal || decl->isConst) && decl->type == OperandType::Int
            && info.facts.defaultValue.isValid() && !m_flow.uncertain) {
            const auto value = info.facts.defaultValue.toLongLong();
            info.facts.values = Interval{value, value};
            info.bounded = true;
        }
    }
    m_byName.insert(key, result);
    m_variables.push_back(std::move(info));
    return result;
}

const VariableDecl* SegmentValues::boundDecl(const VariableNode& node) const {
    const auto scope = VariableNode::usesKey(node.accessKind)
        ? eravar::nameOf(node.accessKey.scope) : m_scope;
    return m_input.variables.find(node.name(), scope);
}

void SegmentValues::noteAccess(const VariableNode& node, bool write) {
    if (!m_function || !globalAccess(node, boundDecl(node))) return;
    (write ? m_function->globalWrites : m_function->globalReads).insert(node.name().toUpper());
}

int SegmentValues::track(const VariableNode& node, int id) {
    auto& info = m_variables[size_t(id)];
    if (info.slot >= 0) return info.slot;
    // One interval per tracked slot per program point, capped at roughly 6 MiB.
    // Exceeding either budget drops facts only for the additional slots.
    if (m_width == 64 || qint64(m_lines) * (m_width + 1) > 262144) return -1;
    const bool keyed = node.accessKind == Access::GlobalInt1 || node.accessKind == Access::GlobalStr1;
    if (!node.readOnly && ((keyed && info.decl && scalar(*info.decl))
                           || (!info.decl && registerCell(node))) && zeroCell(node)) {
        if (node.isInteger() || info.frameLocal) {
            info.slot = m_width++;
            m_slotIds.push_back(id);
        }
    }
    return info.slot;
}

int SegmentValues::findSlot(const VariableNode& node, bool exact) const {
    if (exact && !zeroCell(node)) return -1;
    if (node.accessKind != Access::GlobalInt1 && node.accessKind != Access::GlobalStr1
        && !registerCell(node)) return -1;
    const auto* decl = boundDecl(node);
    const QString scope = decl && decl->scope == VarScope::Local ? decl->scopeKey : QString();
    const int id = m_byName.value(qMakePair(scope, node.name().toUpper()), -1);
    return id < 0 ? -1 : m_variables[size_t(id)].slot;
}

void SegmentValues::recordType(int id, OperandType type) {
    if (id < 0) return;
    auto& types = m_variables[size_t(id)].facts.writtenTypes;
    if (!types.contains(type)) types.append(type);
}

void SegmentValues::recordRange(int id, Range value) {
    if (id < 0) return;
    auto& info = m_variables[size_t(id)];
    if (info.facts.declaredType == OperandType::Int) {
        if (!info.facts.integerWrite) info.facts.writtenValues = value;
        else if (info.facts.writtenValues && value)
            info.facts.writtenValues = hull(*info.facts.writtenValues, *value);
        else info.facts.writtenValues.reset();
        info.facts.integerWrite = true;
    }
    if (!info.bounded) return;
    if (!value) {
        info.bounded = false;
        info.facts.values.reset();
    } else {
        info.facts.values = hull(*info.facts.values, *value);
    }
}

Range SegmentValues::evaluate(const ExpressionNode* node, std::span<const Range> state) const {
    if (!node || !node->isInteger()) return {};
    switch (node->kind()) {
    case NodeKind::Literal: {
        const qint64 n = static_cast<const LiteralNode&>(*node).intValue();
        return Interval{n, n};
    }
    case NodeKind::Variable: {
        const auto& v = static_cast<const VariableNode&>(*node);
        if (!v.isArray() && v.accessKind == Access::Const) {
            // constantValue deliberately excludes deferred initializers.
            const QVariant value = m_input.variables.constantValue(v.name(), m_scope);
            if (value.isValid()) return Interval{value.toLongLong(), value.toLongLong()};
        }
        const int slot = findSlot(v);
        return slot < 0 || size_t(slot) >= state.size() ? Range{} : state[size_t(slot)];
    }
    case NodeKind::UnaryOp: {
        const auto& u = static_cast<const UnaryOpNode&>(*node);
        const auto x = evaluate(u.operand().data(), state);
        if (!x) return {};
        switch (u.op().type()) {
        case TokenType::PLUS: return x;
        case TokenType::MINUS: if (x->min != minimum) return Interval{-x->max, -x->min}; break;
        case TokenType::NOT:
            if (x->min == 0 && x->max == 0) return Interval{1, 1};
            if (x->min > 0 || x->max < 0) return Interval{0, 0};
            return Interval{0, 1};
        case TokenType::BIT_NOT: return Interval{~x->max, ~x->min};
        default: break;
        }
        return {};
    }
    case NodeKind::BinaryOp: {
        const auto& b = static_cast<const BinaryOpNode&>(*node);
        return binary(b.op().type(), evaluate(b.left().data(), state), evaluate(b.right().data(), state));
    }
    case NodeKind::If: {
        const auto& branch = static_cast<const IfNode&>(*node);
        if (const auto condition = evaluate(branch.condition().data(), state)) {
            if (condition->min == 0 && condition->max == 0) return evaluate(branch.elseExpr().data(), state);
            if (condition->min > 0 || condition->max < 0) return evaluate(branch.thenExpr().data(), state);
        }
        const auto a = evaluate(branch.thenExpr().data(), state);
        const auto b = evaluate(branch.elseExpr().data(), state);
        if (a && b) return hull(*a, *b);
        return {};
    }
    default:
        return {};
    }
}

void SegmentValues::scan(int i) {
    const auto& current = line(i);
    auto& st = m_statements[size_t(i)];
    if (!st.active) return;
    st.frameBarrier = st.barrier;
    const auto op = current.runnerInstruction;
    if (const auto* callee = current.staticCallee();
        callee && (op == Op::CALL || op == Op::TRYCALL || op == Op::TRYCCALL)) {
        auto it = m_frameSafe.constFind(callee);
        if (it == m_frameSafe.cend()) it = m_frameSafe.insert(callee, preservesCallerFrame(m_input, *callee));
        st.frameBarrier = !it.value();
    }

    QStringList names;
    const auto markName = [&](const QString& name) {
        if (!name.isEmpty() && !names.contains(name)) names.append(name);
    };
    const auto stringExpression = [&](const ExpressionNode& expr) {
        walkExpression(expr, [&](const ExpressionNode& node) {
            if (const auto* v = variable(&node)) markName(v->name().toUpper());
        });
    };
    const auto namedOperand = [&](const ExpressionNode* expr, bool indexed) {
        if (expr) stringExpression(*expr);
        const QString name = literalName(expr, indexed);
        markName(name);
        return name;
    };
    const auto noteNamedWrite = [&](const QString& name, OperandType type) {
        if (name.isEmpty()) return;
        const auto* decl = m_input.variables.find(name, m_scope);
        recordType(addVariable(name, decl, decl ? decl->type : OperandType::Unknown), type);
        if (m_function && (!decl || decl->scope == VarScope::Global)) m_function->globalWrites.insert(name);
    };

    if (current.is("REFBYNAME") || current.is("REF")) {
        int index = 0;
        for (const auto& operand : current.arguments) {
            if (!operand.isString && operand.raw == u",") continue;
            if (index++ == 1) { namedOperand(operand.ast.data(), false); break; }
        }
    }
    if (current.isFunctionCall && nameFunction(current.functionName)) {
        const auto name = namedOperand(arg(current.arguments, 0), !current.is("EXISTVAR"));
        if (current.is("SETVAR")) {
            const auto* expr = arg(current.arguments, 1);
            noteNamedWrite(name, expr ? expr->valueType() : OperandType::Unknown);
        }
    }
    const auto checkParams = [&](const QList<Operand>& operands, qsizetype first,
                                 const UserFunctionDecl* fn) {
        if (!fn) return;
        for (qsizetype a = 0; a < fn->params.size(); ++a) {
            if (fn->params.at(a).isReferenceByName) namedOperand(arg(operands, first + a), false);
        }
    };
    if (const auto* fn = current.staticCallee()) {
        const auto& params = current.argument.params;
        checkParams(params.isEmpty() ? current.arguments : params, 1, fn);
    }
    forEachExpression(current, [&](const ExpressionNode& root) {
        walkExpression(root, [&](const ExpressionNode& node) {
            if (node.markupTemplate) st.barrier = st.frameBarrier = true;
            if (const auto* v = variable(&node)) {
                if (v != st.target || !st.overwrite) {
                    noteAccess(*v, false);
                    const int slot = findSlot(*v, false);
                    if (slot >= 0) st.reads |= quint64(1) << slot;
                }
                return;
            }
            if (node.kind() == NodeKind::StrForm) {
                stringExpression(node);
            } else if (node.kind() == NodeKind::Function) {
                const auto& fn = static_cast<const FunctionNode&>(node);
                const auto name = fn.name().toUpper();
                if (nameFunction(name) && !fn.isUserFunction()) {
                    const auto target = namedOperand(fn.arguments().value(0).data(), name != u"EXISTVAR");
                    if (name == u"SETVAR") {
                        const auto expr = fn.arguments().value(1);
                        noteNamedWrite(target, expr ? expr->valueType() : OperandType::Unknown);
                    }
                } else if (fn.isUserFunction()) {
                    const auto callee = m_input.functions.constFind(name);
                    if (callee != m_input.functions.cend()) {
                        for (qsizetype a = 0; a < callee->params.size(); ++a)
                            if (callee->params.at(a).isReferenceByName)
                                namedOperand(fn.arguments().value(a).data(), false);
                    }
                }
                // Arguments and dynamically parsed name expressions can perform
                // accesses in any order. Do not reuse pre-line values within them.
                if (!simpleBuiltin(fn)) st.barrier = st.frameBarrier = true;
            } else if (node.kind() == NodeKind::UnaryOp) {
                const auto& unary = static_cast<const UnaryOpNode&>(node);
                if (unary.op().type() == TokenType::INCREMENT || unary.op().type() == TokenType::DECREMENT) {
                    if (const auto* v = variable(unary.operand().data())) {
                        const auto name = v->name().toUpper();
                        noteAccess(*v, true);
                        const int id = addVariable(name, boundDecl(*v), v->valueType());
                        recordType(id, v->valueType());
                    }
                    st.barrier = st.frameBarrier = true;
                }
            }
        });
    });
    // A compiled template may retain a direct variable instead of a StrForm root.
    if (current.argument.kind == ArgKind::FormStr || current.is("RETURNFORM"))
        forEachExpression(current, stringExpression);
    if (AstBuilder::printInfo(current).mode == AstBuilder::PrintArgMode::FormStr && current.printTemplate) {
        for (const auto& part : current.printTemplate->rawParts) {
            if (part.expression) stringExpression(*part.expression);
            if (part.width) stringExpression(*part.width);
        }
        for (const auto& part : current.printTemplate->parts)
            if (part.expression) stringExpression(*part.expression);
    }
    for (const QString& name : names) m_output.stringVariables.append({id(i), name});

    m_frameEscapes |= st.frameBarrier;
    if (m_function) m_function->unknownVariableEffects |= st.frameBarrier;
}

void SegmentValues::collectLoops() {
    // Check incoming edges once. The minimum and maximum predecessor of each
    // point suffice to reject every edge into a loop's interior from outside.
    std::vector<int> first(size_t(m_lines), m_lines), last(size_t(m_lines), -1);
    for (int i = 0; i < m_lines; ++i) {
        if (!m_flow.lines.at(i).reachable) continue;
        for (const int next : m_flow.lines.at(i).next) {
            first[size_t(next)] = std::min(first[size_t(next)], i);
            last[size_t(next)] = std::max(last[size_t(next)], i);
        }
    }
    for (int head = 0; head < m_lines; ++head) {
        auto& open = m_statements[size_t(head)];
        const auto op = line(head).runnerInstruction;
        if (!open.active || open.barrier || !countedOp(op)) continue;
        const int latch = m_data.loopEndLines.value(m_flow.begin + head, -1) - m_flow.begin;
        if (latch <= head || latch >= m_lines) continue;
        const auto closer = line(latch).runnerInstruction;
        const bool isFor = op == Op::FOR;
        if (isFor ? closer != Op::NEXT || !open.overwrite || !arg(line(head).argument.params, 2)
                  : closer != Op::REND && closer != Op::LOOP) continue;
        bool safe = true;
        for (int i = head + 1; safe && i <= latch; ++i) {
            const auto& st = m_statements[size_t(i)];
            if (!m_flow.lines.at(i).reachable) continue;
            if (first[size_t(i)] < head || last[size_t(i)] > latch
                || !safeLoopControl(line(i).runnerInstruction)) {
                safe = false;
                break;
            }
            if (st.barrier || (i != latch && (isFor ? st.targetId == open.targetId
                : line(i).runnerInstruction == Op::REPEAT
                    || (st.target && st.target->name().compare(u"COUNT", Qt::CaseInsensitive) == 0)))) {
                safe = false;
                break;
            }
            for (const int next : m_flow.lines.at(i).next) {
                if (i == latch && (next == head + 1 || next == latch + 1)) continue;
                if (next <= i || next > latch) { safe = false; break; }
            }
        }
        for (const int next : m_flow.lines.at(head).next)
            if (next != head + 1 && next != latch + 1) safe = false;
        if (!safe) continue;
        m_loopFacts[m_flow.begin + head].stableCounter = true;
        if (!isFor) continue;
        const auto& args = line(head).argument.params;
        const auto step = args.size() == 3 ? Range{Interval{1, 1}} : evaluate(arg(args, 3), {});
        if (!step || step->min != step->max || (step->min != -1 && step->min != 1)) continue;
        open.loop = int(m_loops.size());
        m_statements[size_t(latch)].loop = open.loop;
        m_loops.push_back({head, latch, open.slot, step->min, {}, {}, false});
    }
}

eravar::VariableKey SegmentValues::storageKey(const VariableNode& v) const {
    const auto* decl = boundDecl(v);
    if (v.characterData || (decl && (decl->isArg || decl->isReference || decl->isReferenceByName)))
        return {};
    switch (v.accessKind) {
    case Access::GlobalInt1: case Access::GlobalInt2: case Access::GlobalInt3:
    case Access::GlobalStr1: case Access::GlobalStr2: case Access::GlobalStr3:
        return v.accessKey;
    case Access::System:
        if (registerCell(v) || v.name().compare(u"COUNT", Qt::CaseInsensitive) == 0)
            return {eravar::kGlobalScope, eravar::internName(v.name())};
        return {};
    case Access::Dynamic:
        if (!decl && registerCell(v)) return {eravar::kGlobalScope, eravar::internName(v.name())};
        return {};
    default:
        return {};
    }
}

std::optional<AffineIndex> SegmentValues::affineIndex(const ExpressionNode& node,
    eravar::VariableKey counter, Range counterRange) const {
    if (node.constantIndex.isInvalid() || node.markupTemplate) return {};
    const auto constant = [](qint64 n) { return AffineIndex{0, n, {n, n}}; };
    if (node.constantIndex.isValid()) return constant(node.constantIndex.value);
    if (!node.isInteger()) return {};
    if (node.kind() == NodeKind::Literal) return constant(static_cast<const LiteralNode&>(node).intValue());
    if (const auto* v = variable(&node)) {
        if (counterRange && zeroCell(*v) && storageKey(*v) == counter)
            return AffineIndex{1, 0, *counterRange};
        if (const auto value = evaluate(v, {})) return constant(value->min);
        return {};
    }

    TokenType op;
    std::optional<AffineIndex> lhs, rhs;
    if (node.kind() == NodeKind::UnaryOp) {
        const auto& unary = static_cast<const UnaryOpNode&>(node);
        op = unary.op().type();
        if (!unary.operand() || (op != TokenType::PLUS && op != TokenType::MINUS)) return {};
        lhs = constant(0);
        rhs = affineIndex(*unary.operand(), counter, counterRange);
    } else if (node.kind() == NodeKind::BinaryOp) {
        const auto& bin = static_cast<const BinaryOpNode&>(node);
        op = bin.op().type();
        if (!bin.left() || !bin.right() || (op != TokenType::PLUS && op != TokenType::MINUS
                                          && op != TokenType::MULTIPLY)) return {};
        lhs = affineIndex(*bin.left(), counter, counterRange);
        rhs = affineIndex(*bin.right(), counter, counterRange);
    } else {
        return {};
    }
    if (!lhs || !rhs) return {};
    const auto range = binary(op, lhs->range, rhs->range);
    if (!range) return {}; // Runtime saturates arithmetic that overflows.
    qint64 scale = 0, offset = 0;
    if (op == TokenType::PLUS) {
        if (qAddOverflow(lhs->scale, rhs->scale, &scale) || qAddOverflow(lhs->offset, rhs->offset, &offset)) return {};
    } else if (op == TokenType::MINUS) {
        if (qSubOverflow(lhs->scale, rhs->scale, &scale) || qSubOverflow(lhs->offset, rhs->offset, &offset)) return {};
    } else {
        if (lhs->scale && rhs->scale) return {};
        if (lhs->scale) std::swap(lhs, rhs);
        if (qMulOverflow(lhs->offset, rhs->scale, &scale) || qMulOverflow(lhs->offset, rhs->offset, &offset)) return {};
    }
    return AffineIndex{scale, offset, *range};
}

void SegmentValues::analyzeLoopAccesses(int head, LoopFact& fact, eravar::VariableKey counter,
                                       Range counterRange, qint64 step) const {
    const auto op = line(head).runnerInstruction;
    const int latch = m_data.loopEndLines.value(m_flow.begin + head, -1) - m_flow.begin;
    if (latch <= head || latch >= m_lines || line(latch).isError || !line(latch).argument.typeOk
        || line(latch).skipDebugExecution || (countedOp(op) && counter.isNull())) return;
    struct AccessSite {
        LoopAccessFact fact;
        QList<std::optional<AffineIndex>> indices;
    };
    constexpr qsizetype pairBudget = 4096;
    QList<AccessSite> sites;
    bool modeled = true;
    bool safeBody = true;
    static const VariableConfig defaultSizes;
    const auto& config = m_input.variableConfig ? *m_input.variableConfig : defaultSizes;
    if (countedOp(op) && (op == Op::REPEAT || !boundDecl(*m_statements[size_t(head)].target))
        && config.getSize1D(eravar::nameOf(counter.name)) <= 0) return;
    const auto access = [&](int i, const VariableNode& v, bool write) {
        if (!modeled || (!write && v.accessKind == Access::Const && v.indices().isEmpty())) return;
        const auto key = storageKey(v);
        if (key.isNull() || sites.size() == pairBudget) { modeled = false; return; }
        if (key == counter) {
            if (write) { modeled = false; return; }
            if (zeroCell(v)) return; // The induction coordinate is supplied by the loop.
        }
        const auto* decl = boundDecl(v);
        const int rank = decl ? decl->dimension : 1;
        if (rank <= 0 || rank > 3 || v.indices().size() > rank) { modeled = false; return; }
        // An explicit single index on a multidimensional slot is a flat offset.
        // Do not compare it coordinate-wise with a multidimensional access.
        const bool flat = rank > 1 && v.indices().size() == 1;
        const int axes = flat ? 1 : rank;
        AccessSite site{{m_flow.begin + i, v.span(), key, write}, {}};
        for (int n = 0; n < axes; ++n) {
            const auto idx = v.indices().value(n);
            std::optional<AffineIndex> affine = idx ? affineIndex(*idx, counter, counterRange)
                                                  : std::optional{AffineIndex{}};
            // Runtime narrows to int, so disjoint 64-bit indices alone are insufficient.
            if (affine && (affine->range.min < std::numeric_limits<int>::min()
                           || affine->range.max > std::numeric_limits<int>::max())) affine.reset();
            const qint64 size = flat ? decl->elementCount : decl ? decl->lengths.value(n)
                : config.getSize1D(v.name().toUpper());
            if (!affine || affine->range.min < 0 || affine->range.max >= size) safeBody = false;
            site.indices.append(affine);
        }
        sites.append(std::move(site));
    };
    const int first = op == Op::WHILE ? head : head + 1;
    const int last = op == Op::DO ? latch : latch - 1;
    for (int i = first; i <= last && modeled; ++i) {
        if (!m_flow.lines.at(i).reachable) continue;
        const auto& current = line(i);
        if (!current.isInstruction() || current.skipDebugExecution) continue;
        const auto& st = m_statements[size_t(i)];
        if (!st.active || st.barrier) return;
        const auto read = [&](const ExpressionNode& root) {
            walkExpression(root, [&](const ExpressionNode& node) {
                if (const auto* v = variable(&node)) access(i, *v, false);
                if (node.markupTemplate || node.kind() == NodeKind::Function || node.kind() == NodeKind::StrForm)
                    modeled = false;
                if (node.kind() == NodeKind::BinaryOp) {
                    const auto op = static_cast<const BinaryOpNode&>(node).op().type();
                    if (((op == TokenType::DIVIDE || op == TokenType::MODULO) && !evaluate(&node, {}))
                        || (op == TokenType::MULTIPLY && node.isString())) safeBody = false;
                }
            });
        };
        if (!current.assignOperator.isEmpty()) {
            const auto& op = current.assignOperator;
            const bool overwrite = op == u"=" || op == u"'=";
            const bool increment = op == u"++" || op == u"--";
            const bool compound = increment || op == u"+=" || op == u"-=" || op == u"*=" || op == u"/=" || op == u"%="
                || op == u"&=" || op == u"|=" || op == u"^=" || op == u"<<=" || op == u">>=";
            if (!st.target || (!st.source && !increment) || current.assignmentAsts.size() > 1 || (!overwrite && !compound)
                || (st.target->isString() && op != u"'=")) return;
            if (op == u"/=" || op == u"%=") safeBody = false;
            access(i, *st.target, true);
            if (compound) access(i, *st.target, false);
            for (const auto& index : st.target->indices())
                if (index) read(*index);
            if (st.source) read(*st.source);
        } else {
            // I/O and other unmodeled instructions can have effects beyond user storage.
            switch (current.runnerInstruction) {
            case Op::WHILE: case Op::LOOP:
                if (i != head && i != latch) return;
                [[fallthrough]];
            case Op::SIF: case Op::If: case Op::ElseIf:
                if (!current.condition) return;
                read(*current.condition);
                break;
            case Op::Else: case Op::EndIf:
                break;
            default:
                return;
            }
        }
    }
    if (!modeled) return;

    const auto count = sites.size();
    QList<int> writers;
    for (int i = 0; i < count; ++i)
        if (sites.at(i).fact.write) writers.append(i);
    const auto writes = writers.size();
    // Bound quadratic work and published memory. An omitted result stays Unknown.
    if (writes * (count - writes) + writes * (writes + 1) / 2 > pairBudget) return;

    for (const auto& site : std::as_const(sites)) fact.accesses.append(site.fact);
    const bool multiple = !fact.maxIterations || *fact.maxIterations > 1;
    bool anyDependence = false;
    for (int writer : std::as_const(writers)) {
        const auto& a = sites.at(writer);
        for (int other = 0; other < count; ++other) {
            const auto& b = sites.at(other);
            if (b.fact.write && other < writer) continue;
            bool mayDepend = multiple && a.fact.storage == b.fact.storage;
            if (mayDepend && a.indices.size() == b.indices.size()) {
                for (int n = 0; n < a.indices.size(); ++n) {
                    const auto& x = a.indices.at(n);
                    const auto& y = b.indices.at(n);
                    if (x && y && disjointIterations(*x, *y, step, fact.maxIterations)) {
                        mayDepend = false;
                        break;
                    }
                }
            }
            fact.accessPairs.append({writer, other, mayDepend});
            anyDependence |= mayDepend;
        }
    }
    if (anyDependence) fact.dependence = LoopDependence::MayDepend;
    else if (safeBody) fact.dependence = LoopDependence::Independent;
}

void SegmentValues::publishLoops() {
    for (int head = 0; head < m_lines; ++head) {
        const auto& open = line(head);
        const auto& statement = m_statements[size_t(head)];
        const auto op = open.runnerInstruction;
        if (!countedOp(op) && op != Op::WHILE && op != Op::DO) continue;
        auto& fact = m_loopFacts[m_flow.begin + head];
        if (!statement.active || statement.barrier || m_flow.uncertain || !m_seen[size_t(head)]) continue;
        const auto before = row(head);
        if (op == Op::FOR && fact.stableCounter) {
            const auto& args = open.argument.params;
            const auto start = writeValue(head, before);
            auto state = std::vector<Range>(before.begin(), before.end());
            state[size_t(statement.slot)] = start;
            const auto end = evaluate(arg(args, 2), state);
            const auto step = args.size() == 3 ? Range{Interval{1, 1}} : evaluate(arg(args, 3), state);
            const qint64 stride = step && step->min == step->max ? step->min : 0;
            Range counterRange;
            if (start && end && step && step->min == step->max) {
                fact.maxIterations = stride >= 0
                    ? countedIterations(start->min, end->max, stride)
                    : countedIterations(start->max, end->min, stride);
                if (stride > 0 && start->min < end->max)
                    counterRange = Interval{start->min, end->max - 1};
                if (stride < 0 && start->max > end->min)
                    counterRange = Interval{end->min + 1, start->max};
            }
            analyzeLoopAccesses(head, fact, storageKey(*statement.target), counterRange, stride);
        } else if (op == Op::REPEAT) {
            // The opener resets COUNT before evaluating the count. COUNT is not an interval slot.
            const auto count = evaluate(open.condition.data(), before);
            if (count && (fact.stableCounter || count->max <= 0))
                fact.maxIterations = quint64(std::max(qint64(0), count->max));
            const auto name = QStringLiteral("COUNT");
            if (fact.stableCounter && !m_input.variables.find(name, m_scope)) {
                const auto range = count && count->max > 0 ? Range{Interval{0, count->max - 1}} : Range{};
                analyzeLoopAccesses(head, fact, {eravar::kGlobalScope, eravar::internName(name)}, range, 1);
            }
        } else if (op == Op::WHILE) {
            const auto test = evaluate(open.condition.data(), before);
            if (test && test->min == 0 && test->max == 0) fact.maxIterations = 0;
            analyzeLoopAccesses(head, fact, {}, {}, 0);
        } else if (op == Op::DO) {
            const int latch = m_data.loopEndLines.value(m_flow.begin + head, -1) - m_flow.begin;
            if (latch <= head || latch >= m_lines) continue;
            const auto test = evaluate(line(latch).condition.data(), {});
            if (test && test->min == 0 && test->max == 0) fact.maxIterations = 1;
            analyzeLoopAccesses(head, fact, {}, {}, 0);
        }
    }
    if (!m_loopFacts.isEmpty()) {
        auto& script = m_output.loops[m_script];
        for (auto it = m_loopFacts.cbegin(); it != m_loopFacts.cend(); ++it) script.insert(it.key(), it.value());
    }
}

Range SegmentValues::writeValue(int i, std::span<const Range> state) const {
    const auto& st = m_statements[size_t(i)];
    if (st.barrier || !st.exactTarget || st.slot < 0 || !st.target->isInteger()) return {};
    const auto& current = line(i);
    if (current.runnerInstruction == Op::NEXT) {
        if (st.loop < 0 || !m_loops[size_t(st.loop)].known) return {};
        const auto& loop = m_loops[size_t(st.loop)];
        return binary(TokenType::PLUS, loop.body, Interval{loop.step, loop.step});
    }
    if (st.overwrite) return evaluate(st.source, state);
    TokenType op;
    const auto& assign = current.assignOperator;
    if (assign == u"+=" || assign == u"++") op = TokenType::PLUS;
    else if (assign == u"-=" || assign == u"--") op = TokenType::MINUS;
    else if (assign == u"*=") op = TokenType::MULTIPLY;
    else if (assign == u"/=") op = TokenType::DIVIDE;
    else if (assign == u"%=") op = TokenType::MODULO;
    else return {};
    const auto operand = st.source ? evaluate(st.source, state) : Range{Interval{1, 1}};
    return binary(op, state[size_t(st.slot)], operand);
}

void SegmentValues::solve() {
    m_states.assign(size_t(m_lines * m_width), {});
    m_seen.assign(size_t(m_lines), false);
    if (!m_flow.lines.first().reachable) return;
    std::vector<bool> queued(size_t(m_lines), false);
    QList<int> work{0};
    m_seen[0] = queued[0] = true;
    for (const auto& info : m_variables) {
        if (info.slot >= 0 && info.frameLocal && info.bounded)
            row(0)[size_t(info.slot)] = info.facts.values;
    }
    std::vector<Range> after(static_cast<size_t>(m_width));
    while (!work.isEmpty()) {
        const int i = work.takeLast();
        queued[size_t(i)] = false;
        const auto& st = m_statements[size_t(i)];
        const auto before = row(i);
        std::copy(before.begin(), before.end(), after.begin());
        if (st.barrier) {
            for (size_t slot = 0; slot < after.size(); ++slot) {
                if (st.frameBarrier || !m_variables[size_t(m_slotIds[slot])].frameLocal)
                    after[slot].reset();
            }
        }
        if (st.slot >= 0) after[size_t(st.slot)] = writeValue(i, before);
        const auto* loop = st.loop < 0 ? nullptr : &m_loops[size_t(st.loop)];
        const auto& flow = m_flow.lines.at(i);
        int chosen = -2;
        if (!st.barrier && flow.whenTrue != -2 && flow.whenFalse != -2) {
            if (const auto test = evaluate(line(i).condition.data(), before)) {
                if (test->min == 0 && test->max == 0) chosen = flow.whenFalse;
                else if (test->min > 0 || test->max < 0) chosen = flow.whenTrue;
            }
        }
        for (const int next : flow.next) {
            if (chosen != -2 && next != chosen && (next == flow.whenTrue || next == flow.whenFalse))
                continue;
            if (loop && loop->known) {
                if (next == loop->head + 1) {
                    if (!loop->body) continue;
                    after[size_t(loop->slot)] = loop->body;
                } else if (i == loop->latch) {
                    after[size_t(loop->slot)] = loop->finished;
                } else {
                    if (!loop->canSkip) continue;
                    // An empty loop still writes its start value.
                    after[size_t(loop->slot)] = writeValue(i, before);
                }
            }
            auto incoming = row(next);
            bool changed = !m_seen[size_t(next)];
            if (changed) {
                std::copy(after.begin(), after.end(), incoming.begin());
                m_seen[size_t(next)] = true;
            } else {
                for (size_t s = 0; s < incoming.size(); ++s) {
                    if (!incoming[s]) continue;
                    const auto& value = after[s];
                    if (value && value->min >= incoming[s]->min && value->max <= incoming[s]->max) continue;
                    // Every cycle has a non-increasing edge. Widening there
                    // keeps arbitrary ERB loops from enumerating their values.
                    if (value && next > i) incoming[s] = hull(*incoming[s], *value);
                    else incoming[s].reset();
                    changed = true;
                }
            }
            if (changed && !queued[size_t(next)]) {
                queued[size_t(next)] = true;
                work.append(next);
            }
        }
    }
}

void SegmentValues::liveness() {
    quint64 candidates = 0;
    for (const auto& info : m_variables) {
        if (info.frameLocal && info.slot >= 0) candidates |= quint64(1) << info.slot;
    }
    if (!candidates) return;
    std::vector<quint64> live(size_t(m_lines), 0);
    std::vector<std::vector<int>> predecessors(static_cast<size_t>(m_lines));
    QList<int> work;
    std::vector<bool> queued(size_t(m_lines), false);
    for (int i = 0; i < m_lines; ++i) {
        if (!m_seen[size_t(i)]) continue;
        queued[size_t(i)] = true;
        work.append(i);
        for (const int next : m_flow.lines.at(i).next)
            predecessors[size_t(next)].push_back(i);
    }
    const auto liveOut = [&](int i) {
        quint64 result = 0;
        for (const int next : m_flow.lines.at(i).next) result |= live[size_t(next)];
        return result;
    };
    while (!work.isEmpty()) {
        const int i = work.takeLast();
        queued[size_t(i)] = false;
        const auto& st = m_statements[size_t(i)];
        quint64 before = liveOut(i);
        if (st.frameBarrier) before = candidates;
        else if (st.overwrite && st.slot >= 0) before &= ~(quint64(1) << st.slot);
        before |= st.reads & candidates;
        if (live[size_t(i)] == before) continue;
        live[size_t(i)] = before;
        for (const int pred : predecessors[size_t(i)]) {
            if (queued[size_t(pred)]) continue;
            queued[size_t(pred)] = true;
            work.append(pred);
        }
    }
    for (int i = 0; i < m_lines; ++i) {
        const auto& st = m_statements[size_t(i)];
        if (!m_seen[size_t(i)] || st.barrier || !st.overwrite || st.slot < 0
            || line(i).runnerInstruction == Op::FOR) continue;
        const quint64 bit = quint64(1) << st.slot;
        if ((candidates & bit) && !(liveOut(i) & bit))
            m_output.deadStores.append({id(i), m_variables[size_t(st.targetId)].facts.name});
    }
}

void SegmentValues::publish() {
    for (int i = 0; i < m_lines; ++i) {
        const auto& st = m_statements[size_t(i)];
        if (!st.active) continue;
        if (!m_flow.uncertain && !m_seen[size_t(i)]) continue;
        const auto before = m_flow.uncertain ? std::span<const Range>{} : std::span<const Range>{row(i)};
        if (st.targetId >= 0) recordRange(st.targetId, m_flow.uncertain ? Range{} : writeValue(i, before));
        if (m_flow.uncertain) continue;
        quint64 reads = st.reads;
        while (reads) {
            const int slot = std::countr_zero(reads);
            reads &= reads - 1;
            if (!before[size_t(slot)]) continue;
            const auto& info = m_variables[size_t(m_slotIds[size_t(slot)])];
            m_output.values.append({id(i), info.facts.name, *before[size_t(slot)]});
        }
        const auto state = st.barrier || line(i).runnerInstruction == Op::FOR
            ? std::span<const Range>{} : before;
        const auto firstFact = m_output.indices.size();
        forEachExpression(line(i), [&](const ExpressionNode& root) {
            walkExpression(root, [&](const ExpressionNode& node) {
                const auto* v = variable(&node);
                if (!v || v->indices().isEmpty()) return;
                const auto& name = v->name();
                // Bound REF nodes deliberately have no lengths. Their shape
                // is supplied by their actual argument at runtime.
                for (int n = 0; n < v->indices().size(); ++n) {
                    const auto* subscript = v->indices().at(n).data();
                    if (!subscript) continue;
                    const auto& constant = subscript->constantIndex;
                    if (constant.isInvalid()) continue;
                    const auto value = constant.isValid()
                        ? Range{Interval{constant.value, constant.value}} : evaluate(subscript, state);
                    if (!value || value->min < std::numeric_limits<int>::min()
                        || value->max > std::numeric_limits<int>::max()) continue;
                    const int dim = indexbounds::elementDimension(n, v->dimension, v->characterData,
                                                                  int(v->indices().size()));
                    if (dim < 0) continue;
                    const int size = indexSize(*v, dim, m_input.variableConfig);
                    const auto bound = indexbounds::classifyInterval(*value, size);
                    if (bound == indexbounds::IntervalBounds::Unknown) continue;
                    const auto first = m_output.indices.cbegin() + firstFact;
                    const auto same = [&](const IndexFact& fact) {
                        return fact.variable == name && fact.index == n && fact.size == size
                            && fact.value.min == value->min && fact.value.max == value->max;
                    };
                    if (std::none_of(first, m_output.indices.cend(), same))
                        m_output.indices.append({id(i), name, n, *value, size, bound});
                }
            });
        });
    }
    for (auto& info : m_variables) {
        if (info.frameLocal && m_frameEscapes) info.facts.values.reset();
        info.facts.pureLocal = info.frameLocal && !m_frameEscapes && !m_flow.uncertain;
        if (info.facts.scope.isEmpty() && info.facts.writtenTypes.isEmpty()) continue;
        m_output.variables.append(std::move(info.facts));
    }
}

void SegmentValues::run() {
    if (!m_scope.isEmpty()) {
        for (const auto& decl : m_input.variables.localsOfRef(m_scope))
            addVariable(decl.name.toUpper(), &decl, decl.type);
    }
    const auto prepareTarget = [&](Statement& st, const VariableNode* target) {
        if (!target || target->readOnly) { st.barrier = true; return; }
        st.target = target;
        const auto name = target->name().toUpper();
        const auto* decl = boundDecl(*target);
        noteAccess(*target, true);
        st.targetId = addVariable(name, decl, target->valueType());
        if (target->accessKind == Access::Param
            || (target->accessKind == Access::Dynamic && (decl || !registerCell(*target)))
            || (decl && (decl->isReference || decl->isReferenceByName))) {
            st.barrier = true;
            return;
        }
        if (!m_flow.uncertain && zeroCell(*target)) {
            st.slot = track(*target, st.targetId);
            st.exactTarget = st.slot >= 0;
        }
    };
    for (int i = 0; i < m_lines; ++i) {
        const auto& current = line(i);
        auto& st = m_statements[size_t(i)];
        st.active = (m_flow.uncertain || m_flow.lines.at(i).reachable) && current.isInstruction()
            && !current.isError && current.argument.typeOk && !current.skipDebugExecution;
        if (!st.active) continue;
        if (!current.assignOperator.isEmpty()) {
            prepareTarget(st, variable(arg(current.arguments, 0)));
            const auto& values = current.assignmentAsts;
            st.source = values.isEmpty() ? arg(current.arguments, 1) : values.first().data();
            if (values.size() > 1) st.exactTarget = false;
            st.overwrite = (current.assignOperator == u"=" || current.assignOperator == u"'=")
                && values.size() <= 1 && st.source && st.slot >= 0 && zeroCell(*st.target);
            if (!values.isEmpty()) {
                for (const auto& value : values)
                    if (value) recordType(st.targetId, value->valueType());
            } else if (st.source) {
                recordType(st.targetId, st.source->valueType());
            } else if (st.target) {
                recordType(st.targetId, st.target->valueType());
            }
        } else if (current.runnerInstruction == Op::FOR) {
            prepareTarget(st, variable(arg(current.argument.params, 0)));
            st.source = arg(current.argument.params, 1);
            st.overwrite = st.target && st.slot >= 0 && st.source && zeroCell(*st.target);
            recordType(st.targetId, OperandType::Int);
        } else if (current.runnerInstruction == Op::NEXT) {
            const int head = current.jumpTo - m_flow.begin;
            if (head >= 0 && head < i && line(head).runnerInstruction == Op::FOR) {
                prepareTarget(st, variable(arg(line(head).argument.params, 0)));
                if (st.target) noteAccess(*st.target, false);
                // NEXT re-evaluates the original lvalue indices.
                if (st.target && !zeroCell(*st.target)) st.barrier = true;
                recordType(st.targetId, OperandType::Int);
            } else {
                st.barrier = true;
            }
        } else {
            st.barrier = !readOnlyInstruction(current);
            if (m_function) {
                const auto op = current.runnerInstruction;
                const int head = current.jumpTo - m_flow.begin;
                const bool repeatLatch = op == Op::REND || (op == Op::LOOP && head >= 0 && head < i
                                                           && line(head).runnerInstruction == Op::REPEAT);
                if (op == Op::REPEAT || repeatLatch) m_function->globalWrites.insert(QStringLiteral("COUNT"));
                if (repeatLatch) m_function->globalReads.insert(QStringLiteral("COUNT"));
                if (op == Op::RETURN && !current.instructionToken.has(InstructionSuffix::Method))
                    m_function->globalWrites.insert(QStringLiteral("RESULT"));
                if (op == Op::RETURNFORM && !current.arguments.isEmpty())
                    m_function->globalWrites.insert(QStringLiteral("RESULTS"));
            }
            if (current.argument.kind == ArgKind::VarSet || current.argument.kind == ArgKind::Swap
                || current.argument.kind == ArgKind::Power || current.argument.kind == ArgKind::Times
                || current.argument.kind == ArgKind::Bit || current.argument.kind == ArgKind::GetInt
                || current.argument.kind == ArgKind::VarStr) {
                const auto& params = current.argument.params;
                prepareTarget(st, variable(arg(params.isEmpty() ? current.arguments : params, 0)));
                if (st.target) recordType(st.targetId, st.target->valueType());
            }
        }
        if (st.targetId >= 0 && st.slot < 0)
            st.slot = m_variables[size_t(st.targetId)].slot; // forget after an unknown element write
    }
    for (int i = 0; !m_flow.uncertain && i < int(m_variables.size()); ++i) {
        auto& info = m_variables[size_t(i)];
        if (!info.frameLocal || info.slot >= 0 || m_width == 64
            || qint64(m_lines) * (m_width + 1) > 262144) continue;
        info.slot = m_width++;
        m_slotIds.push_back(i);
    }
    for (int i = 0; i < m_lines; ++i) {
        auto& st = m_statements[size_t(i)];
        if (st.targetId >= 0 && st.slot < 0) st.slot = m_variables[size_t(st.targetId)].slot;
        if (line(i).runnerInstruction == Op::NEXT && st.slot >= 0)
            st.reads |= quint64(1) << st.slot;
        scan(i);
    }
    if (!m_flow.uncertain) {
        collectLoops();
        solve();
        // The first solution treats each NEXT's counter as unknown. Its FOR
        // entry states still bound every start/end that we can prove without
        // assuming the loop invariant. The second solution applies that proof.
        bool refined = false;
        for (auto& loop : m_loops) {
            if (!m_seen[size_t(loop.head)]) continue;
            auto state = std::vector<Range>(row(loop.head).begin(), row(loop.head).end());
            const auto start = writeValue(loop.head, state);
            state[size_t(loop.slot)] = start; // FOR evaluates end after writing start
            const auto end = evaluate(arg(line(loop.head).argument.params, 2), state);
            if (!start || !end) continue;
            loop.known = refined = true;
            loop.finished = end; // unit step reaches the exclusive bound exactly
            loop.canSkip = loop.step > 0 ? start->max >= end->min : start->min <= end->max;
            if (loop.step == 1 && start->min < end->max)
                loop.body = Interval{start->min, end->max - 1};
            if (loop.step == -1 && start->max > end->min)
                loop.body = Interval{end->min + 1, start->max};
        }
        if (refined) solve();
        if (!m_frameEscapes) liveness();
    }
    publishLoops();
    publish();
    if (!m_flow.uncertain) {
        for (int i = 0; i < m_lines; ++i) m_flow.lines[i].reachable = m_seen[size_t(i)];
    }
}

} // namespace

void analyzeVariables(const Input& input, const QString& script, const ScriptData& data,
                      SegmentFlow& flow, FunctionFacts* function, QHash<const UserFunctionDecl*, bool>& frameSafe,
                      ProgramFacts& output) {
    if (!flow.lines.isEmpty()) SegmentValues(input, script, data, flow, function, frameSafe, output).run();
}

} // namespace astanalysis::detail
