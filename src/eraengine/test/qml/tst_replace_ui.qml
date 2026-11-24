/*
 * emuera —— Emuera（ERB 脚本引擎）的 Qt6 + QML/C++ 移植
 * Copyright (C) 2026  yigekuyou
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
import QtQuick
import QtQuick.Controls
import QtTest
import io.yigekuoyou.eraengine

// 沿用 test_qml_console 的真实引擎类型与 consoleQmlPath，不另加 C++ 夹具。
TestCase {
    id: tc
    name: "ReplacementUI"
    when: windowShown

    ApplicationWindow {
        width: 900
        height: 700
        visible: true
        Item { id: host; anchors.fill: parent }
    }

    Component { id: engineComponent; EraEngine {} }
    TextMetrics { id: textMetrics }
    property var engine: null
    property var uiObjects: []

    function init() {
        failOnWarning(/TypeError:/);
        engine = createTemporaryObject(engineComponent, tc);
        verify(engine !== null);
    }

    function cleanup() {
        // destroy() 延迟到事件循环执行；界面须先释放，随后才让 QtTest 销毁 engine。
        for (let i = uiObjects.length - 1; i >= 0; --i)
            uiObjects[i].destroy();
        wait(0);
        uiObjects = [];
        engine = null;
    }

    function createUiObject(filename, properties) {
        const object = createTemporaryObject(uiComponent(filename), host, properties);
        verify(object !== null);
        uiObjects.push(object);
        return object;
    }

    function uiComponent(filename) {
        const path = "file://" + consoleQmlPath.replace(/Console\.qml$/, filename);
        const component = Qt.createComponent(path);
        compare(component.status, Component.Ready, component.errorString());
        return component;
    }

    function titleScreen() {
        return createUiObject("TitleScreen.qml", {
            engine: engine, active: true, width: 640, height: 520
        });
    }

    function textItem(item, text) {
        if (item.text !== undefined && item.text === text)
            return item;
        for (const child of item.children || []) {
            const found = textItem(child, text);
            if (found !== null)
                return found;
        }
        return null;
    }

    function test_titleMenusUpdateWithoutRecreation() {
        const screen = titleScreen();
        verify(engine.setConfigValue("システムメニュー0", "<b>新的开始</b>"));
        verify(engine.setConfigValue("システムメニュー1", "继续旅程"));
        tryVerify(() => textItem(screen, "[0] <b>新的开始</b>") !== null);
        tryVerify(() => textItem(screen, "[1] 继续旅程") !== null);
        compare(textItem(screen, "[0] <b>新的开始</b>").textFormat, Text.PlainText);

        verify(engine.setConfigValue("システムメニュー0", "再来一次"));
        verify(engine.setConfigValue("システムメニュー1", ""));
        tryVerify(() => textItem(screen, "[0] 再来一次") !== null);
        tryVerify(() => textItem(screen, "[1] ") !== null);
        compare(textItem(screen, "[0] <b>新的开始</b>"), null);
    }

    function drawLines(screen) {
        return ["titleDrawLineTop", "titleDrawLineMiddle", "titleDrawLineBottom"]
            .map(name => {
                const line = findChild(screen, name);
                verify(line !== null, name);
                return line;
            });
    }

    function verifyDrawLines(screen, pattern) {
        const lines = drawLines(screen);
        for (const line of lines) {
            compare(line.textFormat, Text.PlainText);
            compare(line.font.family, engine.gui.consoleFontName);
            compare(line.font.pixelSize, engine.gui.fontSize);
            compare(line.height, screen.lineH);
            compare(line.width, line.parent.width);
            compare(line.text, lines[0].text);
            verify(line.text.length > 0);
            compare(line.text.split(pattern).join(""), "");
            textMetrics.font = line.font;
            textMetrics.text = line.text;
            verify(textMetrics.advanceWidth <= line.width + 0.01, "分隔文字不越过可用宽度");
            textMetrics.text = line.text + pattern;
            verify(textMetrics.advanceWidth > line.width, "当前字体下已经填满可用宽度");
        }
    }

    function test_drawLineTracksTextFontAndWidth() {
        engine.gui.fontName = "monospace";
        engine.gui.fontSize = 16;
        verify(engine.setConfigValue("DRAWLINE文字", "<>"));
        const screen = titleScreen();
        tryVerify(() => drawLines(screen)[0].text.length > 0);
        verifyDrawLines(screen, "<>");
        const wideText = drawLines(screen)[0].text;

        screen.width = 340;
        tryVerify(() => drawLines(screen)[0].text.length < wideText.length);
        verifyDrawLines(screen, "<>");
        const smallFontText = drawLines(screen)[0].text;
        engine.gui.fontSize = 32;
        tryVerify(() => drawLines(screen)[0].text.length < smallFontText.length);
        verifyDrawLines(screen, "<>");

        verify(engine.setConfigValue("DRAWLINE文字", "<b>|</b>"));
        tryVerify(() => drawLines(screen)[0].text.indexOf("<b>|</b>") === 0);
        verifyDrawLines(screen, "<b>|</b>");
        verify(engine.setConfigValue("DRAWLINE文字", ""));
        for (const line of drawLines(screen))
            tryCompare(line, "text", "");

        verify(engine.setConfigValue("DRAWLINE文字", "-"));
        tryVerify(() => drawLines(screen)[0].text.length > 0);
        screen.width = 10;
        for (const line of drawLines(screen)) {
            tryCompare(line, "width", 0);
            tryCompare(line, "text", "");
        }
    }

    function test_consoleFontFallsBackToMonospace() {
        const missing = "No Such Console Font 12345";
        engine.gui.fontName = missing;
        const fallback = engine.gui.consoleFontName;
        verify(engine.gui.availableFontFamilies().includes(fallback));
        compare(engine.gui.fontName, missing);

        const screen = titleScreen();
        const line = drawLines(screen)[0];
        compare(line.font.family, fallback);
        textMetrics.font = line.font;
        textMetrics.text = "iiii";
        const narrow = textMetrics.advanceWidth;
        textMetrics.text = "WWWW";
        compare(textMetrics.advanceWidth, narrow, "回退字体的半角字符等宽");

        engine.gui.fontName = "";
        compare(engine.gui.consoleFontName, fallback);
        engine.gui.fontName = "monospace";
        compare(engine.gui.consoleFontName, fallback);
    }

    function test_fontSettingOnlyAcceptsListedFonts_data() {
        return [
            { tag: "settings", filename: "SettingsDialog.qml" },
            { tag: "config", filename: "ConfigDialog.qml" }
        ];
    }

    function test_fontSettingOnlyAcceptsListedFonts(data) {
        const gui = engine.gui;
        const missing = "No Such Console Font 12345";
        gui.fontName = missing;
        const config = data.tag === "config";
        const dialog = createUiObject(data.filename, { engine: engine, gui: gui });
        dialog.open();
        tryVerify(() => dialog.opened);
        if (config) selectConfigGroup(dialog, "フォント名");
        const combo = findChild(dialog.contentItem, "fontFamilyComboBox");
        verify(combo !== null);
        verify(combo.visible);
        verify(!combo.editable);
        compare(combo.currentText, gui.consoleFontName);
        compare(gui.fontName, missing);

        const index = combo.currentIndex === 0 ? 1 : 0;
        verify(index < combo.count);
        const selected = combo.textAt(index);
        combo.activated(index);
        tryCompare(combo, "currentText", selected);
        if (config) {
            compare(gui.fontName, missing);
            dialog.commit();
            compare(engine.configValue("フォント名"), selected);
        }
        compare(gui.fontName, selected);
        compare(gui.consoleFontName, selected);
        if (!config) {
            gui.fontName = selected.toLowerCase();
            compare(combo.currentText, selected);
            dialog.close();
        }
    }

    function selectConfigGroup(dialog, key) {
        const item = dialog.items.find(entry => entry.key === key);
        const tabBar = findChild(dialog.contentItem, "configTabs");
        tabBar.currentIndex = dialog.groups.findIndex(group => group.id === item.groupId);
    }

    function test_directoryLoadMode_data() {
        return [
            { tag: "deep", value: "DeepFirst", index: 0 },
            { tag: "shallow", value: "ShallowFirst", index: 1 },
            { tag: "configured", value: "Configured", index: 2 }
        ];
    }

    function test_directoryLoadMode(data) {
        verify(engine.setConfigValue("DirectoryLoadMode", data.value));
        const dialog = createUiObject("ConfigDialog.qml", { engine: engine });
        dialog.open();
        tryVerify(() => dialog.opened);
        selectConfigGroup(dialog, "DirectoryLoadMode");
        const combo = findChild(dialog.contentItem, "directoryLoadModeCombo");
        verify(combo !== null);
        verify(combo.visible);
        compare(combo.count, 3);
        compare(combo.currentIndex, data.index);
        compare(combo.currentValue, data.value);
        const values = ["DeepFirst", "ShallowFirst", "Configured"];
        const labels = [qsTr("深层优先"), qsTr("浅层优先"), qsTr("遵循子目录开关")];
        for (let i = 0; i < values.length; ++i) {
            compare(combo.valueAt(i), values[i]);
            compare(combo.textAt(i), labels[i]);
        }
        const next = (data.index + 1) % values.length;
        combo.activated(next);
        compare(combo.currentValue, values[next]);
        compare(engine.configValue("DirectoryLoadMode"), data.value);
        dialog.reject();
        compare(engine.configValue("DirectoryLoadMode"), data.value);
        tryVerify(() => !dialog.visible);
        dialog.open();
        tryVerify(() => dialog.opened);
        selectConfigGroup(dialog, "DirectoryLoadMode");
        const reopenedCombo = findChild(dialog.contentItem, "directoryLoadModeCombo");
        compare(reopenedCombo.currentValue, data.value);
        reopenedCombo.activated(next);
        dialog.commit();
        compare(engine.configValue("DirectoryLoadMode"), values[next]);
    }

    function test_configSchemaValuesAndChoices() {
        verify(engine.setConfigValue("Use mouse", "YES"));
        const items = engine.configItems();
        const item = key => items.find(entry => entry.key === key);
        compare(item("マウスを使用する").value, true);
        compare(item("フォントサイズ").value, 18);
        compare(item("フレーム毎秒").maximum, 120);
        compare(item("描画インターフェース").choices.map(x => x.value).join(","),
                "GRAPHICS,TEXTRENDERER,WINAPI,SKIASHARP");
        compare(item("関数が見つからない警告の扱い").choices.map(x => x.value).join(","),
                "IGNORE,LATER,ONCE,DISPLAY");
        verify(!engine.applyConfigEdits({ "フレーム毎秒": 0, "マウスを使用する": false }));
        compare(engine.configValue("Use mouse"), "YES");
        verify(engine.applyConfigEdits({ "フレーム毎秒": 30, "マウスを使用する": false }));
        compare(engine.configValue("Use mouse"), "NO");
        compare(engine.gui.fps, 30);
    }

    // 配置项显示名：键名保持 emuera.config 的日文原文（读写都用它，不翻译），
    // 界面文本一律走 qsTr —— 未装 .qm 时即下方中文源文本。
    function test_configItemLabels() {
        const dialog = createUiObject("ConfigDialog.qml", { engine: engine });
        compare(dialog.labelFor("ウィンドウ幅"), qsTr("窗口宽度"));
        compare(dialog.labelFor("RealRounding"), qsTr("浮点结果取整方式（TIMES）"));
        compare(dialog.labelFor("DirectoryLoadMode"), qsTr("目录装载顺序（引擎扩展）"));
        // 未登记的键回落到键名，界面才不会出现空白行
        compare(dialog.labelFor("未登録の鍵"), "未登録の鍵");

        const items = engine.configItems();
        verify(items.length > 0);
        compare(items[0].key, "大文字小文字の違いを無視する");
    }
}
