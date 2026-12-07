/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef ERAENGINE_GAMEPROC_AST_OPTIMIZER_H
#define ERAENGINE_GAMEPROC_AST_OPTIMIZER_H

#include "ast/name_interner.h"
#include <QSet>
#include <QSharedPointer>
#include <functional>

struct ScriptData;
struct LogicalLine;
class ExpressionNode;
class LiteralNode;
class VariableStorage;
class VariableNode;
struct VariableDecl;

namespace astanalysis {
struct Input;
void optimizeAst(ScriptData& script);
QSharedPointer<ExpressionNode> foldPrintFormsExpression(const QSharedPointer<ExpressionNode>&,
                                                       VariableStorage*);
bool hasStringReadOperands(const LogicalLine&);
using ResolveStringRead = std::function<QSharedPointer<LiteralNode>(const VariableNode&)>;
void rewriteStringReads(ScriptData&, int line, const ResolveStringRead&);
void rebindGlobalScalars(ScriptData&, int begin, int end, eravar::ScopeId, const QSet<quint32>&);
QList<VariableDecl> localizeGlobals(const Input&, QHash<QString, ScriptData>&);
}

#endif
