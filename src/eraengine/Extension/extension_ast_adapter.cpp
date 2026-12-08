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
// ---------------------------------------------------------------------------
// extension_ast_adapter.cpp —— 解析期声明注入（唯一接触 AstBuilder / sysvar 的地方）
//
// 除了本文件，扩展体系不再直接调用 AstBuilder 的注册插入点：
//   · ExtensionRegistry 只保存「名字 -> 实现」；
//   · 本类负责把声明交给解析层（AstBuilder / sysvar / CoreArgWiden）。
// ---------------------------------------------------------------------------
#include "Extension/extension_ast_adapter.h"

#include <QDebug>

#include "ast_builder.h"        // registerExtensionStatement / registerFormArgFunction …
#include "constant_table.h"     // ConstantTable::coreCsvForVariable
#include "system_variables.h"   // sysvar::registerExtensionSystemVariable / NameTable
#include <QCoreApplication>

// ---------------------------------------------------------------------------
// 语句 / 形态声明：直接转交 AstBuilder（本类只做策略，不做解析）
// ---------------------------------------------------------------------------
void ExtensionAstAdapter::declareStatement(const QString& name)
{
    AstBuilder::registerExtensionStatement(name.toUpper(), m_group);
}

ExtensionGroup ExtensionAstAdapter::statementGroup(const QString& upperName)
{
    return AstBuilder::extensionStatementGroup(upperName).value_or(ExtensionGroup::Unspecified);
}

bool ExtensionAstAdapter::isCoreStatement(const QString& upperName)
{
    return AstBuilder::isCoreInstructionName(upperName);
}

bool ExtensionAstAdapter::declareCompound(emuera::extension::CompoundHead head, bool engineOwned)
{
    return AstBuilder::registerExtensionCompound(std::move(head), engineOwned, m_group);
}

void ExtensionAstAdapter::declareOpaque(const QString& name)
{
    AstBuilder::registerOpaqueStatement(name.toUpper(), m_group);
}

void ExtensionAstAdapter::declareFormArg(const QString& name)
{
    AstBuilder::registerFormArgFunction(name.toUpper());
}

void ExtensionAstAdapter::declareExpression(const QString& name, OperandType ret,
                                            int minArgs, int maxArgs, ExtensionArgPatterns patterns,
                                            bool numericPromotion)
{
    AstBuilder::registerExtensionFunction(name.toUpper(), ret, minArgs, maxArgs, patterns,
                                           numericPromotion, m_group);
}

// ---------------------------------------------------------------------------
// 扩展系统变量：fail-fast（原生变量段保留）+ first-wins
// ---------------------------------------------------------------------------
void ExtensionAstAdapter::declareVariable(const QString& name, OperandType type, int size1D)
{
    const QString upper = name.toUpper();
    if (sysvar::systemVariableType(upper.toStdString()) != OperandType::Unknown) {
        qWarning() << QCoreApplication::translate("LoadWarnings", "[ext] 拒绝注册：") << name
                   << QCoreApplication::translate("LoadWarnings", "属原生系统变量（system_variables.h），扩展不得覆盖");
        return;
    }
    if (m_variables.contains(upper)) {
        qWarning() << QCoreApplication::translate("LoadWarnings", "[ext] 拒绝注册：") << name << QCoreApplication::translate("LoadWarnings", "已被其他扩展注册（first-wins）");
        return;
    }
    m_variables.insert(upper);
    sysvar::registerExtensionSystemVariable(upper.toStdString(), type,
                                            std::string_view{}, size1D);
}

// ---------------------------------------------------------------------------
// 名表映射：fail-fast（核心已映射拒绝）+ first-wins
// ---------------------------------------------------------------------------
void ExtensionAstAdapter::declareNameTable(const QString& variableName, const QString& csvFileName)
{
    const QString upper = variableName.toUpper();
    if (!ConstantTable::coreCsvForVariable(upper).isEmpty()) {
        qWarning() << QCoreApplication::translate("LoadWarnings", "[ext] 拒绝注册名表：") << variableName
                   << QCoreApplication::translate("LoadWarnings", "核心已映射（扩展不得改写核心名表）");
        return;
    }
    if (m_nameTables.contains(upper)) {
        qWarning() << QCoreApplication::translate("LoadWarnings", "[ext] 拒绝注册名表：") << variableName
                   << QCoreApplication::translate("LoadWarnings", "已被其他扩展注册（first-wins）");
        return;
    }
    m_nameTables.insert(upper);
    sysvar::registerExtensionNameTable(upper.toStdString(), csvFileName.toStdString());
}

// ---------------------------------------------------------------------------
// 核心命令实参个数放宽：fail-fast（必须是核心函数）+ first-wins
// ---------------------------------------------------------------------------
void ExtensionAstAdapter::widenCoreArgs(const QString& name, int minArgs, int maxArgs)
{
    const QString upper = name.toUpper();
    if (!isBuiltinFunction(upper.toStdString())) {
        qWarning() << QCoreApplication::translate("LoadWarnings", "[ext] 拒绝放宽实参个数：") << name << QCoreApplication::translate("LoadWarnings", "不是核心函数");
        return;
    }
    if (m_argWidens.contains(upper)) {
        qWarning() << QCoreApplication::translate("LoadWarnings", "[ext] 拒绝放宽实参个数：") << name << QCoreApplication::translate("LoadWarnings", "已被其他扩展登记（first-wins）");
        return;
    }
    m_argWidens.insert(upper);
    AstBuilder::registerCoreArgWiden(upper, minArgs, maxArgs);
}
