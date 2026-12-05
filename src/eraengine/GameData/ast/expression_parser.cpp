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
#include <QVariant>
#include "expression_parser.h"
#include "word.h"
#include "operator_table.h"
#include "function_types.h"
#include "system_variables.h"
#include "sk_audio_constants.h"
#include "strform_parser.h"
#include <QDebug>
#include <QCoreApplication>

namespace {
constexpr int kMaxDepth = 2048;   // 防止畸形输入导致栈溢出
}

ExpressionParser::ExpressionParser() = default;

void ExpressionParser::stampSpan(const QSharedPointer<ExpressionNode>& node, int startToken) {
    if (!node) return;
    if (startToken < 0 || startToken >= m_tokens.size()) return;
    const int endTok = m_current - 1;              // 刚消费的最后一个 token
    if (endTok < startToken) return;
    const int begin = m_tokens.at(startToken).column();
    if (begin < 0) return;                         // 无位置信息（合成 token）
    const ExpressionToken& last = m_tokens.at(endTok);
    int end = last.column();
    if (end >= 0) end += last.value().size();
    node->setSpan(SourceSpan{begin, end});
}

int ExpressionParser::binaryPrecedence(TokenType type) {
    // 单一来源：运算符表（operator_table.h）
    return operatorPrecedence(type);
}

BindingPower ExpressionParser::binaryBindingPower(TokenType type) {
    // 单一来源：运算符表（operator_table.h）—— 左结合 {p, p+1}、右结合 {p, p}
    return operatorBindingPower(type);
}

QSharedPointer<ExpressionNode> ExpressionParser::parseSource(const QString& text) {
    return parse(ExpressionLexer().tokenize(text));
}

QSharedPointer<ExpressionNode> ExpressionParser::parse(const QList<ExpressionToken>& tokens) {
    m_tokens = tokens;
    m_current = 0;
    m_depth = 0;

    if (m_tokens.isEmpty()) {
        return nullptr;
    }

    for (const auto& token : tokens) {
        if (token.type() == TokenType::UNKNOWN
            || (token.type() == TokenType::NUMBER && !token.integerValid() && !token.floatValid())) return nullptr;
    }
    QSharedPointer<ExpressionNode> ast = parseExpression();
    // 容忍尾随的 END_OF_FILE；其余多余 token 视为解析失败。
    if (ast && !isAtEnd() && !check(TokenType::END_OF_FILE)) {
        if (m_verbose) qDebug() << "Parse error: unexpected trailing token" << peek().value();
        return nullptr;
    }
    return ast;
}

QSharedPointer<ExpressionNode> ExpressionParser::parseExpression() {
    if (++m_depth > kMaxDepth) {
        --m_depth;
        return nullptr;
    }

    const int startTok = m_current;
    QSharedPointer<ExpressionNode> node = parseBinary(1);

    // 三元运算符：cond ? then # else（OperatorCode Ternary_a = "?" / Ternary_b = "#"）
    //
    // 结合性 = **左结合**。对齐 C# TermStack：`?`(0x05) 与 `#`(0x10) 同属三元且优先级
    // 低于一切二元运算符；归约规则是「栈顶优先级 ≥ 新优先级即归约」→ 同级左结合
    // （运算符.md「同优先级左结合」）。故
    //     A ? B # C ? D # E   ==   ((A ? B # C) ? D # E)
    // 分支只取**非三元**表达式（parseBinary）——`?` 在 C# 里是同级，未加括号的嵌套
    // `?` 会先触发归约而栈内不足三个操作数，抛 CodeEE「式の数が不足しています」，
    // 所以 `A ? B ? C # D # E` 不是合法写法（要嵌套必须加括号）。
    while (node && check(TokenType::QUESTION)) {
        consume(TokenType::QUESTION, "Expected ?");
        QSharedPointer<ExpressionNode> thenExpr = parseBinary(1);
        // `#` 缺失是真语法错误（C# 同样报错）：consume 返回合成 EOF，不再继续吃
        // else 分支 —— 否则会把后续 token 当成 else，产出**语义错误**的 IfNode。
        const ExpressionToken sep = consume(TokenType::TERNARY_SEP, "Expected #");
        QSharedPointer<ExpressionNode> elseExpr =
            (sep.type() == TokenType::END_OF_FILE) ? nullptr : parseBinary(1);
        if (!thenExpr || !elseExpr) {
            node = nullptr;
            break;
        }
        node = QSharedPointer<IfNode>::create(node, thenExpr, elseExpr);
        stampSpan(node, startTok);
    }

    --m_depth;
    return node;
}

QSharedPointer<ExpressionNode> ExpressionParser::parseBinary(int minPrecedence) {
    const int startTok = m_current;
    QSharedPointer<ExpressionNode> left = parseUnary();
    if (!left) {
        return nullptr;
    }

    while (true) {
        const ExpressionToken op = peek();
        // 绑定力（Pratt）：单一来源 = 运算符表（operator_table.h）。
        const BindingPower bp = binaryBindingPower(op.type());
        if (bp.left == 0 || bp.left < minPrecedence) {
            break;
        }
        advance();  // consume operator

        // 右操作数的最小绑定力：左结合 {p, p+1} 会停在下个同级运算符（先归约左），
        // 右结合 {p, p} 会继续递归吞进去（后归约右）。见 operator_table.h。
        QSharedPointer<ExpressionNode> right = parseBinary(bp.right);
        if (!right) {
            return nullptr;
        }
        left = QSharedPointer<BinaryOpNode>::create(left, op, right);
        stampSpan(left, startTok);
    }

    stampSpan(left, startTok);
    return left;
}

QSharedPointer<ExpressionNode> ExpressionParser::parseUnary() {
    // 前置一元运算符
    if (check(TokenType::MINUS) || check(TokenType::PLUS) || check(TokenType::NOT)
        || check(TokenType::BIT_NOT) || check(TokenType::INCREMENT)
        || check(TokenType::DECREMENT)) {
        const int startTok = m_current;
        const ExpressionToken op = advance();
        if (check(TokenType::MINUS) || check(TokenType::PLUS) || check(TokenType::NOT)
            || check(TokenType::BIT_NOT) || check(TokenType::INCREMENT) || check(TokenType::DECREMENT)) return nullptr;
        const bool parenthesized = check(TokenType::LEFT_PAREN);
        QSharedPointer<ExpressionNode> operand = parseUnary();
        if (!parenthesized && op.type() == TokenType::NOT && operand && operand->kind() == NodeKind::UnaryOp
            && static_cast<const UnaryOpNode&>(*operand).isPostfix()) return nullptr;
        if ((op.type() == TokenType::INCREMENT || op.type() == TokenType::DECREMENT)
            && operand && (operand->kind() != NodeKind::Variable || operand->valueType() != OperandType::Int)) return nullptr;
        if (!operand) {
            return nullptr;
        }
        auto node = QSharedPointer<UnaryOpNode>::create(op, operand);
        stampSpan(node, startTok);
        return node;
    }

    QSharedPointer<ExpressionNode> node = parsePrimary();
    if (!node) {
        return nullptr;
    }

    // 后置一元运算符（++ / --）：返回值是**自增前**的值，但变量本身要自增
    if (check(TokenType::INCREMENT) || check(TokenType::DECREMENT)) {
        const int startTok = m_current - 1;
        const ExpressionToken op = advance();
        if (node->kind() != NodeKind::Variable || node->valueType() != OperandType::Int) return nullptr;
        node = QSharedPointer<UnaryOpNode>::create(op, node, /*postfix=*/true);
        stampSpan(node, startTok < 0 ? 0 : startTok);
    }
    return node;
}

QSharedPointer<ExpressionNode> ExpressionParser::parsePrimary() {
    const int startTok = m_current;   // 供 stampSpan 用（各 return 前给节点打区间）
    if (check(TokenType::STRFORM_AT) || check(TokenType::YEN_AT)) {
        auto n = parseFormTerm();
        stampSpan(n, startTok);
        return n;
    }
    if (check(TokenType::NUMBER)) {
        auto n = QSharedPointer<LiteralNode>::create(consume(TokenType::NUMBER, "Expected number"));
        stampSpan(n, startTok);
        return n;
    }
    if (check(TokenType::STRING)) {
        auto n = QSharedPointer<LiteralNode>::create(consume(TokenType::STRING, "Expected string"));
        stampSpan(n, startTok);
        return n;
    }
    if (check(TokenType::IDENTIFIER)) {
        if (m_current + 1 < m_tokens.size() &&
            m_tokens[m_current + 1].type() == TokenType::LEFT_PAREN) {
            auto n = parseFunctionCall();
            stampSpan(n, startTok);
            return n;
        }
        // 无括号的**0 参内建函数**（PRINTCLENGTH / GETCOLOR / GETTIME / …）：
        // C# 把方法名与变量名放同一标识符字典，没有同名变量时按方法调用
        // （GETCOLOR 就是这种写法）。这里对 minArgs==0 的内建名按 0 参函数
        // 归约 —— 否则裸标识符落进未知变量恒为 0。
        if (const auto* spec = findFunctionSpec(m_tokens[m_current].value().toStdString(), m_extensions);
            spec != nullptr && spec->minArgs == 0) {
            const ExpressionToken token = advance();
            const QList<QSharedPointer<ExpressionNode>> noArgs;
            auto fn = QSharedPointer<FunctionNode>::create(token.value(), noArgs);
            const FunctionResolution res = resolveFunctionCall(token.value(), m_functionTypeProvider, m_extensions);
            if (res.isUserFunction) {
                fn->setUserFunction(true);
                fn->setValueType(res.returnType);
            } else if (res.isBuiltin) {
                if (res.extensionSpec) fn->setExtensionSpec(res.extensionSpec);
                else fn->setBuiltinIndex(res.builtinIndex);
                fn->setValueType(resolvedFunctionReturnType(res, noArgs));
            } else {
                fn->setValueType(OperandType::Unknown);
                fn->setArityError(QStringLiteral("未定义的函数 %1").arg(token.value()));
            }
            stampSpan(fn, startTok);
            return fn;
        }
        if (const auto value = SkAudio::constant(m_tokens[m_current].value())) {
            advance();
            auto literal = QSharedPointer<LiteralNode>::create(*value);
            stampSpan(literal, startTok);
            return literal;
        }
        // `#DIM CONST NAME = value`：在解析期折叠为字面量（对齐 C# 的常数）
        if (m_constantValueProvider) {
            const bool hasIndex = (m_current + 1 < m_tokens.size()
                                   && m_tokens[m_current + 1].type() == TokenType::COLON);
            const QVariant cv = m_constantValueProvider(m_tokens[m_current].value());
            if (cv.isValid() && !hasIndex) {
                advance();
                QSharedPointer<LiteralNode> n;
                if (cv.typeId() == QMetaType::QString)
                    n = QSharedPointer<LiteralNode>::create(cv.toString());
                else if (cv.typeId() == QMetaType::Double)
                    n = QSharedPointer<LiteralNode>::create(LiteralNode::floating(cv.toDouble()));
                else
                    n = QSharedPointer<LiteralNode>::create(cv.toLongLong());
                stampSpan(n, startTok);
                return n;
            }
        }
        auto n = parseVariable();
        stampSpan(n, startTok);
        return n;
    }
    if (check(TokenType::LEFT_PAREN)) {
        const int startTok = m_current;
        advance();
        QSharedPointer<ExpressionNode> expr = parseExpression();
        if (!check(TokenType::RIGHT_PAREN)) {
            if (m_verbose) qDebug() << "Parse error: Expected )";
            return nullptr;
        }
        advance();
        stampSpan(expr, startTok);   // 含外层括号
        return expr;
    }
    return nullptr;
}

QSharedPointer<ExpressionNode> ExpressionParser::parseVariable() {
    const ExpressionToken token = consume(TokenType::IDENTIFIER, "Expected variable name");

    // 强类型：$ 前缀 = 字符串变量；否则查系统变量表（RESULTS/LOCALS/GLOBALS/…）
    const QString name = token.value();
    if (name.compare(QLatin1String("TO"), Qt::CaseInsensitive) == 0
        || name.compare(QLatin1String("IS"), Qt::CaseInsensitive) == 0) return nullptr;
    const auto slot = tokenizeSlot(name);
    OperandType varType = isKnown(slot.type) ? slot.type : OperandType::Int;
    if (name.startsWith(QLatin1Char('$'))) {
        varType = OperandType::Str;
    } else {
        const OperandType sys = sysvar::systemVariableTypeDyn(name.toStdString());
        if (isKnown(sys)) varType = sys;
        // 未登记的标识符按 Int 处理（对齐 C#：未知标识符在归约期报错）
        // 注：函数形参与用户变量由**装载期类型表**提前提供（见 LoadTimeVarTypes），
        //     所以正常工程里不会走到这条兜底。
    }

    if (m_variableTypeProvider) {
        const auto t = m_variableTypeProvider(name);
        if (isKnown(t)) varType = t;
    }
    auto varNode = QSharedPointer<VariableNode>::create(name, varType);

    // 数组下标：VAR:index[:index2...]
    //
    // 对齐 C# VariableParser.ReduceVariable + ExpressionParser.ReduceVariableArgument：
    // 下标是**单个项**（字面量 / 标识符 / 函数调用 / 变量 / 括号表达式），
    // 而不是任意表达式。否则 `LOCALS:LOCAL == "0"` 会被解析成
    // `LOCALS:(LOCAL == "0")` 从而丢掉比较运算（类型也随之错判）。
    QList<int> keywordCandidates;
    QList<QSharedPointer<ExpressionNode>> indices;
    while (check(TokenType::COLON)) {
        advance();
        const int start = m_current;
        const bool identifier = check(TokenType::IDENTIFIER);
        QSharedPointer<ExpressionNode> index = parseIndexTerm();
        if (!index) {
            return nullptr;
        }
        if (identifier && m_current == start + 1 && index->kind() == NodeKind::Variable)
            keywordCandidates.append(indices.size());
        indices.append(index);
        if (indices.size() > 3) return nullptr;
    }
    // Wait for the complete argument list: CHARADATA may omit the character ID.
    if (m_constantNameProvider) {
        for (int position : keywordCandidates) {
            auto& index = indices[position];
            const QString ident = static_cast<const VariableNode&>(*index).name();
            if ((!m_variableTypeProvider || !isKnown(m_variableTypeProvider(ident)))
                && !isKnown(sysvar::systemVariableTypeDyn(ident.toStdString()))
                && m_constantNameProvider(name, ident, position, indices.size()))
                index = QSharedPointer<LiteralNode>::create(ident);
        }
    }
    for (const auto& index : indices) varNode->addIndex(index);
    return varNode;
}

// 变量下标的单个项（C#：reduceTerm(..., varArg:true) 只取一个项）
QSharedPointer<ExpressionNode> ExpressionParser::parseIndexTerm() {
    if (check(TokenType::NUMBER)) {
        return QSharedPointer<LiteralNode>::create(consume(TokenType::NUMBER, "Expected number"));
    }
    if (check(TokenType::STRING)) {
        return QSharedPointer<LiteralNode>::create(consume(TokenType::STRING, "Expected string"));
    }
    // 字符串下标：VAR:MASTER:@"技能{LCOUNT}"（C# LiteralStringWT/FormattedStringWT
    // 可作为变量的「字符串引数」，运行时按 CSV/常数名解析）
    if (check(TokenType::STRFORM_AT) || check(TokenType::YEN_AT)) {
        return parseFormTerm();
    }
    if (check(TokenType::IDENTIFIER)) {
        if (m_current + 1 < m_tokens.size() &&
            m_tokens[m_current + 1].type() == TokenType::LEFT_PAREN) {
            return parseFunctionCall();
        }
        // 变量下标项：只取标识符本身。后续 `:下标` 链属于**外层**变量
        // （C# ReduceVariable 从左到右归约：TALENT:選択中角色ID:LOCAL =
        //   TALENT[選択中角色ID][LOCAL]）。若这里走 parseVariable()，
        // 内层变量会把 `:LOCAL` 吞成自己的下标，外层只剩一个下标，
        // 角色变量读取全部塌到 [0][0]。
        const ExpressionToken tok = consume(TokenType::IDENTIFIER, "Expected variable name");
        const QString identName = tok.value();
        OperandType varType = OperandType::Int;
        if (identName.startsWith(QLatin1Char('$'))) {
            varType = OperandType::Str;
        } else {
            const OperandType sys = sysvar::systemVariableTypeDyn(identName.toStdString());
            if (isKnown(sys)) varType = sys;
        }
        if (m_variableTypeProvider) {
            const auto t = m_variableTypeProvider(identName);
            if (isKnown(t)) varType = t;
        }
        return QSharedPointer<VariableNode>::create(identName, varType);
    }
    if (check(TokenType::LEFT_PAREN)) {
        advance();
        QSharedPointer<ExpressionNode> expr = parseExpression();
        if (!check(TokenType::RIGHT_PAREN)) {
            if (m_verbose) qDebug() << "Parse error: Expected ) in variable index";
            return nullptr;
        }
        advance();
        return expr;
    }
    return nullptr;
}

// @"..." / \@...#...\@（格式化串项）
QSharedPointer<ExpressionNode> ExpressionParser::parseFormTerm() {
    const bool yenAt = check(TokenType::YEN_AT);
    const ExpressionToken tok = advance();
    return parseFormSource(tok.value(), yenAt);
}

QSharedPointer<ExpressionNode> ExpressionParser::parseFormSource(const QString& source, bool yenAt) {
    if (m_formProvider) return m_formProvider(source, yenAt);
    const auto resolve = [this](const QString& text) {
        ExpressionParser nested = *this;
        // Script FORM retains scoped variable references, as at runtime.
        if (m_keepFormReferences) nested.setConstantValueProvider({});
        return nested.parseSource(text);
    };
    return yenAt ? StrFormParser::parseYenAt(source, resolve, m_ignoreTripleSymbols)
                 : QSharedPointer<ExpressionNode>(StrFormParser::parse(source, resolve, m_ignoreTripleSymbols));
}

QSharedPointer<ExpressionNode> ExpressionParser::parseFunctionCall() {
    const ExpressionToken token = consume(TokenType::IDENTIFIER, "Expected function name");
    if (!match(TokenType::LEFT_PAREN)) {
        if (m_verbose) qDebug() << "Parse error: Expected ( after function name";
        return nullptr;
    }

    QList<QSharedPointer<ExpressionNode>> args;
    QList<int> omittedArgs;   // 空实参位置（语义上「省略」，不是显式 0）
    if (!check(TokenType::RIGHT_PAREN)) {
        while (true) {
            // 允许空实参（Emuera 常见：GET_INT(, "x", ...)、FUNC(a,)）
            if (check(TokenType::COMMA)) {
                omittedArgs.append(args.size());
                args.append(QSharedPointer<LiteralNode>::create(0));
                advance();
                continue;
            }
            if (check(TokenType::RIGHT_PAREN)) {
                break;
            }
            QSharedPointer<ExpressionNode> arg = parseExpression();
            if (!arg) {
                return nullptr;
            }
            args.append(arg);
            if (!match(TokenType::COMMA)) {
                break;
            }
        }
    }

    if (!match(TokenType::RIGHT_PAREN)) {
        if (m_verbose) qDebug() << "Parse error: Expected )";
        return nullptr;
    }

    auto fn = QSharedPointer<FunctionNode>::create(token.value(), args);
    for (int oi : omittedArgs) fn->markArgOmitted(oi);

    // 解析函数调用（对齐 C# IdentifierDictionary.GetFunctionMethod）：
    //   用户自定义函数（#FUNCTION(S)）优先 → 内置函数（内部命令）→ 未定义。
    const FunctionResolution res = resolveFunctionCall(token.value(), m_functionTypeProvider, m_extensions);
    if (res.isUserFunction) {
        fn->setUserFunction(true);
        fn->setValueType(res.returnType);
    } else if (res.isBuiltin) {
        if (res.extensionSpec) fn->setExtensionSpec(res.extensionSpec);
        else fn->setBuiltinIndex(res.builtinIndex);
        fn->setValueType(resolvedFunctionReturnType(res, args));
        // 解析期先做一次校验（此时变量类型多为 Unknown，类型检查宽松；
        // markLoadComplete 会在类型回填后再校验一遍）
        if (const BuiltinFunctionSpec* s = fn->builtinSpec()) {
            fn->setArityError(validateBuiltinCall(*s, args, fn.get()));
        }
    } else if (args.isEmpty()
               && isKnown(sysvar::systemVariableTypeDyn(token.value().toStdString()))) {
        // 伪变量写作 0 参调用：`LINECOUNT()` == `LINECOUNT`（eraTW/EE 惯用写法）。
        // 原版 C# 会按「未定義関数」报错，但测试规范（组28）与 EE 允许此写法。
        return QSharedPointer<VariableNode>::create(
            token.value(), sysvar::systemVariableTypeDyn(token.value().toStdString()));
    } else {
        // C#：IdentifierDictionary.ThrowException(idStr, true) —— 未定义的関数
        fn->setValueType(OperandType::Unknown);
        fn->setArityError(QStringLiteral("未定义的函数 %1").arg(token.value()));
    }
    if (res.isBuiltin && fn->builtinSpec() && fn->builtinSpec()->op == BuiltinOp::StrForm
        && args.size() == 1 && args.first()->kind() == NodeKind::Literal && args.first()->isString()) {
        return parseFormSource(static_cast<const LiteralNode&>(*args.first()).strValue(), false);
    }
    return fn;
}

bool ExpressionParser::match(TokenType type) {
    if (check(type)) {
        advance();
        return true;
    }
    return false;
}

bool ExpressionParser::check(TokenType type) {
    if (isAtEnd()) {
        return false;
    }
    return m_tokens[m_current].type() == type;
}

ExpressionToken ExpressionParser::consume(TokenType type, const QString& message) {
    if (check(type)) {
        return advance();
    }
    // 解析失败点：调用方通常只拿到 nullptr，这里给出「期望什么/实际读到什么」。
    // 附上 token 序列拼回的原文 —— 表达式本身没有位置信息，只有原文能定位到行。
    // 静默模式（赋值右值的临时解析）只返回 EOF，不打印（见 setQuiet）。
    if (!m_quiet) {
        QString text;
        for (const ExpressionToken& t : m_tokens) {
            if (!text.isEmpty()) text += QLatin1Char(' ');
            text += t.value();
        }
        const ExpressionToken at = peek();
        // 位置：表达式文本内的列（1 基）。绝对定位由调用方按行的 ScriptPosition 换算。
        if (at.column() >= 0) {
            qWarning() << QCoreApplication::translate("LoadWarnings", "[parse] 表达式语法错误:") << message
                       << QCoreApplication::translate("LoadWarnings", "第 %1 列").arg(at.column())
                       << QCoreApplication::translate("LoadWarnings", "实际 token:") << at.value()
                       << QCoreApplication::translate("LoadWarnings", "表达式:") << text.left(160);
        } else {
            qWarning() << QCoreApplication::translate("LoadWarnings", "[parse] 表达式语法错误:") << message
                       << QCoreApplication::translate("LoadWarnings", "实际 token:") << at.value()
                       << QCoreApplication::translate("LoadWarnings", "表达式:") << text.left(160);
        }
    }
    return ExpressionToken(TokenType::END_OF_FILE, "", -1, -1);
}

ExpressionToken ExpressionParser::peek() {
    if (isAtEnd()) {
        return ExpressionToken(TokenType::END_OF_FILE, "", -1, -1);
    }
    return m_tokens[m_current];
}

bool ExpressionParser::isAtEnd() {
    return m_current >= m_tokens.size();
}

ExpressionToken ExpressionParser::advance() {
    if (!isAtEnd()) {
        ++m_current;
        return m_tokens[m_current - 1];
    }
    return ExpressionToken(TokenType::END_OF_FILE, "", -1, -1);
}
