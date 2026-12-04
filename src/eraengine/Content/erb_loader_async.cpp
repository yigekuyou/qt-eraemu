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
#include "erb_loader.h"
#include "../GameProc/era_parse_table.h"
#include "GameData/game_paths.h"
#include "GameData/ast/name_pool.h"

#include <QCoreApplication>
#include <QDebug>
#include <QFileInfo>
#include <QMetaObject>
#include <QThreadPool>
#include <QtConcurrent/QtConcurrent>
#include <algorithm>

// EMUERA_THREADS=N is an opt-in diagnostic limit; the default remains Qt's pool size.
void ErbLoader::applyThreadLimit() {
    static const int limit = [] {
        bool ok = false;
        const int n = qEnvironmentVariableIntValue("EMUERA_THREADS", &ok);
        return ok && n > 0 ? n : 0;
    }();
    if (limit > 0) QThreadPool::globalInstance()->setMaxThreadCount(limit);
}

ErbLoader::LoadPrep ErbLoader::prepareLoad(const QString& dirPath, int depth) const {
    struct FileScan {
        std::optional<ScannedFile> file;
        FunctionTypes functionTypes;
        LoadTimeVarTypes varTypes;
    };
    // 本函数跑在线程池线程上：这里的 qInfo/计时与 m_async.clock（GUI 侧）互不干扰
    QElapsedTimer prepClock;
    prepClock.start();
    LoadPrep prep;
    setLoadStage(StageEnumerate);
    const QStringList allFiles = collectFiles(dirPath, depth);
    qInfo().noquote() << "[ErbLoader] 预扫描:枚举到" << allFiles.size()
                      << "个 ERB/ERH 文件，目录枚举耗时" << prepClock.elapsed() << "ms";
    // 空目录仍由 onPrepFinished 执行声明就绪回调，随后按零个文件收尾。
    if (allFiles.isEmpty()) return prep;
    // 头文件（.ERH）先行：其 #DIM 为全局、#DEFINE 定义宏
    QStringList headers, scripts;
    for (const QString& f : allFiles) {
        if (f.endsWith(QLatin1String(".erh"), Qt::CaseInsensitive)) headers.append(f);
        else scripts.append(f);
    }
    prep.files = headers + scripts;

    // 强制性的顺序第一阶段：头文件的 #DEFINE 宏表（解析期要用）。此前这一段
    // 既没有日志也没有进度 —— 头文件多、或 SAF 上单次读取慢时，紧随枚举之后
    // 就是一段静默。用心跳的 Read 阶段上报「已读 N/总数」。
    setLoadStage(StageRead, 0, prep.files.size());
    QElapsedTimer macroClock;
    macroClock.start();
    // 头文件一次读取、一次提取宏。预扫描复用文本及读取失败状态。
    HeaderReads headerReads;
    headerReads.reserve(headers.size());
    for (const QString& h : headers) {
        auto text = readFileContent(h);
        if (text) {
            const auto definitions = ErbPreprocessor::collectMacroTable(*text);
            for (auto it = definitions.constBegin(); it != definitions.constEnd(); ++it) {
                prep.macros.insert(it.key());
                prep.macroTable.insert(it.key(), it.value());
            }
        } else {
            noteReadFailure();
        }
        headerReads.insert(h, std::move(text));
        bumpLoadStage(1);
    }

    // 函数返回类型预扫描（只读）。此前是**单线程**顺序读全部 2200+ 个文件，
    // 是「点开目录后长时间没有任何反应」的主因之一；这里并行化（每文件仍只读一次）。
    // prepareLoad 本身已运行在线程池线程上，blockingMapped 会再切出 N 个子任务；
    // QThreadPool 默认允许多个线程，故线程数 >1 时不会自锁，==1 时退化为顺序。
    // 读+解码**一次**，同时产出：(a) 函数返回类型表，(b) 解码后的源文本缓存。
    // 解析阶段复用 (b)，免去 eraTW 约 93MB 的第二次读取 + 解码 + 编码嗅探。
    // 同一次读取里同时产出：函数返回类型 + 用户变量类型（解析阶段要用，
    // 见 LoadTimeVarTypes 的说明）。头文件的 #DIM 是广域，所以按「是否头文件」
    // 分别扫。eraTW 实测这一遍纯文本扫描 <100ms（不读盘、不解码）。
    const QStringList& filesForScan = prep.files;
    // 预扫描用的预处理器快照：本函数是 const，不能改 m_preprocessor；而扫描
    // 必须与后续装载用**同一套**宏/Rename（段起点下标完全一致），所以在本地
    // 复制一份只读实例交给各 worker 线程并发 process()（process 是 const）。
    ErbPreprocessor scanPP;
    scanPP.setRenameMap(m_preprocessor.renameMap());
    scanPP.setMacros(prep.macros);
    scanPP.setMacroTable(prep.macroTable);
    scanPP.setDebugMode(m_preprocessor.debugMode());
    const int threadCount = QThreadPool::globalInstance()->maxThreadCount();
    qInfo().noquote() << "[ErbLoader] 预扫描:读+解码+类型扫描开始" << prep.files.size()
                      << "个文件（头文件" << headers.size() << "个，并行线程"
                      << threadCount << "），宏表耗时" << macroClock.elapsed() << "ms";
    QElapsedTimer scanClock;
    scanClock.start();
    const auto scanOne = [pool = eravar::currentNamePool(), this, &headerReads, &scanPP, &dirPath](const QString& f) {
        eravar::NamePoolScope names(pool);
        FileScan scan;
        const bool isHeader = headerReads.contains(f);
        const auto text = readForScan(f, headerReads);
        if (text) {
            scan.file = scanFileDeclarations(*text, isHeader, scriptNameFor(dirPath, f), f, scanPP,
                                             m_parseTable ? nullptr : &scan.varTypes);
            if (!isHeader) scan.functionTypes = scanFunctionTypes(scan.file->pre);
        }
        // 头文件的读取及失败已在收集宏时计数。
        if (!isHeader) {
            if (!text) noteReadFailure();
            bumpLoadStage(1);
        }
        return scan;
    };
    QList<FileScan> scans;
    if (threadCount > 1) {
        scans = QtConcurrent::blockingMapped(filesForScan, scanOne);
    } else {
        // 线程池只有 1 个线程（拿不到并行度时）：退化为顺序执行。
        // 注意这会显著变慢（eraTW 82MB × 单线程），心跳日志里的进度会一直前进，
        // 但不会「卡住」——真机上看到的就是这条线。
        qWarning() << QCoreApplication::translate("LoadWarnings", "[load] 线程池只有 1 个线程，读+解码退化为串行")
                   << prep.files.size() << QCoreApplication::translate("LoadWarnings", "个文件（Android 上会明显变慢）");
        scans.reserve(prep.files.size());
        for (const QString& f : filesForScan) scans.append(scanOne(f));
    }
    prep.scanned.reserve(prep.files.size());
    for (qsizetype i = 0; i < scans.size(); ++i) {
        auto& scan = scans[i];
        const QString& f = prep.files.at(i);
        if (!scan.file) {
            prep.unreadableFiles.append(f);
            continue;
        }
        prep.scanned.insert(f, std::move(*scan.file));
        for (auto it = scan.functionTypes.cbegin(); it != scan.functionTypes.cend(); ++it)
            prep.functionTypes.insert(it.key(), it.value());
        mergeVarTypes(prep.varTypes, scan.varTypes);
    }
    qInfo().noquote() << "[ErbLoader] 预扫描:读+解码+类型扫描完成" << prep.files.size()
                      << "个文件，" << scanClock.elapsed() << "ms，读取失败"
                      << prep.unreadableFiles.size();
    return prep;
}

void ErbLoader::finishAsync(bool ok) {
    // 统一收尾：先记录阶段耗时（分析「装载慢在哪」的依据），再复位状态，
    // 最后发 loadCompleted。所有退出路径都走这里，避免遗漏复位。
    const qint64 totalMs = m_async.clock.isValid() ? m_async.clock.elapsed() : 0;
    qInfo().noquote() << "[ErbLoader] 异步装载结束 ok=" << ok
                      << " 文件" << m_async.total
                      << " 总耗时" << totalMs << "ms"
                      << " 主线程合并" << m_async.mergeMs << "ms"
                      << " 阶段[枚举+读解码" << m_async.prepMs
                      << " 登记声明" << m_async.registerMs
                      << " 解析" << m_async.parseMs << "]" << "ms";
    if (!ok) {
        qWarning() << QCoreApplication::translate("LoadWarnings", "[ErbLoader] 异步装载失败（ok=false），主线程将按失败收尾:") << m_async.dirPath;
    }
    stopHeartbeat();
    if (m_prepWatcher) disconnect(m_prepWatcher.get(), nullptr, this, nullptr);
    if (m_chunkWatcher) disconnect(m_chunkWatcher.get(), nullptr, this, nullptr);
    if (m_prepWatcher) m_prepWatcher->setFuture(QFuture<LoadPrep>());
    if (m_chunkWatcher) m_chunkWatcher->setFuture(QFuture<ParsedErbFile>());
    m_prepFuture = {};
    m_chunkFuture = {};
    m_asyncTypes.clear();
    m_asyncVarTypes.globalVars.clear();
    m_asyncVarTypes.localVars.clear();
    m_async = AsyncState{};
    emit loadCompleted(ok);
}

// ---------------------------------------------------------------------------
// 装载心跳：后台线程只写原子量，主线程统一读取 → 打印 + 上报
// ---------------------------------------------------------------------------
QString ErbLoader::loadStageName(int stage) {
    switch (stage) {
    case StageEnumerate: return QStringLiteral("枚举文件");
    case StageRead:      return QStringLiteral("读取解码");
    case StageRegister:  return QStringLiteral("登记声明");
    case StageParse:     return QStringLiteral("分块解析");
    case StageMerge:     return QStringLiteral("合并脚本");
    case StageIdle:
    default:             return QStringLiteral("空闲");
    }
}

QString ErbLoader::loadStageGroupName(int stage) {
    switch (stage) {
    // 分块解析（后台）与合并（主线程）交错进行：对 UI 就是同一个阶段。
    case StageParse:
    case StageMerge:    return QStringLiteral("解析与合并脚本");
    case StageEnumerate:return QStringLiteral("枚举脚本文件");
    case StageRead:     return QStringLiteral("读取并解码脚本");
    case StageRegister: return QStringLiteral("登记变量声明");
    case StageIdle:
    default:            return QStringLiteral("空闲");
    }
}

void ErbLoader::setLoadStage(int stage, int done, int total) const {
    m_stage.store(stage, std::memory_order_relaxed);
    // done/total < 0 = 「保持不动」：合并步只切阶段，不回收进度（进度必须单调，
    // 否则心跳里的「已处理/总数」会在「解析」与「合并」之间来回跳）。
    if (done >= 0) m_stageDone.store(done, std::memory_order_relaxed);
    if (total >= 0) m_stageTotal.store(total, std::memory_order_relaxed);
}

void ErbLoader::bumpLoadStage(int n) const {
    m_stageDone.fetch_add(n, std::memory_order_relaxed);
}

void ErbLoader::startHeartbeat() {
    m_hbStage = -1;
    m_hbDone = -1;
    m_hbLogMs = 0;
    m_hbChangeMs = 0;
    m_heartbeat.start();   // 周期由构造函数的 setInterval(1000) 决定
}

void ErbLoader::stopHeartbeat() {
    if (m_heartbeat.isActive()) m_heartbeat.stop();
    m_stage.store(StageIdle, std::memory_order_relaxed);
    m_stageTotal.store(0, std::memory_order_relaxed);
    m_stageDone.store(0, std::memory_order_relaxed);
    m_stageMerged.store(0, std::memory_order_relaxed);
}

void ErbLoader::onHeartbeat() {
    if (!m_async.active) {
        // 装载已结束/被取消：不该再有心跳
        stopHeartbeat();
        return;
    }
    const int stage = m_stage.load(std::memory_order_relaxed);
    const int done = m_stageDone.load(std::memory_order_relaxed);
    const int total = m_stageTotal.load(std::memory_order_relaxed);
    const qint64 elapsedMs = m_async.clock.isValid() ? m_async.clock.elapsed() : 0;
    const bool stageChanged = (stage != m_hbStage);
    const bool progressed = (done != m_hbDone);
    if (stageChanged || progressed) m_hbChangeMs = elapsedMs;
    // 停滞判定：阶段与进度都超过 kStallMs 没动。UI 用它把「慢」和「死」分开
    // （SAF 上单步可能真的要几十毫秒，但十秒毫无动静就值得提醒）。
    const bool stalled = (elapsedMs - m_hbChangeMs) >= kStallMs;
    // 日志限频：阶段变化 / 进度前进 / 至少 5s 一次（**卡住时也照打**：这条
    // 「进度没有变化」的日志正是判断「慢」还是「死」的依据）。
    const bool logDue = stageChanged || progressed || (elapsedMs - m_hbLogMs >= 5000);
    if (logDue) {
        const QString progress = total > 0 ? QStringLiteral("%1/%2").arg(done).arg(total)
                                           : QStringLiteral("%1（总数未知）").arg(done);
        const int merged = m_stageMerged.load(std::memory_order_relaxed);
        qInfo().noquote() << "[ErbLoader] 装载心跳: 阶段=" << loadStageName(stage)
                          << "进度=" << progress << "已耗时" << elapsedMs << "ms"
                          << (stalled ? QStringLiteral("（进度停滞，可能卡在文件访问）") : QString())
                          << (stage == StageMerge ? QStringLiteral("已并入 %1 个").arg(merged)
                                                  : QString())
                          << (m_readFailures.load(std::memory_order_relaxed) > 0
                                  ? QStringLiteral("读取失败 %1 个").arg(
                                        m_readFailures.load(std::memory_order_relaxed))
                                  : QString());
        m_hbLogMs = elapsedMs;
    }
    if (stageChanged) m_hbStage = stage;
    if (progressed || stageChanged) m_hbDone = done;
    // ---- UI：一次心跳 = 一份完整快照 ----
    // 阶段名用粗粒度（解析/合并交错时 1Hz 采样会来回跳，UI 文案不能跟着闪），
    // 计数用同一口径的单调值；UI 侧（EraEngine 的 loadStage/loadProcessed/…）
    // 只认这一条信号，因此进度条、阶段文案、已耗时、停滞提示天然一致。
    emit loadHeartbeat(stage, loadStageGroupName(stage), done, total > 0 ? total : 0,
                       elapsedMs, stalled);
    // 兼容：没有总量可报的阶段（枚举）仍按旧口径发 loadProgress，让外部
    // 「只看 loadProgress」的消费者也能看到动静。
    if ((progressed || stageChanged) && total <= 0) emit loadProgress(done, 0);
}

void ErbLoader::loadDirectoryAsync(const QString& dirPath, int depth) {
    // 先留痕再校验：这一步之前的任何一次「静默 return」都会让 UI 永远停在
    // 「正在装载脚本」（loadCompleted 不发 → scriptsLoaded 永不到来）。
    // 独立装载器的 QFileInfo(content://…) 校验可能触发 provider 往返；
    // 引擎提供共享树时只查快照。先打印以区分「卡在校验里」和「根本没进来」。
    qInfo().noquote() << "[ErbLoader] 异步装载开始:"
                      << (GamePaths::isContent(dirPath)
                              ? QStringLiteral("[content URI] ") + dirPath
                              : dirPath);
    if (m_async.active) {
        // 正常调用链（loadAsync/reloadAsync）都会先 stopAsyncLoad() 复位 active，
        // 能走到这里只可能是旁路调用 —— 大声报错并按失败收尾，绝不悬挂界面。
        qWarning() << QCoreApplication::translate("LoadWarnings", "[load] 上一轮异步装载仍在进行，拒绝装载:") << dirPath;
        emit loadCompleted(false);
        return;
    }
    if (dirPath.isEmpty() || (m_fileSystem ? !m_fileSystem->treeDirectory(dirPath)
                                          : !QFileInfo(dirPath).isDir())) {
        qWarning() << QCoreApplication::translate("LoadWarnings", "[load] ERB 目录无效:") << dirPath
                   << (GamePaths::isContent(dirPath)
                           ? QCoreApplication::translate("LoadWarnings", "（content URI 可能已失效/权限被收回：请重新选择游戏目录）")
                           : QCoreApplication::translate("LoadWarnings", "（目录不存在或不可读）"));
        emit loadCompleted(false);
        return;
    }
    m_async = AsyncState{};
    m_async.active = true;
    m_async.ok = true;
    m_async.dirPath = dirPath;
    m_async.depth = depth;
    m_async.clock.start();
    m_readFailures.store(0, std::memory_order_relaxed);
    applyThreadLimit();
    qInfo().noquote() << "[ErbLoader] 异步装载参数: 并行" << (m_parallel ? "是" : "否")
                      << "块大小" << kDefaultChunkSize << "线程池"
                      << QThreadPool::globalInstance()->maxThreadCount();
    // 先落到「枚举」阶段：后台任务还没被线程池调度起来的这几十毫秒里，
    // 任何心跳/取消日志都不该显示「空闲」。
    setLoadStage(StageEnumerate, 0, 0);
    startHeartbeat();

    const auto generation = ++m_generation;
    m_prepWatcher = std::make_unique<QFutureWatcher<LoadPrep>>();
    m_chunkWatcher = std::make_unique<QFutureWatcher<ParsedErbFile>>();
    connect(m_prepWatcher.get(), &QFutureWatcher<LoadPrep>::finished, this, [this, generation] {
        if (generation == m_generation && m_async.active && m_prepFuture.isFinished() && m_prepFuture.isValid()) onPrepFinished();
    });
    connect(m_chunkWatcher.get(), &QFutureWatcher<ParsedErbFile>::finished, this, [this, generation] {
        // setFuture(QFuture<ParsedErbFile>()) below also emits finished on some
        // Qt versions.  That empty future is only cleanup; it must never be
        // treated as an empty parsed chunk, otherwise loading stops after the
        // first merge batch.
        if (generation == m_generation && m_async.active
            && m_chunkFuture.isValid() && m_chunkFuture.isFinished()) {
            onChunkFinished();
        }
    });
    // Rename must be installed before the declaration/preprocessing snapshot,
    // not after background preparation has already consumed the source.
    tryAutoLoadRename(dirPath);
    m_prepFuture = QtConcurrent::run([pool = eravar::currentNamePool(), this, dirPath, depth] { eravar::NamePoolScope names(pool); return prepareLoad(dirPath, depth); });
    m_prepWatcher->setFuture(m_prepFuture);
}

void ErbLoader::cancelLoad() {
    if (!m_async.active) return;
    qInfo().noquote() << "[ErbLoader] 异步装载被取消:"
                      << loadStageName(loadStage()) << m_stageDone.load() << "/" << m_stageTotal.load();
    m_async.cancelled = true;
    stopHeartbeat();
    m_prepFuture.cancel();
    m_chunkFuture.cancel();
}

void ErbLoader::cancelAndWait() {
    ++m_generation;
    cancelLoad();
    if (m_prepFuture.isRunning()) m_prepFuture.waitForFinished();
    if (m_chunkFuture.isRunning()) m_chunkFuture.waitForFinished();
    // QtConcurrent::mapped 可能已经完成但 watcher 尚未送出 finished；先断开
    // 已排队的完成通知，避免下一轮装载误消费旧 future 的结果。
    if (m_prepWatcher) disconnect(m_prepWatcher.get(), nullptr, this, nullptr);
    if (m_chunkWatcher) disconnect(m_chunkWatcher.get(), nullptr, this, nullptr);
    m_prepWatcher.reset();
    m_chunkWatcher.reset();

    m_prepFuture = {};
    m_chunkFuture = {};
    const bool debugMode = m_preprocessor.debugMode();
    m_preprocessor = ErbPreprocessor{};
    m_preprocessor.setDebugMode(debugMode);
    m_async = AsyncState{};
    m_asyncTypes.clear();
    m_asyncVarTypes.globalVars.clear();
    m_asyncVarTypes.localVars.clear();
    m_logicalLines.clear();
    stopHeartbeat();
    m_readFailures.store(0, std::memory_order_relaxed);
}

void ErbLoader::onPrepFinished() {
    const auto generation = m_generation;
    if (m_async.cancelled) {
        finishAsync(false);
        return;
    }
    LoadPrep prep = m_prepFuture.takeResult();
    m_prepWatcher->setFuture(QFuture<LoadPrep>());
    m_prepFuture = {};
    m_async.prepMs = m_async.clock.isValid() ? m_async.clock.elapsed() : 0;
    m_async.total = prep.files.size();
    if (!prep.unreadableFiles.isEmpty()) {
        reportReadFailures(prep.unreadableFiles);
        finishAsync(false);
        return;
    }
    // _Rename.csv：未显式设置时按目录自动探测（对齐 C# 从 CsvDir 读取）
    if (m_preprocessor.renameMap().isEmpty()) {
        tryAutoLoadRename(m_async.dirPath);
    }
    m_preprocessor.setMacros(prep.macros);
    m_preprocessor.setMacroTable(prep.macroTable);
    m_asyncTypes = prep.functionTypes;
    m_asyncVarTypes = prep.varTypes;   // 解析期只读的用户变量类型快照
    m_async.files = prep.files;
    // 复用预扫描的产物（每文件：预处理行 + 声明扫描 + 告警，一份值一个生命期）
    m_async.scanned = std::move(prep.scanned);
    {
        // 先登记 #DIM/#DIMS（按预处理后的行），再让分块并行构建 AST。
        // **这一段在 GUI 线程上**（要写解析表，之后并行解析只读它），且此前
        // 完全没有日志：eraTW 桌面实测数秒，Android 上更久 —— 界面在这段时间
        // 是真的冻住的（心跳定时器也发不出来，主线程被占），所以必须在进入前
        // 打一行、并每隔一段再打一行进度，否则真机上就是「毫无反应」。
        setLoadStage(StageRegister, 0, m_async.total);
        qInfo().noquote() << "[ErbLoader] 登记声明(#DIM/#DIMS/#GLOBAL…)开始（主线程）:"
                          << m_async.total << "个文件（预扫描已按头文件分开扫过）";
        QElapsedTimer registerClock;
        registerClock.start();
        // 登记消费预扫描的 Scan：不重新预处理、不重新扫描（同一份源码只扫一次）。
        const bool declarationsReady = preRegisterDeclarations(m_async.files, m_async.scanned);
        // 回调允许取消/重入；旧世代不得继续解析，也不得收尾新世代。
        if (generation != m_generation || !m_async.active) return;
        if (!declarationsReady || m_async.cancelled) {
            finishAsync(false);
            return;
        }
        m_async.registerMs = registerClock.elapsed();
        qInfo().noquote() << "[ErbLoader] 登记声明完成:" << m_async.registerMs << "ms";
    }
    m_async.parsed = 0;
    m_async.merged = 0;

    // 预扫描（列举 + 宏表 + 函数返回类型）已在后台完成：这里能看出它为 UI
    // 首帧前贡献了多少等待时间。
    qInfo().noquote() << "[ErbLoader] 异步预扫描完成(读文件+函数/变量类型)"
                      << m_async.clock.elapsed() << "ms，" << m_async.total << "个文件，读取失败"
                      << m_readFailures.load(std::memory_order_relaxed);
    emit loadProgress(0, m_async.total);
    if (generation == m_generation && m_async.active) scheduleNextChunk();
}

void ErbLoader::scheduleNextChunk() {
    if (m_async.cancelled) {
        finishAsync(false);
        return;
    }
    const int chunk = kDefaultChunkSize;
    if (m_async.parsed >= m_async.total) {
        finishAsync(m_async.ok);
        return;
    }
    QList<int> indices;
    const int end = m_async.parsed + qMin(chunk, m_async.total - m_async.parsed);
    indices.reserve(end - m_async.parsed);
    for (int i = m_async.parsed; i < end; ++i) indices.append(i);
    if (QThreadPool::globalInstance()->maxThreadCount() > 1) {
        // Start the largest files first so a long script at the end of a
        // chunk is less likely to leave the rest of the pool idle.
        const auto rowCount = [this](int index) {
            return m_async.scanned.constFind(m_async.files.at(index))->pre.size();
        };
        std::stable_sort(indices.begin(), indices.end(), [&](int a, int b) {
            return rowCount(a) > rowCount(b);
        });
    }
    // 阶段=解析：心跳据此上报「解析 已调度/总数」。分块序号 + 文件区间一并打印，
    // Android 上「解析到第几块」就是判断是慢还是死的唯一依据。
    ++m_async.chunkIndex;
    m_async.chunkStartedMs = m_async.clock.isValid() ? m_async.clock.elapsed() : 0;
    setLoadStage(StageParse, m_async.parsed, m_async.total);
    qInfo().noquote() << "[ErbLoader] 分块解析 #" << m_async.chunkIndex
                      << "文件 [" << m_async.parsed << "," << end << ")"
                      << "/" << m_async.total << "（已耗时" << m_async.chunkStartedMs << "ms）";
    const FunctionTypes types = m_asyncTypes;
    // 用户变量类型快照同样是「本次 mapped 运行期间只读」，按值捕获
    //（QHash 隐式共享，拷贝很便宜）。
    const LoadTimeVarTypes varTypes = m_asyncVarTypes;
    // 复用预扫描的产物（m_async.scanned 在本次 mapped 运行期间只读，直到
    // onChunkFinished 才回收 —— 无并发写）：构建期因此**不再预处理**这份文本。
    m_chunkFuture = QtConcurrent::mapped(std::move(indices),
        [pool = eravar::currentNamePool(), this, types, varTypes](int index) {
            eravar::NamePoolScope names(pool);
            const QString& file = m_async.files.at(index);
            const auto it = m_async.scanned.constFind(file);
            Q_ASSERT(it != m_async.scanned.constEnd());
            const ParallelParseInputs inputs{&types, &varTypes, it.value()};
            return parseOneFileReadOnly(file, inputs, m_async.dirPath, index);
        });
    m_chunkWatcher->setFuture(m_chunkFuture);
}

void ErbLoader::onChunkFinished() {
    if (m_async.cancelled) {
        finishAsync(false);
        return;
    }
    QList<ParsedErbFile> parsed = m_chunkFuture.results();
    // results() 复制结果：先释放 future/watcher 的原件，再开始修改和合并行数据。
    m_chunkWatcher->setFuture(QFuture<ParsedErbFile>());
    m_chunkFuture = {};
    const int n = parsed.size();
    // 本块后台解析已完成：立即释放这批复用过的预处理行与扫描（用完即弃）
    const int base = m_async.parsed;
    for (int i = base; i < base + n && i < m_async.files.size(); ++i)
        m_async.scanned.remove(m_async.files.at(i));
    m_async.parsed += n;
    // 进度按「后台解析完成」的文件数单调推进（合并步不回收它）
    setLoadStage(StageParse, m_async.parsed, m_async.total);
    if (n == 0) {
        qWarning() << QCoreApplication::translate("LoadWarnings", "[ErbLoader] 分块解析 #") << m_async.chunkIndex
                   << QCoreApplication::translate("LoadWarnings", "返回 0 个结果（future 结果丢失），提前结束装载");
        finishAsync(m_async.ok);
        return;
    }
    // 本块后台解析耗时（wall time：调度 → 全部结果就绪）
    const qint64 nowMs = m_async.clock.isValid() ? m_async.clock.elapsed() : 0;
    const qint64 chunkParseMs = nowMs - m_async.chunkStartedMs;
    m_async.parseMs += chunkParseMs;
    qInfo().noquote() << "[ErbLoader] 分块解析 #" << m_async.chunkIndex << "完成:"
                      << n << "个文件，" << chunkParseMs << "ms（累计解析" << m_async.parseMs << "ms）";
    // Restore file order before publishing any labels or diagnostics.
    std::sort(parsed.begin(), parsed.end(), [](const auto& a, const auto& b) {
        return a.loadIndex < b.loadIndex;
    });
    m_async.pending = std::move(parsed);
    mergeStep();
}

// 主线程合并「一小批」：把一整块（kDefaultChunkSize）解析结果拆成多次
// 事件循环往返，单次阻塞 ≈ kMergeBatch × 每文件合并耗时（eraTW ~10ms）。
void ErbLoader::mergeStep() {
    if (m_async.cancelled) {
        finishAsync(false);
        return;
    }
    QElapsedTimer mergeClock;
    mergeClock.start();
    // 只切阶段，不动进度（done 由 scheduleNextChunk/onChunkFinished 单调推进）；
    // 「已并入」另用 m_stageMerged 单独上报。
    setLoadStage(StageMerge);
    int n = 0;
    while (n < kMergeBatch && m_async.pendingPos < m_async.pending.size()) {
        ParsedErbFile& pf = m_async.pending[m_async.pendingPos];
        if (!mergeParsedFile(std::move(pf))) m_async.ok = false;
        ++m_async.pendingPos;
        ++n;
    }
    m_async.mergeMs += mergeClock.elapsed();
    m_async.merged += n;
    m_stageMerged.store(m_async.merged, std::memory_order_relaxed);
    // 合并阶段的 UI 进度：口径是「已并入解析表的文件数」（与心跳的「已解析」
    // 同属分块流水线，但这里才是这一阶段的真实进度；心跳不在本阶段上报）。
    const auto generation = m_generation;
    emit loadProgress(m_async.merged, m_async.total);
    if (generation != m_generation || !m_async.active) return;

    if (m_async.pendingPos < m_async.pending.size()) {
        // 还有待并：让主线程回事件循环后再继续（保持 UI 响应）
        QMetaObject::invokeMethod(this, [this, generation = m_generation] {
            if (generation == m_generation && m_async.active) mergeStep();
        }, Qt::QueuedConnection);
        return;
    }
    m_async.pending.clear();
    m_async.pendingPos = 0;
    // 本块全部并入：继续下一块的解析
    QMetaObject::invokeMethod(this, [this, generation = m_generation] {
        if (generation == m_generation && m_async.active) scheduleNextChunk();
    }, Qt::QueuedConnection);
}

