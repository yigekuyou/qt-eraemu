/*
 * emuera - Skia/SK extension family implemented on the public extension ABI.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include "ExtensionApi/extension_api.h"

class ExtensionAstAdapter;

void registerSkExtensions(emuera::extension::Registrar& registrar, ExtensionAstAdapter& ast);
