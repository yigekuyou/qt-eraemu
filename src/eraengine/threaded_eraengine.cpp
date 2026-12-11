// SPDX-License-Identifier: GPL-3.0-or-later
#include "threaded_eraengine.h"
#include "eraengine.h"
#include <QGuiApplication>
#include <QClipboard>
#include <QKeyEvent>
#include "ast/model/name_pool.h"
#include <QMetaMethod>
#include <QMetaProperty>

namespace {
// The textual compatibility property has its own typed transport in both directions.
const int postEffectModeProperty = GuiManager::staticMetaObject.indexOfProperty("postEffectMode");

QVariantMap values(QObject* object, int skipProperty = -1) {
	QVariantMap result;
	for (int i = QObject::staticMetaObject.propertyCount(); i < object->metaObject()->propertyCount(); ++i) {
		if (i == skipProperty) continue;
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
	m_console.setParent(this);
	m_gui.setParent(this);
	m_game.setParent(this);
	m_effects.setParent(this);
	m_audio.setParent(this);
	m_gui.setConsole(&m_console);
	console()->setPublicationConsumer(true);
	console()->setPublicationDrain([this] { drain(); });
	// Acquire the process domain before enabling provider mode or touching
	// runtime globals. A second actor/legacy runtime fails construction.
	m_runtime = new EraEngine(nullptr, true, RuntimeDomainLease::Mode::Threaded);
	ResourceImageProvider::setThreadedRendering(true);
	m_runtime->adoptRuntimeObjects(this, console(), gui());
	if (auto* app = QCoreApplication::instance()) app->installEventFilter(this);
	auto* output = m_runtime->getConsole();
	console()->setCommandSink([this](ConsoleBackend::Command command) {
		post([command = std::move(command)](EraEngine& r) { command(*r.getConsole()); });
	});
	output->setExternalPerf([this] {
		return QStringLiteral("queueDepth=%1 queuePeak=%2 queueCapacity=2").arg(publicationQueueDepth()).arg(publicationQueuePeak());
	});
	// This pool executes immutable publication preparations. Its size controls
	// worker concurrency, while the mailbox remains a separate bounded frame
	// handoff and does not limit the number of SSA GUI tokens.
	m_publicationWorkers.setMaxThreadCount(2);
	output->setPublicationSink([this](ConsoleBackend::Publication frame) { publish(std::move(frame)); }, true);
	const auto prioritize = [this] { m_runtime->getSystemStateMachine()->prioritizeInputContinuation(); };
	connect(output, &ConsoleBackend::inputSubmitted, m_runtime, prioritize);
	connect(output, &ConsoleBackend::inputSubmittedString, m_runtime, prioritize);
	connect(output, &ConsoleBackend::mouseKeySubmitted, m_runtime, prioritize);
	m_runtime->getSystemStateMachine()->setInteractiveSliceFinished([this] {
		m_interactivePublication = true;
		m_runtime->getConsole()->flush();
		m_interactivePublication = false;
	});
	// Runtime notifications carry no output. Only complete publication batches
	// cross the console boundary, through m_frames.
	// Publish metadata before relaying lifecycle signals. A loaded signal must
	// observe the completed load state even if the next render frame is late.
	const auto metadata = [this] {
		auto state = values(m_runtime);
		state.insert("warnings", m_runtime->parseWarnings());
		state.insert("diagnostics", m_runtime->parseDiagnosticTexts());
		m_configItems = m_runtime->configItems();
		state.insert("configItems", m_configItems);
		state.insert("loading", m_runtime->isLoadingScripts());
		state.insert("executionThread", QThread::currentThread()->objectName());
		QMetaObject::invokeMethod(this, [this, state = std::move(state)] { m_state = state; }, Qt::QueuedConnection);
	};
	connect(m_runtime, &EraEngine::scriptsLoadStarted, m_runtime, metadata);
	connect(m_runtime, &EraEngine::scriptsLoaded, m_runtime, metadata);
	connect(m_runtime, &EraEngine::loadHeartbeatChanged, m_runtime, metadata);
	connect(m_runtime, &EraEngine::loadFailureChanged, m_runtime, metadata);
	connect(console(), &ConsoleBackend::consoleCommandEntered,
			m_runtime, &EraEngine::executeConsoleAction, Qt::QueuedConnection);
	relay(m_runtime, this);
	relay(m_runtime->getAudio(), audio());
	connect(m_runtime->getAudio(), &AudioPipelinePool::stateChanged, m_runtime,
			[this] { m_runtime->getConsole()->requestRefresh(); });
	connect(m_runtime->getAudio(), &AudioPipelinePool::volumeChanged, m_runtime,
			[this] { m_runtime->getConsole()->requestRefresh(); });
	connect(m_runtime->getEffects(), &EffectController::layersChanged, m_runtime,
			[this] { m_runtime->getConsole()->requestRefresh(); });
	connect(m_runtime->getEffects(), &EffectController::regionsChanged, m_runtime,
			[this] { m_runtime->getConsole()->requestRefresh(); });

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
	connect(console(), &ConsoleBackend::timedInputPresented,
			m_runtime->getSystemStateMachine(), &SystemStateMachine::startPresentedTimedWait, Qt::QueuedConnection);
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
	connect(gui(), &GuiManager::settingsChanged, this, [this] {
		if (m_applying) return;
		const auto properties = values(gui(), postEffectModeProperty);
		post([properties](EraEngine& runtime) { writeValues(runtime.getGuiManager(), properties); });
	});
	connect(gui(), &GuiManager::postEffectModeChanged, this, [this] {
		if (m_applying) return;
		const auto mode = gui()->postEffectRenderMode();
		post([mode](EraEngine& runtime) { runtime.getGuiManager()->setPostEffectRenderMode(mode); });
	});
	// A hidden or stalled render loop must not hold the interpreter's output queue.
	m_publicationFallback.setSingleShot(true);
	connect(&m_publicationFallback, &QTimer::timeout, this, &ThreadedEraEngine::drain);
	// A full output queue suspends script pumping, not this thread's event
	// dispatcher: deadlines and input cancellation must still be serviced.
	m_runtime->getSystemStateMachine()->setOutputBackpressure([this] {
		return m_pendingFrame && m_runtime->getConsole()->buffer().lastSerial() != m_lastAcceptedOutputSerial;
	});
	connect(&m_thread, &QThread::started, m_runtime,
			[pool = eravar::makeNamePool()] { eravar::setCurrentNamePool(pool); }, Qt::DirectConnection);
	auto* publishRetry = new QTimer(m_runtime);
	publishRetry->setInterval(2);
	publishRetry->setTimerType(Qt::PreciseTimer);
	connect(publishRetry, &QTimer::timeout, m_runtime, [this] {
		if (m_pendingFrame && m_frames.tryPush(std::move(*m_pendingFrame))) {
			m_pendingFrame.reset();
			m_pendingDepth.store(0);
			m_lastAcceptedOutputSerial = m_runtime->getConsole()->buffer().lastSerial();
			wakePresenter();
		}
	});
	connect(&m_thread, &QThread::started, publishRetry, qOverload<>(&QTimer::start));
	connect(&m_thread, &QThread::finished, m_runtime, &QObject::deleteLater);
	m_runtime->moveToThread(&m_thread);
	m_thread.setObjectName(QStringLiteral("Emuera interpreter"));
	m_thread.start();
	post([](EraEngine& runtime) { runtime.getConsole()->requestRefresh(); });
}

ThreadedEraEngine::~ThreadedEraEngine() {
	if (auto* app = QCoreApplication::instance()) app->removeEventFilter(this);
	m_publicationFallback.stop();
	m_frames.close();
	QMetaObject::invokeMethod(m_runtime, [this] {
		m_runtime->getSystemStateMachine()->stopForReload();
		m_thread.quit();
	}, Qt::QueuedConnection);
	m_thread.wait();
	m_publicationWorkers.waitForDone();
	ResourceImageProvider::setThreadedRendering(false);
}

bool ThreadedEraEngine::eventFilter(QObject*, QEvent* event) {
	if (!event) return false;
	if (event->type() == QEvent::KeyPress) {
		const auto* key = static_cast<QKeyEvent*>(event);
		if (!key->isAutoRepeat()) console()->notifyKeyDown(key->modifiers());
	} else if (event->type() == QEvent::KeyRelease) {
		const auto* key = static_cast<QKeyEvent*>(event);
		if (!key->isAutoRepeat()) console()->notifyKeyUp(key->modifiers());
	}
	return false;
}

bool ThreadedEraEngine::debugMode() const {
	return QCoreApplication::arguments().contains(QStringLiteral("--debug"));
}
void ThreadedEraEngine::copyTextToClipboard(const QString& text) {
	if (auto* clipboard = QGuiApplication::clipboard()) clipboard->setText(text);
}

void ThreadedEraEngine::post(std::function<void(EraEngine&)> command) {
	QMetaObject::invokeMethod(m_runtime, [this, command = std::move(command)] {
		command(*m_runtime);
	}, Qt::QueuedConnection);
}

void ThreadedEraEngine::postInput(std::function<void(EraEngine&)> command) {
	const auto request = console()->openInputRequest();
	if (request == 0) return;
	post([request, command = std::move(command)](EraEngine& runtime) {
		if (!runtime.getConsole()->acceptsInputRequest(request)) return;
		command(runtime);
		if (!runtime.getConsole()->acceptsInputRequest(request))
			runtime.getSystemStateMachine()->prioritizeInputContinuation();
	});
}

void ThreadedEraEngine::wakePresenter() {
	if (m_presenterWakeQueued.exchange(true)) return;
	QMetaObject::invokeMethod(this, [this] {
		// A publication racing the drain can enqueue another wake from here on.
		m_presenterWakeQueued.store(false);
		if (!m_frames.depth()) return;
		auto* window = console()->presentationWindow();
		const bool exposed = window && window->isExposed();
		if (exposed) console()->requestRefresh();
		else drain();
		if (exposed && m_frames.depth() && !m_publicationFallback.isActive())
			m_publicationFallback.start(50);
	}, Qt::QueuedConnection);
}

void ThreadedEraEngine::publish(ConsoleBackend::Publication output) {
	Q_ASSERT(QThread::currentThread() == &m_thread);
	Frame frame;
	frame.console = std::move(output);
	frame.engine = values(m_runtime);
	frame.engine.insert("executionThread", QThread::currentThread()->objectName());
	if (!m_interactivePublication && (!m_metricsClock.isValid() || m_metricsClock.elapsed() >= 100)) {
		m_runtimeMetrics = {{"slice", m_runtime->getSystemStateMachine()->sliceTiming().toVariantMap()},
							{"producer", m_runtime->getConsole()->perfReport()}};
		m_metricsClock.start();
	}
	frame.engine.insert("performance", m_runtimeMetrics);
	const auto sprites = m_runtime->getConsole()->publicationSprites();
	frame.sprites = QSet<QString>(sprites.cbegin(), sprites.cend());
	frame.engine.insert("warnings", m_runtime->parseWarnings());
	frame.engine.insert("diagnostics", m_runtime->parseDiagnosticTexts());
	frame.engine.insert("configItems", m_configItems);
	frame.engine.insert("loading", m_runtime->isLoadingScripts());
	frame.gui = values(m_runtime->getGuiManager(), postEffectModeProperty);
	frame.postEffectMode = m_runtime->getGuiManager()->postEffectRenderMode();
	frame.game = m_runtime->gameBaseData()->toMap();
	frame.auxiliary = [this, audioState = m_runtime->getAudio()->publication(),
					   effectsState = m_runtime->getEffects()->publication()] {
		audioState(*audio());
		effectsState(*effects());
	};
	if (m_pendingFrame) frame.merge(*m_pendingFrame);
	const auto request = m_runtime->getConsole()->openInputRequest();
	const bool newWait = request != 0 && request != m_lastPublishedInputRequest;
	if (newWait) m_lastPublishedInputRequest = request;
	const bool priority = newWait || m_interactivePublication;
	if (const auto& preparation = frame.console.preparation) {
		if (priority || !m_publicationWorkers.tryStart([this, preparation] {
			preparation->finish();
			wakePresenter();
		})) preparation->finish();
	}
	if (priority) {
		m_frames.replaceLatest(std::move(frame));
		m_pendingFrame.reset();
		m_pendingDepth.store(0);
		m_lastAcceptedOutputSerial = m_runtime->getConsole()->buffer().lastSerial();
		// Prompt and response frames bypass render pacing. Publish the new
		// model before requesting a frame so QML sees prompt and input together.
		if (!m_priorityWakeQueued.exchange(true)) {
			QMetaObject::invokeMethod(this, [this] {
				m_priorityWakeQueued.store(false);
				drain();
				if (auto* window = console()->presentationWindow()) window->update();
			}, Qt::QueuedConnection);
		}
	} else if (m_pendingFrame || !m_frames.tryPush(std::move(frame))) {
		m_pendingFrame = std::move(frame);
		m_pendingDepth.store(1);
	} else {
		m_lastAcceptedOutputSerial = m_runtime->getConsole()->buffer().lastSerial();
		wakePresenter();
	}
	const int depth = publicationQueueDepth();
	auto peak = m_queuePeak.load();
	while (peak < depth && !m_queuePeak.compare_exchange_weak(peak, depth)) {}
}

void ThreadedEraEngine::apply(Frame frame) {
	Q_ASSERT(QThread::currentThread() == thread());
	m_applying = true;
	const auto previous = std::exchange(m_state, std::move(frame.engine));
	writeValues(gui(), frame.gui);
	gui()->setPostEffectRenderMode(frame.postEffectMode);
	for (auto it = frame.game.cbegin(); it != frame.game.cend(); ++it)
		gameBaseData()->set(it.key(), it.value().toString());
	frame.console(*console());
	frame.auxiliary();
	if (!frame.sprites.isEmpty()) emit console()->spriteImagesChanged(frame.sprites.values());
	QSet<int> notified;
	for (int i = QObject::staticMetaObject.propertyCount(); i < metaObject()->propertyCount(); ++i) {
		const auto property = metaObject()->property(i);
		const QString name = QString::fromLatin1(property.name());
		if (property.hasNotifySignal() && previous.value(name) != m_state.value(name)
			&& !notified.contains(property.notifySignalIndex())) {
			notified.insert(property.notifySignalIndex());
			property.notifySignal().invoke(this, Qt::DirectConnection);
		}
	}
	m_applying = false;
}

void ThreadedEraEngine::drain() {
	if (m_applying) {
		if (m_frames.depth()) m_publicationFallback.start(2);
		return;
	}
	if (auto frame = m_frames.take()) {
		m_publicationFallback.stop();
		apply(std::move(*frame));
	} else if (m_frames.depth()) {
		// take() may lose to the producer's lock during a Quick tick.
		m_publicationFallback.start(2);
	}
}

void ThreadedEraEngine::loadAsync(const QString& directory, bool startSystem) {
	post([directory, startSystem](EraEngine& runtime) { runtime.loadAsync(directory, startSystem); });
}
void ThreadedEraEngine::reloadAsync(bool startSystem) { post([startSystem](EraEngine& r) { r.reloadAsync(startSystem); }); }
void ThreadedEraEngine::reload() { post([](EraEngine& r) { r.reload(); }); }
void ThreadedEraEngine::closeGame() { post([](EraEngine& r) { r.closeGame(); }); }
void ThreadedEraEngine::runSystem() { post([](EraEngine& r) { r.runSystem(); }); }
void ThreadedEraEngine::gotoTitle() { post([](EraEngine& r) { r.gotoTitle(); }); }
void ThreadedEraEngine::chooseTitle(int value) { postInput([value](EraEngine& r) { r.chooseTitle(value); }); }
void ThreadedEraEngine::provideInput(qint64 value) { console()->submitInput(value); }
void ThreadedEraEngine::provideInputString(const QString& value) { console()->submitInputString(value); }
void ThreadedEraEngine::executeConsoleCommand(const QString& command) { post([command](EraEngine& r) { r.executeConsoleCommand(command); }); }
void ThreadedEraEngine::resetAppearance() { post([](EraEngine& r) { r.resetAppearance(); }); }
void ThreadedEraEngine::applyConfigEdits(const QVariantMap& edits) {
	post([this, edits](EraEngine& r) {
		const bool ok = r.applyConfigEdits(edits);
		m_configItems = r.configItems();
		r.getConsole()->requestRefresh();
		QMetaObject::invokeMethod(this, [this, ok] { emit configEditsFinished(ok); }, Qt::QueuedConnection);
	});
}
void ThreadedEraEngine::saveConfigFiles() {
	post([this](EraEngine& r) {
		const int written = r.saveConfigFiles();
		QMetaObject::invokeMethod(this, [this, written] { emit configSaveFinished(written); }, Qt::QueuedConnection);
	});
}
