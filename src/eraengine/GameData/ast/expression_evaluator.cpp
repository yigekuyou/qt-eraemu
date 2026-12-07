#include "user_function.h"
#include "print_template.h"
#include "game_paths.h"
#include "file_system_io.h"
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
#include "expression_evaluator.h"
#include "GameView/image_operation_queue.h"
#include "script_time.h"
#include "array_operations.h"
#include "system_variables.h"
#include "constant_table.h"
#include "expression_ast.h"
#include "text_path.h"
#include "operator_table.h"
#include "string_compare.h"
#include "variable_storage.h"
#include "variable_table.h"
#include "variable_config.h"
#include "../../GameView/graphics_store.h"
#include "../../GameView/console_types.h"
#include "../../GameView/resource_image_provider.h"
#include "game_base_data.h"
#include <QDir>
#include <QFileInfo>
#include <QSaveFile>
#include <QThread>
#include <QFile>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QDateTime>
#include <QDebug>
#include <QtNumeric>
#include <QRegularExpression>
#include <QRandomGenerator>
#include <QSet>
#include <QTime>
#include <QVector>
#include <cmath>
#include <bit>
#include <array>
#include <cstring>
#include <stdexcept>
#include <algorithm>
#include <cstdio>
#include <utility>
#include <QCoreApplication>

namespace {
// 运行期类型探测（仅当 AST 类型未知时使用）
inline bool isRuntimeString(const QVariant& v) noexcept {
    const int id = v.typeId();
    return id == QMetaType::QString || id == QMetaType::QChar || isFlatStringValue(v);
}

// ---------------------------------------------------------------------------
// TOSTR 的第 2 参数：.NET 数字格式串（C# `i.ToString(format)`）
//
// Erb 里的 TOSTR 直接转发给 .NET，所以语义必须对齐。这里实现 ERB 实际会用到的
// 子集：
//   标准说明符  D/d 十进制补零、X/x 十六进制、N/n 千分位、F/f 定点、G/g、
//               P/p 百分比、E/e 科学计数
//   自定义      #（可选位）0（必需位）. ,（分组 / 末尾逗号 = 除 1000）
//               % / ‰（放大的字面量）\ 转义 "…"/'…' 字面量 ; 分正/负/零段
// 例：`TOSTR(1234, "0000000000")` -> "0000001234"
//     `TOSTR(1234567, "#,###")`   -> "1,234,567"
// ---------------------------------------------------------------------------

// 千分位分组
QString groupThousands(const QString& digits) {
    QString g;
    for (int i = digits.size(); i > 0; i -= 3) {
        const int from = qMax(0, i - 3);
        g.prepend(digits.mid(from, i - from));
        if (from > 0) g.prepend(QLatin1Char(','));
    }
    return g;
}

QString fixedNumber(qint64 value, int decimals, bool grouping) {
    const bool neg = value < 0;
    const quint64 absV = neg ? (quint64(0) - quint64(value)) : quint64(value);
    QString digits = QString::number(absV);
    if (grouping) digits = groupThousands(digits);
    if (decimals > 0) digits += QLatin1Char('.') + QString(decimals, QLatin1Char('0'));
    if (neg) digits.prepend(QLatin1Char('-'));
    return digits;
}

// 单字母标准格式说明符？
bool stdSpecifier(const QString& format, QChar& spec, int& precision) {
    if (format.isEmpty()) return false;
    const QChar c = format.at(0).toUpper();
    if (!QStringLiteral("DXNFGPE").contains(c)) return false;
    if (format.size() == 1) { spec = c; precision = -1; return true; }
    bool ok = false;
    const int p = format.mid(1).toInt(&ok);
    if (!ok || p < 0 || p > 99) return false;
    spec = c; precision = p;
    return true;
}

QString formatStandard(qint64 value, QChar spec, int precision) {
    const bool neg = value < 0;
    switch (spec.unicode()) {
    case 'D': {
        QString d = QString::number(neg ? (quint64(0) - quint64(value)) : quint64(value));
        const int n = precision < 0 ? 1 : precision;
        while (d.size() < n) d.prepend(QLatin1Char('0'));
        return neg ? (QLatin1Char('-') + d) : d;
    }
    case 'X': {
        // .NET 的 X 按二进制补码输出（与 quint64 转换一致）
        QString h = QString::number(static_cast<quint64>(value), 16).toUpper();
        if (precision > 0) while (h.size() < precision) h.prepend(QLatin1Char('0'));
        return h;
    }
    case 'N': return fixedNumber(value, precision < 0 ? 2 : precision, true);
    case 'F': return fixedNumber(value, precision < 0 ? 2 : precision, false);
    case 'P': {
        const int n = precision < 0 ? 2 : precision;
        return fixedNumber(value * 100, n, true) + QLatin1String(" %");
    }
    case 'E': {
        const int n = precision < 0 ? 6 : precision;
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%.*E", n, static_cast<double>(value));
        return QString::fromLatin1(buf);
    }
    default:  // G
        return QString::number(value);
    }
}

// 按未转义的 ';' 切成 1~3 段（对齐 .NET 自定义格式的正/负/零段）
QStringList splitFormatSections(const QString& format) {
    QStringList out;
    QString cur;
    QChar quote;
    for (int i = 0; i < format.size(); ++i) {
        const QChar c = format.at(i);
        if (!quote.isNull()) {
            cur += c;
            if (c == quote) quote = QChar();
            continue;
        }
        if (c == QLatin1Char('\\')) {
            cur += c;
            if (i + 1 < format.size()) cur += format.at(++i);
            continue;
        }
        if (c == QLatin1Char('"') || c == QStringLiteral("'")) { quote = c; cur += c; continue; }
        if (c == QLatin1Char(';')) { out.append(cur); cur.clear(); continue; }
        cur += c;
    }
    out.append(cur);
    return out;
}

inline bool isDigitPlaceholder(QChar c) {
    return c == QLatin1Char('#') || c == QLatin1Char('0');
}

// 展开段里的字面量：\x 转义；"…"/'…' 去掉引号保留内容
QString expandLiterals(const QString& text) {
    QString out;
    for (int i = 0; i < text.size(); ++i) {
        const QChar c = text.at(i);
        if (c == QLatin1Char('\\')) {
            if (i + 1 < text.size()) out += text.at(++i);
            continue;
        }
        if (c == QLatin1Char('"') || c == QStringLiteral("'")) {
            const QChar q = c;
            for (++i; i < text.size() && text.at(i) != q; ++i) out += text.at(i);
            continue;
        }
        out += c;
    }
    return out;
}

QString formatCustom(qint64 value, const QString& format) {
    const QStringList sections = splitFormatSections(format);
    QString section;
    bool negative = value < 0;
    if (sections.size() <= 1) {
        section = sections.value(0);
    } else if (sections.size() == 2) {
        // 两段 = 非负;负（负段用绝对值格式化，符号由该段自己写）
        section = negative ? sections.at(1) : sections.at(0);
        negative = false;
    } else {
        if (value == 0) { section = sections.at(2); negative = false; }
        else { section = negative ? sections.at(1) : sections.at(0); negative = false; }
    }

    // 占位符区间之外是前后缀字面量
    int firstPh = -1, lastPh = -1;
    for (int i = 0; i < section.size(); ++i) {
        if (isDigitPlaceholder(section.at(i))) {
            if (firstPh < 0) firstPh = i;
            lastPh = i;
        }
    }
    if (firstPh < 0) return expandLiterals(section);       // 纯字面量

    const QString prefix = expandLiterals(section.left(firstPh));
    const QString suffix = expandLiterals(section.mid(lastPh + 1));
    const QString core = section.mid(firstPh, lastPh - firstPh + 1);

    const int dot = core.indexOf(QLatin1Char('.'));
    QString intPart = dot < 0 ? core : core.left(dot);
    QString decPart = dot < 0 ? QString() : core.mid(dot + 1);

    // 末尾逗号 = 每 1000 缩放一次；其余逗号 = 千分位分组
    int scaling = 0;
    while (intPart.endsWith(QLatin1Char(','))) { intPart.chop(1); ++scaling; }
    const bool grouping = intPart.contains(QLatin1Char(','));

    quint64 absV = negative ? (quint64(0) - quint64(value)) : quint64(value);
    for (int i = 0; i < scaling; ++i) absV /= 1000;
    for (const QChar c : intPart) {                        // % / ‰ 放大
        if (c == QLatin1Char('%')) absV *= 100;
        else if (c == QChar(0x2030)) absV *= 1000;
    }
    for (const QChar c : decPart) {                        // 小数段的 % / ‰ 同样放大
        if (c == QLatin1Char('%')) absV *= 100;
        else if (c == QChar(0x2030)) absV *= 1000;
    }

    int minInt = 0;
    for (const QChar c : intPart) if (c == QLatin1Char('0')) ++minInt;
    int decimals = 0;
    for (const QChar c : decPart) if (isDigitPlaceholder(c)) ++decimals;

    QString digits = QString::number(absV);
    const bool allOptional = (minInt == 0);
    if (absV == 0 && allOptional) digits.clear();          // 全可选位 + 0 -> 整部留空
    if (!digits.isEmpty() && grouping) digits = groupThousands(digits);
    if (digits.size() < minInt) digits.prepend(QString(minInt - digits.size(), QLatin1Char('0')));
    if (decimals > 0) {
        if (digits.isEmpty() && !allOptional) digits = QStringLiteral("0");
        digits += QLatin1Char('.') + QString(decimals, QLatin1Char('0'));
    }
    if (negative) digits.prepend(QLatin1Char('-'));
    return prefix + digits + suffix;
}

QString formatDotNetNumber(qint64 value, const QString& format) {
    if (format.isEmpty()) return QString::number(value);
    QChar spec;
    int precision = -1;
    if (stdSpecifier(format, spec, precision)) return formatStandard(value, spec, precision);
    return formatCustom(value, format);
}
} // namespace

ExpressionEvaluator::ExpressionEvaluator(QObject *parent)
    : QObject(parent)
{
}

void ExpressionEvaluator::setBaseDirectory(const QString& dir)
{
    m_baseDirectory = dir;
    if (!m_hotkeyVmWarningEmitted && !dir.isEmpty()
        && !resolveFilePath(GamePaths::join(dir, QStringLiteral("HOTKEY.ERB"))).isEmpty()) {
        m_hotkeyVmWarningEmitted = true;
        qWarning() << "HOTKEY.ERB: independent hotkey interpreter is not implemented;"
                      " HOTKEY_STATE storage remains available";
    }
}

QVariant ExpressionEvaluator::evaluate(const ExpressionNode& node, VariableStorage* storage,
                                       GameBaseData* data, eravar::ScopeId scope) {
    return storage ? evaluate(*execution::ExpressionLowering{}.lower(node), storage, data, scope) : QVariant{};
}

bool ExpressionEvaluator::evaluateInt(const ExpressionNode& node, VariableStorage* storage,
                                     qint64& out, eravar::ScopeId scope) {
    return evaluateInt(*execution::ExpressionLowering{}.lower(node), storage, out, scope);
}

bool ExpressionEvaluator::evaluateFloat(const ExpressionNode& node, VariableStorage* storage,
                                       double& out, eravar::ScopeId scope) {
    return evaluateFloat(*execution::ExpressionLowering{}.lower(node), storage, out, scope);
}

bool ExpressionEvaluator::evaluateStr(const ExpressionNode& node, VariableStorage* storage,
                                     QString& out, eravar::ScopeId scope) {
    return evaluateStr(*execution::ExpressionLowering{}.lower(node), storage, out, scope);
}

QString ExpressionEvaluator::evaluateText(const ExpressionNode& node, VariableStorage* storage,
                                          GameBaseData* data, eravar::ScopeId scope) {
    return stringText(evaluate(node, storage, data, scope));
}

FlatStringValue ExpressionEvaluator::evaluateFlat(const ExpressionNode& node, VariableStorage* storage,
                                                  GameBaseData* data, eravar::ScopeId scope) {
    return flatString(evaluate(node, storage, data, scope));
}

QList<int> ExpressionEvaluator::resolveIndices(const VariableNode& node, VariableStorage* storage,
                                                GameBaseData* data, eravar::ScopeId scope) {
    const auto ir = execution::ExpressionLowering{}.lower(node);
    return resolveIndices(static_cast<const execution::Variable&>(*ir), storage, data, scope);
}

bool ExpressionEvaluator::assignNodeValue(const ExpressionNode& target, VariableStorage* storage,
                                           GameBaseData* data, const QVariant& value, eravar::ScopeId scope) {
    return assignNodeValue(*execution::ExpressionLowering{}.lower(target), storage, data, value, scope);
}

QVariant ExpressionEvaluator::evaluate(const execution::Expr &node, VariableStorage *storage,
                                       GameBaseData *gameBaseData, eravar::ScopeId scope)
{
    if (!storage) {
        return QVariant();
    }

    try {
        const QString error = validateExpression(node);
        if (!error.isEmpty()) throw std::runtime_error(error.toStdString());
    } catch (const std::exception& error) {
        emit evaluationError(node.toString(), QString::fromUtf8(error.what()));
        return QVariant();
    }
    return evaluateValidated(node, storage, gameBaseData, scope);
}

QVariant ExpressionEvaluator::evaluateValidated(const execution::Expr& node, VariableStorage* storage,
                                                GameBaseData* gameBaseData, eravar::ScopeId scope)
{
    if (!storage) return {};
    try {
        return evaluateNode(node, storage, gameBaseData, scope);
    } catch (const std::exception& error) {
        emit evaluationError(node.toString(), QString::fromUtf8(error.what()));
        return {};
    }
}

bool ExpressionEvaluator::evaluateInt(const execution::Expr &node, VariableStorage *storage,
                                      qint64 &result, eravar::ScopeId scope)
{
    if (!storage) {
        return false;
    }

    QVariant value = evaluate(node, storage, nullptr, scope);
    
    if (value.isValid() && value.canConvert<qint64>()) {
        result = value.value<qint64>();
        return true;
    }
    
    return false;
}

bool ExpressionEvaluator::evaluateFloat(const execution::Expr &node, VariableStorage *storage, double &result,
                                         eravar::ScopeId scope)
{
    if (!storage) return false;
    const QVariant value = evaluate(node, storage, nullptr, scope);
    if (value.isValid() && value.typeId() == QMetaType::Double) { result = value.toDouble(); return true; }
    if (value.isValid() && value.canConvert<qint64>()) { result = value.toDouble(); return true; }
    return false;
}

bool ExpressionEvaluator::evaluateStr(const execution::Expr &node, VariableStorage *storage,
                                      QString &result, eravar::ScopeId scope)
{
    if (!storage) {
        return false;
    }

    QVariant value = evaluate(node, storage, nullptr, scope);
    
    if (value.isValid() && isStringValue(value)) {
        result = stringText(value);
        return true;
    }
    
    return false;
}

QString ExpressionEvaluator::evaluateText(const execution::Expr& node, VariableStorage* storage, GameBaseData* data, eravar::ScopeId scope) {
    return stringText(evaluate(node, storage, data, scope));
}
FlatStringValue ExpressionEvaluator::evaluateFlat(const execution::Expr& node, VariableStorage* storage, GameBaseData* data, eravar::ScopeId scope) {
    return flatString(evaluate(node, storage, data, scope));
}

QVariant ExpressionEvaluator::evaluateNode(const execution::Expr &node, VariableStorage *storage,
                                           GameBaseData *gameBaseData, eravar::ScopeId scope)
{
    if (!node.markupTemplate) return evaluateUnstructuredNode(node, storage, gameBaseData, scope);
    class OccurrenceContext {
    public:
        OccurrenceContext(const execution::Markup& source, const std::function<QVariant(const execution::Expr&)>& eval) {
            for (const auto& part : source.rawParts) {
                if (!part.expression) { text += part.text; continue; }
                if (part.occurrenceId != values.size()) throw std::runtime_error("Invalid template occurrence");
                const QVariant value = eval(*part.expression);
                if (!value.isValid()) throw std::runtime_error("Invalid template value");
                values.append(value);
                text += stringText(value);
            }
        }
        QVariant value(int occurrence) const {
            if (occurrence < 0 || occurrence >= values.size()) throw std::runtime_error("Missing template occurrence");
            return values.at(occurrence);
        }
        QString text;
    private:
        QList<QVariant> values;
    } context(*node.markupTemplate, [&](const execution::Expr& expression) {
        return evaluateNode(expression, storage, gameBaseData, scope);
    });
    auto markup = PrintTemplateCompiler::evaluateOccurrences(*node.markupTemplate,
        [&](const execution::Expr&, int occurrence) { return context.value(occurrence); });
    FlatStringValue result(context.text, std::move(markup));
    return toVariant(result);
}

QVariant ExpressionEvaluator::evaluateUnstructuredNode(const execution::Expr &node, VariableStorage *storage,
                                                       GameBaseData *gameBaseData, eravar::ScopeId scope)
{
    // tag 分派：switch 生成跳转表，分支可预测；避免 dynamic_cast(RTTI) 热路径开销。
    switch (node.kind()) {
    case NodeKind::Literal:
        return evaluateLiteral(static_cast<const execution::Literal&>(node));
    case NodeKind::Variable:
        return evaluateVariable(static_cast<const execution::Variable&>(node), storage, gameBaseData, scope);
    case NodeKind::BinaryOp:
        return evaluateBinaryOp(static_cast<const execution::Binary&>(node), storage, gameBaseData, scope);
    case NodeKind::UnaryOp:
        return evaluateUnaryOp(static_cast<const execution::Unary&>(node), storage, gameBaseData, scope);
    case NodeKind::Function:
        return evaluateFunction(static_cast<const execution::Call&>(node), storage, gameBaseData, scope);
    case NodeKind::StrForm:
        return evaluateStrForm(static_cast<const execution::Form&>(node), storage, gameBaseData, scope);
    case NodeKind::If: {
        const auto& ifNode = static_cast<const execution::Select&>(node);
        if (ifNode.condition()->valueType() != OperandType::Int
            || ifNode.thenExpr()->valueType() != ifNode.elseExpr()->valueType())
            throw std::runtime_error("Invalid ternary operand types");
        const QVariant cond = evaluateNode(*ifNode.condition(), storage, gameBaseData, scope);
        if (!cond.isValid()) throw std::runtime_error("Invalid ternary condition");
        if (cond.toLongLong() != 0) [[likely]] {
            return evaluateNode(*ifNode.thenExpr(), storage, gameBaseData, scope);
        }
        if (ifNode.elseExpr()) [[likely]] {
            return evaluateNode(*ifNode.elseExpr(), storage, gameBaseData, scope);
        }
        return QVariant::fromValue<qint64>(0);
    }
    }
    std::unreachable();
}

QVariant ExpressionEvaluator::tryFoldLiteralOperator(const ExpressionNode& node)
{
    const auto literal = [](const ExpressionNode* expr) -> const LiteralNode* {
        return expr && !expr->markupTemplate && expr->kind() == NodeKind::Literal
            ? static_cast<const LiteralNode*>(expr) : nullptr;
    };
    if (node.markupTemplate) return {};
    if (node.kind() == NodeKind::UnaryOp) {
        const auto& unary = static_cast<const UnaryOpNode&>(node);
        const auto op = unary.op().type();
        const auto* value = literal(unary.operand().data());
        if (!value || !unary.typesValid() || op == TokenType::INCREMENT || op == TokenType::DECREMENT
            || (op == TokenType::MINUS && value->isInteger()
                && value->intValue() == std::numeric_limits<qint64>::min())) return {};
    } else if (node.kind() == NodeKind::BinaryOp) {
        const auto& binary = static_cast<const BinaryOpNode&>(node);
        const auto* left = literal(binary.left().data());
        const auto* right = literal(binary.right().data());
        if (!left || !right || !binary.typesValid() || node.isString()) return {};
        const auto op = binary.op().type();
        if ((op == TokenType::DIVIDE || op == TokenType::MODULO) && right->isNumericZero()) return {};
        if (left->isInteger() && right->isInteger()) {
            const auto l = left->intValue(), r = right->intValue();
            qint64 result;
            if ((op == TokenType::PLUS && qAddOverflow(l, r, &result))
                || (op == TokenType::MINUS && qSubOverflow(l, r, &result))
                || (op == TokenType::MULTIPLY && qMulOverflow(l, r, &result))
                || (op == TokenType::DIVIDE && l == std::numeric_limits<qint64>::min() && r == -1)) return {};
        }
    } else {
        return {};
    }
    return evaluateUnstructuredNode(*execution::ExpressionLowering{}.lower(node), nullptr, nullptr, eravar::kGlobalScope);
}

QVariant ExpressionEvaluator::evaluateLiteral(const execution::Literal &node)
{
    // 强类型字面量：整数返回 qint64，字符串返回 QString
    if (node.valueType() == OperandType::Str) return QVariant(node.strValue());
    if (node.valueType() == OperandType::Float) return QVariant(node.floatValue());
    return QVariant::fromValue<qint64>(node.intValue());
}

// StrForm：文本片段 + 内嵌表达式片段（内嵌表达式按类型转字符串）

// ---------------------------------------------------------------------------
// 二元求值的两个快/慢路径（供 evaluateBinaryOp 调用）
// ---------------------------------------------------------------------------
std::optional<qint64> ExpressionEvaluator::shortCircuitInt(TokenType op, qint64 left) {
    const bool truth = left != 0;
    if ((!truth && op == TokenType::AND) || (truth && op == TokenType::LOGICAL_NOR)) return 0;
    if ((truth && op == TokenType::OR) || (!truth && op == TokenType::LOGICAL_NAND)) return 1;
    return std::nullopt;
}

QVariant ExpressionEvaluator::evaluateIntBinary(TokenType op, qint64 l, qint64 r)
{
    using QT = QVariant;
    const auto overflow = [l, r](char operation, bool negative) {
        qWarning().noquote() << QStringLiteral("整数溢出: %1 %2 %3").arg(l).arg(QChar::fromLatin1(operation)).arg(r);
        return QT::fromValue<qint64>(negative ? std::numeric_limits<qint64>::min()
                                             : std::numeric_limits<qint64>::max());
    };
    qint64 result;
    switch (op) {
    case TokenType::PLUS:          return qAddOverflow(l, r, &result) ? overflow('+', l < 0) : QT::fromValue(result);
    case TokenType::MINUS:         return qSubOverflow(l, r, &result) ? overflow('-', l < 0) : QT::fromValue(result);
    case TokenType::MULTIPLY:      return qMulOverflow(l, r, &result) ? overflow('*', (l < 0) != (r < 0)) : QT::fromValue(result);
    case TokenType::DIVIDE:
    case TokenType::MODULO:
        if (r == 0) throw std::runtime_error("Division or remainder by zero");
        if (l == std::numeric_limits<qint64>::min() && r == -1) {
            if (op == TokenType::MODULO) return QT::fromValue<qint64>(0);
            throw std::runtime_error("Integer division overflow");
        }
        return QT::fromValue<qint64>(op == TokenType::DIVIDE ? l / r : l % r);
    case TokenType::LESS_THAN:     return QT::fromValue<qint64>(l <  r ? 1 : 0);
    case TokenType::LESS_EQUAL:    return QT::fromValue<qint64>(l <= r ? 1 : 0);
    case TokenType::GREATER_THAN:  return QT::fromValue<qint64>(l >  r ? 1 : 0);
    case TokenType::GREATER_EQUAL: return QT::fromValue<qint64>(l >= r ? 1 : 0);
    case TokenType::EQUALS:        return QT::fromValue<qint64>(l == r ? 1 : 0);
    case TokenType::NOT_EQUALS:    return QT::fromValue<qint64>(l != r ? 1 : 0);
    case TokenType::AND:           return QT::fromValue<qint64>((l != 0 && r != 0) ? 1 : 0);
    case TokenType::OR:            return QT::fromValue<qint64>((l != 0 || r != 0) ? 1 : 0);
    case TokenType::LOGICAL_XOR:   return QT::fromValue<qint64>((l != 0) != (r != 0) ? 1 : 0);
    case TokenType::LOGICAL_NAND:  return QT::fromValue<qint64>(!((l != 0) && (r != 0)) ? 1 : 0);
    case TokenType::LOGICAL_NOR:   return QT::fromValue<qint64>(!((l != 0) || (r != 0)) ? 1 : 0);
    case TokenType::BIT_AND:       return QT::fromValue<qint64>(l & r);
    case TokenType::BIT_OR:        return QT::fromValue<qint64>(l | r);
    case TokenType::BIT_XOR:       return QT::fromValue<qint64>(l ^ r);
    case TokenType::SHIFT_LEFT:    return QT::fromValue<qint64>(std::bit_cast<qint64>(quint64(l) << (quint64(r) & 63)));
    case TokenType::SHIFT_RIGHT:   return QT::fromValue<qint64>(l >> (quint64(r) & 63));
    default: break;
    }
    return QVariant();
}

QVariant ExpressionEvaluator::evaluateStrBinary(TokenType op, const QVariant& left, const QVariant& right)
{
    if (op == TokenType::PLUS) return concatenateStrings(left, right);
    if (op == TokenType::MULTIPLY) {
        // C# MultStrInt：str * n 与 n * str 均为字符串重复（双向）
        const QVariant& strSide  = isRuntimeString(left) ? left : right;
        const QVariant& intSide  = isRuntimeString(left) ? right : left;
        const qint64 count = intSide.toLongLong();
        if (count < 0 || count >= 10000) {
            emit evaluationError(QStringLiteral("Int"),
                                 QStringLiteral("尝试用负值或 10000 以上的值(%1)乘字符串").arg(count));
            return QVariant();
        }
        return QVariant(stringText(strSide).repeated(static_cast<int>(count)));
    }
    QString leftScratch, rightScratch;
    const auto result = erastring::test(op, stringTextView(left, leftScratch),
                                       stringTextView(right, rightScratch));
    if (result) return QVariant::fromValue<qint64>(*result);
    return QVariant();
}

namespace {
QString padFormText(QString value, OperandType type, qint64 width, bool leftAlign) {
    width = std::bit_cast<qint32>(quint32(width));
    if (width < 0 && isNumeric(type))
        throw std::runtime_error("Negative numeric FORM width");
    if (width > 1000000) throw std::runtime_error("FORM width exceeds allocation limit");
    const auto units = isNumeric(type) ? value.size() : ConsoleText::columns(value);
    const QString padding(int(qMax<qint64>(0, width - units)), QLatin1Char(' '));
    return leftAlign ? value + padding : padding + value;
}
} // namespace

std::optional<QString> ExpressionEvaluator::tryFoldFormPart(const StrFormPart& part) {
    if (!part.expression || part.expression->markupTemplate || part.expression->kind() != NodeKind::Literal
        || part.expression->constantIndex.isInvalid()) return {};
    const auto& value = static_cast<const LiteralNode&>(*part.expression);
    const auto type = value.valueType();
    if (isKnown(part.expectedType) && type != part.expectedType) return {};
    qint64 width = 0;
    if (part.width) {
        if (part.width->markupTemplate || part.width->kind() != NodeKind::Literal || !part.width->isInteger()
            || part.width->constantIndex.isInvalid()) return {};
        width = static_cast<const LiteralNode&>(*part.width).intValue();
        // Keep potentially invalid or large padding on the execution path.
        if (width < 0 || width > 4096) return {};
    }
    QString text = value.isString() ? value.strValue()
        : value.isInteger() ? QString::number(value.intValue()) : QVariant(value.floatValue()).toString();
    if (part.width) return padFormText(std::move(text), type, width, part.leftAlign);
    return text;
}

QVariant ExpressionEvaluator::evaluateStrForm(const execution::Form &node, VariableStorage *storage,
                                              GameBaseData *gameBaseData, eravar::ScopeId scope)
{
    QString out;
    for (const execution::FormFragment &part : node.parts()) {
        if (part.type == StrFormPartType::Text) {
            out += part.text;
            continue;
        }
        if (!part.expression) continue;
        if (isKnown(part.expectedType) && part.expression->valueType() != part.expectedType)
            throw std::runtime_error("FORM interpolation type mismatch");
        // 显式转换：类型取自节点定型结果（valueType()），不看任何「期望类型」。
        //   Int -> 十进制文本；其余（Str / 带标记的 FlatStringValue）走 stringText，
        //   它负责把 FlatStringValue 的纯文本取出来（保持“插值结果不再解析标记”）。
        const OperandType valueType = part.expression->valueType();
        const QVariant v = evaluateNode(*part.expression, storage, gameBaseData, scope);
        if (!v.isValid()) throw std::runtime_error("Invalid FORM value");
        QString value = (valueType == OperandType::Int)
                ? QString::number(v.toLongLong())
                : stringText(v);
        if (part.width) {
            const auto widthValue = evaluateNode(*part.width, storage, gameBaseData, scope);
            if (!widthValue.isValid()) throw std::runtime_error("Invalid FORM width");
            value = padFormText(std::move(value), valueType, widthValue.toLongLong(), part.leftAlign);
        }
        out += value;
    }
    return QVariant(out);
}

// 变量下标的求值：整数直接使用；字符串（如 CSV 常量名 / @"..." 格式化串）
// 经 ConstantTable 映射为整数下标（对齐 C# VariableStrArgTerm.GetIntValue）。
qint64 ExpressionEvaluator::resolveIndex(const execution::Variable& node, int index,
                                         VariableStorage* storage, GameBaseData* gameBaseData,
                                         eravar::ScopeId scope)
{
    if (index < 0 || index >= node.indices().size()) return 0;
    const execution::Expr& idx = *node.indices().at(index);
    if (idx.kind() == NodeKind::Literal && idx.isInteger() && !idx.markupTemplate)
        return static_cast<const execution::Literal&>(idx).intValue();
    QVariant value = evaluateNode(idx, storage, gameBaseData, scope);
    if (!value.isValid()) throw std::runtime_error("Invalid variable index");
    // 字符串下标判定：解析期已定型（强类型）或运行期确实是字符串
    const bool isStr = (idx.valueType() == OperandType::Str)
                       || isStringValue(value);
    if (isStr) {
        const QString name = stringText(value);
        if (m_constantTable) {
            const int mapped = m_constantTable->indexForVariable(node.name(), name, index, node.indices().size());
            if (mapped >= 0) return mapped;
        }
        throw std::runtime_error("Unknown variable index keyword");
    }
    return value.toLongLong();
}

// 变量声明维度（1/2/3）：由 EraParseTable 的 VariableTable 注入；
// 未注入或未知 -> 1（此时多余下标按 C# Int1DVariableToken 只取第一个）
int ExpressionEvaluator::variableDimension(const QString& name) const
{
    if (m_variableDimProvider) {
        const int d = m_variableDimProvider(name);
        if (d >= 1 && d <= 3) return d;
    }
    return 1;
}

// 解析全部下标（数组变量的 2D/3D 访问）
QList<int> ExpressionEvaluator::resolveIndices(const execution::Variable& node, VariableStorage* storage,
                                              GameBaseData* gameBaseData, eravar::ScopeId scope)
{
    if (node.fixedIndices) return *node.fixedIndices;
    QList<int> out;
    const auto& indices = node.indices();
    out.reserve(indices.size());
    for (int i = 0; i < indices.size(); ++i) {
        const qint64 index = resolveIndex(node, i, storage, gameBaseData, scope);
        if ((node.isString() || node.valueType() == OperandType::Float) && !std::in_range<int>(index))
            throw std::runtime_error("Array index out of range");
        out.append(static_cast<int>(index));
    }
    return out;
}

void ExpressionEvaluator::setVariableStorage(VariableStorage* storage)
{
    m_storage = storage;
    if (storage) {
        storage->setIntDimProvider([this](const QString& name) {
            return variableDimension(name);
        });
    }
}

ExpressionEvaluator::~ExpressionEvaluator()
{
    if (m_storage) m_storage->setIntDimProvider(nullptr);
}

// 节点级整数读：唯一分派。
// 键自足的 kind（usesKey）直接按 accessKey 读 —— 作用域已经是键的一部分，
// 不再与「当前帧」对账（旧守卫 1 已删除）。scope 只喂给按名解析的原语。
qint64 ExpressionEvaluator::readIntNode(const execution::Variable& node, const QList<int>& indices,
                                        eravar::ScopeId scope) const
{
    if (!m_storage) return 0;
    return m_storage->readInt(m_storage->resolveCell(node, indices, scope, OperandType::Int));
}

void ExpressionEvaluator::writeIntNode(const execution::Variable& node, const QList<int>& indices,
                                       qint64 value, eravar::ScopeId scope)
{
    if (!m_storage) return;
    m_storage->writeInt(m_storage->resolveCell(node, indices, scope, OperandType::Int), value);
}

// ===========================================================================
// Dynamic 解析链（表驱动）
//
// 旧 evaluateVariable 尾部的 if 链（~300 行，顺序即语义）现在被逐块剪成下面的
// 独立方法 —— 函数体与旧代码逐字相同，只改了签名、return 的包装与缩进。
// resolverTable() 是那张有序表：一行 = 旧链的一块，**顺序就是语义**。
//   kind 掩码：该行对哪些 kind 生效。kAllNames 的行按**运行期名字**判定
//              （别名/参数/槽名/终局），供未走静态分派的变量使用。
// 真正的 Dynamic 节点：所有行的掩码都含它 -> 全表按序跑 = 旧链原样（兜底）。
// ===========================================================================
namespace {
using AK = execution::Variable::AccessKind;
// 所有 kind（含 Dynamic）：按运行期名字判定的通用块
constexpr quint16 kAllNames = 0xFFFF;
// 名字级伪变量块（RAND/GAMEBASE_/LINECOUNT/…）：Pseudo 静态定型；Param 的名字
// 也可能恰是伪变量名（`@F(RAND)`），保守包含；Dynamic 是兜底。
constexpr quint16 kPseudo = execution::Variable::bit(AK::Pseudo) | execution::Variable::bit(AK::Param)
                            | execution::Variable::bit(AK::Dynamic);
} // namespace

// 旧 820-822：链的公共前缀。
ExpressionEvaluator::DynamicContext
ExpressionEvaluator::makeDynamicContext(const execution::Variable& node, VariableStorage* storage,
                                        GameBaseData* gameBaseData, execution::Variable::AccessKind kind,
                                        bool withAlias, eravar::ScopeId scope) const
{
    DynamicContext ctx;
    ctx.kind = kind;
    ctx.node = &node;
    ctx.storage = storage;
    ctx.gameBaseData = gameBaseData;
    ctx.scope = scope;
    ctx.varName = node.name();
    ctx.count = node.indices().size();
    ctx.aliased = withAlias && storage->resolvedStorageName(ctx.varName, scope) != ctx.varName;
    return ctx;
}

bool ExpressionEvaluator::readStorageVariable(DynamicContext& ctx, QVariant& out)
{
    if (ctx.node->fixedOffset && ctx.kind != AK::Dynamic) {
        if (ctx.node->valueType() == OperandType::Float) {
            if (const auto value = ctx.storage->tryReadFixedFloat(*ctx.node, ctx.scope)) {
                out = QVariant(*value);
                return true;
            }
        } else if (ctx.count == 0 && ctx.node->isInteger()) {
            if (const auto value = ctx.storage->tryReadFixedInt(*ctx.node, ctx.scope)) {
                out = QVariant::fromValue(*value);
                return true;
            }
        } else if (ctx.node->isString()) {
            // 与 int/float 同一条快路径：绑定已经给出容器与偏移，1 维/多维扁平
            // 串都只有一次容器取指针 + 一次下标。未命中（无绑定 / 容器太小 /
            // 绑定失效）时回退下面的完整解析。
            if (auto value = ctx.storage->tryReadFixedString(*ctx.node, ctx.scope)) {
                out = toVariant(*value);
                return true;
            }
        }
    }
    const auto ids = resolveIndices(*ctx.node, ctx.storage, ctx.gameBaseData, ctx.scope);
    out = ctx.storage->readValue(ctx.storage->resolveCell(
        *ctx.node, ids, ctx.scope, asNumeric(ctx.node->valueType())));
    return true;
}

bool ExpressionEvaluator::readKeyedLocalArgStr(DynamicContext& ctx, QVariant& out)
{
    if (ctx.count > 1) return readStorageVariable(ctx, out);
    const qint64 coordinate = resolveIndex(*ctx.node, 0, ctx.storage, ctx.gameBaseData, ctx.scope);
    if (!std::in_range<int>(coordinate)) throw std::runtime_error("String array index out of range");
    const int index = static_cast<int>(coordinate);
    // The index can call a script, so inspect the frame only after evaluating it.
    FlatStringValue value;
    if (ctx.storage->tryReadFrameString(ctx.kind, index, ctx.scope, value)) {
        out = toVariant(value);
    } else {
        const QList<int> indices = ctx.count == 0 ? QList<int>() : QList<int>{index};
        out = toVariant(ctx.storage->readString(
            ctx.storage->resolveCell(*ctx.node, indices, ctx.scope, OperandType::Str)));
    }
    return true;
}

// ---- 旧 if 链逐块（顺序 = 表顺序）----
bool ExpressionEvaluator::readStringParameterAlias(DynamicContext& ctx, QVariant& out)
{
    if (!ctx.aliased || ctx.node->valueType() != OperandType::Str) return false;
    return readStorageVariable(ctx, out);
}

// 只改 ctx（REF 形参的名字重映射），从不命中。
bool ExpressionEvaluator::applyReferenceAlias(DynamicContext& ctx, QVariant& out)
{
    (void)out;
    if (ctx.aliased && ctx.storage->hasReference(ctx.node->name())) {
        // Special variable resolvers inspect the REF target's name. The final
        // slot lookup still starts from the original AST to resolve REF once.
        ctx.varName = ctx.storage->resolvedStorageName(ctx.varName, ctx.scope);
    }
    return false;
}

// 只改 ctx（chara / 维数 / 下标数上限），从不命中；维数不符时 throw 旧文案。
bool ExpressionEvaluator::bindDimension(DynamicContext& ctx, QVariant& out)
{
    (void)out;
    const execution::Variable& node = *ctx.node;
    VariableStorage* storage = ctx.storage;
    ctx.chara = node.characterData
        || (node.dimension < 0 && storage->isCharaDataVariable(ctx.varName));
    // REF 形参绑定**整数组**（`#DIM REF NEEDS, 0, 0`）时 varName 已被换成目标存储键
    //（调用方的数组），而「维数」要按**形参自己的声明**查 —— 否则 2 维数组会按
    // 1 维读（存储键不是变量表里的名字，variableDimension 只得 1）。
    // FL3.8 的 CALL GET_WEAPON_MATERIAL_NEEDS(…, WPN_MATERIAL_NEEDS)（2 维 REF）
    // 正是这种写法：绑定正确、读数恒 0。
    // perf：装载期 walkApply 写进 node.dimension 的就是同一个
    // VariableTable::find(名字, 行的 ownerFunction) 的维数 —— 名字没被 REF 重映射
    // 时两次运行期查表（lineAt + find + nk）的结果恒等于 node.dimension，直接用；
    // 重映射过的仍按旧路算 qMax。
    ctx.declaredDimension =
        (ctx.varName == node.name() && node.dimension >= 0)
            ? node.dimension
            : qMax(variableDimension(ctx.varName), variableDimension(node.name()));
    ctx.dimension = ctx.chara
        ? storage->charaDataDimension(storage->resolvedStorageName(ctx.varName, ctx.scope))
        : ctx.declaredDimension;
    ctx.full = ctx.dimension + (ctx.chara ? 1 : 0);
    if (!ctx.aliased && (ctx.count > ctx.full || (ctx.dimension >= 2 && ctx.count != ctx.full)))
        throw std::runtime_error("Missing variable parameters or invalid index dimension");
    return false;
}

execution::Variable::AccessKind ExpressionEvaluator::readIdentityKind(DynamicContext& ctx) const
{
    // First queried after alias remapping and dimension binding. No script or
    // index evaluation occurs between the two probes that share this identity.
    if (!ctx.readIdentity)
        ctx.readIdentity = ctx.storage->resolveReadIdentity(ctx.varName, ctx.scope).kind;
    return *ctx.readIdentity;
}

bool ExpressionEvaluator::readParameter(DynamicContext& ctx, QVariant& out)
{
    if (readIdentityKind(ctx) != execution::Variable::AccessKind::Param) return false;
    // This is the actual parameter read, including an unbound REF's typed
    // default. Preserve its empty-index semantics and do not evaluate indices.
    out = ctx.storage->readValue(
        ctx.storage->resolveCell(ctx.varName, {}, ctx.scope, OperandType::Unknown));
    return true;
}

bool ExpressionEvaluator::readCharaData(DynamicContext& ctx, QVariant& out)
{
    if (!ctx.chara) return false;
    return readStorageVariable(ctx, out);
}

bool ExpressionEvaluator::readGameBase(DynamicContext& ctx, QVariant& out)
{
    GameBaseData* gameBaseData = ctx.gameBaseData;
    // Check if this is a GameBase variable
    if (ctx.varName.startsWith("GAMEBASE_") && gameBaseData) {
        QString key = ctx.varName.mid(9);  // Remove "GAMEBASE_" prefix
        const QString value = gameBaseData->get(key);
        // GAMEBASE_VERSION 是整数型伪变量（system_variables.h 定型为 Int，
        // C# 侧为 IntConstantToken(gamebase.ScriptVersion)）。CSV 里可以写
        // 非数字（eraTW 是 "proto"）：按 C# ScriptVersion 的口径取整数，
        // 不可解析即 0。原始字符串由 GAMEBASE_VERSIONNAME 提供。
        if (key == QLatin1String("VERSION")) {
            bool ok = false;
            const qint64 number = value.trimmed().toLongLong(&ok);
            out = QVariant::fromValue<qint64>(ok ? number : 0);
            return true;
        }
        if (!value.isEmpty()) {
            out = QVariant(value);
            return true;
        }
    }
    return false;
}

bool ExpressionEvaluator::readSlotNames(DynamicContext& ctx, QVariant& out)
{
    // Token identity, including private shadowing, belongs to the container.
    const auto access = readIdentityKind(ctx);
    const bool local = access == AK::LocalSlot || access == AK::ArgSlot
        || access == AK::LocalStr || access == AK::ArgStr;
    if (!local && ctx.varName != QLatin1String("RESULTS")) return false;
    return readStorageVariable(ctx, out);
}

bool ExpressionEvaluator::readLineCount(DynamicContext& ctx, QVariant& out)
{
    // ---- LINECOUNT：控制台当前行数（C# console.LineCount）----
    if (m_lineCountProvider && ctx.varName.compare(QLatin1String("LINECOUNT"), Qt::CaseInsensitive) == 0) {
        out = QVariant::fromValue<qint64>(m_lineCountProvider());
        return true;
    }
    return false;
}

bool ExpressionEvaluator::readRandom(DynamicContext& ctx, QVariant& out)
{
    const execution::Variable& node = *ctx.node;
    VariableStorage* storage = ctx.storage;
    GameBaseData* gameBaseData = ctx.gameBaseData;
    // ---- RAND：伪随机变量（C# RandToken）----
    //   `RAND:n` -> [0, n) 的随机数；n<=0 视为 0（C# 会报错，这里容错）
    if (ctx.varName.compare(QLatin1String("RAND"), Qt::CaseInsensitive) == 0) {
        qint64 n = 0;
        if (node.isArray() && !node.indices().isEmpty()) {
            n = resolveIndex(node, 0, storage, gameBaseData, ctx.scope);
        }
        if (n <= 0) {
            out = QVariant::fromValue<qint64>(0);
            return true;
        }
        out = QVariant::fromValue<qint64>(m_rand.nextInt(n));
        return true;
    }
    return false;
}

bool ExpressionEvaluator::readIntLimits(DynamicContext& ctx, QVariant& out)
{
    // ---- 系统伪变量（C# VariableToken.PseudoVariableToken 族）----
    if (ctx.varName.compare(QLatin1String("__INT_MAX__"), Qt::CaseInsensitive) == 0) {
        out = QVariant::fromValue<qint64>(std::numeric_limits<qint64>::max());
        return true;
    }
    if (ctx.varName.compare(QLatin1String("__INT_MIN__"), Qt::CaseInsensitive) == 0) {
        out = QVariant::fromValue<qint64>(std::numeric_limits<qint64>::min());
        return true;
    }
    if (ctx.varName.compare(QLatin1String("EMUERA_VERSION"), Qt::CaseInsensitive) == 0) {
        // C# EMUERA_VERSIONToken -> MainWindow.InternalEmueraVer（非空字符串）
        out = QVariant(QStringLiteral("1.824"));
        return true;
    }
    return false;
}

void ExpressionEvaluator::dumpRandData(VariableStorage* storage)
{
    if (!storage) return;
    const QList<qint64> state = m_rand.state();
    for (int i = 0; i < state.size(); ++i)
        storage->setGlobalInt1D(QStringLiteral("RANDDATA"), i, state.at(i), eravar::kGlobalScope);
}

void ExpressionEvaluator::initRandData(VariableStorage* storage)
{
    if (!storage) return;
    QList<qint64> state;
    state.reserve(Mt19937::StateLength);
    for (int i = 0; i < Mt19937::StateLength; ++i)
        state.append(storage->getGlobalInt1D(QStringLiteral("RANDDATA"), i, eravar::kGlobalScope));
    m_rand.setState(state);
}

bool ExpressionEvaluator::readRandData(DynamicContext& ctx, QVariant& out)
{
    if (ctx.varName.compare(QLatin1String("RANDDATA"), Qt::CaseInsensitive) != 0)
        return false;
    const execution::Variable& node = *ctx.node;
    const int index = node.isArray() && !node.indices().isEmpty()
        ? static_cast<int>(resolveIndex(node, 0, ctx.storage, ctx.gameBaseData, ctx.scope)) : 0;
    out = QVariant::fromValue<qint64>(ctx.storage && index >= 0 && index < Mt19937::StateLength
        ? ctx.storage->getGlobalInt1D(QStringLiteral("RANDDATA"), index, eravar::kGlobalScope) : 0);
    return true;
}

void ExpressionEvaluator::setTableConstProviders(const VariableTable& variables)
{
    // 每个 provider 开头先过 VariableTable::mayHaveConst()：一次 `#DIM CONST`
    // 都没有的语料里，readConst 在**每次变量读**上都要探一遍常量（实测一次
    // bench_script_flow 标量侧 6 400 000 次、数组侧 8 000 048 次），而这些探查
    // 无论名字是什么都拿不到值。判据放在这里而不是放进 constantValue 内部，
    // 是因为早退要抢在 eravar::nameOf(scope) 之前——nameOf 命中路径也要取
    // NamePool 的 mutex，14 400 048 次取锁本身就是开销。
    m_constProvider = [&variables](const QString& name, eravar::ScopeId scope, QVariant& out) {
        if (!variables.mayHaveConst()) return false;
        out = variables.constantValue(name, eravar::nameOf(scope));
        return out.isValid();
    };
    m_constArraySizeProvider = [&variables](const QString& name, eravar::ScopeId scope) {
        if (!variables.mayHaveConst()) return 0;
        return variables.resolveNamedArraySize(name, eravar::nameOf(scope));
    };
    m_constArrayChecker = [&variables](const QString& name, eravar::ScopeId scope) {
        if (!variables.mayHaveConst()) return false;
        return variables.resolveNamedArraySize(name, eravar::nameOf(scope)) > 0;
    };
    m_constArrayProvider = [&variables](const QString& name, int index, eravar::ScopeId scope, QVariant& out) {
        if (!variables.mayHaveConst()) return false;
        const QString& owner = eravar::nameOf(scope);
        return variables.resolveNamedElement(name, index, variables.typeOf(name, owner), out, owner);
    };
    m_tableConstProviders = true;
}

bool ExpressionEvaluator::readConst(DynamicContext& ctx, QVariant& out)
{
    const execution::Variable& node = *ctx.node;
    VariableStorage* storage = ctx.storage;
    GameBaseData* gameBaseData = ctx.gameBaseData;
    // CONST identity is resolved from the active scope at evaluation time. The
    // VariableTable applies private-over-global lookup and writable shadowing for
    // direct reads, FORM interpolation, and dynamic-name expressions alike.
    const eravar::ScopeId constScope = ctx.scope;
    // ---- #DIM CONST 常量（求值期查表；对齐 C# 常数）----
    //   标量常数：`#DIM CONST X = 5` -> X
    //   常数数组：`#DIM CONST X, 3 = 1, 2, 3` -> X:i（必须按下标取，不能一律返回首元素）
    if (node.isArray() && !node.indices().isEmpty() && m_constArrayProvider
        && (!m_constArrayChecker || m_constArrayChecker(ctx.varName, constScope))) {
        // 注意：只有确认是常数数组才求值下标 —— 否则下标表达式里的
        // 副作用（如 `BAG:(I++)`）会被算两遍
        const qint64 index = resolveIndex(node, 0, storage, gameBaseData, ctx.scope);
        if (node.isString() && !std::in_range<int>(index))
            throw std::runtime_error("String array index out of range");
        QVariant cv;
        if (m_constArrayProvider(ctx.varName, static_cast<int>(index), constScope, cv) && cv.isValid()) {
            out = cv;
            return true;
        }
    }
    if (!node.isArray() && m_constProvider) {
        QVariant cv;
        if (m_constProvider(ctx.varName, constScope, cv) && cv.isValid()) {
            out = cv;
            return true;
        }
    }
    return false;
}

bool ExpressionEvaluator::readStringVariable(DynamicContext& ctx, QVariant& out)
{
    if (ctx.node->valueType() != OperandType::Str) return false;
    if (ctx.varName == QLatin1String("MONEYLABEL") && !ctx.aliased) {
        out = QVariant(moneyLabel());
        return true;
    }
    // DRAWLINESTR = 「DRAWLINE 用字符铺满一行」（C# Console.getDefStBar()：stBar）。
    // 此前它在系统变量表里登记了类型（system_variables.h），但求值期没有任何分支，
    // 一路落到 readStorageVariable 拿到空串 —— eraTW 的 @MAXWIDTH 于是恒为 0，
    // PRINTFORML %LOCALS%%"-"*(MAXWIDTH()-LOCAL)% 变成乘负值 → CodeEE。
    if (ctx.varName == QLatin1String("DRAWLINESTR") && !ctx.aliased) {
        out = QVariant(m_drawLineStrProvider ? m_drawLineStrProvider() : QString());
        return true;
    }
    return readStorageVariable(ctx, out);
}

bool ExpressionEvaluator::readLastLoad(DynamicContext& ctx, QVariant& out)
{
    if (ctx.varName != QLatin1String("LASTLOAD_NO")
        && ctx.varName != QLatin1String("LASTLOAD_VERSION")) return false;
    out = QVariant::fromValue<qint64>(ctx.storage->readInt(
        ctx.storage->resolveCell(*ctx.node, {}, ctx.scope, OperandType::Int)));
    return true;
}

// 表：一行一块，**顺序 = 旧链顺序 = 语义**（禁止重排、禁止合并相邻块）。
const QList<ExpressionEvaluator::Resolver>& ExpressionEvaluator::resolverTable()
{
    static const QList<Resolver> table = {
        // 旧 823-836：字符串形参别名（aliased && Str）
        { kAllNames, &ExpressionEvaluator::readStringParameterAlias },
        // 旧 837-841：REF 形参名字重映射（只改 ctx）
        { kAllNames, &ExpressionEvaluator::applyReferenceAlias },
        // 旧 842-860：chara / 维数绑定 + 维数不符 throw（只改 ctx）
        { kAllNames, &ExpressionEvaluator::bindDimension },
        // 旧 861：int 形参值绑定（写：原样写参数槽）
        { kAllNames, &ExpressionEvaluator::readParameter },
        // 旧 866-879：角色数据变量（写：角色字符串拒绝自增）
        { execution::Variable::bit(AK::Chara) | execution::Variable::bit(AK::Param) | execution::Variable::bit(AK::Dynamic),
          &ExpressionEvaluator::readCharaData },
        // 旧 882-888：GAMEBASE_
        { kPseudo, &ExpressionEvaluator::readGameBase },
        // 旧 891-941：ARG/LOCAL/ARGS/LOCALS/RESULTS + 形参别名槽（写：串槽拒绝自增）
        { kAllNames, &ExpressionEvaluator::readSlotNames },
        // 旧 944-946：LINECOUNT
        { kPseudo, &ExpressionEvaluator::readLineCount },
        // 旧 950-957：RAND
        { kPseudo, &ExpressionEvaluator::readRandom },
        // 旧 960-969：__INT_MAX__ / __INT_MIN__ / EMUERA_VERSION
        { kPseudo, &ExpressionEvaluator::readIntLimits },
        // 旧 972-980：RANDDATA
        { kPseudo, &ExpressionEvaluator::readRandData },
        // 旧 1004-1035：字符串变量（RESULTS / LASTLOAD_TEXT / SAVEDATA_TEXT / 其余）
        { kAllNames, &ExpressionEvaluator::readStringVariable },
        // 旧 1037-1038：LASTLOAD_NO / LASTLOAD_VERSION
        { kPseudo, &ExpressionEvaluator::readLastLoad },
        // 终局：带类型的普通变量或 REF 目标。
        { kAllNames, &ExpressionEvaluator::readStorageVariable },
    };
    return table;
}

QVariant ExpressionEvaluator::evaluateVariable(const execution::Variable &node, VariableStorage *storage,
                                               GameBaseData *gameBaseData, eravar::ScopeId scope)
{
    if (!storage) {
        return QVariant();
    }

    // ---- 装载期「变量分词」的描述符 + 守卫 2 ----
    // 收尾定型时（walkApply -> computeVariableAccess）已把名字的**类别**解析成
    // kind（+ 可静态证明时的存储键）。类别判不出的才留 Dynamic，落回下面这张
    // 按旧链顺序排列的 resolver 表（全表按序跑 = 旧语义）。
    // 下标仍逐次求值 —— 可能有副作用（BAG:(I++)）。
    // 作用域是**参数**：本节点的键在装载期就按所属函数算好（key 自足），
    // 调用方传进来的 scope 只用于 Dynamic 的按名解析 —— 不再有「live 作用域
    // 与 key.scope 对账」的守卫 1。
    const eravar::VariableKey& nodeKey = node.accessKey;
    execution::Variable::AccessKind access = node.accessKind;
    // 守卫 2（镜像旧路的维数检查）：旧路只对**非重映射名**（裸键 = 全局声明/
    // 未声明/槽位名）在「下标个数 != 声明维数」时 throw「Missing variable
    // parameters or invalid index dimension」；私有名经 resolvedStorageName
    // 重映射（aliased）恒跳过该检查、按 1 维宽松读。快路径据此分键处理：
    // 复合键（私有名）保持宽松分派；裸键维数不符 -> 整体回退完整解析（旧路
    // 行为，含其 throw）。装载期校验已把这类行标 Error 不执行，这里兜住的是
    // 逃过行校验的直接求值（调试求值 / 装载期常量折叠重入）。
    if (execution::Variable::usesKey(access) && !nodeKey.isPrivate()) {
        const int n = node.indices().size();
        const bool mismatch =
            (access == execution::Variable::AccessKind::GlobalInt2
             || access == execution::Variable::AccessKind::GlobalStr2) ? n != 2
          : (access == execution::Variable::AccessKind::GlobalInt3
             || access == execution::Variable::AccessKind::GlobalStr3) ? n != 3
          : n > 1;   // 1 维 kind（Int1/Str1/LOCAL/ARG 槽位）只允 0/1 个下标
        if (mismatch) access = execution::Variable::AccessKind::Dynamic;
    }

    // 已定型变量直接分派。其余访问保留完整的别名解析顺序。
    const bool keyed = execution::Variable::usesKey(access);
    const bool boundSystem = access == AK::System && node.dimension == 1 && node.fixedIndices
        && node.fixedIndices->size() <= 1 && storage->bindingIsLive(node, scope);
    DynamicContext ctx = makeDynamicContext(node, storage, gameBaseData, access,
                                            /*withAlias=*/!keyed && !boundSystem, scope);
    QVariant out;
    // Declaration lookup is authoritative even when this AST was parsed before
    // declarations were finalized (notably FORM interpolation children). Try the
    // shared scoped CONST resolver before storage dispatch; non-CONST names simply
    // fall through and retain their classified fast path.
    if (readConst(ctx, out)) return out;
    if (keyed || boundSystem) {
        if (!node.binding && (access == AK::LocalStr || access == AK::ArgStr)) readKeyedLocalArgStr(ctx, out);
        else readStorageVariable(ctx, out);
        return out;
    }
    for (const Resolver& r : resolverTable()) {
        if (!(r.kinds & execution::Variable::bit(access))) continue;
        if (r.read && (this->*r.read)(ctx, out)) return out;
    }
    // 不可达：表尾是无条件终局。
    return QVariant();
}

namespace {
const execution::Binary* stringConcat(const execution::Expr& expression) {
    if (expression.kind() != NodeKind::BinaryOp || !expression.isString() || expression.markupTemplate)
        return nullptr;
    const auto& binary = static_cast<const execution::Binary&>(expression);
    return binary.op().type() == TokenType::PLUS && binary.left()->isString() && binary.right()->isString()
        ? &binary : nullptr;
}
}

QVariant ExpressionEvaluator::evaluateBinaryOp(const execution::Binary &node, VariableStorage *storage,
                                               GameBaseData *gameBaseData, eravar::ScopeId scope)
{
    if (stringConcat(node) && (stringConcat(*node.left()) || stringConcat(*node.right()))) {
        // Append leaf values in evaluation order. The leftmost leaf supplies
        // the inherited markup metadata, just as repeated binary '+' does.
        std::optional<FlatStringValue> out;
        const auto append = [&](auto&& self, const execution::Expr& expression) -> bool {
            if (const auto* concat = stringConcat(expression))
                return self(self, *concat->left()) && self(self, *concat->right());
            const auto value = evaluateNode(expression, storage, gameBaseData, scope);
            if (!value.isValid()) return false;
            if (!out) out = flatString(value);
            else if (isFlatStringValue(value)) {
                const auto& part = *static_cast<const FlatStringValue*>(value.constData());
                out->text += part.text;
                out->markup.parts.append(part.markup.parts);
            } else {
                PrintTemplatePart part;
                part.text = stringText(value);
                out->text += part.text;
                out->markup.parts.append(std::move(part));
            }
            return true;
        };
        if (!append(append, node)) return {};
        out->markup.verified = false;
        return toVariant(*out);
    }
    const TokenType op = node.op().type();
    const bool rightFirst = op == TokenType::DIVIDE || op == TokenType::MODULO;
    const OperandType leftType = node.left()->valueType();
    const OperandType rightType = node.right()->valueType();
    QVariant right;
    if (rightFirst) {
        right = evaluateNode(*node.right(), storage, gameBaseData, scope);
        if (!right.isValid()) return QVariant();
        const bool floatDivisor = leftType == OperandType::Float || rightType == OperandType::Float
            || right.typeId() == QMetaType::Double;
        if (floatDivisor ? right.toDouble() == 0.0 : right.toLongLong() == 0)
            throw std::runtime_error("Division or remainder by zero");
    }
    QVariant left = evaluateNode(*node.left(), storage, gameBaseData, scope);
    if (!left.isValid()) return QVariant();
    // Match OperatorMethod.cs: logical operators short-circuit before evaluating
    // the RHS, including its function calls and increment/decrement side effects.
    if (leftType == OperandType::Int && (op == TokenType::AND || op == TokenType::OR
        || op == TokenType::LOGICAL_NAND || op == TokenType::LOGICAL_NOR)) {
        if (const auto result = shortCircuitInt(op, left.toLongLong()))
            return QVariant::fromValue(*result);
    }
    if (!rightFirst) right = evaluateNode(*node.right(), storage, gameBaseData, scope);
    if (!right.isValid()) [[unlikely]] return {};

    // 强类型 AST：优先使用解析期已确定的类型；未知时才做运行期探测。
    OperandType lt = leftType;
    OperandType rt = rightType;
    const auto runtimeType = [](const QVariant& value) {
        if (isRuntimeString(value)) return OperandType::Str;
        return value.typeId() == QMetaType::Double ? OperandType::Float : OperandType::Int;
    };
    if (!isKnown(lt)) [[unlikely]] lt = runtimeType(left);
    if (!isKnown(rt)) [[unlikely]] rt = runtimeType(right);

    if ((lt == OperandType::Float || rt == OperandType::Float) && lt != OperandType::Str && rt != OperandType::Str) {
        const double l = left.toDouble(), r = right.toDouble();
        switch (op) {
        case TokenType::PLUS: return QVariant(l + r);
        case TokenType::MINUS: return QVariant(l - r);
        case TokenType::MULTIPLY: return QVariant(l * r);
        case TokenType::DIVIDE: if (r == 0.0) throw std::runtime_error("Division by zero"); return QVariant(l / r);
        case TokenType::MODULO: if (r == 0.0) throw std::runtime_error("Remainder by zero"); return QVariant(std::fmod(l, r));
        case TokenType::LESS_THAN: return QVariant::fromValue<qint64>(l < r);
        case TokenType::LESS_EQUAL: return QVariant::fromValue<qint64>(l <= r);
        case TokenType::GREATER_THAN: return QVariant::fromValue<qint64>(l > r);
        case TokenType::GREATER_EQUAL: return QVariant::fromValue<qint64>(l >= r);
        case TokenType::EQUALS: return QVariant::fromValue<qint64>(l == r);
        case TokenType::NOT_EQUALS: return QVariant::fromValue<qint64>(l != r);
        default: break;
        }
    }
    // 分支预测：整数运算（绝对主流）走快路径
    if (lt == OperandType::Int && rt == OperandType::Int) [[likely]] {
        return evaluateIntBinary(op, left.toLongLong(), right.toLongLong());
    }

    if (!inferBinaryType(op, lt, rt)) [[unlikely]] {
        emit evaluationError(QString::fromLatin1(operandTypeName(lt)),
                             QStringLiteral("operator %1 不支持 %2,%3")
                                 .arg(node.op().value(),
                                      QString::fromLatin1(operandTypeName(lt)),
                                      QString::fromLatin1(operandTypeName(rt))));
        return QVariant();
    }
    return evaluateStrBinary(op, left, right);
}

QVariant ExpressionEvaluator::evaluateUnaryOp(const execution::Unary &node, VariableStorage *storage,
                                              GameBaseData *gameBaseData, eravar::ScopeId scope)
{
    if (node.operand()->valueType() == OperandType::Float) {
        const QVariant operand = evaluateNode(*node.operand(), storage, gameBaseData, scope);
        if (!operand.isValid()) return {};
        const double value = operand.toDouble();
        if (node.op().type() == TokenType::PLUS) return QVariant(value);
        if (node.op().type() == TokenType::MINUS) return QVariant(-value);
        throw std::runtime_error("Unsupported floating-point unary operator");
    }
    if (node.operand()->valueType() != OperandType::Int) throw std::runtime_error("Unary operand must be integer");
    QSharedPointer<execution::Variable> fixedTarget;
    const bool increment = node.op().type() == TokenType::INCREMENT || node.op().type() == TokenType::DECREMENT;
    if (increment && node.operand()->kind() == NodeKind::Variable) {
        const auto& original = static_cast<const execution::Variable&>(*node.operand());
        fixedTarget = QSharedPointer<execution::Variable>::create(original);
        fixedTarget->setIndices({});
        for (int i = 0; i < original.indices().size(); ++i)
            fixedTarget->addIndex(QSharedPointer<execution::Literal>::create(
                resolveIndex(original, i, storage, gameBaseData, scope)));
    }
    QVariant operand = evaluateNode(fixedTarget ? *fixedTarget : *node.operand(),
                                    storage, gameBaseData, scope);
    if (!operand.isValid()) {
        return QVariant();
    }
    const qint64 v = operand.toLongLong();
    switch (node.op().type()) {
    case TokenType::NOT:       return QVariant::fromValue<qint64>(v == 0 ? 1 : 0);
    case TokenType::MINUS:
        if (v == std::numeric_limits<qint64>::min()) {
            qWarning().noquote() << QStringLiteral("整数溢出: -(%1)").arg(v);
            return QVariant::fromValue<qint64>(std::numeric_limits<qint64>::max());
        }
        return QVariant::fromValue<qint64>(-v);
    case TokenType::PLUS:      return QVariant::fromValue<qint64>(v);
    case TokenType::BIT_NOT:   return QVariant::fromValue<qint64>(~v);
    case TokenType::INCREMENT:
    case TokenType::DECREMENT: {
        const qint64 delta = (node.op().type() == TokenType::INCREMENT) ? 1 : -1;
        const QSharedPointer<execution::Expr> target = node.operand();
        // C# OperatorMethod：++x -> PlusValue(1)（返回新值）；x++ -> PlusValue(1)-1（返回旧值）
        // 两者**都会写回变量**（CanRestructure = false）。
        if (target && target->kind() == NodeKind::Variable) {
            const execution::Variable& var = fixedTarget ? *fixedTarget : static_cast<const execution::Variable&>(*target);
            QVariant constant;
            if ((m_constProvider && m_constProvider(var.name(), scope, constant))
                || (m_constArrayChecker && m_constArrayChecker(var.name(), scope)))
                throw std::runtime_error("Cannot increment a constant");
            const qint64 updated = std::bit_cast<qint64>(quint64(v)+quint64(delta));
            if (!assignNodeValue(var, storage, gameBaseData, QVariant::fromValue(updated), scope))
                throw std::runtime_error("Invalid increment target");
            return QVariant::fromValue<qint64>(node.isPostfix() ? v : updated);
        }
        throw std::runtime_error("Increment requires an integer variable");
    }
    default: break;
    }
    return QVariant();
}

// ===========================================================================
// 内置函数（内部命令）求值
//
//   C# 对应 `GameData/Function/Creator.Method.cs` 的各个 FunctionMethod.Get*/()
//   实现（语义逐条对齐；错误条件放宽为返回 0/默认值，不抛异常）。
// ===========================================================================
namespace {

// C# StrChangeStyleMethod.GetStrValue (Creator.Method.cs:4576–4578).
// U+FF61..U+FF9F in order, including punctuation and spacing voice marks.
const QString& wideKana() {
    static const QString table = QStringLiteral(
        "。「」、・ヲァィゥェォャュョッーアイウエオカキクケコサシスセソ"
        "タチツテトナニヌネノハヒフヘホマミムメモヤユヨラリルレロワン゛゜");
    return table;
}

QString toHalfWidth(const QString& s) {
    QString out;
    out.reserve(s.size());
    const auto& kana = wideKana();
    for (QChar c : s) {
        const ushort u = c.unicode();
        if (u >= 0xFF01 && u <= 0xFF5E) out.append(QChar(u - 0xFEE0));
        else if (u == 0x3000) out.append(QLatin1Char(' '));
        else if (u == 0x3099 || u == 0x309A) out.append(QChar(u == 0x3099 ? 0xFF9E : 0xFF9F));
        else {
            const auto index = kana.indexOf(c);
            if (index >= 0) {
                out.append(QChar(static_cast<ushort>(0xFF61 + index)));
                continue;
            }
            // Decompose voiced katakana only: normalizing the whole input would
            // also change unrelated compatibility characters and hiragana.
            const QString parts = (u >= 0x30A0 && u <= 0x30FF)
                ? QString(c).normalized(QString::NormalizationForm_D) : QString(c);
            const auto base = kana.indexOf(parts.at(0));
            if (parts.size() == 2 && base >= 0
                && (parts.at(1).unicode() == 0x3099 || parts.at(1).unicode() == 0x309A)) {
                out.append(QChar(static_cast<ushort>(0xFF61 + base)));
                out.append(QChar(parts.at(1).unicode() == 0x3099 ? 0xFF9E : 0xFF9F));
            } else out.append(c);
        }
    }
    return out;
}

QString toFullWidth(const QString& s) {
    QString out;
    out.reserve(s.size());
    const auto& kana = wideKana();
    for (QChar c : s) {
        const ushort u = c.unicode();
        if (u >= 0x21 && u <= 0x7E) out.append(QChar(u + 0xFEE0));
        else if (u == 0x20) out.append(QChar(0x3000));
        else if (u >= 0xFF61 && u <= 0xFF9F) {
            if ((u == 0xFF9E || u == 0xFF9F) && !out.isEmpty()
                && out.back().unicode() >= 0x30A0 && out.back().unicode() <= 0x30FF) {
                const QString pair = QString(out.back()) + QChar(u == 0xFF9E ? 0x3099 : 0x309A);
                const QString composed = pair.normalized(QString::NormalizationForm_C);
                if (composed.size() == 1) {
                    out.chop(1);
                    out.append(composed);
                    continue;
                }
            }
            out.append(kana.at(u - 0xFF61));
        } else out.append(c);
    }
    return out;
}

} // namespace

qint64 ExpressionEvaluator::parseIntLikeEmuera(const QString &str) const {
    if (str.isEmpty()) return 0;
    // 含全角/多字节字符 → 0（C#：str.Length < GetStrlenLang(str)）
    if (langByteCount(str) > str.size()) return 0;
    const QChar c0 = str.at(0);
    if (!c0.isDigit() && c0 != QLatin1Char('+') && c0 != QLatin1Char('-')) return 0;
    if ((c0 == QLatin1Char('+') || c0 == QLatin1Char('-'))
        && (str.size() < 2 || !str.at(1).isDigit())) return 0;

    qint64 v = 0;
    if (parseIntegerLiteral(str, v)) return v;
    const int dot = str.indexOf(QLatin1Char('.'));
    if (dot > 0 && parseIntegerLiteral(str.left(dot), v)) return v;
    return 0;
}

bool ExpressionEvaluator::isNumericLikeEmuera(const QString &str) const {
    if (str.isEmpty()) return false;
    if (langByteCount(str) > str.size()) return false;
    const QChar c0 = str.at(0);
    if (!c0.isDigit() && c0 != QLatin1Char('+') && c0 != QLatin1Char('-')) return false;
    if ((c0 == QLatin1Char('+') || c0 == QLatin1Char('-'))
        && (str.size() < 2 || !str.at(1).isDigit())) return false;

    qint64 v = 0;
    if (parseIntegerLiteral(str, v)) return true;
    const int dot = str.indexOf(QLatin1Char('.'));
    if (dot <= 0) return false;
    if (!parseIntegerLiteral(str.left(dot), v)) return false;
    for (int i = dot + 1; i < str.size(); ++i) {
        if (!str.at(i).isDigit()) return false;
    }
    return true;
}

QString ExpressionEvaluator::displayConfig(const QString& key, const QString& fallback) const {
    QString value;
    return m_configProvider && m_configProvider(key, value) ? value : fallback;
}

QString ExpressionEvaluator::moneyLabel() const {
    return displayConfig(QStringLiteral("お金の単位"), m_moneyLabel);
}

bool ExpressionEvaluator::moneyFirst() const {
    qint64 value = 0;
    return m_integerConfigProvider && m_integerConfigProvider(QStringLiteral("単位の位置"), value)
        ? value != 0 : m_moneyFirst;
}

QString ExpressionEvaluator::timeupLabel() const {
    return displayConfig(QStringLiteral("時間切れ表示"), QStringLiteral("時間切れ"));
}

void ExpressionEvaluator::setMoneyLabel(const QString &label, bool moneyFirst) {
    m_moneyLabel = label;
    m_moneyFirst = moneyFirst;
}

void ExpressionEvaluator::setBarChars(QChar filled, QChar empty) {
    m_barFilled = filled;
    m_barEmpty = empty;
}

QString ExpressionEvaluator::createBar(qint64 value, qint64 maxValue, qint64 length) const {
    if (maxValue <= 0 || length <= 0 || length >= 100) {
        return QString();
    }
    qint64 count = value * length / maxValue;
    if (count < 0) count = 0;
    if (count > length) count = length;
    QString bar = QStringLiteral("[");
    const QString filled = displayConfig(QStringLiteral("BAR文字1"), QString(m_barFilled));
    const QString empty = displayConfig(QStringLiteral("BAR文字2"), QString(m_barEmpty));
    bar += QString(int(count), filled.size() == 1 ? filled.at(0) : m_barFilled);
    bar += QString(int(length - count), empty.size() == 1 ? empty.at(0) : m_barEmpty);
    bar += QLatin1Char(']');
    return bar;
}

// ---- 实参取值 ----
bool ExpressionEvaluator::hasArg(const execution::Call &node, int i) {
    return i >= 0 && i < node.arguments().size() && node.arguments().at(i);
}

qint64 ExpressionEvaluator::argInt(const execution::Call &node, int i, VariableStorage *storage,
                                   GameBaseData *g, eravar::ScopeId scope) {
    if (!hasArg(node, i)) return 0;
    return evaluateNode(*node.arguments().at(i), storage, g, scope).toLongLong();
}

QString ExpressionEvaluator::argStr(const execution::Call &node, int i, VariableStorage *storage,
                                    GameBaseData *g, eravar::ScopeId scope) {
    if (!hasArg(node, i)) return QString();
    // 字符串实参**只有一条**取值路径：求值。`@"…"` 在表达式里是 StrForm 节点，
    // 它的语义就是展开后的字符串（C# ExpressionParser 对 STRING/STRING_EXPRESSION
    // 形参一律 GetStrValue，StrForm 求值即展开）；取原文当返回值会让
    // `SPRITECREATE @"%名%"` 建出名叫 `%名%` 的精灵。原文副本已随旁路一起删掉。
    return stringText(evaluateNode(*node.arguments().at(i), storage, g, scope));
}

const execution::Variable* ExpressionEvaluator::argVar(const execution::Call &node, int i) const {
    if (!hasArg(node, i)) return nullptr;
    const execution::Expr* a = node.arguments().at(i).get();
    return a->kind() == NodeKind::Variable ? static_cast<const execution::Variable*>(a) : nullptr;
}

// ---- 数组读取 ----
namespace {
// 数组范围固定前维，只沿末维读取。使用与标量读写相同的槽解析，
// 让私有键、REF、LOCAL/ARG 和角色下标都由存储层统一处理。
template<typename Value, typename Read>
QList<Value> readArraySlice(const execution::Variable& var, VariableStorage* storage,
                           eravar::ScopeId scope, QList<int> indices,
                           OperandType type, Read read)
{
    if (indices.isEmpty()) indices.append(0);
    const auto slot = storage->resolveSlot(var, indices, scope, type);
    const int dimension = slot.shape.dimension();
    const int size = slot.shape.lengthOf(dimension - 1);
    const bool explicitChara = slot.access.kind == execution::Variable::AccessKind::Chara
        && indices.size() > dimension;
    // 角色号可显式给出，也可由存储层按 TARGET 补全；不要将元素维误作角色维。
    indices.resize(qMax(1, dimension + (explicitChara ? 1 : 0)));
    QList<Value> out;
    out.reserve(size);
    for (int i = 0; i < size; ++i) {
        indices.last() = i;
        out.append(read(storage->resolveCell(var, indices, scope, type)));
    }
    return out;
}
} // namespace

QList<qint64> ExpressionEvaluator::readIntArray(const execution::Variable &var, VariableStorage *storage,
                                                GameBaseData *gameBaseData, bool charaRange,
                                                eravar::ScopeId scope) const {
    QList<qint64> out;
    if (!storage) return out;
    const QString name = var.name();
    if (charaRange) {
        // 角色数组：SUMCARRAY(CFLAG:列) 的列号即变量第一个下标，沿角色维求和
        const int column = var.indices().isEmpty()
            ? 0
            : static_cast<int>(const_cast<ExpressionEvaluator*>(this)->resolveIndex(var, 0, storage, gameBaseData, scope));
        const int charaNum = const_cast<ExpressionEvaluator*>(this)->charaCount(storage);
        out.reserve(charaNum);
        const QString key = storage->resolvedStorageName(name, scope);
        for (int i = 0; i < charaNum; ++i) out.append(storage->getCharaInt(key, i, column));
        return out;
    }

    // `#DIM CONST X, N = …` 常数数组：元素在**常数表**里（不在存储），
    // 必须优先按常数表读 —— 否则整数组读成空，
    // `FINDELEMENT(FLPEDIA_MAIN_CATEGORY, "種族")` 恒 -1（FL3.8 的 @FLP_REGISTER
    // 因此把每个类别都判成「未定義のカテゴリ」）。checker 是纯判断（不求值下标），
    // 所以放在这里不会让下标副作用算两遍。
    if (m_constArrayChecker && m_constArrayChecker(name, scope) && m_constArrayProvider) {
        const int n = m_constArraySizeProvider ? m_constArraySizeProvider(name, scope) : 0;
        out.reserve(qMax(0, n));
        for (int i = 0; i < n; ++i) {
            QVariant cv;
            if (!m_constArrayProvider(name, i, scope, cv)) break;
            out.append(cv.toLongLong());
        }
        return out;
    }

    // 下标只求值一次（包括将被范围覆盖的末维下标），避免前缀副作用重复。
    const auto indices = const_cast<ExpressionEvaluator*>(this)->resolveIndices(
        var, storage, gameBaseData, scope);
    return readArraySlice<qint64>(var, storage, scope, indices, OperandType::Int,
        [storage](const auto& slot) { return storage->readInt(slot); });
}

// 字符串数组末维内容。对齐 readIntArray，但走字符串槽：
//   * CSV 常数名数组（ABLNAME/BASENAME/TALENTNAME/…）存在全局字符串槽
//   * 用户 #DIMS 全局串、SAVESTR/STR 等系统串
// (BASENAME, ABLNAME …) 以前被 readIntArray 当整数读 -> 全 0，
// 于是 `FINDELEMENT(BASENAME,"気力")` 恒为 0：eraTW 的 BASE_BAR 里
// 体力/気力 都用 BASE_ID=0 的同一个槽，两根条才会「一起变」。
QList<QString> ExpressionEvaluator::readStrArray(const execution::Variable &var, VariableStorage *storage,
                                                eravar::ScopeId scope) const {
    QList<QString> out;
    if (!storage) return out;
    const QString name = var.name();

    // `#DIMS CONST X = …` 常数数组：与 readIntArray 同理，元素在常数表里
    // （FL3.8 的 FLPEDIA_MAIN_CATEGORY 就是这种）。
    if (m_constArrayChecker && m_constArrayChecker(name, scope) && m_constArrayProvider) {
        const int n = m_constArraySizeProvider ? m_constArraySizeProvider(name, scope) : 0;
        out.reserve(qMax(0, n));
        for (int i = 0; i < n; ++i) {
            QVariant cv;
            if (!m_constArrayProvider(name, i, scope, cv)) break;
            out.append(cv.toString());
        }
        return out;
    }

    const auto indices = const_cast<ExpressionEvaluator*>(this)->resolveIndices(
        var, storage, nullptr, scope);
    return readArraySlice<QString>(var, storage, scope, indices, OperandType::Str,
        [storage](const auto& slot) { return storage->readString(slot).text; });
}

int ExpressionEvaluator::charaCount(VariableStorage *storage) const {
    if (m_charaNumProvider) return m_charaNumProvider();
    if (!storage) return 0;
    return static_cast<int>(storage->getSystemVariable(QStringLiteral("CHARANUM"), 0));
}

// ---- 语言相关字节长度（对齐 C# LangManager）----
namespace {
bool usesUtf8Widths(TextEncoding encoding) {
    return encoding == TextEncoding::Utf8 || encoding == TextEncoding::Auto;
}

int utf8UnitWidth(QChar c) {
    const ushort u = c.unicode();
    if (u < 0x80) return 1;
    // Keep Qt's handling of isolated surrogates (including at substring boundaries).
    if (c.isSurrogate()) return QString(c).toUtf8().size();
    return u < 0x800 ? 2 : 3;
}

// 4 个 UTF-16 码元是否全是 ASCII：一次 64 位读 + 每 16 位车道屏蔽高 9 位。
// 掩码按 16 位车道对齐，与字节序无关。
bool ascii4(const ushort* units) {
    quint64 word;
    std::memcpy(&word, units, sizeof word);
    return (word & 0xFF80FF80FF80FF80ull) == 0;
}
}

int ExpressionEvaluator::langByteCountOfChar(QChar c) const {
    if (c.unicode() < 0x80) return 1;   // ASCII 在所有目标编码下都是 1 字节
    if (usesUtf8Widths(m_langEncoding)) return utf8UnitWidth(c);
    // 缓存**按线程私有**：收尾第 3 步（finalizeValidation，逐脚本并行）会在任务里
    // 调 evaluate -> evaluateStrForm -> langByteCount，而并行任务共用**同一个**
    // ExpressionEvaluator。共享 static 容器上的并发写会破坏其内部结构：实测共享
    // QHash 在 qhash.h rehash() 的 Q_ASSERT(it.isUnused()) 处 abort（eraMegaten）。
    // thread_local 无锁，语义与原缓存完全一致（纯函数记忆化）。
    //
    // 结构是**直接映射**（一张 4096 槽的 {键, 宽度} 表，无链、无分配、无重哈希）：
    // 逐字符编码一次要 canEncode + 编码器 + QByteArray，这条路径的命中率则是
    // 语言里的字符集（几乎全部命中），所以把命中做成一次数组下标 + 一次比较。
    // 键 = (编码 << 16) | 码元：同一字符在 SHIFT-JIS / GBK / BIG5 下宽度不同，而
    // 本进程内可能同时存在不同编码的求值器，只按字符作键会跨编码互相污染。
    // 存 key + 1 是为了让「全零」表示空槽（key 的高位是编码，不可能取到 0xFFFFFFFF）。
    constexpr quint32 kSlots = 4096;
    thread_local std::array<quint32, kSlots> keys{};
    thread_local std::array<quint8, kSlots> widths{};
    const quint32 key = (static_cast<quint32>(m_langEncoding) << 16)
                        | static_cast<quint32>(c.unicode());
    const quint32 slot = (key * 2654435761u) >> (32 - 12);
    if (keys[slot] == key + 1) return widths[slot];

    bool ok = true;
    const QByteArray bytes = TextCodecUtil::encode(QString(c), m_langEncoding, &ok, /*report=*/false);
    const int width = (ok && !bytes.isEmpty()) ? bytes.size() : 1;
    keys[slot] = key + 1;
    widths[slot] = quint8(qMin(width, 255));
    return width;
}

int ExpressionEvaluator::langByteCount(QStringView s) const {
    const qsizetype size = s.size();
    if (size == 0) return 0;

    // 快路径 1：ASCII 前缀。任何目标编码下 ASCII 都是 1 字节，所以按 4 个码元
    // 一组（一次 64 位读）整段跳过。全 ASCII 串（ERB 里绝大多数）因此完全不做
    // 逐字分类，也不进编码器。
    const auto* units = reinterpret_cast<const ushort*>(s.data());
    qsizetype ascii = 0;
    while (ascii + 4 <= size && ascii4(units + ascii)) ascii += 4;
    while (ascii < size && units[ascii] < 0x80) ++ascii;
    if (ascii == size) return int(size);

    if (usesUtf8Widths(m_langEncoding)) {
        // 快路径 2：UTF-8 宽度只看码元本身（<0x80 1 字节 / <0x800 2 字节 / 其余
        // 3 字节），代理对按一个码点 4 字节；纯位运算，无查表。
        int total = int(ascii);
        for (qsizetype i = ascii; i < size; ++i) {
            const QChar c = s.at(i);
            if (c.isHighSurrogate() && i + 1 < size && s.at(i + 1).isLowSurrogate()) {
                total += 4;
                ++i;
            } else {
                total += utf8UnitWidth(c);
            }
        }
        return total;
    }

    // 传统双字节编码（SHIFT-JIS / GB18030 / BIG5 / EUC-KR）：逐码元查宽度。
    // 整串交给编码器（`Config.Encode.GetByteCount`）虽然只有一次调用，但实测比
    // 逐字命中宽度缓存慢 3 倍（3KB 日文 16.8µs vs 5.3µs）——编码器要建转换状态
    // 并逐字符走 ICU。宽度缓存才是这条路的热点，所以这里不用整串编码。
    int total = int(ascii);
    for (qsizetype i = ascii; i < size;) {
        // 代理对：一次处理两个 UTF-16 码元，避免孤立代理字符
        if (s.at(i).isHighSurrogate() && i + 1 < size && s.at(i + 1).isLowSurrogate()) {
            const QString pair = s.mid(i, 2).toString();
            bool ok = true;
            const QByteArray bytes = TextCodecUtil::encode(pair, m_langEncoding, &ok, /*report=*/false);
            total += (ok && !bytes.isEmpty()) ? bytes.size() : 1;
            i += 2;
        } else {
            total += langByteCountOfChar(s.at(i));
            ++i;
        }
    }
    return total;
}

// 对齐 C# LangManager.GetSubStringLang：start/length 都是「语言编码的字节位置」
QString ExpressionEvaluator::langSubstring(const QString &s, int startIndex, int length) const {
    if (s.isEmpty() || length == 0) return QString();

    // 只走**需要的**那一段：起始位置之前的字符用于把字节位置换成码元位置，
    // 之后只看 length 个字节。旧实现先对整串求一次总字节数（`startIndex >=
    // 总字节数` 的早退与 length 的钳位），1KB 串取前 16 字节也要扫完整串；
    // 钳位可以由「扫到串尾即停」自然得到，于是整串那趟扫描消失。
    qsizetype utf = 0;
    if (startIndex > 0) {
        int bytes = 0;
        while (utf < s.size()) {
            bytes += langByteCountOfChar(s.at(utf));
            ++utf;
            if (bytes >= startIndex) break;
        }
        if (utf >= s.size()) return QString();   // start 落在串尾之后
    }

    const qsizetype start = utf;
    if (length < 0) return s.mid(start);
    int bytes = 0;
    while (utf < s.size()) {
        bytes += langByteCountOfChar(s.at(utf++));
        if (bytes >= length) break;
    }
    return s.mid(start, utf - start);
}

// 对齐 C# LangManager.GetUFTIndex + string.IndexOf：返回「语言字节位置」
int ExpressionEvaluator::langIndexOf(const QString &target, const QString &word, int langStart) const {
    int utfStart;
    if (langStart <= 0) {
        utfStart = 0;
    } else {
        const int total = langByteCount(target);
        if (langStart >= total) return -1;
        utfStart = 0;
        int bytes = 0;
        while (utfStart < target.size()) {
            bytes += langByteCountOfChar(target.at(utfStart));
            ++utfStart;
            if (bytes >= langStart) break;
        }
    }
    if (utfStart < 0 || utfStart >= target.size()) return -1;
    const int index = target.indexOf(word, utfStart);
    if (index < 0) return -1;
    return langByteCount(QStringView(target).left(index));   // 换回语言字节位置
}

// ---------------------------------------------------------------------------
// 主入口：内置函数 / 用户函数分派
// ---------------------------------------------------------------------------
QVariant ExpressionEvaluator::evaluateFunction(const execution::Call &node, VariableStorage *storage,
                                               GameBaseData *gameBaseData, eravar::ScopeId scope)
{
    // 1) 内置函数（内部命令）
    if (node.isBuiltin()) {
        QVariant out;
        const auto evaluate = [&] { return evaluateBuiltin(node, storage, gameBaseData, out, scope); };
        if (node.imageEffect() == execution::ImageEffect::Ordered ? imageops::invoke(evaluate) : evaluate())
            return out;
    }

    // 2) 用户自定义函数：交给执行链回调（ScriptRunner::invokeUserFunction）
    if (m_userInvoker) {
        const QString funcName = node.name().toUpper();
        const auto* decl = m_userMethodLookup ? m_userMethodLookup(funcName) : nullptr;
        const qsizetype supplied = node.arguments().size();
        const qsizetype consumed = decl && node.isUserFunction() ? decl->consumedActualCount(supplied) : supplied;
        if (consumed < supplied) emit userCallSurplus(userCallSurplusMessage(*decl, supplied));
        QList<QVariant> args;
        QList<const execution::Expr*> argNodes;
        args.reserve(consumed);
        argNodes.reserve(consumed);
        for (int i = 0; i < consumed; ++i) {
            // 省略实参（`F(a, , c)`）记为无效 QVariant —— 对齐 C# 的省略 -> 缺省值
            // 语义（字符串形参得 ""、整数形参得 0）。此前求值成整数 0，绑定到
            // 字符串形参后变成 "0"（TEMPVAR 的 VARMAKE 把空 V_STR 写成 "0"）。
            const execution::Expr* argNode = node.arguments().at(i).get();
            argNodes.append(argNode);
            if (node.isArgOmitted(i)) {
                args.append(QVariant());
                continue;
            }
            // REF binds the variable identity in ScriptRunner, not an array element.
            const auto* variable = dynamic_cast<const execution::Variable*>(argNode);
            if (node.isReferenceArgument(i) && variable) {
                args.append(QVariant::fromValue<qint64>(0));
                continue;
            }
            args.append(evaluateNode(*argNode, storage, gameBaseData, scope));
        }
        QVariant out;
        if (imageops::invoke([&] { return m_userInvoker(funcName, args, argNodes, out); })) {
            return out;
        }
    }
    return QVariant(0);
}

bool ExpressionEvaluator::evaluateBuiltin(const execution::Call &node, VariableStorage *storage,
                                          GameBaseData *gameBaseData, QVariant &out,
                                          eravar::ScopeId scope)
{
    const BuiltinOp op = node.builtinOp();
    const auto I = [&](int i) { return argInt(node, i, storage, gameBaseData, scope); };
    const auto S = [&](int i) { return argStr(node, i, storage, gameBaseData, scope); };
    // 字符串实参只有 S() 一个入口（= argStr = 求值）。这里曾经并排放着
    // FORM() 与 EVALSTR() 两个「求值版」，因为 S() 对 StrForm 返回原文 ——
    // 那条旁路删除后三者等价：`@"…{x}…"`/`%v%` 无论当格式串、当路径还是
    // 当普通字符串，都只有「展开后的值」这一种形态。
    const auto V = [&]() -> const BuiltinFunctionSpec* { return node.builtinSpec(); };

    switch (op) {
    // ---------------- 数学 ----------------
    case BuiltinOp::Abs:      out = QVariant::fromValue<qint64>(qAbs(I(0))); return true;
    case BuiltinOp::Sign: {
        const qint64 v = I(0);
        out = QVariant::fromValue<qint64>(v > 0 ? 1 : (v < 0 ? -1 : 0));
        return true;
    }
    case BuiltinOp::Rand: {
        // 对齐 C# RandMethod：RAND(max) -> [0,max)，RAND(min,max) -> [min,max)
        // 内部走 VEvaluator.GetNextRand(max - min) == NextUInt64() % (max - min)
        qint64 minV = 0, maxV = 0;
        if (node.arguments().size() == 1) { maxV = I(0); }
        else { minV = I(0); maxV = I(1); }
        if (maxV <= minV) { out = QVariant::fromValue<qint64>(minV); return true; }
        out = QVariant::fromValue<qint64>(minV + m_rand.nextInt(maxV - minV));
        return true;
    }
    case BuiltinOp::Min:
    case BuiltinOp::Max: {
        if (node.arguments().isEmpty()) { out = QVariant::fromValue<qint64>(0); return true; }
        qint64 r = I(0);
        const bool isMax = (op == BuiltinOp::Max);
        for (int i = 1; i < node.arguments().size(); ++i) {
            const qint64 v = I(i);
            if (isMax ? (r < v) : (r > v)) r = v;
        }
        out = QVariant::fromValue<qint64>(r);
        return true;
    }
    case BuiltinOp::Limit: {
        const qint64 v = I(0), lo = I(1), hi = I(2);
        qint64 r = v;
        if (v < lo) r = lo; else if (v > hi) r = hi;
        out = QVariant::fromValue<qint64>(r);
        return true;
    }
    case BuiltinOp::Power: {
        const auto base = evaluateNode(*node.arguments().at(0), storage, gameBaseData, scope);
        const auto exponent = evaluateNode(*node.arguments().at(1), storage, gameBaseData, scope);
        const bool floatResult = base.typeId() == QMetaType::Double
                              || exponent.typeId() == QMetaType::Double;
        const double r = std::pow(base.toDouble(), exponent.toDouble());
        // C# PowerMethod.GetIntValue: reject before converting double to Int64.
        if (std::isnan(r))
            throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "POWER函数: 计算结果不是数值").toStdString());
        if (std::isinf(r))
            throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "POWER函数: 计算结果为无限大").toStdString());
        if (floatResult) {
            out = QVariant(r);
            return true;
        }
        // C# rejects both endpoints; double(long.MaxValue) rounds up to 2^63.
        if (r >= 0x1p63 || r <= -0x1p63)
            throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "POWER函数: 计算结果(%1)超出64位带符号整数的范围")
                                         .arg(r, 0, 'g', 17).toStdString());
        out = QVariant::fromValue<qint64>(static_cast<qint64>(r));
        return true;
    }
    case BuiltinOp::Sqrt: {
        const qint64 v = I(0);
        if (v < 0)
            throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "SQRT函数: 第1个参数被是负值(%1)").arg(v).toStdString());
        out = QVariant::fromValue<qint64>(static_cast<qint64>(std::sqrt(double(v))));
        return true;
    }
    case BuiltinOp::Cbrt:  { out = QVariant::fromValue<qint64>(static_cast<qint64>(std::cbrt(double(I(0))))); return true; }
    case BuiltinOp::Log:
    case BuiltinOp::Log10: {
        const qint64 v = I(0);
        if (v <= 0)
            throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "%1函数: 第1个参数被是0或0以下的值(%2)")
                                         .arg(op == BuiltinOp::Log ? "LOG" : "LOG10").arg(v).toStdString());
        const double r = op == BuiltinOp::Log ? std::log(double(v)) : std::log10(double(v));
        out = QVariant::fromValue<qint64>(static_cast<qint64>(r));
        return true;
    }
    case BuiltinOp::Exponent: { const double r = std::exp(double(I(0))); out = QVariant::fromValue<qint64>(std::isfinite(r) ? static_cast<qint64>(r) : 0); return true; }

    // ---------------- 位 / 范围 ----------------
    case BuiltinOp::GetBit: {
        const qint64 n = I(0), m = I(1);
        out = QVariant::fromValue<qint64>((m < 0 || m > 63) ? 0 : ((n >> static_cast<int>(m)) & 1));
        return true;
    }
    case BuiltinOp::ChkData: {
        const qint64 index = I(0);
        out = QVariant::fromValue<qint64>(m_chkDataHandler ? m_chkDataHandler(index) : 0);
        return true;
    }
    case BuiltinOp::InRange: {
        const qint64 v = I(0), lo = I(1), hi = I(2);
        out = QVariant::fromValue<qint64>((v >= lo && v <= hi) ? 1 : 0);
        return true;
    }

    // ---------------- 字符串 ----------------
    case BuiltinOp::StrLen:  out = QVariant::fromValue<qint64>(langByteCount(S(0))); return true;
    case BuiltinOp::StrLenU: out = QVariant::fromValue<qint64>(S(0).size()); return true;
    case BuiltinOp::Substring: {
        const QString s = S(0);
        const int start = node.arguments().size() >= 2 ? static_cast<int>(I(1)) : 0;
        const int length = node.arguments().size() >= 3 ? static_cast<int>(I(2)) : -1;
        out = QVariant(langSubstring(s, start, length));
        return true;
    }
    case BuiltinOp::SubstringU: {
        const QString s = S(0);
        int start = node.arguments().size() >= 2 ? static_cast<int>(I(1)) : 0;
        int length = node.arguments().size() >= 3 ? static_cast<int>(I(2)) : -1;
        if (start >= s.size() || length == 0) { out = QVariant(QString()); return true; }
        if (length < 0 || length > s.size()) length = s.size();
        if (start <= 0) { if (length == s.size()) { out = QVariant(s); return true; } start = 0; }
        out = QVariant(s.mid(start, length));
        return true;
    }
    case BuiltinOp::StrFind:
    case BuiltinOp::StrFindU: {
        const QString target = S(0), word = S(1);
        const int start = node.arguments().size() >= 3 ? static_cast<int>(I(2)) : 0;
        if (op == BuiltinOp::StrFindU) {
            if (start < 0 || start >= target.size()) { out = QVariant::fromValue<qint64>(-1); return true; }
            out = QVariant::fromValue<qint64>(target.indexOf(word, start));
            return true;
        }
        out = QVariant::fromValue<qint64>(langIndexOf(target, word, start));
        return true;
    }
    case BuiltinOp::StrCount: {
        // 第 2 引数是**正则**（对齐 C# STRCOUNT 的 Regex.Matches(...).Count）。
        // 装载期已把纯字面模式判定出来（literalRegexPlainText）：此时正则的
        // 「左起最短、互不重叠」匹配就是字面串的非重叠查找，用 indexOf 前进
        // 匹配长度即可，不必构造匹配器、也不必每次调用进正则引擎。
        const QString target = S(0);
        const auto& args = node.arguments();
        const execution::Expr* patternArg = args.size() > 1 ? args.at(1).data() : nullptr;
        if (node.literalRegexPlainText && node.literalRegex && patternArg
            && patternArg->kind() == NodeKind::Literal && patternArg->isString()) {
            const QString& needle = static_cast<const execution::Literal&>(*patternArg).strValue();
            if (!needle.isEmpty()) {
                int count = 0;
                for (qsizetype from = 0; (from = target.indexOf(needle, from)) >= 0; from += needle.size())
                    ++count;
                out = QVariant::fromValue<qint64>(count);
                return true;
            }
        }
        const QRegularExpression re = node.literalRegex ? *node.literalRegex : QRegularExpression(S(1));
        int count = 0;
        if (re.isValid()) {
            auto it = re.globalMatch(target);
            while (it.hasNext()) { it.next(); ++count; }
        }
        out = QVariant::fromValue<qint64>(count);
        return true;
    }
    case BuiltinOp::ToStr:
        // 第 2 参数是 .NET 数字格式串（`i.ToString(format)`）
        out = QVariant(node.arguments().size() >= 2
                           ? formatDotNetNumber(I(0), S(1))
                           : QString::number(I(0)));
        return true;
    case BuiltinOp::ToInt: {
        const auto value = evaluateNode(*node.arguments().at(0), storage, gameBaseData, scope);
        qint64 result = 0;
        if (isStringValue(value)) {
            result = parseIntLikeEmuera(stringText(value));
        } else if (value.typeId() == QMetaType::Double) {
            const double number = value.toDouble();
            if (number >= -0x1p63 && number < 0x1p63)
                result = static_cast<qint64>(number);
        } else {
            result = value.toLongLong();
        }
        out = QVariant::fromValue(result);
        return true;
    }
    case BuiltinOp::IsNumeric:{ out = QVariant::fromValue<qint64>(isNumericLikeEmuera(S(0)) ? 1 : 0); return true; }
    case BuiltinOp::ToUpper: out = QVariant(S(0).toUpper()); return true;
    case BuiltinOp::ToLower: out = QVariant(S(0).toLower()); return true;
    case BuiltinOp::ToHalf:  out = QVariant(toHalfWidth(S(0))); return true;
    case BuiltinOp::ToFull:  out = QVariant(toFullWidth(S(0))); return true;
    case BuiltinOp::Replace: {
        // REPLACE(<文字列>, <正規表現>, <置換文字列>) —— 对齐 C# ReplaceMethod：
        // 第 2 引数是**正则表达式**（`new Regex(pattern)` + `reg.Replace(base, repl)`）。
        // 以前按「字面串替换」实现，eraTW 的
        //   REPLACE LOCALS, "(^ +| +$)", ""      ; 去首尾空格
        //   ARGS '= REPLACE(ARGS, "/+", "/")     ; 斜杠压缩
        // 全部无效（看起来像没执行）。
        // 注意：ERB 字符串先做转义（`\s`=空格、`\+`=`+`…），到这里已经是
        // 干净的 .NET 风格正则；QRegularExpression 与其语法基本一致。
        QString s = S(0);
        const QString pattern = node.literalRegex ? node.literalRegex->pattern() : S(1);
        const QString to = S(2);
        if (pattern.isEmpty()) {
            out = QVariant(s);   // 空模式：保持原样（C# 会抛，这里容错）
            return true;
        }
        const QRegularExpression re = node.literalRegex ? *node.literalRegex : QRegularExpression(pattern);
        if (!re.isValid()) {
            // 对齐 C# 的 CodeEE（"第２引数が正規表現として不正です"）：留痕并保持原样
            qWarning() << QCoreApplication::translate("ExecutionWarnings", "[exec] REPLACE 的第 2 引数不是合法正则：") << pattern
                       << re.errorString();
            out = QVariant(s);
            return true;
        }
        // 替换串的占位符：.NET 用 $1、Qt 用 \1 —— eraTW 只用空串，这里顺带
        // 把 `$N` 转成 `\N` 以兼容 .NET 写法。
        QString replacement = to;
        {
            static const QRegularExpression groupRef(QStringLiteral("\\$(\\d+)"));
            replacement.replace(groupRef, QStringLiteral("\\\\\\1"));
        }
        s.replace(re, replacement);
        out = QVariant(s);
        return true;
    }
    case BuiltinOp::Unicode: {
        const qint64 i = I(0);
        // eraTW 私家改造版 readme v6.1：0x0A/0x0D 之外的 C0 控制码 -> 空串
        if (i < 0x20 && i != 0x0A && i != 0x0D) { out = QVariant(QString()); return true; }
        out = QVariant((i < 0 || i > 0xFFFF) ? QString() : QString(QChar(static_cast<ushort>(i))));
        return true;
    }
    case BuiltinOp::UnicodeByte: {
        // C#: 取 UTF-32 编码的第 1 个字节组的 Int32（小端）
        const QString s = S(0);
        if (s.isEmpty()) { out = QVariant::fromValue<qint64>(0); return true; }
        const uint cp = s.toUcs4().value(0, 0);
        out = QVariant::fromValue<qint64>(static_cast<qint32>(cp));
        return true;
    }
    case BuiltinOp::Convert: {
        const qint64 v = I(0);
        const int base = static_cast<int>(I(1));
        if (base != 2 && base != 8 && base != 10 && base != 16) { out = QVariant(QString()); return true; }
        out = QVariant(QString::number(v, base));
        return true;
    }
    case BuiltinOp::Escape: out = QVariant(QRegularExpression::escape(S(0))); return true;
    case BuiltinOp::EncodeToUni: {
        const QString s = S(0);
        if (s.isEmpty()) { out = QVariant::fromValue<qint64>(-1); return true; }
        const qint64 pos = node.arguments().size() > 1 && !node.isArgOmitted(1) ? I(1) : 0;
        if (pos < 0)
            throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "ENCODETOUNI 函数：第 2 个参数指定了负值(%1)")
                                         .arg(pos).toStdString());
        if (pos >= s.size())
            throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "ENCODETOUNI 函数：第 2 个参数(%1)超出第 1 个参数字符串(%2)的字符数")
                                         .arg(pos).arg(s).toStdString());
        // C# checks UTF-16 indices and calls char.ConvertToUtf32 at that index.
        const QChar ch = s.at(pos);
        if (ch.isLowSurrogate() || (ch.isHighSurrogate()
            && (pos + 1 == s.size() || !s.at(pos + 1).isLowSurrogate())))
            throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "ENCODETOUNI 的 UTF-16 代理字符无效").toStdString());
        const qint64 codePoint = ch.isHighSurrogate() ? QChar::surrogateToUcs4(ch, s.at(pos + 1))
                                                      : ch.unicode();
        out = QVariant::fromValue<qint64>(codePoint);
        return true;
    }
    case BuiltinOp::CharAtU: {
        const QString s = S(0);
        const int pos = static_cast<int>(I(1));
        out = QVariant((pos < 0 || pos >= s.size()) ? QString() : QString(s.at(pos)));
        return true;
    }
    case BuiltinOp::StrForm:
        // STRFORM(<format>)：显式展开。字面量实参在装载期已被归约成 StrForm
        // 节点，变量/函数实参求值即原值 —— 两条形态都由 S() 一次求值覆盖。
        out = QVariant(S(0));
        return true;
    case BuiltinOp::LineIsEmpty:
        // LINEISEMPTY()：当前打印缓冲是否为空（C# GlobalStatic.Console.EmptyLine）
        out = QVariant::fromValue<qint64>(m_lineEmptyProvider ? m_lineEmptyProvider() : 0);
        return true;
    case BuiltinOp::StrJoin: {
        // The delimiter and range expressions can mutate the array or rebind a REF.
        const QString delim = hasArg(node, 1) && !node.isArgOmitted(1) ? S(1) : QStringLiteral(",");
        const qint64 start = hasArg(node, 2) && !node.isArgOmitted(2) ? I(2) : 0;
        const bool hasCount = hasArg(node, 3) && !node.isArgOmitted(3);
        const qint64 count = hasCount ? I(3) : 0;

        const execution::Variable* var = argVar(node, 0);
        if (!var || !storage)
            throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "STRJOIN 的第 1 个参数需要数组变量").toStdString());
        const QString& name = var->name();
        QList<qint64> coordinates;
        for (int i = 0; i < var->indices().size(); ++i)
            coordinates.append(resolveIndex(*var, i, storage, gameBaseData, scope));

        // Query the live slot with a placeholder index so frame arrays expose their
        // current lengths and the storage layer selects the actual element type.
        const auto slot = storage->resolveSlot(*var, {0}, scope, OperandType::Unknown);
        const OperandType type = isKnown(slot.elementType) ? slot.elementType : asNumeric(var->valueType());
        const int constSize = m_constArrayChecker && m_constArraySizeProvider && m_constArrayProvider
                && m_constArrayChecker(name, scope) ? m_constArraySizeProvider(name, scope) : 0;
        const auto lengths = slot.shape.isEmpty() && constSize > 0 ? QList<int>{constSize} : slot.shape.lengths;
        if (lengths.isEmpty())
            throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "STRJOIN 无法确定数组 %1 的长度").arg(name).toStdString());
        const qint64 size = lengths.last();
        if (start < 0 || start > size || (hasCount && (count < 0 || count > size - start)))
            throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "STRJOIN 的起始下标或元素个数超出数组 %1 的范围").arg(name).toStdString());
        // The subtraction above bounds the count before adding, including qint64 overflow.
        const qint64 end = hasCount ? start + count : size;

        const bool characterData = slot.access.kind == execution::Variable::AccessKind::Chara;
        const bool explicitChara = characterData && coordinates.size() > lengths.size();
        const auto invalidIndex = [&]() {
            return std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "STRJOIN 的变量 %1 下标超出范围").arg(name).toStdString());
        };
        if (coordinates.size() > lengths.size() + (explicitChara ? 1 : 0)) throw invalidIndex();
        QList<int> indices;
        if (characterData) {
            const qint64 id = explicitChara ? coordinates.takeFirst()
                : storage->getSystemVariable(QStringLiteral("TARGET"), 0);
            if (id < 0 || id >= charaCount(storage)) throw invalidIndex();
            indices.append(static_cast<int>(id));
        }
        // Validate the fixed variable coordinates and keep the leading dimensions.
        // The join range replaces the last coordinate.
        for (qsizetype d = 0; d < lengths.size(); ++d) {
            const qint64 index = coordinates.value(d);
            if ((d < lengths.size() - 1 || d < coordinates.size()) && (index < 0 || index >= lengths.at(d)))
                throw invalidIndex();
            indices.append(static_cast<int>(index));
        }

        // User constants store their initializers in a flat table. Declared cells
        // after the last initializer have the default value of the element type.
        qint64 constOffset = 0;
        if (constSize > 0 && end > start) {
            if (lengths.size() > 1 && slot.shape.elementCount <= 0) throw invalidIndex();
            for (qsizetype d = 0; d < lengths.size() - 1; ++d)
                constOffset = constOffset * lengths.at(d) + indices.at(d);
            constOffset *= size;
        }
        QString joined;
        for (qint64 i = start; i < end; ++i) {
            if (i != start) joined += delim;
            if (constSize > 0) {
                QVariant value;
                const qint64 offset = constOffset + i;
                if (offset < constSize && m_constArrayProvider(name, static_cast<int>(offset), scope, value))
                    joined += stringText(value);
                else if (type != OperandType::Str)
                    joined += QLatin1Char('0');
            } else {
                indices.last() = static_cast<int>(i);
                const auto cell = storage->resolveCell(*var, indices, scope, type);
                joined += stringText(storage->readValue(cell));
            }
        }
        out = QVariant(std::move(joined));
        return true;
    }

    // ---------------- 时间 / 常量 ----------------
    // GETTIME() -> YYYYMMDDhhmmssmmm（17 位，C# GettimeMethod）；GETTIMES 同 C# GettimesMethod
    case BuiltinOp::GetTime: {
        const QDateTime now = QDateTime::currentDateTime();
        out = QVariant::fromValue<qint64>(ScriptTime::number(now));
        return true;
    }
    case BuiltinOp::GetTimes: out = QVariant(ScriptTime::text(QDateTime::currentDateTime())); return true;
    case BuiltinOp::GetMillisecond: out = QVariant::fromValue<qint64>(ScriptTime::milliseconds(QDateTime::currentDateTime())); return true;
    case BuiltinOp::GetSecond: out = QVariant::fromValue<qint64>(ScriptTime::milliseconds(QDateTime::currentDateTime()) / 1000); return true;
    case BuiltinOp::MoneyStr: {
        const qint64 money = I(0);
        const QString amount = hasArg(node, 1) && !node.isArgOmitted(1)
            ? formatDotNetNumber(money, S(1)) : QString::number(money);
        const QString label = moneyLabel();
        out = QVariant(moneyFirst() ? label + amount : amount + label);
        return true;
    }
    case BuiltinOp::BarStr: {
        // BARSTR(var, max, length) —— 与 BAR/BARL 指令共用 createBar()
        out = QVariant(createBar(I(0), I(1), I(2)));
        return true;
    }
    case BuiltinOp::PrintCPerLine:
    case BuiltinOp::PrintCLength: {
        // PRINTCLENGTH / PRINTCPERLINE（C# Config.PrintCLength / PrintCPerLine）
        const QPair<int,int> pc = m_printCProvider ? m_printCProvider() : qMakePair(25, 3);
        out = QVariant::fromValue<qint64>(op == BuiltinOp::PrintCLength ? pc.first : pc.second);
        return true;
    }

    // ---------------- 数组 ----------------
    case BuiltinOp::SumArray:
    case BuiltinOp::SumCharaArray: {
        const execution::Variable* var = argVar(node, 0);
        if (!var) { out = QVariant::fromValue<qint64>(0); return true; }
        const bool chara = (op == BuiltinOp::SumCharaArray);
        const QList<qint64> values = readIntArray(*var, storage, gameBaseData, chara, scope);
        const int start = node.arguments().size() >= 2 ? static_cast<int>(I(1)) : 0;
        const int end = node.arguments().size() >= 3 ? static_cast<int>(I(2)) : values.size();
        qint64 sum = 0;
        for (int i = qMax(0, start); i < qMin(end, values.size()); ++i) sum += values.at(i);
        out = QVariant::fromValue<qint64>(sum);
        return true;
    }
    case BuiltinOp::MaxArray:
    case BuiltinOp::MinArray:
    case BuiltinOp::MaxCharaArray:
    case BuiltinOp::MinCharaArray: {
        const execution::Variable* var = argVar(node, 0);
        const bool charaRange = op == BuiltinOp::MaxCharaArray || op == BuiltinOp::MinCharaArray;
        const bool wantMax = op == BuiltinOp::MaxArray || op == BuiltinOp::MaxCharaArray;
        const QString functionName = node.name().toUpper();
        const auto invalidVariable = [&]() {
            const auto expected = charaRange ? QStringLiteral("一维整型角色数组变量")
                                             : QStringLiteral("一维整型数组变量");
            return std::runtime_error(QStringLiteral("%1 第 1 个参数需要%2").arg(functionName, expected).toStdString());
        };
        if (!var || !storage) throw invalidVariable();

        const QString& name = var->name();
        const QString key = storage->resolvedStorageName(name, scope);
        const bool characterData = storage->isCharaDataVariable(key);
        const bool constArray = m_constArrayChecker && m_constArrayChecker(name, scope)
            && m_constArraySizeProvider && m_constArrayProvider;
        {
            const auto slot = storage->resolveSlot(*var, {0}, scope, OperandType::Int);
            int dimension = var->dimension;
            if (characterData) dimension = storage->charaDataDimension(key);
            else if (dimension < 0) dimension = constArray ? 1 : slot.shape.dimension();
            if ((charaRange && !characterData) || dimension != 1
                || var->valueType() == OperandType::Str || slot.elementType != OperandType::Int)
                throw invalidVariable();
        }
        const auto lengthOfArray = [&]() {
            return constArray ? m_constArraySizeProvider(name, scope) : storage->arraySize(name, scope);
        };

        // MaxArrayMethod evaluates the range before fixing the variable subscripts.
        const qint64 start = hasArg(node, 1) && !node.isArgOmitted(1) ? I(1) : 0;
        const qint64 end = hasArg(node, 2) && !node.isArgOmitted(2) ? I(2)
            : charaRange ? charaCount(storage) : lengthOfArray();
        const qsizetype indexCount = var->indices().size();
        if (indexCount > (characterData ? 2 : 1))
            throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "%1 的变量 %2 下标过多").arg(functionName, name).toStdString());
        // The first subscript is a character ID only when a column also follows it.
        const bool explicitChara = characterData && indexCount == 2;
        const qint64 charaId = explicitChara ? resolveIndex(*var, 0, storage, gameBaseData, scope)
            : characterData && !charaRange ? storage->getSystemVariable(QStringLiteral("TARGET"), 0) : 0;
        const qint64 column = resolveIndex(*var, explicitChara ? 1 : 0, storage, gameBaseData, scope);
        const int length = lengthOfArray();
        const int count = characterData ? charaCount(storage) : 0;
        const auto checkIndex = [&](int arg, qint64 value, int size) {
            if (value >= 0 && value < size) return;
            const QString message = characterData
                ? QStringLiteral("角色数组变量\"%1\"的第 %2 个参数(%3)超出角色注册号或数组范围")
                : QStringLiteral("数组变量\"%1\"的第 %2 个参数(%3)超出数组范围");
            throw std::runtime_error(message.arg(name).arg(arg).arg(value).toStdString());
        };
        if (charaRange) {
            if (start < 0 || start >= count || end < 0 || end > count)
                throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "%1 函数：范围指定超出角色数组范围(%2～%3)")
                    .arg(functionName).arg(start).arg(end).toStdString());
            checkIndex(2, column, length);
        } else {
            const int elementArg = characterData ? 2 : 1;
            if (characterData) checkIndex(1, charaId, count);
            checkIndex(elementArg, column, length);
            const auto checkBound = [&](int arg, qint64 value) {
                if (value < 0 || value > length)
                    throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "\"%1\" 命令的第 %2 个参数(%3)超出数组\"%4\"的范围")
                        .arg(functionName).arg(arg).arg(value).arg(name).toStdString());
            };
            checkBound(2, start);
            checkBound(3, end);
            // IsArrayRangeValid permits start == length, but the seed read does not.
            checkIndex(elementArg, start, length);
        }

        const auto read = [&](int index) -> qint64 {
            if (charaRange) return storage->getCharaInt(key, index, static_cast<int>(column));
            if (constArray) {
                QVariant value;
                if (!m_constArrayProvider(name, index, scope, value))
                    throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "%1 无法读取常数数组 %2").arg(functionName, name).toStdString());
                return value.toLongLong();
            }
            const QList<int> indices = characterData ? QList<int>{static_cast<int>(charaId), index}
                                                     : QList<int>{index};
            return storage->readInt(storage->resolveCell(*var, indices, scope, OperandType::Int));
        };
        // VariableEvaluator seeds at start even when the range is empty or reversed.
        qint64 result = read(static_cast<int>(start));
        for (int i = static_cast<int>(start) + 1; i < end; ++i) {
            const qint64 value = read(i);
            if (wantMax ? value > result : value < result) result = value;
        }
        out = QVariant::fromValue<qint64>(result);
        return true;
    }
    case BuiltinOp::InRangeArray:
    case BuiltinOp::InRangeCharaArray: {
        const execution::Variable* var = argVar(node, 0);
        if (!var) { out = QVariant::fromValue<qint64>(0); return true; }
        const bool chara = (op == BuiltinOp::InRangeCharaArray);
        const qint64 lo = I(1), hi = I(2);
        const QList<qint64> values = readIntArray(*var, storage, gameBaseData, chara, scope);
        const int start = node.arguments().size() >= 4 ? static_cast<int>(I(3)) : 0;
        const int end = node.arguments().size() >= 5 ? static_cast<int>(I(4)) : values.size();
        qint64 count = 0;
        for (int i = qMax(0, start); i < qMin(end, values.size()); ++i) {
            const qint64 v = values.at(i);
            if (v >= lo && v < hi) ++count;
        }
        out = QVariant::fromValue<qint64>(count);
        return true;
    }
    case BuiltinOp::Match:
    case BuiltinOp::CharaMatch: {
        const execution::Variable* var = argVar(node, 0);
        if (!var) { out = QVariant::fromValue<qint64>(0); return true; }
        const bool chara = (op == BuiltinOp::CharaMatch);
        const bool argIsStr = hasArg(node, 1) && node.arguments().at(1)->valueType() == OperandType::Str;
        const QList<qint64> values = readIntArray(*var, storage, gameBaseData, chara, scope);
        const int start = node.arguments().size() > 2 ? static_cast<int>(I(2)) : 0;
        const int end = node.arguments().size() > 3 ? static_cast<int>(I(3)) : values.size();
        qint64 count = 0;
        if (argIsStr) {
            const QString target = S(1);
            for (int i = qMax(0, start); i < qMin(end, values.size()); ++i) {
                const QString v = QString::number(values.at(i));
                if (v == target || (target.isEmpty() && v.isEmpty())) ++count;
            }
        } else {
            const qint64 target = I(1);
            for (int i = qMax(0, start); i < qMin(end, values.size()); ++i) {
                if (values.at(i) == target) ++count;
            }
        }
        out = QVariant::fromValue<qint64>(count);
        return true;
    }
    case BuiltinOp::GroupMatch:
    case BuiltinOp::Nosames:
    case BuiltinOp::Allsames: {
        const int n = node.arguments().size();
        const bool asStr = hasArg(node, 0) && node.arguments().at(0)->valueType() == OperandType::Str;
        int same = 0;
        if (asStr) {
            const auto baseValue = evaluateNode(*node.arguments().at(0), storage, gameBaseData, scope);
            QString baseScratch, argumentScratch;
            const auto base = stringTextView(baseValue, baseScratch);
            for (int i = 1; i < n; ++i) {
                const auto value = hasArg(node, i)
                    ? evaluateNode(*node.arguments().at(i), storage, gameBaseData, scope) : QVariant{};
                if (erastring::equal(base, stringTextView(value, argumentScratch))) ++same;
            }
        } else {
            const qint64 base = I(0);
            for (int i = 1; i < n; ++i) if (I(i) == base) ++same;
        }
        qint64 r = 0;
        if (op == BuiltinOp::GroupMatch) r = same;
        else if (op == BuiltinOp::Nosames) r = (same == 0) ? 1 : 0;
        else r = (same == n - 1) ? 1 : 0;
        out = QVariant::fromValue<qint64>(r);
        return true;
    }
    case BuiltinOp::FindElement:
    case BuiltinOp::FindLastElement: {
        const execution::Variable* var = argVar(node, 0);
        if (!var) { out = QVariant::fromValue<qint64>(-1); return true; }
        // 字符串数组（BASENAME/ABLNAME/…）：按字符串比较（对齐 C# FINDELEMENT 的字符串分支）。
        // 否则会被 readIntArray 当整数读成全 0，恒返回 0。
        const bool strArray = (var->valueType() == OperandType::Str)
                              || (storage && storage->isCharaDataString(var->name()));
        if (strArray) {
            const QList<QString> values = readStrArray(*var, storage, scope);
            // 第 3/4 实参可为空（`FINDELEMENT(A, X, 1, , 1)`）：省略时分别取
            // 「0」与「数组末尾」（对齐 C# arguments[i] == null 的默认值）
            const int start = (node.arguments().size() > 2 && !node.isArgOmitted(2))
                                  ? static_cast<int>(I(2)) : 0;
            const int end = (node.arguments().size() > 3 && !node.isArgOmitted(3))
                                ? static_cast<int>(I(3)) : values.size();
            const QString target = argStr(node, 1, storage, gameBaseData, scope);
            // 第 5 实参 isExact：正则必须**整串匹配**（对齐 C# FindElementMethod）
            const bool isExact = (node.arguments().size() > 4 && !node.isArgOmitted(4))
                                     ? (I(4) != 0) : false;
            // 第 2 实参是**正则**（eraTW 惯用 `FINDELEMENT(CLASS_NAME, ESCAPE(name), 1, , 1)`）。
            // 正则非法时退化为字面比较（C# 会抛 CodeEE；这里容错并留痕）。
            const QRegularExpression re(target);
            const bool useRegex = re.isValid();
            if (!useRegex) qWarning() << QCoreApplication::translate("ExecutionWarnings", "[exec] FINDELEMENT 的模式不是合法正则，按字面比较：") << target;
            const auto matches = [&](const QString& s) -> bool {
                if (!useRegex) return s == target;
                const QRegularExpressionMatch m = re.match(s);
                if (!m.hasMatch()) return false;
                return !isExact || m.capturedLength() == s.size();
            };
            qint64 found = -1;
            if (op == BuiltinOp::FindElement) {
                for (int i = qMax(0, start); i < qMin(end, values.size()); ++i) {
                    if (matches(values.at(i))) { found = i; break; }
                }
            } else {
                for (int i = qMin(end, values.size()) - 1; i >= qMax(0, start); --i) {
                    if (matches(values.at(i))) { found = i; break; }
                }
            }
            out = QVariant::fromValue<qint64>(found);
            return true;
        }
        const QList<qint64> values = readIntArray(*var, storage, gameBaseData, false, scope);
        const int start = (node.arguments().size() > 2 && !node.isArgOmitted(2))
                              ? static_cast<int>(I(2)) : 0;
        const int end = (node.arguments().size() > 3 && !node.isArgOmitted(3))
                            ? static_cast<int>(I(3)) : values.size();
        const qint64 target = I(1);
        qint64 found = -1;
        if (op == BuiltinOp::FindElement) {
            for (int i = qMax(0, start); i < qMin(end, values.size()); ++i) {
                if (values.at(i) == target) { found = i; break; }
            }
        } else {
            for (int i = qMin(end, values.size()) - 1; i >= qMax(0, start); --i) {
                if (values.at(i) == target) { found = i; break; }
            }
        }
        out = QVariant::fromValue<qint64>(found);
        return true;
    }
    case BuiltinOp::ExistMeth:
    case BuiltinOp::GetMeth:
    case BuiltinOp::GetMethS: {
        const QString name = S(0).toUpper();
        const auto* method = m_userMethodLookup ? m_userMethodLookup(name) : nullptr;
        if (op == BuiltinOp::ExistMeth) {
            const bool callable = method && method->isMethod
                && checkUserCallArgs(*method, execution::Call(name, {})).isEmpty();
            out = QVariant::fromValue<qint64>(!callable ? 0 : method->returnType == OperandType::Str ? 2 : 1);
            return true;
        }
        if (method && !method->isMethod)
            throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "%1不是行内函数").arg(name).toStdString());
        const OperandType type = method ? method->returnType : OperandType::Unknown;
        if (type == OperandType::Unknown) {
            if (node.arguments().size() < 2 || node.isArgOmitted(1))
                throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "没有找到行内函数\"%1\"").arg(name).toStdString());
            out = evaluateNode(*node.arguments().at(1), storage, gameBaseData, scope);
            return true;
        }
        const qsizetype supplied = qMax(qsizetype(0), node.arguments().size() - 2);
        const auto arguments = node.arguments().mid(2, method->consumedActualCount(supplied));
        execution::Call call(name, arguments);
        for (int i = 0; i < arguments.size(); ++i)
            if (node.isArgOmitted(i + 2)) call.markArgOmitted(i);
        const QString error = checkUserCallArgs(*method, call);
        if (!error.isEmpty()) throw std::runtime_error(error.toStdString());
        const OperandType expected = op == BuiltinOp::GetMethS ? OperandType::Str : OperandType::Int;
        if (type != expected)
            throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "%1函数返回值的类型不正确").arg(name).toStdString());
        call.setUserFunction(true);
        call.setValueType(type);
        QList<bool> refs;
        for (const auto& parameter : method->params) refs.append(parameter.isReference);
        call.setReferenceArguments(refs);
        const QString expressionError = validateExpression(call);
        if (!expressionError.isEmpty()) throw std::runtime_error(expressionError.toStdString());
        if (arguments.size() < supplied) emit userCallSurplus(userCallSurplusMessage(*method, supplied));
        out = evaluateFunction(call, storage, gameBaseData, scope);
        return true;
    }
    case BuiltinOp::GetNum:
    case BuiltinOp::GetNumB: {
        const execution::Variable* var = argVar(node, 0);
        const QString variableName = op == BuiltinOp::GetNumB ? S(0) : (var ? var->name() : QString());
        if (op == BuiltinOp::GetNumB && !storage->isDeclaredVariable(variableName, scope))
            throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "GETNUMB的第1参数\"%1\"不是变量名").arg(variableName).toStdString());
        const int index = m_constantTable ? m_constantTable->indexForVariable(variableName, S(1)) : -1;
        out = QVariant::fromValue<qint64>(index);
        return true;
    }
    case BuiltinOp::ErdName: {
        const execution::Variable* var = argVar(node, 0);
        QString name = var ? var->name() : QString();
        if (node.arguments().size() > 2) name += QLatin1Char('@') + QString::number(I(2));
        const qint64 index = I(1);
        out = m_constantTable ? m_constantTable->erdNameAt(name, index) : QString();
        return true;
    }
    case BuiltinOp::ExistCsv: {
        // EXISTCSV(n) -> 番号 n 的角色 CSV 模板是否存在（对齐 C# CharacterTemplate 检查）
        out = QVariant::fromValue<qint64>(storage && storage->existCsv(static_cast<int>(I(0))) ? 1 : 0);
        return true;
    }
    case BuiltinOp::CsvChara: {
        // CSV 系函数：读取角色 **CSV 模板**的原始值（与运行时变量区分）
        //   CSVNAME/CSVCALLNAME/CSVNICKNAME/CSVMASTERNAME(chara[, idx]) -> 字符串
        //   CSVCSTR(chara, 下标)                                        -> 字符串
        //   CSVBASE/CSVABL/CSVEXP/CSVMARK/CSVTALENT/CSVCFLAG/…(chara, 下标) -> 整数
        // eraTW 用它们取角色的初始/模板数据（NEWGAME、状态显示、地图管理）。
        if (!storage) { out = QVariant(QString()); return true; }
        static const QHash<QString, QString> kStrVarOf = {
            {QStringLiteral("CSVNAME"),       QStringLiteral("NAME")},
            {QStringLiteral("CSVCALLNAME"),   QStringLiteral("CALLNAME")},
            {QStringLiteral("CSVNICKNAME"),   QStringLiteral("NICKNAME")},
            {QStringLiteral("CSVMASTERNAME"), QStringLiteral("MASTERNAME")},
            {QStringLiteral("CSVCSTR"),       QStringLiteral("CSTR")},
        };
        const QString fn = node.name().toUpper();
        const int chara = static_cast<int>(I(0));

        if (kStrVarOf.contains(fn)) {
            const QString var = kStrVarOf.value(fn);
            // 字符串型：单参数形式（CSVNAME(chara)）取元素 0
            int index = node.arguments().size() >= 2 ? static_cast<int>(I(1)) : 0;
            const QString nameArg = node.arguments().size() >= 2 ? S(1) : QString();
            if (!nameArg.isEmpty() && m_constantTable) {
                const int mapped = m_constantTable->indexForVariable(var, nameArg);
                if (mapped >= 0) index = mapped;
            }
            out = QVariant(storage->csvCharaStr(var, chara, index));
            return true;
        }

        // 数值型：CSVBASE -> BASE、CSVMAXBASE -> MAXBASE、CSVABL -> ABL …
        const QString var = fn.mid(3);   // 去掉 "CSV" 前缀
        int index = static_cast<int>(I(1));
        const QString nameArg = S(1);
        if (!nameArg.isEmpty() && m_constantTable) {
            const int mapped = m_constantTable->indexForVariable(var, nameArg);
            if (mapped >= 0) index = mapped;
        }
        out = QVariant::fromValue<qint64>(storage->csvCharaInt(var, chara, index));
        return true;
    }
    case BuiltinOp::GetColor: {
        // GETCOLOR() -> 当前文字颜色（0xRRGGBB）。由执行引擎维护并注入。
        out = QVariant::fromValue<qint64>(m_colorProvider ? m_colorProvider() : 0);
        return true;
    }
    case BuiltinOp::GetStyle: {
        // GETSTYLE() -> 当前字体样式位掩码（1=粗体 2=斜体 4=删除线 8=下划线）。
        out = QVariant::fromValue<qint64>(m_styleProvider ? m_styleProvider() : 0);
        return true;
    }
    case BuiltinOp::GetDefColor: {
        // GETDEFCOLOR() -> 默认文字颜色（C# Config.ForeColor；RESETCOLOR 还原到此值）。
        out = QVariant::fromValue<qint64>(m_defaultColorProvider ? m_defaultColorProvider() : 0xFFFFFF);
        return true;
    }
    case BuiltinOp::GetBgColor: {
        // GETBGCOLOR() -> 当前背景色（C# Console.bgColor）。
        out = QVariant::fromValue<qint64>(m_bgColorProvider ? m_bgColorProvider() : 0);
        return true;
    }
    case BuiltinOp::GetDefBgColor: {
        // GETDEFBGCOLOR() -> 默认背景色
        out = QVariant::fromValue<qint64>(m_defaultBgColorProvider ? m_defaultBgColorProvider() : 0);
        return true;
    }
    case BuiltinOp::CurrentRedraw: {
        // CURRENTREDRAW() -> 当前是否处于「允许重绘」状态（1/0）。
        // eraTW：`PREV_REDRAW = CURRENTREDRAW()` … `REDRAW 0` … `REDRAW PREV_REDRAW`。
        out = QVariant::fromValue<qint64>(m_redrawProvider ? m_redrawProvider() : 1);
        return true;
    }
    case BuiltinOp::StrLenForm:
    case BuiltinOp::StrLenFormU: {
        // STRLENFORM / STRLENFORMU <格式化串>：先把 {…}/%…% 展开，再取长度。
        // 对齐 C# STRLEN_Instruction(argisform=true)：FORM_STR 求值后
        //   STRLENFORM  -> LangManager.GetStrlenLang(str)（按语言编码的字节数）
        //   STRLENFORMU -> str.Length（UTF-16 码元数）
        QString text = hasArg(node, 0) ? S(0) : QString();
        if (op == BuiltinOp::StrLenFormU) out = QVariant::fromValue<qint64>(text.size());
        else out = QVariant::fromValue<qint64>(langByteCount(text));
        return true;
    }
    case BuiltinOp::VarSize: {
        // VARSIZE("变量名"[, 维])：名字给成**字符串**；
        // VARSIZE 变量名          ：名字给成**标识符**（eraMegaten DUNGEON_POINTER
        //                           `VARSIZE 迷宮00`；C# 的 VariableTerm 形态）。
        // 之前只认字符串 -> 标识符形态先报「第 1 个参数需要字符串表达式」，
        // 即便放过也会去求值变量（拿到元素值）而不是它的名字。
        QString name;
        const QSharedPointer<execution::Expr>& a0 = node.arguments().value(0);
        if (a0 && a0->kind() == NodeKind::Variable && a0->valueType() != OperandType::Str) {
            // Compatibility with the existing numeric array-identity spelling.
            // A string variable is the normal C# name expression: evaluate it.
            name = static_cast<const execution::Variable&>(*a0).name();
        } else {
            name = S(0);
        }
        if (m_declarationSizeProvider) {
            const int dim = node.arguments().size() >= 2 ? static_cast<int>(I(1)) : 0;
            out = QVariant::fromValue(m_declarationSizeProvider(name, dim));
            return true;
        }
        // C# emuera.em/.../Statements/Function/Creator.Method.cs:2372-2375:
        // GetVariableToken(...) == null -> CodeEE(trerror.NotVariableName).
        // Validate before querying shape/configuration: allocated cells are not tokens.
        if (storage && !storage->isDeclaredVariable(name, scope))
            throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "VARSIZE：第1个参数(\"%1\")不是变量名")
                                         .arg(name).toStdString());
        const int dim = node.arguments().size() >= 2 ? static_cast<int>(I(1)) : 0;
        // 各维长度 = 形状（**唯一**入口：声明 lengths -> 装载期尺寸表），按 C# 的
        // GetLength(dim) 口径取第 dim 维（0 起、不含角色号位）。维号越界 = 0
        // （C# 抛 CodeEE；本移植对脚本错误一律宽容，见报告「分歧裁决」）。
        qint64 size = storage ? storage->shapeOf(name, scope).lengthOf(dim) : 0;
        // CONST array values and their lengths share VariableTable's scoped name resolver.
        if (size <= 0 && dim == 0 && m_constArraySizeProvider)
            size = m_constArraySizeProvider(name, scope);
        // LocalVariableToken.GetLength (VariableToken.cs:555-563) returns the
        // current frame's declared size. No generic allocated-slot fallback.
        if (size <= 0 && dim == 0 && storage) size = storage->arraySize(name, scope);
        out = QVariant::fromValue<qint64>(size);
        return true;
    }

    // ---------------- 配置 ----------------
    case BuiltinOp::GetConfig:
    case BuiltinOp::GetConfigs: {
        if (op == BuiltinOp::GetConfig && m_integerConfigProvider) {
            qint64 value = 0;
            m_integerConfigProvider(S(0), value);
            out = QVariant::fromValue<qint64>(value);
            return true;
        }
        QString value;
        if (!m_configProvider || !m_configProvider(S(0), value)) {
            out = (op == BuiltinOp::GetConfig) ? QVariant::fromValue<qint64>(0) : QVariant(QString());
            return true;
        }
        if (op == BuiltinOp::GetConfig) out = QVariant::fromValue<qint64>(value.toLongLong());
        else out = QVariant(value);
        return true;
    }

    // ---------------- G 图像 / 精灵 ----------------
    case BuiltinOp::GCreated: {
        out = QVariant::fromValue<qint64>(GraphicsStore::gCreated(I(0)) ? 1 : 0);
        return true;
    }
    case BuiltinOp::GWidth:
    case BuiltinOp::GHeight: {
        const QImage image = GraphicsStore::gImage(I(0));
        out = QVariant::fromValue<qint64>(
            op == BuiltinOp::GWidth ? image.width() : image.height());
        return true;
    }
    case BuiltinOp::GCreate: {
        const qint64 id = I(0);
        // GraphicsCreateMethod checks IsCreated before evaluating dimensions.
        if (id < 0 || id > std::numeric_limits<int>::max() || GraphicsStore::gCreated(int(id))) {
            out = QVariant::fromValue<qint64>(0);
            return true;
        }
        const qint64 width = I(1);
        const qint64 height = I(2);
        out = QVariant::fromValue<qint64>(width > 0 && width <= 8192 && height > 0 && height <= 8192
            && GraphicsStore::gCreate(int(id), int(width), int(height)) ? 1 : 0);
        return true;
    }
    case BuiltinOp::GCreateFromFile: {
        out = QVariant::fromValue<qint64>(
            GraphicsStore::gCreateFromFile(I(0), S(1)) ? 1 : 0);
        return true;
    }
    case BuiltinOp::GDispose: {
        out = QVariant::fromValue<qint64>(GraphicsStore::gDispose(I(0)) ? 1 : 0);
        return true;
    }
    case BuiltinOp::GClear: {
        // GCLEAR 的两个形态（EM 私家版拡張；对齐 EE GraphicsClearMethod）：
        //   2 参：id, cARGB                    -> 全图清除
        //   6 参：id, cARGB, x, y, w, h        -> 只清除该矩形（SetClip+Clear+ResetClip）
        // 6 参形态由扩展经 ast.widenCoreArgs 放宽实参个数区间后到达这里。
        if (node.arguments().size() >= 6) {
            out = QVariant::fromValue<qint64>(GraphicsStore::gClearRectangle(
                I(0), QColor::fromRgba(static_cast<QRgb>(I(1))),
                QRect(static_cast<int>(I(2)), static_cast<int>(I(3)),
                      static_cast<int>(I(4)), static_cast<int>(I(5)))) ? 1 : 0);
            return true;
        }
        out = QVariant::fromValue<qint64>(
            GraphicsStore::gClear(I(0), QColor::fromRgba(static_cast<QRgb>(I(1)))) ? 1 : 0);
        return true;
    }
    case BuiltinOp::GFillRectangle: {
        // 对齐 C# GraphicsFillRectangleMethod：`GFILLRECTANGLE id, x, y, w, h`
        // （**没有颜色实参**）—— 用 GSETBRUSH 设定的画刷填充。此前误把第 2 个
        // 实参当颜色、并把矩形整体后移一位（对齐 emuera.em `ReadRectangle(argNo=1)`）。
        out = QVariant::fromValue<qint64>(GraphicsStore::gFillRectangle(
            I(0), GraphicsStore::brushColor(I(0)),
            QRect(static_cast<int>(I(1)), static_cast<int>(I(2)),
                  static_cast<int>(I(3)), static_cast<int>(I(4)))) ? 1 : 0);
        return true;
    }
    case BuiltinOp::GSetColor: {
        out = QVariant::fromValue<qint64>(GraphicsStore::gSetColor(
            I(0), QColor::fromRgba(static_cast<QRgb>(I(1))),
            static_cast<int>(I(2)), static_cast<int>(I(3))) ? 1 : 0);
        return true;
    }

    case BuiltinOp::GGetColor: {
        const QImage image = GraphicsStore::gImage(I(0));
        const int x = static_cast<int>(I(1)), y = static_cast<int>(I(2));
        if (image.isNull() || x < 0 || y < 0 || x >= image.width() || y >= image.height()) {
            out = QVariant::fromValue<qint64>(-1);
            return true;
        }
        const QRgb c = image.pixelColor(x, y).rgba();
        // 对齐 C# GraphicsGetColorMethod：`c.ToArgb() & 0xFFFFFFFF`（ARGB 无符号 32 位）。
        // 此前写成 `(c << 24) | r<<16 | g<<8 | b` —— 高位重复左移，返回值是垃圾。
        out = QVariant::fromValue<qint64>(static_cast<qint64>(c) & 0xFFFFFFFFLL);
        return true;
    }
    case BuiltinOp::GDrawG: {
        // GDRAWG id, srcId[, destX, destY, destW, destH[, srcX, srcY, srcW, srcH[, CM]]]
        const int count = node.arguments().size();
        const QRect dest = count >= 6
            ? QRect(int(I(2)), int(I(3)), int(I(4)), int(I(5)))
            : QRect();
        const QImage src = GraphicsStore::gImage(I(1));
        if (src.isNull()) { out = QVariant::fromValue<qint64>(0); return true; }
        QRect srcRect;
        if (count >= 10) srcRect = QRect(int(I(6)), int(I(7)), int(I(8)), int(I(9)));
        float cm[5][5];
        const bool hasCm = count >= 11 && readColorMatrix(node, 10, storage, gameBaseData, cm, scope);
        out = QVariant::fromValue<qint64>(GraphicsStore::gDrawG(
            I(0), I(1), dest, srcRect, hasCm ? cm : nullptr) ? 1 : 0);
        return true;
    }
    case BuiltinOp::GDrawSprite: {
        // GDRAWSPRITE id, name[, destX, destY, destW, destH[, CM]]
        const int count = node.arguments().size();
        const QString spriteName = S(1);
        const QImage sprite = GraphicsStore::spriteImage(spriteName);
        if (sprite.isNull()) { out = QVariant::fromValue<qint64>(0); return true; }
        const QSize baseSize = GraphicsStore::spriteSize(spriteName);
        const QPoint origin = count >= 4 ? QPoint(int(I(2)), int(I(3))) : QPoint();
        QRect dest(origin, count >= 6 ? QSize(int(I(4)), int(I(5))) : baseSize);
        int bx = 0, by = 0;
        if (!dest.isEmpty() && !baseSize.isEmpty()
            && GraphicsStore::spriteBasePos(spriteName, bx, by) && (bx != 0 || by != 0)) {
            const int width = dest.width(), height = dest.height();
            dest.moveLeft(dest.x() + int(qint64(bx) * width / baseSize.width()));
            dest.moveTop(dest.y() + int(qint64(by) * height / baseSize.height()));
            dest.setWidth(int(qint64(sprite.width()) * width / baseSize.width()));
            dest.setHeight(int(qint64(sprite.height()) * height / baseSize.height()));
        }
        float cm[5][5];
        const bool hasCm = count >= 7 && readColorMatrix(node, 6, storage, gameBaseData, cm, scope);
        out = QVariant::fromValue<qint64>(GraphicsStore::gDrawImage(
            I(0), sprite, dest, hasCm ? cm : nullptr) ? 1 : 0);
        return true;
    }
    case BuiltinOp::SpriteCreated: {
        const QString name = S(0);
        // Keep the port's loose-file fallback without masking a dormant SpriteG.
        const bool created = GraphicsStore::spriteCreated(name)
            || (!GraphicsStore::hasRuntimeSprite(name) && ResourceImageProvider::hasResource(name));
        out = QVariant::fromValue<qint64>(created ? 1 : 0);
        return true;
    }
    case BuiltinOp::SpriteWidth:
    case BuiltinOp::SpriteHeight: {
        const QSize size = GraphicsStore::spriteSize(S(0));
        out = QVariant::fromValue<qint64>(size.isEmpty() ? 0
            : op == BuiltinOp::SpriteWidth ? size.width() : size.height());
        return true;
    }
    case BuiltinOp::SpritePosX:
    case BuiltinOp::SpritePosY: {
        // C# SpriteStateMethod：精灵不存在时返回 0（不是 -1）；静态资源也返回
        // 自己的 DestBasePosition（CSV 第 7/8 列）。
        int bx = 0, by = 0;
        const bool found = GraphicsStore::spriteBasePos(S(0), bx, by);
        out = QVariant::fromValue<qint64>(found ? (op == BuiltinOp::SpritePosX ? bx : by) : 0);
        return true;
    }
    case BuiltinOp::SpriteMove:
    case BuiltinOp::SpriteSetPos: {
        // C# SPRITESETPOS 是绝对、SPRITEMOVE 是相对（DestBasePosition.Offset）。
        // 两者对静态资源（CSV 精灵）同样有效 —— eraTW 虽然没用，但保持语义一致。
        const QString name = S(0);
        int bx = 0, by = 0;
        if (!GraphicsStore::spriteBasePos(name, bx, by)) {
            out = QVariant::fromValue<qint64>(0);
            return true;
        }
        if (op == BuiltinOp::SpriteMove) {
            GraphicsStore::spriteSetPos(name, bx + static_cast<int>(I(1)),
                                        by + static_cast<int>(I(2)));
        } else {
            GraphicsStore::spriteSetPos(name, static_cast<int>(I(1)), static_cast<int>(I(2)));
        }
        out = QVariant::fromValue<qint64>(1);
        return true;
    }
    case BuiltinOp::SpriteGetColor: {
        const QImage image = GraphicsStore::spriteImage(S(0));
        const int x = static_cast<int>(I(1)), y = static_cast<int>(I(2));
        if (image.isNull() || x < 0 || y < 0 || x >= image.width() || y >= image.height()) {
            out = QVariant::fromValue<qint64>(-1);
            return true;
        }
        const QRgb c = image.pixelColor(x, y).rgba();
        out = QVariant::fromValue<qint64>((qint64(qAlpha(c)) << 24) | qRed(c) << 16 | qGreen(c) << 8 | qBlue(c));
        return true;
    }
    case BuiltinOp::SpriteCreate: {
        // SpriteCreateMethod checks the name, then the parent, then reads the crop.
        const QString name = S(0);
        if (name.isEmpty() || GraphicsStore::spriteCreated(name)) {
            out = QVariant::fromValue<qint64>(0);
            return true;
        }
        const qint64 id = I(1);
        if (id < 0 || id > std::numeric_limits<int>::max() || !GraphicsStore::gCreated(int(id))) {
            out = QVariant::fromValue<qint64>(0);
            return true;
        }
        const auto count = node.arguments().size();
        if (count != 2 && count != 6 && count != 8 && count != 10)
            throw std::runtime_error("SPRITECREATE requires 2, 6, 8, or 10 arguments");
        QRect rect;
        if (count >= 6) rect = QRect(int(I(2)), int(I(3)), int(I(4)), int(I(5)));
        const QPoint offset = count >= 8 ? QPoint(int(I(6)), int(I(7))) : QPoint();
        QSize destSize;
        if (count == 10) {
            const qint64 width = I(8), height = I(9);
            const auto max = std::numeric_limits<int>::max();
            if (width < -max || width > max || height < -max || height > max)
                throw std::runtime_error("SPRITECREATE: destination size out of range");
            destSize = QSize(qAbs(int(width)), qAbs(int(height)));
        }
        out = QVariant::fromValue<qint64>(GraphicsStore::spriteCreate(name, int(id), rect, offset, destSize) ? 1 : 0);
        return true;
    }
    case BuiltinOp::SpriteDispose: {
        out = QVariant::fromValue<qint64>(GraphicsStore::spriteDispose(S(0)) ? 1 : 0);
        return true;
    }


    // ---------------- 显示状态 / 输入（对齐 C# Console 系 Method）----------------
    case BuiltinOp::CurrentAlign: {
        // CURRENTALIGN() -> "LEFT"/"CENTER"/"RIGHT"（C# CurrentAlignMethod 返回 string）
        const int align = m_alignProvider ? m_alignProvider() : 0;
        out = align == 1 ? QStringLiteral("CENTER") : align == 2 ? QStringLiteral("RIGHT") : QStringLiteral("LEFT");
        return true;
    }
    case BuiltinOp::GetFocusColor: {
        // GETFOCUSCOLOR() -> 选中文字色（C# Config.FocusColor，默认黄色）
        out = QVariant::fromValue<qint64>(m_focusColorProvider ? m_focusColorProvider() : 0xFFFF00);
        return true;
    }
    case BuiltinOp::GetFont: {
        // GETFONT() -> 当前字体名（C# Console.Font.Name）
        out = m_fontProvider ? m_fontProvider() : QString();
        return true;
    }
    case BuiltinOp::ChkFont: {
        // CHKFONT <字体名> -> 系统是否安装该字体（C# Config.IsFontExists）。
        // 注意：QFontDatabase 需要 QGuiApplication；无 GUI 的宿主（test_cli 等
        // 用 QCoreApplication）调用它会**段错误**，因此先探测应用类型。
        const bool hasGui = (qobject_cast<QGuiApplication*>(QCoreApplication::instance()) != nullptr);
        out = QVariant::fromValue<qint64>(hasGui && QFontDatabase::hasFamily(S(0)) ? 1 : 0);
        return true;
    }
    case BuiltinOp::ClientWidth:
    case BuiltinOp::ClientHeight: {
        // CLIENTWIDTH / CLIENTHEIGHT -> 逻辑客户区列数/行数
        const QPair<int,int> size = m_clientSizeProvider ? m_clientSizeProvider() : qMakePair(0, 0);
        out = QVariant::fromValue<qint64>(op == BuiltinOp::ClientWidth ? size.first : size.second);
        return true;
    }
    case BuiltinOp::MouseButton: {
        out = m_mouseButtonProvider ? m_mouseButtonProvider() : QString();
        return true;
    }
    case BuiltinOp::MoveTextbox: {
        const int x = int(I(0));
        const int y = int(I(1));
        const int width = int(I(2));
        if (m_textboxPositionHandler) m_textboxPositionHandler(false, x, y, width);
        out = QVariant::fromValue<qint64>(1);
        return true;
    }
    case BuiltinOp::ResumeTextbox: {
        if (m_textboxPositionHandler) m_textboxPositionHandler(true, 0, 0, 0);
        out = QVariant::fromValue<qint64>(1);
        return true;
    }
    case BuiltinOp::HotkeyStateInit: {
        const qint64 size = I(0);
        if (size < 0 || quint64(size) > m_hotkeyState.max_size())
            throw std::runtime_error("HOTKEY_STATE_INIT: array size out of range");
        // Allocate before replacing: a failed INIT preserves the previous state.
        std::vector<qint64> state(static_cast<std::size_t>(size), 0);
        m_hotkeyState.swap(state);
        m_hotkeyStateInitialized = true;
        out = QVariant::fromValue<qint64>(0);
        return true;
    }
    case BuiltinOp::HotkeyState: {
        // Match C#: evaluate both arguments before checking initialization.
        const qint64 index = I(0);
        const qint64 value = I(1);
        if (!m_hotkeyStateInitialized)
            throw std::runtime_error("use HOTKEY_STATE_INIT before using HOTKEY_STATE");
        if (index < 0 || quint64(index) >= m_hotkeyState.size())
            throw std::runtime_error("HOTKEY_STATE: array index out of range");
        m_hotkeyState[static_cast<std::size_t>(index)] = value;
        out = QVariant::fromValue<qint64>(0);
        return true;
    }
    case BuiltinOp::Isskip:
    case BuiltinOp::Messkip:
    case BuiltinOp::MouseSkip: {
        // ISSKIP / MESSKIP / MOUSESKIP -> 是否处于对应跳过状态
        const int kind = (op == BuiltinOp::Isskip) ? 0 : (op == BuiltinOp::Messkip) ? 1 : 2;
        out = QVariant::fromValue<qint64>(m_skipProvider ? m_skipProvider(kind) : 0);
        return true;
    }
    case BuiltinOp::GetLineStr: {
        const QString pattern = S(0);
        if (pattern.isEmpty())
            throw std::runtime_error("GETLINESTR: argument must not be empty");
        out = m_lineStrProvider ? m_lineStrProvider(pattern) : QString();
        return true;
    }
    case BuiltinOp::Extension: {
        // 扩展式中函数（EE 等）：实参求值后交给 ExtensionDispatcher 注入的回调。
        // 引擎不内联任何扩展名/实现（原生归原生、扩展归扩展）。
        if (!m_extensionFnInvoker) return false;
        QList<QVariant> args;
        QList<const execution::Expr*> argNodes;
        args.reserve(node.arguments().size());
        argNodes.reserve(node.arguments().size());
        for (int i = 0; i < node.arguments().size(); ++i) {
            const auto& arg = node.arguments().at(i);
            const bool omitted = node.isArgOmitted(i);
            argNodes.append(omitted ? nullptr : arg.get());
            args.append(omitted || V()->defersEvaluation(i, node.arguments().size())
                            || V()->passesOutputReference(i, node.arguments().size())
                            ? QVariant() : evaluateNode(*arg, storage, gameBaseData, scope));
        }
        return m_extensionFnInvoker(node.name(), args, argNodes, out);
    }
    case BuiltinOp::GetKey:
    case BuiltinOp::GetKeyTriggered: {
        // GETKEY / GETKEYTRIGGERED <键码>：无 GUI 输入源时恒 0
        out = QVariant::fromValue<qint64>(0);
        return true;
    }
    case BuiltinOp::MouseX:
    case BuiltinOp::MouseY: {
        out = QVariant::fromValue<qint64>(0);
        return true;
    }
    case BuiltinOp::IsActive: {
        // ISACTIVE() -> 主窗口是否激活；CLI 下视为激活
        out = QVariant::fromValue<qint64>(1);
        return true;
    }

    // ---------------- 随机数状态（C# DumpRanddata / InitRanddata）----------------
    case BuiltinOp::DumpRand: {
        dumpRandData(storage);
        out = QVariant::fromValue<qint64>(0);
        return true;
    }
    case BuiltinOp::InitRand: {
        initRandData(storage);
        out = QVariant::fromValue<qint64>(0);
        return true;
    }

    // ---------------- 角色操作 / 检索 ----------------
    case BuiltinOp::GetSpChara: {
        // C# GetspcharaMethod checks CompatiSPChara before evaluating the argument.
        if (!m_spCharaEnabledProvider || !m_spCharaEnabledProvider()) {
            throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "GETSPCHARA: 不能在标准设置下使用SP角色相关功能(请打开兼容性选项「使用SP角色」)").toStdString());
        }
        const qint64 no = I(0);
        const int count = storage->charaNum();
        for (int i = 0; i < count; ++i) {
            if (storage->getCharaInt(QStringLiteral("NO"), i, 0) == no
                && storage->getCharaInt(QStringLiteral("CFLAG"), i, 0) != 0) {
                out = QVariant::fromValue<qint64>(i);
                return true;
            }
        }
        out = QVariant::fromValue<qint64>(-1);
        return true;
    }
    case BuiltinOp::GetChara: {
        // GETCHARA <番号>{, <SP判定>}
        // 在角色列表中找 NO == 番号 的角色，返回运行时下标；找不到 -1。
        // 第 2 实参非 0 时只检索 Qt ADDSPCHARA 标记的角色。
        const qint64 no = I(0);
        const bool wantSp = node.arguments().size() >= 2 && I(1) != 0;
        const int count = charaCount(storage);
        for (int i = 0; i < count; ++i) {
            const bool isSp = storage->isSpChara(i);
            if (wantSp != isSp) continue;
            if (storage->getCharaInt(QStringLiteral("NO"), i, 0) == no) {
                out = QVariant::fromValue<qint64>(i);
                return true;
            }
        }
        out = QVariant::fromValue<qint64>(-1);
        return true;
    }
    case BuiltinOp::FindChara:
    case BuiltinOp::FindCharaLast: {
        // FINDCHARA <角色变量>, <式>{, <開始>, <終了>}（FINDLASTCHARA 从末尾找）
        const execution::Variable* var = argVar(node, 0);
        if (!var || !storage) { out = QVariant::fromValue<qint64>(-1); return true; }
        const QString varName = var->name();
        const QString varKey = storage->resolvedStorageName(varName, scope);
        const bool isStr = storage->isCharaDataString(varName);
        // 检索沿角色维；第一个下标是元素号，字符串按变量名表解析。
        const int element = static_cast<int>(resolveIndex(*var, 0, storage, gameBaseData, scope));

        const bool last = (op == BuiltinOp::FindCharaLast);
        const int count = charaCount(storage);
        // C#：開始缺省 0、終了缺省 CHARANUM（FINDCHARA(V, X) 是合法的省略形式）
        const int start = qBound(0,
            (node.arguments().size() > 2 && !node.isArgOmitted(2)) ? int(I(2)) : 0, count);
        const int end = qMin(count,
            (node.arguments().size() > 3 && !node.isArgOmitted(3)) ? int(I(3)) : count);
        for (int step = 0; step <= (end - start); ++step) {
            const int i = last ? (end - 1 - step) : (start + step);
            if (i < start || i >= end) break;
            if (isStr) {
                if (storage->getCharaStr(varKey, i, element) == S(1)) {
                    out = QVariant::fromValue<qint64>(i);
                    return true;
                }
            } else {
                if (storage->getCharaInt(varKey, i, element) == I(1)) {
                    out = QVariant::fromValue<qint64>(i);
                    return true;
                }
            }
        }
        out = QVariant::fromValue<qint64>(-1);
        return true;
    }
    // ---------------- 角色数据存档（chara_*.dat）----------------
    //
    // 权威语义：C# `FindFilesMethod`（Creator.Method.cs:2488）与
    // `CheckdataStrMethod`（Creator.Method.cs:2465），本仓库的逐句抄本在
    // test/data/functions/FIND_CHARADATA.md、CHKCHARADATA.md。
    //
    // 这两个名字此前被并进 FINDCHARA 分支，按「检索用户 CHARADATA **变量**」实现：
    //   · FIND_CHARADATA 取 argVar(0)，而脚本传的是字符串式（eraFL 的
    //     `FIND_CHARADATA(TOSTR(LOCAL))`）→ 恒 -1；IF 里 -1 为真，于是自定角色一览
    //     把全部 1000 个空槽位都当成「已有存档」，且 RESULTS 从没被填过，
    //     20 行按钮全打印同一份残留值（eraFL 实际显示成一片「眼鏡」）。
    //   · CHKCHARADATA 原来判「是不是已注册的 CHARADATA 变量名」→ 恒 0。
    // 二者都是**文件**操作，与角色变量无关。
    case BuiltinOp::FindCharaData:
    case BuiltinOp::FindVarData: {
        const QString prefix = op == BuiltinOp::FindVarData ? QStringLiteral("var_") : QStringLiteral("chara_");
        // FIND_CHARADATA <pattern = "*">：枚举角色数据目录下 `chara_<pattern>.dat`，
        // 把**去掉 chara_ 前缀与 .dat 后缀**的名字写进 RESULTS:0..（C# 用保存名，
        // 不是完整路径），返回命中个数（超出 RESULTS 长度的部分只截断数组，计数照旧）。
        // C# `FindFilesMethod` 没有「从末尾找」的版本（FINDLAST_CHARADATA 在
        // BuiltInFunctionCode 里不存在），所以这里只有这一个枚举值：
        // 不保留一个注册不到任何名字的 BuiltinOp::FindCharaDataLast。
        const QString pattern =
            (node.arguments().isEmpty() || node.isArgOmitted(0)) ? QStringLiteral("*") : S(0);
        QStringList names;
        if (!m_characterDirectory.isEmpty()) {
            QStringList paths;
            if (m_fileSystem) {
                paths = m_fileSystem->listFiles(m_characterDirectory,
                                                           {QStringLiteral(".dat")}, false);
            } else {
                const QDir dir(FileSystem::resolvePathCase(m_characterDirectory));
                const QFileInfoList files = dir.entryInfoList(QDir::Files, QDir::Name);
                for (const QFileInfo& file : files) paths.append(file.absoluteFilePath());
            }
            for (const QString& path : paths) {
                const QFileInfo file(path);
                if (!QDir::match(prefix + pattern + QStringLiteral(".dat"), file.fileName())) continue;
                // completeBaseName: `chara_0.dat` -> `chara_0`；C# GetDatFiles 同样要求
                // 扩展名是 .dat 且剥掉前缀后非空，否则跳过。
                const QString base = file.completeBaseName();
                if (!base.startsWith(prefix, Qt::CaseInsensitive)) continue;
                const QString name = base.mid(prefix.size());
                if (name.isEmpty()) continue;
                names.append(name);
            }
        }
        if (storage) {
            int cap = storage->arraySize(QStringLiteral("RESULTS"), eravar::kGlobalScope);
            if (cap <= 0) cap = names.size();
            const int written = qMin(names.size(), cap);
            for (int i = 0; i < written; ++i)
                storage->setGlobalStr1D(QStringLiteral("RESULTS"), i, names.at(i), eravar::kGlobalScope);
        }
        out = QVariant::fromValue<qint64>(names.size());
        return true;
    }
    case BuiltinOp::ChkVarData:
    case BuiltinOp::ChkGlobalData: {
        const bool global = op == BuiltinOp::ChkGlobalData;
        if (global && (I(0) < 0 || I(0) > std::numeric_limits<int>::max()))
            throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "CHKGLOBALDATA参数超出范围").toStdString());
        const QString path = resolveFilePath(global ? GamePaths::join(m_saveDirectory, QStringLiteral("global.sav"))
            : GamePaths::join(m_characterDirectory, QStringLiteral("var_") + S(0) + QStringLiteral(".dat")));
        qint64 state = 1, version = 0;
        QString message = QStringLiteral("----");
        QFile file(path);
        if (file.exists()) {
            state = 4;
            message = QStringLiteral("存档数据损坏");
            if (file.open(QIODevice::ReadOnly)) {
                const QByteArray bytes = file.readAll();
                EraBinaryData::Document document;
                EraBinaryData::Document schema;
                schema.type = global ? EraBinaryData::FileType::Global : EraBinaryData::FileType::Var;
                if (EraBinaryData::decode(bytes, document)
                    || (global && EraBinaryData::decodeText(bytes, schema, document))) {
                    if (document.type != schema.type) {
                        state = 4;
                    } else if (gameBaseData && document.uniqueCode != 0
                               && document.uniqueCode != gameBaseData->scriptUniqueCode()) {
                        state = 2;
                        message = QStringLiteral("游戏不同的存档");
                    } else if (gameBaseData && !gameBaseData->acceptsSave(document.uniqueCode, document.scriptVersion)) {
                        state = 3;
                        version = document.scriptVersion;
                        message = QStringLiteral("存档版本不同");
                    } else {
                        state = 0;
                        version = document.scriptVersion;
                        message = document.description;
                    }
                } else {
                    const quint32 container = EraBinaryData::headerVersion(bytes);
                    if (container && container != EraBinaryData::Version && container != EraBinaryData::LegacyVersion1808) {
                        state = 3;
                        message = QStringLiteral("存档版本不同");
                    }
                }
            }
        }
        if (global) storage->setSystemVariable(QStringLiteral("RESULT"), 1, version);
        storage->setGlobalStr1D(QStringLiteral("RESULTS"), 0, message, eravar::kGlobalScope);
        out = QVariant::fromValue<qint64>(state);
        return true;
    }
    case BuiltinOp::ChkCharaData: {
        // CHKCHARADATA <文件名>：检查该角色数据存档是否可读。
        //   RESULT / 返回值 = 状态：0 可读 / 1 不存在 / 2 游戏代码不同 / 3 版本不同 / 4 数据损坏
        //   RESULTS:0      = 存档写入时保存的注释串；不存在时 "----"；其余为错误说明
        // 与 CHKDATA 的差别：参数是文件名（字符串）而不是存档编号，也不写 RESULT:1。
        const QString path = QDir::cleanPath(characterDataPath(S(0)));
        qint64 state = 1;
        QString message = QStringLiteral("----");
        const auto found = m_characterSnapshots.constFind(path);
        if (found != m_characterSnapshots.constEnd()) {
            if (gameBaseData && found->uniqueCode != 0
                && found->uniqueCode != gameBaseData->scriptUniqueCode()) {
                state = 2;
                message = QStringLiteral("游戏不同的存档");
            } else if (gameBaseData && !gameBaseData->acceptsSave(found->uniqueCode, found->scriptVersion)) {
                state = 3;
                message = QStringLiteral("存档版本不同");
            } else {
                state = 0;
                message = found->description;
            }
        } else if (QFile::exists(path)) {
            // 文件在、但没进快照 = 解码失败（能解码的档在 reloadCharacterSnapshots
            // 里已经收进来了；1808 容器现在也能解码）。区分两种失败原因 ——
            // 这正是 C# 的 State 3 与 4：
            //   · 头部 magic 命中但容器版本不是 1808/1809 -> 3（不认识的版本）；
            //   · 其余（字节损坏 / 不是存档文件 / 1808 但内容截断）-> 4。
            // 读满整个 16 字节固定头：headerVersion() 与 decode() 共用同一份头部
            // 读法（EraSave1808::readHeader），少读一个字节它就只能答「不知道」。
            quint32 version = 0;
            if (QFile file(path); file.open(QIODevice::ReadOnly))
                version = EraBinaryData::headerVersion(file.read(16));
            if (version != 0 && version != EraBinaryData::Version
                && version != EraBinaryData::LegacyVersion1808) {
                state = 3;
                message = QStringLiteral("存档版本不同");
            } else {
                state = 4;
                message = QStringLiteral("存档数据损坏");
            }
        }
        if (storage) {
            storage->setSystemVariable(QStringLiteral("RESULT"), 0, state);
            storage->setGlobalStr1D(QStringLiteral("RESULTS"), 0, message, eravar::kGlobalScope);
        }
        out = QVariant::fromValue<qint64>(state);
        return true;
    }
    case BuiltinOp::SwapChara: {
        storage->swapChara(int(I(0)), int(I(1)));
        out = QVariant::fromValue<qint64>(0);
        return true;
    }
    case BuiltinOp::CopyChara: {
        storage->copyChara(int(I(0)), int(I(1)));
        out = QVariant::fromValue<qint64>(0);
        return true;
    }
    case BuiltinOp::AddCopyChara: {
        storage->addCopyChara(int(I(0)));
        out = QVariant::fromValue<qint64>(0);
        return true;
    }
    case BuiltinOp::PickupChara: {
        // PICKUPCHARA <角色>(, <角色>…)：角色列表重排为给定序列
        QList<int> indexes;
        for (int i = 0; i < node.arguments().size(); ++i)
            indexes.append(int(I(i)));
        storage->pickupChara(indexes);
        out = QVariant::fromValue<qint64>(0);
        return true;
    }
    case BuiltinOp::SaveChara: {
        // SAVECHARA <文件名>, <摘要>{, <角色番号>…}：角色清单写入 sav/
        const QString path = characterFilePath(S(0));
        QList<int> indexes;
        for (int i = 2; i < node.arguments().size(); ++i) indexes.append(int(I(i)));
        (void)storage->checkSaveReadiness("SAVECHARA");
        auto captured = storage->captureBinarySave(EraBinaryData::FileType::Character,indexes);
        captured.description=S(1);
        captured.uniqueCode=gameBaseData ? gameBaseData->scriptUniqueCode() : 0;
        captured.scriptVersion=gameBaseData ? gameBaseData->scriptVersion() : 0;
        QByteArray bytes;
        if(!EraBinaryData::encode(captured,bytes,nullptr,m_saveCompressionProvider && m_saveCompressionProvider())) { out=QVariant::fromValue<qint64>(0); return true; }
        QSaveFile file(path);
        const bool ok = file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
        if (ok) {
            recordSavedFile(path);
            m_characterSnapshots.insert(QDir::cleanPath(path), captured);
        }
        out = QVariant::fromValue<qint64>(ok ? 1 : 0);
        return true;
    }
    case BuiltinOp::LoadChara: {
        const auto found = m_characterSnapshots.constFind(QDir::cleanPath(characterDataPath(S(0))));
        const bool ok = found != m_characterSnapshots.constEnd() && (!gameBaseData || gameBaseData->acceptsSave(found->uniqueCode,found->scriptVersion));
        if (ok) storage->applyBinarySave(found.value());
        out = QVariant::fromValue<qint64>(ok ? 1 : 0);
        return true;
    }
    case BuiltinOp::ResetStain: {
        // C# VariableEvaluator.SetDefaultStain shares the training defaults.
        storage->resetStain(int(I(0)));
        out = QVariant::fromValue<qint64>(0);
        return true;
    }

    // ---------------- 存档 / 文本 ----------------
    case BuiltinOp::SaveText: {
        // SAVETEXT <文字列式>, {<ファイル番号> | <ファイルパス>}{, <force_savdir>, <force_UTF8>}
        // 对齐 C# SaveTextMethod（Creator.Method.cs:6928）：
        //   * 第 2 实参**静态类型**是整数 -> 文件号形态：整段文本覆写 sav/txt{番号:02}.txt；
        //   * 是字符串 -> **路径形态**（EM 私家版_LoadText＆SaveText機能拡張）：
        //     GetValidPath 解析（拒绝绝对路径）、扩展名不在 ValidExtension 内
        //     则强制改成 .txt、父目录按需创建。
        // force_savdir / force_UTF8 与 C# 现行为一致地不生效（C# 里 forceUTF8
        // 变量算出来却没被使用；force_savdir 需要 Config.ForceSavDir 这一整套
        // 配置，本移植尚未接线，脚本侧零使用）。
        const bool pathForm = hasArg(node, 1) && node.arguments().at(1)
                              && node.arguments().at(1)->valueType() == OperandType::Str;
        const QString filepath = pathForm
            ? resolveScriptWritePath(S(1))
            : saveFilePath(QStringLiteral("txt%1.txt").arg(int(I(1)), 2, 10, QLatin1Char('0')));
        if (filepath.isEmpty()) { out = QVariant::fromValue<qint64>(0); return true; }
        const QString parent = QFileInfo(filepath).path();
        if (!parent.isEmpty()) QDir().mkpath(parent);
        QFile file(filepath);
        const QByteArray bytes = S(0).toUtf8();
        const bool ok = file.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)
                        && file.write(bytes) == bytes.size() && file.flush();
        file.close();
        if (ok) recordSavedFile(filepath);
        out = QVariant::fromValue<qint64>(ok ? 1 : 0);
        return true;
    }
    case BuiltinOp::LoadText: {
        // LOADTEXT {<ファイル番号> | <ファイルパス>}{, <force_savdir>, <force_UTF8>}
        // 对齐 C# LoadTextMethod（Creator.Method.cs:7037）：**不是**行区间，而是读回
        // 整个文件内容；第 1 实参**静态类型**是字符串时走**路径形态**（EM 私家版
        // _LoadText＆SaveText機能拡張）：GetValidPath 解析失败（绝对路径等）或
        // 扩展名不在 ValidExtension 内 -> 空串；读入后删除全部 '\r'
        //（C# 注释「一貫性の観点で\rには死んでもらう」）。
        const bool pathForm = hasArg(node, 0) && node.arguments().at(0)
                              && node.arguments().at(0)->valueType() == OperandType::Str;
        QString filepath;
        if (pathForm) {
            filepath = resolveScriptPath(S(0));
            if (filepath.isEmpty()
                || !erapath::extensionAllowed(validExtensions(), filepath)) {
                out = QString();
                return true;
            }
        } else {
            filepath = resolveFilePath(GamePaths::join(m_saveDirectory,
                QStringLiteral("txt%1.txt").arg(int(I(0)), 2, 10, QLatin1Char('0'))));
        }
        QFile file(filepath);
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) { out = QString(); return true; }
        out = QString::fromUtf8(file.readAll()).remove(QLatin1Char('\r'));
        return true;
    }
    case BuiltinOp::PutForm: {
        // PUTFORM <FORM文本>：存档概要**追加**（对齐 C# Process.ScriptProc.cs:291-293：
        // SAVEDATA_TEXT 非空则 +=、否则 =；@SAVEINFO 内可多次调用逐段拼接）
        // 写入走 setSystemStr（与读取点 SAVEDATA_TEXT 分支同一存储 m_systemStrVars；
        // 此前写 setGlobalStr1D -> m_globalStr1D，读取 getSystemStr -> m_systemStrVars，
        // 两张表不一致导致概要永不生效）
        const QString prev = storage->getSystemStr(QStringLiteral("SAVEDATA_TEXT"), 0);
        storage->setSystemStr(QStringLiteral("SAVEDATA_TEXT"), 0, prev + S(0));
        out = QVariant::fromValue<qint64>(0);
        return true;
    }
    case BuiltinOp::SaveNos: {
        // SAVENOS()（式中函数，0 参）—— 对齐 C# GetSaveNosMethod：返回
        // Config.SaveDataNos（「表示するセーブデータ数」，默认 20）。
        // 此前这里把 NOS 数组写进 sav/nos.dat 并返回 1：C# 全库没有 nos.dat
        // （grep -i "nos.dat" Emuera/ 为空），SAVENOS 不碰任何文件。
        // 语句形式 `SAVENOS <数值变量>` 由执行链处理（ArgKind::GetInt）。
        out = QVariant::fromValue<qint64>(saveDataNos());
        return true;
    }
    case BuiltinOp::DebugClear: {
        if (m_clearProvider) m_clearProvider();
        out = QVariant::fromValue<qint64>(0);
        return true;
    }

    // ---------------- 数组 / 阈值 ----------------
    case BuiltinOp::ArrayMSort: {
        QList<execution::Variable> arrays;
        for (int i = 0; i < node.arguments().size(); ++i) {
            const auto* var = argVar(node, i);
            if (!var) throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "ARRAYMSORT 需要数组变量").toStdString());
            arrays.append(*var);
            if (arrays.last().lengths.isEmpty())
                arrays.last().lengths = storage->arrayLengths(var->name(), scope);
        }
        out = QVariant::fromValue<qint64>(eraarray::multiSort(arrays.first(), arrays, true, -1, false,
            [&](const execution::Variable& var) { return evaluateNode(var, storage, gameBaseData, scope); },
            [&](const execution::Variable& var, const QVariant& value) {
                if (!assignNodeValue(var, storage, gameBaseData, value, scope))
                    throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "ARRAYMSORT 无法写入数组").toStdString());
            }));
        return true;
    }
    case BuiltinOp::GetPalamLv:
    case BuiltinOp::GetExpLv: {
        // GETPALAMLV / GETEXPLV <值>, <上限LV>：与 PALAMLV/EXPLV 阈值表逐级比较
        // （对齐 C# getPalamLv：pl < 阈值[i+1] -> 返回 i，全不满足返回 maxlv）
        const QString table = (op == BuiltinOp::GetPalamLv) ? QStringLiteral("PALAMLV")
                                                            : QStringLiteral("EXPLV");
        const qint64 pl = I(0);
        const qint64 maxlv = I(1);
        // PALAMLV/EXPLV 是**系统**数组（C# varData.DataIntegerArray[PALAMLV]）：
        // 写入走 setSystemVariable，读取必须同样优先系统槽，否则恒读 0
        // -> 所有值都 >= 0 的阈值比较失败 -> 恒返回 maxlv。
        for (qint64 i = 0; i < maxlv; ++i) {
            const qint64 threshold = storage->readIntByName(
                table, {int(i + 1)}, eravar::kGlobalScope);
            if (pl < threshold) {
                out = QVariant::fromValue<qint64>(i);
                return true;
            }
        }
        out = QVariant::fromValue<qint64>(maxlv);
        return true;
    }

    // ---------------- 颜色 / 其它 ----------------
    case BuiltinOp::ColorFromName: {
        // COLOR_FROMNAME <颜色名>：C_* 常量 / SVG 颜色名 / 0xRRGGBB -> 0xRRGGBB
        QString name = S(0).trimmed();
        if (name.startsWith(QLatin1Char('#'))) name.remove(0, 1);
        bool ok = false;
        const uint v = name.toUInt(&ok, 0);
        if (ok) { out = QVariant::fromValue<qint64>(qint64(v & 0xFFFFFF)); return true; }
        if (name.startsWith(QStringLiteral("C_"), Qt::CaseInsensitive)) name.remove(0, 2);
        const QColor c(name.toLower());
        out = QVariant::fromValue<qint64>(c.isValid() ? qint64(c.rgb() & 0xFFFFFF) : qint64(-1));
        return true;
    }
    case BuiltinOp::ColorFromRgb: {
        // COLOR_FROMRGB <红>, <绿>, <蓝>
        out = QVariant::fromValue<qint64>((I(0) << 16) | ((I(1) & 0xFF) << 8) | (I(2) & 0xFF));
        return true;
    }
    case BuiltinOp::SetAnimeTimer: {
        const qint64 interval = I(0);
        if (interval < std::numeric_limits<int>::min() || interval > std::numeric_limits<qint16>::max())
            throw std::runtime_error("SETANIMETIMER: interval out of range");
        if (m_animeTimerHandler) m_animeTimerHandler(static_cast<int>(interval));
        out = QVariant::fromValue<qint64>(1);
        return true;
    }
    case BuiltinOp::TwAit: {
        // TWAIT <毫秒>{, <可否跳过>}：无条件等待指定毫秒
        const qint64 ms = I(0);
        if (ms > 0 && ms < 60'000) QThread::msleep(uint(ms));
        out = QVariant::fromValue<qint64>(0);
        return true;
    }
    case BuiltinOp::ResetBgColor: {
        // RESETBGCOLOR：背景色复位（渲染层当前未消费背景色状态）
        out = QVariant::fromValue<qint64>(0);
        return true;
    }

    // ---------------- HTML ----------------
    case BuiltinOp::HtmlEscape: {
        // HTML_ESCAPE <字符串>：转义 HTML 实体
        QString text = S(0);
        text.replace(QLatin1Char('&'), QStringLiteral("&amp;"));
        text.replace(QLatin1Char('<'), QStringLiteral("&lt;"));
        text.replace(QLatin1Char('>'), QStringLiteral("&gt;"));
        text.replace(QLatin1Char('"'), QStringLiteral("&quot;"));
        text.replace(QLatin1Char('\''), QStringLiteral("&apos;"));
        out = text;
        return true;
    }
    case BuiltinOp::HtmlToPlainText: {
        // HTML_TOPLAINTEXT <字符串>：剥掉标签 + 实体还原
        QString text = S(0);
        text.replace(QRegularExpression(QStringLiteral("<[^>]*>")), QString());
        text.replace(QStringLiteral("&lt;"), QStringLiteral("<"));
        text.replace(QStringLiteral("&gt;"), QStringLiteral(">"));
        text.replace(QStringLiteral("&quot;"), QStringLiteral("\""));
        text.replace(QStringLiteral("&apos;"), QStringLiteral("'"));
        text.replace(QStringLiteral("&nbsp;"), QStringLiteral(" "));
        text.replace(QStringLiteral("&amp;"), QStringLiteral("&"));
        out = text;
        return true;
    }
    case BuiltinOp::HtmlGetPrintedStr: {
        // HTML_GETPRINTEDSTR <行号>：从最近一行起算，回读已提交逻辑行的 HTML
        out = m_htmlGetProvider ? m_htmlGetProvider(int(I(0))) : QString();
        return true;
    }
    case BuiltinOp::HtmlPopPrintingStr: {
        // HTML_POPPRINTINGSTR()：取出并清空未提交打印缓冲的 HTML
        out = m_htmlPopProvider ? m_htmlPopProvider() : QString();
        return true;
    }

    // ---------------- G 图像补全 / CBG / 精灵动画 ----------------
    case BuiltinOp::GSetBrush: {
        // GSETBRUSH id, cARGB：颜色是 **ARGB**（对齐 C# ReadColor -> Color.FromArgb）。
        // 此前用 QColor(int) 当成 RGB（丢 alpha）。
        out = QVariant::fromValue<qint64>(
            GraphicsStore::gSetBrush(int(I(0)), QColor::fromRgba(static_cast<QRgb>(I(1)))) ? 1 : 0);
        return true;
    }
    case BuiltinOp::GSetPen: {
        // GSETPEN id, cARGB, 宽：颜色是 **ARGB**（C# ReadColor -> Color.FromArgb，
        // 与 GSETBRUSH 同一入口 —— 此前 QColor(int) 把高位当红色丢掉 alpha）。
        out = QVariant::fromValue<qint64>(
            GraphicsStore::gSetPen(int(I(0)), QColor::fromRgba(static_cast<QRgb>(I(1))), int(I(2))) ? 1 : 0);
        return true;
    }
    case BuiltinOp::GSetFont: {
        // 第 4 参 = EE 字体样式位掩码（1=粗 2=斜 4=删除线 8=下划线；GSETFONT.md）
        out = QVariant::fromValue<qint64>(
            GraphicsStore::gSetFont(int(I(0)), S(1), int(I(2)),
                                   hasArg(node, 3) ? int(I(3)) : 0) ? 1 : 0);
        return true;
    }
    case BuiltinOp::GDrawText: {
        // GDRAWTEXT(gid, text{, x, y})：C# GraphicsDrawStringMethod（2/4 参）——
        // 用该 G 的字体+画刷色画文本（GDI+ FillPath），画完把文本尺寸写
        // RESULT:1=宽 / RESULT:2=高。兜底：font==null -> Config.FontName@100 像素、
        // brush==null -> Config.ForeColor（GraphicsImage.cs:131 的 GDrawString）。
        const int x = hasArg(node, 2) ? int(I(2)) : 0;
        const int y = hasArg(node, 3) ? int(I(3)) : 0;
        const QFont fallbackFont = GraphicsStore::makeFont(
            m_fontProvider ? m_fontProvider() : QStringLiteral("sans-serif"), 100);
        const QColor fallbackBrush = m_defaultColorProvider
            ? QColor::fromRgba(static_cast<QRgb>(m_defaultColorProvider())) : QColor(255, 255, 255);
        int measuredW = 0, measuredH = 0;
        const bool ok = GraphicsStore::gDrawString(int(I(0)), S(1), x, y,
                                                   fallbackFont, fallbackBrush,
                                                   &measuredW, &measuredH);
        if (ok && storage) {
            storage->setSystemVariable(QStringLiteral("RESULT"), 1, measuredW);
            storage->setSystemVariable(QStringLiteral("RESULT"), 2, measuredH);
        }
        out = QVariant::fromValue<qint64>(ok ? 1 : 0);
        return true;
    }
    case BuiltinOp::GDrawLine: {
        // GDRAWLINE(gid, x1, y1, x2, y2)：C# GraphicsDrawLineMethod（恰好 5 参）——
        // 用该 G 的画笔画线；未 GSETPEN 时兜底 Config.ForeColor、宽 1。
        const QColor fallback = m_defaultColorProvider
            ? QColor::fromRgba(static_cast<QRgb>(m_defaultColorProvider())) : QColor(255, 255, 255);
        out = QVariant::fromValue<qint64>(
            GraphicsStore::gDrawLine(int(I(0)), int(I(1)), int(I(2)), int(I(3)), int(I(4)),
                                     fallback) ? 1 : 0);
        return true;
    }
    case BuiltinOp::GDashStyle: {
        // GDASHSTYLE(gid, style, cap)：C# GraphicsSetDashStyleMethod（恰好 3 参）
        out = QVariant::fromValue<qint64>(
            GraphicsStore::gDashStyle(int(I(0)), int(I(1)), int(I(2))) ? 1 : 0);
        return true;
    }
    case BuiltinOp::GDrawGWithRotate: {
        // GDRAWGWITHROTATE(dst, src, angle{, px, py})：C# 省略坐标时轴心取 src 中心
        const QImage src = GraphicsStore::gImage(int(I(1)));
        const int px = hasArg(node, 3) ? int(I(3)) : src.width() / 2;
        const int py = hasArg(node, 4) ? int(I(4)) : src.height() / 2;
        out = QVariant::fromValue<qint64>(
            GraphicsStore::gDrawGWithRotate(int(I(0)), int(I(1)), double(I(2)), px, py) ? 1 : 0);
        return true;
    }
    case BuiltinOp::SpriteDisposeAll: {
        // SPRITEDISPOSEALL(delCsvImage)：C# AppContents.SpriteDisposeAll ——
        // 返回丢弃数（非 0 时把 CSV 图集精灵也一起丢）。FL3.8 的 NEWGAME/EVENT_AFTER
        // 用 `SPRITEDISPOSEALL 0` 清掉上一周目的立绘合成精灵。
        out = QVariant::fromValue<qint64>(
            GraphicsStore::spriteDisposeAll(I(0) != 0));
        return true;
    }
    case BuiltinOp::GGetFont:
    case BuiltinOp::GGetFontSize:
    case BuiltinOp::GGetFontStyle: {
        // C# GraphicsStateStrMethod / GraphicsStateMethod（GGETFONT / GGETFONTSIZE /
        // GGETFONTSTYLE）：回读 GSETFONT 设的字体状态；未设置时 C# 返回 Fontname 空串
        //（尺寸/样式属性在 font==null 时是 NPE —— 实际脚本都先 GSETFONT，这里按 0 兜底）。
        GraphicsStore::FontState fs;
        const bool created = GraphicsStore::fontState(int(I(0)), fs);
        if (!created) { out = op == BuiltinOp::GGetFont ? QVariant(QString())
                                                        : QVariant::fromValue<qint64>(0); return true; }
        if (op == BuiltinOp::GGetFont) out = QVariant(fs.valid ? fs.name : QString());
        else if (op == BuiltinOp::GGetFontSize) out = QVariant::fromValue<qint64>(fs.valid ? fs.size : 0);
        else out = QVariant::fromValue<qint64>(fs.valid ? fs.style : 0);
        return true;
    }
    case BuiltinOp::GGetBrush: {
        // C# GraphicsStateMethod：`b.Color.ToArgb() & 0xffffffff`（ARGB）
        out = QVariant::fromValue<qint64>(qint64(GraphicsStore::brushState(int(I(0))).rgba()));
        return true;
    }
    case BuiltinOp::GGetPen:
    case BuiltinOp::GGetPenWidth: {
        GraphicsStore::PenState ps;
        const bool created = GraphicsStore::penState(int(I(0)), ps);
        if (!created || !ps.valid) { out = QVariant::fromValue<qint64>(0); return true; }
        out = QVariant::fromValue<qint64>(op == BuiltinOp::GGetPen
            ? qint64(ps.color.rgba()) : qint64(qMax(1, ps.width)));
        return true;
    }
    case BuiltinOp::GGetTextSize: {
        // GGETTEXTSIZE(text, fontname, fontsize{, style})：C# EE_GGETTEXTSIZE ——
        // RESULT:1 = 高，返回宽（MeasureString + GenericTypographic 的紧排测量）
        const QSize size = GraphicsStore::measureText(S(0), S(1), int(I(2)),
                                                     hasArg(node, 3) ? int(I(3)) : 0);
        if (storage) storage->setSystemVariable(QStringLiteral("RESULT"), 1, size.height());
        out = QVariant::fromValue<qint64>(size.width());
        return true;
    }

    case BuiltinOp::GSave: {
        // GSAVE <ID>, <文件编号>：G 图像存为 sav/g{no}.png
        const QString path = saveFilePath(QStringLiteral("img%1.png").arg(int(I(1)), 4, 10, QLatin1Char('0')));
        const bool ok = !path.isEmpty() && GraphicsStore::gSave(int(I(0)), path);
        if (ok) recordSavedFile(path);
        out = QVariant::fromValue<qint64>(ok ? 1 : 0);
        return true;
    }
    case BuiltinOp::GLoad: {
        out = QVariant::fromValue<qint64>(GraphicsStore::gLoad(int(I(0)),
            resolveFilePath(GamePaths::join(m_saveDirectory,
                QStringLiteral("img%1.png").arg(int(I(1)), 4, 10, QLatin1Char('0'))))) ? 1 : 0);
        return true;
    }
    case BuiltinOp::GDrawGWithMask: {
        out = QVariant::fromValue<qint64>(GraphicsStore::gDrawGWithMask(
            int(I(0)), int(I(1)), int(I(2)), int(I(3)), int(I(4))) ? 1 : 0);
        return true;
    }
    case BuiltinOp::CbgSetG: {
        out = QVariant::fromValue<qint64>(GraphicsStore::cbgSetG(int(I(0)), int(I(1)), int(I(2)), int(I(3))) ? 1 : 0);
        return true;
    }
    case BuiltinOp::CbgSetSprite: {
        const qint64 z = hasArg(node, 3) ? I(3) : 1;
        if (z == 0 || z < std::numeric_limits<int>::min() || z > std::numeric_limits<int>::max())
            throw std::runtime_error("CBGSETSPRITE: invalid depth");
        float matrix[5][5];
        QList<float> coefficients;
        if (hasArg(node, 7) && readColorMatrix(node, 7, storage, gameBaseData, matrix, scope)) {
            for (int row = 0; row < 4; ++row)
                for (int col = 0; col < 5; ++col)
                    coefficients.append(matrix[row][col]);
        }
        const int opacity = hasArg(node, 6) ? int(qBound(qint64{0}, I(6), qint64{255})) : 255;
        out = QVariant::fromValue<qint64>(GraphicsStore::cbgSetSprite(S(0), int(I(1)), int(I(2)),
            int(z), QSize(int(I(4)), int(I(5))), opacity, coefficients) ? 1 : 0);
        return true;
    }
    case BuiltinOp::CbgSetButtonSprite: {
        // CBGSETBUTTONSPRITE <按钮值>, <精灵名>, <选中精灵名>, <x>, <y>, <z>{, <tooltip>}
        out = QVariant::fromValue<qint64>(GraphicsStore::cbgSetButtonSprite(
            I(0), S(1), S(2), int(I(3)), int(I(4)), int(I(5)),
            node.arguments().size() >= 7 ? S(6) : QString()) ? 1 : 0);
        return true;
    }
    case BuiltinOp::CbgSetBmapG: {
        out = QVariant::fromValue<qint64>(GraphicsStore::cbgSetBmapG(int(I(0))) ? 1 : 0);
        return true;
    }
    case BuiltinOp::CbgClear:
        // C# CBGClearMethod：恒返回 1（纯动作）
        GraphicsStore::cbgClear();
        out = QVariant::fromValue<qint64>(1);
        return true;
    case BuiltinOp::CbgClearButton:
        // C# CBGClearButtonMethod：恒返回 1；内部还会顺带清按钮映射
        GraphicsStore::cbgClearButton();
        out = QVariant::fromValue<qint64>(1);
        return true;
    case BuiltinOp::CbgRemoveRange:
        // C# CBGRemoveRangeMethod：清 [zmin,zmax] 的层，**恒返回 1**
        GraphicsStore::cbgRemoveRange(int(I(0)), int(I(1)));
        out = QVariant::fromValue<qint64>(1);
        return true;
    case BuiltinOp::CbgRemoveBmap:
        // C# CBGRemoveBMapMethod：恒返回 1
        GraphicsStore::cbgRemoveBmap();
        out = QVariant::fromValue<qint64>(1);
        return true;
    case BuiltinOp::SpriteAnimeCreate: {
        const QString name = S(0);
        if (name.isEmpty() || GraphicsStore::spriteCreated(name)) {
            out = QVariant::fromValue<qint64>(0);
            return true;
        }
        const qint64 width = I(1), height = I(2);
        if (width < 1 || width > 8192 || height < 1 || height > 8192)
            throw std::runtime_error("SPRITEANIMECREATE: invalid canvas dimensions");
        out = QVariant::fromValue<qint64>(GraphicsStore::spriteAnimeCreate(name, int(width), int(height)) ? 1 : 0);
        return true;
    }
    case BuiltinOp::SpriteAnimeAddFrame: {
        const QString name = S(0);
        int values[8];
        for (int i = 0; i < 8; ++i) {
            const qint64 value = I(i + 1);
            if (value < std::numeric_limits<int>::min() || value > std::numeric_limits<int>::max()) {
                out = QVariant::fromValue<qint64>(0);
                return true;
            }
            values[i] = int(value);
        }
        out = QVariant::fromValue<qint64>(GraphicsStore::spriteAnimeAddFrame(name, values[0], values[1],
            values[2], values[3], values[4], values[5], values[6], values[7]) ? 1 : 0);
        return true;
    }

    // ---------------- 尚未实现求值 ----------------
    case BuiltinOp::None:
        // 未实现的内置函数此前会静默产出 0/空串，表现为「函数恒为 0」而不报错
        // （CSVCSTR / EXISTCSV 就曾如此）。这里明确留痕，便于定位缺口。
        // 同一个名字只报一次（eraTW 里有在内层循环里调用的用例，避免刷屏）。
        if (!m_reportedUnfinished.contains(node.name())) {
            m_reportedUnfinished.insert(node.name());
            qWarning() << QCoreApplication::translate("ExecutionWarnings", "[未完成] 内置函数尚未实现求值（返回 0）:") << node.name();
        }
        break;
    }
    Q_UNUSED(storage);
    Q_UNUSED(gameBaseData);
    Q_UNUSED(V);
    return false;
}


void ExpressionEvaluator::setSaveDirectory(const QString& directory)
{
    m_saveDirectory = directory;
    if (!GamePaths::isContent(directory))
        m_characterDirectory=QDir::cleanPath(directory+QStringLiteral("/../dat"));
    reloadCharacterSnapshots();
}

void ExpressionEvaluator::reloadCharacterSnapshots()
{
    m_characterSnapshots.clear();
    if (m_saveDirectory.isEmpty()) return;
    QStringList paths;
    if (m_fileSystem) {
        paths = m_fileSystem->listFiles(m_characterDirectory, {QStringLiteral(".dat")}, false);
    } else {
        const QDir dir(FileSystem::resolvePathCase(m_characterDirectory));
        const QFileInfoList files = dir.entryInfoList(QDir::Files, QDir::Name);
        for (const QFileInfo& file : files) paths.append(file.absoluteFilePath());
    }
    for (const QString& path : paths) {
        if (!QDir::match(QStringLiteral("chara_*.dat"), QFileInfo(path).fileName())) continue;
        QFile file(path);
        EraBinaryData::Document snapshot;
        if (file.open(QIODevice::ReadOnly) && EraBinaryData::decode(file.readAll(), snapshot) && snapshot.type==EraBinaryData::FileType::Character)
            m_characterSnapshots.insert(QDir::cleanPath(path), std::move(snapshot));
    }
}

QString ExpressionEvaluator::saveFilePath(const QString& fileName) const {
    const QString path = resolveFilePath(GamePaths::join(m_saveDirectory, fileName), true);
    if (!path.isEmpty()) QDir().mkpath(QFileInfo(path).path());
    return path;
}

// LOADTEXT / SAVETEXT 的扩展名白名单（对齐 C# `Config.ValidExtension`）。
// 配置缺省 = {"txt"}（ConfigData.cs:294 的 `new List<string> { "txt" }`）。
QStringList ExpressionEvaluator::validExtensions() const {
    if (m_validExtensionsProvider) {
        const QStringList list = m_validExtensionsProvider();
        if (!list.isEmpty()) return list;
    }
    return QStringList{QStringLiteral("txt")};
}

// 脚本相对路径 -> 游戏目录下的绝对路径（`Utils.GetValidPath`）。
// **空串 = C# 的 null**：绝对路径 / 有根路径 / 解析失败一律拒绝。
QString ExpressionEvaluator::resolveScriptPath(const QString& path) const {
    const QString candidate = erapath::resolveUnderBase(m_baseDirectory, path);
    if (candidate.isEmpty()) return {};
    if (m_scriptPathResolver) return m_scriptPathResolver(path);
    return resolveFilePath(candidate);
}

bool ExpressionEvaluator::assignNodeValue(const execution::Expr& target, VariableStorage* storage,
                                          GameBaseData* gameBaseData, const QVariant& value,
                                          eravar::ScopeId scope)
{
    if (!storage || !value.isValid() || target.kind() != NodeKind::Variable) return false;
    const auto& var = static_cast<const execution::Variable&>(target);
    if (var.readOnly) return false;
    // 单值字符串写的绑定直写（与 tryReadFixedString 对称）：索引装载期已固定、
    // 容器与偏移已绑定、下标在声明形状内时，不构造 ResolvedSlot。
    if (var.isString() && var.fixedOffset && isStringValue(value)
        && storage->tryWriteFixedString(var, scope, flatString(value)))
        return true;
    const auto ids = resolveIndices(var, storage, gameBaseData, scope);
    return storage->writeValue(storage->resolveCell(var, ids, scope, asNumeric(var.valueType())), value);
}

bool ExpressionEvaluator::readColorMatrix(const execution::Call &node, int argNo,
                                          VariableStorage *storage, GameBaseData *gameBaseData,
                                          float out[5][5], eravar::ScopeId scope) {
    // 对齐 C# ReadColormatrix：第 argNo 个实参是 2D/3D 数组变量的一个元素引用
    // （如 `カラーマトリクス:0:0`），以它为左上角读 5x5 个整数并除以 256。
    const execution::Variable* var = argVar(node, argNo);
    if (!var || !storage) return false;
    const QList<int> ids = [&]{
        QList<int> ids;
        ids.reserve(var->indices().size());
        for (int i = 0; i < var->indices().size(); ++i)
            ids.append(static_cast<int>(resolveIndex(*var, i, storage, gameBaseData, scope)));
        return ids;
    }();
    const QString name = storage->resolvedStorageName(var->name(), scope);
    if (var->indices().size() >= 3) {
        const int e1 = ids.value(0), e2 = ids.value(1), e3 = ids.value(2);
        if (e2 < 0 || e3 < 0) return false;
        for (int x = 0; x < 5; ++x)
            for (int y = 0; y < 5; ++y)
                out[x][y] = static_cast<float>(storage->getGlobalInt3DRaw(name, e1, e2 + x, e3 + y)) / 256.0f;
        return true;
    }
    if (var->indices().size() == 2) {
        const int e1 = ids.value(0), e2 = ids.value(1);
        if (e1 < 0 || e2 < 0) return false;
        for (int x = 0; x < 5; ++x)
            for (int y = 0; y < 5; ++y)
                out[x][y] = static_cast<float>(storage->getGlobalInt2DRaw(name, e1 + x, e2 + y)) / 256.0f;
        return true;
    }
    return false;
}

QString ExpressionEvaluator::characterFilePath(const QString& name) const {
    const QString path = resolveFilePath(GamePaths::join(m_characterDirectory,
        QStringLiteral("chara_") + name + QStringLiteral(".dat")), true);
    if (!path.isEmpty()) QDir().mkpath(QFileInfo(path).path());
    return path;
}

// Read checks must not create the character-data directory.
QString ExpressionEvaluator::characterDataPath(const QString& name) const {
    return resolveFilePath(GamePaths::join(m_characterDirectory,
        QStringLiteral("chara_") + name + QStringLiteral(".dat")));
}

void ExpressionEvaluator::setFileSystem(FileSystem* fileSystem) {
    m_fileSystem = fileSystem;
    reloadCharacterSnapshots();
}

QString ExpressionEvaluator::resolveFilePath(const QString& path, bool forWrite) const {
    if (path.isEmpty()) return {};
    if (m_fileSystem)
        return forWrite ? m_fileSystem->pathForWrite(path) : m_fileSystem->resolvePath(path);
    const QString resolved = FileSystem::resolvePathCase(path);
    return forWrite || QFileInfo(resolved).isFile() ? resolved : QString();
}

QString ExpressionEvaluator::resolveScriptWritePath(const QString& path) const {
    // Validate and normalize before the filesystem lookup. Reads can use the
    // injected strict resolver; writes must also permit a previously absent leaf.
    QString candidate = erapath::resolveUnderBase(m_baseDirectory, path);
    if (candidate.isEmpty()) return {};
    if (!erapath::extensionAllowed(validExtensions(), candidate))
        candidate = QFileInfo(candidate).path() + QLatin1Char('/')
                    + QFileInfo(candidate).completeBaseName() + QStringLiteral(".txt");
    return resolveFilePath(candidate, true);
}

void ExpressionEvaluator::recordSavedFile(const QString& path) const {
    if (m_fileSystem) m_fileSystem->recordFile(path);
}
