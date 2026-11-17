// SPDX-License-Identifier: GPL-3.0-or-later
// Qt 移植专有扩展；仅由 ExtensionCatalog 装配。
#pragma once

class ExtensionRegistry;
struct ExtensionContext;

void registerQtExtensions(ExtensionRegistry& registry, const ExtensionContext& context);
