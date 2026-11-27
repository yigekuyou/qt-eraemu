// SPDX-License-Identifier: GPL-3.0-or-later
// Compile this same harness against 9d401cf9 with EMUERA_TIMING_LEGACY to
// compare the original GUI interpreter with the default threaded GUI interface.
#include "eraengine.h"
#ifndef EMUERA_TIMING_LEGACY
#include "threaded_eraengine.h"
#endif
#include <QGuiApplication>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlDebuggingEnabler>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTemporaryDir>
#include <QElapsedTimer>
#include <QFile>
#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimer>
#include <algorithm>
#include <cstdio>
#include <cmath>
#include <vector>

namespace {
QJsonObject distribution(std::vector<qint64> values) {
    std::sort(values.begin(), values.end());
    QJsonObject result;
    if (values.empty()) return result;
    for (const auto q : {50, 95, 99, 100}) {
        const auto at = static_cast<std::size_t>(std::ceil(values.size() * q / 100.0)) - 1;
        result.insert(QStringLiteral("p%1_us").arg(q), values.at(at) / 1000.0);
    }
    result.insert("n", static_cast<int>(values.size()));
    return result;
}
}

int main(int argc, char** argv) {
    QGuiApplication app(argc, argv);
    bool valid = true;
    const int count = argc > 1 ? app.arguments().at(1).toInt(&valid) : 100;
    if (!valid || count <= 0 || argc > 2) return 1;
    const int floodWindows = qEnvironmentVariableIsSet("EMUERA_BENCH_WINDOWS")
        ? qMax(1, qEnvironmentVariableIntValue("EMUERA_BENCH_WINDOWS")) : 150;
    const bool spriteFlood = qEnvironmentVariableIsSet("EMUERA_BENCH_SPRITES");
    const int occludedMs = qEnvironmentVariableIntValue("EMUERA_BENCH_OCCLUDED_MS");
    QTemporaryDir game;
    if (!game.isValid() || !QDir().mkpath(game.filePath("ERB")) || !QDir().mkpath(game.filePath("CSV"))) return 1;
    QFile csv(game.filePath("CSV/GameBase.csv"));
    if (!csv.open(QIODevice::WriteOnly)) return 1;
    csv.write("コード,1\nタイトル,Thread timing harness\n");
    csv.close();
    QFile script(game.filePath("ERB/BENCH.ERB"));
    if (!script.open(QIODevice::WriteOnly)) return 1;
    QString code = QStringLiteral("@SYSTEM_TITLE\n");
    if (spriteFlood) code += QStringLiteral(
        "GCREATE(7771,16,16)\nGCREATE(7772,16,16)\nGCLEAR(7771,0xFFFF0000)\nGCLEAR(7772,0xFF00FF00)\n"
        "SPRITEANIMECREATE(\"bench_anim\",16,16)\n"
        "SPRITEANIMEADDFRAME(\"bench_anim\",7771,0,0,16,16,0,0,10)\n"
        "SPRITEANIMEADDFRAME(\"bench_anim\",7772,0,0,16,16,0,0,10)\nSETANIMETIMER 10\n");
    if (occludedMs > 0) code += QStringLiteral("LOCAL:1 = GETMILLISECOND()\nDO\n");
    code += QStringLiteral("REPEAT %1\nFOR LOCAL,0,100\nPRINTFORML Frame {COUNT}: row {LOCAL}\nNEXT\n").arg(occludedMs > 0 ? 1 : floodWindows);
    if (spriteFlood) code += QStringLiteral("GCLEAR(7771,0xFF000000+COUNT)\nPRINT_IMG \"bench_anim\"\nPRINTL\n");
    code += QStringLiteral("AWAIT 1\nREND\n");
    if (occludedMs > 0) code += QStringLiteral("LOOP GETMILLISECOND() - LOCAL:1 < %1\n").arg(occludedMs);
    code += QStringLiteral("$READ\nINPUT\nPRINTFORML echo-{RESULT}\nGOTO READ\n");
    script.write(code.toUtf8());
    script.close();

    const int profilePort = qEnvironmentVariableIntValue("EMUERA_BENCH_PROFILE_PORT");
    if (profilePort > 0) {
#if QT_CONFIG(qml_debug)
        QQmlDebuggingEnabler::enableDebugging(false);
        QQmlDebuggingEnabler::setServices(QQmlDebuggingEnabler::profilerServices());
        if (!QQmlDebuggingEnabler::startTcpDebugServer(profilePort, QQmlDebuggingEnabler::WaitForClient,
                                                       QStringLiteral("127.0.0.1"))) return 4;
#else
        qCritical() << "This Qt build does not provide QML profiling";
        return 4;
#endif
    }
    QQmlEngine qml;
    qml.addImageProvider(QStringLiteral("emuera"), new ResourceImageProvider);
#ifdef EMUERA_TIMING_LEGACY
    EraEngine engine;
    auto* console = engine.getConsole();
#else
    ThreadedEraEngine engine;
    auto* console = engine.console();
#endif
    // Match EraRender's gameplay console when measuring stage/history costs.
    const bool stageMode = qEnvironmentVariableIsSet("EMUERA_BENCH_STAGE");
    if (stageMode) {
        console->setStageInputRowReserved(true);
        console->setStageMode(true);
    }
    QQuickWindow window;
    QQmlEngine::setObjectOwnership(&window, QQmlEngine::CppOwnership);
    QQmlEngine::setObjectOwnership(console, QQmlEngine::CppOwnership);
    window.setGeometry(0, 0, 800, 600);
    QQmlComponent component(&qml, QUrl::fromLocalFile(QStringLiteral(CONSOLE_QML_PATH)));
    auto* root = qobject_cast<QQuickItem*>(component.createWithInitialProperties({
        {"backend", QVariant::fromValue(console)}, {"width", 800}, {"height", 600},
        {"fontSize", 18}, {"lineHeight", 19}}));
    if (!root) {
        qCritical() << component.errors();
        return 2;
    }
    root->setParentItem(window.contentItem());
    root->setParent(&window);
    window.show();
    window.requestActivate();
    QElapsedTimer clock;
    clock.start();
    qint64 pending = -1;
    QString expected;
    std::vector<qint64> submissions;
    std::vector<qint64> echoes;
    std::vector<qint64> modelPublications;
    std::vector<qint64> acknowledgements;
    qint64 publicationStart = -1;
    qint64 acknowledgementStart = -1;
    int result = 3;
    int hiddenCycles = 0;
    int hiddenUpdates = 0;
    QQuickWindow cover;
    QQmlEngine::setObjectOwnership(&cover, QQmlEngine::CppOwnership);
    cover.setTransientParent(&window);
    cover.setFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::WindowDoesNotAcceptFocus);
    cover.setColor(Qt::black);
    cover.setGeometry(window.geometry());
    QTimer occlusion;
    occlusion.setInterval(500);
    QObject::connect(&occlusion, &QTimer::timeout, &app, [&] {
        if (clock.elapsed() >= occludedMs) { cover.hide(); occlusion.stop(); return; }
        if (!cover.isVisible()) {
            cover.setGeometry(window.geometry());
            cover.show(); cover.raise(); ++hiddenCycles;
        }
        else cover.hide();
    });
    if (occludedMs > 0) occlusion.start();
    bool submitQueued = false;
    const auto submit = [&] {
        submitQueued = false;
        if (pending >= 0 || (echoes.size() >= static_cast<std::size_t>(count) && clock.elapsed() >= occludedMs)
            || console->inputKind() != QStringLiteral("INPUT") || !console->waitingInput()) return;
        if (qEnvironmentVariableIsSet("EMUERA_BENCH_TRACE"))
            qInfo() << "attached" << console->framePacingAttached() << root->property("pacingWindow");
        const auto value = QString::number(83000 + echoes.size());
        expected = QStringLiteral("echo-") + value;
        pending = clock.nsecsElapsed();
        const auto begin = pending;
        console->submitIntegerText(value);
        submissions.push_back(clock.nsecsElapsed() - begin);
    };
    const auto requestSubmit = [&] {
        if (!submitQueued) {
            submitQueued = true;
            QTimer::singleShot(0, &app, submit);
        }
    };
    bool echoReady = false;
    qint64 previousFrame = -1;
    std::vector<qint64> frameIntervals;
    std::vector<qint64> modelEchoes;
    const auto published = [&] {
        if (cover.isVisible()) ++hiddenUpdates;
        if (!echoReady && pending >= 0 && console->lineCount() > 0
            && console->lineText(console->lineCount() - 1) == expected) {
            echoReady = true;
            modelEchoes.push_back(clock.nsecsElapsed() - pending);
        } else if (pending < 0) requestSubmit();
    };
    QObject::connect(&window, &QQuickWindow::frameSwapped, &app, [&] {
        const auto now = clock.nsecsElapsed();
        if (previousFrame >= 0) frameIntervals.push_back(now - previousFrame);
        previousFrame = now;
        if (!echoReady || pending < 0) return;
        echoes.push_back(now - pending);
        pending = -1;
        echoReady = false;
        if ((echoes.size() < static_cast<std::size_t>(count) || clock.elapsed() < occludedMs)) { requestSubmit(); return; }
        QJsonObject report{{"submit", distribution(submissions)}, {"inputToEchoFrame", distribution(echoes)},
                           {"inputToModelEcho", distribution(modelEchoes)}, {"frameInterval", distribution(frameIntervals)},
                           {"modelInsert", distribution(modelPublications)}, {"presentationAck", distribution(acknowledgements)},
                           {"platform", QGuiApplication::platformName()}, {"conditions", occludedMs > 0 ? QStringLiteral("30-second autonomous flood, 5000-line history, 800x600 root, 18px font")
                                                                     : QStringLiteral("%1 lines, 5000-line history, 800x600 root, 18px font").arg(floodWindows * 100)}};
#ifndef EMUERA_TIMING_LEGACY
        report.insert("queuePeak", engine.publicationQueuePeak());
        report.insert("executionThread", engine.executionThread());
        report.insert("runtime", QJsonObject::fromVariantMap(engine.performanceSnapshot()));
        report.insert("consumer", console->perfReport());
#endif
        report.insert("jankOver33ms", static_cast<int>(std::count_if(frameIntervals.cbegin(), frameIntervals.cend(),
                                                                   [](qint64 ns) { return ns > 33'333'333; })));
        report.insert("coveredCycles", hiddenCycles);
        report.insert("coveredModelUpdates", hiddenUpdates);
        report.insert("occlusionRequestedMs", occludedMs);
        report.insert("parentSize", QStringLiteral("%1x%2").arg(window.width()).arg(window.height()));
        report.insert("coverSize", QStringLiteral("%1x%2").arg(cover.width()).arg(cover.height()));
        report.insert("finalLogicalLines", console->logicalLineCount());
        report.insert("elapsedMs", clock.elapsed());
        report.insert("spriteFlood", spriteFlood);
        std::puts(QJsonDocument(report).toJson(QJsonDocument::Compact).constData());
        result = 0;
        QMetaObject::invokeMethod(&app, [&app] { app.exit(0); }, Qt::QueuedConnection);
    });
    QObject::connect(console->documentModel(), &QAbstractItemModel::rowsAboutToBeInserted, &app,
                     [&] { publicationStart = clock.nsecsElapsed(); });
    QObject::connect(console->documentModel(), &QAbstractItemModel::rowsInserted, &app, [&] {
        if (publicationStart >= 0) modelPublications.push_back(clock.nsecsElapsed() - publicationStart);
        publicationStart = -1;
        published();
    });
    QObject::connect(console->documentModel(), &QAbstractItemModel::dataChanged, &app, published);
    QObject::connect(console->documentModel(), &QAbstractItemModel::modelReset, &app, published);
    QObject::connect(console, &ConsoleBackend::presentationRequested, &app,
                     [&] {
        acknowledgementStart = clock.nsecsElapsed();
        if (qEnvironmentVariableIsSet("EMUERA_BENCH_TRACE")) qInfo() << "presentation requested";
    });
    QObject::connect(console, &ConsoleBackend::framePresented, &app, [&] {
        if (acknowledgementStart >= 0) acknowledgements.push_back(clock.nsecsElapsed() - acknowledgementStart);
        if (qEnvironmentVariableIsSet("EMUERA_BENCH_TRACE")) qInfo() << "presentation acknowledged";
        acknowledgementStart = -1;
    });
    QObject::connect(console, &ConsoleBackend::waitingInputChanged, &app, [&] {
        if (pending < 0) requestSubmit();
    });
    QTimer::singleShot(90000, &app, [&] { qCritical() << "timing benchmark timed out" << "pending" << pending << "echoes" << echoes.size()
        << "kind" << console->inputKind() << "tail" << console->lineText(console->lineCount() - 1); app.quit(); });
    QTimer progress;
    if (qEnvironmentVariableIsSet("EMUERA_BENCH_TRACE")) {
        progress.setInterval(1000);
        QObject::connect(&progress, &QTimer::timeout, &app, [&] {
            qInfo() << "benchmark progress" << pending << echoes.size() << console->inputKind()
                    << console->lineCount() << console->lineText(console->lineCount() - 1);
#ifndef EMUERA_TIMING_LEGACY
            qInfo() << "queue" << engine.publicationQueueDepth() << engine.publicationQueuePeak();
#endif
        });
        progress.start();
    }
    engine.loadAsync(game.path(), true);
    app.exec();
    QObject::disconnect(console->documentModel(), nullptr, &app, nullptr);
    QObject::disconnect(console, nullptr, &app, nullptr);
    QObject::disconnect(&window, nullptr, &app, nullptr);
    delete root;
    return result;
}
