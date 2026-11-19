/*
 * emuera —— Emuera（ERB 脚本引擎）的 Qt6 + QML/C++ 移植
 * Copyright (C) 2026  yigekuyou
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
import QtQuick.Controls
import io.yigekuoyou.eraengine

ComboBox {
    id: fontBox
    required property GuiManager gui

    objectName: "fontFamilyComboBox"
    editable: false
    model: gui ? gui.availableFontFamilies() : []
    // 显示实际渲染用的字体，只有用户选择才改写配置值。
    currentIndex: gui ? model.indexOf(gui.consoleFontName) : -1
    onActivated: index => {
        if (gui)
            gui.fontName = fontBox.textAt(index);
    }
}
