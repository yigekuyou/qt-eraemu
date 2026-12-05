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
#include <QDir>
#include <QFile>
#include <QImage>
#include <QTemporaryDir>
#include <QThread>
#include <algorithm>
#include "GameView/resource_image_provider.h"

#include "GameView/console_backend.h"
#include "GameView/graphics_store.h"
#include "GameView/image_operation_queue.h"
#include "ast/ast_builder.h"
#include "ast/expression_evaluator.h"
#include "ast/expression_lexer.h"
#include "ast/expression_parser.h"
#include "ast/print_template.h"
#include "execution_engine.h"
#include "variable_storage.h"

static int g_failed = 0;
static void check(bool ok, const QString& what) {
    if (ok) qDebug() << "  [PASS]" << what;
    else { ++g_failed; qDebug() << "  [FAIL]" << what; }
}

static void testSkGraphics() {
    GraphicsStore::clearAll();
    VariableStorage storage;
    ExpressionEvaluator evaluator;
    ExecutionEngine engine(&storage);
    engine.setExpressionEvaluator(&evaluator);
    evaluator.setExtensionFunctionInvoker(
        [&](const QString& name, const QList<QVariant>& args,
            const QList<const execution::Expr*>& nodes, QVariant& out) {
            return engine.extensionDispatcher().runExpression(name, args, nodes, out);
        });
    QStringList errors;
    auto& context = engine.extensionContext();
    context.runtimeError = [&](const QString& message) { errors.append(message); };
    QObject::connect(&engine, &ExecutionEngine::errorOccurred,
                     [&](const QString& message) { errors.append(message); });
    QObject::connect(&evaluator, &ExpressionEvaluator::evaluationError,
                     [&](const QString&, const QString& message) { errors.append(message); });
    int mode = 3;
    context.rendering.textDrawingMode = [&] { return mode; };
    const auto parse = [](const QString& text) {
        ExpressionLexer lexer;
        ExpressionParser parser;
        return parser.parse(lexer.tokenize(text, 1));
    };
    const auto command = [&](const QString& text) {
        storage.setResult(0, -1);
        const auto line = AstBuilder::build(text, {}, parse);
        return engine.executeInstruction(line) ? storage.getResult(0) : qint64(-1);
    };
    const auto expression = [&](const QString& text) {
        const auto ast = parse(text);
        const QVariant value = ast ? evaluator.evaluate(*ast, &storage) : QVariant();
        return value.isValid() ? value.toLongLong() : qint64(-1);
    };

    check(expression("G_POLYGON_POINT_ADD(50, 3, 3)") == 0, "polygon requires a created canvas");
    GraphicsStore::gCreate(50, 16, 16);
    GraphicsStore::gCreate(51, 16, 16);
    GraphicsStore::gSetBrush(50, Qt::blue);
    GraphicsStore::gSetPen(50, Qt::red, 3);
    GraphicsStore::spriteCreate("polygon_sprite", 50);
    (void)GraphicsStore::takeDirtySpriteNames();
    check(command("G_POLYGON_POINT_ADD 50, 3, 3") == 1
              && expression("G_POLYGON_POINT_ADD(50, 12, 3)") == 1
              && command("G_POLYGON_POINT_ADD 50, 3, 12") == 1
              && !GraphicsStore::hasDirtySprites(), "adding polygon points leaves displayed pixels unchanged");
    check(expression("G_POLYGON_FILL(50)") == 1 && command("G_POLYGON_DRAW 50") == 1,
          "polygon fill and draw both expose their result and retain points");
    const QImage polygon = GraphicsStore::spriteImage("polygon_sprite");
    check(polygon.pixelColor(5, 5) == QColor(Qt::blue)
              && polygon.pixelColor(8, 3) == QColor(Qt::red)
              && polygon.pixelColor(3, 8) == QColor(Qt::red)
              && polygon.pixelColor(12, 12).alpha() == 0,
          "polygon uses separate brush and pen and closes the outline");
    check(GraphicsStore::takeDirtySpriteNames().contains("POLYGON_SPRITE"),
          "polygon writes invalidate sprites backed by the canvas");
    check(!GraphicsStore::gDrawPolygon(51, true), "polygon vertices are per canvas");
    check(GraphicsStore::gClear(50, Qt::transparent) && expression("G_POLYGON_FILL(50)") == 1,
          "GCLEAR keeps polygon vertices");
    check(command("G_POLYGON_POINT_CLEAR 50") == 1 && !GraphicsStore::gDrawPolygon(50, true),
          "G_POLYGON_POINT_CLEAR removes all vertices");
    check(command("G_POLYGON_POINT_ADD 50, 3, 3") == 1 && GraphicsStore::gDispose(50)
              && GraphicsStore::gCreate(50, 16, 16) && !GraphicsStore::gDrawPolygon(50, false),
          "disposing and recreating a canvas drops polygon vertices");
    mode = 1;
    check(command("G_POLYGON_POINT_ADD 50, 3, 3") == -1 && errors.join(u' ').contains(QStringLiteral("require SkiaSharp")),
          "polygon commands reject GDI mode");
    mode = 3;

    QTemporaryDir files;
    const QString relative = QStringLiteral("nested/colors.png");
    const QString path = files.filePath(QStringLiteral("resources/") + relative);
    QImage source(4, 3, QImage::Format_ARGB32);
    source.fill(Qt::red);
    source.setPixelColor(1, 1, Qt::blue);
    check(files.isValid() && QDir(files.path()).mkpath("resources/nested") && source.save(path),
          "write sprite source image under game resources");
    context.exeDir = [&] { return files.path(); };
    check(expression("SPRITECREATEFROMFILE(\"whole\", \"nested/colors.png\")") == 1
              && GraphicsStore::spriteImage("WHOLE").size() == QSize(4, 3),
          "two-argument expression resolves resource-relative paths");
    check(command("SPRITECREATEFROMFILE \"crop\", \"nested/colors.png\", 1, 1, 2, 1") == 1,
          "six-argument command creates a cropped sprite and writes RESULT");
    const QImage crop = GraphicsStore::spriteImage("crop");
    check(crop.size() == QSize(2, 1) && crop.pixelColor(0, 0) == QColor(Qt::blue),
          "sprite image has the cropped dimensions and pixels");
    check(expression("SPRITECREATEFROMFILE(\"edge\", \"nested/colors.png\", 1, 1, 0, 0)") == 1
              && GraphicsStore::spriteImage("edge").size() == QSize(3, 2),
          "zero crop dimensions default to the image dimensions, clipped to the remaining image");
    check(command(QStringLiteral("SPRITECREATEFROMFILE \"absolute\", \"%1\"").arg(path)) == 1,
          "sprite creation accepts absolute paths");
    const QString fromCwd = QDir::current().relativeFilePath(path);
    check(expression(QStringLiteral("SPRITECREATEFROMFILE(\"legacy\", \"%1\", 1)").arg(fromCwd)) == 1,
          "reference three-argument form resolves paths from the process working directory");
    check(expression("SPRITECREATEFROMFILE(\"WHOLE\", \"nested/colors.png\")") == 0
              && expression("SPRITECREATEFROMFILE(\"missing\", \"missing.png\")") == 0
              && command("SPRITECREATEFROMFILE \"outside\", \"nested/colors.png\", 9, 0, 1, 1") == 0,
          "file sprites reject duplicate names, missing files, and empty crops");
    check(GraphicsStore::spriteSetPos("crop", 7, 9), "file sprites support position mutation");
    int x = 0, y = 0;
    check(GraphicsStore::spriteBasePos("crop", x, y) && x == 7 && y == 9,
          "file sprites expose their configured base position");
    check(QFile::remove(path) && GraphicsStore::spriteImage("crop") == crop,
          "file sprites retain their own decoded pixels");
    check(GraphicsStore::spriteDispose("crop") && !GraphicsStore::spriteCreated("crop"),
          "file sprites support normal runtime disposal");
    check(GraphicsStore::spriteDisposeAll(false) == 5 && !GraphicsStore::spriteCreated("edge"),
          "runtime bulk disposal counts file sprites and live graphics sprites");
    GraphicsStore::clearAll();

    const QString atlasDir = files.filePath("resources/nested");
    check(source.save(path), "write atlas for animation fixtures");
    QFile atlas(atlasDir + "/atlas.csv");
    check(atlas.open(QIODevice::WriteOnly), "open animation CSV");
    atlas.write("SCALED,COLORS.PNG,1,1,2,1,1,2,,4,5\n"
                "Cycle,aNiMe,4,3\n"
                "CYCLE,missing.png,0,0,1,1,0,0,10000\n"
                "cycle,COLORS.PNG,1,1,1,1,2,1,150\n"
                "cycle,colors.png,0,0,1,1,1,0,600\n"
                "Empty,ANIME,2,3\n"
                "File,loop.gif,0,0,2,1,0,0,,5,4\n");
    atlas.close();
    QFile gif(atlasDir + "/loop.gif");
    check(gif.open(QIODevice::WriteOnly), "open a two-frame GIF fixture");
    // 3x2 red at 130 ms, then blue at 370 ms.
    gif.write(QByteArray::fromBase64("R0lGODlhAwACAIEAAP8AAAAAAAAAAAAAACH/C05FVFNDQVBFMi4wAwEAAAAh+QQADQAAACwAAAAAAwACAAAIBgABCBwYEAAh+QQBJQABACwAAAAAAwACAIEAAP8AAAAAAAAAAAAIBgABCBwYEAA7"));
    gif.close();
    QFile webp(atlasDir + "/loop.webp");
    check(webp.open(QIODevice::WriteOnly), "open a two-frame WebP fixture");
    webp.write(QByteArray::fromBase64("UklGRoQAAABXRUJQVlA4WAoAAAACAAAAAgAAAQAAQU5JTQYAAAAAAAAAAABBTk1GKAAAAAAAAAAAAAIAAAEAAIIAAAJWUDhMDwAAAC8CQAAABxD9j/4HIqL/AQBBTk1GKAAAAAAAAAAAAAIAAAEAAHIBAABWUDhMDwAAAC8CQAAABxDR//4HIqL/AQA="));
    webp.close();
    const auto webpAnimation = ResourceImageProvider::loadFileAnimation(webp.fileName());
    check(webpAnimation && webpAnimation->frameEnds == QList<qint64>{130, 500}
              && webpAnimation->frameAt(129).pixelColor(0, 0) == QColor(Qt::red)
              && webpAnimation->frameAt(130).pixelColor(0, 0) == QColor(Qt::blue),
          "animated WebP preserves both frame pixels and timing");
    ResourceImageProvider::setRoot(files.path());

    check(expression("SPRITEWIDTH(\"scaled\")") == 4 && expression("SPRITEHEIGHT(\"Scaled\")") == 5
              && expression("SPRITEPOSY(\"SCALED\")") == 2,
          "CSV destination dimensions are distinct from source crop and offsets");
    check(GraphicsStore::gCreate(60, 16, 16) && expression("GDRAWSPRITE(60,\"scaled\",4,5)") == 1
              && GraphicsStore::gImage(60).pixelColor(5, 7) == QColor(Qt::blue)
              && GraphicsStore::gImage(60).pixelColor(7, 7).alpha() == 0,
          "GDRAWSPRITE takes the 4-argument destination position plus the CSV sprite offset");
    check(expression("SPRITECREATE(\"offsetg\",60,5,7,1,1,2,3,4,5)") == 1
              && command("SPRITECREATE \"offsetg2\",60,5,7,1,1,2,3") == 1
              && expression("SPRITEWIDTH(\"offsetg\")") == 4
              && expression("SPRITEPOSY(\"offsetg2\")") == 3,
          "SK SPRITECREATE accepts 8 and 10 arguments for runtime sprite placement and sizing");
    check(expression("SPRITECREATED(\"cycle\")") == 1 && expression("SPRITEWIDTH(\"CYCLE\")") == 4
              && expression("SPRITEHEIGHT(\"Empty\")") == 3,
          "CSV animation headers register the canvas even without frames");
    const QImage first = GraphicsStore::spriteImage("cycle");
    check(first.size() == QSize(4, 3) && first.pixelColor(2, 1) == QColor(Qt::blue)
              && first.pixelColor(0, 0).alpha() == 0,
          "CSV animation skips missing files and crops and positions its first frame");
    QThread::msleep(200);
    const QImage second = GraphicsStore::spriteImage("CYCLE");
    check(second.pixelColor(1, 0) == QColor(Qt::red) && second.pixelColor(2, 1).alpha() == 0,
          "CSV animation advances across same-name rows with independent frame offsets");

    const auto animation = ResourceImageProvider::loadFileAnimation(gif.fileName());
    check(animation && animation->frameEnds == QList<qint64>{130, 500}
              && animation->frameAt(129).pixelColor(0, 0) == QColor(Qt::red)
              && animation->frameAt(130).pixelColor(0, 0) == QColor(Qt::blue)
              && animation->frameAt(500).pixelColor(0, 0) == QColor(Qt::red),
          "GIF delay boundaries and loop use the frame's own duration");
    check(expression("SPRITECREATEFROMFILE(\"dynamicgif\",\"nested/loop.gif\")") == 1,
          "SK SPRITECREATEFROMFILE creates an animated file sprite");
    const QImage fileFirst = GraphicsStore::spriteImage("File");
    const QImage dynamicFirst = GraphicsStore::spriteImage("dynamicgif");
    check(fileFirst.size() == QSize(2, 1) && fileFirst.pixelColor(0, 0) == QColor(Qt::red)
              && dynamicFirst.size() == QSize(3, 2) && expression("SPRITEWIDTH(\"File\")") == 5,
          "CSV GIF applies crop and destination dimensions while dynamic GIF keeps full size");
    QThread::msleep(180);
    check(GraphicsStore::spriteImage("FILE").pixelColor(0, 0) == QColor(Qt::blue)
              && GraphicsStore::spriteImage("dynamicgif").pixelColor(0, 0) == QColor(Qt::blue),
          "animated files advance through both CSV and SK runtime routes");

    check(expression("SPRITEANIMECREATE(\"runtime\",4,3)") == 1
              && expression("SPRITEWIDTH(\"runtime\")") == 4
              && expression("SPRITEANIMEADDFRAME(\"runtime\",9999,0,0,2,1,1,0,12)") == 0
              && expression("SPRITEANIMEADDFRAME(\"runtime\",60,0,0,99,1,1,0,12)") == 0
              && expression("SPRITEANIMEADDFRAME(\"runtime\",60,5,7,1,1,1,0,4294967297)") == 0
              && expression("SPRITEANIMEADDFRAME(\"runtime\",60,5,7,1,1,1,0,12)") == 1,
          "runtime animation reports canvas size and validates source, rectangle and delay");
    check(GraphicsStore::spriteImage("runtime").pixelColor(1, 0) == QColor(Qt::blue)
              && GraphicsStore::gClear(60, Qt::green)
              && GraphicsStore::spriteImage("runtime").pixelColor(1, 0) == QColor(Qt::green),
          "runtime animation frame uses current graphics pixels");
    ResourceImageProvider::setRoot({});
    GraphicsStore::clearAll();
}

static void testImageOperationQueue() {
    GraphicsStore::clearAll();
    ResourceImageProvider::setThreadedRendering(true);
    ResourceImageProvider provider;
    GraphicsStore::gCreate(81, 2, 2);
    GraphicsStore::spriteCreate("queued", 81);
    check(ResourceImageProvider::pinImage("queued"), "publish initial queued sprite");
    (void)GraphicsStore::takeDirtySpriteNames();

    int dirtySignals = 0;
    const auto connection = QObject::connect(&GraphicsStore::instance(), &GraphicsStore::spritePixelsDirty,
                                              [&] { ++dirtySignals; });
    {
        const imageops::Batch batch;
        check(GraphicsStore::gClear(81, Qt::red) && GraphicsStore::gSetColor(81, Qt::green, 1, 0)
                  && !GraphicsStore::gSetColor(81, Qt::black, 2, 0),
              "queued drawing reports success and bounds errors immediately");
        check(dirtySignals == 0, "accepted pixel writes remain queued until a fence");
        check(ResourceImageProvider::refreshPinnedImage("queued"), "sprite publication completes preceding writes");
        const QImage published = provider.requestImage("queued", nullptr, {});
        check(published.pixelColor(0, 0) == QColor(Qt::red) && published.pixelColor(1, 0) == QColor(Qt::green)
                  && dirtySignals == 1, "publication sees the two writes in FIFO order");

        {
            QImage source(1, 1, QImage::Format_ARGB32);
            source.fill(Qt::red);
            float matrix[5][5]{};
            matrix[0][2] = matrix[3][3] = matrix[4][4] = 1.f;
            check(GraphicsStore::gDrawImage(81, source, QRect(0, 1, 1, 1), matrix), "queue image and matrix");
            source.fill(Qt::green);
            matrix[0][2] = 0.f;
        }
        check(GraphicsStore::gImage(81).pixelColor(0, 1) == QColor(Qt::blue),
              "pixel reads complete queued drawing with owned operands");
        check(published.pixelColor(0, 1) == QColor(Qt::red), "published snapshot retains its own pixels");

        GraphicsStore::gClear(81, Qt::blue);
        GraphicsStore::clearAll();
        GraphicsStore::gCreate(81, 2, 2);
        check(GraphicsStore::gImage(81).pixelColor(0, 0).alpha() == 0,
              "reset and recreation fence previously queued writes to the same id");
        GraphicsStore::spriteCreate("queued", 81);
        GraphicsStore::gClear(81, Qt::yellow);
    }
    check(GraphicsStore::hasDirtySprites() && GraphicsStore::gImage(81).pixelColor(0, 0) == QColor(Qt::yellow),
          "slice boundary completes remaining image operations");
    QObject::disconnect(connection);
    ResourceImageProvider::clearPinnedImages();
    ResourceImageProvider::setThreadedRendering(false);
    GraphicsStore::clearAll();
}

static void testQueuedPrintPosition() {
    ConsoleBackend console;
    ResourceImageProvider provider;
    const auto html = PrintTemplateCompiler::parseRuntimeMarkup(QStringLiteral(
        "<div rect='0px,3px,100px,100px'><br><img src='queued_print' srcb='missing_queued_alt'></div>"));
    console.setLineHeight(21);
    QStringList missing;
    QObject::connect(&console, &ConsoleBackend::imageResolutionFailed, &console,
                     [&](const QString& resource) { missing.append(resource); });
    check(GraphicsStore::gCreate(82, 2, 2) && GraphicsStore::spriteCreate("queued_print", 82),
          "create sprite for queued printing");
    console.print(QStringLiteral("before"));
    {
        const imageops::Batch batch;
        GraphicsStore::gClear(82, Qt::red);
        // Model an earlier FIFO operation that commits the pending line while
        // the queue is draining. HTML must select its row after that commit.
        imageops::submit([&console] { console.newline(); });
        console.printTemplate(html);
        GraphicsStore::gClear(82, Qt::blue);
        console.printImage(QStringLiteral("queued_print"), 0, 0, 0);
        console.newline();
        console.print(QStringLiteral("after"));
        console.newline();
    }
    console.flush();
    const auto containsText = [&](int row, const QString& text) {
        for (const auto& block : console.lineBlocks(row))
            if (block.toMap().value(QStringLiteral("text")).toString() == text) return true;
        return false;
    };
    check(console.lineCount() == 4 && containsText(0, QStringLiteral("before"))
              && containsText(1, QStringLiteral("queued_print")) && containsText(2, QStringLiteral("queued_print"))
              && containsText(3, QStringLiteral("after")),
          "HTML and PRINT_IMG bind their own rows after preceding FIFO work");
    const auto htmlBlocks = console.lineBlocks(1);
    check(std::ranges::any_of(htmlBlocks, [](const QVariant& block) {
        const auto data = block.toMap();
        return data.value(QStringLiteral("text")).toString() == QStringLiteral("queued_print")
            && data.value(QStringLiteral("pxTop")).toInt() == 24;
    }), "HTML uses the precomputed div line with the live line height");
    check(missing == QStringList{QStringLiteral("missing_queued_alt")},
          "FIFO binding reports an unresolved alternate for this output slot");
    const auto pixels = provider.requestImage(QStringLiteral("queued_print"), nullptr, {});
    check(!pixels.isNull() && pixels.pixelColor(0, 0) == QColor(Qt::blue),
          "printed sprite is published with the latest completed pixels");
    ResourceImageProvider::clearPinnedImages();
    GraphicsStore::clearAll();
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

    testSkGraphics();
    testImageOperationQueue();
    testQueuedPrintPosition();
    GraphicsStore::clearAll();
    qDebug() << "======================================";
    if (g_failed == 0) {
        qDebug() << "[SUCCESS] G-drawing tests passed";
        return 0;
    }
    qDebug() << "[FAILURE]" << g_failed << "check(s) failed";
    return 1;
}
