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
#pragma once

#include "Extension/extension_ast_adapter.h"
#include "Extension/extension_context.h"
#include "Extension/extension_registry.h"

// ---------------------------------------------------------------------------
// ExtensionCatalog —— 「装哪些扩展」的唯一装配点
//
// 拆分之六（原来这份知识藏在 ExtensionRegistry 的构造函数里：注册类为了
// 当「唯一装入点」，在头文件底部 #include 了 ee_extension.h —— 注册表反向
// 依赖扩展，这是循环依赖的根源）。
//
// 现在：注册表不装任何扩展，本类显式装入 EE + EM/Emuera.NET fork 族 + fork_qt。
// 「默认全启用」从**构造函数副作用**变成一次可读、可测、可替换的装配调用。
// ---------------------------------------------------------------------------
class ExtensionCatalog {
public:
    // 幂等性由 Registry 的 first-wins 保证；重复安装不会重复生效。
    static void install(ExtensionRegistry& registry, ExtensionAstAdapter& ast,
                        ExtensionContext& context);
};
