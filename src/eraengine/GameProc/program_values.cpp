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
#include "effect_summary.h"
#include "image_effect.h"

#include <QVarLengthArray>

#include <QtNumeric>
#include <algorithm>
#include <bit>
#include <iterator>
#include <limits>
#include <numeric>
#include <span>
#include <vector>

#include "ast/build/ast_builder.h"
#include "ast/tables/system_variables.h"
#include "variable_config.h"
#include "variable_storage.h"
#include "ast/tables/variable_table.h"

namespace astanalysis::detail {
namespace {
using Interval = indexbounds::IntInterval;
using Range = std::optional<Interval>;
using Op = RunnerInstruction;
using Access = VariableNode::AccessKind;
using Segment = execution::SsaIr::Segment;
using ValueOp = Segment::Op;
constexpr auto minimum = std::numeric_limits<qint64>::min();
constexpr auto maximum = std::numeric_limits<qint64>::max();
const VariableConfig& defaultVariableSizes() {
    static const VariableConfig sizes;
    return sizes;
}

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

int systemSize1D(const Input& input, const QString& name, const VariableConfig& fallback) {
    if (input.variableStorage) {
        if (const auto size = input.variableStorage->fixedSystemIntSize(name)) return *size;
    } else if (input.variableConfig && sysvar::systemStorageNames().contains(name)) {
        // Configured extents alone do not guarantee a resize succeeded.
        return 0;
    }
    const auto& config = input.variableConfig ? *input.variableConfig : fallback;
    return int(std::min<qint64>(config.getSize1D(name), VariableStorage::kMaxMultiDimElements));
}

int indexSize(const VariableNode& node, int dim, const Input& input) {
    if (node.accessKind == Access::Param) return 0;
    const auto name = node.name().toUpper();
    if (node.accessKind == Access::System && dim == 0 && input.variableConfig
        && sysvar::systemStorageNames().contains(name))
        return systemSize1D(input, name, *input.variableConfig);
    if (!node.lengths.isEmpty()) return node.lengths.value(dim);
    const auto* config = input.variableConfig;
    if (!config) return 0;
    if (name.endsWith(u"NAME") || name == u"CDFLAGNAME1" || name == u"CDFLAGNAME2"
        || name == u"LOCAL" || name == u"LOCALS" || name == u"LOCALF"
        || name == u"ARG" || name == u"ARGS" || name == u"ARGF") return 0;
    const auto meta = sysvar::systemVariableMetadataDyn(name.toStdString());
    if (!isKnown(meta.type) || node.indices().size() != meta.dimension + int(meta.characterData))
        return 0;
    if (meta.characterData || meta.dimension == 1) return systemSize1D(input, name, *config);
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
    return expressionEffects(fn).pure();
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

void blockLoop(LoopFact& fact, LoopReason reason, const LineId& line) {
    fact.reason = reason;
    fact.reasonLines = {line};
}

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
    bool imageEffect = false;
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
                  Segment& segment, FunctionFacts* function, QHash<const UserFunctionDecl*, bool>& frameSafe,
                  ProgramFacts& output)
        : m_input(input), m_script(script), m_data(data), m_segment(segment), m_output(output),
          m_function(function), m_frameSafe(frameSafe), m_scope(line(0).scopeKey), m_lines(segment.lines.size()),
          m_statements(size_t(m_lines)), m_freshFrame(function && function->normalCallFrame) {}

    void run(std::span<const LoopCandidate>, const VisitSsa&);

private:
    const LogicalLine& line(int i) const { return m_data.lines.at(m_segment.begin + i); }
    LineId id(int i) const { return {m_script, m_segment.begin + i}; }
    int addVariable(const QString&, const VariableDecl*, OperandType);
    int track(const VariableNode&, int);
    int allocateSlot(int id);
    int findVariable(const VariableNode&) const;
    int findSlot(const VariableNode&, bool exact = true) const;
    void scan(int i);
    void collectLoops(std::span<const LoopCandidate>);
    void publishLoops();
    void analyzeLoopAccesses(LoopFact&) const;
    eravar::VariableKey storageKey(const VariableNode&) const;
    std::optional<AffineIndex> affineIndex(const ExpressionNode&, eravar::VariableKey counter,
                                          Range counterRange) const;
    void noteAccess(const VariableNode&, bool write);
    const VariableDecl* boundDecl(const VariableNode&) const;
    Range evaluate(const ExpressionNode*, std::span<const Range>) const;
    Range writeValue(int, std::span<const Range>) const;
    void solve(bool recordEdges);
    Segment::Id lowerValue(const ExpressionNode*, Segment::Row&) const;
    bool lowerAssignment(int, Segment::Row&) const;
    Segment::Id storeScalar(const Statement&, Segment::Row&, Segment::Id) const;
    void lowerRow(int, Segment::Row&) const;
    bool canReportDeadStores() const;
    void analyzeSsa(const VisitSsa&, bool reportDeadStores);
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
    Segment& m_segment;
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
    std::vector<QList<int>> m_feasibleSuccessors;
    int m_width = 0;
    int m_imageCell = -1;
    int m_printPositionCell = -1;
    int m_guiReaderCell = -1;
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
            && info.facts.defaultValue.isValid() && !m_segment.uncertain) {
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

int SegmentValues::allocateSlot(int id) {
    auto& info = m_variables[size_t(id)];
    if (info.slot >= 0) return info.slot;
    // One interval per tracked slot per program point, capped at roughly 6 MiB.
    // Exceeding either budget drops facts only for the additional slots.
    if (m_width == 64 || qint64(m_lines) * (m_width + 1) > 262144) return -1;
    info.slot = m_width++;
    m_slotIds.push_back(id);
    return info.slot;
}

int SegmentValues::track(const VariableNode& node, int id) {
    const auto& info = m_variables[size_t(id)];
    if (info.slot >= 0) return info.slot;
    const bool keyed = node.accessKind == Access::GlobalInt1 || node.accessKind == Access::GlobalStr1;
    if (!node.readOnly && ((keyed && info.decl && scalar(*info.decl))
                           || (!info.decl && registerCell(node))) && zeroCell(node)
        && (node.isInteger() || info.frameLocal))
        return allocateSlot(id);
    return -1;
}

int SegmentValues::findVariable(const VariableNode& node) const {
    if (node.accessKind != Access::GlobalInt1 && node.accessKind != Access::GlobalStr1
        && !registerCell(node)) return -1;
    const auto* decl = boundDecl(node);
    const QString scope = decl && decl->scope == VarScope::Local ? decl->scopeKey : QString();
    return m_byName.value(qMakePair(scope, node.name().toUpper()), -1);
}

int SegmentValues::findSlot(const VariableNode& node, bool exact) const {
    if (exact && !zeroCell(node)) return -1;
    const int id = findVariable(node);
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
    st.imageEffect = execution::instructionImageEffect(current) != execution::ImageEffect::None;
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
                    const int id = findVariable(*v);
                    if (id >= 0) {
                        const auto& info = m_variables[size_t(id)];
                        // Read-only frame locals need a slot only on first use.
                        const int slot = !m_segment.uncertain && info.frameLocal ? allocateSlot(id) : info.slot;
                        if (slot >= 0) st.reads |= quint64(1) << slot;
                    }
                }
                return;
            }
            if (node.kind() == NodeKind::StrForm) {
                stringExpression(node);
            } else if (node.kind() == NodeKind::Function) {
                const auto& fn = static_cast<const FunctionNode&>(node);
                const auto* spec = fn.builtinSpec();
                const bool unknownEffects = fn.isUserFunction() || !spec;
                st.imageEffect |= unknownEffects || execution::builtinImageEffect(spec->op) != execution::ImageEffect::None;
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

void SegmentValues::collectLoops(std::span<const LoopCandidate> candidates) {
    if (candidates.empty()) return;
    // Check incoming edges once. The minimum and maximum predecessor of each
    // point suffice to reject every edge into a loop's interior from outside.
    std::vector<int> first(size_t(m_lines), m_lines), last(size_t(m_lines), -1);
    for (int i = 0; i < m_lines; ++i) {
        if (m_segment.uncertain || !m_segment.lines.at(i).reachable) continue;
        for (const int next : m_segment.lines.at(i).next) {
            first[size_t(next)] = std::min(first[size_t(next)], i);
            last[size_t(next)] = std::max(last[size_t(next)], i);
        }
    }
    for (const auto& candidate : candidates) {
        const int head = candidate.head - m_segment.begin;
        auto& open = m_statements[size_t(head)];
        const auto op = line(head).runnerInstruction;
        auto& fact = m_loopFacts[m_segment.begin + head];
        fact.head = id(head);
        const int latch = m_data.ir().exit(candidate.head).secondary - m_segment.begin;
        fact.tail = {m_script, -1};
        const bool isFor = op == Op::FOR;
        if (isFor) {
            if (const auto* target = variable(arg(line(head).argument.params, 0))) {
                fact.counter = target->name();
                fact.counterStorage = storageKey(*target);
            }
        } else if (op == Op::REPEAT) {
            fact.counter = QStringLiteral("COUNT");
            if (!m_input.variables.find(fact.counter, m_scope))
                fact.counterStorage = {eravar::kGlobalScope, eravar::internName(fact.counter)};
        }
        if (!candidate.paired || latch <= head || latch >= m_lines) {
            blockLoop(fact, LoopReason::InvalidLoop, fact.head);
            continue;
        }
        fact.tail = id(latch);
        if (m_segment.uncertain) {
            blockLoop(fact, LoopReason::UncertainControlFlow, fact.head);
            continue;
        }
        if (!m_segment.lines.at(head).reachable) {
            blockLoop(fact, LoopReason::Unreachable, fact.head);
            continue;
        }
        if (!open.active || line(latch).isError || !line(latch).argument.typeOk
            || line(latch).skipDebugExecution) {
            blockLoop(fact, LoopReason::InvalidLoop, open.active ? fact.tail : fact.head);
            continue;
        }
        if (open.barrier) {
            blockLoop(fact, LoopReason::UnmodeledEffect, fact.head);
            continue;
        }
        if (countedOp(op)) {
            const auto* decl = isFor && open.target ? boundDecl(*open.target) : nullptr;
            if (fact.counterStorage.isNull() || (isFor && (!open.overwrite || !open.target->isInteger()
                    || !arg(line(head).argument.params, 2)))
                || (!decl && systemSize1D(m_input, fact.counter, defaultVariableSizes()) <= 0)) {
                blockLoop(fact, LoopReason::UnstableCounter, fact.head);
                continue;
            }
        }
        fact.reason = LoopReason::None;
        const int back = op == Op::WHILE ? head : head + 1;
        for (int i = head + 1; i <= latch && fact.reason == LoopReason::None; ++i) {
            const auto& st = m_statements[size_t(i)];
            if (!m_segment.lines.at(i).reachable) continue;
            if (first[size_t(i)] < head || last[size_t(i)] > latch) {
                blockLoop(fact, LoopReason::ExternalEntry, id(i));
            } else if (!safeLoopControl(line(i).runnerInstruction)) {
                blockLoop(fact, LoopReason::UnsupportedControl, id(i));
            } else if (line(i).isError || !line(i).argument.typeOk) {
                blockLoop(fact, LoopReason::InvalidLoop, id(i));
            } else if (st.barrier) {
                blockLoop(fact, LoopReason::UnmodeledEffect, id(i));
            } else if (i != latch && (isFor ? st.targetId == open.targetId : op == Op::REPEAT
                       && (line(i).runnerInstruction == Op::REPEAT || (st.target
                           && st.target->name().compare(u"COUNT", Qt::CaseInsensitive) == 0)))) {
                blockLoop(fact, LoopReason::UnstableCounter, id(i));
            } else {
                for (const int next : m_segment.lines.at(i).next) {
                    if (i == latch && (next == back || next == latch + 1)) continue;
                    if (next <= i || next > latch) {
                        blockLoop(fact, LoopReason::UnsupportedControl, id(i));
                        break;
                    }
                }
            }
        }
        for (const int next : m_segment.lines.at(head).next)
            if (next != head + 1 && next != latch + 1)
                blockLoop(fact, LoopReason::UnsupportedControl, fact.head);
        if (fact.reason != LoopReason::None || !countedOp(op)) continue;
        fact.stableCounter = true;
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
        // D–Z are native registers backed by named global slots. Binding leaves
        // them Dynamic, but only when no scoped declaration or parameter won.
        if (!decl && registerCell(v) && v.name().front().toUpper() >= u'D')
            return {eravar::kGlobalScope, eravar::internName(v.name())};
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
        if (const auto value = evaluate(v, {}); value && value->min == value->max) return constant(value->min);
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

void SegmentValues::analyzeLoopAccesses(LoopFact& fact) const {
    const int head = fact.head.line - m_segment.begin;
    const int latch = fact.tail.line - m_segment.begin;
    const auto op = line(head).runnerInstruction;
    const auto counter = fact.counterStorage;
    constexpr qsizetype pairBudget = 4096;
    const auto reject = [&](LoopReason reason, int i) {
        if (fact.reason == LoopReason::None) blockLoop(fact, reason, id(i));
    };
    // Counted-loop operands are evaluated once, outside the iteration. Their
    // effects still need to be modeled before certifying the loop.
    if (countedOp(op)) {
        forEachExpression(line(head), [&](const ExpressionNode& root) {
            walkExpression(root, [&](const ExpressionNode& node) {
                if (node.markupTemplate || node.kind() == NodeKind::Function || node.kind() == NodeKind::StrForm)
                    reject(LoopReason::UnmodeledEffect, head);
                if (const auto* v = variable(&node); v && v->accessKind != Access::Const && storageKey(*v).isNull())
                    reject(v->accessKind == Access::Pseudo ? LoopReason::UnmodeledEffect : LoopReason::UnknownStorage, head);
            });
        });
        if (fact.reason != LoopReason::None) return;
    }
    bool comparable = true;
    const auto access = [&](int i, const VariableNode& v, bool write) {
        if (!comparable || (!write && v.accessKind == Access::Const && v.indices().isEmpty())) return;
        const auto key = storageKey(v);
        if (key.isNull() || fact.accesses.size() == pairBudget) {
            const auto reason = v.accessKind == Access::Pseudo ? LoopReason::UnmodeledEffect
                : key.isNull() ? LoopReason::UnknownStorage : LoopReason::AnalysisBudget;
            reject(reason, i);
            comparable = false;
            return;
        }
        if (key == counter) {
            if (write) {
                reject(LoopReason::UnstableCounter, i);
                comparable = false;
                return;
            }
            if (zeroCell(v)) return; // The induction coordinate is supplied by the loop.
        }
        const auto* decl = boundDecl(v);
        const int rank = decl ? decl->dimension : 1;
        if (decl && (decl->elementCount <= 0 || decl->elementCount > VariableStorage::kMaxMultiDimElements)) {
            reject(LoopReason::UnprovenIndexBounds, i);
            comparable = false;
            return;
        }
        if (rank <= 0 || rank > 3 || v.indices().size() > rank) {
            reject(LoopReason::UnknownStorage, i);
            comparable = false;
            return;
        }
        // An explicit single index on a multidimensional slot is a flat offset.
        // Do not compare it coordinate-wise with a multidimensional access.
        const bool flat = rank > 1 && v.indices().size() < 2;
        const int axes = flat ? 1 : rank;
        LoopAccessFact site{m_segment.begin + i, v.span(), key, write, flat, {}};
        for (int n = 0; n < axes; ++n) {
            const auto idx = v.indices().value(n);
            std::optional<AffineIndex> affine = idx ? affineIndex(*idx, counter, fact.counterRange)
                                                  : std::optional{AffineIndex{}};
            // Runtime narrows to int, so disjoint 64-bit indices alone are insufficient.
            if (affine && (affine->range.min < std::numeric_limits<int>::min()
                           || affine->range.max > std::numeric_limits<int>::max())) affine.reset();
            const qint64 size = flat ? decl->elementCount : decl ? decl->lengths.value(n)
                : systemSize1D(m_input, v.name().toUpper(), defaultVariableSizes());
            LoopSubscriptFact subscript{idx ? idx->span() : SourceSpan{}, 0, 0, {}};
            if (!affine) {
                reject(LoopReason::UnknownSubscript, i);
            } else {
                subscript.coefficient = affine->scale;
                subscript.offset = affine->offset;
                subscript.range = affine->range;
                if (affine->range.min < 0 || affine->range.max >= size)
                    reject(LoopReason::UnprovenIndexBounds, i);
            }
            site.subscripts.append(subscript);
        }
        fact.accesses.append(std::move(site));
    };
    const int first = op == Op::WHILE ? head : head + 1;
    const int last = op == Op::DO ? latch : latch - 1;
    for (int i = first; i <= last && comparable; ++i) {
        if (!m_segment.lines.at(i).reachable) continue;
        const auto& current = line(i);
        if (!current.isInstruction() || current.skipDebugExecution) continue;
        const auto& st = m_statements[size_t(i)];
        if (!st.active || st.barrier) {
            reject(LoopReason::UnmodeledEffect, i);
            return;
        }
        const auto read = [&](const ExpressionNode& root) {
            walkExpression(root, [&](const ExpressionNode& node) {
                if (const auto* v = variable(&node)) access(i, *v, false);
                if (node.markupTemplate || node.kind() == NodeKind::Function || node.kind() == NodeKind::StrForm) {
                    reject(LoopReason::UnmodeledEffect, i);
                    comparable = false;
                }
                if (node.kind() == NodeKind::BinaryOp) {
                    const auto op = static_cast<const BinaryOpNode&>(node).op().type();
                    if (((op == TokenType::DIVIDE || op == TokenType::MODULO) && !evaluate(&node, {}))
                        || (op == TokenType::MULTIPLY && node.isString())) reject(LoopReason::UnmodeledEffect, i);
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
                || (st.target->isString() && op != u"'=")) {
                reject(LoopReason::UnmodeledEffect, i);
                return;
            }
            if (op == u"/=" || op == u"%=") reject(LoopReason::UnmodeledEffect, i);
            access(i, *st.target, true);
            if (compound) access(i, *st.target, false);
            for (const auto& index : st.target->indices())
                if (index) read(*index);
            if (st.source) read(*st.source);
        } else {
            const auto effects = instructionEffects(current);
            if (!effects.pure()) {
                reject(LoopReason::UnmodeledEffect, i);
                return;
            }
            // I/O and other unmodeled instructions can have effects beyond user storage.
            switch (current.runnerInstruction) {
            case Op::WHILE: case Op::LOOP:
                if (i != head && i != latch) {
                    reject(LoopReason::UnsupportedControl, i);
                    return;
                }
                [[fallthrough]];
            case Op::SIF: case Op::If: case Op::ElseIf:
                if (!current.condition) {
                    reject(LoopReason::InvalidLoop, i);
                    return;
                }
                read(*current.condition);
                break;
            case Op::Else: case Op::EndIf:
                break;
            default:
                reject(LoopReason::UnmodeledEffect, i);
                return;
            }
        }
    }
    if (!comparable) return;

    const auto count = fact.accesses.size();
    QList<int> writers;
    for (int i = 0; i < count; ++i)
        if (fact.accesses.at(i).write) writers.append(i);
    const auto writes = writers.size();
    // Bound quadratic work and published memory.
    if (writes * (count - writes) + writes * (writes + 1) / 2 > pairBudget) {
        reject(LoopReason::AnalysisBudget, head);
        return;
    }

    const bool multiple = !fact.maxIterations || *fact.maxIterations > 1;
    QSet<int> conflictLines;
    for (int writer : std::as_const(writers)) {
        const auto& a = fact.accesses.at(writer);
        for (int other = 0; other < count; ++other) {
            const auto& b = fact.accesses.at(other);
            if (b.write && other < writer) continue;
            bool mayDepend = multiple && a.storage == b.storage;
            if (mayDepend && a.flat == b.flat && a.subscripts.size() == b.subscripts.size()) {
                for (int n = 0; n < a.subscripts.size(); ++n) {
                    const auto& x = a.subscripts.at(n);
                    const auto& y = b.subscripts.at(n);
                    if (x.range && y.range && disjointIterations({x.coefficient, x.offset, *x.range},
                        {y.coefficient, y.offset, *y.range}, fact.step.value_or(0), fact.maxIterations)) {
                        mayDepend = false;
                        break;
                    }
                }
            }
            fact.accessPairs.append({writer, other, mayDepend});
            if (mayDepend) {
                conflictLines.insert(a.line);
                conflictLines.insert(b.line);
            }
        }
    }
    if (fact.reason != LoopReason::None) return;
    if (!conflictLines.isEmpty()) {
        fact.dependence = LoopDependence::MayDepend;
        fact.reason = LoopReason::OverlappingAccesses;
        auto sorted = conflictLines.values();
        std::sort(sorted.begin(), sorted.end());
        for (int pc : std::as_const(sorted)) fact.reasonLines.append({m_script, pc});
    } else if (countedOp(op) && fact.maxIterations && fact.step && *fact.step != 0) {
        fact.dependence = LoopDependence::Independent;
    } else {
        reject(LoopReason::UnprovenIterationSpace, head);
    }
}

void SegmentValues::publishLoops() {
    for (auto it = m_loopFacts.begin(); it != m_loopFacts.end(); ++it) {
        auto& fact = it.value();
        const int head = fact.head.line - m_segment.begin;
        const auto& open = line(head);
        const auto& statement = m_statements[size_t(head)];
        const auto op = open.runnerInstruction;
        if (!statement.active || statement.barrier || m_segment.uncertain) continue;
        if (!m_seen[size_t(head)]) {
            fact.stableCounter = false;
            blockLoop(fact, LoopReason::Unreachable, fact.head);
            continue;
        }
        const auto before = row(head);
        if (op == Op::FOR && fact.stableCounter) {
            const auto& args = open.argument.params;
            const auto start = writeValue(head, before);
            auto state = std::vector<Range>(before.begin(), before.end());
            state[size_t(statement.slot)] = start;
            const auto end = evaluate(arg(args, 2), state);
            const auto step = args.size() == 3 ? Range{Interval{1, 1}} : evaluate(arg(args, 3), state);
            if (step && step->min == step->max) fact.step = step->min;
            if (start && end && fact.step) {
                const auto stride = *fact.step;
                fact.maxIterations = stride >= 0
                    ? countedIterations(start->min, end->max, stride)
                    : countedIterations(start->max, end->min, stride);
                if (stride > 0 && start->min < end->max)
                    fact.counterRange = Interval{start->min, end->max - 1};
                if (stride < 0 && start->max > end->min)
                    fact.counterRange = Interval{end->min + 1, start->max};
            }
        } else if (op == Op::REPEAT) {
            // The opener resets COUNT before evaluating the count. COUNT is not an interval slot.
            fact.step = 1;
            const auto count = evaluate(open.condition.data(), before);
            if (count && (fact.stableCounter || count->max <= 0))
                fact.maxIterations = quint64(std::max(qint64(0), count->max));
            if (count && count->max > 0 && fact.stableCounter)
                fact.counterRange = Interval{0, count->max - 1};
        } else if (op == Op::WHILE) {
            const auto test = evaluate(open.condition.data(), before);
            if (test && test->min == 0 && test->max == 0) fact.maxIterations = 0;
        } else if (op == Op::DO && fact.tail.line >= 0) {
            const auto test = evaluate(line(fact.tail.line - m_segment.begin).condition.data(), {});
            if (test && test->min == 0 && test->max == 0) fact.maxIterations = 1;
        }
        if (fact.reason == LoopReason::None) analyzeLoopAccesses(fact);
    }
    if (!m_loopFacts.isEmpty()) {
        auto& script = m_output.loops[m_script];
        for (auto it = m_loopFacts.cbegin(); it != m_loopFacts.cend(); ++it) script.insert(it.key(), it.value());
    }
}

TokenType compoundOperator(QStringView op) {
    if (op == u"+=" || op == u"++") return TokenType::PLUS;
    if (op == u"-=" || op == u"--") return TokenType::MINUS;
    if (op == u"*=") return TokenType::MULTIPLY;
    if (op == u"/=") return TokenType::DIVIDE;
    if (op == u"%=") return TokenType::MODULO;
    if (op == u"&=") return TokenType::BIT_AND;
    if (op == u"|=") return TokenType::BIT_OR;
    if (op == u"^=") return TokenType::BIT_XOR;
    if (op == u"<<=") return TokenType::SHIFT_LEFT;
    if (op == u">>=") return TokenType::SHIFT_RIGHT;
    return TokenType::UNKNOWN;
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
    const auto op = compoundOperator(current.assignOperator);
    if (op == TokenType::UNKNOWN) return {};
    const auto operand = st.source ? evaluate(st.source, state) : Range{Interval{1, 1}};
    return binary(op, state[size_t(st.slot)], operand);
}

void SegmentValues::solve(bool recordEdges) {
    m_states.assign(size_t(m_lines * m_width), {});
    m_seen.assign(size_t(m_lines), false);
    if (recordEdges) m_feasibleSuccessors.assign(size_t(m_lines), {});
    if (!m_segment.lines.first().reachable) return;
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
        const auto& block = m_segment.lines.at(i);
        int chosen = -2;
        if (!st.barrier && block.whenTrue != -2 && block.whenFalse != -2) {
            if (const auto test = evaluate(line(i).condition.data(), before)) {
                if (test->min == 0 && test->max == 0) chosen = block.whenFalse;
                else if (test->min > 0 || test->max < 0) chosen = block.whenTrue;
            }
        }
        for (const int next : block.next) {
            if (chosen != -2 && next != chosen && (next == block.whenTrue || next == block.whenFalse))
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
            // Keep every edge selected by the interval solver. Later widening
            // may add edges, but cannot take back an earlier possibility.
            if (recordEdges) {
                auto& successors = m_feasibleSuccessors[size_t(i)];
                if (!successors.contains(next)) successors.append(next);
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

bool keyedStorage(const VariableNode& node) {
    switch (node.accessKind) {
    case Access::GlobalInt1: case Access::GlobalInt2: case Access::GlobalInt3:
    case Access::GlobalStr1: case Access::GlobalStr2: case Access::GlobalStr3:
        return !node.accessKey.isNull();
    default:
        return false;
    }
}

Segment::Id SegmentValues::lowerValue(const ExpressionNode* node, Segment::Row& row) const {
    constexpr auto invalid = Segment::invalid;
    if (!node || node->markupTemplate) return invalid;
    const auto type = node->valueType();
    switch (node->kind()) {
    case NodeKind::Literal: {
        const auto& literal = static_cast<const LiteralNode&>(*node);
        if (literal.isInteger()) return row.literal(type, QVariant::fromValue(literal.intValue()));
        if (literal.isString()) return row.literal(type, QVariant(literal.strValue()));
        if (literal.isFloat()) return row.literal(type, QVariant(literal.floatValue()));
        return invalid;
    }
    case NodeKind::Variable: {
        const auto& v = static_cast<const VariableNode&>(*node);
        const int slot = findSlot(v);
        if (slot >= 0) return row.current(slot);
        if (!keyedStorage(v)) return invalid;
        QVarLengthArray<Segment::Id, 5> inputs{row.current(m_width)};
        for (const auto& index : v.indices()) {
            const auto value = lowerValue(index.data(), row);
            if (value == invalid) return invalid;
            inputs.append(value);
        }
        // A dynamic subscript into partially promoted storage may select its
        // promoted cell. Let the opaque path retain that dependency.
        if (findSlot(v, false) >= 0) return invalid;
        return row.load(type, v.accessKey, {inputs.data(), size_t(inputs.size())});
    }
    case NodeKind::UnaryOp: {
        const auto& unary = static_cast<const UnaryOpNode&>(*node);
        const auto token = unary.op().type();
        if (token == TokenType::INCREMENT || token == TokenType::DECREMENT) return invalid;
        const auto operand = lowerValue(unary.operand().data(), row);
        if (operand == invalid) return invalid;
        return row.operation(ValueOp::Unary, type, {operand}, token);
    }
    case NodeKind::BinaryOp: {
        const auto& binary = static_cast<const BinaryOpNode&>(*node);
        const auto left = lowerValue(binary.left().data(), row);
        const auto right = lowerValue(binary.right().data(), row);
        if (left == invalid || right == invalid) return invalid;
        return row.operation(ValueOp::Binary, type, {left, right}, binary.op().type());
    }
    case NodeKind::If: {
        const auto& branch = static_cast<const IfNode&>(*node);
        const auto condition = lowerValue(branch.condition().data(), row);
        const auto whenTrue = lowerValue(branch.thenExpr().data(), row);
        const auto whenFalse = lowerValue(branch.elseExpr().data(), row);
        if (condition == invalid || whenTrue == invalid || whenFalse == invalid) return invalid;
        return row.operation(ValueOp::Select, type, {condition, whenTrue, whenFalse});
    }
    case NodeKind::Function: case NodeKind::StrForm:
        return invalid;
    }
    return invalid;
}

bool SegmentValues::lowerAssignment(int i, Segment::Row& row) const {
    constexpr auto invalid = Segment::invalid;
    const auto& st = m_statements[size_t(i)];
    const auto& current = line(i);
    const auto& assign = current.assignOperator;
    if (assign.isEmpty() || !st.target || current.assignmentAsts.size() > 1) return false;
    const auto type = st.target->valueType();
    if ((!st.exactTarget && (st.slot >= 0 || !keyedStorage(*st.target)))
        || (st.source && st.source->valueType() != type)) return false;
    const bool overwrite = assign == u"=" || assign == u"'=";
    const bool increment = assign == u"++" || assign == u"--";
    const auto token = compoundOperator(assign);
    if (!overwrite && (!st.exactTarget || type != OperandType::Int || token == TokenType::UNKNOWN))
        return false;
    auto value = increment ? row.literal(OperandType::Int, QVariant::fromValue(qint64(1)))
                           : lowerValue(st.source, row);
    if (value == invalid) return false;
    if (!overwrite) value = row.operation(ValueOp::Binary, type, {row.current(st.slot), value}, token);
    if (st.exactTarget) {
        storeScalar(st, row, value);
    } else {
        QVarLengthArray<Segment::Id, 5> inputs{row.current(m_width), value};
        for (const auto& index : st.target->indices()) {
            const auto subscript = lowerValue(index.data(), row);
            if (subscript == invalid) return false;
            inputs.append(subscript);
        }
        row.observe(row.storeMemory(m_width, st.target->accessKey, {inputs.data(), size_t(inputs.size())}));
    }
    return true;
}

Segment::Id SegmentValues::storeScalar(const Statement& st, Segment::Row& row, Segment::Id value) const {
    // Evaluating a discarded RHS can still raise a runtime error.
    row.observe(value);
    const auto store = row.define(ValueOp::Store, st.slot, value);
    if (!m_variables[size_t(st.targetId)].frameLocal) {
        // An externally visible scalar write participates in the same state
        // chain as memory writes and unknown observers.
        const Segment::Id inputs[]{row.current(m_width), store};
        const auto& facts = m_variables[size_t(st.targetId)].facts;
        const auto key = eravar::VariableKey{eravar::internName(facts.scope), eravar::internName(facts.name)};
        row.observe(row.storeMemory(m_width, key, inputs));
    }
    return store;
}

void SegmentValues::lowerRow(int i, Segment::Row& row) const {
    const auto& st = m_statements[size_t(i)];
    if (!st.active) return;
    const auto& current = line(i);
    const auto op = current.runnerInstruction;
    switch (op) {
    case Op::Else: case Op::EndIf: case Op::CaseElse: case Op::EndSelect:
    case Op::Catch: case Op::EndCatch: case Op::WEND:
        return;
    default:
        break;
    }
    const auto guiAccess = current.guiAccess();
    const bool hasPrintPosition = guiAccess != GuiAccess::None;
    Segment::Id printPosition = hasPrintPosition ? row.current(m_printPositionCell) : Segment::invalid;
    if (st.imageEffect) {
        // A placement observes both resources. Pixel-only operations have no
        // cursor operand and can still be batched independently of text output.
        const Segment::Id inputs[]{row.current(m_imageCell), printPosition};
        row.observe(row.define(ValueOp::ImageEffect, m_imageCell,
                               std::span{inputs}.first(hasPrintPosition ? 2 : 1)));
    }
    if (guiAccess == GuiAccess::Read) {
        const Segment::Id inputs[]{printPosition, row.current(m_guiReaderCell)};
        // The current GUI version remains available to both readers and writers.
        printPosition = row.define(ValueOp::GuiRead, m_guiReaderCell, inputs);
        row.observe(printPosition);
    } else if (hasPrintPosition) {
        QVarLengthArray<Segment::Id, 3> inputs{printPosition};
        if (st.imageEffect) inputs.append(row.current(m_imageCell));
        if (m_guiReaderCell >= 0) inputs.append(row.current(m_guiReaderCell));
        const auto effect = guiAccess == GuiAccess::Barrier ? ValueOp::GuiBarrier : ValueOp::PrintEffect;
        printPosition = row.define(effect, m_printPositionCell, {inputs.data(), size_t(inputs.size())});
        row.observe(printPosition);
    }
    bool definedCounter = false;
    if (!st.barrier) {
        if (!current.assignOperator.isEmpty() && row.attempt([&] { return lowerAssignment(i, row); })) return;
        if (op == Op::FOR && st.exactTarget && st.source && st.source->isInteger()) {
            Segment::Id start = Segment::invalid;
            if (row.attempt([&] { return (start = lowerValue(st.source, row)) != Segment::invalid; })) {
                definedCounter = true;
                const auto counter = storeScalar(st, row, start);
                // End and step read the state *after* the counter is assigned.
                // The loop frame's captured bounds travel in the shared state.
                if (row.attempt([&] {
                    const auto& params = current.argument.params;
                    const auto end = lowerValue(arg(params, 2), row);
                    const auto step = params.size() == 3 ? row.literal(OperandType::Int, QVariant::fromValue(qint64(1)))
                                                         : lowerValue(arg(params, 3), row);
                    if (end == Segment::invalid || step == Segment::invalid) return false;
                    const Segment::Id inputs[]{row.current(m_width), counter, end, step};
                    row.observe(row.define(ValueOp::Clobber, m_width, row.opaque(inputs)));
                    return true;
                })) return;
            }
        }
        if ((op == Op::If || op == Op::ElseIf || op == Op::SIF || op == Op::WHILE)
            && row.attempt([&] {
                const auto predicate = lowerValue(line(i).condition.data(), row);
                if (predicate == Segment::invalid) return false;
                row.observe(predicate);
                return true;
            })) return;
    }
    // Calls, implicit writes and expressions with unknown evaluation order
    // consume prior state and produce a new version. Potentially affected
    // scalar cells get separate clobber definitions.
    QVarLengthArray<Segment::Id, 8> inputs{row.current(m_width)};
    if (hasPrintPosition) inputs.append(printPosition);
    quint64 reads = st.reads;
    if ((!st.overwrite || definedCounter) && st.slot >= 0) reads |= quint64(1) << st.slot;
    for (int slot = 0; slot < m_width; ++slot) {
        const bool local = m_variables[size_t(m_slotIds[size_t(slot)])].frameLocal;
        if ((reads & (quint64(1) << slot)) || (st.barrier && (st.frameBarrier || !local)))
            inputs.append(row.current(slot));
    }
    const auto effect = row.opaque({inputs.data(), size_t(inputs.size())});
    row.observe(row.define(ValueOp::Clobber, m_width, effect));
    for (int slot = 0; slot < m_width; ++slot) {
        const bool local = m_variables[size_t(m_slotIds[size_t(slot)])].frameLocal;
        if ((slot == st.slot && !definedCounter) || (st.barrier && (st.frameBarrier || !local)))
            row.define(ValueOp::Clobber, slot, effect);
    }
}

bool SegmentValues::canReportDeadStores() const {
    return !m_frameEscapes && std::any_of(m_slotIds.begin(), m_slotIds.end(), [&](int id) {
        return m_variables[size_t(id)].frameLocal;
    });
}

void SegmentValues::analyzeSsa(const VisitSsa& visitSsa, bool reportDeadStores) {
    std::vector<Segment::Cell> cells;
    cells.reserve(size_t(m_width) + 4);
    for (const int id : m_slotIds) {
        const auto& info = m_variables[size_t(id)];
        const auto& facts = info.facts;
        cells.push_back({facts.declaredType, {eravar::internName(facts.scope), eravar::internName(facts.name)},
                         info.frameLocal ? facts.defaultValue : QVariant{}});
    }
    // Memory, pixels and ordered console effects have separate SSA chains.
    cells.push_back({OperandType::Void, {}, {}});
    if (std::ranges::any_of(m_statements, &Statement::imageEffect)) {
        m_imageCell = int(cells.size());
        cells.push_back({OperandType::Void, {}, {}});
    }
    for (int i = 0; i < m_lines; ++i) {
        if (const auto* position = line(i).printPositionVariable(); position && m_printPositionCell < 0) {
            m_printPositionCell = int(cells.size());
            cells.push_back({position->valueType(), position->accessKey, {}});
        }
        if (line(i).guiAccess() == GuiAccess::Read && m_guiReaderCell < 0) {
            m_guiReaderCell = int(cells.size());
            cells.push_back({OperandType::Void, {}, {}});
        }
        if (m_printPositionCell >= 0 && m_guiReaderCell >= 0) break;
    }
    m_segment.lowerValues(m_feasibleSuccessors, cells,
                          [this](int i, Segment::Row& row) { lowerRow(i, row); });
    if (visitSsa) visitSsa(id(0), m_segment);
    if (!reportDeadStores) return;
    const auto used = m_segment.usedValues();
    std::vector<bool> dead(size_t(m_lines), false);
    for (Segment::Id value = 0; value < m_segment.size(); ++value) {
        const auto& def = m_segment.value(value);
        if (def.op != ValueOp::Store && def.op != ValueOp::Clobber) continue;
        const auto& st = m_statements[size_t(def.row)];
        if (st.slot < 0 || m_segment.cell(def.cell).sourceSlot != st.slot || !st.overwrite
            || st.barrier || line(def.row).runnerInstruction == Op::FOR)
            continue;
        if (m_variables[size_t(st.targetId)].frameLocal && !used.at(value)) dead[size_t(def.row)] = true;
    }
    for (int i = 0; i < m_lines; ++i) {
        if (dead[size_t(i)])
            m_output.deadStores.append({id(i), m_variables[size_t(m_statements[size_t(i)].targetId)].facts.name});
    }
}

void SegmentValues::publish() {
    for (int i = 0; i < m_lines; ++i) {
        const auto& st = m_statements[size_t(i)];
        if (!st.active) continue;
        if (!m_segment.uncertain && !m_seen[size_t(i)]) continue;
        const auto before = m_segment.uncertain ? std::span<const Range>{} : std::span<const Range>{row(i)};
        if (st.targetId >= 0) recordRange(st.targetId, m_segment.uncertain ? Range{} : writeValue(i, before));
        if (m_segment.uncertain) continue;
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
                if (const auto* decl = boundDecl(*v); decl && (decl->elementCount <= 0
                    || decl->elementCount > VariableStorage::kMaxMultiDimElements)) return;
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
                    const int size = indexSize(*v, dim, m_input);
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
        info.facts.pureLocal = info.frameLocal && !m_frameEscapes && !m_segment.uncertain;
        if (info.facts.scope.isEmpty() && info.facts.writtenTypes.isEmpty()) continue;
        m_output.variables.append(std::move(info.facts));
    }
}

void SegmentValues::run(std::span<const LoopCandidate> candidates, const VisitSsa& visitSsa) {
    // Keep the declarations alive for the segment and avoid the execution
    // cache in localsOfRef(), which is written on a cache miss.
    const auto locals = m_scope.isEmpty() ? QList<VariableDecl>{} : m_input.variables.localsOf(m_scope);
    for (const auto& decl : locals) addVariable(decl.name.toUpper(), &decl, decl.type);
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
        if (!m_segment.uncertain && zeroCell(*target)) {
            st.slot = track(*target, st.targetId);
            st.exactTarget = st.slot >= 0;
        }
    };
    for (int i = 0; i < m_lines; ++i) {
        const auto& current = line(i);
        auto& st = m_statements[size_t(i)];
        st.active = (m_segment.uncertain || m_segment.lines.at(i).reachable) && current.isInstruction()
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
            const int head = current.jumpTo - m_segment.begin;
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
            // Counted BREAK advances the saved counter before taking the exit
            // edge. Without its captured stride/target, forget values and keep
            // stores live instead of propagating the pre-BREAK state.
            st.barrier = !readOnlyInstruction(current) || m_segment.lines.at(i).advancesCounterOnBreak;
            if (m_function) {
                const auto op = current.runnerInstruction;
                const int head = current.jumpTo - m_segment.begin;
                const bool repeatLatch = op == Op::REND || (op == Op::LOOP && head >= 0 && head < i
                                                           && line(head).runnerInstruction == Op::REPEAT);
                const auto effects = instructionEffects(current, repeatLatch);
                m_function->globalReads.unite(effects.implicitReads);
                m_function->globalWrites.unite(effects.implicitWrites);
                m_function->unknownVariableEffects |= effects.unknownStorage;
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
    for (int i = 0; i < m_lines; ++i) scan(i);
    for (int i = 0; i < m_lines; ++i) {
        auto& st = m_statements[size_t(i)];
        if (st.targetId >= 0 && st.slot < 0) st.slot = m_variables[size_t(st.targetId)].slot;
        if (line(i).runnerInstruction == Op::NEXT && st.slot >= 0)
            st.reads |= quint64(1) << st.slot;
    }
    collectLoops(candidates);
    if (!m_segment.uncertain) {
        const bool reportDeadStores = canReportDeadStores();
        const bool needSsa = visitSsa || reportDeadStores;
        solve(needSsa);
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
        if (refined) solve(needSsa);
        if (needSsa) analyzeSsa(visitSsa, reportDeadStores);
    }
    publishLoops();
    publish();
    if (!m_segment.uncertain) {
        for (int i = 0; i < m_lines; ++i) m_segment.lines[i].reachable = m_seen[size_t(i)];
    }
}

} // namespace

void analyzeVariables(const Input& input, const QString& script, const ScriptData& data,
                      Segment& segment, std::span<const LoopCandidate> candidates, FunctionFacts* function,
                      QHash<const UserFunctionDecl*, bool>& frameSafe, ProgramFacts& output,
                      const VisitSsa& visitSsa) {
    if (!segment.lines.isEmpty())
        SegmentValues(input, script, data, segment, function, frameSafe, output).run(candidates, visitSsa);
}

} // namespace astanalysis::detail
