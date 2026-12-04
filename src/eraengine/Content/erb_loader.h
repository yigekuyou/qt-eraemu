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
#ifndef ERB_LOADER_H
#define ERB_LOADER_H

#include <QObject>
#include <QHash>
#include <QString>
#include <QStringList>
#include <QList>
#include <QFile>
#include <QTextStream>
#include <QPair>
#include <QElapsedTimer>
#include <QFutureWatcher>
#include <QTimer>
#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include "text_encoding.h"
#include "GameData/file_system_io.h"
#include "ast/logical_line.h"
#include "ast/ast_builder.h"
#include "ast/operand_type.h"
#include "erb_preprocessor.h"
#include "ast/parse_diagnostic.h"
#include "GameProc/script_data.h"
#include "declaration_scan.h"   // declscan::Scan：一次扫描，随文件数据传递

class EraParseTable;
class FileSystem;
struct DirNode;

// ---------------------------------------------------------------------------
// 一个文件的**预扫描产物**：一次预处理（行）+ 对同一批行的一次声明扫描
//   · pre      —— 预处理一趟的行（ErbPreprocessed：一份文本 + 行跨度），
//                 构建期直接消费，不再对同一份文本预处理第二趟；
//   · scan     —— 对**这批行**的声明扫描（declscan::scanScript 的唯一一份结果）；
//   · warnings —— 那一次预处理的告警（构建期沿用，不重跑）。
//
// 三者同源（同一次读取、同一次预处理），装在一个值里一起走：预登记、类型快照、
// 构建、装载读的都是这里的东西。此前这些字段各自散在若干 map 里（decoded 的
// 文本、scans 的扫描、构建期重建的行），同一份文本因此被预处理两次。
// ---------------------------------------------------------------------------
struct ScannedFile {
    ErbPreprocessed pre;
    declscan::Scan scan;
    QStringList warnings;   // 这一次预处理的告警（构建期直接沿用）
};

// ---------------------------------------------------------------------------
// 一个 ERB 文件解析结果（可在线程中独立产出，随后在主线程合并）
// ---------------------------------------------------------------------------
struct ParsedErbFile {
    QString scriptName;
    QString path;
    // 文件在本轮目录装载中的确定性序号；-1 表示单文件/工具路径。
    qint64 loadIndex = -1;
    ScriptData script;
    // 这些行的声明扫描（**同一份源码的唯一一份**扫描结果）。
    // 由预扫描（ErbLoader::scanFileDeclarations）产出并随行数据一路传到
    // EraParseTable::loadScript —— 于是「预登记 / 类型快照 / 装载」读的是同一个
    // Scan，同一个文件在整条流水线上只被扫一次。空 = 没扫过（自扫一次）。
    declscan::Scan declScan;
    QStringList warnings;                                       // 预处理层面告警
    ParseDiagnostics diagnostics;                               // 结构化诊断（分级+代码+位置）
};

// ---------------------------------------------------------------------------
// 装载期可见的「用户变量类型」快照（预扫描产出，解析线程只读）
//
// 定位：**兜底的类型表**。#DIM/#DIMS 的权威登记是「先登记」阶段
// （ErbLoader::preRegisterDeclarations → EraParseTable），解析线程查询时
// 优先查已登记的变量表（resolveExpr / parseOneFile 的 declaredType），
// 只有查不到（例如未预登记的调用路径）才退回本表。
//
// 只带**类型**：维数 / 初值 / const / CHARADATA 等不在表内 —— 那些由
// loadScript 登记进变量表，markLoadComplete 收尾时就地定型到 AST 节点上。
// ---------------------------------------------------------------------------
struct LoadTimeVarTypes {
    QHash<QString, OperandType> globalVars;                 // 变量名(大写) -> 类型
    // 段身份文本（eravar::segmentKeyText）-> 变量名(大写) -> 类型。
    // **不是函数名**：同名 @F 出现在两份脚本/两个段里时，私有类型互不覆盖。
    QHash<QString, QHash<QString, OperandType>> localVars;

    // 作用域查询：段私有优先，其次广域（与 VariableTable::typeOf 同序）
    [[nodiscard]] OperandType typeOf(const QString& name, const QString& scopeKey) const;
};

// ERB 脚本装载器
//
// 现在直接产出「完整 AST」：读文件 -> 逐行 AstBuilder::build -> QList<LogicalLine>。
// 表达式归约复用 AST 缓存；**支持并行装载**：
//   预扫描(函数返回类型 + 用户变量类型) -> 分块并行解析(线程内私有缓存)
//   -> 主线程按序合并 -> markLoadComplete。
class ConstantTable;

class ErbLoader : public QObject {
    Q_OBJECT

public:
    // Keep the existing API spelling while sharing all three values with CSV.
    using DirectoryLoadOrder = DirectoryLoadMode;

    explicit ErbLoader(QObject* parent = nullptr);
    ~ErbLoader() override;

    // Load ERB files
    // root：脚本名的基准目录（脚本名 = 相对 root 的路径，对齐 C# Config.GetFiles）。
    // 缺省时回落到「文件名」——仅供单文件装载使用。
    // scan：该文件的预扫描结果（可空 = 还没扫过，buildAst 扫一次并随
    // BuiltAst::scan 交回，见 buildAst）。目录装载把预扫描的 Scan 传进来，因此
    // 「登记 + 构建 + 装载」共用同一份扫描。
    // scanned：该文件的**预扫描产物**（预处理行 + 声明扫描 + 告警，可空）。
    // 目录装载的预扫描已经预处理过这份字节，把同一份产物传进来 —— 于是这个
    // 文件在整条流水线上「读盘一次、预处理一次」（见 ScannedFile）。传空 =
    // 调用方手里没有（单文件装载）：这里读一次、预处理一次。
    bool loadFile(const QString& filePath, const QString& root = QString(),
                  const ScannedFile* scanned = nullptr, qint64 loadIndex = -1);
    // 任何 ERB/ERH 读取失败都在声明预登记之前结束本轮目录装载。
    bool loadDirectory(const QString& dirPath, int depth = 0);

    // ---- 异步装载（分块：后台解析 -> 主线程合并，不阻塞 UI）----
    // 完成/进度通过 loadProgress / loadCompleted 信号上报；最终仍需调用方
    // 在 loadCompleted(true) 时执行 EraParseTable::markLoadComplete()（声明定稿 + 全体脚本就地定型/重绑 + 诊断）。
    void loadDirectoryAsync(const QString& dirPath, int depth = 0);
    [[nodiscard]] bool isLoading() const { return m_async.active; }
    void cancelLoad();
    // 停止后台任务并等待其退出；调用后释放 loader 持有的脚本/拍平结果。
    void cancelAndWait();

    // ---- 装载阶段（诊断心跳 / UI 阶段文案）----
    //
    // 异步装载是一条「后台读+解析 → 主线程登记/合并」的长流水线：eraTW 在
    // 桌面 12 线程上也要 ~15s，在 Android SAF（每个文件都是一次
    // DocumentsContract 往返 + ContentResolver 读取）上是数分钟量级。此前
    // 只有阶段边界的几条日志，中间窗口完全静默 —— 真机上表现为「卡在正在
    // 装载脚本、logcat 再无输出」，无法判断是慢还是死。
    //
    // 这里把阶段 + 计数器做成**原子量**（后台线程只写，无锁无分配），由主线程
    // 的心跳定时器统一读取、打印与上报：日志与进度因此天然单调、限频，且不会
    // 出现多线程交叉写日志。
    enum LoadStage {
        StageIdle = 0,   // 未装载
        StageEnumerate,  // 枚举 ERB/ERH 文件（含子目录递归）
        StageRead,       // 读取 + 解码 + 函数/变量类型预扫描（后台并行）
        StageRegister,   // 登记 #DIM/#DIMS 声明并结算（主线程）
        StageParse,      // 后台分块解析（QtConcurrent）
        StageMerge,      // 主线程把解析结果并入解析表
    };
    [[nodiscard]] static QString loadStageName(int stage);
    // 上报给 UI 的「粗阶段名」：分块解析与合并是同一段流水线的两半（每块解析完
    // 立刻合并，1Hz 采样会来回跳 —— UI 文案不能跟着闪），故归为同一个名字。
    [[nodiscard]] static QString loadStageGroupName(int stage);
    [[nodiscard]] int loadStage() const { return m_stage.load(std::memory_order_relaxed); }
    // 「阶段/进度多久没变化」判定为停滞的阈值（ms）：心跳日志与 UI 提示共用。
    static constexpr qint64 kStallMs = 10000;

    // Borrowed snapshot owner; finish/cancel loading before replacing or refreshing it.
    void setFileSystem(const FileSystem* fileSystem) { m_fileSystem = fileSystem; }

    // 并行装载开关（默认开启；线程数由 applyThreadLimit() 决定 —— 见 .cpp）
    void setCsvDirectory(const QString& csv) { m_csvDirectory = csv; }
    void setSortWithFilename(bool sort) { m_sortWithFilename = sort; }
    [[nodiscard]] bool sortWithFilename() const { return m_sortWithFilename; }
    void setParallelLoad(bool on) { m_parallel = on; }
    void setDirectoryLoadOrder(DirectoryLoadOrder order) { m_directoryLoadOrder = order; }
    [[nodiscard]] DirectoryLoadOrder directoryLoadOrder() const { return m_directoryLoadOrder; }
    // Only Configured obeys this switch; the two legacy modes always recurse.
    void setSearchSubdirectory(bool recursive) { m_searchSubdirectory = recursive; }
    [[nodiscard]] bool searchSubdirectory() const { return m_searchSubdirectory; }

    // 文本读取编码（Auto = 逐文件嗅探；可强制 UTF-8 / Shift-JIS）
    void setReadEncoding(TextEncoding enc) { m_readEncoding = enc; }
    [[nodiscard]] TextEncoding readEncoding() const { return m_readEncoding; }

    // CSV 常量名表（解析期把「常量名下标」识别为字符串，对齐 C# ConstantData）
    void setConstantTable(const ConstantTable* table) { m_constantTable = table; }

    // 全部声明结算后、构建任何 AST 前同步调用；false 中止本轮目录装载。
    // 未设置时保留独立 loader 的行为；回调在装载线程（异步时为主线程）运行。
    void setDeclarationsReadyCallback(std::function<bool()> callback);

    // ---- 预处理配置（_Rename.csv / #DEFINE 宏 / 调试模式）----
    void setRenameMap(const ErbPreprocessor::RenameMap& map) { m_preprocessor.setRenameMap(map); }
    // 从 CSV 目录加载 _Rename.csv（对齐 C# ParserMediator.LoadEraExRenameFile）
    bool loadRenameFile(const QString& filePath);
    void setAutoLoadRename(bool enabled) { m_autoLoadRename = enabled; }
    void setDebugMode(bool on) { m_preprocessor.setDebugMode(on); }
    [[nodiscard]] const ErbPreprocessor& preprocessor() const { return m_preprocessor; }

    // Set parse table for AST cache + notifications
    void setParseTable(EraParseTable* parseTable);

    // Access loaded AST lines
    QHash<QString, QList<LogicalLine>> getLoadedScripts() const;

    bool scriptExists(const QString& scriptName) const;
    QString resolveScriptName(const QString& scriptName) const;
    QHash<QString, QList<LogicalLine>> getLoadedScriptsCI() const;

    QList<LogicalLine> getLogicalLines(const QString& scriptName);
    QList<LogicalLine> getLogicalLinesCI(const QString& scriptName);

    int getScriptLineCount(const QString& scriptName) const;
    QString getScriptPath(const QString& scriptName) const;
    // 已合并进解析表的 ERB/ERH 文件数（含成功读取的空文件，= ScriptData 条目数）。
    // 没有第二份「脚本清单」：装载表里有多少条 ScriptData，这里就是多少，
    // 日志/入口检查/DBus 统计都读它。独立装载器（未接解析表）退回行存储
    // m_logicalLines 的条目数 —— 那种模式下没有 ScriptData，它是唯一存储。
    [[nodiscard]] int loadedFileCount() const;

signals:
    void parseLineReady(const QString& scriptName, int lineNumber, const QString& lineContent);
    void parseError(const QString& errorMessage);

    // 异步装载进度（processed / total 文件数）与完成
    void loadProgress(int processed, int total);
    // 装载心跳快照（主线程每秒一次，驱动 UI 的「正在装载」显示）：
    //   stage/name  = 当前阶段（LoadStage / 中文名，见 loadStageGroupName）
    //   done/total  = 该阶段已处理/总数（total<=0 表示总数未知）
    //   elapsedMs   = 本轮装载已耗时
    //   stalled     = done/stage 超过 kStallMs 没变化（慢还是死，UI 上就能分辨）
    // UI 不再自己拼「进度 + 阶段」，一律绑这个快照（EraEngine 的 loadStage/… 属性）。
    void loadHeartbeat(int stage, const QString& name, int done, int total,
                       qint64 elapsedMs, bool stalled);
    void loadCompleted(bool ok);

private:
    using FunctionTypes = QHash<QString, OperandType>;   // 函数名(大写) -> 返回类型

    // 装载准备（后台线程）：目录列举 + _Rename + 宏表 + 函数返回类型预扫描
    struct LoadPrep {
        QStringList files;      // 排序后的全部 .erb/.erh（头文件在前）
        QHash<QString, QString> renames;
        QSet<QString> macros;
        ErbPreprocessor::MacroTable macroTable;
        FunctionTypes functionTypes;
        LoadTimeVarTypes varTypes;   // 用户变量类型（解析阶段要用的「提前量」）
        // 每文件的**预扫描产物**（path -> 预处理行 + 声明扫描 + 告警）。
        // 预扫描时一次读取、一次解码、一次预处理产出；解析阶段直接消费，
        // 于是「同一份文本被预处理两次」不再存在。分块消费后即从 map 移除，
        // 峰值内存 ≈ 全部文件的预处理行（见 ErbPreprocessed 的内存说明）。
        QHash<QString, ScannedFile> scanned;
        // 失败的路径不进入 scanned。非空时禁止发布宏、声明或 AST。
        QStringList unreadableFiles;
    };
    LoadPrep prepareLoad(const QString& dirPath, int depth) const;
    static QString scriptNameFor(const QString& root, const QString& filePath);
    static void mergeVarTypes(LoadTimeVarTypes& dest, const LoadTimeVarTypes& src);
    // 主线程合并「一小批」（见 kMergeBatch）：把一整块解析结果拆成多次
    // 事件循环往返，单次阻塞从 ~80ms 降到 ~10ms（UI 抖动更平）。
    void mergeStep();

    // 异步装载状态机
    struct AsyncState {
        bool active = false;
        bool cancelled = false;
        bool ok = true;
        int total = 0;
        int parsed = 0;         // 已完成后台解析的文件数（切片游标）
        int merged = 0;         // 已并入解析表的文件数（进度用）
        int chunkIndex = 0;     // 已调度的分块序号（诊断日志用）
        int depth = 0;
        QString dirPath;
        QStringList files;      // 已排序（头文件优先），供分块切片
        // path -> 预扫描产物（预处理行 + 声明扫描 + 告警）。分块解析消费后即释放
        //（与 decoded/scans 曾经的两份 map 合成了一份：同一个键、同一个生命期）。
        QHash<QString, ScannedFile> scanned;
        // 待并入的结果队列（一整块解析完先入队，再由 mergeStep 分批消费）
        QList<ParsedErbFile> pending;
        int pendingPos = 0;
        QElapsedTimer clock;    // 异步装载总耗时（分析用）
        qint64 mergeMs = 0;     // 主线程合并累计（分析用）
        // 阶段耗时（分析用）：后台 prep 完成时刻 / 声明登记耗时 / 分块解析累计
        qint64 prepMs = 0;
        qint64 registerMs = 0;
        qint64 parseMs = 0;
        qint64 chunkStartedMs = 0;   // 当前块开始解析的时刻（clock 口径）
    };
    AsyncState m_async;
    void finishAsync(bool ok);   // 统一收尾：记录耗时 -> 复位 -> 发 loadCompleted
    std::unique_ptr<QFutureWatcher<LoadPrep>> m_prepWatcher;
    std::unique_ptr<QFutureWatcher<ParsedErbFile>> m_chunkWatcher;   // QtConcurrent::mapped 的结果
    QFuture<LoadPrep> m_prepFuture;
    QFuture<ParsedErbFile> m_chunkFuture;
    FunctionTypes m_asyncTypes;
    LoadTimeVarTypes m_asyncVarTypes;   // 预扫描产出；分块解析期间只读
    quint64 m_generation = 0;

private slots:
    void onPrepFinished();
    void onChunkFinished();

private:
    void scheduleNextChunk();
    static void applyThreadLimit();
    static void reportReadFailures(const QStringList& files);

    // ---- 装载心跳（主线程定时器；后台线程只写下面这批原子量）----
    void onHeartbeat();
    // 阶段切换 / 进度推进（后台线程可调用：只写原子量，无锁无分配）。
    void setLoadStage(int stage, int done = -1, int total = -1) const;
    void bumpLoadStage(int n = 1) const;
    void noteReadFailure() const { m_readFailures.fetch_add(1, std::memory_order_relaxed); }
    void startHeartbeat();
    void stopHeartbeat();

    // 递归收集 .erb/.erh 文件（确定性顺序）
    QStringList collectFiles(const QString& dirPath, int depth) const;
    QStringList collectFiles(const DirNode& tree, int depth) const;

    // 供线程内使用：只读函数类型表 + 用户变量类型表（+ 当前函数作用域）
    // quiet=true：解析失败时不打印（用于赋值右值的临时归约，见 AstBuilder::build）
    // foldConstants=true：把 `#DIM CONST` 标量折成字面量（与收尾流水线
    //   loadpass::parseScopedExpression 的 foldConstants=true 同一实现：查值
    //   走 VariableTable::constantValue）。赋值左值必须以它解析 —— 左值在收尾
    //   不再重解析，构建期就必须与收尾那趟逐节点相同。
    QSharedPointer<ExpressionNode> resolveExpr(const QString& expr, const FunctionTypes& types,
                                               bool quiet, const LoadTimeVarTypes* varTypes,
                                               const QString& scope, bool ignoreTripleSymbols,
                                               bool foldConstants = false) const;

    // 预扫描：收集函数返回类型（#FUNCTION → Int，#FUNCTIONS → Str）
    FunctionTypes scanFunctionTypes(const ErbPreprocessed& lines) const;

    // 预扫描一个文件：预处理**一次** + 声明扫描**一次**，返回这份 Scan。
    // 判据只有 declscan::scanScript 一份（.ERH 的文件级 # 行是广域；.ERB 里
    // 只有**紧跟函数标签**的 # 行才算声明），所以类型快照、预登记、loadScript
    // 三处读的是同一份结果 —— 不是三次扫描，也不是三套判定。
    //   scriptName     = 脚本名（段身份的一半，= scriptNameFor(root, path)）；
    //   diagnosticName = 位置里的文件名（登记诊断用；= 该文件的路径）。
    //   pp             = 与后续装载**同一套宏表/换字表**的预处理器（段起点行必须
    //                    按预处理后的行序计，否则与 loadScript 不一致）。
    //   varTypes       = 可空；非空时把「类型快照」也摊平进去。
    [[nodiscard]] ScannedFile scanFileDeclarations(const QString& content, bool isHeaderFile,
                                                   const QString& scriptName,
                                                   const QString& diagnosticName,
                                                   const ErbPreprocessor& pp,
                                                   LoadTimeVarTypes* varTypes) const;

    // 「先预处理 → 先登记 #DIM/#DIMS → 再构造 AST」：在并行构建前把声明登记进
    // 解析表并结算（按**预处理后**的行扫描，与构建期所见逐字一致）。
    // 声明登记的**唯一**入口：按 files 的顺序把 scans 里的声明登记进解析表。
    // 不再自己预处理/扫描 —— 那两次工作已经在 scanFileDeclarations 里做过一次
    // （同一份源码），这里只消费它的结果。结算后执行声明就绪回调，false 中止装载。
    bool preRegisterDeclarations(const QStringList& files,
                                 const QHash<QString, ScannedFile>& scanned);

    // ---- 并行装载的线程契约（写在类型上，不只是注释）----------------------
    //
    // 并行段 = 「每文件局部收集 + 主线程串行合并」：
    //   * 输入全部是只读快照（下面这个结构里没有可变引用）；
    //   * 输出是 ParsedErbFile 值（每文件独立，线程之间不共享）；
    //   * 共享结构（EraParseTable / m_scripts / 诊断）只在主线程的
    //     mergeParsedFile() 里写。
    //
    // 前置条件（parseOneFileReadOnly 入口断言）：
    //   声明预登记已完成（beginDeclarationPreRegistration 之后）——
    //   并行线程**只查** EraParseTable::variableTable()，绝不插入新声明。
    struct ParallelParseInputs {
        const FunctionTypes* types = nullptr;          // 函数名 -> 返回类型
        const LoadTimeVarTypes* varTypes = nullptr;    // 用户变量类型（可空）
        // 构建期必须复用成功读取并预扫描的产物。
        const ScannedFile& scanned;
    };
    [[nodiscard]] ParsedErbFile parseOneFileReadOnly(const QString& filePath,
                                                     const ParallelParseInputs& inputs,
                                                     const QString& root,
                                                     qint64 loadIndex = -1) const;

    // 主线程合并（确定性顺序）
    bool mergeParsedFile(ParsedErbFile&& pf);

    // 逐行构建完整 AST（串行路径；会 emit parseLineReady）
    //
    // 一趟构建的**三样产物一起交回**（而不是「返回值是行 + 两个 out 指针」）：
    //   * lines    —— AST 行（这一趟的产物）；
    //   * warnings —— 本次 prepareLines 的告警，**唯一一份**：调用方直接消费它，
    //                 不再为了拿告警把同一份文本二次预处理一遍；
    //   * scan     —— 实际消费的那份声明扫描（= 传入的 scan，或这里扫的那一份），
    //                 随后交给 loadScript，「构建 + 装载」只有一个 Scan。
    // 形态与 declscan::BuiltScript（行 + 同源扫描）一致：同一份源码的多个视图
    // 装在同一个值里一起走，不各留一份副本。
    struct BuiltAst {
        QList<LogicalLine> lines;
        QStringList warnings;
        declscan::Scan scan;
    };
    // scan：in。传入已覆盖本文件的 Scan（目录装载的预扫描结果）就不再扫；
    // 否则（单文件装载）在这里扫一次，结果随 BuiltAst::scan 交回。
    [[nodiscard]] BuiltAst buildAst(const QString& content, const QString& filePath,
                                    const QString& root = QString(),
                                    ParseDiagnostics* diagnostics = nullptr,
                                    const ScannedFile* scanned = nullptr);

    // nullopt 表示打开或读取失败。成功的空文件仍有值。
    [[nodiscard]] std::optional<QString> readFileContent(const QString& filePath) const;
    // 头文件（含读取失败的占位）在收集宏时已读取。脚本在预扫描时读取。
    using HeaderReads = QHash<QString, std::optional<QString>>;
    [[nodiscard]] std::optional<QString> readForScan(const QString& filePath,
                                                    const HeaderReads& headers) const;

    // 预处理（_Rename 替换 + 行连接 + 预处理指令）-> 物理行一一对应
    ErbPreprocessed prepareLines(const QString& content, const QString& fileName,
                                 QStringList* warnings) const;

    // 在 ERB 目录附近自动探测 CSV/_Rename.csv
    void tryAutoLoadRename(const QString& dirPath);

    const FileSystem* m_fileSystem = nullptr;
    QString m_csvDirectory;
    bool m_sortWithFilename = true; // deterministic port default; explicit NO preserves provider order
    bool m_autoLoadRename = true; // standalone tool compatibility; engine applies config
    ErbPreprocessor m_preprocessor;
    const ConstantTable* m_constantTable = nullptr;
    std::function<bool()> m_declarationsReadyCallback;
    TextEncoding m_readEncoding = TextEncoding::Auto;

    // 独立装载器（未接解析表）的行存储。接了解析表时行只存 ScriptData::lines，
    // 这里为空 —— 两者不是同一事实的两份副本。
    QHash<QString, QList<LogicalLine>> m_logicalLines;

    // [qdbug] 验证（eraTW 实测）：并行拍平与顺序拍平结果**完全一致** ——
    // dump_lines 串行/并行各导出 2,075,985 行拍平行，diff 完全相同。
    // 并行合并本身即保序（blockingMapped 结果按输入序返回、主线程按序合并）；
    // 并行解析期的三类不确定性（「未定义」解析 / worker AST 缓存缺失 /
    // 插入顺序）已由 markLoadComplete 的重绑 + labels() 的 (脚本名,行号) 排序 +
    // 懒加载解析兜底。保持并行默认（性能收益），显式 setParallelLoad(false)
    // 可退回串行（dump_lines --serial 取非默认值，可复核一致性）。
    bool m_parallel = true;
    DirectoryLoadOrder m_directoryLoadOrder = DirectoryLoadOrder::DeepFirst;
    bool m_searchSubdirectory = false;
    // 后台解析块大小：解析在后台线程池，块大 → 调度轮次少、吞吐高
    // （eraTW 实测 64/块比 16/块总耗时少 ~2s）。
    static constexpr int kDefaultChunkSize = 64;
    // 主线程合并批大小：一整块（64）解析结果由 mergeStep 分多次并入，
    // 每批后回事件循环 —— 单次主线程阻塞 ≈ kMergeBatch × ~1.3ms/文件
    // （eraTW 8 → ~10ms），远小于整块 80–240ms 的抖动。
    static constexpr int kMergeBatch = 8;
    EraParseTable* m_parseTable;

    // ---- 装载心跳状态（见 LoadStage 的说明）----
    // 后台线程只碰这批 mutable 原子量；主线程的心跳定时器读它们并打印/上报。
    mutable std::atomic<int> m_stage{StageIdle};
    mutable std::atomic<int> m_stageDone{0};
    mutable std::atomic<int> m_stageTotal{0};
    mutable std::atomic<int> m_stageMerged{0};   // 分块流水线里「已并入解析表」的文件数
    mutable std::atomic<int> m_readFailures{0};
    QTimer m_heartbeat;            // 仅异步装载期间运行（主线程）
    int m_hbStage = -1;            // 上次上报的阶段（主线程，用于去重）
    int m_hbDone = -1;             // 上次上报的进度
    qint64 m_hbLogMs = 0;          // 上次打印心跳日志的时刻（clock 口径）
    qint64 m_hbChangeMs = 0;       // 上次「阶段或进度发生变化」的时刻（判停滞用）
};

#endif // ERB_LOADER_H
