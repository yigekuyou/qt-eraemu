/*
 * emuera - SQL extension registration on the public extension ABI.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include "ExtensionApi/extension_api.h"

void registerSqlExtensions(emuera::extension::Registrar& registrar);
