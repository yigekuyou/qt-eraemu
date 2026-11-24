#pragma once

#include "ExtensionApi/extension_api.h"
#include "extension_context.h"
#include "extension_registry.h"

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
    void importLegacy(ExtensionRegistry& legacy);

private:
    ExtensionRegistry::StatementFn adaptStatement(Statement implementation);
    ExtensionRegistry& m_registry;
    ExtensionContext& m_context;
};

emuera::extension::Runtime makeExtensionRuntime(const ExtensionContext& context);

emuera::extension::Call makeExtensionCall(const LogicalLine& line,
                                          const ExtensionContext& context);

emuera::extension::Call makeExtensionExpressionCall(
    const QString& name, const QList<QVariant>& values,
    const QList<const ExpressionNode*>& nodes, const ExtensionContext& context);
