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
// test_g_drawing.cpp —— G 系绘图的内部像素精度、宿主兜底和生命周期回归。
// 普通绘图值语义由 example 组 32 的 ERB 断言覆盖。
//
// 「画布」不是新后端：GraphicsStore 持有的 QImage 就是画布（QPainter 直接画），
// 显示走既有链路（SPRITECREATE -> ResourceImageProvider / CBG 层）。本测试只对
// **存储里的像素**做断言，与显示层无关 —— 无头环境（QT_QPA_PLATFORM=offscreen）可跑。
//
// C# 权威：emuera.em Creator.Method.cs 的 GraphicsDrawStringMethod（:5568）/
// GraphicsDrawLineMethod（:5807）/ GraphicsSetDashStyleMethod（:5549）/
// GraphicsDrawGWithRotateMethod（:5759）/ GraphicsStateMethod（:5305）/
// GraphicsGetTextSizeMethod（:5642）；UI/Game/Image/GraphicsImage.cs 的 GDrawString/GDrawLine。
// 语义文档：test/data/commands/GDRAWTEXT.md / GDRAWLINE.md / GDASHSTYLE.md。
// ---------------------------------------------------------------------------
#include <QColor>
#include <QFont>
#include <QGuiApplication>
#include <QDebug>
#include <QImage>
#include <QTemporaryDir>

#include "GameView/graphics_store.h"

static int g_failed = 0;
static void check(bool ok, const QString& what) {
    if (ok) qDebug() << "  [PASS]" << what;
    else { ++g_failed; qDebug() << "  [FAIL]" << what; }
}

int main(int argc, char* argv[]) {
    // 字体度量需要 QGuiApplication（QCoreApplication 下 QFontDatabase 不可用）；
    // 离屏平台让 ctest / 无显示环境都能跑（对齐 test_qml_console 的运行方式）。
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);
    GraphicsStore::clearAll();

    qDebug() << "G 系绘图（像素级）";

    // 组 32 覆盖显式画笔端点/中点、Dot 空洞、状态回读、字号单调和精确旋转落点。
    // 保留未设状态时的宿主兜底，以及更严格的内部像素/生命周期验证。
    // ---- GDRAWLINE：未设置画笔时使用调用方兜底色 ----
    {
        // 未 GSETPEN 的 G：兜底色可画（C# Config.ForeColor -> 这里由调用方传入）
        GraphicsStore::gCreate(2, 8, 8);
        GraphicsStore::gClear(2, QColor(0, 0, 0));
        check(GraphicsStore::gDrawLine(2, 0, 4, 7, 4, QColor(255, 0, 0)), "未设画笔也可画（兜底色）");
        check(GraphicsStore::gImage(2).pixelColor(4, 4) == QColor(255, 0, 0),
              "兜底色的线已落像素");
    }

    // ---- GDRAWTEXT：更强的像素数量、尺寸上界和未设字体/画刷的兜底 ----
    {
        GraphicsStore::gCreate(10, 256, 64);
        GraphicsStore::gClear(10, QColor(0, 0, 0));
        check(GraphicsStore::gSetFont(10, "sans-serif", 32, 1 /*粗体*/), "GSETFONT（32px 粗体）");
        GraphicsStore::gSetBrush(10, QColor(255, 255, 255));
        int w = -1, h = -1;
        check(GraphicsStore::gDrawString(10, "Test", 0, 0, GraphicsStore::makeFont("sans-serif", 100),
                                          QColor(255, 255, 255), &w, &h),
              "GDRAWTEXT 返回成功");
        int painted = 0;
        const QImage img = GraphicsStore::gImage(10);
        for (int y = 0; y < img.height(); ++y)
            for (int x = 0; x < img.width(); ++x)
                if (img.pixelColor(x, y) != QColor(0, 0, 0)) ++painted;
        check(painted > 20, QString("GDRAWTEXT 画出可见像素（%1 个）").arg(painted));
        check(w < 256 && h <= 64, "测量值在画布量级内（像素单位）");
        // 未设置画刷/字体时用兜底：另开一个 G 只给兜底，也能画出像素
        GraphicsStore::gCreate(11, 128, 64);
        GraphicsStore::gClear(11, QColor(0, 0, 0));
        int w2 = 0, h2 = 0;
        check(GraphicsStore::gDrawString(11, "X", 0, 0, GraphicsStore::makeFont("sans-serif", 24),
                                          QColor(255, 0, 0), &w2, &h2)
              && GraphicsStore::gImage(11).pixelColor(1, 12) != QColor(0, 0, 0),
              "未 GSETFONT/GSETBRUSH 时按兜底字体/色画（C# Config.FontName@100 / ForeColor）");
        GraphicsStore::FontState unset;
        (void)GraphicsStore::fontState(11, unset);
        check(!unset.valid, "未 GSETFONT 的 G：GGETFONT 返回空（fontState 无效）");
    }

    // ---- Exact pixel replacement differs from SourceOver drawing. ----
    {
        const QColor half(64, 128, 192, 128);
        GraphicsStore::gCreate(31, 4, 4);
        GraphicsStore::gClear(31, half);
        const QColor hiddenRgb(17, 33, 65, 0);
        check(GraphicsStore::gSetColor(31, hiddenRgb, 2, 2)
                  && GraphicsStore::gImage(31).pixelColor(2, 2) == hiddenRgb,
              "GSETCOLOR preserves RGB even at alpha zero");
        check(!GraphicsStore::gSetColor(31, half, -1, 0)
                  && !GraphicsStore::gSetColor(31, half, 4, 0)
                  && !GraphicsStore::gSetColor(-999, half, 0, 0),
              "GSETCOLOR rejects missing G and out-of-bounds pixels");
        GraphicsStore::gClearRectangle(31, hiddenRgb, QRect(-1, -1, 3, 3));
        check(GraphicsStore::gImage(31).pixelColor(0, 0) == hiddenRgb
                  && GraphicsStore::gImage(31).pixelColor(1, 1) == hiddenRgb
                  && GraphicsStore::gImage(31).pixelColor(3, 3) == half,
              "rectangular GCLEAR clips and preserves transparent RGB exactly");
        GraphicsStore::gClearRectangle(31, half, QRect(1, 1, 1, 1));
        check(GraphicsStore::gImage(31).pixelColor(1, 1) == half,
              "rectangular GCLEAR writes semi-transparent ARGB exactly");
        GraphicsStore::gClearRectangle(31, half, QRect(20, 20, 2, 2));
        check(GraphicsStore::gImage(31).pixelColor(0, 0) == hiddenRgb,
              "rectangular GCLEAR outside the image changes nothing");
        GraphicsStore::gClear(31, Qt::red);
        GraphicsStore::gFillRectangle(31, QColor(0, 0, 0, 0), QRect(0, 0, 4, 4));
        check(GraphicsStore::gImage(31).pixelColor(0, 0) == QColor(Qt::red),
              "GFILLRECTANGLE still uses alpha blending");
        QTemporaryDir files;
        const QString path = files.filePath("half.png");
        check(files.isValid() && GraphicsStore::gSave(31, path), "save G for reload format regression");
        check(GraphicsStore::spriteCreate("loaded_sprite", 31), "register sprite before GLOAD");
        (void)GraphicsStore::takeDirtySpriteNames();
        check(GraphicsStore::gLoad(31, path)
                  && GraphicsStore::takeDirtySpriteNames().contains("LOADED_SPRITE"),
              "GLOAD notifies sprites referencing the replaced pixels");
        const QColor loadedPixel(12, 34, 56, 78);
        check(GraphicsStore::gSetColor(31, loadedPixel, 0, 0)
                  && GraphicsStore::gImage(31).pixelColor(0, 0) == loadedPixel,
              "GLOAD keeps straight ARGB for exact later GSETCOLOR");
        GraphicsStore::gClearRectangle(31, hiddenRgb, QRect(0, 0, 1, 1));
        check(GraphicsStore::gImage(31).pixelColor(0, 0) == hiddenRgb,
              "GLOAD supports exact transparent rectangle replacement");
        GraphicsStore::spriteDispose("loaded_sprite");
        GraphicsStore::gDispose(31);
    }

    // ---- Color matrix: channel-specific translation and byte clamping. ----
    {
        QImage image(1, 1, QImage::Format_ARGB32);
        float translate[5][5] = {};
        translate[4][0] = translate[4][3] = 1;
        image.fill(Qt::transparent);
        GraphicsStore::applyColorMatrix(image, translate);
        check(image.pixelColor(0, 0) == QColor(Qt::red),
              "fifth row translates red and alpha on transparent input");
        float clamp[5][5] = {};
        clamp[4][0] = 2; clamp[4][1] = -1; clamp[4][3] = 1;
        GraphicsStore::applyColorMatrix(image, clamp);
        check(image.pixelColor(0, 0) == QColor(Qt::red),
              "matrix output channels clamp to byte range");
    }

    // ---- SpriteG references its G; GDISPOSE does not create a snapshot. ----
    {
        GraphicsStore::gCreate(31, 2, 2);
        GraphicsStore::gClear(31, Qt::transparent);
        check(GraphicsStore::spriteCreate("live_sprite", 31), "create a live sprite");
        GraphicsStore::gFillRectangle(31, Qt::green, QRect(0, 0, 2, 2));
        check(GraphicsStore::spriteImage("live_sprite").pixelColor(0, 0) == QColor(Qt::green),
              "sprite sees later drawing into its G");
        GraphicsStore::gClear(31, Qt::transparent);
        check(GraphicsStore::spriteImage("live_sprite").pixelColor(0, 0).alpha() == 0,
              "sprite sees source GCLEAR");
        (void)GraphicsStore::takeDirtySpriteNames();
        GraphicsStore::gDispose(31);
        check(!GraphicsStore::spriteCreated("live_sprite")
                  && GraphicsStore::hasRuntimeSprite("live_sprite")
                  && GraphicsStore::spriteImage("live_sprite").isNull(),
              "source disposal invalidates pixels while retaining sprite registration");
        check(GraphicsStore::takeDirtySpriteNames().contains("LIVE_SPRITE"),
              "source disposal invalidates displayed sprite pixels");
        GraphicsStore::gCreate(31, 2, 2);
        check(GraphicsStore::spriteCreated("live_sprite")
                  && GraphicsStore::takeDirtySpriteNames().contains("LIVE_SPRITE"),
              "source recreation restores the reference and notifies the display");
        GraphicsStore::gClear(31, Qt::blue);
        check(GraphicsStore::spriteImage("live_sprite").pixelColor(0, 0) == QColor(Qt::blue),
              "recreated source exposes new pixels instead of an old snapshot");
        GraphicsStore::spriteDispose("live_sprite");
        GraphicsStore::gDispose(31);
    }

    // ---- SPRITEDISPOSEALL：清运行期精灵（C# AppContents.SpriteDisposeAll）----
    {
        GraphicsStore::gCreate(30, 4, 4);
        GraphicsStore::gClear(30, QColor(255, 0, 0));
        check(GraphicsStore::spriteCreate("s1", 30) && GraphicsStore::spriteCreate("s2", 30),
              "建两个运行期精灵");
        check(GraphicsStore::spriteDisposeAll(/*delCsvImage=*/false) == 2,
              "SPRITEDISPOSEALL 0 返回运行期精灵数");
        check(!GraphicsStore::spriteCreated("s1") && !GraphicsStore::spriteCreated("s2"),
              "运行期精灵已全部丢弃");
        check(GraphicsStore::spriteDisposeAll(false) == 0, "再次调用返回 0（幂等）");
    }

    // ---- GGETTEXTSIZE：保留组 32 未覆盖的粗体/常规宽度比较 ----
    {
        const QSize bold = GraphicsStore::measureText("Test", "sans-serif", 32, 1);
        const QSize plain = GraphicsStore::measureText("Test", "sans-serif", 32, 0);
        check(bold.width() >= plain.width(), "GGETTEXTSIZE 的样式位（粗体不窄于常规）");
    }

    GraphicsStore::clearAll();
    qDebug() << "======================================";
    if (g_failed == 0) {
        qDebug() << "[SUCCESS] G-drawing tests passed";
        return 0;
    }
    qDebug() << "[FAILURE]" << g_failed << "check(s) failed";
    return 1;
}
