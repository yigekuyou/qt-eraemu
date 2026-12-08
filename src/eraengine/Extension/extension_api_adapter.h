#pragma once

#include "Extension/extension_api.h"
#include "Extension/extension_context.h"
#include "Extension/extension_registry.h"

// Internal bridge for the public extension ABI.  It is the only place where
// public Call/Runtime values are translated to AST-backed engine objects.
class ExtensionApiRegistrar final : public emuera::extension::Registrar {
public:
    ExtensionApiRegistrar(ExtensionRegistry& registry,
                          ExtensionContext& context);

    void registerStatement(const QString& name, Statement implementation) override;
    void registerExpression(const QString& name, emuera::extension::ValueType result,
                            int minArgs, int maxArgs, Expression implementation,
                            emuera::extension::ArgumentShape shape = {},
                            emuera::extension::ResultTypePolicy resultPolicy =
                                emuera::extension::ResultTypePolicy::Fixed) override;
    void registerStub(const QString& name) override;
    void registerOpaque(const QString& name) override;
    void registerSaveCodec(emuera::extension::SaveCodec codec) override;
    bool registerCompoundStatement(emuera::extension::CompoundHead head, Statement implementation) override;
    bool registerCompoundStub(emuera::extension::CompoundHead head) override;
    bool registerCompoundExpression(emuera::extension::CompoundHead head,
                                    emuera::extension::ValueType result, int minArgs, int maxArgs,
                                    Expression implementation, emuera::extension::ArgumentShape shape = {},
                                    emuera::extension::ResultTypePolicy resultPolicy =
                                        emuera::extension::ResultTypePolicy::Fixed) override;

private:
    ExtensionRegistry::StatementFn adaptStatement(Statement implementation);
    ExtensionRegistry::ExprFn adaptExpression(QString name, int maxArgs, Expression implementation,
                                              const emuera::extension::ArgumentShape& shape);
    ExtensionRegistry& m_registry;
    ExtensionContext& m_context;
};

emuera::extension::Runtime makeExtensionRuntime(const ExtensionContext& context);

emuera::extension::Call makeExtensionCall(const execution::Instruction& line,
                                          const ExtensionContext& context);

emuera::extension::Call makeExtensionExpressionCall(
    const QString& name, const QList<QVariant>& values,
    const QList<const execution::Expr*>& nodes, const ExtensionContext& context);
