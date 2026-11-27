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
#include "user_function.h"
#include "GameProc/expression_ir.h"

#include <QStringView>
#include <QCoreApplication>
#include <limits>
#include "expression_ast.h"
#include "logical_line.h"
#include "parse_diagnostic.h"
#include "word.h"

namespace {

// 取 "ARG:2" 里的下标；无 ':' 时返回 0；下标不是数字时返回 -1（视为无法归类）
int parseLocalIndex(QStringView text, int from) {
    if (from >= text.size()) return 0;
    if (text.at(from) != QLatin1Char(':')) return -1;
    ++from;
    if (from >= text.size()) return -1;
    int value = 0;
    bool any = false;
    for (; from < text.size(); ++from) {
        const QChar c = text.at(from);
        if (!c.isDigit()) return -1;
        const int digit = c.digitValue();
        if (value > (std::numeric_limits<int>::max() - digit) / 10) return -1;
        value = value * 10 + digit;
        any = true;
    }
    return any ? value : -1;
}

} // namespace

UserParamDecl classifyUserParam(const QString& rawName) {
    UserParamDecl p;
    p.name = rawName.trimmed();

    const qsizetype colon = p.name.indexOf(u':');
    const qsizetype headEnd = colon < 0 ? p.name.size() : colon;
    const auto token = tokenizeSlot(QStringView(p.name).first(headEnd));
    if (token.keyword == SlotKeyword::Arg) {
        const int index = parseLocalIndex(p.name, int(headEnd));
        p.type = token.type;
        p.typeKnown = true;
        if (token.type == OperandType::Float) {
            p.target = UserParamTarget::Argf;
            p.index = index;
            p.hasImplicitDefault = true;
        } else {
            p.target = token.type == OperandType::Str ? UserParamTarget::Args : UserParamTarget::Arg;
            p.index = qMax(0, index);
        }
        return p;
    }
    // 数组元素形参：`A:0` / `A:1:2`（对齐 Emuera：形参本身可以是「变量+固定下标」，
    // 实参会被写进那个元素，函数体里就以 A:0 的形式读它）
    {
        const QStringList parts = p.name.split(QLatin1Char(':'));
        if (parts.size() >= 2) {
            QList<int> idx;
            bool allNumeric = true;
            for (int i = 1; i < parts.size(); ++i) {
                bool ok = false;
                const int v = parts.at(i).trimmed().toInt(&ok);
                if (!ok) { allNumeric = false; break; }
                idx.append(v);
            }
            if (allNumeric && !idx.isEmpty()) {
                p.target = UserParamTarget::LocalVar;
                p.varName = parts.first().trimmed();
                p.fixedIndices = idx;
                p.fixedIndex = idx.first();
                return p;
            }
        }
    }
    p.target = UserParamTarget::LocalVar;
    p.varName = p.name;
    return p;
}

QString userCallSurplusMessage(const UserFunctionDecl& decl, qsizetype supplied) {
    const qsizetype consumed = decl.consumedActualCount(supplied);
    if (consumed == supplied) return {};
    const QString& name = decl.originalName.isEmpty() ? decl.name : decl.originalName;
    return QCoreApplication::translate("ParseDiagnostics",
        "函数 @%1 收到 %2 个实参，声明了 %3 个形参，丢弃 %4 个多余实参")
        .arg(name).arg(supplied).arg(consumed).arg(supplied - consumed);
}

void reportUserCallSurplus(const UserFunctionDecl& decl, qsizetype supplied,
                           const ScriptPosition& position, const QString& source,
                           ParseDiagnostics& diagnostics) {
    const QString message = userCallSurplusMessage(decl, supplied);
    if (!message.isEmpty())
        diagnostics.add(makeDiagnostic(DiagSeverity::Info, DiagCode::kArgCheck, message, position, source));
}

QString userArgumentMessage(const UserFunctionDecl& decl, qsizetype index, UserArgumentIssue issue) {
    const QString& name = decl.originalName.isEmpty() ? decl.name : decl.originalName;
    switch (issue) {
    case UserArgumentIssue::StringToInteger:
        return QCoreApplication::translate("ParseDiagnostics",
            "函数 @%1 的第 %2 个实参需要Int，实得字符串（不能从字符串转换为整数）").arg(name).arg(index);
    case UserArgumentIssue::ReferenceByName:
        return QCoreApplication::translate("ParseDiagnostics",
            "函数 @%1 的第 %2 个 REFBYNAME 实参需要变量名字符串").arg(name).arg(index);
    case UserArgumentIssue::ReferenceArray:
        return QCoreApplication::translate("ParseDiagnostics",
            "函数 @%1 的第 %2 个 REF 实参需要同类型、同维数的可写非角色数组变量，不能省略").arg(name).arg(index);
    }
    return {};
}

namespace {
template<class Call, class Variable>
QString checkArguments(const UserFunctionDecl& decl, const Call& call, bool legacyCompatibility) {
    const auto& arguments = call.arguments();
    const qsizetype supplied = decl.consumedActualCount(arguments.size());
    const bool variadicFloat = decl.variadicIndex >= 0
        && decl.variadicIndex < decl.paramCount()
        && decl.params.at(decl.variadicIndex).target == UserParamTarget::Argf;
    const int fixedCount = variadicFloat ? decl.variadicIndex : decl.paramCount();
    for (int i = 0; i < fixedCount; ++i) {
        const auto& formal = decl.params[i];
        const auto* actual = i < supplied ? arguments.at(i).data() : nullptr;
        const bool omitted = !actual || call.isArgOmitted(i);
        if (formal.isReference) {
            if (formal.isReferenceByName) {
                if (omitted || actual->valueType() != OperandType::Str)
                    return userArgumentMessage(decl, i + 1, UserArgumentIssue::ReferenceByName);
                continue;
            }
            const auto* var = omitted ? nullptr : dynamic_cast<const Variable*>(actual);
            if (!var || var->characterData || var->readOnly || var->dimension <= 0
                || var->dimension != formal.referenceDimension || var->valueType() != formal.type)
                return userArgumentMessage(decl, i + 1, UserArgumentIssue::ReferenceArray);
        } else if (omitted) {
            if (!legacyCompatibility && !formal.hasDefault && !formal.hasImplicitDefault
                && formal.target != UserParamTarget::Arg && formal.target != UserParamTarget::Args)
                return QCoreApplication::translate("ParseDiagnostics", "函数 %1 第 %2 个实参不能省略")
                    .arg(decl.name).arg(i + 1);
        } else if (formal.typeKnown && isKnown(formal.type) && isKnown(actual->valueType())
                   && formal.type != actual->valueType()
                   && !(formal.target == UserParamTarget::Argf && actual->valueType() == OperandType::Int)
                   && !(legacyCompatibility && formal.type == OperandType::Str)) {
            if (actual->valueType() == OperandType::Str && formal.type == OperandType::Int)
                return userArgumentMessage(decl, i + 1, UserArgumentIssue::StringToInteger);
            return QCoreApplication::translate("ParseDiagnostics", "函数 %1 第 %2 个实参类型不正确，需要%3")
                .arg(decl.name).arg(i + 1).arg(QString::fromUtf8(operandTypeName(formal.type)));
        }
    }
    if (variadicFloat) {
        for (int i = decl.variadicIndex; i < supplied; ++i) {
            const auto& actual = arguments.at(i);
            if (actual && !call.isArgOmitted(i) && isKnown(actual->valueType())
                && !isNumeric(actual->valueType()))
                return QCoreApplication::translate("ParseDiagnostics", "函数 %1 第 %2 个实参类型不正确，需要浮点数")
                    .arg(decl.name).arg(i + 1);
        }
    }
    return {};
}

} // namespace

QString checkUserCallArgs(const UserFunctionDecl& decl, const FunctionNode& call, bool legacyCompatibility) {
    return checkArguments<FunctionNode, VariableNode>(decl, call, legacyCompatibility);
}

QString checkUserCallArgs(const UserFunctionDecl& decl, const execution::Call& call, bool legacyCompatibility) {
    return checkArguments<execution::Call, execution::Variable>(decl, call, legacyCompatibility);
}
