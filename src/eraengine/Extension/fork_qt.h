// SPDX-License-Identifier: GPL-3.0-or-later
// Qt 移植专有扩展的公共注册入口。
#pragma once

#include "ExtensionApi/extension_api.h"

void registerQtExtensions(emuera::extension::Registrar& registry,
                          emuera::extension::Runtime& runtime);
