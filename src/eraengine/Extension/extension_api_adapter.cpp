#include "Extension/extension_api_adapter.h"

#include "ast_builder.h"
#include "expression_ast.h"
#include "print_template.h"
#include "variable_storage.h"
#include "audio_pipeline_pool.h"
#include "Extension/extension_save_adapter.h"
#include "file_system_io.h"
#include "Extension/fork_extension.h"
#include "Extension/fork_sk_audio.h"
#include "Extension/fork_support.h"
#include "game_paths.h"
#include "graphics_store.h"

#include <QDir>
#include <QFileInfo>

#include <stdexcept>

namespace {

OperandType internalType(emuera::extension::ValueType type)
{
    switch (type) {
    case emuera::extension::ValueType::Int: return OperandType::Int;
    case emuera::extension::ValueType::Float: return OperandType::Float;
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

QString spriteFilePath(const ExtensionContext& context, QString path, bool currentDirectoryRelative)
{
    if (path.isEmpty()) return {};
    if (GamePaths::isContent(path)) return path;
    path.replace(u'\\', u'/');
    if (QDir::isAbsolutePath(path) || currentDirectoryRelative)
        return QFileInfo(path).absoluteFilePath();

    const QString relative = QDir::cleanPath(path);
    if (relative == QLatin1String("..") || relative.startsWith(QLatin1String("../"))) return {};
    const QString resourcePath = QStringLiteral("resources/") + relative;
    if (context.resolveScriptPath) {
        const QString resolved = context.resolveScriptPath(resourcePath);
        if (!resolved.isEmpty()) return resolved;
    }
    const QString gameDir = context.exeDir ? context.exeDir() : QString();
    if (gameDir.isEmpty() || GamePaths::isContent(gameDir)) return {};
    return FileSystem::resolvePathCase(QDir(gameDir).filePath(resourcePath));
}

emuera::extension::Argument makeArgument(const execution::Argument& operand,
                                         const ExtensionContext& context)
{
    emuera::extension::Argument argument;
    argument.raw = operand.raw;
    argument.omitted = operand.omitted;
    argument.stringLiteral = operand.isString;

    const QSharedPointer<execution::Expr> ast = operand.value;
    if (operand.isString) {
        argument.value = operand.raw;
    } else {
        if (ast && context.evaluateNode) {
            argument.evaluate = [ast, &context] {
                return context.evaluateNode(ast.data());
            };
        }
        const QVariant evaluated = argument.evaluate ? argument.evaluate() : QVariant();
        argument.value = publicValue(evaluated);
    }

    if (ast && ast->kind() == NodeKind::Variable) {
        const auto& variable = static_cast<const execution::Variable&>(*ast);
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

ExtensionRegistry::StatementFn ExtensionApiRegistrar::adaptStatement(Statement implementation)
{
    return [implementation = std::move(implementation), context = &m_context]
        (const execution::Instruction& line, const QList<execution::Argument>&) {
            const emuera::extension::Call call = makeExtensionCall(line, *context);
            emuera::extension::Runtime runtime = makeExtensionRuntime(*context);
            return implementation(call, runtime);
        };
}

void ExtensionApiRegistrar::registerStatement(const QString& name, Statement implementation)
{
    m_registry.reg(name, adaptStatement(std::move(implementation)));
}

bool ExtensionApiRegistrar::registerCompoundStatement(emuera::extension::CompoundHead head,
                                                       Statement implementation)
{
    if (!implementation) return m_registry.regEngineCompound(std::move(head));
    return m_registry.regCompound(std::move(head), adaptStatement(std::move(implementation)));
}

bool ExtensionApiRegistrar::registerCompoundStub(emuera::extension::CompoundHead head)
{
    return m_registry.regCompound(std::move(head));
}

void ExtensionApiRegistrar::registerExpression(
    const QString& name, emuera::extension::ValueType result,
    int minArgs, int maxArgs, Expression implementation,
    emuera::extension::ArgumentShape shape,
    emuera::extension::ResultTypePolicy resultPolicy)
{
    m_registry.regExpr(name, internalType(result), minArgs, maxArgs,
                       adaptExpression(name, maxArgs, std::move(implementation), shape), internalShape(shape),
                       resultPolicy == emuera::extension::ResultTypePolicy::NumericPromotion);
}

bool ExtensionApiRegistrar::registerCompoundExpression(
    emuera::extension::CompoundHead head, emuera::extension::ValueType result,
    int minArgs, int maxArgs, Expression implementation,
    emuera::extension::ArgumentShape shape, emuera::extension::ResultTypePolicy resultPolicy)
{
    if (!implementation) return false;
    const QString name = head.spelling().toUpper();
    return m_registry.regCompoundExpr(std::move(head), internalType(result), minArgs, maxArgs,
                                     adaptExpression(name, maxArgs, std::move(implementation), shape),
                                     internalShape(shape),
                                     resultPolicy == emuera::extension::ResultTypePolicy::NumericPromotion);
}

ExtensionRegistry::ExprFn ExtensionApiRegistrar::adaptExpression(
    QString name, int maxArgs, Expression implementation, const emuera::extension::ArgumentShape& shape)
{
    const qsizetype defaultDeferredFrom = shape.defaultPattern.indexOf(u'~');
    const qsizetype maxArityDeferredFrom = shape.maxArityPattern.isEmpty()
        ? defaultDeferredFrom : shape.maxArityPattern.indexOf(u'~');
    return [name = std::move(name), maxArgs, defaultDeferredFrom, maxArityDeferredFrom,
            implementation = std::move(implementation), context = &m_context]
        (const QList<QVariant>& values, const QList<const execution::Expr*>& nodes,
         QVariant& out) {
            emuera::extension::Call call = makeExtensionExpressionCall(name, values, nodes, *context);
            const qsizetype deferredFrom = call.arguments.size() == maxArgs
                ? maxArityDeferredFrom : defaultDeferredFrom;
            if (deferredFrom >= 0 && context->evaluateDeferredNode) {
                for (qsizetype i = deferredFrom; i < nodes.size(); ++i) {
                    if (const auto* node = nodes.at(i); node && !values.value(i).isValid()) {
                        call.arguments[i].evaluate = [context, node] {
                            return publicValue(context->evaluateDeferredNode(node));
                        };
                    }
                }
            }
            emuera::extension::Runtime runtime = makeExtensionRuntime(*context);
            if (context->invokeUserMethod) {
                runtime.invokeUserMethod = [context, &nodes](const QString& methodName,
                    emuera::extension::ValueType expectedReturn, qsizetype firstArgument) {
                    return context->invokeUserMethod(methodName, internalType(expectedReturn),
                                                     nodes.mid(qMax(qsizetype{0}, firstArgument)));
                };
            }
            return implementation(call, runtime, out);
        };
}

void ExtensionApiRegistrar::registerStub(const QString& name)
{
    m_registry.reg(name);
}

void ExtensionApiRegistrar::registerOpaque(const QString& name)
{
    m_registry.regOpaque(name);
}

void ExtensionApiRegistrar::registerSaveCodec(emuera::extension::SaveCodec codec)
{
    ExtensionSaveAdapter::registerCodec(std::move(codec));
}

emuera::extension::Runtime makeExtensionRuntime(const ExtensionContext& context)
{
    emuera::extension::Runtime runtime;
    runtime.evaluate = [](const emuera::extension::Argument& argument) {
        return publicValue(argument.value);
    };
    runtime.evaluateExpression = context.evaluateExpression;
    runtime.variadicArgumentCount = context.variadicArgumentCount;
    runtime.animeTimer = context.animeTimer;
    runtime.sequenceInput = context.sequenceInput;
    runtime.setInputMacroEnabled = context.setInputMacroEnabled;
    runtime.graphics.polygonPointAdd = GraphicsStore::gPolygonPointAdd;
    runtime.graphics.polygonPointClear = GraphicsStore::gPolygonPointClear;
    runtime.graphics.drawPolygon = [](int id, bool fill) {
        if (!GraphicsStore::gCreated(id)) return false;
        if (!GraphicsStore::gDrawPolygon(id, fill))
            throw std::runtime_error("Polygon has no vertices");
        return true;
    };
    runtime.graphics.spriteCreateFromFile = [&context](const QString& name, const QString& path,
                                                       bool currentDirectoryRelative, qint64 x, qint64 y,
                                                       qint64 width, qint64 height) {
        return GraphicsStore::spriteCreateFromFile(
            name, spriteFilePath(context, path, currentDirectoryRelative), x, y, width, height);
    };
    runtime.assign = [](const emuera::extension::Argument& argument, const QVariant& value) {
        return argument.assign && argument.assign(value);
    };
    runtime.setResult = [&context](const QVariant& value, bool stringResult) {
        if (!context.storage) return;
        if (stringResult) {
            context.storage->setGlobalStr1D(QStringLiteral("RESULTS"), 0,
                                            flatString(value).text, eravar::kGlobalScope);
        } else if (value.typeId() == QMetaType::Double) {
            context.storage->writeFloatByName(QStringLiteral("RESULTF"), {0}, value.toDouble(), eravar::kGlobalScope);
        } else {
            context.storage->setSystemVariable(QStringLiteral("RESULT"), 0,
                                               value.toLongLong());
        }
    };
    runtime.setResultAt = [&context](int index, const QVariant& value, bool stringResult) {
        if (!context.storage || index < 0) return;
        if (stringResult) {
            context.storage->setGlobalStr1D(QStringLiteral("RESULTS"), index,
                                            flatString(value).text, eravar::kGlobalScope);
        } else {
            context.storage->setSystemVariable(QStringLiteral("RESULT"), index,
                                               value.toLongLong());
        }
    };

    runtime.variables.arrayCapacity = [storage = context.storage](const QString& name) {
        return forksupport::arrayCapacity(storage, name);
    };
    runtime.variables.readInt = [storage = context.storage](const QString& name, int index) {
        return storage ? storage->readIntByName(name, {index}, forksupport::currentFrameScope(storage)) : 0;
    };
    runtime.variables.writeInt = [storage = context.storage](const QString& name, int index, qint64 value) {
        forksupport::writeInt(storage, name, index, value);
    };
    runtime.variables.readFloat = [storage = context.storage](const QString& name, int index) {
        return storage ? storage->readFloatByName(name, {index}, forksupport::currentFrameScope(storage)) : 0.0;
    };
    runtime.variables.writeFloat = [storage = context.storage](const QString& name, int index, double value) {
        forksupport::writeFloat(storage, name, index, value);
    };
    runtime.variables.readString = [storage = context.storage](const QString& name, int index) {
        if (!storage || name.isEmpty() || index < 0) return QString();
        return storage->getStringSlot(name, {index},
                                      forksupport::currentFrameScope(storage)).text;
    };
    runtime.variables.writeString = [storage = context.storage](const QString& name, int index, const QString& value) {
        forksupport::writeStr(storage, name, index, value);
    };
    runtime.map.create = [storage = context.storage](const QString& key) {
        return storage && forkmap::create(*storage, key);
    };
    runtime.map.exists = [storage = context.storage](const QString& key) {
        return storage && forkmap::exists(*storage, key);
    };
    runtime.map.release = [storage = context.storage](const QString& key) {
        if (storage) forkmap::release(*storage, key);
    };
    runtime.map.set = [storage = context.storage](const QString& key, const QString& name, const QString& value) {
        return storage && forkmap::set(*storage, key, name, value);
    };
    runtime.map.has = [storage = context.storage](const QString& key, const QString& name) {
        return storage ? forkmap::has(*storage, key, name) : -1;
    };
    runtime.map.remove = [storage = context.storage](const QString& key, const QString& name) {
        return storage ? forkmap::remove(*storage, key, name) : -1;
    };
    runtime.map.clear = [storage = context.storage](const QString& key) {
        return storage ? forkmap::clear(*storage, key) : -1;
    };
    runtime.map.size = [storage = context.storage](const QString& key) {
        return storage ? forkmap::size(*storage, key) : -1;
    };
    runtime.map.get = [storage = context.storage](const QString& key, const QString& name) {
        return storage ? forkmap::get(*storage, key, name) : QString();
    };
    runtime.map.toXml = [storage = context.storage](const QString& key) {
        return storage ? forkmap::toXml(*storage, key) : QString();
    };
    runtime.map.fromXml = [storage = context.storage](const QString& key, const QString& xml) {
        return storage && forkmap::fromXml(*storage, key, xml);
    };
    runtime.map.keys = [storage = context.storage](const QString& key) {
        return storage ? forkmap::keys(*storage, key) : QStringList();
    };

    runtime.variableFlags = context.variableFlags;
    runtime.isFloatVariable = [type = context.variableType](const QString& name) {
        return type && type(name) == OperandType::Float;
    };
    runtime.xml.document = [storage = context.storage](const QString& id, const QString& xml) {
        return storage && forkxml::document(*storage, id, xml);
    };
    runtime.xml.exists = [storage = context.storage](const QString& id) {
        return storage && forkxml::exists(*storage, id);
    };
    runtime.xml.release = [storage = context.storage](const QString& id) {
        return storage && forkxml::release(*storage, id);
    };
    runtime.xml.toString = [storage = context.storage](const QString& id) {
        return storage ? forkxml::toString(*storage, id) : QString();
    };
    runtime.dataTable.create = [storage = context.storage](const QString& name) {
        return storage && forkdt::create(*storage, name);
    };
    runtime.dataTable.exists = [storage = context.storage](const QString& name) {
        return storage && forkdt::exists(*storage, name);
    };
    runtime.dataTable.release = [storage = context.storage](const QString& name) {
        if (storage) forkdt::release(*storage, name);
    };
    runtime.dataTable.clear = [storage = context.storage](const QString& name) {
        return storage ? forkdt::clear(*storage, name) : -1;
    };
    runtime.dataTable.setCase = [storage = context.storage](const QString& name, bool caseSensitive) {
        return storage ? forkdt::setCase(*storage, name, caseSensitive) : -1;
    };
    runtime.dataTable.columnCount = [storage = context.storage](const QString& name) {
        return storage ? forkdt::columnCount(*storage, name) : -1;
    };
    runtime.dataTable.rowCount = [storage = context.storage](const QString& name) {
        return storage ? forkdt::rowCount(*storage, name) : -1;
    };
    runtime.rendering.setBitmapCacheEnabled = context.rendering.setBitmapCacheEnabled;
    runtime.rendering.bitmapCacheEnabled = context.rendering.bitmapCacheEnabled;
    runtime.rendering.setTextBackground = context.rendering.setTextBackground;
    runtime.rendering.clearTextBackground = context.rendering.clearTextBackground;
    runtime.rendering.setTextDrawingMode = context.rendering.setTextDrawingMode;
    runtime.rendering.textDrawingMode = context.rendering.textDrawingMode;
    runtime.rendering.setSkiaQuality = context.rendering.setSkiaQuality;
    runtime.rendering.skiaQuality = context.rendering.skiaQuality;
    runtime.rendering.setStrictFontFallback = context.rendering.setStrictFontFallback;
    runtime.rendering.strictFontFallback = context.rendering.strictFontFallback;
    runtime.rendering.addImageLayer = context.rendering.addImageLayer;
    runtime.rendering.clearImageLayers = context.rendering.clearImageLayers;
    runtime.rendering.hasImageLayer = context.rendering.hasImageLayer;
    runtime.rendering.lineY = context.rendering.lineY;

    runtime.sql.connect = context.sql.connect;
    runtime.sql.openFileConnection = context.sql.openFileConnection;
    runtime.sql.disconnect = context.sql.disconnect;
    runtime.sql.closeAll = context.sql.closeAll;
    runtime.sql.executeNonQuery = context.sql.executeNonQuery;
    runtime.sql.executeReader = context.sql.executeReader;
    runtime.sql.executeScalar = context.sql.executeScalar;
    runtime.sql.executeParamNonQuery = context.sql.executeParamNonQuery;
    runtime.sql.executeParamReader = context.sql.executeParamReader;
    runtime.sql.executeParamScalar = context.sql.executeParamScalar;
    runtime.sql.importMapXml = context.sql.importMapXml;
    runtime.sql.importDataTableXml = context.sql.importDataTableXml;
    runtime.sql.exportMapXml = context.sql.exportMapXml;
    runtime.sql.exportDataTableXml = context.sql.exportDataTableXml;
    runtime.sql.importXmlCustom = context.sql.importXmlCustom;
    runtime.sql.readerRead = context.sql.readerRead;
    runtime.sql.readerIsNull = context.sql.readerIsNull;
    runtime.sql.readerValue = context.sql.readerValue;
    runtime.sql.readerClose = context.sql.readerClose;
    runtime.sql.lastError = context.sql.lastError;

    runtime.saveDirectory = context.savDirectory;
    runtime.functionExists = context.functionExists;
    runtime.currentFunction = context.doingFunction;
    runtime.csvNoByName = context.csvNoByName;
    runtime.displayLine = context.displayLine;
    runtime.functionNames = context.enumFunctionNames;
    runtime.variableNames = context.enumVariableNames;
    runtime.macroNames = context.enumMacroNames;
    runtime.executableDirectory = context.exeDir;
    runtime.resolveScriptPath = context.resolveScriptPath;
    runtime.enumerateFiles = context.enumFiles;
    runtime.fontSize = context.fontSize;
    runtime.consoleFontName = context.consoleFontName;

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
    runtime.audio.playBgm = [&context](const QString& source) {
        if (context.audio.pool) context.audio.pool->playBgm(source);
    };
    runtime.audio.playSound = [&context](const QString& source, int repeat) {
        if (context.audio.pool) context.audio.pool->playSound(source, repeat);
    };
    runtime.audio.stopBgm = [&context] {
        if (context.audio.pool) context.audio.pool->stopBgm();
    };
    runtime.audio.stopSounds = [&context] {
        if (context.audio.pool) context.audio.pool->stopSounds();
    };
    runtime.audio.setBgmVolume = [&context](int volume) {
        if (context.audio.pool) context.audio.pool->setBgmVolume(volume);
    };
    runtime.audio.setSoundVolume = [&context](int volume) {
        if (context.audio.pool) context.audio.pool->setSoundVolume(volume);
    };
    runtime.audio.sourceExists = [&context](const QString& source) {
        return context.audio.pool && context.audio.pool->sourceExists(source);
    };
    runtime.audio.controlSound = [&context](int channel, int action, int speed, bool preservePitch) {
        return context.audio.pool ? context.audio.pool->controlSound(channel, action, speed, preservePitch) : -1;
    };
    runtime.audio.controlBgm = [&context](int action, int speed, bool preservePitch) {
        return context.audio.pool ? context.audio.pool->controlBgm(action, speed, preservePitch) : -1;
    };
    runtime.audio.channelInfo = [&context](int channel, int infoType) {
        return context.audio.pool ? context.audio.pool->channelInfo(channel, infoType) : -1;
    };
    runtime.audio.isPlayingSound = [&context](int channel) {
        return context.audio.pool ? context.audio.pool->isPlayingSound(channel) : -1;
    };
    runtime.audio.isPlayingBgm = [&context] {
        return context.audio.pool ? context.audio.pool->isPlayingBgm() : 0;
    };
    runtime.audio.skCommand = [&context](SkAudio::Command command, const QList<QVariant>& args) {
        return context.audio.pool ? context.audio.pool->skCommand(command, args) : SkAudio::unavailable(command);
    };
    return runtime;
}

emuera::extension::Call makeExtensionCall(const execution::Instruction& line,
                                          const ExtensionContext& context)
{
    emuera::extension::Call call;
    call.name = line.functionName;
    call.head = AstBuilder::extensionCompound(call.name);
    call.source = line.raw;
    call.location = line.position.toString();
    call.arguments.reserve(line.arguments.size());
    const bool imageLayer = call.head && call.head->base == QLatin1String("IMAGELAYER")
                          && call.head->prefix == QLatin1String("SET");
    for (qsizetype i = 0; i < line.arguments.size(); ++i) {
        const execution::Argument& operand = line.arguments.at(i);
        if (imageLayer && i == 7) {
            emuera::extension::Argument reference;
            reference.omitted = operand.omitted;
            if (operand.value && !operand.omitted && context.rendering.readColorMatrix) {
                reference.readColorMatrix = [ast = operand.value, &context] {
                    return context.rendering.readColorMatrix(*ast);
                };
            }
            call.arguments.append(std::move(reference));
        } else {
            call.arguments.append(makeArgument(operand, context));
        }
    }
    return call;
}

emuera::extension::Call makeExtensionExpressionCall(
    const QString& name, const QList<QVariant>& values,
    const QList<const execution::Expr*>& nodes, const ExtensionContext& context)
{
    emuera::extension::Call call;
    call.name = name;
    call.head = AstBuilder::extensionCompound(name);
    call.arguments.reserve(qMax(values.size(), nodes.size()));
    const int count = qMax(values.size(), nodes.size());
    for (int i = 0; i < count; ++i) {
        emuera::extension::Argument argument;
        argument.value = publicValue(values.value(i));
        argument.omitted = !argument.value.isValid() && !nodes.value(i);
        const execution::Expr* node = nodes.value(i);
        if (node && node->kind() == NodeKind::Variable) {
            const auto& variable = static_cast<const execution::Variable&>(*node);
            argument.referenceName = variable.name();
            argument.assign = [node, &context](const QVariant& value) {
                return context.assignVariable && context.assignVariable(*node, value);
            };
        }
        call.arguments.append(std::move(argument));
    }
    return call;
}
