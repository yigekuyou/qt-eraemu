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
        // 逗号族切分只产出「,」标记，**连续两个「,」之间什么也没有** —— 若在这里
        // 也把它们并掉，实参整体左移：4 参的 DT_SELECT 变成 3 参形态（写 RESULT
        // 而不是写目标变量），IDX 永远是 0，随后的
        // `DT_CELL_GET("CHARA_STATUS", IDX, …, 1)` 按 id=0 取不到行 → 全 0。
        // 对齐 C# ExpressionParser.ReduceArguments：省略的实参是「null 项」，
        // 参数量不变。这里用 nullptr 节点 + 无效 QVariant 表示，与式中函数
        // FunctionNode::isArgOmitted 的表示口径一致（扩展实现按
        // `a.value(i)` 无效 / `stringText` 为空串即可识别）。
        bool argPending = true;   // 行首就是第 1 个实参位：行首逗号 = 首参省略
        for (const Operand& op : line.arguments) {
            // 逗号族切分把「,」本身也当一个操作数（见 ast_builder 的 Raw 切分）；
            // 语句形态要的是实参，故跳过未加引号的逗号/冒号标记。
            if (!op.isString && (op.raw == QLatin1String(",") || op.raw == QLatin1String(":"))) {
                // 只有「,」是实参分隔符：连续两个 = 中间有一项省略。
                // 「:」是别的语法标记（如 FOR 的区间），既不是实参也不占位。
                if (op.raw == QLatin1String(",") && argPending) {
                    nodes.append(nullptr);
                    args.append(QVariant());
                } else if (op.raw == QLatin1String(",")) {
                    argPending = true;
                }
                continue;
            }
            nodes.append(op.ast.get());
            if (op.ast && m_context.evaluateNode)
                args.append(m_context.evaluateNode(op.ast.get()));
            else
                throw std::runtime_error("Extension operand has no load-time AST");
            argPending = false;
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
