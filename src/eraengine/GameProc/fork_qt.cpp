// SPDX-License-Identifier: GPL-3.0-or-later
// fork_qt —— Qt 移植专有的 ARGB 文字颜色扩展。
// SETCOLORARGB / SETBGCOLORARGB：一个 0xAARRGGBB 或四个 A,R,G,B（0..255）。
// GETCOLORARGB() / GETBGCOLORARGB()：无符号 32 位色值，以 ERB int64 返回。
#include "fork_qt.h"

#include <stdexcept>

#include "extension_context.h"
#include "extension_registry.h"
#include "print_template.h"

namespace {
qint64 integer(const QVariant& value) {
    if (!value.isValid() || isStringValue(value))
        throw std::runtime_error("ARGB color arguments must be integer expressions");
    bool ok = false;
    const qint64 result = value.toLongLong(&ok);
    if (!ok) throw std::runtime_error("Invalid ARGB integer");
    return result;
}

quint32 argb(const QList<QVariant>& values) {
    if (values.size() == 1) {
        const qint64 packed = integer(values.first());
        if (packed < 0 || packed > 0xffffffffLL)
            throw std::runtime_error("ARGB color must be in 0..0xFFFFFFFF");
        return static_cast<quint32>(packed);
    }
    if (values.size() != 4)
        throw std::runtime_error("ARGB color requires one packed value or four A,R,G,B components");
    quint32 result = 0;
    for (const QVariant& value : values) {
        const qint64 component = integer(value);
        if (component < 0 || component > 255)
            throw std::runtime_error("ARGB components must be in 0..255");
        result = (result << 8) | static_cast<quint32>(component);
    }
    return result;
}
} // namespace

void registerQtExtensions(ExtensionRegistry& registry, const ExtensionContext& context) {
    for (const bool background : {false, true}) {
        const QString setter = background ? QStringLiteral("SETBGCOLORARGB") : QStringLiteral("SETCOLORARGB");
        registry.reg(setter, [&context, background](const LogicalLine& line, const QList<Operand>& args) {
            try {
                QList<QVariant> values;
                bool fieldEmpty = true;
                for (const Operand& operand : args) {
                    if (!operand.isString && operand.raw == QLatin1String(",")) {
                        if (fieldEmpty) throw std::runtime_error("ARGB component cannot be omitted");
                        fieldEmpty = true;
                        continue;
                    }
                    if (operand.omitted || !operand.ast || !context.evaluateNode)
                        throw std::runtime_error("ARGB argument requires a load-time expression AST");
                    values.append(context.evaluateNode(operand.ast.get()));
                    fieldEmpty = false;
                }
                if (fieldEmpty && !args.isEmpty()) throw std::runtime_error("ARGB component cannot be omitted");
                const quint32 value = argb(values);
                if (!context.setConsoleArgb)
                    throw std::runtime_error("ARGB console service unavailable");
                context.setConsoleArgb(background, value);
            } catch (const std::exception& error) {
                const QString message = line.functionName + QStringLiteral(" (")
                    + line.position.toString() + QStringLiteral("): ") + QString::fromUtf8(error.what());
                throw std::runtime_error(message.toStdString());
            }
            return true;
        });
        const QString getter = background ? QStringLiteral("GETBGCOLORARGB") : QStringLiteral("GETCOLORARGB");
        registry.regExpr(getter, OperandType::Int, 0, 0,
            [&context, background](const QList<QVariant>& args, const QList<const ExpressionNode*>&, QVariant& out) {
                if (!args.isEmpty()) throw std::runtime_error("ARGB color getter takes no arguments");
                if (!context.consoleArgb) throw std::runtime_error("ARGB console service unavailable");
                out = QVariant::fromValue<qint64>(context.consoleArgb(background));
                return true;
            });
    }
}
