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
// ---------------------------------------------------------------------------
// extension_catalog.cpp —— 扩展目录（EE + EM/Emuera.NET fork 族 + fork_qt）
//
// 这里是整个扩展体系里**唯一**知道「有哪些扩展模块」的地方。扩展模块的
// 头文件只在本文件（和它们自己的 .cpp）里出现，注册表/引擎看不到它们。
// ---------------------------------------------------------------------------
#include "extension_catalog.h"
#include "extension_api_adapter.h"
#include "extension_save_adapter.h"

#include "ee_extension.h"       // registerEeExtensions
#include "fork_extension.h"     // registerForkExtensions
#include "fork_qt.h"
#include "fork_sk.h"
#include "fork_sql.h"

void ExtensionCatalog::install(ExtensionRegistry& registry, ExtensionAstAdapter& ast,
                               ExtensionContext& context)
{
    emuera::extension::Runtime runtime = makeExtensionRuntime(context);
    ExtensionApiRegistrar publicRegistry(registry, context);
    // Host-side compatibility declarations for EE. The extension callbacks only use Registrar/Runtime.
    for (const QString& base : {QStringLiteral("DAY"), QStringLiteral("TIME"), QStringLiteral("MONEY")}) {
        ast.declareVariable(base + u"NAME", OperandType::Str, 1000);
        ast.declareNameTable(base, base + u".CSV");
    }
    // EE GraphicsClearMethod also accepts a six-argument rectangular clear.
    ast.widenCoreArgs(QStringLiteral("GCLEAR"), 2, 6);
    registerEeExtensions(publicRegistry, runtime);
    registerMapExtensions(publicRegistry);
    registerEnumExtensions(publicRegistry);
    forkem::registerBasicForkExtensions(publicRegistry);
    ast.declareVariable(emuera::extension::typedSpelling(QStringLiteral("RESULT"), emuera::extension::ValueType::Float),
                        OperandType::Float);
    registerSkExtensions(publicRegistry);
    registerSqlExtensions(publicRegistry);
    forkxml::registerBasicXmlExtensions(publicRegistry);
    forkdt::registerBasicDataTableExtensions(publicRegistry);
    registerCallSharpExtension(registry, context);
    context.audio.soundPipelines = runtime.audio.soundPipelines;

    ExtensionRegistry legacy(ast);
    registerForkExtensions(legacy, context);
    publicRegistry.importLegacy(legacy);
    registerQtExtensions(publicRegistry, runtime);
    ExtensionSaveAdapter::installDefaultCodecs();
}
