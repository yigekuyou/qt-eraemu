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

#include <QDebug>     // 拒绝注册的 qWarning 留痕
#include <QHash>
#include <QSet>
#include <QString>
#include <QVariant>
#include <functional>
#include <utility>

#include "ast/tables/function_types.h"   // isBuiltinFunction（核心名 fail-fast）
#include "instruction_ir.h"     // LogicalLine / Operand

#include "Extension/extension_ast_adapter.h"

namespace execution { class Expr; }

// ---------------------------------------------------------------------------
// ExtensionRegistry —— 扩展**函数表**（只做名字 / 签名 / 实现）
//
// 拆分之二（原注册类承担 8 件事，现只剩一件）：
//   注册函数 ✔ / 名字与签名 ✔ / 拒绝策略（fail-fast、first-wins）✔
//
// 已经搬走、不再属于本类：
//   · 解析期声明  -> ExtensionAstAdapter（语句名 / 形态 / 系统变量 / 名表 / 放宽参数）
//   · 运行期能力  -> ExtensionContext（存储 / 内省 / 宿主 / 诊断 / 音频）
//   · 执行与错误桥接 -> ExtensionDispatcher（查表 / 桩留痕 / 异常 / RESULT 回写）
//   · 存档恢复    -> ExtensionSaveAdapter（MAP / XML / DT）
//   · 装哪些扩展  -> ExtensionCatalog（EE + fork 族）
//
// 因此本类现在是：两张表 + 一个桩集合 + 一条拒绝策略。没有服务、没有指针、
// 没有全局副作用 —— 可以作为纯数据被单测直接构造。
//
// 扩展侧仍然只写简单调用：
//   ext.reg("NAME")                   只登记名字（待补全 -> 留痕跳过）
//   ext.reg("NAME", 语句实现)          登记语句实现
//   ext.regExpr("NAME", ret, min, max, 式中实现)  登记式中函数
//   ext.regOpaque("NAME")             不解析实参的声明型语句
// 解析期声明走 ast.declareXxx(...)，运行期能力走 ctx.xxx。
// ---------------------------------------------------------------------------
class ExtensionRegistry {
public:
    // 语句型扩展函数：命中即执行，返回 true 表示已处理（否则调用方落通用路径）
    using StatementFn =
        std::function<bool(const execution::Instruction& line, const QList<execution::Argument>& args)>;

    // 式中（表达式内）扩展函数：实参已由求值器求值（省略实参为无效 QVariant，
    // argNodes 与之一一对应）；返回 true 表示已处理（out = 返回值）。
    using ExprFn = std::function<bool(const QList<QVariant>& args,
                                      const QList<const execution::Expr*>& argNodes,
                                      QVariant& out)>;

    // 声明注入通道（唯一副作用出口；Registry 自己不碰 AstBuilder）
    explicit ExtensionRegistry(ExtensionAstAdapter& ast) : m_ast(ast) {}

    void setSelection(const ExtensionSelection* selection) { m_selection = selection; }

    // ---- 注册（复杂度由本类承担；扩展只写这几行）------------------------

    // ① 只登记名字：统一「留痕跳过」桩（待补全函数；运行期每名留痕一次）
    void reg(const QString& name) {
        const QString upper = failFastChecked(name);
        if (upper.isEmpty()) return;
        m_stubs.insert(upper);
        m_ast.declareStatement(upper);
    }

    // ② 登记名字 + 实现（重载：参数个数不同；同 fail-fast / first-wins）
    void reg(const QString& name, StatementFn fn) {
        const QString upper = failFastChecked(name);
        if (upper.isEmpty()) return;
        m_functions.insert(upper, std::move(fn));
        m_ast.declareStatement(upper);
    }

    bool regCompound(emuera::extension::CompoundHead head, StatementFn fn = {}) {
        const QString name = failFastChecked(head.spelling());
        if (name.isEmpty() || !m_ast.declareCompound(std::move(head))) return false;
        if (fn) m_functions.insert(name, std::move(fn));
        else m_stubs.insert(name);
        return true;
    }

    bool regEngineCompound(emuera::extension::CompoundHead head) {
        return !failFastChecked(head.spelling()).isEmpty() && m_ast.declareCompound(std::move(head), true);
    }

    // ③ 登记「声明型」语句（VARI/VARS）：名字算已知指令，但实参**不切分、
    //    不归约**（整行剩余 = 一个不透明操作数）。对齐 C# LogicalLineParser
    //    的 VARI/VARS 专用分支；真正的实参由 EraParseTable 按行文本重建。
    //    与 reg() 不同：不在运行期留「桩」痕迹 —— 这类语句由 ExecutionEngine
    //    的专用分支处理，轮不到桩。
    void regOpaque(const QString& name) {
        const QString upper = failFastChecked(name);
        if (upper.isEmpty()) return;
        m_stubs.remove(upper);   // 若此前按 reg() 登记过桩，改判「不透明」
        m_ast.declareOpaque(upper);
    }

    // ④ 登记**式中函数**（表达式内可调用）：注入运行期扩展函数表（签名 =
    //    返回类型 + 参数个数）并保存实现。求值 opcode 统一 BuiltinOp::Extension，
    //    由 ExpressionEvaluator 的扩展回调转回 ExtensionDispatcher::runExpression。
    //    同时登记为扩展语句名：裸写（覆盖组把 EE 名单当命令逐条跑）不报警告，
    //    运行期按桩静默跳过（式中函数本就应带参数，裸写无意义）。
    void regExpr(const QString& name, OperandType ret, int minArgs, int maxArgs, ExprFn fn,
                 ExtensionArgPatterns patterns = {}, bool numericPromotion = false,
                 bool alongsideStatement = false) {
        const QString upper = failFastChecked(name, alongsideStatement);
        if (upper.isEmpty()) return;
        storeExpression(upper, ret, minArgs, maxArgs, std::move(fn), patterns, numericPromotion);
        m_ast.declareStatement(upper);
    }

    bool regCompoundExpr(emuera::extension::CompoundHead head, OperandType ret,
                         int minArgs, int maxArgs, ExprFn fn,
                         ExtensionArgPatterns patterns = {}, bool numericPromotion = false) {
        const QString name = failFastChecked(head.spelling());
        if (!fn || name.isEmpty() || !m_ast.declareCompound(std::move(head))) return false;
        storeExpression(name, ret, minArgs, maxArgs, std::move(fn), patterns, numericPromotion);
        return true;
    }

    // ---- 查询（分派侧只读；查询侧零扩展名）------------------------------

    [[nodiscard]] const StatementFn* findStatement(const QString& upperName) const {
        const auto it = m_functions.constFind(upperName);
        return it == m_functions.constEnd() || !statementEnabled(upperName) ? nullptr : &it.value();
    }

    [[nodiscard]] const ExprFn* findExpression(const QString& upperName) const {
        const auto it = m_exprFunctions.constFind(upperName);
        if (it == m_exprFunctions.constEnd()) return nullptr;
        if (m_selection && m_selection->anyDisabled()
            && !findExtensionFunction(upperName.toStdString(), *m_selection)) return nullptr;
        return &it.value();
    }

    [[nodiscard]] bool isStub(const QString& upperName) const {
        return m_stubs.contains(upperName) && statementEnabled(upperName);
    }

    [[nodiscard]] QStringList statementNames() const {
        QSet<QString> names;
        for (const auto& name : m_stubs) if (statementEnabled(name)) names.insert(name);
        for (auto it = m_functions.cbegin(); it != m_functions.cend(); ++it)
            if (statementEnabled(it.key())) names.insert(it.key());
        for (const auto& name : expressionNames())
            if (statementEnabled(name)) names.insert(name);
        return names.values();
    }

    [[nodiscard]] QStringList expressionNames() const {
        QStringList names = m_exprFunctions.keys();
        if (m_selection && m_selection->anyDisabled())
            names.removeIf([this](const QString& name) { return !findExpression(name); });
        return names;
    }

private:
    [[nodiscard]] bool statementEnabled(const QString& upperName) const {
        return !m_selection || !m_selection->anyDisabled()
            || m_selection->enabled(m_ast.statementGroup(upperName));
    }

    void storeExpression(const QString& upperName, OperandType ret, int minArgs, int maxArgs,
                         ExprFn fn, const ExtensionArgPatterns& patterns, bool numericPromotion) {
        m_exprFunctions.insert(upperName, std::move(fn));
        m_ast.declareExpression(upperName, ret, minArgs, maxArgs, patterns, numericPromotion);
    }

    // fail-fast + first-wins（Xorg：核心段保留 / opcode 已被占用 -> AddExtension 失败）。
    // 返回规范化大写名；被拒绝返回空串 —— 复杂度由本类承担，扩展侧无感知。
    [[nodiscard]] QString failFastChecked(const QString& name, bool alongsideStatement = false) const {
        const QString upper = name.toUpper();
        if (isBuiltinFunction(upper.toStdString())) {
            qWarning() << "[ext] 拒绝注册：" << name
                       << "属核心函数（kBuiltinFunctions），扩展不得覆盖";
            return {};
        }
        if (ExtensionAstAdapter::isCoreStatement(upper)) {
            qWarning() << "[ext] 拒绝注册：" << name << "属核心指令，扩展不得覆盖";
            return {};
        }
        if ((!alongsideStatement && m_functions.contains(upper)) || m_stubs.contains(upper)
            || m_exprFunctions.contains(upper)) {
            qWarning() << "[ext] 拒绝注册：" << name << "已被其他扩展注册（first-wins）";
            return {};
        }
        return upper;
    }

    const ExtensionSelection* m_selection = nullptr;
    ExtensionAstAdapter& m_ast;                  // 声明注入（不持有）
    QHash<QString, StatementFn> m_functions;     // 扩展语句实现（名字 -> 执行器）
    QHash<QString, ExprFn>      m_exprFunctions; // 扩展式中函数（名字 -> 求值）
    QSet<QString> m_stubs;                       // 只登记名字的桩
};
