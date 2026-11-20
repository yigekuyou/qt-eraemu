/*
 * emuera —— Emuera（ERB 脚本引擎）的 Qt6 + QML/C++ 移植
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include <QList>
#include <QString>

#include "GameData/era_binary_data.h"
#include "ExtensionApi/extension_api.h"

class VariableConfig;
class VariableStorage;

class ExtensionSaveAdapter {
public:
    static void registerCodec(emuera::extension::SaveCodec codec);
    static void clearCodecs();
    static void installDefaultCodecs();

    static QList<EraBinaryData::Extension> capture(
        const VariableStorage& owner, const VariableConfig& config,
        EraBinaryData::FileType type);

    enum class ResetGroup { Save, Global, Static };
    static void clear(VariableStorage& owner, const VariableConfig& config,
                      ResetGroup group);
    static bool validate(const QList<EraBinaryData::Extension>& extensions);
    static bool restore(VariableStorage& owner,
                        const QList<EraBinaryData::Extension>& extensions);
};

// Registers the built-in MAP/XML/DataTable codecs through the public registrar.
// Their object stores remain private to the engine implementation.
void registerExtensionSaveCodecs(emuera::extension::Registrar& registrar);
