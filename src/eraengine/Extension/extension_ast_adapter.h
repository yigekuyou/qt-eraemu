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
#pragma once

#include <QSet>
#include <QString>
#include "ExtensionApi/ast_token.h"

#include "function_types.h"   // OperandType / isBuiltinFunction

// ---------------------------------------------------------------------------
// ExtensionAstAdapter —— 扩展的**解析期声明注入**（唯一通道）
//
// 从 ExtensionRegistry 拆出。只做一件事：把「扩展声明了什么」告诉解析层，
// 不保存任何实现、不参与运行期分派。
//
// 迁入的职责（原来混在注册表里）：
//   · 语句名登记（reg / regOpaque / regExpr 的解析期那一半）；
//   · 实参形态（StrForm）；
//   · 扩展**系统变量**与名表映射（sysvar 的扩展表是解析期合并的，属声明）；
//   · 核心命令的实参个数放宽（EM 私家版 GCLEAR 2/6 参）。
//
// 策略（fail-fast / first-wins）留在本类：它是「声明」的唯一权威，
// 拒绝语义与具体声明同源，散到调用方反而会出现第二份判断。
// ---------------------------------------------------------------------------
struct ExtensionArgPatterns;

class ExtensionAstAdapter {
public:
    void setGroup(ExtensionGroup group) { m_group = group; }
    [[nodiscard]] static ExtensionGroup statementGroup(const QString& upperName);
    [[nodiscard]] static bool isCoreStatement(const QString& upperName);

    // 扩展语句名：解析期不再报「未识别的指令」
    void declareStatement(const QString& name);
    bool declareCompound(emuera::extension::CompoundHead head, bool engineOwned = false);

    // 「不解析实参」的声明型语句（VARI/VARS）：整行剩余文本 = 一个不透明操作数
    void declareOpaque(const QString& name);

    // 实参是 StrForm（文本 + {…}/%…%）的函数
    // 注：PUTFORM / STRLENFORM / STRLENFORMU 是**核心**函数，形态声明已回归
    // 复合指令 token，不经本方法。
    void declareFormArg(const QString& name);

    // 式中函数的形态（返回类型 + 实参个数区间）—— 注入运行期扩展函数表
    void declareExpression(const QString& name, OperandType ret, int minArgs, int maxArgs,
                           ExtensionArgPatterns patterns, bool numericPromotion = false);

    // 扩展系统变量（EE 的 DAYNAME/TIMENAME/MONEYNAME…）：size1D <= 0 不指定
    void declareVariable(const QString& name, OperandType type, int size1D = 0);

    // 为基础变量补名表映射（DAY -> DAY.CSV）
    void declareNameTable(const QString& variableName, const QString& csvFileName);

    // 放宽**核心命令**的实参个数区间（核心实现不动）
    void widenCoreArgs(const QString& name, int minArgs, int maxArgs);

private:
    ExtensionGroup m_group = ExtensionGroup::Unspecified;
    QSet<QString> m_variables;    // 已登记的扩展系统变量（大写，first-wins）
    QSet<QString> m_nameTables;   // 已登记的名表映射（基础变量名，大写）
    QSet<QString> m_argWidens;    // 已放宽实参个数的核心命令（first-wins）
};
