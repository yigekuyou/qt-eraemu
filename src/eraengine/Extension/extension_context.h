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

#include <QColor>
#include <QHash>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <QSharedPointer>
#include <functional>
#include <optional>

#include "ast/model/operand_type.h"

// ---------------------------------------------------------------------------
// ExtensionContext —— 扩展的**运行期能力**（唯一通道）
//
// 从 ExtensionRegistry 拆出（原 struct Services，22 个 provider + 2 个裸指针）。
// Unix 原则：「小接口、单一职责、数据通过管道传递」——
//   · 本类**零行为**：只有数据字段，没有注册、没有查表、没有策略；
//   · 扩展实现只拿到 const ExtensionContext&，因此**在类型上就不可能**在
//     运行期登记新名字（此前拿到非 const 的注册类，随时可以 reg()）；
//   · 装配期由引擎逐字段填（ExecutionEngine 填值访问，EraEngine 填内省 /
//     宿主 / 诊断），运行期只读。
//
// 分组按「扩展拿它干什么」而非按引擎模块：值访问 / 引擎内省 / 宿主 / 诊断 /
// 音频。新增能力 = 加一个字段，不改任何注册逻辑。
// ---------------------------------------------------------------------------

namespace emuera::extension { struct Call; struct ImageLayer; struct Runtime; }

class AudioPipelinePool;
namespace execution { class Expr; }
class VariableStorage;

struct ExtensionContext {
    // ---- 值访问（扩展写 RESULT/RESULTS、读存档目录、求值语句实参）--------
    VariableStorage* storage = nullptr;
    std::function<QString()> savDirectory;                        // 存档目录（惰性 provider）
    std::function<QVariant(const execution::Expr*)> evaluateNode;   // 语句形实参求值
    std::function<QVariant(const QString&, QString&)> evaluateExpression; // 动态表达式求值
    std::function<int()> variadicArgumentCount;                   // 当前函数的 VARIADIC 实参数量

    std::function<QVariant(const execution::Expr*)> evaluateDeferredNode;
    std::function<std::optional<QVariant>(const QString&, OperandType,
                                          const QList<const execution::Expr*>&)> invokeUserMethod;

    // ---- 引擎内省（ENUM* / EXISTFUNCTION / GETDOINGFUNCTION …）----------
    std::function<int(const QString&, bool)> functionExists;
    std::function<QString()> doingFunction;
    std::function<QString(int)> displayLine;
    std::function<int(const QString&, const QString&)> csvNoByName;
    std::function<QStringList()> enumFunctionNames;   // 非事件函数名（原样大小写）
    std::function<QStringList()> enumVariableNames;   // 系统变量 + 广域用户变量名
    std::function<QStringList()> enumMacroNames;      // #DEFINE 宏名
    std::function<QString()> exeDir;                      // 相对路径基准（= 游戏目录）
    std::function<QString(const QString&)> resolveScriptPath;
    // 有效目录返回列表（允许为空）；目录不存在或枚举失败返回 nullopt。
    std::function<std::optional<QStringList>(const QString&, const QString&, bool)> enumFiles;
    std::function<int()> fontSize;                    // Config.FontSize（HTML_STRINGLEN）
    std::function<QString()> consoleFontName;

    // ---- 变量名 → 变量（GETVAR/GETVARS/SETVAR/EXISTVAR）------------------
    std::function<QSharedPointer<execution::Expr>(const QString&)> parseVariableReference;
    std::function<int(const QString&)> variableFlags;
    std::function<bool(const QString&)> canParseExpression;
    std::function<OperandType(const QString&)> variableType;
    std::function<bool(const execution::Expr&, const QVariant&)> assignVariable;

    // ---- 宿主（控制台文本框 / 流程状态 / GameBase / 配置）----------------
    std::function<QString()> textboxText;                          // GETTEXTBOX
    std::function<void(const QString&)> setTextbox;                // SETTEXTBOX
    std::function<void(qint64, bool, bool, bool)> setFlowInput;    // FLOWINPUT(S)
    std::function<void(bool, const QString&)> setFlowInputString;
    std::function<int()> animeTimer;
    std::function<void(const QString&)> sequenceInput;
    std::function<void(bool enabled)> setInputMacroEnabled;
    std::function<QString(const QString&)> gameBaseValue;          // UPDATECHECK
    std::function<bool()> forbidUpdateCheck;
    std::function<void(const QString& url, const QString& versionName)> requestUpdateCheck;

    // CALLSHARP host registrations are scoped to this engine.
    using CallSharpMethod = std::function<bool(const emuera::extension::Call&, emuera::extension::Runtime&)>;
    QHash<QString, CallSharpMethod> callSharpMethods;

    // ---- fork_qt：文字前景/背景 ARGB；background=false/true ----
    std::function<void(bool, quint32)> setConsoleArgb;
    std::function<quint32(bool)> consoleArgb; // 未指定文字背景时返回透明黑 0

    // ---- 诊断（扩展内部的 CodeEE 等价物）--------------------------------
    std::function<void(const QString&)> runtimeError;
    std::function<void(const QString&)> unsupportedInstruction; // observe skipped stubs without changing normal runtime policy

    // ---- 渲染（SK/QML 宿主能力）------------------------------------------
    struct Rendering {
        std::function<void(bool)> setBitmapCacheEnabled;
        std::function<bool()> bitmapCacheEnabled;
        std::function<void(const QColor&)> setTextBackground;
        std::function<void()> clearTextBackground;
        std::function<void(int)> setTextDrawingMode;
        std::function<int()> textDrawingMode;
        std::function<void(int, int, int)> setSkiaQuality;
        std::function<int(int)> skiaQuality;
        std::function<void(bool)> setStrictFontFallback;
        std::function<bool()> strictFontFallback;
        std::function<void(const emuera::extension::ImageLayer&)> addImageLayer;
        std::function<void(std::optional<qint64>)> clearImageLayers;
        std::function<bool(qint64)> hasImageLayer;
        std::function<qint64(qint64)> lineY;
        std::function<QList<float>(const execution::Expr&)> readColorMatrix;
    } rendering;

    // ---- SQL provider -----------------------------------------------------
    struct Sql {
        std::function<bool(const QString&, const QString&)> connect;
        std::function<bool(const QString&, const QString&)> openFileConnection;
        std::function<bool(const QString&)> disconnect;
        std::function<void()> closeAll;
        std::function<qint64(const QString&, const QString&)> executeNonQuery;
        std::function<int(const QString&, const QString&)> executeReader;
        std::function<QVariant(const QString&, const QString&)> executeScalar;
        std::function<qint64(const QString&, const QString&, const QList<QVariant>&)> executeParamNonQuery;
        std::function<int(const QString&, const QString&, const QList<QVariant>&)> executeParamReader;
        std::function<QVariant(const QString&, const QString&, const QList<QVariant>&)> executeParamScalar;
        std::function<bool(const QString&, const QString&, const QString&)> importMapXml;
        std::function<bool(const QString&, const QString&, const QString&, const QString&)> importDataTableXml;
        std::function<bool(const QString&, const QString&, const QString&)> exportMapXml;
        std::function<bool(const QString&, const QString&, const QString&, const QString&)> exportDataTableXml;
        std::function<bool(const QString&, const QString&, const QString&, const QString&, const QString&)> importXmlCustom;
        std::function<bool(int)> readerRead;
        std::function<bool(int, int)> readerIsNull;
        std::function<QVariant(int, int)> readerValue;
        std::function<bool(int)> readerClose;
        std::function<QString()> lastError;
    } sql;

    // ---- 音频（扩展能力：C# 原版没有音频）--------------------------------
    // 装配期：扩展登记管线数量、引擎注入播放池；运行期只读。
    struct Audio {
        quint32 soundPipelines = 0;        // SE 管线数（EE：Sound[10]）
        AudioPipelinePool* pool = nullptr; // 播放池（引擎装配后注入）
    } audio;
};
