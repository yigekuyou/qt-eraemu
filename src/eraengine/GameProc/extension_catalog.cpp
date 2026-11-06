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
// extension_catalog.cpp —— 扩展目录（EE + EM/Emuera.NET fork 族）
//
// 这里是整个扩展体系里**唯一**知道「有哪些扩展模块」的地方。两个模块的
// 头文件只在本文件（和它们自己的 .cpp）里出现，注册表/引擎看不到它们。
// ---------------------------------------------------------------------------
#include "extension_catalog.h"

#include "ee_extension.h"       // registerEeExtensions
#include "fork_extension.h"     // registerForkExtensions

void ExtensionCatalog::install(ExtensionRegistry& registry, ExtensionAstAdapter& ast,
                               ExtensionContext& context)
{
    registerEeExtensions(registry, ast, context);
    // EE/FL3.8 的文件装载兼容模式由调用方读取此事实；注册完成后再置位，
    // 避免把声明装配前的半成品状态暴露给加载器。
    context.eeExtensionsInstalled = true;
    registerForkExtensions(registry, context);
}
