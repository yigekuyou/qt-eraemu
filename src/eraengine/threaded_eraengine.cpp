// SPDX-License-Identifier: GPL-3.0-or-later
#include "threaded_eraengine.h"
#include <QMetaMethod>
#include <QMetaProperty>

namespace {
QVariantMap values(QObject* object) {
    QVariantMap result;
    for (int i = QObject::staticMetaObject.propertyCount(); i < object->metaObject()->propertyCount(); ++i) {
        const auto property = object->metaObject()->property(i);
        if (!property.metaType().flags().testFlag(QMetaType::PointerToQObject))
            result.insert(QString::fromLatin1(property.name()), property.read(object));
    }
    return result;
}
void writeValues(QObject* object, const QVariantMap& properties) {
    for (auto it = properties.cbegin(); it != properties.cend(); ++it) {
        const int index = object->metaObject()->indexOfProperty(it.key().toLatin1());
        if (index < 0) continue;
        const auto property = object->metaObject()->property(index);
        if (property.isWritable() && property.read(object) != it.value()) property.write(object, it.value());
    }
}
void relay(QObject* source, QObject* target) {
    const auto* meta = source->metaObject();
    for (int i = QObject::staticMetaObject.methodCount(); i < meta->methodCount(); ++i) {
        const auto signal = meta->method(i);
        if (signal.methodType() == QMetaMethod::Signal) {
            const int index = target->metaObject()->indexOfSignal(signal.methodSignature());
            if (index >= 0) QObject::connect(source, signal, target, target->metaObject()->method(index), Qt::QueuedConnection);
        }
    }
}
}

ThreadedEraEngine::ThreadedEraEngine(QObject* parent) : QObject(parent) {
    // The local engine supplies existing GUI types, but its interpreter is never
    // run and is never exposed. Disconnect its input adapters before installing
    // the actor's message-only input path.
    disconnect(console(), nullptr, &m_view, nullptr);
    console()->setPublicationConsumer(true);
    console()->setPublicationDrain([this] { drain(); });
    ResourceImageProvider::setThreadedRendering(true);
    m_runtime = new EraEngine;
    m_runtime->adoptRuntimeObjects(&m_view);
    if (auto* app = QCoreApplication::instance()) app->installEventFilter(&m_view);
    auto* output = m_runtime->getConsole();
    console()->setCommandSink([this](ConsoleBackend::Command command) {
        post([command = std::move(command)](EraEngine& r) { command(*r.getConsole()); });
    });
    output->setExternalPerf([this] {
        return QStringLiteral("queueDepth=%1 queuePeak=%2 queueCapacity=2").arg(m_frames.depth()).arg(m_frames.peak());
    });
    output->setPublicationSink([this](ConsoleBackend::Publication frame) { publish(std::move(frame)); });
    // Runtime notifications carry no output. Only complete publication batches
    // cross the console boundary, through m_frames.
    // Publish metadata before relaying lifecycle signals. A loaded signal must
    // observe the completed load state even if the next render frame is late.
    const auto metadata = [this] {
        auto state = values(m_runtime);
        state.insert("warnings", m_runtime->parseWarnings());
        state.insert("diagnostics", m_runtime->parseDiagnosticTexts());
        state.insert("configItems", m_runtime->configItems());
        state.insert("loading", m_runtime->isLoadingScripts());
        state.insert("executionThread", QThread::currentThread()->objectName());
        QMetaObject::invokeMethod(this, [this, state = std::move(state)] { m_state = state; }, Qt::QueuedConnection);
    };
    connect(m_runtime, &EraEngine::scriptsLoadStarted, m_runtime, metadata);
    connect(m_runtime, &EraEngine::scriptsLoaded, m_runtime, metadata);
    connect(m_runtime, &EraEngine::loadHeartbeatChanged, m_runtime, metadata);
    connect(m_runtime, &EraEngine::loadFailureChanged, m_runtime, metadata);
    relay(m_runtime, this);
    relay(m_runtime->getAudio(), audio());
    audio()->setCommandSink([this](AudioPipelinePool::Command command) {
        post([command = std::move(command)](EraEngine& r) { command(*r.getAudio()); });
    });
    effects()->setCommandSink([this](EffectController::Command command) {
        post([command = std::move(command)](EraEngine& r) { command(*r.getEffects()); });
    });
    connect(console(), &ConsoleBackend::inputSubmitted, this, [this](qint64 value) {
        const auto spelling = console()->submissionSpelling();
        post([value, spelling](EraEngine& runtime) {
            runtime.getConsole()->publishInputSpelling(spelling);
            runtime.provideInput(value);
        });
    });
    connect(console(), &ConsoleBackend::inputSubmittedString, this, [this](const QString& value) {
        const auto spelling = console()->submissionSpelling();
        post([value, spelling](EraEngine& runtime) {
            runtime.getConsole()->publishInputSpelling(spelling);
            runtime.provideInputString(value);
        });
    });
    connect(console(), &ConsoleBackend::mouseKeySubmitted, m_runtime, &EraEngine::provideMouseKey, Qt::QueuedConnection);
    connect(console(), &ConsoleBackend::timedWaitCancelRequested,
            m_runtime->getSystemStateMachine(), &SystemStateMachine::cancelTimedWait, Qt::QueuedConnection);
    connect(console(), &ConsoleBackend::mouseButtonClicked, m_runtime,
            [this](int button, int modifiers, const QString& text, bool hit, bool known) {
        auto* storage = m_runtime->getVariableStorage();
        storage->setResult(1, button);
        if (known || !hit) storage->setResult(2, modifiers);
        if (hit) {
            storage->setResult(3, 0);
            storage->setGlobalStr1D(QStringLiteral("RESULTS"), 1, text, eravar::kGlobalScope);
        }
    }, Qt::QueuedConnection);
    connect(console(), &ConsoleBackend::textboxTextChanged, m_runtime,
            [this](const QString& text) { m_runtime->getConsole()->updateTextboxText(text); }, Qt::QueuedConnection);
    connect(gui(), &GuiManager::settingsChanged, this, [this] {
        if (m_applying) return;
        const auto properties = values(gui());
        post([properties](EraEngine& runtime) { writeValues(runtime.getGuiManager(), properties); });
    });
    connect(gui(), &GuiManager::postEffectModeChanged, this, [this] {
        if (m_applying) return;
        const auto mode = gui()->postEffectMode();
        post([mode](EraEngine& runtime) { runtime.getGuiManager()->setPostEffectMode(mode); });
    });
    // GUI polling observes only the atomic dirty/depth counter. It requests a
    // Quick frame; an unexposed/null presenter drains without waiting for vsync.
    m_poll.setInterval(2);
    connect(&m_poll, &QTimer::timeout, this, [this] {
        if (!m_frames.depth()) return;
        auto* window = console()->presentationWindow();
        if (!window || !window->isExposed()) drain();
        else window->update();
    });
    connect(&m_thread, &QThread::finished, m_runtime, &QObject::deleteLater);
    m_runtime->moveToThread(&m_thread);
    m_thread.setObjectName(QStringLiteral("Emuera interpreter"));
    m_thread.start();
    m_poll.start();
    post([](EraEngine&) {});
}

ThreadedEraEngine::~ThreadedEraEngine() {
    m_poll.stop();
    m_frames.close();
    QMetaObject::invokeMethod(m_runtime, [this] {
        m_runtime->getSystemStateMachine()->stopForReload();
        m_thread.quit();
    }, Qt::QueuedConnection);
    m_thread.wait();
    ResourceImageProvider::setThreadedRendering(false);
}

void ThreadedEraEngine::post(std::function<void(EraEngine&)> command) {
    QMetaObject::invokeMethod(m_runtime, [this, command = std::move(command)] {
        command(*m_runtime);
        m_runtime->getConsole()->requestRefresh();
    }, Qt::QueuedConnection);
}

void ThreadedEraEngine::publish(ConsoleBackend::Publication output) {
    Frame frame;
    frame.console = std::move(output);
    frame.engine = values(m_runtime);
    frame.engine.insert("executionThread", QThread::currentThread()->objectName());
    const auto sprites = m_runtime->getConsole()->publicationSprites();
    frame.sprites = QSet<QString>(sprites.cbegin(), sprites.cend());
    frame.engine.insert("warnings", m_runtime->parseWarnings());
    frame.engine.insert("diagnostics", m_runtime->parseDiagnosticTexts());
    frame.engine.insert("configItems", m_runtime->configItems());
    frame.engine.insert("loading", m_runtime->isLoadingScripts());
    frame.gui = values(m_runtime->getGuiManager());
    frame.game = m_runtime->gameBaseData()->toMap();
    frame.auxiliary = [this, audioState = m_runtime->getAudio()->publication(),
                       effectsState = m_runtime->getEffects()->publication()] {
        audioState(*audio());
        effectsState(*effects());
    };
    m_frames.push(std::move(frame));
}

void ThreadedEraEngine::apply(Frame frame) {
    m_applying = true;
    writeValues(gui(), frame.gui);
    for (auto it = frame.game.cbegin(); it != frame.game.cend(); ++it)
        gameBaseData()->set(it.key(), it.value().toString());
    frame.console(*console());
    frame.auxiliary();
    if (!frame.sprites.isEmpty()) emit console()->spriteImagesChanged(frame.sprites.values());
    const auto previous = std::exchange(m_state, std::move(frame.engine));
    for (int i = QObject::staticMetaObject.propertyCount(); i < metaObject()->propertyCount(); ++i) {
        const auto property = metaObject()->property(i);
        const QString name = QString::fromLatin1(property.name());
        if (property.hasNotifySignal() && previous.value(name) != m_state.value(name))
            property.notifySignal().invoke(this, Qt::DirectConnection);
    }
    m_applying = false;
}

void ThreadedEraEngine::drain() {
    if (auto frame = m_frames.take()) apply(std::move(*frame));
}

void ThreadedEraEngine::loadAsync(const QString& directory, bool startSystem) {
    post([directory, startSystem](EraEngine& runtime) { runtime.loadAsync(directory, startSystem); });
}
void ThreadedEraEngine::reloadAsync(bool startSystem) { post([startSystem](EraEngine& r) { r.reloadAsync(startSystem); }); }
void ThreadedEraEngine::reload() { post([](EraEngine& r) { r.reload(); }); }
void ThreadedEraEngine::closeGame() { post([](EraEngine& r) { r.closeGame(); }); }
void ThreadedEraEngine::runSystem() { post([](EraEngine& r) { r.runSystem(); }); }
void ThreadedEraEngine::gotoTitle() { post([](EraEngine& r) { r.gotoTitle(); }); }
void ThreadedEraEngine::chooseTitle(int value) { post([value](EraEngine& r) { r.chooseTitle(value); }); }
void ThreadedEraEngine::provideInput(qint64 value) { post([value](EraEngine& r) { r.provideInput(value); }); }
void ThreadedEraEngine::provideInputString(const QString& value) { post([value](EraEngine& r) { r.provideInputString(value); }); }
void ThreadedEraEngine::executeConsoleCommand(const QString& command) { post([command](EraEngine& r) { r.executeConsoleCommand(command); }); }
void ThreadedEraEngine::resetAppearance() { post([](EraEngine& r) { r.resetAppearance(); }); }
void ThreadedEraEngine::applyConfigEdits(const QVariantMap& edits) {
    post([this, edits](EraEngine& r) {
        const bool ok = r.applyConfigEdits(edits);
        QMetaObject::invokeMethod(this, [this, ok] { emit configEditsFinished(ok); }, Qt::QueuedConnection);
    });
}
void ThreadedEraEngine::saveConfigFiles() {
    post([this](EraEngine& r) {
        const int written = r.saveConfigFiles();
        QMetaObject::invokeMethod(this, [this, written] { emit configSaveFinished(written); }, Qt::QueuedConnection);
    });
}
