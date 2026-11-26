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

#include "ast/ast_builder.h"
#include "ast/parse_diagnostic.h"
#include "ast/print_template.h"

#include <algorithm>
#include <limits>
#include <variant>

namespace astanalysis {
namespace {
using Access = VariableNode::AccessKind;
using Op = RunnerInstruction;
using Mode = AstBuilder::HtmlPrintMode;
constexpr int maxSteps = 4096;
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
using Part = std::variant<QString, Cell>;
using Demand = QList<Part>;

const VariableNode* variable(const ExpressionNode* node) {
    return node && node->kind() == NodeKind::Variable ? static_cast<const VariableNode*>(node) : nullptr;
}

std::optional<qint64> integer(const ExpressionNode* node) {
    if (!node || node->kind() != NodeKind::Literal || !node->isInteger()) return {};
    return static_cast<const LiteralNode&>(*node).intValue();
}

std::optional<Cell> stringCell(const VariableNode* node) {
    if (!node || !node->isString() || node->characterData || node->readOnly
        || (node->accessKind != Access::GlobalStr1 && node->accessKind != Access::LocalStr
            && node->accessKind != Access::ArgStr) || node->indices().size() > 1) return {};
    if (node->accessKind == Access::GlobalStr1 && node->accessKey.isNull()) return {};
    const auto index = node->indices().isEmpty() ? std::optional<qint64>{0}
        : integer(node->indices().first().data());
    if (!index || *index < 0 || *index > std::numeric_limits<int>::max()) return {};
    return Cell{node->accessKind, node->accessKey, int(*index)};
}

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

// Build a string expression from the bound AST. Cells are resolved together
// along each predecessor path to preserve correlations in concatenations.
bool readString(const ExpressionNode* node, Demand& out, bool& hasDynamicMarkup, int depth = 0) {
    if (!node || !node->isString() || depth == maxParts) return false;
    if (node->markupTemplate && !PrintTemplateCompiler::isFullyLiteral(*node->markupTemplate))
        hasDynamicMarkup = true;
    const auto append = [&](const ExpressionNode* child) {
        return readString(child, out, hasDynamicMarkup, depth + 1);
    };
    switch (node->kind()) {
    case NodeKind::Literal:
        return appendPart(out, static_cast<const LiteralNode&>(*node).strValue());
    case NodeKind::Variable:
        if (const auto cell = stringCell(variable(node))) return appendPart(out, *cell);
        return false;
    case NodeKind::BinaryOp: {
        const auto& sum = static_cast<const BinaryOpNode&>(*node);
        return sum.op().type() == TokenType::PLUS && append(sum.left().data()) && append(sum.right().data());
    }
    case NodeKind::StrForm:
        for (const auto& part : static_cast<const StrFormNode&>(*node).parts()) {
            if (part.type == StrFormPartType::Text) {
                if (!appendPart(out, part.text)) return false;
            } else {
                if (!part.expression || part.width || (isKnown(part.expectedType)
                    && part.expectedType != part.expression->valueType())) return false;
                const auto* expr = part.expression.data();
                if (const auto value = integer(expr)) {
                    if (!appendPart(out, QString::number(*value))) return false;
                } else if (!append(expr)) {
                    return false;
                }
            }
        }
        return true;
    case NodeKind::If: {
        const auto& branch = static_cast<const IfNode&>(*node);
        const auto test = integer(branch.condition().data());
        return test && append(*test ? branch.thenExpr().data() : branch.elseExpr().data());
    }
    default:
        return false;
    }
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

bool stepBack(const LogicalLine& line, Demand& demand, bool& hasDynamicMarkup) {
    if (!line.isInstruction() || line.skipDebugExecution) return true;
    bool safe = true;
    detail::forEachExpression(line, [&](const ExpressionNode& root) { safe &= sideEffectFree(root); });
    if (!safe) return false;
    if (line.assignOperator.isEmpty()) return safeControlOrPrint(line);
    if (line.arguments.isEmpty()) return false;
    const auto* target = variable(line.arguments.first().ast.data());
    // Unbound writes, references, and array writes with unknown subscripts
    // can alias tracked storage. Only bypass proven independent writes.
    if (!target || target->readOnly || target->characterData) return false;
    if (isNumeric(target->valueType())) {
        return VariableNode::usesKey(target->accessKind) || target->accessKind == Access::System;
    }
    const auto cell = stringCell(target);
    if (!cell || line.arguments.size() != 2 || line.assignmentAsts.size() > 1) return false;
    const auto& op = line.assignOperator;
    if (op != u"=" && op != u"'=" && op != u"+=") return false;
    if (!demand.contains(Part{*cell})) return true;
    const auto& rhs = op == u"'=" && !line.assignmentAsts.isEmpty()
        ? line.assignmentAsts.first() : line.arguments.at(1).ast;
    Demand replacement;
    if (op == u"+=") replacement.append(*cell);
    if (!readString(rhs.data(), replacement, hasDynamicMarkup)) return false;
    Demand previous;
    for (const auto& part : std::as_const(demand)) {
        if (part == Part{*cell}) {
            for (const auto& item : std::as_const(replacement))
                if (!appendPart(previous, item)) return false;
        } else if (!appendPart(previous, part)) {
            return false;
        }
    }
    demand = std::move(previous);
    return true;
}

using Predecessors = QList<QList<int>>;

QStringList trace(const ScriptData& data, const detail::SegmentFlow& flow, const Predecessors& incoming,
                  int print, Demand demand, bool& hasDynamicMarkup) {
    struct State { int line; Demand demand; };
    QList<State> pending{{print, std::move(demand)}};
    QSet<QString> candidates;
    int steps = 0;
    while (!pending.isEmpty()) {
        auto state = pending.takeLast();
        if (++steps > maxSteps) return {};
        if (state.demand.isEmpty() || (state.demand.size() == 1
            && std::holds_alternative<QString>(state.demand.first()))) {
            candidates.insert(state.demand.isEmpty() ? QString() : std::get<QString>(state.demand.first()));
            if (candidates.size() > maxCandidates) return {};
            continue;
        }
        if (flow.uncertain || state.line == 0 || incoming.at(state.line).isEmpty()) return {};
        for (const int prev : incoming.at(state.line)) {
            if (pending.size() == maxPending || pending.size() + steps >= maxSteps) return {};
            auto before = state.demand;
            if (!stepBack(data.lines.at(flow.begin + prev), before, hasDynamicMarkup)) return {};
            pending.append({prev, std::move(before)});
        }
    }
    auto texts = candidates.values();
    std::sort(texts.begin(), texts.end());
    return texts;
}
} // namespace

namespace detail {
void traceHtmlStrings(const QString& script, const ScriptData& data, const SegmentFlow& flow,
                      QList<HtmlStringFact>& output) {
    Predecessors incoming;
    for (int i = 0; i < flow.lines.size(); ++i) {
        const auto& line = data.lines.at(flow.begin + i);
        if (!flow.lines.at(i).reachable || !line.isInstruction() || line.skipDebugExecution
            || line.isError || !line.argument.typeOk || line.arguments.isEmpty()
            || !htmlPrint(AstBuilder::htmlPrintInfo(line.instructionToken).mode)) continue;
        // HTML_PRINT evaluates the optional buffer flag before its text.
        if (line.arguments.size() > 1 && (!line.arguments.at(1).ast
            || !sideEffectFree(*line.arguments.at(1).ast))) continue;
        Demand demand;
        bool hasDynamicMarkup = false;
        if (!readString(line.arguments.first().ast.data(), demand, hasDynamicMarkup)) continue;
        if (incoming.isEmpty()) {
            incoming.resize(flow.lines.size());
            for (int from = 0; from < flow.lines.size(); ++from)
                if (flow.lines.at(from).reachable)
                    for (int to : flow.lines.at(from).next) incoming[to].append(from);
        }
        HtmlStringFact fact{{script, flow.begin + i}, {}};
        for (auto& text : trace(data, flow, incoming, i, std::move(demand), hasDynamicMarkup)) {
            const auto markup = PrintTemplateCompiler::parseRuntimeMarkup(text);
            QStringList sources;
            for (const auto& part : markup.parts) {
                if (part.kind != PrintTemplatePart::Kind::Image) continue;
                for (const auto& name : {part.text, part.imageAlt})
                    if (!name.isEmpty() && !sources.contains(name)) sources.append(name);
            }
            fact.candidates.append({std::move(text), std::move(sources), markup.problems});
        }
        fact.hasDynamicMarkup = hasDynamicMarkup;
        if (!fact.candidates.isEmpty()) output.append(std::move(fact));
    }
}
} // namespace detail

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
