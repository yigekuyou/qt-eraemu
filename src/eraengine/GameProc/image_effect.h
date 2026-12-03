/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef ERAENGINE_GAMEPROC_IMAGE_EFFECT_H
#define ERAENGINE_GAMEPROC_IMAGE_EFFECT_H

#include "ast/logical_line.h"

namespace execution {

// One ordered resource covers G canvases, their sprite aliases and the display.
// Ordered effects consume the incoming image state and produce its next version.
enum class ImageEffect : quint8 { None, Draw, Ordered };

constexpr ImageEffect builtinImageEffect(BuiltinOp op) {
    switch (op) {
    case BuiltinOp::GClear: case BuiltinOp::GFillRectangle: case BuiltinOp::GSetColor:
    case BuiltinOp::GDrawSprite: case BuiltinOp::GDrawLine:
        return ImageEffect::Draw;
    case BuiltinOp::GCreated: case BuiltinOp::GWidth: case BuiltinOp::GHeight:
    case BuiltinOp::GCreate: case BuiltinOp::GCreateFromFile: case BuiltinOp::GDispose:
    case BuiltinOp::GDrawG: case BuiltinOp::GGetColor:
    case BuiltinOp::SpriteCreated: case BuiltinOp::SpriteWidth: case BuiltinOp::SpriteHeight:
    case BuiltinOp::SpritePosX: case BuiltinOp::SpritePosY: case BuiltinOp::SpriteMove:
    case BuiltinOp::SpriteSetPos: case BuiltinOp::SpriteCreate: case BuiltinOp::SpriteDispose:
    case BuiltinOp::SpriteGetColor: case BuiltinOp::SpriteDisposeAll:
    case BuiltinOp::GSetBrush: case BuiltinOp::GSetPen: case BuiltinOp::GSetFont:
    case BuiltinOp::GSave: case BuiltinOp::GLoad: case BuiltinOp::GDrawGWithMask:
    case BuiltinOp::CbgSetG: case BuiltinOp::CbgSetSprite: case BuiltinOp::CbgClear:
    case BuiltinOp::CbgClearButton: case BuiltinOp::CbgRemoveRange: case BuiltinOp::CbgRemoveBmap:
    case BuiltinOp::CbgSetBmapG: case BuiltinOp::CbgSetButtonSprite:
    case BuiltinOp::SpriteAnimeCreate: case BuiltinOp::SpriteAnimeAddFrame:
    case BuiltinOp::GDrawText: case BuiltinOp::GDashStyle: case BuiltinOp::GDrawGWithRotate:
    case BuiltinOp::GGetFont: case BuiltinOp::GGetFontSize: case BuiltinOp::GGetFontStyle:
    case BuiltinOp::GGetBrush: case BuiltinOp::GGetPen: case BuiltinOp::GGetPenWidth:
    case BuiltinOp::GGetTextSize: case BuiltinOp::SetAnimeTimer: case BuiltinOp::Extension:
        return ImageEffect::Ordered;
    default:
        return ImageEffect::None;
    }
}

inline ImageEffect instructionImageEffect(const LogicalLine& line) {
    const auto token = line.instructionToken;
    using Key = InstructionKeyword;
    switch (token.keyword) {
    case Key::PrintGraphic: case Key::BgImage: case Key::Html: case Key::Extension:
    case Key::Wait: case Key::Input: case Key::Begin: case Key::Quit:
    case Key::Call: case Key::Jump:
        return ImageEffect::Ordered;
    case Key::Tooltip:
        return token.mode<TooltipKind>() == TooltipKind::Image ? ImageEffect::Ordered : ImageEffect::None;
    case Key::Data:
        return token.prefix == InstructionPrefix::Reset ? ImageEffect::Ordered : ImageEffect::None;
    default:
        if (line.is("CLEAR") || line.is("REDRAW")) return ImageEffect::Ordered;
        return ImageEffect::None;
    }
}

} // namespace execution
#endif
