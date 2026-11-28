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

#include "ast_optimizer.h"
#include "game_base_data.h"

#include "ast/ast_builder.h"
#include "ast/parse_diagnostic.h"
#include "ast/print_template.h"
#include "ast/variable_table.h"
#include "save_variable_map.h"

#include <algorithm>
#include <iterator>
#include <limits>
#include <variant>

namespace astanalysis {
namespace {
using Access = VariableNode::AccessKind;
using Op = RunnerInstruction;
using Mode = AstBuilder::HtmlPrintMode;
constexpr int maxSteps = 4096;
constexpr int maxSegmentSteps = 262144;
constexpr int maxCandidates = 16;
constexpr int maxPending = 64;
constexpr int maxParts = 128;
constexpr int maxLength = 65536;

bool htmlPrint(Mode mode) {
    return mode == Mode::Default || mode == Mode::Right || mode == Mode::Left || mode == Mode::Island;
}

struct Cell {
    Access access;
    eravar::VariableKey key;
    int index;
    friend bool operator==(const Cell&, const Cell&) = default;
};
struct PreparedText {
    QString text;
    QSharedPointer<CompiledPrintTemplate> markup;
    friend bool operator==(const PreparedText&, const PreparedText&) = default;
};
using Part = std::variant<QString, Cell, PreparedText>;
using Demand = QList<Part>;
using Demands = QList<Demand>;

struct TraceState {
    int line;
    Demand demand;
    friend bool operator==(const TraceState&, const TraceState&) = default;
    friend size_t qHash(const TraceState& state, size_t seed) noexcept {
        seed = qHash(state.line, seed);
        for (const auto& part : state.demand) {
            if (const auto* text = std::get_if<QString>(&part)) {
                seed = qHashMulti(seed, part.index(), *text);
            } else if (const auto* cell = std::get_if<Cell>(&part)) {
                seed = qHashMulti(seed, part.index(), int(cell->access), cell->key.packed(), cell->index);
            } else {
                const auto& prepared = std::get<PreparedText>(part);
                seed = qHashMulti(seed, part.index(), prepared.text, prepared.markup.data());
            }
        }
        return seed;
    }
};

const VariableNode* variable(const ExpressionNode* node) {
    return node && node->kind() == NodeKind::Variable ? static_cast<const VariableNode*>(node) : nullptr;
}

std::optional<qint64> integer(const ExpressionNode* node) {
    if (!node || node->markupTemplate || node->constantIndex.isInvalid()
        || node->kind() != NodeKind::Literal || !node->isInteger()) return {};
    return static_cast<const LiteralNode&>(*node).intValue();
}

std::optional<int> declaredStringOffset(const VariableNode& node, const VariableDecl& decl) {
    if (decl.elementCount <= 0) return {};
    const auto& indices = node.indices();
    const auto indexAt = [&](qsizetype dimension) -> std::optional<qint64> {
        const auto* subscript = indices.at(dimension).data();
        if (subscript && subscript->isInteger() && !subscript->markupTemplate && subscript->constantIndex.isValid())
            return subscript->constantIndex.value;
        return integer(subscript);
    };
    if (indices.isEmpty()) return 0;
    if (indices.size() == 1) {
        const auto index = indexAt(0);
        if (!index || *index < 0 || *index >= decl.elementCount) return {};
        return int(*index);
    }
    if (indices.size() > decl.lengths.size() || decl.strides.size() != decl.lengths.size()) return {};
    qint64 offset = 0;
    for (qsizetype dimension = 0; dimension < indices.size(); ++dimension) {
        const auto index = indexAt(dimension);
        if (!index || *index < 0 || *index >= decl.lengths.at(dimension)) return {};
        offset += *index * decl.strides.at(dimension);
    }
    if (offset >= decl.elementCount) return {};
    return int(offset);
}

std::optional<Cell> stringCell(const VariableNode* node, const VariableTable* variables = nullptr,
                               const QString& scope = {}) {
    if (!node || !node->isString() || node->characterData || node->readOnly
        || node->markupTemplate || node->constantIndex.isInvalid()) return {};
    const auto access = node->accessKind;
    const bool stored = access == Access::GlobalStr1 || access == Access::GlobalStr2 || access == Access::GlobalStr3;
    if (stored && variables) {
        if (node->accessKey.isNull()) return {};
        const auto* decl = variables->find(node->name(), scope);
        if (!decl || decl->isReference || decl->isReferenceByName || decl->isArg
            || decl->isCharaData || decl->isConst || decl->type != OperandType::Str) return {};
        const auto offset = declaredStringOffset(*node, *decl);
        if (!offset) return {};
        return Cell{access, node->accessKey, *offset};
    }
    if ((access != Access::GlobalStr1 && access != Access::LocalStr && access != Access::ArgStr)
        || (access == Access::GlobalStr1 && node->accessKey.isNull()) || node->indices().size() > 1) return {};
    const auto index = node->indices().isEmpty() ? std::optional<qint64>{0}
        : integer(node->indices().first().data());
    if (!index || *index < 0 || *index > std::numeric_limits<int>::max()
        || (variables && *index >= erasave::kMaxVariableElements)) return {};
    return Cell{access, node->accessKey, int(*index)};
}

std::optional<QString> constString(const VariableNode& node, const VariableTable& variables,
                                   const QString& scope) {
    if (node.accessKind != Access::Const || node.characterData || node.markupTemplate
        || node.constantIndex.isInvalid()) return {};
    const auto* decl = variables.find(node.name(), scope);
    if (!decl || !decl->isConst || decl->isReference || decl->isReferenceByName
        || decl->type != OperandType::Str) return {};
    QVariant value;
    if (node.indices().isEmpty()) {
        value = variables.constantValue(node.name(), scope);
    } else {
        if (decl->dimension != 1 || node.indices().size() != 1) return {};
        const auto index = integer(node.indices().first().data());
        if (!index || *index < 0 || *index >= decl->lengths.value(0, 1)
            || !variables.resolveNamedElement(node.name(), int(*index), OperandType::Str, value, scope)) return {};
    }
    if (value.typeId() == QMetaType::QString) return value.toString();
    return {};
}

bool windowTitle(const VariableNode* node, const VariableTable& variables, const QString& scope) {
    return node && node->name() == QLatin1String("WINDOW_TITLE") && node->isString()
        && node->indices().isEmpty() && node->accessKind != Access::Param
        && !node->readOnly && !node->markupTemplate && !variables.find(node->name(), scope);
}

struct TraceOptions {
    // The executable proof additionally checks actual declaration geometry and
    // scope. The diagnostic trace also accepts its original symbolic cells.
    const VariableTable* variables = nullptr;
    const GameBaseData* gameBase = nullptr;
    bool requireLiteralCondition = false;
    bool hasDynamicMarkup = false;
    bool hasPreparedMarkup = false;
    bool composition = false; // Concatenation can change stored markup even when text stays the same.
    bool rawResult = false;
    QSharedPointer<CompiledPrintTemplate> literalMarkup;
};

bool appendPart(Demand& out, const Part& part) {
    if (const auto* text = std::get_if<QString>(&part)) {
        if (text->size() > maxLength) return false;
        if (text->isEmpty()) return true;
        if (!out.isEmpty()) {
            if (auto* tail = std::get_if<QString>(&out.last())) {
                if (tail->size() + text->size() > maxLength) return false;
                *tail += *text;
                return true;
            }
        }
    }
    if (out.size() == maxParts) return false;
    out.append(part);
    return true;
}

bool sideEffectFree(const ExpressionNode& root) {
    bool safe = true;
    walkExpression(root, [&](const ExpressionNode& node) {
        if (node.kind() == NodeKind::Function) safe = false;
        if (node.kind() == NodeKind::UnaryOp) {
            const auto op = static_cast<const UnaryOpNode&>(node).op().type();
            if (op == TokenType::INCREMENT || op == TokenType::DECREMENT) safe = false;
        }
    });
    return safe;
}

// Append all possible values of the bound expression to the existing prefixes.
// Cells stay symbolic until traced together along one predecessor path.
bool readStrings(const ExpressionNode* node, Demands& out, TraceOptions& options, const QString& scope,
                 int& remaining, int depth = 0) {
    if (!node || depth == maxParts || remaining == 0) return false;
    --remaining;
    if (options.requireLiteralCondition && node->constantIndex.isInvalid()) return false;
    if (node->markupTemplate) {
        options.hasPreparedMarkup = true;
        options.hasDynamicMarkup |= !PrintTemplateCompiler::isFullyLiteral(*node->markupTemplate);
    }
    const auto append = [&](const ExpressionNode* child) {
        return readStrings(child, out, options, scope, remaining, depth + 1);
    };
    const auto appendToAll = [&](const Part& part) {
        for (auto& demand : out)
            if (!appendPart(demand, part)) return false;
        return true;
    };
    switch (node->kind()) {
    case NodeKind::Literal: {
        const auto& literal = static_cast<const LiteralNode&>(*node);
        if (literal.isString()) return appendToAll(literal.strValue());
        if (literal.isInteger()) return appendToAll(QString::number(literal.intValue()));
        return false;
    }
    case NodeKind::Variable: {
        const auto& read = static_cast<const VariableNode&>(*node);
        if (options.variables && read.isString()) {
            if (const auto value = constString(read, *options.variables, scope)) return appendToAll(*value);
        }
        if (options.gameBase && read.name() == QLatin1String("GAMEBASE_TITLE") && read.isString()
            && read.indices().isEmpty() && read.accessKind != Access::Param
            && !options.variables->find(read.name(), scope)
            && !options.gameBase->title().isEmpty()) return appendToAll(options.gameBase->title());
        if (const auto cell = stringCell(&read, options.variables, scope)) return appendToAll(*cell);
        return false;
    }
    case NodeKind::BinaryOp: {
        const auto& sum = static_cast<const BinaryOpNode&>(*node);
        if (sum.op().type() != TokenType::PLUS || !sum.left() || !sum.left()->isString()
            || !sum.right() || !sum.right()->isString()) return false;
        options.composition = true;
        return append(sum.left().data()) && append(sum.right().data());
    }
    case NodeKind::StrForm:
        for (const auto& part : static_cast<const StrFormNode&>(*node).parts()) {
            if (part.type == StrFormPartType::Text) {
                if (!appendToAll(part.text)) return false;
                continue;
            }
            options.composition = true;
            if (!part.expression || part.width || (isKnown(part.expectedType)
                && part.expectedType != part.expression->valueType())) return false;
            if (!append(part.expression.data())) return false;
        }
        return true;
    case NodeKind::If: {
        const auto& branch = static_cast<const IfNode&>(*node);
        const auto condition = branch.condition();
        const auto onTrue = branch.thenExpr();
        const auto onFalse = branch.elseExpr();
        if (!condition || !condition->isInteger() || !onTrue || !onFalse
            || onTrue->valueType() != onFalse->valueType()) return false;
        if (const auto test = integer(condition.data())) return append(*test ? onTrue.data() : onFalse.data());
        if (options.requireLiteralCondition || !sideEffectFree(*condition)) return false;
        auto other = out;
        if (!append(onTrue.data()) || !readStrings(onFalse.data(), other, options, scope, remaining, depth + 1))
            return false;
        for (auto& alternative : other) {
            if (out.contains(alternative)) continue;
            if (out.size() == maxPending) return false;
            out.append(std::move(alternative));
        }
        return true;
    }
    default:
        return false;
    }
}

bool safeControlOrPrint(const LogicalLine& line) {
    if (line.isFunctionCall) return false;
    switch (line.runnerInstruction) {
    case Op::SIF: case Op::If: case Op::ElseIf: case Op::Else: case Op::EndIf:
    case Op::SelectCase: case Op::Case: case Op::CaseElse: case Op::EndSelect:
    case Op::GOTO: case Op::TRYGOTO: case Op::TRYCGOTO:
    case Op::GOTOFORM: case Op::TRYGOTOFORM: case Op::TRYCGOTOFORM:
    case Op::WHILE: case Op::WEND: case Op::DO: case Op::LOOP:
    case Op::Assert:
        return true;
    default:
        break;
    }
    if (htmlPrint(AstBuilder::htmlPrintInfo(line.instructionToken).mode)) return true;
    const auto print = AstBuilder::printInfo(line);
    return !print.forms && !print.waitInput && print.mode != AstBuilder::PrintArgMode::NotPrint;
}

bool stepBack(const LogicalLine& line, const Demand& demand, Demands& before,
              TraceOptions& options, int& remaining) {
    const auto unchanged = [&] { before.append(demand); return true; };
    if (!line.isInstruction() || line.skipDebugExecution) return unchanged();
    if (options.variables && (line.isError || !line.argument.typeOk)) return false;
    bool safe = true;
    detail::forEachExpression(line, [&](const ExpressionNode& root) { safe &= sideEffectFree(root); });
    if (!safe) return false;
    if (line.assignOperator.isEmpty()) return safeControlOrPrint(line) && unchanged();
    if (line.arguments.isEmpty()) return false;
    const auto* target = variable(line.arguments.first().ast.data());
    // Unbound writes, references, and array writes with unknown subscripts
    // can alias tracked storage. Only bypass proven independent writes.
    if (!target || target->readOnly || target->characterData) return false;
    if (isNumeric(target->valueType())) {
        return (VariableNode::usesKey(target->accessKind) || target->accessKind == Access::System) && unchanged();
    }
    const auto cell = stringCell(target, options.variables, line.scopeKey);
    if (!cell || line.arguments.size() != 2 || line.assignmentAsts.size() > 1) return false;
    const auto& op = line.assignOperator;
    if (op != u"=" && op != u"'=" && op != u"+=") return false;
    const Part targetPart = *cell;
    if (!demand.contains(targetPart)) return unchanged();
    const auto& rhs = op == u"'=" && !line.assignmentAsts.isEmpty()
        ? line.assignmentAsts.first() : line.arguments.at(1).ast;
    if (options.variables && op != u"+=" && demand.size() == 1 && rhs && rhs->isString()
        && rhs->markupTemplate && PrintTemplateCompiler::isFullyLiteral(*rhs->markupTemplate)) {
        // A standalone prepared assignment can pass through its original
        // literal template. Concatenation and interpolation require a separate
        // representation proof, so the general case below only proves text.
        Demand text;
        for (const auto& part : rhs->markupTemplate->rawParts)
            if (!appendPart(text, part.text)) return false;
        before.append(Demand{PreparedText{text.isEmpty() ? QString() : std::get<QString>(text.first()),
                                          rhs->markupTemplate}});
        return true;
    }
    Demands replacements{Demand{}};
    if (op == u"+=") {
        options.composition = true;
        replacements.first().append(targetPart);
    }
    if (!rhs || !rhs->isString() || !readStrings(rhs.data(), replacements, options, line.scopeKey, remaining)) return false;
    for (const auto& replacement : std::as_const(replacements)) {
        Demand previous;
        for (const auto& part : demand) {
            if (part == targetPart) {
                // Every use of this cell sees the same value of the assignment.
                for (const auto& item : replacement)
                    if (!appendPart(previous, item)) return false;
            } else if (!appendPart(previous, part)) {
                return false;
            }
        }
        before.append(std::move(previous));
    }
    return true;
}

using Predecessors = QList<QList<int>>;

Predecessors predecessors(const execution::SsaIr::Segment& segment) {
    Predecessors incoming(segment.lines.size());
    for (int from = 0; from < segment.lines.size(); ++from)
        if (segment.lines.at(from).reachable)
            for (int to : segment.lines.at(from).next) incoming[to].append(from);
    return incoming;
}

QStringList trace(const ScriptData& data, const execution::SsaIr::Segment& segment, const Predecessors& incoming,
                  int row, Demands demands, TraceOptions& options, int& remaining) {
    QList<TraceState> pending;
    QSet<TraceState> seen;
    const auto enqueue = [&](int line, Demand demand) {
        TraceState state{line, std::move(demand)};
        // A repeated demand at the same point has the same predecessors. This
        // lets loops with stable string values reach a fixed point.
        if (seen.contains(state)) return true;
        if (seen.size() == maxSteps || pending.size() == maxPending) return false;
        seen.insert(state);
        pending.append(std::move(state));
        return true;
    };
    for (auto& demand : demands)
        if (!enqueue(row, std::move(demand))) return {};
    QSet<QString> candidates;
    while (!pending.isEmpty()) {
        auto state = pending.takeLast();
        if (state.demand.isEmpty() || (state.demand.size() == 1
            && !std::holds_alternative<Cell>(state.demand.first()))) {
            if (const auto* prepared = state.demand.isEmpty() ? nullptr : std::get_if<PreparedText>(&state.demand.first())) {
                if (options.literalMarkup && options.literalMarkup != prepared->markup) options.hasPreparedMarkup = true;
                options.literalMarkup = prepared->markup;
                candidates.insert(prepared->text);
            } else {
                options.rawResult = true;
                candidates.insert(state.demand.isEmpty() ? QString() : std::get<QString>(state.demand.first()));
            }
            if (candidates.size() > maxCandidates) return {};
            continue;
        }
        if (segment.uncertain || state.line == 0 || incoming.at(state.line).isEmpty()) return {};
        for (const int prev : incoming.at(state.line)) {
            if (remaining == 0) return {};
            --remaining;
            Demands before;
            if (!stepBack(data.lines.at(segment.begin + prev), state.demand, before, options, remaining)) return {};
            for (auto& demand : before)
                if (!enqueue(prev, std::move(demand))) return {};
        }
    }
    auto texts = candidates.values();
    std::sort(texts.begin(), texts.end());
    return texts;
}
} // namespace

namespace detail {
void traceHtmlStrings(const QString& script, const ScriptData& data, const execution::SsaIr::Segment& segment,
                      QList<HtmlStringFact>& output) {
    Predecessors incoming;
    for (int i = 0; i < segment.lines.size(); ++i) {
        const auto& line = data.lines.at(segment.begin + i);
        if (!segment.lines.at(i).reachable || !line.isInstruction() || line.skipDebugExecution
            || line.isError || !line.argument.typeOk || line.arguments.isEmpty()
            || !htmlPrint(AstBuilder::htmlPrintInfo(line.instructionToken).mode)) continue;
        // HTML_PRINT evaluates the optional buffer flag before its text.
        if (AstBuilder::htmlPrintInfo(line.instructionToken).mode == Mode::Default
            && line.arguments.size() > 1 && (!line.arguments.at(1).ast
            || !sideEffectFree(*line.arguments.at(1).ast))) continue;
        const auto& source = line.arguments.first().ast;
        Demands demands{Demand{}};
        TraceOptions options;
        int remaining = maxSteps;
        if (!source || !source->isString()
            || !readStrings(source.data(), demands, options, line.scopeKey, remaining)) continue;
        if (incoming.isEmpty()) incoming = predecessors(segment);
        HtmlStringFact fact{{script, segment.begin + i}, {}};
        for (auto& text : trace(data, segment, incoming, i, std::move(demands), options, remaining)) {
            auto markup = QSharedPointer<PrintTemplate>::create(PrintTemplateCompiler::compileText(text));
            QStringList sources;
            for (const auto& part : markup->parts) {
                if (part.kind != PrintTemplatePart::Kind::Image) continue;
                for (const auto& name : {part.text, part.imageAlt})
                    if (!name.isEmpty() && !sources.contains(name)) sources.append(name);
            }
            auto ast = QSharedPointer<LiteralNode>::create(text);
            ast->setSpan(source->span());
            fact.candidates.append({std::move(text), std::move(sources), markup->problems,
                                    std::move(ast), std::move(markup)});
        }
        fact.hasDynamicMarkup = options.hasDynamicMarkup;
        if (!fact.candidates.isEmpty()) output.append(std::move(fact));
    }
}
} // namespace detail

void propagateFixedStrings(const VariableTable& variables, const QString& script, ScriptData& data,
                           QList<FiniteStringReadFact>& finiteReads) {
    const auto& ir = data.ir();
    const int lines = int(data.lines.size());
    for (int begin = 0, end; begin < lines; begin = end) {
        for (end = begin + 1; end < lines && data.lines.at(end).kind != LineKind::FunctionLabel; ++end) {}
        std::optional<execution::SsaIr::Segment> segment;
        Predecessors incoming;
        int segmentBudget = maxSegmentSteps;
        for (int pc = begin; pc < end; ++pc) {
            const auto& line = data.lines.at(pc);
            if (!hasStringReadOperands(line)) continue;
            struct Proof {
                Cell cell;
                QStringList values;
                bool unknownMarkup;
                QSharedPointer<CompiledPrintTemplate> literalMarkup;
            };
            QList<Proof> proofs;
            QSet<const VariableNode*> reported;
            std::optional<bool> safe;
            const int rowBudget = std::min(maxSteps, segmentBudget);
            int remaining = rowBudget;
            const auto print = AstBuilder::printInfo(line);
            const auto* target = line.assignOperator.isEmpty() || line.arguments.isEmpty()
                ? nullptr : variable(line.arguments.first().ast.data());
            const bool textOnly = windowTitle(target, variables, line.scopeKey) || (AstBuilder::htmlPrintInfo(line.instructionToken).mode == Mode::NotHtml
                && (line.runnerInstruction == Op::RETURNFORM || print.mode != AstBuilder::PrintArgMode::NotPrint));
            rewriteStringReads(data, pc, [&](const VariableNode& node) -> QSharedPointer<LiteralNode> {
                const auto constant = constString(node, variables, line.scopeKey);
                const auto cell = constant ? std::nullopt : stringCell(&node, &variables, line.scopeKey);
                if (!constant && !cell) return {};
                if (!segment) segment = ir.buildSegment(data, begin, end);
                const int row = pc - begin;
                if (segment->uncertain || !segment->lines.at(row).reachable) return {};
                if (constant) return QSharedPointer<LiteralNode>::create(*constant);
                if (!safe) {
                    safe = true;
                    // Another operand, a width expression, a guard or an lvalue
                    // index can run before this read and mutate its cell.
                    detail::forEachExpression(line, [&](const ExpressionNode& expr) {
                        *safe &= sideEffectFree(expr);
                    });
                }
                if (!*safe) return {};
                auto proof = std::find_if(proofs.cbegin(), proofs.cend(), [&](const auto& candidate) {
                    return candidate.cell == *cell;
                });
                if (proof == proofs.cend()) {
                    if (!remaining) return {};
                    if (incoming.isEmpty()) incoming = predecessors(*segment);
                    TraceOptions options;
                    options.variables = &variables;
                    auto values = trace(data, *segment, incoming, row, Demands{Demand{Part{*cell}}},
                                        options, remaining);
                    const bool unknownMarkup = options.hasPreparedMarkup || options.composition
                        || (options.rawResult && options.literalMarkup);
                    proofs.append(Proof{*cell, std::move(values), unknownMarkup, std::move(options.literalMarkup)});
                    proof = std::prev(proofs.cend());
                }
                if (proof->values.size() > 1 && !reported.contains(&node)) {
                    reported.insert(&node);
                    finiteReads.append({{script, pc}, node.name(), node.span(), proof->values});
                }
                // A textual singleton only suffices when the consumer takes
                // raw text, or the stored representation is also known.
                if (proof->values.size() != 1 || (!textOnly && proof->unknownMarkup)) return {};
                auto literal = QSharedPointer<LiteralNode>::create(proof->values.first());
                if (!textOnly) literal->markupTemplate = proof->literalMarkup;
                return literal;
            });
            segmentBudget -= rowBudget - remaining;
        }
    }
}

namespace {
// Only source assignments with one typed value and a direct destination can
// become an IR replacement. In particular, a REF may need runtime resolution.
const ExpressionNode* singleStringRhs(const LogicalLine& line) {
    if (!line.isInstruction() || line.isError || !line.argument.typeOk || line.skipDebugExecution
        || (line.assignOperator != u"=" && line.assignOperator != u"'=")
        || line.arguments.size() != 2 || line.assignmentAsts.size() > 1) return nullptr;
    const auto& rhs = line.assignOperator == u"'=" && !line.assignmentAsts.isEmpty()
        ? line.assignmentAsts.first() : line.arguments.at(1).ast;
    return rhs && rhs->isString() ? rhs.data() : nullptr;
}

std::optional<QString> fixedAssignmentText(const ExpressionNode& rhs, const VariableTable& variables,
                                           const QString& scope, const GameBaseData* gameBase = nullptr) {
    Demands demands{Demand{}};
    TraceOptions options;
    options.variables = &variables;
    options.gameBase = gameBase;
    options.requireLiteralCondition = true;
    int budget = maxSteps;
    if (!readStrings(&rhs, demands, options, scope, budget) || options.hasPreparedMarkup
        || demands.size() != 1) return {};
    const auto& value = demands.first();
    if (value.isEmpty()) return QString();
    if (value.size() == 1) {
        if (const auto* text = std::get_if<QString>(&value.first())) return *text;
    }
    return {};
}

// Follow a straight-line CFG path until a proven overwrite. Any branch or
// instruction that might observe the storage or fail keeps the original write.
bool overwrittenBeforeRead(const ScriptData& data, const execution::SsaIr::Segment& segment, int pc,
                           const Cell& cell, const VariableTable& variables, int& budget) {
    int row = pc - segment.begin;
    while (budget > 0) {
        --budget;
        const auto& next = segment.lines.at(row).next;
        if (next.size() != 1 || next.first() <= row) return false;
        row = next.first();
        const auto& line = data.lines.at(segment.begin + row);
        if (line.kind == LineKind::GotoLabel) return false;
        if (!line.isInstruction() || line.skipDebugExecution) continue;
        if (line.isError || !line.argument.typeOk) return false;
        if (const auto* rhs = singleStringRhs(line)) {
            const auto target = stringCell(variable(line.arguments.first().ast.data()), &variables, line.scopeKey);
            if (!target || target->key.isNull() || !fixedAssignmentText(*rhs, variables, line.scopeKey)) return false;
            if (*target == cell) return true;
            continue;
        }
        const auto print = AstBuilder::printInfo(line);
        if (!line.assignOperator.isEmpty() || line.isFunctionCall || print.forms || print.waitInput
            || print.mode == AstBuilder::PrintArgMode::NotPrint) return false;
        bool literalPrint = true;
        detail::forEachExpression(line, [&](const ExpressionNode& root) {
            literalPrint &= root.kind() == NodeKind::Literal && !root.markupTemplate
                && !root.constantIndex.isInvalid();
        });
        if (!literalPrint) return false;
    }
    return false;
}
} // namespace

execution::SsaIr::StringAssignments optimizeStringAssignments(const VariableTable& variables, const ScriptData& data,
                                                              const GameBaseData* gameBase) {
    using Assignment = execution::Instruction::StringAssignment;
    execution::SsaIr::StringAssignments result;
    const int lines = int(data.lines.size());
    for (int begin = 0, end; begin < lines; begin = end) {
        for (end = begin + 1; end < lines && data.lines.at(end).kind != LineKind::FunctionLabel; ++end) {}
        std::optional<execution::SsaIr::Segment> segment;
        int budget = maxSegmentSteps;
        for (int pc = begin; pc < end; ++pc) {
            const auto& line = data.lines.at(pc);
            const auto* rhs = singleStringRhs(line);
            if (!rhs) continue;
            const auto* target = variable(line.arguments.first().ast.data());
            if (windowTitle(target, variables, line.scopeKey)) {
                if (auto text = fixedAssignmentText(*rhs, variables, line.scopeKey, gameBase))
                    result.insert(pc, {Assignment::Kind::SetWindowTitle, std::move(*text)});
                continue;
            }
            const auto cell = stringCell(target, &variables, line.scopeKey);
            // Frame arrays can grow on write, making even an unread element
            // observable via VARSIZE. Require a fixed declared destination.
            if (!cell || cell->key.isNull() || budget == 0
                || !fixedAssignmentText(*rhs, variables, line.scopeKey)) continue;
            if (!segment) segment = data.ir().buildSegment(data, begin, end);
            if (!segment->uncertain && segment->lines.at(pc - begin).reachable
                && overwrittenBeforeRead(data, *segment, pc, *cell, variables, budget))
                result.insert(pc, {Assignment::Kind::Elide, {}});
        }
    }
    return result;
}

void reportHtmlTraceProblems(const Input& input, const ProgramFacts& facts, ParseDiagnostics& sink) {
    for (const auto& fact : facts.htmlStrings) {
        // A prepared markup template can treat interpolated characters as data.
        if (fact.hasDynamicMarkup) continue;
        const auto& line = input.scripts.constFind(fact.line.script)->lines.at(fact.line.line);
        const auto mode = AstBuilder::htmlPrintInfo(line.instructionToken).mode;
        if ((mode == Mode::Default || mode == Mode::Island) && line.printTemplate
            && PrintTemplateCompiler::isFullyLiteral(*line.printTemplate)) continue; // already reported by binding
        const auto& candidates = fact.candidates;
        // Branch-specific problems remain visible in the facts. A load warning
        // must hold for every candidate, including paths with different markup.
        for (const auto& problem : candidates.first().problems)
            if (std::all_of(candidates.cbegin(), candidates.cend(), [&](const auto& candidate) {
                return candidate.problems.contains(problem);
            })) {
                sink.add(DiagSeverity::Warning, DiagCode::kArgCheck, line.position.filename,
                         line.position.lineNumber, line.position.column, 0, problem, line.raw);
            }
    }
}
} // namespace astanalysis
