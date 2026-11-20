#include "extension_api_adapter.h"

#include "expression_ast.h"
#include "print_template.h"
#include "variable_storage.h"
#include "audio_pipeline_pool.h"
#include "extension_save_adapter.h"

namespace {

OperandType internalType(emuera::extension::ValueType type)
{
    switch (type) {
    case emuera::extension::ValueType::Int: return OperandType::Int;
    case emuera::extension::ValueType::Str: return OperandType::Str;
    case emuera::extension::ValueType::Unknown: break;
    }
    return OperandType::Unknown;
}

ExtensionArgPatterns internalShape(const emuera::extension::ArgumentShape& shape)
{
    return {shape.defaultPattern.toStdString(), shape.maxArityPattern.toStdString()};
}

QVariant publicValue(const QVariant& value)
{
    return isStringValue(value) ? QVariant(stringText(value)) : value;
}

emuera::extension::Argument makeArgument(const Operand& operand,
                                         const ExtensionContext& context)
{
    emuera::extension::Argument argument;
    argument.raw = operand.raw;
    argument.omitted = operand.omitted;
    argument.stringLiteral = operand.isString;

    const QSharedPointer<ExpressionNode> ast = operand.ast;
    argument.evaluate = [ast, &context] {
        if (!ast || !context.evaluateNode) return QVariant();
        return context.evaluateNode(ast.data());
    };
    const QVariant evaluated = argument.evaluate();
    argument.value = publicValue(evaluated);

    if (ast && ast->kind() == NodeKind::Variable) {
        const auto& variable = static_cast<const VariableNode&>(*ast);
        argument.referenceName = variable.name();
        argument.assign = [ast, &context](const QVariant& value) {
            return context.assignVariable && context.assignVariable(*ast, value);
        };
    }
    return argument;
}

} // namespace

ExtensionApiRegistrar::ExtensionApiRegistrar(ExtensionRegistry& registry,
                                             ExtensionContext& context)
    : m_registry(registry), m_context(context)
{
}

void ExtensionApiRegistrar::registerStatement(const QString& name,
                                              Statement implementation)
{
    m_registry.reg(name,
        [implementation = std::move(implementation), context = &m_context]
        (const LogicalLine& line, const QList<Operand>&) {
            const emuera::extension::Call call = makeExtensionCall(line, *context);
            emuera::extension::Runtime runtime = makeExtensionRuntime(*context);
            return implementation(call, runtime);
        });
}

void ExtensionApiRegistrar::registerExpression(
    const QString& name, emuera::extension::ValueType result,
    int minArgs, int maxArgs, Expression implementation,
    emuera::extension::ArgumentShape shape)
{
    m_registry.regExpr(name, internalType(result), minArgs, maxArgs,
        [name, implementation = std::move(implementation), context = &m_context]
        (const QList<QVariant>& values, const QList<const ExpressionNode*>& nodes,
         QVariant& out) {
            const emuera::extension::Call call =
                makeExtensionExpressionCall(name, values, nodes, *context);
            emuera::extension::Runtime runtime = makeExtensionRuntime(*context);
            return implementation(call, runtime, out);
        }, internalShape(shape));
}

void ExtensionApiRegistrar::registerStub(const QString& name)
{
    m_registry.reg(name);
}

void ExtensionApiRegistrar::registerSaveCodec(emuera::extension::SaveCodec codec)
{
    ExtensionSaveAdapter::registerCodec(std::move(codec));
}

void ExtensionApiRegistrar::importLegacy(ExtensionRegistry& legacy)
{
    for (const QString& name : legacy.statementNames()) {
        if (legacy.isStub(name)) {
            m_registry.reg(name);
            continue;
        }
        if (const auto* fn = legacy.findStatement(name)) m_registry.reg(name, *fn);
    }
    for (const QString& name : legacy.expressionNames()) {
        const auto* fn = legacy.findExpression(name);
        const auto* spec = findExtensionFunction(name.toStdString());
        if (!fn || !spec) continue;
        m_registry.regExpr(name, spec->ret, spec->minArgs, spec->maxArgs, *fn,
                           {spec->argPattern, spec->maxArityPattern});
    }
}

emuera::extension::Runtime makeExtensionRuntime(const ExtensionContext& context)
{
    emuera::extension::Runtime runtime;
    runtime.evaluate = [](const emuera::extension::Argument& argument) {
        return argument.evaluate ? publicValue(argument.evaluate()) : argument.value;
    };
    runtime.assign = [](const emuera::extension::Argument& argument, const QVariant& value) {
        return argument.assign && argument.assign(value);
    };
    runtime.setResult = [&context](const QVariant& value, bool stringResult) {
        if (!context.storage) return;
        if (stringResult) {
            context.storage->setGlobalStr1D(QStringLiteral("RESULTS"), 0,
                                            flatString(value).text, eravar::kGlobalScope);
        } else {
            context.storage->setSystemVariable(QStringLiteral("RESULT"), 0,
                                               value.toLongLong());
        }
    };

    runtime.saveDirectory = context.savDirectory;
    runtime.functionExists = context.functionExists;
    runtime.currentFunction = context.doingFunction;
    runtime.displayLine = context.displayLine;
    runtime.functionNames = context.enumFunctionNames;
    runtime.variableNames = context.enumVariableNames;
    runtime.macroNames = context.enumMacroNames;
    runtime.executableDirectory = context.exeDir;
    runtime.resolveScriptPath = context.resolveScriptPath;
    runtime.enumerateFiles = context.enumFiles;
    runtime.fontSize = context.fontSize;

    runtime.textBox = context.textboxText;
    runtime.setTextBox = context.setTextbox;
    runtime.setFlowInput = context.setFlowInput;
    runtime.setFlowInputString = context.setFlowInputString;
    runtime.gameBaseValue = context.gameBaseValue;
    runtime.forbidUpdateCheck = context.forbidUpdateCheck;

    runtime.setConsoleArgb = context.setConsoleArgb;
    runtime.consoleArgb = context.consoleArgb;
    runtime.runtimeError = context.runtimeError;
    runtime.unsupportedInstruction = context.unsupportedInstruction;

    runtime.audio.soundPipelines = context.audio.soundPipelines;
    if (context.audio.pool) {
        AudioPipelinePool* pool = context.audio.pool;
        runtime.audio.playBgm = [pool](const QString& source) { pool->playBgm(source); };
        runtime.audio.playSound = [pool](const QString& source, int repeat) {
            pool->playSound(source, repeat);
        };
        runtime.audio.stopBgm = [pool] { pool->stopBgm(); };
        runtime.audio.stopSounds = [pool] { pool->stopSounds(); };
        runtime.audio.setBgmVolume = [pool](int volume) { pool->setBgmVolume(volume); };
        runtime.audio.setSoundVolume = [pool](int volume) { pool->setSoundVolume(volume); };
        runtime.audio.sourceExists = [pool](const QString& source) {
            return pool->sourceExists(source);
        };
    }
    return runtime;
}

emuera::extension::Call makeExtensionCall(const LogicalLine& line,
                                          const ExtensionContext& context)
{
    emuera::extension::Call call;
    call.name = line.functionName;
    call.source = line.raw;
    call.location = line.position.toString();
    call.arguments.reserve(line.arguments.size());
    for (const Operand& operand : line.arguments)
        call.arguments.append(makeArgument(operand, context));
    return call;
}

emuera::extension::Call makeExtensionExpressionCall(
    const QString& name, const QList<QVariant>& values,
    const QList<const ExpressionNode*>& nodes, const ExtensionContext& context)
{
    emuera::extension::Call call;
    call.name = name;
    call.arguments.reserve(qMax(values.size(), nodes.size()));
    const int count = qMax(values.size(), nodes.size());
    for (int i = 0; i < count; ++i) {
        emuera::extension::Argument argument;
        argument.value = values.value(i);
        const ExpressionNode* node = nodes.value(i);
        if (node && node->kind() == NodeKind::Variable) {
            const auto& variable = static_cast<const VariableNode&>(*node);
            argument.referenceName = variable.name();
            argument.assign = [node, &context](const QVariant& value) {
                return context.assignVariable && context.assignVariable(*node, value);
            };
        }
        call.arguments.append(std::move(argument));
    }
    return call;
}
