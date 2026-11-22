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

#include <QStringView>
#include <QCoreApplication>
#include "expression_ast.h"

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
        value = value * 10 + c.digitValue();
        any = true;
    }
    return any ? value : -1;
}

} // namespace

UserParamDecl classifyUserParam(const QString& rawName) {
    UserParamDecl p;
    p.name = rawName.trimmed();

    const QString upper = p.name.toUpper();
    if (upper == QLatin1String("ARG") || upper.startsWith(QLatin1String("ARG:"))) {
        const int idx = parseLocalIndex(QStringView(upper), 3);
        p.target = UserParamTarget::Arg;
        p.index = (idx >= 0) ? idx : 0;
        p.type = OperandType::Int;
        p.typeKnown = true;   // ARG 恒为整数局部槽
        return p;
    }
    if (upper == QLatin1String("ARGS") || upper.startsWith(QLatin1String("ARGS:"))) {
        const int idx = parseLocalIndex(QStringView(upper), 4);
        p.target = UserParamTarget::Args;
        p.index = (idx >= 0) ? idx : 0;
        p.type = OperandType::Str;
        p.typeKnown = true;   // ARGS 恒为字符串局部槽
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

QString checkUserCallArgs(const UserFunctionDecl& decl,
                          const FunctionNode& call, bool legacyCompatibility) {
    const auto& arguments = call.arguments();
    const int fixedCount = decl.variadicIndex >= 0 ? decl.variadicIndex : decl.paramCount();
    if (arguments.size() > decl.paramCount() && decl.variadicIndex < 0)
        return QCoreApplication::translate("ParseDiagnostics", "函数 %1 的实参过多（形参 %2 个，实得 %3 个）")
            .arg(decl.name).arg(fixedCount).arg(arguments.size());
    for (int i = 0; i < decl.params.size(); ++i) {
        const auto& formal = decl.params[i];
        const auto actual = arguments.value(i);
        const bool omitted = !actual || call.isArgOmitted(i);
        if (formal.isReference) {
            if (formal.isReferenceByName) {
                if (omitted || actual->valueType() != OperandType::Str)
                    return QCoreApplication::translate("ParseDiagnostics",
                        "函数 %1 第 %2 个 REFBYNAME 实参需要变量名字符串")
                        .arg(decl.name).arg(i + 1);
                continue;
            }
            const auto* var = omitted ? nullptr : dynamic_cast<const VariableNode*>(actual.data());
            if (!var || var->characterData || var->readOnly || var->dimension <= 0
                || var->dimension != formal.referenceDimension || var->valueType() != formal.type)
                return QCoreApplication::translate("ParseDiagnostics",
                    "函数 %1 第 %2 个 REF 实参需要同类型、同维数的非角色数组变量，不能省略")
                    .arg(decl.name).arg(i + 1);
        } else if (omitted) {
            if (!legacyCompatibility && !formal.hasDefault && !formal.hasImplicitDefault
                && formal.target != UserParamTarget::Arg && formal.target != UserParamTarget::Args)
                return QCoreApplication::translate("ParseDiagnostics", "函数 %1 第 %2 个实参不能省略")
                    .arg(decl.name).arg(i + 1);
        } else if (formal.typeKnown && isKnown(formal.type) && isKnown(actual->valueType())
                   && formal.type != actual->valueType()
                   && !(legacyCompatibility && formal.type == OperandType::Str)) {
            if (actual->valueType() == OperandType::Str)
                return QCoreApplication::translate("ParseDiagnostics", "函数 %1 第 %2 个实参需要%3，实得字符串（不能从字符串转换为整数）")
                    .arg(decl.name).arg(i + 1).arg(QString::fromUtf8(operandTypeName(formal.type)));
            return QCoreApplication::translate("ParseDiagnostics", "函数 %1 第 %2 个实参类型不正确，需要%3")
                .arg(decl.name).arg(i + 1).arg(QString::fromUtf8(operandTypeName(formal.type)));
        }
    }
    return {};
}
