/*
 * emuera — SK graphics extension registration.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include "ExtensionApi/extension_api.h"

#include <limits>
#include <stdexcept>

namespace SkGraphics {

using emuera::extension::Call;
using emuera::extension::Runtime;

inline qint64 integerArgument(const Call& call, int index, bool optional = false)
{
    const auto& argument = call.arguments.at(index);
    if (optional && argument.omitted) return 0;
    const int type = argument.value.typeId();
    if (type != QMetaType::LongLong && type != QMetaType::Int)
        throw std::runtime_error("SK graphics argument must be an integer");
    return argument.value.toLongLong();
}

inline int checkedInt(const Call& call, int index, int minimum)
{
    const qint64 value = integerArgument(call, index);
    if (value < minimum || value > std::numeric_limits<int>::max())
        throw std::runtime_error("SK polygon integer argument is out of range");
    return static_cast<int>(value);
}

inline bool polygon(const Call& call, Runtime& runtime, QVariant& out, int arity)
{
    if (call.arguments.size() != arity)
        throw std::runtime_error("Invalid SK polygon argument count");
    if (runtime.rendering.textDrawingMode && runtime.rendering.textDrawingMode() != 3)
        throw std::runtime_error("SK polygon commands require SkiaSharp drawing mode");
    const int id = checkedInt(call, 0, 0);
    bool ok = false;
    if (call.name == QLatin1String("G_POLYGON_POINT_ADD")) {
        const int x = checkedInt(call, 1, std::numeric_limits<int>::min());
        const int y = checkedInt(call, 2, std::numeric_limits<int>::min());
        ok = runtime.graphics.polygonPointAdd && runtime.graphics.polygonPointAdd(id, x, y);
    } else if (call.name == QLatin1String("G_POLYGON_POINT_CLEAR")) {
        ok = runtime.graphics.polygonPointClear && runtime.graphics.polygonPointClear(id);
    } else {
        ok = runtime.graphics.drawPolygon
            && runtime.graphics.drawPolygon(id, call.name == QLatin1String("G_POLYGON_FILL"));
    }
    out = QVariant::fromValue<qint64>(ok ? 1 : 0);
    return true;
}

inline bool spriteCreateFromFile(const Call& call, Runtime& runtime, QVariant& out)
{
    const qsizetype count = call.arguments.size();
    if (count != 2 && count != 3 && count != 6)
        throw std::runtime_error("SPRITECREATEFROMFILE requires 2, 3, or 6 arguments");
    if (call.arguments.at(0).value.typeId() != QMetaType::QString
        || call.arguments.at(1).value.typeId() != QMetaType::QString)
        throw std::runtime_error("SPRITECREATEFROMFILE requires a sprite name and file path");

    // The reference has a third argument for paths relative to the process CWD.
    // In the documented six-argument form that same slot is the crop's x coordinate.
    const bool currentDirectoryRelative = count == 3 && integerArgument(call, 2, true) != 0;
    const qint64 x = count == 6 ? integerArgument(call, 2, true) : 0;
    const qint64 y = count == 6 ? integerArgument(call, 3, true) : 0;
    const qint64 width = count == 6 ? integerArgument(call, 4, true) : 0;
    const qint64 height = count == 6 ? integerArgument(call, 5, true) : 0;
    const bool ok = runtime.graphics.spriteCreateFromFile
        && runtime.graphics.spriteCreateFromFile(call.arguments.at(0).value.toString(),
                                                call.arguments.at(1).value.toString(),
                                                currentDirectoryRelative, x, y, width, height);
    out = QVariant::fromValue<qint64>(ok ? 1 : 0);
    return true;
}

} // namespace SkGraphics

inline void registerSkGraphicsExtensions(emuera::extension::Registrar& registrar)
{
    using namespace emuera::extension;
    const auto addPolygon = [&registrar](const QString& name, int arity, const QString& pattern) {
        registrar.registerExpression(name, ValueType::Int, arity, arity,
            [arity](const Call& call, Runtime& runtime, QVariant& out) {
                return SkGraphics::polygon(call, runtime, out, arity);
            }, {pattern, {}});
    };
    // The extension dispatcher also exposes each expression as a RESULT-writing command.
    addPolygon(QStringLiteral("G_POLYGON_POINT_ADD"), 3, QStringLiteral("iii"));
    addPolygon(QStringLiteral("G_POLYGON_POINT_CLEAR"), 1, QStringLiteral("i"));
    addPolygon(QStringLiteral("G_POLYGON_DRAW"), 1, QStringLiteral("i"));
    addPolygon(QStringLiteral("G_POLYGON_FILL"), 1, QStringLiteral("i"));
    registrar.registerCompoundExpression({"CREATE", "SPRITE", "FROMFILE"}, ValueType::Int, 2, 6,
        SkGraphics::spriteCreateFromFile, {QStringLiteral("ssiiii"), {}});
}
