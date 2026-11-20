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

#include <QString>

#include "ExtensionApi/extension_api.h"

class ExtensionAstAdapter;   // 前置声明（解析期声明注入）

// ---------------------------------------------------------------------------
// EE 扩展（单独一个头文件 = 扩展函数）
//
// **只在 ExtensionCatalog 里被装入**（extension_catalog.cpp）—— 引擎/解析层
// 看不到本头文件；EE 名单只存在于本模块与目录装配点两处。
//
// 实现全部在 ee_extension.h/cpp，只调三个窄接口：
//   · ext.reg / ext.reg(name, 实现) / ext.regExpr(...) —— 函数表（名字+实现）
//   · ast.declareVariable / declareNameTable / widenCoreArgs —— 解析期声明
//   · ctx.xxx —— 运行期能力（存储 / 内省 / 宿主 / 音频），**只读**
// 复杂度（fail-fast / first-wins / 留痕跳过桩 / 声明注入）由那三个组件各自承担；
// 扩展侧不再持有注册表，因此运行期**不可能**再登记新名字。
//
// 名单（test/data/emuera_ee_cmds.txt 已转移到扩展）：
//   · EE 存档系：CHKVARDATA / CHKGLOBALDATA / FIND_VARDATA —— **真实现**
//     （ee_extension.cpp，对齐 C# CheckdataStrMethod / CheckdataMethod /
//     FindFilesMethod）；
//   · EE 式中函数：EXISTFUNCTION / GETDOINGFUNCTION / GETDISPLAYLINE ——
//     **真实现**（regExpr 登记；形态声明经 ExtensionAstAdapter 注入，求值经
//     ExpressionEvaluator 的 BuiltinOp::Extension 回调转回分派器）；
//   · EE 扩展命令：test/data/emuera_ee_cmds.txt（C# 权威源码导出）——
//     「留痕一次 + 跳过」桩（待补全；运行期按**未实现**告警一次，不再静默）；
//   · EE 扩展**系统变量**（fork 专有 CSV 变量）：DAYNAME / TIMENAME /
//     MONEYNAME 及 DAY/TIME/MONEY 的名表映射（ast.declareVariable / declareNameTable）——
//     对齐 EmueraEM+EE readme「DAY、TIME、MONEY に CSV を適用可能に」。
//     （原版 Emuera 无这些变量；本移植此前写死进核心三处，现移到扩展。）
//   · 音频（C# 原版没有）：PLAYBGM / PLAYSOUND / STOPBGM / STOPSOUND /
//     SETBGMVOLUME / SETSOUNDVOLUME（语句）+ EXISTSOUND（式中函数）—— **真实现**
//     （经 ctx.audio 登记维护数量；C++ 的 AudioPipelinePool 是控制端，
//     QML AudioPlayers 按数量维护播放器真正出声）。
//   · EM 私家版拡張（グラフィック系）：GCLEAR 的 6 参形态
//     `GCLEAR id, cARGB, x, y, w, h`（对齐 EE `GraphicsClearMethod` 的
//     `argumentTypeArrayEx` 2/6 参）—— 经 ast.widenCoreArgs 只放宽核心命令的
//     实参个数区间（核心命令不能被扩展覆盖），求值在核心 GClear 分派处。
// PUTFORM / FIND_CHARADATA 属核心（BuiltInFunctionCode.cs 枚举内），
// 不在此登记 —— 扩展不得覆盖核心（Registry 的 fail-fast 拒绝）。
//
// 后续扩展：往 ee_extension.cpp 加 reg("名字") / reg("名字", 实现) /
// regExpr("名字", 返回类型, 最小参, 最大参, 实现) —— 不动核心代码。
// ---------------------------------------------------------------------------

// EE 扩展登记入口（定义在 ee_extension.cpp；只由 ExtensionCatalog::install 调用）
void registerEeExtensions(emuera::extension::Registrar& registrar,
                          emuera::extension::Runtime& runtime,
                          ExtensionAstAdapter& ast);
