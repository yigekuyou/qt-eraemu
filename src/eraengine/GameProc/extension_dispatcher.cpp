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
// extension_dispatcher.cpp —— 扩展执行侧（查表 / 桩 / 异常 / 返回值回写）
//
// 从 extension_registry.h 原样搬来，只把 data 来源从「注册类自己的字段」
// 换成「Registry 的只读查询 + Context 的运行时能力」。
// ---------------------------------------------------------------------------
#include "extension_dispatcher.h"

#include <QDebug>
#include <stdexcept>

#include "print_template.h"        // flatString / isStringValue
#include "variable_storage.h"      // RESULT / RESULTS 回写

// ---------------------------------------------------------------------------
// 式中函数求值入口
// ---------------------------------------------------------------------------
bool ExtensionDispatcher::runExpression(const QString& name, const QList<QVariant>& args,
                                        const QList<const ExpressionNode*>& argNodes,
                                        QVariant& out)
{
    const ExtensionRegistry::ExprFn* fn = m_registry.findExpression(name.toUpper());
    if (fn == nullptr) return false;
    return (*fn)(args, argNodes, out);
}

// ---------------------------------------------------------------------------
// 语句分派
// ---------------------------------------------------------------------------
bool ExtensionDispatcher::runStatement(const QString& upperName, const LogicalLine& line)
{
    // ① 真实现：命中即执行。语句扩展绕过 ExpressionEvaluator，
    // 因此这里必须覆盖“求值前”和“实现调用”两段异常边界，
    // 统一送入 runtimeError，不能让异常穿过 Qt 事件循环。
    if (const ExtensionRegistry::StatementFn* fn = m_registry.findStatement(upperName)) {
        try {
            return (*fn)(line, line.arguments);
        } catch (const std::exception& error) {
            const QString message = QString::fromUtf8(error.what());
            if (m_context.runtimeError)
                m_context.runtimeError(message);
            else
                qWarning() << "[ext] 语句执行出错:" << upperName << message;
            return true;
        } catch (...) {
            const QString message = QStringLiteral("Unknown extension statement error");
            if (m_context.runtimeError)
                m_context.runtimeError(message);
            else
                qWarning() << "[ext] 语句执行出错:" << upperName << message;
            return true;
        }
    }

    // ② 桩：「留痕一次 + 跳过」（对齐 EE 的容错语义，不报错）
    if (m_registry.isStub(upperName)) {
        if (m_context.unsupportedInstruction)
            m_context.unsupportedInstruction(QStringLiteral("扩展命令尚未实现: ") + upperName);
        if (!m_traced.contains(upperName)) {
            m_traced.insert(upperName);
            // 「静默跳过」的桩一律按**未实现**留痕（与 ExecutionEngine 的
            // [未完成] 同一口径、同名只报一次）：此前只走 eraTrace 调试级，
            // 默认运行时等于静默丢失功能。
            qWarning() << "[未完成] 扩展命令尚未实现（运行期跳过）:" << upperName
                       << "行:" << line.position.toString();
        }
        return true;
    }

    // ③ 式中函数裸写（**方法与函数同表**）：C# 里 `DT_ROW_ADD "t", …` 这种
    //    语句形态就是调用该函数并丢弃返回值；这里按语句执行（实参 AST 已归约）。
    const ExtensionRegistry::ExprFn* exprFn = m_registry.findExpression(upperName);
    if (exprFn == nullptr) return false;

    try {
        QList<QVariant> args;
        QList<const ExpressionNode*> nodes;
        args.reserve(line.arguments.size());
        nodes.reserve(line.arguments.size());
        // 空实参要占位：`DT_SELECT "T", 过滤, , 目标`（FL3.8 战斗属性表全 0 的根因）。
        // 逗号族切分保留「,」标记，但不会生成空 Operand；只在同一字段已经为空时
        // 看到下一个逗号，才补一个 null 项。这样保留参数位置，同时让行尾多余逗号
        // 继续遵循解析器的“忽略”规则。
        const auto appendOmitted = [&] {
            nodes.append(nullptr);
            args.append(QVariant());
        };
        bool fieldEmpty = true;
        for (const Operand& op : line.arguments) {
            if (!op.isString && (op.raw == QLatin1String(",") || op.raw == QLatin1String(":"))) {
                // 只有逗号分隔实参；冒号属于其他语法标记，不改变字段状态。
                if (op.raw == QLatin1String(",")) {
                    if (fieldEmpty) appendOmitted();
                    fieldEmpty = true;
                }
                continue;
            }
            // LogicalLine 也允许直接携带省略 Operand。它已经占据一个参数位，
            // 不能再把其 AST（通常是占位用的 0）求值成显式整数 0。
            if (op.omitted) {
                appendOmitted();
                fieldEmpty = false;
                continue;
            }
            nodes.append(op.ast.get());
            if (op.ast && m_context.evaluateNode)
                args.append(m_context.evaluateNode(op.ast.get()));
            else
                throw std::runtime_error("Extension operand has no load-time AST");
            fieldEmpty = false;
        }

        QVariant value;
        const bool handled = (*exprFn)(args, nodes, value);

        // 对齐 C# METHOD_Instruction.DoInstruction：式中函数裸写成语句时，
        // 整数返回 RESULT，字符串返回 RESULTS。
        if (handled && m_context.storage) {
            const BuiltinFunctionSpec* spec = findExtensionFunction(upperName.toStdString());
            const bool returnsStr = spec ? (spec->ret == OperandType::Str)
                                         : isStringValue(value);
            if (returnsStr) {
                m_context.storage->setGlobalStr1D(QStringLiteral("RESULTS"), 0,
                                                  flatString(value).text, eravar::kGlobalScope);
            } else if (value.isValid()) {
                m_context.storage->setSystemVariable(QStringLiteral("RESULT"), 0,
                                                     value.toLongLong());
            }
        }
        return handled;
    } catch (const std::exception& error) {
        // 语句形态不经过 ExpressionEvaluator 的 try/catch，
        // 求值和实现调用必须共用这个错误出口。
        const QString message = QString::fromUtf8(error.what());
        if (m_context.runtimeError) m_context.runtimeError(message);
        else qWarning() << "[ext] 语句执行出错:" << upperName << message;
        return true;
    } catch (...) {
        const QString message = QStringLiteral("Unknown extension statement error");
        if (m_context.runtimeError) m_context.runtimeError(message);
        else qWarning() << "[ext] 语句执行出错:" << upperName << message;
        return true;
    }
}
