/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "ast_optimizer.h"

#include "ast/build/ast_builder.h"
#include "ast/eval/expression_evaluator.h"
#include "ast/model/string_compare.h"
#include "script_data.h"

#include <QScopedValueRollback>
#include <QVarLengthArray>
#include <algorithm>

namespace astanalysis {
namespace {

using Expr = QSharedPointer<ExpressionNode>;

const LiteralNode* literal(const Expr& expr) {
    return expr && !expr->markupTemplate && expr->kind() == NodeKind::Literal
        ? static_cast<const LiteralNode*>(expr.data()) : nullptr;
}

Expr atSource(Expr replacement, const ExpressionNode& original) {
    replacement->setSpan(original.span());
    replacement->constantIndex = original.constantIndex;
    return replacement;
}

// Copy only changed lists and paths. Raw source and source order stay intact.
template<class Item, class Optimize>
QList<Item> rewriteList(const QList<Item>& list, Optimize optimize) {
    QList<Item> replacement;
    for (qsizetype i = 0; i < list.size(); ++i) {
        auto item = optimize(list.at(i));
        if (!item) continue;
        if (replacement.isEmpty()) replacement = list;
        replacement[i] = std::move(*item);
    }
    return replacement;
}

class Optimizer {
public:
    explicit Optimizer(const QSet<quint32>* locals = nullptr, eravar::ScopeId scope = 0)
        : m_locals(locals), m_scope(scope) {}
    explicit Optimizer(const ResolveStringRead& resolve) : m_stringRead(&resolve) {}

    enum class Forms { Fold };
    explicit Optimizer(Forms, bool foldSourceOperators = false)
        : m_foldForms(true), m_foldFormOperators(foldSourceOperators) {}

    QSharedPointer<CompiledPrintTemplate> rewriteTemplate(const CompiledPrintTemplate& source) {
        auto raw = rewriteList(source.rawParts, [&](const StrFormPart& part) { return rewritePart(part); });
        auto parts = rewriteList(source.parts, [&](const CompiledPrintTemplatePart& part)
            -> std::optional<CompiledPrintTemplatePart> {
            auto value = changed(part.expression);
            auto holes = rewriteList(part.tagHoles, [&](const Expr& expr) { return changed(expr); });
            // Attribute wrappers retain their occurrence IDs and FORM kind.
            QHash<QString, Expr> attributes;
            for (auto it = part.attributes.cbegin(); it != part.attributes.cend(); ++it) {
                const auto& form = static_cast<const StrFormNode&>(*it.value());
                auto fragments = rewriteList(form.parts(), [&](const StrFormPart& fragment) {
                    return rewritePart(fragment);
                });
                if (!fragments.isEmpty()) {
                    if (attributes.isEmpty()) attributes = part.attributes;
                    attributes[it.key()] = atSource(QSharedPointer<StrFormNode>::create(std::move(fragments)), form);
                }
            }
            if (!value && holes.isEmpty() && attributes.isEmpty()) return {};
            auto copy = part;
            if (value) copy.expression = std::move(*value);
            if (!holes.isEmpty()) copy.tagHoles = std::move(holes);
            if (!attributes.isEmpty()) copy.attributes = std::move(attributes);
            return copy;
        });
        if (raw.isEmpty() && parts.isEmpty()) return {};
        auto copy = QSharedPointer<CompiledPrintTemplate>::create(source);
        if (!raw.isEmpty()) copy->rawParts = std::move(raw);
        if (!parts.isEmpty()) copy->parts = std::move(parts);
        return copy;
    }

    void beginLine() { m_replacements.clear(); }

    std::optional<Expr> changed(const Expr& original) {
        // Typed arguments often share their roots with the raw operands.
        const auto it = std::find_if(m_replacements.cbegin(), m_replacements.cend(),
            [&](const auto& entry) {
                return entry.original == original.data() && entry.foldFormOperators == m_foldFormOperators;
            });
        if (it != m_replacements.cend()) return it->replacement;
        auto replacement = rewrite(original);
        if (replacement == original) return {};
        m_replacements.append({original.data(), replacement, m_foldFormOperators});
        return replacement;
    }

private:
    std::optional<StrFormPart> rewritePart(const StrFormPart& original) {
        QScopedValueRollback insideForm(m_foldFormOperators, m_foldForms);
        auto value = changed(original.expression), width = changed(original.width);
        if (!value && !width) return {};
        auto part = original;
        if (value) part.expression = std::move(*value);
        if (width) part.width = std::move(*width);
        return part;
    }

    Expr rewriteMarkup(const Expr& expr) {
        auto markup = rewriteTemplate(*expr->markupTemplate);
        if (!markup) return expr;
        Expr copy;
        switch (expr->kind()) {
        case NodeKind::Literal:
            copy = QSharedPointer<LiteralNode>::create(static_cast<const LiteralNode&>(*expr));
            break;
        case NodeKind::BinaryOp:
            copy = QSharedPointer<BinaryOpNode>::create(static_cast<const BinaryOpNode&>(*expr));
            break;
        case NodeKind::StrForm:
            copy = QSharedPointer<StrFormNode>::create(static_cast<const StrFormNode&>(*expr));
            break;
        default:
            return expr;
        }
        copy->markupTemplate = std::move(markup);
        return copy;
    }

    Expr rewrite(const Expr& expr) {
        if (!expr || expr->constantIndex.isInvalid()) return expr;
        if (expr->markupTemplate) return m_foldForms ? rewriteMarkup(expr) : expr;
        // The late pass revisits operators affected by FORM. Keep unrelated
        // expressions intact, including their spelling in runtime diagnostics.
        const bool foldUnchanged = !m_foldForms || m_foldFormOperators;
        switch (expr->kind()) {
        case NodeKind::BinaryOp: {
            const auto& node = static_cast<const BinaryOpNode&>(*expr);
            if (!node.left() || !node.right()) return expr;
            if (m_locals || m_stringRead) {
                const auto left = rewrite(node.left()), right = rewrite(node.right());
                if (left == node.left() && right == node.right()) return expr;
                return atSource(QSharedPointer<BinaryOpNode>::create(left, node.op(), right), node);
            }
            if (!node.typesValid()) return expr;
            const auto left = rewrite(node.left());
            if (const auto* val = literal(left); (foldUnchanged || left != node.left())
                && val && val->isInteger() && node.right()->isInteger()) {
                const auto op = node.op().type();
                const bool truth = val->intValue() != 0;
                if ((!truth && op == TokenType::AND) || (truth && op == TokenType::LOGICAL_NOR))
                    return atSource(QSharedPointer<LiteralNode>::create(qint64(0)), node);
                if ((truth && op == TokenType::OR) || (!truth && op == TokenType::LOGICAL_NAND))
                    return atSource(QSharedPointer<LiteralNode>::create(qint64(1)), node);
            }
            const auto right = rewrite(node.right());
            if (!foldUnchanged && left == node.left() && right == node.right()) return expr;
            if (left->isInteger() && right->isInteger() && !(literal(left) && literal(right))) {
                const auto* l = literal(left);
                const auto* r = literal(right);
                const auto op = node.op().type();
                Expr kept;
                if ((op == TokenType::PLUS && l && l->intValue() == 0)
                    || (op == TokenType::MULTIPLY && l && l->intValue() == 1)) kept = right;
                if (((op == TokenType::PLUS || op == TokenType::MINUS) && r && r->intValue() == 0)
                    || ((op == TokenType::MULTIPLY || op == TokenType::DIVIDE) && r && r->intValue() == 1))
                    kept = left;
                if (kept) {
                    // Unary plus keeps the integer conversion and expression
                    // identity even if the surviving operand is a variable.
                    const ExpressionToken plus(TokenType::PLUS, QStringLiteral("+"),
                                               node.op().line(), node.op().column());
                    return atSource(QSharedPointer<UnaryOpNode>::create(plus, kept), node);
                }
            }
            const auto replacement = left != node.left() || right != node.right()
                ? atSource(QSharedPointer<BinaryOpNode>::create(left, node.op(), right), node) : expr;
            return literal(left) && literal(right) ? foldOperator(replacement) : replacement;
        }
        case NodeKind::UnaryOp: {
            const auto& node = static_cast<const UnaryOpNode&>(*expr);
            if (m_stringRead && (node.op().type() == TokenType::INCREMENT
                || node.op().type() == TokenType::DECREMENT)) return expr;
            const auto operand = rewrite(node.operand());
            const auto replacement = operand != node.operand()
                ? atSource(QSharedPointer<UnaryOpNode>::create(node.op(), operand, node.isPostfix()), node) : expr;
            return !m_locals && !m_stringRead && (foldUnchanged || replacement != expr) && literal(operand)
                ? foldOperator(replacement) : replacement;
        }
        case NodeKind::If: {
            const auto& node = static_cast<const IfNode&>(*expr);
            const auto condition = rewrite(node.condition());
            auto yes = node.thenExpr(), no = node.elseExpr();
            const auto* test = m_locals || m_stringRead ? nullptr : literal(condition);
            if (test && test->isInteger() && yes && no && yes->valueType() == no->valueType()) {
                auto& selected = test->intValue() != 0 ? yes : no;
                const auto original = selected;
                selected = rewrite(selected);
                if (const auto* result = literal(selected);
                    result && (foldUnchanged || condition != node.condition() || selected != original))
                    return atSource(QSharedPointer<LiteralNode>::create(*result), node);
            } else {
                yes = rewrite(yes);
                no = rewrite(no);
            }
            if (condition == node.condition() && yes == node.thenExpr() && no == node.elseExpr()) return expr;
            auto copy = QSharedPointer<IfNode>::create(condition, yes, no);
            copy->missingFormElse = node.missingFormElse;
            return atSource(copy, node);
        }
        case NodeKind::Variable: {
            const auto& node = static_cast<const VariableNode&>(*expr);
            if (m_stringRead) {
                // An index can use name syntax. Leave its expression tree intact.
                if (node.isString()) {
                    if (auto value = (*m_stringRead)(node)) return atSource(value, node);
                }
                return expr;
            }
            auto indices = rewriteList(node.indices(), [&](const Expr& index) { return changed(index); });
            const bool rebind = m_locals && node.accessKind == VariableNode::AccessKind::GlobalInt1
                && !node.accessKey.isPrivate() && m_locals->contains(node.accessKey.name);
            if (indices.isEmpty() && !rebind) return expr;
            auto copy = QSharedPointer<VariableNode>::create(node);
            if (!indices.isEmpty()) copy->setIndices(std::move(indices));
            if (rebind) copy->accessKey.scope = m_scope;
            return copy;
        }
        case NodeKind::StrForm: {
            const auto& form = static_cast<const StrFormNode&>(*expr);
            auto rewritten = rewriteList(form.parts(), [&](const StrFormPart& part) { return rewritePart(part); });
            if (m_foldForms) {
                const auto& fragments = rewritten.isEmpty() ? form.parts() : rewritten;
                // A format occurrence can turn into text, but it cannot turn
                // into markup syntax. Preserve any occurrence ID at the caller.
                QList<StrFormPart> folded;
                const auto append = [&](StrFormPart part) {
                    if (!folded.isEmpty() && folded.constLast().type == StrFormPartType::Text
                        && part.type == StrFormPartType::Text) {
                        folded.last().text += part.text;
                    } else {
                        folded.append(std::move(part));
                    }
                };
                for (qsizetype i = 0; i < fragments.size(); ++i) {
                    const auto& part = fragments.at(i);
                    if (part.type == StrFormPartType::Expression) {
                        if (const auto text = ExpressionEvaluator::tryFoldFormPart(part)) {
                            if (folded.isEmpty() && i > 0) folded = fragments.first(i);
                            append(StrFormPart::makeText(*text));
                            continue;
                        }
                    }
                    if (!folded.isEmpty()) append(part);
                }
                const auto& result = folded.isEmpty() ? fragments : folded;
                if (std::ranges::all_of(result, [](const StrFormPart& part) {
                        return part.type == StrFormPartType::Text;
                    })) {
                    QString text;
                    for (const auto& part : result) text += part.text;
                    return atSource(QSharedPointer<LiteralNode>::create(text), form);
                }
                if (!folded.isEmpty()) rewritten = std::move(folded);
            }
            return rewritten.isEmpty() ? expr
                : atSource(QSharedPointer<StrFormNode>::create(std::move(rewritten)), form);
        }
        case NodeKind::Function: {
            if (!m_foldForms) return expr;
            const auto& fn = static_cast<const FunctionNode&>(*expr);
            auto args = rewriteList(fn.arguments(), [&](const Expr& arg) { return changed(arg); });
            return args.isEmpty() ? expr : QSharedPointer<FunctionNode>::create(fn, std::move(args));
        }
        case NodeKind::Literal:
            return expr;
        }
        return expr;
    }

    Expr foldOperator(const Expr& expr) {
        if (expr->kind() == NodeKind::BinaryOp) {
            const auto& binary = static_cast<const BinaryOpNode&>(*expr);
            const auto* left = literal(binary.left());
            const auto* right = literal(binary.right());
            const auto op = binary.op().type();
            if (left && left->isString() && right && right->isString()) {
                if (op == TokenType::PLUS)
                    return atSource(QSharedPointer<LiteralNode>::create(left->strValue() + right->strValue()), *expr);

                if (const auto result = erastring::test(op, left->strValue(), right->strValue()))
                    return atSource(QSharedPointer<LiteralNode>::create(qint64(*result)), *expr);
            }
        }
        if (!m_evaluator) m_evaluator.emplace();
        const auto value = m_evaluator->tryFoldLiteralOperator(*expr);
        if (value.typeId() == QMetaType::LongLong)
            return atSource(QSharedPointer<LiteralNode>::create(value.toLongLong()), *expr);
        if (value.typeId() == QMetaType::Double)
            return atSource(QSharedPointer<LiteralNode>::create(LiteralNode::floating(value.toDouble())), *expr);
        return expr;
    }

    const QSet<quint32>* m_locals = nullptr;
    eravar::ScopeId m_scope = 0;
    const ResolveStringRead* m_stringRead = nullptr;
    bool m_foldForms = false;
    bool m_foldFormOperators = false;
    std::optional<ExpressionEvaluator> m_evaluator;
    struct Replacement {
        const ExpressionNode* original;
        Expr replacement;
        bool foldFormOperators;
    };
    QVarLengthArray<Replacement, 8> m_replacements;
};

void rewriteLines(ScriptData& script, Optimizer& optimizer, int begin, int end,
                  const PreparePrintForms* prepare = nullptr, bool keepSource = true) {
    const auto expressions = [&](const QList<Expr>& list) {
        return rewriteList(list, [&](const Expr& expr) { return optimizer.changed(expr); });
    };
    const auto operands = [&](const QList<Operand>& list) {
        return rewriteList(list, [&](const Operand& original) -> std::optional<Operand> {
            const auto ast = optimizer.changed(original.ast);
            if (!ast) return {};
            auto copy = original;
            copy.ast = *ast;
            return copy;
        });
    };
    for (int pc = begin; pc < end; ++pc) {
        const auto& line = script.lines.at(pc);
        if (!line.isInstruction() || line.isError || !line.argument.typeOk || line.skipDebugExecution
            || (line.printTemplate && !prepare)) continue;
        optimizer.beginLine();
        // Keep the original roots alive through the rewrite cache even when
        // this load will release the source AST after lowering.
        std::optional<LogicalLine> previous;
        bool saved = false;
        const auto update = [&]() -> LogicalLine& {
            if (!saved) {
                if (keepSource) script.beforeOptimization.append(line);
                else previous.emplace(line);
                saved = true;
            }
            return script.lines[pc];
        };
        if (auto condition = optimizer.changed(line.condition)) update().condition = std::move(*condition);
        if (auto args = operands(line.arguments); !args.isEmpty()) update().arguments = std::move(args);
        if (auto rhs = expressions(line.assignmentAsts); !rhs.isEmpty()) update().assignmentAsts = std::move(rhs);
        if (auto args = operands(line.argument.operands); !args.isEmpty()) update().argument.operands = std::move(args);
        if (auto args = operands(line.argument.params); !args.isEmpty()) update().argument.params = std::move(args);
        if (auto args = operands(line.argument.cases); !args.isEmpty()) update().argument.cases = std::move(args);
        if (auto exprs = expressions(line.argument.exprs); !exprs.isEmpty()) update().argument.exprs = std::move(exprs);
        if (auto defaults = expressions(line.columnDefaults()); !defaults.isEmpty())
            update().mutableColumnDefaults() = std::move(defaults);
        auto cases = rewriteList(line.caseCache, [&](const CaseClause& original) -> std::optional<CaseClause> {
            auto a = optimizer.changed(original.astA), b = optimizer.changed(original.astB);
            if (!a && !b) return {};
            auto copy = original;
            if (a) copy.astA = std::move(*a);
            if (b) copy.astB = std::move(*b);
            return copy;
        });
        if (!cases.isEmpty()) update().caseCache = std::move(cases);
        if (!prepare) continue;
        if (line.printTemplate) {
            if (auto value = optimizer.rewriteTemplate(*line.printTemplate))
                update().printTemplate = std::move(value);
        }
        const auto& rewritten = script.lines.at(pc);
        if (rewritten.instructionToken.keyword != InstructionKeyword::Print || rewritten.arguments.isEmpty()
            || !AstBuilder::printInfo(rewritten.instructionToken).forms) continue;
        const auto& source = rewritten.arguments.first().ast;
        if (!source || !source->isString()) continue;
        const auto foldedSource = literal(source) ? std::nullopt
            : Optimizer(Optimizer::Forms::Fold, /*foldSourceOperators=*/true).changed(source);
        const auto* text = literal(foldedSource ? *foldedSource : source);
        if (!text) continue;
        auto prepared = (*prepare)(rewritten, text->strValue());
        if (!prepared.ast) continue;
        if (prepared.context) prepared.ast = foldFormExpressions(prepared.ast);
        update().ensureExtras().preparedPrintForms = std::move(prepared);
    }
}

} // namespace

void optimizeAst(ScriptData& script) {
    Optimizer optimizer;
    rewriteLines(script, optimizer, 0, int(script.lines.size()));
}

void optimizeForms(ScriptData& script, const PreparePrintForms& prepare, bool keepSource) {
    Optimizer optimizer(Optimizer::Forms::Fold);
    rewriteLines(script, optimizer, 0, int(script.lines.size()), &prepare, keepSource);
}

QSharedPointer<ExpressionNode> foldFormExpressions(const QSharedPointer<ExpressionNode>& expr) {
    const auto rewritten = Optimizer(Optimizer::Forms::Fold).changed(expr);
    return rewritten ? *rewritten : expr;
}

bool hasStringReadOperands(const LogicalLine& line) {
    if (!line.isInstruction() || line.isError || !line.argument.typeOk || line.skipDebugExecution
        || line.isFunctionCall) return false;
    if (!line.assignOperator.isEmpty() || line.condition) return true;
    switch (line.runnerInstruction) {
    case RunnerInstruction::RETURN: case RunnerInstruction::RETURNF: case RunnerInstruction::RETURNFORM:
    case RunnerInstruction::SelectCase: case RunnerInstruction::Assert:
        return true;
    default:
        break;
    }
    const auto print = AstBuilder::printInfo(line);
    const auto html = AstBuilder::htmlPrintInfo(line.instructionToken).mode;
    return (print.mode != AstBuilder::PrintArgMode::NotPrint && print.mode != AstBuilder::PrintArgMode::Literal)
        || (html != AstBuilder::HtmlPrintMode::NotHtml && html != AstBuilder::HtmlPrintMode::IslandClear);
}

void rewriteStringReads(ScriptData& script, int pc, const ResolveStringRead& resolve) {
    const auto& line = script.lines.at(pc);
    Optimizer optimizer(resolve);
    QHash<const ExpressionNode*, Expr> roots;
    const auto rewrite = [&](const Expr& original) {
        if (original && !roots.contains(original.data())) {
            if (auto changed = optimizer.changed(original)) roots.insert(original.data(), std::move(*changed));
        }
    };
    // Only rewrite roots with known value roles. Assignment destinations and
    // call, reference and syntax operands keep their original node kinds.
    if (!line.assignOperator.isEmpty()) {
        if (line.arguments.size() < 2) return;
        const auto* lhs = line.arguments.first().ast.data();
        for (qsizetype i = 1; i < line.arguments.size(); ++i)
            if (line.arguments.at(i).ast.data() != lhs) rewrite(line.arguments.at(i).ast);
        for (const auto& rhs : line.assignmentAsts)
            if (rhs.data() != lhs) rewrite(rhs);
    } else if (line.condition) {
        rewrite(line.condition);
    } else {
        for (const auto& argument : line.arguments)
            if (!argument.isString && !argument.omitted) rewrite(argument.ast);
    }
    // Keep the original template structure and occurrence IDs. Recompilation
    // would turn a substituted interpolation into markup syntax.
    if (line.printTemplate) {
        for (const auto& part : line.printTemplate->rawParts) {
            rewrite(part.expression);
            rewrite(part.width);
        }
        for (const auto& part : line.printTemplate->parts) {
            rewrite(part.expression);
            for (const auto& name : part.attributeOrder) rewrite(part.attributes.value(name));
            for (const auto& hole : part.tagHoles) rewrite(hole);
        }
    }
    if (roots.isEmpty()) return;

    auto updated = line;
    const auto replace = [&](Expr& expr) {
        const auto it = roots.constFind(expr.data());
        if (it != roots.cend()) expr = it.value();
    };
    const auto operands = [&](QList<Operand>& list) {
        for (auto& operand : list) replace(operand.ast);
    };
    replace(updated.condition);
    operands(updated.arguments);
    operands(updated.argument.operands);
    operands(updated.argument.params);
    for (auto& expr : updated.argument.exprs) replace(expr);
    for (auto& rhs : updated.assignmentAsts) replace(rhs);
    if (line.printTemplate) {
        auto copy = QSharedPointer<CompiledPrintTemplate>::create(*line.printTemplate);
        for (auto& part : copy->rawParts) {
            replace(part.expression);
            replace(part.width);
        }
        for (auto& part : copy->parts) {
            replace(part.expression);
            for (auto& attribute : part.attributes) replace(attribute);
            for (auto& hole : part.tagHoles) replace(hole);
        }
        updated.printTemplate = std::move(copy);
    }
    script.beforeOptimization.append(line);
    script.lines[pc] = std::move(updated);
}

void rebindGlobalScalars(ScriptData& script, int begin, int end, eravar::ScopeId scope,
                         const QSet<quint32>& names) {
    Optimizer optimizer(&names, scope);
    rewriteLines(script, optimizer, begin, end);
}

} // namespace astanalysis
