// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "console_backend.h"
#include "gui_manager.h"
#include "game_base_data.h"
#include "effect_controller.h"
#include "audio_pipeline_pool.h"
class EraEngine;
#include "GameView/publication_mailbox.h"
#include <QThread>

// GUI-owned submission interface. No interpreter object or variable storage is
// exposed through this object. All getters read the last published value state.
class ThreadedEraEngine : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(ConsoleBackend* console READ console CONSTANT)
    Q_PROPERTY(GuiManager* gui READ gui CONSTANT)
    Q_PROPERTY(GameBaseData* gameBaseData READ gameBaseData CONSTANT)
    Q_PROPERTY(EffectController* effects READ effects CONSTANT)
    Q_PROPERTY(AudioPipelinePool* audio READ audio CONSTANT)
    Q_PROPERTY(QString gameDirectory READ gameDirectory WRITE setGameDirectory NOTIFY gameDirectoryChanged)
    Q_PROPERTY(bool hasError READ hasError NOTIFY hasErrorChanged)
    Q_PROPERTY(bool defaultTitleVisible READ defaultTitleVisible NOTIFY defaultTitleVisibleChanged)
    Q_PROPERTY(QString loadStage READ loadStage NOTIFY loadHeartbeatChanged)
    Q_PROPERTY(int loadProcessed READ loadProcessed NOTIFY loadHeartbeatChanged)
    Q_PROPERTY(int loadTotal READ loadTotal NOTIFY loadHeartbeatChanged)
    Q_PROPERTY(qint64 loadElapsedMs READ loadElapsedMs NOTIFY loadHeartbeatChanged)
    Q_PROPERTY(bool loadStalled READ loadStalled NOTIFY loadHeartbeatChanged)
    Q_PROPERTY(QString loadFailure READ loadFailure NOTIFY loadFailureChanged)
    Q_PROPERTY(QString titleMenu0 READ titleMenu0 NOTIFY replacementDisplayChanged)
    Q_PROPERTY(QString titleMenu1 READ titleMenu1 NOTIFY replacementDisplayChanged)
    Q_PROPERTY(QString drawLineText READ drawLineText NOTIFY replacementDisplayChanged)
    Q_PROPERTY(QString loadingMessage READ loadingMessage NOTIFY replacementDisplayChanged)
public:
    explicit ThreadedEraEngine(QObject* parent = nullptr);
    ~ThreadedEraEngine() override;
    bool eventFilter(QObject* watched, QEvent* event) override;
    ConsoleBackend* console() { return &m_console; }
    GuiManager* gui() { return &m_gui; }
    GameBaseData* gameBaseData() { return &m_game; }
    EffectController* effects() { return &m_effects; }
    AudioPipelinePool* audio() { return &m_audio; }
    QString gameDirectory() const { return m_state.value("gameDirectory").toString(); }
    bool hasError() const { return m_state.value("hasError").toBool(); }
    bool defaultTitleVisible() const { return m_state.value("defaultTitleVisible").toBool(); }
    QString loadStage() const { return m_state.value("loadStage").toString(); }
    int loadProcessed() const { return m_state.value("loadProcessed").toInt(); }
    int loadTotal() const { return m_state.value("loadTotal").toInt(); }
    qint64 loadElapsedMs() const { return m_state.value("loadElapsedMs").toLongLong(); }
    bool loadStalled() const { return m_state.value("loadStalled").toBool(); }
    QString loadFailure() const { return m_state.value("loadFailure").toString(); }
    QString titleMenu0() const { return m_state.value("titleMenu0").toString(); }
    QString titleMenu1() const { return m_state.value("titleMenu1").toString(); }
    QString drawLineText() const { return m_state.value("drawLineText").toString(); }
    QString loadingMessage() const { return m_state.value("loadingMessage").toString(); }

    Q_INVOKABLE void loadAsync(const QString& directory, bool startSystem = false);
    Q_INVOKABLE void reloadAsync(bool startSystem = false);
    Q_INVOKABLE void reload();
    Q_INVOKABLE void closeGame();
    Q_INVOKABLE void runSystem();
    Q_INVOKABLE void gotoTitle();
    Q_INVOKABLE void chooseTitle(int value);
    Q_INVOKABLE void provideInput(qint64 value);
    Q_INVOKABLE void provideInputString(const QString& value);
    Q_INVOKABLE void executeConsoleCommand(const QString& command);
    Q_INVOKABLE bool debugMode() const;
    Q_INVOKABLE void copyTextToClipboard(const QString& text);
    Q_INVOKABLE QStringList parseWarnings() const { return m_state.value("warnings").toStringList(); }
    Q_INVOKABLE QStringList parseDiagnosticTexts() const { return m_state.value("diagnostics").toStringList(); }
    Q_INVOKABLE QVariantList configItems() const { return m_state.value("configItems").toList(); }
    Q_INVOKABLE void applyConfigEdits(const QVariantMap& edits);
    Q_INVOKABLE void saveConfigFiles();
    Q_INVOKABLE void resetAppearance();
    Q_INVOKABLE bool isLoadingScripts() const { return m_state.value("loading").toBool(); }
    void setGameDirectory(const QString& directory) { loadAsync(directory); }
    void drain();
    Q_INVOKABLE int publicationQueueDepth() const { return static_cast<int>(m_frames.depth()) + m_pendingDepth.load(); }
    Q_INVOKABLE int publicationQueuePeak() const { return m_queuePeak.load(); }
    Q_INVOKABLE QVariantMap performanceSnapshot() const { return m_state.value("performance").toMap(); }
    Q_INVOKABLE QString executionThread() const { return m_state.value("executionThread").toString(); }
signals:
    void gameDirectoryChanged();
    void hasErrorChanged();
    void defaultTitleVisibleChanged();
    void loadHeartbeatChanged();
    void loadFailureChanged();
    void replacementDisplayChanged();
    void scriptsLoadStarted();
    void scriptsLoadProgress(int processed, int total);
    void scriptsLoaded(bool ok);
    void systemStarted();
    void systemFinished();
    void quitRequested();
    void restartRequested();
    void updateCheckRequested(const QString& url, const QString& version);
    void screenshotRequested(const QString& path);
    void frameCaptureRequested(const QString& prefix, int limit);
    void frameCaptureStopRequested();
    void consoleCommandRequested(const QString& command);
    void configDialogRequested();
    void debugDialogRequested();
    void configEditsFinished(bool ok);
    void configSaveFinished(int written);
private:
    struct Frame {
        ConsoleBackend::Publication console;
        QVariantMap engine;
        QVariantMap gui;
        EffectController::RenderMode postEffectMode = EffectController::RenderOff;
        QVariantMap game;
        std::function<void()> auxiliary;
        QSet<QString> sprites;
        void merge(const Frame& earlier) { sprites.unite(earlier.sprites); }
    };
    void post(std::function<void(EraEngine&)> command);
    void publish(ConsoleBackend::Publication output);
    void apply(Frame frame);
    ConsoleBackend m_console;
    GuiManager m_gui;
    GameBaseData m_game;
    EffectController m_effects;
    AudioPipelinePool m_audio;
    EraEngine* m_runtime = nullptr;
    QThread m_thread;
    QTimer m_poll;
    QElapsedTimer m_presenterStall; // GUI-owned finite fallback for occluded render loops.
    PublicationMailbox<Frame, 2> m_frames;
    quint64 m_lastAcceptedOutputSerial = 0; // Actor-owned; GUI reads only atomic queue counters.
    std::optional<Frame> m_pendingFrame; // Complete/coalesced producer state, never a per-line command queue.
    std::atomic<int> m_pendingDepth = 0;
    std::atomic<int> m_queuePeak = 0;
    QElapsedTimer m_metricsClock;
    QVariantMap m_runtimeMetrics;
    QVariantList m_configItems; // Actor-owned; refreshed on load/config edits, never per frame.
    QVariantMap m_state;
    bool m_applying = false;
    bool m_interactivePublication = false; // Actor-owned; one response, never per PRINT.

};
