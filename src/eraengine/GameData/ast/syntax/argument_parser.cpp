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
#include "argument_parser.h"
#include "parse_diagnostic.h"
#include "ast_builder.h"
#include <QCoreApplication>
#include <cmath>
#include <QDoubleValidator>
#include <QLocale>

namespace {

inline bool isSeparator(const Operand& o) {
    return !o.isString && (o.raw == QLatin1String(",") || o.raw == QLatin1String(":"));
}

// 把操作数中的「分隔符」剔除（逗号/冒号）
QList<Operand> nonSeparators(const QList<Operand>& args) {
    QList<Operand> out;
    out.reserve(args.size());
    for (const Operand& a : args) {
        if (!isSeparator(a)) out.append(a);
    }
    return out;
}

void collectExprs(const QList<Operand>& ops, QList<QSharedPointer<ExpressionNode>>& out) {
    for (const Operand& o : ops) {
        if (o.ast) out.append(o.ast);
    }
}

qsizetype occupiedFieldCount(const QList<Operand>& args) {
    qsizetype field = 1;
    qsizetype count = 0;
    for (const Operand& a : args) {
        if (isSeparator(a)) ++field;
        else if (!a.omitted) count = field;
    }
    return count;
}

} // namespace

std::optional<InstructionShape> compoundInstructionShape(InstructionToken token) {
    using Key = InstructionKeyword;
    using Suffix = InstructionSuffix;
    using Shape = InstructionShape;
    using Prefix = InstructionPrefix;
    struct Entry { InstructionToken token; Shape shape; };
    constexpr auto head = [](Key key, Prefix prefix, unsigned variant = 0) {
        InstructionToken value;
        value.keyword = key;
        value.prefix = prefix;
        value.variant = variant;
        return value;
    };
    static constexpr Entry saveLoadAndArray[] = {
        {head(Key::Data, Prefix::Save), {ArgKind::SaveData, 2, -1}},
        {head(Key::Data, Prefix::Load), {ArgKind::IntExpression, 1, 1}},
        {head(Key::Data, Prefix::Reset), {ArgKind::Void, 0, 0}},
        {head(Key::Game, Prefix::Save), {ArgKind::Void, 0, 0}},
        {head(Key::Game, Prefix::Load), {ArgKind::Void, 0, 0}},
        {head(Key::Global, Prefix::Save), {ArgKind::Void, 0, 0}},
        {head(Key::Global, Prefix::Load), {ArgKind::Void, 0, 0}},
        {head(Key::Global, Prefix::Reset), {ArgKind::Void, 0, 0}},
        // SAVEVAR accepts both the C# and EE argument orders.
        {head(Key::Var, Prefix::Save), {ArgKind::SaveData, 2, -1}},
        {head(Key::Var, Prefix::Load), {ArgKind::SaveData, 1, -1}},
        {head(Key::Array, Prefix::Array, unsigned(ArrayKind::Copy)), {ArgKind::ArrayControl, 2, 2}},
        {head(Key::Array, Prefix::Array, unsigned(ArrayKind::Shift)), {ArgKind::ArrayControl, 2, -1}},
        {head(Key::Array, Prefix::Array, unsigned(ArrayKind::Remove)), {ArgKind::ArrayControl, 1, -1}},
        {head(Key::Array, Prefix::Array, unsigned(ArrayKind::Sort)), {ArgKind::ArrayControl, 1, -1}},
    };
    if (token.prefix == Prefix::Save || token.prefix == Prefix::Load || token.prefix == Prefix::Reset
        || token.prefix == Prefix::Array) {
        for (const auto& entry : saveLoadAndArray)
            if (entry.token == token) return entry.shape;
    }
    if (token.isCallList()) return Shape{ArgKind::Void, 0, 0};
    switch (token.keyword) {
    case Key::Call: case Key::Jump:
        if (token.has(Suffix::StringTarget)) return Shape{ArgKind::StrExpression, 1, 1};
        if (token.has(Suffix::Sharp)) return Shape{ArgKind::Expressions, 1, -1};
        break;
    case Key::PrintData: return Shape{ArgKind::PrintData, 0, -1};
    case Key::StrData:
        if (!token.has(Suffix::Newline)) return Shape{ArgKind::VarStr, 0, 1};
        break;
    case Key::PrintButton: return Shape{ArgKind::Button, 2, 3};
    case Key::Html:
        switch (token.mode<HtmlKind>()) {
        case HtmlKind::Print: return Shape{ArgKind::Raw, 1, 2};
        case HtmlKind::Island: return Shape{ArgKind::StrExpression, 1, 1};
        case HtmlKind::IslandClear: return Shape{ArgKind::Void, 0, 0};
        case HtmlKind::TagSplit: return Shape{ArgKind::HtmlSplit, 1, 3};
        }
        break;
    case Key::Input:
        switch (token.mode<InputKind>()) {
        case InputKind::Any: return Shape{ArgKind::Void, 0, 0};
        case InputKind::MouseKey: return Shape{ArgKind::IntExpression, 0, 1};
        case InputKind::Timed:
            // Time and default are required. The forks allow up to six fields.
            return Shape{ArgKind::Expressions, 2, 6};
        case InputKind::Button: // Preserve ONEBINPUT(S)'s open arity.
            return Shape{ArgKind::Expressions, 0, token.has(Suffix::OneInput) ? -1 : 3};
        case InputKind::Normal:
            return Shape{ArgKind::Expressions, 0, token.has(Suffix::String) ? 3 : 4};
        }
        break;
    case Key::Wait:
        switch (token.mode<WaitKind>()) {
        case WaitKind::Timed: return Shape{ArgKind::Expressions, 0, 2};
        case WaitKind::Async: return Shape{ArgKind::IntExpression, 0, 1};
        default: return Shape{ArgKind::Void, 0, 0};
        }
    case Key::Begin:
        if (token.prefix == InstructionPrefix::None) return Shape{ArgKind::Raw, 1, 1};
        break;
    case Key::Tooltip:
        switch (token.mode<TooltipKind>()) {
        case TooltipKind::Color: return Shape{ArgKind::Expressions, 2, 2};
        case TooltipKind::Font: return Shape{ArgKind::StrExpression, 1, 1};
        default: return Shape{ArgKind::IntExpression, 1, 1};
        }
    case Key::Font:
        switch (token.mode<FontKind>()) {
        case FontKind::Name: return Shape{ArgKind::StrExpression, 0, 1};
        case FontKind::Style: return Shape{ArgKind::IntExpression, 0, 1};
        case FontKind::Regular: case FontKind::Bold: case FontKind::Italic:
            return Shape{ArgKind::Void, 0, 0};
        default: break;
        }
        break;
    case Key::Bit: return Shape{ArgKind::Bit, 1, -1};
    case Key::Column: return Shape{ArgKind::Expressions, 0, -1};
    // A compound extension spelling supplies its name, not a new argument
    // grammar. Use the same command spec / fallback as a bare registration.
    case Key::Extension: break;
    default: break;
    }
    return std::nullopt;
}

ArgKind classifyInstructionKind(const LogicalLine& line, int& minArgs, int& maxArgs) {
    if (const auto shape = compoundInstructionShape(line.instructionToken)) {
        minArgs = shape->minArgs;
        maxArgs = shape->maxArgs;
        return shape->kind;
    }
    if (const auto* spec = findInstructionSpec(line.functionName.toStdString())) {
        minArgs = spec->minArgs;
        maxArgs = spec->maxArgs;
        return spec->kind;
    }
    minArgs = 0;
    maxArgs = -1;
    return ArgKind::Raw;
}

void ArgumentParser::build(LogicalLine& line) {
    TypedArgument& arg = line.argument;

    // 幂等：本函数会在「变量类型回填前后」各调用一次，必须先复位状态
    arg.typeOk = true;
    arg.typeError.clear();
    arg.operands.clear();
    arg.params.clear();
    arg.exprs.clear();
    arg.cases.clear();

    // 标签行 / 非指令：无参数
    if (line.kind != LineKind::Instruction) {
        arg.kind = ArgKind::Void;
        return;
    }

    const QString upper = line.functionName;
    // C# SP_REF_ArgumentBuilder rejects REF/REFBYNAME during argument parsing.
    // This does not affect #DIM REF/REFBYNAME parameter declarations.
    if (upper == QLatin1String("REF") || upper == QLatin1String("REFBYNAME")) {
        arg.kind = ArgKind::VarStr;
        arg.typeOk = false;
        arg.typeError = QCoreApplication::translate("ParseDiagnostics", "格式错误");
        return;
    }
    int mn = 0, mx = -1;
    arg.kind = classifyInstructionKind(line, mn, mx);
    arg.minArgs = mn;
    arg.maxArgs = mx;
    if (line.isError && !line.errMes().isEmpty()) {
        const auto html = AstBuilder::htmlPrintInfo(line.instructionToken).mode;
        // These parsers can reject the source before constructing operands.
        // Keep the original reason when this build runs again during finalization.
        if (line.instructionToken.has(InstructionSuffix::Sharp)
            || (line.arguments.isEmpty() && html != AstBuilder::HtmlPrintMode::NotHtml
                && html != AstBuilder::HtmlPrintMode::IslandClear)) {
            arg.typeOk = false;
            arg.typeError = line.errMes();
            return;
        }
    }

    // TIMES 的实数倍率直接存入命令 AST；后续类型回填重建参数时复用数值。
    if (arg.kind == ArgKind::Times) {
        int index = 0;
        for (Operand& operand : line.arguments) {
            if (isSeparator(operand)) continue;
            if (index++ != 1 || operand.isString || operand.realValue) continue;
            QString text = operand.raw.trimmed();
            QLocale locale = QLocale::c();
            locale.setNumberOptions(locale.numberOptions() | QLocale::RejectGroupSeparator);
            QDoubleValidator validator;
            validator.setLocale(locale);
            validator.setNotation(QDoubleValidator::ScientificNotation);
            validator.setDecimals(-1);
            int pos = 0;
            if (validator.validate(text, pos) != QValidator::Acceptable) continue;
            bool valid = false;
            const double value = locale.toDouble(text, &valid);
            if (valid && std::isfinite(value)) operand.realValue = value;
        }
    }
    // Assignment operands already have fixed roles. A raw string RHS can be
    // exactly "," or ":" and is still an operand, not a command separator.
    const QList<Operand> ops = line.assignOperator.isEmpty()
        ? nonSeparators(line.arguments) : line.arguments;
    arg.operands = ops;

    // ---- 归约（按参数族）----
    switch (arg.kind) {
    case ArgKind::Void:
        break;

    case ArgKind::IntExpression:
    case ArgKind::StrExpression:
    case ArgKind::Expression:
    case ArgKind::FormStr:
        if (line.condition) arg.exprs.append(line.condition);
        else collectExprs(ops, arg.exprs);
        break;

    case ArgKind::Call:      // CALL name(args...)
    case ArgKind::CallForm:
    case ArgKind::CallF:
    case ArgKind::ForNext:   // FOR var, start, end[, step]
        arg.params = ops;
        for (int i = 1; i < ops.size(); ++i) {
            if (ops.at(i).ast) arg.exprs.append(ops.at(i).ast);
        }
        break;

    case ArgKind::Case:
        arg.cases = ops;
        collectExprs(ops, arg.exprs);
        break;

    default:
        // Var/VarSet/Swap/Power/Bit/GetInt/VarStr/Expressions/PrintV/Input/Button/
        // SaveData/Split/Color/Times/Bar/ArrayControl/SortChara/HtmlSplit/PrintData/Raw…
        arg.params = ops;
        collectExprs(ops, arg.exprs);
        break;
    }

    // ---- 个数校验 ----
    qsizetype n = 0;
    switch (arg.kind) {
    case ArgKind::Void:
        n = line.arguments.isEmpty() ? 0 : 1;
        break;
    case ArgKind::IntExpression:
    case ArgKind::StrExpression:
    case ArgKind::Expression:
    case ArgKind::FormStr:
        n = line.condition ? 1 : arg.operands.size();
        break;
    case ArgKind::Case:
        n = arg.cases.size();
        break;
    case ArgKind::Call:
    case ArgKind::CallForm:
    case ArgKind::CallF:
    case ArgKind::ForNext:
    case ArgKind::Var:
    case ArgKind::VarSet:
    case ArgKind::Swap:
    case ArgKind::Power:
    case ArgKind::Bit:
    case ArgKind::GetInt:
    case ArgKind::VarStr:
        n = arg.params.size();
        break;
    default:
        n = arg.operands.size();
        break;
    }

    const auto token = line.instructionToken;
    const bool normalInput = token.keyword == InstructionKeyword::Input
        && token.mode<InputKind>() == InputKind::Normal;
    const bool numericNormalInput = normalInput && !token.has(InstructionSuffix::String);
    if (normalInput) {
        // A supplied value counts by position, even if earlier fields were
        // omitted. Empty trailing fields by themselves never increase arity.
        n = qMax(n, occupiedFieldCount(line.arguments));
    }
    const bool isPrintRect = token.keyword == InstructionKeyword::PrintGraphic
        && token.mode<PrintGraphicKind>() == PrintGraphicKind::Rectangle;
    arg.typeError = argumentCountError(upper, n, arg.minArgs, arg.maxArgs);
    if (isPrintRect && (n == 2 || n == 3)) {
        arg.typeError = QCoreApplication::translate("ParseDiagnostics", "%1 参数个数不符（需要 1 或 4 个，实得 %2）")
            .arg(upper).arg(n);
    }
    if (!arg.typeError.isEmpty()) {
        arg.typeOk = false;
        return;
    }
    if (isPrintRect && arg.exprs.size() != n) {
        arg.typeOk = false;
        arg.typeError = QCoreApplication::translate("ParseDiagnostics", "%1 的每个参数都需要整型表达式").arg(upper);
        return;
    }

    // C# SP_COLOR_ArgumentBuilder：颜色只接受一个 RGB 值或三个分量。
    if (arg.typeOk && arg.kind == ArgKind::Color && n == 2) {
        arg.typeOk = false;
        arg.typeError = QCoreApplication::translate("ParseDiagnostics", "%1 需要 1 个 RGB 参数或 3 个颜色分量").arg(upper);
    }

    if (arg.typeOk && arg.kind == ArgKind::Times) {
        if (!ops.at(1).realValue) {
            arg.typeOk = false;
            arg.typeError = QCoreApplication::translate("ParseDiagnostics", "TIMES 的倍率需要有限实数常量：%1").arg(ops.at(1).raw);
        } else if (!ops.first().ast || ops.first().ast->valueType() == OperandType::Str) {
            arg.typeOk = false;
            arg.typeError = QCoreApplication::translate("ParseDiagnostics", "TIMES 的第一个参数需要数值变量");
        }
    }

    // SP_INPUT checks every supplied field, including the unused fourth one.
    if (numericNormalInput) {
        for (const Operand& o : ops) {
            if (!o.omitted && !o.ast) {
                arg.typeOk = false;
                arg.typeError = QCoreApplication::translate("ParseDiagnostics", "%1 的参数缺少装载期 AST：%2")
                    .arg(upper, o.raw);
                return;
            }
        }
    }

    // ---- 表达式可解析性校验（单表达式族）----
    if (arg.typeOk
        && (arg.kind == ArgKind::IntExpression || arg.kind == ArgKind::StrExpression
            || arg.kind == ArgKind::Expression || arg.kind == ArgKind::FormStr
            || line.isFunctionCall)) {
        for (const Operand& o : arg.operands) {
            if (o.raw.trimmed().isEmpty() || o.isString || o.isVariable) continue;
            if (!o.ast) {
                arg.typeOk = false;
                arg.typeError = QCoreApplication::translate("ParseDiagnostics", "%1 的操作数无法解析为表达式：%2").arg(upper, o.raw);
                break;
            }
        }
    }

    if (token.keyword == InstructionKeyword::Array && token.mode<ArrayKind>() == ArrayKind::Copy) {
        for (const auto& operand : ops) {
            if (!operand.ast || operand.ast->valueType() != OperandType::Str) {
                arg.typeOk = false;
                arg.typeError = QCoreApplication::translate("ParseDiagnostics", "ARRAYCOPY 需要两个字符串表达式数组名");
                break;
            }
        }
    }

    const bool columnOptions = token.keyword == InstructionKeyword::DataTable;
    const bool playSound = token.keyword == InstructionKeyword::Audio
        && token.prefix == InstructionPrefix::Play && token.mode<AudioKind>() == AudioKind::Sound;
    if (columnOptions || playSound) {
        for (int i = 0; arg.typeOk && i < ops.size(); ++i) {
            const auto ast = ops[i].ast;
            const auto want = columnOptions ? (i < 2 ? OperandType::Str : OperandType::Unknown)
                                                             : (i == 0 ? OperandType::Str : OperandType::Int);
            if (!ast || (isKnown(want) && isKnown(ast->valueType()) && ast->valueType() != want)) {
                arg.typeOk = false;
                arg.typeError = QCoreApplication::translate("ParseDiagnostics", "%1 的参数缺少 AST 或类型错误").arg(upper);
            }
        }
        if (columnOptions && (line.isError || line.columnDefaults().isEmpty())) {
            arg.typeOk = false;
            arg.typeError = QCoreApplication::translate("ParseDiagnostics", "DT_COLUMN_OPTIONS 需要合法 DEFAULT 选项");
        }
    }

    if (arg.typeOk && (arg.kind == ArgKind::Call || arg.kind == ArgKind::CallForm || arg.kind == ArgKind::CallF)) {
        for (int i = 0; i < ops.size(); ++i) {
            // Static target labels are identities, not evaluated operands.
            if (i == 0 && !line.instructionToken.isFormCallTarget()) continue;
            // 省略实参位（`F(, x)`）没有表达式，但它不是错误。
            if (ops[i].omitted) continue;
            if (!ops[i].ast) {
                arg.typeOk = false;
                arg.typeError = QCoreApplication::translate("ParseDiagnostics", "%1 的参数缺少装载期 AST：%2")
                    .arg(upper, ops[i].raw);
                break;
            }
        }
    }

    // ---- 首参必须是变量的软校验（SP_SET/SP_VAR/BIT_ARG/SP_POWER…）----
    if (arg.typeOk && !arg.params.isEmpty()) {
        const ArgKind k = arg.kind;
        const bool needsVar = (k == ArgKind::Var || k == ArgKind::VarSet || k == ArgKind::Bit
                               || k == ArgKind::Power || k == ArgKind::GetInt || k == ArgKind::VarStr
                               || k == ArgKind::Swap || k == ArgKind::Times || k == ArgKind::SortChara);
        if (needsVar) {
            const Operand& first = arg.params.first();
            if (first.ast && first.ast->kind() != NodeKind::Variable) {
                arg.typeOk = false;
                arg.typeError = QCoreApplication::translate("ParseDiagnostics", "%1 的第一个参数需要装载期变量节点：%2 (%3)").arg(upper, first.raw, line.position.toString());
            }
        }
    }

    // ---- 类型校验（强类型 AST）----
    if (arg.typeOk && !arg.exprs.isEmpty()) {
        const auto requireType = [&](OperandType want, const char* what) {
            for (const auto& e : arg.exprs) {
                if (!e) continue;
                const OperandType t = e->valueType();
                if (isKnown(t) && t != want) {
                    arg.typeOk = false;
                    arg.typeError = QCoreApplication::translate("ParseDiagnostics", "%1 需要%2表达式，实得 %3")
                                        .arg(upper, QString::fromUtf8(what),
                                             QString::fromUtf8(operandTypeName(t)));
                    return;
                }
            }
        };
        if (arg.kind == ArgKind::IntExpression || isPrintRect || numericNormalInput)
            requireType(OperandType::Int, "整型");
        else if (arg.kind == ArgKind::StrExpression) requireType(OperandType::Str, "字符串");
    }
}
