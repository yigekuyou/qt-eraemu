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
// test_qml_console.cpp —— Qt Quick Test 入口（QML 侧测试）
//
// 只测“接线与呈现”这类 QML 责任：
//   * Console.qml 的可见窗口重建（createObject/复用）数量是否正确
//   * ConsoleLine.qml 的按钮 span 命中后是否转发到 ConsoleBackend::clickAt
//
// 纯逻辑（缓冲/窗口/滚动/generation）已在 test_console_backend 用 C++ 覆盖。
//
// 运行：QT_QPA_PLATFORM=offscreen ./test_qml_console -input <qml 目录>
// ---------------------------------------------------------------------------

#include "threaded_eraengine.h"
#include <QtQuickTest/quicktest.h>
#include <QQmlEngine>
#include <QQmlContext>
#include <QMessageLogContext>
#include <QObject>
#include <QFileInfo>
#include <QQuickItem>
#include <QQuickWindow>
#include <QStringList>
#include <QTemporaryDir>
#include <QFile>
#include <QDir>
#include <QtTest/QTest>
#include "console_backend.h"
#include "gui_manager.h"
#include "eraengine.h"
#include "ast/build/ast_builder.h"
#include "era_parse_table.h"
#include "variable_storage.h"
#include "system_state_machine.h"
#include "print_template.h"
#include "audio_pipeline_pool.h"
#include "resource_image_provider.h"
#include "graphics_store.h"

// QML 的绑定成环（"Binding loop detected for property …"）只在运行期以 qWarning
// 形式出现，QML 侧看不见也断言不了 —— 挂了这两个函数的绑定的取值可能仍然是
// 「对的」，所以没有告警捕获就无法给它写回归测试。
// 这里串一个消息处理器把它收集起来，供 QML 测试取用；其余消息原样转发给
// QuickTest 自己的处理器（否则测试输出会被吃掉）。
namespace {
QStringList g_bindingLoops;
QtMessageHandler g_previousHandler = nullptr;

void captureBindingLoopWarnings(QtMsgType type, const QMessageLogContext& context,
                                const QString& message);

// 接管消息处理器，并把当时生效的（框架的）处理器存起来用于转发 ——
// 不转发的话用例的普通输出/告警就被吃掉了。
// 可以重复调用：QTest/QuickTest 之后会把自己的处理器装回去，把这次顶掉，
// 所以每次开启捕获都要重新接管一次。重复接管拿到的「前一个」可能是我们自己，
// 那种情况下不能把它链给对方，否则消息会在两个处理器之间来回递归。
void installCapture() {
    const QtMessageHandler previous = qInstallMessageHandler(captureBindingLoopWarnings);
    if (previous != captureBindingLoopWarnings)
        g_previousHandler = previous;
}

void captureBindingLoopWarnings(QtMsgType type, const QMessageLogContext& context,
                                const QString& message) {
    if (type == QtWarningMsg && message.contains(QStringLiteral("Binding loop detected")))
        g_bindingLoops.append(message);
    if (g_previousHandler)
        g_previousHandler(type, context, message);
}
}  // namespace

// 测试夹具：把不可创建的 ConsoleBackend 交给 QML 使用
class ConsoleFixture : public QObject {
    Q_OBJECT
public:
    explicit ConsoleFixture(QObject* parent = nullptr) : QObject(parent) {}

    // 本次（清空后）收集到的绑定成环告警。
    // 注意安装时机：QuickTest/QTest 会在用例执行期间自己反复接管消息处理器，
    // 在 qmlEngineAvailable（引擎创建时）装的会被覆盖掉 —— 实测收不到任何消息；
    // 所以改由用例显式开启（发生在用例函数体内，晚于框架的最后一次接管）。
    Q_INVOKABLE QStringList bindingLoopWarnings() const { return g_bindingLoops; }
    Q_INVOKABLE void clearBindingLoopWarnings() {
        installCapture();
        g_bindingLoops.clear();
    }
    Q_INVOKABLE void pressLeft(QObject* object) {
        auto* item = qobject_cast<QQuickItem*>(object);
        QTest::keyClick(item->window(), Qt::Key_Left);
    }
    Q_INVOKABLE void request(QObject* object, const QString& kind,
                             const QString& lineKey = QString()) {
        static_cast<ConsoleBackend*>(object)->notifyInputRequested(
            kind, QVariant(), false, lineKey);
    }
    Q_INVOKABLE void requestNoFocus(QObject* object) {
        static_cast<ConsoleBackend*>(object)->notifyInputRequested(
            QStringLiteral("TINPUTS"), QString(), false, QString(), true, true);
    }
    Q_INVOKABLE void requestMouse(QObject* object, const QString& kind) {
        static_cast<ConsoleBackend*>(object)->notifyInputRequested(kind, QVariant(), true);
    }
    Q_INVOKABLE void clearTextbox(QObject* object) {
        emit static_cast<ConsoleBackend*>(object)->clearTextBoxRequested();
    }
    Q_INVOKABLE bool printWithEngine(QObject* object, const QStringList& commands) {
        EraEngine engine(nullptr, false);
        auto* output = static_cast<ConsoleBackend*>(object);
        auto* printer = engine.getExecutionEngine();
        printer->setPrintCLengthProvider({});
        printer->setPrintCLength(6);
        printer->setMaxLineUnits(output->gridColumns());
        printer->setDrawLineFormatter([output](const QString& pattern, int columns) {
            return output->fillLine(pattern, columns);
        });
        connect(printer, &ExecutionEngine::consolePrintC, output, &ConsoleBackend::printCell);
        connect(printer, &ExecutionEngine::consolePrintTemplateCell, output, &ConsoleBackend::printTemplateCell);
        connect(printer, &ExecutionEngine::consolePrint, output, [output](const QString& text, bool newline) {
            output->print(text);
            if (newline) output->newline();
        });
        const AstResolver resolve = [&engine](const QString& text) {
            return engine.getParseTable()->expressionAst(text);
        };
        for (const auto& code : commands)
            if (!printer->executeInstruction(AstBuilder::build(code, ScriptPosition{}, resolve))) return false;
        return true;
    }
    Q_INVOKABLE void printWrappedLine(QObject* object, const QString& text) {
        auto* console = static_cast<ConsoleBackend*>(object);
        console->setWrappingEnabled(true);
        console->print(text);
        console->newline();
        console->setWrappingEnabled(false);
    }
    Q_INVOKABLE void printSingleLine(QObject* object, const QString& text) {
        auto* console = static_cast<ConsoleBackend*>(object);
        console->setWrappingEnabled(true);
        console->printSingleLine(text);
        console->setWrappingEnabled(false);
    }
    Q_INVOKABLE void makePointerImage() {
        GraphicsStore::spriteDispose(QStringLiteral("pointer_blue"));
        GraphicsStore::gDispose(9876);
        GraphicsStore::gCreate(9876, 160, 80);
        GraphicsStore::gClear(9876, QColor(Qt::blue));
        GraphicsStore::spriteCreate(QStringLiteral("pointer_blue"), 9876);
    }
    // Keep the SpriteG registration while disposing/recreating only its source.
    Q_INVOKABLE bool disposePointerImageSource(bool removeSprite = false) {
        if (removeSprite)
            GraphicsStore::spriteDispose(QStringLiteral("pointer_blue"));
        return GraphicsStore::gDispose(9876);
    }
    Q_INVOKABLE bool createPointerImageSource() {
        return GraphicsStore::gCreate(9876, 160, 80);
    }
    Q_INVOKABLE bool fillPointerImageSource(const QColor& color) {
        return GraphicsStore::gClear(9876, color);
    }
    Q_INVOKABLE QString imagePixelColor(const QString& id) {
        ResourceImageProvider provider;
        const QImage image = provider.requestImage(id, nullptr, QSize());
        return image.isNull() ? QString() : image.pixelColor(0, 0).name(QColor::HexArgb);
    }
    Q_INVOKABLE void printHtml(QObject* object, const QString& html) {
        qobject_cast<ConsoleBackend*>(object)->printTemplate(
            PrintTemplateCompiler::parseRuntimeMarkup(html));
    }
    Q_INVOKABLE void setTextAlignment(QObject* object, int alignment) {
        static_cast<ConsoleBackend*>(object)->setAlignment(static_cast<ConsoleAlign>(alignment));
    }
    Q_INVOKABLE void redraw(QObject* object, int mode) {
        qobject_cast<ConsoleBackend*>(object)->setRedraw(mode);
    }
    // QUIT -> EraEngine::closeGame() 的两步资源卸载（setRoot("") + 清运行期精灵）
    // 与「清屏后钉住的副本释放」的探针 —— 用例用它复现「Failed to get image」。
    Q_INVOKABLE void unloadResources() { ResourceImageProvider::setRoot(QString()); }
    // 反向：把资源根装回去（卸载用例之后必须复原，否则同一进程里后续用例
    // 取图全部失败 —— image://emuera/… 会返回空图）。
    Q_INVOKABLE void loadResources() {
        ResourceImageProvider::setRoot(QFileInfo(QStringLiteral(EXAMPLE_RESOURCES_DIR)).absolutePath());
    }
    Q_INVOKABLE bool hasImage(const QString& id) {
        ResourceImageProvider provider;
        return !provider.requestImage(id, nullptr, QSize()).isNull();
    }
    Q_INVOKABLE void finishInput(QObject* object) {
        static_cast<ConsoleBackend*>(object)->notifyInputDone();
    }
    // 提交收尾（有输入框的正常路径）：C++ 侧只有一个入口 notifyInputCommitted。
    Q_INVOKABLE void finishInputCommitted(QObject* object) {
        static_cast<ConsoleBackend*>(object)->notifyInputCommitted();
    }
    Q_INVOKABLE QObject* createAudio(QObject* parent = nullptr) {
        return new AudioPipelinePool(parent);
    }
    // BGM 的播放请求由 C++ 侧发起（真实路径是 PLAYBGM -> 扩展 -> 池）；
    // QML 测试直接从池发一条 channelPlay，观察播放层如何回收。
    Q_INVOKABLE void playBgm(QObject* pool, const QString& source) {
        static_cast<AudioPipelinePool*>(pool)->playBgm(source);
    }
    // Use the production EraEngine connections, including mouse extras and resume.
    // Only script loading is in memory; pointer/key delivery stays in Qt Quick.
    Q_INVOKABLE void destroyThreadedEngine(QObject* engine) { delete engine; }
    Q_INVOKABLE QObject* createThreadedEngine(QObject* parent) {
        return createThreadedScriptEngine("@SYSTEM_TITLE\nPRINTL ready\nTWAIT 30\nPRINTL deadline-fired\nINPUT\nPRINTFORML echo-{RESULT}\nWAIT\n", parent);
    }
    Q_INVOKABLE QObject* createThreadedScriptEngine(const QString& code, QObject* parent) {
        const auto game = std::make_shared<QTemporaryDir>();
        if (!game->isValid() || !QDir().mkpath(game->filePath("ERB"))
            || !QDir().mkpath(game->filePath("CSV"))) return nullptr;
        if (code.contains(QStringLiteral("worker_atlas_animation"))) {
            if (!QDir().mkpath(game->filePath("resources"))) return nullptr;
            QImage sheet(2, 1, QImage::Format_ARGB32);
            sheet.setPixelColor(0, 0, Qt::red);
            sheet.setPixelColor(1, 0, Qt::blue);
            if (!sheet.save(game->filePath("resources/sheet.png"))) return nullptr;
            QFile animation(game->filePath("resources/list.csv"));
            if (!animation.open(QIODevice::WriteOnly)) return nullptr;
            animation.write("worker_atlas_animation,ANIME,12,12\n"
                            "worker_atlas_animation,sheet.png,0,0,1,1,2,2,300\n"
                            "worker_atlas_animation,sheet.png,1,0,1,1,2,2,500\n"
                            "worker_atlas_offset,sheet.png,0,0,1,1,2,3,,4,5\n");
        }
        QFile csv(game->filePath("CSV/GameBase.csv"));
        if (!csv.open(QIODevice::WriteOnly)) return nullptr;
        csv.write("コード,1\nタイトル,Worker test\n");
        csv.close();
        QFile script(game->filePath("ERB/WORKER.ERB"));
        if (!script.open(QIODevice::WriteOnly)) return nullptr;
        script.write(code.toUtf8());
        script.close();
        auto* engine = new ThreadedEraEngine(parent);
        QObject::connect(engine, &QObject::destroyed, [game] {});
        engine->loadAsync(game->path(), true);
        return engine;
    }
    Q_INVOKABLE QObject* createMouseInputEngine(const QString& kind, QObject* parent,
                                                int previousModifiers = 123) {
        QObject* object = createMouseInputSequence(kind, QString(), parent);
        if (auto* engine = qobject_cast<EraEngine*>(object))
            engine->getVariableStorage()->setResult(2, previousModifiers);
        return object;
    }
    Q_INVOKABLE QObject* createMouseInputSequence(const QString& kind,
                                                  const QString& nextInput,
                                                  QObject* parent) {
        auto* engine = new EraEngine(parent);
        engine->getSystemStateMachine()->setPacingEnabled(false);
        auto* table = engine->getParseTable();
        const AstResolver resolve = [table](const QString& expression) {
            return table->expressionAst(expression);
        };
        const QStringList source = {
            QStringLiteral("@SYSTEM_TITLE"),
            QStringLiteral("PRINTBUTTON \"A\", 42"),
            QStringLiteral("PRINTL"),
            kind.startsWith(QLatin1Char('T'))
                ? kind + (kind.endsWith(QLatin1Char('S'))
                    ? QStringLiteral(" 60,\"\",0,\"\",1")
                    : QStringLiteral(" 60,7,0,\"\",1"))
                : kind + QStringLiteral(" ,1"),
            nextInput.isEmpty() ? QStringLiteral("WAIT") : nextInput,
            QStringLiteral("WAIT")
        };
        QList<LogicalLine> lines;
        for (int i = 0; i < source.size(); ++i)
            lines.append(AstBuilder::build(source.at(i),
                ScriptPosition(QStringLiteral("qml-mouse.ERB"), i, 0), resolve));
        if (!table->loadScript(QStringLiteral("qml-mouse"), lines)) {
            delete engine;
            return nullptr;
        }
        engine->getVariableStorage()->setResult(1, 99);
        engine->getVariableStorage()->setResult(2, 123);
        engine->getVariableStorage()->setResult(3, 99);
        engine->runSystem();
        return engine;
    }
    // fork_qt: exercise production extension -> EraEngine -> backend -> QML.
    Q_INVOKABLE QObject* createArgbEngine(int alpha, QObject* parent) {
        auto* engine = new EraEngine(parent);
        engine->getSystemStateMachine()->setPacingEnabled(false);
        auto* table = engine->getParseTable();
        const AstResolver resolve = [table](const QString& expression) {
            return table->expressionAst(expression);
        };
        const QStringList source = {"@SYSTEM_TITLE",
            QStringLiteral("SETCOLORARGB %1, 17, 34, 51").arg(alpha),
            QStringLiteral("SETBGCOLORARGB %1, 255, 0, 0").arg(alpha),
            "PRINTS \"        \"", "PRINTL", "WAIT"};
        QList<LogicalLine> lines;
        for (int i = 0; i < source.size(); ++i)
            lines.append(AstBuilder::build(source.at(i), ScriptPosition("qml-argb.ERB", i, 1), resolve));
        if (!table->loadScript("qml-argb", lines)) {
            delete engine;
            return nullptr;
        }
        engine->runSystem();
        return engine;
    }
    Q_INVOKABLE QObject* createImageLayerEngine(QObject* parent) {
        QTemporaryDir game;
        if (!game.isValid() || !QDir().mkpath(game.filePath("ERB")) || !QDir().mkpath(game.filePath("CSV")))
            return nullptr;
        QFile csv(game.filePath("CSV/GameBase.csv"));
        if (!csv.open(QIODevice::WriteOnly)) return nullptr;
        csv.write(QStringLiteral("コード,1\nタイトル,SK image layer\n").toUtf8());
        csv.close();
        QFile file(game.filePath("ERB/TEST.ERB"));
        if (!file.open(QIODevice::WriteOnly)) return nullptr;
        file.write(R"erb(@SYSTEM_TITLE
#DIM SK_MATRIX, 5, 5
SK_MATRIX:0:2 = 256
SK_MATRIX:3:3 = 256
PRINTL First line
GCREATE(9876, 160, 80)
GCLEAR(9876, 0xFF0000FF)
SPRITECREATE("pointer_blue", 9876)
SETIMAGELAYER "pointer_blue", 8, , , 40, 25, 64
SETIMAGELAYER "pointer_blue", -8, 45, -20, 40, 25, , SK_MATRIX:0:0, 1
SETIMAGELAYERL "pointer_blue", -8, 100, -40, 40, 25
SETIMAGELAYER "no-such-sprite", 88
RESULT:1 = EXISTSIMAGELAYER(-8)
RESULT:2 = GETLINEY(0)
RESULT:3 = EXISTSIMAGELAYER(88)
SETIMAGELAYER "pointer_blue", 12
SETIMAGELAYER "pointer_blue", 12
CLEARIMAGELAYER 12
RESULT:4 = EXISTSIMAGELAYER(12)
WAIT
CLEARIMAGELAYER_ALL
WAIT
)erb");
        file.close();
        auto* engine = new EraEngine(parent);
        engine->getSystemStateMachine()->setPacingEnabled(false);
        engine->setGameDirectory(game.path());
        engine->runSystem();
        return engine;
    }
    Q_INVOKABLE int intResult(QObject* object, int index) {
        return static_cast<int>(static_cast<EraEngine*>(object)->getVariableStorage()->getResult(index));
    }
    Q_INVOKABLE QObject* createTextMapEngine(QObject* parent) {
        const QDir example(QFileInfo(QStringLiteral(EXAMPLE_RESOURCES_DIR)).absolutePath());
        QFile map(example.filePath(QStringLiteral("ERB/24_MAP_PATH.ERB")));
        if (!map.open(QIODevice::ReadOnly)) return nullptr;
        const QString script = QStringLiteral("@SYSTEM_TITLE\nCALL DRAW_MAP_TEST\nINPUT\n")
            + QString::fromUtf8(map.readAll());
        auto engine = std::make_unique<EraEngine>(parent, false);
        auto* table = engine->getParseTable();
        const QString fileName = QStringLiteral("24_MAP_PATH.ERB");
        if (!table->loadScript(fileName, table->buildScriptAst(fileName, script.split(QLatin1Char('\n')))))
            return nullptr;
        table->markLoadComplete();
        engine->getSystemStateMachine()->setPacingEnabled(false);
        engine->runSystem();
        return engine.release();
    }
    // Load the shared ERB examples; Qt Quick supplies menu choices.
    Q_INVOKABLE QObject* createExampleEngine(QObject* parent) {
        auto* engine = new EraEngine(parent);
        engine->getSystemStateMachine()->setPacingEnabled(false);
        engine->setGameDirectory(QFileInfo(QStringLiteral(EXAMPLE_RESOURCES_DIR)).absolutePath());
        engine->runSystem();
        return engine;
    }
    Q_INVOKABLE QString resultString(QObject* object, int index) {
        return static_cast<EraEngine*>(object)->getVariableStorage()->getGlobalStr1D(
            QStringLiteral("RESULTS"), index, eravar::kGlobalScope);
    }
    Q_INVOKABLE QObject* createGui(QObject* console, QObject* parent = nullptr) {
        auto* gui = new GuiManager(parent);
        gui->setConsole(qobject_cast<ConsoleBackend*>(console));
        return gui;
    }
    Q_INVOKABLE QObject* create(QObject* parent = nullptr) {
        return new ConsoleBackend(parent);
    }
};

class QmlConsoleSetup : public QObject {
    Q_OBJECT
public:
    explicit QmlConsoleSetup(QObject* parent = nullptr) : QObject(parent) {}

public slots:
    // QuickTest 会在引擎就绪时调用该槽（必须是实例槽，而非静态函数）
    void qmlEngineAvailable(QQmlEngine* engine) {
        // 引擎就绪、用例尚未执行：此刻接管消息处理器，才能收到用例期间的告警。
        installCapture();
        // 用 context property 提供夹具与路径（QuickTest 会对 import 做静态检查，
        // 因此不引入自定义模块，避免 "module not installed"）。
        engine->rootContext()->setContextProperty("consoleFixture", new ConsoleFixture(engine));
        // Console.qml 的绝对路径（ConsoleLine.qml 与它同目录，相对导入可用）
        engine->rootContext()->setContextProperty(
            "consoleQmlPath", QStringLiteral(CONSOLE_QML_PATH));
        // 后处理接口测试用：EffectHost.qml 的绝对目录（它属于应用模块，
        // 测试二进制没有链接 appemuera，只能按路径加载）。
        engine->rootContext()->setContextProperty(
            "effectQmlPath", QStringLiteral(EFFECT_QML_DIR));
#ifdef EMUERA_TEST_HAS_EFFECT_SHADERS
        engine->rootContext()->setContextProperty("hasEffectShaders", true);
#else
        engine->rootContext()->setContextProperty("hasEffectShaders", false);
#endif
        // 图片 provider：让 ConsoleBlock 的 `Image { source: "image://emuera/…" }`
        // 真的走一遍解码并画出像素（否则只有 AltText 回退，测不到“渲染”）。
        // 根目录指向 test/example，从 resources 目录装载图集和图片。
        ResourceImageProvider::setRoot(QFileInfo(QStringLiteral(EXAMPLE_RESOURCES_DIR)).absolutePath());
        engine->addImageProvider(QStringLiteral("emuera"), new ResourceImageProvider);
    }
};

QUICK_TEST_MAIN_WITH_SETUP(tst_qml_console, QmlConsoleSetup)

#include "test_qml_console.moc"
