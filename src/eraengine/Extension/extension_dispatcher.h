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

#include <QList>
#include <QSet>
#include <QString>
#include <QVariant>

#include "instruction_ir.h"

#include "Extension/extension_context.h"
#include "Extension/extension_registry.h"

namespace execution { class Expr; }

// ---------------------------------------------------------------------------
// ExtensionDispatcher —— 扩展的**执行侧**
//
// 从 ExtensionRegistry 拆出（原来混在注册表里的 runStatement / runExpression）。
// 职责固定为「按名字把一次调用落到实现上，并把结果/错误送回引擎」：
//   · 查表（只读 Registry：语句表 / 式中函数表 / 桩集合）；
//   · 桩留痕：每个未实现的名字只告警一次（对齐 EE 的容错语义，不报错）；
//   · 式中函数**裸写**成语句（C# 方法与函数同表）：求值后丢弃/回写返回值；
//   · 异常桥接：语句形态没有求值器的 try/catch 兜底，必须在这里接住，
//     经 ctx.runtimeError 落到「置错误状态 + 报错」（与 ASSERT 同口径）；
//   · RESULT / RESULTS 回写（对齐 C# METHOD_Instruction.DoInstruction）。
//
// 状态：m_traced（留痕去重）是**运行期**状态，因此住在分派器，不在注册表。
// ---------------------------------------------------------------------------
class ExtensionDispatcher {
public:
    ExtensionDispatcher(ExtensionRegistry& registry, ExtensionContext& context)
        : m_registry(registry), m_context(context) {}

    // 式中函数求值入口（ExpressionEvaluator 的 BuiltinOp::Extension 回调转来）。
    // 未命中的名字返回 false（调用方按求值失败处理）。名字大小写不敏感。
    bool runExpression(const QString& name, const QList<QVariant>& args,
                       const QList<const execution::Expr*>& argNodes, QVariant& out);

    // 命中即执行；未命中返回 false（调用方落到通用路径）。
    bool runStatement(const QString& upperName, const execution::Instruction& line);
    bool runStatement(const QString& upperName, const LogicalLine& line) {
        return runStatement(upperName, execution::Instruction::lower(line));
    }

private:
    ExtensionRegistry& m_registry;
    ExtensionContext& m_context;
    QSet<QString> m_traced;   // 桩留痕去重（每个名字只一次）
};
